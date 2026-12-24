// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
// Plan item 329: compare the copper of a board file with the fabrication profile.
#include <catch2/catch_approx.hpp>
#include <catch2/catch_test_macros.hpp>
#include <catch2/generators/catch_generators.hpp>
#include <catch2/matchers/catch_matchers_string.hpp>

#include <algorithm>
#include <cmath>
#include <filesystem>
#include <fstream>
#include <iomanip>
#include <limits>
#include <numbers>
#include <sstream>
#include <string>
#include <tuple>
#include <vector>

#ifdef _WIN32
#include <process.h>
#else
#include <unistd.h>
#endif

#include "kr/audit_report.hpp"
#include "kr/cli.hpp"
#include "kr/copperhead_parity.hpp"
#include "kr/fab_profile_audit.hpp"
#include "kr/gerber_reader.hpp"
#include "kr/kicad_pcb.hpp"

using Catch::Approx;
using Catch::Matchers::ContainsSubstring;
using namespace kr;

namespace {

const std::string kEdge = R"((gr_rect (start 0 0) (end 20 20) (stroke (width 0.05) (type solid)) (fill none) (layer "Edge.Cuts")))";

std::string board_text(const std::string& items, const std::string& edge = kEdge) {
    return R"((kicad_pcb (version 20241229) (generator "test") (general (thickness 1.6))
 (layers (0 "F.Cu" signal) (2 "B.Cu" signal) (25 "Edge.Cuts" user) (1 "F.Mask" user) (3 "B.Mask" user))
 (setup (pad_to_mask_clearance 0))
 (net 0 "") (net 1 "A") (net 2 "B")
)" + edge + "\n" + items + ")\n";
}

std::string track(double x0, double y0, double x1, double y1, double width, int net, const std::string& layer = "F.Cu") {
    std::ostringstream o;
    o << "(segment (start " << x0 << ' ' << y0 << ") (end " << x1 << ' ' << y1 << ") (width " << width
      << ") (layer \"" << layer << "\") (net " << net << "))\n";
    return o.str();
}

std::string via(double x, double y, double size, double drill, int net, const std::string& extra = "") {
    std::ostringstream o;
    o.precision(12);
    o << "(via (at " << x << ' ' << y << ") (size " << size << ") (drill " << drill
      << ") (layers \"F.Cu\" \"B.Cu\") " << extra << " (net " << net << "))\n";
    return o.str();
}

// An arc of net `net` about (cx, cy), from angle a0 to a1 in degrees.
std::string arc(double cx, double cy, double r, double a0, double a1, double width, int net) {
    std::ostringstream o;
    o.precision(12);
    const auto pt = [&](const char* name, double deg) {
        const double t = deg * std::acos(-1.0) / 180.0;
        o << '(' << name << ' ' << cx + r * std::cos(t) << ' ' << cy + r * std::sin(t) << ") ";
    };
    o << "(arc ";
    pt("start", a0);
    pt("mid", 0.5 * (a0 + a1));
    pt("end", a1);
    o << "(width " << width << ") (layer \"F.Cu\") (net " << net << "))\n";
    return o.str();
}

std::string footprint(const std::string& ref, double x, double y, const std::string& body) {
    std::ostringstream o;
    o << "(footprint \"t:" << ref << "\" (layer \"F.Cu\") (at " << x << ' ' << y << ") (property \"Reference\" \"" << ref
      << "\" (at 0 0) (layer \"F.SilkS\")) " << body << ")\n";
    return o.str();
}

std::string smd(const std::string& number, const std::string& shape, double x, double y, double w, double h, int net,
                const std::string& extra = "") {
    std::ostringstream o;
    o << "(pad \"" << number << "\" smd " << shape << " (at " << x << ' ' << y << ") (size " << w << ' ' << h
      << ") (layers \"F.Cu\") " << extra;
    if (net) o << " (net " << net << " \"" << (net == 1 ? "A" : "B") << "\")";
    o << ")";
    return o.str();
}

// A filled square zone from (x0, y0) to (x1, y1).
std::string zone(double x0, double y0, double x1, double y1, int net, bool filled = true) {
    std::ostringstream pts, o;
    pts << "(pts (xy " << x0 << ' ' << y0 << ") (xy " << x1 << ' ' << y0 << ") (xy " << x1 << ' ' << y1 << ") (xy " << x0
        << ' ' << y1 << "))";
    o << "(zone (net " << net << ") (net_name \"" << (net == 0 ? "" : net == 1 ? "A" : "B")
      << "\") (layer \"F.Cu\") (hatch edge 0.5) (connect_pads (clearance 0)) (min_thickness 0.1) (fill yes) (polygon "
      << pts.str() << ")";
    if (filled) o << " (filled_polygon (layer \"F.Cu\") " << pts.str() << ")";
    o << ")\n";
    return o.str();
}

FabCapabilityProfile jlc_profile() {
    // The gaps in the tests are for a limit of 127 um.
    FabCapabilityProfile p = *lookup_fab_capability_profile("jlcpcb_2l_standard");
    p.min_track_width_um = 127.0;
    p.min_copper_spacing_um = 127.0;
    return p;
}

FabProfileAuditReport audit(const std::string& items, const FabCapabilityProfile& profile = jlc_profile(),
                            const std::string& edge = kEdge) {
    return audit_board_fab_profile(read_kicad_pcb(board_text(items, edge)), profile);
}

std::vector<FabLimitFinding> findings(const FabProfileAuditReport& report, const std::string& code) {
    std::vector<FabLimitFinding> out;
    for (const auto& f : report.hard_limit_findings)
        if (f.code == code) out.push_back(f);
    return out;
}

const FabLimitGap* gap(const FabProfileAuditReport& report, const std::string& limit, const std::string& reason) {
    for (const auto& g : report.limits_not_checked)
        if (g.limit == limit && g.reason.find(reason) != std::string::npos) return &g;
    return nullptr;
}

const std::vector<std::string> kCodes = {"below_min_track_width", "copper_spacing_violation", "below_min_via_annular_ring",
                                         "copper_to_board_edge"};

struct CliRun {
    int rc = 0;
    std::string out, err, json, html;
    // The section finding_order has each finding of the other sections again.
    int count(const std::string& code) const {
        int n = 0;
        const std::string key = "\"code\":\"" + code + "\"";
        const auto order = json.find("\"finding_order\": "), next = json.find("\"finding_witnesses\": ");
        for (std::size_t at = json.find(key); at != std::string::npos; at = json.find(key, at + 1))
            if (at < order || at > next) ++n;
        return n;
    }
};

const std::string kLooseProject =
    R"({"board":{"design_settings":{"rules":{"min_track_width":0.01,"min_clearance":0.01,"min_via_annular_width":0.0,
"min_via_diameter":0.1,"min_through_hole_diameter":0.1,"min_copper_edge_clearance":0.0,"min_hole_clearance":0.0,
"min_hole_to_hole":0.0}},"meta":{"version":3}},"net_settings":{"classes":[{"name":"Default","clearance":0.01,
"track_width":0.05,"via_diameter":0.45,"via_drill":0.4}]}})";
// The rules agree with the limits of the profile.
const std::string kProfileProject =
    R"({"board":{"design_settings":{"rules":{"min_track_width":0.1,"min_clearance":0.1,"min_via_annular_width":0.05,
"min_via_diameter":0.45,"min_through_hole_diameter":0.3,"min_copper_edge_clearance":0.2,"min_hole_clearance":0.0,
"min_hole_to_hole":0.0}},"meta":{"version":3}},"net_settings":{"classes":[{"name":"Default","clearance":0.1,
"track_width":0.1,"via_diameter":0.45,"via_drill":0.3}]}})";

int process_id() {
#ifdef _WIN32
    return _getpid();
#else
    return static_cast<int>(getpid());
#endif
}

// Parallel tests are different processes, so each call has its own directory.
struct TempDir {
    std::filesystem::path path;
    TempDir() {
        static int calls = 0;
        path = std::filesystem::temp_directory_path() /
               ("kr_item329_" + std::to_string(process_id()) + "_" + std::to_string(++calls));
        std::filesystem::create_directories(path);
    }
    TempDir(const TempDir&) = delete;
    ~TempDir() {
        std::error_code ignored;
        std::filesystem::remove_all(path, ignored);
    }
};

CliRun run_audit(const std::string& items, const std::string& project,
                 const std::vector<std::string>& args = {"--fab-profile", "jlcpcb_2l_standard"}) {
    const TempDir temp;
    const auto& dir = temp.path;
    const auto pcb = dir / "limits.kicad_pcb", json = dir / "limits.json", html = dir / "limits.html";
    std::ofstream(pcb, std::ios::binary) << board_text(items);
    if (!project.empty()) std::ofstream(dir / "limits.kicad_pro", std::ios::binary) << project;
    std::vector<std::string> all = {"--pcb-in", pcb.string(), "--audit-board", "--audit-json", json.string(),
                                    "--report-html", html.string()};
    all.insert(all.end(), args.begin(), args.end());
    std::ostringstream out, err;
    CliRun run;
    run.rc = run_cli(all, out, err);
    run.out = out.str();
    run.err = err.str();
    for (const auto& [path, text] : {std::pair{json, &run.json}, std::pair{html, &run.html}}) {
        std::ifstream in(path, std::ios::binary);
        text->assign(std::istreambuf_iterator<char>(in), {});
    }
    return run;
}

// One defect of each type: width 0.05 mm, gap 0.05 mm, via ring 0.025 mm, 0.1 mm to the edge.
std::string defect_board() {
    return track(5, 5, 9, 5, 0.05, 1) + track(5, 5.15, 9, 5.15, 0.15, 2) + track(2, 0.175, 9, 0.175, 0.15, 2) +
           via(5, 15, 0.45, 0.40, 1);
}

}  // namespace

TEST_CASE("fab_board_limits: a board below four profile limits is not clean", "[fab_board_limits]") {
    const std::string project = GENERATE(std::string(), kProfileProject, kLooseProject);
    CAPTURE(project);
    const auto run = run_audit(defect_board(), project);
    CAPTURE(run.out, run.err);
    CHECK(run.rc == kExitDrcFailed);
    CHECK_THAT(run.out, ContainsSubstring("verdict=drc-failed") && ContainsSubstring("fab_limits=4 (1 not checked)"));
    for (const auto& code : kCodes) CHECK(run.count(code) == 1);
    CHECK_THAT(run.json, ContainsSubstring("\"hard_limit_count\":4") && ContainsSubstring("fab_limits_failed=4") &&
                             ContainsSubstring("\"all_limits_checked\":false") &&
                             ContainsSubstring("fab_profile.min_copper_to_vcut_edge"));
    for (const auto& code : kCodes) CHECK_THAT(run.html, ContainsSubstring(code));
}

TEST_CASE("fab_board_limits: each limit has a pass side and a fail side", "[fab_board_limits]") {
    struct Side {
        std::string code, items;
        double measured;  // 0: no finding
    };
    const auto side = GENERATE(
        Side{"below_min_track_width", track(5, 5, 9, 5, 0.0999, 1), 99.9},
        Side{"below_min_track_width", track(5, 5, 9, 5, 0.1, 1), 0},
        Side{"copper_spacing_violation", track(5, 5, 9, 5, 0.15, 1) + track(5, 5.2499, 9, 5.2499, 0.15, 2), 99.9},
        Side{"copper_spacing_violation", track(5, 5, 9, 5, 0.15, 1) + track(5, 5.25, 9, 5.25, 0.15, 2), 0},
        Side{"below_min_via_annular_ring", via(5, 15, 0.4998, 0.40, 1), 49.9},
        Side{"below_min_via_annular_ring", via(5, 15, 0.5, 0.40, 1), 0},
        Side{"copper_to_board_edge", track(2, 0.2749, 9, 0.2749, 0.15, 2), 199.9},
        Side{"copper_to_board_edge", track(2, 0.275, 9, 0.275, 0.15, 2), 0});
    const std::string project = GENERATE(std::string(), kProfileProject, kLooseProject);
    CAPTURE(side.code, side.items, project);
    const auto run = run_audit(side.items, project);
    CAPTURE(run.out);
    for (const auto& code : kCodes) CHECK(run.count(code) == (code == side.code && side.measured > 0 ? 1 : 0));
    if (side.measured > 0) {
        CHECK(run.rc == kExitDrcFailed);
        const auto report = audit(side.items, *lookup_fab_capability_profile("jlcpcb_2l_standard"));
        REQUIRE(report.hard_limit_findings.size() == 1);
        CHECK(report.hard_limit_findings[0].measured_um == Approx(side.measured).margin(1e-3));
    } else {
        CHECK(run.rc == kExitOk);
        CHECK_THAT(run.out, ContainsSubstring("verdict=complete-clean") && ContainsSubstring("fab_limits=0 (1 not checked)"));
    }
}

TEST_CASE("fab_board_limits: the default profile is only a reference", "[fab_board_limits]") {
    const auto run = run_audit(track(5, 5, 9, 5, 0.05, 1), "", {});
    CHECK(run.rc == kExitOk);
    CHECK_THAT(run.out, ContainsSubstring("fab_limits=1 (1 not checked)"));
    CHECK_THAT(run.json, ContainsSubstring("fab_reference_limit_findings=1"));
}

TEST_CASE("fab_board_limits: spacing uses the exact copper shapes", "[fab_board_limits]") {
    struct Pair {
        const char* name;
        std::string items;
        double gap;  // um; negative: no finding
    };
    const double diagonal = std::sqrt(0.5);
    const auto pair = GENERATE_COPY(
        Pair{"track and arc", track(4, 8.1, 12, 8.1, 0.2, 2) + arc(8, 10, 1.6, 180, 360, 0.2, 1), 100},
        Pair{"arc and via", arc(8, 10, 2, 0, 90, 0.2, 1) + via(8 + 2.4 * diagonal, 10 + 2.4 * diagonal, 0.5, 0.2, 2), 50},
        Pair{"two arcs", arc(6, 10, 2, -60, 60, 0.2, 1) + arc(10.25, 10, 2, 120, 240, 0.2, 2), 50},
        Pair{"arc and square pad", arc(8, 10, 2, 0, 90, 0.2, 1) + footprint("U1", 8, 12.65, smd("1", "rect", 0, 0, 1, 1, 2)), 50},
        Pair{"square pad and arc end inside it",
             arc(8, 10, 2, 0, 90, 0.2, 1) + footprint("U1", 8, 12, smd("1", "rect", 0, 0, 1, 1, 2)), 0},
        // The corner of the bounding rectangle is 70.7 um from the track. The round corner is farther.
        Pair{"track and the round corner of a pad",
             footprint("U1", 5, 5, smd("1", "roundrect", 0, 0, 1, 1, 1, "(roundrect_rratio 0.25)")) +
                 track(5.6 + 0.0707, 5.5 + 0.0707, 6.5, 6.4, 0.15, 2), -1},
        Pair{"track and the square corner of a pad",
             footprint("U1", 5, 5, smd("1", "rect", 0, 0, 1, 1, 1)) + track(5.65, 5.5, 5.65, 7, 0.2, 2), 50},
        Pair{"track and zone", zone(2, 2, 6, 6, 1) + track(6.15, 3, 6.15, 5, 0.2, 2), 50},
        Pair{"two zones", zone(2, 2, 6, 6, 1) + zone(6.05, 2, 9, 6, 2), 50},
        Pair{"a zone in a zone of a different net", zone(2, 2, 12, 12, 1) + zone(6, 6, 8, 8, 2), 0},
        Pair{"a via in a zone of a different net", zone(2, 2, 12, 12, 1) + via(7, 7, 0.6, 0.3, 2), 0},
        Pair{"a via in a zone of its net", zone(2, 2, 12, 12, 1) + via(7, 7, 0.6, 0.3, 1), -1},
        Pair{"two zones without a net", zone(2, 2, 6, 6, 0) + zone(6.05, 2, 9, 6, 0), 50},
        Pair{"two tracks without a net", track(5, 5, 9, 5, 0.15, 0) + track(5, 5.2, 9, 5.2, 0.15, 0), 50},
        Pair{"tracks on two layers", track(5, 5, 9, 5, 0.15, 1) + track(5, 5.2, 9, 5.2, 0.15, 2, "B.Cu"), -1},
        Pair{"pads with one number", footprint("U1", 5, 5, smd("1", "rect", 0, 0, 1, 1, 0) + smd("1", "rect", 1.05, 0, 1, 1, 0)), -1},
        Pair{"pads with two numbers", footprint("U1", 5, 5, smd("1", "rect", 0, 0, 1, 1, 0) + smd("2", "rect", 1.05, 0, 1, 1, 0)), 50});
    CAPTURE(pair.name);
    const auto report = audit(pair.items);
    const auto found = findings(report, "copper_spacing_violation");
    REQUIRE(found.size() == (pair.gap < 0 ? 0 : 1));
    if (!found.empty()) CHECK(found[0].measured_um == Approx(pair.gap).margin(0.01));
    CHECK(report.spacing_objects_checked == 2);
}

TEST_CASE("fab_board_limits: a finding names the objects and the middle of the gap", "[fab_board_limits]") {
    const auto found = findings(audit(track(5, 5, 9, 5, 0.2, 1) + via(7, 5.45, 0.6, 0.3, 2)), "copper_spacing_violation");
    REQUIRE(found.size() == 1);
    CHECK(found[0].subject == "track:A");
    CHECK(found[0].other == "via:B");
    CHECK(found[0].layer == "F.Cu");
    CHECK(found[0].x_um == Approx(7000));
    CHECK(found[0].y_um == Approx(5125));
}

TEST_CASE("fab_board_limits: a net tie joins only the nets of its pads", "[fab_board_limits]") {
    const std::string pads = smd("1", "rect", 0, 0, 1, 1, 1) + smd("2", "rect", 1, 0, 1, 1, 2);
    const auto tie = audit(footprint("NT1", 5, 5, "(net_tie_pad_groups \"1, 2\") " + pads) + track(5, 5, 6, 5, 0.2, 2));
    CHECK(findings(tie, "copper_spacing_violation").empty());
    REQUIRE(gap(tie, "min_copper_spacing", "net tie"));
    CHECK(gap(tie, "min_copper_spacing", "net tie")->count == 2);
    CHECK(findings(audit(footprint("NT1", 5, 5, pads)), "copper_spacing_violation").size() == 1);
    // A track without a net is not a part of the tie.
    const auto other = audit(footprint("NT1", 5, 5, "(net_tie_pad_groups \"1, 2\") " + pads) + track(5, 5.7, 6, 5.7, 0.3, 0));
    CHECK(findings(other, "copper_spacing_violation").size() == 2);
}

TEST_CASE("fab_board_limits: the edge check reads curves, footprint edges and castellated pads", "[fab_board_limits]") {
    const std::string circle =
        R"((gr_circle (center 10 10) (end 18 10) (stroke (width 0.05) (type solid)) (fill none) (layer "Edge.Cuts")))";
    const auto near = findings(audit(via(17.6, 10, 0.6, 0.3, 1), jlc_profile(), circle), "copper_to_board_edge");
    REQUIRE(near.size() == 1);
    CHECK(near[0].measured_um == Approx(100).margin(0.01));
    CHECK(near[0].other == "Edge.Cuts");
    CHECK(findings(audit(via(17.49, 10, 0.6, 0.3, 1), jlc_profile(), circle), "copper_to_board_edge").empty());

    const std::string slot =
        footprint("H1", 10, 10, R"((fp_line (start -1 0) (end 1 0) (stroke (width 0.05) (type solid)) (layer "Edge.Cuts")))");
    CHECK(findings(audit(slot + track(9, 10.2, 11, 10.2, 0.2, 1)), "copper_to_board_edge").size() == 1);

    const std::string pad = footprint("J1", 0, 10, smd("1", "rect", 0, 0, 1, 1, 1, "(property pad_prop_castellated)"));
    const auto castellated = audit(pad);
    CHECK(findings(castellated, "copper_to_board_edge").empty());
    CHECK(gap(castellated, "min_copper_to_routed_edge", "Castellated"));

    const auto no_edge = audit(via(5, 5, 0.6, 0.3, 1), jlc_profile(), "");
    REQUIRE(gap(no_edge, "min_copper_to_routed_edge", "no supported Edge.Cuts"));
    CHECK_FALSE(gap(no_edge, "min_copper_to_routed_edge", "no supported Edge.Cuts")->partial);
}

TEST_CASE("fab_board_limits: a limit without a value is in the list of limits not checked", "[fab_board_limits]") {
    FabCapabilityProfile empty;
    CHECK_FALSE(empty.min_via_annular_ring_um);
    CHECK_FALSE(empty.min_copper_to_routed_edge_um);
    CHECK_FALSE(empty.min_copper_to_vcut_edge_um);
    const auto report = audit(defect_board(), empty);
    CHECK(report.board_limit_failures() == 0);
    for (const char* limit : {"min_track_width", "min_copper_spacing", "min_via_annular_ring", "min_copper_to_routed_edge",
                              "min_copper_to_vcut_edge"}) {
        CAPTURE(limit);
        REQUIRE(gap(report, limit, "gives no value"));
        CHECK_FALSE(gap(report, limit, "gives no value")->partial);
    }
    const std::string json = format_fab_profile_audit_json(report);
    CHECK_THAT(json, ContainsSubstring("\"min_via_annular_ring\":null"));

    for (const char* id : {"jlcpcb_2l_standard", "jlcpcb_4l_standard", "jlcpcb_6l_standard", "jlcpcb_8l_hdi",
                           "2026-standard-2layer", "2026-standard-multilayer"}) {
        const auto p = *lookup_fab_capability_profile(id);
        CAPTURE(id);
        CHECK(p.min_via_annular_ring_um == 50.0);
        CHECK(p.min_copper_to_routed_edge_um == 200.0);
        CHECK(p.min_copper_to_vcut_edge_um == 400.0);
    }
    const auto osh2 = *lookup_fab_capability_profile("oshpark_2l"), osh4 = *lookup_fab_capability_profile("oshpark_4l");
    CHECK(osh2.min_via_annular_ring_um == 127.0);
    CHECK(osh4.min_via_annular_ring_um == 101.6);
    CHECK(osh2.min_copper_to_routed_edge_um == 381.0);
    CHECK(osh4.min_copper_to_routed_edge_um == 381.0);
    CHECK_FALSE(osh2.min_copper_to_vcut_edge_um);
    CHECK_FALSE(osh4.min_copper_to_vcut_edge_um);
}

TEST_CASE("fab_board_limits: copper that the audit does not check is in the report", "[fab_board_limits]") {
    const std::string items =
        zone(2, 2, 6, 6, 1) + zone(10, 2, 12, 6, 2, false) +
        R"((gr_text "R1" (at 15 15) (layer "F.Cu") (effects (font (size 1 1) (thickness 0.15)))))" +
        via(15, 5, 0.6, 0.3, 1, "(remove_unused_layers yes) (keep_end_layers yes)") +
        footprint("U1", 15, 10, smd("1", "circle", 0, 0, 1, 1, 1, "(padstack (mode front_inner_back) (layer \"B.Cu\" (shape circle) (size 2 2)))"));
    const auto report = audit(items);
    CHECK(gap(report, "min_track_width", "zones and teardrops"));
    for (const char* limit : {"min_copper_spacing", "min_copper_to_routed_edge"}) {
        for (const char* reason : {"graphics and text", "without a saved fill", "different shape on each layer", "unused lands"}) {
            CAPTURE(limit, reason);
            const auto* g = gap(report, limit, reason);
            REQUIRE(g);
            CHECK(g->partial);
            CHECK(g->count == 1);
        }
    }
    CHECK_THAT(format_fab_profile_audit_json(report), ContainsSubstring(R"({"limit":"min_copper_spacing","partial":true,"count":1,)"));
    UnifiedAuditOptions options;
    options.board_audit.fab_profile = jlc_profile();
    const auto result = run_unified_board_audit(read_kicad_pcb(board_text(items)), nullptr, options);
    CHECK_THAT(render_unified_audit_html(result), ContainsSubstring("Limits Not Checked") &&
                                                      ContainsSubstring("Copper graphics and text are not checked") &&
                                                      ContainsSubstring("Partly checked"));
    // A partial check is not a check that did not run.
    CHECK(std::find(result.verdict.checks_not_run.begin(), result.verdict.checks_not_run.end(),
                    "fab_profile.min_copper_spacing") == result.verdict.checks_not_run.end());
}

TEST_CASE("fab_board_limits: the order of the file does not change the report", "[fab_board_limits]") {
    std::vector<std::string> items = {
        track(5, 5, 9, 5, 0.05, 1), track(5, 5.1, 9, 5.1, 0.05, 2), track(5, 5.2, 9, 5.2, 0.1, 1),
        via(5, 12, 0.45, 0.40, 1), via(5, 15, 0.6, 0.40, 1), via(5.65, 15, 0.6, 0.40, 2), zone(2, 14, 8, 16, 2),
        arc(12, 12, 2, 0, 90, 0.1, 1), arc(12, 12, 2.15, 0, 90, 0.1, 2),
        footprint("U1", 12, 5, smd("1", "rect", 0, 0, 1, 1, 1) + smd("2", "rect", 1.05, 0, 1, 1, 2))};
    const auto text = [&] {
        std::string all;
        for (const auto& i : items) all += i;
        return format_fab_profile_audit_json(audit(all));
    };
    const std::string first = text();
    CHECK_THAT(first, ContainsSubstring("copper_spacing_violation"));
    for (std::size_t n = 0; n < items.size(); ++n) {
        std::rotate(items.begin(), items.begin() + 1, items.end());
        CHECK(text() == first);
    }
    std::reverse(items.begin(), items.end());
    CHECK(text() == first);
}

TEST_CASE("fab_board_limits: a Gerber export gives the same width and spacing result", "[fab_board_limits]") {
    const double width = GENERATE(0.05, 0.15), space = GENERATE(0.05, 0.15);
    CAPTURE(width, space);
    // A track between two round pads, and a second track beside it.
    const double y = 5 + 0.5 * width + space + 0.1;
    const auto pad = [](const char* ref, double x) { return footprint(ref, x, 5, smd("1", "circle", 0, 0, 1, 1, 1)); };
    const auto board = audit(pad("J1", 5) + pad("J2", 12) + track(5, 5, 12, 5, width, 1) + track(7, y, 10, y, 0.2, 2));

    const auto num = [](double mm) { return std::to_string(std::llround(mm * 1e6)); };
    GerberPackage pkg;
    pkg.job_path = "manifest.json";
    pkg.job_text = R"({"manifest_version": 1, "unit": "mm", "copper_layers": ["F.Cu", "B.Cu"], "files": [
        {"path": "f.gtl", "role": "copper", "layer": "F.Cu", "copper_index": 0},
        {"path": "b.gbl", "role": "copper", "layer": "B.Cu", "copper_index": 1},
        {"path": "p.gm1", "role": "profile"}]})";
    const std::string head = "%FSLAX46Y46*%\n%MOMM*%\n%TF.SameCoordinates,L329*%\n";
    pkg.files["p.gm1"] = head + "%TF.FileFunction,Profile,NP*%\n%ADD10C,0.1*%\nD10*\nG01*\nX0Y0D02*\nX20000000Y0D01*\n"
                                "X20000000Y20000000D01*\nX0Y20000000D01*\nX0Y0D01*\nM02*\n";
    pkg.files["b.gbl"] = head + "%TF.FileFunction,Copper,L2,Bot*%\n%ADD10C,1.0*%\nM02*\n";
    std::ostringstream f;
    f << head << "%TF.FileFunction,Copper,L1,Top*%\n%TA.AperFunction,SMDPad,CuDef*%\n%ADD10C,1.0*%\n"
      << "%TA.AperFunction,Conductor*%\n%ADD11C," << width << "*%\n%ADD12C,0.2*%\n%LPD*%\n%TO.N,A*%\nD10*\n"
      << "X5000000Y5000000D03*\nX12000000Y5000000D03*\nD11*\nG01*\nX5000000Y5000000D02*\nX12000000Y5000000D01*\n"
      << "%TO.N,B*%\nD12*\nX7000000Y" << num(y) << "D02*\nX10000000Y" << num(y) << "D01*\nM02*\n";
    pkg.files["f.gtl"] = f.str();
    const auto gerber = audit_gerber_fab_profile(read_gerber_package(pkg), jlc_profile());

    CHECK(findings(board, "below_min_track_width").size() == (width < 0.127 ? 1 : 0));
    REQUIRE(gerber.eroded_connectivity);
    CHECK(gerber.eroded_connectivity->passed() == (width > 0.127));
    const auto a = findings(board, "copper_spacing_violation"), b = findings(gerber, "copper_spacing_violation");
    REQUIRE(a.size() == (space < 0.127 ? 1 : 0));
    REQUIRE(b.size() == a.size());
    if (!a.empty()) CHECK(a[0].measured_um == Approx(b[0].measured_um).margin(0.5));
    CHECK(gap(gerber, "min_via_annular_ring", "does not make this check"));
}

TEST_CASE("fab_board_limits: the distance between two arcs is exact", "[fab_board_limits]") {
    const auto make = [](double cx, double cy, double r, double a0, double sweep) {
        KiCadArc a;
        const auto pt = [&](double deg) {
            const double t = deg * std::acos(-1.0) / 180.0;
            return Vec2{cx + r * std::cos(t), cy + r * std::sin(t)};
        };
        a.start_um = pt(a0);
        a.mid_um = pt(a0 + 0.5 * sweep);
        a.end_um = pt(a0 + sweep);
        return a;
    };
    // Facing, crossing, nested, concentric and separate arcs, and arcs of more than 180 degrees.
    std::vector<KiCadArc> arcs;
    for (int i = 0; i < 24; ++i)
        arcs.push_back(make(700.0 * (i % 5), 450.0 * (i % 3), 300.0 + 170.0 * (i % 4), 47.0 * i, (i % 2 ? -1 : 1) * (40.0 + 11.0 * i)));
    KiCadArc straight;
    straight.start_um = {0, 0};
    straight.mid_um = {500, 0};
    straight.end_um = {1000, 0};
    arcs.push_back(straight);
    for (const auto& a : arcs) {
        for (const auto& b : arcs) {
            double sampled = std::numeric_limits<double>::infinity();
            for (int i = 0; i <= 2000; ++i) sampled = std::min(sampled, b.distance_um(a.point_at(i / 2000.0)));
            const double exact = a.arc_distance_um(b);
            CHECK(exact <= sampled + 1e-6);
            CHECK(exact >= sampled - 3.0);  // half the step between samples
            CHECK(exact == Approx(b.arc_distance_um(a)).margin(1e-6));
        }
    }
}

TEST_CASE("fab_board_limits: the ring of a component hole uses the hole shape, the rotation and the offset", "[fab_board_limits]") {
    struct Hole {
        const char* name;
        std::string pad;   // after the pad number
        double ring;       // um
    };
    const std::string poly = "(options (clearance outline) (anchor circle)) (primitives (gr_poly (pts (xy -1 -1) (xy 1 -1) (xy 1 1) "
                             "(xy -1 1)) (width 0) (fill yes)))";
    const auto hole = GENERATE_COPY(
        Hole{"round hole", "circle (at 0 0) (size 1.2 1.2) (drill 1)", 100},
        Hole{"oval hole along x", "oval (at 0 0) (size 2.2 1.2) (drill oval 2 1)", 100},
        Hole{"oval hole along y", "oval (at 0 0) (size 1.2 2.2) (drill oval 1 2)", 100},
        Hole{"oval hole across the pad", "rect (at 0 0) (size 2.2 1.2) (drill oval 0.8 1.1)", 50},
        Hole{"the end of an oval hole", "rect (at 0 0) (size 2.1 3) (drill oval 2 1)", 50},
        Hole{"rotated pad", "oval (at 0 0 90) (size 2.2 1.2) (drill oval 2 1)", 100},
        Hole{"rotated pad with an offset", "rect (at 0 0 30) (size 2 2) (drill 1 (offset 0.42 0))", 80},
        Hole{"offset along y", "circle (at 0 0) (size 2 2) (drill 1 (offset 0 0.4))", 100},
        Hole{"offset of an oval hole", "oval (at 0 0 90) (size 3 1.6) (drill oval 2 1 (offset 0.42 0))", 80},
        Hole{"round corner", "roundrect (at 0 0) (size 1.2 1.2) (drill 1 (offset 0 0)) (roundrect_rratio 0.25)", 100},
        Hole{"hole in a round corner", "roundrect (at 0 0) (size 2 2) (drill 1 (offset 0.3 0.4)) (roundrect_rratio 0.5)", 0},
        Hole{"trapezoid", "trapezoid (at 0 0) (size 1.2 1.2) (rect_delta 0 0) (drill 1)", 100},
        Hole{"hole out of the copper", "rect (at 0 0) (size 1 1) (drill 1 (offset 2 0))", 0});
    CAPTURE(hole.name);
    const double turn = GENERATE(0.0, 90.0, 37.0);
    const auto text = [&](const std::string& pad) {
        // The angle of a pad in the file includes the angle of its footprint.
        std::string body = pad;
        const auto at = body.find("(at 0 0") + 7, end = body.find(')', at);
        const double own = at == end ? 0.0 : std::stod(body.substr(at, end - at));
        std::ostringstream angle, fp;
        angle << ' ' << own + turn;
        body.replace(at, end - at, angle.str());
        fp << "(footprint \"t:J\" (layer \"F.Cu\") (at 10 10 " << turn
           << ") (property \"Reference\" \"J1\" (at 0 0) (layer \"F.SilkS\")) (pad \"1\" thru_hole " << body
           << " (layers \"*.Cu\" \"*.Mask\") (net 1 \"A\")))\n";
        return fp.str();
    };
    auto profile = jlc_profile();
    profile.min_pth_annular_ring_um = hole.ring + 0.01;
    const auto below = findings(audit(text(hole.pad), profile), "below_min_pth_annular_ring");
    REQUIRE(below.size() == 1);
    CHECK(below[0].measured_um == Approx(hole.ring).margin(1e-3));
    if (hole.ring > 0) {
        profile.min_pth_annular_ring_um = hole.ring - 0.01;
        CHECK(findings(audit(text(hole.pad), profile), "below_min_pth_annular_ring").empty());
    }
    // One shape of a custom pad gives the ring. If no shape gives it, the report lists the pad.
    profile.min_pth_annular_ring_um = 499;
    const auto custom = text("custom (at 0 0) (size 1.2 1.2) (drill 1) " + poly);
    CHECK_FALSE(gap(audit(custom, profile), "min_pth_annular_ring", "custom pad"));
    profile.min_pth_annular_ring_um = 501;
    const auto unknown = audit(custom, profile);
    CHECK(findings(unknown, "below_min_pth_annular_ring").empty());
    REQUIRE(gap(unknown, "min_pth_annular_ring", "custom pad"));
    CHECK(gap(unknown, "min_pth_annular_ring", "custom pad")->count == 1);
}

TEST_CASE("fab_board_limits: a board with 1 layer or 3 layers uses the limits for its layer count", "[fab_board_limits]") {
    // The limits are 100 um on 1 or 2 layers and 90 um on 3 layers. 0 layers: a board without a layer list.
    const auto [layers, copper_limit, pin_limit] =
        GENERATE(std::tuple{0, 100.0, 180.0}, std::tuple{1, 100.0, 0.0}, std::tuple{2, 100.0, 180.0}, std::tuple{3, 90.0, 150.0});
    CAPTURE(layers);
    const auto board = [&](const std::string& items) {
        std::string text = board_text(items);
        const std::string two = R"((0 "F.Cu" signal) (2 "B.Cu" signal))";
        const auto at = text.find(two);
        REQUIRE(at != std::string::npos);
        text.replace(at, two.size(), layers == 0   ? ""
                                     : layers == 1 ? R"((0 "F.Cu" signal))"
                                     : layers == 2 ? two
                                                   : R"((0 "F.Cu" signal) (4 "In1.Cu" signal) (2 "B.Cu" signal))");
        auto pcb = read_kicad_pcb(text);
        REQUIRE(static_cast<int>(pcb.copper_layer_names().size()) == layers);
        return pcb;
    };
    const auto pin = [&](double ring_um) {
        return footprint("J1", 14, 14, "(pad \"1\" thru_hole circle (at 0 0) (size " + std::to_string(1.0 + 0.002 * ring_um) +
                                           " " + std::to_string(1.0 + 0.002 * ring_um) +
                                           ") (drill 1) (layers \"*.Cu\" \"*.Mask\") (net 1 \"A\"))");
    };
    const auto run = [&](const std::string& items) {
        const auto pcb = board(items);
        return audit_board_fab_profile(pcb, default_fab_capability_profile(layers));
    };
    // `width` and `gap` in um.
    const auto copper = [&](double width, double gap_um) {
        return track(5, 5, 9, 5, width / 1000, 1) + track(5, 5 + (width + gap_um) / 1000, 9, 5 + (width + gap_um) / 1000, width / 1000, 2);
    };
    const auto above = run(copper(copper_limit + 2, copper_limit + 2) + track(2, 0.31, 9, 0.31, 0.2, 1));
    CHECK(above.board_limit_failures() == 0);
    const auto below = run(copper(copper_limit - 2, copper_limit - 2) + track(2, 0.29, 9, 0.29, 0.2, 1));
    CHECK(findings(below, "below_min_track_width").size() == 2);
    REQUIRE(findings(below, "copper_spacing_violation").size() == 1);
    CHECK(findings(below, "copper_spacing_violation")[0].limit_um == copper_limit);
    REQUIRE(findings(below, "copper_to_board_edge").size() == 1);
    CHECK(findings(below, "copper_to_board_edge")[0].limit_um == 200.0);

    // The page gives no ring limit for 1 layer: no finding, and the report lists the two limits.
    const std::string small_rings = via(5, 15, 0.45, 0.40, 1) + pin(pin_limit > 0 ? pin_limit - 1 : 10);
    const auto rings = run(small_rings);
    const bool has_limit = layers != 1;
    CHECK(findings(rings, "below_min_via_annular_ring").size() == (has_limit ? 1 : 0));
    CHECK(findings(rings, "below_min_pth_annular_ring").size() == (has_limit ? 1 : 0));
    if (has_limit) CHECK(findings(run(pin(pin_limit + 1)), "below_min_pth_annular_ring").empty());
    for (const char* limit : {"min_via_annular_ring", "min_pth_annular_ring"}) {
        const auto* g = gap(rings, limit, "no ring limit for a board with 1 copper layer");
        REQUIRE((g != nullptr) == !has_limit);
        if (g) CHECK((!g->partial && g->count == 1));
    }
    const auto* drill = gap(rings, "min_via_drill", "for 2 or more copper layers");
    REQUIRE((drill != nullptr) == !has_limit);
    if (drill) CHECK((drill->partial && drill->count == 2));
    CHECK_FALSE(gap(run(copper(200, 200)), "min_via_drill", ""));

    UnifiedAuditOptions opt;
    opt.board_audit.fab_profile = default_fab_capability_profile(layers);
    const auto verdict = run_unified_board_audit(board(small_rings), nullptr, opt).verdict;
    for (const char* limit : {"fab_profile.min_via_annular_ring", "fab_profile.min_pth_annular_ring"}) {
        CHECK(std::count(verdict.checks_not_run.begin(), verdict.checks_not_run.end(), limit) == (has_limit ? 0 : 1));
    }
    // The supplier values are for the built-in profiles. The limits of the caller apply to each layer count.
    auto own = default_fab_capability_profile(layers);
    own.ring_and_drill_min_layers = 0;
    own.min_pth_annular_ring_um = 180;
    CHECK(findings(audit_board_fab_profile(board(small_rings), own), "below_min_pth_annular_ring").size() == 1);
}

TEST_CASE("fab_board_limits: an outline that is not closed is not a pass", "[fab_board_limits]") {
    const auto line = [](double x0, double y0, double x1, double y1) {
        std::ostringstream o;
        o << "(gr_line (start " << x0 << ' ' << y0 << ") (end " << x1 << ' ' << y1
          << ") (stroke (width 0.05) (type solid)) (layer \"Edge.Cuts\"))\n";
        return o.str();
    };
    // Three sides of the board in mixed directions. The left side comes last.
    const std::string three = line(0, 0, 20, 0) + line(20, 20, 20, 0) + line(20, 20, 0, 20);
    const std::string curve = "(stroke (width 0.05) (type solid)) (layer \"Edge.Cuts\"))\n";
    const char* const outside = "are not in the box of a closed contour";
    struct Outline {
        const char* name;
        std::string edge;
        int broken;    // contours with a free end or a branch
        bool partial;  // each of them is in the box of a closed contour
        const char* reason = "in the box of a closed contour";
    };
    const auto outline = GENERATE_COPY(
        Outline{"rectangle", kEdge, 0, true},
        Outline{"four lines", three + line(0, 0, 0, 20), 0, true},
        Outline{"a gap of 10 um", three + line(0, 0.01, 0, 20), 0, true},
        Outline{"gaps on the two ends", three + line(0, 0.006, 0, 19.992), 0, true},
        Outline{"a side that is a straight arc", three + "(gr_arc (start 0 20) (mid 0 10) (end 0 0) " + curve, 0, true},
        Outline{"a line without a length", three + line(0, 0, 0, 20) + line(0, 0, 0, 0), 0, true},
        Outline{"the nearest ends join first", three + line(0, 20, 0.001, 0) + line(-0.008, 0, 5, 5), 1, true},
        Outline{"a rectangle and a circle", kEdge + "(gr_circle (center 5 15) (end 6 15) " + curve, 0, true},
        Outline{"three sides", three, 1, false, "Each Edge.Cuts contour"},
        Outline{"a gap of 11 um", three + line(0, 0.011, 0, 20), 1, false, "Each Edge.Cuts contour"},
        Outline{"a branch", three + line(0, 0, 0, 20) + line(20, 20, 12, 12), 1, false, "Each Edge.Cuts contour"},
        Outline{"a line from corner to corner", three + line(0, 0, 0, 20) + line(0, 0, 20, 20), 1, false, "Each Edge.Cuts contour"},
        Outline{"one short line", line(0, 0, 0.008, 0), 1, false, "Each Edge.Cuts contour"},
        Outline{"a rectangle and a line", kEdge + line(14, 5, 14, 9), 1, true},
        Outline{"a rectangle and two lines", kEdge + line(14, 5, 14, 9) + line(16, 5, 16, 9), 2, true},
        Outline{"three sides round a circle", three + "(gr_circle (center 5 15) (end 6 15) " + curve, 1, false, outside},
        Outline{"three sides round a rectangle", three + "(gr_rect (start 5 5) (end 9 9) (fill none) " + curve, 1, false, outside},
        Outline{"a rectangle and a line outside it", kEdge + line(24, 5, 24, 9), 1, false, outside},
        Outline{"a line that leaves the rectangle", kEdge + line(14, 5, 24, 5), 1, false, outside},
        Outline{"a line 10 um over the side", kEdge + line(14, 5, 20.0099, 5), 1, true},
        Outline{"a line 11 um over the side", kEdge + line(14, 5, 20.011, 5), 1, false, outside},
        Outline{"one line inside and one outside", kEdge + line(14, 5, 14, 9) + line(24, 5, 24, 9), 2, false, outside},
        Outline{"a line from one rectangle to a second one",
                kEdge + "(gr_rect (start 25 0) (end 35 20) (fill none) " + curve + line(14, 5, 30, 5), 1, false, outside},
        Outline{"an arc that leaves the rectangle",
                kEdge + "(gr_arc (start 18 5) (mid 23 10) (end 18 15) " + curve, 1, false, outside},
        Outline{"a line in the curve of a closed contour",
                line(10, 5, 10, 15) + "(gr_arc (start 10 15) (mid 15 10) (end 10 5) " + curve + line(12, 9, 12, 11), 1, true});
    CAPTURE(outline.name);
    // The track goes across the position of the left side.
    const auto pcb = read_kicad_pcb(board_text(track(0, 8, 0, 12, 0.2, 1), outline.edge));
    UnifiedAuditOptions opt;
    opt.board_audit.fab_profile = jlc_profile();
    const auto result = run_unified_board_audit(pcb, nullptr, opt);
    const auto& report = result.board_audit.fab_profile;
    const auto* g = gap(report, "min_copper_to_routed_edge", "a free end or a branch");
    REQUIRE((g != nullptr) == (outline.broken > 0));
    if (g) {
        CHECK(g->count == outline.broken);
        CHECK(g->partial == outline.partial);
        CHECK_THAT(g->reason, ContainsSubstring(outline.reason));
    }
    const auto& not_run = result.verdict.checks_not_run;
    CHECK(std::count(not_run.begin(), not_run.end(), "fab_profile.min_copper_to_routed_edge") == (outline.partial ? 0 : 1));

    // The check still uses the lines that exist, also the lines of an open contour.
    const auto near_line = [&](double x, double y0, double y1, const std::string& edge) {
        return findings(audit(track(x, y0, x, y1, 0.2, 1), jlc_profile(), edge), "copper_to_board_edge").size();
    };
    CHECK(near_line(19.8, 8, 12, three) == 1);
    CHECK(near_line(14.2, 6, 8, kEdge + line(14, 5, 14, 9)) == 1);
}

TEST_CASE("fab_board_limits: a rounded rectangle has its corner arcs", "[fab_board_limits]") {
    // A rectangle round the position (10, 10), in the board or in a footprint with a rotation.
    struct Place {
        const char* kind;
        double angle;
    };
    const auto place = GENERATE(Place{"gr_rect", 0}, Place{"fp_rect", 0}, Place{"fp_rect", 90}, Place{"fp_rect", 37});
    CAPTURE(place.kind, place.angle);
    const bool in_footprint = std::string(place.kind) == "fp_rect";
    const auto rect = [&](double x0, double y0, double x1, double y1, const std::string& radius) {
        std::ostringstream o;
        const double shift = in_footprint ? 0 : 10;
        o << std::setprecision(10) << '(' << place.kind << " (start " << x0 + shift << ' ' << y0 + shift << ") (end " << x1 + shift
          << ' ' << y1 + shift << ") " << radius << " (stroke (width 0.05) (type solid)) (fill none) (layer \"Edge.Cuts\"))";
        if (!in_footprint) return o.str();
        std::ostringstream f;
        f << "(footprint \"t:E\" (layer \"F.Cu\") (at 10 10 " << place.angle << ") " << o.str() << ")\n";
        return f.str();
    };
    // A track to (10, 10) from a position in the rectangle.
    const auto to_center = [&](double x, double y) {
        const double a = place.angle * std::numbers::pi / 180;
        return track(10 + x * std::cos(a) + y * std::sin(a), 10 - x * std::sin(a) + y * std::cos(a), 10, 10, 0.2, 1);
    };
    const auto hits = [&](const std::string& items, const std::string& edge, int edges) {
        const auto report = audit(items, jlc_profile(), edge);
        CHECK(report.board_edges_checked == edges);
        CHECK(gap(report, "min_copper_to_routed_edge", "") == nullptr);  // the contour is closed
        return findings(report, "copper_to_board_edge");
    };
    // The end of the track has this gap to the arc with the radius r and the center (cx, cy).
    const auto at_arc = [&](double cx, double cy, double r, double gap_mm) {
        const double d = (r - gap_mm - 0.1) * std::sqrt(0.5);
        return to_center(cx + std::copysign(d, cx), cy + std::copysign(d, cy));
    };

    struct Ends {
        double x0, y0, x1, y1;
    };
    for (const Ends e : {Ends{-10, -10, 10, 10}, Ends{10, 10, -10, -10}, Ends{10, -10, -10, 10}, Ends{-10, 10, 10, -10}}) {
        CAPTURE(e.x0, e.y0);
        const auto edge = rect(e.x0, e.y0, e.x1, e.y1, "(radius 5)");
        for (const double sx : {-1.0, 1.0}) {
            for (const double sy : {-1.0, 1.0}) {
                CAPTURE(sx, sy);
                const auto cut = hits(to_center(9.5 * sx, 9.5 * sy), edge, 8);
                REQUIRE(cut.size() == 1);
                CHECK(cut[0].measured_um == Approx(0).margin(1e-6));
                const auto near = hits(at_arc(5 * sx, 5 * sy, 5, 0.199), edge, 8);
                REQUIRE(near.size() == 1);
                CHECK(near[0].measured_um == Approx(199).margin(0.2));
                CHECK(hits(at_arc(5 * sx, 5 * sy, 5, 0.201), edge, 8).empty());
            }
        }
        // Without a radius, the same copper is on the board.
        CHECK(hits(to_center(9.5, 9.5), rect(e.x0, e.y0, e.x1, e.y1, ""), 4).empty());
        CHECK(hits(to_center(9.5, 9.5), rect(e.x0, e.y0, e.x1, e.y1, "(radius 0)"), 4).empty());
    }

    // As in KiCad 10.0.9, the largest radius is half of the short side.
    for (const char* radius : {"(radius 4)", "(radius 4.0005)", "(radius 30)"}) {
        CAPTURE(radius);
        const auto oval = rect(-10, -4, 10, 4, radius);
        CHECK(hits(at_arc(-6, -0.0, 4, 0.199), oval, 6).size() == 1);
        CHECK(hits(at_arc(6, 0.0, 4, 0.201), oval, 6).empty());
        CHECK(hits(at_arc(0.0, 6, 4, 0.199), rect(-4, -10, 4, 10, radius), 6).size() == 1);
        const auto circle = rect(-4, -4, 4, 4, radius);
        CHECK(hits(at_arc(0.0, 0.0, 4, 0.199), circle, 4).size() == 1);
        CHECK(hits(at_arc(-0.0, 0.0, 4, 0.201), circle, 4).empty());
    }
    CHECK(hits(at_arc(-6.1, -0.1, 3.9, 0.199), rect(-10, -4, 10, 4, "(radius 3.9)"), 8).size() == 1);
    // Half of an odd number of nanometers leaves a line of 1 nm.
    CHECK(hits(at_arc(6, 0.0, 4, 0.201), rect(-10, -4, 10, 4.000001, "(radius 30)"), 8).empty());
}

TEST_CASE("fab_board_limits: a skipped shape can be the board outline", "[fab_board_limits]") {
    const std::string end = " (stroke (width 0.05) (type solid)) (layer \"Edge.Cuts\"))\n";
    const auto poly = [&](const std::string& pts) { return "(gr_poly (pts " + pts + ") (fill none)" + end; };
    const auto curve = [&](const std::string& pts) { return "(gr_curve (pts " + pts + ")" + end; };
    const std::string hole = "(gr_circle (center 5 15) (end 6 15) (fill none)" + end;
    const std::string arc = "(arc (start 0 20) (mid -10 10) (end 0 0))";
    const std::string curves = curve("(xy 0 0) (xy 5 1) (xy 15 1) (xy 20 0)") + curve("(xy 20 0) (xy 19 5) (xy 19 15) (xy 20 20)") +
                               curve("(xy 20 20) (xy 15 19) (xy 5 19) (xy 0 20)") + curve("(xy 0 20) (xy 1 15) (xy 1 5) (xy 0 0)");
    const std::string inside = curve("(xy 5 5) (xy 6 6) (xy 7 6) (xy 8 5)");
    const std::string text = "(layer \"Edge.Cuts\") (effects (font (size 1 1) (thickness 0.15)))";
    const std::string dimension = "(dimension (type aligned) (layer \"Edge.Cuts\") (pts (xy 0 0) (xy 20 0)) (height -5) (gr_text \"20\" (at 10 -6) " +
                                  text + "))\n";
    struct Outline {
        const char* name;
        std::string edge;
        int skipped;       // shapes that the report lists
        bool partial;      // each of them is in the box of a closed contour
        std::size_t hits;  // the track goes through the side at x = 20
        const char* reason = "unsupported shape";
    };
    const auto outline = GENERATE_COPY(
        Outline{"a polygon with an arc", poly(arc + " (xy 20 0) (xy 20 20)"), 0, true, 1},
        Outline{"a polygon with an arc and a hole", poly(arc + " (xy 20 0) (xy 20 20)") + hole, 0, true, 1},
        Outline{"the arc is last and its ends are points", poly("(xy 0 0) (xy 20 0) (xy 20 20) (xy 0 20) " + arc) + hole, 0, true, 1},
        Outline{"a line to the arc", poly("(xy 20 0) (xy 20 20) (xy 1 20) " + arc) + hole, 0, true, 1},
        Outline{"a polygon that repeats a point", poly("(xy 0 0) (xy 20 0) (xy 20 0) (xy 20 20) (xy 0 20) (xy 0 0)"), 0, true, 1},
        Outline{"four curves", curves, 4, false, 0, "no supported Edge.Cuts line"},
        Outline{"four curves and a hole", curves + hole, 4, false, 0},
        Outline{"a curve in a rectangle", kEdge + inside, 1, true, 1},
        Outline{"a footprint curve in a rectangle",
                kEdge + footprint("H1", 10, 10, "(fp_curve (pts (xy 1 1) (xy 2 2) (xy 3 2) (xy 4 1))" + end), 1, true, 1},
        Outline{"a curve that leaves the rectangle", kEdge + curve("(xy 5 5) (xy 6 30) (xy 7 30) (xy 8 5)"), 1, false, 1},
        Outline{"one curve inside and one outside", kEdge + inside + curve("(xy 30 5) (xy 31 6) (xy 32 6) (xy 33 5)"), 2, false, 1},
        Outline{"a polygon of two points in a rectangle", kEdge + poly("(xy 5 5) (xy 8 5)"), 1, true, 1},
        Outline{"a polygon with an item that is not known", kEdge + poly("(xy 5 5) (xy 8 5) (spline 1 2) (xy 8 8)"), 1, false, 1},
        Outline{"an arc of KiCad 5 in a rectangle", kEdge + "(gr_arc (start 10 10) (end 12 10) (angle 90)" + end, 1, false, 1},
        // KiCad does not use text and dimensions as a board edge.
        Outline{"text in a rectangle", kEdge + "(gr_text \"A\" (at 10 10) " + text + ")", 0, true, 1},
        Outline{"text outside a rectangle", kEdge + "(gr_text \"A\" (at 30 10) " + text + ")", 0, true, 1},
        Outline{"a text box outside a rectangle", kEdge + "(gr_text_box \"A\" (start 30 5) (end 34 8) " + text + ")", 0, true, 1},
        Outline{"footprint text", kEdge + footprint("H1", 30, 10, "(fp_text user \"A\" (at 0 0) " + text + ")"), 0, true, 1},
        Outline{"a dimension", kEdge + dimension, 0, true, 1},
        Outline{"only text", "(gr_text \"A\" (at 10 10) " + text + ")", 0, false, 0, "no supported Edge.Cuts line"});
    CAPTURE(outline.name);
    const auto pcb = read_kicad_pcb(board_text(track(15, 8, 25, 8, 0.2, 1), outline.edge));
    UnifiedAuditOptions opt;
    opt.board_audit.fab_profile = jlc_profile();
    const auto result = run_unified_board_audit(pcb, nullptr, opt);
    const auto& report = result.board_audit.fab_profile;
    CHECK(findings(report, "copper_to_board_edge").size() == outline.hits);
    CHECK(gap(report, "min_copper_to_routed_edge", "a free end or a branch") == nullptr);
    const auto* g = gap(report, "min_copper_to_routed_edge", outline.reason);
    REQUIRE((g != nullptr) == (outline.skipped > 0 || !outline.partial));
    if (g) {
        CHECK(g->count == outline.skipped);
        CHECK(g->partial == outline.partial);
    }
    const auto& not_run = result.verdict.checks_not_run;
    CHECK(std::count(not_run.begin(), not_run.end(), "fab_profile.min_copper_to_routed_edge") == (outline.partial ? 0 : 1));

    // The curve of a polygon arc is an edge, not only its ends.
    const auto near = findings(audit(track(-9.8, 10, -5, 10, 0.2, 1), jlc_profile(), poly(arc + " (xy 20 0) (xy 20 20)")), "copper_to_board_edge");
    REQUIRE(near.size() == 1);
    CHECK(near[0].measured_um == Approx(100).margin(0.01));
}

TEST_CASE("fab_board_limits: pads with the same number are one pad only without a short", "[fab_board_limits]") {
    struct Pads {
        const char* name;
        std::string number, net_a, net_b;
        bool finding, listed;
    };
    const std::string u1 = "unconnected-(U1-Pad1)", u2 = "unconnected-(U1-Pad1)_1";
    // The result of KiCad 10.0.9 is the same, but for one pad with a net and one pad without a net it is random.
    const auto pads = GENERATE_COPY(
        Pads{"no number, no net", "", "", "", true, false},
        Pads{"no number, one net", "", "A", "", true, false},
        Pads{"no number, two nets", "", "A", "B", true, false},
        Pads{"no number, unconnected nets", "", u1, u2, true, false},
        Pads{"no number, the same net", "", "A", "A", false, false},
        Pads{"same number, two nets", "1", "A", "B", true, false},
        Pads{"same number, a net and an unconnected net", "1", "A", u1, true, false},
        Pads{"same number, no net", "1", "", "", false, true},
        Pads{"same number, one net", "1", "A", "", false, true},
        Pads{"same number, unconnected nets", "1", u1, u2, false, true},
        Pads{"same number, unconnected nets of a sheet", "1", "/s/" + u1, "/s/" + u2, false, true},
        Pads{"same number, the same net", "1", "A", "A", false, false});
    CAPTURE(pads.name);
    const double gap_mm = GENERATE(0.05, -0.1);
    const std::string jumpers = GENERATE(std::string(), "(duplicate_pad_numbers_are_jumpers yes) ", "(duplicate_pad_numbers_are_jumpers no) ");
    CAPTURE(gap_mm, jumpers);
    const auto run = [&](double distance, const std::string& extra) {
        const auto pad = [&](double x, const std::string& net) {
            std::ostringstream o;
            o << "(pad \"" << pads.number << "\" smd rect (at " << x << " 0) (size 0.5 0.5) (layers \"F.Cu\")";
            if (!net.empty()) o << " (net " << (net == "A" ? 1 : net == "B" ? 2 : x > 0 ? 4 : 3) << " \"" << net << "\")";
            return o.str() + ") ";
        };
        return audit(footprint("U1", 10, 10, extra + pad(0, pads.net_a) + pad(0.5 + distance, pads.net_b)));
    };
    const char* reason = "count as one pad";
    const auto near_pads = run(gap_mm, jumpers);
    const auto found = findings(near_pads, "copper_spacing_violation");
    REQUIRE(found.size() == (pads.finding ? 1 : 0));
    if (pads.finding) CHECK(found[0].measured_um == Approx(std::max(0.0, gap_mm * 1000)).margin(1e-3));
    const auto* g = gap(near_pads, "min_copper_spacing", reason);
    REQUIRE((g != nullptr) == pads.listed);
    if (g) CHECK((g->partial && g->count == 1));

    // No result for pads that are not near, and a net tie connects its pads.
    const auto far_pads = run(0.2, jumpers);
    CHECK(findings(far_pads, "copper_spacing_violation").empty());
    CHECK_FALSE(gap(far_pads, "min_copper_spacing", reason));
    if (!pads.number.empty() && pads.finding) {
        const auto tie = run(gap_mm, jumpers + "(net_tie_pad_groups \"1\") ");
        CHECK(findings(tie, "copper_spacing_violation").empty());
    }
}
