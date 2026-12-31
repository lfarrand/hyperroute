// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#include "kr/hdi_via_structures.hpp"
#include "kr/padstack_library_editor.hpp"
#include "kr/spice_wca_optimizer.hpp"

#include <catch2/catch_test_macros.hpp>

#include <array>
#include <cmath>
#include <limits>
#include <numbers>
#include <stdexcept>

namespace {
using namespace kr;
using Kind = ViaStructureKind;
using Eval = MonteCarloYieldEngine::Evaluation;

ViaStructure microvias() {
    return {"stagger",
            Kind::StaggeredMicrovia,
            {{0, 1, {}, 400000, 100000, 200000, true, true},
             {1, 2, {0, 1000000}, 400000, 100000, 200000, true, true}}};
}

TEST_CASE("Layer switches select in either direction and stamp a connected atomic path", "[hdi]") {
    for (int n : {8, 10, 12}) {
        HdiLayerSwitcher tool(n, HdiBuild::TwoPlusN, 2, 100000, 200000);
        LayerSwitch q{0, 2, {10000000, 10000000}, "S"};
        std::array choices{microvias(), microvias()};
        choices[1].id = "a";
        REQUIRE(tool.preview(q, choices)->id == "a");
        std::swap(choices[0], choices[1]);
        REQUIRE(tool.stamp(q, choices));
        REQUIRE(tool.transactions().size() == 1);
        const auto& s = tool.transactions().front();
        REQUIRE(s.id == "a");
        REQUIRE(s.exit_um.y == 11000);
        REQUIRE(s.edits.add_vias.size() == 2);
        REQUIRE(s.edits.add_segments.size() == 1);
        REQUIRE(s.edits.add_segments[0].layer == "In1.Cu");
        REQUIRE(s.edits.add_segments[0].start_um.y == 10000);
        REQUIRE(s.edits.add_segments[0].end_um.y == 11000);
        REQUIRE(s.edits.add_vias[1].end_layer == "In2.Cu");
        REQUIRE_FALSE(tool.stamp(q, choices));
        REQUIRE(tool.undo());
        REQUIRE_FALSE(tool.undo());
        std::swap(q.from, q.to);
        auto reverse = tool.preview(q, choices);
        REQUIRE(reverse);
        REQUIRE(reverse->exit_um.y == 9000);
        REQUIRE(reverse->edits.add_vias[0].start_layer == "In1.Cu");
        choices[1].id = "a";
        REQUIRE_THROWS_AS(tool.preview(q, choices), std::invalid_argument);
    }
}

TEST_CASE("HDI requires each drill step, landing, fill and supported press", "[hdi]") {
    REQUIRE_THROWS(HdiLayerSwitcher(6, HdiBuild::TwoPlusN, 2, 1, 1));
    REQUIRE_THROWS(HdiLayerSwitcher(8, HdiBuild::ThreePlusN, 2, 1, 1));
    REQUIRE_THROWS(HdiLayerSwitcher(8, HdiBuild::OnePlusN, 1, 1, 1, {{{0, 8}, {}, {}, 1, 0}}));
    HdiLayerSwitcher tool(8, HdiBuild::TwoPlusN, 2, 100000, 200000);
    LayerSwitch q{0, 2, {}, "D"};
    std::array choices{microvias()};
    auto& t = choices.front();
    auto& a = t.hops.front();
    auto& b = t.hops.back();
    q.to = 1;
    REQUIRE_FALSE(tool.preview(q, choices));
    q.to = 0;
    REQUIRE_FALSE(tool.preview(q, choices));
    q.to = 2;
    a.end_layer = 2;
    REQUIRE_FALSE(tool.preview(q, choices));
    a.end_layer = 1;
    b.start_layer = 0;
    REQUIRE_FALSE(tool.preview(q, choices));
    b.start_layer = 1;
    b.offset = {0, 150000};
    REQUIRE_FALSE(tool.preview(q, choices));
    b.offset = {};
    REQUIRE_FALSE(tool.preview(q, choices));
    t.kind = Kind::StackedMicrovia;
    b.filled = b.capped = false;
    REQUIRE_FALSE(tool.preview(q, choices));
    b.filled = true;
    REQUIRE(tool.preview(q, choices)->edits.add_segments.empty());
    t.kind = Kind::VIPPO;
    REQUIRE_FALSE(tool.preview(q, choices));
    b.capped = true;
    REQUIRE(tool.preview(q, choices)->edits.add_vias[0].protection.capped == ViaFeature::Yes);
    q.kind = Kind::StaggeredMicrovia;
    REQUIRE_FALSE(tool.preview(q, choices));
    q.kind.reset();
    t.hops.resize(1);
    a.end_layer = 7;
    q.to = 7;
    REQUIRE_FALSE(tool.preview(q, choices));
    a.kind = ViaKind::Through;
    REQUIRE(tool.preview(q, choices)->edits.add_vias[0].end_layer == "B.Cu");
    q.from = a.start_layer = 2;
    q.to = a.end_layer = 5;
    a.kind = ViaKind::Buried;
    REQUIRE(tool.preview(q, choices)->edits.add_vias[0].via_type == "blind");
    a.kind = static_cast<ViaKind>(100);
    REQUIRE_FALSE(tool.preview(q, choices));
}

TEST_CASE("Return paths and connecting traces participate in layer-aware clearance", "[hdi]") {
    std::array choices{microvias()};
    auto& t = choices.front();
    t.kind = Kind::DifferentialWithReturnVias;
    t.mate = {1000000, 0};
    t.returns = {{-1000000, 0}, {2000000, 0}};
    LayerSwitch q{0, 2, {}, "P", "N", "GND"};
    HdiLayerSwitcher tool(10, HdiBuild::TwoPlusN, 2, 100000, 200000);
    auto pair = tool.preview(q, choices);
    REQUIRE(pair);
    REQUIRE(pair->edits.add_vias.size() == 8);
    REQUIRE(pair->edits.add_segments.size() == 4);
    REQUIRE(pair->edits.add_vias[7].net_name == "GND");
    t.returns.back() = {1599000, 0};
    REQUIRE_FALSE(tool.stamp(q, choices));
    REQUIRE(tool.transactions().empty());
    t.returns.back() = {2000000, 0};
    ViaObstacle obstacle{{1, 1}, {1900, 500}, {2100, 500}, 20, 0};
    HdiLayerSwitcher blocked(10, HdiBuild::TwoPlusN, 2, 100000, 200000, {obstacle});
    REQUIRE_FALSE(blocked.stamp(q, choices));
    obstacle.span = {4, 5};
    HdiLayerSwitcher clear(10, HdiBuild::TwoPlusN, 2, 100000, 200000, {obstacle});
    REQUIRE(clear.stamp(q, choices));
    REQUIRE(clear.undo());
}

TEST_CASE("Corner replay preserves signed extrema, zero metrics and statistical uncertainty", "[spice]") {
    const std::array params{wca::Parameter{"R", 1000, .05}, wca::Parameter{"C", 1e-6, .1},
                            wca::Parameter{"Vref", 5, .02}, wca::Parameter{"L", .01, .01}};
    int calls = 0;
    auto metrics = [&](std::span<const double> x) {
        ++calls;
        return Eval{{1 / (2 * std::numbers::pi * x[0] * x[1]), x[2] * 1000 / (1000 + x[0]),
                     -x[2] * x[0] / 1000, x[2] * (1 + x[0] / 1000), x[3] - .01}};
    };
    const auto result = wca::analyze(params, metrics);
    // Check both inward slopes for each parameter at each metric's two vertices.
    REQUIRE(calls == 25 + 2 * 4 * 5);
    const auto& f = result[0];
    REQUIRE(std::abs(*f.partials[0].normalized + 1) < 2e-8);
    REQUIRE(std::abs(*f.partials[1].normalized + 1) < 2e-8);
    REQUIRE(f.partials[0].maximum_sign == -1);
    REQUIRE(f.partials[1].minimum_sign == 1);
    REQUIRE(std::abs(f.ev_min - f.nominal / 1.155) < 1e-10);
    REQUIRE(std::abs(f.ev_max - f.nominal / .855) < 1e-10);
    REQUIRE(std::abs(f.rss_max / f.nominal - 1 - std::hypot(.05, .10)) < 1e-8);
    REQUIRE(std::abs(f.rss_min + f.rss_max - 2 * f.nominal) < 1e-10);
    REQUIRE(std::abs(result[1].ev_min - 4900. / 2050) < 1e-12);
    REQUIRE(std::abs(result[2].ev_min + 5.1 * 1.05) < 1e-12);
    REQUIRE(result[2].partials[2].minimum_sign == 1);
    REQUIRE(std::abs(result[3].ev_min - 4.9 * 1.95) < 1e-12);
    REQUIRE_FALSE(result[4].partials[3].normalized);
    REQUIRE(std::abs(result[4].partials[3].derivative - 1) < 1e-10);
    for (std::size_t j = 0; j < result.size(); ++j) {
        REQUIRE(metrics(result[j].minimum_inputs).metrics[j] == result[j].ev_min);
        REQUIRE(metrics(result[j].maximum_inputs).metrics[j] == result[j].ev_max);
    }
    REQUIRE_THROWS(wca::analyze({}, metrics));
    REQUIRE_THROWS(wca::analyze(
        params, [](auto) { return Eval{{}, MonteCarloYieldEngine::Status::TimedOut, "limit"}; }));
    REQUIRE_THROWS(
        wca::analyze(params, [](auto) { return Eval{{std::numeric_limits<double>::infinity()}}; }));
    REQUIRE_THROWS(wca::analyze(params, [](auto) { return Eval{}; }));
}

TEST_CASE("Model changes preserve experiment and yield a stable baseline table", "[spice]") {
    const std::map<std::string, std::string> models{{"z", ".model D1 D(IS=1n)"},
                                                    {"a", ".subckt op a b\nR a b 1k\n.ends"}};
    auto check = [](std::string_view deck) {
        REQUIRE(deck.starts_with("test\n"));
        REQUIRE(deck.ends_with("\n.op\n.end"));
        return wca::Metrics{{"out", deck.find(".model") != deck.npos ? 2.5 : 1.0}};
    };
    const auto table = wca::compare_models("test\n{model}\n.op\n.end", models, "a", check);
    REQUIRE(table.csv == "model,metric,value,delta\na,out,1,0\nz,out,2.5,1.5\n");
    REQUIRE(table.deltas.at("z").at("out") == 1.5);
    REQUIRE_THROWS(wca::compare_models("{model}\n{model}", models, "a", check));
    REQUIRE_THROWS(wca::compare_models("{model}", {{"a", ".end"}}, "a", check));
    auto reject = [](std::string_view) -> wca::Metrics {
        throw std::logic_error("invalid model reached simulator");
    };
    REQUIRE_THROWS_AS(wca::compare_models("{model}", {{"a", ".model DUT D\nV2 in 0 3"}}, "a", reject),
                      std::invalid_argument);
    REQUIRE_THROWS_AS(wca::compare_models("{model}", {{"a", ".subckt p in out\n.op\n.ends"}}, "a", reject),
                      std::invalid_argument);
    REQUIRE_THROWS_AS(wca::compare_models("{model}", {{"a", ".subckt p in out"}}, "a", reject),
                      std::invalid_argument);
    REQUIRE(
        wca::compare_models("test\n{model}\n.op\n.end", {{"a", "* diode\n.MODEL D1 D\n+ IS=1p"}}, "a", check)
            .rows.size() == 1);
}

TEST_CASE("Coordinate refinement reports continuous and discrete errors separately", "[spice]") {
    using namespace wca;
    std::array variables{Variable{"R", 800, 900, 1400, Series::E12},
                         Variable{"C", 5e-9, 8e-9, 20e-9, Series::E24},
                         Variable{"R2", 1000, 1500, 2000, Series::E96}};
    std::array goals{Target{"R", 1129, 1130, 1131, 1000}, Target{"C", 10.9e-9, 11e-9, 11.1e-9, 1e-8},
                     Target{"R2", 1689, 1690, 1691, 1000}};
    auto read = [](std::span<const double> x) { return Eval{{x.begin(), x.end()}}; };
    const auto result = optimize(variables, goals, read, 80);
    REQUIRE(result.continuous.in_spec);
    REQUIRE_FALSE(result.snapped.in_spec);
    REQUIRE(result.snapped.inputs == std::vector<double>{1200, 11e-9, 1690});
    REQUIRE(result.snapped.errors[0] == 70);
    REQUIRE(result.snapped.score > result.continuous.score);
    REQUIRE(optimize(variables, goals, read, 1).snapped.inputs[0] == 1200);
    variables[0].lower = 1129;
    variables[0].upper = 1131;
    variables[0].initial = 1130;
    REQUIRE_THROWS(optimize(variables, goals, read));
    variables[0].series = Series::E96;
    REQUIRE(optimize(variables, goals, read, 80).snapped.in_spec);
}

TEST_CASE("The same RC design fails E24 and passes E96 after the actual circuit is evaluated", "[spice]") {
    using namespace wca;
    const double fc = 1 / (2 * std::numbers::pi * 1130 * 1e-8);
    const std::array specs{Target{"fc", fc * .999, fc, fc * 1.001, fc},
                           Target{"Zin", 1129, 1130, 1131, 1130}};
    for (auto series : {Series::E24, Series::E96}) {
        const std::array parts{Variable{"R", 900, 1050, 1400, series},
                               Variable{"C", 8e-9, 11e-9, 12e-9, series}};
        auto result = optimize(
            parts, specs, [](auto x) { return Eval{{1 / (2 * std::numbers::pi * x[0] * x[1]), x[0]}}; }, 48);
        REQUIRE(result.continuous.in_spec);
        REQUIRE(result.snapped.in_spec == (series == Series::E96));
        REQUIRE(result.snapped.inputs[0] == (series == Series::E24 ? 1100 : 1130));
        REQUIRE(result.snapped.inputs[1] == 1e-8);
    }
}

HrPad stack() {
    HrPad p{"post",
            1,
            500000,
            20000,
            50000,
            700000,
            700000,
            2,
            FabFace::Back,
            std::vector<HrPadLayer>(4, {false, 1200000, 250000, 4, 200000, 45, 800000, 900000, 1100000})};
    p.layers[1].plane = true;
    p.layers[2].diameter_nm = 1000000;
    return p;
}

TEST_CASE("Canonical padstack round trip retains layer cuts and keepouts", "[padstack]") {
    auto p = stack();
    auto bytes = p.json();
    auto decoded = HrPad::parse(bytes);
    REQUIRE(decoded.json() == bytes);
    REQUIRE(decoded.sha256() == p.sha256());
    REQUIRE(p.sha256() == "f3080bbd6a92fa7c0b67783679a3eb289484afa92add592f3e6c9544695c5b77");
    auto view = PadstackEditor::section(decoded);
    REQUIRE(view.front().layer == "F.Cu");
    REQUIRE(view[1].layer == "In1.Cu");
    REQUIRE(view[1].land.plane);
    REQUIRE(view[2].hole_nm == 500000);
    REQUIRE(view.back().hole_nm == 700000);
    REQUIRE(view.back().annular_nm == 250000);
    REQUIRE(view.back().layer == "B.Cu");
    REQUIRE_FALSE(view[0].land.blocks(false, 1000000, 10000));
    REQUIRE(view[0].land.blocks(true, 1000000, 10000));
    REQUIRE(view[0].land.blocks(false, 750000, 50000));
    REQUIRE_FALSE(view[0].land.blocks(true, 700000, 1000));
    REQUIRE_THROWS(view[0].land.blocks(true, 0, -1));
    p.entry = FabFace::Front;
    REQUIRE(PadstackEditor::section(HrPad::parse(p.json())).front().hole_nm == 700000);
    REQUIRE(p.sha256() != decoded.sha256());
    REQUIRE_THROWS(HrPad::parse(bytes + "{}"));
    REQUIRE_THROWS(HrPad::parse("{\"extra\":1," + bytes.substr(1)));
    REQUIRE_THROWS(HrPad::parse(bytes.replace(bytes.find("\"revision\":1"), 12, "\"revision\":1.5")));
    p.layers[1].via_outer_nm = 100;
    REQUIRE_THROWS(p.json());
    p = stack();
    p.stop_layer = 3;
    REQUIRE_THROWS(p.json());
    p = stack();
    p.layers[2].spokes = 1;
    REQUIRE_THROWS(p.json());
}

TEST_CASE("Cross-footprint propagation is digest pinned, reviewed and reversible", "[padstack]") {
    auto p = stack(), other = p;
    other.id = "unrelated";
    const std::vector<PadBinding> original{{"U1", p.id, p.sha256(), {"1", 0, 0}},
                                           {"U1", other.id, other.sha256(), {"2", 3000000, 0}},
                                           {"U2", p.id, p.sha256(), {"1", 0, 0}}};
    PadstackEditor editor({p, other}, original, 150000);
    REQUIRE_FALSE(editor.undo());
    REQUIRE_THROWS(editor.preview(p));
    ++p.revision;
    p.layers.front().diameter_nm = 1400000;
    REQUIRE_THROWS(PadstackEditor({p, other}, original, 150000));
    REQUIRE_THROWS(PadstackEditor({p, p}, {}, 150000));
    REQUIRE(editor.preview(p).size() == 2);
    REQUIRE(editor.apply(p));
    REQUIRE(editor.bindings()[0].sha256 == p.sha256());
    REQUIRE(editor.bindings()[1] == original[1]);
    REQUIRE(editor.bindings()[2].sha256 == p.sha256());
    REQUIRE(editor.undo());
    REQUIRE(editor.bindings() == original);
    REQUIRE(editor.definition(p.id).revision == 1);
    PadstackEditor::Locations moves{{{"U1", "1"}, {"1", 1, 2}}, {{"U2", "1"}, {"", 0, 0}}};
    auto diff = editor.preview(p, moves);
    REQUIRE(diff.size() == 2);
    REQUIRE(diff[0].shifted);
    REQUIRE(diff[1].pin_dropped);
    REQUIRE_FALSE(editor.apply(p, moves));
    REQUIRE_FALSE(editor.apply(p, moves, {true, false, false}));
    p.layers[1].diameter_nm = 799999;
    PadstackEditor unbound({stack()}, {}, 150000);
    REQUIRE_FALSE(unbound.apply(p));
    REQUIRE(unbound.apply(p, {}, {false, false, true}));
    REQUIRE(editor.preview(p)[1].undersized);
    REQUIRE_FALSE(editor.apply(p, moves, {true, true, false}));
    REQUIRE(editor.bindings() == original);
    REQUIRE_FALSE(editor.undo());
    REQUIRE(editor.apply(p, moves, {true, true, true}));
    REQUIRE(editor.bindings().size() == 2);
    REQUIRE(editor.bindings()[0].location.x_nm == 1);
    REQUIRE(editor.undo());
    moves.at({"U1", "1"}).pin = "2";
    REQUIRE_THROWS(editor.apply(p, moves, {true, true, true}));
    REQUIRE(editor.bindings() == original);
    moves[{"U4", "2"}] = {"3", 0, 0};
    REQUIRE_THROWS(editor.preview(p, moves));
}
} // namespace
