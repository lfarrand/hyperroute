// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#pragma once

#include <array>
#include <compare>
#include <cstdint>
#include <map>
#include <set>
#include <string>
#include <string_view>
#include <vector>

namespace kr {

// RFC 8032 pure Ed25519. Messages are raw bytes, keys and signatures lowercase hex.
// Provision seeds outside the ledger. It stores only detached signatures and public keys.
using EcoSeed = std::array<std::uint8_t, 32>;
std::string eco_public_key(const EcoSeed&);
std::string eco_sign(const EcoSeed&, std::string_view message);
bool eco_verify(std::string_view public_key, std::string_view message, std::string_view signature);

enum class EcoRole { ElectricalLead, MechanicalLead, ManufacturingQA, ComplianceOfficer };

struct EcoSigner {
    std::string public_key;
    std::set<EcoRole> roles;
};

using EcoTrust = std::map<std::string, EcoSigner>;

struct EcoChangeItem {
    std::string kind, target, before, after;
    auto operator<=>(const EcoChangeItem&) const = default;
};

struct EcoProposal {
    std::string eco_id, baseline_snapshot_sha256, candidate_snapshot_sha256, variant_id;
    std::vector<EcoChangeItem> change_items;
    std::set<EcoRole> required_roles;
    bool distinct_signers_required = true;
    std::map<std::string, std::string> file_sha256{}; // library, schematic, rules, etc.
};

class EcoApprovalLedger {
  public:
    EcoApprovalLedger(EcoProposal, EcoTrust);
    // Changes advance the generation even when reverting to a previously signed proposal.
    void edit(EcoProposal);
    std::string payload(EcoRole, const std::string& signer) const;
    bool approve(EcoRole, const std::string& signer, const std::string& signature);
    bool approved() const;
    std::string audit_json() const;

  private:
    struct Entry {
        EcoRole role;
        std::string signer, signature;
        std::size_t generation;
    };

    EcoTrust trust_;
    std::vector<std::string> revisions_;
    std::set<EcoRole> required_;
    bool distinct_ = true;
    std::vector<Entry> history_;
};

struct ReqIfRequirement {
    std::string id, text, revision, limit, unit;
    std::set<std::string> variants{}, targets{}, checks{}; // empty variants means all
    std::string sha256{};                                  // includes definitions, linked objects and links
};

enum class ReqIfVerdict { Pass, Fail, Waived };

struct ReqIfEvidence {
    std::string requirement, variant, check, revision, requirement_sha256;
    std::string board_sha256, schematic_sha256, report_id, report_sha256;
    std::int64_t timestamp = 0; // UTC Unix seconds
    ReqIfVerdict verdict = ReqIfVerdict::Pass;
    std::string rationale{}, signer{}, signature{};
    std::int64_t expiry = 0;
    std::string waiver_payload() const;
};

struct ReqIfBuild {
    std::string board_sha256, schematic_sha256;
    std::set<std::string> targets;
    std::map<std::string, std::string> report_sha256; // computed afresh from available files
};

struct ReqIfCoverage {
    struct Row {
        std::string variant, requirement, status;
        std::vector<std::string> issues;
        std::set<std::string> targets;
        std::map<std::string, ReqIfEvidence> reports; // keyed by check
    };

    std::vector<Row> rows;
    std::set<std::string> variants, orphan_requirements, orphan_waivers;
    bool complete() const;
    std::string json() const;
};

// Immutable ReqIF 1.2 exchange. Import never establishes verification.
// Design and Check objects use LONG-NAME for their build target or check key.
// Every other object is a requirement. Links may be in either direction.
class ReqIfTraceabilityEngine {
  public:
    static ReqIfTraceabilityEngine create(std::vector<ReqIfRequirement>, std::string_view creation_time);
    static ReqIfTraceabilityEngine parse(std::string_view xml);
    // Read scalar verification attributes in document order. This does not establish trust.
    using Attributes = std::map<std::string, std::string>;
    static std::vector<Attributes> verification_values(std::string_view xml);

    const std::string& xml() const { return xml_; }

    const auto& requirements() const { return requirements_; }

    std::set<std::string> linked_requirements(std::string_view target_or_check) const;
    ReqIfCoverage coverage(const std::map<std::string, ReqIfBuild>& builds,
                           const std::vector<ReqIfEvidence>& evidence, std::int64_t now,
                           const EcoTrust& waiver_trust = {}) const;

  private:
    std::string xml_;
    std::map<std::string, ReqIfRequirement> requirements_;
    std::map<std::string, std::set<std::string>> missing_;
};

} // namespace kr
