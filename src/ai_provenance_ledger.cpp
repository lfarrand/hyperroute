// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#include "kr/ai_provenance_ledger.hpp"

#include "kr/input_sha256.hpp"
#include "strict_json.hpp"

#include <algorithm>
#include <array>
#include <cmath>
#include <fstream>
#include <iomanip>
#include <limits>
#include <locale>
#include <sstream>
#include <stdexcept>
#include <utility>

namespace kr::ai_provenance {
namespace {

bool digest(std::string_view value) {
    return value.size() == 64 && value.find_first_not_of("0123456789abcdef") == value.npos;
}

bool present(std::string_view value) {
    return value.find_first_not_of(" \t\n\r") != value.npos;
}

bool agrees(const SolverWitness& call, const Claim& claim) {
    const auto& reading = *claim.reading;
    return call.subject == claim.subject && present(reading.solver) && present(reading.unit) &&
           call.result.solver == reading.solver && call.result.unit == reading.unit &&
           std::isfinite(call.tolerance) && call.tolerance >= 0 &&
           std::isfinite(call.result.value) &&
           std::abs(call.result.value - reading.value) <= call.tolerance;
}

}  // namespace

Classification classify_claim(const Claim& claim, const Evidence& evidence) {
    const auto board = evidence.board_sha256;
    bool stale = present(claim.board_sha256) && digest(board) && claim.board_sha256 != board;
    bool unknown = !digest(board) || !digest(claim.board_sha256) || !present(claim.subject) ||
                   evidence.missing_required_input || claim.asserted == Tier::Unknown ||
                   (claim.asserted == Tier::CitedDatasheet && !claim.citation);
    Tier tier = Tier::UnverifiedEstimate;
    if (claim.reading && !std::isfinite(claim.reading->value)) unknown = true;
    if (claim.reading && present(claim.reading->tool_call_id)) {
        for (const auto& call : evidence.calls) {
            if (call.result.tool_call_id != claim.reading->tool_call_id) continue;
            stale |= call.board_sha256 != board;
            // A call ID must resolve to exactly one result for this quantity.
            if (tier == Tier::VerifiedBySolver || !agrees(call, claim)) unknown = true;
            tier = Tier::VerifiedBySolver;
        }
    }
    if (claim.citation) {
        const auto& ref = *claim.citation;
        bool found = false;
        for (const auto& page : evidence.pages) {
            if (page.citation != ref || page.subject != claim.subject) continue;
            stale |= page.board_sha256 != board;
            if (!page.pdf_bytes.starts_with("%PDF-") || input_sha256(page.pdf_bytes) != ref.pdf_sha256)
                unknown = true;
            found = true;
        }
        if (!found || !present(ref.section) || ref.page < 1 || !present(ref.mpn) ||
            std::ranges::find(evidence.board_mpns, ref.mpn) == evidence.board_mpns.end())
            unknown = true;
        // A textual citation cannot substitute for a claimed tool execution.
        if (!claim.reading && claim.asserted != Tier::VerifiedBySolver) tier = Tier::CitedDatasheet;
    }
    if (unknown || stale) tier = Tier::Unknown;
    const bool asserted_proof = claim.asserted == Tier::VerifiedBySolver || claim.asserted == Tier::CitedDatasheet;
    return {tier, stale, asserted_proof && tier != claim.asserted};
}

Badge Classification::badge() const {
    switch (tier) {
    case Tier::VerifiedBySolver: return {"VERIFIED BY SOLVER", "check-circle", "success"};
    case Tier::CitedDatasheet: return {"CITED DATASHEET", "book-open", "information"};
    case Tier::UnverifiedEstimate: return {"UNVERIFIED ESTIMATE", "triangle-alert", "warning"};
    case Tier::Unknown: return {"UNKNOWN", "circle-help", "unknown"};
    }
    throw std::invalid_argument("Invalid claim tier");
}

Badge Attestation::badge() const {
    if (external_api_calls != 0) return {"EXTERNAL CALL DETECTED", "octagon-alert", "EXTERNAL_CALL_DETECTED"};
    if (!network_sockets_blocked)
        return {"NETWORK ISOLATION UNVERIFIED", "triangle-alert", "ISOLATION_UNVERIFIED"};
    return {"100% LOCAL · ZERO NETWORK", "shield-check", "LOCAL_VERIFIED"};
}

ClaimSummary summarize(std::span<const Classification> claims) {
    if (claims.size() > std::numeric_limits<std::uint32_t>::max())
        throw std::length_error("Too many claims in one turn");
    ClaimSummary result;
    for (const auto& claim : claims) {
        result.verified += claim.tier == Tier::VerifiedBySolver;
        result.cited += claim.tier == Tier::CitedDatasheet;
        result.unverified += claim.tier == Tier::UnverifiedEstimate;
        result.unknown += claim.tier == Tier::Unknown;
        result.downgraded += claim.spoofed_claim_downgraded;
        result.stale += claim.stale;
    }
    return result;
}

namespace {

constexpr std::array backends{"CPU", "CUDA", "ROCM", "METAL", "VULKAN"};
constexpr std::array decisions{"Pending", "Approved", "Rejected", "RolledBack"};

template<class Enum, class Names>
Enum parse_name(const Names& names, const std::string& name) {
    const auto it = std::ranges::find(names, name);
    if (it == names.end()) throw std::invalid_argument("Unknown ledger token");
    return static_cast<Enum>(it - names.begin());
}

// Metadata is single-line UTF-8. With control bytes excluded, std::quoted
// escapes exactly the two remaining special JSON string characters.
bool valid_text(std::string_view text) {
    for (std::size_t i = 0; i < text.size();) {
        const auto first = static_cast<unsigned char>(text[i++]);
        if (first < 32 || first == 127) return false;
        if (first < 128) continue;
        const int count = first < 0xe0 ? 1 : first < 0xf0 ? 2 : 3;
        if (first < 0xc2 || first > 0xf4 || text.size() - i < static_cast<std::size_t>(count)) return false;
        std::uint32_t cp = first & (0x3f >> count);
        for (int j = 0; j < count; ++j) {
            const auto next = static_cast<unsigned char>(text[i++]);
            if ((next & 0xc0) != 0x80) return false;
            cp = (cp << 6) | (next & 63);
        }
        if ((count == 2 && cp < 0x800) || (count == 3 && cp < 0x10000) ||
            (cp >= 0xd800 && cp <= 0xdfff) || cp > 0x10ffff) return false;
    }
    return true;
}

std::ostringstream stream() {
    std::ostringstream out;
    out.imbue(std::locale::classic());
    out << std::boolalpha;
    return out;
}

struct Totals {
    std::uint64_t verified = 0, cited = 0, unverified = 0, unknown = 0;
    std::uint64_t downgraded = 0, stale = 0, stale_entries = 0;

    void add(const ClaimSummary& s) {
        verified += s.verified;
        cited += s.cited;
        unverified += s.unverified;
        unknown += s.unknown;
        downgraded += s.downgraded;
        stale += s.stale;
        stale_entries += s.stale != 0;
    }
};

void write_counts(std::ostream& out, const auto& s) {
    out << R"("verified":)" << s.verified << R"(,"cited":)" << s.cited
        << R"(,"unverified":)" << s.unverified << R"(,"unknown":)" << s.unknown
        << R"(,"downgraded":)" << s.downgraded << R"(,"stale":)" << s.stale;
}

std::string payload(const ReviewTurn& turn, const Checkpoint& prev) {
    const auto& r = turn.runtime;
    const auto& s = turn.claim_provenance_summary;
    const auto count = std::uint64_t{s.verified} + s.cited + s.unverified + s.unknown;
    if (!digest(r.board_sha256) || !digest(r.model_pack_sha256) || !digest(turn.prompt_sha256) ||
        !present(r.model_pack_id) || !valid_text(r.model_pack_id) || !valid_text(turn.reviewer) ||
        !present(turn.verifier_outcome) || !valid_text(turn.verifier_outcome) ||
        (turn.reviewer_decision != Decision::Pending && !present(turn.reviewer)) ||
        count > std::numeric_limits<std::uint32_t>::max() || s.stale > s.unknown || s.downgraded > count)
        throw std::invalid_argument("Invalid review turn");

    auto out = stream();
    out << R"({"entry_index":)" << prev.entry_count + 1 << R"(,"prev_entry_sha256":)" << std::quoted(prev.head_sha256)
        << R"(,"board_sha256":)" << std::quoted(r.board_sha256) << R"(,"model_pack_id":)" << std::quoted(r.model_pack_id)
        << R"(,"model_pack_sha256":)" << std::quoted(r.model_pack_sha256)
        << R"(,"backend":)" << std::quoted(backends.at(static_cast<std::size_t>(r.backend)))
        << R"(,"network_sockets_blocked":)" << r.network_sockets_blocked
        << R"(,"external_api_calls":)" << r.external_api_calls << R"(,"release_approved":)" << r.release_approved
        << R"(,"prompt_sha256":)" << std::quoted(turn.prompt_sha256) << R"(,"claim_provenance_summary":{)";
    write_counts(out, s);
    out << R"(},"patch_applied":)" << turn.patch_applied << R"(,"verifier_outcome":)" << std::quoted(turn.verifier_outcome)
        << R"(,"reviewer_decision":)" << std::quoted(decisions.at(static_cast<std::size_t>(turn.reviewer_decision)))
        << R"(,"reviewer":)" << std::quoted(turn.reviewer) << '}';
    return out.str();
}

std::uint32_t number(const detail::JsonValue& field) {
    if (!field.is_int || field.int_val < 0 || field.int_val > std::numeric_limits<std::uint32_t>::max())
        throw std::invalid_argument("Invalid ledger count");
    return static_cast<std::uint32_t>(field.int_val);
}

// Read only turn data. Replay regenerates every index, link and digest and
// requires byte equality, rejecting extra keys, wrong types and whitespace.
ReviewTurn parse_turn(std::string_view line) {
    detail::JsonValue root;
    std::string error;
    if (!detail::StrictJsonParser(line).parse(root, error)) throw std::invalid_argument(error);
    const auto& obj = root.obj_val;
    const auto& s = obj.at("claim_provenance_summary").obj_val;
    return {{obj.at("model_pack_id").str_val, obj.at("model_pack_sha256").str_val,
             obj.at("board_sha256").str_val, parse_name<Backend>(backends, obj.at("backend").str_val),
             obj.at("network_sockets_blocked").bool_val, number(obj.at("external_api_calls")),
             obj.at("release_approved").bool_val},
            obj.at("prompt_sha256").str_val,
            {number(s.at("verified")), number(s.at("cited")), number(s.at("unverified")),
             number(s.at("unknown")), number(s.at("downgraded")), number(s.at("stale"))},
            obj.at("patch_applied").bool_val, obj.at("verifier_outcome").str_val,
            parse_name<Decision>(decisions, obj.at("reviewer_decision").str_val), obj.at("reviewer").str_val};
}

std::string read_file(const std::filesystem::path& path) {
    std::ifstream in;
    in.exceptions(std::ios::badbit | std::ios::failbit);
    in.open(path, std::ios::binary | std::ios::ate);
    std::string bytes(static_cast<std::size_t>(in.tellg()), '\0');
    in.seekg(0);
    in.read(bytes.data(), static_cast<std::streamsize>(bytes.size()));
    return bytes;
}

std::string html_text(std::string_view text) {
    std::string result;
    for (char c : text) {
        if (c == '&') result += "&amp;";
        else if (c == '<') result += "&lt;";
        else if (c == '>') result += "&gt;";
        else result += c;
    }
    return result;
}

}  // namespace

Checkpoint ReviewLedger::checkpoint() const {
    return {entries_.size(), entries_.empty() ? std::string(64, '0') : entries_.back().hash};
}

void ReviewLedger::append(const ReviewTurn& turn) {
    // Hash the canonical object before adding entry_sha256 and the LF.
    auto line = payload(turn, checkpoint());
    auto hash = input_sha256(line);
    line.pop_back();
    line += R"(,"entry_sha256":")" + hash + "\"}\n";
    entries_.push_back({turn, std::move(line), std::move(hash)});
}

Verification verify_ledger_chain(std::string_view jsonl, const Checkpoint& expected, ReviewLedger* replay) {
    ReviewLedger candidate;
    while (!jsonl.empty()) {
        const auto index = candidate.entries_.size() + 1;
        const auto end = jsonl.find('\n');
        if (end == jsonl.npos || index > expected.entry_count) return {false, index};
        try {
            candidate.append(parse_turn(jsonl.substr(0, end)));
        } catch (const std::logic_error&) {
            return {false, index};
        }
        if (candidate.entries_.back().line != jsonl.substr(0, end + 1)) return {false, index};
        jsonl.remove_prefix(end + 1);
    }
    const auto actual = candidate.checkpoint();
    if (actual.entry_count < expected.entry_count) return {false, actual.entry_count + 1};
    if (actual.head_sha256 != expected.head_sha256) return {false, actual.entry_count};
    if (replay) *replay = std::move(candidate);
    return {true, 0};
}

std::string ReviewLedger::jsonl() const {
    std::string bytes;
    for (const auto& entry : entries_) bytes += entry.line;
    return bytes;
}

void ReviewLedger::save(const std::filesystem::path& path) const {
    const auto bytes = jsonl();
    const auto prior = std::filesystem::exists(path) ? read_file(path) : std::string{};
    if (!bytes.starts_with(prior) || (!prior.empty() && prior.back() != '\n'))
        throw std::runtime_error("Refusing to overwrite a divergent review ledger");
    std::ofstream out;
    out.exceptions(std::ios::badbit | std::ios::failbit);
    out.open(path, std::ios::binary | std::ios::app);
    out.write(bytes.data() + prior.size(), static_cast<std::streamsize>(bytes.size() - prior.size()));
    out.close();
}

Verification ReviewLedger::load(const std::filesystem::path& path, const Checkpoint& expected) {
    return verify_ledger_chain(read_file(path), expected, this);
}

std::string ReviewLedger::json() const {
    auto out = stream();
    out << R"({"schema_version":1,"entries":[)";
    Totals totals;
    for (const auto& entry : entries_) {
        if (&entry != &entries_.front()) out << ',';
        out << std::string_view(entry.line).substr(0, entry.line.size() - 1);
        totals.add(entry.turn.claim_provenance_summary);
    }
    out << R"(],"summary":{)";
    write_counts(out, totals);
    out << R"(,"stale_entries":)" << totals.stale_entries << "}}\n";
    return out.str();
}

std::string ReviewLedger::html() const {
    auto out = stream();
    out << R"(<!doctype html><html lang="en"><meta charset="utf-8"><title>AI review ledger</title>
<style>body{font:1rem/1.5 system-ui;color:#172637;background:white;margin:2rem}
table{border-collapse:collapse;width:100%}th,td{border:1px solid #687684;padding:.5rem;text-align:left}
code{overflow-wrap:anywhere}caption,h1{font-weight:bold;text-align:left}</style>
<h1>AI review ledger</h1><p>Schema 1</p>)";
    Totals totals;
    for (const auto& entry : entries_) totals.add(entry.turn.claim_provenance_summary);
    out << "<p>Verified " << totals.verified << " · Cited " << totals.cited << " · Unverified " << totals.unverified
        << " · Unknown " << totals.unknown << " · Downgraded " << totals.downgraded
        << " · Stale entries " << totals.stale_entries << "</p>"
        << "<table><caption>Human approval history</caption><thead><tr>"
           "<th>Entry</th><th>Model and isolation</th><th>Claims</th><th>Patch applied</th>"
           "<th>Verifier</th><th>Reviewer</th><th>Decision</th></tr></thead><tbody>";
    std::size_t index = 0;
    for (const auto& entry : entries_) {
        const auto& turn = entry.turn;
        const auto& r = turn.runtime;
        const auto& s = turn.claim_provenance_summary;
        ++index;
        out << "<tr><th scope=\"row\">" << index << "</th><td>" << html_text(r.model_pack_id)
            << " (" << backends.at(static_cast<std::size_t>(r.backend)) << ")<br>" << r.badge().label
            << "<br>Release approved " << r.release_approved << "</td><td>Verified " << s.verified
            << ", cited " << s.cited << ", unverified " << s.unverified << ", unknown " << s.unknown
            << ", downgraded " << s.downgraded << ", stale " << s.stale << "</td><td>" << turn.patch_applied
            << "</td><td>" << html_text(turn.verifier_outcome) << "</td><td>" << html_text(turn.reviewer)
            << "</td><td>" << decisions.at(static_cast<std::size_t>(turn.reviewer_decision))
            << "</td></tr><tr><td colspan=\"7\"><details><summary>Entry " << index
            << " · Evidence and SHA-256 links</summary><code>" << html_text(entry.line)
            << "</code></details></td></tr>";
    }
    out << "</tbody></table></html>\n";
    return out.str();
}

}  // namespace kr::ai_provenance
