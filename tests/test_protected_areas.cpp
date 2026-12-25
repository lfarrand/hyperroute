// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
//
// Plan item 359: Protect an area of a layer from other nets.
#include <catch2/catch_approx.hpp>
#include <catch2/catch_test_macros.hpp>

#include <cmath>
#include <filesystem>
#include <fstream>
#include <sstream>
#include <stdexcept>
#include <string>
#include <vector>

#include "kr/board.hpp"
#include "kr/cli.hpp"
#include "kr/dru_rules.hpp"
#include "kr/dsn_reader.hpp"
#include "kr/kicad_pcb.hpp"
#include "kr/power_planes.hpp"
#include "kr/router.hpp"
#include "kr/routing_plan.hpp"
#include "route_checks.hpp"

using namespace kr;

namespace {

namespace fs = std::filesystem;

struct TempDir {
    fs::path dir;
    explicit TempDir(const std::string& tag) {
        dir = fs::temp_directory_path() / ("kr_item359_" + tag);
        fs::remove_all(dir);
        fs::create_directories(dir);
    }
    ~TempDir() {
        std::error_code ec;
        fs::remove_all(dir, ec);
    }
};

void write_text_file(const fs::path& p, const std::string& content) {
    std::ofstream f(p, std::ios::binary);
    REQUIRE(f.good());
    f << content;
}

Shape make_rect_shape(double x0, double y0, double x1, double y1) {
    return Shape::polygon({{x0, y0}, {x1, y0}, {x1, y1}, {x0, y1}});
}

// 40 x 30 mm 2-layer board with:
//   - named keepout "ISLAND" on F.Cu covering [15..25] x [8..22] mm
//   - net VCC (permitted): two SMD pads on F.Cu inside ISLAND at (17, 15) and (23, 15)
//   - net SIG (foreign): two SMD pads on F.Cu flanking ISLAND at (10, 15) and (30, 15)
//   - net BOT_SIG (foreign on B.Cu): two SMD pads on B.Cu at (10, 15) and (30, 15)
//   - net GND (for pour tests): pads outside ISLAND at (5, 5), (35, 5), (5, 25), (35, 25)
Board make_item359_board(bool add_island_keepout = true, bool add_gnd = false) {
    Board b;
    b.name = "item359_test";
    b.default_width = 250.0;
    b.default_clearance = 200.0;
    b.layers = {{"F.Cu", false}, {"B.Cu", false}};
    b.boundaries = {{{0, 0}, {40000, 0}, {40000, 30000}, {0, 30000}}};

    ViaPadstack vp;
    vp.name = "Via[0-1]_600:300_um";
    vp.diameter = 600.0;
    vp.drill = 300.0;
    vp.top = 0;
    vp.bot = 1;
    b.vias.push_back(vp);

    auto add_net = [&](const std::string& name) -> int {
        Net n;
        n.name = name;
        n.width = 250.0;
        n.clearance = 200.0;
        n.via = 0;
        b.nets.push_back(std::move(n));
        return static_cast<int>(b.nets.size()) - 1;
    };
    auto add_smd = [&](const std::string& ref, const std::string& pin, int net, int layer, Vec2 pos) {
        Pad p;
        p.ref = ref;
        p.pin = pin;
        p.net = net;
        p.pos = pos;
        p.copper.push_back({layer, make_rect_shape(pos.x - 400, pos.y - 400, pos.x + 400, pos.y + 400)});
        const int idx = static_cast<int>(b.pads.size());
        b.pads.push_back(std::move(p));
        b.nets[static_cast<std::size_t>(net)].pads.push_back(idx);
    };

    const int n_vcc = add_net("VCC");
    const int n_sig = add_net("SIG");
    const int n_bot = add_net("BOT_SIG");

    add_smd("U1", "1", n_vcc, 0, {17000, 15000});
    add_smd("U1", "2", n_vcc, 0, {23000, 15000});
    add_smd("R1", "1", n_sig, 0, {10000, 15000});
    add_smd("R1", "2", n_sig, 0, {30000, 15000});
    add_smd("R2", "1", n_bot, 1, {10000, 15000});
    add_smd("R2", "2", n_bot, 1, {30000, 15000});

    if (add_gnd) {
        const int n_gnd = add_net("GND");
        add_smd("J1", "1", n_gnd, 0, {5000, 5000});
        add_smd("J1", "2", n_gnd, 0, {35000, 5000});
        add_smd("J1", "3", n_gnd, 0, {5000, 25000});
        add_smd("J1", "4", n_gnd, 0, {35000, 25000});
    }

    if (add_island_keepout) {
        Keepout ko;
        ko.kind = Keepout::Kind::All;
        ko.layer = 0;  // F.Cu only
        ko.shape = make_rect_shape(15000, 8000, 25000, 22000);
        ko.allowed_net = -1;
        ko.name = "ISLAND";
        b.keepouts.push_back(std::move(ko));
    }
    return b;
}

bool net_enters_shape_on_layer(const Board& b, const RouteResult& r, int net_idx, int layer, const Shape& area) {
    const NetRoute& nr = r.nets[static_cast<std::size_t>(net_idx)];
    for (const auto& w : nr.wires) {
        if (w.layer != layer) continue;
        for (std::size_t k = 0; k + 1 < w.pts.size(); ++k) {
            const Shape seg = Shape::capsule(w.pts[k], w.pts[k + 1], w.width * 0.5);
            if (dist_shape_shape(seg, area) <= 1e-3) return true;
        }
    }
    for (const auto& v : nr.vias) {
        if (v.padstack < 0 || static_cast<std::size_t>(v.padstack) >= b.vias.size()) continue;
        const ViaPadstack& vp = b.vias[static_cast<std::size_t>(v.padstack)];
        const LayerSpan sp = effective_via_span(b, vp);
        if (!sp.contains(layer)) continue;
        if (dist_point_shape(v.pos, area) <= vp.diameter * 0.5 + 1e-3) return true;
    }
    return false;
}

bool polygon_overlaps_shape(const std::vector<Vec2>& poly, const Shape& area) {
    if (poly.size() < 3) return false;
    return dist_shape_shape(Shape::polygon(poly), area) <= 1e-3;
}

std::string make_kicad_pcb_text(const std::string& extra_zones = "") {
    return R"PCB((kicad_pcb
  (version 20260206)
  (generator "pcbnew")
  (generator_version "10.0")
  (general (thickness 1.6))
  (layers
    (0 "F.Cu" signal)
    (2 "B.Cu" signal)
    (44 "Edge.Cuts" user)
  )
  (setup (pad_to_mask_clearance 0))
  (net 0 "")
  (net 1 "VCC")
  (net 2 "SIG")
  (net 3 "BOT_SIG")
  (net 4 "GND")
  (gr_rect (start 0 0) (end 40 30) (stroke (width 0.1) (type solid)) (layer "Edge.Cuts") (uuid "00000000-0000-4000-8000-000000000001"))
  (zone
    (net 0)
    (net_name "")
    (layer "F.Cu")
    (uuid "00000000-0000-4000-8000-000000000002")
    (name "ISLAND")
    (hatch edge 0.5)
    (connect_pads (clearance 0))
    (min_thickness 0.25)
    (keepout
      (tracks allowed)
      (vias allowed)
      (pads allowed)
      (copperpour allowed)
      (footprints allowed)
    )
    (polygon (pts (xy 15 -22) (xy 25 -22) (xy 25 -8) (xy 15 -8)))
  )
)PCB" + extra_zones +
           ")\n";
}

std::string make_dsn_text(bool include_named_keepout = true) {
    std::ostringstream os;
    os << "(pcb item359\n"
       << "  (parser (string_quote \") (space_in_quoted_tokens on) (host_cad \"KiCad\"))\n"
       << "  (resolution um 10)\n"
       << "  (unit um)\n"
       << "  (structure\n"
       << "    (layer F.Cu (type signal))\n"
       << "    (layer B.Cu (type signal))\n"
       << "    (boundary (path pcb 0 0 0 40000 0 40000 30000 0 30000 0 0))\n";
    if (include_named_keepout) {
        os << "    (keepout \"ISLAND\" (polygon F.Cu 0 15000 8000 25000 8000 25000 22000 15000 22000))\n";
    }
    os << "    (via \"Via[0-1]_600:300_um\")\n"
       << "    (rule (width 250) (clearance 200))\n"
       << "  )\n"
       << "  (placement\n"
       << "    (component \"SMD_F\" (place U1 17000 15000 front 0))\n"
       << "    (component \"SMD_F\" (place U2 23000 15000 front 0))\n"
       << "    (component \"SMD_F\" (place R1 10000 15000 front 0))\n"
       << "    (component \"SMD_F\" (place R2 30000 15000 front 0))\n"
       << "    (component \"SMD_B\" (place R3 10000 15000 front 0))\n"
       << "    (component \"SMD_B\" (place R4 30000 15000 front 0))\n"
       << "    (component \"SMD_F\" (place J1 5000 5000 front 0))\n"
       << "    (component \"SMD_F\" (place J2 35000 5000 front 0))\n"
       << "    (component \"SMD_F\" (place J3 5000 25000 front 0))\n"
       << "    (component \"SMD_F\" (place J4 35000 25000 front 0))\n"
       << "  )\n"
       << "  (library\n"
       << "    (image \"SMD_F\" (pin \"P_F\" 1 0 0))\n"
       << "    (image \"SMD_B\" (pin \"P_B\" 1 0 0))\n"
       << "    (padstack \"P_F\" (shape (rect F.Cu -400 -400 400 400)))\n"
       << "    (padstack \"P_B\" (shape (rect B.Cu -400 -400 400 400)))\n"
       << "    (padstack \"Via[0-1]_600:300_um\" (shape (circle F.Cu 600)) (shape (circle B.Cu 600)))\n"
       << "  )\n"
       << "  (network\n"
       << "    (net VCC (pins U1-1 U2-1))\n"
       << "    (net SIG (pins R1-1 R2-1))\n"
       << "    (net BOT_SIG (pins R3-1 R4-1))\n"
       << "    (net GND (pins J1-1 J2-1 J3-1 J4-1))\n"
       << "    (class kicad_default VCC SIG BOT_SIG GND (circuit (use_via \"Via[0-1]_600:300_um\")) (rule (width 250) (clearance 200)))\n"
       << "  )\n"
       << "  (wiring)\n"
       << ")\n";
    return os.str();
}

}  // namespace

TEST_CASE("Item 359: protected area keeps foreign tracks/vias out on that layer, allows permitted net, leaves other layers unchanged",
          "[item359][router]") {
    const Shape island = make_rect_shape(15000, 8000, 25000, 22000);
    const Board b = make_item359_board(/*add_island_keepout=*/true);

    RouterOptions opt;
    opt.threads = 1;
    opt.protected_areas = {{"ISLAND", "VCC"}};

    const RouteResult res = route_board(b, opt);
    REQUIRE(res.connections_routed == res.connections);
    REQUIRE(verify_routes(b, res, opt).empty());

    const int n_vcc = b.net_index("VCC");
    const int n_sig = b.net_index("SIG");
    const int n_bot = b.net_index("BOT_SIG");
    CHECK(krtest::copper_connected(b, res, n_vcc));
    CHECK(krtest::copper_connected(b, res, n_sig));
    CHECK(krtest::copper_connected(b, res, n_bot));

    // Permitted net VCC routes inside ISLAND on F.Cu.
    CHECK(net_enters_shape_on_layer(b, res, n_vcc, 0, island));

    // Foreign net SIG does NOT enter ISLAND on F.Cu (neither tracks nor vias).
    CHECK_FALSE(net_enters_shape_on_layer(b, res, n_sig, 0, island));

    // Foreign net BOT_SIG on B.Cu crosses the X-Y footprint of ISLAND unchanged.
    CHECK(net_enters_shape_on_layer(b, res, n_bot, 1, island));
    CHECK_FALSE(net_enters_shape_on_layer(b, res, n_bot, 0, island));
}

TEST_CASE("Item 359: generated pours of foreign nets stay out of protected area while permitted net and other layers are unaffected",
          "[item359][power_planes]") {
    const Shape island = make_rect_shape(15000, 8000, 25000, 22000);
    Board b = make_item359_board(/*add_island_keepout=*/true, /*add_gnd=*/true);
    apply_protected_areas(b, {{"ISLAND", "VCC"}});

    SECTION("Whole-board foreign pour on F.Cu avoids ISLAND; B.Cu pour is unchanged") {
        RouterOptions opt;
        opt.plane_specs = {"GND:F.Cu", "GND:B.Cu"};
        const PowerPlanePlanReport plan = plan_power_planes(b, opt);
        REQUIRE(plan.enabled);

        bool saw_fcu = false;
        bool saw_bcu = false;
        for (const auto& pz : plan.zones) {
            if (pz.net_name == "GND" && pz.layer_name == "F.Cu") {
                saw_fcu = true;
                CHECK_FALSE(polygon_overlaps_shape(pz.outline_dsn, island));
            } else if (pz.net_name == "GND" && pz.layer_name == "B.Cu") {
                saw_bcu = true;
                // B.Cu whole-board plane still covers the area under ISLAND.
                CHECK(point_in_polygon({20000, 15000}, pz.outline_dsn));
            }
        }
        CHECK(saw_fcu);
        CHECK(saw_bcu);
    }

    SECTION("Permitted net pour on F.Cu may enter ISLAND") {
        RouterOptions opt;
        opt.plane_specs = {"VCC:F.Cu"};
        const PowerPlanePlanReport plan = plan_power_planes(b, opt);
        REQUIRE(plan.enabled);
        REQUIRE(plan.zones.size() == 1);
        CHECK(point_in_polygon({20000, 15000}, plan.zones[0].outline_dsn));
    }

    SECTION("Split-plane pours on F.Cu keep foreign rail out of ISLAND") {
        RouterOptions opt;
        opt.plane_specs = {"GND:F.Cu", "VCC:F.Cu"};
        const PowerPlanePlanReport plan = plan_power_planes(b, opt);
        REQUIRE(plan.enabled);
        bool saw_gnd = false;
        bool saw_vcc = false;
        for (const auto& pz : plan.zones) {
            if (pz.layer_name != "F.Cu") continue;
            if (pz.net_name == "GND") {
                saw_gnd = true;
                CHECK_FALSE(polygon_overlaps_shape(pz.outline_dsn, island));
            } else if (pz.net_name == "VCC") {
                saw_vcc = true;
                CHECK(polygon_overlaps_shape(pz.outline_dsn, island));
            }
        }
        CHECK(saw_gnd);
        CHECK(saw_vcc);
    }
}

TEST_CASE("Item 359: unknown zone name, unknown net, empty fields, and conflicting nets are refused cleanly",
          "[item359][board]") {
    Board b = make_item359_board(/*add_island_keepout=*/true);

    CHECK_THROWS_AS(apply_protected_areas(b, {{"NO_SUCH_ZONE", "VCC"}}), std::invalid_argument);
    CHECK_THROWS_AS(apply_protected_areas(b, {{"ISLAND", "NO_SUCH_NET"}}), std::invalid_argument);
    CHECK_THROWS_AS(apply_protected_areas(b, {{"", "VCC"}}), std::invalid_argument);
    CHECK_THROWS_AS(apply_protected_areas(b, {{"ISLAND", ""}}), std::invalid_argument);
    CHECK_THROWS_AS(apply_protected_areas(b, {{"ISLAND", "VCC"}, {"ISLAND", "SIG"}}), std::invalid_argument);

    // Strong exception safety: failed call did not mutate ISLAND's allowed_net.
    CHECK(b.keepouts[0].allowed_net == -1);

    // Duplicate identical entry is accepted idempotently.
    REQUIRE_NOTHROW(apply_protected_areas(b, {{"ISLAND", "VCC"}, {"ISLAND", "VCC"}}));
    CHECK(b.keepouts[0].allowed_net == b.net_index("VCC"));
}

TEST_CASE("Item 359: KiCad PCB named zone and custom .kicad_dru disallow rules enforce area protection",
          "[item359][dru_rules]") {
    const KiCadPcb pcb = read_kicad_pcb(make_kicad_pcb_text());
    CHECK(kicad_pcb_has_zone_named(pcb, "ISLAND"));
    CHECK_FALSE(kicad_pcb_has_zone_named(pcb, "NO_SUCH_ZONE"));

    SECTION("apply_protected_areas resolves named KiCad zone onto DSN board and refuses unknown zone") {
        Board b = make_item359_board(/*add_island_keepout=*/false);
        CHECK_THROWS_AS(apply_protected_areas(b, {{"NO_SUCH_ZONE", "VCC"}}, pcb), std::invalid_argument);
        REQUIRE_NOTHROW(apply_protected_areas(b, {{"ISLAND", "VCC"}}, pcb));
        REQUIRE(b.keepouts.size() == 1);
        CHECK(b.keepouts[0].name == "ISLAND");
        CHECK(b.keepouts[0].layer == 0);
        CHECK(b.keepouts[0].allowed_net == b.net_index("VCC"));

        RouterOptions opt;
        opt.threads = 1;
        const RouteResult res = route_board(b, opt);
        REQUIRE(res.connections_routed == res.connections);
        REQUIRE(verify_routes(b, res, opt).empty());
        const Shape island = make_rect_shape(15000, 8000, 25000, 22000);
        CHECK(net_enters_shape_on_layer(b, res, b.net_index("VCC"), 0, island));
        CHECK_FALSE(net_enters_shape_on_layer(b, res, b.net_index("SIG"), 0, island));
        CHECK(net_enters_shape_on_layer(b, res, b.net_index("BOT_SIG"), 1, island));
    }

    SECTION("DruEngineConfig::protected_areas enforces tracks, vias, and pours and rejects unknown zone") {
        DruEngineConfig bad_cfg;
        bad_cfg.protected_areas = {{"NO_SUCH_ZONE", "VCC"}};
        const auto bad = DruRuleEngine::compile(pcb, KiCadDesignRules{}, bad_cfg);
        CHECK_FALSE(bad.ok());

        DruEngineConfig cfg;
        cfg.protected_areas = {{"ISLAND", "VCC"}};
        const auto eng = DruRuleEngine::compile(pcb, KiCadDesignRules{}, cfg);
        REQUIRE(eng.ok());
        const int fcu = eng.layer_index("F.Cu");
        const int bcu = eng.layer_index("B.Cu");
        const int n_vcc = eng.net_index("VCC");
        const int n_sig = eng.net_index("SIG");
        const std::uint64_t fcu_bit = std::uint64_t{1} << fcu;
        const std::uint64_t bcu_bit = std::uint64_t{1} << bcu;

        // Foreign net SIG blocked on F.Cu, permitted on B.Cu.
        CHECK(eng.is_segment_blocked_by_keepout({10000, -15000}, {30000, -15000}, 125.0, 0.0, fcu,
                                                KeepoutQueryKind::Track, n_sig));
        CHECK_FALSE(eng.is_segment_blocked_by_keepout({10000, -15000}, {30000, -15000}, 125.0, 0.0, bcu,
                                                      KeepoutQueryKind::Track, n_sig));
        CHECK(eng.is_via_blocked_by_keepout({20000, -15000}, 300.0, 0.0, fcu_bit | bcu_bit, n_sig));
        CHECK_FALSE(eng.is_via_blocked_by_keepout({20000, -15000}, 300.0, 0.0, bcu_bit, n_sig));
        CHECK(eng.has_pour_restrictions(fcu));
        CHECK_FALSE(eng.has_pour_restrictions(bcu));
        CHECK(eng.is_pour_blocked_at({20000, -15000}, 200.0, fcu, n_sig));

        // Permitted net VCC allowed inside ISLAND on F.Cu for tracks, vias, and pours.
        CHECK_FALSE(eng.is_segment_blocked_by_keepout({17000, -15000}, {23000, -15000}, 125.0, 0.0, fcu,
                                                      KeepoutQueryKind::Track, n_vcc));
        CHECK_FALSE(eng.is_via_blocked_by_keepout({20000, -15000}, 300.0, 0.0, fcu_bit | bcu_bit, n_vcc));
        CHECK_FALSE(eng.is_pour_blocked_at({20000, -15000}, 200.0, fcu, n_vcc));
    }

    SECTION("Custom .kicad_dru disallow rule checks copper edge radius and pour exclusion") {
        DruEngineConfig cfg;
        cfg.raw_dru_text = R"DRU(
            (version 1)
            (rule "protect_island"
                (layer "F.Cu")
                (condition "A.intersectsArea('ISLAND') && A.NetName != 'VCC'")
                (constraint disallow track via zone)
            )
        )DRU";
        const auto eng = DruRuleEngine::compile(pcb, KiCadDesignRules{}, cfg);
        REQUIRE(eng.ok());
        const int fcu = eng.layer_index("F.Cu");
        const int bcu = eng.layer_index("B.Cu");
        const int n_vcc = eng.net_index("VCC");
        const int n_sig = eng.net_index("SIG");
        const int n_gnd = eng.net_index("GND");

        // Track centerline 50 um outside y=-22000 (at y=-22050) with half-width 125 um -> edge enters ISLAND by 75 um!
        CHECK(eng.is_segment_blocked_by_keepout({16000, -22050}, {24000, -22050}, 125.0, 0.0, fcu,
                                                KeepoutQueryKind::Track, n_sig));
        // Track well outside (y=-22500, hw=125) -> clear.
        CHECK_FALSE(eng.is_segment_blocked_by_keepout({16000, -22500}, {24000, -22500}, 125.0, 0.0, fcu,
                                                      KeepoutQueryKind::Track, n_sig));
        // Via centered 100 um outside ISLAND with radius 300 um -> copper enters ISLAND -> blocked!
        CHECK(eng.is_via_blocked_by_keepout({20000, -22100}, 300.0, 0.0, std::uint64_t{1} << fcu, n_sig));
        // Permitted net VCC allowed.
        CHECK_FALSE(eng.is_segment_blocked_by_keepout({16000, -15000}, {24000, -15000}, 125.0, 0.0, fcu,
                                                      KeepoutQueryKind::Track, n_vcc));
        // Foreign net on B.Cu allowed.
        CHECK_FALSE(eng.is_segment_blocked_by_keepout({16000, -15000}, {24000, -15000}, 125.0, 0.0, bcu,
                                                      KeepoutQueryKind::Track, n_sig));
        // Generated pour for GND on F.Cu avoids ISLAND via DRU engine alone!
        Board b = make_item359_board(/*add_island_keepout=*/false, /*add_gnd=*/true);
        RouterOptions opt;
        opt.dru_engine = &eng;
        opt.plane_specs = {"GND:F.Cu", "VCC:F.Cu"};
        const PowerPlanePlanReport plan = plan_power_planes(b, opt);
        const Shape island = make_rect_shape(15000, 8000, 25000, 22000);
        CHECK(eng.is_pour_blocked_at({20000, -15000}, 200.0, fcu, n_gnd));
        CHECK_FALSE(eng.is_pour_blocked_at({20000, -15000}, 200.0, fcu, n_vcc));
        for (const auto& pz : plan.zones) {
            if (pz.net_name == "GND" && pz.layer_name == "F.Cu") {
                CHECK_FALSE(polygon_overlaps_shape(pz.outline_dsn, island));
            }
        }
    }
}

TEST_CASE("Item 359: RoutingPlan JSON protected_areas round-trip, validation, and runner enforcement",
          "[item359][routing_plan]") {
    const std::string json = R"JSON({
  "schema_version": 1,
  "kind": "hyperroute_pipeline_plan",
  "name": "protect-area-test",
  "protected_areas": [
    {"zone": "ISLAND", "net": "VCC"}
  ],
  "stages": [
    {"id": "route", "stage": "route", "params": {"threads": 1}}
  ]
})JSON";

    const PlanParseResult parsed = parse_routing_plan_json(json);
    REQUIRE(parsed.ok);
    REQUIRE(parsed.plan.protected_areas.size() == 1);
    CHECK(parsed.plan.protected_areas[0] == ProtectedArea{"ISLAND", "VCC"});

    const std::string ser = serialize_routing_plan_json(parsed.plan);
    const PlanParseResult reparsed = parse_routing_plan_json(ser);
    REQUIRE(reparsed.ok);
    CHECK(reparsed.plan == parsed.plan);
    CHECK(serialize_routing_plan_json(reparsed.plan) == ser);

    // Plugin serialization rejects protected_areas cleanly.
    CHECK_THROWS_AS(serialize_plugin_routing_plan_json(parsed.plan), std::invalid_argument);

    // Validation catches unknown key, empty zone, and conflicting nets.
    const std::string bad_key = R"JSON({
  "schema_version": 1,
  "protected_areas": [{"zone": "ISLAND", "net": "VCC", "extra": 1}],
  "stages": [{"id": "route", "stage": "route"}]
})JSON";
    CHECK_FALSE(parse_routing_plan_json(bad_key).ok);

    const std::string conflict_json = R"JSON({
  "schema_version": 1,
  "protected_areas": [{"zone": "ISLAND", "net": "VCC"}, {"zone": "ISLAND", "net": "SIG"}],
  "stages": [{"id": "route", "stage": "route"}]
})JSON";
    CHECK_FALSE(parse_routing_plan_json(conflict_json).ok);

    // Runner enforces protected area on valid board and rejects unknown zone cleanly.
    const Board b = make_item359_board(/*add_island_keepout=*/true);
    RoutingPlanRunner runner;
    const PlanExecutionReport exec = runner.run(b, parsed.plan);
    REQUIRE(exec.ok);
    const Shape island = make_rect_shape(15000, 8000, 25000, 22000);
    CHECK(net_enters_shape_on_layer(b, exec.result, b.net_index("VCC"), 0, island));
    CHECK_FALSE(net_enters_shape_on_layer(b, exec.result, b.net_index("SIG"), 0, island));

    RoutingPlan unknown_plan = parsed.plan;
    unknown_plan.protected_areas = {{"NO_SUCH_ZONE", "VCC"}};
    const PlanExecutionReport bad_exec = runner.run(b, unknown_plan);
    CHECK_FALSE(bad_exec.ok);
    REQUIRE_FALSE(bad_exec.validation_errors.empty());
    CHECK(bad_exec.validation_errors[0].path == "protected_areas");
}

TEST_CASE("Item 359: CLI --protect-area enforces protection and refuses unknown zone or malformed spec",
          "[item359][cli]") {
    TempDir tmp("cli");
    const fs::path dsn = tmp.dir / "board.dsn";
    const fs::path pcb = tmp.dir / "board.kicad_pcb";
    const fs::path ses = tmp.dir / "out.ses";
    const fs::path pcb_out = tmp.dir / "out.kicad_pcb";
    write_text_file(dsn, make_dsn_text(/*include_named_keepout=*/true));
    write_text_file(pcb, make_kicad_pcb_text());

    SECTION("Malformed specs exit with usage error") {
        for (const std::string& bad : {"badspec", "=VCC", "ISLAND="}) {
            std::ostringstream out, err;
            const int rc = run_cli({"--input", dsn.string(), "--output", ses.string(),
                                    "--protect-area", bad}, out, err);
            CHECK(rc == kExitUsage);
            CHECK(err.str().find("--protect-area") != std::string::npos);
        }
    }

    SECTION("Unknown zone name is refused cleanly") {
        std::ostringstream out, err;
        const int rc = run_cli({"--input", dsn.string(), "--output", ses.string(),
                                "--protect-area", "NO_SUCH_ZONE=VCC", "--threads", "1"}, out, err);
        CHECK(rc == kExitUsage);
        CHECK(err.str().find("NO_SUCH_ZONE") != std::string::npos);
    }

    SECTION("Valid --protect-area with --pcb-in and --plane writes clean session and excludes foreign pour") {
        const fs::path dsn_plain = tmp.dir / "board_no_ko.dsn";
        write_text_file(dsn_plain, make_dsn_text(/*include_named_keepout=*/false));
        std::ostringstream out, err;
        const int rc = run_cli({"--input", dsn_plain.string(), "--output", ses.string(),
                                "--pcb-in", pcb.string(), "--pcb-out", pcb_out.string(),
                                "--protect-area", "ISLAND=VCC", "--plane", "GND:F.Cu", "--threads", "1"},
                               out, err);
        INFO("stderr: " << err.str());
        REQUIRE(rc == kExitOk);
        REQUIRE(fs::exists(ses));
        REQUIRE(fs::exists(pcb_out));

        // Verify generated GND zone in output KiCad PCB stays outside ISLAND (KiCad Y-down: [15..25] x [-22..-8]).
        std::ifstream f(pcb_out, std::ios::binary);
        std::string content((std::istreambuf_iterator<char>(f)), std::istreambuf_iterator<char>());
        const KiCadPcb out_pcb = read_kicad_pcb(content);
        const Shape island_kicad = make_rect_shape(15000, -22000, 25000, -8000);
        bool saw_gnd_zone = false;
        for (const auto& z : out_pcb.zones) {
            if (!z.is_keepout && z.net_name == "GND" && z.on_layer("F.Cu")) {
                saw_gnd_zone = true;
                CHECK(dist_shape_shape(z.area(), island_kicad) > 1e-3);
            }
        }
        CHECK(saw_gnd_zone);
    }
}
