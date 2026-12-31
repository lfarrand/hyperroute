// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#include "kr/ai_watch_review_pack.hpp"
#include "kr/input_sha256.hpp"
#include "strict_json.hpp"

#include <catch2/catch_test_macros.hpp>
#ifdef KR_TEST_ED25519
#include <openssl/evp.h>
#endif

#include <algorithm>
#include <limits>
#include <memory>
#include <stdexcept>
#include <utility>

namespace {
using namespace kr;

constexpr Box board{-10000, -10000, 10000, 10000};
constexpr double nan_value = std::numeric_limits<double>::quiet_NaN();

WatchAdvisory cited_advice() {
    return {"rating", "C1", "PWR", "Check derating", {1, 2}, false,
            WatchEvidence::DatasheetCited, 0.95, {"part.pdf", 42}, {}};
}

TEST_CASE("Watch coalesces all pending geometry and cancels obsolete workers", "[ck5][watch]") {
    WatchPreferences preferences;
    preferences.debounce_ms = 10;
    AiWatchController controller(preferences);
    REQUIRE_FALSE(controller.begin_pass(0));
    REQUIRE_FALSE(controller.edit(0, 0, {}));
    REQUIRE(controller.edit(0, 100, {0, 0, 1, 1}));
    REQUIRE_FALSE(controller.begin_pass(99));
    REQUIRE_FALSE(controller.edit(1, 98, board));
    REQUIRE(controller.edit(1, 105, {-2, 9, 4, 10}));
    REQUIRE_FALSE(controller.edit(1, 110, board));
    REQUIRE_FALSE(controller.edit(0, 120, board));
    REQUIRE_FALSE(controller.begin_pass(114));
    auto old = controller.begin_pass(115);
    REQUIRE(old);
    CHECK(old->revision() == 1);
    CHECK(old->dirty().x0 == -2);
    CHECK(old->dirty().y0 == 0);
    CHECK(old->dirty().x1 == 4);
    CHECK(old->dirty().y1 == 10);
    REQUIRE_FALSE(controller.begin_pass(116));
    old->submit(board, cited_advice());
    REQUIRE(controller.edit(2, 117, {7, 20, 9, 22}));
    CHECK(old->cancelled());
    old->thermal("U1", "C1", {}, {});
    REQUIRE_FALSE(controller.begin_pass(126));
    auto current = controller.begin_pass(127);
    REQUIRE(current);
    CHECK(current->dirty().x0 == -2);
    CHECK(current->dirty().y1 == 22);
    CHECK_FALSE(controller.publish(std::move(*old)));
    CHECK(controller.report(127).badge.stale_revision);
    REQUIRE(controller.publish(std::move(*current)));
    CHECK_FALSE(controller.publish(std::move(*current)));
    CHECK_FALSE(controller.begin_pass(140));
    CHECK(controller.report(140).revision == 2);
    CHECK(controller.report(140).advisories.empty());
    CHECK_FALSE(controller.report(140).badge.stale_revision);
}

TEST_CASE("Watch retains untouched regions and removes resolved findings", "[ck5][watch]") {
    AiWatchController controller;
    REQUIRE(controller.edit(1, 0, board));
    auto pass = controller.begin_pass(250);
    REQUIRE(pass);
    pass->thermal("U1", "C1", {}, {100, 0});
    pass->thermal("U2", "C2", {9000, 0}, {9100, 0});
    REQUIRE(controller.publish(std::move(*pass)));
    CHECK(controller.report(250).badge.advisory_count == 2);
    REQUIRE(controller.edit(2, 300, {-10, -10, 200, 200}));
    CHECK(controller.report(300).badge.stale_revision);
    CHECK(controller.report(300).revision == 1);
    auto next = controller.begin_pass(550);
    REQUIRE(next);
    next->thermal("U1", "C1", {}, {5000, 0});
    next->thermal("U2", "C2", {9000, 0}, {9100, 0});
    next->decoupling("C3", "U3.VDD", {6000, 0}, {9000, 0});
    REQUIRE(controller.publish(std::move(*next)));
    const auto report = controller.report(550);
    REQUIRE(report.advisories.size() == 1);
    CHECK(report.advisories.front().object == "C2");
}

TEST_CASE("Fast checks cite measured geometry and warn only on shrinking legal margins", "[ck5][watch]") {
    AiWatchController controller;
    REQUIRE(controller.edit(4, 0, board));
    auto pass = controller.begin_pass(250);
    REQUIRE(pass);
    pass->decoupling("C1", "IC1.VDD", {3000, 4000}, {});
    pass->decoupling("C2", "IC2.VDD", {0, 2000}, {});
    pass->decoupling("C3", "IC3.VDD", {nan_value, 5}, {});
    const Box split{200, 100, 400, 300};
    pass->return_path("CLK", {600, 300}, {0, 0}, split, true);
    pass->return_path("slow", {0, 150}, {500, 150}, split, false);
    pass->return_path("edge", {0, 100}, {500, 100}, split, true);
    pass->return_path("corner", {0, 300}, {200, 100}, split, true);
    pass->return_path("point", {300, 150}, {300, 150}, split, true);
    pass->return_path("miss", {0, 0}, {100, 0}, split, true);
    pass->thermal("Q1", "REF1", {}, {4900, 0});
    pass->thermal("Q2", "REF2", {}, {5000, 0});
    pass->clearance("P1", {10, 20}, 0.4, 0.25, 0.2);
    pass->clearance("P2", {}, 0.2, 0.21, 0.2);
    pass->clearance("P3", {}, 0.4, 0.19, 0.2);
    pass->clearance("P4", {}, 0.4, 0.26, 0.2);
    REQUIRE(controller.publish(std::move(*pass)));
    const auto report = controller.report(250);
    CHECK(report.badge.critical_count == 1);
    CHECK(report.badge.advisory_count == 3);
    const auto& findings = report.advisories;
    REQUIRE(findings.size() == 4);
    CHECK(findings[1].improvement_ratio == 2.5);
    CHECK(findings[1].note.find("IC1.VDD") != std::string::npos);
    CHECK(findings[2].net == "CLK");
    CHECK(findings[2].critical);
    CHECK(findings[2].location.x == 400);
    CHECK(findings[2].location.y == 200);
    CHECK(findings[3].object == "REF1");
    CHECK(findings[3].note.find("Q1") != std::string::npos);
    CHECK(findings[0].rule == "clearance");
    CHECK(findings[0].object == "P1");
    for (const auto& a : findings) CHECK(a.evidence == WatchEvidence::SolverVerified);
}

TEST_CASE("Watch rounds the displayed distance and retains the measured ratio", "[watch]") {
    AiWatchController controller;
    REQUIRE(controller.edit(4, 0, board));
    auto pass = controller.begin_pass(250);
    REQUIRE(pass);
    pass->decoupling("C1", "U3.3", {3000, 3000}, {});
    REQUIRE(controller.publish(std::move(*pass)));
    const auto findings = controller.report(250).advisories;
    REQUIRE(findings.size() == 1);
    CHECK(findings.front().note.find("4.24 mm") != std::string::npos);
    REQUIRE(findings.front().improvement_ratio);
    CHECK(*findings.front().improvement_ratio > 2.12);
}

TEST_CASE("Watch rejects untrusted prose before applying style and expiring snoozes", "[ck5][watch]") {
    WatchPreferences preferences;
    preferences.min_confidence = nan_value;
    REQUIRE_THROWS_AS(AiWatchController{preferences}, std::invalid_argument);
    preferences.min_confidence = 0.95;
    preferences.disabled_rules = {"thermal"};
    preferences.decoupling_target_mm = 1;
    AiWatchController controller(preferences);
    REQUIRE(controller.edit(1, 0, board));
    auto pass = controller.begin_pass(250);
    REQUIRE(pass);
    auto a = cited_advice();
    pass->submit(board, a);
    pass->submit(board, a);  // Duplicate from a second dirty tile.
    a.citation.page = 0;
    pass->submit(board, a);
    a.evidence = WatchEvidence::Unverified;
    a.confidence = 1;
    a.note = "Speculative prose";
    pass->submit(board, a);
    a.evidence = WatchEvidence::SolverVerified;
    a.confidence = 0.949;
    pass->submit(board, a);
    a.confidence = nan_value;
    pass->submit(board, a);
    pass->thermal("U1", "C3", {}, {});
    pass->decoupling("C3", "U1.VDD", {}, {1500, 0});
    pass->decoupling("C4", "U2.VDD", {}, {1500, 0});
    REQUIRE(controller.publish(std::move(*pass)));
    CHECK(controller.report(250).badge.advisory_count == 3);
    controller.mute("decoupling", "C3", 300);
    controller.mute("rating");
    const auto report = controller.report(299);
    CHECK(report.badge.suppressed_count == 3);
    REQUIRE(report.advisories.size() == 1);
    CHECK(report.advisories[0].object == "C4");
    CHECK(controller.report(300).badge.advisory_count == 2);
    controller.mute("decoupling", "C3");
    CHECK(controller.report(301).badge.suppressed_count == 3);
}

DesignReviewInput review() {
    DesignReviewInput input;
    input.board = "Controller Ω";
    input.revision_sha256 = input_sha256("board bytes");
    input.baseline_sha256 = input_sha256("previous board");
    input.notes = "Owner's \"notes\" & <script>alert(1)</script>\n|[link](x)\\";
    input.red_team = {{"high", "<img src=x>", "CLK<&>", "review"},
                      {"low", "U1", "D", "line\tbreak"}};
    input.watch.revision = 5;
    input.watch.badge = {1, 1, 2, false};
    input.watch.advisories = {cited_advice(), {"timing", "U3", "CLK", "delay", {123, 45}, true,
                                              WatchEvidence::SolverVerified, 1, {}, 2.5}};
    input.parasitic_deltas = {{"L1", "L", "nH", 3, 1.5}};
    input.thermal_deltas = {{"Q1", "junction", "C", 65, 70}};
    input.preflight = {{"voltage", "within rating", true}};
    input.citations = {{"a.pdf", 5}, {"b.pdf", 1}};
    input.append_event("extract");
    input.append_event("preflight");
    return input;
}

TEST_CASE("Review documents escape host text and replay independent of input order", "[ck5][review]") {
    auto input = review();
    const auto pack = export_design_review_pack(input);
    REQUIRE(verify_design_review_pack(pack));
    CHECK(pack.manifest_sha256 == input_sha256(pack.manifest));
    CHECK(pack.html.find("<script") == std::string::npos);
    CHECK(pack.html.find("<img") == std::string::npos);
    CHECK(pack.html.find("CLK&lt;&amp;&gt;") != std::string::npos);
    CHECK(pack.html.find("Owner&#39;s &quot;notes&quot;") != std::string::npos);
    CHECK(pack.html.find("default-src 'none'") != std::string::npos);
    CHECK(pack.html.find("https:") == std::string::npos);
    CHECK(pack.html.find("unsafe-inline") == std::string::npos);
    const auto css = pack.html.find("<style>") + 7;
    CHECK(input_sha256(pack.html.substr(css, pack.html.find("</style>") - css)) ==
          "2cb2d8158c7ed20ba6fe92702faeb5ec9826f62ad82f3eb2b775ab5c2458515e");
    CHECK(pack.html.find("<mark>SolverVerified</mark>") != std::string::npos);
    CHECK(pack.html.find("<mark>DatasheetCited</mark>") != std::string::npos);
    CHECK(pack.markdown.find("<script") == std::string::npos);
    CHECK(pack.markdown.find("|[link]") == std::string::npos);
    CHECK(pack.markdown.find("## Verification ledger") != std::string::npos);
    CHECK(pack.markdown.find("**delta** -1.5") != std::string::npos);
    detail::JsonValue root;
    std::string error;
    REQUIRE(detail::StrictJsonParser(pack.to_json()).parse(root, error));
    CHECK(root.obj_val.at("schema_version").int_val == 1);
    const auto& sections = root.obj_val.at("sections").obj_val;
    REQUIRE(sections.size() == 9);
    CHECK(sections.at("board").arr_val.at(0).obj_val.at("notes").str_val == input.notes);
    CHECK(sections.at("thermal_deltas").arr_val.at(0).obj_val.at("delta").num_val == 5);
    CHECK(sections.at("preflight").arr_val.at(0).obj_val.at("passed").bool_val);
    CHECK(sections.at("citations").arr_val.at(0).obj_val.at("page").int_val == 5);
    CHECK(sections.at("ledger").arr_val.at(1).obj_val.at("previous_sha256").str_val ==
          input.ledger.front().sha256);
    std::swap(input.watch.advisories[0], input.watch.advisories[1]);
    std::swap(input.red_team[0], input.red_team[1]);
    std::swap(input.citations[0], input.citations[1]);
    const auto replay = export_design_review_pack(input);
    CHECK(pack.html == replay.html);
    CHECK(pack.markdown == replay.markdown);
    CHECK(pack.to_json() == replay.to_json());
    input.notes += "!";
    CHECK(export_design_review_pack(input).manifest_sha256 != pack.manifest_sha256);
}

TEST_CASE("Invalid evidence, revision, ledger or measurement fails closed", "[ck5][review]") {
    auto input = review();
    SECTION("truncated text") { input.board = "\xc2"; }
    SECTION("surrogate") { input.notes = "\xed\xa0\x80"; }
    SECTION("invalid continuation") { input.notes = "\xe0\xa0!"; }
    SECTION("bad baseline") { input.baseline_sha256 = "1234"; }
    SECTION("bad revision") { input.revision_sha256[0] = 'z'; }
    SECTION("bad ledger link") { input.ledger.back().previous_sha256[0] ^= 1; }
    SECTION("edited ledger event") { input.ledger.front().event += "x"; }
    SECTION("uncited") { input.citations[0].page = 0; }
    SECTION("unknown provenance") { input.watch.advisories[0].evidence = WatchEvidence::Unverified; }
    SECTION("non-finite delta") { input.parasitic_deltas.front().before = nan_value; }
    REQUIRE_THROWS_AS(export_design_review_pack(input), std::invalid_argument);
}

TEST_CASE("One modified byte in any body or footer is rejected", "[ck5][review]") {
    const auto original = export_design_review_pack(review());
    for (auto field : {&AiWatchReviewPack::html, &AiWatchReviewPack::markdown, &AiWatchReviewPack::json,
                       &AiWatchReviewPack::manifest, &AiWatchReviewPack::manifest_sha256}) {
        auto pack = original;
        (pack.*field).front() ^= 1;
        CHECK_FALSE(verify_design_review_pack(pack));
        pack = original;
        (pack.*field).back() ^= 1;
        CHECK_FALSE(verify_design_review_pack(pack));
    }
    CHECK_FALSE(verify_design_review_pack(original, [](auto, const auto&) { return true; }));
    CHECK_FALSE(verify_design_review_pack({}));
}

#ifdef KR_TEST_ED25519
TEST_CASE("Host Ed25519 signs the manifest and verifies every exported byte", "[ck5][review]") {
    const std::array<unsigned char, 32> seed{7, 7, 5};
    std::unique_ptr<EVP_PKEY, decltype(&EVP_PKEY_free)> key(
        EVP_PKEY_new_raw_private_key(EVP_PKEY_ED25519, nullptr, seed.data(), seed.size()), EVP_PKEY_free);
    REQUIRE(key);
    auto context = [] {
        return std::unique_ptr<EVP_MD_CTX, decltype(&EVP_MD_CTX_free)>(EVP_MD_CTX_new(), EVP_MD_CTX_free);
    };
    ReviewSigner sign = [&](std::string_view digest) {
        auto ctx = context();
        REQUIRE(ctx);
        REQUIRE(EVP_DigestSignInit(ctx.get(), nullptr, nullptr, nullptr, key.get()) == 1);
        ReviewSignature signature{};
        auto size = signature.size();
        REQUIRE(EVP_DigestSign(ctx.get(), signature.data(), &size,
                               reinterpret_cast<const unsigned char*>(digest.data()), digest.size()) == 1);
        REQUIRE(size == signature.size());
        return signature;
    };
    ReviewVerifier verify = [&](std::string_view digest, const ReviewSignature& signature) {
        auto ctx = context();
        REQUIRE(ctx);
        REQUIRE(EVP_DigestVerifyInit(ctx.get(), nullptr, nullptr, nullptr, key.get()) == 1);
        return EVP_DigestVerify(ctx.get(), signature.data(), signature.size(),
                                reinterpret_cast<const unsigned char*>(digest.data()), digest.size()) == 1;
    };
    const auto pack = export_design_review_pack(review(), sign);
    REQUIRE(pack.signature);
    REQUIRE(verify_design_review_pack(pack, verify));
    CHECK_FALSE(verify_design_review_pack(pack));
    CHECK(pack.json == export_design_review_pack(review(), sign).json);
    auto tampered = pack;
    tampered.html[2] ^= 1;
    CHECK_FALSE(verify_design_review_pack(tampered, verify));
    tampered = pack;
    tampered.signature->front() ^= 1;
    CHECK_FALSE(verify_design_review_pack(tampered, verify));
    // Consistent footers with a corrupted signature still need key verification.
    auto forged = export_design_review_pack(review(), [&](auto) { return *tampered.signature; });
    CHECK_FALSE(verify_design_review_pack(forged, verify));
}
#endif

}  // namespace
