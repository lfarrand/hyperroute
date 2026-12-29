// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#pragma once

#include "kr/assembly_stock.hpp"

#include <compare>
#include <map>
#include <optional>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace kr {

// Results of an evidence screen only. A REACH exceedance calls for disclosure review.
enum class ComplianceStatus { Pass, Unassessed, NonCompliant };
enum class SupplyRisk { Low, SingleSource, NRND, LTB, EOL, Unknown };

struct SubstanceCheck {
    std::string scope, cas;  // Homogeneous material for RoHS, article for REACH.
    double ppm = 0, limit_ppm = 0;
    std::string exemption, application, valid_from, valid_until;
    ComplianceStatus status = ComplianceStatus::Unassessed;
    std::string reason;
    auto operator<=>(const SubstanceCheck&) const = default;
};

struct ComplianceEvidence {
    std::string standard, sha256, issuer, issued, retrieved, expires;
    bool signed_declaration = false;
    ComplianceStatus status = ComplianceStatus::Unassessed;
    std::string reason;
    std::vector<SubstanceCheck> substances;
    std::map<std::string, std::string> minerals;
    std::string lifecycle;
    std::optional<bool> single_source;
    bool operator==(const ComplianceEvidence&) const = default;
};

struct ComplianceCheck {
    ComplianceStatus status = ComplianceStatus::Unassessed;
    std::string reason = "missing declaration";
    std::vector<ComplianceEvidence> documents;
    bool operator==(const ComplianceCheck&) const = default;
};

struct PartCompliance {
    VariantCostPart part;
    std::string revision, jurisdiction, as_of;
    ComplianceCheck rohs, reach, minerals, lifecycle;
    SupplyRisk risk = SupplyRisk::Unknown;
    ComplianceStatus environmental_status = ComplianceStatus::Unassessed;
    ComplianceStatus status = ComplianceStatus::Unassessed;
    bool operator==(const PartCompliance&) const = default;
};

struct FittedCompliance {
    std::string reference, object_id;
    PartCompliance assessment;
    bool operator==(const FittedCompliance&) const = default;
};

struct ComplianceReport {
    std::string variant, revision, jurisdiction, as_of;
    std::vector<FittedCompliance> fitted;
    ComplianceStatus status = ComplianceStatus::Unassessed;
    bool operator==(const ComplianceReport&) const = default;
};

class ComplianceAuditor {
public:
    // ISO calendar dates, inclusive. No implicit clock or external lookups.
    ComplianceAuditor(std::string as_of, std::string jurisdiction);

    // One normalized XML or JSON declaration. Malformed input throws invalid_argument
    // before insertion. Signed is an upstream attestation, not signature verification.
    void ingest(std::string_view bytes);
    PartCompliance assess(const VariantCostPart& part, const std::string& revision) const;
    ComplianceReport audit(const AssemblyVariantReport& assembly) const;

private:
    std::string as_of_, jurisdiction_;
    using Key = std::pair<VariantCostPart, std::string>;
    std::map<Key, std::map<std::string, std::vector<ComplianceEvidence>>> documents_;
};

struct AlternateParameters {
    VariantCostPart part;
    std::string footprint, value, dielectric;
    AssemblyPinMap pins;
    // Use guaranteed ratings after derating across the operating range.
    std::optional<double> voltage_v, current_a, power_w, temperature_min_c, temperature_max_c;
    std::optional<double> tolerance_pct, esr_ohm;
    // Set on the requirements only when both ESR and dielectric are inapplicable.
    bool omit_capacitor_checks = false;
};

struct AlternateComparison {
    PartCompliance candidate;
    std::map<std::string, bool> passed;
    bool equivalent = false;
    bool operator==(const AlternateComparison&) const = default;
};

class AlternateEquivalenceChecker {
public:
    static AlternateComparison check(const AlternateParameters& required,
                                     const AlternateParameters& alternate,
                                     const ComplianceAuditor& auditor,
                                     const std::string& revision);
};

}  // namespace kr
