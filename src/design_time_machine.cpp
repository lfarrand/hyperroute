// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#include "kr/design_time_machine.hpp"

#include <algorithm>
#include <charconv>
#include <cmath>
#include <cstdio>
#include <iomanip>
#include <locale>
#include <numbers>
#include <sstream>
#include <stdexcept>
#include <utility>
#ifdef _WIN32
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#endif

namespace kr::history {
namespace {
using Node = KiCadSExpr;
using std::optional;
using std::string;
using std::to_string;
using Nm = std::int64_t;
constexpr Nm max_nm = 1'000'000'000'000;

optional<Box> unite(optional<Box> a, optional<Box> b) {
    if (!a) return b;
    if (!b) return a;
    return Box{{std::min(a->min.x, b->min.x), std::min(a->min.y, b->min.y)},
               {std::max(a->max.x, b->max.x), std::max(a->max.y, b->max.y)}};
}

Box around(Point p, Nm x, Nm y) {
    return {{p.x - x, p.y - y}, {p.x + x, p.y + y}};
}

string atom(const Node& n, std::size_t i = 1) {
    return n.size() > i && !n.items[i].is_list ? n.items[i].atom : "";
}

string field(const Node& n, const string& name) {
    auto child = n.find(name);
    return child ? atom(*child) : "";
}

Nm nm(const Node& n, std::size_t i = 1) {
    const auto value = n.number_at(i) * 1e6;
    if (!(std::abs(value) <= max_nm)) throw std::out_of_range("Design coordinate out of range");
    return std::llround(value);
}

Point point(const Node& p) {
    return {nm(p), nm(p, 2)};
}

double rotation(const Node& at) {
    return at.size() > 3 && !at.items[3].is_list
               ? std::remainder(at.number_at(3), 360.) * std::numbers::pi / 180
               : 0;
}

// Include cardinal extrema on the swept portion only. Endpoints and the
// midpoint have already been included, including the degenerate line case.
void arc_extents(Object& obj, Nm half_width) {
    auto a = obj.path[0], m = obj.path[1], b = obj.path[2];
    const double x = static_cast<double>(m.x - a.x), y = static_cast<double>(m.y - a.y),
                 u = static_cast<double>(b.x - a.x), v = static_cast<double>(b.y - a.y);
    const double det = 2 * (x * v - y * u);
    if (det == 0) return;
    const double cx = ((x * x + y * y) * v - (u * u + v * v) * y) / det;
    const double cy = ((u * u + v * v) * x - (x * x + y * y) * u) / det;
    const double radius = std::hypot(cx, cy);
    obj.arc_radius = radius;
    obj.sweep = det > 0;
    double start = std::atan2(-cy, -cx);
    auto travel = [&](double phi) {
        double d = std::remainder((phi - start) * (obj.sweep ? 1 : -1), 2 * std::numbers::pi);
        return d < 0 ? d + 2 * std::numbers::pi : d;
    };
    double span = travel(std::atan2(v - cy, u - cx));
    obj.large_arc = span > std::numbers::pi;
    for (int i = 0; i < 4; ++i) {
        if (travel(i * std::numbers::pi / 2) > span) continue;
        double px = a.x + cx + (i == 0 ? radius : i == 2 ? -radius : 0);
        double py = a.y + cy + (i == 1 ? radius : i == 3 ? -radius : 0);
        if (std::max(std::abs(px), std::abs(py)) > 10 * max_nm)
            throw std::out_of_range("Arc outside design range");
        obj.bounds = unite(obj.bounds, around({std::llround(px), std::llround(py)}, half_width, half_width));
    }
}

void geometry(Object& obj, const Node& n) {
    auto at = n.find("at");
    if (at) obj.anchor = point(*at);
    auto width = n.find("width");
    if (auto stroke = n.find("stroke")) width = stroke->find("width");
    if (n.head() == "via") width = n.find("size");
    if (width) obj.width_nm = std::abs(nm(*width));
    auto radius = (obj.width_nm + 1) / 2;
    if (obj.anchor) obj.bounds = around(*obj.anchor, radius, radius);
    for (const auto& child : n.items) {
        if (child.head() == "start" || child.head() == "mid" || child.head() == "end" ||
            child.head() == "center")
            obj.path.push_back(point(child));
        if (child.head() == "pts" || child.head() == "polygon") {
            const auto* pts = child.head() == "pts" ? &child : child.find("pts");
            if (pts)
                for (auto xy : pts->find_all("xy"))
                    obj.path.push_back(point(*xy));
        }
    }
    for (auto p : obj.path)
        obj.bounds = unite(obj.bounds, around(p, radius, radius));
    if (!obj.path.empty()) obj.anchor = obj.path.front();
    if (obj.path.size() == 3 && n.find("mid")) arc_extents(obj, radius);
    if (n.find("center") && n.find("end")) {
        const auto a = point(*n.find("center")), b = point(*n.find("end"));
        Nm r = radius + static_cast<Nm>(std::ceil(std::hypot(a.x - b.x, a.y - b.y)));
        obj.bounds = around(a, r, r);
    }
    if (!at || n.head() != "footprint") return;
    const double angle = rotation(*at), c = std::cos(angle), s = std::sin(angle);
    for (auto pad : n.find_all("pad")) {
        if (auto net = pad->find("net"))
            obj.pad_nets[atom(*pad)] = atom(*net, 2).empty() ? atom(*net) : atom(*net, 2);
        auto pos = pad->find("at"), size = pad->find("size");
        if (!pos || !size) continue;
        auto [x, y] = point(*pos);
        Point center{obj.anchor->x + std::llround(x * c + y * s),
                     obj.anchor->y + std::llround(y * c - x * s)};
        auto [w, h] = point(*size);
        double pc = std::abs(std::cos(rotation(*pos))), ps = std::abs(std::sin(rotation(*pos)));
        auto shape = atom(*pad, 3);
        Nm round = shape == "circle" || shape == "oval" ? std::min(w, h) : 0;
        obj.bounds =
            unite(obj.bounds, around(center, std::llround(((w - round) * pc + (h - round) * ps + round) / 2),
                                     std::llround(((w - round) * ps + (h - round) * pc + round) / 2)));
    }
}

// Preserve exact original bytes in Project. Ignore indentation and quoting
// differences in semantic comparisons while retaining unambiguous atom boundaries.
void record(string& out, const Node& node, const Node* skip = nullptr) {
    if (&node == skip) return;
    if (!node.is_list) {
        out += to_string(node.atom.size()) + ":" + node.atom;
        return;
    }
    out += '(';
    for (const auto& item : node.items)
        record(out, item, skip);
    out += ')';
}

void index_design(Revision& rev, const string& text, bool pcb) {
    auto root = parse_kicad_sexpr(text);
    if (root.head() != (pcb ? "kicad_pcb" : "kicad_sch")) throw std::invalid_argument("Wrong design type");
    std::map<string, string> nets;
    for (auto net : root.find_all("net"))
        nets[atom(*net)] = atom(*net, 2);
    std::map<string, int> duplicates;
    for (const auto& n : root.items) {
        const auto& kind = n.head();
        if (!n.is_list || kind == "version" || kind == "generator" || kind == "generator_version" ||
            kind == "uuid")
            continue;
        auto domain = pcb ? Domain::Pcb : Domain::Schematic;
        if (pcb && (kind == "setup" || kind == "layers" || kind == "general" || kind == "net_class" ||
                    field(n, "layer") == "Edge.Cuts"))
            domain = Domain::Setup;
        if (kind == "layers" && !rev.copper_layers) {
            for (const auto& layer : n.items)
                if (atom(layer).ends_with(".Cu")) ++rev.copper_layers;
        }
        if (kind == "setup" && n.find("stackup")) {
            std::size_t count = 0;
            for (auto layer : n.find("stackup")->find_all("layer"))
                if (atom(*layer).ends_with(".Cu")) ++count;
            if (count) rev.copper_layers = count;
        }
        Object obj{};
        obj.domain = domain;
        obj.kind = kind;
        const Node* stack = pcb && kind == "setup" ? n.find("stackup") : nullptr;
        if (stack) {
            Object layers{};
            layers.domain = Domain::Setup;
            layers.kind = "stackup";
            record(layers.record, *stack);
            rev.objects.emplace("setup/stackup", std::move(layers));
            if (n.size() == 2) continue;
        }
        record(obj.record, n, stack);
        obj.net = field(n, "net");
        if (auto it = nets.find(obj.net); it != nets.end() && !it->second.empty()) obj.net = it->second;
        if (obj.part()) {
            for (auto property : n.find_all("property"))
                if (atom(*property) == "Reference") obj.name = atom(*property, 2);
            for (auto label : n.find_all("fp_text"))
                if (atom(*label) == "reference") obj.name = atom(*label, 2);
        } else if (kind == "net" || kind == "label")
            obj.name = atom(n);
        geometry(obj, n);
        string id = field(n, "uuid");
        if (id.empty()) id = field(n, "tstamp");
        if (pcb && id.empty() && rev.bytes.object_keys.contains(n.byte_start))
            id = rev.bytes.object_keys.at(n.byte_start);
        if (id.empty()) id = obj.name;
        if (id.empty() && (!obj.path.empty() || kind == "via")) id = obj.record;
        string key = (domain == Domain::Setup ? "setup/" : pcb ? "pcb/" : "sch/") + kind + "/" + id;
        auto base = key;
        while (rev.objects.contains(key))
            key = base + "#" + to_string(++duplicates[base]);
        rev.objects.emplace(key, std::move(obj));
    }
}

string join(const std::vector<string>& parts) {
    string out;
    for (const auto& p : parts) {
        if (!out.empty()) out += " · ";
        out += p;
    }
    return out.empty() ? "No design changes" : out;
}

string amount(std::size_t n, const string& unit) {
    return to_string(n) + " " + unit + (n == 1 ? "" : "s");
}

string distance(Nm delta) {
    auto d = std::abs(delta);
    auto fraction = to_string(1'000'000 + d % 1'000'000).substr(1);
    while (fraction.size() > 1 && fraction.back() == '0')
        fraction.pop_back();
    return to_string(d / 1'000'000) + "." + fraction + " mm ";
}

string movement(const std::vector<string>& names, Point delta) {
    string out = "Moved " + names.front();
    if (names.size() > 1) {
        if (names.size() == 2) return out + " and " + names[1];
        return out + ", " + names[1] + " and " + to_string(names.size() - 2) + " more";
    }
    if (delta.x) out += " " + distance(delta.x) + (delta.x < 0 ? "left" : "right");
    if (delta.y) out += " " + distance(delta.y) + (delta.y < 0 ? "up" : "down");
    return out + " · 1 moved";
}

const Revision& empty_revision() {
    static const Revision empty(Project{});
    return empty;
}
} // namespace

Project Project::capture(const GuiSnapshot& snap, optional<string> sch) {
    if (!snap.design) throw std::invalid_argument("Missing document");
    const auto& d = *snap.design;
    return {d.board, std::move(sch), d.project, d.rules, d.object_keys};
}

bool Object::part() const {
    return kind == "footprint" || kind == "symbol";
}

Revision::Revision(Project project) : bytes(std::move(project)) {
    if (bytes.board) index_design(*this, *bytes.board, true);
    if (bytes.schematic) index_design(*this, *bytes.schematic, false);
    for (auto& [key, data] : {std::pair{"project", &bytes.project}, std::pair{"rules", &bytes.rules}}) {
        if (!*data) continue;
        Object obj{};
        obj.kind = key;
        obj.domain = Domain::Setup;
        obj.record = **data;
        objects.emplace(key, std::move(obj));
    }
}

optional<Box> Diff::zoom_to_change(Nm padding, Domain domain) const {
    if (padding < 0 || padding > max_nm) throw std::invalid_argument("Invalid zoom padding");
    optional<Box> box;
    for (const auto& o : overlays)
        if (domain == Domain::All || o.domain == domain) box = unite(box, o.bounds);
    if (!box) return {};
    return Box{{box->min.x - padding, box->min.y - padding}, {box->max.x + padding, box->max.y + padding}};
}

Diff compare(const Revision& a, const Revision& b, const Attribution& by, Domain filter, bool include_setup) {
    Diff diff;
    diff.cursor_label = by.actor == Actor::LocalAI ? "Local AI" : "You";
    diff.cursor = by.cursor;
    std::vector<string> moved, phrases;
    Point delta;
    std::size_t added = 0, removed = 0, segments = 0;
    std::set<string> nets, updates;
    auto left = a.objects.begin(), right = b.objects.begin();
    while (left != a.objects.end() || right != b.objects.end()) {
        const string& key =
            right == b.objects.end() || (left != a.objects.end() && left->first < right->first)
                ? left->first
                : right->first;
        const Object* old = left != a.objects.end() && left->first == key ? &(left++)->second : nullptr;
        const Object* now = right != b.objects.end() && right->first == key ? &(right++)->second : nullptr;
        const auto& obj = now ? *now : *old;
        if (filter != Domain::All && filter != obj.domain && !(include_setup && obj.domain == Domain::Setup)) continue;
        if (old && now && old->record == now->record && old->net == now->net) continue;
        const bool moves =
            old && now && obj.part() && old->anchor && now->anchor && old->anchor != now->anchor;
        auto change = !old ? Change::Added : !now ? Change::Removed : moves ? Change::Moved : Change::Updated;
        auto color = !old ? "#16803c" : !now ? "#dc2626" : moves ? "#2563eb" : "#b45309";
        auto before = old ? old->bounds : optional<Box>{}, after = now ? now->bounds : optional<Box>{};
        diff.overlays.push_back({change, obj.domain, key, color, old ? old->anchor : std::nullopt,
                                 now ? now->anchor : std::nullopt, before, after, unite(before, after)});
        diff.domains.insert(obj.domain);
        if (!diff.cursor) diff.cursor = obj.anchor;
        if (old && now && old->pad_nets != now->pad_nets) updates.insert("Updated netlist");
        if (moves) {
            moved.push_back(obj.name.empty() ? key : obj.name);
            delta = {now->anchor->x - old->anchor->x, now->anchor->y - old->anchor->y};
        } else if (obj.part() && !old)
            ++added;
        else if (obj.part() && !now)
            ++removed;
        else if (!old && obj.kind == "segment") {
            ++segments;
            if (!obj.net.empty()) nets.insert(obj.net);
        } else if (obj.kind == "layers" || obj.kind == "stackup" || obj.kind == "general")
            updates.insert("Updated " + (b.copper_layers ? to_string(b.copper_layers) + "-layer " : "") +
                           "stackup");
        else if (obj.kind == "rules" || obj.kind == "project" || obj.kind == "setup" ||
                 obj.kind == "net_class")
            updates.insert("Updated design rules");
        else if (obj.domain == Domain::Setup)
            updates.insert("Updated board outline");
        else if (obj.kind == "net" || (old && now && old->net != now->net))
            updates.insert("Updated netlist");
        else if (obj.domain == Domain::Schematic)
            updates.insert("Updated schematic " + obj.kind);
        else
            updates.insert(string(!now ? "Removed " : !old ? "Added " : "Updated ") + obj.kind);
    }
    if (!moved.empty()) phrases.push_back(movement(moved, delta));
    if (added) phrases.push_back("Added " + amount(added, "part"));
    if (removed) phrases.push_back("Removed " + amount(removed, "part"));
    if (!nets.empty()) phrases.push_back("Routed " + amount(nets.size(), "net"));
    if (segments) phrases.push_back(amount(segments, "segment") + " added");
    phrases.insert(phrases.end(), updates.begin(), updates.end());
    diff.summary = join(phrases);
    return diff;
}

namespace {
// Quote each argument independently. Git sees only fixed plumbing commands,
// verified object IDs and literal paths. No checkout, filters or lazy fetch.
string quote(const string& arg) {
    if (arg.find('\0') != string::npos) throw std::invalid_argument("Invalid Git argument");
#ifdef _WIN32
    // Standard Windows CommandLineToArgvW quoting for CreateProcessA (no cmd.exe).
    string out = "\"";
    std::size_t slashes = 0;
    for (char c : arg) {
        if (c == '\\') {
            ++slashes;
        } else if (c == '"') {
            out.append(slashes * 2 + 1, '\\');
            out += '"';
            slashes = 0;
        } else {
            out.append(slashes, '\\');
            slashes = 0;
            out += c;
        }
    }
    out.append(slashes * 2, '\\');
    out += '"';
    return out;
#else
    string out = "'";
    for (char c : arg) {
        if (c == '\'')
            out += "'\\''";
        else
            out += c;
    }
    return out + "'";
#endif
}

string git(const LocalGit& repo, std::initializer_list<string> args) {
#ifdef _WIN32
    string cmd = "git --no-pager --literal-pathspecs --no-replace-objects -c core.fsmonitor=false "
                 "-c protocol.allow=never -C " +
                 quote(repo.repository.string());
    for (const auto& arg : args) cmd += " " + quote(arg);
    SECURITY_ATTRIBUTES sa{sizeof(SECURITY_ATTRIBUTES), nullptr, TRUE};
    HANDLE read_pipe = nullptr, write_pipe = nullptr;
    if (!CreatePipe(&read_pipe, &write_pipe, &sa, 0)) throw std::runtime_error("Cannot create Git pipe");
    SetHandleInformation(read_pipe, HANDLE_FLAG_INHERIT, 0);
    HANDLE nul_in = CreateFileA("NUL", GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE, &sa, OPEN_EXISTING,
                                FILE_ATTRIBUTE_NORMAL, nullptr);
    STARTUPINFOA si{};
    si.cb = sizeof(si);
    si.dwFlags = STARTF_USESTDHANDLES;
    si.hStdInput = nul_in != INVALID_HANDLE_VALUE ? nul_in : GetStdHandle(STD_INPUT_HANDLE);
    si.hStdOutput = write_pipe;
    si.hStdError = nul_in != INVALID_HANDLE_VALUE ? nul_in : GetStdHandle(STD_ERROR_HANDLE);
    // Build minimal clean environment preserving PATH/SystemRoot/TEMP/TMP and disabling lazy fetch/protocols.
    string env_block;
    auto add_env = [&](const char* key, const char* val) {
        env_block += key;
        env_block += '=';
        env_block += val;
        env_block.push_back('\0');
    };
    auto copy_env = [&](const char* key) {
        DWORD need = GetEnvironmentVariableA(key, nullptr, 0);
        if (need > 1) {
            string val(need - 1, '\0');
            if (GetEnvironmentVariableA(key, val.data(), need) == need - 1) add_env(key, val.c_str());
        }
    };
    copy_env("PATH");
    copy_env("SystemRoot");
    copy_env("TEMP");
    copy_env("TMP");
    add_env("GIT_NO_LAZY_FETCH", "1");
    add_env("GIT_ALLOW_PROTOCOL", "");
    add_env("GIT_CONFIG_NOSYSTEM", "1");
    add_env("GIT_CONFIG_GLOBAL", "NUL");
    env_block.push_back('\0');
    PROCESS_INFORMATION pi{};
    std::vector<char> cmd_buf(cmd.begin(), cmd.end());
    cmd_buf.push_back('\0');
    const BOOL ok = CreateProcessA(nullptr, cmd_buf.data(), nullptr, nullptr, TRUE, CREATE_NO_WINDOW,
                                   env_block.data(), nullptr, &si, &pi);
    CloseHandle(write_pipe);
    if (nul_in != INVALID_HANDLE_VALUE) CloseHandle(nul_in);
    if (!ok) {
        CloseHandle(read_pipe);
        throw std::runtime_error("Cannot start local Git");
    }
    string data;
    char buffer[16384];
    DWORD got = 0;
    bool too_large = false;
    while (ReadFile(read_pipe, buffer, sizeof buffer, &got, nullptr) && got > 0) {
        if (data.size() + got > (128u << 20)) {
            too_large = true;
            break;
        }
        data.append(buffer, got);
    }
    CloseHandle(read_pipe);
    if (too_large) TerminateProcess(pi.hProcess, 1);
    WaitForSingleObject(pi.hProcess, INFINITE);
    DWORD exit_code = 1;
    GetExitCodeProcess(pi.hProcess, &exit_code);
    CloseHandle(pi.hThread);
    CloseHandle(pi.hProcess);
    if (too_large) throw std::length_error("History blob too large");
    if (exit_code != 0) throw std::runtime_error("Local Git read failed");
    return data;
#else
    string cmd = "env -i PATH=\"$PATH\" GIT_ALLOW_PROTOCOL= GIT_NO_LAZY_FETCH=1 GIT_CONFIG_NOSYSTEM=1 "
                 "GIT_CONFIG_GLOBAL=/dev/null git ";
    cmd += "--no-pager --literal-pathspecs --no-replace-objects -c core.fsmonitor=false "
           "-c protocol.allow=never -C " +
           quote(repo.repository.string());
    for (const auto& arg : args)
        cmd += " " + quote(arg);
    auto close = pclose;
    FILE* file = popen(cmd.c_str(), "r");
    if (!file) throw std::runtime_error("Cannot start local Git");
    std::unique_ptr<FILE, decltype(close)> stream(file, close);
    string data;
    char buffer[16384];
    while (auto n = std::fread(buffer, 1, sizeof buffer, file)) {
        if (data.size() + n > (128u << 20)) throw std::length_error("History blob too large");
        data.append(buffer, n);
    }
    if (std::ferror(file) || close(stream.release()) != 0) throw std::runtime_error("Local Git read failed");
    return data;
#endif
}

string resolve(const LocalGit& git_dir, const string& ref) {
    auto hash = git(git_dir, {"rev-parse", "--verify", "--quiet", "--end-of-options", ref + "^{commit}"});
    while (!hash.empty() && (hash.back() == '\n' || hash.back() == '\r')) hash.pop_back();
    return hash;
}

Version read_commit(const LocalGit& repo, const string& hash) {
    auto path = std::filesystem::path(repo.stem);
    if (path.filename().empty() || path.filename() == "." || path.is_absolute() ||
        path.lexically_normal() != path || repo.stem.find_first_of("\\:") != string::npos ||
        std::find(path.begin(), path.end(), "..") != path.end())
        throw std::invalid_argument("Expected a repository-relative project stem");
    std::map<string, optional<string>> files;
    for (auto suffix : {".kicad_pcb", ".kicad_sch", ".kicad_pro", ".kicad_dru"})
        files[repo.stem + suffix] = {};
    auto tree = git(repo, {"ls-tree", "-z", hash, "--", repo.stem + ".kicad_pcb", repo.stem + ".kicad_sch",
                           repo.stem + ".kicad_pro", repo.stem + ".kicad_dru"});
    std::istringstream rows(tree);
    for (string row; std::getline(rows, row, '\0');) {
        if (!row.starts_with("100644 blob ") && !row.starts_with("100755 blob "))
            throw std::runtime_error("History requires regular files");
        auto tab = row.find('\t');
        files.at(row.substr(tab + 1)) =
            git(repo, {"cat-file", "blob", row.substr(12, tab - 12)});
    }
    Project p{std::move(files[repo.stem + ".kicad_pcb"]),
              std::move(files[repo.stem + ".kicad_sch"]),
              std::move(files[repo.stem + ".kicad_pro"]),
              std::move(files[repo.stem + ".kicad_dru"]),
              {}};
    Attribution by;
    std::istringstream info(git(repo, {"show", "-s", "--no-show-signature", "--format=%an%n%B", hash}));
    std::getline(info, by.author);
    if (!by.author.empty() && by.author.back() == '\r') by.author.pop_back();
    if (by.author == "Local AI" || by.author == "Autorouter") by.actor = Actor::LocalAI;
    for (string line; std::getline(info, line);) {
        if (!line.empty() && line.back() == '\r') line.pop_back();
        if (line == "Actor: LocalAI" || line == "Actor: Autorouter") by.actor = Actor::LocalAI;
        if (line.starts_with("Turn: ")) by.turn = line.substr(6);
        auto read_count = [&](std::string_view prefix, auto& value) {
            if (!line.starts_with(prefix)) return;
            std::uint64_t number = 0;
            const auto end = line.data() + line.size();
            auto parsed = std::from_chars(line.data() + prefix.size(), end, number);
            if (parsed.ec == std::errc{} && parsed.ptr == end) value = number;
        };
        read_count("Edits: ", by.edits);
        read_count("Elapsed-ms: ", by.elapsed_ms);
    }
    return {std::make_shared<Revision>(std::move(p)), std::move(by), Event::Git, hash};
}
} // namespace

Version LocalGit::read(const string& ref) const {
    return read_commit(*this, resolve(*this, ref));
}

std::vector<Version> LocalGit::first_parent(const string& ref, std::size_t limit) const {
    if (!limit || limit > 10000) throw std::invalid_argument("Invalid history limit");
    std::istringstream rows(
        git(*this, {"rev-list", "--first-parent", "--max-count=" + to_string(limit), resolve(*this, ref)}));
    std::vector<Version> versions;
    for (string hash; std::getline(rows, hash);) {
        if (!hash.empty() && hash.back() == '\r') hash.pop_back();
        if (!hash.empty()) versions.push_back(read_commit(*this, hash));
    }
    std::reverse(versions.begin(), versions.end());
    return versions;
}

Timeline::Timeline(std::vector<Version> entries) : log_(std::move(entries)) {
    if (log_.empty()) throw std::invalid_argument("Missing live revision");
    for (const auto& entry : log_)
        if (!entry.snapshot) throw std::invalid_argument("Missing snapshot");
}

TimeMachine::TimeMachine(inspect::ProjectLock& lock, std::vector<Version> versions)
    : Timeline(std::move(versions)), lock_(lock) {
    for (std::size_t i = 0; i < log_.size(); ++i) {
        const auto& entry = log_[i];
        if (i == 0 || entry.event == Event::Git) continue;
        auto previous = log_[i - 1].snapshot;
        if (entry.event == Event::Undo || entry.event == Event::Redo) {
            auto& src = entry.event == Event::Undo ? undo_ : redo_;
            if (src.empty() || src.back()->bytes != entry.snapshot->bytes)
                throw std::invalid_argument("Inconsistent local history");
            src.pop_back();
        } else
            redo_.clear();
        (entry.event == Event::Undo ? redo_ : undo_).push_back(previous);
    }
}

Diff Timeline::step(std::size_t dot, Domain domain) const {
    const auto& v = version(dot);
    return compare(dot ? *version(dot - 1).snapshot : empty_revision(), *v.snapshot, v.by, domain);
}

Diff Timeline::changes(Domain domain) const {
    return step(selected_.value_or(head()), domain);
}

std::vector<std::size_t> Timeline::versions(Filter f) const {
    std::vector<std::size_t> out;
    for (std::size_t i = 0; i < log_.size(); ++i) {
        const auto& v = log_[i];
        if (f.actor != Actor::Everyone && v.by.actor != f.actor) continue;
        if (!f.include_undo_redo && (v.event == Event::Undo || v.event == Event::Redo)) continue;
        if (f.domain == Domain::All || !step(i, f.domain).overlays.empty()) out.push_back(i);
    }
    return out;
}

std::vector<Card> Timeline::timeline(Filter f) const {
    std::vector<Card> cards;
    for (auto dot : versions(f)) {
        const auto& by = version(dot).by;
        if (!cards.empty() && !by.turn.empty() && cards.back().by.turn == by.turn &&
            cards.back().by.actor == by.actor && cards.back().by.author == by.author &&
            cards.back().dots.back() + 1 == dot) {
            auto& card = cards.back();
            card.by.elapsed_ms += by.elapsed_ms;
            card.by.edits += by.edits;
            card.dots.push_back(dot);
            card.by.cursor = by.cursor;
        } else
            cards.push_back({by, {dot}, {}});
    }
    for (auto& card : cards) {
        auto start = card.dots.front();
        card.summary = compare(start ? *version(start - 1).snapshot : empty_revision(),
                               *version(card.dots.back()).snapshot, card.by, f.domain)
                           .summary;
    }
    return cards;
}

void Timeline::scrub(std::size_t dot) {
    version(dot);
    if (dot == head())
        back_to_now();
    else
        selected_ = dot;
}

inspect::Decision TimeMachine::apply(Event event, inspect::Action action, Version next) {
    using namespace inspect;
    if (earlier_version() && event != Event::Restore) return {Source::Gui, action, Code::ReadOnlyLocked};
    return lock_.mutate(Source::Gui, action, [&] {
        auto& dest = event == Event::Undo ? redo_ : undo_;
        auto& src = event == Event::Undo ? undo_ : redo_;
        if (event == Event::Undo || event == Event::Redo) {
            if (src.empty()) throw std::logic_error("History stack is empty");
            next.snapshot = src.back();
        }
        next.event = event;
        // Allocate before publishing either history change.
        if (dest.size() == dest.capacity()) dest.reserve(2 * dest.size() + 1);
        auto previous = log_.back().snapshot;
        log_.push_back(std::move(next));
        dest.push_back(std::move(previous));
        if (event == Event::Undo || event == Event::Redo)
            src.pop_back();
        else
            redo_.clear();
        back_to_now();
    });
}

inspect::Decision TimeMachine::checkpoint(Project bytes, Attribution by) {
    if (earlier_version() || lock_.view_only())
        return {inspect::Source::Gui, inspect::Action::Edit, inspect::Code::ReadOnlyLocked};
    return apply(Event::Edit, inspect::Action::Edit,
                 {std::make_shared<Revision>(std::move(bytes)), std::move(by), Event::Edit, {}});
}

inspect::Decision TimeMachine::restore() {
    if (!earlier_version()) throw std::logic_error("Select an earlier version first");
    return apply(Event::Restore, inspect::Action::Restore, {view().snapshot, {}, Event::Restore, {}});
}

inspect::Decision TimeMachine::undo() {
    return apply(Event::Undo, inspect::Action::Undo, {});
}
inspect::Decision TimeMachine::redo() {
    return apply(Event::Redo, inspect::Action::Redo, {});
}

namespace {
string escape(const string& input) {
    string out;
    for (char ch : input) {
        switch (ch) {
        case '<':
            out += "&lt;";
            break;
        case '>':
            out += "&gt;";
            break;
        case '&':
            out += "&amp;";
            break;
        case ':':
            out += "&#58;";
            break;
        default:
            out += ch;
        }
    }
    return out;
}

string view_box(Box b, Nm margin) {
    return to_string(b.min.x - margin) + " " + to_string(b.min.y - margin) + " " +
           to_string(b.max.x - b.min.x + 2 * margin) + " " + to_string(b.max.y - b.min.y + 2 * margin);
}

void rectangle(std::ostream& os, Box b, const string& color, Nm pad) {
    os << "<rect x='" << b.min.x - pad << "' y='" << b.min.y - pad << "' width='"
       << b.max.x - b.min.x + 2 * pad << "' height='" << b.max.y - b.min.y + 2 * pad << "' stroke='" << color
       << "' fill='none' vector-effect='non-scaling-stroke' stroke-width='2'/>";
}

const Revision& checked(const Version& v) {
    if (!v.snapshot) throw std::invalid_argument("Missing review snapshot");
    return *v.snapshot;
}
} // namespace

Review::Review(Version before, Version after, Domain lane)
    : panes{std::move(before), std::move(after)}, domain(lane),
      diff(compare(checked(panes[0]), checked(panes[1]), panes[1].by, lane, lane == Domain::Pcb)) {
    if (lane != Domain::Pcb && lane != Domain::Schematic)
        throw std::invalid_argument("Select PCB or schematic for visual review");
}

std::array<std::size_t, 2> Review::part_counts() const {
    std::array<std::size_t, 2> counts{};
    for (std::size_t i = 0; i < 2; ++i)
        for (const auto& [key, obj] : panes[i].snapshot->objects)
            if (obj.domain == domain && obj.part()) ++counts[i];
    return counts;
}

string Review::html() const {
    auto visible = [&](const Object& obj) {
        return obj.domain == domain || (domain == Domain::Pcb && obj.domain == Domain::Setup);
    };
    optional<Box> extent;
    for (const auto& pane : panes)
        for (const auto& [key, obj] : pane.snapshot->objects)
            if (visible(obj)) extent = unite(extent, obj.bounds);
    string home = view_box(extent.value_or(Box{}), 2'000'000);
    std::ostringstream os;
    os.imbue(std::locale::classic());
    os << R"HTML(<!doctype html><meta charset="utf-8">
<meta http-equiv="Content-Security-Policy" content="default-src 'none'; style-src 'unsafe-inline'; script-src 'unsafe-inline'">
<title>Design review</title>
<style>
body{font:16px system-ui;background:#f5f7fa;color:#223047;margin:3vw}
main{display:flex;gap:1em}section{width:50%;min-width:0}
svg{background:white;width:100%;height:55vh;touch-action:none;cursor:grab}
button{background:white;border:1px solid #bcc7da;border-radius:5px;padding:.5em;margin:.25em;cursor:pointer}
button:focus{outline:2px solid #2563eb}li{overflow-wrap:anywhere}
</style><h1>)HTML"
       << (domain == Domain::Pcb ? "PCB" : "Schematic") << " review</h1><p>" << escape(diff.summary)
       << "</p><main>";
    auto counts = part_counts();
    for (std::size_t i = 0; i < 2; ++i) {
        os << "<section><h2>" << (i ? "After" : "Before") << ": " << amount(counts[i], "part")
           << "</h2><svg viewBox='" << home << "'>";
        for (const auto& [key, obj] : panes[i].snapshot->objects) {
            if (!visible(obj) || !obj.bounds) continue;
            os << "<g><title>" << escape(obj.name + " " + obj.net) << "</title>";
            if (obj.kind.ends_with("_circle") && obj.path.size() == 2) {
                auto a = obj.path.front(), b = obj.path.back();
                os << "<circle fill='none' stroke='#7b879b' stroke-width='"
                   << std::max<Nm>(obj.width_nm, 50000) << "' cx='" << a.x << "' cy='" << a.y << "' r='"
                   << std::hypot(a.x - b.x, a.y - b.y) << "'/>";
            } else if (obj.kind.ends_with("_rect") && obj.path.size() == 2) {
                rectangle(os, *obj.bounds, "#789", 0);
            } else if (obj.kind == "via" && obj.anchor) {
                os << "<circle fill='#789' cx='" << obj.anchor->x << "' cy='" << obj.anchor->y << "' r='"
                   << obj.width_nm / 2 << "'/>";
            } else if (obj.arc_radius > 0) {
                auto start = obj.path.front(), end = obj.path.back();
                os << std::setprecision(17) << "<path fill='none' stroke='#7b879b' stroke-width='"
                   << std::max<Nm>(obj.width_nm, 50000) << "' d='M " << start.x << " " << start.y << " A "
                   << obj.arc_radius << " " << obj.arc_radius << " 0 " << obj.large_arc << " " << obj.sweep
                   << " " << end.x << " " << end.y << "'/>";
            } else if (!obj.path.empty()) {
                os << "<polyline fill='none' stroke='#7b879b' stroke-width='"
                   << std::max<Nm>(obj.width_nm, 50000) << "' points='";
                for (auto p : obj.path)
                    os << p.x << "," << p.y << " ";
                os << "'/>";
            } else {
                rectangle(os, *obj.bounds, "#789", 100000);
                os << "<text x='" << obj.bounds->min.x << "' y='" << obj.bounds->min.y
                   << "' font-size='650000'>" << escape(obj.name) << "</text>";
            }
            os << "</g>";
        }
        for (const auto& o : diff.overlays) {
            if (!o.bounds) continue;
            rectangle(os, *o.bounds, o.color, 200000);
            if (o.change == Change::Moved)
                os << "<line stroke='" << o.color
                   << "' vector-effect='non-scaling-stroke' stroke-dasharray='4 2' x1='" << o.from->x
                   << "' y1='" << o.from->y << "' x2='" << o.to->x << "' y2='" << o.to->y << "'/>";
        }
        os << "</svg></section>";
    }
    os << "</main><p>Drag either pane to pan. Scroll to zoom both.</p><button data-box='" << home
       << "'>Fit all</button>";
    for (const auto& o : diff.overlays) {
        if (!o.bounds) continue;
        const auto& obj = (o.after ? panes[1] : panes[0]).snapshot->objects.at(o.key);
        os << "<button style='color:" << o.color << "' data-box='" << view_box(*o.bounds, 1'000'000) << "'>"
           << escape(obj.name.empty() ? obj.kind : obj.name) << "</button>";
    }
    os << "<h2>Review comments</h2><ul>";
    for (const auto& c : comments)
        os << "<li>" << escape(c.key) << " · " << escape(c.text) << "</li>";
    os << R"HTML(</ul><script>
const panes=document.querySelectorAll('svg');
const sync=box=>panes.forEach(p=>p.setAttribute('viewBox',box));
document.querySelectorAll('button').forEach(b=>b.onclick=()=>sync(b.dataset.box));
for(const p of panes){
 const world=e=>new DOMPoint(e.clientX,e.clientY).matrixTransform(p.getScreenCTM().inverse());
 let grip;
 p.onpointerdown=e=>{p.setPointerCapture(e.pointerId);grip=world(e)};
 p.onlostpointercapture=()=>grip=null;
 p.onpointermove=e=>{
  if(!grip)return;
  const q=world(e),b=p.viewBox.baseVal;
  sync([b.x+grip.x-q.x,b.y+grip.y-q.y,b.width,b.height].join(' '));
 };
 p.onwheel=e=>{
  e.preventDefault();
  const q=world(e),b=p.viewBox.baseVal,f=e.deltaY>0?1.2:1/1.2;
  if(b.width*f>=1&&b.width*f<1e14)
   sync([q.x+(b.x-q.x)*f,q.y+(b.y-q.y)*f,b.width*f,b.height*f].join(' '));
 };
}
</script>)HTML";
    return os.str();
}
} // namespace kr::history
