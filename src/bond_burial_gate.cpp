// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2027 Lee Farrand
#include "kr/bond_burial_gate.hpp"

#include <algorithm>
#include <cstdint>
#include <future>
#include <iomanip>
#include <locale>
#include <sstream>
#include <stdexcept>
#include <string_view>
#include <utility>

namespace kr::burial {
namespace {

const char* name(Fault fault) {
    switch (fault) {
        case Fault::unspecified: break;
        case Fault::void_: return "void";
        case Fault::delamination: return "delamination";
        case Fault::crack: return "crack";
        case Fault::open: return "open";
        case Fault::short_: return "short";
    }
    throw std::invalid_argument("unknown burial fault");
}

const char* name(Method method) {
    switch (method) {
        case Method::unspecified: return "";
        case Method::optical: return "optical";
        case Method::acoustic: return "acoustic";
        case Method::xray: return "xray";
        case Method::continuity: return "continuity";
    }
    throw std::invalid_argument("unknown inspection method");
}

bool electrical(Fault fault) {
    return fault == Fault::open || fault == Fault::short_;
}

bool valid_id(std::string_view id) {
    return id.find_first_not_of(' ') != id.npos &&
           std::all_of(id.begin(), id.end(), [](unsigned char c) { return c >= 32 && c <= 126; });
}

void validate(const Plan& plan) {
    if (plan.stages.empty() || !plan.stages.back().bond_after || plan.targets.empty())
        throw std::invalid_argument("expected targets and a final irreversible bond");
    std::set<std::string> stages, targets;
    for (const auto& stage : plan.stages)
        if (!valid_id(stage.id) || !stages.insert(stage.id).second)
            throw std::invalid_argument("invalid or duplicate stage");
    for (const auto& t : plan.targets) {
        name(t.fault);
        if (!valid_id(t.id) || !valid_id(t.interface_id) || !targets.insert(t.id).second ||
            t.onset_stage > t.through_stage || t.through_stage >= plan.stages.size())
            throw std::invalid_argument("invalid burial target or interval");
        for (const auto& [stage, tests] : t.opportunities) {
            if (stage >= plan.stages.size()) throw std::invalid_argument("unknown inspection stage");
            for (const auto& test : tests)
                if (!test.calibration.empty() && !valid_id(test.calibration))
                    throw std::invalid_argument("invalid calibration ID");
        }
    }
}

// The layer loss includes the full signal path for this instrument. Subtract
// from the remaining margin to avoid overflowing even on a deep stack.
std::string imaging_limit(const Target& t, const Access& a, const Envelope& e) {
    if (e.max_depth_um < 0 || e.min_aperture_um <= 0 || e.min_feature_um <= 0 ||
        !e.reference_snr_mdb || !e.min_snr_mdb || *e.reference_snr_mdb < *e.min_snr_mdb)
        return "invalid_calibration";
    if (t.feature_um < e.min_feature_um) return "feature_below_limit";
    if (!a.aperture_um) return "missing_aperture";
    if (*a.aperture_um < e.min_aperture_um) return "aperture_below_limit";
    if (!a.overburden) return "missing_overburden";
    int remaining = e.max_depth_um;
    std::int64_t margin = static_cast<std::int64_t>(*e.reference_snr_mdb) - *e.min_snr_mdb;
    for (const auto& layer : *a.overburden) {
        if (!layer.thickness_um || *layer.thickness_um <= 0) return "missing_thickness";
        if (*layer.thickness_um > remaining) return "depth_exceeded";
        remaining -= *layer.thickness_um;
        const auto curve = e.loss_mdb.find(layer.material);
        if (!valid_id(layer.material) || curve == e.loss_mdb.end() || curve->second.empty())
            return "missing_attenuation";
        int previous = 0;
        for (const auto& [depth, loss] : curve->second) {
            if (depth < 0 || loss < previous) return "invalid_attenuation";
            previous = loss;
        }
        const auto bin = curve->second.lower_bound(*layer.thickness_um);
        if (bin == curve->second.end()) return "attenuation_out_of_range";
        margin -= bin->second;
        if (margin < 0) return "snr_below_limit";
    }
    return {};
}

std::string limitation(const Target& t, const Stage& stage, const Test& test, const Calibration& c) {
    if (c.method == Method::unspecified || c.fault == Fault::unspecified) return "missing_calibration";
    if (electrical(t.fault) != (c.method == Method::continuity)) return "wrong_modality";
    if (c.fault != t.fault) return "wrong_fault";
    const auto found = stage.interfaces.find(t.interface_id);
    if (found == stage.interfaces.end()) return "missing_access";
    const auto& access = found->second;
    if (electrical(t.fault)) {
        if (!valid_id(t.pad) || t.pad != test.pad || !access.reachable_pads.contains(t.pad))
            return "pad_inaccessible";
        return {};
    }
    if (!c.imaging) return "missing_envelope";
    return imaging_limit(t, access, *c.imaging);
}

void observe(const Plan& plan, const Target& t, std::size_t i, Finding& f) {
    const auto tests = t.opportunities.find(i);
    if (tests == t.opportunities.end() || tests->second.empty()) {
        f.attempts.push_back({i, {}, {}, "no_test"});
        return;
    }
    for (const auto& test : tests->second) {
        const auto c = plan.calibrations.find(test.calibration);
        if (test.calibration.empty() || c == plan.calibrations.end()) {
            f.attempts.push_back({i, test.calibration, {}, "missing_calibration"});
            continue;
        }
        auto reason = limitation(t, plan.stages[i], test, c->second);
        if (reason.empty()) {
            f.last_access = i;
            if (test.scheduled) f.last_observation = i;
            reason = test.scheduled ? "observed" : "not_scheduled";
        }
        f.attempts.push_back({i, test.calibration, name(c->second.method), reason});
    }
}

// Snapshot each prefix before advancing to the next bond. An interval that
// ends between bonds is checked at the first bond after it closes.
std::vector<Finding> trace(const Plan& plan, const Target& t) {
    Finding f{t.id, t.interface_id, t.fault, t.onset_stage, t.onset_stage, {}, {}, {}};
    std::vector<Finding> rows;
    for (auto i = t.onset_stage; i < plan.stages.size(); ++i) {
        if (i <= t.through_stage) {
            f.through_stage = i;
            observe(plan, t, i, f);
        }
        if (!plan.stages[i].bond_after) continue;
        rows.push_back(f);
        if (i >= t.through_stage) break;
    }
    return rows;
}

}  // namespace

bool Bond::blocked() const {
    return structural.covered != structural.required || electrical.covered != electrical.required;
}

bool Report::blocked() const {
    return std::any_of(bonds.begin(), bonds.end(), [](const Bond& b) { return b.blocked(); });
}

Report audit_bond_burial(const Plan& plan, std::size_t threads) {
    validate(plan);
    Report report;
    for (std::size_t i = 0; i < plan.stages.size(); ++i)
        if (plan.stages[i].bond_after) report.bonds.push_back({i, plan.stages[i].id, {}, {}, {}});

    std::vector<std::vector<Finding>> rows(plan.targets.size());
    const auto workers = std::clamp<std::size_t>(threads, 1, rows.size());
    auto run = [&](std::size_t worker) {
        for (auto i = worker; i < rows.size(); i += workers) rows[i] = trace(plan, plan.targets[i]);
    };
    std::vector<std::future<void>> jobs;
    for (std::size_t i = 1; i < workers; ++i) jobs.push_back(std::async(std::launch::async, run, i));
    run(0);
    for (auto& job : jobs) job.get();

    // Merge in input order, independent of worker completion order.
    for (auto& target : rows) {
        auto bond = std::lower_bound(report.bonds.begin(), report.bonds.end(), target.front().onset_stage,
                                     [](const Bond& b, std::size_t stage) { return b.stage < stage; });
        for (auto& f : target) {
            auto& counts = electrical(f.fault) ? bond->electrical : bond->structural;
            ++counts.required;
            if (f.last_observation) ++counts.covered;
            bond->findings.push_back(std::move(f));
            ++bond;
        }
    }
    return report;
}

std::string Report::json() const {
    std::ostringstream out;
    out.imbue(std::locale::classic());
    auto counts = [&](Coverage c) {
        out << R"({"covered":)" << c.covered << R"(,"required":)" << c.required << '}';
    };
    auto index = [&](std::optional<std::size_t> i) { out << (i ? std::to_string(*i) : "null"); };
    out << std::boolalpha << R"({"blocked":)" << blocked() << R"(,"bonds":[)";
    for (const auto& b : bonds) {
        if (&b != &bonds.front()) out << ',';
        out << R"({"stage":)" << b.stage << R"(,"id":)" << std::quoted(b.id)
            << R"(,"blocked":)" << b.blocked() << R"(,"structural":)";
        counts(b.structural);
        out << R"(,"electrical":)";
        counts(b.electrical);
        out << R"(,"findings":[)";
        for (const auto& f : b.findings) {
            if (&f != &b.findings.front()) out << ',';
            out << R"({"target":)" << std::quoted(f.target) << R"(,"interface":)" << std::quoted(f.interface_id)
                << R"(,"fault":")" << name(f.fault) << R"(","onset_stage":)" << f.onset_stage
                << R"(,"through_stage":)" << f.through_stage << R"(,"last_access":)";
            index(f.last_access);
            out << R"(,"last_observation":)";
            index(f.last_observation);
            out << R"(,"attempts":[)";
            for (const auto& a : f.attempts) {
                if (&a != &f.attempts.front()) out << ',';
                out << R"({"stage":)" << a.stage << R"(,"calibration":)" << std::quoted(a.calibration)
                    << R"(,"method":)" << std::quoted(a.method) << R"(,"status":)" << std::quoted(a.status) << '}';
            }
            out << "]}";
        }
        out << "]}";
    }
    out << "]}";
    return out.str();
}

}  // namespace kr::burial
