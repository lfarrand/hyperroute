// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#pragma once

#include <cstdint>
#include <filesystem>
#include <limits>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <vector>

namespace kr::ai_provenance {

enum class Tier { VerifiedBySolver, CitedDatasheet, UnverifiedEstimate, Unknown };

struct Badge {
    std::string_view label, icon, semantic_class;
};

struct SolverReading {
    std::string tool_call_id, solver, unit;
    double value = std::numeric_limits<double>::quiet_NaN();
};

struct Citation {
    std::string pdf_sha256, mpn, section;
    int page = 0;
    bool operator==(const Citation&) const = default;
};

struct Claim {
    // The exact quantity and target for a measurement, or the full cited fact.
    std::string subject, board_sha256;
    Tier asserted = Tier::UnverifiedEstimate;
    std::optional<SolverReading> reading;
    std::optional<Citation> citation;
};

// Only the host supplies successful local calls, approved absolute tolerances,
// and facts extracted by the local PDF reader for a particular page and MPN.
struct SolverWitness {
    std::string subject, board_sha256;
    SolverReading result;
    double tolerance = std::numeric_limits<double>::quiet_NaN();
};

struct DatasheetWitness {
    std::string subject, board_sha256;
    Citation citation;
    std::string_view pdf_bytes;
};

struct Evidence {
    std::string_view board_sha256;
    std::span<const SolverWitness> calls;
    std::span<const DatasheetWitness> pages;
    std::span<const std::string> board_mpns;
    bool missing_required_input = false;
};

struct Classification {
    Tier tier = Tier::Unknown;
    bool stale = false;
    bool spoofed_claim_downgraded = false;
    Badge badge() const;
};

Classification classify_claim(const Claim& claim, const Evidence& evidence);

enum class Backend { CPU, CUDA, ROCM, METAL, VULKAN };

// Observations from the runtime supervisor for this turn. A release approval
// is independent of network isolation.
struct Attestation {
    std::string model_pack_id, model_pack_sha256, board_sha256;
    Backend backend = Backend::CPU;
    bool network_sockets_blocked = false;
    std::uint32_t external_api_calls = 0;
    bool release_approved = false;
    Badge badge() const;
};

struct ClaimSummary {
    std::uint32_t verified = 0, cited = 0, unverified = 0, unknown = 0;
    std::uint32_t downgraded = 0, stale = 0;
};

ClaimSummary summarize(std::span<const Classification> claims);

enum class Decision { Pending, Approved, Rejected, RolledBack };

struct ReviewTurn {
    Attestation runtime;
    std::string prompt_sha256;
    ClaimSummary claim_provenance_summary;
    bool patch_applied = false;
    std::string verifier_outcome;
    Decision reviewer_decision = Decision::Pending;
    std::string reviewer;
};

inline constexpr std::string_view ledger_filename = ".hyperroute-ai-ledger.jsonl";

// Keep this independently of the JSONL to detect suffix removal or a rewritten
// chain. Hash links alone cannot authenticate an untrusted replacement file.
struct Checkpoint {
    std::size_t entry_count = 0;
    std::string head_sha256;
};

struct Verification {
    bool valid = false;
    std::size_t entry_index = 0;  // One-based first failing position, zero on success.
};

class ReviewLedger {
public:
    // Reject malformed metadata before changing the chain.
    void append(const ReviewTurn& turn);
    // Zero-based access for offline evidence replay after chain verification.
    const ReviewTurn& turn(std::size_t index) const { return entries_.at(index).turn; }
    Checkpoint checkpoint() const;
    std::string jsonl() const;
    std::string json() const;
    std::string html() const;

    // Single writer. Only extend an exact prefix at a record boundary.
    // I/O errors throw. Failed verification leaves the current ledger intact.
    void save(const std::filesystem::path& path) const;
    Verification load(const std::filesystem::path& path, const Checkpoint& expected);

private:
    struct Entry {
        ReviewTurn turn;
        std::string line, hash;
    };
    std::vector<Entry> entries_;
    friend Verification verify_ledger_chain(std::string_view, const Checkpoint&, ReviewLedger*);
};

// Verify the original bytes including each LF. Optionally return the replay.
Verification verify_ledger_chain(std::string_view jsonl, const Checkpoint& expected,
                                 ReviewLedger* replay = nullptr);

}  // namespace kr::ai_provenance
