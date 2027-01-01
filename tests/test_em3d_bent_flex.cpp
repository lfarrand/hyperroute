// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2027 Lee Farrand
#include "kr/em3d_bent_flex.hpp"
#include "strict_json.hpp"

#include <catch2/catch_test_macros.hpp>
#include <array>
#include <cmath>
#include <future>
#include <numbers>
#include <stdexcept>

namespace {
using namespace kr;

Em3dBentFlex strip(double angle) {
    return {10000000, 2000000, 100000, 5000, {0, 0}, {0, 1},
            {{"flex", "left", "right", {3, 0}, {0, 1}, 1, angle}},
            {{{{0, 900000, 0}, {10000000, 1100000, 10000}}, 1, 1, {}},
             {{{0, 0, 10000}, {10000000, 2000000, 90000}}, 2, 0, {}},
             {{{0, 0, 90000}, {10000000, 2000000, 100000}}, 1, 2,
              {{{3300000, 750000, 90000}, {3350000, 800000, 100000}},
               {{3500000, 750000, 90000}, {3600000, 850000, 100000}}}}},
            {{2, 3.4, .01}}};
}

auto parse(const Em3dBentFlex& r) {
    const auto text = export_em3d_cutout(r);
    detail::JsonValue value;
    std::string error;
    REQUIRE(detail::StrictJsonParser(text).parse(value, error));
    return value.obj_val;
}

TEST_CASE("Fold cylinders keep the axis length and the two hatch apertures", "[937][bent_flex]") {
    for (double angle : {0., 90., 180., -90.}) {
        auto r = strip(angle);
        r.folds[0].neutral_axis_offset_mm = .01;
        for (int threshold : {0, 50000}) {
            r.remove_voids_up_to_nm = threshold;
            auto cut = parse(r);
            CHECK(cut.at("schema_version").int_val == 3);
            auto& bend = cut.at("bends").arr_val.at(0).obj_val;
            const double radians = angle * std::numbers::pi / 180;
            CHECK(std::abs(bend.at("neutral_arc_nm").num_val - 1e6*std::abs(radians)) < 1e-8);
            CHECK(bend.at("neutral_axis_ratio").num_val == .6);
            const auto& geo = cut.at("geometry").obj_val;
            const auto& tangent = geo.at("exit_tangent").arr_val;
            CHECK(std::abs(tangent[0].num_val - std::cos(radians)) < 1e-12);
            CHECK(std::abs(tangent[2].num_val + std::sin(radians)) < 1e-12);
            const auto& messages = geo.at("diagnostics").arr_val;
            REQUIRE(messages.size() == (threshold ? 1 : 0));
            if (threshold) CHECK(messages[0].str_val.find("extent 50000 threshold 50000") != std::string::npos);
            // Sum the original volumes of the air cells in the ground layer.
            const auto& flat = cut.at("reference_nm").arr_val;
            double air = 0;
            for (const auto& cell : geo.at("hex27").arr_val) {
                const auto& ids = cell.arr_val;
                const auto& low = flat.at(ids[0].int_val).arr_val;
                const auto& high = flat.at(ids[26].int_val).arr_val;
                if (low[2].num_val != 90000 || ids[28].int_val) continue;
                air += (high[0].num_val-low[0].num_val)*(high[1].num_val-low[1].num_val)*10000;
            }
            CHECK(std::abs(air - (threshold ? 1e14 : 1.25e14)) < 1.);
        }
    }
}

TEST_CASE("The edited mechanical fold and the EM strip have the same skins", "[937][bent_flex]") {
    auto r = strip(-180);
    FoldBoard board;
    board.root = "left";
    board.islands = {{"left", {{0, 0}, {2, 0}, {2, 2}, {0, 2}}, .2, 4},
                     {"right", {{7, 0}, {10, 0}, {10, 2}, {7, 2}}, .2, 4}};
    board.bridges = {{"flex", {{2, 0}, {7, 0}, {7, 2}, {2, 2}}, .1, 2}};
    RigidFlexFoldEngine engine(board, r.folds);
    auto edit = engine.bends();
    edit[0].neutral_axis_offset_mm = .02;
    edit[0].fold_fraction = .75;
    engine.edit(edit);
    r.folds = engine.bends();
    auto cut = parse(r);
    const auto& flat = cut.at("reference_nm").arr_val;
    const auto& nodes = cut.at("geometry").obj_val.at("nodes").arr_val;
    REQUIRE(flat.size() == nodes.size());
    double maximum = 0;
    for (std::size_t i = 0; i < flat.size(); ++i) {
        const auto& p = flat[i].arr_val;
        const double x = p[0].num_val / 1e6;
        const auto q = engine.map(x < 2 ? "left" : x > 7 ? "right" : "flex",
                                  {x, p[1].num_val / 1e6, p[2].num_val / 1e6 - .05});
        const auto& v = nodes[i].arr_val;
        maximum = std::max(maximum, std::hypot(v[0].num_val - q.x * 1e6, v[1].num_val - q.y * 1e6,
                                               v[2].num_val - (q.z + .05) * 1e6));
    }
    CHECK(maximum < 1e-7);
}

TEST_CASE("Reject invalid folds, collisions, shorts and bad materials", "[937][bent_flex]") {
    auto r = strip(180);
    auto invalid = [](const Em3dBentFlex& c) {
        CHECK_THROWS_AS(export_em3d_cutout(c), std::invalid_argument);
    };
    r.folds.push_back(r.folds[0]);
    invalid(r);
    r.folds.back().line_origin.x = 6.5;
    invalid(r);
    r.folds.pop_back();
    r.folds[0].bend_radius_mm = .06;
    CHECK(export_em3d_cutout(r).find("severe inner-radius compression") != std::string::npos);
    r.folds[0].bend_radius_mm = .05;
    invalid(r);
    r = strip(181);
    r.folds[0].fold_fraction = .5;
    invalid(r);
    r = strip(90);
    r.plies.push_back({{{0, 0, 0}, {10000000, 900000, 10000}}, 1, 2, {}});
    invalid(r);
    r.plies.back().box.high[1]++;
    invalid(r);
    r.plies.pop_back();
    r.dielectrics[0].dk = 0;
    invalid(r);
    r.dielectrics.clear();
    invalid(r);
}

TEST_CASE("Four independent exports reproduce a single fold export", "[937][bent_flex]") {
    auto r = strip(180);
    r.folds[0].fold_fraction = .5;
    const auto expected = export_em3d_cutout(r);
    std::array<std::future<std::string>, 4> workers;
    for (auto& job : workers)
        job = std::async(std::launch::async, [&] { return export_em3d_cutout(r); });
    for (auto& job : workers) CHECK(job.get() == expected);
}
}  // namespace
