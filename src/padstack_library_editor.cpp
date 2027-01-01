// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#include "kr/padstack_library_editor.hpp"

#include "kr/input_sha256.hpp"
#include "rule_json.hpp"

#include <algorithm>
#include <cmath>
#include <limits>
#include <locale>
#include <set>
#include <sstream>
#include <stdexcept>

namespace kr {
namespace {
namespace j = rule_json;
void check(bool ok, const char* reason) {
    if (!ok) throw std::invalid_argument(reason);
}

double inner_radius(const HrPadLayer& l) {
    if (!l.chamfer_nm) return l.diameter_nm * 0.5;
    // The nearest edge can be a bevel. Its normal is (1,1) / sqrt(2).
    const auto x = l.diameter_nm * 0.5, y = l.height_nm * 0.5;
    return std::min({x, y, (x + y - l.chamfer_nm) / std::sqrt(2.)});
}

void validate(const HrPad& p) {
    check(!p.id.empty() &&
              p.id.find_first_not_of("abcdefghijklmnopqrstuvwxyzABCDEFGHIJKLMNOPQRSTUVWXYZ0123456789_.-") ==
                  std::string::npos &&
              p.revision > 0 && p.layers.size() >= 2 && p.layers.size() <= 32 && p.layers.size() % 2 == 0,
          "invalid padstack identity or copper stack");
    check(p.drill_nm > 0 && p.plating_nm >= 0 && 2LL * p.plating_nm < p.drill_nm && p.paste_ppm >= 0 &&
              p.paste_ppm <= 1000000,
          "invalid drill, plating or paste ratio");
    check((p.entry == FabFace::Front || p.entry == FabFace::Back) &&
              ((!p.backdrill_nm && !p.stop_layer) ||
               (p.backdrill_nm > p.drill_nm && p.stop_layer > 0 &&
                p.stop_layer < static_cast<int>(p.layers.size()) - 1 && p.plating_nm > 0)),
          "invalid backdrill");
    for (std::size_t i = 0; i < p.layers.size(); ++i) {
        const auto& l = p.layers[i];
        const bool outer = i == 0 || i + 1 == p.layers.size();
        check(l.diameter_nm > p.drill_nm && l.antipad_nm >= 0 &&
                  (outer ? !l.plane && l.diameter_nm + 2LL * l.mask_expansion_nm.value_or(p.mask_expansion_nm) > 0
                         : !l.mask_expansion_nm && !l.paste_ppm) &&
                  (!l.paste_ppm || (*l.paste_ppm >= 0 && *l.paste_ppm <= 1000000)),
              "invalid land or mask");
        if (l.height_nm || l.chamfer_nm) {
            const auto side = std::min(l.diameter_nm, l.height_nm);
            check(p.plating_nm > 0 && l.chamfer_nm > 0 && 2LL * l.chamfer_nm < side &&
                      inner_radius(l) > p.drill_nm * 0.5 &&
                      (!outer || inner_radius(l) + l.mask_expansion_nm.value_or(p.mask_expansion_nm) > 0),
                  "invalid bevel, mask or drill clearance");
        }
        check(((l.spokes == 0 && l.spoke_width_nm == 0) ||
               (l.spokes >= 2 && l.spokes <= 32 && l.spoke_width_nm > 0 &&
                l.spoke_width_nm <= 2 * inner_radius(l))) &&
                  l.angle_deg >= 0 && l.angle_deg < 360,
              "invalid thermal relief");
        check(l.ring_inner_nm >= 0 && (!l.route_outer_nm || l.route_outer_nm > l.ring_inner_nm) &&
                  (!l.via_outer_nm || l.via_outer_nm > l.ring_inner_nm),
              "invalid keepout ring");
    }
}

int integer(const j::Value& obj, const char* key) {
    const auto& v = j::get(obj, key, j::Kind::Number);
    check(v.is_int && v.int_val >= std::numeric_limits<int>::min() &&
              v.int_val <= std::numeric_limits<int>::max(),
          "expected a signed integer");
    return static_cast<int>(v.int_val);
}

void distinct(const std::vector<PadBinding>& bindings) {
    std::set<std::pair<std::string, std::string>> pins;
    for (const auto& b : bindings)
        check(!b.footprint.empty() && !b.location.pin.empty() &&
                  pins.emplace(b.footprint, b.location.pin).second,
              "missing or duplicate footprint pin");
}
} // namespace

Shape HrPadLayer::copper(Vec2 center_um, double rotation_deg) const {
    if (!chamfer_nm) return Shape::circle(center_um, diameter_nm / 2000.);
    auto corners = chamfer_polygon(diameter_nm / 1000., height_nm / 1000., chamfer_nm / 1000.);
    for (auto& point : corners) point = center_um + rotate(point, -rotation_deg);
    return Shape::polygon(std::move(corners));
}

bool HrPadLayer::blocks(bool via, double distance, double radius) const {
    check(distance >= 0 && radius >= 0 && std::isfinite(distance + radius), "invalid query");
    const int outer = via ? via_outer_nm : route_outer_nm;
    return outer && distance + radius >= ring_inner_nm && distance - radius <= outer;
}

std::string HrPad::json() const {
    validate(*this);
    std::ostringstream s;
    s.imbue(std::locale::classic());
    s << "{\"schema_version\":1,\"id\":\"" << id << "\",\"revision\":" << revision
      << ",\"drill_nm\":" << drill_nm << ",\"plating_nm\":" << plating_nm
      << ",\"mask_expansion_nm\":" << mask_expansion_nm << ",\"paste_ppm\":" << paste_ppm
      << ",\"backdrill_nm\":" << backdrill_nm << ",\"stop_layer\":" << stop_layer << ",\"entry\":\""
      << (entry == FabFace::Front ? "front" : "back") << "\",\"layers\":[";
    bool first = true;
    for (const auto& l : layers) {
        if (!first) s << ',';
        first = false;
        s << "{\"plane\":" << (l.plane ? "true" : "false") << ",\"diameter_nm\":" << l.diameter_nm
          << ",\"antipad_nm\":" << l.antipad_nm << ",\"spokes\":" << l.spokes
          << ",\"spoke_width_nm\":" << l.spoke_width_nm << ",\"angle_deg\":" << l.angle_deg
          << ",\"ring_inner_nm\":" << l.ring_inner_nm << ",\"route_outer_nm\":" << l.route_outer_nm
          << ",\"via_outer_nm\":" << l.via_outer_nm;
        if (l.chamfer_nm)
            s << ",\"height_nm\":" << l.height_nm << ",\"chamfer_nm\":" << l.chamfer_nm;
        if (l.mask_expansion_nm) s << ",\"mask_expansion_nm\":" << *l.mask_expansion_nm;
        if (l.paste_ppm) s << ",\"paste_ppm\":" << *l.paste_ppm;
        s << '}';
    }
    return s.str() + "]}\n";
}

std::string HrPad::sha256() const { return input_sha256(json()); }

HrPad HrPad::parse(std::string_view bytes) {
    auto root =
        j::parse(bytes, {"schema_version", "id", "revision", "drill_nm", "plating_nm", "mask_expansion_nm",
                         "paste_ppm", "backdrill_nm", "stop_layer", "entry", "layers"});
    HrPad p;
    p.id = j::text(root, "id");
    p.revision = integer(root, "revision");
    p.drill_nm = integer(root, "drill_nm");
    p.plating_nm = integer(root, "plating_nm");
    p.mask_expansion_nm = integer(root, "mask_expansion_nm");
    p.paste_ppm = integer(root, "paste_ppm");
    p.backdrill_nm = integer(root, "backdrill_nm");
    p.stop_layer = integer(root, "stop_layer");
    const auto& entry = j::text(root, "entry");
    check(entry == "front" || entry == "back", "invalid backdrill face");
    p.entry = entry == "front" ? FabFace::Front : FabFace::Back;
    for (const auto& l : j::get(root, "layers", j::Kind::Array).arr_val) {
        j::fields(l, {"plane", "diameter_nm", "antipad_nm", "spokes", "spoke_width_nm", "angle_deg",
                      "ring_inner_nm", "route_outer_nm", "via_outer_nm", "mask_expansion_nm", "paste_ppm",
                      "height_nm", "chamfer_nm"});
        p.layers.push_back({j::get(l, "plane", j::Kind::Bool).bool_val, integer(l, "diameter_nm"),
                            integer(l, "antipad_nm"), integer(l, "spokes"), integer(l, "spoke_width_nm"),
                            integer(l, "angle_deg"), integer(l, "ring_inner_nm"),
                            integer(l, "route_outer_nm"), integer(l, "via_outer_nm")});
        if (l.obj_val.contains("height_nm") || l.obj_val.contains("chamfer_nm")) {
            p.layers.back().height_nm = integer(l, "height_nm");
            p.layers.back().chamfer_nm = integer(l, "chamfer_nm");
        }
        if (l.obj_val.contains("mask_expansion_nm"))
            p.layers.back().mask_expansion_nm = integer(l, "mask_expansion_nm");
        if (l.obj_val.contains("paste_ppm")) p.layers.back().paste_ppm = integer(l, "paste_ppm");
    }
    validate(p);
    return p;
}

PadstackEditor::PadstackEditor(std::vector<HrPad> library, std::vector<PadBinding> bindings, int floor_nm)
    : floor_(floor_nm) {
    check(floor_ >= 0, "negative annular floor");
    for (const auto& pad : library) {
        validate(pad);
        check(state_.library.emplace(pad.id, pad).second, "duplicate padstack id");
    }
    distinct(bindings);
    for (const auto& b : bindings)
        check(state_.library.contains(b.padstack_id) && definition(b.padstack_id).sha256() == b.sha256,
              "unresolved or stale padstack binding");
    state_.bindings = std::move(bindings);
}

std::vector<PadSection> PadstackEditor::section(const HrPad& p) {
    validate(p);
    std::vector<PadSection> result;
    for (int i = 0; i < static_cast<int>(p.layers.size()); ++i) {
        const auto& land = p.layers[i];
        const auto label = i == 0                                       ? "F.Cu"
                           : i + 1 == static_cast<int>(p.layers.size()) ? "B.Cu"
                                                                        : "In" + std::to_string(i) + ".Cu";
        const bool cut = p.backdrill_nm && (p.entry == FabFace::Front ? i < p.stop_layer : i > p.stop_layer);
        const int drill = cut ? p.backdrill_nm : p.drill_nm;
        PadSection row{label, land, drill, inner_radius(land) - drill * 0.5};
        row.barrel_nm = cut ? 0 : p.plating_nm;
        if (i == 0 || i + 1 == static_cast<int>(p.layers.size())) {
            row.mask_diameter_nm = land.diameter_nm + 2LL * land.mask_expansion_nm.value_or(p.mask_expansion_nm);
            row.paste_diameter_nm = (std::int64_t{land.diameter_nm} * land.paste_ppm.value_or(p.paste_ppm) + 500000) / 1000000;
        }
        result.push_back(row);
    }
    return result;
}

std::vector<PadChange> PadstackEditor::preview(const HrPad& draft, const Locations& moves) const {
    const auto& old = definition(draft.id);
    check(draft.revision > old.revision && old.layers.size() == draft.layers.size(),
          "stale revision or incompatible stack");
    auto cross_section = section(draft);
    const bool small = std::any_of(cross_section.begin(), cross_section.end(),
                                   [&](const auto& l) { return l.annular_nm < floor_; });
    const auto digest = draft.sha256();
    std::vector<PadChange> changes;
    std::size_t used = 0;
    for (const auto& b : state_.bindings) {
        if (b.padstack_id != draft.id) continue;
        auto next = b;
        next.sha256 = digest;
        if (auto it = moves.find({b.footprint, b.location.pin}); it != moves.end()) {
            next.location = it->second;
            ++used;
        }
        const auto& a = b.location;
        const auto& z = next.location;
        // Legacy bindings have local coordinates only. Check all peers on this
        // footprint against their proposed lands, including unchanged pins.
        bool clearance_hold = false;
        for (const auto& peer : state_.bindings) {
            if (peer.footprint != b.footprint || &peer == &b) continue;
            const auto& stack = peer.padstack_id == draft.id ? draft : definition(peer.padstack_id);
            if (stack.layers.size() != draft.layers.size()) {
                clearance_hold = true;
                break;
            }
            const Vec2 offset{(double(a.x_nm) - peer.location.x_nm) / 1000.,
                              (double(a.y_nm) - peer.location.y_nm) / 1000.};
            for (std::size_t i = 0; i < stack.layers.size(); ++i) {
                const auto& l = draft.layers[i];
                const auto& r = stack.layers[i];
                auto gap = dist_shape_shape(l.copper(offset), r.copper({})) * 1000;
                if (gap == 0 || gap + 0.00001 < std::max(l.antipad_nm, r.antipad_nm))
                    clearance_hold = true;
            }
        }
        changes.push_back({b, next, a.x_nm != z.x_nm || a.y_nm != z.y_nm, a.pin != z.pin, small, clearance_hold});
    }
    check(used == moves.size(), "edit targets an unbound footprint pin");
    return changes;
}

bool PadstackEditor::apply(const HrPad& draft, const std::vector<PadChange>& approved) {
    if (approved != preview(draft)) return false;
    for (const auto& change : approved)
        if (change.clearance_hold) return false;
    for (const auto& layer : section(draft))
        if (layer.annular_nm < floor_) return false;
    State staged = state_;
    staged.library.at(draft.id) = draft;
    auto next = approved.begin();
    for (auto& b : staged.bindings)
        if (b.padstack_id == draft.id) b = (next++)->after;
    previous_ = std::move(state_);
    state_ = std::move(staged);
    return true;
}

bool PadstackEditor::undo() {
    if (!previous_) return false;
    state_ = std::move(*previous_);
    previous_.reset();
    return true;
}
} // namespace kr
