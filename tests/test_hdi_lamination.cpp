// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#include "kr/hdi_lamination.hpp"

#include <catch2/catch_test_macros.hpp>

#include <algorithm>
#include <sstream>
#include <stdexcept>

namespace {
using namespace kr;

// Two transitions joined on the outer and innermost laser layers. The second
// laser pair is offset by 1 mm from the first. Also used for native DRC.
std::string hdi_board(int n, int levels) {
    auto layer = [n](int i) -> std::string {
        if (i == 0) return "F.Cu";
        if (i == n - 1) return "B.Cu";
        return "In" + std::to_string(i) + ".Cu";
    };
    std::ostringstream s;
    s << R"((kicad_pcb (version 20260206) (generator "hyperroute")
      (layers )";
    for (int i = 0; i < n; ++i)
        s << '(' << (i == 0 ? 0 : i == n - 1 ? 2 : 2 * i + 2) << " \"" << layer(i) << "\" signal)";
    s << R"((25 "Edge.Cuts" user)) (setup (stackup )";
    for (int i = 0; i < n; ++i) {
        s << "(layer \"" << layer(i) << R"(" (type "copper") (thickness 0.035)))";
        if (i + 1 < n)
            s << "(layer \"dielectric " << i + 1 << "\" (type \""
              << (i < levels || i >= n - levels - 1 ? "prepreg" : "core")
              << R"(") (thickness 0.075) (material "FR4")))";
    }
    s << R"()) (gr_rect (start 5 5) (end 25 20) (stroke (width 0.1) (type solid))
        (fill no) (layer "Edge.Cuts")) )";
    auto trace = [&](int x, int y, int x2, int y2, int i) {
        s << "(segment (start " << x << ' ' << y << ") (end " << x2 << ' ' << y2
          << ") (width 0.2) (layer \"" << layer(i) << R"(") (net "SIG")))";
    };
    trace(10, 10, 20, 10, 0);
    for (int i = 0; i < levels; ++i) {
        for (int x : {10, 20}) {
            s << "(via micro (at " << x << ' ' << 10 + i
              << ") (size 0.4) (drill 0.1) (layers \"" << layer(i) << "\" \"" << layer(i + 1)
              << R"(") (filling yes) (capping yes) (net "SIG")))";
            if (i) trace(x, 9 + i, x, 10 + i, i);
        }
    }
    trace(10, 9 + levels, 20, 9 + levels, levels);
    return s.str() + ')';
}

HdiProfile profile() {
    HdiProfile p;
    p.fabricator = "supplier-A";
    p.min_capture_ring_um = 100;
    p.min_target_ring_um = 80;
    p.min_wrap_um = 5;
    p.min_cap_um = 10;
    p.max_dimple_um = 15;
    p.min_stagger_um = 500;
    p.min_resin_percent = 45;
    p.min_thermal_cycles = 100;
    p.min_reflows = 6;
    return p;
}

HdiProcess process(int n, HdiBuild build) {
    HdiProcess m;
    m.build = build;
    m.plies.resize(n - 1, {"1080", 50, true});
    m.standard.wrap_um = 5;
    m.standard.dimple_um = 15;
    m.standard.cap_um = 10;
    m.standard.copper_filled = true;
    return m;
}

bool has(const HdiAudit& audit, const std::string& code) {
    return std::any_of(audit.findings.begin(), audit.findings.end(),
                       [&](const auto& f) { return f.code == code; });
}

TEST_CASE("Each HDI press joins both filled faces and exposes one drill pair", "[hdi]") {
    for (auto build : {HdiBuild::OnePlusN, HdiBuild::TwoPlusN, HdiBuild::ThreePlusN, HdiBuild::AnyLayer}) {
        const auto g = HdiLaminationGraph::build(8, build);
        REQUIRE(g.sequential_presses == (build == HdiBuild::AnyLayer ? 3 : static_cast<int>(build) + 1));
        REQUIRE(g.steps.front().operation == HdiOperation::CorePress);
        for (std::size_t i = 0; i < g.steps.size(); ++i) {
            const auto& step = g.steps[i];
            for (auto dep : step.requires_steps) REQUIRE(dep < i);
            if (step.operation == HdiOperation::Mechanical && step.cycle > 0) {
                REQUIRE(step.requires_steps.size() == 2);
                for (auto dep : step.requires_steps)
                    CHECK(g.steps[dep].operation == HdiOperation::CopperFill);
            }
        }
        CHECK(g.drill_step({0, 7}, "through"));
        CHECK_FALSE(g.drill_step({0, 7}, "blind"));
        CHECK_FALSE(g.drill_step({0, 2}, "micro"));
        CHECK_FALSE(g.drill_step({0, 2}, "blind"));
        CHECK_FALSE(g.drill_step({1, 5}, "buried"));
        CHECK(g.drill_step({6, 7}, "micro"));
        CHECK(g.drill_step({3, 4}, "micro").has_value() == (build == HdiBuild::AnyLayer));
    }
    CHECK(HdiLaminationGraph::build(7, HdiBuild::OnePlusN).steps.empty());
    CHECK(HdiLaminationGraph::build(6, HdiBuild::ThreePlusN).steps.empty());
}

TEST_CASE("Native 6L and 8L laser transitions have no automatic coupon signoff", "[hdi]") {
    for (int n : {6, 8}) {
        auto board = read_kicad_pcb(hdi_board(n, n / 2 - 2));
        auto m = process(n, n == 6 ? HdiBuild::OnePlusN : HdiBuild::TwoPlusN);
        auto a = audit_pcb_hdi(board, profile(), m);
        REQUIRE(a.findings.empty());
        CHECK_FALSE(a.qualified());
        CHECK(a.interfaces.size() == (n == 6 ? 0 : 2));
        for (const auto& edge : a.interfaces) {
            CHECK(edge.kind == HdiInterfaceKind::Staggered);
            CHECK(edge.pitch_um == 1000);
        }
        std::swap(board.vias[0].start_layer, board.vias[0].end_layer);
        CHECK(audit_pcb_hdi(board, profile(), m).findings.empty());
        board.vias[0].end_layer = "In3.Cu";
        CHECK(has(audit_pcb_hdi(board, profile(), m), "impossible_drill_span"));
    }
}
}  // namespace
