// Copyright (C) 2027 Lee Farrand
#include "kr/em3d_waveport.hpp"
#include "strict_json.hpp"
#include <catch2/catch_test_macros.hpp>
#include <cmath>
#include <numbers>
#include <stdexcept>

namespace {
using namespace kr::waveport;

kr::detail::JsonValue parse(const std::string &text) {
    kr::detail::JsonValue result;
    std::string error;
    REQUIRE(kr::detail::StrictJsonParser(text).parse(result, error));
    return result;
}

TEST_CASE("Clip a port on each axis and keep one active mode per face", "[929][em3d_waveport]") {
    for (int k = 0; k < 3; ++k) {
        Aperture p{{{0, 0, 0}, {6000, 6000, 6000}}, {2500, 2500, 2500}, k, 0, 0, 1000, 1000, 7, 2, 3};
        p.center[k] = 6000;
        auto face = clip(p, 2, 225000);
        auto job = parse(face.palace_json).obj_val;
        auto solver = job.at("Solver").obj_val.at("BoundaryMode").obj_val;
        CHECK(solver.at("N").int_val == 2);
        CHECK(solver.at("Attributes").arr_val.at(0).int_val == 7);
        auto ports = job.at("Boundaries").obj_val.at("WavePort").arr_val;
        CHECK(ports.at(0).obj_val.at("Active").bool_val);
        CHECK_FALSE(ports.at(1).obj_val.at("Active").bool_val);
        CHECK(std::abs(ports.at(1).obj_val.at("Offset").num_val - .225) < 1e-14);
        CHECK(job.at("voltage_path_nm").arr_val.at(1).arr_val.at((k + 2) % 3).int_val == 1500);
        CHECK_THROWS_AS(clip(p, 1, -1), std::invalid_argument);
        p.attribute = p.ground;
        CHECK_THROWS_AS(clip(p), std::invalid_argument);
        p.attribute = 7;
        --p.center[(k + 1) % 3];
        CHECK_THROWS_AS(clip(p), std::invalid_argument);
    }
}

TEST_CASE("Two lossy line lengths give the same load at a complex reference", "[929][em3d_waveport]") {
    Complex load{47, 19}, reference{62, -11}, zc{53, -2};
    auto reflect = [&](Complex z) { return (z - std::conj(reference)) / (z + reference); };
    for (double f : {1e9, 3e9, 12e9}) {
        for (double length : {.012, .039}) {
            Fixture x{{1.3 * std::sqrt(f / 1e9), 2 * std::numbers::pi * f / 1.7e8},
                      length,
                      {1., 3.},
                      {.001, .004},
                      zc};
            auto far = x.series_ohm + 1. / (1. / load + x.shunt_siemens);
            auto rho = (far - zc) / (far + zc) * std::exp(-2. * length * x.gamma_per_m);
            auto near = zc * (1. + rho) / (1. - rho);
            auto result = deembed({{reflect(near)}}, References{reference}, {x});
            CHECK(std::abs(result[0][0] - reflect(load)) < 1e-12);
        }
    }
    Fixture high_loss{{12., 2.}, 1.};
    auto small = .6 * std::exp(-2. * high_loss.gamma_per_m);
    CHECK(std::abs(deembed({{small}}, 50, {high_loss})[0][0] - .6) < 1e-12);
    Fixture line{{1., 0.}, .1};
    CHECK_THROWS_AS(deembed({{.45, .45}, {.45, .45}}, 50, {line, line}), std::invalid_argument);
    line.line_ohm = 1e12;
    CHECK_THROWS_AS(deembed({{0.}}, 50, {line}), std::invalid_argument);
    CHECK_THROWS_AS(convert({{1.1}}, {{1.}}, Basis::terminal), std::invalid_argument);
}

TEST_CASE("Complex power waves preserve an open circuit and a coupled pair", "[929][em3d_waveport]") {
    Matrix map{{1., .5, 0.}, {1., -.5, 0.}, {0., 0., Complex(0., 1.)}};
    Matrix s{{.2, 0., 0.}, {0., .8, 0.}, {0., 0., 1.}};
    References modal{25., 100., 50.}, real(3, 50.), complex{{45, 6}, {51, -9}, {80, 3}};
    auto terminals = convert(s, map, Basis::terminal, modal, complex);
    auto match = renormalize(terminals, complex, real);
    CHECK(std::abs(match[0][0] - .5) <= 1e-9);
    CHECK(std::abs(match[0][1] + .3) <= 1e-9);
    CHECK(std::abs(match[2][2] - 1.) <= 1e-12);
    auto original = convert(terminals, map, Basis::modal, modal, complex);
    auto roundtrip = renormalize(match, real, complex);
    CHECK(passive(terminals));
    CHECK(passive(roundtrip));
    for (int i = 0; i < 3; ++i)
        for (int j = 0; j < 3; ++j) {
            CHECK(std::abs(original[i][j] - s[i][j]) <= 1e-9);
            CHECK(std::abs(roundtrip[i][j] - terminals[i][j]) <= 1e-12);
        }
}

TEST_CASE("Only Touchstone uses the common real reference", "[929][em3d_waveport]") {
    std::vector<Sample> data{{1e9, {{0., .25}, {.5, 0.}}, {{50., 7.}, {60., -8.}}},
                             {2e9, {{0., .25}, {.5, 0.}}, {50., 50.}}};
    std::vector<Channel> modes{{1, 1}, {1, 2}}, terms{{1, 0}, {2, 0}};
    auto files = write(data, 50, Basis::modal, modes);
    auto report = parse(files.json).obj_val;
    CHECK(report.at("basis").str_val == "Driven Modal");
    CHECK(report.at("channels").arr_val.at(1).obj_val.at("mode").int_val == 2);
    auto sample = report.at("samples").arr_val.at(0).obj_val;
    CHECK(sample.at("reference_ohm").arr_val.at(1).arr_val.at(1).num_val == -8.);
    CHECK(sample.at("s").arr_val.at(1).arr_val.at(0).arr_val.at(0).num_val == .5);
    CHECK(files.touchstone.find("! 2 port 1 mode 2") != std::string::npos);
    auto real = renormalize(data[0].s, data[0].reference_ohm, {50., 50.});
    auto ts = write({{1e9, real}}, 50, Basis::modal).touchstone;
    CHECK(files.touchstone.find(ts.substr(ts.find("# Hz"))) != std::string::npos);
    auto terminal = write(data, 50, Basis::terminal, terms);
    CHECK(terminal.touchstone.find("! 2 terminal 2") != std::string::npos);
    CHECK(terminal.json.find("Driven Terminal") != std::string::npos);
    CHECK(terminal.json.find("\"mode\"") == std::string::npos);
    CHECK_THROWS_AS(write(data, 50, Basis::terminal, modes), std::invalid_argument);
    CHECK_THROWS_AS(write(data, 50, Basis::modal, terms), std::invalid_argument);
    CHECK_THROWS_AS(write(data, 50, Basis::modal, {{1, 1}, {1, 1}}), std::invalid_argument);
    CHECK_THROWS_AS(write(data, 50, Basis::modal, {}), std::invalid_argument);
}

TEST_CASE("Read a complete Palace sweep in the same channel order", "[929][em3d_waveport]") {
    const std::string report = R"({"schema":"kr.em3d.waveport","schema_version":1,"status":"pass",
        "basis":"Driven Modal","samples":[
        {"hz":1000,"channels":[{"port":7,"mode":1,"impedance_ohm":[50,2],"gamma_per_m":[1,5]}],
         "s":[[[0.4,0.2]]]},
        {"hz":2000,"channels":[{"port":7,"mode":1,"impedance_ohm":[51,3],"gamma_per_m":[1,10]}],
         "s":[[[0.3,0.2]]]}]})";
    auto sweep = read_palace(report);
    REQUIRE(sweep.samples.size() == 2);
    CHECK(sweep.gamma_per_m[1][0] == Complex(1, 10));
    CHECK(sweep.samples[1].reference_ohm[0] == Complex(51, 3));
    CHECK(write(sweep.samples, 50, Basis::modal, sweep.channels).extension == ".s1p");
    auto invalid = [&](std::string key, std::string replacement) {
        auto text = report;
        text.replace(text.rfind(key), key.size(), replacement);
        CHECK_THROWS_AS(read_palace(text), std::invalid_argument);
    };
    invalid("Modal", "Terminal");
    invalid("pass", "unresolved");
    invalid("2000", "1000");
    invalid("\"mode\":1", "\"mode\":2");
    invalid("0.3", "1.1");
    invalid("[51,3]", "[51]");
    invalid("gamma_per_m", "other");
    invalid("51", "false");
    invalid("7", "0");
    invalid("}", "");
}
} // namespace
