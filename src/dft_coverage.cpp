// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#include "kr/dft_coverage.hpp"

#include <algorithm>
#include <stdexcept>
#include <tuple>
#include <utility>

#include "height_plan.hpp"
#include "kr/dsn_reader.hpp"
#include "kr/kicad_pcb.hpp"
#include "test_fixture.hpp"

namespace kr {
namespace {

using Json = detail::JsonValue;
using Kind = Json::Kind;

bool present(const std::string& value) {
    return value.find_first_not_of(" \t\r\n") != value.npos && value.find('\0') == value.npos;
}

const Json& field(const Json& object, const char* name, Kind kind) {
    const auto it = object.obj_val.find(name);
    if (it == object.obj_val.end() || it->second.kind != kind)
        throw std::invalid_argument(std::string("Check the DFT field ") + name);
    return it->second;
}

FaultCheck read_check(const Json& row) {
    FaultCheck check;
    check.method = field(row, "method", Kind::String).str_val;
    check.stimulus = field(row, "stimulus", Kind::String).str_val;
    check.observation = field(row, "observation", Kind::String).str_val;
    check.limit = field(row, "limit", Kind::String).str_val;
    if (row.obj_val.contains("result")) {
        const auto& result = field(row, "result", Kind::Object);
        check.result = FaultResult{field(result, "revision", Kind::String).str_val,
                                   field(result, "evidence_id", Kind::String).str_val,
                                   field(result, "detected", Kind::Bool).bool_val};
        if (result.obj_val.size() != 3) throw std::invalid_argument("Unknown result field.");
    }
    if (row.obj_val.size() != (check.result ? 5U : 4U)) throw std::invalid_argument("Unknown check field.");
    return check;
}

bool probe_method(const std::string& method) {
    return method == "ict" || method == "flying_probe";
}

void validate(const DftPlan& plan) {
    if (!present(plan.revision)) throw std::invalid_argument("Give the assembly revision.");
    for (const auto& [method, profile] : plan.fixtures)
        if (!probe_method(method) || profile.probes.empty())
            throw std::invalid_argument("Give probe data for an ICT or flying probe fixture.");
    std::set<std::tuple<std::string, std::string, std::string>> keys;
    for (const auto& f : plan.faults) {
        if (!present(f.ref) || !present(f.net) ||
            (f.fault != "missing" && f.fault != "reversed" && f.fault != "open" && f.fault != "short") ||
            !keys.emplace(f.ref, f.net, f.fault).second)
            throw std::invalid_argument("Give each required fault once per reference and net.");
        for (const auto& c : f.checks) {
            if ((!probe_method(c.method) && c.method != "bsdl" && c.method != "aoi" &&
                 c.method != "axi" && c.method != "functional") ||
                !present(c.stimulus) || !present(c.observation) || !present(c.limit))
                throw std::invalid_argument("Give the method, stimulus, observation and limit for each check.");
            if (c.result && (!present(c.result->revision) || !present(c.result->evidence_id)))
                throw std::invalid_argument("Give the result revision and evidence ID.");
        }
    }
}

using Fitted = std::map<std::string, const KiCadFootprint*>;

void map_scan(const DftPlan& plan, const Fitted& fitted, DftCoverageReport& report) {
    std::set<std::string> scan_refs;
    for (const auto& fault : plan.faults)
        for (const auto& check : fault.checks)
            if (check.method == "bsdl") scan_refs.insert(fault.ref);
    std::map<std::filesystem::path, BoundaryScanModel> loaded;
    for (const auto& [ref, fp] : fitted) {
        const auto file = plan.bsdl.find(ref);
        if (file == plan.bsdl.end() || !std::filesystem::is_regular_file(file->second)) {
            if (ref.starts_with("U") || ref.starts_with("IC") || scan_refs.contains(ref) || file != plan.bsdl.end())
                report.unknown_bsdl.push_back(ref);
            continue;
        }
        auto [it, first] = loaded.try_emplace(file->second);
        if (first) it->second = read_bsdl(read_file(file->second.string()));
        const auto& model = it->second;
        report.entities.emplace(ref, model.entity);
        std::map<std::string, std::string> nets;
        for (const auto& pad : fp->pads) {
            if (pad.net_name.empty() || !model.pins.contains(pad.pad_number)) continue;
            if (!nets.emplace(pad.pad_number, pad.net_name).second && nets.at(pad.pad_number) != pad.net_name)
                throw std::invalid_argument("A scan pin has two nets on " + ref);
        }
        for (const auto& [pin, net] : nets)
            report.endpoints.push_back({ref, pin, net, model.pins.at(pin)});
    }
}

// The reference under test must participate. Reading back one bidirectional pin
// cannot show that another pin on the net received the signal.
bool scan_path(const AssemblyFault& fault, const std::vector<ScanEndpoint>& endpoints) {
    for (const auto& a : endpoints) {
        if (a.ref != fault.ref || a.net != fault.net) continue;
        for (const auto& b : endpoints)
            if (&a != &b && a.net == b.net &&
                ((a.access.control && b.access.observe) || (b.access.control && a.access.observe))) return true;
    }
    return false;
}

std::string evaluate(const FaultCheck& check, const AssemblyFault& fault, const DftCoverageReport& report) {
    if (probe_method(check.method)) {
        const auto fixture = report.fixtures.find(check.method);
        if (fixture == report.fixtures.end()) return "no_fixture";
        const auto& nets = fixture->second.nets;
        if (!nets.contains(fault.net) || nets.at(fault.net).targets.empty()) return "no_access";
    } else if (check.method == "bsdl") {
        if (!report.entities.contains(fault.ref)) return "unknown_bsdl";
        if (!scan_path(fault, report.endpoints)) return "no_scan_path";
    }
    if (!check.result) return "planned";
    if (check.result->revision != report.revision) return "stale_revision";
    return check.result->detected ? "detected" : "not_detected";
}

}  // namespace

DftPlan parse_dft_plan(std::string_view text, const std::filesystem::path& directory) {
    DftPlan plan;
    Json root;
    std::string error;
    if (!detail::StrictJsonParser(text).parse(root, error)) throw std::invalid_argument(error);
    plan.revision = field(root, "revision", Kind::String).str_val;
    for (const auto& row : field(root, "faults", Kind::Array).arr_val) {
        AssemblyFault f;
        f.ref = field(row, "ref", Kind::String).str_val;
        f.net = field(row, "net", Kind::String).str_val;
        f.fault = field(row, "fault", Kind::String).str_val;
        for (const auto& check : field(row, "checks", Kind::Array).arr_val)
            f.checks.push_back(read_check(check));
        if (row.obj_val.size() != 4) throw std::invalid_argument("Unknown fault field.");
        plan.faults.push_back(std::move(f));
    }
    for (const auto& [key, value] : root.obj_val) {
        if (key == "revision" || key == "faults") continue;
        if (key == "bsdl" && value.kind == Kind::Object) {
            for (const auto& [ref, file] : value.obj_val) {
                const auto& name = file.str_val;
                if (!present(ref) || !present(name) || name == "." || name == ".." ||
                    name.find_first_of("/\\:") != name.npos)
                    throw std::invalid_argument("Give a local BSDL file name next to the plan.");
                plan.bsdl.emplace(ref, directory / name);
            }
        } else if (key == "fixtures" && value.kind == Kind::Object) {
            for (const auto& [method, profile] : value.obj_val)
                plan.fixtures.emplace(method, detail::read_fixture_profile(profile));
        } else if (key == "heights") {
            plan.heights = detail::read_height_plan(value);
        } else if (key == "do_not_probe" && value.kind == Kind::Array) {
            for (const auto& item : value.arr_val) {
                if (!present(item.str_val)) throw std::invalid_argument("Give a net name for do_not_probe.");
                plan.do_not_probe.insert(item.str_val);
            }
        } else throw std::invalid_argument("Check the DFT field and type: " + key);
    }
    validate(plan);
    return plan;
}

DftCoverageReport audit_dft_coverage(const KiCadPcb& pcb, const DftPlan& plan) {
    validate(plan);
    DftCoverageReport report;
    report.revision = plan.revision;
    Fitted fitted;
    std::set<std::string> nets, assigned, incomplete;
    for (const auto& net : pcb.nets)
        if (!net.name.empty()) nets.insert(net.name);
    for (const auto& fp : pcb.footprints) {
        if (!detail::fitted_for_test(pcb, fp)) continue;
        if (!fp.reference.empty() && !fitted.emplace(fp.reference, &fp).second)
            throw std::invalid_argument("Duplicate fitted reference: " + fp.reference);
        for (const auto& pad : fp.pads)
            if (!pad.net_name.empty()) nets.insert(pad.net_name);
    }
    map_scan(plan, fitted, report);
    for (const auto& [method, profile] : plan.fixtures)
        report.fixtures.emplace(method, audit_test_access(pcb, profile, plan.do_not_probe, plan.heights));
    report.faults = plan.faults;
    for (auto& fault : report.faults) {
        auto part = fitted.find(fault.ref);
        if (part == fitted.end() || std::none_of(part->second->pads.begin(), part->second->pads.end(),
                [&](const auto& pad) { return pad.net_name == fault.net; }))
            throw std::invalid_argument("Check the fitted reference and net: " + fault.ref + " " + fault.net);
        assigned.insert(fault.net);
        fault.covered = false;
        for (auto& check : fault.checks) {
            check.status = evaluate(check, fault, report);
            fault.covered |= check.status == "detected";
        }
        if (fault.covered) ++report.covered;
        else incomplete.insert(fault.net);
    }
    for (const auto& net : nets)
        if (!assigned.contains(net) || incomplete.contains(net)) report.uncovered_nets.push_back(net);
    return report;
}

}  // namespace kr
