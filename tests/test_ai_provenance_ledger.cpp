// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#include "kr/ai_provenance_ledger.hpp"

#include "kr/input_sha256.hpp"
#include "strict_json.hpp"

#include <catch2/catch_test_macros.hpp>

#include <array>
#include <fstream>
#include <limits>
#include <random>
#include <utility>

namespace {
using kr::input_sha256;
using namespace kr::ai_provenance;

const auto board = input_sha256("board A");
const auto other = input_sha256("board B");

struct Fixture {
    SolverWitness call{"J1.1 Z0", board, {"run-12", "stackup_z0", "Ohm", 50.0}, 0.125};
    Claim measurement{call.subject, board, Tier::VerifiedBySolver, call.result, {}};
    std::array<std::string, 1> parts{"LM123"};
    std::string pdf = "%PDF-1.7\nlocal fixture bytes";
    DatasheetWitness page{"U1 maximum input 12 V", board, {input_sha256(pdf), parts[0], "Limits", 8}, pdf};
    Claim rating{page.subject, board, Tier::CitedDatasheet, {}, page.citation};
    Evidence evidence{board, {&call, 1}, {&page, 1}, parts};
};

TEST_CASE("Each claim has a readable badge independent of model confidence", "[item738]") {
    Fixture f;
    f.measurement.reading->value += f.call.tolerance;
    f.measurement.asserted = Tier::UnverifiedEstimate;
    const auto verified = classify_claim(f.measurement, f.evidence);
    const auto cited = classify_claim(f.rating, f.evidence);
    const auto estimate = classify_claim({"Trace heating likely", board, Tier::UnverifiedEstimate, {}, {}}, f.evidence);
    f.evidence.missing_required_input = true;
    const auto unknown = classify_claim(f.measurement, f.evidence);
    CHECK(verified.tier == Tier::VerifiedBySolver);
    CHECK(verified.badge().label == "VERIFIED BY SOLVER");
    CHECK(cited.tier == Tier::CitedDatasheet);
    CHECK(cited.badge().label == "CITED DATASHEET");
    CHECK(estimate.tier == Tier::UnverifiedEstimate);
    CHECK(estimate.badge().label == "UNVERIFIED ESTIMATE");
    CHECK(unknown.tier == Tier::Unknown);
    CHECK(unknown.badge().label == "UNKNOWN");
    for (const auto& result : {verified, cited, estimate, unknown}) {
        CHECK_FALSE(result.badge().icon.empty());
        CHECK_FALSE(result.badge().semantic_class.empty());
        CHECK_FALSE(result.spoofed_claim_downgraded);
        CHECK_FALSE(result.stale);
    }
}

TEST_CASE("A model cannot certify its own answer or borrow another reading", "[item738]") {
    Fixture f;
    const auto classify = [&] { return classify_claim(f.measurement, f.evidence); };
    SECTION("No local call") {
        f.evidence.calls = {};
        CHECK(classify().tier == Tier::UnverifiedEstimate);
    }
    SECTION("No measurement or call") {
        f.measurement.reading.reset();
        CHECK(classify().tier == Tier::UnverifiedEstimate);
    }
    SECTION("A citation cannot stand in for a solver") {
        f.measurement = f.rating;
        f.measurement.asserted = Tier::VerifiedBySolver;
        CHECK(classify().tier == Tier::UnverifiedEstimate);
    }
    SECTION("Missing call ID") { f.measurement.reading->tool_call_id.clear(); }
    SECTION("Different call") { f.call.result.tool_call_id += "b"; }
    SECTION("Different target") { f.measurement.subject = "J2.1 Z0"; }
    SECTION("Different solver") { f.call.result.solver = "thermal_dc"; }
    SECTION("Different units") { f.measurement.reading->unit = "kOhm"; }
    SECTION("Contradicted value") {
        f.call.result.value = 62.4;
        CHECK(classify().tier == Tier::Unknown);
    }
    SECTION("Outside tolerance") { f.measurement.reading->value = 50.126; }
    SECTION("Unspecified tolerance cannot prove a reading") { f.call.tolerance = SolverWitness{}.tolerance; }
    SECTION("Invalid tolerance") { f.call.tolerance = -1; }
    SECTION("Infinite tolerance") { f.call.tolerance = std::numeric_limits<double>::infinity(); }
    SECTION("Invalid measurement") { f.measurement.reading->value = std::numeric_limits<double>::quiet_NaN(); }
    SECTION("Invalid solver output") { f.call.result.value = std::numeric_limits<double>::infinity(); }
    SECTION("Explicit abstention") {
        f.measurement.asserted = Tier::Unknown;
        CHECK(classify().tier == Tier::Unknown);
        return;
    }
    SECTION("Missing required physical input") {
        f.evidence.missing_required_input = true;
        CHECK(classify().tier == Tier::Unknown);
    }
    SECTION("No board") { f.evidence.board_sha256 = {}; }
    SECTION("No claim hash") { f.measurement.board_sha256.clear(); }
    SECTION("Current claim with stale solver") {
        f.call.board_sha256 = other;
        CHECK(classify().stale);
    }
    SECTION("Active board changed") {
        REQUIRE(classify().tier == Tier::VerifiedBySolver);
        f.evidence.board_sha256 = other;
        CHECK(classify().stale);
        CHECK(classify().tier == Tier::Unknown);
    }
    SECTION("Stale claim even without a witness") {
        f.evidence.calls = {};
        f.measurement.board_sha256 = other;
        CHECK(classify().stale);
    }
    SECTION("Conflicting duplicate records in either order") {
        std::array calls{f.call, f.call};
        calls.back().result.value = 62.4;
        f.evidence.calls = calls;
        CHECK(classify().tier == Tier::Unknown);
        std::swap(calls.front(), calls.back());
        CHECK(classify().tier == Tier::Unknown);
        CHECK(classify().spoofed_claim_downgraded);
        return;
    }
    CHECK(classify().tier != Tier::VerifiedBySolver);
    CHECK(classify().spoofed_claim_downgraded);
}

TEST_CASE("A citation identifies the actual document, page, section, part and fact", "[item738]") {
    Fixture f;
    SECTION("Missing citation") { f.rating.citation.reset(); }
    SECTION("Missing PDF") { f.evidence.pages = {}; }
    SECTION("Other PDF") { f.page.pdf_bytes = "%PDF-1.7 changed"; }
    SECTION("Non-PDF bytes") {
        f.page.pdf_bytes = "text";
        f.rating.citation->pdf_sha256 = f.page.citation.pdf_sha256 = input_sha256("text");
    }
    SECTION("Malformed digest") { f.rating.citation->pdf_sha256 = f.page.citation.pdf_sha256 = "unknown"; }
    SECTION("Other digest") { f.rating.citation->pdf_sha256 = other; }
    SECTION("Other fact") { f.rating.subject = "U1 maximum input 20 V"; }
    SECTION("Other page") { ++f.rating.citation->page; }
    SECTION("Other section") { f.rating.citation->section = "Notes"; }
    SECTION("Other part") { f.rating.citation->mpn = "LM124"; }
    SECTION("No part on this board") { f.evidence.board_mpns = {}; }
    SECTION("No section") { f.rating.citation->section = f.page.citation.section = " "; }
    SECTION("Page numbers start at one") { f.rating.citation->page = f.page.citation.page = 0; }
    SECTION("Old board") {
        f.page.board_sha256 = other;
        CHECK(classify_claim(f.rating, f.evidence).stale);
    }
    const auto result = classify_claim(f.rating, f.evidence);
    CHECK(result.tier == Tier::Unknown);
    CHECK(result.spoofed_claim_downgraded);
}

TEST_CASE("Only isolated turns with zero calls display the local attestation", "[item738]") {
    Attestation runtime;
    CHECK(runtime.badge().label == "NETWORK ISOLATION UNVERIFIED");
    runtime.network_sockets_blocked = true;
    CHECK(runtime.badge().label == "100% LOCAL \xc2\xb7 ZERO NETWORK");
    CHECK(runtime.badge().semantic_class == "LOCAL_VERIFIED");
    runtime.external_api_calls = 1;
    CHECK(runtime.badge().label == "EXTERNAL CALL DETECTED");
    runtime.network_sockets_blocked = false;
    runtime.release_approved = true;
    CHECK(runtime.badge().label == "EXTERNAL CALL DETECTED");
    runtime.external_api_calls = 0;
    CHECK(runtime.badge().label == "NETWORK ISOLATION UNVERIFIED");
}

ReviewTurn question() {
    return {{"pack \"A\"\\1", input_sha256("weights"), board, Backend::CPU, true, 0, true},
            input_sha256("question"), {0, 1, 1, 0, 0, 0}, false, "Q&A", Decision::Pending, ""};
}

ReviewLedger history() {
    ReviewLedger ledger;
    auto turn = question();
    ledger.append(turn);

    Fixture f;
    const auto verified = classify_claim(f.measurement, f.evidence);
    turn.runtime.backend = Backend::CUDA;
    turn.prompt_sha256 = input_sha256("auto-fix");
    turn.patch_applied = true;
    turn.verifier_outcome = "Pass";
    turn.claim_provenance_summary = summarize(std::array{verified});
    ledger.append(turn);

    f.evidence.calls = {};
    const auto spoof = classify_claim(f.measurement, f.evidence);
    f.evidence.board_sha256 = other;
    const auto stale = classify_claim(f.measurement, f.evidence);
    turn.runtime.backend = Backend::ROCM;
    turn.runtime.board_sha256 = other;
    turn.runtime.network_sockets_blocked = false;
    turn.prompt_sha256 = input_sha256("reject auto-fix");
    turn.claim_provenance_summary = summarize(std::array{spoof, stale, stale});
    turn.patch_applied = false;
    turn.verifier_outcome = "<script> & fail";
    turn.reviewer_decision = Decision::Rejected;
    turn.reviewer = "Zo\xc3\xab";
    ledger.append(turn);

    turn.runtime.backend = Backend::METAL;
    turn.runtime.external_api_calls = 1;
    turn.runtime.release_approved = false;
    turn.prompt_sha256 = input_sha256("rollback");
    turn.claim_provenance_summary = {};
    turn.verifier_outcome = "Reverted";
    turn.reviewer_decision = Decision::RolledBack;
    ledger.append(turn);

    turn.runtime = question().runtime;
    turn.runtime.backend = Backend::VULKAN;
    turn.prompt_sha256 = input_sha256("human approval");
    turn.verifier_outcome = "Reviewed";
    turn.reviewer_decision = Decision::Approved;
    turn.reviewer = "A & B";
    ledger.append(turn);
    return ledger;
}

TEST_CASE("A five-turn review replays deterministically with approval and isolation history", "[item738]") {
    const auto ledger = history();
    const auto head = ledger.checkpoint();
    CHECK(head.entry_count == 5);
    ReviewLedger copy;
    const auto result = verify_ledger_chain(ledger.jsonl(), head, &copy);
    REQUIRE(result.valid);
    CHECK(result.entry_index == 0);
    CHECK(copy.jsonl() == ledger.jsonl());
    CHECK(copy.json() == history().json());
    CHECK(copy.html() == history().html());

    kr::detail::JsonValue root;
    std::string error;
    const auto json = copy.json();
    REQUIRE(kr::detail::StrictJsonParser(json).parse(root, error));
    CHECK(root.obj_val.at("schema_version").int_val == 1);
    const auto& rows = root.obj_val.at("entries").arr_val;
    REQUIRE(rows.size() == 5);
    std::string previous(64, '0');
    for (std::size_t i = 0; i < rows.size(); ++i) {
        const auto& row = rows[i].obj_val;
        CHECK(row.at("entry_index").int_val == static_cast<long long>(i + 1));
        CHECK(row.at("prev_entry_sha256").str_val == previous);
        const auto end = json.find(",\"entry_sha256\":", rows[i].byte_start);
        previous = input_sha256(json.substr(rows[i].byte_start, end - rows[i].byte_start) + "}");
        CHECK(row.at("entry_sha256").str_val == previous);
    }
    CHECK(head.head_sha256 == previous);
    CHECK(rows[1].obj_val.at("patch_applied").bool_val);
    CHECK(rows[2].obj_val.at("reviewer_decision").str_val == "Rejected");
    CHECK(rows[3].obj_val.at("external_api_calls").int_val == 1);
    CHECK_FALSE(rows[3].obj_val.at("release_approved").bool_val);
    CHECK(rows[4].obj_val.at("reviewer_decision").str_val == "Approved");
    CHECK(json.find(R"("summary":{"verified":1,"cited":1,"unverified":2,"unknown":2,"downgraded":3,"stale":2,"stale_entries":1})") != json.npos);

    const auto html = copy.html();
    for (const auto* text : {"Verified 1", "Cited 1", "Unverified 2", "Unknown 2", "Downgraded 3",
                             "Stale entries 1", "Pending", "Approved", "Rejected", "RolledBack",
                             "A &amp; B", "Zo\xc3\xab", "&lt;script&gt;", "EXTERNAL CALL DETECTED",
                             "NETWORK ISOLATION UNVERIFIED", "100% LOCAL \xc2\xb7 ZERO NETWORK"})
        CHECK(html.find(text) != html.npos);
    CHECK(html.find("<script>") == html.npos);
    CHECK(html.find(head.head_sha256) != html.npos);
}

TEST_CASE("Verification stops at the first damaged record including truncation", "[item738]") {
    const auto ledger = history();
    const auto head = ledger.checkpoint();
    const auto bytes = ledger.jsonl();
    std::array<std::string, 5> lines;
    std::size_t offset = 0;
    for (auto& line : lines) {
        const auto end = bytes.find('\n', offset);
        REQUIRE(end != bytes.npos);
        line = bytes.substr(offset, end + 1 - offset);
        offset = end + 1;
    }
    const auto fails = [&](const std::string& damaged, std::size_t index) {
        const auto result = verify_ledger_chain(damaged, head);
        CHECK_FALSE(result.valid);
        CHECK(result.entry_index == index);
    };
    // Flip each byte of entry two in turn, including its digest and LF.
    auto damaged = bytes;
    for (std::size_t i = lines[0].size(); i < lines[0].size() + lines[1].size(); ++i) {
        CAPTURE(i);
        damaged[i] ^= 1;
        fails(damaged, 2);
        damaged[i] ^= 1;
    }
    fails(lines[0] + lines[1] + lines[3] + lines[4], 3);
    fails(lines[0] + lines[3] + lines[2] + lines[1] + lines[4], 2);
    fails(bytes.substr(0, bytes.size() - lines.back().size()), 5);
    fails(bytes.substr(0, bytes.size() - 1), 5);
    fails(bytes + lines.back(), 6);
    fails("", 1);

    // Rehash a forged fourth entry. It must fail at four even if the
    // replacement entry is internally consistent.
    auto forged = lines[3];
    constexpr std::string_view prefix = R"("prev_entry_sha256":")";
    const auto link = forged.find(prefix);
    REQUIRE(link != forged.npos);
    forged.replace(link + prefix.size(), 64, other);
    const auto end = forged.find(R"(,"entry_sha256":)");
    REQUIRE(end != forged.npos);
    forged = forged.substr(0, end) + R"(,"entry_sha256":")" +
             input_sha256(forged.substr(0, end) + "}") + "\"}\n";
    fails(lines[0] + lines[1] + lines[2] + forged + lines[4], 4);
    fails(std::string(bytes).insert(lines[0].size() + 1, " "), 2);
    fails(std::string(bytes).replace(bytes.find("Rejected"), 8, "Accepted"), 3);
    constexpr std::string_view count = R"("unknown":2)";
    fails(std::string(bytes).replace(bytes.find(count), count.size(), R"("unknown":-1)"), 3);
    const auto result = verify_ledger_chain(bytes, {5, other});
    CHECK_FALSE(result.valid);
    CHECK(result.entry_index == 5);
}

TEST_CASE("Saving extends only an intact prefix and load is transactional", "[item738]") {
    const auto dir = std::filesystem::temp_directory_path() / ("kr_ledger_" + std::to_string(std::random_device{}()));
    REQUIRE(std::filesystem::create_directory(dir));
    const auto path = dir / ledger_filename;
    ReviewLedger loaded;
    const auto ledger = history();
    REQUIRE_THROWS_AS(loaded.load(path, ledger.checkpoint()), std::ios_base::failure);
    loaded.save(path);
    CHECK(loaded.load(path, loaded.checkpoint()).valid);
    loaded.append(question());
    loaded.save(path);
    ledger.save(path);
    ledger.save(path);
    CHECK(std::filesystem::file_size(path) == ledger.jsonl().size());
    REQUIRE_THROWS_AS(loaded.save(path), std::runtime_error);
    REQUIRE(loaded.load(path, ledger.checkpoint()).valid);
    CHECK(loaded.jsonl() == ledger.jsonl());
    CHECK(loaded.html() == ledger.html());
    CHECK(loaded.json() == ledger.json());

    std::filesystem::resize_file(path, ledger.jsonl().size() - 1);
    REQUIRE_THROWS_AS(ledger.save(path), std::runtime_error);
    CHECK_FALSE(loaded.load(path, ledger.checkpoint()).valid);
    CHECK(loaded.jsonl() == ledger.jsonl());
    const auto intact = ledger.jsonl();
    auto edited = intact;
    edited[edited.find("Pass")] = 'F';
    std::ofstream(path, std::ios::binary) << edited;
    const auto result = loaded.load(path, ledger.checkpoint());
    CHECK_FALSE(result.valid);
    CHECK(result.entry_index == 2);
    CHECK(loaded.jsonl() == intact);
    std::filesystem::remove_all(dir);
}

TEST_CASE("Reject malformed metadata before appending to the chain", "[item738]") {
    auto turn = question();
    ReviewLedger ledger;
    SECTION("Missing prompt") { turn.prompt_sha256.clear(); }
    SECTION("Invalid board digest") { turn.runtime.board_sha256[2] = 'z'; }
    SECTION("Invalid pack digest") { turn.runtime.model_pack_sha256 = "weights"; }
    SECTION("Blank model ID") { turn.runtime.model_pack_id = " "; }
    SECTION("Line break") { turn.verifier_outcome += '\n'; }
    SECTION("Invalid UTF-8") { turn.reviewer = "\xff"; }
    SECTION("Invalid continuation") { turn.reviewer = "\xc2#"; }
    SECTION("Overlong encoding") { turn.reviewer = "\xe0\x80\x80"; }
    SECTION("Missing reviewer") { turn.reviewer_decision = Decision::Approved; }
    SECTION("Impossible stale count") { turn.claim_provenance_summary.stale = 1; }
    SECTION("Too many downgrades") { turn.claim_provenance_summary.downgraded = 3; }
    REQUIRE_THROWS_AS(ledger.append(turn), std::invalid_argument);
    CHECK(ledger.jsonl().empty());
}
}  // namespace
