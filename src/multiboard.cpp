// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#include "kr/multiboard.hpp"

#include "kr/library_mech_audit.hpp"
#include "strict_json.hpp"

#include <algorithm>
#include <cmath>
#include <iomanip>
#include <iterator>
#include <map>
#include <locale>
#include <numbers>
#include <optional>
#include <set>
#include <sstream>
#include <vector>

namespace kr {
namespace {

using Json = detail::JsonValue;
using Kind = Json::Kind;
using V = MechPoint;
using Id = std::string;
constexpr double eps = 1e-9;
struct Missing {
    const char* code;
};

void require(bool ok, const char* code = "invalid_manifest") {
    if (!ok) throw Missing{code};
}

const Json& field(const Json& value, const char* key, const char* code = "missing_data") {
    const auto it = value.obj_val.find(key);
    require(it != value.obj_val.end(), code);
    return it->second;
}

void fields(const Json& value, std::initializer_list<std::string_view> allowed) {
    require(value.kind == Kind::Object);
    for (const auto& [name, item] : value.obj_val)
        require(std::find(allowed.begin(), allowed.end(), name) != allowed.end(), "unsupported_field");
}

// IDs form the segments of report paths. Net labels are opaque and never
// appear in a path.
Id id(const Id& s) {
    require(!s.empty() && s.find_first_not_of(
                              "0123456789abcdefghijklmnopqrstuvwxyzABCDEFGHIJKLMNOPQRSTUVWXYZ_-") == Id::npos,
            "invalid_id");
    return s;
}

double number(const Json& j) {
    require(j.kind == Kind::Number && std::abs(j.num_val) < 1e8, "invalid_dimension");
    return j.num_val;
}

V point(const Json& j) {
    require(j.arr_val.size() == 3, "missing_geometry");
    return {number(j.arr_val[0]), number(j.arr_val[1]), number(j.arr_val[2])};
}

V operator+(V a, V b) { return {a.x + b.x, a.y + b.y, a.z + b.z}; }
V operator-(V a, V b) { return {a.x - b.x, a.y - b.y, a.z - b.z}; }
V operator*(V a, double k) { return {a.x * k, a.y * k, a.z * k}; }
double dot(V a, V b) { return a.x * b.x + a.y * b.y + a.z * b.z; }
V cross(V a, V b) { return {a.y * b.z - a.z * b.y, a.z * b.x - a.x * b.z, a.x * b.y - a.y * b.x}; }
double norm(V a) { return std::sqrt(dot(a, a)); }
double angle(V a, V b) { return std::atan2(norm(cross(a, b)), dot(a, b)) * 180 / std::numbers::pi; }

V direction(const Json& j) {
    const V d = point(j);
    require(std::abs(norm(d) - 1) <= 1e-12, "unsupported_transform");
    return d;
}

struct Pose {
    V origin, x, y, z;
    V rotate(V p) const { return x * p.x + y * p.y + z * p.z; }
    V apply(V p) const { return origin + rotate(p); }
    Pose compose(const Pose& p) const { return {apply(p.origin), rotate(p.x), rotate(p.y), rotate(p.z)}; }
    Pose inverse() const {
        Pose r{{}, {x.x, y.x, z.x}, {x.y, y.y, z.y}, {x.z, y.z, z.z}};
        r.origin = r.rotate(origin * (-1));
        return r;
    }
};

Pose pose(const Json& j) {
    require(j.arr_val.size() == 4, "unsupported_transform");
    const auto& v = j.arr_val;
    Pose p{point(v[0]), direction(v[1]), direction(v[2]), direction(v[3])};
    require(norm(cross(p.x, p.y) - p.z) <= 1e-12 && std::abs(dot(p.x, p.y)) <= 1e-12, "unsupported_transform");
    return p;
}

struct Pin {
    Id pad, signal;
};
struct End {
    Id board, ref;
    Pose frame;
    V pin1;
    std::vector<Pin> pins;
    Id path() const { return board + "." + ref; }
};

End endpoint(const Json& j) {
    fields(j, {"board", "ref", "origin", "axis", "key", "pin1", "pins"});
    End e;
    e.board = id(field(j, "board").str_val);
    e.ref = id(field(j, "ref").str_val);
    auto& f = e.frame;
    f.origin = point(field(j, "origin"));
    f.z = direction(field(j, "axis"));
    f.x = direction(field(j, "key", "free_rotation"));
    f.y = cross(f.z, f.x);
    e.pin1 = direction(field(j, "pin1"));
    require(std::abs(dot(f.z, f.x)) < 1e-12 && std::abs(dot(f.z, e.pin1)) < 1e-12, "invalid_frame");
    std::set<Id> pads;
    for (const auto& pin : field(j, "pins").arr_val) {
        require(pin.arr_val.size() == 2 && !pin.arr_val[1].str_val.empty(), "missing_net");
        const auto pad = id(pin.arr_val[0].str_val);
        require(pads.insert(pad).second, "duplicate_pad");
        e.pins.push_back({pad, pin.arr_val[1].str_val});
    }
    require(!e.pins.empty(), "missing_pins");
    return e;
}

struct Mate {
    Id name, kind, mapping;
    End a, b;
    double low, high, lateral, angular;
    std::optional<double> seat;
    std::map<Id, Id> table;
};

Mate mate(const Id& name, const Json& j) {
    fields(j, {"a", "b", "kind", "mapping", "table", "engagement_mm", "seat_mm", "lateral_mm", "angular_deg"});
    Mate m;
    m.name = id(name);
    m.kind = field(j, "kind").str_val;
    require(m.kind == "mezzanine" || m.kind == "coplanar" || m.kind == "right_angle" || m.kind == "card_edge",
            "unsupported_mate");
    m.a = endpoint(field(j, "a"));
    m.b = endpoint(field(j, "b"));
    require(m.a.board != m.b.board);
    const auto& interval = field(j, "engagement_mm").arr_val;
    require(interval.size() == 2, "missing_engagement");
    m.low = number(interval[0]);
    m.high = number(interval[1]);
    m.lateral = number(field(j, "lateral_mm"));
    m.angular = number(field(j, "angular_deg"));
    require(m.low >= 0 && m.high >= m.low && m.lateral >= 0 && m.angular >= 0 && m.angular < 90);
    if (j.obj_val.contains("seat_mm"))
        m.seat = number(field(j, "seat_mm"));
    else if (m.low == m.high)
        m.seat = m.low;
    m.mapping = field(j, "mapping").str_val;
    if (m.mapping == "explicit_table") {
        for (const auto& [a, b] : field(j, "table").obj_val) m.table.emplace(id(a), id(b.str_val));
    } else {
        require((m.mapping == "direct" || m.mapping == "mirrored_row") && !j.obj_val.contains("table"),
                "invalid_mapping");
    }
    return m;
}

struct Piece {
    Id ref;
    std::size_t index;
    bool contact = false;
    MechBody body;
};

Piece piece(const Id& ref, std::size_t index, const Json& j) {
    fields(j, {"min", "max", "vertices", "faces", "mating"});
    Piece s;
    s.ref = id(ref);
    s.index = index;
    if (j.obj_val.contains("mating")) {
        const auto& region = field(j, "mating");
        require(region.kind == Kind::Bool && ref != "pcb");
        s.contact = region.bool_val;
    }
    auto& body = s.body;
    if (j.obj_val.contains("min") || j.obj_val.contains("max")) {
        require(!j.obj_val.contains("vertices") && !j.obj_val.contains("faces"));
        const auto a = point(field(j, "min", "missing_geometry")), b = point(field(j, "max", "missing_geometry"));
        require(b.x > a.x && b.y > a.y && b.z > a.z, "missing_geometry");
        for (double z : {a.z, b.z})
            for (double y : {a.y, b.y})
                for (double x : {a.x, b.x}) body.vertices.push_back({x, y, z});
        body.faces = {{0, 2, 3, 1}, {4, 5, 7, 6}, {0, 1, 5, 4}, {2, 6, 7, 3}, {0, 4, 6, 2}, {1, 3, 7, 5}};
    } else {
        for (const auto& v : field(j, "vertices", "missing_geometry").arr_val) body.vertices.push_back(point(v));
        for (const auto& loop : field(j, "faces", "missing_geometry").arr_val) {
            auto& face = body.faces.emplace_back();
            for (const auto& i : loop.arr_val) {
                require(i.is_int && i.int_val >= 0 && std::size_t(i.int_val) < body.vertices.size(),
                        "invalid_face");
                face.push_back(std::size_t(i.int_val));
            }
        }
    }
    return s;
}

struct Board {
    std::optional<Pose> world;
    std::vector<Piece> pieces;
};

using Boards = std::map<Id, Board>;

struct Report {
    std::set<std::pair<Id, Id>> failures;
    std::vector<std::pair<Id, Id>> wires;
    std::set<std::pair<Id, Id>> contacts;
    std::ostringstream out;
    bool first = true;
    bool pose_valid = true;

    Report() {
        out.imbue(std::locale::classic());
        out << std::setprecision(15) << R"({"schema_version":1,"mates":{)";
    }
    void check(bool ok, const Id& name, const Id& code) {
        if (!ok) {
            failures.emplace(name, code);
            pose_valid = false;
        }
    }
};

void propagate(Boards& boards, const std::vector<Mate>& mates, const Id& root) {
    require(boards.contains(root) && boards.at(root).world, "missing_root");
    std::set<Id> connected{root};
    bool changed;
    do {
        changed = false;
        for (const auto& m : mates) {
            auto& a = boards.at(m.a.board).world;
            auto& b = boards.at(m.b.board).world;
            if (connected.contains(m.a.board) || connected.contains(m.b.board)) {
                changed |= connected.insert(m.a.board).second;
                changed |= connected.insert(m.b.board).second;
            }
            if (!m.seat || bool(a) == bool(b)) continue;
            // Oppose the outward normals, keep the keys parallel and slide
            // the two tips past each other by the specified engagement.
            const Pose join{{0, 0, -*m.seat}, {1, 0, 0}, {0, -1, 0}, {0, 0, -1}};
            if (a)
                b = a->compose(m.a.frame).compose(join).compose(m.b.frame.inverse());
            else
                a = b->compose(m.b.frame).compose(join).compose(m.a.frame.inverse());
            changed = true;
        }
    } while (changed);
    require(connected.size() == boards.size(), "disconnected_board");
    for (const auto& [name, board] : boards) require(board.world.has_value(), "free_translation");
}

// A row lists pads in physical order. An explicit table names the intended
// pad at each position. A half-turn reverses the actual receiving positions.
void connect(const Mate& m, bool reversed, Report& r) {
    const auto& a = m.a.pins;
    const auto& b = m.b.pins;
    if (a.size() != b.size()) {
        r.failures.emplace(m.name, "pin_count");
        return;
    }
    std::map<Id, std::size_t> indices;
    for (std::size_t i = 0; i < b.size(); ++i) indices.emplace(b[i].pad, i);
    std::set<std::size_t> used;
    if (m.mapping == "explicit_table") require(m.table.size() == a.size(), "invalid_mapping");
    for (std::size_t i = 0; i < a.size(); ++i) {
        std::size_t j = i;
        if (m.mapping == "mirrored_row") j = b.size() - 1 - i;
        if (m.mapping == "explicit_table") {
            const auto it = m.table.find(a[i].pad);
            require(it != m.table.end() && indices.contains(it->second), "invalid_mapping");
            j = indices.at(it->second);
            require(used.insert(j).second, "invalid_mapping");
        }
        if (reversed) j = b.size() - 1 - j;
        const Id from = m.a.path() + "." + a[i].pad;
        const Id to = m.b.path() + "." + b[j].pad;
        r.wires.emplace_back(from, to);
        if (a[i].signal != b[j].signal) r.failures.emplace(from, "net_mismatch");
    }
}

void check_mate(const Mate& m, const Boards& boards, Report& r) {
    const Pose& left = *boards.at(m.a.board).world;
    const Pose& right = *boards.at(m.b.board).world;
    const auto a = left.compose(m.a.frame), b = right.compose(m.b.frame);
    const auto delta = b.origin - a.origin;
    const double depth = -dot(delta, a.z), offset = norm(cross(delta, a.z));
    const double face = angle(a.z, b.z * (-1)), key = angle(a.x, b.x);
    const double pin = angle(left.rotate(m.a.pin1), right.rotate(m.b.pin1));
    const double tol = m.angular + eps;
    r.check(face <= tol, m.name, "face_angle");
    r.check(key <= tol, m.name, "key_polarity");
    r.check(pin <= tol, m.name, "pin1");
    r.check(offset <= m.lateral + eps, m.name, "lateral");
    r.check(depth >= m.low - eps && depth <= m.high + eps, m.name, "engagement");
    if (m.seat) r.check(std::abs(depth - *m.seat) <= eps, m.name, "seat");
    const auto tilt = [](V x, V y) {
        const double t = angle(x, y);
        return std::min(t, 180 - t);
    };
    const double boards_angle = tilt(left.z, right.z);
    const double u = tilt(a.z, left.z), v = tilt(b.z, right.z);
    if (m.kind == "mezzanine") {
        r.check(boards_angle <= tol && u <= tol && v <= tol, m.name, "stack_angle");
    } else if (m.kind == "coplanar") {
        r.check(boards_angle <= tol && 90 - u <= tol && 90 - v <= tol &&
                    std::abs(dot(right.origin - left.origin, left.z)) <= m.lateral + eps,
                m.name, "coplanarity");
    } else {
        r.check(90 - boards_angle <= tol && std::min(u, v) <= tol && 90 - std::max(u, v) <= tol, m.name,
                "stack_angle");
    }
    connect(m, pin > 90, r);
    if (!r.first) r.out << ',';
    r.first = false;
    r.out << '"' << m.name << R"(":{"a":")" << m.a.path() << R"(","b":")" << m.b.path() << R"(","engagement_mm":)"
          << depth << R"(,"lateral_mm":)" << offset << R"(,"face_deg":)" << face << R"(,"key_deg":)" << key
          << R"(,"pin1_deg":)" << pin << '}';
}

struct Witness {
    Id a, b;
    std::size_t fa, fb;
    double gap;
    void write(std::ostream& out, double limit) const {
        out << R"({"a":")" << a << R"(","b":")" << b << R"(","face_a":)" << fa << R"(,"face_b":)" << fb
            << R"(,"gap_mm":)" << gap << R"(,"margin_mm":)" << gap - limit << '}';
    }
};

// Use the same closed-shell validation, separating axes and Euclidean
// face distances as the enclosure audit. Only take its clearance results.
void clearances(const Boards& boards, double limit, Report& r) {
    require(limit >= 0);
    std::optional<Witness> closest;
    bool first = true;
    r.out << R"(},"collisions":[)";
    for (auto i = boards.begin(); i != boards.end(); ++i) {
        for (auto j = std::next(i); j != boards.end(); ++j) {
            MechAssembly assembly;
            for (const auto side : {i, j}) {
                for (const auto& part : side->second.pieces) {
                    auto& body = assembly.bodies.emplace_back(part.body);
                    body.group = side == i ? MechGroup::PCB : MechGroup::Enclosure;
                    for (auto& p : body.vertices) p = side->second.world->apply(p);
                }
            }
            const auto result = audit_mech(assembly, {limit, 1, 90, {0, 0, 1}, {}});
            require(result.unknown_bodies.empty() && result.closest, "missing_geometry");
            for (const auto& f : result.findings) {
                if (f.check != MechCheck::Clearance) continue;
                const auto k = f.first.body, l = f.second.body - i->second.pieces.size();
                const auto& a = i->second.pieces[k];
                const auto& b = j->second.pieces[l];
                const Id pa = i->first + "." + a.ref, pb = j->first + "." + b.ref;
                if (a.contact && b.contact && r.contacts.contains({pa, pb})) continue;
                const Witness pair{pa + "." + std::to_string(a.index), pb + "." + std::to_string(b.index),
                                   f.first.face, f.second.face, f.measured};
                if (!closest || pair.gap < closest->gap - eps) closest = pair;
                if (pair.gap > eps && pair.gap + eps >= limit) continue;
                r.failures.emplace(pair.a, "clearance");
                if (!first) r.out << ',';
                first = false;
                pair.write(r.out, limit);
            }
        }
    }
    r.out << R"(],"closest":)";
    closest->write(r.out, limit);  // Each board has a non-exempt PCB.
}

std::string check(const Json& j) {
    fields(j, {"schema_version", "units", "root", "clearance_mm", "boards", "mates"});
    require(field(j, "schema_version").int_val == 1, "unsupported_version");
    require(field(j, "units").str_val == "mm", "incompatible_units");
    const auto root = id(field(j, "root", "missing_root").str_val);
    Boards boards;
    std::set<Id> paths;
    for (const auto& [name, entry] : field(j, "boards").obj_val) {
        fields(entry, {"transform", "solids"});
        Board& b = boards[id(name)];
        if (entry.obj_val.contains("transform")) b.world = pose(field(entry, "transform"));
        const auto& solids = field(entry, "solids", "missing_geometry").obj_val;
        require(solids.contains("pcb"), "missing_geometry");
        for (const auto& [ref, parts] : solids) {
            require(!parts.arr_val.empty(), "missing_geometry");
            paths.insert(name + "." + ref);
            for (std::size_t i = 0; i < parts.arr_val.size(); ++i)
                b.pieces.push_back(piece(ref, i, parts.arr_val[i]));
        }
    }
    Report r;
    std::vector<Mate> mates;
    std::set<Id> used;
    for (const auto& [name, entry] : field(j, "mates", "missing_mates").obj_val) {
        const auto& m = mates.emplace_back(mate(name, entry));
        for (const auto& end : {&m.a, &m.b}) {
            require(end->ref != "pcb" && paths.contains(end->path()), "missing_connector");
            require(used.insert(end->path()).second, "reused_connector");
        }
        if (m.a.board < m.b.board)
            r.contacts.emplace(m.a.path(), m.b.path());
        else
            r.contacts.emplace(m.b.path(), m.a.path());
    }
    require(!mates.empty(), "missing_mates");
    propagate(boards, mates, root);
    for (const auto& m : mates) check_mate(m, boards, r);
    clearances(boards, number(field(j, "clearance_mm")), r);
    r.out << R"(,"connections":[)";
    for (std::size_t i = 0; i < r.wires.size(); ++i) {
        const auto& [from, to] = r.wires[i];
        if (i) r.out << ',';
        r.out << R"([")" << from << R"(",")" << to << R"("])";
    }
    r.out << R"(],"findings":[)";
    bool first = true;
    for (const auto& [where, code] : r.failures) {
        if (!first) r.out << ',';
        first = false;
        r.out << R"({"at":")" << where << R"(","code":")" << code << R"("})";
    }
    r.out << R"(],"pose_valid":)" << (r.pose_valid ? "true" : "false") << R"(,"status":")"
          << (r.failures.empty() ? "pass" : "fail") << R"("})";
    return r.out.str();
}

}  // namespace

std::string audit_multiboard(std::string_view resolved_json) {
    try {
        Json j;
        std::string error;
        require(detail::StrictJsonParser(resolved_json).parse(j, error), "invalid_json");
        return check(j);
    } catch (Missing e) {
        return std::string(
                   R"({"schema_version":1,"status":"unassessed","pose_valid":false,"findings":[{"code":")") +
               e.code + R"("}]})";
    }
}

}  // namespace kr
