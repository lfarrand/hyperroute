// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#include <catch2/catch_test_macros.hpp>

#include <algorithm>
#include <cmath>
#include <cstdlib>
#include <fstream>
#include <limits>
#include <map>
#include <numbers>
#include <set>
#include <sstream>
#include <stdexcept>

#include "test_environment.hpp"
#include "kr/audit_report.hpp"
#include "kr/dsn_reader.hpp"
#include "kr/place_route_loop.hpp"
#include "kr/teardrops.hpp"
#include "route_checks.hpp"

using namespace kr;

namespace {

void check_import(const Board& board, const KiCadPcb& pcb) {
    REQUIRE(board.pins_not_found.empty());
    const auto layers = pcb.copper_layer_names();
    REQUIRE(layers.size() == board.layers.size());
    for (std::size_t i = 0; i < layers.size(); ++i)
        REQUIRE(layers[i] == board.layers[i].name);

    // These boards have unique pin numbers per part. Paste apertures have no DSN pin.
    std::set<std::pair<std::string, std::string>> remaining;
    for (const auto& part : pcb.footprints)
        for (const auto& pad : part.pads)
            if (!pad.copper_layers.empty())
                REQUIRE(remaining.emplace(part.reference, pad.pad_number).second);
    for (const auto& pin : board.pads) {
        CAPTURE(pin.ref, pin.pin);
        REQUIRE(remaining.erase({pin.ref, pin.pin}) == 1);
        const auto* pad = pcb.find_pad(pin.ref, pin.pin);
        REQUIRE(pad != nullptr);
        REQUIRE(pad->net_name == (pin.net < 0 ? "" : board.nets.at(pin.net).name));
        REQUIRE(norm(pin.pos - Vec2{pad->position_um.x, -pad->position_um.y}) < 0.0011);
        for (std::size_t i = 0; i < layers.size(); ++i)
            REQUIRE(pin.on_layer(static_cast<int>(i)) == pad->on_layer(layers[i]));
    }
    REQUIRE(remaining.empty());
}

Vec2 flip(Vec2 p) { return {p.x, -p.y}; }

RouteResult import_copper(Board& board, const KiCadPcb& pcb) {
    // Submit all tracks and vias so verify_routes checks them against the pads and each other.
    RouteResult candidate;
    candidate.nets.resize(board.nets.size());
    for (const auto& s : pcb.segments) {
        const int layer = board.layer_index(s.layer);
        REQUIRE(layer >= 0);
        auto& net = candidate.nets.at(board.net_index(s.net_name));
        net.wires.push_back({layer, s.width_um, {flip(s.start_um), flip(s.end_um)}});
    }
    for (const auto& v : pcb.vias) {
        ViaPadstack pad;
        pad.diameter = v.size_um;
        pad.drill = v.drill_um;
        pad.top = pad.layer_from = board.layer_index(v.start_layer);
        pad.bot = pad.layer_to = board.layer_index(v.end_layer);
        REQUIRE(pad.top >= 0);
        REQUIRE(pad.bot > pad.top);
        REQUIRE(parse_via_kind(v.via_type, pad.kind));
        // KiCad also uses "blind" for vias with two inner endpoints.
        if (pad.kind == ViaKind::Blind && pcb.is_inner_copper_layer(v.start_layer) &&
            pcb.is_inner_copper_layer(v.end_layer))
            pad.kind = ViaKind::Buried;
        const int index = static_cast<int>(board.vias.size());
        board.vias.push_back(pad);
        candidate.nets.at(board.net_index(v.net_name)).vias.push_back({index, flip(v.position_um)});
    }
    return candidate;
}

// Copperhead counts the net boxes that cross each 2 mm cell. Start at the
// top left in KiCad coordinates. A cell at exactly the limit is legal.
void check_capacity(const Board& board, std::ostream& out) {
    constexpr double cell = 2000;
    const auto edge = board.outline_bbox();
    const double pitch = board.default_width + board.default_clearance;
    REQUIRE(pitch > 0);
    const int capacity = std::max(1, static_cast<int>(cell / pitch)) * static_cast<int>(board.layers.size());
    const int cols = static_cast<int>(std::ceil((edge.x1 - edge.x0) / cell));
    const int rows = static_cast<int>(std::ceil((edge.y1 - edge.y0) / cell));
    REQUIRE(cols > 0);
    REQUIRE(rows > 0);
    std::vector<std::vector<const Net*>> cells(cols * rows);
    for (const auto& net : board.nets) {
        if (net.pads.size() < 2) continue;
        Box box;
        for (int i : net.pads) box.add(board.pads.at(i).pos);
        const int left = std::max(0, static_cast<int>(std::floor((box.x0 - edge.x0) / cell)));
        const int top = std::max(0, static_cast<int>(std::floor((edge.y1 - box.y1) / cell)));
        const int right = std::min(cols - 1, static_cast<int>(std::floor((box.x1 - edge.x0) / cell)));
        const int bottom = std::min(rows - 1, static_cast<int>(std::floor((edge.y1 - box.y0) / cell)));
        for (int y = top; y <= bottom; ++y)
            for (int x = left; x <= right; ++x)
                cells[y * cols + x].push_back(&net);
    }
    // The metric gives a count. Name the part with the most distinct nets
    // in overloaded cells. The reference breaks a tie in lexical order.
    std::map<std::string, std::set<std::string>> affected;
    int overflow = 0, peak = 0;
    for (const auto& nets : cells) {
        const int demand = static_cast<int>(nets.size());
        peak = std::max(peak, demand);
        if (demand <= capacity) continue;
        ++overflow;
        for (const auto* net : nets)
            for (int i : net->pads) affected[board.pads.at(i).ref].insert(net->name);
    }
    out << "capacity\t" << capacity << '\t' << peak << '\t' << overflow << '\n';
    if (!affected.empty()) {
        const auto worst = std::ranges::max_element(affected, {}, [](const auto& p) { return p.second.size(); });
        out << "diagnostic\tquality.congestion\t" << worst->first << '\n';
    }
}

void check_attachment(const Board& board, const std::string& ref, double limit,
                      std::istream& rule, std::ostream& out) {
    std::string target;
    REQUIRE(static_cast<bool>(rule >> target));
    std::set<std::string> pins;
    for (std::string pin; rule >> pin;) pins.insert(pin);
    REQUIRE_FALSE(pins.empty());
    double gap = std::numeric_limits<double>::infinity();
    for (const auto& a : board.pads) {
        if (a.ref != ref) continue;
        for (const auto& b : board.pads) {
            if (b.ref != target || !pins.contains(b.pin)) continue;
            for (const auto& x : a.copper)
                for (const auto& y : b.copper)
                    gap = std::min(gap, dist_shape_shape(x.shape, y.shape));
        }
    }
    REQUIRE(std::isfinite(gap));
    out << "gap\t" << gap << '\n';
    if (gap > limit + kZeroGap)
        out << "diagnostic\tintent.relative.attached\t" << ref << '\t' << target << '\n';
}

FloorplanSpec check_rule(const KiCadPcb& pcb, Board& board, const RouteResult& candidate,
                         PlacerBoard& parts, std::ostream& out) {
    FloorplanSpec floorplan;
    // The test supplies one constraint at a time. The unit for distance is the millimeter.
    const auto rule = krtest::environment("KR_MICROBOARD_RULE");
    if (!rule || rule->empty()) return floorplan;
    if (*rule == "capacity") {
        check_capacity(board, out);
        return floorplan;
    }
    std::istringstream input_rule(*rule);
    std::string kind, name;
    double mm = 0;
    REQUIRE(static_cast<bool>(input_rule >> kind >> name >> mm));
    REQUIRE(mm > 0);
    if (kind == "attached") {
        check_attachment(board, name, mm * 1000, input_rule, out);
    } else if (kind == "spread") {
        const auto* anchor = pcb.find_footprint(name);
        REQUIRE(anchor != nullptr);
        const KiCadFootprint* worst = nullptr;
        double spread = -1;
        for (std::string ref; input_rule >> ref;) {
            const auto* part = pcb.find_footprint(ref);
            REQUIRE(part != nullptr);
            const double distance = norm(part->position_um - anchor->position_um);
            if (distance > spread) {
                spread = distance;
                worst = part;
            }
        }
        REQUIRE(worst != nullptr);
        if (spread > mm * 1000)
            out << "diagnostic\tintent.functional.group.spread\t" << worst->reference << '\n';
    } else if (kind == "capacitor") {
        DecouplingAuditOptions options;
        options.use_canonical_net_names = false;
        options.explicit_supply_nets = {name};
        options.explicit_ground_nets = {"GND"};
        options.check_routed_path_distance = false;
        options.max_distance_mm = mm;
        const auto report = audit_decoupling_proximity(pcb, options);
        REQUIRE(report.decoupling_caps_found == 1);
        out << "checked\t" << report.total_ic_supply_pins_checked << '\n';
        for (const auto& f : report.findings) {
            REQUIRE(f.rule_id == "decoupling-review.decoupling-too-far");
            REQUIRE(f.net_name == name);
            REQUIRE(f.threshold_um == mm * 1000);
            out << "distant\t" << f.ic_ref << '\t' << f.pin_number << '\t' << f.nearest_cap_ref
                << '\t' << f.euclidean_distance_um.value() << '\n';
        }
    } else if (kind == "width") {
        auto& net = board.nets.at(board.net_index(name));
        net.class_name = "intent";
        net.width = mm * 1000;
        RouterOptions strict;
        strict.no_neckdown_classes = {net.class_name};
        for (const auto& v : verify_routes(board, candidate, strict)) {
            REQUIRE(v.what.starts_with("neckdown forbidden on class: width "));
            out << "width\t" << board.nets.at(v.net_a).name << '\t' << v.what << '\n';
        }
    } else if (kind == "west") {
        // For a fixed orientation the east limit of the fence includes the full courtyard width.
        const auto it = std::ranges::find(parts.parts, name, &PlacerPart::ref);
        REQUIRE(it != parts.parts.end());
        const auto box = placer_part_courtyard_world(*it);
        const auto edge = parts.outline_bbox();
        auto& connector = floorplan.blocks.emplace_back();
        connector.name = "west";
        connector.refs = {name};
        connector.hard_fence_exclusive = false;
        const double east = edge.x0 + mm * 1000 + (box.x1 - box.x0);
        connector.hard_fence_um = FloorplanBox{edge.x0, edge.y0, east, edge.y1};
        out << "west_gap\t" << box.x0 - edge.x0 << '\n';
    } else if (kind == "ring") {
        const auto* hole = pcb.find_pad(name, "");
        REQUIRE(hole != nullptr);
        REQUIRE(hole->pad_type == "np_thru_hole");
        // The ring starts at the drill edge. Exclude its owner from the component check.
        const double radius = hole->drill_um / 2 + mm * 1000;
        PlacerKeepout ring;
        ring.name = name;
        for (int i = 0; i < 128; ++i) {
            const double angle = i * 2 * std::numbers::pi / 128;
            ring.polygon_um.push_back(flip(hole->position_um) + Vec2{std::cos(angle), std::sin(angle)} * radius);
        }
        parts.keepouts.push_back(ring);
        const auto removed = std::erase_if(parts.parts, [&](const auto& part) { return part.ref == name; });
        REQUIRE(removed == 1);
    } else {
        REQUIRE(kind == "separation");
        FloorplanBlock a, b;
        a.name = name;
        REQUIRE(static_cast<bool>(input_rule >> b.name));
        for (auto* block : {&a, &b}) {
            block->refs.resize(2);
            REQUIRE(static_cast<bool>(input_rule >> block->refs[0] >> block->refs[1]));
            floorplan.blocks.push_back(*block);
        }
        auto& gap = floorplan.keep_away.emplace_back();
        gap.block_a = a.name;
        gap.block_b = b.name;
        gap.hard = true;
        gap.min_distance_um = mm * 1000;

        // Report one pair for the intent. Keep all hard placement failures below.
        const auto courtyard = [&](const std::string& ref) {
            const auto it = std::ranges::find(parts.parts, ref, &PlacerPart::ref);
            REQUIRE(it != parts.parts.end());
            const auto box = placer_part_courtyard_world(*it);
            return Shape::rect(box.x0, box.y0, box.x1, box.y1);
        };
        double minimum = std::numeric_limits<double>::infinity();
        std::pair<std::string, std::string> nearest;
        for (const auto& x : a.refs) {
            for (const auto& y : b.refs) {
                const double distance = dist_shape_shape(courtyard(x), courtyard(y));
                if (distance < minimum) {
                    minimum = distance;
                    nearest = {x, y};
                }
            }
        }
        if (minimum < gap.min_distance_um)
            out << "diagnostic\tintent.functional.separation\t" << nearest.first << '\t' << nearest.second << '\n';
    }
    return floorplan;
}

}  // namespace

TEST_CASE("The verification adapter preserves rounded corners and rejects missing radii", "[microboard]") {
    const auto pcb = read_kicad_pcb(R"((kicad_pcb
        (layers (0 "F.Cu" signal) (31 "B.Cu" signal))
        (footprint "example" (layer "F.Cu") (at 10 20) (property "Reference" "U1")
            (pad "2" smd roundrect (at 0 0 90) (size 2 1) (layers "F.Cu") (roundrect_rratio 0.25))
            (pad "2" smd roundrect (at 4 0) (size 2 1) (layers "F.Cu") (roundrect_rratio 0)))))");
    const auto placement = extract_placement_board(pcb);
    const auto router = build_router_board_from_kicad_pcb(pcb, placement);
    const auto checked = build_verifier_board_from_kicad_pcb(pcb, placement, nullptr);
    REQUIRE(checked.pads.size() == 2);
    REQUIRE(router.pads.size() == 2);
    const Vec2 corner{10500, -19000};
    CHECK(point_in_shape(corner, router.pads.front().copper.at(0).shape));
    REQUIRE(checked.pads.front().copper.size() == 1);
    const auto& copper = checked.pads.front().copper.front();
    CHECK(copper.layer == 0);
    const double distance = dist_point_shape(corner, copper.shape);
    CHECK(std::abs(distance - 250 * (std::sqrt(2.0) - 1)) < kZeroGap);
    CHECK(point_in_shape({15000, -19500}, checked.pads.back().copper.at(0).shape));

    auto text = pcb.raw_text;
    const std::string radius = "(roundrect_rratio 0.25)";
    auto capsule = text;
    capsule.replace(capsule.find(radius), radius.size(), "(roundrect_rratio 0.5)");
    const auto full = build_verifier_board_from_kicad_pcb(read_kicad_pcb(capsule), placement, nullptr);
    CHECK(full.pads.at(0).copper.at(0).shape.kind == Shape::Kind::Capsule);
    text.erase(text.find(radius), radius.size());
    const auto invalid = read_kicad_pcb(text);
    CHECK_THROWS_AS(build_verifier_board_from_kicad_pcb(invalid, placement, nullptr), std::invalid_argument);
}

// Only the Python tests read the expected results.
TEST_CASE("Check the copper and placement of a native microboard", "[.microboard]") {
    const auto input = krtest::environment("KR_MICROBOARD");
    const auto output = krtest::environment("KR_MICROBOARD_REPORT");
    REQUIRE(input);
    REQUIRE(output);
    const auto pcb = read_kicad_pcb_file(*input);
    const auto rules = load_kicad_design_rules(*input);
    REQUIRE(rules.find_net_class("Default") != nullptr);
    REQUIRE(pcb.arcs.empty());
    REQUIRE(pcb.zones.empty());
    const auto placement = extract_placement_board(pcb);
    // Check native copper and the original DSN geometry independently.
    const auto dsn = krtest::environment("KR_MICROBOARD_DSN");
    auto board = dsn && !dsn->empty() ? read_dsn(read_file(*dsn)) : build_verifier_board_from_kicad_pcb(pcb, placement, &rules);
    REQUIRE_FALSE(board.boundaries.empty());
    REQUIRE(board.fixed_wires.empty());
    REQUIRE(board.fixed_vias.empty());
    if (dsn && !dsn->empty()) check_import(board, pcb);

    const auto candidate = import_copper(board, pcb);

    std::ofstream out(*output);
    out << "board\t" << board.layers.size() << '\t' << pcb.segments.size() << '\t' << pcb.vias.size() << '\n';
    for (const auto& v : verify_routes(board, candidate, {})) {
        out << "violation\t" << board.nets.at(v.net_a).name << '\t'
            << (v.net_b < 0 ? "-" : board.nets.at(v.net_b).name) << '\t' << v.what << '\n';
    }
    bool unverified = false;
    const auto partition = extract_connectivity_partition(pcb, &unverified);
    REQUIRE_FALSE(unverified);
    for (const auto& [name, net] : partition) {
        const int ni = board.net_index(name);
        REQUIRE(ni >= 0);
        REQUIRE(board.nets[ni].pads.size() == net.pad_ids.size());
        const std::set<int> groups(net.component_ids.begin(), net.component_ids.end());
        REQUIRE_FALSE(groups.empty());
        CHECK(krtest::copper_connected(board, candidate, ni) == (groups.size() == 1));
        const auto& copper = candidate.nets[ni];
        out << "net\t" << name << '\t' << groups.size() - 1 << '\t' << copper.wires.size()
            << '\t' << copper.vias.size() << '\n';
    }

    // The Copperhead profile permits only through vias. Check that restriction separately.
    if (!pcb.vias.empty()) {
        board.via_span_rules.enforce_drill_pairs = true;
        board.via_span_rules.drill_pairs.emplace_back();
        for (const auto& issue : validate_via_span_rules(board, candidate, board.via_span_rules)) {
            // A library padstack has no net. Count each physical via once.
            if (issue.net < 0) {
                REQUIRE(issue.code == "forbidden_drill_pair");
                continue;
            }
            out << "profile\t" << issue.code << '\t' << board.nets.at(issue.net).name << '\t' << issue.message << '\n';
        }
    }
    auto parts = build_placer_board_from_placement(placement, pcb, &rules);
    const auto floorplan = check_rule(pcb, board, candidate, parts, out);
    PlacerOptions opt;
    opt.courtyard_margin_um = 0;
    for (const auto& v : verify_placement_legality(parts, floorplan, opt).violations) {
        out << "placement\t" << placer_violation_kind_name(v.kind) << '\t' << v.part_a << '\t' << v.part_b << '\n';
    }
    out.close();
    REQUIRE(out.good());
}
