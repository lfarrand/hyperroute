// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
// Plan item 244: verify that free-angle segments (10 angles) and arcs (3 arcs) survive
// Specctra .ses, native .kicad_pcb, and RS-274X Gerber, report formats changing geometry
// by > 1 um, and refuse any output format that breaks a required clearance.
#include <catch2/catch_test_macros.hpp>
#include <catch2/matchers/catch_matchers_string.hpp>

#include <cmath>
#include <cstdlib>
#include <fstream>
#include <iomanip>
#include <iostream>
#include <sstream>
#include <stdexcept>
#include <string>
#include <vector>

#include "test_environment.hpp"
#include "kr/cross_format.hpp"
#include "kr/kicad_pcb.hpp"
#include "kr/ses_reader.hpp"
#include "kr/ses_writer.hpp"

using namespace kr;
using Catch::Matchers::ContainsSubstring;

namespace {

Board make_two_net_free_angle_board(double clearance_margin_um, const std::string& res_unit = "um",
                                    double res_val = 10.0) {
    Board b;
    b.name = "fa_refusal.dsn";
    b.resolution_unit = res_unit;
    b.resolution_value = res_val;
    b.default_width = 200.0;
    b.default_clearance = 150.0;
    b.layers = {{"F.Cu", false}, {"B.Cu", false}};
    b.boundaries = {{{0.0, 0.0}, {20000.0, 0.0}, {20000.0, 20000.0}, {0.0, 20000.0}}};
    Net n0;
    n0.name = "SIG_A";
    n0.width = 200.0;
    n0.clearance = 150.0;
    Net n1;
    n1.name = "SIG_B";
    n1.width = 200.0;
    n1.clearance = 150.0;
    b.nets = {n0, n1};
    (void)clearance_margin_um;
    return b;
}

RouteResult make_angled_pair_route(double clearance_margin_um) {
    constexpr double kPi = 3.14159265358979323846;
    const double ang = 31.7 * (kPi / 180.0);
    const Vec2 dir{std::cos(ang), std::sin(ang)};
    const Vec2 normal{-dir.y, dir.x};
    // Fractional start chosen so rounding at 0.1 um moves SIG_A and SIG_B toward each other.
    const Vec2 a{5000.149, 5000.249};
    const Vec2 b = a + dir * 2600.0;
    const double sep = 200.0 + 150.0 + clearance_margin_um;
    const Vec2 c = a + dir * 300.0 + normal * sep;
    const Vec2 d = a + dir * 2300.0 + normal * sep;

    RouteResult r;
    r.nets.resize(2);
    r.nets[0].wires.push_back({0, 200.0, {a, b}});
    r.nets[1].wires.push_back({0, 200.0, {c, d}});
    return r;
}

std::string make_minimal_kicad_pcb(double width_um = 40000.0, double height_um = 30000.0) {
    std::ostringstream os;
    os << "(kicad_pcb\n"
       << "\t(version 20241229)\n"
       << "\t(generator \"pcbnew\")\n"
       << "\t(generator_version \"10.0\")\n"
       << "\t(layers\n"
       << "\t\t(0 \"F.Cu\" signal)\n"
       << "\t\t(2 \"B.Cu\" signal)\n"
       << "\t\t(25 \"Edge.Cuts\" user)\n"
       << "\t)\n"
       << "\t(net 0 \"\")\n"
       << "\t(net 1 \"SIG_A\")\n"
       << "\t(net 2 \"SIG_B\")\n"
       << "\t(gr_rect (start 0 0) (end " << (width_um / 1000.0) << " " << (height_um / 1000.0)
       << ") (stroke (width 0.1) (type solid)) (layer \"Edge.Cuts\") "
          "(uuid \"00000000-0000-0000-0000-000000000001\"))\n"
       << ")\n";
    return os.str();
}

std::string format_report_json(const FormatGeometryReport& r) {
    std::ostringstream os;
    os.imbue(std::locale::classic());
    os << std::fixed << std::setprecision(6) << "{\"format_name\":\"" << r.format_name << "\""
       << ",\"coordinate_step_um\":" << r.coordinate_step_um
       << ",\"preserves_native_arcs\":" << (r.preserves_native_arcs ? "true" : "false")
       << ",\"max_endpoint_error_um\":" << r.max_endpoint_error_um
       << ",\"max_arc_error_um\":" << r.max_arc_error_um
       << ",\"max_clearance_delta_um\":" << r.max_clearance_delta_um
       << ",\"max_geometry_error_um\":" << r.max_geometry_error_um
       << ",\"exceeds_1um\":" << (r.exceeds_1um ? "true" : "false")
       << ",\"breaks_clearance\":" << (r.breaks_clearance ? "true" : "false")
       << ",\"writer_refused\":" << (r.writer_refused ? "true" : "false")
       << ",\"refusal_code\":\"" << r.refusal_code << "\"}";
    return os.str();
}

}  // namespace

TEST_CASE("free_angle_formats: 10-angle and 3-arc fixture survives KiCad PCB, SES, and Gerber cleanly",
          "[free_angle_formats][cross-format]") {
    const FreeAngleFixture fix = make_free_angle_format_fixture(1.0);
    REQUIRE(fix.segments.size() == 10);
    REQUIRE(fix.arcs.size() == 3);
    REQUIRE(fix.neighbor_segments.size() == 13);

    // 1. Native KiCad PCB (.kicad_pcb, 1 nm): exact endpoints to 0.001 um and native arcs.
    const FormatGeometryReport kicad = check_free_angle_kicad_pcb(fix);
    CHECK(kicad.preserves_native_arcs);
    CHECK(kicad.max_endpoint_error_um <= 0.001);
    CHECK(kicad.max_arc_error_um <= 0.002);
    CHECK(kicad.max_clearance_delta_um <= 0.002);
    CHECK_FALSE(kicad.exceeds_1um);
    CHECK_FALSE(kicad.breaks_clearance);
    CHECK_FALSE(kicad.writer_refused);

    // 2. Specctra SES at default (resolution um 10, 0.1 um step): chords arcs within 0.5 um sagitta.
    const FormatGeometryReport ses_10 = check_free_angle_ses(fix, "um", 10.0);
    CHECK_FALSE(ses_10.preserves_native_arcs);
    CHECK(ses_10.max_endpoint_error_um > 0.0);
    CHECK(ses_10.max_endpoint_error_um <= 0.072);
    CHECK(ses_10.max_arc_error_um > 0.40);
    CHECK(ses_10.max_arc_error_um <= 0.60);
    CHECK(ses_10.max_clearance_delta_um <= 0.65);
    CHECK_FALSE(ses_10.exceeds_1um);
    CHECK_FALSE(ses_10.breaks_clearance);
    CHECK_FALSE(ses_10.writer_refused);

    // 3. Gerber RS-274X at 4.6 (1 nm) and 4.5 (10 nm): native G02/G03 arcs, reader sagitta <= 0.2 um.
    const FormatGeometryReport gbr_6 = check_free_angle_gerber(fix, 6);
    CHECK(gbr_6.preserves_native_arcs);
    CHECK(gbr_6.max_endpoint_error_um <= 0.001);
    CHECK(gbr_6.max_arc_error_um <= 0.21);
    CHECK(gbr_6.max_clearance_delta_um <= 0.21);
    CHECK_FALSE(gbr_6.exceeds_1um);
    CHECK_FALSE(gbr_6.breaks_clearance);
    CHECK_FALSE(gbr_6.writer_refused);

    const FormatGeometryReport gbr_5 = check_free_angle_gerber(fix, 5);
    CHECK(gbr_5.preserves_native_arcs);
    CHECK(gbr_5.max_endpoint_error_um <= 0.008);
    CHECK(gbr_5.max_arc_error_um <= 0.22);
    CHECK(gbr_5.max_clearance_delta_um <= 0.22);
    CHECK_FALSE(gbr_5.exceeds_1um);
    CHECK_FALSE(gbr_5.breaks_clearance);
    CHECK_FALSE(gbr_5.writer_refused);
}

TEST_CASE("free_angle_formats: coarse formats exceeding 1 um are reported clearly",
          "[free_angle_formats][cross-format]") {
    const FreeAngleFixture fix = make_free_angle_format_fixture(2.0);

    // Specctra SES at (resolution um 1) (1.0 um grid): arc chording + rounding exceeds 1 um.
    const FormatGeometryReport ses_1 = check_free_angle_ses(fix, "um", 1.0);
    CHECK(ses_1.max_geometry_error_um > 1.0);
    CHECK(ses_1.exceeds_1um);

    // Specctra SES at (resolution mil 10) (2.54 um grid): endpoint error alone exceeds 1 um.
    const FormatGeometryReport ses_mil = check_free_angle_ses(fix, "mil", 10.0);
    CHECK(ses_mil.max_endpoint_error_um > 1.0);
    CHECK(ses_mil.exceeds_1um);

    // Gerber 4.3 (1.0 um grid) stays under 1 um because it keeps native G02/G03 arcs;
    // Gerber 4.2 (10 um grid) exceeds 1 um on endpoints, arcs, and clearance.
    const FormatGeometryReport gbr_3 = check_free_angle_gerber(fix, 3);
    CHECK(gbr_3.max_endpoint_error_um > 0.5);
    CHECK_FALSE(gbr_3.exceeds_1um);

    const FormatGeometryReport gbr_2 = check_free_angle_gerber(fix, 2);
    CHECK(gbr_2.max_endpoint_error_um > 1.0);
    CHECK(gbr_2.exceeds_1um);
}

TEST_CASE("free_angle_formats: SES writer refuses rounding or arc chording that breaks clearance",
          "[free_angle_formats][ses][cross-format]") {
    // 1. Free-angle straight pair at 150.01 um (legal in source, broken by 0.1 um SES rounding).
    {
        const Board b = make_two_net_free_angle_board(0.01, "um", 10.0);
        const RouteResult r = make_angled_pair_route(0.01);
        const SesClearanceCheckResult chk = check_ses_clearance_preservation(b, r);
        CHECK_FALSE(chk.ok);
        CHECK(chk.worst_source_gap_um >= 150.0);
        CHECK(chk.worst_output_gap_um < 150.0);

        const SesEligibility el = check_ses_eligibility(b, &r);
        CHECK_FALSE(el.allowed);
        CHECK(el.refusal_code == "ses.clearance_broken");

        std::ostringstream os;
        CHECK_THROWS_WITH(write_ses(os, b, r, "bad.ses", "bad.dsn"), ContainsSubstring("ses.clearance_broken"));
        CHECK(os.str().empty());
        CHECK_THROWS_WITH(write_ses_checked(b, r, "bad.ses", "bad.dsn"), ContainsSubstring("ses.clearance_broken"));
    }

    // 2. Clean control: 1.0 um margin survives 0.1 um SES rounding.
    {
        const Board b = make_two_net_free_angle_board(1.0, "um", 10.0);
        const RouteResult r = make_angled_pair_route(1.0);
        CHECK(check_ses_clearance_preservation(b, r).ok);
        CHECK(check_ses_eligibility(b, &r).allowed);
        const std::string text = write_ses_checked(b, r, "ok.ses", "ok.dsn");
        CHECK_THAT(text, ContainsSubstring("(session ok.ses"));
    }

    // 3. Arc chording breaks clearance on the 10-angle + 3-arc fixture when margin is 0.20 um.
    {
        const FreeAngleFixture tight_arc = make_free_angle_format_fixture(0.20);
        const FormatGeometryReport ses_tight = check_free_angle_ses(tight_arc, "um", 10.0);
        CHECK(ses_tight.breaks_clearance);
        CHECK(ses_tight.writer_refused);
        CHECK(ses_tight.refusal_code == "ses.clearance_broken");

        // Native KiCad PCB (1 nm, native arcs) handles the exact same 0.20 um margin cleanly.
        const FormatGeometryReport kicad_tight = check_free_angle_kicad_pcb(tight_arc);
        CHECK_FALSE(kicad_tight.breaks_clearance);
        CHECK_FALSE(kicad_tight.writer_refused);
        CHECK(kicad_tight.refusal_code.empty());
    }

    // 4. Free-angle wire rounding into a foreign circular pad or via also triggers refusal.
    {
        Board b = make_two_net_free_angle_board(0.01, "um", 10.0);
        ViaPadstack vp;
        vp.name = "Via[0-1]_600:300_um";
        vp.diameter = 600.0;
        vp.drill = 300.0;
        vp.top = 0;
        vp.bot = 1;
        b.vias.push_back(vp);

        Pad p;
        p.ref = "U1";
        p.pin = "1";
        p.net = 1;
        p.pos = {10000.0, 10000.0};
        p.copper.push_back({0, Shape::circle({10000.0, 10000.0}, 300.0)});
        b.pads.push_back(p);

        // Free-angle wire passes through (10388.91, 10388.91): source distance to (10000, 10000) is
        // hypot(388.91, 388.91) = 550.0018 um (gap 150.0018 >= 150.0 um). After 0.1 um SES rounding
        // to (10388.9, 10388.9), distance drops to 549.9877 um (gap 149.9877 < 150.0 um).
        RouteResult r;
        r.nets.resize(2);
        r.nets[0].wires.push_back({0, 200.0, {{10388.91 - 500.0, 10388.91 + 500.0},
                                              {10388.91 + 500.0, 10388.91 - 500.0}}});
        CHECK_FALSE(check_ses_clearance_preservation(b, r).ok);
        std::ostringstream os;
        CHECK_THROWS_WITH(write_ses(os, b, r, "pad.ses", "pad.dsn"), ContainsSubstring("ses.clearance_broken"));

        // Same check with a foreign via instead of a pad.
        b.pads.clear();
        r.nets[1].vias.push_back({0, {10000.0, 10000.0}});
        CHECK_FALSE(check_ses_clearance_preservation(b, r).ok);
    }
}

TEST_CASE("free_angle_formats: KiCad PCB writer refuses 1 nm rounding that breaks clearance",
          "[free_angle_formats][kicad_pcb][cross-format]") {
    const KiCadPcb pcb = read_kicad_pcb(make_minimal_kicad_pcb());

    // Sub-nanometre legal source margin (0.1 nm = 0.0001 um): 1 nm format_mm rounding breaks 150.0 um clearance.
    {
        const FreeAngleFixture razor = make_free_angle_format_fixture(0.0001);
        const FormatGeometryReport rep = check_free_angle_kicad_pcb(razor);
        CHECK(rep.breaks_clearance);
        CHECK(rep.writer_refused);
        CHECK(rep.refusal_code == "output.clearance_broken");

        KiCadEditSet edits;
        edits.enforce_min_clearance_um = 150.0;
        for (const auto& s : razor.segments) {
            KiCadSegment ks;
            ks.net_name = s.net;
            ks.layer = s.layer;
            ks.start_um = s.start_um;
            ks.end_um = s.end_um;
            ks.width_um = s.width_um;
            edits.add_segments.push_back(std::move(ks));
        }
        for (const auto& s : razor.neighbor_segments) {
            KiCadSegment ks;
            ks.net_name = s.net;
            ks.layer = s.layer;
            ks.start_um = s.start_um;
            ks.end_um = s.end_um;
            ks.width_um = s.width_um;
            edits.add_segments.push_back(std::move(ks));
        }
        CHECK_FALSE(check_kicad_edit_clearance_preservation(pcb, edits, 150.0).ok);
        CHECK_THROWS_WITH(pcb.write_with_edits(edits), ContainsSubstring("output.clearance_broken"));
    }

    // Sub-nanometre rounding into an added foreign via also triggers output.clearance_broken.
    {
        KiCadEditSet edits;
        edits.enforce_min_clearance_um = 150.0;
        KiCadVia v;
        v.net_name = "SIG_B";
        v.position_um = {10000.0, 10000.0};
        v.size_um = 600.0;
        v.drill_um = 300.0;
        v.start_layer = "F.Cu";
        v.end_layer = "B.Cu";
        v.span_layers = {"F.Cu", "B.Cu"};
        edits.add_vias.push_back(v);

        KiCadSegment s;
        s.net_name = "SIG_A";
        s.layer = "F.Cu";
        s.width_um = 200.0;
        // Source distance: hypot(388.9088, 388.9088) = 550.0001 um (gap 150.0001 >= 150.0 um).
        // After 1 nm rounding: via -> (10000.001, 10000.001), segment mid -> (10388.909, 10388.909),
        // distance = hypot(388.908, 388.908) = 549.9990 um (gap 149.9990 < 150.0 um).
        edits.add_vias[0].position_um = {10000.0006, 10000.0006};
        s.start_um = {10388.9094 - 500.0, 10388.9094 + 500.0};
        s.end_um = {10388.9094 + 500.0, 10388.9094 - 500.0};
        edits.add_segments.push_back(s);
        CHECK_FALSE(check_kicad_edit_clearance_preservation(pcb, edits, 150.0).ok);
        CHECK_THROWS_WITH(pcb.write_with_edits(edits), ContainsSubstring("output.clearance_broken"));
    }

    // Clean control: 0.01 um (10 nm) margin survives 1 nm KiCad PCB rounding.
    {
        const FreeAngleFixture clean = make_free_angle_format_fixture(0.01);
        const FormatGeometryReport rep = check_free_angle_kicad_pcb(clean);
        CHECK_FALSE(rep.breaks_clearance);
        CHECK_FALSE(rep.writer_refused);
        CHECK(rep.refusal_code.empty());
    }
}

TEST_CASE("free_angle_formats: dump measured format reports for Python and live KiCad verification",
          "[.free_angle_dump]") {
    const double margin = []() {
        const auto env = krtest::environment("KR_FREE_ANGLE_MARGIN_UM");
        return (env && !env->empty()) ? std::stod(*env) : 1.0;
    }();
    const FreeAngleFixture fix = make_free_angle_format_fixture(margin);

    // Optional: evaluate an externally plotted KiCad Gerber file when KR_FREE_ANGLE_GERBER_PATH is set.
    const auto ext_gbr = krtest::environment("KR_FREE_ANGLE_GERBER_PATH");
    if (ext_gbr && !ext_gbr->empty()) {
        std::ifstream ifs(*ext_gbr, std::ios::binary);
        REQUIRE(ifs.good());
        std::ostringstream ss;
        ss << ifs.rdbuf();
        const int dec = []() {
            const auto env = krtest::environment("KR_FREE_ANGLE_GERBER_DEC");
            return (env && !env->empty()) ? std::stoi(*env) : 6;
        }();
        const FormatGeometryReport rep = check_free_angle_gerber(fix, dec, ss.str());
        std::cout << "FREE_ANGLE_JSON:" << format_report_json(rep) << "\n";
        return;
    }

    // Optional: emit fixture coordinates + SES text to KR_FREE_ANGLE_EXPORT_DIR for live KiCad 10.0.9 checks.
    const auto out_dir = krtest::environment("KR_FREE_ANGLE_EXPORT_DIR");
    if (out_dir && !out_dir->empty()) {
        const std::string& dir = *out_dir;
        std::ostringstream j;
        j.imbue(std::locale::classic());
        j << std::fixed << std::setprecision(9);
        j << "{\"width_um\":" << fix.width_um << ",\"height_um\":" << fix.height_um
          << ",\"min_clearance_um\":" << fix.min_clearance_um << ",\"segments\":[";
        for (std::size_t i = 0; i < fix.segments.size(); ++i) {
            const auto& s = fix.segments[i];
            if (i) j << ",";
            j << "{\"net\":\"" << s.net << "\",\"layer\":\"" << s.layer << "\",\"width_um\":" << s.width_um
              << ",\"sx\":" << s.start_um.x << ",\"sy\":" << s.start_um.y
              << ",\"ex\":" << s.end_um.x << ",\"ey\":" << s.end_um.y << "}";
        }
        j << "],\"neighbor_segments\":[";
        for (std::size_t i = 0; i < fix.neighbor_segments.size(); ++i) {
            const auto& s = fix.neighbor_segments[i];
            if (i) j << ",";
            j << "{\"net\":\"" << s.net << "\",\"layer\":\"" << s.layer << "\",\"width_um\":" << s.width_um
              << ",\"sx\":" << s.start_um.x << ",\"sy\":" << s.start_um.y
              << ",\"ex\":" << s.end_um.x << ",\"ey\":" << s.end_um.y << "}";
        }
        j << "],\"arcs\":[";
        for (std::size_t i = 0; i < fix.arcs.size(); ++i) {
            const auto& a = fix.arcs[i];
            if (i) j << ",";
            j << "{\"net\":\"" << a.net << "\",\"layer\":\"" << a.layer << "\",\"width_um\":" << a.width_um
              << ",\"sx\":" << a.start_um.x << ",\"sy\":" << a.start_um.y
              << ",\"mx\":" << a.mid_um.x << ",\"my\":" << a.mid_um.y
              << ",\"ex\":" << a.end_um.x << ",\"ey\":" << a.end_um.y << "}";
        }
        j << "]}\n";
        std::ofstream jf(dir + "/fixture.json", std::ios::binary | std::ios::trunc);
        REQUIRE(jf.good());
        jf << j.str();

        // Also write Specctra .ses (checked or unchecked when KR_FREE_ANGLE_UNCHECKED_SES=1).
        Board b;
        b.name = "free_angle.dsn";
        const auto env_unit = krtest::environment("KR_FREE_ANGLE_SES_UNIT");
        const auto env_val = krtest::environment("KR_FREE_ANGLE_SES_VALUE");
        b.resolution_unit = (env_unit && !env_unit->empty()) ? *env_unit : "um";
        b.resolution_value = (env_val && !env_val->empty()) ? std::stod(*env_val) : 10.0;
        b.default_width = 200.0;
        const auto unchecked = krtest::environment("KR_FREE_ANGLE_UNCHECKED_SES");
        b.default_clearance = unchecked == "1" ? 0.0 : fix.min_clearance_um;
        b.layers = {{"F.Cu", false}, {"B.Cu", false}};
        b.boundaries = {{{0.0, 0.0}, {fix.width_um, 0.0}, {fix.width_um, -fix.height_um}, {0.0, -fix.height_um}}};
        std::map<std::string, int> nmap;
        auto ensure_net = [&](const std::string& name) {
            auto it = nmap.find(name);
            if (it != nmap.end()) return it->second;
            const int idx = static_cast<int>(b.nets.size());
            Net n;
            n.name = name;
            n.width = 200.0;
            n.clearance = b.default_clearance;
            b.nets.push_back(std::move(n));
            nmap.emplace(name, idx);
            return idx;
        };
        RouteResult route;
        auto push_w = [&](const FreeAngleSegment& s) {
            const int ni = ensure_net(s.net);
            if (route.nets.size() <= static_cast<std::size_t>(ni)) route.nets.resize(static_cast<std::size_t>(ni) + 1);
            route.nets[static_cast<std::size_t>(ni)].wires.push_back(
                {0, s.width_um, {{s.start_um.x, -s.start_um.y}, {s.end_um.x, -s.end_um.y}}});
        };
        for (const auto& s : fix.segments) push_w(s);
        for (const auto& s : fix.neighbor_segments) push_w(s);
        std::vector<SesArc> sarcs;
        for (const auto& a : fix.arcs) {
            const int ni = ensure_net(a.net);
            if (route.nets.size() <= static_cast<std::size_t>(ni)) route.nets.resize(static_cast<std::size_t>(ni) + 1);
            sarcs.push_back({ni, 0, a.width_um, {a.start_um.x, -a.start_um.y}, {a.mid_um.x, -a.mid_um.y},
                             {a.end_um.x, -a.end_um.y}});
        }
        std::ostringstream ses_os;
        write_ses_with_arcs(ses_os, b, route, sarcs, "free_angle.ses", "free_angle.dsn");
        std::ofstream sf(dir + "/free_angle.ses", std::ios::binary | std::ios::trunc);
        REQUIRE(sf.good());
        sf << ses_os.str();
        return;
    }

    const std::vector<FormatGeometryReport> reports = {
        check_free_angle_kicad_pcb(fix),
        check_free_angle_ses(fix, "um", 10.0),
        check_free_angle_ses(fix, "um", 1.0),
        check_free_angle_ses(fix, "mil", 10.0),
        check_free_angle_gerber(fix, 6),
        check_free_angle_gerber(fix, 5),
        check_free_angle_gerber(fix, 3),
        check_free_angle_gerber(fix, 2),
    };
    std::cout << "FREE_ANGLE_JSON:[";
    for (std::size_t i = 0; i < reports.size(); ++i) {
        if (i) std::cout << ",";
        std::cout << format_report_json(reports[i]);
    }
    std::cout << "]\n";
}
