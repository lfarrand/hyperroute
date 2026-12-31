// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#include "kr/daily_edit_ergonomics.hpp"

#include <algorithm>
#include <charconv>
#include "kr/portable_from_chars.hpp"
#include <cmath>
#include <numbers>
#include <stdexcept>

namespace kr {
namespace {

using D = EditDimension;

bool digit(char c) { return c >= '0' && c <= '9'; }

std::optional<double> number(std::string_view& text) {
    if (text.starts_with('+')) {
        text.remove_prefix(1);
        if (text.starts_with('-')) return {};
    }
    if (text.empty()) return {};
    double value = 0;
    auto r = kr::from_chars_double(text.data(), text.data() + text.size(), value);
    if (r.ec != std::errc{} || !std::isfinite(value)) return {};
    text.remove_prefix(static_cast<std::size_t>(r.ptr - text.data()));
    return value;
}

std::optional<double> scaled(double value, std::string_view prefix) {
    constexpr std::string_view prefixes = "pnum kMG";
    const auto i = prefix.empty() ? 4 : prefixes.find(prefix);
    if (prefix.size() > 1 || prefix == " " || i == prefixes.npos) return {};
    constexpr double factors[] = {1e-12, 1e-9, 1e-6, 1e-3, 1, 1e3, 1e6, 1e9};
    return value * factors[i];
}

bool natural(std::string_view a, std::string_view b) {
    while (!a.empty() && !b.empty()) {
        if (digit(a.front()) && digit(b.front())) {
            auto run = [](std::string_view& s) {
                auto n = s.substr(0, s.find_first_not_of("0123456789"));
                s.remove_prefix(n.size());
                return n;
            };
            const auto x = run(a), y = run(b);
            const auto u = x.substr(std::min(x.size(), x.find_first_not_of('0')));
            const auto v = y.substr(std::min(y.size(), y.find_first_not_of('0')));
            if (u.size() != v.size()) return u.size() < v.size();
            if (u != v) return u < v;
            if (x.size() != y.size()) return x.size() < y.size();
        } else {
            if (a.front() != b.front()) return a.front() < b.front();
            a.remove_prefix(1);
            b.remove_prefix(1);
        }
    }
    return a.empty() && !b.empty();
}

std::string decimal(double value) {
    char buf[64];
    const auto r = std::to_chars(buf, buf + sizeof(buf), value, std::chars_format::fixed, 6);
    if (r.ec != std::errc{} || !std::isfinite(value)) throw std::invalid_argument("invalid pose");
    return {buf, r.ptr};
}

std::string coordinates(Vec2 p) {
    return decimal(p.x / 1000) + " " + decimal(p.y / 1000);
}

// Test only pairs affected by this preview. All moved tracks belong to
// the selected footprint, so test their new geometry instead of stale spans.
bool copper_clear(const KiCadPcb& board, const KiCadFootprint& original, const KiCadFootprint& moved,
                  const std::vector<KiCadSegment>& changed, double gap) {
    const auto trace = [](const KiCadSegment& s) { return Shape::capsule(s.start_um, s.end_um, s.width_um / 2); };
    auto legal = [&](const Shape& shape, const std::string& layer, const std::string& net) {
        const auto conflict = [&](const std::string& name, const Shape& other) {
            if (!net.empty() && name == net) return false;
            const double distance = dist_shape_shape(shape, other);
            return !std::isfinite(distance) || distance <= kZeroGap || distance < gap;
        };
        for (const auto& fp : board.footprints) {
            if (&fp == &original) continue;
            for (const auto& pad : fp.pads)
                if (pad.on_layer(layer) && conflict(pad.net_name, pad.copper_shape_world())) return false;
        }
        for (const auto& via : board.vias) {
            const auto& span = via.span_layers;
            if (!span.empty() && std::find(span.begin(), span.end(), layer) == span.end()) continue;
            if (conflict(via.net_name, Shape::circle(via.position_um, via.size_um / 2))) return false;
        }
        for (const auto& segment : board.segments) {
            if (segment.layer != layer) continue;
            const auto it = std::find_if(changed.begin(), changed.end(), [&](const auto& edit) {
                return edit.top_level_index == segment.top_level_index;
            });
            if (conflict(segment.net_name, trace(it == changed.end() ? segment : *it))) return false;
        }
        return true;
    };
    for (const auto& pad : moved.pads)
        for (const auto& layer : pad.copper_layers)
            if (!legal(pad.copper_shape_world(), layer, pad.net_name)) return false;
    for (const auto& segment : changed)
        if (!legal(trace(segment), segment.layer, segment.net_name)) return false;
    return true;
}

}  // namespace

std::optional<double> edit_measurement(std::string_view token, D dimension) {
    const auto n = number(token);
    if (!n) return {};
    struct Unit { D kind; std::string_view name; double factor; };
    constexpr Unit units[] = {
        {D::length, "nm", .001}, {D::length, "um", 1}, {D::length, "mm", 1000},
        {D::length, "mil", 25.4}, {D::length, "in", 25400},
        {D::angle, "deg", 1}, {D::angle, "rad", 180 / std::numbers::pi},
        {D::time, "ps", 1}, {D::time, "ns", 1000}, {D::time, "us", 1e6},
        {D::resistance, "ohm", 1}, {D::capacitance, "F", 1}, {D::inductance, "H", 1},
        {D::voltage, "V", 1}, {D::current, "A", 1}
    };
    for (const auto& unit : units) {
        if (unit.kind != dimension || !token.ends_with(unit.name)) continue;
        const auto prefix = token.substr(0, token.size() - unit.name.size());
        if (!prefix.empty() && dimension < D::resistance) continue;
        const auto result = scaled(*n * unit.factor, prefix);
        if (result && std::isfinite(*result) && (*result != 0 || *n == 0)) return result;
    }
    return {};
}

std::optional<QuickPart> quick_place(std::string_view specification) {
    auto next = [&]() {
        specification.remove_prefix(std::min(specification.size(), specification.find_first_not_of(" \t")));
        auto word = specification.substr(0, specification.find_first_of(" \t"));
        specification.remove_prefix(word.size());
        return word;
    };
    QuickPart part;
    auto value = next();
    part.value = value;
    const auto n = number(value);
    if (!n || *n <= 0) return {};
    part.unit = "ohm";
    for (std::string_view suffix : {"ohm", "F", "H"}) {
        if (!value.ends_with(suffix)) continue;
        part.unit = suffix;
        value.remove_suffix(suffix.size());
        break;
    }
    const auto magnitude = scaled(*n, value);
    if (!magnitude || !std::isfinite(*magnitude) || *magnitude == 0) return {};
    part.magnitude = *magnitude;
    part.package = next();
    if (part.package.size() != 4 || !std::all_of(part.package.begin(), part.package.end(), digit) ||
        part.package == "0000") return {};
    for (auto word = next(); !word.empty(); word = next()) {
        if (word.ends_with('V') && !part.volts) {
            part.volts = edit_measurement(word, D::voltage);
            if (!part.volts || *part.volts <= 0) return {};
        } else if (word.ends_with('%') && !part.tolerance_percent) {
            part.tolerance_percent = number(word);
            if (!part.tolerance_percent || word != "%" || *part.tolerance_percent <= 0 ||
                *part.tolerance_percent > 100) return {};
        } else if (part.unit == "F" && part.dielectric.empty() &&
                   (word == "C0G" || word == "NP0" || word == "X7R" || word == "X5R")) {
            part.dielectric = word;
        } else return {};
    }
    return part;
}

ValueTabs::ValueTabs(const GuiSnapshot& snapshot, std::vector<std::string> references) {
    if (!snapshot.design || references.empty()) throw std::invalid_argument("empty selection");
    command_.base_revision = snapshot.revision;
    const auto& bytes = snapshot.design->board;
    const auto root = parse_kicad_sexpr(bytes);
    std::sort(references.begin(), references.end(), natural);
    if (root.head() != "kicad_pcb" || std::adjacent_find(references.begin(), references.end()) != references.end())
        throw std::invalid_argument("invalid board or duplicate selection");
    std::map<std::string, Field> selected;
    for (std::size_t i = 1; i < root.size(); ++i) {
        const auto& fp = root.items[i];
        if (fp.head() != "footprint") continue;
        std::string ref;
        const KiCadSExpr* value = nullptr;
        for (const auto* property : fp.find_all("property")) {
            if (property->atom_at(1) == "Reference") ref = property->atom_at(2);
            if (property->atom_at(1) == "Value") value = &property->items.at(2);
        }
        if (!std::binary_search(references.begin(), references.end(), ref, natural)) continue;
        if (ref.empty() || !value || value->is_list || selected.contains(ref))
            throw std::invalid_argument("missing or ambiguous value field");
        selected.emplace(ref, Field{ref, bytes.substr(fp.byte_start, fp.byte_end - fp.byte_start), i,
                                    value->byte_start - fp.byte_start, value->byte_end - value->byte_start});
    }
    for (const auto& ref : references) fields_.push_back(std::move(selected.at(ref)));
}

std::string_view ValueTabs::current() const {
    const auto i = command_.edits.replace_top_level_raw.size();
    return i == fields_.size() ? std::string_view{} : fields_[i].reference;
}

void ValueTabs::tab(std::string_view value) {
    if (value.empty() || value.find_first_of("\r\n\0", 0, 3) != value.npos) throw std::invalid_argument("invalid value");
    auto& edits = command_.edits.replace_top_level_raw;
    const auto& f = fields_.at(edits.size());
    auto raw = f.raw;
    raw.replace(f.offset, f.length, quote_kicad_string(value));
    edits.emplace_back(f.index, std::move(raw));
}

GuiCommand ValueTabs::finish() const {
    if (!current().empty()) throw std::logic_error("incomplete value edits");
    return command_;
}

GuiCommand preview_pose(const KiCadPcb& board, std::uint64_t revision, std::string_view reference,
                        double delta_deg, Vec2 nudge_um, const EditClearance& clear, double clearance_um) {
    const KiCadFootprint* original = nullptr;
    for (const auto& fp : board.footprints) {
        if (fp.reference != reference) continue;
        if (original || fp.locked) throw std::invalid_argument("ambiguous or locked part");
        original = &fp;
    }
    if (!original || !clear || !std::isfinite(clearance_um) || clearance_um < 0 || !std::isfinite(delta_deg) || !std::isfinite(nudge_um.x) ||
        !std::isfinite(nudge_um.y)) throw std::invalid_argument("invalid preview request");
    const auto snap = [](Vec2 p) {
        return Vec2{std::round(p.x * 1000) / 1000, std::round(p.y * 1000) / 1000};
    };
    auto moved = *original;
    moved.position_um = snap(original->position_um + nudge_um);
    const auto angle = [](double degrees) { return std::round(std::remainder(degrees, 360) * 1e6) / 1e6; };
    moved.rotation_deg = angle(original->rotation_deg + delta_deg);
    const auto turn = moved.rotation_deg - original->rotation_deg;
    for (auto& pad : moved.pads) {
        if (pad.locked) throw std::invalid_argument("locked pad");
        pad.position_um = moved.position_um + rotate(pad.local_position_um, -moved.rotation_deg);
        pad.rotation_deg = angle(pad.rotation_deg + turn);
    }
    GuiCommand command;
    command.base_revision = revision;
    auto& replacements = command.edits.replace_top_level_raw;
    const auto& fp = board.root.items.at(original->top_level_index);
    auto raw = board.raw_text.substr(fp.byte_start, fp.byte_end - fp.byte_start);
    auto replace = [](std::string& bytes, const KiCadSExpr& parent, const KiCadSExpr* field, std::string text) {
        if (!field) throw std::invalid_argument("missing geometry");
        bytes.replace(field->byte_start - parent.byte_start, field->byte_end - field->byte_start, text);
    };
    const auto pads = fp.find_all("pad");
    const auto* at = fp.find("at");
    if (pads.size() != moved.pads.size() || !at) throw std::invalid_argument("inconsistent native footprint");
    // Replace spans from right to left, including files with an out-of-order anchor.
    std::map<std::size_t, std::pair<const KiCadSExpr*, std::string>, std::greater<>> patches;
    auto patch_at = [&](const KiCadSExpr* node, Vec2 point, double rotation) {
        if (!node) throw std::invalid_argument("missing pad position");
        patches[node->byte_start] = {node, "(at " + coordinates(point) + " " + decimal(rotation) + ")"};
    };
    patch_at(at, moved.position_um, moved.rotation_deg);
    for (std::size_t i = 0; i < pads.size(); ++i)
        patch_at(pads[i]->find("at"), moved.pads[i].local_position_um, moved.pads[i].rotation_deg);
    for (const auto& entry : patches) replace(raw, fp, entry.second.first, entry.second.second);
    replacements.emplace_back(original->top_level_index, std::move(raw));

    std::vector<KiCadSegment> changed;
    for (auto track : board.segments) {
        const auto follow = [&](Vec2& endpoint) {
            for (std::size_t i = 0; i < original->pads.size(); ++i) {
                const auto& pad = original->pads[i];
                if (!pad.on_layer(track.layer) || !point_in_shape(endpoint, pad.copper_shape_world())) continue;
                if (track.locked || pad.net_name.empty() || pad.net_name != track.net_name)
                    throw std::invalid_argument("locked or incompatible attachment");
                const auto& target = moved.pads[i];
                endpoint = snap(target.position_um + rotate(endpoint - pad.position_um, -turn));
                if (!point_in_shape(endpoint, target.copper_shape_world()))
                    throw std::invalid_argument("pad contact lost at board precision");
                return true;
            }
            return false;
        };
        const bool start = follow(track.start_um);
        const bool end = follow(track.end_um);
        if (!start && !end) continue;
        if (track.length_um() <= kZeroGap) throw std::invalid_argument("collapsed segment");
        const auto& segment = board.root.items.at(track.top_level_index);
        auto text = board.raw_text.substr(segment.byte_start, segment.byte_end - segment.byte_start);
        const auto* a = segment.find("start");
        const auto* b = segment.find("end");
        if (!a || !b) throw std::invalid_argument("missing segment endpoint");
        auto update_start = [&] { replace(text, segment, a, "(start " + coordinates(track.start_um) + ")"); };
        if (start && a->byte_start > b->byte_start) update_start();
        if (end) replace(text, segment, b, "(end " + coordinates(track.end_um) + ")");
        if (start && a->byte_start < b->byte_start) update_start();
        replacements.emplace_back(track.top_level_index, std::move(text));
        changed.push_back(std::move(track));
    }
    if (!copper_clear(board, *original, moved, changed, clearance_um) || !clear(moved, changed))
        throw std::invalid_argument("clearance check failed");
    return command;
}

}  // namespace kr
