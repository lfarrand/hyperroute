// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#include "kr/order_file_gate.hpp"

#include "gerber_zip.hpp"
#include "kr/input_sha256.hpp"
#include "strict_json.hpp"

#include <algorithm>
#include <cstdio>
#include <fstream>
#include <random>
#include <set>
#include <sstream>
#include <stdexcept>
#ifndef _WIN32
#include <fcntl.h>
#include <sys/stat.h>
#include <unistd.h>
#endif

namespace kr {
namespace {
namespace fs = std::filesystem;
using Category = OrderCategory;
using Json = detail::JsonValue;
using Kind = Json::Kind;
using Inventory = std::map<std::string, OrderFile>;
constexpr std::string_view hex = "0123456789abcdef";
constexpr std::array categories = {
    "Copper", "Outline", "Gerber", "Drill", "BOM", "Placement", "IPC-2581", "ODB++",
    "STEP", "Drawing", "Manifest", "Netlist", "Report", "Other", "Excluded"
};
constexpr std::array changes = {"Added", "Modified", "Unchanged", "Removed"};

void require(bool ok, const std::string& why) {
    if (!ok) throw std::runtime_error(why);
}

std::string lower(std::string s) {
    for (char& c : s)
        if (c >= 'A' && c <= 'Z') c += 'a' - 'A';
    return s;
}

void safe_name(const std::string& path) {
    gerber_zip::check_path(path);
    require(!path.ends_with('/') && lower(path) != order_manifest_name, "Reserved name " + path);
    for (const auto& part : fs::path(path)) {
        const auto name = lower(part.string());
        const auto stem = name.substr(0, name.find('.'));
        const bool device = stem == "con" || stem == "prn" || stem == "aux" || stem == "nul" ||
            (stem.size() == 4 && (stem.starts_with("com") || stem.starts_with("lpt")) &&
             stem[3] >= '1' && stem[3] <= '9');
        require(!device && !name.ends_with('.') && !name.ends_with(' ') &&
                name.find_first_not_of("abcdefghijklmnopqrstuvwxyz0123456789_.+~- ") == name.npos,
                "Unsafe name " + path);
    }
}

// Check components before normalising. Never resolve a link and then check its target.
fs::path local_path(const fs::path& path) {
    require(!path.empty() && path.native().find(fs::path::value_type{}) == path.native().npos,
            "Invalid path");
    // Windows std::filesystem::absolute() calls GetFullPathNameW, which collapses "..".
    for (const auto& part : path) require(part != "..", "Parent traversal");
    fs::path current;
    for (const auto& part : fs::absolute(path)) {
        require(part != "..", "Parent traversal");
        current /= part;
        require(!fs::is_symlink(fs::symlink_status(current)), "Linked path " + current.string());
    }
    return current.lexically_normal();
}

std::set<std::string> inventory(const fs::path& root) {
    require(fs::is_directory(local_path(root)), "Missing order directory");
    std::set<std::string> names, folded;
    for (const auto& entry : fs::recursive_directory_iterator(root)) {
        const auto status = entry.symlink_status();
        const auto name = entry.path().lexically_relative(root).generic_string();
        require(folded.insert(lower(name)).second, "Case collision " + name);
        if (fs::is_directory(status)) continue;
        require(fs::is_regular_file(status) && fs::hard_link_count(entry.path()) == 1,
                "Linked or special file " + name);
        names.insert(name);
    }
    return names;
}

std::string read_bytes(const fs::path& path) {
    std::string data;
#ifndef _WIN32
    // Pin each directory while opening its child, including after the initial scan.
    struct Handle {
        int fd;
        ~Handle() { if (fd >= 0) ::close(fd); }
    } handle{AT_FDCWD};
    for (const auto& part : path) {
        if (part.empty()) continue;
        const int next = ::openat(handle.fd, part.c_str(), O_RDONLY | O_NOFOLLOW | O_NONBLOCK | O_CLOEXEC);
        require(next >= 0, "Cannot open " + path.string());
        if (handle.fd >= 0) ::close(handle.fd);
        handle.fd = next;
    }
    struct stat status{};
    require(::fstat(handle.fd, &status) == 0 && S_ISREG(status.st_mode) && status.st_nlink == 1,
            "Not a private regular file " + path.string());
    char chunk[65536];
    for (;;) {
        auto count = ::read(handle.fd, chunk, sizeof chunk);
        require(count >= 0, "Read failed " + path.string());
        if (!count) break;
        data.append(chunk, static_cast<std::size_t>(count));
    }
#else
    require(fs::is_regular_file(local_path(path)) && fs::hard_link_count(path) == 1, "Unsafe input");
    std::ifstream stream(path, std::ios::binary);
    stream.exceptions(std::ios::badbit | std::ios::failbit);
    data.resize(fs::file_size(path));
    stream.read(data.data(), static_cast<std::streamsize>(data.size()));
    require(stream.peek() == std::char_traits<char>::eof(), "File grew while reading");
#endif
    return data;
}

bool fabrication(Category c) {
    return c == Category::Copper || c == Category::Outline || c == Category::Drill;
}

std::optional<Category> classify(const std::string& path, const std::string& preview) {
    const auto p = lower(path);
    const auto name = fs::path(p).filename().string();
    const auto ext = fs::path(p).extension().string();
    const auto stem = fs::path(p).stem().string();
    if (p.starts_with('.') || p.find("/.") != p.npos) return std::nullopt;
    if (ext == ".drl" || ext == ".xln") return Category::Drill;
    if (ext == ".d356" || ext == ".ipc") return Category::Netlist;
    if (ext == ".gtl" || ext == ".gbl" ||
        (ext.starts_with(".g") && ext.size() > 2 && ext.find_first_not_of("0123456789", 2) == ext.npos))
        return Category::Copper;
    if (ext == ".gko" || ext == ".gm1" || ext == ".gml") return Category::Outline;
    if (ext == ".gbr" || ext == ".ger" || ext == ".grb" || ext == ".pho") {
        const auto header = lower(preview);
        if (header.find("filefunction,copper,") != header.npos) return Category::Copper;
        if (header.find("filefunction,profile") != header.npos) return Category::Outline;
        if (header.find("filefunction,") != header.npos) return Category::Gerber;
        if (stem.ends_with("_cu") || stem.ends_with(".cu") || stem.ends_with("-cu") ||
            stem.ends_with("copper")) return Category::Copper;
        if (stem.ends_with("edge_cuts") || stem.ends_with("edge.cuts") ||
            stem.ends_with("outline") || stem.ends_with("profile")) return Category::Outline;
        return Category::Gerber;
    }
    static const std::set<std::string> plots{
        ".gts", ".gbs", ".gto", ".gbo", ".gtp", ".gbp", ".gta", ".gba", ".gbrtop", ".gbrbot"
    };
    if (plots.contains(ext)) return Category::Gerber;
    if (ext == ".csv") {
        auto tokens = stem;
        for (char& c : tokens)
            if (c == '_' || c == '-' || c == '.') c = ' ';
        std::istringstream words(tokens);
        for (std::string token; words >> token;) {
            if (token == "bom") return Category::Bom;
            if (token == "pos" || token == "positions" || token == "position" ||
                token == "cpl" || token == "pick" || token == "pickandplace") return Category::Placement;
        }
    }
    if (ext == ".xml") return Category::Ipc2581;
    if (ext == ".step" || ext == ".stp") return Category::Step;
    if (ext == ".svg" || ext == ".pdf") return Category::Drawing;
    if (ext == ".gbrjob" || name == "jobset-manifest.json" || name == "release-manifest.json" ||
        name == "manifest.json" || name == "kr_jobset.json") return Category::Manifest;
    static const std::set<std::string> reports{"audit.json", "inputs.json", "parts.json", "drc.json",
        "erc.json", "external.json", "freshness.json", "certificate.json"};
    if (reports.contains(name)) return Category::Report;
    // A directory name alone cannot classify arbitrary attachments as manufacturing data.
    const auto full = "/" + p;
    static const std::set<std::string> odb_names{
        "features", "features.z", "attrlist", "components", "components.z", "data", "data.z",
        "netlist", "profile", "profile.z", "stephdr", "tools", "symbols", "attrnames", "attrtext"
    };
    if (ext == ".odb" || ext == ".odbpp" || full.ends_with("/matrix/matrix") ||
        full.ends_with("/misc/info") || ((full.find("/steps/") != p.npos ||
        full.find("/symbols/") != p.npos || full.find("/misc/") != p.npos) &&
        odb_names.contains(name))) return Category::Odb;
    return std::nullopt;
}

bool valid_text(std::string_view text) {
    for (std::size_t i = 0; i < text.size();) {
        const unsigned char first = text[i++];
        if (!first) return false;
        if (first < 128) continue;
        const unsigned remaining = first < 0xe0 ? 1 : first < 0xf0 ? 2 : 3;
        if (first < 0xc2 || first > 0xf4 || text.size() - i < remaining) return false;
        const unsigned char second = text[i];
        if ((first == 0xe0 && second < 0xa0) || (first == 0xed && second >= 0xa0) ||
            (first == 0xf0 && second < 0x90) || (first == 0xf4 && second >= 0x90)) return false;
        for (unsigned k = 0; k < remaining; ++k)
            if ((text[i++] & 0xc0) != 0x80) return false;
    }
    return true;
}

std::string snippet(std::string_view bytes) {
    std::string text;
    auto header = bytes.substr(0, 1024);
    const bool utf8 = valid_text(header);
    for (unsigned char c : header) {
        if (c == '\r') continue;
        text += (c >= 32 && c != 127 && (c < 128 || utf8)) || c == '\n' || c == '\t' ? static_cast<char>(c) : '.';
    }
    return text;
}

std::string difference(const OrderFile& before, const OrderFile& after) {
    std::string out = std::to_string(before.bytes) + " -> " + std::to_string(after.bytes) +
                      " bytes\n- " + before.sha256 + "\n+ " + after.sha256 + "\n";
    std::istringstream a(before.preview), b(after.preview);
    for (unsigned line = 1;; ++line) {
        std::string old_line, new_line;
        bool old_ok = bool(std::getline(a, old_line)), new_ok = bool(std::getline(b, new_line));
        if (!old_ok && !new_ok) break;
        if (old_ok == new_ok && old_line == new_line) continue;
        out += "Line " + std::to_string(line) + "\n";
        if (old_ok) out += "- " + old_line + "\n";
        if (new_ok) out += "+ " + new_line + "\n";
    }
    return out;
}

bool digest(std::string_view value) {
    return value.size() == 64 && value.find_first_not_of(hex) == value.npos;
}

std::string quote(std::string_view s) {
    std::string out = "\"";
    for (unsigned char c : s) {
        if (c < 32) {
            out += "\\u00";
            out += hex[c >> 4];
            out += hex[c & 15];
        } else {
            if (c == '"' || c == '\\') out += '\\';
            out += static_cast<char>(c);
        }
    }
    return out + '"';
}

// Never disclose an excluded file's contents through its preview.
std::string payload(const std::vector<OrderFile>& files, const std::string& link) {
    std::string approved = "[", excluded = "[";
    for (const auto& file : files) {
        if (file.change == OrderChange::Removed) continue;
        auto& list = file.approval ? approved : excluded;
        if (list.size() > 1) list += ',';
        list += "{\"path\":" + quote(file.path) + ",\"category\":" + quote(order_category_label(file.category)) +
                ",\"bytes\":" + std::to_string(file.bytes) + ",\"sha256\":" + quote(file.sha256);
        if (file.approval)
            list += ",\"preview\":" + quote(file.preview) + ",\"note\":" + quote(file.approval->note) +
                    ",\"timestamp\":" + quote(file.approval->timestamp);
        list += '}';
    }
    return "{\"schema_version\":1,\"approved\":" + approved + "],\"excluded\":" + excluded +
           "],\"release_jobset_sha256\":" + quote(link) + "}";
}

std::string envelope(const std::string& body, const std::string& signature) {
    return "{\"manifest\":" + body + ",\"manifest_sha256\":" + quote(input_sha256(body)) +
           ",\"ed25519\":" + quote(signature) + "}\n";
}

const Json& field(const Json& obj, const char* key, Kind kind = Kind::String) {
    const auto& value = obj.obj_val.at(key);
    require(value.kind == kind, std::string("Bad manifest field ") + key);
    return value;
}

Inventory parse_manifest(std::string_view json, const ReviewVerifier& verify) {
    Json doc;
    std::string error;
    if (!detail::StrictJsonParser(json).parse(doc, error)) throw std::runtime_error(error);
    const auto& body = field(doc, "manifest", Kind::Object);
    const auto& link = field(body, "release_jobset_sha256").str_val;
    require(link.empty() || digest(link), "Bad jobset digest");
    Inventory approved;
    std::vector<OrderFile> files;
    std::set<std::string> seen;
    for (bool included : {true, false}) {
        for (const auto& row : field(body, included ? "approved" : "excluded", Kind::Array).arr_val) {
            auto& file = files.emplace_back();
            file.path = field(row, "path").str_val;
            safe_name(file.path);
            const auto& label = field(row, "category").str_val;
            auto category = std::find(std::begin(categories), std::end(categories), label);
            require(category != std::end(categories), "Unknown category");
            file.category = static_cast<Category>(category - std::begin(categories));
            file.sha256 = field(row, "sha256").str_val;
            const auto& bytes = field(row, "bytes", Kind::Number);
            require(bytes.is_int && bytes.int_val >= 0 && digest(file.sha256) &&
                    seen.insert(lower(file.path)).second, "Bad or duplicate file entry");
            file.bytes = static_cast<std::uintmax_t>(bytes.int_val);
            if (included) {
                file.preview = field(row, "preview").str_val;
                file.approval = OrderApproval{file.sha256, field(row, "note").str_val, field(row, "timestamp").str_val};
                require(file.eligible() && !file.approval->timestamp.empty() &&
                        valid_text(file.approval->timestamp) && valid_text(file.approval->note) &&
                        valid_text(file.preview), "Invalid approval");
                approved.emplace(file.path, file);
            }
        }
    }
    const auto& sig = field(doc, "ed25519").str_val;
    const auto canonical = payload(files, link);
    require(!approved.empty() && envelope(canonical, sig) == json, "Noncanonical approval manifest");
    if (verify || !sig.empty()) {
        ReviewSignature signature{};
        require(verify && sig.size() == signature.size() * 2 && sig.find_first_not_of(hex) == sig.npos,
                "Signature and verifier required");
        for (std::size_t i = 0; i < signature.size(); ++i)
            signature[i] = static_cast<unsigned char>(16 * hex.find(sig[2 * i]) + hex.find(sig[2 * i + 1]));
        require(verify(input_sha256(canonical), signature), "Invalid approval signature");
    }
    return approved;
}

using Contents = std::map<std::string, std::string>;

// Classic stored ZIP. Match the project's reader limits, use a fixed DOS date and
// no optional fields, and compare the complete archive on independent replay.
std::string stored_zip(const Contents& entries) {
    require(entries.size() <= gerber_zip::max_files, "Too many ZIP entries, export a directory");
    std::string zip, directory;
    auto put = [](std::string& out, std::uint32_t value, int bytes = 2) {
        for (int i = 0; i < bytes; ++i) {
            out += static_cast<char>(value & 255);
            value >>= 8;
        }
    };
    for (const auto& [path, data] : entries) {
        require(data.size() <= gerber_zip::max_file && zip.size() + data.size() <= gerber_zip::max_archive,
                "ZIP size limit, export a directory");
        std::uint32_t crc = 0xffffffffu;
        for (unsigned char c : data) {
            crc ^= c;
            for (int bit = 0; bit < 8; ++bit) crc = (crc >> 1) ^ ((crc & 1) ? 0xedb88320u : 0u);
        }
        std::string header;
        put(header, 20);
        put(header, 0, 4);  // flags and method
        put(header, 0);
        put(header, 33);  // 1980-01-01
        put(header, ~crc, 4);
        put(header, static_cast<std::uint32_t>(data.size()), 4);
        put(header, static_cast<std::uint32_t>(data.size()), 4);
        put(header, static_cast<std::uint32_t>(path.size()));
        put(header, 0);
        directory += "PK\001\002";
        put(directory, 20);
        directory += header;
        directory.append(10, '\0');
        put(directory, static_cast<std::uint32_t>(zip.size()), 4);
        directory += path;
        zip += "PK\003\004";
        zip += header;
        zip += path;
        zip += data;
    }
    const auto offset = zip.size();
    zip += directory;
    zip += "PK\005\006";
    put(zip, 0, 4);
    put(zip, static_cast<std::uint32_t>(entries.size()));
    put(zip, static_cast<std::uint32_t>(entries.size()));
    put(zip, static_cast<std::uint32_t>(directory.size()), 4);
    put(zip, static_cast<std::uint32_t>(offset), 4);
    put(zip, 0);
    require(zip.size() <= gerber_zip::max_archive, "ZIP size limit, export a directory");
    return zip;
}

bool matches(const OrderFile& file, std::string_view data) {
    return file.bytes == data.size() && input_sha256(data) == file.sha256 && snippet(data) == file.preview;
}

bool check_contents(const fs::path& package, std::string_view json, const Inventory& approved) {
    if (fs::is_directory(package)) {
        auto names = inventory(package);
        if (!names.erase(order_manifest_name) || names.size() != approved.size() ||
            read_bytes(package / order_manifest_name) != json) return false;
        for (const auto& [name, file] : approved)
            if (!names.contains(name) || !matches(file, read_bytes(package / name))) return false;
        return true;
    }
    const auto zip = read_bytes(package);
    Contents entries;
    gerber_zip::read(zip, [&](std::string name, std::string data) {
        require(entries.emplace(std::move(name), std::move(data)).second, "Duplicate ZIP entry");
    });
    if (entries.size() != approved.size() + 1 || entries.at(order_manifest_name) != json ||
        stored_zip(entries) != zip) return false;
    for (const auto& [name, file] : approved)
        if (!matches(file, entries.at(name))) return false;
    return true;
}

struct Staging {
    fs::path path;
    explicit Staging(const fs::path& parent)
        : path(parent / (".order-" + std::to_string(std::random_device{}()))) {
#ifdef _WIN32
        require(fs::create_directory(path), "Cannot create staging directory");
#else
        require(::mkdir(path.c_str(), 0700) == 0, "Cannot create private staging directory");
#endif
    }
    ~Staging() {
        std::error_code ignored;
        fs::remove_all(path, ignored);
    }
};

void write_file(const fs::path& path, const std::string& data) {
    fs::create_directories(path.parent_path());
    std::ofstream stream;
    stream.exceptions(std::ios::failbit | std::ios::badbit);
    stream.open(path, std::ios::binary);
    stream.write(data.data(), static_cast<std::streamsize>(data.size()));
    stream.close();
}

}  // namespace

const char* order_category_label(OrderCategory category) {
    return categories.at(static_cast<std::size_t>(category));
}
const char* order_change_label(OrderChange change) {
    return changes.at(static_cast<std::size_t>(change));
}

OrderFileGate::OrderFileGate(const fs::path& root, const OrderScanOptions& options)
    : root_(local_path(root)) {
    Inventory previous;
    if (!options.previous_manifest_json.empty())
        previous = parse_manifest(options.previous_manifest_json, options.verify_previous);
    auto names = inventory(root_);
    for (const auto& [name, category] : options.classifications) {
        safe_name(name);
        require(names.contains(name), "Missing classified file " + name);
        (void)order_category_label(category);
    }
    for (const auto& name : names) {
        safe_name(name);
        auto& file = files_.emplace_back();
        file.path = name;
        const auto bytes = read_bytes(root_ / name);
        file.bytes = bytes.size();
        file.sha256 = input_sha256(bytes);
        file.preview = snippet(bytes);
        const auto it = options.classifications.find(name);
        auto detected = classify(name, file.preview);
        require(detected || it != options.classifications.end(), "Classify or exclude " + name);
        file.category = it == options.classifications.end() ? *detected : it->second;
        if (detected && fabrication(*detected))
            require(file.category == *detected || file.category == Category::Excluded,
                    "Cannot reclassify required fabrication file " + name);
        if (auto old = previous.find(name); old != previous.end()) {
            file.previous = old->second.approval;
            if (file.sha256 == old->second.sha256) {
                file.change = OrderChange::Unchanged;
            } else {
                file.change = OrderChange::Modified;
                file.diff = difference(old->second, file);
            }
            previous.erase(old);
        }
    }
    for (auto& [name, file] : previous) {
        file.change = OrderChange::Removed;
        file.previous = file.approval;
        file.approval.reset();
        files_.push_back(std::move(file));
    }
    std::sort(files_.begin(), files_.end(), [](const auto& a, const auto& b) { return a.path < b.path; });
}

OrderFile& OrderFileGate::find(std::string_view path) {
    for (auto& file : files_)
        if (file.path == path) return file;
    throw std::invalid_argument("Unknown order file");
}

std::string OrderFileGate::checked_bytes(OrderFile& file) {
    try {
        auto data = read_bytes(root_ / file.path);
        require(matches(file, data) && (!file.approval || file.approval->sha256 == file.sha256),
                "Hash drift in " + file.path);
        return data;
    } catch (...) {
        file.approval.reset();
        file.drifted = true;
        throw;
    }
}

void OrderFileGate::approve(std::string_view path, std::string note, std::string timestamp) {
    auto& file = find(path);
    require(file.eligible() && !timestamp.empty() && valid_text(note) && valid_text(timestamp),
            "File unavailable or invalid review metadata");
    checked_bytes(file);
    file.approval = OrderApproval{file.sha256, std::move(note), std::move(timestamp)};
}

void OrderFileGate::revoke(std::string_view path) {
    find(path).approval.reset();
}

void OrderFileGate::refresh() {
    for (auto& file : files_) {
        if (!file.approval) continue;
        try {
            checked_bytes(file);
        } catch (const std::exception&) {
            // checked_bytes invalidated the row. Continue to mark all other drift.
        }
    }
}

std::string OrderFileGate::blocker(bool complete) const {
    std::set<Category> required{Category::Copper, Category::Outline, Category::Drill};
    bool any = false;
    for (const auto& file : files_) {
        if (file.drifted) return "Hash drift in " + file.path + ". Rescan and review.";
        if (file.change == OrderChange::Removed) continue;
        if (complete && file.category == Category::Excluded &&
            fabrication(classify(file.path, file.preview).value_or(Category::Other)))
            return "Excluded fabrication file " + file.path;
        if (complete && fabrication(file.category)) {
            if (!file.approval || !file.bytes) return "Missing or unapproved " + file.path;
            required.erase(file.category);
        }
        any |= file.approval.has_value();
    }
    if (complete && !required.empty()) return std::string("Missing ") + order_category_label(*required.begin());
    return any ? "" : "Approve at least one file";
}

std::string OrderFileGate::export_approved_package(const fs::path& destination,
                                                    const OrderExportOptions& options) {
    refresh();
    const auto reason = blocker(options.require_complete_fab_set);
    require(reason.empty(), reason);
    const auto dest = local_path(destination);
    require(!dest.filename().empty() && !fs::exists(dest) && fs::is_directory(dest.parent_path()),
            "Choose a new destination under an existing directory");
    for (auto ancestor = dest.parent_path();; ancestor = ancestor.parent_path()) {
        require(!fs::equivalent(ancestor, root_), "Destination inside order directory");
        if (ancestor == ancestor.root_path()) break;
    }
    auto link = options.release_jobset_sha256;
    require(link.empty() || digest(link), "Invalid release jobset digest");
    for (const auto& file : files_) {
        if (file.path == "jobset-manifest.json" && file.change != OrderChange::Removed) {
            require(link.empty() || link == file.sha256, "Jobset digest mismatch");
            link = file.sha256;
        }
    }

    const auto body = payload(files_, link);
    std::string signature;
    if (options.sign) {
        for (unsigned char byte : options.sign(input_sha256(body))) {
            signature += hex[byte >> 4];
            signature += hex[byte & 15];
        }
    }
    const auto json = envelope(body, signature);
    const bool zip = lower(dest.extension().string()) == ".zip";
    // The host callback may have taken time or changed the filesystem.
    require(!fs::exists(local_path(dest)), "Destination already exists");
    Staging stage(dest.parent_path());
    const auto output = stage.path / "package";
    Inventory approved;
    Contents entries;
    for (auto& file : files_) {
        if (!file.approval) continue;
        auto data = checked_bytes(file);
        approved.emplace(file.path, file);
        if (zip) entries.emplace(file.path, std::move(data));
        else write_file(output / file.path, data);
    }
    if (zip) {
        entries.emplace(order_manifest_name, json);
        write_file(output, stored_zip(entries));
    } else {
        write_file(output / order_manifest_name, json);
    }
    refresh();
    auto remaining = inventory(root_);
    for (auto& file : files_) {
        if (file.change == OrderChange::Removed) continue;
        require(remaining.erase(file.path) == 1, "Staged input disappeared " + file.path);
        // Exclusions and any linked jobset must also describe the reviewed release.
        if (!file.approval && !file.drifted) checked_bytes(file);
    }
    require(remaining.empty(), "New staged files require a rescan");
    require(check_contents(output, json, approved), "Staged package differs from approval");
    require(blocker(options.require_complete_fab_set).empty() && payload(files_, link) == body,
            "Review changed during export");
    require(!fs::exists(local_path(dest)), "Destination already exists");
#ifdef __APPLE__
    require(::renamex_np(output.c_str(), dest.c_str(), RENAME_EXCL) == 0, "Cannot publish package");
#else
    fs::rename(output, dest);
#endif
    return json;
}

bool verify_approved_package(const fs::path& package, std::string_view manifest_json,
                             const ReviewVerifier& verify) {
    try {
        const auto approved = parse_manifest(manifest_json, verify);
        return check_contents(local_path(package), manifest_json, approved);
    } catch (const std::exception&) {
        return false;
    }
}

}  // namespace kr
