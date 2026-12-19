// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
// Steps C4 & C5 (Plan items 14 & 53):
//   - Witnessed-neighbourhood legal-approach repair (orthogonal, 45-degree, via-adjacent)
//     with strict net-class & board minimum width-floor enforcement.
//   - Bounded multi-tree local rip and outside-tree reconnection / regional re-negotiation.
//   - Required Step C5 pair: StickHub-style witnessed-neighbourhood recovery that succeeds
//     cleanly AND its blocked companion (frozen outside copper / width floor) that rolls back
//     byte-identically with zero corruption.
//   - Multi-tree outside reconnection of 2 foreign multi-pad blockers + 1t == 4t == 8t
//     determinism across default and --wide-batch modes.
#include <catch2/catch_test_macros.hpp>
#include <catch2/generators/catch_generators.hpp>

#include <algorithm>
#include <set>
#include <sstream>
#include <string>
#include <utility>
#include <variant>
#include <vector>

#include "fixtures.hpp"
#include "kr/board.hpp"
#include "kr/dsn_reader.hpp"
#include "kr/router.hpp"
#include "kr/routing_plan.hpp"
#include "kr/ses_writer.hpp"
#include "region_oracle.hpp"
#include "route_checks.hpp"
#include "router_internal.hpp"

namespace kr::grid_router {

struct ConflictRepairTest {
    // A via can join a pad on a third layer. The grid path counts only the two layers of the step.
    static RouteResult omit_grid_contact(GridRouter& router, int net) {
        bool changed = false;
        router.opt_.progress = [&](const Progress& p) {
            if (p.phase != "conflict repair") return;
            REQUIRE(router.states_[net].routed == router.states_[net].connections);
            --router.states_[net].routed;
            changed = true;
        };
        auto result = router.run();
        router.opt_.progress = {};
        REQUIRE(changed);
        return result;
    }
};

}  // namespace kr::grid_router

using namespace kr;
using krtest::BoardSpec;
using krtest::RegionExpectation;
using krtest::RegionOracleReport;
using krtest::check_result_sound;
using krtest::copper_connected;
using krtest::copper_connections_routed;
using krtest::evaluate_region_oracle;
using krtest::make_dsn;
using krtest::session_text;

namespace {

struct RunOut {
    RouteResult res;
    grid_router::WitnessedRepairStats stats;
};

RunOut run_witnessed(const Board& b, const RouterOptions& raw, int witnessed_mode, long long witnessed_budget = -1,
                     long long shared_budget = -1) {
    const RouterOptions o = detail::with_margin(raw);
    grid_router::GridRouter gr(b, o, raw);
    gr.set_witnessed_repair(witnessed_mode);
    if (witnessed_budget >= 0) gr.set_test_witnessed_budget(witnessed_budget);
    RunOut out;
    out.res = gr.run(shared_budget);
    out.stats = gr.witnessed_repair_stats();
    return out;
}

void check_width_floors(const Board& b, const RouteResult& r) {
    double min_class_w = 1e300;
    for (const auto& n : b.nets) {
        const double w = n.width > 0 ? n.width : b.default_width;
        if (w > 0) min_class_w = std::min(min_class_w, w);
    }
    if (min_class_w > 1e299) min_class_w = b.default_width;

    for (std::size_t ni = 0; ni < b.nets.size(); ++ni) {
        const Net& bn = b.nets[ni];
        const double floor_w = std::max(bn.min_width, min_class_w);
        for (const auto& w : r.nets[ni].wires) {
            INFO("net=" << bn.name << " wire_width=" << w.width << " floor=" << floor_w);
            CHECK(w.width + 1e-6 >= floor_w);
        }
    }
}

void check_all_sound(const Board& b, const RouterOptions& o, const RouteResult& r) {
    const auto errs = check_result_sound(b, o, r);
    for (const auto& e : errs) UNSCOPED_INFO(e);
    CHECK(errs.empty());
    check_width_floors(b, r);
}

int net_idx(const Board& b, const std::string& name) {
    const int idx = b.net_index(name);
    REQUIRE(idx >= 0);
    return idx;
}

// -----------------------------------------------------------------------------
// Fixture A (Step C5 positive): StickHub-style witnessed-neighbourhood QFP corner
// where +3V3_SYN initially claims F.Cu across U1-26 -> C5 -> north trunk, blocking
// +1V8_SYN's U1-28 and C13-1 pads. With 1 negotiation pass + ordinary single-net
// repair off/exhausted, +1V8_SYN remains open behind +3V3_SYN; witnessed-neighbourhood
// + multi-tree regional repair moves +3V3_SYN to a via at C5 -> B.Cu while keeping
// +3V3_SYN's outside pads connected and routes +1V8_SYN cleanly around C5 on F.Cu.
//
// Fixture B (Step C5 blocked companion): Identical geometry except +3V3_SYN's F.Cu
// barrier is frozen pre-existing copper (or the via island is sealed by a keepout),
// so no legal reconnection exists. The witnessed pass MUST reject and roll back
// byte-identically with zero copper drift.
// -----------------------------------------------------------------------------
BoardSpec stickhub_witnessed_spec(bool freeze_blocker, bool seal_via_island) {
    BoardSpec s;
    s.w = 19000;
    s.h = 13600;
    s.layers = 2;
    s.width = 150;
    s.clearance = 150;
    s.with_via = false;
    s.extra_library =
        "    (image QfpCorner (pin QfpPad 25 -500 0) (pin QfpPad 26 0 0) (pin QfpPad 28 500 0))\n"
        "    (padstack QfpPad (shape (rect F.Cu -150 -500 150 500)) (attach off))\n"
        "    (image CapPad (pin CapSmd 1 0 0))\n"
        "    (padstack CapSmd (shape (rect F.Cu -250 -250 250 250)) (attach off))\n"
        "    (image PwrThru (pin PwrThruPad 1 0 0))\n"
        "    (padstack PwrThruPad (shape (circle F.Cu 1000)) (shape (circle B.Cu 1000)) (attach off))\n"
        "    (padstack \"Via[0-1]_450:200_um\""
        " (shape (circle F.Cu 450)) (shape (circle B.Cu 450)) (attach off))\n";

    std::ostringstream st;
    st << "    (via \"Via[0-1]_450:200_um\")\n"
       << "    (keepout \"\" (rect F.Cu 8200 -10 10800 4800))\n"
       << "    (keepout \"\" (rect B.Cu 8200 -10 10800 4800))\n";
    if (seal_via_island) {
        // Seal the entire board against vias so neither +3V3_SYN nor +1V8_SYN can escape to B.Cu.
        st << "    (via_keepout \"\" (rect F.Cu -10 -10 19010 13610))\n";
    } else {
        // Single-column via island aligned with C4..C13 (x = 8850..10150, y = 7100..8700):
        // greedy +1V8_SYN target-first reroute cuts straight through y = 7900 across the island,
        // starving +3V3_SYN of its via; witnessed/regional co-negotiation drops +3V3_SYN's via
        // first and wraps +1V8_SYN cleanly north of the island on F.Cu.
        st << "    (via_keepout \"\" (rect F.Cu -10 -10 8850 13610))\n"
           << "    (via_keepout \"\" (rect F.Cu 10150 -10 19010 13610))\n"
           << "    (via_keepout \"\" (rect F.Cu 8850 -10 10150 7100))\n"
           << "    (via_keepout \"\" (rect F.Cu 8850 8700 10150 13610))\n";
    }
    s.extra_structure = st.str();

    s.comps = {
        {"QfpCorner", "U1", 9500, 5500},
        {"CapPad", "C4", 7200, 7900},
        {"CapPad", "C5", 9500, 6800},
        {"CapPad", "C13", 11800, 7900},
        // Two outside +3V3_SYN trunk pads near the north edge (gap = 400 um, sealed by 300 um edge
        // clearance + 150 um pad clearance) so +3V3_SYN has an outside tree and cannot be bypassed north.
        {"PwrThru", "PWR33_A", 9500, 12700},
        {"PwrThru", "PWR33_B", 15500, 12700},
        {"CapPad", "BY1", 1800, 2200},
        {"CapPad", "BY2", 5800, 2200},
    };
    s.nets = {
        {"+3V3_SYN", {"U1-26", "C5-1", "PWR33_A-1", "PWR33_B-1"}},
        {"+1V8_SYN", {"U1-25", "C4-1", "C13-1", "U1-28"}},
        {"BYSTANDER", {"BY1-1", "BY2-1"}},
    };
    std::ostringstream w;
    w << "    (wire (path F.Cu 150 1800 2200 5800 2200) (net BYSTANDER))\n";
    if (freeze_blocker) {
        w << "    (wire (path F.Cu 150 9500 5500 9500 6800 9500 12700 15500 12700) (net +3V3_SYN))\n";
    }
    s.wiring = w.str();
    return s;
}

// -----------------------------------------------------------------------------
// Fixture C (Step C4 multi-tree outside reconnection):
// Two multi-pad foreign blocker nets (BLK_A and BLK_B, each with 4 pads forming two
// outside pairs bridged across a 2-layer F.Cu corridor) block OPEN_NET on F.Cu.
// Both BLK_A and BLK_B have THT pads on either side of the corridor, while OPEN_NET has
// F.Cu-only SMD pads inside a via-keepout corridor (0 vias allowed for OPEN_NET).
// Ripping BLK_A and BLK_B locally inside the witness corridor leaves EACH blocker with
// 2 disconnected outside trees ({A1,A2} vs {A3,A4}, and {B1,B2} vs {B3,B4}); witnessed
// multi-tree regional repair flips both bridges onto B.Cu, reconnecting both outside
// trees of both blockers cleanly while OPEN_NET completes on F.Cu and BYSTANDER stays
// untouched.
// -----------------------------------------------------------------------------
BoardSpec multi_tree_two_blockers_spec() {
    BoardSpec s;
    s.w = 21000;
    s.h = 13600;
    s.layers = 2;
    s.width = 150;
    s.clearance = 150;
    s.with_via = false;
    s.extra_library =
        "    (image QfpCorner (pin QfpPad 25 -500 0) (pin QfpPad 26 0 0) (pin QfpPad 28 500 0))\n"
        "    (padstack QfpPad (shape (rect F.Cu -150 -500 150 500)) (attach off))\n"
        "    (image CapPad (pin CapSmd 1 0 0))\n"
        "    (padstack CapSmd (shape (rect F.Cu -250 -250 250 250)) (attach off))\n"
        "    (image PwrThru (pin PwrThruPad 1 0 0))\n"
        "    (padstack PwrThruPad (shape (circle F.Cu 1000)) (shape (circle B.Cu 1000)) (attach off))\n"
        "    (padstack \"Via[0-1]_450:200_um\""
        " (shape (circle F.Cu 450)) (shape (circle B.Cu 450)) (attach off))\n";

    // Two StickHub-style multi-tree blockers (BLK_A at x=7500, BLK_B at x=13500) side by side,
    // each with an outside north trunk pair (sealed against north bypass at y=12700 inside h=13600)
    // and south body keepout, plus a tight via island aligned with OPEN_NET's centerline y=7900.
    s.extra_structure =
        "    (via \"Via[0-1]_450:200_um\")\n"
        "    (keepout \"\" (rect F.Cu 6200 -10 8800 4800))\n"
        "    (keepout \"\" (rect B.Cu 6200 -10 8800 4800))\n"
        "    (keepout \"\" (rect F.Cu 12200 -10 14800 4800))\n"
        "    (keepout \"\" (rect B.Cu 12200 -10 14800 4800))\n"
        "    (via_keepout \"\" (rect F.Cu -10 -10 6850 13610))\n"
        "    (via_keepout \"\" (rect F.Cu 8150 -10 12850 13610))\n"
        "    (via_keepout \"\" (rect F.Cu 14150 -10 21010 13610))\n"
        "    (via_keepout \"\" (rect F.Cu 6850 -10 8150 7100))\n"
        "    (via_keepout \"\" (rect F.Cu 6850 8700 8150 13610))\n"
        "    (via_keepout \"\" (rect F.Cu 12850 -10 14150 7100))\n"
        "    (via_keepout \"\" (rect F.Cu 12850 8700 14150 13610))\n";

    s.comps = {
        {"QfpCorner", "U1", 7500, 5500},
        {"QfpCorner", "U2", 13500, 5500},
        {"CapPad", "OP1", 5200, 7900},
        {"CapPad", "OPM", 10500, 7900},
        {"CapPad", "OP2", 15800, 7900},
        // BLK_A: south pair (U1-26, A2) + north outside trunk pair (A3, A4).
        {"CapPad", "A2", 7500, 6800},
        {"PwrThru", "A3", 7500, 12700},
        {"PwrThru", "A4", 4500, 12700},
        // BLK_B: south pair (U2-26, B2) + north outside trunk pair (B3, B4).
        {"CapPad", "B2", 13500, 6800},
        {"PwrThru", "B3", 13500, 12700},
        {"PwrThru", "B4", 16500, 12700},
        // Unrelated fixed bystander well outside the witness regions.
        {"CapPad", "BY1", 1800, 2200},
        {"CapPad", "BY2", 5200, 2200},
    };
    s.nets = {
        {"BLK_A", {"U1-26", "A2-1", "A3-1", "A4-1"}},
        {"BLK_B", {"U2-26", "B2-1", "B3-1", "B4-1"}},
        {"OPEN_NET", {"U1-25", "OP1-1", "U1-28", "OPM-1", "U2-25", "U2-28", "OP2-1"}},
        {"BYSTANDER", {"BY1-1", "BY2-1"}},
    };
    s.wiring = "    (wire (path F.Cu 150 1800 2200 5200 2200) (net BYSTANDER))\n";
    return s;
}

// -----------------------------------------------------------------------------
// Fixture E (Tier 1 witnessed legal-approach direct recovery):
// Five vertical THT blocker nets (BLK_1..BLK_5, exceeding ordinary try_rip_up's
// kRepairMaxBlockers = 4) bridge across an F.Cu-only corridor, sealing OPEN_NET.
// Ordinary try_rip_up rejects the 5-blocker move; Tier 1 (try_witnessed_approach_repair)
// enumerates legal local escape approaches from OP1/OP2, locally rips the 5 corridor
// bridges, routes OPEN_NET through the approach stub, and reconnects all 5 blockers
// cleanly onto B.Cu.
// -----------------------------------------------------------------------------
BoardSpec tier1_five_blocker_approach_spec() {
    BoardSpec s;
    s.w = 34000;
    s.h = 20000;
    s.layers = 2;
    s.width = 300;
    s.clearance = 250;
    s.extra_library =
        "    (image SmdTop (pin SmdTop_900 1 0 0))\n"
        "    (padstack SmdTop_900 (shape (circle F.Cu 900)) (attach off))\n"
        "    (image ThruPin (pin ThruPin_900 1 0 0))\n"
        "    (padstack ThruPin_900 (shape (circle F.Cu 900)) (shape (circle B.Cu 900)) (attach off))\n";

    s.extra_structure =
        "    (keepout \"\" (rect F.Cu -10 7200 34010 8000))\n"
        "    (keepout \"\" (rect F.Cu -10 12000 34010 12800))\n"
        "    (via_keepout \"\" (rect F.Cu -10 7200 34010 12800))\n";

    s.comps = {
        {"SmdTop", "OP1", 6000, 10000},
        {"SmdTop", "OP2", 28000, 10000},
        {"ThruPin", "B1S", 10000, 8800}, {"ThruPin", "B1N", 10000, 11200}, {"ThruPin", "B1O", 2000, 3000}, {"ThruPin", "B1T", 32000, 17000},
        {"ThruPin", "B2S", 13500, 8800}, {"ThruPin", "B2N", 13500, 11200}, {"ThruPin", "B2O", 5000, 3000}, {"ThruPin", "B2T", 29000, 17000},
        {"ThruPin", "B3S", 17000, 8800}, {"ThruPin", "B3N", 17000, 11200}, {"ThruPin", "B3O", 8000, 3000}, {"ThruPin", "B3T", 26000, 17000},
        {"ThruPin", "B4S", 20500, 8800}, {"ThruPin", "B4N", 20500, 11200}, {"ThruPin", "B4O", 11000, 3000}, {"ThruPin", "B4T", 23000, 17000},
        {"ThruPin", "B5S", 24000, 8800}, {"ThruPin", "B5N", 24000, 11200}, {"ThruPin", "B5O", 14000, 3000}, {"ThruPin", "B5T", 20000, 17000},
    };
    s.nets = {
        {"BLK_1", {"B1O-1", "B1S-1", "B1N-1", "B1T-1"}},
        {"BLK_2", {"B2O-1", "B2S-1", "B2N-1", "B2T-1"}},
        {"BLK_3", {"B3O-1", "B3S-1", "B3N-1", "B3T-1"}},
        {"BLK_4", {"B4O-1", "B4S-1", "B4N-1", "B4T-1"}},
        {"BLK_5", {"B5O-1", "B5S-1", "B5N-1", "B5T-1"}},
        {"OPEN_NET", {"OP1-1", "OP2-1"}},
    };
    return s;
}

// -----------------------------------------------------------------------------
// Fixture D: Strict minimum width-floor guard (Waffle-style width violation check).
// A wide net PWR (350 um, with min_width floor = 350 um via apply_rule_floors) routes
// beside a standard 150 um signal net SIG across a narrow corridor; every emitted track
// must strictly satisfy its net-class & board width floor.
// -----------------------------------------------------------------------------
BoardSpec width_floor_spec() {
    BoardSpec s;
    s.w = 18000;
    s.h = 12000;
    s.layers = 2;
    s.width = 150;
    s.clearance = 150;
    s.comps = {
        {"SMD1", "P1", 3000, 6000},
        {"SMD1", "P2", 15000, 6000},
        {"SMD1", "S1", 3000, 8500},
        {"SMD1", "S2", 15000, 8500},
        {"SMD1", "B1", 9000, 3500},
        {"SMD1", "B2", 9000, 9500},
    };
    s.nets = {
        {"PWR", {"P1-1", "P2-1"}},
        {"SIG", {"S1-1", "S2-1"}},
        {"CROSS", {"B1-1", "B2-1"}},
    };
    s.classes = "    (class power PWR (rule (width 350) (clearance 200)))\n";
    return s;
}

}  // namespace

// =============================================================================
// 1. Required Step C5 pair: StickHub-style success + blocked companion rollback
// =============================================================================

TEST_CASE("Step C5 pair: StickHub-style witnessed-neighbourhood repair succeeds cleanly and preserves outside trees",
          "[c5][witnessed_repair][item14][item53]") {
    const Board b = read_dsn(make_dsn(stickhub_witnessed_spec(/*freeze_blocker=*/false, /*seal_via_island=*/false)));
    const int p3v3 = net_idx(b, "+3V3_SYN");
    const int p1v8 = net_idx(b, "+1V8_SYN");
    const int byst = net_idx(b, "BYSTANDER");

    // 1 negotiation pass leaves +3V3_SYN blocking +1V8_SYN on F.Cu across U1-26..C5.
    RouterOptions o;
    o.grid_um = 71.4286;
    o.edge_clearance_um = 300;
    o.max_iterations = 1;
    o.repair_rounds = 1;
    o.self_check = true;
    o.threads = 1;

    const RunOut off = run_witnessed(b, o, /*witnessed_mode=*/0);
    check_all_sound(b, o, off.res);
    CHECK(off.stats.targets_considered == 0);
    CHECK(off.res.connections == 7);  // +3V3_SYN: 3, +1V8_SYN: 3, BYSTANDER: 1

    const RunOut on = run_witnessed(b, o, /*witnessed_mode=*/1, /*witnessed_budget=*/250000);
    check_all_sound(b, o, on.res);
    CHECK(on.res.connections_routed == 7);
    CHECK(on.res.nets[static_cast<std::size_t>(p3v3)].complete());
    CHECK(on.res.nets[static_cast<std::size_t>(p1v8)].complete());
    CHECK(on.res.nets[static_cast<std::size_t>(byst)].complete());
    CHECK(on.res.nets[static_cast<std::size_t>(byst)].wires.empty());
    CHECK(copper_connected(b, on.res, p3v3, /*existing=*/true));
    CHECK(copper_connected(b, on.res, p1v8, /*existing=*/true));
    CHECK(copper_connected(b, on.res, byst, /*existing=*/true));

    // Baseline (witnessed off) stalls below 7/7 because greedy target-first single-net repair
    // cuts straight across the via island; witnessed/regional repair strictly recovers 7/7.
    CHECK(off.res.connections_routed < 7);
    CHECK(on.res.connections_routed > off.res.connections_routed);
    CHECK(on.stats.recoveries >= 1);
    CHECK(on.stats.connections_gained >= 1);
    const RegionOracleReport rep = evaluate_region_oracle(
        b, o, off.res, on.res, std::set<int>{p3v3, p1v8}, RegionExpectation::AcceptImprovement);
    for (const auto& f : rep.failures) UNSCOPED_INFO(f);
    CHECK(rep.ok());
}

TEST_CASE("Step C5 blocked companion: frozen blocker or sealed via island rolls back byte-identically",
          "[c5][witnessed_repair][item14][item53]") {
    SECTION("frozen pre-existing copper blocks legal reconnection -> structural skip & exact rollback") {
        const Board b =
            read_dsn(make_dsn(stickhub_witnessed_spec(/*freeze_blocker=*/true, /*seal_via_island=*/false)));
        const int p3v3 = net_idx(b, "+3V3_SYN");
        const int p1v8 = net_idx(b, "+1V8_SYN");

        RouterOptions o;
        o.grid_um = 71.4286;
        o.edge_clearance_um = 300;
        o.max_iterations = 2;
        o.repair_rounds = 1;
        o.self_check = true;
        o.threads = 1;

        const RunOut off = run_witnessed(b, o, /*witnessed_mode=*/0);
        const RunOut on = run_witnessed(b, o, /*witnessed_mode=*/1, /*witnessed_budget=*/100000);
        check_all_sound(b, o, off.res);
        check_all_sound(b, o, on.res);
        CHECK(off.res.connections_routed < off.res.connections);
        CHECK(on.stats.targets_considered >= 1);
        CHECK(on.stats.structural_skips >= 1);
        CHECK(on.stats.recoveries == 0);
        CHECK(on.stats.connections_gained == 0);

        const RegionOracleReport rb = evaluate_region_oracle(
            b, o, off.res, on.res, std::set<int>{p3v3, p1v8}, RegionExpectation::RollbackUnchanged);
        for (const auto& f : rb.failures) UNSCOPED_INFO(f);
        CHECK(rb.ok());
        CHECK(rb.session_byte_identical);
    }

    SECTION("movable blocker with sealed via island -> candidate generated, rejected, and rolled back atomically") {
        const Board b =
            read_dsn(make_dsn(stickhub_witnessed_spec(/*freeze_blocker=*/false, /*seal_via_island=*/true)));
        const int p3v3 = net_idx(b, "+3V3_SYN");
        const int p1v8 = net_idx(b, "+1V8_SYN");

        RouterOptions o;
        o.grid_um = 71.4286;
        o.edge_clearance_um = 300;
        o.max_iterations = 1;
        o.repair_rounds = 1;
        o.self_check = true;
        o.threads = 1;

        const RunOut off = run_witnessed(b, o, /*witnessed_mode=*/0);
        const RunOut on = run_witnessed(b, o, /*witnessed_mode=*/1, /*witnessed_budget=*/120000);
        check_all_sound(b, o, off.res);
        check_all_sound(b, o, on.res);
        CHECK(off.res.connections_routed < off.res.connections);
        CHECK(on.stats.targets_considered >= 1);
        CHECK(on.stats.candidates_tried >= 1);
        CHECK(on.stats.rollbacks >= 1);
        CHECK(on.stats.recoveries == 0);

        const RegionOracleReport rb = evaluate_region_oracle(
            b, o, off.res, on.res, std::set<int>{p3v3, p1v8}, RegionExpectation::RollbackUnchanged);
        for (const auto& f : rb.failures) UNSCOPED_INFO(f);
        CHECK(rb.ok());
        CHECK(rb.session_byte_identical);
    }
}

// =============================================================================
// 2. Step C4 Multi-Tree Reconnection: 2 foreign multi-pad blockers ripped locally
// =============================================================================

TEST_CASE("Step C4 multi-tree repair: 2 foreign multi-pad blockers ripped locally and both reconnected cleanly",
          "[c4][witnessed_repair][item14][multitree]") {
    const Board b = read_dsn(make_dsn(multi_tree_two_blockers_spec()));
    const int blk_a = net_idx(b, "BLK_A");
    const int blk_b = net_idx(b, "BLK_B");
    const int open_n = net_idx(b, "OPEN_NET");
    const int byst = net_idx(b, "BYSTANDER");

    // 1 negotiation pass routes BLK_A and BLK_B across F.Cu, sealing OPEN_NET across both columns.
    RouterOptions o;
    o.grid_um = 71.4286;
    o.edge_clearance_um = 300;
    o.max_iterations = 1;
    o.repair_rounds = 2;
    o.self_check = true;
    o.threads = 1;

    const RunOut off = run_witnessed(b, o, /*witnessed_mode=*/0);
    const RunOut on = run_witnessed(b, o, /*witnessed_mode=*/1, /*witnessed_budget=*/1200000);
    check_all_sound(b, o, off.res);
    check_all_sound(b, o, on.res);

    CHECK(on.res.connections == 13);  // BLK_A: 3, BLK_B: 3, OPEN_NET: 6, BYSTANDER: 1
    CHECK(on.res.connections_routed == 13);
    CHECK(on.res.nets[static_cast<std::size_t>(open_n)].complete());
    CHECK(on.res.nets[static_cast<std::size_t>(blk_a)].complete());
    CHECK(on.res.nets[static_cast<std::size_t>(blk_b)].complete());
    CHECK(on.res.nets[static_cast<std::size_t>(byst)].wires.empty());
    CHECK(copper_connected(b, on.res, open_n, /*existing=*/true));
    CHECK(copper_connected(b, on.res, blk_a, /*existing=*/true));
    CHECK(copper_connected(b, on.res, blk_b, /*existing=*/true));
    CHECK(copper_connected(b, on.res, byst, /*existing=*/true));

    CHECK(off.res.connections_routed < 13);
    CHECK(on.res.connections_routed > off.res.connections_routed);
    CHECK(on.stats.recoveries >= 1);
    CHECK(on.stats.multi_tree_reconnections >= 2);
    const RegionOracleReport rep = evaluate_region_oracle(
        b, o, off.res, on.res, std::set<int>{blk_a, blk_b, open_n}, RegionExpectation::AcceptImprovement);
    for (const auto& f : rep.failures) UNSCOPED_INFO(f);
    CHECK(rep.ok());
}

TEST_CASE("Step C5 Tier 1 direct approach repair: recovers open net past 5 blockers (> ordinary cap) cleanly",
          "[c5][witnessed_repair][item53][approach]") {
    const Board b = read_dsn(make_dsn(tier1_five_blocker_approach_spec()));
    const int open_n = net_idx(b, "OPEN_NET");

    RouterOptions o;
    o.grid_um = 158.75;
    o.edge_clearance_um = 300;
    o.max_iterations = 1;
    o.repair_rounds = 1;
    o.self_check = true;
    o.threads = 1;

    const RunOut off = run_witnessed(b, o, /*witnessed_mode=*/0);
    const RunOut on = run_witnessed(b, o, /*witnessed_mode=*/1, /*witnessed_budget=*/350000);
    check_all_sound(b, o, off.res);
    check_all_sound(b, o, on.res);

    CHECK(off.res.connections == 16);
    CHECK(off.res.connections_routed < 16);
    CHECK(on.res.connections_routed == 16);
    CHECK(on.res.nets[static_cast<std::size_t>(open_n)].complete());
    CHECK(on.res.nets[static_cast<std::size_t>(open_n)].vias.empty());
    CHECK(on.stats.approaches_generated >= 1);
    CHECK(on.stats.recoveries >= 1);
    CHECK(on.stats.connections_gained >= 1);
    CHECK(on.stats.multi_tree_reconnections >= 5);
    for (int ni = 0; ni < static_cast<int>(b.nets.size()); ++ni) {
        CHECK(on.res.nets[static_cast<std::size_t>(ni)].complete());
        CHECK(copper_connected(b, on.res, ni, /*existing=*/true));
    }
}

TEST_CASE("MC10: the solver moves five blockers or restores the original session", "[conflict_repair]") {
    const bool sealed = GENERATE(false, true);
    CAPTURE(sealed);
    auto spec = tier1_five_blocker_approach_spec();
    if (sealed) spec.extra_structure += "    (keepout \"\" (rect B.Cu -10 9700 34010 10300))\n";
    const Board b = read_dsn(make_dsn(spec));
    RouterOptions o;
    o.grid_um = 158.75;
    o.edge_clearance_um = 300;
    o.max_iterations = 1;
    o.repair_rounds = 0;
    o.self_check = true;
    o.threads = 1;
    const auto base = route_board(b, o);
    check_all_sound(b, o, base);
    REQUIRE(base.connections_routed == 15);
    CHECK(base.conflict_repair == ConflictRepairStats{});

    o.conflict_repair = true;
    const auto one = route_board(b, o);
    const auto& s = one.conflict_repair;
    CAPTURE(s.probes, s.zones, s.candidates, s.cores, s.rejected, s.expansions);
    check_all_sound(b, o, one);
    REQUIRE(s.zones == 1);
    CHECK(s.cores > 0);
    CHECK(s.expansions <= 2'000'000);
    if (sealed) {
        CHECK(s.commits == 0);
        CHECK(s.gained == 0);
        CHECK(session_text(b, one) == session_text(b, base));
    } else {
        CHECK(s.candidates >= 11);
        CHECK(s.commits == 1);
        CHECK(s.gained == 1);
        CHECK(one.connections_routed == 16);
    }
    o.threads = 4;
    const auto many = route_board(b, o);
    CHECK(session_text(b, many) == session_text(b, one));
    CHECK(many.conflict_repair == s);
    CHECK(many.expansions == one.expansions);
    check_all_sound(b, o, many);
    for (const auto* r : {&one, &many}) {
        CHECK(verify_routes(b, *r, o).empty());
        for (int n = 0; n < static_cast<int>(b.nets.size()); ++n)
            if (r->nets[n].complete()) CHECK(copper_connected(b, *r, n));
    }
}

TEST_CASE("MC10: a routing plan counts joint repair in each route stage", "[conflict_repair][routing_plan]") {
    const bool sealed = GENERATE(false, true);
    const bool enabled = GENERATE(false, true);
    CAPTURE(sealed, enabled);
    auto spec = tier1_five_blocker_approach_spec();
    if (sealed) spec.extra_structure += "    (keepout \"\" (rect B.Cu -10 9700 34010 10300))\n";
    spec.comps.push_back({"SMD1", "L1", 2000, 1400});
    spec.comps.push_back({"SMD1", "L2", 7000, 1400});
    spec.nets.push_back({"LOCK", {"L1-1", "L2-1"}});
    const Board b = read_dsn(make_dsn(spec));
    RoutingPlanRunnerOptions opts;
    auto& o = opts.base_options;
    o.grid_um = 158.75;
    o.edge_clearance_um = 300;
    o.repair_rounds = 0;
    o.self_check = true;
    o.conflict_repair = enabled;
    opts.threads_override = 1;
    RoutingPlanRunner runner(opts);
    auto stage = [](std::string id, std::vector<std::string> nets) {
        PlanStage s;
        s.id = std::move(id);
        auto& p = std::get<RouteStageParams>(s.params);
        p.max_iterations = 1;
        p.wide_batch = true;
        p.incremental = IncrementalMode::Off;
        p.net_patterns = std::move(nets);
        return s;
    };
    const auto lock = stage("lock", {"LOCK"});
    const auto group = stage("group", {"BLK_*", "OPEN_NET"});
    auto run = [&](std::vector<PlanStage> stages) {
        RoutingPlan plan;
        plan.stages = std::move(stages);
        auto report = runner.run(b, plan);
        REQUIRE(report.validation_errors.empty());
        REQUIRE(report.stages_rolled_back == 0);
        REQUIRE(report.stages.size() == plan.stages.size());
        CHECK(report.result.expansions == report.total_expansions);
        CHECK(report.result.searches == report.total_searches);
        CHECK(verify_routes(b, report.result, o).empty());
        return report;
    };

    const auto first = run({group});
    const auto& s = first.result.conflict_repair;
    CHECK(s.commits == (enabled && !sealed ? 1 : 0));
    CHECK(s.gained == s.commits);
    if (enabled) {
        REQUIRE(s.cores > 0);
        CHECK(s.expansions > 0);
        CHECK(s.expansions <= 2'000'000);
    } else {
        CHECK(s == ConflictRepairStats{});
    }
    const auto last = run({lock, group});
    const auto earlier = run({group, lock});
    REQUIRE(last.result.connections_routed == 16 + s.gained);
    CHECK(last.result.conflict_repair == s);
    CHECK(earlier.result.conflict_repair == s);
    CHECK(session_text(b, last.result) == session_text(b, earlier.result));
    CHECK(copper_connected(b, last.result, net_idx(b, "LOCK")));
    CHECK(last.stages[1].expansions == first.total_expansions);

    // A second pass counts its work even when it finds the same routes or no solution.
    const auto again = run({lock, group, stage("repeat", {"BLK_*", "OPEN_NET"})});
    const ConflictRepairStats twice{2 * s.probes, 2 * s.zones, 2 * s.candidates, 2 * s.cores, 2 * s.rejected,
                                    2 * s.commits, 2 * s.gained, 2 * s.decisions, 2 * s.expansions};
    CHECK(again.result.conflict_repair == twice);
    CHECK(again.total_expansions == last.total_expansions + last.stages[1].expansions);
    CHECK(again.total_searches == last.total_searches + last.stages[1].searches);
    CHECK(session_text(b, again.result) == session_text(b, last.result));
    check_all_sound(b, o, again.result);
}

TEST_CASE("MC10: a complete neighbor keeps its exported count when the grid misses a via contact", "[conflict_repair]") {
    const Board b = read_dsn(make_dsn(tier1_five_blocker_approach_spec()));
    const int blocker = net_idx(b, "BLK_1");
    RouterOptions o;
    o.grid_um = 158.75;
    o.edge_clearance_um = 300;
    o.max_iterations = 1;
    o.repair_rounds = 0;
    o.self_check = true;
    o.threads = 1;
    o.conflict_repair = true;
    const auto reference = route_board(b, o);
    REQUIRE(reference.conflict_repair.commits == 1);

    // Keep the real copper and the export intact. Change only the internal count after export.
    grid_router::GridRouter router(b, detail::with_margin(o), o);
    const auto result = grid_router::ConflictRepairTest::omit_grid_contact(router, blocker);
    CHECK(result.conflict_repair.probes == 1);
    CHECK(result.conflict_repair == reference.conflict_repair);
    CHECK(session_text(b, result) == session_text(b, reference));
    CHECK(copper_connected(b, result, blocker));
    CHECK(verify_routes(b, result, o).empty());
    check_all_sound(b, o, result);
}

TEST_CASE("MC10: a zone with fewer than five nets keeps the original routes", "[conflict_repair]") {
    const Board b = read_dsn(make_dsn(stickhub_witnessed_spec(false, true)));
    RouterOptions o;
    o.grid_um = 71.4286;
    o.edge_clearance_um = 300;
    o.max_iterations = 1;
    o.repair_rounds = 0;
    o.self_check = true;
    o.threads = 1;
    const auto base = route_board(b, o);
    REQUIRE(base.connections_routed < base.connections);
    o.conflict_repair = true;
    const auto small = route_board(b, o);
    CHECK(small.conflict_repair.probes > 0);
    CHECK(small.conflict_repair.zones == 0);
    CHECK(small.conflict_repair.candidates == 0);
    CHECK(small.conflict_repair.commits == 0);
    CHECK(session_text(b, small) == session_text(b, base));
    check_all_sound(b, o, small);
}

TEST_CASE("MC10: cancellation at the start of joint repair preserves all routes", "[conflict_repair]") {
    const Board b = read_dsn(make_dsn(tier1_five_blocker_approach_spec()));
    RouterOptions o;
    o.grid_um = 158.75;
    o.edge_clearance_um = 300;
    o.max_iterations = 1;
    o.repair_rounds = 0;
    o.threads = 1;
    const auto base = route_board(b, o);
    check_all_sound(b, o, base);
    bool cancel = false;
    o.conflict_repair = true;
    o.cancel_poll_ms = 0;
    o.progress = [&](const Progress& p) {
        if (p.phase == "conflict repair") cancel = true;
    };
    o.cancel = [&] { return cancel; };
    const auto stopped = route_board(b, o);
    CHECK(cancel);
    CHECK(stopped.stopped_early);
    CHECK(stopped.conflict_repair == ConflictRepairStats{});
    CHECK(session_text(b, stopped) == session_text(b, base));
    check_all_sound(b, o, stopped);
}

// =============================================================================
// 3. Strict width-floor enforcement & budget-cap rollback
// =============================================================================

TEST_CASE("Step C5 width-floor enforcement: rejects undersized width floors and preserves valid class floors",
          "[c5][witnessed_repair][width_floor]") {
    // Valid floor via apply_rule_floors: PWR >= 350 um, SIG >= 150 um.
    {
        Board b = read_dsn(make_dsn(width_floor_spec()));
        apply_rule_floors(b, {{RuleFloor::Target::Class, "power", 350.0, 200.0}});
        RouterOptions o;
        o.edge_clearance_um = 300;
        o.max_iterations = 1;
        o.repair_rounds = 1;
        o.self_check = true;
        o.threads = 1;
        const RunOut on = run_witnessed(b, o, /*witnessed_mode=*/1, /*witnessed_budget=*/120000);
        check_all_sound(b, o, on.res);
        CHECK(on.res.connections_routed == on.res.connections);
    }

    // Incompatible hard min_width floor (> net's track width) on an open net:
    // witnessed repair MUST detect the width-floor violation and never emit an undersized wire.
    {
        Board b = read_dsn(make_dsn(stickhub_witnessed_spec(/*freeze_blocker=*/false, /*seal_via_island=*/true)));
        const int p1v8 = net_idx(b, "+1V8_SYN");
        b.nets[static_cast<std::size_t>(p1v8)].min_width = 300.0;  // strictly above 150 um width
        RouterOptions o;
        o.grid_um = 71.4286;
        o.edge_clearance_um = 300;
        o.max_iterations = 1;
        o.repair_rounds = 1;
        o.self_check = true;
        o.threads = 1;
        const RunOut off = run_witnessed(b, o, /*witnessed_mode=*/0);
        const RunOut on = run_witnessed(b, o, /*witnessed_mode=*/1, /*witnessed_budget=*/80000);
        CHECK(verify_routes(b, on.res, o).empty());
        CHECK(on.res.work.self_check.failures() == 0);
        CHECK(on.stats.width_floor_rejects >= 1);
        CHECK(on.stats.recoveries == 0);
        CHECK(session_text(b, off.res) == session_text(b, on.res));
    }

    // Zero witnessed budget must spend 0 extra expansions and leave output byte-identical to mode 0.
    {
        const Board b =
            read_dsn(make_dsn(stickhub_witnessed_spec(/*freeze_blocker=*/false, /*seal_via_island=*/true)));
        RouterOptions o;
        o.grid_um = 71.4286;
        o.edge_clearance_um = 300;
        o.max_iterations = 1;
        o.repair_rounds = 1;
        o.self_check = true;
        o.threads = 1;
        const RunOut off = run_witnessed(b, o, /*witnessed_mode=*/0);
        const RunOut zero_b = run_witnessed(b, o, /*witnessed_mode=*/1, /*witnessed_budget=*/0);
        CHECK(zero_b.stats.expansions_spent == 0);
        CHECK(session_text(b, off.res) == session_text(b, zero_b.res));
    }
}

// =============================================================================
// 4. Cross-thread determinism: 1t == 4t == 8t (default and --wide-batch)
// =============================================================================

TEST_CASE("Steps C4 & C5 determinism: 1t == 4t == 8t across default and wide-batch modes",
          "[c4][c5][witnessed_repair][determinism]") {
    struct DetCase {
        const char* name;
        BoardSpec spec;
        double grid_um;
    };
    const DetCase cases[] = {
        {"stickhub_success", stickhub_witnessed_spec(false, false), 71.4286},
        {"stickhub_blocked_frozen", stickhub_witnessed_spec(true, false), 71.4286},
        {"stickhub_blocked_sealed", stickhub_witnessed_spec(false, true), 71.4286},
        {"multitree_two_blockers", multi_tree_two_blockers_spec(), 71.4286},
    };

    for (const auto& c : cases) {
        const Board b = read_dsn(make_dsn(c.spec));
        for (bool wide : {false, true}) {
            RouterOptions o;
            o.grid_um = c.grid_um;
            o.edge_clearance_um = 300;
            o.max_iterations = 1;
            o.repair_rounds = 1;
            o.wide_batch = wide;
            o.self_check = true;
            o.threads = 1;
            const RunOut r1 = run_witnessed(b, o, /*witnessed_mode=*/1, /*witnessed_budget=*/200000);
            check_all_sound(b, o, r1.res);
            const std::string s1 = session_text(b, r1.res);

            for (int threads : {4, 8}) {
                RouterOptions ot = o;
                ot.threads = threads;
                ot.self_check = false;
                const RunOut rt = run_witnessed(b, ot, /*witnessed_mode=*/1, /*witnessed_budget=*/200000);
                INFO(c.name << " wide=" << wide << " threads=" << threads);
                CHECK(verify_routes(b, rt.res, ot).empty());
                CHECK(rt.res.connections_routed == r1.res.connections_routed);
                CHECK(rt.res.expansions == r1.res.expansions);
                CHECK(rt.res.searches == r1.res.searches);
                CHECK(rt.stats == r1.stats);
                CHECK(session_text(b, rt.res) == s1);
            }
        }
    }
}
