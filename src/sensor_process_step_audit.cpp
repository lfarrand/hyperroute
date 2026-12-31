// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#include "kr/sensor_process_step_audit.hpp"

#include <algorithm>
#include <set>
#include <stdexcept>
#include <utility>

namespace kr {
namespace {

using Decision = SensorDecision;
using Rating = SensorSealRating;
using Seals = std::map<SensorSealKind, SensorSeal>;

struct Port {
    SensorPackage part;
    Seals seals;
    const SensorProcessRules::mapped_type* rules = nullptr;
};

bool blank(const std::string& value) {
    return value.find_first_not_of(" \t\r\n") == std::string::npos;
}

Port bind_port(const AssemblyPart& part, const std::map<std::string, SensorQualification>& qualifications,
               const SensorProcessRules& rules) {
    Port port;
    auto& key = port.part;
    key.part_number = part.mpn;
    key.package = part.package;
    const auto qualification = qualifications.find(part.reference);
    if (qualification == qualifications.end()) return port;
    key.part_family = qualification->second.part_family;
    key.package_revision = qualification->second.package_revision;
    if (blank(key.part_family) || blank(key.part_number) || blank(key.package) || blank(key.package_revision))
        return port;
    const auto match = rules.find(key);
    if (match != rules.end() && !match->second.empty()) port.rules = &match->second;
    return port;
}

void change_seal(Seals& seals, const SensorSealChange& change) {
    if (change.apply) {
        if (!seals.emplace(change.kind, *change.apply).second)
            throw std::invalid_argument("Remove the old seal before you apply a new seal");
    } else if (!seals.erase(change.kind)) {
        throw std::invalid_argument("Cannot remove an absent seal");
    }
}

bool coating(SensorProcess process) {
    using enum SensorProcess;
    return process == Acrylic || process == Silicone || process == Urethane ||
           process == Parylene || process == SolventCarrier;
}

Decision assess(const SensorProcessCheck& check, bool qualified) {
    if (!qualified) return Decision::Incomplete;
    for (const auto& [kind, seal] : check.seals) {
        if (seal.rating == Rating::Unproved || blank(seal.proof_id) ||
            (kind == SensorSealKind::CoatingCover && seal.rating != Rating::CoatingOnly))
            return Decision::Incomplete;
    }
    if (!check.process) return Decision::Allowed;
    if (check.clauses.empty()) return Decision::Incomplete;

    const auto& rule = check.clauses.front();
    for (const auto& source : check.clauses) {
        if (blank(source.document_id) || blank(source.clause) ||
            source.decision != rule.decision || source.required != rule.required)
            return Decision::Incomplete;
    }
    if (rule.decision != Decision::Conditional)
        return rule.required ? Decision::Incomplete : rule.decision;

    if (!rule.required || rule.required == Rating::Unproved) return Decision::Incomplete;
    if (rule.required == Rating::CoatingOnly && !coating(*check.process)) return Decision::Forbidden;
    for (const auto& [kind, seal] : check.seals) {
        if (seal.rating == rule.required) return Decision::Conditional;
    }
    return Decision::Forbidden;
}

SensorProcessCheck check_port(const std::string& id, const std::string& ref, const Port& port,
                              std::optional<SensorProcess> process) {
    SensorProcessCheck check{id, ref, port.part, port.seals, process, Decision::Incomplete, {}};
    if (port.rules && process) {
        const auto found = port.rules->find(*process);
        if (found != port.rules->end()) {
            check.clauses = found->second;
            std::sort(check.clauses.begin(), check.clauses.end());
        }
    }
    check.decision = assess(check, port.rules != nullptr);
    return check;
}

std::vector<SensorProcess> exposures(const SensorExposure& exposure) {
    auto processes = exposure.processes;
    if (exposure.msl_bake_requested &&
        std::find(processes.begin(), processes.end(), SensorProcess::PresolderBake) == processes.end())
        processes.push_back(SensorProcess::PresolderBake);
    if (processes.empty()) throw std::invalid_argument("Missing sensor process");
    return processes;
}

}  // namespace

SensorProcessReport audit_sensor_process_steps(
    const AssemblyVariantReport& assembly,
    const std::map<std::string, SensorQualification>& qualifications,
    const SensorProcessRules& rules,
    const std::vector<SensorProcessStep>& traveller) {
    SensorProcessReport report;
    report.board_sha256 = assembly.board_sha256;
    report.variant = assembly.variant;
    report.revision = assembly.revision;
    std::map<std::string, Port> fitted;
    std::set<std::string> references;
    for (const auto& part : assembly.parts) {
        if (blank(part.reference) || !references.insert(part.reference).second)
            throw std::invalid_argument("Missing or duplicate assembly reference");
        if (part.dnp) {
            report.unfitted.push_back(part.reference);
            continue;
        }
        fitted.emplace(part.reference, bind_port(part, qualifications, rules));
    }
    std::sort(report.unfitted.begin(), report.unfitted.end());

    std::set<std::string> ids;
    for (const auto& step : traveller) {
        if (blank(step.id) || !ids.insert(step.id).second)
            throw std::invalid_argument("Missing or duplicate traveller step ID");
        const auto* change = std::get_if<SensorSealChange>(&step.action);
        if (change && !references.contains(change->reference))
            throw std::invalid_argument("Unknown seal reference");
        std::vector<SensorProcess> processes;
        if (!change) processes = exposures(std::get<SensorExposure>(step.action));

        bool allowed = true;
        for (auto& [ref, port] : fitted) {
            if (change && change->reference == ref) change_seal(port.seals, *change);
            auto record = [&](std::optional<SensorProcess> process) {
                auto check = check_port(step.id, ref, port, process);
                if (check.decision != Decision::Allowed && check.decision != Decision::Conditional) {
                    allowed = false;
                    report.first_conflict.try_emplace(ref, report.checks.size());
                }
                report.checks.push_back(std::move(check));
            };
            if (change) record(std::nullopt);
            for (const auto process : processes) record(process);
        }
        if (allowed) report.allowed_steps.push_back(step);
    }
    return report;
}

}  // namespace kr
