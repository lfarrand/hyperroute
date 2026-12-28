// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#include "kr/fdtd_checkpoint.hpp"
#include "kr/board_input.hpp"

#include <catch2/catch_test_macros.hpp>

#include <chrono>
#include <cmath>
#include <fstream>
#include <iterator>
#include <numbers>
#include <stdexcept>

namespace {
using namespace kr;
namespace fs = std::filesystem;

struct Local {
    fs::path file = fs::temp_directory_path() /
        ("kr-field-" + std::to_string(std::chrono::steady_clock::now().time_since_epoch().count()) + ".bin");

    ~Local() {
        std::error_code ec;
        fs::remove(file, ec);
    }

    std::string read() const {
        std::ifstream in(file, std::ios::binary);
        return {std::istreambuf_iterator<char>(in), {}};
    }

    void write(const std::string& data) const {
        std::ofstream out(file, std::ios::binary);
        out.exceptions(std::ios::failbit | std::ios::badbit);
        out << data;
        out.close();
    }
};

FieldMesh grid() {
    FieldMesh m;
    m.pass = true;
    m.x = {0, 100, 300};
    m.y = {0, 150, 400};
    m.z = {0, 100, 200};
    m.omissions = {"via barrel"};
    m.substitutions = {"nominal copper"};
    return m;
}

FdtdExperiment pulse() {
    FdtdExperiment e;
    e.request.steps = e.request.step_limit = 1;
    e.request.dt = 1e-18;
    e.request.magnetic_symmetry.fill(true);
    e.request.initial = {{{2, 1, 1, FdtdSite::Ez}, 7}};
    e.request.probes = {{2, 1, 1, FdtdSite::Ez}};
    e.to_board = {{1000, 2000}, 90};
    e.regions = {{{1000, 2000, 0}, {600, 2300, 200}, FdtdQuantity::Ez, 2e9},
                 {{850, 2300, 150}, {850, 2300, 150}, FdtdQuantity::Ez, 2e9},
                 {{850, 2100, 150}, {600, 2300, 150}, FdtdQuantity::Ez, 2e9}};
    return e;
}

TEST_CASE("A graded Yee volume links to the same rotated peak after reopen", "[fdtd_checkpoint]") {
    const auto m = grid();
    auto e = pulse();
    Local disk;
    FdtdCheckpoint file{disk.file};
    const auto r = run_fdtd_local(m, e, file);
    const auto plain = solve_fdtd_cpu(m, e.request);
    REQUIRE(r.run.fields == plain.fields);
    REQUIRE(r.run.traces == plain.traces);
    REQUIRE(r.views.size() == 3);
    const auto& volume = r.views.front();
    REQUIRE(volume.dimensions == std::array<std::size_t, 3>{3, 3, 2});
    REQUIRE(volume.peak() == 14);
    const auto& peak = volume.readings.at(*volume.peak());
    CHECK(peak.board_um == FdtdPosition{850, 2300, 150});
    CHECK(std::abs(peak.phasor) > 13.99);
    CHECK(std::abs(std::arg(peak.phasor) + 2 * std::numbers::pi * 2e9 * plain.dt) < 1e-20);
    CHECK(r.views[1].readings.size() == 1);
    CHECK(r.views[1].readings[0].phasor == peak.phasor);
    CHECK(r.views[2].readings.size() == 4);
    CHECK(r.views[2].readings[1].phasor == peak.phasor);
    CHECK(volume.navigate(0, 'p') == 14);
    CHECK(volume.navigate(14, 'h') == 13);
    CHECK(volume.navigate(14, 'l') == 14);
    CHECK(volume.navigate(0, 'k') == 3);
    CHECK(volume.navigate(0, ']') == 9);
    CHECK(volume.navigate(9, '[') == 0);
    CHECK(r.table().find("Ez 2000000000 850 2300 150 ") != std::string::npos);
    CHECK(r.table().find("Mesh warning: nominal copper") != std::string::npos);
    const auto vtk = volume.vtk();
    CHECK(vtk.find("Ez V/m peak, 2000000000 Hz, board um") != std::string::npos);
    CHECK(vtk.find("DATASET STRUCTURED_GRID\nDIMENSIONS 3 3 2\nPOINTS 18 double") != std::string::npos);
    CHECK(vtk.find("\n850 2300 150\n") != std::string::npos);
    CHECK(vtk.find("SCALARS phase_rad double") != std::string::npos);
    const auto bytes = disk.read();
    file.action = FdtdAction::reopen;
    file.cancel = [](auto) -> bool { throw std::logic_error("Reopen took a step"); };
    const auto saved = run_fdtd_local(m, e, file);
    CHECK(saved.table() == r.table());
    CHECK(saved.views[0].vtk() == vtk);
    CHECK(saved.run.fields == plain.fields);
    CHECK(disk.read() == bytes);
    file.action = FdtdAction::resume;
    CHECK_THROWS_AS(run_fdtd_local(m, e, file), std::invalid_argument);

    e.to_board = {};
    e.regions = {{{0, 0, 0}, {300, 400, 200}, FdtdQuantity::Ex, 1e9}};
    const auto axis = run_fdtd_local(m, e, {}).views.front().vtk();
    CHECK(axis.find("RECTILINEAR_GRID\nDIMENSIONS 2 3 3") != std::string::npos);
    CHECK(axis.find("X_COORDINATES 2 double\n50\n200\nY_COORDINATES 3 double\n0\n150\n400") != std::string::npos);
}

TEST_CASE("Sheet current uses the tangential H jump at half time", "[fdtd_checkpoint]") {
    auto m = grid();
    m.copper.push_back({0, 0, 1, 0, false});
    auto e = pulse();
    e.to_board = {};
    e.request.initial = {{{0, 0, 0, FdtdSite::Hy}, 2}, {{0, 0, 1, FdtdSite::Hy}, 5},
                         {{0, 0, 1, FdtdSite::Hx}, 7}};
    e.regions = {{{50, 75, 100}, {50, 75, 100}, FdtdQuantity::Kx, 1e9},
                 {{50, 75, 100}, {50, 75, 100}, FdtdQuantity::Ky, 1e9}};
    const auto r = run_fdtd_local(m, e, {});
    const auto phase = std::polar(1.0, -std::numbers::pi * 1e9 * r.run.dt);
    CHECK(r.views[0].units() == "A/m");
    CHECK(std::abs(r.views[0].readings[0].phasor + 3.0 * phase) < 1e-14);
    CHECK(std::abs(r.views[1].readings[0].phasor - 7.0 * phase) < 1e-14);
    m.copper.clear();
    CHECK_THROWS_AS(run_fdtd_local(m, e, {}), std::invalid_argument);
}

TEST_CASE("An empty view has no peak or fabricated Smith point", "[fdtd_checkpoint]") {
    FdtdView empty{};
    CHECK_FALSE(empty.peak());
    CHECK(empty.navigate(0, 'p') == 0);
    CHECK_THROWS_AS(empty.vtk(), std::invalid_argument);
    auto e = pulse();
    e.regions.clear();
    const auto r = run_fdtd_local(grid(), e, {});
    CHECK_FALSE(r.smith(0));
    CHECK(r.views.empty());
    CHECK(r.table().find("Steps 1/1 duration") == 0);
    e.regions = pulse().regions;
    SECTION("Outside mesh") { e.regions[0].last[0] = 550; }
    SECTION("Invalid mode") { e.regions[0].quantity = static_cast<FdtdQuantity>(9); }
    SECTION("Aliased frequency") { e.regions[0].hz = 1e19; }
    CHECK_THROWS_AS(run_fdtd_local(grid(), e, {}), std::invalid_argument);
}

TEST_CASE("File corruption, partial state and changed experiments cannot resume", "[fdtd_checkpoint]") {
    Local disk;
    auto m = grid();
    auto e = pulse();
    e.request.steps = e.request.step_limit = 7;
    FdtdCheckpoint file{disk.file};
    file.cancel = [](auto n) { return n == 3; };
    REQUIRE(run_fdtd_local(m, e, file).cancelled);
    file.action = FdtdAction::resume;
    auto data = disk.read();
    REQUIRE(data.size() > 256);
    SECTION("New version") { data[7] = '2'; }
    SECTION("Unsupported capture") { data[8] = '?'; }
    SECTION("Changed board") { m.x[1] += 1; }
    SECTION("Changed material") { m.layers.push_back({"core", "lab", 0, 200, 3.1, 0}); }
    SECTION("Changed capture") { e.regions[0].hz *= 2; }
    SECTION("Bad checksum") { data[200] ^= 1; }
    SECTION("Truncated") { data.pop_back(); }
    SECTION("Empty file") { data.clear(); }
    SECTION("Missing state with a valid checksum") {
        data.resize(data.size() - 72);
        data += input_sha256(data);
    }
    SECTION("Trailing state with a valid checksum") {
        data.resize(data.size() - 64);
        data += '!';
        data += input_sha256(data);
    }
    SECTION("Read limit") { file.max_bytes = data.size() - 1; }
    disk.write(data);
    CHECK_THROWS_AS(run_fdtd_local(m, e, file), std::invalid_argument);
    CHECK(disk.read() == data);
}

TEST_CASE("A short output budget cannot replace an existing checkpoint", "[fdtd_checkpoint]") {
    Local disk;
    auto e = pulse();
    FdtdCheckpoint file{disk.file};
    const auto m = grid();
    run_fdtd_local(m, e, file);
    const auto original = disk.read();
    file.max_bytes = original.size() - 1;
    e.request.initial[0].value = 1;
    CHECK_THROWS_AS(run_fdtd_local(m, e, file), std::invalid_argument);
    CHECK(disk.read() == original);
    file.max_bytes = original.size();
    file.file /= "no-directory";
    CHECK_THROWS_AS(run_fdtd_local(m, e, file), std::runtime_error);
    CHECK(disk.read() == original);
    file.file = disk.file;
    run_fdtd_local(m, e, file);
    CHECK(disk.read() != original);
}

TEST_CASE("Absorber history resumes between energy checks on every axis", "[fdtd_checkpoint]") {
    Local disk;
    auto m = grid();
    m.x = m.y = m.z = {0, 100, 200, 300, 400, 500, 600, 700};
    FdtdExperiment e;
    auto& q = e.request;
    q.steps = 53;
    q.step_limit = 47;
    q.check_every = 5;
    q.cpml.fill(2);
    q.initial = {{{3, 3, 3, FdtdSite::Ey}, 1}};
    q.probes = {{4, 3, 3, FdtdSite::Hz}};
    e.regions = {{{200, 300, 300}, {400, 500, 300}, FdtdQuantity::Hz, 1e9}};
    FdtdCheckpoint file{disk.file};
    const auto full = run_fdtd_local(m, e, file);
    const auto expected = disk.read();
    REQUIRE(full.reason() == "step limit");
    REQUIRE(full.run.fields == solve_fdtd_cpu(m, q).fields);
    file.cancel = [](auto n) { return n == 23; };
    REQUIRE(run_fdtd_local(m, e, file).reason() == "cancelled");
    file.action = FdtdAction::resume;
    const auto resumed = run_fdtd_local(m, e, file);
    CHECK(resumed.run.fields == full.run.fields);
    CHECK(resumed.run.traces == full.run.traces);
    CHECK(resumed.run.energy.back().step == 47);
    CHECK(resumed.table() == full.table());
    CHECK(disk.read() == expected);
}

TEST_CASE("Debye and RLC decay resumes with identical fields, strip DFT and S11", "[fdtd_checkpoint]") {
    Local disk;
    FieldMesh m;
    m.pass = true;
    m.x = m.y = m.z = {0, 250};
    m.conductors = {"signal", "ground"};
    m.copper = {{0, 0, 0, 0, false}, {0, 0, 1, 1, false}};
    m.layers = {{"core", "lab", 0, 250, 4, 0.06}};
    FdtdExperiment e;
    e.request.steps = e.request.step_limit = 32000;
    e.request.magnetic_symmetry = {true, true, false};
    e.request.probes = {{0, 0, 0, FdtdSite::Ez}};
    e.port = FdtdPort{{0, 0}, {1, 1}, FdtdDirection::positive_x, 0, {0, 1}, 50,
                      {75, 8e-9, 3e-12}, {1.6e9, 2.4e9, FdtdLoss::debye}, {1.6e9, 2e9, 2.4e9}};
    e.regions = {{{0, 0, 125}, {250, 250, 125}, FdtdQuantity::Ez, 2e9}};
    FdtdCheckpoint file{disk.file};
    const auto full = run_fdtd_local(m, e, file);
    const auto expected = disk.read();
    REQUIRE(full.reflection->converged);
    REQUIRE(full.reflection->json() == solve_fdtd_port(m, e.request, *e.port).json());
    REQUIRE(full.smith(1));
    const auto gamma = *full.reflection->bins[1].s11;
    CHECK(full.smith(1)->x == gamma.real());
    CHECK(full.smith(1)->y == gamma.imag());
    CHECK_FALSE(full.smith(3));
    // At 15,000 steps the Gaussian source has ended. The RLC circuit is still discharging.
    file.cancel = [](auto n) { return n == 15000; };
    const auto paused = run_fdtd_local(m, e, file);
    REQUIRE(paused.run.steps * paused.run.dt > 16 / (2 * std::numbers::pi * 0.4e9));
    REQUIRE(paused.run.energy.back().joules > 0);
    REQUIRE(paused.cancelled);
    CHECK_FALSE(paused.smith(1));
    CHECK(paused.table().find("Steps 15000/32000 cancelled") == 0);
    file.action = FdtdAction::reopen;
    CHECK(run_fdtd_local(m, e, file).table() == paused.table());
    file.action = FdtdAction::resume;
    auto stale = m;
    stale.layers.front().loss_tangent += 0.001;
    CHECK_THROWS_AS(run_fdtd_local(stale, e, file), std::invalid_argument);
    const auto resumed = run_fdtd_local(m, e, file);
    REQUIRE_FALSE(resumed.cancelled);
    CHECK(resumed.run.fields == full.run.fields);
    CHECK(resumed.run.traces == full.run.traces);
    CHECK(resumed.table() == full.table());
    CHECK(resumed.reflection->json() == full.reflection->json());
    for (std::size_t i = 0; i < full.reflection->bins.size(); ++i) {
        REQUIRE(resumed.reflection->bins[i].s11);
        CHECK(resumed.reflection->bins[i].s11 == full.reflection->bins[i].s11);
    }
    // Covers signed zero, all field and CPML values, energy history, raw sums and digest.
    CHECK(disk.read() == expected);
}

}  // namespace
