// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#include <catch2/catch_test_macros.hpp>
#include <catch2/matchers/catch_matchers_string.hpp>

#include <chrono>
#include <filesystem>
#include <fstream>
#include <locale>
#include <sstream>
#include <stdexcept>

#include "kr/cli.hpp"
#include "kr/em3d_regime.hpp"
#include "kr/gui_options.hpp"
#include "kr/kicad_pcb.hpp"
#include "strict_json.hpp"

namespace {

using namespace kr;
using Json = detail::JsonValue;

// Synthetic 3 mm RC and buck traces, a 100 mm line and a differential launch.
const KiCadPcb& fixture() {
    static const auto board = read_kicad_pcb(R"((kicad_pcb (version 20260206)
        (general (thickness 1.6))
        (layers (0 "F.Cu" signal) (2 "B.Cu" signal))
        (footprint "Launch" (layer "F.Cu") (at 0 0)
          (property "Reference" "J1")
          (pad "1" smd rect (at 0 0) (size 0.6 0.4) (layers "F.Cu") (net "D+"))
          (pad "2" smd rect (at 0 1) (size 0.6 0.4) (layers "F.Cu") (net "D-")))
        (segment (start 0 0) (end 4 0) (width 0.15) (layer "F.Cu") (net "D+"))
        (segment (start 0 1) (end 5 1) (width 0.15) (layer "F.Cu") (net "D-"))
        (segment (start 0 2) (end 3 2) (width 0.2) (layer "F.Cu") (net "RC"))
        (segment (start 0 3) (end 3 3) (width 0.2) (layer "F.Cu") (net "SW"))
        (segment (start 3 4) (end 0 4) (width 0.2) (layer "B.Cu") (net "RET"))
        (segment (start 0 5) (end 100 5) (width 0.2) (layer "F.Cu") (net "LINE"))
        (arc (start 0 8) (mid 1 7) (end 2 8) (width 0.2) (layer "F.Cu") (net "ARC"))
        (via (at 2 8) (size 0.6) (drill 0.3) (layers "F.Cu" "B.Cu") (net "ARC"))
    ))");
    return board;
}

const std::string audio = R"({"kind":"net","nets":["RC"],"frequency_hz":20000,"rise_ns":5000,
    "effective_er":4,"di_dt_a_ns":-0.0,"reference_continuous":true})";
const std::string buck = R"({"kind":"loop","nets":["SW","RET"],"frequency_hz":500000,"rise_ns":2,
    "effective_er":4,"di_dt_a_ns":2,"loop_area_mm2":3,"reference_continuous":true})";
const std::string launch = R"({"kind":"connector","nets":["D+","D-"],"frequency_hz":1e9,"rise_ns":0.1,
    "effective_er":4,"di_dt_a_ns":0.01,"reference_continuous":true})";

std::string change(std::string input, std::string_view from, std::string_view to) {
    return input.replace(input.find(from), from.size(), to);
}

Json parse(const std::string& data) {
    Json result;
    std::string error;
    const bool ok = detail::StrictJsonParser(data).parse(result, error);
    INFO(data);
    INFO(error);
    REQUIRE(ok);
    return result;
}

auto report(const std::string& request) {
    const auto json = em3d_regime_report(fixture(), request, "json");
    CHECK(json == em3d_regime_report(fixture(), request, "json"));
    return parse(json).obj_val;
}

TEST_CASE("Audio, buck, line and differential launch use four different regimes", "[em3d_regime]") {
    const auto rc = report(audio);
    CHECK(rc.at("regime").str_val == "lumped");
    CHECK(rc.at("bandwidth_hz").num_val == 70000);
    CHECK(rc.at("l_over_lambda").num_val < 0.00001);
    CHECK_FALSE(rc.at("triggers").arr_val.empty());

    const auto loop = report(buck);
    CHECK(loop.at("regime").str_val == "quasi_static");
    CHECK(loop.at("length_mm").num_val == 6);
    CHECK(loop.at("loop_area_mm2").num_val == 3);
    CHECK(loop.at("l_over_lambda").num_val < 0.05);
    CHECK(loop.at("method").str_val.find("coupled SPICE") != std::string::npos);
    CHECK(em3d_regime_report(fixture(), buck).find("di/dt >= 0.1") != std::string::npos);

    const auto line = report(change(change(audio, "RC", "LINE"), "5000", "4"));
    CHECK(line.at("regime").str_val == "pex");
    CHECK(line.at("l_over_lambda").num_val > 0.05);
    CHECK(line.at("triggers").arr_val.at(0).str_val == "l/lambda >= 0.05");

    const auto connector = report(launch);
    CHECK(connector.at("regime").str_val == "full_wave");
    CHECK(connector.at("length_mm").num_val == 5);
    CHECK(connector.at("pad_trace_ratio").num_val == 4);
    CHECK(connector.at("bandwidth_hz").num_val == 3.5e9);
    CHECK(em3d_regime_report(fixture(), launch).find("pad/trace >= 2") != std::string::npos);
}

TEST_CASE("Triage escalates independent physical hazards at the thresholds", "[em3d_regime]") {
    CHECK(report(change(audio, "-0.0", "0.1")).at("regime").str_val == "quasi_static");
    CHECK(report(change(audio, "true", "false")).at("regime").str_val == "quasi_static");
    CHECK(report(change(audio, "}", R"(,"loop_area_mm2":25})")).at("regime").str_val == "quasi_static");
    CHECK(report(change(audio, "20000", "1e8")).at("regime").str_val == "pex");
    const auto edge = change(audio, "5000", "1");
    CHECK(report(change(edge, "true", "false")).at("regime").str_val == "full_wave");
    CHECK(report(change(edge, "RC", "D+")).at("regime").str_val == "full_wave");
    CHECK(report(change(buck, "SW", "LINE")).at("regime").str_val == "full_wave");
    CHECK(report(change(launch, "0.1", "5000")).at("regime").str_val == "full_wave");
    const auto arc = report(change(audio, "RC", "ARC")).at("length_mm").num_val;
    CHECK(arc > 4.74159);
    CHECK(arc < 4.74160);
}

TEST_CASE("Missing physical inputs never give a lumped recommendation", "[em3d_regime]") {
    for (const auto& request : {std::string("{}"), change(buck, "loop_area_mm2", "unused"),
                                change(buck, "di_dt_a_ns", "unused"), change(launch, "rise_ns", "unused"),
                                change(launch, "D+", "RC"), change(launch, "D-", "absent")}) {
        const auto result = report(request);
        CHECK(result.at("regime").str_val == "unknown");
        CHECK_FALSE(result.at("missing").arr_val.empty());
        CHECK(result.at("l_over_lambda").kind == Json::Kind::Null);
    }
    const auto text = em3d_regime_report(fixture(), change(buck, "loop_area_mm2", "unused"));
    CHECK(text.find("missing: loop_area_mm2") != std::string::npos);
    CHECK(text.find("total_seconds: unknown") != std::string::npos);
    auto no_stackup = fixture();
    no_stackup.stackup.board_thickness_um.reset();
    const auto via = em3d_regime_report(no_stackup, change(audio, "RC", "ARC"), "json");
    CHECK(parse(via).obj_val.at("missing").arr_val.at(0).str_val == "board thickness");
}

TEST_CASE("Triage rejects non-string nets and reports a missing connector pad once", "[em3d_regime]") {
    CHECK_THROWS_WITH(em3d_regime_report(fixture(), R"({"nets":[123]})"),
                      "Each entry in nets must be a string.");
    const auto result = report(change(launch, R"("D+","D-")", R"("RC","LINE")"));
    CHECK(result.at("regime").str_val == "unknown");
    const auto& missing = result.at("missing").arr_val;
    REQUIRE(missing.size() == 1);
    CHECK(missing.front().str_val == "connector pad");
}

// Synthetic local records exercise the envelope, not a claim about solver speed.
const std::string sweep = change(launch, "}", R"(,"geometry_steps":[10,20,5],
    "max_seconds":100000,"max_mib":2048,"runs":[
    {"regime":"full_wave","elements":123456,"seconds":1020,"peak_mib":2048},
    {"regime":"full_wave","elements":200000,"seconds":4620,"peak_mib":3100.5},
    {"regime":"lumped","elements":5,"seconds":1,"peak_mib":32},
    {"regime":"full_wave","seconds":1}]})");

TEST_CASE("A thousand serial geometry solves multiply time only and warn on both limits", "[em3d_regime]") {
    const auto budget = report(sweep).at("sweep").obj_val;
    CHECK(budget.at("points").int_val == 1000);
    CHECK(budget.at("matching_runs").int_val == 2);
    CHECK(budget.at("max_seconds").int_val == 100000);
    CHECK(budget.at("max_mib").int_val == 2048);
    CHECK(budget.at("elements").arr_val.at(0).int_val == 123456);
    CHECK(budget.at("elements").arr_val.at(1).int_val == 200000);
    CHECK(budget.at("peak_mib").arr_val.at(0).num_val == 2048);
    CHECK(budget.at("peak_mib").arr_val.at(1).num_val == 3100.5);
    CHECK(budget.at("total_seconds").arr_val.at(0).num_val == 1020000);
    CHECK(budget.at("total_seconds").arr_val.at(1).num_val == 4620000);
    CHECK(budget.at("warnings").arr_val.size() == 3);
    const auto exact = change(change(sweep, "100000", "4620000"), "2048", "3100.5");
    CHECK(report(exact).at("sweep").obj_val.at("warnings").arr_val.empty());
    const auto unknown = report(change(sweep, "rise_ns", "absent")).at("sweep").obj_val;
    CHECK(unknown.at("matching_runs").int_val == 0);
    CHECK(unknown.at("total_seconds").kind == Json::Kind::Null);
    for (const auto* format : {"text", "html", "json"}) {
        const auto output = em3d_regime_report(fixture(), sweep, format);
        CHECK(output.find("Sweep circuit parameters first") != std::string::npos);
        CHECK(output.find("4620000") != std::string::npos);
    }
}

TEST_CASE("JSON keeps decimal points and normalizes signed zero", "[em3d_regime]") {
    struct Comma : std::numpunct<char> {
        char do_decimal_point() const override { return ','; }
    };
    struct RestoreLocale {
        std::locale saved;
        ~RestoreLocale() { std::locale::global(saved); }
    } restore;
    std::locale::global(std::locale(std::locale::classic(), new Comma));
    const auto zeros = change(change(audio, "20000", "-0.0"), "}", R"(,"max_mib":-0.0,"max_seconds":-0.0})");
    const auto result = em3d_regime_report(fixture(), zeros, "json");
    CHECK(result.find(R"("frequency_hz":0,)") != std::string::npos);
    CHECK(result.find(R"("di_dt_a_ns":0,)") != std::string::npos);
    CHECK(result.find(R"("max_mib":0,"max_seconds":0,)") != std::string::npos);
    CHECK(parse(result).obj_val.at("l_over_lambda").num_val > 0);
    CHECK(report(sweep).at("sweep").obj_val.at("peak_mib").arr_val.at(1).num_val == 3100.5);
}

TEST_CASE("Reports escape net names and reject malformed data and overflow", "[em3d_regime]") {
    const auto special = change(audio, "RC", R"(<a&>\"\\)");
    CHECK(report(special).at("nets").arr_val.at(0).str_val == "<a&>\"\\");
    const auto page = em3d_regime_report(fixture(), special, "html");
    CHECK(page.find("&lt;a&amp;&gt;") != std::string::npos);
    CHECK(page.find("<a&>") == std::string::npos);
    for (const auto& bad : {"[]", "{", R"({"kind":"pad"})", R"({"nets":["a","a"]})",
                            R"({"nets":["a\n"]})", R"({"frequency_hz":false})", R"({"rise_ns":0})",
                            R"({"effective_er":0.5})", R"({"geometry_steps":[1.5]})",
                            R"({"geometry_steps":[9007199254740991,2]})"}) {
        CHECK_THROWS_AS(em3d_regime_report(fixture(), bad), std::invalid_argument);
    }
    CHECK_THROWS_AS(report(change(sweep, "1020", "1e308")), std::invalid_argument);
    CHECK_THROWS_AS(em3d_regime_report(fixture(), audio, "pdf"), std::invalid_argument);
}

TEST_CASE("The triage command reads the board and reports request errors", "[em3d_regime]") {
    std::istringstream input(change(audio, "RC", "SENSE"));
    std::ostringstream out, err;
    const std::string path = KR_SOURCE_DIR "/tests/fixtures/native-front.kicad_pcb";
    CHECK(run_sim_triage({"--sim-triage", path, "json"}, input, out, err) == kExitOk);
    CHECK(parse(out.str()).obj_val.at("length_mm").num_val == 2);
    CHECK(err.str().empty());
    CHECK(run_cli({"--sim-triage", "--help"}, out, err) == kExitOk);
    CHECK(out.str().find("geometry_steps") != std::string::npos);
    CHECK(run_cli({"--sim-triage"}, out, err) == kExitUsage);
    CHECK(run_cli({"--sim-triage", path, "--help"}, out, err) == kExitUsage);
    CHECK(run_cli({"--help", "--sim-triage", path}, out, err) == kExitUsage);
    CHECK(run_cli({"--pcb-in", path, "--sim-triage", "--output"}, out, err) == kExitUsage);
    CHECK(err.str().find("Usage") != std::string::npos);
    CHECK(run_sim_triage({"--sim-triage", path}, input, out, err) == kExitError);
    CHECK(err.str().find("unexpected end") != std::string::npos);
    input.setstate(std::ios::badbit);
    CHECK(run_sim_triage({"--sim-triage", path}, input, out, err) == kExitError);
    CHECK(err.str().find("Cannot read triage input") != std::string::npos);
    std::ostringstream usage;
    CHECK(run_cli({"--help"}, usage, err) == kExitOk);
    CHECK(usage.str().find("--sim-triage") != std::string::npos);
}

TEST_CASE("GUI triage uses a board and request file with UTF-8 paths", "[em3d_regime][gui_model]") {
    namespace fs = std::filesystem;
    const auto dir = fs::temp_directory_path() /
                     ("kr-triage-" + std::to_string(std::chrono::steady_clock::now().time_since_epoch().count()));
    REQUIRE(fs::create_directory(dir));
    const auto board = dir / u8"\u677f.kicad_pcb";
    const auto request = dir / u8"\u00e9tude.json";
    fs::copy_file(KR_SOURCE_DIR "/tests/fixtures/native-front.kicad_pcb", board);
    const auto utf8 = [](const fs::path& path) {
        const auto bytes = path.u8string();
        return std::string(bytes.begin(), bytes.end());
    };
    GuiOptionState state;
    state.set_string("sim_triage", utf8(request));
    CHECK(gui_has_validation_errors(gui_validate_state(state)));
    state.set_string("pcb_in", utf8(board));
    CHECK(gui_validate_state(state).empty());
    const auto args = gui_build_cli_args(state);
    REQUIRE(args == std::vector<std::string>{"--pcb-in", utf8(board), "--sim-triage", utf8(request)});
    state.set_bool("version", true);
    CHECK(gui_has_validation_errors(gui_validate_state(state)));

    std::ostringstream out, err;
    CHECK(run_cli(args, out, err) == kExitError);
    CHECK(err.str().find("Cannot open") != std::string::npos);
    std::ofstream(request) << change(audio, "RC", "SENSE");
    CHECK(run_cli(args, out, err) == kExitOk);
    CHECK(out.str().find("Regime: lumped") != std::string::npos);
    std::ostringstream json;
    CHECK(run_cli({"--sim-triage", utf8(request), "--pcb-in", utf8(board), "json"}, json, err) == kExitOk);
    CHECK(parse(json.str()).obj_val.at("regime").str_val == "lumped");
    fs::remove(request);
    fs::remove(board);
    fs::remove(dir);
}

}  // namespace
