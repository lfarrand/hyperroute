// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#include "kr/project_resources.hpp"

#include "kr/board_input.hpp"
#include "kr/kicad_pcb.hpp"
#include "strict_json.hpp"

#include <algorithm>
#include <fstream>
#include <set>
#include <stdexcept>
#include <string_view>
#include <tuple>

namespace kr {
namespace {
namespace fs = std::filesystem;
using Kind = ResourceKind;
using Status = ResourceStatus;
using Node = KiCadSExpr;
using Json = detail::JsonValue;

constexpr std::size_t mib = 1024 * 1024;
constexpr std::size_t max_path = 1024;
constexpr std::string_view embed = "kicad-embed://";

std::string lower(std::string s) {
    for (auto& c : s)
        if (c >= 'A' && c <= 'Z') c += 'a' - 'A';
    return s;
}

std::string field(const Node& node, std::string_view key) {
    const auto children = node.find_all(key);
    if (children.size() > 1) throw ParseError("Duplicate resource field", node.line);
    return children.empty() ? "" : children.front()->atom_at(1);
}

std::string object_owner(const std::string& file, const Node& node) {
    if (node.head() == "symbol" && node.size() > 1 && !node.items[1].is_list)
        return file + "#" + node.atom_at(1);
    const auto id = field(node, "uuid");
    return file + "#" + (id.empty() ? std::to_string(node.byte_start) : id);
}

fs::path native(std::string_view s) {
    return fs::path(std::u8string(s.begin(), s.end()));
}

std::string directory(const std::string& file) {
    return file.substr(0, file.rfind('/') + 1);
}

bool safe_part(std::string_view part) {
    if (part.empty() || part.size() > 255 || part.back() == '.' || part.back() == ' ' ||
        part.find_first_of("/\\:$%\"<>|?*") != part.npos ||
        std::any_of(part.begin(), part.end(), [](unsigned char c) { return c < 32; }))
        return false;
    const auto name = lower(std::string(part.substr(0, part.find('.'))));
    return name != "con" && name != "prn" && name != "aux" && name != "nul" &&
           !(name.size() == 4 && (name.starts_with("com") || name.starts_with("lpt")) &&
             name[3] >= '0' && name[3] <= '9');
}

// A refusal stops this dependency. Other owners still get their own diagnostics.
struct Refusal {
    Status status;
};

// Reject links before looking up any child. Do not first collapse "link/.." or
// a path that leaves the project and then comes back through its original name.
std::string local(const fs::path& root, std::string base, std::string_view path) {
    constexpr std::string_view project = "${KIPRJMOD}/";
    if (path.starts_with(project)) {
        path.remove_prefix(project.size());
        base.clear();
    }
    if (path.empty() || path.size() + base.size() > max_path || path.front() == '/' ||
        path.front() == '~' || path.front() == ' ')
        throw Refusal{Status::external};
    std::string result;
    bool missing_parent = false;
    const std::string joined = base + std::string(path);
    std::string_view rest = joined;
    for (;;) {
        const auto slash = rest.find('/');
        const auto part = rest.substr(0, slash);
        if (part == ".." && !result.empty()) {
            result = directory(result);
            if (!result.empty()) result.pop_back();
        } else if (part != ".") {
            if (!safe_part(part)) throw Refusal{Status::external};
            if (!result.empty()) result += '/';
            result += part;
            if (!missing_parent) {
                const auto file = root / native(result);
                std::error_code ec;
                const auto status = fs::symlink_status(file, ec);
                if (fs::is_symlink(status) || (fs::exists(status) && fs::canonical(file, ec) != file))
                    throw Refusal{Status::external};
                missing_parent = slash != rest.npos && !fs::is_directory(status);
            }
        }
        if (slash == rest.npos) break;
        rest.remove_prefix(slash + 1);
    }
    if (result.empty()) throw Refusal{Status::external};
    if (missing_parent) throw Refusal{Status::missing};
    return result;
}

// Hash the stored payload, before any model loader or decompressor sees it.
// The wrapping and indentation in a design file are not part of the asset.
std::string embedded_digest(const Node& data) {
    std::string encoded;
    for (std::size_t i = 1; i < data.size(); ++i) encoded += data.atom_at(i);
    if (encoded.size() < 6 || encoded.front() != '|' || encoded.back() != '|')
        throw Refusal{Status::unresolved};
    auto text = std::string_view(encoded).substr(1, encoded.size() - 2);
    constexpr std::string_view alphabet = "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/";
    if (text.size() % 4) throw Refusal{Status::unresolved};
    const unsigned padding = text.ends_with("==") ? 2 : text.ends_with('=') ? 1 : 0;
    text.remove_suffix(padding);
    std::string bytes;
    unsigned bits = 0, count = 0;
    for (char c : text) {
        const auto digit = alphabet.find(c);
        if (digit == alphabet.npos) throw Refusal{Status::unresolved};
        bits = (bits << 6) | static_cast<unsigned>(digit);
        count += 6;
        if (count >= 8) {
            count -= 8;
            bytes += static_cast<char>(bits >> count);
        }
    }
    if (bits & ((1u << count) - 1)) throw Refusal{Status::unresolved};
    return input_sha256(bytes);
}

struct File {
    std::string bytes, digest;
};

class Audit {
public:
    Audit(const fs::path& dir, const ProjectResourceRequest& selection)
        : root(fs::canonical(dir)), request(selection) {}

    ProjectResourceAudit run();
    std::map<std::string, File> files;

private:
    fs::path root;
    const ProjectResourceRequest& request;
    ProjectResourceAudit report;
    std::size_t remaining = 256 * mib;
    std::size_t uses_left = 32768;
    std::map<std::string, Node> documents;
    struct Member {
        ProjectResource row;
        std::string type, checksum;
    };
    std::map<ResourceSource, Member> members;
    std::string board, sheet;
    using Visit = std::tuple<Kind, std::string, std::string>;
    std::set<Visit> active, visited;

    const File& read(const std::string& name);
    const Node& document(const std::string& name);
    void record(const ResourceUse& use, ProjectResource row);
    void follow(ResourceUse use, std::string base = {}, std::string path = {},
                const std::string& document_name = {}, const Node* scope = nullptr);
    void inspect(Kind kind, const std::string& file, const std::string& part);
    void scan(const Node& node, const std::string& file, const Node& scope,
              const std::string& owner, unsigned depth);
    void simulation(const std::string& file, std::string_view text, const Node* scope = nullptr);
    void settings(const std::string& file, const Json& value, const std::string& owner);
    void index_members(const Node& node, const std::string& file, const std::string& object = {});
    void embedded(ProjectResource& row, const ResourceUse& use, const Node* scope);
    std::string library(const ResourceUse& use, std::string& part, ProjectResource& row);
};

const File& Audit::read(const std::string& name) {
    if (auto it = files.find(name); it != files.end()) return it->second;
    const auto file = root / native(name);
    std::error_code ec;
    if (!fs::is_regular_file(file, ec)) throw Refusal{Status::missing};
    if (fs::hard_link_count(file, ec) != 1) throw Refusal{Status::external};
    const auto size = fs::file_size(file, ec);
    if (ec || !size) throw Refusal{Status::missing};
    if (files.size() >= 4096 || size > 128 * mib || size > remaining) throw Refusal{Status::limit};
    remaining -= size;
    std::ifstream in(file, std::ios::binary);
    std::string bytes(static_cast<std::size_t>(size), '\0');
    if (!in.read(bytes.data(), static_cast<std::streamsize>(size)) || in.peek() != std::char_traits<char>::eof())
        throw Refusal{Status::missing};
    auto digest = input_sha256(bytes);
    return files.emplace(name, File{std::move(bytes), std::move(digest)}).first->second;
}

const Node& Audit::document(const std::string& name) {
    if (auto it = documents.find(name); it != documents.end()) return it->second;
    auto node = parse_kicad_sexpr(files.at(name).bytes);
    index_members(node, name);
    // The entire library travels, even if the project uses only one symbol.
    for (const auto& child : node.items) {
        if (child.head() == "symbol" || child.head() == "footprint" || child.head() == "sheet")
            index_members(child, name, object_owner(name, child));
        if (child.head() == "lib_symbols")
            for (auto* symbol : child.find_all("symbol"))
                index_members(*symbol, name, object_owner(name, *symbol));
    }
    return documents.emplace(name, std::move(node)).first->second;
}

void Audit::record(const ResourceUse& use, ProjectResource row) {
    const auto grant = request.redistribution.find(row.source);
    row.may_redistribute = row.status == Status::verified && grant != request.redistribution.end() &&
                           grant->second == row.sha256;
    auto [it, added] = report.resources.emplace(use, row);
    if (!added && it->second != row) {
        it->second.status = Status::unresolved;
        it->second.may_redistribute = false;
    }
}

void Audit::index_members(const Node& node, const std::string& file, const std::string& object) {
    for (auto* group : node.find_all("embedded_files")) {
        for (auto* entry : group->find_all("file")) {
            const auto name = field(*entry, "name");
            if (!safe_part(name) || members.size() >= 4096) throw Refusal{Status::unresolved};
            ProjectResource row;
            row.source = {file, name, object};
            const auto data = entry->find_all("data");
            if (!object.empty() && data.empty()) continue;  // A declaration in a placed object.
            if (data.empty()) row.status = Status::missing;
            else if (data.size() != 1) row.status = Status::unresolved;
            else {
                try {
                    row.sha256 = embedded_digest(*data.front());
                } catch (Refusal error) {
                    row.status = error.status;
                }
            }
            auto [it, added] = members.emplace(row.source, Member{row, field(*entry, "type"), field(*entry, "checksum")});
            if (!added) it->second.row.status = Status::unresolved;
            // The enclosing file travels as a whole, including unused assets.
            record({object.empty() ? file : object, Kind::embedded, std::string(embed) + name}, it->second.row);
        }
    }
}

void Audit::embedded(ProjectResource& row, const ResourceUse& use, const Node* scope) {
    auto& source = row.source;
    if (!safe_part(source.member)) throw Refusal{Status::external};
    // Resolve a private payload first. A declaration without data names the
    // containing document's payload and must agree with its checksum.
    if (members.contains({source.file, source.member, use.owner})) source.object = use.owner;
    const auto it = members.find(source);
    if (it == members.end()) throw Refusal{Status::missing};
    const auto& member = it->second;
    if (!member.type.empty() && ((use.kind == Kind::model && member.type != "model") ||
        (use.kind == Kind::font && member.type != "font") ||
        (use.kind == Kind::worksheet && member.type != "worksheet")))
        throw Refusal{Status::unresolved};
    if (scope && source.object.empty()) {
        for (const auto* group : scope->find_all("embedded_files")) {
            for (const auto* entry : group->find_all("file")) {
                if (field(*entry, "name") != source.member) continue;
                const auto checksum = field(*entry, "checksum");
                if (!checksum.empty() && member.checksum != checksum) throw Refusal{Status::changed};
            }
        }
    }
    row = member.row;
}

std::string Audit::library(const ResourceUse& use, std::string& part, ProjectResource& row) {
    const bool fp = use.kind == Kind::footprint;
    const std::string table = fp ? "fp-lib-table" : "sym-lib-table";
    row.source.file = table;
    const ResourceUse table_use{use.owner, fp ? Kind::footprint_table : Kind::symbol_table, table};
    follow(table_use);
    const auto status = report.resources.at(table_use).status;
    if (status != Status::verified) throw Refusal{status};
    const auto& node = document(table);
    const auto sep = use.reference.find(':');
    if (node.head() != (fp ? "fp_lib_table" : "sym_lib_table") || sep == 0 || sep == std::string::npos)
        throw Refusal{Status::unresolved};
    const auto nickname = use.reference.substr(0, sep);
    part = use.reference.substr(sep + 1);
    if (!safe_part(part)) throw Refusal{Status::unresolved};
    const Node* match = nullptr;
    for (const auto* lib : node.find_all("lib")) {
        if (field(*lib, "name") != nickname) continue;
        if (match || lib->find("disabled") || !field(*lib, "options").empty() || field(*lib, "type") != "KiCad")
            throw Refusal{Status::unresolved};
        match = lib;
    }
    if (!match) throw Refusal{Status::unresolved};
    auto path = field(*match, "uri");
    if (path.empty()) throw Refusal{Status::unresolved};
    if (fp) path += "/" + part + ".kicad_mod";
    return path;
}

void Audit::follow(ResourceUse use, std::string base, std::string path,
                   const std::string& document_name, const Node* scope) {
    if (!uses_left || use.reference.size() > max_path || use.owner.size() > 2 * max_path)
        throw Refusal{Status::limit};
    --uses_left;
    ProjectResource row;
    try {
        if (use.reference.empty() || use.owner.empty()) throw Refusal{Status::unresolved};
        std::string part;
        if (use.kind == Kind::symbol || use.kind == Kind::footprint)
            path = library(use, part, row);
        if (path.empty()) path = use.reference;
        if (path.starts_with(embed)) {
            row.source = {document_name, path.substr(embed.size())};
            if (document_name.empty()) throw Refusal{Status::unresolved};
            embedded(row, use, scope);
        } else {
            row.source.file = path;
            row.source.file = local(root, std::move(base), path);
            row.sha256 = read(row.source.file).digest;
            const Visit key{use.kind, row.source.file, part};
            if (active.size() >= 32) throw Refusal{Status::limit};
            if (!visited.contains(key)) {
                if (!active.insert(key).second) throw Refusal{Status::unresolved};
                try {
                    inspect(use.kind, row.source.file, part);
                } catch (...) {
                    active.erase(key);
                    throw;
                }
                active.erase(key);
                visited.insert(key);
            }
        }
    } catch (Refusal error) {
        row.status = error.status;
    } catch (const ParseError&) {
        row.status = Status::unresolved;
    } catch (const fs::filesystem_error&) {
        row.status = Status::external;
    }
    record(use, std::move(row));
}

void Audit::scan(const Node& node, const std::string& file, const Node& scope,
                 const std::string& owner, unsigned depth) {
    if (depth > 64) throw Refusal{Status::limit};
    const auto& tag = node.head();
    if (tag == "embedded_files" || tag == "lib_symbols") return;
    if (tag == "kicad_sch" && node.find("lib_symbols")) {
        std::set<std::string> used;
        for (auto* symbol : node.find_all("symbol"))
            used.insert(field(*symbol, symbol->find("lib_name") ? "lib_name" : "lib_id"));
        for (auto* cached : node.find("lib_symbols")->find_all("symbol")) {
            const auto& name = cached->atom_at(1);
            if (used.contains(name)) scan(*cached, file, *cached, file + "#" + name, depth + 1);
        }
    }
    auto resource = [&](Kind kind, const std::string& ref, const std::string& path = {}) {
        follow({owner, kind, ref}, directory(file), path, file, &scope);
    };
    if (tag == "model") resource(Kind::model, node.atom_at(1));
    if (tag == "face") {
        const auto& face = node.atom_at(1);
        if (auto it = request.fonts.find({file, face}); it != request.fonts.end() && !it->second.empty())
            resource(Kind::font, face, it->second);
        else if (face.starts_with(embed) || face.find_first_of("/\\.") != face.npos)
            resource(Kind::font, face);
        else
            record({owner, Kind::font, face}, {{file, {}}, {}, false, Status::unresolved});
    }
    if (tag == "property") {
        const auto name = lower(node.atom_at(1));
        if (name == "sim.library" || name == "spice_lib_file")
            resource(Kind::simulation, node.atom_at(2));
        if (name == "footprint" && !node.atom_at(2).empty() && scope.head() == "symbol")
            follow({owner, Kind::footprint, node.atom_at(2)});
    }
    if (tag == "text" && node.size() > 1 && !node.items[1].is_list)
        simulation(file, node.atom_at(1), &scope);
    for (const auto& child : node.items) {
        if (!child.is_list) continue;
        const auto& type = child.head();
        if ((tag == "kicad_sch" && (type == "sheet" || type == "symbol")) ||
            (tag == "kicad_pcb" && type == "footprint")) {
            const auto object = object_owner(file, child);
            if (type == "sheet") {
                std::string path;
                for (auto* prop : child.find_all("property")) {
                    const auto name = lower(prop->atom_at(1));
                    if (name == "sheetfile" || name == "sheet file") {
                        if (!path.empty()) throw Refusal{Status::unresolved};
                        path = prop->atom_at(2);
                    }
                }
                follow({object, Kind::sheet, path}, directory(file));
            } else if (type == "symbol") {
                follow({object, Kind::symbol, field(child, "lib_id")});
            } else {
                follow({object, Kind::footprint, child.atom_at(1)});
            }
            scan(child, file, child, object, depth + 1);
        } else {
            scan(child, file, scope, owner, depth + 1);
        }
    }
}

// Read literal file operands only. A simulation deck is never executed.
void Audit::simulation(const std::string& file, std::string_view text, const Node* scope) {
    while (!text.empty()) {
        const auto end = text.find('\n');
        auto line = text.substr(0, end);
        text.remove_prefix(end == text.npos ? text.size() : end + 1);
        auto trim = [&] {
            while (!line.empty() && detail::is_ascii_space(line.front())) line.remove_prefix(1);
        };
        trim();
        if (!line.starts_with('.')) continue;
        const auto op = lower(std::string(line.substr(0, line.find_first_of(" \t\r"))));
        if (op != ".include" && op != ".inc" && op != ".lib") continue;
        line.remove_prefix(op.size());
        trim();
        const bool quoted = line.starts_with('"') || line.starts_with('\'');
        const auto stop = quoted ? line.find(line.front(), 1) : line.find_first_of(" \t\r;");
        // A single unquoted .lib name opens a section inside a model library.
        if (op == ".lib" && !line.empty() && !quoted && line.find_first_of("./\\") == line.npos &&
            (stop == line.npos || line.find_first_not_of(" \t\r", stop) == line.npos))
            continue;
        if (quoted && stop == line.npos) throw Refusal{Status::unresolved};
        const auto ref = quoted ? line.substr(1, stop - 1) : line.substr(0, stop);
        follow({file, Kind::simulation, std::string(ref)}, directory(file), {}, scope ? file : "", scope);
    }
}

void Audit::settings(const std::string& file, const Json& value, const std::string& owner) {
    for (const auto& [key, child] : value.obj_val) {
        if (key == "page_layout_descr_file" || key == "workbook_filename") {
            if (child.kind != Json::Kind::String) throw Refusal{Status::unresolved};
            if (!child.str_val.empty()) {
                const auto kind = key == "workbook_filename" ? Kind::simulation : Kind::worksheet;
                follow({owner.empty() ? file : owner, kind, child.str_val}, directory(file), {}, owner);
            }
        } else {
            settings(file, child, key == "pcbnew" ? board : key == "schematic" ? sheet : owner);
        }
    }
    for (const auto& item : value.arr_val) settings(file, item, owner);
}

void Audit::inspect(Kind kind, const std::string& file, const std::string& part) {
    const auto& bytes = files.at(file).bytes;
    if (kind == Kind::simulation) return simulation(file, bytes);
    if (kind == Kind::settings) {
        Json value;
        std::string error;
        if (bytes.size() > 4 * mib) throw Refusal{Status::limit};
        if (!detail::StrictJsonParser(bytes).parse(value, error) || value.kind != Json::Kind::Object)
            throw Refusal{Status::unresolved};
        return settings(file, value, {});
    }
    const bool worksheet = kind == Kind::worksheet && file.ends_with(".kicad_wks");
    if (!worksheet && kind != Kind::board && kind != Kind::sheet && kind != Kind::symbol && kind != Kind::footprint)
        return;
    const auto& node = document(file);
    if (kind == Kind::symbol) {
        if (node.head() != "kicad_symbol_lib") throw Refusal{Status::unresolved};
        std::set<std::string> seen;
        for (auto name = part; !name.empty();) {
            if (!seen.insert(name).second || seen.size() > 32) throw Refusal{Status::unresolved};
            const Node* match = nullptr;
            for (auto* symbol : node.find_all("symbol")) {
                if (symbol->atom_at(1) != name) continue;
                if (match) throw Refusal{Status::unresolved};
                match = symbol;
            }
            if (!match) throw Refusal{Status::unresolved};
            scan(*match, file, *match, file + "#" + name, 0);
            name = field(*match, "extends");
        }
        return;
    }
    if ((worksheet && node.head() != "kicad_wks" && node.head() != "page_layout") ||
        (kind == Kind::board && node.head() != "kicad_pcb") ||
        (kind == Kind::sheet && node.head() != "kicad_sch") ||
        (kind == Kind::footprint && (node.head() != "footprint" || node.atom_at(1) != part)))
        throw Refusal{Status::unresolved};
    scan(node, file, node, file, 0);
}

ProjectResourceAudit Audit::run() {
    try {
        const ResourceUse board_use{"project", Kind::board, request.board};
        follow(board_use);
        board = report.resources.at(board_use).source.file;
        const auto stem = board.substr(0, board.rfind('.'));
        const ResourceUse sheet_use{"project", Kind::sheet,
                                    request.root_sheet.empty() ? stem + ".kicad_sch" : request.root_sheet};
        follow(sheet_use);
        sheet = report.resources.at(sheet_use).source.file;
        // A rule deck and project settings are optional on the first audit. Once
        // present, the transfer check requires both recorded files and digests.
        if (files.contains(board)) {
            for (auto kind : {Kind::settings, Kind::rules}) {
                const auto name = stem + (kind == Kind::settings ? ".kicad_pro" : ".kicad_dru");
                std::error_code ec;
                if (fs::symlink_status(root / native(name), ec).type() == fs::file_type::not_found) continue;
                follow({"project", kind, name});
            }
        }
        for (const auto& use : request.outputs)
            follow(use, {}, {}, documents.contains(use.owner) ? use.owner : "");
    } catch (Refusal error) {
        record({"project", Kind::output, "audit"}, {{}, {}, false, error.status});
    }
    return std::move(report);
}

}  // namespace

bool ProjectResourceAudit::complete() const {
    return !resources.empty() && std::all_of(resources.begin(), resources.end(), [](const auto& entry) {
        return entry.second.status == Status::verified;
    });
}

bool ProjectResourceAudit::may_redistribute() const {
    return complete() && std::all_of(resources.begin(), resources.end(), [](const auto& entry) {
        return entry.second.may_redistribute;
    });
}

ProjectResourceAudit audit_project_resources(const fs::path& root, const ProjectResourceRequest& request) {
    return Audit(root, request).run();
}

ProjectResourceAudit verify_project_transfer(const fs::path& copy, const ProjectResourceRequest& request,
                                             const ProjectResourceAudit& expected) {
    auto actual = audit_project_resources(copy, request);
    for (auto& [use, row] : actual.resources) {
        if (row.status != Status::verified) continue;
        const auto it = expected.resources.find(use);
        if (it == expected.resources.end() || it->second.status != Status::verified ||
            row.source != it->second.source || row.sha256 != it->second.sha256) {
            row.status = Status::changed;
            row.may_redistribute = false;
        }
    }
    for (const auto& [use, row] : expected.resources) {
        if (!actual.resources.contains(use))
            actual.resources.emplace(use, ProjectResource{row.source, {}, false, Status::missing});
    }
    return actual;
}

ProjectResourceAudit transfer_project_resources(const fs::path& root, const fs::path& copy,
                                               const ProjectResourceRequest& request) {
    Audit source(root, request);
    auto expected = source.run();
    if (!expected.may_redistribute()) return expected;
    if (!fs::create_directory(copy)) throw std::invalid_argument("Select a new directory for the transfer.");
    // Use the bytes checked above. Do not reopen the source after approval.
    for (const auto& [file, data] : source.files) {
        const auto path = copy / native(file);
        fs::create_directories(path.parent_path());
        std::ofstream out;
        out.exceptions(std::ios::badbit | std::ios::failbit);
        out.open(path, std::ios::binary);
        out << data.bytes;
        out.close();
    }
    return verify_project_transfer(copy, request, expected);
}

}  // namespace kr
