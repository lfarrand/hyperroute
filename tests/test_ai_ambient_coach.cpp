// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#include "kr/ai_ambient_coach.hpp"

#include "strict_json.hpp"

#include <catch2/catch_test_macros.hpp>

#include <algorithm>
#include <array>
#include <limits>
#include <stdexcept>
#include <utility>

namespace {
using namespace kr::ai_coach;

const std::string board(64, 'a'), next_board(64, 'b');
const View view{board, "F.Cu", {0, 0, 10, 10}};

Target target(std::string net = "VIN") {
    return {board, std::move(net), "U2", "F.Cu", "pad-1", {2, 2, 3, 3}};
}

Finding clearance() {
    return {target(), "DRC", "copper clearance", Kind::clearance, Severity::error,
            Measurement{0.125, 0.25, "mm"}, Citation{"U2", "copper clearance", "ABC-12", next_board, 7}, {}};
}

kr::detail::JsonValue parse(const std::string& text) {
    kr::detail::JsonValue parsed;
    std::string error;
    REQUIRE(kr::detail::StrictJsonParser(text).parse(parsed, error));
    return parsed;
}

TEST_CASE("Fifteen inputs share five pins with stable severity, confidence and view ranking", "[ai-coach]") {
    std::vector<Prediction> scores;
    for (int i = 0; i < 12; ++i)
        scores.push_back({target("N" + std::to_string(i)), 0.7, "local-A"});
    scores[0].conflict_prob = 0.91;
    scores[1].target.layer = "B.Cu";
    scores[2].target.region_mm = {11, 11, 12, 12};
    scores[3].target.region_mm = {-1, -1, 0, 0};
    scores[3].conflict_prob = 1;
    std::array findings{clearance(), clearance(), clearance()};
    findings[1].target.net_name = "VBUS";
    findings[1].severity = Severity::warning;
    findings[2].target.net_name = "SENSE";
    findings[2].target.region_mm = {9, 9, 11, 11};
    Coach coach;
    auto report = coach.refresh(view, scores, findings);
    REQUIRE(report.hints.size() == 5);
    CHECK(report.counts.inputs == 15);
    CHECK(report.counts.outside_view == 2);
    CHECK(report.counts.capped == 8);
    CHECK_FALSE(report.stale);
    const auto& h = report.hints;
    CHECK(h[0].severity == Severity::error);
    CHECK(h[0].provenance == Provenance::VERIFIED_RULE_FINDING);
    CHECK(h[0].label == "DRC copper clearance");
    CHECK(h[0].hint_key == explain(board, findings[0]).hint_key);
    CHECK(h[1].target.net_name == "VBUS");
    CHECK(h[2].target.net_name == "N0");
    CHECK(h[2].provenance == Provenance::TIER2_CONFLICT_PREDICTION);
    CHECK(h[2].label == "Possible routing or placement conflict");
    CHECK(h[2].confidence == 0.91);
    CHECK(h[2].score == 1.82);
    CHECK(h[3].score == 1.5);
    CHECK(h[4].score == 1.4);
    std::reverse(scores.begin(), scores.end());
    std::reverse(findings.begin(), findings.end());
    CHECK(to_json(report) == to_json(coach.refresh(view, scores, findings)));
    View expanded = view;
    expanded.max_visible_hints = 20;
    auto all = coach.refresh(expanded, scores, findings);
    REQUIRE(all.hints.size() == 13);
    CHECK(all.hints[4].hint_key == h[4].hint_key);
    CHECK(all.hints[4].hint_key < all.hints[5].hint_key);
    CHECK(all.hints.back().score == 1);
    expanded.max_visible_hints = 0;
    CHECK(coach.refresh(expanded, scores, findings).hints.empty());
}

TEST_CASE("Duplicate reports keep the strongest evidence in each source", "[ai-coach]") {
    std::array scores{Prediction{target(), 0.3, "A"}, Prediction{target(), 0.91, "C"},
                      Prediction{target(), 0.91, "B"}};
    std::array findings{clearance(), clearance()};
    findings[0].severity = Severity::advisory;
    const Coach coach;
    auto report = coach.refresh(view, scores, findings);
    REQUIRE(report.hints.size() == 2);
    CHECK(report.counts.duplicates == 3);
    CHECK(report.hints[0].severity == Severity::error);
    CHECK(report.hints[1].model_pack_id == "B");
    CHECK(report.hints[1].confidence == 0.91);
    CHECK(report.hints[0].hint_key != report.hints[1].hint_key);
    std::reverse(scores.begin(), scores.end());
    std::reverse(findings.begin(), findings.end());
    CHECK(to_json(report) == to_json(coach.refresh(view, scores, findings)));
}

TEST_CASE("Dismissal follows exact board and geometry across refresh and restart", "[ai-coach]") {
    std::array scores{Prediction{target(), 0.8, "pack"}};
    std::array findings{clearance()};
    Coach coach;
    auto initial = coach.refresh(view, scores, findings);
    REQUIRE(initial.hints.size() == 2);
    for (const auto& hint : initial.hints) coach.dismiss_hint(hint.hint_key);
    scores[0].model_pack_id = "new pack";
    scores[0].conflict_prob = 0.91;
    findings[0].severity = Severity::warning;
    auto muted = coach.refresh(view, scores, findings);
    CHECK(muted.hints.empty());
    CHECK(muted.counts.dismissed == 2);
    Coach restored(muted.dismissed_keys);
    CHECK(to_json(restored.refresh(view, scores, findings)) == to_json(muted));
    findings[0].target.geometry_fingerprint = "pad-1-moved";
    scores[0].target.region_mm.left = 1;
    CHECK(restored.refresh(view, scores, findings).hints.size() == 2);
    restored.enable_hint(initial.hints[1].hint_key);
    scores[0].target = target();
    findings[0].target = target();
    auto enabled = restored.refresh(view, scores, findings);
    REQUIRE(enabled.hints.size() == 1);
    CHECK(enabled.hints.front().hint_key == initial.hints[1].hint_key);
    View changed = view;
    changed.board_sha256 = next_board;
    auto stale = coach.refresh(changed, scores, findings);
    CHECK(stale.stale);
    CHECK(stale.counts.stale == 2);
    CHECK(stale.hints.empty());
    findings[0].target.board_sha256 = next_board;
    auto mixed = coach.refresh(changed, scores, findings);
    REQUIRE(mixed.hints.size() == 1);
    CHECK(mixed.stale);
    CHECK(mixed.hints.front().target.board_sha256 == next_board);
    scores[0].target.board_sha256 = next_board;
    CHECK(coach.refresh(changed, scores, findings).hints.size() == 2);
    CHECK(coach.refresh(view, {}, {}).hints.empty());
}

TEST_CASE("Invalid inputs cannot poison the ranking or JSON", "[ai-coach]") {
    const double nan = std::numeric_limits<double>::quiet_NaN();
    std::vector<Prediction> scores;
    for (double p : {nan, -0.1, 1.1, 0.0}) scores.push_back({target(), p, "pack"});
    scores.push_back({target(), 1, ""});
    std::array findings{clearance(), clearance(), clearance()};
    findings[0].target.region_mm.left = nan;
    findings[1].rule.clear();
    findings[2].target.geometry_fingerprint.clear();
    const auto result = Coach{}.refresh(view, scores, findings);
    CHECK(result.hints.empty());
    CHECK(result.counts.invalid == 7);
    CHECK(result.counts.no_conflict == 1);
    CHECK(parse(to_json(result)).obj_val.at("telemetry").obj_val.at("invalid").int_val == 7);
    findings[0] = clearance();
    View broken = view;
    broken.viewport_mm.right = -1;
    CHECK(Coach{}.refresh(broken, {}, findings).hints.empty());
    broken.board_sha256.clear();
    findings[0].target.board_sha256.clear();
    CHECK(Coach{}.refresh(broken, {}, findings).counts.stale == 3);
}

TEST_CASE("Layer and board findings need geometry but no invented net or part", "[ai-coach]") {
    auto f = clearance();
    f.domain = "DFM";
    f.kind = Kind::other;
    f.rule = "edge spacing";
    f.target.net_name.clear();
    f.target.ref.clear();
    f.datasheet.reset();
    f.consequence = "Routing the outline can expose copper";
    CHECK(explain(board, f).explanation.starts_with("DFM edge spacing for F.Cu measured 0.125 mm"));
    f.target.layer.clear();
    auto card = explain(board, f);
    CHECK(card.explanation.starts_with("DFM edge spacing for the board measured 0.125 mm"));
    std::array predictions{Prediction{f.target, 0.8, "pack"}};
    std::array findings{f, f};
    findings[1].measurement->measured = std::numeric_limits<double>::quiet_NaN();
    auto result = Coach{}.refresh(view, predictions, findings);
    REQUIRE(result.hints.size() == 1);
    CHECK(result.hints.front().hint_key == card.hint_key);
    CHECK(result.counts.invalid == 2);
}

TEST_CASE("Selected clearance binds a local citation and a revision-checked preview", "[ai-coach]") {
    auto f = clearance();
    auto card = explain(board, f);
    CHECK(card.explanation == "DRC copper clearance for U2 on VIN measured 0.125 mm against a minimum of 0.25 mm. "
                              "Closely spaced copper can short during fabrication [ABC-12, page 7].");
    CHECK_FALSE(card.missing_datasheet);
    REQUIRE(card.citation.has_value());
    CHECK(card.citation->document_sha256 == next_board);
    CHECK(card.preview_fix.kind == Fix::adjust_clearance_or_move);
    CHECK(card.preview_fix.target.geometry_fingerprint == "pad-1");
    CHECK(card.preview_fix.available_for(board));
    CHECK_FALSE(card.preview_fix.available_for(next_board));
    bool called = false;
    auto old = explain(next_board, f, [&](auto, auto) { called = true; return ""; });
    CHECK(old.stale);
    CHECK(old.explanation.empty());
    CHECK_FALSE(called);
    CHECK_FALSE(old.preview_fix.available_for(board));
    f.datasheet->ref = "U3";
    CHECK(explain(board, f).missing_datasheet);
    f.datasheet->ref = "U2";
    f.datasheet->page = 0;
    CHECK(explain(board, f).missing_datasheet);
    f.datasheet->page = 7;
    f.datasheet->document_sha256 = "unbound";
    CHECK(explain(board, f).missing_datasheet);
}

TEST_CASE("Offline prose cannot change measurements, limits, units or citations", "[ai-coach]") {
    const auto f = clearance();
    auto canonical = explain(board, f);
    for (const auto& [fact, error] : std::array<std::pair<std::string, std::string>, 5>{{
             {"0.125", "0.12"}, {"0.25", "0.2501"}, {"mm", "mil"}, {"minimum", "maximum"}, {"page 7", "page 8"}}}) {
        auto card = explain(board, f, [&](std::string_view original, auto) {
            std::string text(original);
            text.replace(text.find(fact), fact.size(), error);
            return text;
        });
        CHECK(card.prose_fallback);
        CHECK(card.explanation == canonical.explanation);
    }
    auto accepted = explain(board, f, [](auto, auto alternate) { return std::string(alternate); });
    CHECK_FALSE(accepted.prose_fallback);
    CHECK(accepted.explanation.starts_with("For U2 on VIN, DRC copper clearance measured 0.125 mm"));
    auto failed = explain(board, f, [](auto, auto) -> std::string { throw std::runtime_error("offline"); });
    CHECK(failed.prose_fallback);
    CHECK(failed.explanation == canonical.explanation);
}

TEST_CASE("Return paths, current, temperature and missing evidence get distinct advice", "[ai-coach]") {
    auto f = clearance();
    f.target.ref.clear();
    f.domain = "SI";
    f.kind = Kind::split_plane_crossing;
    f.rule = "split-plane crossings";
    f.measurement = Measurement{2, 0, "crossings", Measurement::Bound::maximum};
    auto split = explain(board, f);
    CHECK(split.explanation == "SI split-plane crossings for VIN measured 2 crossings against a maximum of 0 crossings. "
                               "A return current detour can increase loop area and emissions.");
    CHECK(split.preview_fix.kind == Fix::reroute_around_split);
    CHECK(split.missing_datasheet);
    f.domain = "EMC";
    f.kind = Kind::missing_return_via;
    f.rule = "return vias";
    f.measurement = Measurement{0, 1, "", Measurement::Bound::target};
    auto via = explain(board, f);
    CHECK(via.explanation.find("against a target of 1.") != std::string::npos);
    CHECK(via.preview_fix.kind == Fix::add_stitching_via);
    f.domain = "Thermal";
    f.kind = Kind::narrow_trace;
    f.rule = "ampacity";
    f.measurement = Measurement{3.75, 2, "A", Measurement::Bound::maximum};
    auto current = explain(board, f);
    CHECK(current.explanation == "Thermal ampacity for VIN measured 3.75 A against a maximum of 2 A. "
                                 "Excess current density can overheat the trace.");
    CHECK(current.preview_fix.kind == Fix::widen_trace);
    const std::array actions{split, current, via};
    const auto payload = parse(to_json(Coach{}.refresh(view, {}, {}), actions));
    std::set<std::string> kinds;
    for (const auto& row : payload.obj_val.at("cards").arr_val) {
        const auto& action = row.obj_val.at("preview_fix").obj_val;
        CHECK(action.at("label").str_val == "Preview Fix");
        kinds.insert(action.at("kind").str_val);
    }
    CHECK(kinds == std::set<std::string>{"reroute_around_split", "widen_trace", "add_stitching_via"});

    f.kind = Kind::thermal_hotspot;
    f.rule = "junction temperature";
    f.measurement = Measurement{135.5, 125, "C", Measurement::Bound::maximum};
    auto hot = explain(board, f);
    CHECK(hot.explanation == "Thermal junction temperature for VIN measured 135.5 C against a maximum of 125 C. "
                             "Excess heat can shorten component life.");
    CHECK(hot.preview_fix.kind == Fix::none_manual_required);
    f.domain = "ERC";
    f.kind = Kind::missing_decoupling;
    f.rule = "bypass capacitor";
    f.target.ref = "U2";
    f.target.net_name.clear();
    f.measurement.reset();
    CHECK(explain(board, f).explanation == "ERC bypass capacitor for U2 has no measured comparison. "
                                           "Supply transients can disturb the part.");
    f.kind = Kind::unverified_datasheet;
    f.rule = "part verification";
    f.datasheet.reset();
    auto part = explain(board, f);
    CHECK(part.explanation == "ERC part verification for U2 has an unverified datasheet. "
                              "The part may operate outside its ratings.");
    CHECK(part.missing_datasheet);
    CHECK_FALSE(part.preview_fix.available_for(board));
    f.domain = "DFM";
    f.kind = Kind::other;
    f.rule = "drill size";
    f.consequence = "The drill can break";
    CHECK(explain(board, f).explanation.ends_with("The drill can break."));
    f.consequence.clear();
    CHECK(explain(board, f).explanation.ends_with("The physical impact needs engineering review."));
    f = clearance();
    f.measurement->limit = std::numeric_limits<double>::infinity();
    auto bad = explain(board, f);
    CHECK(bad.explanation.find("invalid measurement or limit") != std::string::npos);
    CHECK_FALSE(bad.preview_fix.available_for(board));
}

TEST_CASE("Canonical JSON joins scoped notes and cards with non-color labels and keyboard order", "[ai-coach]") {
    const std::string memo = "check \"supply\"\npath\\1\t";
    std::array notes{MemoryNote{board, "VIN", "", memo}, MemoryNote{board, "", "U2", "A"},
                     MemoryNote{board, "VIN", "U2", "A"}, MemoryNote{next_board, "VIN", "", "old"},
                     MemoryNote{board, "VIN", "U3", "wrong part"}, MemoryNote{board, "", "", "unbound"}};
    std::array scores{Prediction{target(), 0.91, "pack"}};
    std::array findings{clearance()};
    const Coach coach({"z", "a"});
    auto result = coach.refresh(view, scores, findings, notes);
    REQUIRE(result.hints.size() == 2);
    CHECK(result.hints.front().notes == std::vector<std::string>{"A", memo});
    auto second = clearance();
    second.kind = Kind::missing_decoupling;
    second.rule = "decoupling";
    second.severity = Severity::advisory;
    auto old = clearance();
    old.target.board_sha256 = next_board;
    std::array cards{explain(board, findings.front()), explain(board, second),
                     explain(board, old), explain(next_board, old)};
    auto json = to_json(result, cards);
    std::reverse(cards.begin(), cards.end());
    std::reverse(notes.begin(), notes.end());
    CHECK(json == to_json(coach.refresh(view, scores, findings, notes), cards));
    auto root = parse(json).obj_val;
    CHECK(root.at("schema_version").int_val == 1);
    CHECK(root.at("dismissed_keys").arr_val.at(0).str_val == "a");
    CHECK(root.at("telemetry").obj_val.at("visible").int_val == 2);
    auto& hints = root.at("hints").arr_val;
    REQUIRE(hints.size() == 2);
    CHECK(hints[0].obj_val.at("focus_order").int_val == 1);
    CHECK(hints[0].obj_val.at("notes").arr_val.at(1).str_val == memo);
    CHECK(hints[0].obj_val.at("severity").str_val == "Error");
    CHECK(hints[0].obj_val.at("provenance").str_val == "VERIFIED_RULE_FINDING");
    CHECK(hints[0].obj_val.at("provenance_label").str_val == "Verified rule finding");
    CHECK(hints[1].obj_val.at("provenance_label").str_val == "Predicted conflict");
    CHECK(hints[1].obj_val.at("focus_order").int_val == 2);
    CHECK(hints[1].obj_val.at("severity").str_val == "Warning");
    CHECK(hints[1].obj_val.at("provenance").str_val == "TIER2_CONFLICT_PREDICTION");
    auto& selected = root.at("cards").arr_val;
    REQUIRE(selected.size() == 2);
    int order = 3;
    for (auto& row : selected) {
        auto& fields = row.obj_val;
        CHECK(fields.at("focus_order").int_val == order++);
        auto& fix = fields.at("preview_fix").obj_val;
        CHECK(fix.at("target").obj_val.at("board_sha256").str_val == board);
        if (fields.at("missing_datasheet").bool_val) {
            CHECK(fields.at("severity").str_val == "Advisory");
            CHECK(fix.at("kind").str_val == "none_manual_required");
        } else {
            CHECK(fields.at("citation").obj_val.at("provenance").str_val == "CITED_DATASHEET");
            CHECK(fix.at("kind").str_val == "adjust_clearance_or_move");
        }
    }
}
}  // namespace
