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
#include <string_view>
#include <tuple>
#include <vector>

#ifdef _WIN32
#include <process.h>
#else
#include <unistd.h>
#endif

#include "board_shapes.hpp"
#include "kr/audit_report.hpp"
#include "kr/cli.hpp"
#include "kr/layout_checks.hpp"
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
                 const std::vector<std::string>& args = {"--fab-profile", "jlcpcb_2l_standard"},
                 const std::string& stackup = "", int layers = 2) {
    const TempDir temp;
    const auto& dir = temp.path;
    const auto pcb = dir / "limits.kicad_pcb", json = dir / "limits.json", html = dir / "limits.html";
    std::string text = board_text(items);
    for (int i = 1; i <= layers - 2; ++i)
        text.insert(text.find("(2 \"B.Cu\""), "(" + std::to_string(2 * i + 2) + " \"In" + std::to_string(i) + ".Cu\" signal) ");
    text.insert(text.find("(setup ") + 7, stackup);
    std::ofstream(pcb, std::ios::binary) << text;
    if (!project.empty()) std::ofstream(dir / "limits.kicad_pro", std::ios::binary) << project;
    std::vector<std::string> all = {"--pcb-in", pcb.string(), "--audit-board", "--audit-json", json.string(),
                                    "--report-html", html.string()};
    all.insert(all.end(), args.begin(), args.end());
    std::ostringstream out, err;
    CliRun run;
    run.rc = run_cli(all, out, err);
    run.out = out.str();
    run.err = err.str();
    for (const auto& [path, output] : {std::pair{json, &run.json}, std::pair{html, &run.html}}) {
        std::ifstream in(path, std::ios::binary);
        output->assign(std::istreambuf_iterator<char>(in), {});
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
    const auto found = findings(report, pair.gap == 0 ? "copper_touching" : "copper_spacing_violation");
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
    CHECK(findings(tie, "copper_touching").empty());
    REQUIRE(gap(tie, "min_copper_spacing", "net tie"));
    CHECK(gap(tie, "min_copper_spacing", "net tie")->count == 2);
    CHECK(findings(audit(footprint("NT1", 5, 5, pads)), "copper_touching").size() == 1);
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
    CHECK(findings(castellated, "copper_to_board_edge").size() == 1);
    CHECK_FALSE(gap(castellated, "min_copper_to_routed_edge", "Castellated"));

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
    if (drill) {
        CHECK_FALSE(drill->partial);
        CHECK(drill->count == 1);
        CHECK(gap(rings, "min_via_pad", "for 2 or more copper layers"));
        CHECK(rings.drill_mismatch);
        const auto tiny = run(via(5, 5, 0.2, 0.1, 1));
        CHECK(tiny.hard_limit_findings.empty());
        CHECK_FALSE(tiny.has_surcharges());
    }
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
    const auto code = gap_mm <= 0 ? "copper_touching" : "copper_spacing_violation";
    const auto found = findings(near_pads, code);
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
        CHECK(findings(tie, code).empty());
    }
}

TEST_CASE("fab_board_limits: every confirmed limit changes the verdict with --fab-profile", "[fab_board_limits][item373]") {
    const auto board4 = [&](const std::string& items) {
        return R"((kicad_pcb (version 20241229) (generator "test") (general (thickness 1.6))
 (layers (0 "F.Cu" signal) (4 "In1.Cu" signal) (6 "In2.Cu" signal) (2 "B.Cu" signal) (25 "Edge.Cuts" user) (1 "F.Mask" user) (3 "B.Mask" user))
 (setup (pad_to_mask_clearance 0))
 (net 0 "") (net 1 "A") (net 2 "B")
)" + kEdge + "\n" + items + ")\n";
    };
    const auto pth = [](const std::string& ref, double x, double y, double size, double drill, int net) {
        std::ostringstream o;
        o << "(pad \"1\" thru_hole circle (at 0 0) (size " << size << ' ' << size << ") (drill " << drill
          << ") (layers \"*.Cu\" \"*.Mask\") (net " << net << " \"" << (net == 1 ? "A" : "B") << "\"))";
        return footprint(ref, x, y, o.str());
    };
    const auto npth = [](const std::string& ref, double x, double y, double drill) {
        std::ostringstream o;
        o << "(pad \"\" np_thru_hole circle (at 0 0) (size " << drill << ' ' << drill << ") (drill " << drill
          << ") (layers \"*.Cu\" \"*.Mask\"))";
        return footprint(ref, x, y, o.str());
    };
    const auto run4 = [&](const std::string& items, const std::vector<std::string>& args) {
        const TempDir temp;
        const auto pcb = temp.path / "b4.kicad_pcb", json = temp.path / "b4.json";
        std::ofstream(pcb, std::ios::binary) << board4(items);
        std::vector<std::string> all = {"--pcb-in", pcb.string(), "--audit-board", "--audit-json", json.string()};
        all.insert(all.end(), args.begin(), args.end());
        std::ostringstream out, err;
        CliRun r;
        r.rc = run_cli(all, out, err);
        r.out = out.str();
        r.err = err.str();
        std::ifstream in(json, std::ios::binary);
        r.json.assign(std::istreambuf_iterator<char>(in), {});
        return r;
    };

    struct LimitCase {
        const char* code;
        std::string below;
        std::string at;
    };
    const auto tc = GENERATE_COPY(
        LimitCase{"below_min_track_width", track(5, 5, 9, 5, 0.089, 1), track(5, 5, 9, 5, 0.090, 1)},
        LimitCase{"copper_spacing_violation", track(5, 5, 9, 5, 0.15, 1) + track(5, 5.239, 9, 5.239, 0.15, 2),
                  track(5, 5, 9, 5, 0.15, 1) + track(5, 5.240, 9, 5.240, 0.15, 2)},
        LimitCase{"below_min_via_annular_ring", via(5, 15, 0.498, 0.40, 1), via(5, 15, 0.500, 0.40, 1)},
        LimitCase{"copper_to_board_edge", track(2, 0.274, 9, 0.274, 0.15, 1), track(2, 0.275, 9, 0.275, 0.15, 1)},
        LimitCase{"below_min_via_drill", via(5, 15, 0.40, 0.149, 1), via(5, 15, 0.40, 0.150, 1)},
        LimitCase{"below_min_via_pad", via(5, 15, 0.249, 0.150, 1), via(5, 15, 0.250, 0.150, 1)},
        LimitCase{"below_min_pth_annular_ring", pth("J1", 10, 10, 1.098, 0.80, 1), pth("J1", 10, 10, 1.100, 0.80, 1)},
        LimitCase{"pth_to_copper_outer", pth("J1", 10, 10, 1.10, 0.80, 1) + track(10.779, 8, 10.779, 12, 0.20, 2, "F.Cu"),
                  pth("J1", 10, 10, 1.10, 0.80, 1) + track(10.780, 8, 10.780, 12, 0.20, 2, "F.Cu")},
        LimitCase{"pth_to_copper_inner", pth("J1", 10, 10, 1.10, 0.80, 1) + track(10.799, 8, 10.799, 12, 0.20, 2, "In1.Cu"),
                  pth("J1", 10, 10, 1.10, 0.80, 1) + track(10.800, 8, 10.800, 12, 0.20, 2, "In1.Cu")},
        LimitCase{"npth_to_copper", npth("H1", 10, 10, 1.00) + track(10.799, 8, 10.799, 12, 0.20, 1, "F.Cu"),
                  npth("H1", 10, 10, 1.00) + track(10.800, 8, 10.800, 12, 0.20, 1, "F.Cu")},
        LimitCase{"pth_to_hole",
                  pth("J1", 10, 10, 1.10, 0.80, 1) + pth("J2", 11.249, 10, 1.10, 0.80, 1) + track(10, 10, 11.249, 10, 0.20, 1),
                  pth("J1", 10, 10, 1.10, 0.80, 1) + pth("J2", 11.250, 10, 1.10, 0.80, 1) + track(10, 10, 11.250, 10, 0.20, 1)},
        LimitCase{"via_to_via", via(10, 10, 0.50, 0.30, 1) + via(10.499, 10, 0.50, 0.30, 1),
                  via(10, 10, 0.50, 0.30, 1) + via(10.500, 10, 0.50, 0.30, 1)},
        LimitCase{"via_to_copper", via(10, 10, 0.30, 0.20, 1) + track(10.399, 8, 10.399, 12, 0.20, 2, "F.Cu"),
                  via(10, 10, 0.30, 0.20, 1) + track(10.400, 8, 10.400, 12, 0.20, 2, "F.Cu")});
    CAPTURE(tc.code);

    const auto with_prof_fail = run4(tc.below, {"--fab-profile", "jlcpcb_4l_standard"});
    CAPTURE(with_prof_fail.out, with_prof_fail.err);
    CHECK(with_prof_fail.rc == kExitDrcFailed);
    CHECK_THAT(with_prof_fail.out, ContainsSubstring("verdict=drc-failed"));
    CHECK(with_prof_fail.count(tc.code) >= 1);

    const auto with_prof_pass = run4(tc.at, {"--fab-profile", "jlcpcb_4l_standard"});
    CAPTURE(with_prof_pass.out, with_prof_pass.err);
    CHECK(with_prof_pass.rc == kExitOk);
    CHECK_THAT(with_prof_pass.out, ContainsSubstring("verdict=complete-clean"));
    CHECK(with_prof_pass.count(tc.code) == 0);

    // Without --fab-profile, the verdict and exit code stay unchanged.
    const auto no_prof_fail = run4(tc.below, {});
    CAPTURE(no_prof_fail.out, no_prof_fail.err);
    CHECK(no_prof_fail.rc == kExitOk);
    CHECK_THAT(no_prof_fail.out, ContainsSubstring("verdict=complete-clean"));
    CHECK(no_prof_fail.count(tc.code) >= 1);
}

TEST_CASE("fab_board_limits: isolated below_min_via_pad changes verdict when confirmed", "[fab_board_limits][item373]") {
    auto p = *lookup_fab_capability_profile("jlcpcb_2l_standard");
    p.min_via_annular_ring_um = std::nullopt;
    UnifiedAuditOptions opt;
    opt.board_audit.fab_profile = p;
    const auto bad = run_unified_board_audit(read_kicad_pcb(board_text(via(10, 10, 0.249, 0.150, 1))), nullptr, opt);
    CHECK(bad.board_audit.fab_profile.hard_limit_findings.size() == 1);
    CHECK(bad.board_audit.fab_profile.hard_limit_findings[0].code == "below_min_via_pad");
    CHECK(bad.board_audit.fab_profile.board_limit_failures() == 1);
    CHECK(bad.verdict.exit_code == kExitDrcFailed);
    const auto ok = run_unified_board_audit(read_kicad_pcb(board_text(via(10, 10, 0.250, 0.150, 1))), nullptr, opt);
    CHECK(ok.board_audit.fab_profile.hard_limit_findings.empty());
    CHECK(ok.verdict.exit_code == kExitOk);
}

TEST_CASE("fab_board_limits: unconfirmed profile limits are listed without forcing drc-failed", "[fab_board_limits][item373]") {
    const auto pth = [](const std::string& ref, double x, double y, double size, double drill, int net) {
        std::ostringstream o;
        o << "(pad \"1\" thru_hole circle (at 0 0) (size " << size << ' ' << size << ") (drill " << drill
          << ") (layers \"*.Cu\" \"*.Mask\") (net " << net << " \"" << (net == 1 ? "A" : "B") << "\"))";
        return footprint(ref, x, y, o.str());
    };
    const auto npth = [](const std::string& ref, double x, double y, double drill) {
        std::ostringstream o;
        o << "(pad \"\" np_thru_hole circle (at 0 0) (size " << drill << ' ' << drill << ") (drill " << drill
          << ") (layers \"*.Cu\" \"*.Mask\"))";
        return footprint(ref, x, y, o.str());
    };
    // Under oshpark_2l, PTH ring and hole clearances are unconfirmed (copied from JLCPCB),
    // while track width, spacing, via drill, via pad, via ring and routed edge are confirmed.
    struct UnconfirmedCase {
        const char* code;
        std::string items;
    };
    const auto uc = GENERATE_COPY(
        UnconfirmedCase{"below_min_pth_annular_ring", pth("J1", 10, 10, 1.00, 0.80, 1)},
        UnconfirmedCase{"pth_to_copper_outer", pth("J1", 10, 10, 0.90, 0.80, 1) + track(10.75, 8, 10.75, 12, 0.20, 2)},
        UnconfirmedCase{"npth_to_copper", npth("H1", 10, 10, 1.00) + track(10.75, 8, 10.75, 12, 0.20, 1)},
        UnconfirmedCase{"pth_to_hole",
                        pth("J1", 10, 10, 1.20, 0.80, 1) + pth("J2", 11.20, 10, 1.20, 0.80, 1) + track(10, 10, 11.20, 10, 0.20, 1)},
        UnconfirmedCase{"via_to_via", via(10, 10, 0.60, 0.30, 1) + via(10.45, 10, 0.60, 0.30, 1)});
    CAPTURE(uc.code);
    const auto run = run_audit(uc.items, "", {"--fab-profile", "oshpark_2l"});
    CAPTURE(run.out, run.err);
    CHECK(run.count(uc.code) >= 1);
    CHECK(run.rc == kExitOk);
    CHECK_THAT(run.out, ContainsSubstring("verdict=complete-clean") && ContainsSubstring("fab_limits=0"));
    CHECK_THAT(run.json, ContainsSubstring("\"confirmed\":false,\"message\"") && !ContainsSubstring("\"confirmed\":true,\"message\""));
    CHECK_THAT(run.json, ContainsSubstring("fab_unconfirmed_limit_findings=") && ContainsSubstring("\"confirmed_limit_failures\":0"));
    CHECK_THAT(run.json, ContainsSubstring("\"unconfirmed_limits\":[\"min_pth_annular_ring\",\"npth_to_copper\","
                                           "\"pth_to_copper_inner\",\"pth_to_copper_outer\",\"pth_to_hole\","
                                           "\"via_to_copper\",\"via_to_via\"]"));
    CHECK_THAT(run.html, ContainsSubstring("<td>no</td>"));

    // Unconfirmed inner-layer hole clearances under oshpark_4l (pth_to_copper_inner and via_to_copper).
    const std::string board4_osh = R"((kicad_pcb (version 20241229) (generator "test") (general (thickness 1.6))
 (layers (0 "F.Cu" signal) (4 "In1.Cu" signal) (6 "In2.Cu" signal) (2 "B.Cu" signal) (25 "Edge.Cuts" user))
 (net 0 "") (net 1 "A") (net 2 "B")
)" + kEdge + "\n" +
                                   pth("J1", 6, 10, 0.90, 0.80, 1) + track(6.75, 8, 6.75, 12, 0.20, 2, "In1.Cu") +
                                   via(14, 10, 0.50, 0.26, 1, "(remove_unused_layers yes) (keep_end_layers yes)") +
                                   track(14.38, 8, 14.38, 12, 0.20, 2, "In1.Cu") + ")\n";
    UnifiedAuditOptions opt4_osh;
    opt4_osh.board_audit.fab_profile = *lookup_fab_capability_profile("oshpark_4l");
    const auto res4_osh = run_unified_board_audit(read_kicad_pcb(board4_osh), nullptr, opt4_osh);
    CHECK(findings(res4_osh.board_audit.fab_profile, "pth_to_copper_inner").size() == 1);
    CHECK(findings(res4_osh.board_audit.fab_profile, "via_to_copper").size() == 1);
    CHECK(res4_osh.board_audit.fab_profile.board_limit_failures() == 0);
    CHECK(res4_osh.verdict.exit_code == 2);
    CHECK(res4_osh.verdict.verdict == BoardVerdict::Incomplete);

    // Confirmed OSH Park limits (e.g. via drill < 254 um) DO force drc-failed.
    const auto confirmed_osh = run_audit(via(10, 10, 0.60, 0.20, 1), "", {"--fab-profile", "oshpark_2l"});
    CHECK(confirmed_osh.count("below_min_via_drill") == 1);
    CHECK(confirmed_osh.rc == kExitDrcFailed);
    CHECK_THAT(confirmed_osh.json, ContainsSubstring("\"confirmed\":true,\"message\"") &&
                                       ContainsSubstring("\"confirmed_limit_failures\":1"));
    CHECK_THAT(confirmed_osh.out, ContainsSubstring("verdict=drc-failed"));

    // Under jlcpcb_8l_hdi, track width and spacing (75 um) are unconfirmed, while via drill (150 um) is confirmed.
    const std::string board8 = R"((kicad_pcb (version 20241229) (generator "test") (general (thickness 1.6))
 (layers (0 "F.Cu" signal) (4 "In1.Cu" signal) (6 "In2.Cu" signal) (8 "In3.Cu" signal) (10 "In4.Cu" signal) (12 "In5.Cu" signal) (14 "In6.Cu" signal) (2 "B.Cu" signal) (25 "Edge.Cuts" user))
 (net 0 "") (net 1 "A") (net 2 "B")
)" + kEdge + "\n" + track(5, 5, 9, 5, 0.06, 1) + ")\n";
    UnifiedAuditOptions opt8;
    opt8.board_audit.fab_profile = *lookup_fab_capability_profile("jlcpcb_8l_hdi");
    const auto res8 = run_unified_board_audit(read_kicad_pcb(board8), nullptr, opt8);
    CHECK(findings(res8.board_audit.fab_profile, "below_min_track_width").size() == 1);
    CHECK(res8.board_audit.fab_profile.board_limit_failures() == 0);
    CHECK(res8.verdict.exit_code == 2);
    CHECK(res8.verdict.verdict == BoardVerdict::Incomplete);
    auto direct = opt8.board_audit;
    direct.verdict_input.emplace();
    const auto board = audit_board(read_kicad_pcb(board8), nullptr, direct);
    REQUIRE(board.verdict);
    CHECK(board.verdict->verdict == BoardVerdict::Incomplete);
    CHECK_THAT(format_fab_profile_audit_json(board.fab_profile), ContainsSubstring("76.2 um"));
    opt8.board_audit.post_route = true;
    CHECK(run_unified_board_audit(read_kicad_pcb(board8), nullptr, opt8).verdict.exit_code == kExitOk);
    const FabCapabilityProfile& hdi = *opt8.board_audit.fab_profile;
    for (const char* code : {"below_min_track_width", "fragile_sliver_connection", "copper_spacing_violation", "copper_touching"})
        CHECK_FALSE(hdi.finding_confirmed(code));
    for (const char* code : {"below_min_via_drill", "copper_to_board_edge", "via_to_via"}) CHECK(hdi.finding_confirmed(code));
}

TEST_CASE("fab_board_limits: selected unverified geometry cannot give a clean board audit", "[fab_board_limits][item263]") {
    const std::vector<std::string> hdi{"--fab-profile", "jlcpcb_8l_hdi"}, osh{"--fab-profile", "oshpark_4l"};
    const std::string tracks = track(4, 5, 6, 5, 0.075, 1) + track(4, 5.15, 6, 5.15, 0.075, 2);
    const std::string hole = via(5, 5, 0.4572, 0.254, 1);
    const std::string inner = hole + track(4, 5.442, 6, 5.442, 0.15, 2, "In1.Cu");  // 240 um from the drill
    const auto check = [](const CliRun& run, const std::string& limit) {
        CAPTURE(run.err, run.out, limit);
        CHECK(run.rc == 2);
        CHECK_THAT(run.out, ContainsSubstring("verdict=incomplete") && ContainsSubstring("fab_unverified_limit=" + limit));
        CHECK_THAT(run.json, ContainsSubstring("fab_unverified_limit=" + limit) && ContainsSubstring("fab_profile." + limit));
        CHECK_THAT(run.json, ContainsSubstring("\"hard_limit_count\":0") && ContainsSubstring("\"hard_limits_passed\":false"));
        CHECK_THAT(run.html, ContainsSubstring("The supplier does not confirm the profile limit"));
    };
    const auto eight = run_audit(tracks, "", hdi, "", 8);
    check(eight, "min_track_width");
    check(eight, "min_copper_spacing");
    const auto four = run_audit(inner, "", osh, "", 4);
    check(four, "via_to_copper");
    CHECK_THAT(four.json, ContainsSubstring("254 um from plated drills to inner copper"));

    // Neither an empty board nor a single via needs a width or spacing check.
    CHECK(run_audit("", "", hdi, "", 8).rc == kExitOk);
    const auto price = run_audit(via(5, 5, 0.35, 0.18, 1), "", hdi, "", 8);
    CHECK(price.rc == kExitOk);
    CHECK_THAT(price.json, ContainsSubstring("small_via_surcharge") && !ContainsSubstring("fab_unverified_limit="));
    const auto pair = run_audit(hole + via(7, 5, 0.4572, 0.254, 2), "", hdi, "", 8);
    check(pair, "min_copper_spacing");
    CHECK_THAT(pair.out, !ContainsSubstring("fab_unverified_limit=min_track_width"));
    CHECK(run_audit(hole + via(7, 5, 0.4572, 0.254, 1), "", hdi, "", 8).rc == kExitOk);
    CHECK(run_audit(hole, "", osh, "", 4).rc == kExitOk);
    CHECK(run_audit(hole + track(4, 5.442, 6, 5.442, 0.15, 1, "In1.Cu"), "", osh, "", 4).rc == kExitOk);
    CHECK(run_audit(hole + track(4, 5.442, 6, 5.442, 0.15, 2), "", osh, "", 4).rc == kExitOk);
    CHECK(run_audit(tracks, "", {}, "", 8).rc == kExitOk);
    CHECK(run_audit(inner, "", {}, "", 4).rc == kExitOk);
    const TempDir temp;
    const auto custom = temp.path / "limits.json";
    std::ofstream(custom) << R"({"name":"jlcpcb_8l_hdi","units":"mm","limits":{"min_track_width":0.075}})";
    CHECK(run_audit(tracks, "", {"--fab-limits-file", custom.string()}, "", 8).rc == kExitOk);
    const auto mixed = run_audit(tracks + via(10, 10, 0.35, 0.14, 1), "", hdi, "", 8);
    CHECK(mixed.rc == kExitDrcFailed);
    CHECK_THAT(mixed.out, ContainsSubstring("verdict=drc-failed") && ContainsSubstring("fab_unverified_limit=min_track_width"));
    CHECK(mixed.count("below_min_via_drill") == 1);
}

TEST_CASE("fab_board_limits: copper graphics make an unverified comparison applicable", "[fab_board_limits][item263]") {
    const auto line = [](std::string layer, std::string net, std::string y, bool fp = false, std::string width = "0.15") {
        const auto body = std::string(fp ? "(fp_line" : "(gr_line") + " (start 4 " + y + ") (end 6 " + y +
            ") (stroke (width " + width + ") (type solid)) (layer \"" + layer + "\") " + net + ")";
        return fp ? footprint("G1", 0, 0, body) : body;
    };
    const std::string hole = R"((via (at 5 5) (size 0.4572) (drill 0.254) (layers "F.Cu" "B.Cu") (net "A")))";
    const auto check = [](const CliRun& run, const std::string& limit) {
        CAPTURE(run.out, run.err);
        CHECK(run.rc == 2);
        CHECK_THAT(run.out, ContainsSubstring("verdict=incomplete") && ContainsSubstring("fab_unverified_limit=" + limit));
        CHECK_THAT(run.json, ContainsSubstring("fab_profile." + limit) && ContainsSubstring("\"track_widths_checked\":0"));
        CHECK_THAT(run.json, !ContainsSubstring("fab_unverified_limit=min_track_width"));
        CHECK_THAT(run.html, ContainsSubstring("Copper graphics and text are not checked"));
    };
    for (const int layers : {8, 4}) {
        CAPTURE(layers);
        const bool hdi = layers == 8;
        const std::vector<std::string> args{"--fab-profile", hdi ? "jlcpcb_8l_hdi" : "oshpark_4l"};
        const std::string layer = hdi ? "F.Cu" : "In1.Cu", y = hdi ? "5.3786" : "5.442";
        const auto audit_graphic = [&](const std::string& items) { return run_audit(items, "", args, "", layers); };
        const auto limit = hdi ? "min_copper_spacing" : "via_to_copper";
        const auto foreign = hole + line(layer, "(net \"B\")", y);
        check(audit_graphic(foreign), limit);
        CHECK(audit_graphic(hole + line(layer, "(net \"A\")", y)).rc == kExitOk);
        CHECK(audit_graphic(hole + line(layer, "(net 1)", y, true)).rc == kExitOk);
        check(audit_graphic(hole + line(layer, "(net 2)", y, true)), limit);
        check(audit_graphic(hole + line(layer, "", y, true)), limit);
        check(audit_graphic(hole + line(layer, "", y)), limit);
        check(audit_graphic(hole + line(layer, "(net 0)", y)), limit);
        check(audit_graphic(hole + line(layer, "(net 99)", y)), limit);
        check(audit_graphic(hole + line(layer, "(net \"1\")", y)), limit);
        check(audit_graphic(hole + line(layer, "(net 1 \"B\")", y)), limit);
        check(audit_graphic(hole + line(layer, "(net 1 (name \"A\"))", y)), limit);
        check(audit_graphic(hole + line(layer, "(net 1) (net 2)", y)), limit);
        check(audit_graphic("(net 1 \"B\")" + hole + line(layer, "(net 1)", y)), limit);
        CHECK(audit_graphic(hole + line(layer, "(net 1 \"A\")", y)).rc == kExitOk);
        check(audit_graphic(hole + line(layer, "(net \"A\")", "7") + line(layer, "(net \"B\")", y)), limit);
        CHECK(audit_graphic(hole + line(layer, "(hide yes)", y, true)).rc == kExitOk);
        CHECK(audit_graphic(hole + line("F.SilkS", "", y)).rc == kExitOk);
        const std::string blind = R"((via blind (at 5 5) (size 0.4572) (drill 0.254) (layers "F.Cu" "In1.Cu") (net "A")))";
        CHECK(audit_graphic(blind + line("In2.Cu", "(net \"B\")", y)).rc == kExitOk);
        if (!hdi) CHECK(audit_graphic(hole + line("F.Cu", "(net \"B\")", y)).rc == kExitOk);
        CHECK(run_audit(foreign, "", {}, "", layers).rc == kExitOk);
        const auto mixed = audit_graphic(foreign + via(12, 12, 0.55, 0.14, 1));
        CHECK(mixed.rc == kExitDrcFailed);
        CHECK_THAT(mixed.out, ContainsSubstring(std::string("fab_unverified_limit=") + limit));
    }

    const auto pair = [&](const std::string& layer, const std::string& net) {
        return run_audit(line("F.Cu", "(net \"A\")", "5", false, "0.075") +
                         line(layer, net, "5.15", false, "0.075"), "", {"--fab-profile", "jlcpcb_8l_hdi"}, "", 8);
    };
    check(pair("F.Cu", "(net \"B\")"), "min_copper_spacing");
    check(pair("F.Cu", ""), "min_copper_spacing");
    check(run_audit(line("F.Cu", "", "5") + line("F.Cu", "", "5.15", true), "",
                    {"--fab-profile", "jlcpcb_8l_hdi"}, "", 8), "min_copper_spacing");
    CHECK(pair("F.Cu", "(net \"A\")").rc == kExitOk);
    CHECK(pair("B.Cu", "(net \"B\")").rc == kExitOk);
}

TEST_CASE("fab_board_limits: via_to_via and pth_to_hole sort their two holes by position", "[fab_board_limits][item373]") {
    const std::string va = via(10.0, 10.0, 0.50, 0.30, 1);
    const std::string vb = via(10.45, 10.0, 0.50, 0.30, 2);
    const auto ra = audit(va + vb);
    const auto rb = audit(vb + va);
    const auto fa = findings(ra, "via_to_via"), fb = findings(rb, "via_to_via");
    REQUIRE(fa.size() == 1);
    REQUIRE(fb.size() == 1);
    CHECK(fa[0].subject == "via@10.000,10.000");
    CHECK(fa[0].other == "via@10.450,10.000");
    CHECK(fb[0].subject == fa[0].subject);
    CHECK(fb[0].other == fa[0].other);
    CHECK(format_fab_profile_audit_json(ra) == format_fab_profile_audit_json(rb));

    const auto pth = [](const std::string& ref, double x, double y) {
        return footprint(ref, x, y, "(pad \"1\" thru_hole circle (at 0 0) (size 1.2 1.2) (drill 0.8) (layers \"*.Cu\" \"*.Mask\") (net 1 \"A\"))");
    };
    const std::string pa = pth("J1", 10.0, 10.0), pb = pth("J2", 11.2, 10.0);
    const auto rpa = audit(pa + pb), rpb = audit(pb + pa);
    const auto fpa = findings(rpa, "pth_to_hole"), fpb = findings(rpb, "pth_to_hole");
    REQUIRE(fpa.size() == 1);
    REQUIRE(fpb.size() == 1);
    CHECK(fpa[0].subject == "J1-1");
    CHECK(fpa[0].other == "J2-1");
    CHECK(fpb[0].subject == fpa[0].subject);
    CHECK(fpb[0].other == fpa[0].other);
    CHECK(format_fab_profile_audit_json(rpa) == format_fab_profile_audit_json(rpb));

    // A hole with two tracks at the same distance, and one that is nearer.
    const std::string hole = via(10, 10, 0.3, 0.2, 0);
    const std::string left = track(9.65, 9, 9.65, 11, 0.2, 2), right = track(10.35, 9, 10.35, 11, 0.2, 1);
    const std::string above = track(9.9, 9.68, 10.1, 9.68, 0.2, 2);
    for (const auto& items : {hole + left + right, right + left + hole}) {
        const auto f = findings(audit(items), "via_to_copper");
        REQUIRE(f.size() == 1);
        CHECK(f[0].other == "track:A");
        CHECK(f[0].measured_um == Approx(150.0).margin(0.01));
    }
    for (const auto& items : {hole + right + above, above + right + hole}) {
        const auto f = findings(audit(items), "via_to_copper");
        REQUIRE(f.size() == 1);
        CHECK(f[0].other == "track:B");
        CHECK(f[0].measured_um == Approx(120.0).margin(0.01));
    }

    // Gerber via_to_via also sorts its two holes by position regardless of drill file order.
    const auto gerber_vias = [](bool reverse) {
        GerberPackage pkg;
        pkg.job_path = "manifest.json";
        pkg.job_text = R"({"manifest_version": 1, "unit": "mm", "copper_layers": ["F.Cu", "B.Cu"], "files": [
            {"path": "f.gtl", "role": "copper", "layer": "F.Cu", "copper_index": 0},
            {"path": "b.gbl", "role": "copper", "layer": "B.Cu", "copper_index": 1},
            {"path": "v.drl", "role": "drill", "plating": "plated", "span": [0, 1]}]})";
        const std::string cu = "%FSLAX46Y46*%\n%MOMM*%\n%TF.SameCoordinates,GV373*%\n%TA.AperFunction,ViaPad*%\n"
                               "%ADD10C,0.5*%\n%LPD*%\nD10*\nX10000000Y10000000D03*\nX10450000Y10000000D03*\nM02*\n";
        pkg.files["f.gtl"] = "%TF.FileFunction,Copper,L1,Top*%\n" + cu;
        pkg.files["b.gbl"] = "%TF.FileFunction,Copper,L2,Bot*%\n" + cu;
        const std::string h1 = "X10.000Y10.000\n", h2 = "X10.450Y10.000\n";
        pkg.files["v.drl"] = "M48\n;#@! TF.SameCoordinates,GV373\n;#@! TF.FileFunction,Plated,1,2,Via\n"
                             "FMAT,2\nMETRIC\nT1C0.300\n%\nG90\nG05\nT1\n" +
                             (reverse ? h2 + h1 : h1 + h2) + "M30\n";
        return audit_gerber_fab_profile(read_gerber_package(pkg), standard_2layer_fab_profile_2026());
    };
    const auto g1 = findings(gerber_vias(false), "via_to_via"), g2 = findings(gerber_vias(true), "via_to_via");
    REQUIRE(g1.size() == 1);
    REQUIRE(g2.size() == 1);
    CHECK(g1[0].subject == "hole#0");
    CHECK(g1[0].other == "hole#1");
    CHECK(g2[0].subject == "hole#1");
    CHECK(g2[0].other == "hole#0");
}

TEST_CASE("fab_board_limits: Gerber audit reports an isolated thin track", "[fab_board_limits][item373]") {
    const auto make_isolated = [](double width_mm, bool l_shape = false) {
        GerberPackage pkg;
        pkg.job_path = "manifest.json";
        pkg.job_text = R"({"manifest_version": 1, "unit": "mm", "copper_layers": ["F.Cu"], "files": [
            {"path": "f.gtl", "role": "copper", "layer": "F.Cu", "copper_index": 0},
            {"path": "p.gm1", "role": "profile"}]})";
        const std::string head = "%FSLAX46Y46*%\n%MOMM*%\n%TF.SameCoordinates,ISO373*%\n";
        pkg.files["p.gm1"] = head + "%TF.FileFunction,Profile,NP*%\n%ADD10C,0.1*%\nD10*\nG01*\nX0Y0D02*\nX20000000Y0D01*\n"
                                    "X20000000Y20000000D01*\nX0Y20000000D01*\nX0Y0D01*\nM02*\n";
        std::ostringstream f;
        f << head << "%TF.FileFunction,Copper,L1,Top*%\n%TA.AperFunction,Conductor*%\n%ADD10C," << width_mm
          << "*%\n%LPD*%\nD10*\nG01*\nX5000000Y5000000D02*\nX12000000Y5000000D01*\n";
        if (l_shape) f << "X12000000Y10000000D01*\n";
        f << "M02*\n";
        pkg.files["f.gtl"] = f.str();
        return read_gerber_package(pkg);
    };

    for (const double w_mm : {0.050, 0.004}) {
        CAPTURE(w_mm);
        const auto res = make_isolated(w_mm);
        const auto er = evaluate_gerber_eroded_connectivity(res, 90.0);
        CHECK_FALSE(er.passed());
        REQUIRE(er.sliver_findings.size() == 1);
        CHECK(er.sliver_findings[0].code == "below_min_track_width");
        CHECK(er.sliver_findings[0].measured_width_um == Approx(w_mm * 1000.0).margin(4.0));
        CHECK(er.sliver_findings[0].y_um == Approx(5000.0).margin(20.0));

        const auto rep = audit_gerber_fab_profile(res, standard_2layer_fab_profile_2026());
        CHECK_FALSE(rep.hard_limits_passed());
        CHECK(findings(rep, "below_min_track_width").size() == 1);
    }

    for (const bool l_shape : {false, true}) {
        CAPTURE(l_shape);
        const auto er_ok = evaluate_gerber_eroded_connectivity(make_isolated(0.150, l_shape), 90.0);
        CHECK(er_ok.passed());
        CHECK(er_ok.sliver_findings.empty());
    }
}

TEST_CASE("fab_board_limits: hole-to-copper uses the exact pad shape for rounded, oval, rotated and custom pads",
          "[fab_board_limits][item373]") {
    const double s2 = std::sqrt(0.5);
    const auto prof = *lookup_fab_capability_profile("jlcpcb_2l_standard");  // via_to_copper = 200 um
    // 1) Roundrect pad: 2x2 mm at (10,10), rratio=0.25 -> corner arc center (10.5,10.5), r=0.5 mm.
    //    Via drill 0.2 mm (r=0.1), pad 0.3 mm. Along 45 deg from (10.5,10.5):
    //    d=0.85 mm -> exact gap 250 um (> 200, pass), sharp bbox gap 42.9 um (false fail before fix).
    //    d=0.75 mm -> exact gap 150 um (< 200, fail).
    {
        const std::string pad = footprint("U1", 10, 10, smd("1", "roundrect", 0, 0, 2, 2, 1, "(roundrect_rratio 0.25)"));
        const auto pass = findings(audit(pad + via(10.5 + 0.85 * s2, 10.5 + 0.85 * s2, 0.3, 0.2, 2), prof), "via_to_copper");
        CHECK(pass.empty());
        const auto fail = findings(audit(pad + via(10.5 + 0.75 * s2, 10.5 + 0.75 * s2, 0.3, 0.2, 2), prof), "via_to_copper");
        REQUIRE(fail.size() == 1);
        CHECK(fail[0].measured_um == Approx(150.0).margin(1.0));
    }
    // 2) Oval pad: 2x1 mm at (10,10), right end arc center (10.5,10), r=0.5 mm.
    {
        const std::string pad = footprint("U1", 10, 10, smd("1", "oval", 0, 0, 2, 1, 1));
        const auto pass = findings(audit(pad + via(10.5 + 0.85 * s2, 10.0 + 0.85 * s2, 0.3, 0.2, 2), prof), "via_to_copper");
        CHECK(pass.empty());
        const auto fail = findings(audit(pad + via(10.5 + 0.75 * s2, 10.0 + 0.75 * s2, 0.3, 0.2, 2), prof), "via_to_copper");
        REQUIRE(fail.size() == 1);
        CHECK(fail[0].measured_um == Approx(150.0).margin(1.0));
    }
    // 3) Rotated roundrect pad (45 deg): local corner arc center (0.5, 0.5) rotates to (+sqrt(0.5), 0) = (10.707107, 10).
    {
        const std::string pad =
            "(footprint \"t:U1\" (layer \"F.Cu\") (at 10 10 45) (property \"Reference\" \"U1\" (at 0 0) (layer \"F.SilkS\")) "
            "(pad \"1\" smd roundrect (at 0 0 45) (size 2 2) (layers \"F.Cu\") (roundrect_rratio 0.25) (net 1 \"A\")))\n";
        const auto pass = findings(audit(pad + via(10.0 + s2 + 0.85, 10.0, 0.3, 0.2, 2), prof), "via_to_copper");
        CHECK(pass.empty());
        const auto fail = findings(audit(pad + via(10.0 + s2 + 0.75, 10.0, 0.3, 0.2, 2), prof), "via_to_copper");
        REQUIRE(fail.size() == 1);
        CHECK(fail[0].measured_um == Approx(150.0).margin(1.0));
    }
    // 4) Custom L-shaped pad: anchor 0.4x0.4 at (10,10), polygon arms extending to +2 mm in X and +2 mm in Y.
    {
        const std::string lpad =
            footprint("U1", 10, 10,
                      "(pad \"1\" smd custom (at 0 0) (size 0.4 0.4) (layers \"F.Cu\") (net 1 \"A\") "
                      "(options (clearance outline) (anchor rect)) "
                      "(primitives (gr_poly (pts (xy -0.2 -0.2) (xy 2.0 -0.2) (xy 2.0 0.2) (xy 0.2 0.2) (xy 0.2 2.0) (xy -0.2 2.0)) "
                      "(width 0) (fill yes))))");
        // Via inside bounding box notch at (11.0, 11.0): exact distance to arms is 700 um > 200 -> pass.
        CHECK(findings(audit(lpad + via(11.0, 11.0, 0.3, 0.2, 2), prof), "via_to_copper").empty());
        // Via 150 um from protruding arm tip at x=12.0 -> (12.25, 10.0) has wall at 12.15 -> exact gap 150 um -> fail.
        const auto fail = findings(audit(lpad + via(12.25, 10.0, 0.3, 0.2, 2), prof), "via_to_copper");
        REQUIRE(fail.size() == 1);
        CHECK(fail[0].measured_um == Approx(150.0).margin(1.0));
    }
    // 5) Via-in-pad overlap also uses exact pad shape (via outside rounded corner of roundrect SMD pad is not VIPPO).
    {
        const std::string pad = footprint("U1", 10, 10, smd("1", "roundrect", 0, 0, 2, 2, 1, "(roundrect_rratio 0.25)"));
        // Corner arc center (10.5, 10.5), r=0.5. Via r=0.25 (pad 0.5, drill 0.3) at d=0.78 along 45 deg:
        // gap to rounded corner = 30 um > 0 (pass), while sharp bbox corner overlaps by 177 um (false VIPPO before fix).
        const auto ok = audit(pad + via(10.5 + 0.78 * s2, 10.5 + 0.78 * s2, 0.5, 0.3, 1), prof);
        CHECK(ok.surcharge_findings.empty());
        const auto hit = audit(pad + via(10.5 + 0.72 * s2, 10.5 + 0.72 * s2, 0.5, 0.3, 1), prof);
        REQUIRE(hit.surcharge_findings.size() == 1);
        CHECK(hit.surcharge_findings[0].code == "filled_capped_via_required");
    }
}

TEST_CASE("fab_board_limits: only connect pads can be closer than the edge limit", "[fab_board_limits][item373]") {
    const std::string type = GENERATE("connect", "smd", "thru_hole");
    const bool castellated = GENERATE(false, true);
    CAPTURE(type, castellated);
    const auto pad = [&](double x) {
        std::ostringstream o;
        o << "(pad \"1\" " << type << " rect (at 0 0) (size 1 1) ";
        o << (type == "thru_hole" ? "(drill 0.4) (layers \"*.Cu\")" : "(layers \"F.Cu\")");
        if (castellated) o << " (property pad_prop_castellated)";
        o << " (net 1 \"A\"))";
        return footprint("JP1", x, 10, o.str());
    };
    for (double x : {0.635, 0.5}) {  // StickHub gap and flush with the edge
        CAPTURE(x);
        const auto hits = findings(audit(pad(x)), "copper_to_board_edge");
        if (type == "connect") {
            CHECK(hits.empty());
        } else {
            REQUIRE(hits.size() == 1);
            CHECK(hits.front().measured_um == Approx(x * 1000 - 500).margin(1e-6));
        }
    }
    CHECK(findings(audit(pad(0.7)), "copper_to_board_edge").empty());
    for (double x : {0.499999, -1.0}) {  // 1 nm outside, then fully outside the search window
        CAPTURE(x);
        const auto hits = findings(audit(pad(x)), "copper_to_board_edge");
        REQUIRE(hits.size() == 1);
        CHECK(hits.front().subject == "JP1-1");
        CHECK_THAT(hits.front().message, ContainsSubstring("outside"));
    }
}

TEST_CASE("fab_board_limits: a connect pad must stay out of cutouts", "[fab_board_limits][item373]") {
    const std::string hole = kEdge + R"((gr_circle (center 10 10) (end 12 10) (layer "Edge.Cuts")))";
    const auto hits = [&](double x, const std::string& shape, const std::string& edge) {
        const auto pad = footprint("J1", x, 10, "(pad \"1\" connect " + shape + " (at 0 0) (layers \"F.Cu\"))");
        return findings(audit(pad, jlc_profile(), edge), "copper_to_board_edge").size();
    };
    for (const std::string shape : {"rect (size 1 1)", "circle (size 1 1)", "oval (size 1 2)"}) {
        CAPTURE(shape);
        CHECK(hits(7.5, shape, hole) == 0);
        CHECK(hits(7.501, shape, hole) == 1);
        CHECK(hits(10, shape, hole) == 1);
        CHECK(hits(0.5, shape, kEdge) == 0);
        CHECK(hits(0.499, shape, kEdge) == 1);
    }
    // The cutout is under the pad, clear of its center and all four corners.
    CHECK(hits(7, "rect (size 8 8)", kEdge + R"((gr_rect (start 9 9) (end 10 10) (layer "Edge.Cuts")))") == 1);
    CHECK(hits(7, "rect (size 8 8)", kEdge + R"((gr_circle (center 9 9) (end 10 9) (layer "Edge.Cuts")))") == 1);
}

TEST_CASE("fab_board_limits: a pad must stay inside the joined outline", "[fab_board_limits][item373]") {
    // KiCad closes the 10 um gap in the right edge. The pad fits between the two ends.
    const std::string edge = R"(
        (gr_line (start 20 9.995) (end 20 0) (layer "Edge.Cuts"))
        (gr_line (start 20 0) (end 0 0) (layer "Edge.Cuts"))
        (gr_line (start 0 0) (end 0 20) (layer "Edge.Cuts"))
        (gr_line (start 0 20) (end 20 20) (layer "Edge.Cuts"))
        (gr_line (start 20 20) (end 20 10.005) (layer "Edge.Cuts")))";
    const auto pad = [](double x) {
        return footprint("J1", x, 10, R"((pad "1" connect rect (at 0 0) (size 1 0.008) (layers "F.Cu")))");
    };
    CHECK(findings(audit(pad(19.5), jlc_profile(), edge), "copper_to_board_edge").empty());
    CHECK(findings(audit(pad(19.6), jlc_profile(), edge), "copper_to_board_edge").size() == 1);
    const auto hole = footprint("H1", 0.4, 10, R"((pad "" np_thru_hole circle (at 0 0) (size 1 1) (drill 1) (layers "*.Cu")))");
    CHECK(findings(audit(hole), "copper_to_board_edge").size() == 1);
}

TEST_CASE("fab_board_limits: the connect exemption does not extend to other copper", "[fab_board_limits][item373]") {
    const auto items = footprint("J1", 0.635, 10, R"((pad "1" connect rect (at 0 0) (size 1 1) (layers "F.Cu") (net 1 "A")))")
                     + track(0.235, 2, 0.235, 4, 0.2, 1) + via(0.435, 6, 0.6, 0.3, 1) + zone(0.135, 14, 2, 16, 1);
    const auto hits = findings(audit(items), "copper_to_board_edge");
    REQUIRE(hits.size() == 3);
    for (const auto& hit : hits) {
        CHECK(hit.subject != "J1-1");
        CHECK(hit.measured_um == Approx(135).margin(1e-6));
    }
}

TEST_CASE("fab_board_limits: the StickHub jumper has a 135 um gap", "[fab_board_limits][item373]") {
    for (const char* root : {"/usr/share/kicad/demos", "/usr/local/share/kicad/demos",
                             "C:/Program Files/KiCad/10.0/share/kicad/demos", "/Applications/KiCad/demos",
                             "/Applications/KiCad/KiCad.app/Contents/SharedSupport/demos"}) {
        const auto path = std::filesystem::path(root) / "stickhub/StickHub.kicad_pcb";
        if (!std::filesystem::is_regular_file(path)) continue;
        auto pcb = read_kicad_pcb_file(path.string());
        const auto jumper = [&]() {
            auto hits = findings(audit_board_fab_profile(pcb, jlc_profile()), "copper_to_board_edge");
            std::erase_if(hits, [](const auto& f) { return f.subject != "JP1-1"; });
            return hits;
        };
        CHECK(jumper().empty());
        for (auto& fp : pcb.footprints) {
            if (fp.reference != "JP1") continue;
            for (auto& pad : fp.pads) {
                if (pad.pad_number != "1") continue;
                REQUIRE(pad.pad_type == "connect");
                pad.pad_type = "smd";
                const auto control = jumper();
                REQUIRE(control.size() == 1);
                CHECK(control.front().measured_um == Approx(135.0).margin(0.5));
                return;
            }
        }
        FAIL("StickHub has no JP1-1");
    }
    SKIP("KiCad StickHub demo is not installed");
}

TEST_CASE("fab_board_limits: a slot is measured with its real shape", "[fab_board_limits][item373]") {
    const auto prof = *lookup_fab_capability_profile("jlcpcb_2l_standard");  // PTH: 280 um to copper, 450 um to a hole
    const auto slot = [](const std::string& ref, double x, double y, const std::string& at, const std::string& drill) {
        return footprint(ref, x, y, "(pad \"1\" thru_hole oval (at 0 0" + at + ") (size 4.3 4.3) (drill oval " + drill +
                                        ") (layers \"*.Cu\") (net 1 \"A\"))");
    };
    // The slot is 3.6 mm along x and 1 mm along y, thus its walls are at 10 +- 1.8 and 10 +- 0.5 mm.
    const std::string along_x = GENERATE_COPY(slot("J1", 10, 10, "", "3.6 1"), slot("J1", 10, 10, " 90", "1 3.6"));
    CHECK(findings(audit(along_x + track(9, 10.88, 11, 10.88, 0.2, 2), prof), "pth_to_copper_outer").empty());
    const auto side = findings(audit(along_x + track(9, 10.87, 11, 10.87, 0.2, 2), prof), "pth_to_copper_outer");
    REQUIRE(side.size() == 1);
    CHECK(side[0].measured_um == Approx(270.0).margin(0.01));
    CHECK(findings(audit(along_x + track(12.18, 9, 12.18, 11, 0.2, 2), prof), "pth_to_copper_outer").empty());
    const auto end = findings(audit(along_x + track(12.17, 9, 12.17, 11, 0.2, 2), prof), "pth_to_copper_outer");
    REQUIRE(end.size() == 1);
    CHECK(end[0].measured_um == Approx(270.0).margin(0.01));

    // An arc of copper about the center of the slot: its near side is 0.27 mm from the end of the slot.
    const auto near_arc = findings(audit(along_x + arc(10, 10, 2.17, -40, 40, 0.2, 2), prof), "pth_to_copper_outer");
    REQUIRE(near_arc.size() == 1);
    CHECK(near_arc[0].measured_um == Approx(270.0).margin(0.01));
    CHECK(findings(audit(along_x + arc(10, 10, 2.18, -40, 40, 0.2, 2), prof), "pth_to_copper_outer").empty());

    // The wall of a round hole of 0.8 mm, 0.45 mm or 0.44 mm from the side and from the end of the slot.
    const auto round = [](double x, double y) {
        return footprint("J2", x, y, "(pad \"1\" thru_hole circle (at 0 0) (size 1.2 1.2) (drill 0.8) (layers \"*.Cu\") (net 1 \"A\"))");
    };
    CHECK(findings(audit(along_x + round(10, 11.35), prof), "pth_to_hole").empty());
    CHECK(findings(audit(along_x + round(12.65, 10), prof), "pth_to_hole").empty());
    for (const auto& hole : {round(10, 11.34), round(12.64, 10)}) {
        const auto close = findings(audit(along_x + hole, prof), "pth_to_hole");
        REQUIRE(close.size() == 1);
        CHECK(close[0].measured_um == Approx(440.0).margin(0.01));
    }
}

// The result of the Gerber check for one island, with a limit of 90 um. `points` are in mm. With `region` false they are
// the center line of a round track, and one point is a round pad.
FabErodedConnectivityReport gerber_island(const std::vector<std::pair<double, double>>& points, double width_mm, bool region) {
    GerberPackage pkg;
    pkg.job_path = "manifest.json";
    pkg.job_text = R"({"manifest_version": 1, "unit": "mm", "copper_layers": ["F.Cu"], "files": [
        {"path": "f.gtl", "role": "copper", "layer": "F.Cu", "copper_index": 0}]})";
    std::ostringstream f;
    f << "%FSLAX46Y46*%\n%MOMM*%\n%TF.FileFunction,Copper,L1,Top*%\n%ADD10C," << width_mm << "*%\n%LPD*%\nD10*\nG01*\n";
    if (points.size() == 1) f << "X5000000Y5000000D03*\n";
    if (region) f << "G36*\n";
    for (std::size_t i = 0; i < points.size(); ++i)
        f << 'X' << std::llround(points[i].first * 1e6) << 'Y' << std::llround(points[i].second * 1e6)
          << (i == 0 ? "D02*\n" : "D01*\n");
    if (region) f << 'X' << std::llround(points[0].first * 1e6) << 'Y' << std::llround(points[0].second * 1e6) << "D01*\nG37*\n";
    f << "M02*\n";
    pkg.files["f.gtl"] = f.str();
    return evaluate_gerber_eroded_connectivity(read_gerber_package(pkg), 90.0);
}

// The width that the Gerber check reports for the island, or 90 if it has no finding. The different check for a narrow
// bridge can give false findings up to 6 um above the limit. `skip_bridges` ignores them.
double gerber_width(const std::vector<std::pair<double, double>>& points, double width_mm, bool region, bool skip_bridges = false) {
    auto slivers = gerber_island(points, width_mm, region).sliver_findings;
    if (skip_bridges) std::erase_if(slivers, [](const FabSliverFinding& f) { return f.code == "fragile_sliver_connection"; });
    REQUIRE(slivers.size() < 2);
    if (slivers.empty()) return 90.0;
    CHECK(slivers[0].code == "below_min_track_width");
    return slivers[0].measured_width_um;
}

std::vector<std::pair<double, double>> turned(std::vector<std::pair<double, double>> points, double angle) {
    for (auto& [x, y] : points)
        std::tie(x, y) = std::pair{5 + x * std::cos(angle) - y * std::sin(angle), 5 + x * std::sin(angle) + y * std::cos(angle)};
    return points;
}

TEST_CASE("fab_board_limits: an isolated Gerber island at the limit passes in each direction", "[fab_board_limits][item373]") {
    const auto width = [](const std::vector<std::pair<double, double>>& points, double width_mm, bool region) { return gerber_width(points, width_mm, region); };
    const double angle = GENERATE(0.0, 10.0, 33.0, 45.0, 71.0) * std::numbers::pi / 180.0;
    CAPTURE(angle);
    const auto turn = [&](std::vector<std::pair<double, double>> points) { return turned(std::move(points), angle); };
    const auto straight = turn({{0, 0}, {1.7, 0}});
    // A bend is wider than its track, and it can stay when the track disappears.
    const auto bent = turn({{0, 0}, {1.7, 0}, {1.7, 1.3}});
    CHECK(width(straight, 0.0900, false) == 90.0);
    CHECK(width(straight, 0.0904, false) == 90.0);
    CHECK(width(bent, 0.1000, false) == 90.0);
    for (const auto& points : {straight, bent}) {
        CHECK(width(points, 0.0895, false) == Approx(89.5).margin(0.02));
        CHECK(width(points, 0.0750, false) == Approx(75.0).margin(0.02));
        CHECK(width(points, 0.0020, false) == Approx(2.0).margin(0.02));
    }
    CHECK(width(turn({{0, 0}, {0.015, 0}}), 0.0020, false) == Approx(2.0).margin(0.02));  // its sides are shorter than the limit
    // A closed track has an outline and a hole.
    CHECK(width(turn({{0, 0}, {1, 0}, {1, 1}, {0, 1}, {0, 0}}), 0.0750, false) == Approx(75.0).margin(0.02));
    // Draw a mesh in one stroke. The diagonal closes the fifth cell without retracing an edge.
    const auto mesh = turn({{0, 0.5}, {1, 0.5}, {1, 0}, {0.5, 0}, {0, 0}, {0, 1}, {1, 1}, {1, 0.5}, {0.5, 0}, {0.5, 1}});
    CHECK(gerber_width(mesh, 0.0800, false, true) == Approx(80.0).margin(0.02));
    for (const double wide : {0.1782, 0.1800, 0.1818}) CHECK(gerber_width(mesh, wide, false, true) == 90.0);
    CHECK(width({{5, 5}}, 0.0900, false) == 90.0);
    CHECK(width({{5, 5}}, 0.0890, false) == Approx(89.0).margin(0.4));
    // The widest circle in a triangle with sides of 0.3, 0.4 and 0.5 mm has a diameter of 0.2 mm.
    const auto triangle = [&](double scale) {
        return turn({{0, 0}, {0.3 * scale, 0}, {0, 0.4 * scale}});
    };
    CHECK(width(triangle(0.451), 0.1, true) == 90.0);
    CHECK(width(triangle(0.400), 0.1, true) == Approx(80.0).margin(0.1));
}

TEST_CASE("fab_board_limits: the width of a Gerber island is the width of its widest place", "[fab_board_limits][item373]") {
    using Points = std::vector<std::pair<double, double>>;
    const double angle = GENERATE(0.0, 17.0, 45.0, 71.0) * std::numbers::pi / 180.0;
    CAPTURE(angle);
    const auto region = [&](Points points) { return gerber_width(turned(std::move(points), angle), 0.1, true, true); };
    // The largest circle in a star goes through its inner corners.
    for (const int arms : {3, 4, 5}) {
        const auto star = [&](double diameter) {
            Points points;
            for (int i = 0; i < 2 * arms; ++i) {
                const double r = i % 2 == 0 ? 0.6 : 0.5 * diameter, a = std::numbers::pi * i / arms;
                points.emplace_back(r * std::cos(a), r * std::sin(a));
            }
            return region(points);
        };
        CAPTURE(arms);
        for (const double wide : {0.0901, 0.100, 0.160, 0.1782, 0.1800, 0.1818, 0.200}) CHECK(star(wide) == 90.0);
        for (const double narrow : {0.0890, 0.080, 0.030}) CHECK(star(narrow) == Approx(1000.0 * narrow).margin(0.1));
    }
    // The copper that stays between 3 round clearances with a radius of 0.5 mm. `r` is the largest circle.
    const auto between = [&](double r) {
        Points points;
        for (int k = 0; k < 3; ++k) {
            const double to_center = 2.0 * std::numbers::pi * k / 3.0;
            for (int i = -50; i <= 50; ++i) {
                const double a = to_center + std::numbers::pi - i * 0.01;
                points.emplace_back((0.5 + r) * std::cos(to_center) + 0.5 * std::cos(a),
                                    (0.5 + r) * std::sin(to_center) + 0.5 * std::sin(a));
            }
        }
        return region(points);
    };
    CHECK(between(0.046) == 90.0);
    CHECK(between(0.040) == Approx(80.0).margin(0.1));
    // A strip of 1 mm that is 0.08 mm wide at one end. Only the other end can have the minimum width.
    CHECK(region({{0, 0}, {1, 0}, {1, 0.1}, {0, 0.08}}) == 90.0);
    CHECK(region({{0, 0}, {1, 0}, {1, 0.085}, {0, 0.07}}) == Approx(84.5).margin(0.5));

    // The place where narrow tracks cross is wide, but the tracks are not.
    const auto cross = [&](double w) {
        const double h = 0.5 * w;
        return region({{-h, -0.5}, {h, -0.5}, {h, -h}, {0.5, -h}, {0.5, h}, {h, h}, {h, 0.5}, {-h, 0.5}, {-h, h}, {-0.5, h}, {-0.5, -h}, {-h, -h}});
    };
    CHECK(cross(0.080) == Approx(80.0).margin(0.02));
    for (const double wide : {0.0901, 0.1782, 0.1800, 0.1818}) CHECK(cross(wide) == 90.0);
    // A long straight side is opposite to the junction of a T.
    const auto tee = [&](double w) {
        const double h = 0.5 * w;
        return region({{-1, -h}, {1, -h}, {1, h}, {h, h}, {h, 1}, {-h, 1}, {-h, h}, {-1, h}});
    };
    CHECK(tee(0.080) == Approx(80.0).margin(0.02));
    CHECK(tee(0.0890) == Approx(89.0).margin(0.02));
    for (const double wide : {0.0901, 0.1782, 0.1800, 0.1818}) CHECK(tee(wide) == 90.0);
    // Three junctions at 1/4, 1/2 and 3/4 of the long side.
    CHECK(region({{-1, -0.04}, {1, -0.04}, {1, 0.04}, {0.54, 0.04}, {0.54, 0.3}, {0.46, 0.3}, {0.46, 0.04}, {0.04, 0.04}, {0.04, 0.3},
                  {-0.04, 0.3}, {-0.04, 0.04}, {-0.46, 0.04}, {-0.46, 0.3}, {-0.54, 0.3}, {-0.54, 0.04}, {-1, 0.04}}) == Approx(80.0).margin(0.02));
    // A short edge opposite to the junction has large circles only.
    CHECK(region({{-1, -0.04}, {-0.005, -0.04}, {-0.005, -0.039}, {0.005, -0.039}, {0.005, -0.04}, {1, -0.04}, {1, 0.04}, {0.04, 0.04},
                  {0.04, 1}, {-0.04, 1}, {-0.04, 0.04}, {-1, 0.04}}) == Approx(80.0).margin(0.2));
    // An island with a narrow track and a track that is wide enough is not too narrow in each place.
    CHECK(region({{0, -0.04}, {1, -0.04}, {1, -0.046}, {1.5, -0.046}, {1.5, 0.046}, {1, 0.046}, {1, 0.04}, {0, 0.04}}) == 90.0);
    // A narrow track is not reported if its island has a place that is 2 times as wide.
    const auto pad = [&](double size) {
        const double h = 0.5 * size;
        return region({{0, -0.03}, {1, -0.03}, {1, -h}, {1 + size, -h}, {1 + size, h}, {1, h}, {1, 0.03}, {0, 0.03}});
    };
    CHECK(pad(0.125) == 90.0);
    CHECK(pad(0.1212) == 90.0);
    CHECK(pad(0.1188) == Approx(60.0).margin(0.02));
    CHECK(pad(0.115) == Approx(60.0).margin(0.02));
    const auto sharp = turned({{0, 0}, {2, 0}, {0.2, 0.5}}, angle);
    CHECK(gerber_width(sharp, 0.080, false) == Approx(80.0).margin(0.3));
    CHECK(gerber_width(sharp, 0.090, false) == 90.0);
    // A track with a radius of 1 mm that consists of short segments, and a long track with rough sides.
    Points curve, rough;
    for (int i = 0; i < 30; ++i) curve.emplace_back(std::cos(i / 9.0), std::sin(i / 9.0));
    CHECK(gerber_width(turned(curve, angle), 0.080, false) == Approx(80.0).margin(0.3));
    CHECK(gerber_width(turned(curve, angle), 0.090, false) == 90.0);
    for (int i = 0; i <= 400; ++i) rough.emplace_back(0.01 * i, i % 2 ? 0.004 : 0.0);
    for (int i = 400; i >= 0; --i) rough.emplace_back(0.01 * i, 0.08);
    CHECK(region(rough) == Approx(78.0).margin(3.0));
    // The longer part has a point.
    CHECK(region({{0, -0.04}, {3, -0.04}, {7, 0}, {3, 0.04}, {0, 0.04}}) == Approx(80.0).margin(0.1));
}

TEST_CASE("fab_board_limits: the width check of a long Gerber island bounds the number of search squares", "[fab_board_limits][item373]") {
    // Use a long diagonal so that a bound based on the square size alone subdivides the whole track.
    constexpr double kAngle = std::numbers::pi / 6.0;
    // A track below the limit needs a second search for a wide junction or a pad.
    constexpr std::int64_t kSquaresPerSearch = 150000;
    const double width = GENERATE(0.0600, 0.0891, 0.0900, 0.0909, 0.1200, 0.1782, 0.1791, 0.1800, 0.1809, 0.1818);
    CAPTURE(width);
    const double h = 0.5 * width;
    const auto check = [&](const std::vector<std::pair<double, double>>& points, bool region) {
        const auto report = gerber_island(turned(points, kAngle), width, region);
        CAPTURE(points.size(), region);
        CHECK(report.width_check_squares < (width < 0.0900 ? 2 : 1) * kSquaresPerSearch);
        const auto narrow = std::count_if(report.sliver_findings.begin(), report.sliver_findings.end(), [&](const FabSliverFinding& f) {
            if (f.code != "below_min_track_width") return false;
            CHECK(f.measured_width_um == Approx(1000.0 * width).margin(0.5));
            return true;
        });
        CHECK(narrow == (width < 0.0896 ? 1 : 0));
    };
    check({{0, 0}, {400, 0}}, false);
    check({{0, 0}, {200, 0}, {200, 200}}, false);
    check({{0, -h}, {400, -h}, {400, h}, {0, h}}, true);
    // The part with a point is longer than the part with parallel sides, so the search measures the island.
    check({{0, -h}, {190, -h}, {400, 0}, {190, h}, {0, h}}, true);
}

TEST_CASE("fab_board_limits: a trapezoid pad has the shape and the direction of KiCad", "[fab_board_limits][item373]") {
    auto prof = *lookup_fab_capability_profile("jlcpcb_2l_standard");  // 200 um from an unplated hole to copper
    const auto board = [](double dx, double dy, double angle, const std::string& layer, double hole_x, double hole_y) {
        std::ostringstream o;
        o << "(footprint \"t:P1\" (layer \"" << layer << "\") (at 10 10) (property \"Reference\" \"P1\" (at 0 0) (layer \"F.SilkS\")) "
          << "(pad \"1\" smd trapezoid (at 0 0 " << angle << ") (size 1.4 2) (rect_delta " << dx << ' ' << dy << ") (layers \""
          << layer << "\") (net 1 \"A\")))\n";
        return o.str() + footprint("H1", 10 + hole_x, 10 + hole_y,
                                   "(pad \"\" np_thru_hole circle (at 0 0) (size 1 1) (drill 1) (layers \"*.Cu\" \"*.Mask\"))");
    };
    SECTION("the corners agree with KiCad 10.0.9") {
        struct Row {
            double dx, dy, angle;
            std::string layer;  // "" is a plated hole of 0.5 mm with an offset
            std::vector<Vec2> corners;  // from the center of the pad position, in um
        };
        const auto row = GENERATE(values<Row>({
            {0.4, 0, 0, "F.Cu", {{-700, -1200}, {700, -800}, {700, 800}, {-700, 1200}}},
            {0.4, 0, 90, "F.Cu", {{-1200, 700}, {-800, -700}, {800, -700}, {1200, 700}}},
            {0, 0.4, 0, "F.Cu", {{-500, -1000}, {500, -1000}, {900, 1000}, {-900, 1000}}},
            {0, 0.4, 90, "F.Cu", {{-1000, 500}, {-1000, -500}, {1000, -900}, {1000, 900}}},
            {0.4, 0, 90, "B.Cu", {{-1200, 700}, {-800, -700}, {800, -700}, {1200, 700}}},
            {0, 0.4, 90, "B.Cu", {{-1000, 500}, {-1000, -500}, {1000, -900}, {1000, 900}}},
            {0.4, 0, 30, "B.Cu", {{-1206.2, -689.2}, {206.2, -1042.8}, {1006.2, 342.8}, {-6.2, 1389.2}}},
            {0, -0.4, 215, "F.Cu", {{1310.8, 302.9}, {-163.7, 1335.4}, {-983.2, -532.4}, {-164.0, -1105.9}}},
            {0.3, 0.4, 30, "F.Cu", {{-1008.0, -745.9}, {8.0, -986.1}, {1204.4, 286.1}, {-204.4, 1445.9}}},
            {0.4, 0, 90, "", {{-1000, 400}, {-600, -1000}, {1000, -1000}, {1400, 400}}},
            {0, 0.4, 30, "", {{-573.2, -592.8}, {292.8, -1092.8}, {1639.2, 439.2}, {80.4, 1339.2}}}}));
        CAPTURE(row.dx, row.dy, row.angle, row.layer);
        std::ostringstream o;
        o << "(pad \"1\" " << (row.layer.empty() ? "thru_hole" : "smd") << " trapezoid (at 0 0 " << row.angle
          << ") (size 1.4 2) (rect_delta " << row.dx << ' ' << row.dy << ") "
          << (row.layer.empty() ? "(drill 0.5 (offset 0.3 0.2)) (layers \"*.Cu\")" : "(layers \"" + row.layer + "\")") << " (net 1 \"A\"))";
        const KiCadPcb pcb = read_kicad_pcb(board_text(footprint("P1", 10, 10, o.str())));
        const auto shapes = detail::exact_pad_geometry(pcb).at(&pcb.footprints.at(0).pads.at(0)).shapes;
        REQUIRE(shapes.size() == 1);
        REQUIRE(shapes[0].pts.size() == 4);
        for (std::size_t i = 0; i < 4; ++i) {
            CAPTURE(i);
            CHECK(shapes[0].pts[i].x - 10000.0 == Approx(row.corners[i].x).margin(0.06));
            CHECK(shapes[0].pts[i].y - 10000.0 == Approx(row.corners[i].y).margin(0.06));
        }
    }
    SECTION("the wide end is at +Y for a positive second number") {
        const auto narrow = run_audit(board(0, 1, 0, "F.Cu", 0.95, -1.67), kLooseProject);
        CHECK(narrow.count("npth_to_copper") == 0);
        CHECK(narrow.rc != 3);
        const auto wide = run_audit(board(0, 1, 0, "F.Cu", 0.95, 1.67), kLooseProject);
        CHECK(wide.count("npth_to_copper") == 1);
        CHECK(wide.rc == 3);
    }
    SECTION("the distance to a hole agrees with the DRC of KiCad 10.0.9") {
        struct Row {
            double dx, dy, angle;
            std::string layer;
            double hole_y, kicad_um;
        };
        const auto row = GENERATE(values<Row>({
            {0, 1, 0, "F.Cu", 1.67, 170.0}, {0, 1, 0, "F.Cu", -1.67, 505.7}, {0, 1, 30, "F.Cu", 1.67, 421.3},
            {0, 1, 30, "F.Cu", -1.67, 791.0}, {0, 1, 215, "B.Cu", 1.67, 412.9}, {0, 1, 215, "B.Cu", -1.67, 64.5},
            {0, -1, 0, "F.Cu", 1.67, 505.7}, {0, -1, 0, "F.Cu", -1.67, 170.0}, {0, -1, 90, "B.Cu", 1.67, 792.4},
            {0, -1, 215, "B.Cu", -1.67, 794.8}, {0.5, 0, 0, "F.Cu", 1.67, 450.5}, {0.5, 0, 90, "B.Cu", 1.67, 470.0},
            {-0.5, 0, 90, "B.Cu", 1.67, 490.4}, {-0.5, 0, 215, "B.Cu", 1.67, 299.3}, {0.3, 0.4, 0, "F.Cu", 1.67, 317.1},
            {0.3, 0.4, 0, "F.Cu", -1.67, 435.4}, {0.3, 0.4, 30, "F.Cu", -1.67, 654.7}, {0.3, 0.4, 90, "B.Cu", 1.67, 292.9},
            {0.3, 0.4, 215, "B.Cu", 1.67, 426.0}, {0.3, 0.4, 215, "B.Cu", -1.67, 379.7}}));
        CAPTURE(row.dx, row.dy, row.angle, row.layer, row.hole_y);
        prof.npth_to_copper_um = 900.0;
        const auto hits = findings(audit(board(row.dx, row.dy, row.angle, row.layer, 0.95, row.hole_y), prof), "npth_to_copper");
        REQUIRE(hits.size() == 1);
        CHECK(hits[0].measured_um == Approx(row.kicad_um).margin(0.1));
    }
    SECTION("copper spacing and the board edge use the same shape") {
        // The wide end goes to x = 11.2 mm at y = 11 mm, and the narrow end goes to x = 10.2 mm at y = 9 mm.
        const std::string pad = board(0, 1, 0, "F.Cu", 5, 5);
        CHECK(findings(audit(pad + track(11.35, 10.95, 11.35, 12, 0.1, 2), prof), "copper_spacing_violation").empty());
        const auto near = findings(audit(pad + track(11.33, 10.95, 11.33, 12, 0.1, 2), prof), "copper_spacing_violation");
        REQUIRE(near.size() == 1);
        CHECK(near[0].measured_um == Approx(80.0).margin(0.1));
        CHECK(findings(audit(pad + track(11.0, 8, 11.0, 9.05, 0.1, 2), prof), "copper_spacing_violation").empty());
        const auto edge = [](double right) {
            return "(gr_rect (start 0 0) (end " + std::to_string(right) + " 20) (stroke (width 0.05) (type solid)) (fill none) (layer \"Edge.Cuts\"))";
        };
        const auto pad_only = pad.substr(0, pad.find('\n') + 1);
        const auto close = findings(audit(pad_only, prof, edge(11.3)), "copper_to_board_edge");
        REQUIRE(close.size() == 1);
        CHECK(close[0].measured_um == Approx(100.0).margin(0.1));
        CHECK(close[0].y_um > 10900.0);
    }
}

TEST_CASE("fab_board_limits: a selected profile refuses a different copper weight", "[fab_board_limits][item263]") {
    const std::string stack = R"((stackup (layer "F.Cu" (type "copper") (thickness 0.035))
                                          (layer "B.Cu" (type "copper") (thickness 0.070))))";
    const std::string items = track(5, 5, 9, 5, 0.05, 1) + track(5, 5.1, 9, 5.1, 0.05, 2) +
        footprint("J1", 14, 14, R"((pad "1" thru_hole circle (at 0 0) (size 1.2 1.2) (drill 1) (layers "*.Cu" "*.Mask")))");
    auto text = board_text(items);
    text.insert(text.find("(setup ") + 7, stack);
    UnifiedAuditOptions opt;
    opt.board_audit.fab_profile = standard_2layer_fab_profile_2026();
    const auto result = run_unified_board_audit(read_kicad_pcb(text), nullptr, opt);
    const auto& fab = result.board_audit.fab_profile;
    CHECK_FALSE(fab.hard_limits_passed());
    CHECK(fab.hard_limit_findings.empty());
    CHECK(fab.track_widths_checked == 0);
    CHECK(fab.spacing_objects_checked == 0);
    for (const char* key : {"min_track_width", "min_copper_spacing", "min_pth_annular_ring"}) {
        const auto* g = gap(fab, key, "B.Cu");
        REQUIRE(g);
        CHECK_FALSE(g->partial);
    }
    CHECK(result.verdict.verdict == BoardVerdict::Incomplete);
    CHECK(result.verdict.exit_code == 2);
    CHECK_FALSE(fab.copper_assumed);
    auto direct = opt.board_audit;
    direct.verdict_input.emplace();
    const auto board = audit_board(read_kicad_pcb(text), nullptr, direct);
    REQUIRE(board.verdict);
    CHECK(board.verdict->verdict == BoardVerdict::Incomplete);
    CHECK_THAT(result.verdict.summary, ContainsSubstring("profile"));
    const std::vector<std::string> args = {"--fab-profile", "jlcpcb_2l_standard"};
    const auto mismatch = run_audit(items, "", args, stack);
    INFO(mismatch.err);
    CHECK(mismatch.rc == 2);
    CHECK_THAT(mismatch.json, ContainsSubstring("fab_profile.min_track_width"));
    CHECK_THAT(mismatch.json, ContainsSubstring("fab_profile_condition_mismatch"));
    CHECK_THAT(mismatch.html, ContainsSubstring("B.Cu") && ContainsSubstring("2026-12-26.1"));
    CHECK_THAT(mismatch.out, ContainsSubstring("jlcpcb_2l_standard@2026-12-26.1"));
    CHECK(run_audit(items, "", {}, stack).rc == 0);
    const auto mixed = run_audit(items + track(2, 0.16, 9, 0.16, 0.2, 1), "", args, stack);
    CHECK(mixed.rc == 3);
    CHECK(mixed.count("copper_to_board_edge") == 1);
    CHECK(mixed.count("below_min_track_width") == 0);
    CHECK_THAT(mixed.json, ContainsSubstring("fab_profile_condition_mismatch"));
}

TEST_CASE("fab_board_limits: two-layer copper weight boundaries", "[fab_board_limits][item263]") {
    const auto [id, thickness, limit, ring] = GENERATE(std::tuple{"jlcpcb_2l_standard", 35, 100, 180},
                                                       std::tuple{"jlcpcb_2l_2oz", 70, 160, 254});
    const std::string copper = std::to_string(thickness / 1000.0);
    const std::string stack = "(stackup (layer \"F.Cu\" (type \"copper\") (thickness " + copper +
                              ")) (layer \"B.Cu\" (type \"copper\") (thickness " + copper + ")))";
    const auto delta = GENERATE(-1, 0, 1);
    CAPTURE(id, delta);
    const auto width = (limit + delta) / 1000.0;
    const auto size = std::to_string(1.0 + (ring + delta) / 500.0);
    const auto pin = footprint("J1", 14, 14, "(pad \"1\" thru_hole circle (at 0 0) (size " + size + " " + size +
                               ") (drill 1) (layers \"*.Cu\" \"*.Mask\"))");
    const auto r = run_audit(track(5, 5, 9, 5, width, 1) + track(5, 5 + 2 * width, 9, 5 + 2 * width, width, 2) + pin,
                             "", {"--fab-profile", id}, stack);
    INFO(r.err);
    CHECK(r.rc == (delta < 0 ? 3 : 0));
    CHECK(r.count("below_min_track_width") == (delta < 0 ? 2 : 0));
    CHECK(r.count("copper_spacing_violation") == (delta < 0 ? 1 : 0));
    CHECK(r.count("below_min_pth_annular_ring") == (delta < 0 ? 1 : 0));
    CHECK_THAT(r.json, !ContainsSubstring("fab_profile_condition_mismatch"));
}

TEST_CASE("fab_board_limits: service copper and missing weight are distinguishable", "[fab_board_limits][item263]") {
    auto pcb = read_kicad_pcb(board_text(track(5, 5, 9, 5, 0.15, 1)));
    auto selected = *lookup_fab_capability_profile("oshpark_2l");
    CHECK(audit_board_fab_profile(pcb, selected).copper_assumed);
    for (const char* name : {"F.Cu", "B.Cu"}) {
        auto& cu = pcb.stackup.copper_layers.emplace_back();
        cu.canonical_name = name;
        cu.thickness_um = 35.6;
    }
    const auto service = audit_board_fab_profile(pcb, selected);
    CHECK_FALSE(service.condition_mismatch());
    CHECK_FALSE(service.copper_assumed);
    CHECK(service.track_widths_checked == 1);
    selected = *lookup_fab_capability_profile("jlcpcb_2l_2oz");
    for (const auto thickness : {35.0, 52.5, 69.9, 70.1, 105.0}) {
        pcb.stackup.copper_layers.front().thickness_um = thickness;
        pcb.stackup.copper_layers.back().thickness_um = 70.0;
        const auto wrong = audit_board_fab_profile(pcb, selected);
        CHECK(wrong.copper_mismatch);
        CHECK(wrong.track_widths_checked == 0);
    }
}

TEST_CASE("fab_board_limits: Gerber inspection refuses a conflicting explicit profile before erosion",
          "[fab_board_limits][item263][cli]") {
    const auto layers = GENERATE(2, 4);
    const auto width = GENERATE("0.190", "0.155");
    CAPTURE(layers, width);
    const TempDir tmp;
    const auto manifest = tmp.path / "full.json";
    const std::string header = "%FSLAX46Y46*%\n%MOMM*%\n%TF.SameCoordinates,SLIV190*%\n";
    std::ofstream(tmp.path / "prof.gm1") << header << "%TF.FileFunction,Profile,NP*%\n%ADD10C,0.1*%\nD10*\nG01*\n"
        "X0Y0D02*\nX20000000Y0D01*\nX20000000Y20000000D01*\nX0Y20000000D01*\nX0Y0D01*\nM02*\n";
    std::ofstream(tmp.path / "board-PTH.drl") << "M48\n;#@! TF.SameCoordinates,SLIV190\n;#@! TF.FileFunction,Plated,1,"
        << layers << ",PTH\nFMAT,2\nMETRIC\nT1C0.800\n%\nG90\nG05\nT1\nX5.000Y5.000\nX15.000Y5.000\nM30\n";
    std::ofstream job(manifest);
    job << R"({"manifest_version":1,"unit":"mm","copper_layers":["F.Cu",)"
        << (layers == 4 ? R"("In1.Cu","In2.Cu",)" : "")
        << R"("B.Cu"],"files":[{"path":"prof.gm1","role":"profile"},)"
        << R"({"path":"board-PTH.drl","role":"drill","plating":"plated","span":[0,)" << layers - 1 << "]}";
    for (int i = 0; i < layers; ++i) {
        const auto file = std::string("t") + std::to_string(i) + ".gbr";
        const std::string name = i == 0 ? "F.Cu" : i == layers - 1 ? "B.Cu" : "In" + std::to_string(i) + ".Cu";
        job << R"(,{"path":")" << file << R"(","role":"copper","layer":")" << name << R"(","copper_index":)" << i << "}";
        std::ofstream(tmp.path / file) << header << "%TF.FileFunction,Copper,L" << i + 1 << ","
            << (i == 0 ? "Top" : i == layers - 1 ? "Bot" : "Inr") << "*%\n"
            "%TA.AperFunction,ComponentPad*%\n%ADD10C,1.600000*%\n%TA.AperFunction,Conductor*%\n%ADD11C,"
            << width << "*%\n%LPD*%\n%TO.N,SIG_A*%\nD10*\nX5000000Y5000000D03*\nX15000000Y5000000D03*\n"
            "D11*\nG01*\nX5000000Y5000000D02*\nX15000000Y5000000D01*\nM02*\n";
    }
    job << "]}";
    job.close();
    const auto gerber = read_gerber_directory(tmp.path.string(), "full.json");
    REQUIRE(gerber.job.copper_layer_count == layers);
    const auto registration = build_gerber_physical_connectivity(gerber);
    REQUIRE(registration.file_registration_ok);
    REQUIRE(registration.drill_registration_ok);
    const auto profile = *lookup_fab_capability_profile("jlcpcb_2l_2oz");
    const auto direct = audit_gerber_fab_profile(gerber, profile);
    CHECK(direct.profile.id == profile.id);
    CHECK(direct.copper_assumed);
    const auto reference = audit_gerber_fab_profile(gerber);
    CHECK(reference.profile.id == "2026-standard-multilayer");
    REQUIRE(reference.eroded_connectivity);
    CHECK(reference.eroded_connectivity->min_track_width_um == 90);
    CHECK(reference.hard_limits_passed());
    std::ostringstream out, err;
    const std::vector<std::string> inspect = {"--inspect-gerber", manifest.string()};
    REQUIRE(run_cli(inspect, out, err) == kExitOk);
    CHECK_THAT(out.str(), ContainsSubstring(R"("id":"2026-standard-multilayer")"));
    out.str("");
    auto args = inspect;
    args.insert(args.end(), {"--fab-profile", profile.id});
    const int rc = run_cli(args, out, err);
    if (layers == 4) {
        CHECK(rc == kExitError);
        CHECK(out.str().empty());
        CHECK_THAT(err.str(), ContainsSubstring("requires 2 copper layers, but board has 4"));
        CHECK(direct.layer_mismatch);
        CHECK_FALSE(direct.hard_limits_passed());
        CHECK_FALSE(direct.eroded_connectivity);
        CHECK(direct.hard_limit_findings.empty());
        CHECK(direct.surcharge_findings.empty());
        CHECK(direct.pth_holes_checked == 0);
        REQUIRE(gap(direct, "profile", "board has 4"));
        const auto json = gerber_inspect_json(gerber, profile);
        CHECK_THAT(json, ContainsSubstring(R"("condition_mismatch":true)") && ContainsSubstring(R"("hard_limits_passed":false)"));
        CHECK_THAT(json, ContainsSubstring(R"("eroded_connectivity":null)"));
        args.insert(args.end(), {"--report", (tmp.path / "error.json").string()});
        CHECK(run_cli(args, out, err) == kExitError);
        std::ifstream input(tmp.path / "error.json");
        const std::string failure((std::istreambuf_iterator<char>(input)), {});
        CHECK_THAT(failure, ContainsSubstring("dru.fab_profile_layer_mismatch") && !ContainsSubstring("fab_profile_audit"));
    } else {
        CHECK(rc == kExitOk);
        CHECK_FALSE(direct.condition_mismatch());
        REQUIRE(direct.eroded_connectivity);
        CHECK(direct.eroded_connectivity->min_track_width_um == 160);
        const bool narrow = std::string_view(width) == "0.155";
        CHECK(direct.hard_limits_passed() == !narrow);
        CHECK(findings(direct, "fragile_sliver_connection").size() == (narrow ? 2u : 0u));
        CHECK_THAT(out.str(), ContainsSubstring(R"("id":"jlcpcb_2l_2oz")") && ContainsSubstring(R"("copper_assumed":true)"));
    }
}

TEST_CASE("fab_board_limits: a named heavy copper process uses its assumption without thickness", "[fab_board_limits][item263]") {
    const auto result = run_audit(track(3, 5, 9, 5, 0.155, 1), "", {"--fab-profile", "jlcpcb_2l_2oz"});
    CHECK(result.rc == kExitDrcFailed);
    CHECK(result.count("below_min_track_width") == 1);
    CHECK_THAT(result.json, ContainsSubstring(R"("copper_assumed":true)") && ContainsSubstring(R"("condition_mismatch":false)"));
}
