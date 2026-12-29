// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#include "kr/library_mech_audit.hpp"
#include "mech_geometry.hpp"

#include <algorithm>
#include <cmath>
#include <iomanip>
#include <iterator>
#include <limits>
#include <map>
#include <locale>
#include <numbers>
#include <set>
#include <sstream>
#include <stdexcept>
#include <type_traits>

namespace kr {
namespace {

void require(bool condition) {
    if (!condition) throw std::invalid_argument("Invalid library part or pin map");
}

// The same field order is used in both directions. No locale-dependent decimal
// separator, numeric conversion of identifiers, or raw struct padding.
struct Writer {
    std::ostringstream stream;
    Writer() {
        stream.imbue(std::locale::classic());
        stream << std::setprecision(std::numeric_limits<double>::max_digits10);
    }
    template<class T> void field(const T& v) {
        if constexpr (std::is_same_v<T, std::string>) stream << std::quoted(v);
        else if constexpr (std::is_enum_v<T>) stream << static_cast<int>(v);
        else stream << v;
        stream << '\n';
    }
    template<class... T> void operator()(const T&... v) { (field(v), ...); }
    template<class T> void count(const std::vector<T>& v) { field(v.size()); }
};

struct Reader {
    std::istream& stream;
    template<class T> void field(T& v) {
        if constexpr (std::is_same_v<T, std::string>) stream >> std::quoted(v);
        else if constexpr (std::is_enum_v<T>) {
            int value{};
            stream >> value;
            v = static_cast<T>(value);
        } else stream >> v;
        require(bool(stream));
    }
    template<class... T> void operator()(T&... v) { (field(v), ...); }
    template<class T> void count(std::vector<T>& v) {
        std::size_t n{};
        field(n);
        require(n <= 100000);
        v.resize(n);
    }
};

void pin_fields(auto& archive, auto& pin) {
    archive(pin.number, pin.name, pin.electrical_type, pin.graphic_style, pin.at_x_mm,
            pin.at_y_mm, pin.angle_deg, pin.length_mm, pin.hide, pin.unit);
}

void part_fields(auto& a, auto& part) {
    auto& s = part.symbol;
    a(s.lib_id, s.ref_prefix, s.default_value, s.default_footprint, s.description, s.is_power,
      s.power_scope, s.in_bom, s.on_board, s.exclude_from_sim, s.hide_pin_numbers,
      s.hide_pin_names, s.pin_names_offset_mm);
    a.count(s.rectangles);
    for (auto& r : s.rectangles)
        a(r.start_x_mm, r.start_y_mm, r.end_x_mm, r.end_y_mm, r.stroke_width_mm, r.fill_type);
    a.count(s.polylines);
    for (auto& line : s.polylines) {
        a.count(line.pts_mm);
        for (auto& point : line.pts_mm) a(point.first, point.second);
        a(line.stroke_width_mm, line.fill_type);
    }
    a.count(s.pins);
    for (auto& pin : s.pins) pin_fields(a, pin);
    auto& f = part.footprint;
    a(f.family, f.density, f.name, f.description, f.tags, f.reference_prefix, f.polarity);
    for (auto* d : {&f.body_x_nm, &f.body_y_nm, &f.lead_span_x_nm, &f.lead_span_y_nm,
                    &f.lead_length_nm, &f.lead_width_nm, &f.tab_width_nm, &f.tab_length_nm})
        a(d->nominal_nm, d->tol_nm);
    a(f.body_diameter_nm, f.body_height_nm, f.pitch_nm, f.pitch_y_nm, f.pin_count,
      f.pins_x, f.pins_y, f.dual_row_dfn, f.ep_width_nm, f.ep_length_nm, f.ep_pad_name,
      f.target_paste_ratio, f.ball_diameter_nm, f.lead_diameter_nm, f.lead_spacing_nm,
      f.fab_tol_nm, f.place_tol_nm, f.solder_mask_margin_nm, f.min_mask_bridge_nm,
      f.solder_paste_margin_nm, f.silk_clearance_nm, f.silk_stroke_nm, f.fab_stroke_nm,
      f.courtyard_stroke_nm, f.courtyard_grid_nm);
    a.count(part.pad_numbers);
    for (auto& pad : part.pad_numbers) a(pad);
}

struct Contacts {
    std::map<std::string, std::string> pins, pads;
};

Contacts contacts(const LibraryPart& part) {
    Contacts result;
    const auto& f = part.footprint;
    require(!part.symbol.lib_id.empty() && !part.symbol.pins.empty() &&
            part.symbol.pins.size() == part.pad_numbers.size() &&
            f.family >= PackageFamily::Chip && f.family <= PackageFamily::PinHeader &&
            f.density >= IpcDensity::Least && f.density <= IpcDensity::Most &&
            f.polarity >= PolarityStyle::None && f.polarity <= PolarityStyle::CathodeAnode);
    for (const auto& pad : generate_footprint(f).pads) {
        if (pad.is_paste_window || pad.number.empty()) continue;
        Writer w;
        w(pad.type, pad.shape, pad.x_nm, pad.y_nm, pad.width_nm, pad.height_nm, pad.drill_nm,
          pad.roundrect_rratio, pad.solder_mask_margin_nm, pad.solder_paste_margin_nm,
          pad.has_mask_margin, pad.has_paste_margin, pad.is_thermal_pad);
        for (const auto& layer : pad.layers) w(layer);
        result.pads[pad.number] += w.stream.str();
    }
    for (std::size_t i = 0; i < part.pad_numbers.size(); ++i) {
        const auto& pin = part.symbol.pins[i];
        const auto& number = part.pad_numbers[i];
        require(!pin.number.empty() && result.pads.contains(number));
        Writer w;
        pin_fields(w, pin);
        w(number);
        require(result.pins.emplace(pin.number, w.stream.str()).second);
        Writer mapping;
        mapping(pin.number);
        result.pads.at(number) += mapping.stream.str();
    }
    return result;
}

std::vector<std::string> changes(const auto& before, const auto& after) {
    std::vector<std::string> result;
    for (const auto& [key, value] : before)
        if (!after.contains(key) || after.at(key) != value) result.push_back(key);
    for (const auto& [key, value] : after)
        if (!before.contains(key)) result.push_back(key);
    return result;
}

}  // namespace

LibraryPartEditor::LibraryPartEditor(LibraryPart initial) : saved_(std::move(initial)), history_{saved_} {
    contacts(saved_);
}

void LibraryPartEditor::edit(LibraryPart replacement) {
    contacts(replacement);
    history_.resize(cursor_ + 1);
    history_.push_back(std::move(replacement));
    ++cursor_;
}

bool LibraryPartEditor::undo() {
    if (!cursor_) return false;
    --cursor_;
    return true;
}

bool LibraryPartEditor::redo() {
    if (cursor_ + 1 == history_.size()) return false;
    ++cursor_;
    return true;
}

std::vector<PartImpact> LibraryPartEditor::preview(std::span<const SchematicSymbol> instances) const {
    const auto before = contacts(saved_), after = contacts(part());
    const auto pins = changes(before.pins, after.pins), pads = changes(before.pads, after.pads);
    std::vector<PartImpact> impacts;
    for (const auto& instance : instances) {
        PartImpact impact{instance, {}, {}};
        if (instance.lib_id == saved_.symbol.lib_id) impact.pins = pins;
        const auto& id = saved_.symbol.default_footprint;
        if ((!instance.footprint.empty() && (instance.footprint == id ||
             instance.footprint == saved_.footprint.name)) ||
            (instance.footprint.empty() && instance.lib_id == saved_.symbol.lib_id))
            impact.pads = pads;
        if (!impact.pins.empty() || !impact.pads.empty()) impacts.push_back(std::move(impact));
    }
    return impacts;
}

bool LibraryPartEditor::save(LibrarySave request, std::ostream& destination) {
    if (request != LibrarySave::Explicit) return false;
    Writer w;
    w.stream << "HR-PART-1\n";
    part_fields(w, part());
    const auto bytes = w.stream.str();
    if (!destination.write(bytes.data(), static_cast<std::streamsize>(bytes.size())).flush()) return false;
    saved_ = part();
    return true;
}

LibraryPartEditor LibraryPartEditor::reload(std::istream& source) {
    std::istringstream input{std::string(std::istreambuf_iterator<char>(source), {})};
    input.imbue(std::locale::classic());
    std::string header;
    std::getline(input, header);
    require(header == "HR-PART-1");
    Reader reader{input};
    LibraryPart part;
    part_fields(reader, part);
    require((input >> std::ws).eof());
    return LibraryPartEditor(std::move(part));
}

using namespace mech;

namespace {

void rotate(double& a, double& b, double degrees) {
    const double c = std::cos(degrees*radians), s = std::sin(degrees*radians);
    const double tmp = a*c - b*s;
    b = a*s + b*c;
    a = tmp;
}

}  // namespace

MechPoint MechPose::apply(MechPoint p) const {
    rotate(p.y, p.z, degrees.x);
    rotate(p.z, p.x, degrees.y);
    rotate(p.x, p.y, degrees.z);
    return p + translation;
}

bool MechAssembly::shown(std::size_t i) const {
    const auto& body = bodies.at(i);
    return body.visible && visible.at(static_cast<std::size_t>(body.group));
}

MechPoint MechAssembly::position(std::size_t i, MechPoint local) const {
    const auto& body = bodies.at(i);
    const auto& parent = body.group == MechGroup::Enclosure ? enclosure : board;
    return orientation.apply(parent.apply(body.pose.apply(local)));
}

namespace {

void add_direction(std::vector<V>& directions, V v) {
    if (length(v) < 1e-13) return;
    v = unit(v);
    for (auto d : directions)
        if (length(cross(d,v)) < 1e-13) return;
    directions.push_back(v);
}

}  // namespace

// Validate the actual shell, even when its producer says it is complete.
// Every directed edge needs exactly one reverse. All other vertices must
// lie on or behind each outward plane. Reject flat and non-convex inputs.

std::optional<Solid> mech::solid(const MechAssembly& assembly, std::size_t index) {
    const auto& body = assembly.bodies[index];
    if (!body.complete || body.faces.size() < 4) return {};
    Solid s;
    for (auto v : body.vertices) {
        const V p = assembly.position(index, v);
        if (!(length(p) < 1e9)) return {};
        s.points.push_back(p);
    }
    std::set<std::pair<std::size_t, std::size_t>> edges;
    std::set<std::size_t> used;
    for (const auto& loop : body.faces) {
        if (loop.size() < 3) return {};
        Face face{{index, s.faces.size()}, {}, {}};
        for (auto i : loop) {
            if (i >= s.points.size()) return {};
            used.insert(i);
            face.points.push_back(s.points[i]);
        }
        const auto p = face.points.front();
        const auto n = cross(face.points[1]-p, face.points.back()-p);
        if (!(length(n) > eps*eps)) return {};
        face.normal = unit(n);
        bool volume = false;
        for (auto v : s.points) {
            const double distance = dot(face.normal, v-p);
            if (distance > eps) return {};
            if (distance < -eps) volume = true;
        }
        if (!volume) return {};
        for (std::size_t i = 0; i < loop.size(); ++i) {
            const auto q = face.points[i], d = face.next(i)-q;
            if (length(d) < eps || std::abs(dot(face.normal, q-p)) > eps ||
                !edges.emplace(loop[i], loop[(i+1)%loop.size()]).second) return {};
            const auto inward = cross(face.normal, unit(d));
            for (auto v : face.points)
                if (dot(inward, v-q) < -eps) return {};
            add_direction(s.directions, d);
        }
        s.faces.push_back(std::move(face));
    }
    for (auto [a,b] : edges)
        if (!edges.contains({b,a})) return {};
    if (used.size() != s.points.size() || used.size()+s.faces.size() != edges.size()/2+2) return {};
    return s;
}

namespace {

std::pair<double,double> extent(const Solid& s, V axis) {
    double lo = std::numeric_limits<double>::infinity(), hi = -lo;
    for (auto p : s.points) {
        lo = std::min(lo, dot(p,axis));
        hi = std::max(hi, dot(p,axis));
    }
    return {lo,hi};
}

struct Gap {
    double mm = std::numeric_limits<double>::infinity();
    V point; // On the first face.

    void consider(double distance, V p) {
        if (distance < mm) *this = {distance, p};
    }
};

void point_segment(Gap& gap, V p, V a, V b, bool first) {
    const auto d = b-a;
    const auto q = a + d*std::clamp(dot(p-a,d)/dot(d,d), 0., 1.);
    gap.consider(length(p-q), first ? p : q);
}

void segment_distance(Gap& gap, V a, V b, V c, V d) {
    // The minimum is either at an endpoint or at the common perpendicular.
    const V u = b-a, v = d-c, n = cross(u,v);
    const double nn = dot(n,n);
    if (nn > 0) {
        const double t = dot(cross(c-a,v),n)/nn, r = dot(cross(c-a,u),n)/nn;
        if (t >= 0 && t <= 1 && r >= 0 && r <= 1) {
            gap.consider(length((a+u*t)-(c+v*r)), a+u*t);
            return;
        }
    }
    point_segment(gap,a,c,d,true);
    point_segment(gap,b,c,d,true);
    point_segment(gap,c,a,b,false);
    point_segment(gap,d,a,b,false);
}

void projected_distance(Gap& gap, V p, const Face& f, bool first) {
    for (std::size_t i = 0; i < f.points.size(); ++i) {
        const auto q = f.points[i];
        if (dot(cross(f.next(i)-q,p-q),f.normal) < 0) return;
    }
    const double h = dot(p-f.points.front(), f.normal);
    gap.consider(std::abs(h), first ? p : p-f.normal*h);
}

Gap face_distance(const Face& a, const Face& b) {
    Gap gap;
    for (auto p : b.points) projected_distance(gap,p,a,false);
    for (std::size_t i = 0; i < a.points.size(); ++i) {
        projected_distance(gap,a.points[i],b,true);
        for (std::size_t j = 0; j < b.points.size(); ++j)
            segment_distance(gap,a.points[i],a.next(i),b.points[j],b.next(j));
    }
    return gap;
}

// Clip the edges of one shell to the half spaces of the other. This also
// finds a witness when the two solids cross without enclosing a vertex.
std::optional<V> intersection(const Solid& a, const Solid& b) {
    for (const auto& edge : a.faces) {
        for (std::size_t i = 0; i < edge.points.size(); ++i) {
            const V p = edge.points[i], d = edge.next(i)-p;
            double lo = 0, hi = 1;
            for (const auto& face : b.faces) {
                const double h = dot(face.normal,face.points.front()-p);
                const double slope = dot(face.normal,d);
                if (slope > 0) hi = std::min(hi,h/slope);
                else if (slope < 0) lo = std::max(lo,h/slope);
                else if (h < -eps) hi = -1;
                if (lo > hi) break;
            }
            if (lo <= hi) return p+d*lo;
        }
    }
    return {};
}

}  // namespace

MechFinding mech::clearance(const Solid& a, const Solid& b, double limit, V* witness) {
    // SAT gives the shortest translation out of overlap, including containment.
    // A separating axis alone does not give a Euclidean gap. For a gap use
    // vertex/face and edge/edge minima. For penetration identify the faces
    // that touch after the minimum translation.
    double depth = std::numeric_limits<double>::infinity();
    V separation{};
    auto axis = [&](V n) {
        const auto [al,ah] = extent(a,n);
        const auto [bl,bh] = extent(b,n);
        if (ah-bl < depth) { depth = ah-bl; separation = n; }
        if (bh-al < depth) { depth = bh-al; separation = n*(-1); }
    };
    for (const auto& f : a.faces) axis(f.normal);
    for (const auto& f : b.faces) axis(f.normal);
    for (auto u : a.directions)
        for (auto v : b.directions)
            if (length(cross(u,v)) > 1e-13) axis(unit(cross(u,v)));

    double best = std::numeric_limits<double>::infinity(), facing = -3;
    MechFace left{}, right{};
    for (auto g : b.faces) {
        if (depth > 0)
            for (auto& p : g.points) p = p + separation*depth;
        for (const auto& f : a.faces) {
            const auto gap = face_distance(f,g);
            // At a shared edge prefer the two faces that oppose each other along the SAT axis.
            const auto score = dot(f.normal-g.normal, separation);
            if (gap.mm < best || (gap.mm == best && score > facing)) {
                best = gap.mm;
                if (witness) *witness = gap.point;
                left = f.id;
                right = g.id;
                facing = score;
            }
        }
    }
    if (witness && depth > 0) {
        auto point = intersection(a,b);
        if (!point) point = intersection(b,a);
        if (point) *witness = *point;
    }
    const double value = depth > 0 ? -depth : best;
    return {MechCheck::Clearance, value < limit ? MechStatus::Fail : MechStatus::Pass,
            left, right, value, limit};
}

namespace {

void print_limits(const Solid& s, const MechLimits& limits, MechReport& report) {
    const V up = unit(limits.build_direction);
    // Each enclosure solid represents a wall. Measure its span between
    // support planes and identify the opposite supporting face.
    for (const auto& f : s.faces) {
        const auto [lo,hi] = extent(s,f.normal);
        const Face* other = nullptr;
        for (const auto& g : s.faces) {
            if (std::none_of(g.points.begin(), g.points.end(), [&](V p) {
                    return std::abs(dot(p,f.normal)-lo) <= eps;
                })) continue;
            if (!other || dot(g.normal,f.normal) < dot(other->normal,f.normal)) other = &g;
        }
        const double width = hi-lo;
        report.findings.push_back({MechCheck::Wall, width < limits.wall_mm ? MechStatus::Fail : MechStatus::Pass,
                                   f.id, other->id, width, limits.wall_mm});
        if (limits.build_plate_mm && std::all_of(f.points.begin(), f.points.end(), [&](V p) {
                return std::abs(dot(p,up)-*limits.build_plate_mm) <= eps;
            })) continue;
        const double angle = std::asin(std::clamp(-dot(f.normal,up),0.,1.))/radians;
        report.findings.push_back({MechCheck::Overhang,
                                   angle > limits.overhang_deg ? MechStatus::Fail : MechStatus::Pass,
                                   f.id, f.id, angle, limits.overhang_deg});
    }
}

}  // namespace

MechReport audit_mech(const MechAssembly& assembly, const MechLimits& limits) {
    MechReport report;
    if (!(std::isfinite(limits.clearance_mm) && limits.clearance_mm >= 0 &&
          std::isfinite(limits.wall_mm) && limits.wall_mm > 0 &&
          limits.overhang_deg >= 0 && limits.overhang_deg <= 90 &&
          std::isfinite(length(limits.build_direction)) && length(limits.build_direction) > 0 &&
          (!limits.build_plate_mm || std::isfinite(*limits.build_plate_mm)))) return report;
    std::vector<Solid> board, enclosure;
    bool has_pcb = false;
    for (std::size_t i = 0; i < assembly.bodies.size(); ++i) {
        auto s = solid(assembly,i);
        if (!s) report.unknown_bodies.push_back(i);
        else if (assembly.bodies[i].group == MechGroup::Enclosure) {
            print_limits(*s, limits, report);
            enclosure.push_back(std::move(*s));
        } else {
            if (assembly.bodies[i].group == MechGroup::PCB) has_pcb = true;
            board.push_back(std::move(*s));
        }
    }
    for (const auto& a : board)
        for (const auto& b : enclosure) {
            const auto pair = clearance(a,b,limits.clearance_mm);
            report.findings.push_back(pair);
            if (!report.closest || pair.measured < report.closest->measured) report.closest = pair;
        }
    if (has_pcb && report.closest && report.unknown_bodies.empty()) {
        const bool failed = std::any_of(report.findings.begin(), report.findings.end(),
                                        [](const auto& f) { return f.status == MechStatus::Fail; });
        report.status = failed ? MechStatus::Fail : MechStatus::Pass;
    }
    return report;
}

namespace {

// A narrow STEP reader, not a tessellator. Follow the representation, shell,
// face and oriented-edge references. Never salvage a subset of a broken file.
struct BadStep {};
void check_step(bool ok) {
    if (!ok) throw BadStep{};
}

struct Record {
    std::string_view text;
    void take(std::string_view prefix) {
        check_step(text.starts_with(prefix));
        text.remove_prefix(prefix.size());
    }
    std::size_t ref() {
        take("#");
        std::size_t id = 0;
        while (!text.empty() && text.front() >= '0' && text.front() <= '9') {
            check_step(id < 100000000);
            id = id*10 + static_cast<unsigned>(text.front()-'0');
            text.remove_prefix(1);
        }
        check_step(id > 0);
        return id;
    }
    std::vector<std::size_t> refs() {
        take("(");
        std::vector<std::size_t> ids{ref()};
        while (text.starts_with(",")) {
            take(",");
            ids.push_back(ref());
        }
        take(")");
        return ids;
    }
    void end(std::string_view suffix = ")") const { check_step(text == suffix); }
};

class StepReader {
    std::map<std::size_t,std::string_view> records;
    Record get(std::size_t id, std::string_view type) const {
        const auto it = records.find(id);
        check_step(it != records.end());
        Record r{it->second};
        r.take(type);
        r.take("('',");
        return r;
    }
    std::size_t link(std::size_t id, std::string_view type, std::string_view suffix = ")") const {
        auto r = get(id,type);
        const auto target = r.ref();
        r.end(suffix);
        return target;
    }
    V xyz(std::size_t id, std::string_view type) const {
        auto r = get(id,type);
        r.take("(");
        std::istringstream in{std::string(r.text)};
        in.imbue(std::locale::classic());
        V p;
        char a, b, c, d;
        check_step((in >> p.x >> a >> p.y >> b >> p.z >> c >> d) &&
                   a == ',' && b == ',' && c == ')' && d == ')' && in.peek() == std::char_traits<char>::eof());
        return p;
    }

    MechBody body(std::size_t id) const {
        MechBody b;
        auto shell = get(link(id,"MANIFOLD_SOLID_BREP"),"CLOSED_SHELL");
        const auto faces = shell.refs();
        shell.end();
        std::map<std::size_t,std::size_t> vertices;
        for (auto fid : faces) {
            auto face = get(fid,"ADVANCED_FACE");
            const auto bounds = face.refs();
            check_step(bounds.size() == 1);
            face.take(",");
            auto frame = get(link(face.ref(),"PLANE"),"AXIS2_PLACEMENT_3D");
            face.end(",.T.)");
            const V origin = xyz(frame.ref(),"CARTESIAN_POINT");
            frame.take(",");
            const V normal = xyz(frame.ref(),"DIRECTION");
            frame.take(",");
            const V tangent = xyz(frame.ref(),"DIRECTION");
            frame.end();
            check_step(length(normal) > eps && length(cross(normal,tangent)) > eps);
            auto loop = get(link(bounds.front(),"FACE_OUTER_BOUND",",.T.)"),"EDGE_LOOP");
            auto edges = loop.refs();
            loop.end();
            auto& polygon = b.faces.emplace_back();
            std::size_t first = 0, previous = 0;
            for (auto eid : edges) {
                auto oriented = get(eid,"ORIENTED_EDGE");
                oriented.take("*,*,");
                auto edge = get(oriented.ref(),"EDGE_CURVE");
                auto start = edge.ref();
                edge.take(",");
                auto finish = edge.ref();
                edge.take(",");
                auto line = get(edge.ref(),"LINE");
                edge.end(",.T.)");
                const auto point = link(start,"VERTEX_POINT");
                check_step(line.ref() == point);
                line.take(",");
                auto vector = get(line.ref(),"VECTOR");
                line.end();
                const V dir = xyz(vector.ref(),"DIRECTION");
                vector.end(",1.)");
                const auto a = xyz(point,"CARTESIAN_POINT");
                const auto z = xyz(link(finish,"VERTEX_POINT"),"CARTESIAN_POINT");
                check_step(length(unit(z-a)-dir) < eps && std::abs(dot(normal,a-origin)) < eps &&
                           std::abs(dot(normal,z-origin)) < eps);
                const bool reverse = oriented.text == ",.F.)";
                if (reverse) std::swap(start,finish);
                else oriented.end(",.T.)");
                if (!first) first = start;
                else check_step(previous == start);
                previous = finish;
                auto [it, added] = vertices.emplace(start,b.vertices.size());
                if (added) b.vertices.push_back(reverse ? z : a);
                polygon.push_back(it->second);
            }
            check_step(previous == first && polygon.size() >= 3);
            const auto p = b.vertices[polygon.front()];
            check_step(dot(normal,cross(b.vertices[polygon[1]]-p,b.vertices[polygon.back()]-p)) > 0);
        }
        return b;
    }

public:
    std::vector<MechBody> read(std::string_view text, const std::string& name, MechGroup group) {
        const auto data = text.find("ENDSEC;\nDATA;\n");
        check_step(text.starts_with("ISO-10303-21;\nHEADER;") && data != text.npos);
        text.remove_prefix(data+std::string_view("ENDSEC;\nDATA;\n").size());
        std::size_t rep = 0, solids = 0, definition = 0;
        while (text.starts_with("#")) {
            auto pos = text.find(";\n");
            check_step(pos != text.npos);
            Record row{text.substr(0,pos)};
            text.remove_prefix(pos+2);
            auto id = row.ref();
            row.take("=");
            check_step(records.emplace(id,row.text).second);
            if (row.text.starts_with("MANIFOLD_SOLID_BREP(")) ++solids;
            else if (row.text.starts_with("ADVANCED_BREP_SHAPE_REPRESENTATION(")) {
                check_step(!rep);
                rep = id;
            } else if (row.text.starts_with("SHAPE_DEFINITION_REPRESENTATION(")) {
                row.take("SHAPE_DEFINITION_REPRESENTATION(#8,");
                definition = row.ref();
                row.end();
            } else if (id > 15) {
                constexpr std::string_view types[] = {"CARTESIAN_POINT(", "VERTEX_POINT(", "DIRECTION(",
                    "VECTOR(", "LINE(", "EDGE_CURVE(", "ORIENTED_EDGE(", "EDGE_LOOP(", "FACE_OUTER_BOUND(",
                    "AXIS2_PLACEMENT_3D(", "PLANE(", "ADVANCED_FACE(", "CLOSED_SHELL("};
                check_step(std::any_of(std::begin(types),std::end(types),
                                       [&](auto t) { return row.text.starts_with(t); }));
            }
        }
        check_step(text == "ENDSEC;\nEND-ISO-10303-21;\n" && definition == rep && solids > 0 &&
                   records[9] == "(LENGTH_UNIT() NAMED_UNIT(*) SI_UNIT(.MILLI.,.METRE.))" &&
                   records[13].find("GLOBAL_UNIT_ASSIGNED_CONTEXT((#9,#10,#11))") != text.npos &&
                   records[15] == "AXIS2_PLACEMENT_3D('',#14,$,$)" &&
                   length(xyz(14,"CARTESIAN_POINT")) == 0);
        auto shape = get(rep,"ADVANCED_BREP_SHAPE_REPRESENTATION");
        auto ids = shape.refs();
        shape.end(",#13)");
        check_step(ids.front() == 15 && ids.size() == solids+1 &&
                   std::set<std::size_t>(ids.begin(),ids.end()).size() == ids.size());
        std::vector<MechBody> result;
        for (std::size_t i = 1; i < ids.size(); ++i) {
            auto b = body(ids[i]);
            b.name = name + "#" + std::to_string(ids[i]);
            b.group = group;
            result.push_back(std::move(b));
        }
        return result;
    }
};

}  // namespace

std::vector<MechBody> load_mech_step(std::string_view step, std::string name, MechGroup group) {
    try {
        return StepReader{}.read(step,name,group);
    } catch (const BadStep&) {
        MechBody missing;
        missing.name = std::move(name);
        missing.group = group;
        missing.complete = false;
        return {missing};
    }
}

}  // namespace kr
