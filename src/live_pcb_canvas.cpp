// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#include "kr/live_pcb_canvas.hpp"

#include "kr/portable_from_chars.hpp"
#include "kr/placement_io.hpp"
#include "kr/rigid_flex_audit.hpp"
#include "mech_geometry.hpp"

#include <algorithm>
#include <stdexcept>

namespace kr {
namespace {
using namespace mech;

MechBody prism(std::string name, std::vector<Vec2> ring, double height) {
    MechBody body;
    body.name = std::move(name);
    const auto n = ring.size();
    double area = 0;
    for (size_t i = 0; i < n; ++i)
        area += cross(ring[i], ring[(i + 1) % n]);
    if (area < 0) std::reverse(ring.begin(), ring.end());
    for (double z : {0., height})
        for (auto p : ring)
            body.vertices.push_back({p.x, p.y, z});
    body.faces.resize(2);
    for (size_t i = 0; i < n; ++i) {
        const auto j = (i + 1) % n;
        body.faces[0].push_back(n - 1 - i);
        body.faces[1].push_back(i + n);
        body.faces.push_back({i, j, j + n, i + n});
    }
    return body;
}

AssemblyTransform rotated(AssemblyTransform t, double angle) {
    const MechPose r{{0, 0, angle}, {}};
    return {t.origin, r.apply(t.x), r.apply(t.y), r.apply(t.z)};
}
} // namespace

LivePcbCanvas::LivePcbCanvas(std::vector<AssemblyInstance> scene) : scene_(std::move(scene)) {
    if (!scene_.empty()) index_.emplace(scene_);
}

AssemblyTransform LivePcbCanvas::pose(const std::string& path) const {
    if (auto it = frame_.poses.find(path); it != frame_.poses.end()) return it->second;
    auto it = std::ranges::find(scene_, path, &AssemblyInstance::instance_path);
    if (it == scene_.end()) throw std::invalid_argument("Unknown canvas instance");
    return it->assembled;
}

Vec2 LivePcbCanvas::project(MechPoint p) const {
    double x = p.x - view.focus_x_nm / 1e6, y = p.y - view.focus_y_nm / 1e6;
    if (view.mode == CanvasViewMode::View2D) return {x * view.pixels_per_mm, y * view.pixels_per_mm};
    const double a = yaw_deg * radians, b = elevation_deg * radians;
    return {(x * std::cos(a) - y * std::sin(a)) * view.pixels_per_mm,
            ((x * std::sin(a) + y * std::cos(a)) * std::sin(b) - p.z * std::cos(b)) * view.pixels_per_mm};
}

Vec2 LivePcbCanvas::board_delta(Vec2 pixels) const {
    const double x = pixels.x / view.pixels_per_mm, y = pixels.y / view.pixels_per_mm;
    if (view.mode == CanvasViewMode::View2D) return {x, y};
    const double a = yaw_deg * radians, d = y / std::sin(elevation_deg * radians);
    return {x * std::cos(a) + d * std::sin(a), d * std::cos(a) - x * std::sin(a)};
}

std::vector<LiveFace> LivePcbCanvas::faces() const {
    std::vector<LiveFace> result;
    const double a = yaw_deg * radians, b = elevation_deg * radians;
    const V eye = view.mode == CanvasViewMode::View2D
                      ? V{0, 0, 1}
                      : V{std::sin(a) * std::cos(b), std::cos(a) * std::cos(b), std::sin(b)};
    for (const auto& part : scene_) {
        const auto& id = part.instance_path;
        const auto& t = frame_.poses.contains(id) ? frame_.poses.at(id) : part.assembled;
        for (size_t i = 0; i < part.pieces.size(); ++i) {
            const auto& body = part.pieces[i];
            std::vector<V> vertices;
            for (auto v : body.vertices)
                vertices.push_back(t.apply(body.pose.apply(v)));
            for (size_t j = 0; j < body.faces.size(); ++j) {
                const auto& face = body.faces[j];
                const auto p = vertices[face[0]];
                bool warning = std::ranges::any_of(query().contacts, [&](const auto& hit) {
                    return (hit.first == id && hit.first_piece == i && hit.first_face == j) ||
                           (hit.second == id && hit.second_piece == i && hit.second_face == j);
                });
                if (!warning && dot(cross(vertices[face[1]] - p, vertices[face.back()] - p), eye) <= 0)
                    continue;
                LiveFace f{id, {}, 0, warning};
                for (auto k : face) {
                    f.pixels.push_back(project(vertices[k]));
                    f.depth += dot(eye, vertices[k]) / face.size();
                }
                result.push_back(std::move(f));
            }
        }
    }
    std::stable_sort(result.begin(), result.end(), [](const LiveFace& l, const LiveFace& r) {
        return std::tie(l.warning, l.depth) < std::tie(r.warning, r.depth);
    });
    return result;
}

// Keep the BVH unchanged during a drag. Rebuild only when the active
// instance changes or when the user adds geometry.
void LivePcbCanvas::settle() {
    if (frame_.poses.empty()) return;
    for (auto& part : scene_)
        if (frame_.poses.contains(part.instance_path)) part.assembled = frame_.poses.at(part.instance_path);
    index_.emplace(scene_);
    frame_ = {};
}

void LivePcbCanvas::import(std::string_view bytes, std::string path, AssemblyGroup group,
                           AssemblyTransform at) {
    if (report_) throw std::invalid_argument("Load all solids before the fold sequence");
    auto pieces = canvas_model(
        bytes, path, group == AssemblyGroup::Enclosure ? MechGroup::Enclosure : MechGroup::Connectors);
    auto next = scene_;
    for (auto& part : next)
        if (frame_.poses.contains(part.instance_path)) part.assembled = frame_.poses.at(part.instance_path);
    auto it = std::ranges::find(next, path, &AssemblyInstance::instance_path);
    if (it == next.end())
        next.push_back({path, group, path, at, std::move(pieces)});
    else {
        it->group = group;
        it->pieces = std::move(pieces);
    }
    CanvasCollision check(next);
    const auto placed = std::ranges::find(next, path, &AssemblyInstance::instance_path)->assembled;
    auto q = check.drag({{path, placed}}, clearance_mm);
    scene_ = std::move(next);
    index_ = std::move(check);
    frame_ = {{}, std::move(q)};
    view.selection = {path};
}

void LivePcbCanvas::select(const std::string& path) {
    const auto at = pose(path);
    if (!report_) {
        settle();
        frame_.query = index_->drag({{path, at}}, clearance_mm);
    }
    view.selection = {path};
}

void LivePcbCanvas::drag(MechPoint delta, double turn) {
    if (report_ || view.selection.size() != 1)
        throw std::invalid_argument("Select one part on the flat board");
    const auto& path = *view.selection.begin();
    auto t = rotated(pose(path), turn);
    t.origin = t.origin + delta;
    CanvasPoses changed{{path, t}};
    auto hits = index_->drag(changed, clearance_mm);
    frame_ = {std::move(changed), std::move(hits)};
}

void LivePcbCanvas::folds(std::string_view text, double thickness) {
    const auto spec = parse_rigid_flex(text);
    if (!spec.fold_sequence || report_ || !(thickness > 0)) throw std::invalid_argument("Invalid fold input");
    auto next = scene_;
    const auto& seq = *spec.fold_sequence;
    auto region = [](size_t i) { return "region-" + std::to_string(i); };
    for (auto& part : next) {
        if (frame_.poses.contains(part.instance_path)) part.assembled = frame_.poses.at(part.instance_path);
        const auto owner = seq.bodies.at(part.pieces.front().name);
        for (const auto& piece : part.pieces)
            if (seq.bodies.at(piece.name) != owner) throw std::invalid_argument("A part cannot span a hinge");
        part.motion_group = owner ? region(*owner) : "fixed";
    }
    std::set<size_t> regions{seq.root_region};
    for (auto& step : seq.steps)
        regions.insert(step.child);
    for (auto i : regions) {
        auto id = region(i);
        std::vector<Vec2> ring;
        for (auto p : spec.stackup_zones.at(i).polygon_nm)
            ring.push_back({p.x / 1e6, p.y / 1e6});
        if (ring.size() > 1 && ring.front().x == ring.back().x && ring.front().y == ring.back().y)
            ring.pop_back();
        auto board = prism(id, ring, thickness);
        board.pose.translation.z = -thickness;
        if (seq.bodies.at(id) != i) throw std::invalid_argument("Incorrect region attachment");
        next.push_back({id, AssemblyGroup::InternalPcb, id, {}, {std::move(board)}});
    }
    CanvasCollision check(next);
    auto report = check.sweep(text, {clearance_mm});
    if (report.status == FoldStatus::Unknown) throw std::invalid_argument(report.unknown);
    // Compose child transforms first. Apply angles in sidecar order.
    std::vector<CanvasHinge> hinges;
    std::vector<size_t> order;
    auto collect = [&](auto& self, size_t parent) -> std::set<std::string> {
        std::set<std::string> groups{region(parent)};
        for (size_t i = 0; i < seq.steps.size(); ++i) {
            const auto& step = seq.steps[i];
            if (step.parent != parent) continue;
            auto children = self(self, step.child);
            groups.insert(children.begin(), children.end());
            const auto& bend = spec.bend_zones.at(step.bend);
            const auto a = bend.axis_start_nm, b = bend.axis_end_nm;
            hinges.push_back({{a.x / 1e6, a.y / 1e6, step.neutral_z_nm / 1e6},
                              {(b.x - a.x) / 1e6, (b.y - a.y) / 1e6, 0},
                              bend.angle_deg,
                              children,
                              step.radius_nm / 1e6});
            order.push_back(i);
        }
        return groups;
    };
    collect(collect, seq.root_region);
    scene_ = std::move(next);
    index_ = std::move(check);
    report_ = std::move(report);
    hinges_ = std::move(hinges);
    order_ = std::move(order);
    scrub(0);
}

void LivePcbCanvas::scrub(double fraction) {
    if (!report_ || !(fraction >= 0 && fraction <= 1)) throw std::invalid_argument("Invalid fold position");
    auto steps = hinges_;
    for (size_t i = 0; i < steps.size(); ++i)
        steps[i].degrees *= std::clamp(fraction * steps.size() - order_[i], 0., 1.);
    frame_ = index_->scrub(steps, 1, clearance_mm);
    fraction_ = fraction;
}

LiveBoard::LiveBoard(const KiCadPcb& board) {
    const auto placement = extract_placement_board(board);
    thickness_mm = board.stackup.board_thickness_um.value_or(1600) / 1000.;
    outlines_mm = placement.outlines;
    for (auto& ring : outlines_mm)
        for (auto& p : ring)
            p = p * .001;
    std::vector<AssemblyInstance> scene;
    // The preview starts with courtyard envelopes. Do not open paths in
    // footprint metadata. The user can replace each envelope with a solid.
    for (const auto& p : placement.parts) {
        if (p.pads.size() == 1 && is_mounting_hole_placement_pad(p, p.pads.front())) continue;
        auto box = p.assembly_envelope().bbox_um;
        if (box.empty())
            for (const auto& pad : p.pads) {
                const double r = norm(pad.size_um) * .5;
                box.add(pad.position_um - Vec2{r, r});
                box.add(pad.position_um + Vec2{r, r});
            }
        double x = .5, y = .5, height = 1;
        if (!box.empty()) {
            x = std::max({x, p.x_um - box.x0, box.x1 - p.x_um}) / 1000.;
            y = std::max({y, p.y_um - box.y0, box.y1 - p.y_um}) / 1000.;
        }
        if (auto it = p.fields.find("Height"); it != p.fields.end()) {
            auto& text = it->second;
            double h = 0;
            if (from_chars_double(text.data(), text.data() + text.size(), h).ec == std::errc{} && h > 0)
                height = h;
        }
        if (std::fmod(std::abs(p.angle_deg), 180.) == 90) std::swap(x, y);
        if (!(x < 2147 && y < 2147)) throw std::invalid_argument("Part exceeds the IDX coordinate range");
        host.parts[p.uuid] = {p.reference, {int(std::ceil(x * 1e6)), int(std::ceil(y * 1e6))}};
        const bool back = p.side == PlacementSide::Back;
        AssemblyTransform at;
        at.origin = {p.x_um / 1000, p.y_um / 1000, back ? -thickness_mm : 0.};
        if (back) {
            at.y.y = -1;
            at.z.z = -1;
        }
        auto body = prism(p.reference, {{-x, -y}, {x, -y}, {x, y}, {-x, y}}, height);
        body.group = MechGroup::Connectors;
        scene.push_back(
            {p.reference, AssemblyGroup::Connector, p.reference, rotated(at, -p.angle_deg), {body}});
    }
    canvas = LivePcbCanvas(std::move(scene));
    const auto bounds = placement.outline_bbox();
    if (!bounds.empty()) {
        canvas.view.focus_x_nm = std::llround((bounds.x0 + bounds.x1) * 500);
        canvas.view.focus_y_nm = std::llround((bounds.y0 + bounds.y1) * 500);
        canvas.view.pixels_per_mm = 400000 / std::max({1., bounds.x1 - bounds.x0, bounds.y1 - bounds.y0});
    }
    try {
        IdxRevision revision;
        revision.files.board = board.raw_text;
        host.board = idx_baseline(revision, "canvas");
        McadReviewPanel validate(host);
    } catch (const std::exception& error) {
        idx_error = error.what();
    }
}

} // namespace kr
