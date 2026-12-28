// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#include <catch2/catch_approx.hpp>
#include <catch2/catch_test_macros.hpp>
#include <catch2/matchers/catch_matchers_string.hpp>

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>
#include <filesystem>
#include <fstream>
#include <limits>
#include <sstream>
#include <string>
#include <vector>

#include "dc_cases.hpp"
#include "kr/audit_report.hpp"
#include "kr/cli.hpp"
#include "kr/kicad_pcb.hpp"
#include "kr/via_current.hpp"
#include "strict_json.hpp"

using Catch::Approx;
using Catch::Matchers::ContainsSubstring;
using namespace kr;

namespace {

constexpr double kTestPi = 3.14159265358979323846;
constexpr double kSigma20 = 5.80e7;

CopperPour plane(int layer, double width_um, double height_um) {
    return {"PWR", layer, {{0, 0}, {width_um, 0}, {width_um, height_um}, {0, height_um}}, {},
            "plane" + std::to_string(layer)};
}

CopperPad cell_pad(const std::string& ref, int layer, Vec2 center, double size_um) {
    CopperPad p;
    p.net = "PWR";
    p.ref = ref;
    p.pin = "1";
    p.layer = layer;
    p.center_um = center;
    p.shape_um = Shape::rect(center.x - size_um / 2, center.y - size_um / 2,
                             center.x + size_um / 2, center.y + size_um / 2);
    return p;
}

CopperVia via_at(double x, double y, const std::string& id, int top = 0, int bottom = 1) {
    CopperVia v;
    v.net = "PWR";
    v.pos_um = {x, y};
    v.drill_um = 300;
    v.diameter_um = 400;
    v.top_layer = top;
    v.bot_layer = bottom;
    v.id = id;
    return v;
}

// Two planes, one cell high, at 20 C. The copper conductivity is then exactly kSigma20.
ThermalDcBoard two_planes(double current_a) {
    ThermalDcBoard b;
    b.domain_um = {0, 0, 5000, 500};
    b.stackup = ThermalDcStackup::make_uniform(2, 35, 1600);
    b.materials.ambient_c = 20;
    b.pours = {plane(0, 5000, 500), plane(1, 5000, 500)};
    b.pads = {cell_pad("J1", 0, {250, 250}, 500), cell_pad("U1", 1, {250, 250}, 500)};
    b.pad_currents = {{"PWR", "J1", "1", current_a, {}}, {"PWR", "U1", "1", -current_a, {}}};
    return b;
}

ThermalDcOptions half_mm_grid() {
    ThermalDcOptions opt;
    opt.cell_size_um = 500;
    return opt;
}

double hand_limit_a(double drill_um, double plating_um, double rise_c) {
    const double area_mil2 = kTestPi * drill_um * plating_um / (25.4 * 25.4);
    return 0.0470 * 0.85 * std::pow(rise_c, 0.44) * std::pow(area_mil2, 0.63);
}

struct TempFolder {
    std::filesystem::path dir;
    TempFolder() {
        dir = std::filesystem::temp_directory_path() /
              ("kr_via_current_" + std::to_string(reinterpret_cast<std::uintptr_t>(this)));
        std::filesystem::create_directories(dir);
    }
    ~TempFolder() {
        std::error_code ec;
        std::filesystem::remove_all(dir, ec);
    }
    std::string path(const std::string& name) const { return (dir / name).string(); }
    std::string write(const std::string& name, const std::string& text) const {
        std::ofstream file(dir / name, std::ios::binary);
        file << text;
        return path(name);
    }
    std::string read(const std::string& name) const {
        std::ifstream file(dir / name, std::ios::binary);
        std::ostringstream text;
        text << file.rdbuf();
        return text.str();
    }
};

// Each net goes down one via, along the bottom layer and up a second via.
const char* const kViaBoard = R"((kicad_pcb (version 20241229) (generator "hyperroute_test")
  (general (thickness 1.6))
  (layers (0 "F.Cu" signal) (31 "B.Cu" signal) (44 "Edge.Cuts" user))
  (setup (stackup
    (layer "F.Cu" (type "copper") (thickness 0.035))
    (layer "dielectric 1" (type "core") (thickness 1.53) (epsilon_r 4.5))
    (layer "B.Cu" (type "copper") (thickness 0.035))))
  (net 0 "") (net 1 "1V2") (net 2 "GND")
  (gr_rect (start 0 0) (end 20 10) (layer "Edge.Cuts"))
  (footprint "Test:Conn" (layer "F.Cu") (at 2 3) (property "Reference" "J1")
    (pad "1" smd rect (at 0 0) (size 1 1) (layers "F.Cu") (net 1 "1V2"))
    (pad "2" smd rect (at 0 4) (size 1 1) (layers "F.Cu") (net 2 "GND")))
  (footprint "Test:Load" (layer "F.Cu") (at 16 3) (property "Reference" "U1")
    (pad "1" smd rect (at 0 0) (size 1 1) (layers "F.Cu") (net 1 "1V2"))
    (pad "2" smd rect (at 0 4) (size 1 1) (layers "F.Cu") (net 2 "GND")))
  (segment (start 2 3) (end 6 3) (width 2) (layer "F.Cu") (net 1))
  (segment (start 6 3) (end 12 3) (width 2) (layer "B.Cu") (net 1))
  (segment (start 12 3) (end 16 3) (width 2) (layer "F.Cu") (net 1))
  (via (at 6 3) (size 0.6) (drill 0.3) (layers "F.Cu" "B.Cu") (net 1) (uuid "supply<down>"))
  (via (at 12 3) (size 0.6) (drill 0.3) (layers "F.Cu" "B.Cu") (net 1) (uuid "supply-up"))
  (segment (start 2 7) (end 6 7) (width 2) (layer "F.Cu") (net 2))
  (segment (start 6 7) (end 12 7) (width 2) (layer "B.Cu") (net 2))
  (segment (start 12 7) (end 16 7) (width 2) (layer "F.Cu") (net 2))
  (via (at 6 7) (size 0.6) (drill 0.3) (layers "F.Cu" "B.Cu") (net 2) (uuid "return-up"))
  (via (at 12 7) (size 0.6) (drill 0.3) (layers "F.Cu" "B.Cu") (net 2) (uuid "return-down"))
)
)";

detail::JsonValue parse_json(const std::string& text) {
    detail::JsonValue root;
    std::string error;
    const bool ok = detail::StrictJsonParser(text).parse(root, error);
    INFO(error);
    REQUIRE(ok);
    return root;
}

}  // namespace

TEST_CASE("One via between two planes carries the known current", "[via-current][item306]") {
    auto board = two_planes(2.0);
    board.vias = {via_at(2250, 250, "V1")};
    const auto dc = solve_dc_net(board, "PWR", half_mm_grid());
    INFO(dc.error);
    REQUIRE(dc.ok);
    REQUIRE(dc.vias.size() == 1);
    const auto& via = dc.vias.front();

    // The barrel has the area pi * (d - t) * t and the length between the layer centres.
    const double resistance = 1635e-6 / (kSigma20 * kTestPi * 275e-6 * 25e-6);
    CHECK(via.current_a == Approx(2.0).epsilon(1e-7));
    CHECK(via.barrel_resistance_ohm == Approx(resistance).epsilon(1e-12));
    CHECK(via.voltage_drop_v == Approx(2.0 * resistance).epsilon(1e-7));
    REQUIRE(via.interval_current_a.size() == 1);
    CHECK(via.interval_current_a[0] == Approx(2.0).epsilon(1e-7));

    CHECK(stackup_via_span_um(board.stackup, 0, 1) == 1635);
    const double limit = hand_limit_a(300, 25, 10) * std::sqrt(1600.0 / 1635.0);
    CHECK(limit == Approx(1.05).epsilon(0.02));
    const auto above = check_via_currents(board.stackup, dc);
    CHECK_FALSE(above.passed());
    CHECK(above.above_limit == 1);
    CHECK(above.unassessed == 0);
    CHECK(above.vias.at(0).limit_a.value() == Approx(limit).epsilon(1e-9));
    CHECK(above.vias.at(0).status == ViaCurrentStatus::AboveLimit);
    REQUIRE(above.findings.size() == 1);
    const auto& finding = above.findings.front();
    CHECK(finding.code == "dc.via_barrel_current");
    CHECK(finding.net == "PWR");
    CHECK(finding.via_id == "V1");
    CHECK(finding.pos_um.x == 2250);
    CHECK(finding.pos_um.y == 250);
    CHECK(finding.current_a == via.current_a);
    CHECK_THAT(finding.message, ContainsSubstring("(2.250, 0.250) mm carries 2.000 A"));

    // A larger permitted rise increases the limit above the same current.
    const auto within = check_via_currents(board.stackup, dc, 60);
    CHECK(within.passed());
    CHECK(within.findings.empty());
    CHECK(within.vias.at(0).status == ViaCurrentStatus::WithinLimit);
    CHECK(within.vias.at(0).limit_a.value() == Approx(limit * std::pow(6.0, 0.44)).epsilon(1e-9));
}

TEST_CASE("Five vias share the current as the hand-solved ladder", "[via-current][item306]") {
    auto board = two_planes(3.0);
    for (int k = 0; k < 5; ++k)
        board.vias.push_back(via_at(1250 + 500 * k, 250, "V" + std::to_string(k + 1)));
    const auto dc = solve_dc_net(board, "PWR", half_mm_grid());
    REQUIRE(dc.ok);
    REQUIRE(dc.vias.size() == 5);

    // Both pads are at the left end. The current past via k goes out on one plane and back on
    // the other, so Rv * (i[k] - i[k + 1]) = 2 * Rs * (the sum of the currents past via k).
    const double sheet = 1.0 / (kSigma20 * 35e-6);
    const double barrel = 1635e-6 / (kSigma20 * kTestPi * 275e-6 * 25e-6);
    std::array<double, 5> expected{};
    expected[4] = 1;
    double past = 1;
    for (std::size_t k = 4; k-- > 0;) {
        expected[k] = expected[k + 1] + 2 * sheet / barrel * past;
        past += expected[k];
    }
    double total = 0;
    for (std::size_t k = 0; k < 5; ++k) {
        CHECK(dc.vias[k].current_a == Approx(3.0 * expected[k] / past).epsilon(1e-6));
        total += dc.vias[k].interval_current_a.at(0);
    }
    CHECK(total == Approx(3.0).epsilon(1e-8));
    CHECK(dc.vias[0].current_a > 2 * dc.vias[4].current_a);

    // The mean current is below the limit, but the first via is above it.
    const auto report = check_via_currents(board.stackup, dc);
    CHECK(3.0 / 5 < report.vias[0].limit_a.value());
    CHECK(report.vias[0].status == ViaCurrentStatus::AboveLimit);
    CHECK(report.vias[4].status == ViaCurrentStatus::WithinLimit);
    CHECK_FALSE(report.passed());
}

TEST_CASE("Barrel currents conserve charge across each layer gap", "[via-current][item306]") {
    ThermalDcBoard board;
    board.domain_um = {0, 0, 5000, 5000};
    board.stackup = ThermalDcStackup::make_uniform(4, 35, 400);
    for (int l = 0; l < 4; ++l) board.pours.push_back(plane(l, 5000, 5000));
    board.pads = {cell_pad("J1", 0, {750, 750}, 500), cell_pad("U1", 1, {4250, 750}, 500),
                  cell_pad("U2", 3, {4250, 4250}, 500)};
    board.vias = {via_at(1750, 1750, "through", 0, 3), via_at(3250, 1250, "blind", 0, 1),
                  via_at(2250, 3250, "buried", 1, 2), via_at(3750, 3750, "lower", 2, 3)};
    for (const double sign : {1.0, -1.0}) {
        board.pad_currents = {{"PWR", "J1", "1", 5 * sign, {}}, {"PWR", "U1", "1", -1 * sign, {}},
                              {"PWR", "U2", "1", -4 * sign, {}}};
        const auto dc = solve_dc_net(board, "PWR", half_mm_grid());
        INFO(dc.error);
        REQUIRE(dc.ok);
        std::array<double, 3> gap{};
        for (const auto& via : dc.vias) {
            REQUIRE(via.interval_current_a.size() == static_cast<std::size_t>(via.bot_layer - via.top_layer));
            double peak = 0;
            for (std::size_t k = 0; k < via.interval_current_a.size(); ++k) {
                gap[static_cast<std::size_t>(via.top_layer) + k] += via.interval_current_a[k];
                peak = std::max(peak, std::abs(via.interval_current_a[k]));
            }
            CHECK(via.current_a == peak);
        }
        // U1 takes 1 A on the second layer. The other 4 A continue to the last layer.
        CHECK(gap[0] == Approx(5 * sign).epsilon(1e-7));
        CHECK(gap[1] == Approx(4 * sign).epsilon(1e-7));
        CHECK(gap[2] == Approx(4 * sign).epsilon(1e-7));
    }
    CHECK(stackup_via_span_um(board.stackup, 3, 0) == 3 * 435);
    CHECK(stackup_via_span_um(board.stackup, 2, 2) == kDefaultBoardThicknessUm);
    CHECK(stackup_via_span_um(ThermalDcStackup::make_uniform(1), 0, 0) == kDefaultBoardThicknessUm);
}

TEST_CASE("A via without a known limit does not pass", "[via-current][item306]") {
    auto board = two_planes(0.1);
    board.vias = {via_at(1250, 250, "good"), via_at(2250, 250, "tiny"), via_at(9000, 250, "outside")};
    board.vias[1].drill_um = 40;
    const auto dc = solve_dc_net(board, "PWR", half_mm_grid());
    INFO(dc.error);
    REQUIRE(dc.ok);
    const auto report = check_via_currents(board.stackup, dc);
    CHECK(report.vias.at(0).status == ViaCurrentStatus::WithinLimit);
    CHECK(report.vias.at(1).status == ViaCurrentStatus::Unassessed);
    CHECK_FALSE(report.vias.at(1).limit_a);
    CHECK_THAT(report.vias.at(1).reason, ContainsSubstring("drill"));
    CHECK(report.vias.at(1).via.current_a > 0);
    CHECK(report.vias.at(2).status == ViaCurrentStatus::Unassessed);
    CHECK_THAT(report.vias.at(2).reason, ContainsSubstring("no barrel"));
    CHECK(report.unassessed == 2);
    CHECK(report.above_limit == 0);
    CHECK(report.findings.empty());
    CHECK_FALSE(report.passed());

    // The rise is outside the range of the source chart.
    const auto hot = check_via_currents(board.stackup, dc, 140);
    CHECK(hot.unassessed == 3);

    const auto rows = parse_json(format_via_current_json(report)).obj_val.at("vias").arr_val;
    CHECK(rows.at(1).obj_val.at("limit_a").kind == detail::JsonValue::Kind::Null);
    CHECK(rows.at(1).obj_val.at("status").str_val == "unassessed");
    CHECK(rows.at(2).obj_val.at("interval_current_a").arr_val.empty());
    const auto html = render_via_current_html(report);
    CHECK_THAT(html, ContainsSubstring("<td>n/a</td><td>unassessed: "));
    CHECK_THAT(html, ContainsSubstring("2 unassessed"));
}

TEST_CASE("The via report escapes names and handles a net without vias", "[via-current][item306]") {
    ViaCurrentReport report;
    report.net = "A\"<&>\\\n";
    CHECK(report.passed());
    CHECK(format_via_current_list_json({}) == "[]");
    const auto list = parse_json(format_via_current_list_json({report, report}));
    REQUIRE(list.arr_val.size() == 2);
    CHECK(list.arr_val[1].obj_val.at("net").str_val == report.net);
    CHECK(list.arr_val[1].obj_val.at("passed").bool_val);
    report.delta_t_c = std::numeric_limits<double>::infinity();
    CHECK(parse_json(format_via_current_json(report)).obj_val.at("delta_t_c").kind ==
          detail::JsonValue::Kind::Null);
    const auto html = render_via_current_html(report);
    CHECK_THAT(html, ContainsSubstring("A&quot;&lt;&amp;&gt;"));
    CHECK(html.find("<table>") == std::string::npos);
}

TEST_CASE("The DC report and the audit report list via currents at 1 and 4 threads",
          "[via-current][dc-cases][cli][item306]") {
    const TempFolder tmp;
    const auto pcb_path = tmp.write("vias.kicad_pcb", kViaBoard);
    const auto cases = tmp.write("cases.json", R"({"schema_version":1,"cases":[
        {"name":"plain","net":"1V2","reference":{"ref":"J1","pin":"1"},
         "terminals":[{"ref":"U1","pin":"1","current_a":-2}]},
        {"name":"return","net":"1V2","reference":{"ref":"J1","pin":"1"},"delta_t_c":60,
         "return_net":"GND","terminals":[{"ref":"U1","pin":"1","current_a":-2}]}]})");
    for (const std::string threads : {"1", "4"}) {
        std::ostringstream out, err;
        const int code = run_cli({"--pcb-in", pcb_path, "--dc-cases", cases, "--threads", threads, "--report",
                                  tmp.path(threads + ".json"), "--report-html", tmp.path(threads + ".html")},
                                 out, err);
        INFO(err.str());
        REQUIRE(code == kExitOk);
    }
    const auto json = tmp.read("1.json");
    const auto html = tmp.read("1.html");
    CHECK(json == tmp.read("4.json"));
    CHECK(html == tmp.read("4.html"));

    const auto root = parse_json(json);
    const auto& plain = root.obj_val.at("cases").arr_val.at(0).obj_val.at("via_currents").arr_val;
    REQUIRE(plain.size() == 1);
    CHECK(plain[0].obj_val.at("net").str_val == "1V2");
    CHECK(plain[0].obj_val.at("above_limit").num_val == 2);
    const auto& vias = plain[0].obj_val.at("vias").arr_val;
    REQUIRE(vias.size() == 2);
    CHECK(vias[0].obj_val.at("id").str_val == "supply<down>");
    CHECK(vias[0].obj_val.at("interval_current_a").arr_val.at(0).num_val == Approx(2).epsilon(1e-6));
    CHECK(vias[1].obj_val.at("interval_current_a").arr_val.at(0).num_val == Approx(-2).epsilon(1e-6));
    CHECK(vias[1].obj_val.at("limit_a").num_val == Approx(hand_limit_a(300, 25, 10)).epsilon(1e-6));
    const auto& finding = plain[0].obj_val.at("findings").arr_val.at(1).obj_val;
    CHECK(finding.at("code").str_val == "dc.via_barrel_current");
    CHECK(finding.at("x_um").num_val == 12000);
    CHECK(finding.at("y_um").num_val == 3000);

    // The return network has its own rows. The larger rise lets each via pass.
    const auto& both = root.obj_val.at("cases").arr_val.at(1).obj_val.at("via_currents").arr_val;
    REQUIRE(both.size() == 2);
    CHECK(both[1].obj_val.at("net").str_val == "GND");
    CHECK(both[1].obj_val.at("vias").arr_val.size() == 2);
    CHECK(both[1].obj_val.at("delta_t_c").num_val == 60);
    CHECK(both[0].obj_val.at("passed").bool_val);
    CHECK(both[1].obj_val.at("passed").bool_val);

    // The current maps show the vias. The temperature maps do not.
    CHECK_THAT(html, ContainsSubstring("stroke=\"#d00000\""));
    CHECK_THAT(html, ContainsSubstring("stroke=\"#ffffff\""));
    CHECK_THAT(html, ContainsSubstring("<title>supply&lt;down&gt; · 2 A · above_limit</title>"));
    CHECK_THAT(html, ContainsSubstring("Via currents: <code>GND</code>"));
    std::size_t outlines = 0;
    for (auto at = html.find("<ellipse"); at != std::string::npos; at = html.find("<ellipse", at + 1)) ++outlines;
    CHECK(outlines == 2 * 2 * 2);  // Two cases, two faces and two vias.

    const auto pcb = read_kicad_pcb(kViaBoard);
    CHECK(format_unified_audit_json(run_unified_board_audit(pcb)).find("\"via_currents\"") == std::string::npos);
    UnifiedAuditOptions options;
    VminCaseSpec spec;
    spec.name = "audit";
    spec.net = "1V2";
    spec.reference = {"J1", "1"};
    spec.return_net = "GND";
    spec.include_return_drop = true;
    VminPinSpec load;
    load.ref = "U1";
    load.pin = "1";
    load.current_a = -2;
    spec.terminals = {load};
    options.board_audit.vmin_signoff_cases = {spec, spec};
    const auto audit = run_unified_board_audit(pcb, nullptr, options);
    const auto report = parse_json(format_unified_audit_json(audit));
    const auto& audited = report.obj_val.at("via_currents").arr_val;
    REQUIRE(audited.size() == 2);
    CHECK(audited[1].obj_val.at("case").str_val == "audit");
    REQUIRE(audited[0].obj_val.at("nets").arr_val.size() == 2);
    CHECK(audited[0].obj_val.at("nets").arr_val[1].obj_val.at("above_limit").num_val == 2);
    CHECK_THAT(render_unified_audit_html(audit), ContainsSubstring("Via currents: <code>1V2</code>"));
}

TEST_CASE("A component barrel carries the full load between two planes", "[via-current][item533]") {
    auto board = two_planes(2.0);
    auto pad = cell_pad("J2", 0, {2250, 250}, 500);
    pad.drill_um = 300;
    pad.top_layer = 0;
    pad.bot_layer = 1;
    board.pads.push_back(pad);
    auto opt = half_mm_grid();
    const auto base = solve_dc_net(board, "PWR", opt);
    REQUIRE(base.ok);
    CHECK(base.vias.empty());
    opt.audit_pth = true;
    const auto dc = solve_dc_net(board, "PWR", opt);
    REQUIRE(dc.ok);
    CHECK(dc.delta_v_v == base.delta_v_v);
    const auto report = check_via_currents(board.stackup, dc);
    REQUIRE(report.vias.size() == 1);
    const auto& via = report.vias.front().via;
    CHECK(via.pth);
    CHECK(via.id == "J2.1");
    CHECK(via.interval_current_a.at(0) == Approx(2.0).epsilon(1e-6));
    CHECK(report.findings.at(0).code == "dc.pth_barrel_current");
    CHECK_THAT(format_via_current_json(report), ContainsSubstring(R"("kind":"pth")"));
    CHECK_THAT(render_via_current_html(report), ContainsSubstring("PTH J2.1"));
}

TEST_CASE("Only a full copper bore gives the via a larger current limit", "[via-current][item533]") {
    auto board = two_planes(1.5);
    auto via = via_at(2250, 250, "V1");
    via.filled = true;
    via.capped = true;
    board.vias = {via};
    const auto resin = solve_dc_net(board, "PWR", half_mm_grid());
    REQUIRE(resin.ok);
    CHECK(check_via_currents(board.stackup, resin).above_limit == 1);
    board.vias[0].bore_fill_k_w_mk = board.materials.copper_k_w_mk;
    board.vias[0].bore_fill_sigma_s_m = kSigma20;
    const auto dc = solve_dc_net(board, "PWR", half_mm_grid());
    REQUIRE(dc.ok);
    const auto report = check_via_currents(board.stackup, dc);
    REQUIRE(report.passed());
    const auto& row = report.vias.at(0);
    CHECK(row.via.copper_filled);
    CHECK(row.via.barrel_resistance_ohm == Approx(1635e-6 / (kSigma20 * kTestPi * 150e-6 * 150e-6)));
    CHECK(*row.limit_a == Approx(hand_limit_a(300, 75, 10) * std::sqrt(1600.0 / 1635.0)));
    CHECK_THAT(render_via_current_html(report), ContainsSubstring("copper fill"));
    ViaBarrelSpec spec;
    spec.drill_um = 100;
    spec.plating_thickness_um = 50;
    spec.copper_filled = true;
    CHECK_FALSE(via_barrel_ampacity_a(spec, CurrentSizingConfig{}).resolved);
}

TEST_CASE("The strict DC check keeps the report and tests the return separately", "[via-current][item533]") {
    const TempFolder tmp;
    const auto pcb = tmp.write("board.kicad_pcb", kViaBoard);
    const std::string cases = R"("cases":[{"name":"load","net":"1V2","return_net":"GND",
        "reference":{"ref":"J1","pin":"1"},"terminals":[{"ref":"U1","pin":"1","current_a":-1.5}]}]})";
    auto run = [&](const std::string& options, int expected) {
        const auto input = tmp.write("in.json", R"({"schema_version":1,)" + options + cases);
        std::ostringstream out, err;
        const int code = run_cli({"--pcb-in", pcb, "--dc-cases", input}, out, err);
        INFO(err.str());
        REQUIRE(code == expected);
        return parse_json(out.str()).obj_val.at("cases").arr_val.at(0).obj_val;
    };
    const std::string supply = R"("copper_filled_vias":["supply<down>","supply-up"],)";
    const std::string strict = R"("strict_via_current":true,)";
    const auto plain = run(supply, kExitOk);
    CHECK(plain.at("vmin_signoff").obj_val.at("passed").bool_val);
    const auto fail = run(strict + supply, kExitSimulationFailed);
    CHECK_FALSE(fail.at("strict_via_current_passed").bool_val);
    CHECK_FALSE(fail.at("vmin_signoff").obj_val.at("passed").bool_val);
    const auto& nets = fail.at("via_currents").arr_val;
    REQUIRE(nets.size() == 2);
    CHECK(nets[0].obj_val.at("passed").bool_val);
    CHECK(nets[0].obj_val.at("vias").arr_val.at(0).obj_val.at("copper_filled").bool_val);
    CHECK(nets[1].obj_val.at("above_limit").num_val == 2);
    const auto pass = run(strict + R"("copper_filled_vias":["supply<down>","supply-up","return-up","return-down"],)",
                          kExitOk);
    CHECK(pass.at("strict_via_current_passed").bool_val);
    CHECK(pass.at("vmin_signoff").obj_val.at("passed").bool_val);
    CHECK_FALSE(run(strict, kExitSimulationFailed).at("via_currents").arr_val.at(0).obj_val.at("passed").bool_val);
    const auto board = ThermalDcBoard::from_kicad_pcb(read_kicad_pcb(kViaBoard));
    for (const auto* ids : {R"(["missing"])", R"(["return-up","return-up"])", "[5]"}) {
        const auto input = std::string(R"({"schema_version":1,"copper_filled_vias":)") + ids + "," + cases;
        CHECK_THROWS_AS(simulate_dc_cases(board, input, false), std::invalid_argument);
    }
}

TEST_CASE("The strict check includes a PTH without a voltage case", "[via-current][item533]") {
    // Use the full board for the heat balance. Both supply transitions use component holes.
    std::string pcb = kViaBoard;
    for (const std::string x : {"6", "12"}) {
        const auto start = pcb.find("(via (at " + x + " 3)");
        REQUIRE(start != std::string::npos);
        pcb.replace(start, pcb.find('\n', start) - start,
                    "(footprint \"Test:Pad\" (layer \"F.Cu\") (at " + x +
                    " 3) (property \"Reference\" \"P" + x +
                    "\") (pad \"1\" thru_hole circle (at 0 0) (size 0.6 0.6) (drill 0.3)"
                    " (layers \"*.Cu\") (net 1 \"1V2\")))");
    }
    const auto board = ThermalDcBoard::from_kicad_pcb(read_kicad_pcb(pcb));
    const std::string input = R"("cases":[{"name":"pth","net":"1V2",
        "reference":{"ref":"J1","pin":"1"},"terminals":[{"ref":"U1","pin":"1","current_a":-1.5}]}]})";
    const auto audit = simulate_dc_cases(board, R"({"schema_version":1,"audit_pth":true,)" + input, false);
    CHECK_FALSE(audit.strict_current_failed);
    CHECK_THAT(audit.json, ContainsSubstring("dc.pth_barrel_current"));
    const auto strict = simulate_dc_cases(board, R"({"schema_version":1,"strict_via_current":true,)" + input, true);
    CHECK(strict.strict_current_failed);
    CHECK_THAT(strict.html, ContainsSubstring("PTH P6.1"));
    CHECK_FALSE(parse_json(strict.json).obj_val.at("cases").arr_val.at(0).obj_val.at("strict_via_current_passed").bool_val);
}
