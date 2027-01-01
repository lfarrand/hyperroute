// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#include "kr/thermal_bci_rom_fmu_idf.hpp"
#include "kr/thermal_dc.hpp"
#include "../src/strict_json.hpp"

#include <catch2/catch_approx.hpp>
#include <catch2/catch_test_macros.hpp>
#include <algorithm>
#include <cmath>
#include "test_environment.hpp"
#include <filesystem>
#include <fstream>
#include <numeric>
#include <iomanip>
#include <sstream>

namespace {
using namespace kr::thermal_exchange;

// The offline FMI check collects these files from a private directory.
void fixture(const char *name, const std::string &bytes) {
    if (auto directory = krtest::environment("KR_THERMAL_FIXTURES")) {
        std::ofstream output(std::filesystem::path(*directory) / name, std::ios::binary);
        REQUIRE(output << bytes);
    }
}

kr::ThermalDcBoard laminate() {
    kr::ThermalDcBoard b;
    b.domain_um = {0, 0, 8000, 4000};
    b.stackup = kr::ThermalDcStackup::make_uniform(2, 35, 1100);
    b.pours.push_back({"VCC", 0, {{0, 0}, {8000, 0}, {8000, 4000}, {0, 4000}}, {}, "plane"});
    b.tracks.push_back({"GND", 1, {0, 2000}, {8000, 2000}, 1000, "strip"});
    b.heat_sources.push_back({"U1", 0, {1000, 1000, 3000, 3000}, .04});
    b.heat_sources.push_back({"U2", 1, {5500, 1500, 6500, 2500}, .01});
    return b;
}

TEST_CASE("One board projection covers all films and ambients on the 3D grid", "[item901][rom]") {
    auto b = laminate();
    kr::ThermalDcOptions opt;
    opt.cell_size_um = 1000;
    Vector joule(64);
    for (size_t i = 0; i < 32; ++i)
        joule[i] = .0001 * (1 + i % 8);
    const auto model = extract_board(b, opt, joule);
    const auto rom = Rom::reduce(model.network);
    REQUIRE(model.network.nodes.size() == 128);
    REQUIRE(rom.capacity().size() <= 64);
    REQUIRE(model.copper_nodes.size() == 64);
    CHECK(std::accumulate(rom.area().begin(), rom.area().end(), 0.) == Catch::Approx(64e-6));
    CHECK(std::accumulate(rom.power().begin(), rom.power().end(), 0.) == Catch::Approx(.0644));
    double worst = 0;
    for (double ambient : {-10., 25., 70.}) {
        b.materials.ambient_c = ambient;
        for (int h = 5; h <= 100; ++h) {
            b.materials.film_coeff_w_m2k = h;
            const auto full = kr::solve_thermal_steady(b, opt, &joule);
            CAPTURE(ambient, h, full.error);
            REQUIRE(full.ok);
            const auto projected = rom.expand(rom.steady(h, ambient));
            for (size_t i = 0; i < full.cell_temp_c.size(); ++i) {
                const double rise = full.cell_temp_c[i] - ambient;
                REQUIRE(rise > 0);
                const double delta = projected.at(model.copper_nodes[i]) - full.cell_temp_c[i];
                worst = std::max(worst, std::abs(delta) / rise);
            }
        }
    }
    CHECK(worst < .015);
    std::ostringstream report;
    report << std::setprecision(17) << worst << '\n';
    fixture("automatic-error.txt", report.str());
    std::ostringstream reference;
    reference << std::setprecision(17);
    const Rom full_network(model.network);
    Vector state(model.network.nodes.size(), 23);
    Vector reduced(rom.capacity().size(), 23);
    for (int i = 0; i < 20; ++i) {
        double load = i < 10 ? 4.5 : 0;
        state = full_network.step(state, .125, 25, 23, load);
        reduced = rom.step(reduced, .125, 25, 23, load);
        CHECK(reduced.front() == Catch::Approx(state.front()).margin(1e-9));
        reference << state.front() << '\n';
    }
    fixture("board.txt", reference.str());
    fixture("board2.fmu", package(rom, Fmi::two, .125, 25, 23).archive);
    fixture("board3.fmu", package(rom, Fmi::three, .125, 25, 23).archive);
    CHECK_THROWS(extract_board(b, opt, {}));
    CHECK_THROWS(extract_board(b, opt, joule, -1));
    b.heat_sources.front().power_w = -1;
    CHECK_THROWS(extract_board(b, opt, joule));
    b.fixed_temps.emplace_back();
    CHECK_THROWS(extract_board(b, opt, joule));
    CHECK_THROWS(extract_board({}, opt, joule));
    CHECK_THROWS(Rom::reduce({{{1, 1, 1}}, {{0, 5, 1}}}));
    CHECK_THROWS(Rom::reduce({}));
}

TEST_CASE("An asymmetric board load tests the error of a specified partition", "[item901][rom]") {
    auto b = laminate();
    kr::ThermalDcOptions opt;
    opt.cell_size_um = 1000;
    Vector joule(64);
    joule[6] = .002;
    const auto model = extract_board(b, opt, joule);
    // Pair cells across the horizontal centre line on each of the four sheets.
    std::vector<size_t> groups;
    for (size_t i = 0; i < model.network.nodes.size(); ++i) {
        const size_t row = (i / 8) % 4;
        groups.push_back((i / 32) * 16 + std::min(row, 3 - row) * 8 + i % 8);
    }
    const Rom rom(model.network, groups);
    REQUIRE(rom.capacity().size() == 64);
    double worst = 0;
    for (int h = 5; h <= 100; ++h) {
        b.materials.ambient_c = h % 2 ? 5 : 45;
        b.materials.film_coeff_w_m2k = h;
        const auto full = kr::solve_thermal_steady(b, opt, &joule);
        REQUIRE(full.ok);
        const auto projected = rom.expand(rom.steady(h, b.materials.ambient_c));
        for (size_t i = 0; i < full.cell_temp_c.size(); ++i) {
            const double rise = full.cell_temp_c[i] - b.materials.ambient_c;
            const double delta = projected[model.copper_nodes[i]] - full.cell_temp_c[i];
            worst = std::max(worst, std::abs(delta) / rise);
        }
    }
    CHECK(worst > 0);
    CHECK(worst < .015);
    std::ostringstream report;
    report << std::setprecision(17) << worst << '\n';
    fixture("partition-error.txt", report.str());
}

TEST_CASE("Native copper, dielectric and DC losses reach each spatial file", "[item901][spatial]") {
    auto b = laminate();
    for (bool sink : {false, true}) {
        auto &pad = b.pads.emplace_back();
        pad.net = "VCC";
        pad.ref = sink ? "J2" : "J1";
        pad.pin = "1";
        pad.layer = 0;
        double x = sink ? 7000 : 0;
        pad.shape_um = kr::Shape::rect(x, 0, x + 1000, 4000);
        pad.center_um = {x + 500, 2000};
        b.pad_currents.push_back({"VCC", pad.ref, pad.pin, sink ? -2. : 2., std::nullopt});
    }
    kr::ThermalDcOptions opt;
    opt.cell_size_um = 1000;
    const auto dc = kr::solve_dc_net(b, "VCC", opt);
    CAPTURE(dc.error);
    REQUIRE(dc.ok);
    REQUIRE(dc.total_joule_w > 0);
    auto model = extract_board(b, opt, dc.cell_joule_w);
    const auto out = rasterize(model.grid);
    REQUIRE(out.cells.size() == 96);
    CHECK(out.cells[0].fraction == 1);
    CHECK(out.cells[32].fraction == 0);
    CHECK(out.cells[32].k_z == Catch::Approx(.29));
    CHECK(out.cells[72].fraction == Catch::Approx(.5));
    double input = std::accumulate(dc.cell_joule_w.begin(), dc.cell_joule_w.end(), 0.);
    CHECK(input == Catch::Approx(dc.total_joule_w));
    kr::detail::JsonValue json;
    std::string error;
    REQUIRE(kr::detail::StrictJsonParser(out.json).parse(json, error));
    auto &layers = json.obj_val.at("layers").arr_val;
    REQUIRE(layers.size() == 3);
    auto offset = out.vtk.find("LOOKUP_TABLE default\n", out.vtk.find("SCALARS joule_w"));
    REQUIRE(offset != std::string::npos);
    std::istringstream vtk(out.vtk.substr(out.vtk.find('\n', offset) + 1));
    size_t at = 0;
    double mapped = 0, parts = 0;
    for (size_t i = 0; i < out.cells.size(); ++i) {
        auto &cell = layers.at(i / 32).obj_val.at("cells").arr_val.at(i % 32).obj_val;
        double watts = cell.at("joule_w").num_val;
        CHECK(watts == out.cells[i].joule_w);
        mapped += watts;
        parts += cell.at("component_w").num_val;
        double value;
        REQUIRE(vtk >> value);
        CHECK(value == watts);
        at = out.ecxml.find(" joule_w=\"", at);
        REQUIRE(at != std::string::npos);
        at += 10;
        CHECK(std::stod(out.ecxml.substr(at, out.ecxml.find('"', at) - at)) == watts);
    }
    CHECK(mapped == input);
    CHECK(parts == Catch::Approx(.05));
    fixture("grid.json", out.json);
    fixture("grid.vtk", out.vtk);
    fixture("grid.ecxml", out.ecxml);
    model.grid.layers.front().samples.clear();
    model.grid.layers.back().samples.pop_back();
    CHECK_THROWS(rasterize(model.grid));
}

TEST_CASE("Rectangle power totals close separately at full precision", "[item901][spatial]") {
    Grid grid{17,
              9,
              .001,
              .001,
              {{.000035,
                {{0, 0, .0085, .009}},
                {{{.0001, .0001, .0162, .0081}, 1.7, 0}, {{.001, 0, .0067, .0045}, .6, 1e6}}}}};
    auto out = rasterize(grid);
    double joule = 0, parts = 0;
    for (auto c : out.cells) {
        joule += c.joule_w;
        parts += c.component_w;
    }
    CHECK(joule == 1.7 + .6);
    CHECK(parts == 1e6);
    CHECK(out.cells[8].fraction == Catch::Approx(.5));
    auto b = laminate();
    b.stackup = kr::ThermalDcStackup::make_uniform(1);
    b.stackup.single_layer_substrate_um = 1200;
    b.heat_sources.clear();
    b.tracks.clear();
    kr::ThermalDcOptions opt;
    opt.cell_size_um = 1000;
    auto model = extract_board(b, opt, Vector(32));
    CHECK(model.grid.layers.size() == 2);
    CHECK(model.network.nodes.front().capacity_j_k == Catch::Approx(1e-6 * (35e-6 * 3.45e6 + .0012 * 1.8e6)));
}

TEST_CASE("Fixed-step FMU fixtures expose current, enable and channel count", "[item901][fmi]") {
    const Rom rom(Network{{{2, .01, 1}}, {}});
    for (auto format : {Fmi::two, Fmi::three}) {
        const auto fm = package(rom, format, .01, 50, 23);
        CHECK(fm.archive == package(rom, format, .01, 50, 23).archive);
        CHECK(fm.source.find("socket") == std::string::npos);
        CHECK(fm.source.find("http") == std::string::npos);
        fixture(format == Fmi::two ? "thermal2.fmu" : "thermal3.fmu", fm.archive);
    }
}
TEST_CASE("IDF retains each board loop and reports each unsupported record", "[item901][idf]") {
    Exchange source;
    auto &b = source.board;
    b.name = "Control board";
    b.thickness = 1.6;
    Loop outer{{0, 0}, {50, 0}, {50, 30}, {0, 30}, {0, 0}};
    b.contours = {outer, {{5, 5}, {5, 7}, {9, 7, -180}, {9, 5}, {5, 5, -180}}, {{24, 15}, {26, 15, -360}}};
    b.keepouts.push_back({"BOTTOM", 3.25, outer});
    b.holes.push_back({2, 12, 12});
    b.components.push_back({"Case", "Part", 2, outer});
    b.placements.push_back({"Case", "Part", "U1", 22, 16, .5, 45, "TOP", "PLACED"});
    auto files = write_idf(source);
    fixture("board.emn", files.emn);
    fixture("board.emp", files.emp);
    auto exact = read_idf(files.emn, files.emp);
    CHECK(exact.losses.empty());
    CHECK(write_idf(exact).emn == files.emn);
    CHECK(write_idf(exact).emp == files.emp);
    files.emn.replace(files.emn.find("Thermal"), 7, "Vendor");
    files.emn.replace(files.emn.find("ECAD"), 4, "MCAD");
    files.emn.insert(files.emn.find(".PLACEMENT") + 10, " EXTRA");
    files.emn += ".ROUTE_KEEPOUT MCAD\nALL\n0 1 2 0\n.END_ROUTE_KEEPOUT\n";
    files.emp.insert(files.emp.find(".END_ELECTRICAL"), "PROP\tkey value\nPROP x y\n");
    auto parsed = read_idf(files.emn, files.emp);
    REQUIRE(parsed.losses.size() == 6);
    CHECK(parsed.losses[0].find("Vendor") != std::string::npos);
    CHECK(parsed.losses[1].find("MCAD") != std::string::npos);
    CHECK(parsed.losses[2].find("EXTRA") != std::string::npos);
    CHECK(parsed.losses[3].find("0 1 2 0") != std::string::npos);
    CHECK(parsed.losses[4].find("key value") != std::string::npos);
    CHECK(parsed.losses[5].find("x y") != std::string::npos);
    auto out = write_idf(parsed);
    CHECK(out.losses == parsed.losses);
    const auto back = read_idf(out.emn, out.emp).board;
    REQUIRE(back.contours.size() == 3);
    CHECK(back.contours[1][2].angle == -180);
    CHECK(back.contours[2][1].angle == -360);
    CHECK(back.keepouts.at(0).height == 3.25);
    CHECK(back.placements.at(0).rotation == 45);
    CHECK(back.components.at(0).height == 2);
    auto bad = files.emn;
    bad.erase(bad.find("2 26 15 -360"), 12);
    CHECK_THROWS(read_idf(bad, files.emp));
    b.placements[0].status = "PLACED\n.END_PLACEMENT";
    CHECK_THROWS(write_idf(source));
    b.placements.clear();
    b.contours[1].pop_back();
    CHECK_THROWS(write_idf(source));
}
} // namespace
