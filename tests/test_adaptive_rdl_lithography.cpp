// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#include "kr/adaptive_rdl_lithography.hpp"
#include "strict_json.hpp"

#include <catch2/catch_test_macros.hpp>

#include <algorithm>
#include <array>
#include <cstdlib>
#include <limits>
#include <random>
#include <set>
#include <utility>

namespace {
using namespace kr::rdl;

Panel sample() {
    Panel p;
    p.units = "nm";
    p.pitch = 4;
    p.clearance = 12;
    p.max_translation = 32;
    p.max_tan_ppm = 10'000;
    p.max_warp = 2;
    p.max_residual = 3;
    p.panel = {{0, 0}, 2000, 1};
    p.dies = {{1, {{100, 100}, 300, 2}}, {2, {{100, 500}, 300, 2}}};
    p.marks = {{0, 0, 0, {4, -4}},    {0, 1, 0, {2004, -4}}, {0, 2, 0, {4, 1996}},
               {1, 0, 1, {123, 106}}, {1, 1, 1, {423, 106}}, {1, 2, 1, {123, 406}},
               {2, 0, 2, {104, 496}}, {2, 1, 2, {404, 496}}, {2, 2, 2, {104, 796}}};
    for (Id i = 0; i < 4; ++i) {
        const Nm y = 160 + 400 * (i / 2) + 80 * (i % 2);
        p.nets.push_back({i + 1, 1 + i / 2, {160, y}, {320, y}, {400, y},
                          {{140, y - 20}, {324, y + 20}}, 16, 5, 4, 16});
    }
    return p;
}

void blocked(const Panel& p, const std::string& reason, unsigned threads = 1) {
    const auto r = compile(p, threads);
    REQUIRE(r.refusal == reason);
    REQUIRE(r.artwork_diff.empty());
    REQUIRE(r.sites.empty());
    REQUIRE_FALSE(r.exposure_enabled);
    REQUIRE(r.json().find("\"artwork_diff\":null") != std::string::npos);
}

using Cells = std::set<Point>;

void expose(Cells& cells, Point lo, Point hi, Nm pitch) {
    for (Nm x = lo.x; x < hi.x; x += pitch)
        for (Nm y = lo.y; y < hi.y; y += pitch)
            cells.insert({x, y});
}

// A synthetic continuity coupon uses four-connected cells. It does not
// use the compiler's overlap tests.
bool continuous(Cells cells, Point start) {
    std::vector<Point> queue{start};
    if (!cells.erase(start))
        return false;
    for (std::size_t i = 0; i < queue.size(); ++i) {
        const auto [x, y] = queue[i];
        for (Point next : {Point{x - 4, y}, Point{x + 4, y}, Point{x, y - 4}, Point{x, y + 4}})
            if (cells.erase(next))
                queue.push_back(next);
    }
    return cells.empty();
}

TEST_CASE("Reimport the blind panel and compare each coupon with independent metrology",
          "[adaptive_rdl_lithography]") {
    static_assert(!Report::exposure_enabled);
    const Panel p = sample();
    const auto report = compile(p);
    REQUIRE(report.refusal.empty());
    REQUIRE(report.sites.size() == 4);
    kr::detail::JsonValue doc;
    std::string error;
    REQUIRE(kr::detail::StrictJsonParser(report.json()).parse(doc, error));
    REQUIRE_FALSE(doc.obj_val.at("exposure_enabled").bool_val);
    const auto& rows = doc.obj_val.at("artwork_diff").arr_val;
    REQUIRE(rows.size() == 4);

    // The fit has no access to these synthetic measurements.
    const Point measured[] = {{183, 166}, {183, 246}, {164, 556}, {164, 636}};
    const Point post_exposure[] = {{181, 164}, {181, 244}, {166, 558}, {166, 638}};
    const Point lands[] = {{400, 160}, {400, 240}, {400, 560}, {400, 640}};
    Nm previous_top = 0;
    for (std::size_t i = 0; i < rows.size(); ++i) {
        const auto& e = p.nets[i];
        const auto& row = rows[i].arr_val;
        REQUIRE(row.size() == 13);
        REQUIRE(row[0].int_val == e.net);
        const auto coord = [&](std::size_t j) { return row.at(j).int_val * p.pitch; };
        Cells copper;
        for (std::size_t j : {1u, 5u, 9u}) {
            REQUIRE(coord(j) >= e.window.lo.x);
            REQUIRE(coord(j + 1) >= e.window.lo.y);
            REQUIRE(coord(j + 2) <= e.window.hi.x);
            REQUIRE(coord(j + 3) <= e.window.hi.y);
            expose(copper, {coord(j), coord(j + 1)}, {coord(j + 2), coord(j + 3)}, p.pitch);
        }
        REQUIRE(coord(3) - coord(1) == 16);
        REQUIRE(coord(4) - coord(2) == 16);
        REQUIRE(e.land == lands[i]);
        const Nm y = lands[i].y;
        expose(copper, {316, y - 4}, {404, y + 4}, 4);
        Cells fixed;
        expose(fixed, {384, y - 16}, {416, y + 16}, 4);
        copper.insert(fixed.begin(), fixed.end());
        Cells external;
        for (Point c : copper)
            if (c.x >= 384)
                external.insert(c);
        REQUIRE(external == fixed);
        REQUIRE(continuous(copper, lands[i]));
        Cells broken = copper;
        broken.erase({344, y - 4});
        broken.erase({344, y});
        REQUIRE_FALSE(continuous(broken, lands[i]));

        Nm worst = 100, bottom = y - 16, top = y + 16;
        for (Point c : copper) {
            bottom = std::min(bottom, c.y);
            top = std::max(top, c.y + 4);
        }
        for (Nm dx = -2; dx <= 2; ++dx) {
            for (Nm dy = -2; dy <= 2; ++dy) {
                const Nm xpad = measured[i].x + dx, ypad = measured[i].y + dy;
                const Nm remaining = 16 - std::max({xpad - coord(1), coord(3) - xpad,
                                                    ypad - coord(2), coord(4) - ypad});
                REQUIRE(remaining >= 0);
                worst = std::min(worst, remaining);
                bottom = std::min(bottom, ypad - 16);
                top = std::max(top, ypad + 16);
                if (i < 2)
                    REQUIRE(xpad - 164 > 8);  // Global via cannot fit at any allowed offset.
            }
        }
        REQUIRE(bottom - previous_top >= p.clearance);
        previous_top = top;
        const auto& site = report.sites[i];
        REQUIRE(site.net == e.net);
        REQUIRE(site.adaptive == worst);
        const auto [xpost, ypost] = post_exposure[i];
        REQUIRE(site.adaptive == 16 - std::max({xpost - coord(1), coord(3) - xpost,
                                               ypost - coord(2), coord(4) - ypost}));
        REQUIRE(site.nominal == (i < 2 ? -17 : 2));
        REQUIRE(site.global == (i < 2 ? -13 : 6));
        REQUIRE(site.recovered == (i < 2));
    }
}

TEST_CASE("Permute all observations and compare one worker with four", "[adaptive_rdl_lithography]") {
    auto p = sample();
    const auto reference = compile(p);
    REQUIRE_FALSE(reference.artwork_diff.empty());
    std::mt19937 rng(1035);
    for (int i = 0; i < 12; ++i) {
        std::shuffle(p.marks.begin(), p.marks.end(), rng);
        std::shuffle(p.dies.begin(), p.dies.end(), rng);
        std::shuffle(p.nets.begin(), p.nets.end(), rng);
        const auto r = compile(p, 4);
        REQUIRE(r.artwork_diff == reference.artwork_diff);
        REQUIRE(r.json() == reference.json());
    }
}

TEST_CASE("Request one missing observation and reject an invalid frame", "[adaptive_rdl_lithography]") {
    auto p = sample();
    SECTION("missing panel and die marks") {
        p.marks.erase(p.marks.begin() + 5);
        p.marks.erase(p.marks.begin() + 1);
        std::reverse(p.marks.begin(), p.marks.end());
        blocked(p, "measure mark 0/1");
    }
    SECTION("missing die mark") {
        p.marks.pop_back();
        blocked(p, "measure mark 2/2");
    }
    SECTION("reflected panel") {
        for (auto& m : p.marks)
            m.measured.x *= -1;
        blocked(p, "invalid handedness for frame 0");
    }
    SECTION("swapped dies") {
        for (auto& m : p.marks)
            if (m.site)
                m.observed_id = 3 - m.site;
        blocked(p, "die ID mismatch at site 1");
    }
    SECTION("missing die") {
        p.dies.pop_back();
        blocked(p, "die ID mismatch at site 2");
    }
    SECTION("duplicate die") {
        p.dies.push_back(p.dies.back());
        blocked(p, "invalid die ID");
    }
    SECTION("duplicate mark") {
        p.marks.push_back(p.marks.back());
        blocked(p, "invalid mark at site 2");
    }
    SECTION("conflicting records at the same mark") {
        p.marks.back().measured.y = std::numeric_limits<Nm>::max();
        p.marks.push_back({2, 2, 1, {104, 796}});
        const auto first = compile(p);
        REQUIRE_FALSE(first.refusal.empty());
        std::reverse(p.marks.begin(), p.marks.end());
        REQUIRE(compile(p, 4).json() == first.json());
    }
    SECTION("mixed units") {
        p.units = "um";
        blocked(p, "supply coordinates in nm");
    }
    SECTION("warp") {
        p.marks[5].measured.x += 3;
        blocked(p, "warp exceeds bound for frame 1");
    }
    SECTION("scale") {
        p.marks[4].measured.x += 3;
        p.marks[5].measured.y += 3;
        blocked(p, "warp exceeds bound for frame 1");
    }
    SECTION("rotation") {
        p.marks[4].measured.y += 4;
        blocked(p, "rotation exceeds limit for frame 1");
    }
    SECTION("translation") {
        p.max_translation = 18;
        blocked(p, "translation exceeds limit for frame 1");
    }
    SECTION("unbounded pose") {
        p.dies[0].frame.residual.reset();
        blocked(p, "measure residual for frame 1");
    }
    SECTION("excessive uncertainty") {
        p.panel.residual = 4;
        blocked(p, "measure residual for frame 0");
    }
    SECTION("outside die triangle") {
        p.nets[0].pad.x = 341;
        blocked(p, "extend die measurements for net 1");
    }
    SECTION("outside panel triangle") {
        p.panel.span = 700;
        p.marks[1].measured.x = 704;
        p.marks[2].measured.y = 696;
        blocked(p, "extend panel measurements for die 2");
    }
    SECTION("invalid frame") {
        p.dies[0].frame.span = std::numeric_limits<Nm>::max();
        blocked(p, "invalid frame 1");
    }
}

TEST_CASE("Reject the entire diff on one invalid escape", "[adaptive_rdl_lithography]") {
    auto p = sample();
    SECTION("pad misses after rounding the via outwards") {
        p.nets[0].pad_half = 11;
        blocked(p, "capture failed for net 1");
        p.nets[0].pad_half = 12;
        REQUIRE(compile(p).sites.at(0).adaptive == 0);
    }
    SECTION("uncertain pads at the spacing limit") {
        p.clearance = 44;
        REQUIRE(compile(p).refusal.empty());
        p.clearance = 45;
        blocked(p, "clearance failed for net 2");
    }
    SECTION("fixed tail crosses another net") {
        p.nets[3].land = {320, 520};
        blocked(p, "clearance failed for net 4");
    }
    SECTION("raster leaves window") {
        p.nets.back().window.lo.y += 9;
        blocked(p, "escape outside window or on land for net 4");
    }
    SECTION("cannot erase original via") {
        p.nets[0].window.lo.x = 153;
        blocked(p, "escape outside window or on land for net 1");
    }
    SECTION("protect land") {
        p.nets[0].land.x = 332;
        blocked(p, "escape outside window or on land for net 1");
    }
    SECTION("never round fixed artwork") {
        ++p.nets[2].land.x;
        blocked(p, "invalid escape for net 3");
    }
    SECTION("disconnected tail") {
        p.nets[2].land.y += 4;
        blocked(p, "invalid escape for net 3");
    }
    SECTION("net ID mismatch") {
        p.nets[0].die = 4;
        blocked(p, "invalid escape for net 1");
    }
    SECTION("duplicate net with conflicting pad positions") {
        p.nets.push_back(p.nets[0]);
        p.nets[0].pad.x = 341;
        blocked(p, "invalid escape for net 1");
        std::reverse(p.nets.begin(), p.nets.end());
        blocked(p, "invalid escape for net 1", 4);
    }
    SECTION("invalid net set") {
        p.nets.clear();
        blocked(p, "supply dies and nets");
    }
    SECTION("invalid process") {
        blocked(p, "invalid process limits", 0);
        p.pitch = 0;
        blocked(p, "invalid process limits");
    }
    SECTION("via edges exceed the raster range") {
        p.nets[0].via_half = 500'000'000;
        blocked(p, "invalid raster for net 1");
    }
    SECTION("no gain and possible gain both stop the correction") {
        p.nets.erase(p.nets.begin(), p.nets.begin() + 2);
        blocked(p, "no confirmed gain over panel fit");
        for (auto& m : p.marks)
            if (m.site == 2)
                m.measured.x += 9;
        blocked(p, "no confirmed gain over panel fit");
    }
}

TEST_CASE("Keep the same raster at a negative grid origin", "[adaptive_rdl_lithography]") {
    auto p = sample();
    p.nets.resize(1);
    const auto shift = [](Point& q) {
        q.x -= 400;
        q.y -= 400;
    };
    shift(p.panel.origin);
    for (auto& d : p.dies)
        shift(d.frame.origin);
    for (auto& m : p.marks)
        shift(m.measured);
    auto& e = p.nets.front();
    for (Point* q : {&e.pad, &e.anchor, &e.land, &e.window.lo, &e.window.hi})
        shift(*q);
    const auto r = compile(p);
    REQUIRE(r.refusal.empty());
    // The center at (-217, -234) rounds to (-216, -232).
    REQUIRE(r.artwork_diff == "[[1,-56,-60,-52,-56,-55,-59,-19,-57,-21,-61,-19,-57]]");
    REQUIRE(r.sites.at(0).adaptive == 4);
}

TEST_CASE("Apply measured rotation and omit unchanged rows", "[adaptive_rdl_lithography]") {
    auto p = sample();
    p.max_tan_ppm = 750'000;
    p.marks[4].measured = {363, 286};
    p.marks[5].measured = {-57, 346};
    p.nets.erase(p.nets.begin() + 1);
    p.nets[0].window = {{100, 140}, {324, 204}};
    for (auto& m : p.marks)
        if (m.site == 2)
            m.measured = {m.measured.x - 4, m.measured.y + 4};

    // The via corner at (144, 200) can be (11, 12) from the pad center.
    // Its distance along the rotated X axis is (4*11 + 3*12)/5 = 16 nm.
    p.nets[0].pad_half = 15;
    blocked(p, "capture failed for net 1");
    p.nets[0].pad_half = 17;
    const auto r = compile(p);
    REQUIRE(r.refusal.empty());
    REQUIRE(r.artwork_diff == "[[1,32,46,36,50,33,47,81,49,79,39,81,49]]");
    REQUIRE(r.sites.size() == 3);
    REQUIRE(r.sites[0].adaptive == 0);

    // The rotated pad can reach y = 190 + 2 + 17*7/5. The land starts at 224.
    p.nets[1].anchor.x = 136;
    p.nets[1].land = {136, 240};
    p.nets[1].window.lo.x = 132;
    blocked(p, "clearance failed for net 3");
}

TEST_CASE("Large panel coordinates do not overflow clearance checks", "[adaptive_rdl_lithography]") {
    Panel p;
    p.units = "nm";
    p.pitch = 4;
    p.clearance = 12;
    p.max_translation = 32;
    p.max_tan_ppm = 10'000;
    p.max_warp = 2;
    p.max_residual = 3;
    p.panel = {{-200'000'000, -200'000'000}, 400'000'000, 1};
    p.dies = {{1, {{180'000'000, -190'000'000}, 300, 2}},
              {2, {{-190'000'000, 180'000'000}, 300, 2}}};
    p.marks = {
        {0, 0, 0, {-199'999'996, -200'000'004}},
        {0, 1, 0, {200'000'004, -200'000'004}},
        {0, 2, 0, {-199'999'996, 199'999'996}},
        {1, 0, 1, {180'000'023, -189'999'994}},
        {1, 1, 1, {180'000'323, -189'999'994}},
        {1, 2, 1, {180'000'023, -189'999'694}},
        {2, 0, 2, {-189'999'996, 179'999'996}},
        {2, 1, 2, {-189'999'696, 179'999'996}},
        {2, 2, 2, {-189'999'996, 180'000'296}},
    };
    p.nets = {
        {1, 1, {180'000'060, -189'999'940}, {180'000'220, -189'999'940}, {180'000'300, -189'999'940},
         {{180'000'040, -189'999'960}, {180'000'224, -189'999'920}}, 16, 5, 4, 16},
        {2, 2, {-189'999'940, 180'000'060}, {-189'999'780, 180'000'060}, {-189'999'700, 180'000'060},
         {{-189'999'960, 180'000'040}, {-189'999'776, 180'000'080}}, 16, 5, 4, 16},
    };
    const auto r = compile(p);
    REQUIRE(r.refusal.empty());
    REQUIRE(r.sites.size() == 2);
    REQUIRE(r.sites[0].recovered);
}

}  // namespace
