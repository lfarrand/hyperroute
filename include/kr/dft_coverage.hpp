// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#pragma once

#include <filesystem>
#include <optional>

#include "kr/test_access_audit.hpp"

namespace kr {

struct ScanPin {
    bool control = false;
    bool observe = false;
};

struct BoundaryScanModel {
    std::string entity;
    std::map<std::string, ScanPin> pins;
};

// A single entity and package. Reject ambiguous bindings and incomplete data.
BoundaryScanModel read_bsdl(std::string_view text);

struct FaultResult {
    std::string revision;
    std::string evidence_id;
    bool detected = false;
};

struct FaultCheck {
    std::string method, stimulus, observation, limit;
    std::optional<FaultResult> result;
    std::string status;  // Set by the audit. Only "detected" earns credit.
};

struct AssemblyFault {
    std::string ref, net, fault;
    std::vector<FaultCheck> checks;
    bool covered = false;
};

struct DftPlan {
    std::string revision;
    std::map<std::string, std::filesystem::path> bsdl;
    std::map<std::string, TestFixtureProfile> fixtures;
    HeightPlan heights;
    std::set<std::string> do_not_probe;
    std::vector<AssemblyFault> faults;
};

DftPlan parse_dft_plan(std::string_view text, const std::filesystem::path& directory);

struct ScanEndpoint {
    std::string ref, pin, net;
    ScanPin access;
};

struct DftCoverageReport {
    std::string revision;
    std::map<std::string, TestAccessReport> fixtures;
    std::map<std::string, std::string> entities;
    std::vector<std::string> unknown_bsdl;
    std::vector<ScanEndpoint> endpoints;
    std::vector<AssemblyFault> faults;
    std::size_t covered = 0;
    std::vector<std::string> uncovered_nets;
};

DftCoverageReport audit_dft_coverage(const KiCadPcb& pcb, const DftPlan& plan);
std::string format_dft_coverage_json(const DftCoverageReport& report);

}  // namespace kr
