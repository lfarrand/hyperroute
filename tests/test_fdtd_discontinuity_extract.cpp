// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#include "kr/fdtd_discontinuity_extract.hpp"
#include "kr/cli.hpp"
#include "kr/dsn_reader.hpp"
#include "strict_json.hpp"

#include <catch2/catch_test_macros.hpp>

#include <catch2/matchers/catch_matchers.hpp>
#include <chrono>
#include <cmath>
#include <fstream>
#include <numbers>
#include <sstream>

namespace {
using namespace kr;
using Complex = std::complex<double>;

std::string stack(double thickness, double er, double loss) {
    std::ostringstream out;
    out.imbue(std::locale::classic());
    out << R"((kicad_pcb (version 20260206) (generator "pcbnew") (generator_version "10.0")
      (layers (0 "F.Cu" signal) (4 "In1.Cu" power) (6 "In2.Cu" signal) (2 "B.Cu" power) (25 "Edge.Cuts" user))
      (setup (stackup (layer "F.Cu" (type "copper") (thickness 0.5)))";
    int i = 0;
    for (auto layer : {"In1.Cu", "In2.Cu", "B.Cu"}) {
        out << "(layer \"dielectric " << ++i << "\" (type core) (material test) (thickness " << thickness
            << ") (epsilon_r " << er << ") (loss_tangent " << loss << "))"
            << "(layer " << layer << " (type copper) (thickness 0.5))";
    }
    out << ")) (net RF) (net GND)";
    return out.str();
}

std::string fill(const std::string& layer, const std::string& points, std::string net = "GND") {
    return "(zone (net " + net + ") (layer " + layer + ") (polygon (pts " + points +
           ")) (filled_polygon (layer " + layer + ") (pts " + points + ")))";
}

enum class Coupon { continuous, split, via };

std::string board(Coupon kind) {
    const bool via = kind == Coupon::via;
    const std::string end = via ? "In2.Cu" : "F.Cu";
    auto data = stack(0.5, 4, 0.06) + R"(
      (gr_rect (start 0 0) (end 6 4) (layer "Edge.Cuts"))
      (footprint "Test:J" (layer "F.Cu") (at 0 0) (property "Reference" "J1")
        (pad "1" smd rect (at 0.5 2) (size 1 2) (layers "F.Cu") (net "RF"))
        (pad "2" smd rect (at 5.5 2) (size 1 2) (layers ")" + end + R"(") (net "RF")))
      (segment (start 1.5 2) (end 3 2) (width 2) (layer "F.Cu") (net "RF"))
      (segment (start 3 2) (end 4.5 2) (width 2) (layer ")" + end + R"(") (net "RF"))
    )";
    const std::string full = "(xy 0 0) (xy 6 0) (xy 6 4) (xy 0 4)";
    if (kind == Coupon::split) {
        data += fill("In1.Cu", "(xy 0 0) (xy 2 0) (xy 2 4) (xy 0 4)");
        data += fill("In1.Cu", "(xy 4 0) (xy 6 0) (xy 6 4) (xy 4 4)");
    } else if (via) {
        // The fill retraces the bridge to the 2 mm square antipad.
        data += fill("In1.Cu", full + " (xy 0 1) (xy 2 1) (xy 2 3) (xy 4 3) (xy 4 1) (xy 2 1) (xy 0 1)");
        data += fill("B.Cu", full);
        data += R"(
          (via (at 3 2) (size 0.9) (drill 0.3) (layers F.Cu In2.Cu) (net RF))
          (via (at 2.75 0.25) (size 0.46) (drill 0.2) (layers In1.Cu B.Cu) (net GND))
          (via (at 2.75 3.75) (size 0.46) (drill 0.2) (layers In1.Cu B.Cu) (net GND)))";
    } else data += fill("In1.Cu", full);
    return data + ")";
}

FdtdRegion region(bool via = false) {
    FdtdRegion r;
    r.mesh.feed = "J1.1";
    r.mesh.refill_source = "Synthetic polygons for the contact test";
    r.mesh.pitch = 500;
    r.mesh.refine = false;
    r.mesh.air = 2375;
    r.mesh.crop = Box{0, 0, 6000, 4000};
    r.bottom_um = 3500;
    r.stackup_confirmed = true;
    FdtdLaunch a{"RF", "F.Cu", "GND", "In1.Cu", FdtdDirection::positive_x, 0, {1000,1500,2000,2500,3000}, 50};
    auto b = a;
    b.plane_um = 6000;
    b.direction = FdtdDirection::negative_x;
    if (via) {
        b.signal_layer = "In2.Cu";
        b.return_layer = "B.Cu";
    }
    r.launches = {a, b};
    return r;
}

FdtdSweep sweep() {
    FdtdSweep s;
    s.hz = {9e9, 10e9, 11e9, 12e9, 15e9};
    s.band = {9e9, 15e9, FdtdLoss::debye};
    s.cpml = 2;
    s.steps = 4000;
    s.pulse_sigma_hz = 2e9;
    s.isolation_floor = 1e-6;
    return s;
}

struct Output {
    std::string base = (std::filesystem::temp_directory_path() /
        ("kr515-" + std::to_string(std::chrono::steady_clock::now().time_since_epoch().count()))).string();
    std::string snp = base + ".s2p", json = base + ".json", dut = base + ".kicad_pcb",
                control = base + "-line.kicad_pcb", spec = base + "-spec.json";
    ~Output() {
        for (const auto& path : {snp, json, dut, control, spec}) {
            std::error_code error;
            std::filesystem::remove(path, error);
        }
    }
};

TEST_CASE("The via and the plane slot increase reflection at 9 and 10 GHz", "[fdtd_extract]") {
    auto s = sweep();
    s.options.backend = FdtdBackend::vulkan;
    s.disable_gpu = true;
    const auto line = extract_fdtd_discontinuity(board(Coupon::continuous), region(), s);
    const auto via = extract_fdtd_discontinuity(board(Coupon::via), region(true), s);
    const auto split = extract_fdtd_discontinuity(board(Coupon::split), region(), s);
    REQUIRE(via.network.bins.size() == s.hz.size());
    for (const auto* result : {&via, &split}) {
        for (std::size_t k = 0; k < s.hz.size(); ++k) {
            const auto& bin = result->network.bins.at(k);
            const auto& ref = line.network.bins.at(k).s;
            CAPTURE(bin.hz, bin.s[0][0], bin.s[1][0], ref[0][0], ref[1][0]);
            CHECK(check_fdtd_scattering(bin).sigma_max <= 1.01);
            CHECK(std::norm(bin.s[0][0]) + std::norm(bin.s[1][0]) <= 1.01);
            if (bin.hz <= 10e9) {
                CHECK(std::abs(bin.s[0][0]) > std::abs(ref[0][0]) + 0.05);
                CHECK(std::abs(bin.s[1][0]) < std::abs(ref[1][0]));
            }
        }
    }
    Output files;
    via.write_snp(files.snp, line);
    const auto bytes = read_file(files.snp), record = read_file(files.json);
    REQUIRE(bytes.starts_with("# Hz S RI R 50\n"));
    const auto repeat = extract_fdtd_discontinuity(board(Coupon::via), region(true), s);
    repeat.write_snp(files.snp, line);
    CHECK(read_file(files.snp) == bytes);
    CHECK(read_file(files.json) == record);
    detail::JsonValue root;
    std::string error;
    REQUIRE(detail::StrictJsonParser(record).parse(root, error));
    const auto& meta = root.obj_val.at("provenance").obj_val;
    const auto& dut = meta.at("dut").obj_val;
    CHECK(dut.at("backend").str_val == "reference");
    CHECK(dut.at("boundary_um").arr_val.at(2).num_val == -2375);
    CHECK(dut.at("launches").arr_val.at(1).obj_val.at("plane_um").num_val == 6000);
    CHECK(dut.at("mesh").obj_val.at("layers").arr_val.size() == 7);
    CHECK(meta.at("comparison").arr_val.size() == s.hz.size());
    CHECK(meta.at("sigma_limit").num_val == 1.01);
    CHECK(root.obj_val.at("bins").arr_val.front().obj_val.at("sigma_max").num_val > 0.9);
    s.options.backend = FdtdBackend::planes;
    const auto simd = extract_fdtd_discontinuity(board(Coupon::via), region(true), s);
    CHECK(simd.provenance.find("CPU planes") != std::string::npos);
    for (std::size_t k = 0; k < s.hz.size(); ++k)
        for (std::size_t i = 0; i < 2; ++i)
            for (std::size_t j = 0; j < 2; ++j)
                CHECK(std::abs(simd.network.bins[k].s[i][j] - via.network.bins[k].s[i][j]) < 1e-10);
}

TEST_CASE("A launch needs both terminals, the stack and free space before CPML", "[fdtd_extract]") {
    const auto input = board(Coupon::continuous);
    auto r = region();
    auto s = sweep();
    auto solve = [&] { return extract_fdtd_discontinuity(input, r, s); };
    r.launches[1].return_net.clear();
    CHECK_THROWS_WITH(solve(), "Missing return terminal");
    r = region();
    r.stackup_confirmed = false;
    CHECK_THROWS_WITH(solve(), "Confirm the board stackup");
    r = region();
    r.launches[0].signal_layer.clear();
    CHECK_THROWS_WITH(solve(), "Missing signal terminal");
    r = region();
    r.bottom_um = 3000;
    CHECK_THROWS_WITH(solve(), "Box does not match stackup thickness");
    r = region();
    r.launches.back().plane_um = 5999;
    CHECK_THROWS_WITH(solve(), "Launch coordinate is off the mesh");
    r = region();
    r.launches.back().return_layer = "B.Cu";
    CHECK_THROWS_WITH(solve(), "Missing or blocked terminal contact");
    r = region();
    r.launches.push_back(r.launches.front());
    CHECK_THROWS_WITH(solve(), "Overlapping port strips");
    r = region();
    s.cpml = 3;
    CHECK_THROWS_WITH(solve(), "Leave air between the absorber and the board");
    s = sweep();
    s.options.backend = FdtdBackend::cuda;
    s.disable_gpu = false;
    CHECK_THROWS_WITH(solve(), "CUDA field kernel unavailable in this build");
}

TEST_CASE("A third terminated launch produces a reciprocal three-port sweep", "[fdtd_extract]") {
    auto r = region();
    auto tap = r.launches.front();
    tap.plane_um = 3000;
    r.launches.push_back(tap);
    auto s = sweep();
    s.options.backend = FdtdBackend::planes;
    const auto result = extract_fdtd_discontinuity(board(Coupon::continuous), r, s);
    REQUIRE(result.network.ports.size() == 3);
    for (const auto& bin : result.network.bins) {
        REQUIRE(bin.s.size() == 3);
        CHECK(check_fdtd_scattering(bin).reciprocity_error < 1e-8);
        CHECK(std::abs(bin.s[2][0]) > bin.isolation_floor);
    }
    Output f;
    const auto path = f.base + ".s3p";
    result.network.write_snp(path, result.provenance);
    CHECK(read_file(path).starts_with("# Hz S RI R 50\n"));
    std::filesystem::remove(path);
    CHECK_THROWS_AS(result.network.write_snp(path, "invalid"), std::invalid_argument);
}

TEST_CASE("A body needs passive magnetic data before the mesh can pass", "[material][native]") {
    auto r = region().mesh;
    r.returns = {"GND"};
    r.bodies.push_back({"J1", "test", {100, 1500, 900, 2500}, -500, 0, 2, {{3}, -1}});
    auto input = board(Coupon::continuous);
    auto m = make_field_mesh(input, r);
    CHECK_FALSE(m.pass);
    CHECK(m.refusal == "Invalid magnetic conductivity");
    r.bodies[0].magnetic.conductivity = 100;
    m = make_field_mesh(input, r);
    REQUIRE(m.pass);
    CHECK(m.to_json().find("Use a magnetic box for J1") != std::string::npos);
}

TEST_CASE("The sweep rejects an invalid broadband fit before it opens a board", "[material][native]") {
    Output f;
    std::ofstream(f.spec) << R"({"loss":"djordjevic_sarkar","hz":[1e8,4e10],"reference_hz":1e9,"poles":9})";
    CHECK_THROWS_WITH(fdtd_extract_files(f.dut, f.spec, f.snp), "Invalid frequency or loss band");
}

TEST_CASE("The offline CLI reads two boards and writes both output files", "[fdtd_extract]") {
    Output f;
    std::ofstream(f.dut) << board(Coupon::split);
    std::ofstream(f.control) << board(Coupon::continuous);
    const std::string box = R"({"stackup_confirmed":true,"box_um":[0,0,0,6000,4000,3500],
        "feed":"J1.1","refill_source":"synthetic","pitch_um":500,"air_um":2375,"refine":false,
        "launches":[{"signal_net":"RF","signal_layer":"F.Cu","return_net":"GND","return_layer":"In1.Cu",
        "direction":"+x","plane_um":0,"strips_um":[1000,1500,2000,2500,3000],"z0":50},
        {"signal_net":"RF","signal_layer":"F.Cu","return_net":"GND","return_layer":"In1.Cu",
        "direction":"-x","plane_um":6000,"strips_um":[1000,1500,2000,2500,3000],"z0":50}]})";
    std::ofstream(f.spec) << R"({"loss":"debye","hz":[9e9,10e9,15e9],"steps":3400,"cpml":2,
        "pulse_sigma_hz":2e9,"isolation_floor":1e-6,"backend":"planes","disable_gpu":true,"straight_board":")"
        << std::filesystem::path(f.control).filename().string() << R"(","dut":)" << box << R"(,"straight":)" << box << '}';
    std::ostringstream out, err;
    CHECK(run_cli({"--fdtd-extract"}, out, err) == kExitUsage);
    const std::vector<std::string> args{"--output", f.snp, "--pcb-in", f.dut, "--fdtd-extract", f.spec};
    const int status = run_cli(args, out, err);
    INFO(err.str());
    REQUIRE(status == kExitOk);
    CHECK(read_file(f.snp).starts_with("# Hz S RI R 50\n"));
    CHECK(read_file(f.json).find("straight_s21_abs") != std::string::npos);
    CHECK(run_cli(args, out, err) == kExitSimulationFailed);
}

// Two otherwise identical 50 ohm coupons. The extra 4 mm has no launch.
// On the stripline, a via fence ties the two return planes together.
FdtdNetwork line_network(bool strip, int mm, FdtdBackend backend) {
    auto r = region();
    r.mesh.crop = Box{0, 0, mm * 1000., 8000};
    r.bottom_um = strip ? 5180 : 3680;
    for (auto& p : r.launches) {
        p.strips_um.clear();
        for (int j = strip ? 4 : 3; j <= (strip ? 12 : 13); ++j) p.strips_um.push_back(500 * j);
        if (strip) {
            p.signal_layer = "In2.Cu";
            p.return_layer = "B.Cu";
        }
    }
    r.launches.back().plane_um = mm * 1000.;
    const auto length = std::to_string(mm);
    std::ostringstream data;
    data.imbue(std::locale::classic());
    data << stack(strip ? 1.06 : 0.56, strip ? 1.2 : 1.1, 0.04)
         << "(gr_rect (start 0 0) (end " << mm << " 8) (layer Edge.Cuts))"
         << "(footprint J (layer F.Cu) (at 0 0) (property Reference J1)";
    for (int i = 0; i < 2; ++i)
        data << "(pad " << i + 1 << " smd rect (at " << (i ? mm - 0.5 : 0.5)
             << " 4) (size 1 " << (strip ? 4 : 5) << ") (layers " << (strip ? "In2.Cu" : "F.Cu") << ") (net RF))";
    data << ')';
    const auto full = "(xy 0 0) (xy " + length + " 0) (xy " + length + " 8) (xy 0 8)";
    data << fill("In1.Cu", full);
    if (strip) {
        data << fill("B.Cu", full)
             << fill("In2.Cu", "(xy 0 2) (xy " + length + " 2) (xy " + length + " 6) (xy 0 6)", "RF");
        for (int x = 0; x < mm; x += 4)
            for (double dx : {0.75, 3.25})
                for (double y : {0.25, 7.75})
                    data << "(via (at " << x + dx << ' ' << y
                         << ") (size 0.46) (drill 0.2) (layers In1.Cu B.Cu) (net GND))";
    } else {
        data << "(segment (start 3 4) (end " << mm - 3 << " 4) (width 5) (layer F.Cu) (net RF))";
    }
    data << ')';
    auto s = sweep();
    s.options.backend = backend;
    s.disable_gpu = backend != FdtdBackend::vulkan;
    s.hz = {6e9, 7e9, 8e9, 9e9, 10e9};
    s.band = {6e9, 10e9, FdtdLoss::debye};
    s.pulse_sigma_hz = 1.3e9;
    s.steps = strip ? 5500 : 4500;
    return extract_fdtd_discontinuity(data.str(), r, s).network;
}

struct Chain {
    Complex a, b, c, d;
};

Chain chain(const FdtdMatrix& s) {
    const auto r = s[0][0], q = s[1][1], t = 2. * s[1][0], product = s[1][0] * s[0][1];
    return {((1. + r) * (1. - q) + product) / t, ((1. + r) * (1. + q) - product) / t,
            ((1. - r) * (1. - q) - product) / t, ((1. - r) * (1. + q) + product) / t};
}

void check_lines(FdtdBackend backend) {
    for (const bool strip : {false, true}) {
        const auto short_line = line_network(strip, 8, backend);
        const auto long_line = line_network(strip, 12, backend);
        // Wide microstrip and symmetric stripline approximations for zero-thickness sheets.
        const double u = 5 / 1.06;
        const double er = strip ? 1.2 : 1.05 + 0.05 / std::sqrt(1 + 12 / u);
        const double z0 = std::numbers::pi / std::sqrt(er) *
            (strip ? 30 / (4 / 3.12 + 0.441) : 120 / (u + 1.393 + 0.667 * std::log(u + 1.444)));
        const double delay = 0.004 * std::sqrt(er) / 299792458;
        REQUIRE(std::abs(z0 - 50) < 0.5);
        for (std::size_t k = 0; k < short_line.bins.size(); ++k) {
            // Trace of Tlong * inverse(Tshort) cancels both launches. B/C
            // estimates impedance at the near launch. No fit or offset.
            const auto x = chain(short_line.bins[k].s), y = chain(long_line.bins[k].s);
            const auto trace = y.a*x.d - y.b*x.c - y.c*x.b + y.d*x.a;
            const auto z = 50. * std::sqrt((y.b*x.a - y.a*x.b) / (y.c*x.d - y.d*x.c));
            const double hz = short_line.bins[k].hz;
            const double dt = std::abs(std::acosh(trace / 2.).imag()) / (2 * std::numbers::pi * hz);
            CAPTURE(strip, hz, z, z0, dt, delay);
            CHECK(std::abs(z.real() / z0 - 1) < 0.05);
            CHECK(std::abs(dt / delay - 1) < 0.05);
        }
    }
}

TEST_CASE("Two line lengths check microstrip and stripline impedance and delay", "[fdtd_extract]") {
    check_lines(FdtdBackend::planes);
}

TEST_CASE("Vulkan must match CPU magnitudes on all four coupons", "[.][fdtd_extract_vulkan]") {
    check_lines(FdtdBackend::vulkan);
    auto s = sweep();
    s.options.backend = FdtdBackend::vulkan;
    s.disable_gpu = false;
    for (const auto kind : {Coupon::via, Coupon::split}) {
        const auto result = extract_fdtd_discontinuity(board(kind), region(kind == Coupon::via), s);
        CHECK(result.provenance.find("cpu_max_error_db") != std::string::npos);
    }
}
}  // namespace
