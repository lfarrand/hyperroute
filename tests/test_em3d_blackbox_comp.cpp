// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2027 Lee Farrand
#include "kr/em3d_blackbox_comp.hpp"
#include "kr/input_sha256.hpp"

#include <catch2/catch_test_macros.hpp>
#include <bit>
#include <cmath>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <limits>
#include <numbers>
#include <stdexcept>

namespace {
using namespace kr;
constexpr double eta = 376.730313668, hz = 2.4e9;
constexpr EmPhasor j{0, 1};

// A square aperture and a two-port transition. Use the centre line of the
// 0.5 mm Palace port sheet at the board edge as the first reference plane.
EmComponent fixture(bool sma) {
    EmComponent c;
    c.high_m = {.04, .04, .005};
    c.divisions = {2, 2, 1};
    c.ports.push_back({{0, .001, .000035}, {0, .001, .000535}, -1, 50});
    if (sma) c.ports.push_back({{.04, .001, .000035}, {.04, .001, .000535}, 1, 50});
    c.samples = em_component_snp(sma ? "# GHz S RI R 50\n2.4 .1 0 0 .9 0 .9 .1 0 ! CONTROL_N"
                                     : "# GHz S RI R 50\n2.4 0 -.125 ! In2.Cu",
                                 c.ports);
    c.currents.resize(16 * c.ports.size());
    for (std::size_t drive = 0; drive < c.ports.size(); ++drive)
        for (std::size_t i = 12; i < 16; ++i) {
            auto& t = c.currents[16 * drive + i];
            t.m[0] = drive ? j : EmPhasor{1};
            t.j[1] = -t.m[0] / eta;
        }
    return c;
}

disclosure::Manifest policy() {
    disclosure::Manifest r;
    r.secret_nets = {"CONTROL_N"};
    r.restricted_layers = {"In2.Cu", "Core_FR4"};
    r.forbidden = {"PRIVATE_VIA", "TRACE_ID"};
    r.secret_polygons = {{{1, 1}, {10, 4}, {2, 9}}};
    return r;
}

std::string rehash(std::string data) {
    data.resize(data.rfind("{\"sha256\":"));
    return data + "{\"sha256\":\"" + input_sha256(data) + "\"}\n";
}

TEST_CASE("Item 893 checks the envelope and restricted names on both paths", "[component]") {
    auto c = fixture(true);
    auto r = policy();
    auto bytes = export_hremcomp(c, r);
    CHECK(bytes.find("CONTROL_N") == bytes.npos);
    CHECK(bytes.find("In2.Cu") == bytes.npos);
    CHECK(export_hremcomp(import_hremcomp(bytes, r), r) == bytes);
    CHECK(input_sha256(bytes) == "65b6bd7afa9708d94eb7761840637970ecb3718d2aa4067db71411a57e7d817c");
    auto hidden = r;
    hidden.secret_polygons.push_back({{40000, 40000}, {40000, 0}, {0, 0}, {0, 40000}});
    CHECK_THROWS_AS(export_hremcomp(c, hidden), std::invalid_argument);
    CHECK_THROWS_AS(import_hremcomp(bytes, hidden), std::invalid_argument);
    const auto first_current = bytes.find('\n') + 1 + 31 * 8;
    for (std::string token : {"In15.Cu", "In2.Cu", "core_FR4", "POLYGON", "dielectric", "stackup",
                              "CONTROL_N", "control%5Fn", "PRIVATE_VIA", "TRACE_ID"}) {
        CAPTURE(token);
        auto bad = bytes;
        bad.replace(first_current, token.size(), token);
        CHECK_THROWS_AS(import_hremcomp(rehash(bad), r), std::invalid_argument);
        auto injected = c;
        for (int i = 0; i < 2; ++i) {
            std::uint64_t bits = 0;
            for (int b = 0; b < 8; ++b)
                bits |= std::uint64_t(static_cast<unsigned char>(bad[first_current + 8 * i + b])) << (8 * b);
            auto value = std::bit_cast<double>(bits);
            if (i)
                injected.currents[0].j[0].imag(value);
            else
                injected.currents[0].j[0].real(value);
        }
        CHECK_THROWS_AS(export_hremcomp(injected, r), std::invalid_argument);
    }
    c.disclosure.clear();
    CHECK_THROWS_AS(export_hremcomp(c), std::invalid_argument);
    auto missing = bytes;
    missing.erase(missing.find(em_disclosure), em_disclosure.size());
    CHECK_THROWS_AS(import_hremcomp(rehash(missing)), std::invalid_argument);
    auto truncated = bytes;
    truncated.erase(first_current, 8);
    CHECK_THROWS_AS(import_hremcomp(rehash(truncated)), std::invalid_argument);
    CHECK_THROWS_AS(import_hremcomp(bytes.substr(0, first_current)), std::invalid_argument);
    auto extra = bytes;
    extra.insert(1, "\"copper\":[],");
    CHECK_THROWS_AS(import_hremcomp(rehash(extra)), std::invalid_argument);
    auto corrupt = bytes;
    corrupt.back() = ' ';
    CHECK_THROWS_AS(import_hremcomp(corrupt), std::invalid_argument);
}

TEST_CASE("Item 559 checks all stored samples and rejects an active coherent drive", "[component]") {
    auto c = fixture(true);
    c.samples.front().s[0][0] = std::nextafter(1., 2.);
    c.samples.front().s[0][1] = c.samples.front().s[1][0] = 0;
    CHECK_THROWS_AS(export_hremcomp(c), std::invalid_argument);
    CHECK_THROWS_AS(verify_em3d_sample({}, 0, 0), std::invalid_argument);
    CHECK_THROWS_AS(em_component_snp("# Hz S RI R 50\n1 .6 0 .6 0 .6 0 .6 0", c.ports),
                    std::invalid_argument);
    c = fixture(true);
    c.ports.push_back({{.001, 0, .001}, {.002, 0, .001}, -2, 50});
    c.samples =
        em_component_snp("# kHz S RI R 50\n2400000 .1 0 .2 0 0 0 .2 0 .1 0 .3 .1 0 0 .3 .1 .2 0", c.ports);
    c.currents.resize(48);
    auto bytes = export_hremcomp(c);
    auto recovered = em_component_snp(em_component_touchstone(bytes), c.ports);
    CHECK(recovered.front().s == c.samples.front().s);
    c.ports.back().ohm = 75;
    CHECK_THROWS_AS(export_hremcomp(c), std::invalid_argument);
    c = fixture(false);
    c.currents.back().m[0] = std::numeric_limits<double>::infinity();
    CHECK_THROWS_AS(export_hremcomp(c), std::invalid_argument);
}

TEST_CASE("A frequency and a drive select six oriented faces", "[component]") {
    auto c = fixture(true);
    c.divisions = {1, 1, 1};
    c.samples.push_back(c.samples.front());
    c.samples.back().hz = 2.5e9;
    c.currents.assign(24, {});
    for (int i = 0; i < 6; ++i) {
        c.currents[18 + i].j = {1. + i, 2. + i};
        c.currents[18 + i].m = {3. + i, 4. + i};
    }
    auto bytes = export_hremcomp(c);
    auto m = mount_hremcomp(bytes, EmHost::sbr, {}, 1, 1);
    REQUIRE(m.source.size() == 6);
    for (int i = 0; i < 6; ++i) {
        const auto& t = m.source[i];
        int d = i / 2, u = (d + 1) % 3, v = (d + 2) % 3;
        CHECK(t.direction[d] == (i % 2 ? 1 : -1));
        CHECK(t.centre_m[d] == (i % 2 ? c.high_m : c.low_m)[d]);
        CHECK(t.j[d] == EmPhasor{});
        CHECK(t.m[d] == EmPhasor{});
        CHECK(t.j[u] == 1. + i);
        CHECK(t.j[v] == 2. + i);
        CHECK(t.m[u] == 3. + i);
        CHECK(t.m[v] == 4. + i);
    }
    CHECK_THROWS_AS(mount_hremcomp(bytes, EmHost::sbr, {}, 2, 1), std::invalid_argument);
    c.samples.back().s[1][1] = 2.;
    CHECK_THROWS_AS(export_hremcomp(c), std::invalid_argument);
}

FieldMesh board() {
    FieldMesh mesh;
    mesh.pass = true;
    mesh.x = mesh.y = {-10000, 0, 10000, 20000, 30000, 40000, 50000};
    mesh.z = {-5000, 0, 2500, 5000, 7500, 10000, 12500};
    mesh.layers.push_back({"core", "fixture", 7500, 10000, 4, 0});
    mesh.copper.push_back({2, 2, 5, 0, false});
    return mesh;
}

TEST_CASE("FDTD deposits both sheet currents on a host PCB", "[component][fdtd_cpu]") {
    FdtdRequest request;
    request.steps = request.step_limit = 16;
    request.probes.push_back({3, 3, 4, FdtdSite::Ey});
    request.observe = [](const FdtdResult& step) { CHECK(step.disclosure == em_disclosure); };
    for (bool sma : {false, true}) {
        auto bytes = export_hremcomp(fixture(sma), policy());
        EmPlacement p{bytes, {}, 0, std::size_t(sma), policy()};
        auto host = board();
        request.workers = 1;
        auto a = solve_hremcomp_fdtd(p, host, request);
        CHECK(a.complete);
        CHECK(a.disclosure == em_disclosure);
        CHECK(a.energy.back().joules > 0);
        CHECK(std::abs(a.traces[0].back()) > 1e-8);
        request.workers = 4;
        CHECK(solve_hremcomp_fdtd(p, host, request).fields == a.fields);
        host.copper.clear();
        CHECK(solve_hremcomp_fdtd(p, host, request).fields != a.fields);
        host.copper.push_back({2, 2, 3, 0, false});
        CHECK_THROWS_AS(solve_hremcomp_fdtd(p, host, request), std::invalid_argument);
        p.translation_m[0] = .001;
        CHECK_THROWS_AS(solve_hremcomp_fdtd(p, board(), request), std::invalid_argument);
    }
    auto c = fixture(false);
    request.steps = 1;
    auto bytes = export_hremcomp(c);
    auto step = solve_hremcomp_fdtd({bytes}, board(), request);
    const auto index = 3 + 7 * (3 + 7 * 3);
    constexpr double mu = 1.25663706212e-6;
    CHECK(std::abs(step.fields[index][3] + step.dt / (mu * .005)) < 1e-14);
    for (auto& tile : c.currents) tile.m = {};
    bytes = export_hremcomp(c);
    auto e = solve_hremcomp_fdtd({bytes}, board(), request);
    double eps = 1. / (mu * 299792458. * 299792458.);
    CHECK(std::abs(e.fields[index][1] - e.dt * std::cos(std::numbers::pi * hz * e.dt) / (eps * eta * .0025)) <
          1e-14);
}

TEST_CASE("SBR preserves the aperture and reports the host response", "[component][sbr]") {
    for (bool sma : {false, true}) {
        auto c = fixture(sma);
        auto bytes = export_hremcomp(c, policy());
        auto network = em_component_snp(em_component_touchstone(bytes, policy()), c.ports);
        CHECK(network[0].s == c.samples[0].s);
        EmPlacement p{bytes, {-.02, -.02, 0}, 0, std::size_t(sma), policy()};
        EmSbrScene scene;
        scene.look = {{0, 0, 1}, {.6, 0, .8}};
        auto free = solve_hremcomp_sbr(p, scene);
        CHECK(free.disclosure == em_disclosure);
        double amplitude = .04 * .04 * hz / 299792458.;
        double x = std::numbers::pi * .04 * .6 * hz / 299792458.;
        CHECK(std::abs(20 * std::log10(std::abs(free.field[0][1]) / amplitude)) < .1);
        CHECK(std::abs(20 * std::log10(std::abs(free.field[1][1]) * x / (.9 * amplitude * std::sin(x)))) <
              .1);
        scene.surfaces.emplace_back();
        scene.mesh = {{{-.1, -.1, .2}, {.1, -.1, .2}, {.1, .1, .2}},
                      {{-.1, -.1, .2}, {.1, .1, .2}, {-.1, .1, .2}}};
        auto installed = solve_hremcomp_sbr(p, scene);
        CHECK(installed.disclosure == em_disclosure);
        CHECK(installed.hits > 0);
        CHECK(installed.field != free.field);
        scene.threads = 4;
        CHECK(solve_hremcomp_sbr(p, scene).field == installed.field);
        scene.hz = 1e9;
        CHECK_THROWS_AS(solve_hremcomp_sbr(p, scene), std::invalid_argument);
    }
}

TEST_CASE("Palace connects verified host waves at the specified terminal plane", "[component][palace]") {
    std::string network = "# Hz S RI R 50\n2400000000 .1 0 .75 0 .75 0 -.1 0\n";
    std::string report = R"({"schema":"kr.em3d.palace","schema_version":1,"mode":"Driven","status":"pass",
        "ports":[{"index":1,"name":"P1"},{"index":2,"name":"P2","direction":"+Z",
        "lo_mm":[3,0.5,0.035],"hi_mm":[3,1.5,0.535]}],
        "verification":{"verdict":"pass","scattering_tolerance":0.001,
        "fine":{"ports":[{"name":"P1","ohm":50},{"name":"P2","ohm":50}],"touchstone_sha256":")" +
                         input_sha256(network) + "\"}}}";
    for (bool sma : {false, true}) {
        auto c = fixture(sma);
        auto bytes = export_hremcomp(c, policy());
        EmPlacement p{bytes, {.003, 0, 0}, 0, 0, policy()};
        auto result = solve_hremcomp_palace(p, report, network);
        auto load = c.samples[0].s[0][0];
        auto wave = .75 / (1. + .1 * load);
        CHECK(result.disclosure == em_disclosure);
        CHECK(std::abs(result.incident - wave) < 1e-14);
        CHECK(std::abs(result.reflection - (.1 + .75 * load * wave)) < 1e-14);
        CHECK(std::abs(result.source[12].m[0] - wave) < 1e-14);
        if (sma) CHECK(std::abs(result.outgoing.at(1) - .9 * j * wave) < 1e-14);
        CHECK_THROWS_AS(solve_hremcomp_palace(p, report, network + " "), std::invalid_argument);
        CHECK_THROWS_AS(solve_hremcomp_palace(p, "{}", network), std::invalid_argument);
        auto active = std::string("# Hz S RI R 50\n2400000000 0 0 1.0001 0 1.0001 0 0 0\n");
        auto invalid = report;
        invalid.replace(invalid.find(input_sha256(network)), 64, input_sha256(active));
        CHECK_THROWS_AS(solve_hremcomp_palace(p, invalid, active), std::invalid_argument);
        auto failed = report;
        failed.replace(failed.find("pass"), 4, "unresolved");
        CHECK_THROWS_AS(solve_hremcomp_palace(p, failed, network), std::invalid_argument);
        p.translation_m[2] = .000001;
        CHECK_THROWS_AS(solve_hremcomp_palace(p, report, network), std::invalid_argument);
    }
}

#ifndef _WIN32
TEST_CASE("Mount both components on the live Palace microstrip", "[component][palace]") {
    const char* root = std::getenv("KR_HREMCOMP_PALACE");
    if (!root) SKIP("Set KR_HREMCOMP_PALACE to the local Item 560 output folder");
    auto read = [&](const char* file) {
        std::ifstream in(std::filesystem::path(root) / file, std::ios::binary);
        REQUIRE(in.good());
        return std::string(std::istreambuf_iterator<char>(in), {});
    };
    auto report = read("manifest.json"), network = read("fine/network.s2p");
    for (bool sma : {false, true}) {
        auto bytes = export_hremcomp(fixture(sma), policy());
        auto result = solve_hremcomp_palace({bytes, {.003, 0, 0}, 0, 0, policy()}, report, network);
        CHECK(result.disclosure == em_disclosure);
        CHECK(std::abs(result.incident) > .95);
        CHECK(std::abs(result.reflection) < .2);
        CHECK(result.source[12].m[0] == result.incident);
        if (sma) CHECK(std::abs(result.outgoing[1]) > .85);
    }
}
#endif
} // namespace
