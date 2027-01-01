// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#include "kr/ai_vlm_board_critique.hpp"

#include "kr/ai_visual_lasso.hpp"
#include "kr/input_sha256.hpp"
#include "kr/live_view.hpp"

#include <algorithm>
#include <array>
#include <charconv>
#include <cmath>
#include <stdexcept>
#include <utility>

namespace kr::ai_vlm {
namespace {
constexpr std::array views{"Copper2D", "Assembly3D", "ThermalIR", "EmFieldSlice", "Schematic"};
constexpr std::array claims{"Observation", "SwitchingLoop", "ReturnPath", "PeakTemperature", "EmPeak", "Clearance"};
constexpr std::array kinds{"Component", "Pad", "Segment", "Via", "Silkscreen", "Polarity", "SplitPlane", "ThermalCell", "Pin", "Drawing", "Pour"};
constexpr std::array labels{"GeometryAndPhysicsVerified", "VisualObservationUnverified", "RejectedHallucination"};
constexpr std::string_view hex = "0123456789abcdef";
constexpr double tolerance_mm = 0.05;

bool finite(Vec2 p) {
    return std::isfinite(p.x) && std::isfinite(p.y);
}

bool valid(Box b) {
    return finite({b.x0, b.y0}) && finite({b.x1, b.y1}) && !b.empty();
}

struct Axis {
    double low, high, origin, scale;
    std::uint32_t start, size;
};

// Clip in world space first so subpixel rounding cannot admit an extra object.
Axis axis(double low, double high, double origin, double scale, std::uint32_t extent, bool reverse) {
    const double end = origin + extent / scale;
    low = std::max(low, origin);
    high = std::min(high, end);
    if (!std::isfinite(origin) || !std::isfinite(end) || !(low < high))
        throw std::invalid_argument("empty or invalid viewport intersection");
    const auto edge = [&](double v) {
        const double px = std::clamp((v - origin) * scale, 0.0, static_cast<double>(extent));
        // A drag on a pixel edge must survive inverse pan/zoom without
        // growing a one-pixel fringe. Preserve genuine subpixel selections.
        const double nearest = std::round(px);
        return v == origin + nearest / scale ? nearest : px;
    };
    const auto first = static_cast<std::uint32_t>(std::floor(edge(low)));
    const auto last = static_cast<std::uint32_t>(std::ceil(edge(high)));
    if (first >= last) throw std::invalid_argument("unresolvable pixel interval");
    return {low, high, origin + (reverse ? last : first) / scale, reverse ? -scale : scale,
            reverse ? extent - last : first, last - first};
}
}  // namespace

Vec2 Crop::world_to_crop(Vec2 mm) const {
    return {(mm.x - origin_mm.x) * pixels_per_mm.x, (mm.y - origin_mm.y) * pixels_per_mm.y};
}

Vec2 Crop::crop_to_world(Vec2 pixel) const {
    return {origin_mm.x + pixel.x / pixels_per_mm.x, origin_mm.y + pixel.y / pixels_per_mm.y};
}

Crop crop_bounds(const Viewport& v, Box box) {
    const auto& t = v.transform;
    if (!valid(box) || !v.width || !v.height || !std::isfinite(t.px_per_mm) || t.px_per_mm <= 0 ||
        static_cast<std::size_t>(v.view) >= views.size() || v.board_sha256.size() != 64 ||
        v.board_sha256.find_first_not_of(hex) != std::string::npos)
        throw std::invalid_argument("invalid RGBA viewport, revision or lasso");

    const auto x = axis(box.x0, box.x1, t.origin_x_mm, t.px_per_mm, v.width, t.flipped_bottom);
    const auto y = axis(box.y0, box.y1, t.origin_y_mm, t.px_per_mm, v.height, !t.y_down);
    if (std::uint64_t{x.size} * y.size > 16 * 1024 * 1024)
        throw std::invalid_argument("lasso exceeds tile pixel budget");
    return {v.view, v.board_sha256, {}, v.layer_mask, x.start, y.start, x.size, y.size,
            {x.low, y.low, x.high, y.high}, {x.origin, y.origin}, {x.scale, y.scale}};
}

Tile crop_roi(const Viewport& v, Box box) {
    const auto c = crop_bounds(v, box);
    if (v.rgba_bytes.size() % 4 || v.rgba_bytes.size() / 4 != std::uint64_t{v.width} * v.height)
        throw std::invalid_argument("Invalid RGBA buffer");
    Tile tile{c, {}};
    const std::size_t stride = 4 * c.width;
    tile.rgba_bytes.resize(stride * c.height);
    for (std::size_t row = 0; row < c.height; ++row) {
        const auto offset = ((c.top + row) * v.width + c.left) * 4;
        std::copy_n(v.rgba_bytes.data() + offset, stride, tile.rgba_bytes.data() + row * stride);
    }
    tile.crop.pixel_sha256 = input_sha256(
        {reinterpret_cast<const char*>(tile.rgba_bytes.data()), tile.rgba_bytes.size()});
    return tile;
}

namespace {
// Encode the entire identifier, including any literal "hex:" prefix. Stripping
// bytes could make two different nets indistinguishable to the verifier.
bool token(std::string_view s) {
    constexpr auto alphabet = "abcdefghijklmnopqrstuvwxyzABCDEFGHIJKLMNOPQRSTUVWXYZ0123456789_./+-";
    return s.size() <= 96 && s.find_first_not_of(alphabet) == s.npos;
}

std::string identifier(const std::string& raw) {
    if (token(raw)) return raw;
    std::string out = "hex:";
    for (unsigned char c : raw) {
        out += hex[c >> 4];
        out += hex[c & 15];
    }
    return out;
}

Vec2 mm(Vec2 um) {
    return {um.x / 1000, um.y / 1000};
}

void to_mm(Shape& s) {
    if (!finite(s.a) || !finite(s.b) || !std::isfinite(s.r) || s.r < 0 ||
        (s.kind == Shape::Kind::Polygon && s.pts.size() < 3) ||
        !std::all_of(s.pts.begin(), s.pts.end(), finite))
        throw std::invalid_argument("invalid board geometry");
    s.a = mm(s.a);
    s.b = mm(s.b);
    s.r /= 1000;
    for (auto& p : s.pts) p = mm(p);
    for (auto& h : s.holes) to_mm(h);
}

Shape region(Box b) {
    if (b.x0 == b.x1 || b.y0 == b.y1) return Shape::capsule({b.x0, b.y0}, {b.x1, b.y1}, 0);
    return Shape::rect(b.x0, b.y0, b.x1, b.y1);
}

std::uint64_t layers(int first, int last) {
    if (first == -1 && last == -1) return ~std::uint64_t{0};
    if (first < 0 || last < first || last >= 64) throw std::invalid_argument("invalid copper layer span");
    return (~std::uint64_t{0} << first) & (~std::uint64_t{0} >> (63 - last));
}

bool numeric(Claim claim) {
    return claim == Claim::PeakTemperature || claim == Claim::EmPeak || claim == Claim::Clearance;
}

bool enclosed(Box roi, const Shape& shape) {
    const auto b = shape.bbox();
    return roi.contains({b.x0, b.y0}) && roi.contains({b.x1, b.y1});
}

Manifest extract(const Crop& crop, const GroundTruth& truth, bool contained = false) {
    Manifest result;
    const auto& board = truth.board;
    const auto roi = region(crop.roi_mm);
    auto add = [&](EntityKind kind, Shape shape, std::uint64_t mask, int net,
                   const std::string& ref = {}, const std::string& pin = {}, const std::string& value = {},
                   std::optional<Vec2> pad = {}) {
        mask &= crop.layer_mask;
        if (!mask) return;
        to_mm(shape);
        if (contained) {
            if (!enclosed(crop.roi_mm, shape) || (pad && !crop.roi_mm.contains(*pad))) return;
        } else if (dist_shape_shape(roi, shape) != 0) return;
        const auto name = net < 0 ? "" : identifier(board.nets.at(net).name);
        result.entities.push_back({kind, std::move(shape), mask, identifier(ref), name, identifier(pin),
                                   token(value) ? value : "[redacted]", pad});
        auto& entity = result.entities.back();
        entity.net_index = net;
        const auto rule = net < 0 ? 0 : board.nets.at(net).clearance;
        entity.clearance_mm = (rule > 0 ? rule : board.default_clearance) / 1000;
    };
    for (const auto& p : truth.parts)
        add(EntityKind::Component, Shape::circle({p.x, p.y}, 0), crop.layer_mask, -1, p.ref, {}, p.value);
    for (const auto& p : board.pads) {
        if (p.copper.empty())
            add(EntityKind::Pad, Shape::circle(p.pos, 0), crop.layer_mask, p.net, p.ref, p.pin, {}, mm(p.pos));
        for (const auto& c : p.copper)
            add(EntityKind::Pad, c.shape, layers(c.layer, c.layer), p.net, p.ref, p.pin, {}, mm(p.pos));
    }
    for (const auto& w : board.fixed_wires)
        for (std::size_t i = 1; i < w.pts.size(); ++i)
            add(EntityKind::Segment, Shape::capsule(w.pts[i - 1], w.pts[i], w.width / 2),
                layers(w.layer, w.layer), w.net);
    for (const auto& v : board.fixed_vias) {
        const auto span = effective_via_span(board, v);
        add(EntityKind::Via, Shape::circle(v.pos, board.vias.at(v.padstack).diameter / 2),
            layers(span.from, span.to), v.net);
    }
    if (truth.routes) {
        for (const auto& s : truth.routes->segments)
            add(EntityKind::Segment, Shape::capsule({s.x0, s.y0}, {s.x1, s.y1}, s.width_um / 2),
                layers(s.layer, s.layer), s.net);
        for (const auto& v : truth.routes->vias_list)
            add(EntityKind::Via, Shape::circle({v.x, v.y}, v.diameter_um / 2),
                layers(v.layer_from, v.layer_to), v.net);
    }
    if (contained) return result;  // lasso evidence comes from the scoped shapes and solver cells
    for (auto w : truth.witnesses) {
        if (!crop.roi_mm.contains(w.at_mm)) continue;
        if (static_cast<std::size_t>(w.claim) >= claims.size() || w.claim == Claim::Observation ||
            numeric(w.claim) != w.measured.has_value() || (w.measured && !std::isfinite(*w.measured)))
            throw std::invalid_argument("invalid solver witness");
        w.refdes = identifier(w.refdes);
        w.net_name = identifier(w.net_name);
        result.witnesses.push_back(std::move(w));
    }
    return result;
}

std::string number(double value) {
    if (!std::isfinite(value)) return "null";
    char buf[32];
    const auto end = std::to_chars(buf, buf + sizeof buf, value, std::chars_format::general).ptr;
    return {buf, end};
}

CheckedFinding verify(const VisualFinding& f, const Crop& crop, const Manifest& manifest) {
    using enum VisualProvenance;
    auto reject = [&](std::string reason, std::optional<std::size_t> index = {}) {
        return CheckedFinding{f, RejectedHallucination, std::move(reason), index};
    };
    if (!valid(f.bounds_mm)) return reject("invalid world bounds");
    if (!crop.roi_mm.contains({f.bounds_mm.x0, f.bounds_mm.y0}) ||
        !crop.roi_mm.contains({f.bounds_mm.x1, f.bounds_mm.y1}))
        return reject("outside clipped lasso");
    if (static_cast<std::size_t>(f.claim) >= claims.size() || numeric(f.claim) != f.claimed.has_value() ||
        (f.claimed && !std::isfinite(*f.claimed)))
        return reject("invalid claim or measurement");

    const auto area = region(f.bounds_mm);
    bool ref = f.refdes.empty(), net = f.net_name.empty(), near_ref = ref, near_net = net;
    bool geometry = false;
    for (const auto& e : manifest.entities) {
        const bool same_ref = !f.refdes.empty() && e.refdes == f.refdes;
        const bool same_net = !f.net_name.empty() && e.net_name == f.net_name;
        ref |= same_ref;
        net |= same_net;
        if (dist_shape_shape(area, e.shape_mm) > tolerance_mm) continue;
        geometry = true;
        near_ref |= same_ref;
        near_net |= same_net;
    }
    if (!ref) return reject("unknown RefDes in lasso");
    if (!net) return reject("unknown net in lasso");
    if (!near_ref) return reject("RefDes outside finding bounds and tolerance");
    if (!near_net) return reject("net outside finding bounds and tolerance");

    std::optional<std::size_t> support;
    for (std::size_t i = 0; i < manifest.witnesses.size(); ++i) {
        const auto& w = manifest.witnesses[i];
        if (w.claim != f.claim || dist_point_shape(w.at_mm, area) > tolerance_mm) continue;
        const bool peak = w.claim == Claim::PeakTemperature || w.claim == Claim::EmPeak;
        const bool same = w.refdes == f.refdes && w.net_name == f.net_name;
        // Omitted labels cannot evade contradictions. Positive evidence
        // requires the full subject. A field peak is a spatial measurement.
        const bool different_ref = !w.refdes.empty() && !f.refdes.empty() && w.refdes != f.refdes;
        const bool different_net = !w.net_name.empty() && !f.net_name.empty() && w.net_name != f.net_name;
        if (!peak && (different_ref || different_net)) continue;
        if (!w.supports) return reject("rule witness contradicts claim", i);
        if (w.measured && *w.measured != *f.claimed)
            return reject("claimed " + number(*f.claimed) + " vs measured " + number(*w.measured), i);
        if (same && (geometry || peak)) support = i;
    }
    if (support) return {f, GeometryAndPhysicsVerified, "matching deterministic witness", support};
    if (!geometry) return reject("no geometry or peak at finding");
    return {f, VisualObservationUnverified, "advisory only, no matching deterministic witness"};
}

// Only closed vocabularies, fenced board tokens and generated reasons are
// written as strings. Quarantine arbitrary model bytes using the same encoding.
std::string model_id(const std::string& s) {
    if (s.starts_with("hex:") && s.find_first_not_of(hex, 4) == s.npos) return s;
    return identifier(s);
}

std::string point(Vec2 p) {
    return "[" + number(p.x) + "," + number(p.y) + "]";
}

std::string box_json(Box b) {
    return "[" + number(b.x0) + "," + number(b.y0) + "," + number(b.x1) + "," + number(b.y1) + "]";
}

template<class Rows, class Encode>
std::string array_json(const Rows& rows, Encode encode) {
    std::string out = "[";
    for (const auto& row : rows) {
        if (out.size() > 1) out += ',';
        out += encode(row);
    }
    out += ']';
    return out;
}

std::string shape_json(const Shape& shape) {
    std::string out;
    if (shape.kind == Shape::Kind::Polygon)
        out = R"({"polygon":)" + array_json(shape.pts, point);
    else if (shape.kind == Shape::Kind::Circle)
        out = R"({"centre":)" + point(shape.a) + R"(,"radius":)" + number(shape.r);
    else
        out = R"({"a":)" + point(shape.a) + R"(,"b":)" + point(shape.b) + R"(,"radius":)" + number(shape.r);
    return out + R"(,"holes":)" + array_json(shape.holes, shape_json) + "}";
}

std::string entity_fields(const Entity& e) {
    return std::string{R"({"kind":")"} + kinds.at(static_cast<std::size_t>(e.kind)) +
        R"(","refdes":")" + e.refdes + R"(","net_name":")" + e.net_name +
        R"(","pin":")" + e.pin + R"(","value":")" + e.value +
        R"(","layer_mask":")" + std::to_string(e.layer_mask) + R"(","shape_mm":)" + shape_json(e.shape_mm);
}

std::string entity_json(const Entity& e) {
    return entity_fields(e) + "}";
}

std::string witness_json(const Witness& w) {
    return std::string{R"({"claim":")"} + claims[static_cast<std::size_t>(w.claim)] +
        R"(","refdes":")" + w.refdes + R"(","net_name":")" + w.net_name +
        R"(","at_mm":)" + point(w.at_mm) + R"(,"measured":)" + (w.measured ? number(*w.measured) : "null") +
        R"(,"supports":)" + (w.supports ? "true" : "false") + "}";
}

std::string finding_json(const CheckedFinding& c) {
    const auto& f = c.finding;
    const auto id = static_cast<std::size_t>(f.claim);
    return std::string{R"({"claim":")"} + (id < claims.size() ? claims[id] : "invalid") +
        R"(","refdes":")" + model_id(f.refdes) + R"(","net_name":")" + model_id(f.net_name) +
        R"(","bounds_mm":)" + box_json(f.bounds_mm) + R"(,"claimed":)" + (f.claimed ? number(*f.claimed) : "null") +
        R"(,"provenance":")" + labels[static_cast<std::size_t>(c.provenance)] + R"(","reason":")" + c.reason +
        R"(","witness_index":)" + (c.witness_index ? std::to_string(*c.witness_index) : "null") + "}";
}
}  // namespace

bool scope_entity(Entity& e, const Crop& crop) {
    e.layer_mask &= crop.layer_mask;
    if (!e.layer_mask || !enclosed(crop.roi_mm, e.shape_mm) ||
        (e.pad_mm && !crop.roi_mm.contains(*e.pad_mm))) return false;
    e.refdes = identifier(e.refdes);
    e.net_name = identifier(e.net_name);
    e.pin = identifier(e.pin);
    if (!token(e.value)) e.value = "[redacted]";
    return true;
}

Manifest enclosed_manifest(const Crop& crop, const GroundTruth& truth) {
    if (crop.board_sha256 != truth.board_sha256)
        throw std::invalid_argument("stale lasso geometry");
    return extract(crop, truth, true);
}

std::string LassoInspectionRequest::geometry_context() const {
    const auto& c = tile.crop;
    auto row = [](const Entity& e) {
        auto json = entity_fields(e);
        if (e.crossing_trace) json += R"(,"crossing_trace":)" + std::to_string(*e.crossing_trace);
        if (e.pad_mm) json += R"(,"pad_mm":)" + point(*e.pad_mm);
        if (e.temperature_c) json += R"(,"temperature_c":)" + number(*e.temperature_c);
        if (e.clearance_mm > 0) json += R"(,"clearance_mm":)" + number(e.clearance_mm);
        return json + "}";
    };
    auto layer = [](const std::string& name) { return "\"" + identifier(name) + "\""; };
    return std::string{R"({"view":")"} + views.at(static_cast<std::size_t>(c.view)) +
        R"(","pixel_sha256":")" + c.pixel_sha256 + R"(","roi_mm":)" + box_json(c.roi_mm) +
        R"(,"origin_mm":)" + point(c.origin_mm) + R"(,"pixels_per_mm":)" + point(c.pixels_per_mm) +
        R"(,"layer_mask":")" + std::to_string(c.layer_mask) + R"(","layer_stack":)" +
        array_json(layer_stack, layer) + R"(,"hot_c":)" + number(hot_c) +
        R"(,"entities":)" + array_json(manifest.entities, row) + "}";
}

Critique::Critique(const Viewport& viewport, Box lasso_mm, const GroundTruth& truth,
                   std::string_view question, const VlmCritiqueCallback& local_model) {
    if (!local_model || truth.board_sha256 != viewport.board_sha256)
        throw std::invalid_argument("missing offline model or stale board geometry");
    auto tile = crop_roi(viewport, lasso_mm);
    manifest_ = extract(tile.crop, truth);
    const auto proposals = local_model(tile, manifest_, question);
    crop_ = std::move(tile.crop);
    for (const auto& proposal : proposals) checked_.push_back(verify(proposal, crop_, manifest_));
}

std::span<const CheckedFinding> Critique::findings(std::string_view current_sha256) const {
    if (current_sha256 != crop_.board_sha256) return {};
    return checked_;
}

std::optional<std::string> Critique::to_json(std::string_view current_sha256) const {
    const auto& c = crop_;
    if (current_sha256 != c.board_sha256) return {};
    std::string overlay = "[";
    for (std::size_t i = 0; i < checked_.size(); ++i) {
        const auto& row = checked_[i];
        if (row.provenance == VisualProvenance::RejectedHallucination) continue;
        if (overlay.size() > 1) overlay += ',';
        overlay += R"({"finding_index":)" + std::to_string(i) + R"(,"provenance":")" +
                   labels[static_cast<std::size_t>(row.provenance)] + R"(","bounds_mm":)" +
                   box_json(row.finding.bounds_mm) + "}";
    }
    overlay += ']';
    return R"({"schema_version":1,"board_sha256":")" + c.board_sha256 +
        R"(","crop":{"view":")" + views[static_cast<std::size_t>(c.view)] +
        R"(","layer_mask":")" + std::to_string(c.layer_mask) + R"(","pixel_sha256":")" + c.pixel_sha256 +
        R"(","left":)" + std::to_string(c.left) + R"(,"top":)" + std::to_string(c.top) +
        R"(,"width":)" + std::to_string(c.width) + R"(,"height":)" + std::to_string(c.height) +
        R"(,"origin_mm":)" + point(c.origin_mm) + R"(,"pixels_per_mm":)" + point(c.pixels_per_mm) +
        R"(,"roi_mm":)" + box_json(c.roi_mm) + R"(},"entities":)" + array_json(manifest_.entities, entity_json) +
        R"(,"witnesses":)" + array_json(manifest_.witnesses, witness_json) +
        R"(,"findings":)" + array_json(checked_, finding_json) + R"(,"overlay":)" + overlay + "}";
}

}  // namespace kr::ai_vlm
