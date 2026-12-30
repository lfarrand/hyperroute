// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#include "kr/gui_multiboard_systems_page.hpp"

#include "kr/assembly_variant.hpp"
#include "kr/input_sha256.hpp"
#include "kr/multiboard.hpp"
#include "mech_geometry.hpp"
#include "rule_json.hpp"

#include <algorithm>
#include <cmath>
#include <fstream>
#include <iomanip>
#include <locale>
#include <sstream>
#include <stdexcept>
#include <utility>

#ifdef KR_HAS_IMGUI
#include <imgui.h>
#include <misc/cpp/imgui_stdlib.h>
#endif

namespace kr {
namespace {
namespace fs = std::filesystem;
namespace eco = multiboard_eco;
using Page = GuiMultiboardSystemsPage;
using Json = detail::JsonValue;
using Kind = Json::Kind;
using rule_json::get;
using rule_json::text;
using namespace mech;

void require(bool condition, const std::string& reason) {
    if (!condition) throw std::invalid_argument(reason);
}

// Resolve each existing component, including symlinks before a missing leaf.
// A dangling link is an invalid path, never a missing revision.
fs::path confined(const fs::path& root, const fs::path& relative) {
    require(!relative.empty() && !relative.has_root_path(), "Expected a relative project path");
    require(fs::canonical(root) == root, "Manifest directory changed");
    auto path = root;
    for (const auto& part : relative) {
        require(part != "..", "Parent traversal in project path");
        path /= part;
        if (fs::is_symlink(fs::symlink_status(path))) {
            path = fs::canonical(path);
            auto tail = path.lexically_relative(root);
            require(!tail.empty() && *tail.begin() != "..", "Project link escapes the manifest directory");
        }
    }
    return path;
}

std::optional<std::string> read(const fs::path& file) {
    if (!fs::exists(file)) return {};
    require(fs::is_regular_file(file), "Expected a regular project file");
    std::ifstream in(file, std::ios::binary);
    in.exceptions(std::ios::badbit);
    require(in.is_open(), "Cannot open project file");
    return std::string(std::istreambuf_iterator<char>(in), {});
}

const Json& field(const Json& j, std::string_view key) {
    return j.obj_val.at(std::string(key));
}

double number(const Json& j, const std::string& key) {
    return get(j, key, Kind::Number).num_val;
}

Json string_value(const std::string& value) {
    Json j;
    j.kind = Kind::String;
    j.str_val = value;
    return j;
}

// Preserve integer tokens (schema and face indices) and round-trip pose doubles.
void write_json(std::ostream& out, const Json& j) {
    bool first = true;
    switch (j.kind) {
    case Kind::Object:
        out << '{';
        for (const auto& [key, value] : j.obj_val) {
            if (!first) out << ',';
            first = false;
            write_json(out, string_value(key));
            out << ':';
            write_json(out, value);
        }
        out << '}';
        break;
    case Kind::Array:
        out << '[';
        for (const auto& item : j.arr_val) {
            if (!first) out << ',';
            first = false;
            write_json(out, item);
        }
        out << ']';
        break;
    case Kind::String:
        out << '"';
        for (unsigned char c : j.str_val) {
            if (c < 32)
                out << "\\u00" << std::hex << std::setw(2) << std::setfill('0') << int(c) << std::dec;
            else {
                if (c == '"' || c == '\\') out << '\\';
                out << c;
            }
        }
        out << '"';
        break;
    case Kind::Number:
        if (j.is_int)
            out << j.int_val;
        else
            out << j.num_val;
        break;
    case Kind::Bool:
        out << (j.bool_val ? "true" : "false");
        break;
    case Kind::Null:
        out << "null";
        break;
    }
}

std::string audit(const Json& j) {
    std::ostringstream out;
    out.imbue(std::locale::classic());
    out << std::setprecision(17);
    write_json(out, j);
    return audit_multiboard(out.str());
}

Json parse(std::string_view bytes) {
    Json result;
    std::string error;
    if (!detail::StrictJsonParser(bytes).parse(result, error)) throw std::invalid_argument(error);
    return result;
}

V point(const Json& j) {
    return {j.arr_val.at(0).num_val, j.arr_val.at(1).num_val, j.arr_val.at(2).num_val};
}

Json transform_json(const AssemblyTransform& t) {
    Json result;
    result.kind = Kind::Array;
    for (auto p : {t.origin, t.x, t.y, t.z}) {
        auto& row = result.arr_val.emplace_back();
        row.kind = Kind::Array;
        for (double v : {p.x, p.y, p.z}) {
            auto& n = row.arr_val.emplace_back();
            n.kind = Kind::Number;
            n.num_val = v;
        }
    }
    return result;
}

AssemblyTransform compose(const AssemblyTransform& a, const AssemblyTransform& b) {
    auto rotate = [&](V p) { return a.x * p.x + a.y * p.y + a.z * p.z; };
    return {a.apply(b.origin), rotate(b.x), rotate(b.y), rotate(b.z)};
}

// The native report omits world frames. Follow its sorted seat propagation,
// then require the fixed frames to reproduce the complete report byte for byte.
AssemblyTransform seated(const AssemblyTransform& parent, const Json& from, const Json& to, double seat) {
    auto frame = [](const Json& end) {
        const V x = point(field(end, "key")), z = point(field(end, "axis"));
        return AssemblyTransform{point(field(end, "origin")), x, cross(z, x), z};
    };
    const auto b = frame(to);
    const AssemblyTransform inverse{
        b.inverse({}), {b.x.x, b.y.x, b.z.x}, {b.x.y, b.y.y, b.z.y}, {b.x.z, b.y.z, b.z.z}};
    const AssemblyTransform join{{0, 0, -seat}, {1, 0, 0}, {0, -1, 0}, {0, 0, -1}};
    return compose(compose(compose(parent, frame(from)), join), inverse);
}

std::map<std::string, AssemblyTransform> locate(Json& resolved, const std::string& report) {
    auto& boards = resolved.obj_val.at("boards").obj_val;
    std::map<std::string, AssemblyTransform> poses;
    for (const auto& [id, board] : boards) {
        if (!board.obj_val.contains("transform")) continue;
        const auto& rows = field(board, "transform").arr_val;
        poses[id] = {point(rows[0]), point(rows[1]), point(rows[2]), point(rows[3])};
    }
    while (poses.size() < boards.size()) {
        const auto count = poses.size();
        for (const auto& [id, mate] : field(resolved, "mates").obj_val) {
            const auto& interval = field(mate, "engagement_mm").arr_val;
            double seat = interval[0].num_val;
            if (mate.obj_val.contains("seat_mm"))
                seat = number(mate, "seat_mm");
            else if (seat != interval[1].num_val)
                continue;
            auto* a = &field(mate, "a");
            auto* b = &field(mate, "b");
            if (!poses.contains(text(*a, "board"))) std::swap(a, b);
            if (poses.contains(text(*a, "board")) && !poses.contains(text(*b, "board")))
                poses[text(*b, "board")] = seated(poses.at(text(*a, "board")), *a, *b, seat);
        }
        require(count < poses.size(), "Unresolved mate frame");
    }
    for (const auto& [id, pose] : poses) boards.at(id).obj_val["transform"] = transform_json(pose);
    require(audit(resolved) == report, "Preview transforms disagree with the mate audit");
    return poses;
}

MechBody body(const Json& piece) {
    MechBody result;
    if (piece.obj_val.contains("min")) {
        const V a = point(field(piece, "min")), b = point(field(piece, "max"));
        for (double z : {a.z, b.z})
            for (double y : {a.y, b.y})
                for (double x : {a.x, b.x}) result.vertices.push_back({x, y, z});
        result.faces = {{0, 2, 3, 1}, {4, 5, 7, 6}, {0, 1, 5, 4}, {2, 6, 7, 3}, {0, 4, 6, 2}, {1, 3, 7, 5}};
    } else {
        for (const auto& vertex : field(piece, "vertices").arr_val) result.vertices.push_back(point(vertex));
        for (const auto& face : field(piece, "faces").arr_val) {
            auto& indices = result.faces.emplace_back();
            for (const auto& i : face.arr_val) indices.push_back(static_cast<std::size_t>(i.int_val));
        }
    }
    return result;
}

std::string path(const eco::Port& port) {
    return port.board_id + "." + port.connector;
}

std::string piece_path(const std::string& instance, std::size_t index) {
    return instance + "." + std::to_string(index);
}

struct Pin {
    Page::Contact contact;
    std::optional<double> minimum, maximum, low, high;
};

Pin read_pin(const Json& spec, const Json& rails) {
    rule_json::fields(spec, {"pad", "role", "rail", "min_v", "max_v", "low_v", "high_v"});
    Pin pin;
    auto& c = pin.contact;
    c.role = spec.obj_val.contains("role") ? text(spec, "role") : "unknown";
    if (c.role == "supply") {
        c.rail = text(spec, "rail");
        c.voltage = number(rails, c.rail);
    } else {
        require(!spec.obj_val.contains("rail"), "Only supplies can specify rails");
        if (c.role == "ground")
            c.voltage = 0;
        else
            require(c.role == "input" || c.role == "output" || c.role == "passive" || c.role == "unknown",
                    "Unknown pin role");
    }
    auto limit = [&](const char* key) -> std::optional<double> {
        if (spec.obj_val.contains(key)) return number(spec, key);
        return {};
    };
    pin.minimum = limit("min_v");
    pin.maximum = limit("max_v");
    pin.low = limit("low_v");
    pin.high = limit("high_v");
    require((!pin.minimum || !pin.maximum || *pin.minimum <= *pin.maximum) &&
                (!pin.low || !pin.high || *pin.low <= *pin.high) &&
                (!(pin.low || pin.high) || c.role == "input" || c.role == "output"),
            "Invalid pin voltage limits");
    return pin;
}

bool incompatible(const Pin& source, const Pin& target) {
    auto outside = [&](std::optional<double> v) {
        return v && ((target.minimum && *v < *target.minimum) || (target.maximum && *v > *target.maximum));
    };
    if (source.contact.role != "output") return outside(source.contact.voltage);
    return outside(source.low) || outside(source.high) ||
           (target.contact.role == "input" && ((source.high && target.high && *source.high < *target.high) ||
                                               (source.low && target.low && *source.low > *target.low)));
}
} // namespace

struct MultiboardPageLoader {
    Page& page;
    Json resolved, rails;
    using Pads = std::map<std::string, std::string>;
    std::map<std::string, Pads> fitted;
    std::map<std::string, Json> aliases;
    std::map<std::string, Pin> pins;

    explicit MultiboardPageLoader(Page& workspace) : page(workspace) {}

    std::optional<std::string> input(const fs::path& relative) {
        auto bytes = read(confined(page.directory_, relative));
        auto digest = bytes ? input_sha256(*bytes) : "";
        const auto [it, inserted] = page.digests_.emplace(relative, digest);
        require(inserted || it->second == digest, "File changed during load");
        return bytes;
    }

    void board(const std::string& id, Json& entry) {
        rule_json::fields(entry, {"pcb", "variant", "revision", "signals", "transform", "solids"});
        auto& row = page.roster_.emplace_back();
        row.id = id;
        row.file = text(entry, "pcb");
        require(row.file.find('\0') == std::string::npos && row.file.find_first_of("\\:") == std::string::npos,
                "Expected a portable board path");
        row.variant = get(entry, "variant", Kind::String).str_val;
        row.expected_sha256 = text(entry, "revision");
        const auto bytes = input(row.file);
        row.live_sha256 = page.digests_.at(row.file);
        if (bytes)
            row.revision =
                row.live_sha256 == row.expected_sha256 ? Page::Revision::Current : Page::Revision::Drifted;
        auto project = fs::path(row.file);
        project.replace_extension(".kicad_pro");
        const auto companion = input(project);
        if (row.revision != Page::Revision::Current) {
            page.diagnostic_ = "Missing or drifted board revision. Reload after reconciling the manifest.";
            ++row.findings;
            return;
        }
        AssemblyVariantOptions options;
        options.variant = row.variant;
        options.project_json = companion.value_or("{}");
        const auto pcb = read_kicad_pcb(*bytes);
        const auto report = audit_assembly_variant(pcb, options);
        auto& solids = entry.obj_val.at("solids").obj_val;
        std::map<std::size_t, const KiCadFootprint*> footprints;
        for (const auto& fp : pcb.footprints) footprints.emplace(fp.top_level_index, &fp);
        std::set<std::string> refs{"pcb"};
        for (const auto& part : report.parts) {
            require(refs.insert(part.reference).second, "Ambiguous footprint reference");
            if (part.dnp) {
                solids.erase(part.reference);
                continue;
            }
            if (!solids.contains(part.reference)) page.diagnostic_ = "Missing fitted solid " + part.reference;
            auto& pads = fitted[id + "." + part.reference];
            for (const auto& pad : footprints.at(part.top_level_index)->pads) {
                if (pad.copper_layers.empty() || pad.pad_type == "np_thru_hole") continue;
                auto [it, added] = pads.emplace(pad.pad_number, pad.net_name);
                if (!added && it->second != pad.net_name) it->second.clear();
            }
        }
        for (const auto& [ref, pieces] : solids)
            require(refs.contains(ref), "Solid has no corresponding footprint");
        if (entry.obj_val.contains("signals")) aliases[id] = get(entry, "signals", Kind::Object);
        for (const char* name : {"pcb", "variant", "revision", "signals"}) entry.obj_val.erase(name);
        page.system_.boards[id].snapshot_sha256 = row.live_sha256;
    }

    void endpoint(Json& end, const std::string& mate, const eco::Port& port) {
        auto& connector = page.system_.boards.at(port.board_id).connectors[port.connector];
        connector.key = mate;
        const auto name = path(port);
        auto& pads = fitted[name];
        const auto& signals = aliases[port.board_id].obj_val;
        auto& specs = end.obj_val.at("pins").arr_val;
        if (specs.size() != pads.size()) page.diagnostic_ = "Incomplete pin list on " + name;
        for (auto& spec : specs) {
            const auto pad = text(spec, "pad");
            auto pin = read_pin(spec, rails);
            auto& contact = pin.contact;
            contact.path = name + "." + pad;
            contact.endpoint = {port, connector.pins.size() + 1};
            const auto local = pads[pad];
            const auto net = signals.contains(local) ? text(signals.at(local)) : local;
            auto& physical = connector.pins.emplace_back();
            if (!local.empty()) {
                auto& s = physical.signal;
                s.system_net_name = net;
                s.local_net_name = local;
                s.voltage_domain = contact.voltage ? "rail/" + contact.rail : "signal";
                physical.allowed_domains.insert(s.voltage_domain);
                if (contact.role == "input") s.direction = eco::Direction::in;
                if (contact.role == "output") s.direction = eco::Direction::out;
            }
            require(pins.emplace(contact.path, pin).second, "Duplicate connector pin");
            spec = {};
            spec.kind = Kind::Array;
            // Keep open pads in physical order for the geometry solver. The matrix
            // uses their actual empty signals and refuses ECO propagation.
            spec.arr_val = {string_value(pad), string_value(local.empty() ? contact.path : net)};
        }
    }

    void roster() {
        auto manifest = input("kr_multiboard.json");
        require(manifest.has_value(), "Missing kr_multiboard.json");
        resolved = rule_json::parse(
            *manifest, {"schema_version", "units", "root", "clearance_mm", "boards", "mates", "rails"});
        if (resolved.obj_val.contains("rails")) {
            rails = get(resolved, "rails", Kind::Object);
            resolved.obj_val.erase("rails");
        }
        require(!get(resolved, "boards", Kind::Object).obj_val.empty(), "Empty board roster");
        for (auto& [id, entry] : resolved.obj_val.at("boards").obj_val) board(id, entry);
        for (auto& [id, m] : resolved.obj_val.at("mates").obj_val) {
            auto& row = page.mates_.emplace_back();
            row.id = id;
            row.kind = text(m, "kind");
            const auto& interval = field(m, "engagement_mm").arr_val;
            if (interval.size() == 2) {
                row.low_mm = interval[0].num_val;
                row.high_mm = interval[1].num_val;
            }
            auto& pair = page.system_.mates[id];
            pair.mapping = eco::Mapping::keyed_pin_map;
            auto resolve = [&](const char* side, eco::Port& port) {
                auto& end = m.obj_val.at(side);
                port = {text(end, "board"), text(end, "ref")};
                if (page.diagnostic_.empty()) endpoint(end, id, port);
                return path(port);
            };
            row.a = resolve("a", pair.a);
            row.b = resolve("b", pair.b);
        }
        for (auto& row : page.roster_) {
            std::set<std::string> refs;
            for (const auto& [id, pair] : page.system_.mates)
                for (auto port : {&pair.a, &pair.b})
                    if (port->board_id == row.id) refs.insert(port->connector);
            row.connectors = refs.size();
        }
    }

    void geometry(const Json& report, const std::string& bytes) {
        const auto poses = locate(resolved, bytes);
        std::vector<AssemblyInstance> instances;
        std::vector<AssemblyMate> guides;
        std::map<std::string, V> separation;
        std::vector<std::pair<double, std::string>> order;
        const auto& root = poses.at(text(resolved, "root"));
        for (const auto& [id, board] : field(resolved, "boards").obj_val) {
            const auto& pose = poses.at(id);
            order.emplace_back(dot(pose.origin - root.origin, root.z), id);
            for (const auto& [ref, pieces] : field(board, "solids").obj_val) {
                const auto group = ref == "pcb" ? AssemblyGroup::InternalPcb : AssemblyGroup::Connector;
                auto& part = instances.emplace_back(AssemblyInstance{id + "." + ref, group, id, pose, {}});
                for (const auto& piece : pieces.arr_val) part.pieces.push_back(body(piece));
            }
        }
        std::sort(order.begin(), order.end());
        for (std::size_t i = 0; i < order.size(); ++i)
            separation[order[i].second] = root.z * (15.0 * (double(i) - (order.size() - 1) * 0.5));
        for (const auto& row : page.mates_) {
            const auto& m = field(field(resolved, "mates"), row.id);
            guides.push_back(
                {row.a, row.b, point(field(field(m, "a"), "origin")), point(field(field(m, "b"), "origin"))});
        }
        for (const auto& hit : field(report, "collisions").arr_val)
            page.collisions_.emplace(text(hit, "a"), text(hit, "b"));
        // The view's strict distance test otherwise drops contact at a zero limit.
        page.assembly_.emplace(page.digests_.at("kr_multiboard.json"), std::move(instances), std::move(separation),
                               std::move(guides), number(resolved, "clearance_mm") + 2 * eps);
    }

    // The report's closest pair is global. With more than two boards, repeat
    // the native clearance check for just this pair at the verified world poses.
    Json closest(const eco::Mate& pair, const Json& report) const {
        if (page.roster_.size() == 2) return field(report, "closest");
        Json subset;
        subset.kind = Kind::Object;
        for (const auto* key : {"schema_version", "units", "clearance_mm"})
            subset.obj_val[key] = field(resolved, key);
        subset.obj_val["root"] = string_value(pair.a.board_id);
        auto& boards = subset.obj_val["boards"];
        boards.kind = Kind::Object;
        for (const auto* port : {&pair.a, &pair.b})
            boards.obj_val[port->board_id] = field(field(resolved, "boards"), port->board_id);
        auto& mates = subset.obj_val["mates"];
        mates.kind = Kind::Object;
        for (const auto& [id, other] : page.system_.mates)
            if (boards.obj_val.contains(other.a.board_id) && boards.obj_val.contains(other.b.board_id))
                mates.obj_val[id] = field(field(resolved, "mates"), id);
        return field(parse(audit(subset)), "closest");
    }

    void measurements(const Json& report) {
        for (auto& row : page.mates_) {
            const auto& m = field(field(report, "mates"), row.id);
            row.engagement_mm = number(m, "engagement_mm");
            row.lateral_mm = number(m, "lateral_mm");
            row.face_deg = number(m, "face_deg");
            row.key_deg = number(m, "key_deg");
            row.pin1_deg = number(m, "pin1_deg");
            const auto& pair = page.system_.mates.at(row.id);
            const auto nearest = closest(pair, report);
            row.gap_mm = number(nearest, "gap_mm");
            row.margin_mm = number(nearest, "margin_mm");
            for (const auto& f : field(report, "findings").arr_val)
                if (text(f, "at") == row.id) row.findings.push_back(text(f, "code"));
            if (row.gap_mm <= eps || row.margin_mm < -eps) row.findings.emplace_back("clearance");
            row.badge = row.findings.empty() ? Page::Badge::Pass : Page::Badge::Fail;
        }
    }

    void matrix(const Json& report) {
        std::map<std::string, std::vector<std::string>> edges;
        std::map<std::pair<std::string, std::string>, std::string> local;
        auto join = [&](const std::string& a, const std::string& b) {
            edges[a].push_back(b);
            edges[b].push_back(a);
        };
        for (const auto& [name, pin] : pins) {
            const auto& c = pin.contact;
            const auto& net = page.signal(c).local_net_name;
            if (net.empty()) continue;
            const auto [it, first] = local.emplace(std::pair{c.endpoint.port.board_id, net}, name);
            if (!first) join(name, it->second);
        }
        for (const auto& wire : field(report, "connections").arr_val) {
            const auto& a = pins.at(wire.arr_val.at(0).str_val).contact;
            const auto& b = pins.at(wire.arr_val.at(1).str_val).contact;
            const auto& id =
                page.system_.boards.at(a.endpoint.port.board_id).connectors.at(a.endpoint.port.connector).key;
            page.system_.mates.at(id).pin_map.push_back(b.endpoint.pin);
            page.continuity_.push_back({id, a, b, {}});
            join(a.path, b.path);
        }
        // Never guess a mapping when the engine refuses unequal pin counts.
        for (const auto& [id, pair] : page.system_.mates) {
            if (!pair.pin_map.empty()) continue;
            for (const auto& [name, pin] : pins) {
                const auto& c = pin.contact;
                if (c.endpoint.port == pair.a) page.continuity_.push_back({id, c, {}, {"open"}});
                if (c.endpoint.port == pair.b) page.continuity_.push_back({id, {}, c, {"open"}});
            }
        }

        std::map<std::string, std::size_t> group;
        std::vector<std::set<std::string>> issues;
        for (const auto& [name, pin] : pins) {
            if (group.contains(name)) continue;
            const auto index = issues.size();
            auto& problems = issues.emplace_back();
            std::vector<std::string> component{name};
            group.emplace(name, index);
            for (std::size_t i = 0; i < component.size(); ++i) {
                for (const auto& next : edges[component[i]])
                    if (group.emplace(next, index).second) component.push_back(next);
                const auto& a = pins.at(component[i]);
                const auto& net = page.signal(a.contact).system_net_name;
                if (net.empty()) problems.insert("open");
                if (a.contact.role == "unknown") problems.insert("unknown role");
                for (std::size_t j = 0; j < i; ++j) {
                    const auto& b = pins.at(component[j]);
                    const auto& other = page.signal(b.contact).system_net_name;
                    if (!net.empty() && !other.empty() && net != other) problems.insert("net mismatch / short");
                    if (a.contact.voltage && b.contact.voltage && a.contact.rail != b.contact.rail)
                        problems.insert("rail short");
                    if (incompatible(a, b) || incompatible(b, a)) problems.insert("voltage mismatch");
                    if (a.contact.role == "output" && b.contact.role == "output")
                        problems.insert("driver contention");
                }
            }
        }
        for (auto& row : page.continuity_) {
            if (row.a.path.empty() || row.b.path.empty()) continue;
            const auto& problems = issues.at(group.at(row.a.path));
            row.findings.assign(problems.begin(), problems.end());
            if (row.a.role == "input" && row.b.role == "input") row.findings.emplace_back("two inputs");
        }
    }

    void run() {
        roster();
        if (!page.diagnostic_.empty()) return;
        const auto bytes = audit(resolved);
        const auto report = parse(bytes);
        if (text(report, "status") == "unassessed") {
            page.diagnostic_ = text(field(report, "findings").arr_val.at(0), "code");
            return;
        }
        geometry(report, bytes);
        measurements(report);
        matrix(report);
        for (auto& board : page.roster_) {
            auto touches = [&](const std::string& id) {
                const auto& pair = page.system_.mates.at(id);
                return board.id == pair.a.board_id || board.id == pair.b.board_id;
            };
            for (const auto& mate : page.mates_)
                if (touches(mate.id))
                    for (const auto& code : mate.findings)
                        if (code != "clearance") ++board.findings; // Count individual collisions below.
            for (const auto& wire : page.continuity_)
                if (touches(wire.mate)) board.findings += wire.findings.size();
            for (const auto& [a, b] : page.collisions_)
                if (a.starts_with(board.id + ".") || b.starts_with(board.id + ".")) ++board.findings;
        }
    }
};

void GuiMultiboardSystemsPage::load(const fs::path& directory) {
    Page next;
    next.directory_ = fs::canonical(directory);
    MultiboardPageLoader(next).run();
    *this = std::move(next);
}

bool GuiMultiboardSystemsPage::open_board(const std::string& id, const OpenBoard& open) const {
    for (const auto& board : roster_) {
        if (!open || board.id != id) continue;
        const auto file = confined(directory_, board.file);
        if (!fs::is_regular_file(file)) return false;
        open(file, board);
        return true;
    }
    return false;
}

AssemblyFrame GuiMultiboardSystemsPage::frame() const {
    if (!assembly_) return {};
    auto result = assembly_->frame();
    // Suppress same-board contacts and the two mating volumes exempted by the audit.
    std::erase_if(result.markers, [&](const AssemblyWitness& w) {
        return !collisions_.contains({piece_path(w.first, w.first_piece), piece_path(w.second, w.second_piece)});
    });
    return result;
}

void GuiMultiboardSystemsPage::set_spread(double percent) {
    assembly_.value().set_spread(percent);
}

void GuiMultiboardSystemsPage::set_camera(Camera camera) {
    auto view = assembly_.value().view();
    auto& pose = view.camera_pose;
    pose.azimuth_deg = camera == Camera::Iso ? -45 : camera == Camera::Side ? 0 : -90;
    pose.elevation_deg = camera == Camera::Top ? 90 : camera == Camera::Iso ? 30 : 0;
    assembly_->set_view(std::move(view));
}

void GuiMultiboardSystemsPage::set_group(AssemblyGroup group, bool visible, double opacity) {
    auto view = assembly_.value().view();
    if (visible)
        view.visible_groups.insert(group);
    else
        view.visible_groups.erase(group);
    view.opacities.at(group) = opacity;
    assembly_->set_view(std::move(view));
}

void GuiMultiboardSystemsPage::set_cutaway(bool enabled) {
    auto view = assembly_.value().view();
    if (enabled)
        view.clip_plane = AssemblySection{
            {1, 0, 0}, view.camera_pose.target.x, {AssemblyGroup::InternalPcb, AssemblyGroup::Connector}};
    else
        view.clip_plane.reset();
    assembly_->set_view(std::move(view));
}

const eco::Signal& GuiMultiboardSystemsPage::signal(const Contact& contact) const {
    const auto& e = contact.endpoint;
    return system_.boards.at(e.port.board_id).connectors.at(e.port.connector).pins.at(e.pin - 1).signal;
}

bool GuiMultiboardSystemsPage::fresh() {
    if (!assembly_) return false;
    bool current = true;
    for (const auto& [file, expected] : digests_) {
        std::string digest;
        try {
            if (const auto bytes = read(confined(directory_, file))) digest = input_sha256(*bytes);
        } catch (const std::exception&) {
            current = false;
        }
        if (digest != expected) current = false;
        for (auto& board : roster_) {
            if (board.file != file) continue;
            board.live_sha256 = digest;
            board.revision = digest.empty()                    ? Revision::Missing
                             : digest == board.expected_sha256 ? Revision::Current
                                                               : Revision::Drifted;
        }
    }
    if (!current) diagnostic_ = "Project files changed. Reload before editing.";
    return current && diagnostic_.empty();
}

Page::Status GuiMultiboardSystemsPage::preview_eco(const std::vector<eco::Edit>& edits) {
    preview_.reset();
    if (!fresh()) return Status::conflict_hold;
    if (std::any_of(roster_.begin(), roster_.end(), [](const Board& b) { return b.findings != 0; }))
        return Status::invalid_snapshot;
    preview_ = MultiBoardEcoPropagator::preview(system_, edits);
    return preview_->audit().status;
}

Page::Status GuiMultiboardSystemsPage::apply_eco(bool confirmed) {
    if (!confirmed) {
        preview_.reset();
        return Status::cancelled;
    }
    if (!preview_ || preview_->patches().empty()) return Status::invalid_snapshot;
    if (!fresh()) return Status::conflict_hold;
    const auto status = MultiBoardEcoPropagator::apply(system_, *preview_);
    if (status == Status::ok) applied_ = std::move(preview_);
    preview_.reset();
    return status;
}

Page::Status GuiMultiboardSystemsPage::undo_eco() {
    if (!applied_) return Status::invalid_snapshot;
    if (!fresh()) return Status::conflict_hold;
    const auto status = MultiBoardEcoPropagator::undo(system_, *applied_);
    if (status == Status::ok) {
        applied_.reset();
        preview_.reset();
    }
    return status;
}

#ifdef KR_HAS_IMGUI
namespace {
ImVec4 color(GuiColor c) {
    return {c.r, c.g, c.b, c.a};
}

void canvas(const Page& page, const GuiThemeTokens& theme) {
    auto frame = page.frame();
    const auto& assembly = *page.assembly();
    const auto& camera = assembly.view().camera_pose;
    const double az = camera.azimuth_deg * radians, el = camera.elevation_deg * radians;
    const V right{-std::sin(az), std::cos(az), 0};
    const V back{std::cos(az) * std::cos(el), std::sin(az) * std::cos(el), std::sin(el)};
    const auto up = cross(back, right);
    auto project = [&](V p) {
        const auto d = p - camera.target;
        return V{dot(d, right), -dot(d, up), 0};
    };
    const auto start = ImGui::GetCursorScreenPos();
    const ImVec2 size{std::max(1.f, ImGui::GetContentRegionAvail().x), 17 * ImGui::GetFontSize()};
    ImGui::Dummy(size);
    auto* draw = ImGui::GetWindowDrawList();
    draw->AddRectFilled(start, {start.x + size.x, start.y + size.y}, ImGui::GetColorU32(color(theme.canvas_bg)),
                        theme.radius_card);
    double width = 0.01, height = 0.01;
    auto include = [&](V p) {
        const auto q = project(p);
        width = std::max(width, std::abs(q.x));
        height = std::max(height, std::abs(q.y));
    };
    for (const auto& t : frame.triangles)
        for (auto p : t.vertices) include(p);
    for (const auto& guide : frame.guides)
        for (auto p : guide) include(p);
    for (const auto& w : frame.markers) include(w.assembled_point);
    const double scale = 0.44 * std::min(size.x / width, size.y / height);
    auto screen = [&](V p) {
        const auto q = project(p);
        return ImVec2{start.x + size.x / 2 + float(q.x * scale), start.y + size.y / 2 + float(q.y * scale)};
    };
    std::stable_sort(frame.triangles.begin(), frame.triangles.end(),
                     [](const auto& a, const auto& b) { return a.depth_mm > b.depth_mm; });
    for (const auto& t : frame.triangles) {
        const auto& v = t.vertices;
        auto tint =
            color(assembly.instances()[t.instance].group == AssemblyGroup::InternalPcb ? theme.accent_primary
                                                                                       : theme.accent_secondary);
        const auto normal = cross(v[1] - v[0], v[2] - v[0]);
        const float light = 0.62f + 0.38f * float(std::abs(dot(normal, back)) / std::max(eps, length(normal)));
        tint.x *= light;
        tint.y *= light;
        tint.z *= light;
        tint.w *= float(t.opacity + (1 - t.opacity) * t.rim);
        draw->AddTriangleFilled(screen(v[0]), screen(v[1]), screen(v[2]), ImGui::GetColorU32(tint));
    }
    for (const auto& guide : frame.guides)
        draw->AddLine(screen(guide[0]), screen(guide[1]), ImGui::GetColorU32(color(theme.text_secondary)), 1.5f);
    for (const auto& w : frame.markers) {
        const auto p = screen(w.assembled_point);
        draw->AddCircleFilled(p, 4, ImGui::GetColorU32(color(theme.status_error_fg)));
        draw->AddCircle(p, 8, ImGui::GetColorU32(color(theme.status_error_fg)), 0, 2);
        if (ImGui::IsMouseHoveringRect({p.x - 9, p.y - 9}, {p.x + 9, p.y + 9}))
            ImGui::SetTooltip("%s / %s   %.3f mm assembled gap", w.first.c_str(), w.second.c_str(), w.gap_mm);
    }
}

void assembly_controls(Page& page, const GuiThemeTokens& theme) {
    auto view = page.assembly()->view();
    float spread = float(view.spread_pct);
    ImGui::SetNextItemWidth(-1);
    if (ImGui::SliderFloat("##spread", &spread, 0, 100, "Exploded  %.0f%%", ImGuiSliderFlags_AlwaysClamp))
        page.set_spread(spread);
    int camera = 0;
    for (auto label : {"Iso", "Top", "Front", "Side"}) {
        if (camera) ImGui::SameLine();
        if (ImGui::Button(label)) page.set_camera(static_cast<Page::Camera>(camera));
        ++camera;
    }
    bool cut = view.clip_plane.has_value();
    if (ImGui::Checkbox("Cutaway", &cut)) page.set_cutaway(cut);
    for (auto group : {AssemblyGroup::InternalPcb, AssemblyGroup::Connector}) {
        ImGui::PushID(static_cast<int>(group));
        bool visible = view.visible_groups.contains(group);
        float opacity = float(view.opacities.at(group));
        bool changed = ImGui::Checkbox(group == AssemblyGroup::InternalPcb ? "Boards" : "Fitted parts", &visible);
        ImGui::SameLine();
        ImGui::SetNextItemWidth(-1);
        changed |= ImGui::SliderFloat("##opacity", &opacity, 0, 1, "Opacity  %.2f", ImGuiSliderFlags_AlwaysClamp);
        if (changed) page.set_group(group, visible, opacity);
        ImGui::PopID();
    }
    canvas(page, theme);
}

bool table(const char* title, std::initializer_list<const char*> columns, std::size_t rows) {
    ImGui::SeparatorText(title);
    const float height =
        (std::min<std::size_t>(rows, 7) + 2) * (ImGui::GetTextLineHeight() + 2 * ImGui::GetStyle().CellPadding.y);
    if (!ImGui::BeginTable(title, int(columns.size()),
                           ImGuiTableFlags_RowBg | ImGuiTableFlags_ScrollX | ImGuiTableFlags_ScrollY |
                               ImGuiTableFlags_Resizable | ImGuiTableFlags_SizingFixedFit,
                           {0, height}))
        return false;
    for (auto column : columns) ImGui::TableSetupColumn(column);
    ImGui::TableSetupScrollFreeze(0, 1);
    ImGui::TableHeadersRow();
    return true;
}

void cell(const std::string& s) {
    ImGui::TableNextColumn();
    ImGui::TextUnformatted(s.c_str());
}

void findings(const std::vector<std::string>& items, const GuiThemeTokens& theme) {
    ImGui::TableNextColumn();
    if (items.empty())
        ImGui::TextColored(color(theme.status_ok_fg), "Pass");
    else
        for (const auto& item : items) ImGui::TextColored(color(theme.status_error_fg), "Fail / %s", item.c_str());
}

std::string tables(const Page& page, const GuiThemeTokens& theme, const Page::OpenBoard& open) {
    std::string selected;
    if (table("System roster", {"Board", "File", "Variant", "SHA-256", "Connectors", "Findings"},
              page.roster().size())) {
        for (const auto& b : page.roster()) {
            ImGui::TableNextColumn();
            ImGui::BeginDisabled(!open || b.revision == Page::Revision::Missing);
            if (ImGui::Selectable(b.id.c_str())) selected = b.id;
            ImGui::EndDisabled();
            cell(b.file);
            cell(b.variant.empty() ? "Base" : b.variant);
            ImGui::TableNextColumn();
            const bool current = b.revision == Page::Revision::Current;
            ImGui::TextColored(color(current ? theme.status_ok_fg : theme.status_error_fg), "%s",
                               current                                 ? "Current"
                               : b.revision == Page::Revision::Missing ? "Missing"
                                                                       : "Drifted");
            if (ImGui::IsItemHovered())
                ImGui::SetTooltip("Expected  %s\nLive      %s", b.expected_sha256.c_str(), b.live_sha256.c_str());
            cell(std::to_string(b.connectors));
            cell(std::to_string(b.findings));
        }
        ImGui::EndTable();
    }
    if (table("Connector mates",
              {"Mate", "Kind", "Endpoints", "Engagement [mm]", "Lateral [mm]", "Face / key / pin 1 [deg]",
               "Gap / margin [mm]", "Fit"},
              page.mates().size())) {
        for (const auto& m : page.mates()) {
            cell(m.id);
            cell(m.kind);
            cell(m.a + " / " + m.b);
            if (m.badge == Page::Badge::Unassessed) {
                for (int i = 0; i < 4; ++i) cell("-");
                cell("Unassessed");
                continue;
            }
            ImGui::TableNextColumn();
            ImGui::Text("%.3f  [%.3f, %.3f]", m.engagement_mm, m.low_mm, m.high_mm);
            ImGui::TableNextColumn();
            ImGui::Text("%.3f", m.lateral_mm);
            ImGui::TableNextColumn();
            ImGui::Text("%.2f / %.2f / %.2f", m.face_deg, m.key_deg, m.pin1_deg);
            ImGui::TableNextColumn();
            ImGui::Text("%.3f / %+.3f", m.gap_mm, m.margin_mm);
            findings(m.findings, theme);
        }
        ImGui::EndTable();
    }
    if (table("Net and power-rail continuity",
              {"Mate", "A", "Signal A", "Role A", "B", "Signal B", "Role B", "Result"},
              page.continuity().size())) {
        for (const auto& wire : page.continuity()) {
            cell(wire.mate);
            for (auto c : {&wire.a, &wire.b}) {
                cell(c->path);
                if (c->path.empty())
                    cell("-");
                else {
                    const auto& signal = page.signal(*c);
                    cell(signal.system_net_name.empty() ? "NC" : signal.system_net_name);
                    if (signal.local_net_name != signal.system_net_name)
                        ImGui::TextDisabled("Local  %s", signal.local_net_name.c_str());
                }
                cell(c->role);
                if (c->voltage) {
                    ImGui::SameLine();
                    ImGui::Text("%s %.3g V", c->rail.c_str(), *c->voltage);
                }
            }
            findings(wire.findings, theme);
        }
        ImGui::EndTable();
    }
    return selected;
}

const Page::Contact& select_pin(const std::vector<Page::Connection>& wires, std::size_t index) {
    const auto& wire = wires.at(index / 2);
    return index % 2 ? wire.b : wire.a;
}
} // namespace

void draw_multiboard_systems_page(Page& page, const GuiThemeTokens& theme, const Page::OpenBoard& open) {
    ImGui::PushID(&page);
    ImGui::PushStyleVar(ImGuiStyleVar_ItemSpacing, {theme.spacing_md, theme.spacing_sm});
    ImGui::PushStyleVar(ImGuiStyleVar_CellPadding, {theme.spacing_sm, theme.spacing_sm});
    ImGui::PushStyleVar(ImGuiStyleVar_FramePadding, {theme.spacing_sm, theme.spacing_sm * 0.75f});
    ImGui::TextUnformatted("Multi-Board Systems");
    if (!page.diagnostic_.empty()) ImGui::TextWrapped("%s", page.diagnostic_.c_str());
    const auto selected = tables(page, theme, open);
    if (page.assembly_) {
        ImGui::SeparatorText("Assembly");
        assembly_controls(page, theme);
        ImGui::SeparatorText("Cross-board ECO");
        ImGui::TextWrapped("Changes apply to the workspace snapshot. Reloading discards them.");
        auto result = [&](Page::Status status, const char* success) {
            page.message_ = status == Page::Status::ok ? success : "Change refused. Check revisions and findings.";
        };
        const auto& wires = page.continuity_;
        if (!wires.empty() && !page.preview_) {
            if (ImGui::BeginCombo("Source pin", select_pin(wires, page.selected_).path.c_str())) {
                for (std::size_t i = 0; i < 2 * wires.size(); ++i) {
                    const auto& pin = select_pin(wires, i);
                    if (!pin.path.empty() && ImGui::Selectable(pin.path.c_str(), i == page.selected_)) {
                        page.selected_ = i;
                        page.swap_with_.reset();
                    }
                }
                ImGui::EndCombo();
            }
            const auto& contact = select_pin(wires, page.selected_);
            const auto other = page.swap_with_ ? &select_pin(wires, *page.swap_with_) : nullptr;
            if (ImGui::BeginCombo("Change", other ? other->path.c_str() : "Rename net")) {
                if (ImGui::Selectable("Rename net", !other)) page.swap_with_.reset();
                for (std::size_t i = 0; i < 2 * wires.size(); ++i) {
                    const auto& pin = select_pin(wires, i);
                    if (i != page.selected_ && pin.endpoint.port == contact.endpoint.port &&
                        ImGui::Selectable(("Swap with " + pin.path).c_str(), other == &pin))
                        page.swap_with_ = i;
                }
                ImGui::EndCombo();
            }
            if (!other) ImGui::InputText("New system net", &page.proposed_net_);
            ImGui::BeginDisabled(contact.path.empty() || (!other && page.proposed_net_.empty()));
            if (ImGui::Button("Preview changes")) {
                auto s = page.signal(contact);
                std::vector<eco::Edit> edits;
                if (other) {
                    edits.push_back({other->endpoint, s});
                    s = page.signal(*other);
                } else {
                    if (s.local_net_name == s.system_net_name) s.local_net_name = page.proposed_net_;
                    s.system_net_name = page.proposed_net_;
                }
                edits.push_back({contact.endpoint, s});
                result(page.preview_eco(edits), "Review affected boards before confirming.");
                if (page.preview_ && page.preview_->audit().status == Page::Status::ok &&
                    page.preview_->patches().empty())
                    page.message_ = "No signals would change.";
            }
            ImGui::EndDisabled();
        }
        if (page.preview_) {
            for (const auto& patch : page.preview_->patches()) {
                ImGui::TextColored(color(theme.accent_primary), "%s", patch.board_id.c_str());
                for (const auto& change : patch.changes)
                    ImGui::Text("  %s position %zu    %s -> %s", change.endpoint.port.connector.c_str(),
                                change.endpoint.pin, change.before.system_net_name.c_str(),
                                change.after.system_net_name.c_str());
            }
            ImGui::BeginDisabled(page.preview_->patches().empty());
            if (ImGui::Button("Confirm and apply")) result(page.apply_eco(true), "Applied to workspace.");
            ImGui::EndDisabled();
            ImGui::SameLine();
            if (ImGui::Button("Cancel")) {
                page.apply_eco(false);
                page.message_.clear();
            }
        } else if (page.can_undo() && ImGui::Button("Undo last ECO")) {
            result(page.undo_eco(), "Workspace restored.");
        }
        ImGui::TextWrapped("%s", page.message_.c_str());
    }
    ImGui::PopStyleVar(3);
    ImGui::PopID();
    // Dispatch after rendering. A host may replace the workspace when opening a board.
    if (!selected.empty()) {
        try {
            if (!page.open_board(selected, open)) page.diagnostic_ = "Board unavailable. Reload the system.";
        } catch (const std::exception& e) {
            page.diagnostic_ = e.what();
        }
    }
}
#endif

} // namespace kr
