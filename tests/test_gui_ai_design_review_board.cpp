// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#include "kr/gui_ai_design_review_board.hpp"
#include "kr/input_sha256.hpp"

#include <catch2/catch_test_macros.hpp>
#include <future>
#include <stdexcept>
#include <string>
#include <string_view>
#include <vector>

namespace {
using kr::input_sha256;
using namespace kr::gui_ai;

std::string extract_hazards_array(std::string_view json) {
    const auto open = std::string_view("\"hazards\":[");
    const auto start = json.find(open);
    REQUIRE(start != std::string_view::npos);
    REQUIRE(json.ends_with("]}"));
    const auto begin = start + open.size();
    return std::string(json.substr(begin, json.size() - 2 - begin));
}

std::string slice_between(std::string_view text, std::string_view open, std::string_view close) {
    const auto start = text.find(open);
    REQUIRE(start != std::string_view::npos);
    const auto begin = start + open.size();
    const auto end = text.find(close, begin);
    REQUIRE(end != std::string_view::npos);
    return std::string(text.substr(begin, end - begin));
}

std::vector<ReviewCheckpoint> make_review_checks(ReviewDomain d, std::string_view board) {
    const int i = static_cast<int>(d);
    const bool broken = d == ReviewDomain::Power && !board.starts_with("fixed");
    const auto copper = d == ReviewDomain::Power ? board.substr(0, board.find('|')) : review_titles[i];
    return {{"rail",
             "DC solver",
             broken ? "drop > 50 mV" : "margin verified",
             {12 + i, -50, 16, "F.Cu", "/psu", "U1", 11, 15},
             input_sha256(copper),
             broken}};
}

TEST_CASE("955 staged fixes must prove clearance and support undo", "[955]") {
    DesignReviewBoard review("bad", make_review_checks);
    const auto before = review.release_dossier_json();
    REQUIRE_FALSE(review.accept("unknown"));
    REQUIRE_FALSE(review.accept("rail"));
    REQUIRE_FALSE(review.pass());
    REQUIRE_FALSE(review.undo());
    REQUIRE_FALSE(review.apply_ghost_fix("rail", {}));
    REQUIRE_FALSE(review.apply_ghost_fix("rail", [](auto&, auto&) {}));
    REQUIRE_FALSE(review.apply_ghost_fix("rail", [](auto& b, auto&) { b = "still bad"; }));
    REQUIRE_THROWS(review.apply_ghost_fix("rail", [](auto& b, auto&) {
        b = "fixed";
        throw std::runtime_error("edit failed");
    }));
    REQUIRE(review.release_dossier_json() == before);
    REQUIRE(review.apply_ghost_fix("rail", [](auto& b, auto&) { b = "fixed"; }));
    REQUIRE(review.board() == "fixed");
    REQUIRE_FALSE(review.checkpoints(ReviewDomain::Power).front().hard_error);
    REQUIRE_FALSE(review.apply_ghost_fix("rail", [](auto&, auto&) {}));
    REQUIRE(review.pass());
    REQUIRE(review.undo());
    REQUIRE(review.release_dossier_json() == before);
    REQUIRE_THROWS(DesignReviewBoard("bad", [](auto, auto) { return std::vector<ReviewCheckpoint>{}; }));
    REQUIRE_THROWS(DesignReviewBoard("bad", [](auto d, auto b) {
        auto list = make_review_checks(d, b);
        list.push_back(list.front());
        return list;
    }));
}

TEST_CASE("955 undo restores copper without reviving an invalidated signature", "[955]") {
    DesignReviewBoard review("bad", make_review_checks);
    auto sha = input_sha256("bad");
    REQUIRE(review.waive_with_reason("rail", "External supply isolated", sha, sha));
    REQUIRE(review.apply_ghost_fix("rail", [](auto& board, auto&) { board = "fixed"; }));
    REQUIRE(review.undo());
    CHECK(review.board() == "bad");
    CHECK_FALSE(review.pass());
    const auto hazard_after_undo = review.hazard_explorer_json();
    CHECK(hazard_after_undo.find("\"waiver_active\":false") != std::string::npos);
    CHECK(hazard_after_undo.find("\"action\":\"Pending\"") != std::string::npos);
}

TEST_CASE("955 six sequential domains, signed waivers and release parity", "[955]") {
    DesignReviewBoard review("bad|metadata", make_review_checks);
    const auto sha = input_sha256(review.board()), copper = input_sha256("bad");
    REQUIRE_FALSE(review.waive_with_reason("rail", " \t\n", sha, copper));
    REQUIRE_FALSE(review.waive_with_reason("rail", "bench evidence", copper, copper));
    REQUIRE_FALSE(review.waive_with_reason("rail", "bench evidence", sha, sha));
    REQUIRE_FALSE(review.pass());
    const std::string rationale = std::string("Measured \"worst\\case\"\b\f\n\r\t") + '\x01' + "ok";
    REQUIRE(review.waive_with_reason("rail", rationale, sha, copper));
    for (int i = 0; i < 6; ++i) {
        REQUIRE(review.current() == static_cast<ReviewDomain>(i));
        if (i) {
            REQUIRE_FALSE(review.pass());
            REQUIRE(review.accept("rail"));
        }
        REQUIRE(review.pass());
    }
    REQUIRE_FALSE(review.current());
    REQUIRE_FALSE(review.pass());
    REQUIRE_FALSE(review.accept("rail"));
    const auto hazard = review.hazard_explorer_json();
    const auto dossier = review.release_dossier_json();
    REQUIRE(dossier.find("\"complete\":true") != std::string::npos);
    REQUIRE(hazard.find("\"complete\":true") != std::string::npos);
    const auto hazard_list = extract_hazards_array(hazard);
    const auto dossier_hazards = extract_hazards_array(dossier);
    REQUIRE(dossier_hazards == hazard_list);
    REQUIRE(hazard_list.find("\"waiver_active\":true") != std::string::npos);
    REQUIRE(hazard_list.find("\\\"worst\\\\case\\\"\\b\\f\\n\\r\\t\\u0001ok") != std::string::npos);
    const auto power_checkpoints = slice_between(dossier, "\"domains\":[{\"checkpoints\":[", "],\"status\":\"Passed\"");
    REQUIRE(power_checkpoints == hazard_list);
    for (int i = 0; i < 6; ++i) {
        const std::string expected_title =
            std::string("\"status\":\"Passed\",\"title\":\"") + std::string(review_titles[i]) + "\"";
        CHECK(dossier.find(expected_title) != std::string::npos);
        const std::string expected_xyz = "\"xyz_nm\":[" + std::to_string(12 + i) + ",-50,16]";
        CHECK(dossier.find(expected_xyz) != std::string::npos);
        CHECK(dossier.find("\"schematic_nm\":[11,15]") != std::string::npos);
    }
    review.refresh("bad|metadata2");
    REQUIRE_FALSE(review.current());
    review.refresh("changed|metadata2");
    REQUIRE(review.current() == ReviewDomain::Power);
    REQUIRE_FALSE(review.pass());
    review.refresh("bad|metadata");
    REQUIRE_FALSE(review.pass());
    CHECK(review.hazard_explorer_json().find("\"action\":\"Pending\"") != std::string::npos);
}

TEST_CASE("955 one and four worker proof orders produce identical manifests", "[955]") {
    auto run = [](int workers) {
        DesignReviewBoard review("fixed", [&](auto d, auto b) {
            std::vector<std::future<std::vector<ReviewCheckpoint>>> jobs;
            for (int w = 0; w < workers; ++w)
                jobs.push_back(std::async(std::launch::async, [=] {
                    std::vector<ReviewCheckpoint> result;
                    for (int i = w; i < 8; i += workers) {
                        auto row = make_review_checks(d, b).front();
                        row.id = std::to_string(i);
                        result.push_back(row);
                    }
                    return result;
                }));
            std::vector<ReviewCheckpoint> rows;
            for (auto& job : jobs) {
                auto part = job.get();
                rows.insert(rows.end(), part.begin(), part.end());
            }
            return rows;
        });
        while (auto domain = review.current()) {
            for (const auto& c : review.checkpoints(*domain))
                REQUIRE(review.accept(c.id));
            REQUIRE(review.pass());
        }
        return review.release_dossier_json();
    };
    REQUIRE(run(1) == run(4));
}
}  // namespace
