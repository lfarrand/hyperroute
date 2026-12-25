// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
// Item 377: each reader of the board outline must see round corners, arcs in polygons and curves.
#include <catch2/catch_test_macros.hpp>
#include <catch2/matchers/catch_matchers_floating_point.hpp>

#include "board_shapes.hpp"
#include "kr/board_audit.hpp"
#include "kr/diff_pair_router.hpp"
#include "kr/diff_pair_tuner.hpp"
#include "kr/finding_witness.hpp"
#include "kr/kicad_pcb.hpp"
#include "kr/length_match.hpp"
#include "kr/place_route_loop.hpp"
#include "kr/placement_io.hpp"
#include "kr/placer.hpp"
#include "kr/teardrops.hpp"

#include <algorithm>
#include <array>
#include <cmath>
#include <iomanip>
#include <sstream>
#include <string>
#include <vector>

using namespace kr;
using Catch::Matchers::WithinAbs;

namespace {

// All sizes in this file are in mm. Only the results of the readers are in um.
Vec2 turn(Vec2 p, double deg) {
    const double a = deg * std::acos(-1.0) / 180.0, c = std::cos(a), s = std::sin(a);
    return {p.x * c + p.y * s, -p.x * s + p.y * c};
}

std::string xy(Vec2 p) {
    std::ostringstream o;
    o << std::fixed << std::setprecision(6) << p.x << " " << p.y;
    return o.str();
}

// A drawing on the board, or in a footprint that has a position and an angle.
struct Frame {
    const char* name;
    bool footprint = false;
    Vec2 at{};
    double deg = 0.0;
    std::string prefix() const { return footprint ? "fp_" : "gr_"; }
    std::string point(Vec2 p) const { return xy(footprint ? turn(p - at, -deg) : p); }
    std::string wrap(const std::string& body) const {
        if (!footprint) return body;
        std::ostringstream o;
        o << "(footprint \"T:EDGE\" (layer \"F.Cu\") (uuid \"e0000000-0000-4000-8000-000000000000\") (at " << xy(at) << " "
          << deg << ") (property \"Reference\" \"H9\" (at 0 0) (layer \"F.SilkS\")) (locked yes) (attr board_only)" << body
          << ")";
        return o.str();
    }
};
const std::array<Frame, 4> kFrames{{{"board"}, {"0 deg", true, {20, 10}, 0}, {"90 deg", true, {20, 10}, 90},
                                    {"30 deg", true, {20, 10}, 30}}};

// The true shape: a rectangle with round corners, which `deg` turns around `at`.
struct Rounded {
    Vec2 lo, hi;
    double r;
    Vec2 at{};
    double deg = 0.0;
    // The distance from the edge in mm. It is negative inside.
    double distance(Vec2 p) const {
        p = at + turn(p - at, -deg);
        const Vec2 q{std::abs(p.x - (lo.x + hi.x) / 2) - (hi.x - lo.x) / 2 + r,
                     std::abs(p.y - (lo.y + hi.y) / 2) - (hi.y - lo.y) / 2 + r};
        return norm(Vec2{std::max(q.x, 0.0), std::max(q.y, 0.0)}) + std::min(std::max(q.x, q.y), 0.0) - r;
    }
    // Points of the edge and their outward normals.
    std::vector<std::pair<Vec2, Vec2>> edge() const {
        std::vector<std::pair<Vec2, Vec2>> out;
        const std::array<Vec2, 4> c{{{hi.x - r, hi.y - r}, {lo.x + r, hi.y - r}, {lo.x + r, lo.y + r}, {hi.x - r, lo.y + r}}};
        for (int i = 0; i < 4; ++i) {
            for (int k = 0; k <= 40; ++k) {
                const double a = (i * 90 + k * 2.25) * std::acos(-1.0) / 180.0;
                const Vec2 n{std::cos(a), std::sin(a)};
                // Not the ends: there the normal of a sharp corner is not known.
                if (k > 0 && k < 40 && r > 0) out.push_back({at + turn(c[i] + n * r - at, deg), turn(n, deg)});
            }
            const Vec2 side{i % 2 == 0 ? (i == 0 ? 1.0 : -1.0) : 0.0, i % 2 == 1 ? (i == 1 ? 1.0 : -1.0) : 0.0};
            const Vec2 middle{(lo.x + hi.x) / 2 + side.x * (hi.x - lo.x) / 2, (lo.y + hi.y) / 2 + side.y * (hi.y - lo.y) / 2};
            out.push_back({at + turn(middle - at, deg), turn(side, deg)});
        }
        return out;
    }
};

const std::string kEdge = " (stroke (width 0.05) (type solid)) (fill no) (layer \"Edge.Cuts\"))";
const std::array<std::string, 4> kKinds{"arc", "rect", "polyarc", "curve"};
// One arc with equal ends. KiCad writes this for a full circle. It needs a shape that is a circle.
const std::string kFullArc = "fullarc";

std::string radius_text(double r) { return " (radius " + xy({r, 0}).substr(0, xy({r, 0}).find(' ')) + ")"; }

// The shape as text. `Frame::point` keeps the board position, so only `rect` needs a multiple of 90 degrees.
std::string draw(const std::string& kind, const Frame& f, const Rounded& s) {
    const auto [x0, y0] = s.lo;
    const auto [x1, y1] = s.hi;
    const double r = s.r, d = r * (1 - std::sqrt(0.5));
    const std::string head = "(" + f.prefix();
    if (kind == kFullArc) {
        const std::string a = f.point({x1, y0 + r});
        return f.wrap(head + "arc (start " + a + ") (mid " + f.point({x0, y0 + r}) + ") (end " + a + ")" + kEdge);
    }
    if (kind == "rect") return f.wrap(head + "rect (start " + f.point(s.lo) + ") (end " + f.point(s.hi) + ")" + radius_text(r) + kEdge);
    struct Corner {
        Vec2 a, m, b, c;
    };
    const std::array<Corner, 4> corners{{{{x0, y0 + r}, {x0 + d, y0 + d}, {x0 + r, y0}, {x0, y0}},
                                         {{x1 - r, y0}, {x1 - d, y0 + d}, {x1, y0 + r}, {x1, y0}},
                                         {{x1, y1 - r}, {x1 - d, y1 - d}, {x1 - r, y1}, {x1, y1}},
                                         {{x0 + r, y1}, {x0 + d, y1 - d}, {x0, y1 - r}, {x0, y1}}}};
    std::string out;
    if (kind == "polyarc") {
        for (const auto& c : corners)
            out += " (arc (start " + f.point(c.a) + ") (mid " + f.point(c.m) + ") (end " + f.point(c.b) + "))";
        return f.wrap(head + "poly (pts" + out + ")" + kEdge);
    }
    for (std::size_t i = 0; i < 4; ++i) {
        const auto& c = corners[i];
        const Vec2 next = corners[(i + 1) % 4].a;
        if (norm(next - c.b) > 1e-6) out += head + "line (start " + f.point(c.b) + ") (end " + f.point(next) + ")" + kEdge;
        if (kind == "arc") {
            out += head + "arc (start " + f.point(c.a) + ") (mid " + f.point(c.m) + ") (end " + f.point(c.b) + ")" + kEdge;
        } else {
            constexpr double k = 0.5522847498;  // this curve is at most 0.03% of the radius from the arc
            out += head + "curve (pts (xy " + f.point(c.a) + ") (xy " + f.point(c.a + (c.c - c.a) * k) + ") (xy " +
                   f.point(c.b + (c.c - c.b) * k) + ") (xy " + f.point(c.b) + "))" + kEdge;
        }
    }
    return f.wrap(out);
}

std::string board(const std::string& body) {
    return "(kicad_pcb (version 20260206) (generator \"pcbnew\") (generator_version \"10.0\") (general (thickness 1.6))"
           " (layers (0 \"F.Cu\" signal) (2 \"B.Cu\" signal) (25 \"Edge.Cuts\" user) (31 \"F.CrtYd\" user) (29 \"B.CrtYd\" user))"
           " (setup (stackup (layer \"F.Cu\" (type \"copper\") (thickness 0.035)) (layer \"dielectric 1\" (type \"core\")"
           " (thickness 1.51) (material \"FR4\") (epsilon_r 4.5)) (layer \"B.Cu\" (type \"copper\") (thickness 0.035))))" +
           body + ")";
}

struct Pad {
    Vec2 at, size;
    std::string net;
    double drill = 0.0;
};
std::string part(const std::string& ref, Vec2 at, const std::vector<Pad>& pads, Vec2 courtyard = {}) {
    std::string s = "(footprint \"T:" + ref + "\" (layer \"F.Cu\") (uuid \"" + ref + "\") (at " + xy(at) +
                    ") (property \"Reference\" \"" + ref + "\" (at 0 0) (layer \"F.SilkS\"))";
    if (courtyard.x > 0) {
        s += "(fp_rect (start " + xy(courtyard * -1.0) + ") (end " + xy(courtyard) +
             ") (stroke (width 0.05) (type solid)) (fill no) (layer \"F.CrtYd\"))";
    }
    int n = 0;
    for (const auto& p : pads) {
        ++n;
        s += "(pad \"" + std::to_string(n) + "\" " + (p.drill > 0 ? "thru_hole circle" : "smd rect") + " (at " + xy(p.at) +
             ") (size " + xy(p.size) + ")" + (p.drill > 0 ? " (drill " + std::to_string(p.drill) + ")" : "") + " (layers \"" +
             (p.drill > 0 ? "*.Cu" : "F.Cu") + "\") (net \"" + p.net + "\") (uuid \"" + ref + std::to_string(n) + "\"))";
    }
    return s + ")";
}
std::string track(Vec2 a, Vec2 b, const std::string& net, double width = 0.2) {
    return "(segment (start " + xy(a) + ") (end " + xy(b) + ") (width " + std::to_string(width) + ") (layer \"F.Cu\") (net \"" +
           net + "\") (uuid \"" + net + xy(a) + "\"))";
}
std::string keepout(Vec2 a, Vec2 b) {
    return "(zone (net 0) (net_name \"\") (layers \"F.Cu\") (hatch edge 0.5) (connect_pads (clearance 0)) (min_thickness 0.25)"
           " (keepout (tracks not_allowed) (vias not_allowed) (pads allowed) (copperpour allowed) (footprints allowed))"
           " (fill (thermal_gap 0.5) (thermal_bridge_width 0.5)) (polygon (pts (xy " + xy(a) + ") (xy " + xy({b.x, a.y}) +
           ") (xy " + xy(b) + ") (xy " + xy({a.x, b.y}) + "))))";
}

KiCadDesignRules edge_rules() {
    KiCadDesignRules rules;
    rules.board_rules.min_clearance_um = 150.0;
    rules.board_rules.min_copper_edge_clearance_um = 500.0;
    KiCadNetClass net;
    net.name = "Default";
    net.clearance_um = 150.0;
    net.track_width_um = 200.0;
    net.diff_pair_width_um = net.diff_pair_gap_um = 200.0;
    rules.net_classes.push_back(net);
    return rules;
}

// The smallest distance in um from the copper of a track to the edge of a board with this shape.
double track_edge_gap(const KiCadPcb& pcb, const Rounded& s) {
    double gap = 1e300;
    for (const auto& t : pcb.segments) {
        for (int i = 0; i <= 50; ++i) {
            const Vec2 p = t.start_um + (t.end_um - t.start_um) * (i / 50.0);
            gap = std::min(gap, -s.distance(p * 0.001) * 1000 - t.width_um / 2);
        }
    }
    return gap;
}

// The smallest distance in um from the copper of a track to a cutout.
double track_hole_gap(const KiCadPcb& pcb, const Rounded& hole) {
    double gap = 1e300;
    for (const auto& t : pcb.segments) {
        for (int i = 0; i <= 50; ++i) {
            const Vec2 p = t.start_um + (t.end_um - t.start_um) * (i / 50.0);
            gap = std::min(gap, hole.distance(p * 0.001) * 1000 - t.width_um / 2);
        }
    }
    return gap;
}

// The frames of a scenario. A rectangle at 30 degrees is not the same shape, so it has no such case.
template <class Check>
void each_case(Check check) {
    for (const auto& kind : kKinds) {
        for (const auto& frame : kFrames) {
            if (kind == "rect" && frame.deg == 30) continue;
            CAPTURE(kind, frame.name);
            check(kind, frame);
        }
    }
}
// The same for a shape that is a circle.
template <class Check>
void each_round_case(Check check) {
    each_case(check);
    for (const auto& frame : kFrames) {
        CAPTURE(kFullArc, frame.name);
        check(kFullArc, frame);
    }
}

// Shapes that no reader can use.
const std::array<std::string, 10> kBroken{
    "(gr_arc (start 5 5) (end 8 8) (layer \"Edge.Cuts\"))",
    "(gr_curve (pts (xy 5 5) (xy 6 5) (xy 7 6)) (layer \"Edge.Cuts\"))",
    "(gr_poly (pts (xy 5 5) (xy 6 5)) (layer \"Edge.Cuts\"))",
    "(gr_circle (center 5 5) (end 5 5) (layer \"Edge.Cuts\"))",
    // An item in a polygon that is not a point, and an arc without `mid`.
    "(gr_poly (pts (xy 5 5) (xy 9 5) (bow (start 9 5) (end 9 9)) (xy 9 9) (xy 5 9)) (layer \"Edge.Cuts\"))",
    "(gr_poly (pts (xy 5 5) (xy 9 5) (arc (start 9 5) (end 9 9)) (xy 5 9)) (layer \"Edge.Cuts\"))",
    // The direction of a full circle in a polygon is not known.
    "(gr_poly (pts (xy 5 5) (xy 9 5) (arc (start 9 9) (mid 12 9) (end 9 9)) (xy 5 9)) (layer \"Edge.Cuts\"))",
    // No circle goes through these points.
    "(gr_arc (start 5 5) (mid 5 5) (end 5 5) (layer \"Edge.Cuts\"))",
    "(gr_arc (start 5 5) (mid 9 5) (end 9 5) (layer \"Edge.Cuts\"))",
    "(gr_arc (start 5 5) (mid 1 5) (end 5.000001 5) (layer \"Edge.Cuts\"))",
};
const std::string kSquare = "(gr_rect (start 0 0) (end 40 30) (layer \"Edge.Cuts\"))";

bool has_note(const std::vector<std::string>& notes) {
    return std::count_if(notes.begin(), notes.end(), [](const std::string& s) {
               return s.starts_with("HyperRoute cannot read ") && s.find("The board edge is not complete") != std::string::npos;
           }) == 1;
}

}  // namespace

TEST_CASE("Each outline reader gives the true edge", "[outline_shapes]") {
    // The largest error of the placer is 1 um. The other readers have 5 um.
    std::vector<std::string> kinds(kKinds.begin(), kKinds.end());
    kinds.push_back(kFullArc);
    for (const auto& kind : kinds) {
        for (const auto& frame : kFrames) {
            for (const double radius : {0.0, 0.05, 3.0, 5.0, 99.0}) {
                if (kind != "rect" && (radius == 0.0 || radius > 5.0)) continue;
                if (kind == kFullArc && radius != 5.0) continue;
                for (const bool cutout : {false, true}) {
                    CAPTURE(kind, frame.name, radius, cutout);
                    // The local shape has no tilt, so a rectangle turns with its footprint.
                    const Frame local{frame.name, frame.footprint, frame.at, 0};
                    Rounded shape{{10, 5}, {kind == kFullArc ? 20.0 : 26.0, 15}, radius};
                    std::string text = draw(kind, local, shape);
                    if (frame.footprint) {
                        const auto at = text.find("(at ");
                        text.replace(at, text.find(')', at) - at, "(at " + xy(frame.at) + " " + std::to_string(frame.deg));
                        shape.at = frame.at;
                        shape.deg = frame.deg;
                    }
                    shape.r = std::min(radius, 5.0);  // the limit is half of the short side
                    if (cutout) text += "(gr_rect (start -20 -20) (end 60 50) (layer \"Edge.Cuts\"))";
                    const auto pcb = read_kicad_pcb(board(text));
                    const double curve = kind == "curve" ? 0.0003 * shape.r : 0.0;

                    const auto placement = extract_placement_board(pcb);
                    const auto snapshot = build_board_geometry_snapshot(pcb);
                    const auto cuts = detail::read_edge_cuts(pcb);
                    CHECK(placement.outlines.size() == 1);
                    CHECK(placement.cutouts.size() == (cutout ? 1 : 0));
                    CHECK(placement.warnings.empty());
                    CHECK(snapshot.outlines.size() == (cutout ? 2 : 1));
                    CHECK(snapshot.notes.empty());
                    CHECK(cuts.notes.empty());
                    CHECK(cuts.outline.size() >= 4);
                    int placer_wrong = 0, witness_wrong = 0;
                    double worst = -1e300;
                    for (const auto& [p, n] : shape.edge()) {
                        for (const double side : {-1.0, 1.0}) {
                            const bool on_board = (side < 0) != cutout;
                            placer_wrong += placement.inside_outline((p + n * side * (0.0012 + curve)) * 1000) != on_board;
                            witness_wrong += point_on_board_outline(snapshot, (p + n * side * (0.008 + curve)) * 1000) != on_board;
                        }
                        double gap = 1e300;
                        for (const auto& e : cuts.segments)
                            gap = std::min(gap, dist_point_segment(p * 1000, e.a, e.b) - e.half_stroke_um + 25.0);
                        worst = std::max(worst, gap);
                    }
                    CHECK(placer_wrong == 0);
                    CHECK(witness_wrong == 0);
                    // Each point of the true edge is in the copper-free capsules, without the line width.
                    CHECK(worst <= 0.01 + curve * 1000);
                    for (const auto& e : cuts.segments) {
                        CHECK(e.half_stroke_um <= 25.0 + kArcChordErrorUm + 1e-9);
                        if (cutout && std::max(std::abs(shape.distance(e.a * 0.001)), std::abs(shape.distance(e.b * 0.001))) > 1) continue;
                        CHECK_THAT(shape.distance(e.a * 0.001), WithinAbs(0.0, 1e-5 + curve));
                    }
                }
            }
        }
    }
}

TEST_CASE("A curve can go outside the box of its ends", "[outline_shapes]") {
    const auto pcb = read_kicad_pcb(board(
        "(gr_curve (pts (xy 0 0) (xy -5 -20) (xy 15 -20) (xy 10 0)) (stroke (width 0)) (layer \"Edge.Cuts\"))"
        "(gr_line (start 10 0) (end 10 10) (layer \"Edge.Cuts\")) (gr_line (start 10 10) (end 0 10) (layer \"Edge.Cuts\"))"
        "(gr_line (start 0 10) (end 0 0) (layer \"Edge.Cuts\"))"));
    const auto placement = extract_placement_board(pcb);
    REQUIRE(placement.outlines.size() == 1);
    CHECK_THAT(placement.outline_bbox().y0, WithinAbs(-15000.0, 1.0));
    CHECK(placement.inside_outline({5000, -14990}));
    CHECK_FALSE(placement.inside_outline({5000, -15010}));
    CHECK_THAT(build_board_geometry_snapshot(pcb).bounds_um.y0, WithinAbs(-15000.0, 5.0));
    const auto cuts = detail::read_edge_cuts(pcb);
    double worst = -1e300;
    for (int i = 0; i <= 1000; ++i) {
        const double t = i / 1000.0, s = 1 - t;
        const Vec2 p = Vec2{-5, -20} * (3 * s * s * t) + Vec2{15, -20} * (3 * s * t * t) + Vec2{10, 0} * (t * t * t);
        double gap = 1e300;
        for (const auto& e : cuts.segments) gap = std::min(gap, dist_point_segment(p * 1000, e.a, e.b) - e.half_stroke_um);
        worst = std::max(worst, gap);
    }
    CHECK(worst <= 0.001);

    // A straight curve needs one chord.
    double error = -1;
    CHECK(detail::curve_points({{{0, 0}, {1, 0}, {2, 0}, {3, 0}}}, 5.0, error).size() == 2);
    CHECK(error == 0.0);
    // A very large curve gets the limit of chords, and the error says so.
    CHECK(detail::curve_points({{{0, 0}, {0, 1e12}, {1e12, 1e12}, {1e12, 0}}}, 1.0, error).size() == kMaxArcChords + 1u);
    CHECK(error > 1.0);
}

TEST_CASE("Each outline reader reports a shape that it cannot read", "[outline_shapes]") {
    const auto rules = edge_rules();
    DiffPairIntent intent;
    intent.name = "D";
    intent.net_p = "D_P";
    intent.net_n = "D_N";
    LengthMatchOptions lengths;
    lengths.groups.emplace_back();
    REQUIRE(parse_length_group_spec("g:M*;tol=0.25mm", lengths.groups.back()));
    const std::string copper = part("U1", {4, 14}, {{{0, 0}, {.3, .2}, "D_P"}, {{0, .4}, {.3, .2}, "D_N"}}) +
                               part("U2", {30, 14}, {{{0, 0}, {.3, .2}, "D_P"}, {{0, .4}, {.3, .2}, "D_N"}}) +
                               track({4, 14}, {30, 14}, "D_P") + track({4, 14.4}, {20, 14.4}, "D_N") +
                               track({20, 14.4}, {20, 16.4}, "D_N") + track({20, 16.4}, {21, 16.4}, "D_N") +
                               track({21, 16.4}, {21, 14.4}, "D_N") + track({21, 14.4}, {30, 14.4}, "D_N") +
                               track({4, 20}, {30, 20}, "M0") + track({4, 25}, {30, 25}, "M1");
    auto check = [&](const std::string& shape, bool expected) {
        CAPTURE(shape);
        const auto pcb = read_kicad_pcb(board(kSquare + shape + copper));
        CHECK(has_note(extract_placement_board(pcb).warnings) == expected);
        CHECK(has_note(match_board_lengths(pcb, &rules, lengths).warnings) == expected);
        CHECK(has_note(route_diff_pairs(pcb, {intent}, rules, {}).notes) == expected);
        CHECK(has_note(tune_diff_pair_skew(pcb, intent, &rules, {}).notes) == expected);
        CHECK(has_note(cleanup_native_diff_pair(pcb, intent, &rules).notes) == expected);
        CHECK(has_note(cleanup_native_length_matched(pcb, &rules).notes) == expected);
        TeardropPlanResult teardrops;
        apply_teardrops_to_pcb_text(pcb, {}, &rules, &teardrops);
        CHECK(has_note(teardrops.notes) == expected);
        CHECK((format_teardrop_and_pi_report_json(&teardrops, nullptr, nullptr).find("\"notes\": [\"HyperRoute cannot read") != std::string::npos) == expected);
        const auto bundle = build_finding_witness_bundle(pcb, audit_board(pcb));
        CHECK(has_note(bundle.geometry.notes) == expected);
        const std::string text = "HyperRoute cannot read 1 shape on Edge.Cuts.";
        CHECK((format_finding_witness_bundle_json(bundle).find("\"outline_note\": \"" + text) != std::string::npos) == expected);
        CHECK((render_finding_witness_html_section(bundle).find("<p class=\"hr-w-note\">" + text) != std::string::npos) == expected);
    };
    for (const auto& shape : kBroken) check(shape, true);
    // Text on this layer is not a board edge in KiCad.
    check("(gr_text \"EDGE\" (at 5 5) (layer \"Edge.Cuts\"))", false);
    check("(gr_circle (center 5 5) (end 6 5) (layer \"Edge.Cuts\"))", false);
    // A polygon can have an arc of some nanometers after rounding.
    check("(gr_poly (pts (xy 5 5) (arc (start 9 5) (mid 9 5) (end 9.000002 5)) (xy 9 9)) (layer \"Edge.Cuts\"))", false);

    const auto two = read_kicad_pcb(board(kBroken[0] + kBroken[1]));
    CHECK(detail::read_edge_cuts(two).notes ==
          std::vector<std::string>{"HyperRoute cannot read 2 shapes on Edge.Cuts. The board edge is not complete, "
                                   "for example near (6, 5.5) mm."});
    CHECK(detail::read_edge_cuts(two).outline.empty());
}

TEST_CASE("The length tuner stays away from a round outline", "[outline_shapes]") {
    // The empty space for the meanders is near the top left corner.
    const auto rules = edge_rules();
    const Rounded shape{{0, 0}, {40, 30}, 12};
    LengthMatchOptions opt;
    opt.groups.emplace_back();
    REQUIRE(parse_length_group_spec("g:M*;tol=0.25mm", opt.groups.back()));
    each_case([&](const std::string& kind, const Frame& frame) {
        const auto pcb = read_kicad_pcb(board(
            draw(kind, frame, shape) +
            part("U1", {4.5, 4.6}, {{{0, 0}, {.3, .3}, "M0"}, {{0, 16}, {.3, .3}, "M1"}}) +
            part("U2", {12, 4.6}, {{{0, 0}, {.3, .3}, "M0"}}) + part("U3", {32.5, 20.6}, {{{0, 0}, {.3, .3}, "M1"}}) +
            track({4.5, 4.6}, {12, 4.6}, "M0") + track({4.5, 20.6}, {32.5, 20.6}, "M1") + keepout({4, 5}, {14, 9})));
        const auto r = match_board_lengths(pcb, &rules, opt);
        CHECK(track_edge_gap(r.modified ? read_kicad_pcb(r.tuned_pcb_text) : pcb, shape) >= 499.0);
    });
}

TEST_CASE("The pair router stays away from a round outline", "[outline_shapes]") {
    // The short way around the keepout is through the cut corner.
    const auto rules = edge_rules();
    const Rounded shape{{1, 1}, {29, 15}, 7};
    DiffPairIntent intent;
    intent.name = "D";
    intent.net_p = "D_P";
    intent.net_n = "D_N";
    intent.preferred_width_um = intent.preferred_gap_um = 200;
    intent.allowed_layers = {"F.Cu"};
    DiffPairRouteOptions opt;
    opt.allow_vias = false;
    each_case([&](const std::string& kind, const Frame& frame) {
        const auto pcb = read_kicad_pcb(board(
            draw(kind, frame, shape) +
            part("U1", {18, 4.5}, {{{0, 0}, {.5, .25}, "D_P"}, {{0, .5}, {.5, .25}, "D_N"}}) +
            part("J1", {27, 6}, {{{0, 0}, {.5, .25}, "D_P"}, {{0, .5}, {.5, .25}, "D_N"}}) + keepout({24, 2.6}, {25.5, 12})));
        const auto r = route_diff_pairs(pcb, {intent}, rules, opt);
        REQUIRE(r.pairs_routed == 1);
        CHECK(track_edge_gap(read_kicad_pcb(r.routed_pcb_text), shape) >= 499.0);
    });
    each_round_case([&](const std::string& kind, const Frame& frame) {
        // A round cutout on the direct way.
        const Rounded hole{{12, 6}, {18, 12}, 3};
        const auto cutout = route_diff_pairs(read_kicad_pcb(board(
            "(gr_rect (start 0 0) (end 30 20) (layer \"Edge.Cuts\"))" + draw(kind, frame, hole) +
            part("U1", {5, 9}, {{{0, 0}, {.5, .25}, "D_P"}, {{0, .5}, {.5, .25}, "D_N"}}) +
            part("J1", {25, 9}, {{{0, 0}, {.5, .25}, "D_P"}, {{0, .5}, {.5, .25}, "D_N"}}))), {intent}, rules, opt);
        REQUIRE(cutout.pairs_routed == 1);
        CHECK(track_hole_gap(read_kicad_pcb(cutout.routed_pcb_text), hole) >= 499.0);
    });
}

TEST_CASE("The pair tuner stays away from a round outline", "[outline_shapes]") {
    const auto rules = edge_rules();
    const Rounded shape{{5, 10.7}, {48, 30}, 9};
    DiffPairIntent intent;
    intent.name = "D";
    intent.net_p = "D_P";
    intent.net_n = "D_N";
    intent.preferred_width_um = intent.preferred_gap_um = 200;
    DiffPairTuneOptions opt;
    opt.skew_limit_um = 100;
    opt.uncoupled_length_limit_um = 1e6;
    opt.impedance_tolerance_ohm = 1e6;
    opt.check_em_effective_skew = false;
    each_round_case([&](const std::string& kind, const Frame& frame) {
        const std::string copper =
            part("U1", {8, 14}, {{{0, 0}, {.3, .2}, "D_P"}, {{0, .4}, {.3, .2}, "D_N"}}) +
            part("U2", {40, 14}, {{{0, 0}, {.3, .2}, "D_P"}, {{0, .4}, {.3, .2}, "D_N"}}) + track({8, 14}, {40, 14}, "D_P") +
            track({8, 14.4}, {30, 14.4}, "D_N") + track({30, 14.4}, {30, 16.4}, "D_N") + track({30, 16.4}, {31, 16.4}, "D_N") +
            track({31, 16.4}, {31, 14.4}, "D_N") + track({31, 14.4}, {40, 14.4}, "D_N") + keepout({13, 10.9}, {42, 13.6});
        auto tuned = [&](const std::string& edge) {
            const auto r = tune_diff_pair_skew(read_kicad_pcb(board(edge + copper)), intent, &rules, opt);
            return read_kicad_pcb(r.modified ? r.tuned_pcb_text : board(edge + copper));
        };
        if (kind != kFullArc) CHECK(track_edge_gap(tuned(draw(kind, frame, shape)), shape) >= 499.0);
        // A small round cutout in the space that the meander uses without it.
        const std::string square = "(gr_rect (start 5 10.7) (end 48 30) (layer \"Edge.Cuts\"))";
        const Rounded hole{{9.6, 11.7}, {10.7, 12.8}, 0.55};
        CHECK(track_hole_gap(tuned(square), hole) < 499.0);
        CHECK(track_hole_gap(tuned(square + draw(kind, frame, hole)), hole) >= 499.0);
    });
}

TEST_CASE("A teardrop stays away from a round cutout", "[outline_shapes]") {
    const auto rules = edge_rules();
    const Rounded hole{{7.30, 11.36}, {10.30, 14.36}, 1.5};
    each_round_case([&](const std::string& kind, const Frame& frame) {
        const auto pcb = read_kicad_pcb(board(
            "(gr_rect (start 0 0) (end 30 30) (layer \"Edge.Cuts\"))" + draw(kind, frame, hole) +
            part("J1", {6, 15}, {{{0, 0}, {3, 3}, "S", .8}}) + part("J2", {20, 15}, {{{0, 0}, {1.6, 1.6}, "S", .8}}) +
            track({6, 15}, {20, 15}, "S", .25)));
        TeardropPlanResult plan;
        apply_teardrops_to_pcb_text(pcb, {}, &rules, &plan);
        CHECK(plan.generated.size() == 1);  // the pad that is not beside the cutout
        CHECK(plan.skipped_for_clearance == 1);
        for (const auto& t : plan.generated) {
            for (const auto& p : t.polygon_um) CHECK(hole.distance(p * 0.001) >= 0.499);
        }
    });
}

TEST_CASE("The placer keeps parts in a round outline", "[outline_shapes]") {
    // Eight parts need the corners of the board, if the corners are not round.
    const Rounded shape{{0, 0}, {11, 8}, 4};
    const Vec2 half{1.5, 0.8};
    each_case([&](const std::string& kind, const Frame& frame) {
        std::string body = draw(kind, frame, shape);
        for (int i = 0; i < 8; ++i) {
            body += part("R" + std::to_string(i + 1), {2.0 + 3 * i, 24},
                         {{{-.8, 0}, {.8, .9}, "P" + std::to_string(i)}, {{.8, 0}, {.8, .9}, "P" + std::to_string((i + 1) % 8)}}, half);
        }
        const std::string text = board(body);
        const auto pcb = read_kicad_pcb(text);
        const auto placement = extract_placement_board(pcb);
        const auto placed = place_board(build_placer_board_from_placement(placement, pcb));
        int in_board = 0;
        for (const auto& m : extract_placement_moves(placement, placed.board)) {
            if (m.ref.starts_with("H") || m.new_y_um > 10000) continue;  // the parts that have no place stay at y = 24 mm
            ++in_board;
            CAPTURE(m.ref, m.new_x_um, m.new_y_um, m.new_angle_deg);
            for (const Vec2 c : {half, half * -1.0, Vec2{half.x, -half.y}, Vec2{-half.x, half.y}})
                CHECK(shape.distance(Vec2{m.new_x_um, m.new_y_um} * 0.001 + turn(c, m.new_angle_deg)) <= 0.0011);
        }
        CHECK(in_board >= 5);
    });
}

TEST_CASE("A finding at a round cutout has its highlight", "[outline_shapes]") {
    for (const auto& kind : {"arc", "rect", "polyarc"}) {
        for (const auto& frame : kFrames) {
            CAPTURE(kind, frame.name);
            const Rounded hole{{12, 6}, {18, 12}, 0.4};
            if (std::string(kind) == "rect" && frame.deg == 30) continue;
            const auto pcb = read_kicad_pcb(board("(gr_rect (start 0 0) (end 30 20) (layer \"Edge.Cuts\"))" + draw(kind, frame, hole)));
            BoardAuditReport audit = audit_board(pcb);
            audit.inside_corners = audit_inside_corners(pcb, 500.0);
            REQUIRE(audit.inside_corners.findings.size() == 4);
            const auto bundle = build_finding_witness_bundle(pcb, audit);
            const std::string html = render_finding_witness_html_section(bundle);
            for (const auto& f : audit.inside_corners.findings) {
                CHECK_THAT(f.radius_um, WithinAbs(400.0, 0.1));
                CHECK(bundle.geometry.find_object(f.object_id) != nullptr);
                const auto w = std::find_if(bundle.witnesses.begin(), bundle.witnesses.end(),
                                            [&](const FindingWitness& x) { return x.object_id == f.object_id; });
                REQUIRE(w != bundle.witnesses.end());
                CHECK(w->highlight_allowed);
                CHECK(resolve_witness_selection(bundle, w->witness_id).highlight_allowed);
                CHECK(html.find("data-object-id=\"" + f.object_id) != std::string::npos);
            }
        }
    }
    // The chords of a curve make no corners.
    const auto pcb = read_kicad_pcb(board("(gr_rect (start 0 0) (end 30 20) (layer \"Edge.Cuts\"))" +
                                          draw("curve", kFrames[0], {{12, 6}, {18, 12}, 3})));
    const auto snapshot = build_board_geometry_snapshot(pcb);
    CHECK(snapshot.outlines.size() == 2);
    CHECK(std::none_of(snapshot.objects.begin(), snapshot.objects.end(),
                       [](const BoardGeometryObject& o) { return o.object_type == "outline_corner"; }));
}

TEST_CASE("The length tuner stays away from a round cutout and from a circle", "[outline_shapes]") {
    const auto rules = edge_rules();
    LengthMatchOptions opt;
    opt.groups.emplace_back();
    REQUIRE(parse_length_group_spec("g:M*;tol=0.25mm", opt.groups.back()));
    const std::string copper =
        part("U1", {14, 8}, {{{0, 0}, {.3, .3}, "M0"}, {{-6, 12}, {.3, .3}, "M1"}}) +
        part("U2", {24, 8}, {{{0, 0}, {.3, .3}, "M0"}}) + part("U3", {30, 20}, {{{0, 0}, {.3, .3}, "M1"}}) +
        track({14, 8}, {24, 8}, "M0") + track({8, 20}, {30, 20}, "M1") + keepout({12, 8.5}, {26, 14});
    auto tuned = [&](const std::string& edge) {
        const auto r = match_board_lengths(read_kicad_pcb(board(edge + copper)), &rules, opt);
        REQUIRE(r.modified);
        return read_kicad_pcb(r.tuned_pcb_text);
    };
    const std::string square = "(gr_rect (start -10 -10) (end 50 50) (layer \"Edge.Cuts\"))";
    const Rounded hole{{16.5, 3}, {20.5, 7}, 2}, round{{5.5, 5.5}, {33.5, 33.5}, 14};
    CHECK(track_hole_gap(tuned(square), hole) < 499.0);
    CHECK(track_edge_gap(tuned(square), round) < 499.0);
    each_round_case([&](const std::string& kind, const Frame& frame) {
        CHECK(track_hole_gap(tuned(square + draw(kind, frame, hole)), hole) >= 499.0);
        CHECK(track_edge_gap(tuned(draw(kind, frame, round)), round) >= 499.0);
    });
}

TEST_CASE("The error of a large edge in the teardrops is at most 0.5 um", "[outline_shapes]") {
    const auto rules = edge_rules();
    // The pad is on the right of a cutout with a radius of 50 mm, or in a round board. It moves along the
    // edge, so that the nearest point is in turn near the middle and near the end of a chord.
    for (const std::string kind : {"circle", "fullarc", "arc", "curve"}) {
        for (const bool cutout : {true, false}) {
            double low = 1e300, high = -1e300;
            for (int step = 0; step < 6; ++step) {
                const double r = 50.0, a = (20 + step * 0.09) * std::acos(-1.0) / 180.0;
                const Vec2 n{std::cos(a), std::sin(a)}, t{-n.y, n.x};
                const Rounded shape{{-r, -r}, {r, r}, r};
                std::string edge = kind == "circle" ? "(gr_circle (center 0 0) (end 50 0)" + kEdge : draw(kind, kFrames[0], shape);
                if (cutout) edge += "(gr_rect (start -90 -90) (end 90 90) (layer \"Edge.Cuts\"))";
                // The distance in um from the teardrop to the true edge, or a negative value if there is none.
                auto gap = [&](double offset) {
                    const Vec2 p = n * (cutout ? r + offset : r - offset), q = p + t * 10.0;
                    const auto pcb = read_kicad_pcb(board(edge + part("J1", p, {{{0, 0}, {1.6, 1.6}, "S", .8}}) +
                                                          track(p, q, "S", .25)));
                    TeardropPlanResult plan;
                    apply_teardrops_to_pcb_text(pcb, {}, &rules, &plan);
                    double out = 1e300;
                    for (const auto& drop : plan.generated) {
                        for (std::size_t i = 0; i < drop.polygon_um.size(); ++i) {
                            const Vec2 u = drop.polygon_um[i], v = drop.polygon_um[(i + 1) % drop.polygon_um.size()];
                            for (int k = 0; k < 20; ++k) {
                                const Vec2 m = (u + (v - u) * (k / 20.0)) * 0.001;
                                double d = norm(m) - r;
                                if (kind == "curve") {  // not a true circle: measure the curve
                                    const Vec2 c1 = Vec2{r, r * 0.5522847498}, c2 = Vec2{r * 0.5522847498, r};
                                    double best = 1e300;
                                    const double t0 = std::atan2(m.y, m.x) / std::acos(0.0);
                                    for (int j = -400; j <= 400; ++j) {
                                        const double w = t0 + j * 1e-4, z = 1 - w;
                                        const Vec2 b = Vec2{r, 0} * (z * z * z) + c1 * (3 * z * z * w) + c2 * (3 * z * w * w) + Vec2{0, r} * (w * w * w);
                                        best = std::min(best, norm(b - m));
                                    }
                                    d = std::copysign(best, d);
                                }
                                out = std::min(out, (cutout ? d : -d) * 1000);
                            }
                        }
                    }
                    return plan.generated.empty() ? -1.0 : out;
                };
                double no = 0.6, yes = 3.0;
                REQUIRE(gap(no) < 0);
                REQUIRE(gap(yes) > 0);
                while (yes - no > 1e-5) (gap((yes + no) / 2) > 0 ? yes : no) = (yes + no) / 2;
                low = std::min(low, gap(yes));
                high = std::max(high, gap(yes));
            }
            CAPTURE(kind, cutout, low, high);
            // The rule is 500 um, and the tool adds a margin of 10 um.
            CHECK(low >= 509.95);
            CHECK(high <= 511.1);
        }
    }
}

TEST_CASE("The placer reads an old arc and refuses an incomplete polygon", "[outline_shapes]") {
    const std::string old_arc = "(gr_arc (start 5 5) (end 7 5) (angle 180) (layer \"Edge.Cuts\"))"
                                "(gr_line (start 7 5) (end 3 5) (layer \"Edge.Cuts\"))";
    const auto old = read_kicad_pcb(board(kSquare + old_arc));
    CHECK(extract_placement_board(old).warnings.empty());
    CHECK(extract_placement_board(old).cutouts.size() == 1);
    CHECK(detail::outline_warnings(old, true).empty());
    CHECK(has_note(detail::outline_warnings(old)));
    // Without the arc, the `xy` points make a smaller cutout.
    for (const auto& shape : kBroken) {
        CAPTURE(shape);
        const auto pcb = read_kicad_pcb(board(kSquare + shape));
        CHECK(extract_placement_board(pcb).cutouts.empty());
        CHECK(has_note(extract_placement_board(pcb).warnings));
        CHECK(has_note(detail::outline_warnings(pcb, true)));
    }
}

TEST_CASE("The audit measures a full circle that is one arc", "[outline_shapes]") {
    const auto cutouts = [](const std::string& shape) {
        std::vector<Box> skipped;
        const auto edges = detail::board_edges(read_kicad_pcb(board(shape)), skipped);
        CHECK(skipped.empty());
        return edges;
    };
    const auto circle = cutouts("(gr_circle (center 10 10) (end 13 10) (layer \"Edge.Cuts\"))");
    const auto arc = cutouts("(gr_arc (start 13 10) (mid 7 10) (end 13 10) (layer \"Edge.Cuts\"))");
    REQUIRE(circle.size() == 2);
    REQUIRE(arc.size() == 2);
    for (std::size_t i = 0; i < 2; ++i) {
        CHECK(norm(circle[i].a - arc[i].a) < 1e-6);
        CHECK(norm(circle[i].b - arc[i].b) < 1e-6);
        CHECK(norm(*circle[i].mid - *arc[i].mid) < 1e-6);
    }
}

TEST_CASE("Edge.Cuts joins a gap up to ten micrometres and locates a larger gap", "[item384][outline_shapes]") {
    for (const double gap : {0.01, 0.010001, 0.04}) {
        const auto pcb = read_kicad_pcb(board(
            "(gr_line (start 10 10) (end 40 10) (layer \"Edge.Cuts\"))"
            "(gr_line (start " + std::to_string(40 + gap) + " 10) (end 40 30) (layer \"Edge.Cuts\"))"
            "(gr_line (start 40 30) (end 10 30) (layer \"Edge.Cuts\"))"
            "(gr_line (start 10 30) (end 10 10) (layer \"Edge.Cuts\"))"));
        const auto cuts = detail::read_edge_cuts(pcb);
        REQUIRE(cuts.outline.size() == 4);
        CHECK_THAT(cuts.outline[1].x, WithinAbs(gap == 0.01 ? 40000 : 40000 + gap * 1000, 1e-6));
        CHECK(cuts.notes == detail::outline_warnings(pcb));
        if (gap == 0.01) {
            CHECK(cuts.notes.empty());
        } else {
            REQUIRE(cuts.notes.size() == 1);
            CHECK(cuts.notes.front().find("(40, 10) mm") != std::string::npos);
        }
    }
}

TEST_CASE("An open outer edge does not turn a cutout into the board", "[item384][outline_shapes]") {
    const auto pcb = read_kicad_pcb(board(
        R"((gr_line (start 10 10) (end 40 10) (width 0.05) (layer "Edge.Cuts"))
           (gr_line (start 40.04 10) (end 40 30) (width 0.05) (layer "Edge.Cuts"))
           (gr_line (start 40 30) (end 10 30) (width 0.05) (layer "Edge.Cuts"))
           (gr_line (start 10 30) (end 10 10) (width 0.05) (layer "Edge.Cuts"))
           (gr_rect (start 23 15) (end 25 17) (layer "Edge.Cuts")))"));
    const auto cuts = detail::read_edge_cuts(pcb);
    REQUIRE(cuts.notes.size() == 1);
    REQUIRE(cuts.segments.size() == 8);
    Box bounds;
    for (auto p : cuts.outline) bounds.add(p);
    CHECK_THAT(bounds.x0, WithinAbs(9975, 1e-6));
    CHECK_THAT(bounds.x1, WithinAbs(40065, 1e-6));
    CHECK_THAT(bounds.y0, WithinAbs(9975, 1e-6));
    CHECK_THAT(bounds.y1, WithinAbs(30025, 1e-6));
}
