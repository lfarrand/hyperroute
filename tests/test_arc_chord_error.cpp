// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
// Item 315: the chords of an arc must not hide a clearance error.
#include <catch2/catch_test_macros.hpp>
#include <catch2/matchers/catch_matchers_floating_point.hpp>

#include "edge_blocks.hpp"
#include "kr/antipad_sliver_audit.hpp"
#include "kr/audit_report.hpp"
#include "kr/board_audit.hpp"
#include "kr/fab_profile_audit.hpp"
#include "kr/geometry.hpp"
#include "kr/kicad_pcb.hpp"
#include "kr/placement_io.hpp"

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <iomanip>
#include <sstream>
#include <string>
#include <vector>

using namespace kr;
using Catch::Matchers::WithinAbs;

namespace {

constexpr double kPi = 3.14159265358979323846;

// The same numbers on each platform, unlike the distributions of the standard library.
struct Random {
    std::uint64_t state;
    std::uint64_t next() {
        std::uint64_t z = (state += 0x9e3779b97f4a7c15ull);
        z = (z ^ (z >> 30)) * 0xbf58476d1ce4e5b9ull;
        z = (z ^ (z >> 27)) * 0x94d049bb133111ebull;
        return z ^ (z >> 31);
    }
    double in(double lo, double hi) { return lo + (hi - lo) * static_cast<double>(next() >> 11) * 0x1p-53; }
};

Vec2 polar(double r, double angle) { return {r * std::cos(angle), r * std::sin(angle)}; }

// KiCad stores integer nanometers.
Vec2 nm(Vec2 p) { return {std::round(p.x * 1000.0) / 1000.0, std::round(p.y * 1000.0) / 1000.0}; }

KiCadArc make_arc(double radius, double start, double sweep, double width) {
    KiCadArc arc;
    arc.start_um = nm(polar(radius, start));
    arc.mid_um = nm(polar(radius, start + sweep / 2));
    arc.end_um = nm(polar(radius, start + sweep));
    arc.width_um = width;
    return arc;
}

enum Kind { Via, Track, RectPad, RoundPad };

// A shape with its straight core. The exact shape is the core grown by `radius`.
struct Other {
    std::vector<Shape> shapes;
    std::vector<Vec2> core;
    double radius = 0.0;
    Vec2 center;
    double extent = 0.0;  // the radius of a disk that contains the shape
};

// Put the shape at `reach` from `at` in direction `n`.
Other make_other(Kind kind, Vec2 at, Vec2 n, double reach, double limit, Random& rnd) {
    Other o;
    const double w = rnd.in(50.0, limit), h = rnd.in(50.0, limit);
    const double rotation = rnd.in(0.0, 360.0);
    double x = w / 2, y = h / 2;
    if (kind != RectPad) o.radius = rnd.in(0.1, 0.5) * std::min(w, h);
    if (kind == RoundPad) x -= o.radius, y -= o.radius;
    if (kind == Via) o.core = {{0, 0}};
    else if (kind == Track) o.core = {{-x, 0}, {x, 0}};
    else o.core = {{-x, -y}, {x, -y}, {x, y}, {-x, y}};
    double low = 1e300;
    for (Vec2& p : o.core) {
        p = rotate(p, -rotation);  // KiCad angles are clockwise
        low = std::min(low, dot(p, n));
    }
    const Vec2 center = o.center = at + n * (reach + o.radius - low);
    o.extent = norm(o.core[0]) + o.radius;
    for (Vec2& p : o.core) p = p + center;
    if (kind == Via) o.shapes = {Shape::circle(center, o.radius)};
    else if (kind == Track) o.shapes = {Shape::capsule(o.core[0], o.core[1], o.radius)};
    else if (kind == RectPad) o.shapes = {Shape::polygon(o.core)};
    else append_rounded_rect_shapes(center, {w, h}, o.radius, rotation, o.shapes);
    return o;
}

// The shape starts outside the arc, so an overlap always crosses an edge of its core.
double exact_gap(const KiCadArc& arc, const Other& o) {
    double gap = 1e300;
    std::vector<double> crossings;
    for (std::size_t i = 0; i < o.core.size(); ++i)
        gap = std::min(gap, arc.edge_intersections(o.core[i], o.core[(i + 1) % o.core.size()], crossings));
    return std::max(0.0, gap - o.radius - arc.width_um / 2);
}

double chord_gap(const std::vector<KiCadSegment>& chords, const Other& o) {
    double gap = 1e300;
    auto test = [&](const KiCadSegment& c) {
        for (const auto& s : o.shapes)
            gap = std::min(gap, dist_shape_shape(Shape::capsule(c.start_um, c.end_um, c.width_um / 2), s));
    };
    auto distance = [&](const KiCadSegment& c) { return dist_point_segment(o.center, c.start_um, c.end_um); };
    const KiCadSegment* nearest = &chords[0];
    double least = 1e300;
    for (const auto& c : chords)
        if (const double d = distance(c); d < least) least = d, nearest = &c;
    test(*nearest);
    // The extent gives a lower limit of the gap. Do not test a chord that cannot decrease the gap.
    for (const auto& c : chords)
        if (distance(c) - o.extent - c.width_um / 2 < gap) test(c);
    return gap;
}

// 250,000 pairs for each kind of shape: one million pairs in total.
void compare_pairs(Kind kind, std::uint64_t seed) {
    Random rnd{seed};
    int pairs = 0, unsafe = 0, loose = 0, plain_misses = 0;
    while (pairs < 250000) {
        const double radius = 50.0 * std::pow(2000.0, rnd.in(0.0, 1.0));  // 50 um to 100 mm
        const double sweep = rnd.in(0.1, 6.1) * (rnd.next() & 1 ? 1.0 : -1.0);
        const double start = rnd.in(-kPi, kPi);
        const KiCadArc arc = make_arc(radius, start, sweep, rnd.in(80.0, 500.0));
        const auto enclosing = arc.chords(true);
        const auto plain = arc.chords();
        const double error = (enclosing[0].width_um - arc.width_um) / 2;
        for (int i = 0; i < 10; ++i, ++pairs) {
            const double clearance = 50.0 * static_cast<double>(2 + rnd.next() % 4);
            const Vec2 out = polar(1.0, start + sweep * rnd.in(0.0, 1.0));
            const Vec2 n = rnd.next() % 4 ? out : out * -1.0;
            const double reach = arc.width_um / 2 + clearance + rnd.in(-1.0, 1.0);
            const Other o = make_other(kind, out * radius, n, reach, std::clamp(radius, 100.0, 3000.0), rnd);
            const double exact = exact_gap(arc, o);
            const double chord = chord_gap(enclosing, o);
            if (chord > exact + kZeroGap) {
                if (++unsafe <= 5)
                    UNSCOPED_INFO("unsafe pair " << pairs << ": exact " << exact << ", chords " << chord);
            }
            if (chord < exact - 2.0 * error - kZeroGap) {
                if (++loose <= 5)
                    UNSCOPED_INFO("loose pair " << pairs << ": exact " << exact << ", chords " << chord);
            }
            if (chord_gap(plain, o) >= clearance && exact < clearance - kZeroGap) ++plain_misses;
        }
    }
    CHECK(unsafe == 0);
    CHECK(loose == 0);
    // The pairs are near the limit: chords without the added error miss many failures.
    CHECK(plain_misses > 1000);
}

// Put a disk beside the middle of a chord, where the chord error is largest.
struct NearMiss {
    KiCadArc arc = make_arc(20000.0, 0.0, kPi / 2, 200.0);
    double error = (arc.chords(true)[0].width_um - arc.width_um) / 2;

    Vec2 disk_center(double disk_radius, double gap) const {
        const auto chords = arc.chords();
        const auto& c = chords[chords.size() / 2];
        const Vec2 middle = (c.start_um + c.end_um) * 0.5;
        return nm(middle * ((20000.0 + arc.width_um / 2 + gap + disk_radius) / norm(middle)));
    }
    double plain_gap(Vec2 center, double disk_radius) const {
        double gap = 1e300;
        for (const auto& c : arc.chords()) gap = std::min(gap, dist_point_segment(center, c.start_um, c.end_um));
        return gap - disk_radius - arc.width_um / 2;
    }
    // The arc has net A.
    KiCadPcb board(const std::string& items) const {
        std::ostringstream o;
        auto xy = [&](Vec2 p) { o << p.x / 1000.0 << ' ' << p.y / 1000.0; };
        o << std::fixed << std::setprecision(6)
          << "(kicad_pcb (version 20240108) (layers (0 \"F.Cu\" signal) (31 \"B.Cu\" signal))"
          << " (net 0 \"\") (net 1 \"A\") (net 2 \"B\") (arc (start ";
        xy(arc.start_um);
        o << ") (mid ";
        xy(arc.mid_um);
        o << ") (end ";
        xy(arc.end_um);
        o << ") (width 0.2) (layer \"F.Cu\") (net 1))" << items << ")";
        return read_kicad_pcb(o.str());
    }
};

std::string via_text(Vec2 p, int net) {
    std::ostringstream o;
    o << std::fixed << std::setprecision(6) << " (via (at " << p.x / 1000.0 << ' ' << p.y / 1000.0
      << ") (size 0.6) (drill 0.3) (layers \"F.Cu\" \"B.Cu\") (net " << net << "))";
    return o.str();
}

std::string hole_text(Vec2 p) {
    std::ostringstream o;
    o << std::fixed << std::setprecision(6) << " (footprint \"MountingHole:H\" (layer \"F.Cu\") (at " << p.x / 1000.0
      << ' ' << p.y / 1000.0 << ") (property \"Reference\" \"H1\")"
      << " (pad \"\" np_thru_hole circle (at 0 0) (size 3.2 3.2) (drill 3.2) (layers \"*.Cu\" \"*.Mask\")))";
    return o.str();
}

}  // namespace

TEST_CASE("The arc chord count keeps the stated error at each radius", "[arc_chords]") {
    for (double radius = 0.1; radius < 3e6; radius *= 1.37) {
        for (double sweep : {0.01, -0.3, 1.0, -kPi, 6.1, 2.0 * kPi}) {
            for (int least : {2, 4, 32}) {
                CAPTURE(radius, sweep, least);
                const int n = arc_chord_count(radius, sweep, kArcChordErrorUm, least);
                const double error = arc_chord_error(radius, sweep, n);
                REQUIRE((n >= least && n <= kMaxArcChords));
                // An independent formula: the radius minus the distance from the center to the chord.
                CHECK_THAT(error, WithinAbs(radius - radius * std::cos(sweep / (2.0 * n)), 1e-9 + 1e-12 * radius));
                if (n < kMaxArcChords) CHECK(error <= kArcChordErrorUm * (1.0 + 1e-9));
                if (n > least) CHECK(arc_chord_error(radius, sweep, n - 1) > kArcChordErrorUm);
            }
        }
    }
    // The limit of the count applies to a full circle above 1.7 m.
    CHECK(arc_chord_count(1.69e6, 2.0 * kPi, kArcChordErrorUm, 2) < kMaxArcChords);
    CHECK(arc_chord_count(1.75e6, 2.0 * kPi, kArcChordErrorUm, 2) == kMaxArcChords);
    CHECK(arc_chord_error(1.75e6, 2.0 * kPi, kMaxArcChords) > kArcChordErrorUm);
}

TEST_CASE("The exact arc distance agrees with a dense sample of the arc", "[arc_chords]") {
    Random rnd{315};
    for (int i = 0; i < 400; ++i) {
        const double radius = rnd.in(50.0, 3000.0), start = rnd.in(-kPi, kPi), sweep = rnd.in(-6.1, 6.1);
        const KiCadArc arc = make_arc(radius, start, sweep, 100.0);
        const Vec2 a{rnd.in(-4000.0, 4000.0), rnd.in(-4000.0, 4000.0)};
        const Vec2 b{rnd.in(-4000.0, 4000.0), rnd.in(-4000.0, 4000.0)};
        double sampled = 1e300;
        constexpr int kSteps = 4000;
        for (int k = 0; k <= kSteps; ++k)
            sampled = std::min(sampled, dist_point_segment(arc.point_at(static_cast<double>(k) / kSteps), a, b));
        std::vector<double> crossings;
        const double exact = arc.edge_intersections(a, b, crossings);
        CAPTURE(i, radius, start, sweep);
        CHECK(exact <= sampled + kZeroGap);
        CHECK(sampled <= exact + radius * std::abs(sweep) / kSteps);
    }
}

// Four test cases, so that the test shards can run them at the same time.
TEST_CASE("Enclosing chords never pass a via that the exact arc fails", "[arc_chords]") { compare_pairs(Via, 1); }
TEST_CASE("Enclosing chords never pass a track that the exact arc fails", "[arc_chords]") { compare_pairs(Track, 2); }
TEST_CASE("Enclosing chords never pass a rectangle that the exact arc fails", "[arc_chords]") {
    compare_pairs(RectPad, 3);
}
TEST_CASE("Enclosing chords never pass a rounded pad that the exact arc fails", "[arc_chords]") {
    compare_pairs(RoundPad, 4);
}

TEST_CASE("Audits fail an arc that only its plain chords pass", "[arc_chords]") {
    const NearMiss m;
    REQUIRE(m.error > 0.4);
    // The first gap is too small by half of the chord error. The second gap is good.
    for (const double shift : {-m.error / 2, 1.5}) {
        const std::size_t expected = shift < 0 ? 1u : 0u;
        CAPTURE(shift);

        const Vec2 via = m.disk_center(300.0, 200.0 + shift);
        REQUIRE(m.plain_gap(via, 300.0) > 200.0);
        KiCadDesignRules rules;
        rules.board_rules.min_clearance_um = 200.0;
        const BoardGrade grade = grade_kicad_pcb(m.board(via_text(via, 2)), &rules);
        CHECK(std::count_if(grade.violation_ids.begin(), grade.violation_ids.end(), [](const std::string& id) {
                  return id.find("clearance:track_via") != std::string::npos;
              }) == static_cast<std::ptrdiff_t>(expected));

        // The same gap to a mounting hole of 3.2 mm.
        const Vec2 hole = m.disk_center(1600.0, 200.0 + shift);
        REQUIRE(m.plain_gap(hole, 1600.0) > 200.0);
        const KiCadPcb hole_board = m.board(hole_text(hole));
        const auto fab = audit_board_fab_profile(hole_board);
        CHECK(std::count_if(fab.hard_limit_findings.begin(), fab.hard_limit_findings.end(), [](const FabLimitFinding& f) {
                  return f.code == "npth_to_copper";
              }) == static_cast<std::ptrdiff_t>(expected));

        HygieneAuditOptions hygiene;
        hygiene.mounting_hole_clearance_um = 200.0;
        const auto report = audit_board_hygiene(hole_board, nullptr, hygiene);
        std::vector<HygieneFinding> hits;
        for (const auto& f : report.findings)
            if (f.kind == HygieneKind::MountingHoleClearance) hits.push_back(f);
        CHECK(hits.size() == expected);
        for (const auto& f : hits) {
            CHECK_THAT(f.measured_value.value(), WithinAbs(200.0 + shift, 0.01));
            CHECK_THAT(norm(f.pos_um), WithinAbs(20000.0, 0.01));  // on the arc
        }

        // A gap between copper of one net is a sliver if it is below the limit.
        SameNetEtchSliverOptions sliver;
        sliver.min_etch_gap_um = 200.0;
        const auto slivers = audit_same_net_etch_slivers(m.board(via_text(via, 1)), sliver);
        CHECK(slivers.size() == expected);
        for (const auto& f : slivers) CHECK(f.gap_um < 200.0);
    }

    // The middle chord is parallel to the Y axis. The box of the plain chords is then too far from the hole.
    const NearMiss axis{make_arc(20000.0, -0.5, 1.0, 200.0)};
    REQUIRE(axis.arc.chords().size() % 2 == 1);
    for (const double shift : {-axis.error / 2, 1.5}) {
        CAPTURE(shift);
        const Vec2 hole = axis.disk_center(1600.0, 200.0 + shift);
        CHECK_THAT(hole.y, WithinAbs(0.0, 0.01));
        const auto fab = audit_board_fab_profile(axis.board(hole_text(hole)));
        CHECK(std::count_if(fab.hard_limit_findings.begin(), fab.hard_limit_findings.end(), [](const FabLimitFinding& f) {
                  return f.code == "npth_to_copper";
              }) == (shift < 0 ? 1 : 0));
    }
}

TEST_CASE("Rounded pad shapes have no corner error", "[arc_chords]") {
    // Eight chords for each corner made this pad up to 2.4 um too small.
    const Vec2 center{1000.0, -2000.0};
    std::vector<Shape> pad;
    append_rounded_rect_shapes(center, {3000.0, 1400.0}, 500.0, 30.0, pad);
    REQUIRE(pad.size() == 3);
    for (int i = 0; i <= 90; ++i) {
        const Vec2 n = polar(1.0, i * kPi / 180.0);
        const Vec2 corner{1000.0, 200.0};
        double gap = 1e300;
        for (const auto& s : pad)
            gap = std::min(gap, dist_point_shape(center + rotate(corner + n * 600.0, -30.0), s));
        CAPTURE(i);
        CHECK_THAT(gap, WithinAbs(100.0, 1e-6));
    }
    // The capsules meet if the radius is half of the height.
    pad.clear();
    append_rounded_rect_shapes(center, {1400.0, 1400.0}, 700.0, 0.0, pad);
    REQUIRE(pad.size() == 1);
    CHECK_THAT(dist_point_shape(center + polar(800.0, 0.4), pad[0]), WithinAbs(100.0, 1e-6));
}

TEST_CASE("Chords of a board edge enclose its stroke", "[arc_chords]") {
    // Sixteen chords for this arc and 32 for this circle had errors of 60 um and 241 um.
    const auto pcb = read_kicad_pcb(
        "(kicad_pcb (version 20240108) (layers (0 \"F.Cu\" signal) (44 \"Edge.Cuts\" user))"
        " (gr_arc (start 50 0) (mid 35.355339 35.355339) (end 0 50) (stroke (width 0.1)) (layer \"Edge.Cuts\"))"
        " (gr_circle (center 0 0) (end 50 0) (stroke (width 0.1)) (layer \"Edge.Cuts\"))"
        " (gr_arc (start 50 0) (end 0 50) (stroke (width 0.1)) (layer \"Edge.Cuts\")))");
    int seen = 0;
    for (const auto& item : pcb.root.items) {
        if (item.head() != "gr_arc" && item.head() != "gr_circle") continue;
        const auto chords = graphic_stroke_chords(item, 100.0);
        if (++seen == 3) {
            CHECK(chords.empty());  // no middle point
            continue;
        }
        REQUIRE(chords.size() > 50);
        CHECK(chords[0].width_um <= 100.0 + 2.0 * kArcChordErrorUm + 1e-9);
        const double sweep = seen == 1 ? kPi / 2 : 2.0 * kPi;
        double worst = -1e300;
        for (int k = 0; k <= 5000; ++k) {
            const Vec2 p = polar(50050.0, sweep * k / 5000);  // the outer edge of the stroke
            double gap = 1e300;
            for (const auto& c : chords)
                gap = std::min(gap, dist_point_segment(p, c.start_um, c.end_um) - c.width_um / 2);
            worst = std::max(worst, gap);
        }
        CHECK(worst <= 0.001);  // the coordinates of the file have a step of 1 nm
        CHECK(worst > -0.1);
    }
    CHECK(seen == 3);
}

TEST_CASE("Edge blocks give the same result as a test of each edge", "[arc_chords]") {
    struct Edge {
        Vec2 a, b;
        double half_stroke_um;
        Box bbox;
    };
    Random rnd{16};
    std::vector<Edge> edges;
    for (int hole = 0; hole < 12; ++hole) {
        const Vec2 center{rnd.in(0.0, 20000.0), rnd.in(0.0, 20000.0)};
        const double radius = rnd.in(300.0, 2000.0), half = rnd.in(0.0, 100.0);
        for (int i = 0; i < 37; ++i) {
            const Vec2 a = center + polar(radius, 2.0 * kPi * i / 37), b = center + polar(radius, 2.0 * kPi * (i + 1) / 37);
            edges.push_back({a, b, half, Shape::capsule(a, b, half).bbox()});
        }
    }
    const auto blocks = detail::edge_blocks(edges);
    int clear = 0;
    for (int i = 0; i < 5000; ++i) {
        const Vec2 a{rnd.in(0.0, 20000.0), rnd.in(0.0, 20000.0)};
        const Vec2 b = a + Vec2{rnd.in(-1500.0, 1500.0), rnd.in(-1500.0, 1500.0)};
        const double req = rnd.in(50.0, 600.0);
        const bool expected = std::none_of(edges.begin(), edges.end(), [&](const Edge& e) {
            return dist_segment_segment(a, b, e.a, e.b) + 1e-6 < req + e.half_stroke_um;
        });
        clear += expected;
        CAPTURE(i);
        CHECK(detail::segment_clears_edges(a, b, req, 1e-6, edges, blocks) == expected);
    }
    CHECK((clear > 500 && clear < 4500));
}

TEST_CASE("A large placement outline keeps its chord error", "[arc_chords]") {
    // The limit of 128 chords gave this circle an error of 60 um.
    const auto board = extract_placement_board_from_text(
        "(kicad_pcb (version 20240108) (layers (0 \"F.Cu\" signal) (44 \"Edge.Cuts\" user))"
        " (gr_circle (center 0 0) (end 200 0) (layer \"Edge.Cuts\")))");
    REQUIRE(board.outlines.size() == 1);
    const auto& pts = board.outlines[0];
    for (std::size_t i = 0; i < pts.size(); ++i)
        CHECK(norm((pts[i] + pts[(i + 1) % pts.size()]) * 0.5) >= 200000.0 - 1.0 - 1e-6);
}
