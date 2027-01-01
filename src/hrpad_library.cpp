// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2027 Lee Farrand
#include "kr/hrpad_library.hpp"
#include "kr/input_sha256.hpp"
#include "kr/kicad_pcb.hpp"
#include "kr/padstack_library_editor.hpp"

#include <algorithm>
#include <cmath>
#include <iomanip>
#include <locale>
#include <sstream>
#include <limits>
#include <set>
#include <stdexcept>

namespace kr {
namespace {
using Catalog = std::map<std::string, HrPad>;
using Sections = std::map<std::size_t, std::vector<PadSection>>;

void require(bool valid, const std::string& reason) {
    if (!valid) throw std::invalid_argument(reason);
}

std::string mm(int nm) {
    const auto magnitude = std::abs(static_cast<long long>(nm));
    auto text = std::to_string(magnitude / 1000000);
    text += "." + std::to_string(1000000 + magnitude % 1000000).substr(1);
    if (nm < 0) text.insert(text.begin(), '-');
    return text;
}

// Match the fields that KiCad retains after saving the board. The native
// format stores the thermal angle on the primary land and omits 45 degrees.
std::string land(const HrPadLayer& l, bool primary) {
    const auto size = mm(l.diameter_nm), gap = mm(l.antipad_nm);
    auto out = "(size " + size + " " + (l.chamfer_nm ? mm(l.height_nm) : size) + ")";
    if (l.chamfer_nm) {
        // KiCad writes ten significant digits. The error is less than half a nanometre.
        std::ostringstream ratio;
        ratio.imbue(std::locale::classic());
        ratio << std::setprecision(10) << double(l.chamfer_nm) / std::min(l.diameter_nm, l.height_nm);
        out += " (roundrect_rratio 0) (chamfer_ratio " + ratio.str() +
               ") (chamfer top_left top_right bottom_left bottom_right)";
    }
    if (l.spokes) out += " (thermal_gap " + gap + ") (thermal_bridge_width " + mm(l.spoke_width_nm) + ")";
    out += " (clearance " + gap + ")";
    if (l.spokes) {
        out += " (zone_connect 1)";
        if (primary && l.angle_deg != 45)
            out += " (thermal_bridge_angle " + std::to_string(l.angle_deg) + ")";
    }
    return out;
}

std::string identity(const HrPad& pad) { return pad.id + "@" + pad.sha256(); }

int nm(double um) {
    double n = um * 1000;
    require(n >= std::numeric_limits<int>::min() && n <= std::numeric_limits<int>::max() &&
                std::abs(n - std::round(n)) < 0.00001,
            "pad center is outside the nanometre grid");
    return static_cast<int>(std::round(n));
}

struct Instance {
    const KiCadPad& pad;
    const KiCadSExpr& value;
    const HrPad& definition;
    std::string raw;
};

// Compare parsed geometry to avoid accepting stale copper under a valid digest.
// Preserve all instance fields, including the original number and (at ...) bytes.
std::string update_pad(const Instance& instance, const HrPad& replacement) {
    const auto node = parse_kicad_sexpr(instance.raw);
    auto expected = parse_kicad_sexpr("(geometry " + hrpad_geometry(instance.definition) + ")");
    std::string result = instance.raw;
    require(node.find_all("at").size() == 1 && node.find("at")->size() >= 3 && !node.find("offset") &&
                !node.find("primitives"),
            "ambiguous pad center");
    for (std::size_t i = node.size(); i-- > 4;) {
        const auto& child = node.items[i];
        auto match = std::find_if(expected.items.begin() + 1, expected.items.end(),
                                  [&](const auto& e) { return e.head() == child.head(); });
        if (match == expected.items.end()) {
            const auto& key = child.head();
            if (key == "remove_unused_layers" && child.size() == 2 && child.atom_at(1) == "no") continue;
            require(key == "at" || key == "net" || key == "uuid" || key == "pinfunction" ||
                        key == "pintype" || key == "tstamp" || key == "locked" || key == "property",
                    "unknown or duplicate bound pad field: " + key);
            continue;
        }
        auto equal = [](auto&& self, const KiCadSExpr& a, const KiCadSExpr& b) -> bool {
            if (a.is_list != b.is_list || a.size() != b.size()) return false;
            if (a.atom != b.atom) {
                double x{}, y{};
                return !a.quoted && !b.quoted && parse_number(a.atom, x) && parse_number(b.atom, y) && x == y;
            }
            for (std::size_t j = 0; j < a.size(); ++j)
                if (!self(self, a.items[j], b.items[j])) return false;
            return true;
        };
        require(equal(equal, child, *match), "bound pad geometry differs from .hrpad: " + child.head());
        expected.items.erase(match);
        auto begin = child.byte_start;
        if (instance.raw[begin - 1] == ' ') --begin;
        result.erase(begin, child.byte_end - begin);
    }
    require(expected.size() == 1, "bound pad lacks a geometry field");
    const auto& shape = node.items[3];
    result.replace(shape.byte_start, shape.byte_end - shape.byte_start, replacement.layers.front().shape());
    result.insert(result.size() - 1, " " + hrpad_geometry(replacement));
    return result;
}

std::vector<Instance> instances(const KiCadPcb& pcb, const Catalog& pads) {
    std::vector<Instance> result;
    const auto copper = pcb.copper_layer_names();
    std::set<std::pair<std::string, std::string>> seen;
    for (const auto& fp : pcb.footprints) {
        const auto& node = pcb.root.items[fp.top_level_index];
        for (const auto* prop : node.find_all("property")) {
            const auto& key = prop->atom_at(1);
            if (!key.starts_with("HRPAD.")) continue;
            const auto pin = key.substr(6);
            const auto& value = prop->atom_at(2);
            const auto it = pads.find(value.substr(0, value.find('@')));
            require(it != pads.end() && identity(it->second) == value, "stale or unresolved binding: " + key);
            const auto& def = it->second;
            const auto stack = PadstackEditor::section(def);
            require(stack.size() == copper.size() &&
                        std::equal(stack.begin(), stack.end(), copper.begin(),
                                   [](const auto& row, const auto& name) { return row.layer == name; }),
                    "incompatible board stack");
            const auto* pad = pcb.find_pad(fp.reference, pin);
            require(!fp.reference.empty() && !pin.empty() && seen.emplace(fp.reference, pin).second && pad &&
                        std::count_if(fp.pads.begin(), fp.pads.end(),
                                      [&](const auto& p) { return p.pad_number == pin; }) == 1 &&
                        std::count_if(pcb.footprints.begin(), pcb.footprints.end(),
                                      [&](const auto& f) { return f.reference == fp.reference; }) == 1,
                    "missing or ambiguous footprint pin: " + key);
            require(!pad->locked && !fp.locked && pad->pad_type == "thru_hole" &&
                        pad->pad_shape == def.layers.front().shape() && fp.layer == "F.Cu" &&
                        node.find_all("at").size() == 1,
                    "unsupported or locked footprint pad");
            result.push_back({*pad, prop->items[2], def,
                              pcb.raw_text.substr(pad->byte_start, pad->byte_end - pad->byte_start)});
        }
    }
    return result;
}

void check_ring(const std::vector<PadSection>& stack, const HrPadRules& rules, const std::string& name,
                std::vector<std::string>& holds) {
    for (const auto& row : stack)
        if (row.annular_nm < rules.min_ring_nm) holds.push_back(name + " " + row.layer + " annular ring");
}

void check_board(const std::string& board, const KiCadPcb& pcb, const std::vector<Instance>& bound,
                 const HrPadRules& rules, std::vector<std::string>& holds) {
    Sections sections;
    for (const auto& item : bound)
        sections.emplace(item.pad.byte_start, PadstackEditor::section(item.definition));
    if (bound.empty()) return;
    // A nominal diameter cannot bound arbitrary primitives or a custom layer stack.
    for (const auto& fp : pcb.footprints) {
        for (const auto* pad : pcb.root.items[fp.top_level_index].find_all("pad")) {
            if (sections.contains(pad->byte_start)) continue;
            const auto& shape = pad->atom_at(3);
            if (pad->find("padstack") ||
                (shape != "circle" && shape != "oval" && shape != "rect" && shape != "roundrect"))
                holds.push_back(board + " " + fp.reference + " unsupported neighbour geometry");
        }
    }
    for (const auto& via : pcb.vias)
        if (!via.padstack_raw.empty() || via.span_layers.empty() || !(via.size_um > 0))
            holds.push_back(board + " unsupported via geometry");
    auto routes = pcb.segments;
    for (const auto& arc : pcb.arcs) {
        const auto spans = arc.chords(true);
        routes.insert(routes.end(), spans.begin(), spans.end());
    }
    for (const auto& item : bound) {
        const auto& pad = item.pad;
        const auto center = pad.position_um;
        const auto name = board + " " + pad.footprint_ref + "." + pad.pad_number + " ";
        const auto& stack = sections.at(pad.byte_start);
        check_ring(stack, rules, name, holds);
        for (std::size_t i = 0; i < stack.size(); ++i) {
            const auto& row = stack[i];
            const auto& l = row.land;
            const auto label = name + row.layer;
            const double limit = std::max(rules.min_clearance_nm, l.antipad_nm);
            const auto shape = l.copper(center, pad.rotation_deg);
            auto clearance = [&](double gap, double other, const std::string& subject) {
                if (gap <= 0 || gap < std::max(limit, other) - 0.00001)
                    holds.push_back(label + " clearance to " + subject);
            };
            for (const auto& fp : pcb.footprints)
                for (const auto& p : fp.pads) {
                    if (&p == &pad || !p.on_layer(row.layer)) continue;
                    auto found = sections.find(p.byte_start);
                    double edge, other;
                    if (found != sections.end()) {
                        const auto& peer = found->second[i].land;
                        edge = 1000 * dist_shape_shape(shape, peer.copper(p.position_um, p.rotation_deg));
                        other = peer.antipad_nm;
                    } else {
                        edge = 1000 * dist_shape_shape(shape, p.copper_shape_world());
                        other = 1000 * p.effective_clearance_um(fp).value_or(0);
                    }
                    clearance(edge, other, fp.reference + "." + p.pad_number);
                }
            // A segment covers the entire radial interval [nearest, farthest].
            // The nearest point alone misses tracks that cross the hollow centre.
            auto copper = [&](bool via, double nearest, double farthest, double half_width,
                              double land_distance, const std::string& net) {
                const int outer = via ? l.via_outer_nm : l.route_outer_nm;
                if (outer && nearest - half_width <= outer + 0.00001 &&
                    farthest + half_width >= l.ring_inner_nm - 0.00001)
                    holds.push_back(label + (via ? " via keepout" : " route keepout"));
                if (net.empty() || net != pad.net_name)
                    clearance(land_distance - half_width, 0, via ? "via" : "route");
            };
            for (const auto& r : routes)
                if (r.layer == row.layer)
                    copper(false, 1000 * dist_point_segment(center, r.start_um, r.end_um),
                           1000 * std::max(norm(center - r.start_um), norm(center - r.end_um)),
                           500 * r.width_um, 1000 * dist_segment_shape(r.start_um, r.end_um, shape),
                           r.net_name);
            for (const auto& v : pcb.vias)
                if (std::find(v.span_layers.begin(), v.span_layers.end(), row.layer) != v.span_layers.end()) {
                    const auto d = 1000 * norm(center - v.position_um);
                    copper(true, d, d, 500 * v.size_um, 1000 * dist_point_shape(v.position_um, shape),
                           v.net_name);
                }
        }
    }
}
} // namespace

std::string hrpad_geometry(const HrPad& p) {
    const auto rows = PadstackEditor::section(p);
    const auto& front = p.layers.front();
    const auto& back = p.layers.back();
    const auto mask = front.mask_expansion_nm.value_or(p.mask_expansion_nm);
    const auto f = front.paste_ppm.value_or(p.paste_ppm), b = back.paste_ppm.value_or(p.paste_ppm);
    require(mask == back.mask_expansion_nm.value_or(p.mask_expansion_nm) && (!f || !b || f == b),
            "KiCad requires common mask and paste margins");
    require(p.plating_nm > 0, "KiCad through pad requires plating");
    auto out = land(front, true) + " (drill " + mm(p.drill_nm - 2 * p.plating_nm) + ") (layers \"*.Cu\"";
    if (f && b) out += " \"*.Paste\"";
    out += " \"*.Mask\"";
    if (f && !b) out += " \"F.Paste\"";
    if (b && !f) out += " \"B.Paste\"";
    out += ") (solder_mask_margin " + mm(mask) + ")";
    if (f || b) out += " (solder_paste_margin_ratio " + mm(std::max(f, b) - 1000000) + ")";
    if (p.backdrill_nm)
        out += " (backdrill (size " + mm(p.backdrill_nm) + ") (layers \"" +
               (p.entry == FabFace::Front ? "F.Cu" : "B.Cu") + "\" \"" + rows[p.stop_layer].layer + "\"))";
    out += " (padstack (mode custom)";
    for (std::size_t i = 1; i < rows.size(); ++i)
        out += " (layer \"" + rows[i].layer + "\" (shape " + rows[i].land.shape() + ") " +
               land(rows[i].land, false) + ")";
    return out + ")";
}

std::string hrpad_property(const HrPad& pad, std::string_view pin) {
    require(!pin.empty(), "missing pin");
    return "(property " + quote_kicad_string("HRPAD." + std::string(pin)) + " \"" + identity(pad) +
           "\" (at 0 0) (layer \"F.Fab\") (hide yes))";
}

HrPadLibrary::HrPadLibrary(std::vector<HrPad> definitions, HrPadBoards boards, HrPadRules rules)
    : rules_(rules) {
    require(rules.min_ring_nm >= 0 && rules.min_clearance_nm >= 0, "negative fabrication limit");
    for (const auto& def : definitions) {
        def.json();
        require(live_.pads.emplace(def.id, def).second, "duplicate padstack");
    }
    live_.boards = std::move(boards);
    for (const auto& [name, bytes] : live_.boards) {
        require(!name.empty(), "empty board key");
        auto pcb = read_kicad_pcb(bytes);
        require(pcb.raw_text == bytes, "expected KiCad text");
        for (const auto& item : instances(pcb, live_.pads)) update_pad(item, item.definition);
    }
}

std::vector<std::string> HrPadLibrary::verify() const {
    std::vector<std::string> holds;
    for (const auto& [name, bytes] : live_.boards) {
        const auto pcb = read_kicad_pcb(bytes);
        check_board(name, pcb, instances(pcb, live_.pads), rules_, holds);
    }
    return holds;
}

HrPadReview HrPadLibrary::stage(const HrPad& draft, State& next) const {
    const auto& old = definition(draft.id);
    require(draft.revision > old.revision && draft.layers.size() == old.layers.size(),
            "stale revision or changed layer count");
    HrPadReview review{old, draft, PadstackEditor::section(old), PadstackEditor::section(draft), rules_,
                       {},  {}};
    next = live_;
    next.pads.at(draft.id) = draft;
    check_ring(review.new_layers, rules_, draft.id, review.holds);
    const auto digest = draft.sha256(), source = old.sha256();
    for (auto& [name, bytes] : next.boards) {
        const auto pcb = read_kicad_pcb(bytes);
        const auto board_digest = input_sha256(bytes);
        struct Edit {
            std::size_t end;
            std::string bytes;
        };
        std::map<std::size_t, Edit, std::greater<>> edits;
        for (const auto& item : instances(pcb, live_.pads)) {
            if (item.definition.id != draft.id) continue;
            const auto& p = item.pad;
            PadBinding binding{p.footprint_ref,
                               draft.id,
                               source,
                               {p.pad_number, nm(p.local_position_um.x), nm(p.local_position_um.y)}};
            HrPadDiff diff{name, board_digest, binding, binding, item.raw, update_pad(item, draft)};
            diff.after.sha256 = digest;
            edits.emplace(p.byte_start, Edit{p.byte_end, diff.proposed_pad});
            edits.emplace(item.value.byte_start,
                          Edit{item.value.byte_end, quote_kicad_string(draft.id + "@" + digest)});
            review.changes.push_back(std::move(diff));
        }
        for (const auto& [begin, edit] : edits) bytes.replace(begin, edit.end - begin, edit.bytes);
        if (edits.empty()) continue;
        const auto updated = read_kicad_pcb(bytes);
        const auto bound = instances(updated, next.pads);
        for (const auto& item : bound) {
            const auto& after = item.pad;
            const auto* before = pcb.find_pad(after.footprint_ref, after.pad_number);
            require(before && before->position_um.x == after.position_um.x &&
                        before->position_um.y == after.position_um.y &&
                        before->local_position_um.x == after.local_position_um.x &&
                        before->local_position_um.y == after.local_position_um.y,
                    "changed pad center or pin");
        }
        check_board(name, updated, bound, rules_, review.holds);
    }
    return review;
}

HrPadReview HrPadLibrary::preview(const HrPad& draft) const {
    State next;
    return stage(draft, next);
}

bool HrPadLibrary::approve(const HrPadReview& reviewed) {
    auto it = live_.pads.find(reviewed.after.id);
    if (it == live_.pads.end() || it->second != reviewed.before || !reviewed.holds.empty()) return false;
    State next;
    auto checked = stage(reviewed.after, next);
    if (!checked.holds.empty() || checked != reviewed) return false;
    previous_ = std::move(live_);
    live_ = std::move(next);
    return true;
}

bool HrPadLibrary::rollback() {
    if (!previous_) return false;
    live_ = std::move(*previous_);
    previous_.reset();
    return true;
}
} // namespace kr
