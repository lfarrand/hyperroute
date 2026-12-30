// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#include "kr/field_dataset_pipeline.hpp"
#include "kr/gui_physics_play.hpp"
#include "kr/input_sha256.hpp"

#include <catch2/catch_test_macros.hpp>

#include <algorithm>
#include <cmath>
#include <future>
#include <limits>
#include <numbers>
#include <stdexcept>
#include <utility>

namespace {
using namespace kr::field;
using namespace kr::study;
using enum Operation;
using Invalid = std::invalid_argument;

Node source(std::vector<Sample> samples) {
    Node node;
    node.source.samples = std::move(samples);
    return node;
}

double integral(const Dataset& data) {
    double sum = 0;
    for (auto& s : data.samples)
        sum += s.weight * (s.E[0] * s.E[0] + s.E[1] * s.E[1] + s.E[2] * s.E[2]);
    return sum;
}

std::vector<Node> quarter() {
    Sample cell{{0.5, 0.5, 0.5}, 1};
    cell.E = cell.J = cell.u = cell.q = cell.B = cell.H = {1, 2, 3};
    auto src = source({cell});
    src.source.extent = Bounds{{0, 0, 0}, {1, 1, 1}};
    return {src, Node{mirror, {0}}, Node{mirror, {1}, {}, 1}};
}

TEST_CASE("Quarter symmetry preserves the full cube integral and polar and axial parity", "[phase_dc]") {
    auto graph = quarter();
    auto full = evaluate(graph, 2);
    REQUIRE(full.samples.size() == 4);
    CHECK(std::abs(integral(full) - 4 * 14) <= 1e-12);
    for (std::size_t i = 0; i < 4; ++i) {
        auto s = full.samples[i];
        double x = i & 1 ? -1 : 1, y = i & 2 ? -1 : 1;
        CHECK(s.position == Vec{0.5 * x, 0.5 * y, 0.5});
        for (auto v : {s.E, s.J, s.u, s.q})
            CHECK(v == Vec{x, 2 * y, 3});
        for (auto v : {s.B, s.H})
            CHECK(v == Vec{y, 2 * x, 3 * x * y});
    }
    graph[1].parity = -1;
    auto odd = evaluate(graph, 1).samples[1];
    CHECK(odd.E == Vec{1, -2, -3});
    CHECK(odd.H == Vec{-1, 2, 3});
    graph[1].parity = 0;
    CHECK_THROWS_AS(evaluate(graph, 2), Invalid);
}

TEST_CASE("Cylindrical meridian uses the radial Jacobian and rotates both kinds of vector",
          "[phase_dc]") {
    std::vector<Sample> cells;
    for (int k = 0; k < 4; ++k) {
        Sample s{{(k + 0.5) / 4, 0, 1}, 1, 0.5};
        s.E = {1, 0, 2};
        s.B = {0, 1, 0};
        cells.push_back(s);
    }
    std::vector<Node> graph{source(cells), Node{revolve, {0}}};
    graph[1].copies = 32;
    auto cylinder = evaluate(graph, 1);
    CHECK(cylinder.samples.size() == 128);
    CHECK(std::abs(integral(cylinder) - 10 * std::numbers::pi) <= 1e-12);
    auto& side = cylinder.samples.at(32);
    CHECK(std::abs(side.E[0]) < 1e-12);
    CHECK(side.E[1] == 1);
    CHECK(side.B[0] == -1);
    graph[0].source.samples[0].position[0] = 0;
    CHECK_THROWS_AS(evaluate(graph, 1), Invalid);
    graph[0].source.samples[0].position[1] = 1;
    CHECK_THROWS_AS(evaluate(graph, 1), Invalid);
}

TEST_CASE("Material traces survive cuts and a domain keyed difference without averaging", "[phase_dc]") {
    Sample left{{0, 0, 0}, 1}, right{{0, 0, 0}, 2}, other{{1, 0, 0}, 1};
    left.E[0] = 6 / 2.0;
    right.E[0] = 6 / 5.0;
    std::vector<Node> g{source({left, right, other}), Node{cutplane, {0}},
                        Node{cutline, {0}},           Node{cutpoint, {0}},
                        source({other, right, left}), Node{difference_join, {0, 4}}};
    g[2].axis = 1;
    for (auto index : {1, 2, 3}) {
        auto cut = evaluate(g, index);
        REQUIRE(cut.samples.size() == 2);
        CHECK(cut.samples[0] == left);
        CHECK(cut.samples[1] == right);
        CHECK(std::abs(cut.samples[0].E[0] / cut.samples[1].E[0] - 5 / 2.0) <= 1e-12);
    }
    CHECK(integral(evaluate(g, 5)) == 0);
    g[4].source.samples[1].E[0] = 1;
    CHECK(evaluate(g, 5).samples[1].E[0] == right.E[0] - 1);
    g[4].source.samples.pop_back();
    CHECK_THROWS_AS(evaluate(g, 5), Invalid);
    g[3].origin[0] = 3;
    CHECK(evaluate(g, 3).samples.empty());
}

TEST_CASE("Graph rejects interior intersections, malformed dependencies and nonfinite input",
          "[phase_dc]") {
    auto g = quarter();
    g.push_back(Node{periodic_array, {2}});
    g[3].copies = 3;
    g[3].origin = {-2, 0, 0};
    auto copies = evaluate(g, 3);
    CHECK(copies.samples.size() == 12);
    CHECK(copies.extent->low[0] == -5);
    g[3].origin = {1.99, 0, 0};
    CHECK_THROWS_AS(evaluate(g, 3), Invalid);
    g[1].origin[0] = 0.25;
    CHECK_THROWS_AS(evaluate(g, 1), Invalid);
    g[1].inputs = {2};
    CHECK_THROWS_AS(evaluate(g, 2), Invalid);
    CHECK_THROWS_AS(evaluate(g, 0), Invalid);
    g[1].inputs = {80};
    CHECK_THROWS_AS(evaluate(g, 1), Invalid);
    g[1].inputs.clear();
    CHECK_THROWS_AS(evaluate(g, 1), Invalid);
    g[1] = Node{cutplane, {0}};
    CHECK_THROWS_AS(evaluate(g, 2), Invalid);
    g[0].source.samples[0].B[2] = std::numeric_limits<double>::infinity();
    CHECK_THROWS_AS(evaluate(g, 0), Invalid);
}

TEST_CASE("Sweep streams residuals and all traces under a strict MiB budget", "[phase_dc]") {
    constexpr std::size_t mib = 1U << 20;
    std::vector<Sample> payload(mib / sizeof(Sample) / 6);
    Sweep sweep(64, payload.size(), 1, {17, 53}, 8);
    for (int i = 0; i < 64; ++i) {
        double x = i;
        payload.front().scalar = x;
        auto cursor = sweep.events().size();
        sweep.residual(1);
        sweep.residual(0.01);
        REQUIRE(sweep.events(cursor).size() == 2);
        CHECK(sweep.events(cursor)[1].iteration == 1);
        CHECK(sweep.events(cursor)[1].residual == 0.01);
        sweep.append({x, {x, x * x}, {{x, -x}}}, payload);
        CHECK(sweep.events(cursor)[2].kind == PlotEvent::Kind::step);
        CHECK(sweep.field_bytes() <= mib);
    }
    REQUIRE(sweep.points().size() == 64);
    for (int i = 0; i < 64; ++i) {
        CHECK(sweep.points()[i].scalars.at(1) == i * i);
        CHECK(sweep.points()[i].s_parameters.at(0) == std::complex<double>(i, -i));
    }
    REQUIRE(sweep.volumes().size() == 6);
    for (auto i : {0, 8, 16, 17, 53, 63})
        CHECK(sweep.volumes().at(i).front().scalar == i);
    CHECK_THROWS_AS(sweep.residual(0), Invalid);
    CHECK_THROWS_AS(sweep.append({}, payload), Invalid);
    CHECK_THROWS_AS(sweep.events(193), Invalid);
    CHECK_THROWS_AS(Sweep(64, 2, 1, {64}, 4), Invalid);
    Sweep none(1, payload.size(), 0, {0}, 1);
    none.append({}, payload);
    CHECK(none.volumes().empty());
}

TEST_CASE("Cylindrical cavity MAC follows angular modes through the frequency crossing", "[phase_dc]") {
    using C = std::complex<double>;
    std::vector<Mode> previous(2);
    for (int i = 0; i < 32; ++i) {
        auto phi = i * std::numbers::pi / 16;
        previous[0].push_back(std::cos(phi));
        previous[1].push_back(std::sin(phi));
    }
    for (int step = -3; step <= 3; ++step) {
        const std::array frequency{100 + step, 100 - step};
        auto modes = previous;
        for (auto& x : modes[0])
            x *= C(0, 2);
        for (auto& x : modes[1])
            x *= -0.5;
        if (frequency[0] > frequency[1]) std::swap(modes[0], modes[1]);
        auto ids = track_modes(previous, modes);
        REQUIRE(ids[0] == static_cast<std::size_t>(step > 0));
        CHECK(ids[1] == 1 - ids[0]);
        previous = {modes[ids[0]], modes[ids[1]]};
    }
    // Both branches prefer column zero. Global assignment gives it to the
    // second, for which column one would be orthogonal.
    std::vector<Mode> a{{1, 2}, {0, 1}}, b{{0, 1}, {1, 0}};
    CHECK(track_modes(a, b) == std::vector<std::size_t>{1, 0});
    b[0] = {0, 0};
    CHECK_THROWS_AS(track_modes(a, b), Invalid);
    b[0].clear();
    CHECK_THROWS_AS(track_modes(a, b), Invalid);
}

Spec plate() {
    return PhysicsPlay(Preset::heat_plate).log().spec();
}

TEST_CASE("Typed SI expressions validate dimensions, references and bounded finite evaluation",
          "[phase_dc]") {
    auto s = plate();
    s.parameters["time"] = {2, 0, 10, Unit::second};
    s.parameters["energy"] = {
        0, 0, 100, Unit::joule, Stage::solution, "(-power + 3 * power - power) * time / 2"};
    s.assumptions.push_back("line\nquote\" \\");
    s.missing.push_back("T Δ Ω 熱 🔥");
    auto bad_utf8 = s;
    bad_utf8.missing.push_back("\xed\xa0\x80");
    CHECK_THROWS_AS(bad_utf8.canonical(), Invalid);
    bad_utf8.missing.back() = "\xf4\x90\x80\x80";
    CHECK_THROWS_AS(bad_utf8.canonical(), Invalid);
    bad_utf8.missing.back() = "\xe0\x80\x80";
    CHECK_THROWS_AS(bad_utf8.canonical(), Invalid);
    auto bytes = s.canonical();
    CHECK(Spec::parse(bytes).canonical() == bytes);
    CHECK(s.sha256() == kr::input_sha256(bytes));
    CHECK(s.values().at("energy") == 5);
    for (auto expr : {"unknown", "energy", "1/0", "power + time", "(1+2", "2.5e308", "1 *", "time",
                      "power*time*11", "1e308 * 10", "1e308 + 1e308", "sin(1)", "time * power junk"}) {
        s.parameters["energy"].expression = expr;
        CHECK_THROWS_AS(s.values(), Invalid);
    }
    s.parameters["energy"].expression = std::string(80, '-') + "power";
    CHECK_THROWS_AS(s.values(), Invalid);
    s.parameters["energy"].expression = std::string(5000, '1');
    CHECK_THROWS_AS(s.values(), Invalid);
    CHECK_THROWS_AS(Spec::parse("{}"), Invalid);
    CHECK_THROWS_AS(Spec::parse("not-json"), Invalid);
}

TEST_CASE("Reversible RFC 6902 transactions preserve canonical bytes and verify the entire chain",
          "[phase_dc]") {
    auto s = plate();
    OpLog log(s);
    auto e = log.append(R"([
        {"op":"add","path":"/plots/a~1b~0","value":"one"},
        {"op":"add","path":"/plots/a~1b~0","value":"two"},
        {"op":"add","path":"/missing/-","value":"T"},
        {"op":"add","path":"/missing/0","value":"F"},
        {"op":"replace","path":"/missing/1","value":"X"},
        {"op":"remove","path":"/assumptions/0"},
        {"op":"remove","path":"/bc/source"}
    ])",
                        "local_ai:plate", "Reconfigure the source");
    CHECK(e.valid);
    CHECK(e.before_sha256 == s.sha256());
    CHECK(e.after_sha256 == log.spec().sha256());
    CHECK(log.spec().plots.at("a/b~") == "two");
    CHECK(log.spec().missing == std::vector<std::string>{"F", "X"});
    auto other = log.spec();
    auto next = log.append(R"([{"op":"replace","path":"","value":)" + Spec{}.canonical() + "}]");
    CHECK(next.previous_sha256 == e.sha256);
    CHECK(log.undo().after_sha256 == other.sha256());
    CHECK(log.undo().after_sha256 == s.sha256());
    CHECK(log.spec().canonical() == s.canonical());
    CHECK_THROWS_AS(log.undo(), Invalid);
    CHECK(log.entries().size() == 4);
    CHECK(OpLog::replay(s, log.entries()).spec().canonical() == s.canonical());
    for (int i = 0; i < 8; ++i) {
        auto corrupt = log.entries();
        switch (i) {
        case 0:
            corrupt[0].reason += "x";
            break;
        case 1:
            corrupt[1].previous_sha256.clear();
            break;
        case 2:
            corrupt[0].inverse = "[]";
            break;
        case 3:
            corrupt[3].valid = false;
            break;
        case 4:
            corrupt[0].after_sha256.clear();
            break;
        case 5:
            corrupt[2].invalidated.solution = false;
            break;
        case 6:
            corrupt[3].sha256[0] ^= 1;
            break;
        case 7:
            corrupt.erase(corrupt.begin());
            break;
        }
        CHECK_THROWS_AS(OpLog::replay(s, corrupt), Invalid);
    }
}

TEST_CASE("Invalid patch and AI actor failures leave no partial edits", "[phase_dc]") {
    auto s = plate();
    OpLog log(s);
    const auto ok = R"([{"op":"add","path":"/plots/id","value":"P"}])";
    for (auto reason : {"", "  ", "\t\n"})
        CHECK_THROWS_AS(log.append(ok, "local_ai:tool", reason), Invalid);
    for (auto actor : {"local_ai:", "local_ai: bad", "bot"})
        CHECK_THROWS_AS(log.append(ok, actor, "why"), Invalid);
    for (auto patch :
         {"[]",
          R"([{"op":"add","path":"/plots/id","value":"P"},{"op":"remove","path":"/plots/absent"}])",
          R"([{"op":"add","path":"/plots/~2","value":"P"}])", R"([{"op":"remove","path":"plots"}])",
          R"([{"op":"remove","path":"/schema/id"}])", R"([{"op":"remove","path":"/assumptions/01"}])",
          R"([{"op":"remove","path":"/missing/0"}])", R"([{"op":"remove","path":"/mesh"}])",
          R"([{"op":"copy","path":"/geometry"}])", R"([{"op":"replace","path":"/geometry"}])",
          R"([{"op":"replace","path":"/parameters/length/unit","value":"inch"}])",
          R"([{"op":"replace","path":"/parameters/length/value","value":1e200}])",
          R"([{"op":"add","path":"/bc/test","value":false}])",
          R"([{"op":"add","path":"/missing/-","value":null}])",
          R"([{"op":"add","path":"/missing/-","value":" "}])",
          R"([{"op":"add","path":"/materials/test","value":""}])"})
        CHECK_THROWS_AS(log.append(patch), Invalid);
    CHECK(log.entries().empty());
    CHECK(log.spec().canonical() == s.canonical());
}

TEST_CASE("Actual changes invalidate exactly the dependent stages", "[phase_dc]") {
    const Invalidation geometry{true, true, true, true}, mesh{false, true, true, true},
        solution_dirty{false, false, true, true}, plots{false, false, false, true};
    const std::map<std::string, Invalidation> expected{{"board", geometry},
                                                       {"geometry", geometry},
                                                       {"mesh", mesh},
                                                       {"materials", solution_dirty},
                                                       {"bc", solution_dirty},
                                                       {"coupling", solution_dirty},
                                                       {"physics", solution_dirty},
                                                       {"study", solution_dirty},
                                                       {"datasets", plots},
                                                       {"plots", plots}};
    OpLog log(plate());
    for (auto& [key, mask] : expected) {
        auto e = log.append(R"([{"op":"add","path":"/)" + key + R"(/test","value":"x"}])");
        CHECK(e.invalidated == mask);
        CHECK(log.undo().invalidated == mask);
    }
    auto s = plate();
    s.parameters["derived"] = {1, 0, 100, Unit::one, Stage::geometry, "scale"};
    OpLog derived(s);
    auto e = derived.append(R"([{"op":"replace","path":"/parameters/scale/value","value":2}])");
    CHECK(e.invalidated == geometry);
    CHECK(derived.append(e.patch).invalidated == Invalidation{});
}

TEST_CASE("Play bounds, tooltips and stage caches survive slider edits and undo", "[phase_dc]") {
    PhysicsPlay panel(Preset::heat_plate);
    const auto original = panel.log().spec().sha256();
    const auto initial = panel.readout();
    CHECK(initial.value == 300.125);
    CHECK(panel.hover("sink").find("300 K") != std::string::npos);
    CHECK(panel.hover("elsewhere").empty());
    CHECK_THROWS_AS(panel.slide("power", 101), Invalid);
    CHECK_THROWS_AS(panel.slide("bad", 0), Invalid);
    CHECK_THROWS_AS(panel.slide("length", std::numeric_limits<double>::quiet_NaN()), Invalid);
    CHECK_THROWS_AS(panel.slide("cells", 4.5), Invalid);
    CHECK_THROWS_AS(PhysicsPlay(static_cast<Preset>(100)), Invalid);
    CHECK(panel.log().entries().empty());
    panel.slide("scale", 2);
    CHECK(panel.readout().plot_value == initial.value * 2);
    CHECK(panel.evaluations() == std::array<std::size_t, 4>{1, 1, 1, 2});
    panel.undo();
    CHECK(panel.log().spec().sha256() == original);
    CHECK(panel.readout() == initial);
    panel.slide("power", 10);
    CHECK(panel.readout().value == 300.25);
    CHECK(panel.evaluations() == std::array<std::size_t, 4>{1, 1, 2, 4});
    panel.slide("cells", 64);
    CHECK(panel.readout().cell_size_m == 0.01 / 64);
    CHECK(panel.evaluations() == std::array<std::size_t, 4>{1, 2, 3, 5});
    panel.slide("length", 0.02);
    CHECK(panel.evaluations() == std::array<std::size_t, 4>{2, 3, 4, 6});
    CHECK(panel.readout().value == 300.0625);
}

struct Frame {
    Readout preview;
    std::string spec, entry;
    std::vector<Sample> samples;
    bool operator==(const Frame&) const = default;
};

std::vector<Frame> run_sweep(Preset preset) {
    PhysicsPlay panel(preset);
    auto graph = quarter();
    std::vector<Frame> frames;
    for (int i = 1; i <= 16; ++i) {
        panel.slide("length", 0.001 * i);
        graph[0].source.samples.front().scalar = panel.readout().value;
        frames.push_back({panel.readout(), panel.log().spec().sha256(),
                          panel.log().entries().back().sha256, evaluate(graph, 2).samples});
    }
    return frames;
}

TEST_CASE("One and four workers produce identical Play sweeps, chain hashes and fields", "[phase_dc]") {
    constexpr std::array presets{Preset::heat_plate, Preset::via_stress, Preset::cavity_resonance,
                                 Preset::coil_proximity};
    std::vector<std::vector<Frame>> serial;
    for (auto preset : presets)
        serial.push_back(run_sweep(preset));
    std::vector<std::future<std::vector<Frame>>> workers;
    for (auto preset : presets)
        workers.push_back(std::async(std::launch::async, run_sweep, preset));
    for (std::size_t i = 0; i < presets.size(); ++i) {
        CHECK(workers[i].get() == serial[i]);
        for (const auto& frame : serial[i]) {
            CHECK(frame.preview.energy_j > 0);
            CHECK(frame.preview.equilibrium <= 1e-12);
        }
    }
    CHECK(serial[1][0].preview.value == -110e9 * (17e-6 * 40));
    CHECK(serial[2][0].preview.value == 2 * serial[2][1].preview.value);
    CHECK(serial[3][0].preview.value == 2 * serial[3][1].preview.value);
}
} // namespace
