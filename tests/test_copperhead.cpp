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
#include "kr/ses_reader.hpp"
#include "kr/ses_writer.hpp"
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

namespace {

RouteResult ses_to_route_result(Board& board, const SesData& ses) {
    RouteResult res;
    res.nets.resize(board.nets.size());
    std::map<std::string, int> padstack_index;
    for (std::size_t i = 0; i < board.vias.size(); ++i) padstack_index[board.vias[i].name] = static_cast<int>(i);
    for (const auto& ps : ses.padstacks) {
        if (padstack_index.count(ps.name)) continue;
        ViaPadstack vp;
        vp.name = ps.name;
        vp.diameter = ps.diameter_um;
        vp.drill = ps.drill_um > 0.0 ? ps.drill_um : 300.0;
        vp.top = vp.layer_from = 0;
        vp.bot = vp.layer_to = static_cast<int>(board.layers.size()) - 1;
        vp.kind = ViaKind::Through;
        const int idx = static_cast<int>(board.vias.size());
        board.vias.push_back(vp);
        padstack_index[ps.name] = idx;
    }
    for (const auto& w : ses.wires) {
        const int ni = board.net_index(w.net);
        const int li = board.layer_index(w.layer);
        REQUIRE(ni >= 0);
        REQUIRE(li >= 0);
        res.nets[static_cast<std::size_t>(ni)].wires.push_back({li, w.width_um, w.pts});
    }
    for (const auto& v : ses.vias) {
        const int ni = board.net_index(v.net);
        REQUIRE(ni >= 0);
        auto it = padstack_index.find(v.padstack);
        REQUIRE(it != padstack_index.end());
        res.nets[static_cast<std::size_t>(ni)].vias.push_back({it->second, v.pos});
    }
    return res;
}

Board make_crossing_fixture_board(bool include_fcu_parallel_bridge) {
    Board b;
    b.layers = {{"F.Cu", false}, {"B.Cu", false}};
    b.boundaries.push_back({{0.0, -40000.0}, {40000.0, -40000.0}, {40000.0, 0.0}, {0.0, 0.0}});
    b.default_width = 250.0;
    b.default_clearance = 200.0;
    ViaPadstack vp;
    vp.name = "Via[0-1]_600:300_um";
    vp.diameter = 600.0;
    vp.drill = 300.0;
    vp.top = vp.layer_from = 0;
    vp.bot = vp.layer_to = 1;
    vp.kind = ViaKind::Through;
    b.vias.push_back(vp);

    Net vcc;
    vcc.name = "VCC";
    vcc.width = 250.0;
    vcc.clearance = 200.0;
    vcc.via = 0;
    // Pad 0 (F.Cu SMD), Pad 1 (F.Cu SMD), Pad 2 (PTH on both layers).
    auto add_pad = [&](const char* ref, const char* pin, Vec2 pos, bool pth) {
        Pad p;
        p.ref = ref;
        p.pin = pin;
        p.net = 0;
        p.pos = pos;
        if (pth) {
            p.copper.push_back({-1, Shape::circle(pos, 850.0)});
        } else {
            p.copper.push_back({0, Shape::rect(pos.x - 450.0, pos.y - 450.0, pos.x + 450.0, pos.y + 450.0)});
        }
        vcc.pads.push_back(static_cast<int>(b.pads.size()));
        b.pads.push_back(std::move(p));
    };
    add_pad("C1", "1", {10000.0, -10000.0}, false);
    add_pad("U1", "8", {10000.0, -20000.0}, false);
    add_pad("J1", "1", {25000.0, -15000.0}, true);
    if (include_fcu_parallel_bridge) {
        // Extra F.Cu pad so the parallel F.Cu path connects J1 even without the B.Cu branch.
        add_pad("R1", "1", {20000.0, -20000.0}, false);
    }
    b.nets.push_back(std::move(vcc));
    return b;
}

}  // namespace

TEST_CASE("Item 1115: crossing fixture with vs without connecting via", "[copperhead][item1115]") {
    SECTION("Sole B.Cu branch without via disconnects the net and leaves a dangling end") {
        const Board b = make_crossing_fixture_board(false);
        RouteResult without_via;
        without_via.nets.resize(1);
        // F.Cu trunk crosses (10000, -15000); B.Cu branch starts at (10000, -15000) without a via.
        without_via.nets[0].wires.push_back({0, 250.0, {{10000.0, -10000.0}, {10000.0, -15000.0}, {10000.0, -20000.0}}});
        without_via.nets[0].wires.push_back({1, 250.0, {{10000.0, -15000.0}, {10900.0, -14100.0}, {25000.0, -15000.0}}});

        CHECK(verify_routes(b, without_via, {}).empty());
        CHECK_FALSE(krtest::copper_connected(b, without_via, 0));
        const auto dangling = krtest::dangling_track_ends(b, without_via, 0);
        REQUIRE(dangling.size() == 1);
        CHECK(norm(dangling[0] - Vec2{10000.0, -15000.0}) < 1e-3);

        RouteResult with_via = without_via;
        with_via.nets[0].vias.push_back({0, {10000.0, -15000.0}});
        CHECK(verify_routes(b, with_via, {}).empty());
        CHECK(krtest::copper_connected(b, with_via, 0));
        CHECK(krtest::dangling_track_ends(b, with_via, 0).empty());
    }

    SECTION("Redundant B.Cu branch without via stays pad-connected yet exposes a dangling end") {
        const Board b = make_crossing_fixture_board(true);
        RouteResult without_via;
        without_via.nets.resize(1);
        without_via.nets[0].wires.push_back({0, 250.0, {{10000.0, -10000.0}, {10000.0, -15000.0}, {10000.0, -20000.0}}});
        without_via.nets[0].wires.push_back({0, 250.0, {{10000.0, -20000.0}, {20000.0, -20000.0}, {25000.0, -15000.0}}});
        without_via.nets[0].wires.push_back({1, 250.0, {{10000.0, -15000.0}, {10900.0, -14100.0}, {25000.0, -15000.0}}});

        // Clearance verifier and pad connectivity both pass, matching the archived Item 105 blind spot.
        CHECK(verify_routes(b, without_via, {}).empty());
        CHECK(krtest::copper_connected(b, without_via, 0));
        const auto dangling = krtest::dangling_track_ends(b, without_via, 0);
        REQUIRE(dangling.size() == 1);
        CHECK(norm(dangling[0] - Vec2{10000.0, -15000.0}) < 1e-3);

        RouteResult with_via = without_via;
        with_via.nets[0].vias.push_back({0, {10000.0, -15000.0}});
        CHECK(verify_routes(b, with_via, {}).empty());
        CHECK(krtest::copper_connected(b, with_via, 0));
        CHECK(krtest::dangling_track_ends(b, with_via, 0).empty());
    }
}

TEST_CASE("Item 1115: Copperhead completion archived sessions and current-default route", "[copperhead][item1115]") {
    const std::string root = KR_SOURCE_DIR;
    const std::string pcb_path = root + "/bench/corpus/copperhead/test/fixtures/microboards/completion/board.kicad_pcb";
    const auto pcb = read_kicad_pcb_file(pcb_path);
    const auto rules = load_kicad_design_rules(pcb_path);
    const auto placement = extract_placement_board(pcb);

    auto load_completion_board = [&]() {
        Board b = build_verifier_board_from_kicad_pcb(pcb, placement, &rules);
        // Match the project edge clearance rule (0.3 mm) and supply the standard through via.
        if (b.vias.empty()) {
            ViaPadstack vp;
            vp.name = "Via[0-1]_600:300_um";
            vp.diameter = 600.0;
            vp.drill = 300.0;
            vp.top = vp.layer_from = 0;
            vp.bot = vp.layer_to = 1;
            vp.kind = ViaKind::Through;
            b.vias.push_back(vp);
            for (auto& net : b.nets) net.via = 0;
        }
        return b;
    };

    SECTION("Archived Item 105 session exposes VCC B.Cu dangling end at (117.8, 109.1) mm; adding a via clears it") {
        Board b = load_completion_board();
        const SesData faulty = read_ses_file(root + "/bench/sweeps/2026-12-17_item105-copperhead/completion/board.ses");
        RouteResult res = ses_to_route_result(b, faulty);

        CHECK(verify_routes(b, res, {}).empty());
        const int vcc = b.net_index("VCC");
        REQUIRE(vcc >= 0);
        for (int ni = 0; ni < static_cast<int>(b.nets.size()); ++ni) {
            CHECK(krtest::copper_connected(b, res, ni));
            const auto ends = krtest::dangling_track_ends(b, res, ni);
            if (ni == vcc) {
                REQUIRE(ends.size() == 1);
                CHECK(norm(ends[0] - Vec2{117800.0, -109100.0}) < 1e-3);
            } else {
                CHECK(ends.empty());
            }
        }

        // Adding the missing connecting via at (117.8, 109.1) mm removes the dangling end.
        REQUIRE_FALSE(b.vias.empty());
        res.nets[static_cast<std::size_t>(vcc)].vias.push_back({0, {117800.0, -109100.0}});
        CHECK(verify_routes(b, res, {}).empty());
        CHECK(krtest::copper_connected(b, res, vcc));
        CHECK(krtest::dangling_track_ends(b, res, vcc).empty());
    }

    SECTION("Archived Item 111 control session has zero dangling ends") {
        Board b = load_completion_board();
        const SesData clean = read_ses_file(root + "/bench/sweeps/2026-12-19_item111-engine/board.ses");
        const RouteResult res = ses_to_route_result(b, clean);

        CHECK(verify_routes(b, res, {}).empty());
        for (int ni = 0; ni < static_cast<int>(b.nets.size()); ++ni) {
            CHECK(krtest::copper_connected(b, res, ni));
            CHECK(krtest::dangling_track_ends(b, res, ni).empty());
        }
    }

    SECTION("Current defaults route 14/14 deterministically across 1t and 4t with zero dangling ends") {
        const Board b = load_completion_board();
        RouterOptions opt1;
        opt1.edge_clearance_um = 300.0;
        opt1.threads = 1;
        RouterOptions opt4 = opt1;
        opt4.threads = 4;

        const RouteResult r1 = route_board(b, opt1);
        const RouteResult r4 = route_board(b, opt4);
        REQUIRE(r1.connections == 14);
        REQUIRE(r1.connections_routed == 14);
        REQUIRE(r4.connections == 14);
        REQUIRE(r4.connections_routed == 14);
        CHECK(r1.nets_dropped_by_verifier == 0);
        CHECK(r4.nets_dropped_by_verifier == 0);
        CHECK(verify_routes(b, r1, opt1).empty());
        CHECK(verify_routes(b, r4, opt4).empty());
        for (int ni = 0; ni < static_cast<int>(b.nets.size()); ++ni) {
            CHECK(krtest::copper_connected(b, r1, ni));
            CHECK(krtest::dangling_track_ends(b, r1, ni).empty());
        }
        std::ostringstream s1, s4;
        write_ses(s1, b, r1, "board.ses", "board.dsn");
        write_ses(s4, b, r4, "board.ses", "board.dsn");
        CHECK(s1.str() == s4.str());
    }
}
