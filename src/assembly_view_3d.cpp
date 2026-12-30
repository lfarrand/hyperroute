// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#include "kr/assembly_view_3d.hpp"

#include "mech_geometry.hpp"
#include "strict_json.hpp"

#include <algorithm>
#include <cmath>
#include <iomanip>
#include <limits>
#include <locale>
#include <sstream>
#include <stdexcept>
#include <utility>

namespace kr {
namespace {

using namespace mech;
using Group = AssemblyGroup;
constexpr std::array group_names{"INTERNAL_PCB", "CONNECTOR", "STANDOFF", "ACTUATOR", "ENCLOSURE", "FIXTURE"};

void require(bool valid, const char* message) {
    if (!valid) throw std::invalid_argument(message);
}

bool valid_name(const std::string& s) {
    return !s.empty() && std::none_of(s.begin(), s.end(), [](unsigned char c) { return c < 32; });
}

void check_group(Group g) {
    require(static_cast<std::size_t>(g) < group_names.size(), "Unknown assembly group");
}

void check_frame(const AssemblyTransform& t) {
    require(length(t.origin) < 1e9 && std::abs(length(t.x) - 1) < 1e-12 &&
                std::abs(length(t.y) - 1) < 1e-12 && std::abs(dot(t.x, t.y)) < 1e-12 &&
                length(cross(t.x, t.y) - t.z) < 1e-12,
            "Expected a right-handed rigid mate frame");
}

struct Bounds {
    V low{1e9, 1e9, 1e9}, high{-1e9, -1e9, -1e9};
    void include(V p) {
        if (p.x < low.x) low.x = p.x;
        if (p.y < low.y) low.y = p.y;
        if (p.z < low.z) low.z = p.z;
        if (p.x > high.x) high.x = p.x;
        if (p.y > high.y) high.y = p.y;
        if (p.z > high.z) high.z = p.z;
    }
};

struct PhysicalPiece {
    std::size_t instance, piece;
    Solid geometry;
    Bounds bounds;
};

// The only clearance path. No view state is available here.
void check_piece(const std::vector<AssemblyInstance>& instances, const PhysicalPiece& a,
                 const PhysicalPiece& b, double limit, std::vector<AssemblyWitness>& findings) {
    if (a.instance == b.instance) return;
    const V ab = a.bounds.low - b.bounds.high, ba = b.bounds.low - a.bounds.high;
    if (std::max({ab.x, ab.y, ab.z, ba.x, ba.y, ba.z}) > limit) return;
    V point;
    const auto result = clearance(a.geometry, b.geometry, limit, &point);
    if (result.measured < limit)
        findings.push_back({instances[a.instance].instance_path, instances[b.instance].instance_path, a.piece,
                            b.piece, result.first.face, result.second.face, result.measured, limit, point});
}

struct CameraAxes {
    V right, up, back;
};

CameraAxes axes(const AssemblyCamera& camera) {
    const auto az = camera.azimuth_deg * radians, el = camera.elevation_deg * radians;
    const V right{-std::sin(az), std::cos(az), 0};
    const V back{std::cos(az) * std::cos(el), std::sin(az) * std::cos(el), std::sin(el)};
    return {right, cross(back, right), back};
}

}  // namespace

MechPoint AssemblyTransform::apply(MechPoint p) const {
    return origin + x * p.x + y * p.y + z * p.z;
}

MechPoint AssemblyTransform::inverse(MechPoint p) const {
    const auto d = p - origin;
    return {dot(d, x), dot(d, y), dot(d, z)};
}

AssemblyView3dController::AssemblyView3dController(std::string revision_sha256,
                                                   std::vector<AssemblyInstance> instances,
                                                   std::map<std::string, MechPoint> separation_mm,
                                                   std::vector<AssemblyMate> mates, double clearance_mm)
    : instances_(std::move(instances)), mates_(std::move(mates)) {
    require(revision_sha256.size() == 64 &&
                revision_sha256.find_first_not_of("0123456789abcdefABCDEF") == std::string::npos,
            "Expected a SHA-256 assembly revision");
    require(!instances_.empty() && std::isfinite(clearance_mm) && clearance_mm >= 0,
            "Supply assembly instances and non-negative clearance in mm");
    view_.revision_sha256 = std::move(revision_sha256);
    view_.separation_mm = std::move(separation_mm);
    for (std::size_t i = 0; i < group_names.size(); ++i) {
        const auto group = static_cast<Group>(i);
        view_.visible_groups.insert(group);
        view_.opacities[group] = group == Group::Enclosure ? 0.25 : 1;
    }

    Bounds bounds;
    std::vector<PhysicalPiece> physical;
    for (std::size_t i = 0; i < instances_.size(); ++i) {
        const auto& part = instances_[i];
        const auto& path = part.instance_path;
        require(valid_name(path) && path.front() != '/' && path.back() != '/' &&
                    path.find("//") == std::string::npos && paths_.emplace(path, i).second,
                "Expected unique non-empty instance paths");
        check_frame(part.assembled);
        check_group(part.group);
        require(view_.separation_mm.contains(part.motion_group) && !part.pieces.empty(),
                "Instance needs a motion group and closed solids");
        for (std::size_t j = 0; j < part.pieces.size(); ++j) {
            const auto& local = part.pieces[j];
            MechAssembly world;
            auto& body = world.bodies.emplace_back(local);
            for (auto& p : body.vertices) p = part.assembled.apply(local.pose.apply(p));
            body.pose = {};
            auto geometry = solid(world, 0);
            require(geometry.has_value(), "Assembly pieces must be closed convex solids");
            PhysicalPiece next{i, j, std::move(*geometry), {}};
            for (auto p : next.geometry.points) {
                next.bounds.include(p);
                bounds.include(p);
            }
            for (const auto& other : physical) check_piece(instances_, other, next, clearance_mm, witnesses_);
            physical.push_back(std::move(next));
        }
    }
    for (const auto& m : mates_)
        require(paths_.contains(m.first) && paths_.contains(m.second) && length(m.first_center) < 1e9 &&
                    length(m.second_center) < 1e9,
                "Invalid connector mate");
    view_.camera_pose.target = (bounds.low + bounds.high) * 0.5;
    view_.camera_pose.distance_mm = length(bounds.high - bounds.low) * 1.5;
    validate(view_);
    save_preset("2 Assembled");
    auto& exploded = presets_["1 Exploded"] = view_;
    exploded.spread_pct = 100;
    for (const auto& [name, delta] : view_.separation_mm)
        exploded.camera_pose.distance_mm =
            std::max(exploded.camera_pose.distance_mm, view_.camera_pose.distance_mm + 2 * length(delta));
    auto& cut = presets_["C Housing Cutaway"] = view_;
    cut.clip_plane.emplace().offset_mm = view_.camera_pose.target.x;
    auto& bottom = presets_["4 Bottom I/O"] = view_;
    bottom.camera_pose.elevation_deg = -90;
    active_ = "2 Assembled";
}

void AssemblyView3dController::validate(const AssemblyView& v) const {
    const auto& c = v.camera_pose;
    require(v.revision_sha256 == view_.revision_sha256 &&
                (v.selected_instance_path.empty() || paths_.contains(v.selected_instance_path)),
            "Unknown revision or selected instance");
    require(length(c.target) < 1e9 && std::abs(c.azimuth_deg) < 1e9 && std::abs(c.elevation_deg) <= 90 &&
                c.distance_mm > 0 && std::isfinite(c.distance_mm),
            "Invalid camera pose");
    require(v.spread_pct >= 0 && v.spread_pct <= 100, "Spread must be between 0 and 100 percent");
    require(v.separation_mm.size() == view_.separation_mm.size(), "Incomplete motion groups");
    for (const auto& [key, delta] : v.separation_mm)
        require(valid_name(key) && view_.separation_mm.contains(key) && length(delta) < 1e9,
                "Invalid separation group or vector");
    for (auto g : v.visible_groups) check_group(g);
    require(v.opacities.size() == group_names.size(), "Incomplete opacity settings");
    for (const auto& [g, alpha] : v.opacities) {
        check_group(g);
        require(alpha >= 0 && alpha <= 1, "Opacity must be between 0 and 1");
    }
    if (v.clip_plane) {
        const double n = length(v.clip_plane->normal);
        require(n > 0 && std::isfinite(n) && std::isfinite(v.clip_plane->offset_mm), "Invalid section plane");
        for (auto g : v.clip_plane->clip_groups) check_group(g);
    }
}

void AssemblyView3dController::set_view(AssemblyView view) {
    validate(view);
    view_ = std::move(view);
    from_.reset();
    active_.clear();
}

void AssemblyView3dController::set_spread(double percent) {
    auto next = view_;
    next.spread_pct = percent;
    set_view(std::move(next));
}

namespace {

AssemblyTransform displayed(const AssemblyInstance& part, const AssemblyView& view) {
    auto t = part.assembled;
    if (view.spread_pct != 0)
        t.origin = t.origin + view.separation_mm.at(part.motion_group) * (view.spread_pct / 100);
    return t;
}

}  // namespace

AssemblyTransform AssemblyView3dController::display_transform(std::size_t i) const {
    return displayed(instances_.at(i), view_);
}

void AssemblyView3dController::save_preset(const std::string& name) {
    require(valid_name(name), "Enter a preset name without control characters");
    presets_[name] = view_;
}

void AssemblyView3dController::recall(const std::string& name, bool reduce_motion) {
    destination_ = presets_.at(name);
    active_ = name;
    from_ = view_;
    // For a section entering or leaving the scene, start or finish at the
    // last retained vertex of the affected groups in the unclipped view.
    const auto& start = from_->clip_plane;
    const auto& end = destination_.clip_plane;
    if (!reduce_motion && start.has_value() != end.has_value()) {
        const auto& plane = start ? *start : *end;
        const V n = unit(plane.normal);
        open_offset_mm_ = plane.offset_mm;
        for (const auto& part : instances_) {
            if (!plane.clip_groups.contains(part.group)) continue;
            const auto pose = displayed(part, start ? destination_ : *from_);
            for (const auto& piece : part.pieces)
                for (auto p : piece.vertices)
                    open_offset_mm_ = std::max(open_offset_mm_, dot(n, pose.apply(piece.pose.apply(p))));
        }
    }
    advance(0, reduce_motion);
}

void AssemblyView3dController::advance(double progress, bool reduce_motion) {
    require(progress >= 0 && progress <= 1, "Expected transition progress between 0 and 1");
    if (!from_) return;
    if (reduce_motion || progress == 1) {
        view_ = destination_;
        from_.reset();
        return;
    }
    const auto blend = [progress](double a, double b) { return std::lerp(a, b, progress); };
    const auto& start = from_->clip_plane;
    const auto& end = destination_.clip_plane;
    view_.clip_plane = start;
    if (progress > 0 && (start || end)) {
        auto plane = start ? *start : *end;
        if (start && end) {
            const V n = unit(start->normal) * (1 - progress) + unit(end->normal) * progress;
            if (length(n) > eps) plane.normal = unit(n);
        }
        plane.offset_mm =
            blend(start ? start->offset_mm : open_offset_mm_, end ? end->offset_mm : open_offset_mm_);
        view_.clip_plane = std::move(plane);
    }
    const auto& a = from_->camera_pose;
    const auto& b = destination_.camera_pose;
    view_.camera_pose = {a.target * (1 - progress) + b.target * progress,
                         a.azimuth_deg + progress * std::remainder(b.azimuth_deg - a.azimuth_deg, 360),
                         blend(a.elevation_deg, b.elevation_deg), blend(a.distance_mm, b.distance_mm)};
    view_.spread_pct = blend(from_->spread_pct, destination_.spread_pct);
    for (auto& [g, alpha] : view_.opacities)
        alpha = blend(from_->opacities.at(g), destination_.opacities.at(g));
    for (auto& [g, delta] : view_.separation_mm)
        delta = from_->separation_mm.at(g) * (1 - progress) + destination_.separation_mm.at(g) * progress;
}

namespace {

using Triangle = std::array<V, 3>;

struct DrawPiece {
    AssemblyFrame& frame;
    std::size_t index;
    double alpha;
    bool housing;
    V eye, back;

    void emit(Triangle tri, bool cap = false) const {
        const V normal = cross(tri[1] - tri[0], tri[2] - tri[0]);
        if (length(normal) <= eps * eps) return;
        const V center = (tri[0] + tri[1] + tri[2]) * (1.0 / 3);
        double rim = 0;
        if (housing && alpha < 1 && !cap) {
            const auto grazing = 1 - std::min(1.0, std::abs(dot(unit(normal), back)));
            rim = 0.55 * grazing * grazing * grazing * grazing * grazing;
        }
        frame.triangles.push_back({index, tri, cap, dot(eye - center, back), alpha, rim, alpha == 1});
    }
};

// A closed convex piece has one convex section. Work per piece so a port
// between the walls never acquires a cap spanning the opening.
struct SectionBuilder {
    V n;
    double offset;
    std::vector<V> loop;

    double distance(V p) const {
        const double d = dot(n, p) - offset;
        return std::abs(d) <= eps ? 0 : d;
    }

    void clip(const DrawPiece& draw, const Triangle& tri) {
        std::array<V, 4> kept;
        std::size_t count = 0;
        for (std::size_t i = 0; i < 3; ++i) {
            const V a = tri[i], b = tri[(i + 1) % 3];
            const double da = distance(a), db = distance(b);
            if (da <= 0) kept[count++] = a;
            if (da == 0) loop.push_back(a);
            if ((da < 0 && db > 0) || (db < 0 && da > 0)) {
                // Evaluate from the retained endpoint on both neighbouring triangles.
                const V cut = da < 0 ? a + (b - a) * (da / (da - db)) : b + (a - b) * (db / (db - da));
                kept[count++] = cut;
                loop.push_back(cut);
            }
        }
        for (std::size_t i = 2; i < count; ++i) draw.emit({kept[0], kept[i - 1], kept[i]});
    }

    void cap(const DrawPiece& draw) {
        // Shared edges intersect at identical points. Retain collinear
        // diagonal hits so cap and side triangles share every boundary edge.
        std::sort(loop.begin(), loop.end(),
                  [](V a, V b) { return std::array{a.x, a.y, a.z} < std::array{b.x, b.y, b.z}; });
        loop.erase(std::unique(loop.begin(), loop.end(),
                               [](V a, V b) { return a.x == b.x && a.y == b.y && a.z == b.z; }),
                   loop.end());
        if (loop.size() < 3) return;
        V center{};
        for (auto p : loop) center = center + p;
        center = center * (1.0 / loop.size());
        const V u = unit(cross(std::abs(n.x) < 0.9 ? V{1, 0, 0} : V{0, 1, 0}, n));
        const V v = cross(n, u);
        auto angle = [&](V p) { return std::atan2(dot(p - center, v), dot(p - center, u)); };
        std::sort(loop.begin(), loop.end(), [&](V a, V b) { return angle(a) < angle(b); });
        for (std::size_t i = 0; i < loop.size(); ++i)
            draw.emit({center, loop[i], loop[(i + 1) % loop.size()]}, true);
        draw.frame.sections.push_back({draw.index, std::move(loop)});
    }
};

void draw_solid(const DrawPiece& draw, const MechBody& body, const AssemblyTransform& pose,
                const AssemblySection* plane) {
    auto points = body.vertices;
    for (V& p : points) p = pose.apply(body.pose.apply(p));
    std::optional<SectionBuilder> section;
    if (plane) {
        section.emplace(SectionBuilder{unit(plane->normal), plane->offset_mm, {}});
        bool inside = false, outside = false;
        for (V p : points) {
            const auto d = section->distance(p);
            inside |= d < 0;
            outside |= d > 0;
        }
        if (!inside) return;
        if (!outside) section.reset();
    }
    for (const auto& f : body.faces) {
        for (std::size_t i = 2; i < f.size(); ++i) {
            const Triangle tri{points[f[0]], points[f[i - 1]], points[f[i]]};
            if (section)
                section->clip(draw, tri);
            else
                draw.emit(tri);
        }
    }
    if (section) section->cap(draw);
}

// Two-sided ray/triangle test, including newly exposed section caps.
std::optional<double> intersect(V origin, V direction, const Triangle& tri) {
    const V a = tri[1] - tri[0], b = tri[2] - tri[0], p = cross(direction, b);
    const double det = dot(a, p);
    if (std::abs(det) <= 1e-14 * length(a) * length(b)) return {};
    const V t = origin - tri[0], q = cross(t, a);
    const double u = dot(t, p) / det, v = dot(direction, q) / det;
    const double d = dot(b, q) / det;
    if (u < 0 || v < 0 || u + v > 1 || d < 0) return {};
    return d;
}

}  // namespace

AssemblyFrame AssemblyView3dController::frame() const {
    AssemblyFrame result;
    const auto& camera = view_.camera_pose;
    const V back = axes(camera).back;
    const V eye = camera.target + back * camera.distance_mm;
    auto visible = [&](Group g) { return view_.visible_groups.contains(g) && view_.opacities.at(g) > 0; };
    for (std::size_t i = 0; i < instances_.size(); ++i) {
        const auto& item = instances_[i];
        const auto g = item.group;
        if (!visible(g)) continue;
        const auto pose = display_transform(i);
        const auto& clip = view_.clip_plane;
        const auto* plane = clip && clip->clip_groups.contains(g) ? &*clip : nullptr;
        const DrawPiece draw{result, i, view_.opacities.at(g), g == Group::Enclosure, eye, back};
        for (const auto& piece : item.pieces) draw_solid(draw, piece, pose, plane);
    }
    auto& triangles = result.triangles;
    const auto ghosts = std::stable_partition(triangles.begin(), triangles.end(),
                                              [](const auto& t) { return t.depth_write; });
    std::stable_sort(ghosts, triangles.end(),
                     [](const auto& a, const auto& b) { return a.depth_mm > b.depth_mm; });
    if (view_.spread_pct > 0) {
        for (const auto& m : mates_) {
            const auto a = paths_.at(m.first), b = paths_.at(m.second);
            if (!visible(instances_[a].group) || !visible(instances_[b].group)) continue;
            const V start = display_transform(a).apply(m.first_center);
            const V end = display_transform(b).apply(m.second_center);
            if (length(start - end) > eps) result.guides.push_back({start, end});
        }
    }
    result.markers = witnesses_;
    return result;
}

std::optional<AssemblyPick> AssemblyView3dController::pick(MechPoint origin, MechPoint direction) const {
    require(length(origin) < 1e9 && length(direction) > 0 && std::isfinite(length(direction)),
            "Invalid pick ray");
    direction = unit(direction);
    double nearest = std::numeric_limits<double>::infinity();
    std::optional<AssemblyPick> hit;
    for (const auto& tri : frame().triangles) {
        const auto d = intersect(origin, direction, tri.vertices);
        if (!d || *d >= nearest) continue;
        nearest = *d;
        const auto& part = instances_[tri.instance];
        const V display = origin + direction * nearest;
        const V local = display_transform(tri.instance).inverse(display);
        hit = AssemblyPick{part.instance_path, display, local, part.assembled.apply(local)};
    }
    return hit;
}

namespace {

std::ostringstream output() {
    std::ostringstream out;
    out.imbue(std::locale::classic());
    out << std::setprecision(std::numeric_limits<double>::max_digits10);
    return out;
}

void point(std::ostream& out, V v) {
    out << '[' << v.x << ',' << v.y << ',' << v.z << ']';
}

template <class Range, class Write> void list(std::ostream& out, const Range& values, Write write) {
    out << '[';
    bool first = true;
    for (const auto& v : values) {
        if (!first) out << ',';
        first = false;
        write(v);
    }
    out << ']';
}

const char* group_name(Group g) {
    return group_names.at(static_cast<std::size_t>(g));
}

using Json = detail::JsonValue;
using Kind = Json::Kind;

const Json& field(const Json& j, const char* key, Kind kind) {
    const auto it = j.obj_val.find(key);
    require(it != j.obj_val.end() && it->second.kind == kind, "Missing or mistyped preset field");
    return it->second;
}

double number(const Json& j) {
    require(j.kind == Kind::Number, "Expected a preset number");
    return j.num_val;
}

V read_point(const Json& j) {
    const auto& a = j.arr_val;
    require(a.size() == 3, "Expected a 3D coordinate");
    return {number(a[0]), number(a[1]), number(a[2])};
}

Group read_group(const std::string& name) {
    const auto it = std::find(group_names.begin(), group_names.end(), name);
    require(it != group_names.end(), "Unknown preset group");
    return static_cast<Group>(it - group_names.begin());
}

std::set<Group> read_groups(const Json& j) {
    std::set<Group> result;
    for (const auto& g : j.arr_val)
        require(result.insert(read_group(g.str_val)).second, "Duplicate preset group");
    return result;
}

}  // namespace

std::string AssemblyView3dController::encode(const std::string& name, const AssemblyView& v) const {
    auto out = output();
    const auto& c = v.camera_pose;
    out << R"({"name":)" << std::quoted(name) << R"(,"revision_sha256":)" << std::quoted(v.revision_sha256)
        << R"(,"instance_paths":)";
    list(out, paths_, [&](const auto& p) { out << std::quoted(p.first); });
    out << R"(,"camera_pose":{"target":)";
    point(out, c.target);
    out << R"(,"azimuth_deg":)" << c.azimuth_deg << R"(,"elevation_deg":)" << c.elevation_deg
        << R"(,"distance_mm":)" << c.distance_mm << R"(},"spread_pct":)" << v.spread_pct
        << R"(,"separation_mm":{)";
    bool first = true;
    for (const auto& [key, delta] : v.separation_mm) {
        if (!first) out << ',';
        first = false;
        out << std::quoted(key) << ':';
        point(out, delta);
    }
    out << R"(},"visible_groups":)";
    const auto group = [&](Group g) { out << std::quoted(group_name(g)); };
    list(out, v.visible_groups, group);
    out << R"(,"opacities":{)";
    first = true;
    for (const auto& [g, alpha] : v.opacities) {
        if (!first) out << ',';
        first = false;
        group(g);
        out << ':' << alpha;
    }
    out << R"(},"clip_plane":)";
    if (v.clip_plane) {
        out << R"({"normal":)";
        point(out, v.clip_plane->normal);
        out << R"(,"offset_mm":)" << v.clip_plane->offset_mm << R"(,"clip_groups":)";
        list(out, v.clip_plane->clip_groups, group);
        out << '}';
    } else
        out << "null";
    out << R"(,"selected_instance_path":)" << std::quoted(v.selected_instance_path) << R"(,"label_mask":)"
        << v.label_mask << '}';
    return out.str();
}

std::string AssemblyView3dController::preset_json(const std::string& name) const {
    return encode(name, presets_.at(name));
}

AssemblyPresetReport AssemblyView3dController::load_preset(std::string_view json) {
    Json root;
    std::string error;
    if (!detail::StrictJsonParser(json).parse(root, error)) throw std::invalid_argument(error);
    const auto& name = field(root, "name", Kind::String).str_val;
    require(valid_name(name), "Invalid preset name");
    AssemblyView v;
    v.revision_sha256 = field(root, "revision_sha256", Kind::String).str_val;
    v.selected_instance_path = field(root, "selected_instance_path", Kind::String).str_val;
    AssemblyPresetReport report;
    report.revision_mismatch = v.revision_sha256 != view_.revision_sha256;
    std::set<std::string> saved;
    for (const auto& p : field(root, "instance_paths", Kind::Array).arr_val) {
        require(valid_name(p.str_val) && saved.insert(p.str_val).second, "Invalid preset path list");
        if (!paths_.contains(p.str_val)) report.missing_instances.push_back(p.str_val);
    }
    require(v.selected_instance_path.empty() || saved.contains(v.selected_instance_path),
            "Selected instance is absent from preset");
    if (!report.loaded()) return report;
    require(saved.size() == paths_.size(), "Incomplete preset path list");
    const auto& camera = field(root, "camera_pose", Kind::Object);
    v.camera_pose = {read_point(field(camera, "target", Kind::Array)),
                     field(camera, "azimuth_deg", Kind::Number).num_val,
                     field(camera, "elevation_deg", Kind::Number).num_val,
                     field(camera, "distance_mm", Kind::Number).num_val};
    v.spread_pct = field(root, "spread_pct", Kind::Number).num_val;
    for (const auto& [key, value] : field(root, "separation_mm", Kind::Object).obj_val)
        v.separation_mm.emplace(key, read_point(value));
    v.visible_groups = read_groups(field(root, "visible_groups", Kind::Array));
    for (const auto& [key, value] : field(root, "opacities", Kind::Object).obj_val)
        v.opacities.emplace(read_group(key), number(value));
    const auto plane = root.obj_val.find("clip_plane");
    require(plane != root.obj_val.end(), "Missing clip plane");
    if (const auto& p = plane->second; p.kind != Kind::Null) {
        v.clip_plane = AssemblySection{read_point(field(p, "normal", Kind::Array)),
                                       field(p, "offset_mm", Kind::Number).num_val,
                                       read_groups(field(p, "clip_groups", Kind::Array))};
    }
    const auto& mask = field(root, "label_mask", Kind::Number);
    require(mask.is_int && mask.int_val >= 0 && mask.int_val <= std::numeric_limits<std::uint32_t>::max(),
            "Invalid label mask");
    v.label_mask = static_cast<std::uint32_t>(mask.int_val);
    validate(v);
    presets_[name] = std::move(v);
    return report;
}

std::string AssemblyView3dController::scene_json() const {
    auto out = output();
    const auto f = frame();
    out << R"({"view":)" << encode(active_, view_) << R"(,"instances":)";
    list(out, paths_, [&](const auto& entry) {
        const auto& [path, i] = entry;
        const auto& part = instances_[i];
        const auto& a = part.assembled;
        out << R"({"path":)" << std::quoted(path) << R"(,"group":)" << std::quoted(group_name(part.group))
            << R"(,"motion_group":)" << std::quoted(part.motion_group) << R"(,"assembled":)";
        list(out, std::array{a.origin, a.x, a.y, a.z}, [&](V p) { point(out, p); });
        out << R"(,"display_origin":)";
        point(out, display_transform(i).origin);
        out << '}';
    });
    out << R"(,"guides":)";
    list(out, f.guides, [&](const auto& line) { list(out, line, [&](V p) { point(out, p); }); });
    out << R"(,"sections":)";
    list(out, f.sections, [&](const AssemblyLoop& loop) {
        out << R"({"path":)" << std::quoted(instances_[loop.instance].instance_path) << R"(,"loop":)";
        list(out, loop.vertices, [&](V p) { point(out, p); });
        out << '}';
    });
    out << R"(,"markers":)";
    list(out, f.markers, [&](const AssemblyWitness& w) {
        out << R"({"first":)" << std::quoted(w.first) << R"(,"second":)" << std::quoted(w.second)
            << R"(,"pieces":[)" << w.first_piece << ',' << w.second_piece << R"(],"faces":[)" << w.first_face
            << ',' << w.second_face << R"(],"gap_mm":)" << w.gap_mm << R"(,"limit_mm":)" << w.limit_mm
            << R"(,"assembled_point":)";
        point(out, w.assembled_point);
        out << '}';
    });
    out << '}';
    return out.str();
}

std::string AssemblyView3dController::snapshot_obj() const {
    const auto f = frame();
    auto out = output();
    out << "# Display snapshot in mm\n";
    auto vertex = [&](V p) { out << "v " << p.x << ' ' << p.y << ' ' << p.z << '\n'; };
    for (const auto& t : f.triangles) {
        out << "# " << instances_[t.instance].instance_path << "\ng part_" << t.instance
            << (t.cap ? "_section\n" : "_surface\n");
        for (auto p : t.vertices) vertex(p);
        out << "f -3 -2 -1\n";
    }
    out << "g guides\n";
    for (const auto& line : f.guides) {
        vertex(line[0]);
        vertex(line[1]);
        out << "l -2 -1\n";
    }
    out << "g interference\n";
    for (const auto& m : f.markers) {
        vertex(m.assembled_point);
        out << "p -1\n";
    }
    return out.str();
}

std::string AssemblyView3dController::snapshot_svg() const {
    auto f = frame();
    // SVG has no depth buffer. Paint both passes from far to near so an
    // opaque foreground board can cover the rear wall of a ghosted case.
    std::stable_sort(f.triangles.begin(), f.triangles.end(),
                     [](const auto& a, const auto& b) { return a.depth_mm > b.depth_mm; });
    constexpr std::array colors{"#247b61", "#b8863c", "#778699", "#556171", "#7292ad", "#46516a"};
    const auto basis = axes(view_.camera_pose);
    const auto project = [&](V p) {
        const V d = p - view_.camera_pose.target;
        return V{dot(d, basis.right), -dot(d, basis.up), 0};
    };
    Bounds bounds;
    bounds.include({});
    for (const auto& t : f.triangles)
        for (auto p : t.vertices) bounds.include(project(p));
    for (const auto& line : f.guides)
        for (auto p : line) bounds.include(project(p));
    for (const auto& m : f.markers) bounds.include(project(m.assembled_point));
    const auto size = bounds.high - bounds.low;
    const double pad = std::max(0.1, length(size) * 0.04);
    auto out = output();
    out << R"(<svg xmlns="http://www.w3.org/2000/svg" viewBox=")" << bounds.low.x - pad << ' '
        << bounds.low.y - pad << ' ' << size.x + 2 * pad << ' ' << size.y + 2 * pad << "\">\n";
    auto points = [&](const auto& vertices) {
        for (auto p : vertices) {
            const auto q = project(p);
            out << q.x << ',' << q.y << ' ';
        }
    };
    for (const auto& t : f.triangles) {
        out << "<polygon data-instance=\"" << t.instance << "\" class=\"" << (t.cap ? "section" : "surface")
            << "\" fill=\""
            << (t.cap ? "#e8a13b" : colors.at(static_cast<std::size_t>(instances_[t.instance].group)))
            << "\" fill-opacity=\"" << t.opacity + (1 - t.opacity) * t.rim << "\" points=\"";
        points(t.vertices);
        out << "\"/>\n";
    }
    for (const auto& line : f.guides) {
        out << "<polyline stroke=\"currentColor\" opacity=\"0.4\" stroke-width=\"" << pad / 15
            << "\" stroke-dasharray=\"" << pad / 4 << "\" points=\"";
        points(line);
        out << "\"/>\n";
    }
    for (const auto& m : f.markers) {
        const auto p = project(m.assembled_point);
        out << "<circle class=\"interference\" cx=\"" << p.x << "\" cy=\"" << p.y << "\" r=\"" << pad / 2
            << "\" fill=\"#d22134\" stroke=\"white\" stroke-width=\"" << pad / 9 << "\"><title>Clearance "
            << m.gap_mm << " mm</title></circle>\n";
    }
    out << "</svg>\n";
    return out.str();
}

}  // namespace kr
