// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#include "kr/ai_engineering_workflows.hpp"

#include "aperture_check.hpp"
#include "kr/current_sizing.hpp"
#include "kr/input_sha256.hpp"

#include <algorithm>
#include <array>
#include <cmath>
#include <iterator>
#include <limits>
#include <stdexcept>
#include <utility>

namespace kr::ai_workflows {
namespace {
using std::string;
using std::string_view;
using std::to_string;

bool present(string_view text) {
    return text.find_first_not_of(" \t\r\n") != string_view::npos;
}

bool attached(const KiCadPcb& pcb, const string& ref, const string& net) {
    const auto* fp = pcb.find_footprint(ref);
    return fp && present(net) && std::ranges::any_of(fp->pads, [&](const auto& p) { return p.net_name == net; });
}

struct Rule {
    string_view name, metric, action;
    Severity failure;
    bool minimum = false;
    bool zero_only = false;
};
constexpr std::array rules{
    Rule{"PowerTree", "rail drop (mV)", "Check rail headroom and copper loss", Severity::Critical},
    Rule{"DecouplingPlacement", "loop length (um)", "Move the bypass capacitor closer to its pin", Severity::Warning},
    Rule{"ResetAndBootStraps", "strap margin (mV)", "Check pull values through reset release", Severity::Critical, true},
    Rule{"CrystalStartupMargin", "startup ratio (x1000)", "Check ESR and load capacitance", Severity::Critical, true},
    Rule{"ConnectorAmpacity", "contact load (mA)", "Reduce current or increase derated contact capacity", Severity::Critical},
    Rule{"HotPlugOvershoot", "peak (mV)", "Check clamp rating and input damping", Severity::Blocker},
    Rule{"ReturnPathContinuity", "plane splits", "Reroute over a continuous reference plane", Severity::Warning, false, true},
    Rule{"BomAndObsolescence", "obsolete parts", "Qualify an available alternate", Severity::Warning, false, true}
};

bool supported(const Measurement& m, Discipline discipline, string_view sha) {
    const auto& rule = rules.at(static_cast<std::size_t>(discipline));
    if (m.board_sha256 != sha || !present(m.source) || !m.measured || !m.limit) return false;
    if (m.provenance != Provenance::VerifiedBySolver &&
        !(m.provenance == Provenance::CitedDatasheet && m.datasheet_page > 0)) return false;
    if (rule.zero_only) return *m.limit == 0 && *m.measured >= 0;
    return *m.limit > 0 && (*m.measured >= 0 || discipline == Discipline::ResetAndBootStraps);
}

bool complete(const ai_repair::Evidence& check) {
    return present(check.rules_revision) && check.refilled_and_reloaded &&
           check.applicable_checks_passed && check.locks_preserved;
}

template<class Range>
auto difference(const Range& a, const Range& b) {
    std::vector<typename Range::value_type> result;
    std::ranges::set_difference(a, b, std::back_inserter(result));
    return result;
}

Trial evaluate(const Repair& repair, const RoutingState& before, const TrialVerifier& verify) {
    Trial result{repair, Provenance::Unassessed, {}, {}, {}, {}, "Incomplete trial or stale evidence"};
    if (!verify || !complete(before.drc)) return result;
    const auto after = verify(repair);
    if (!after || after->board_sha256 != before.board_sha256 || !complete(after->drc) ||
        after->drc.rules_revision != before.drc.rules_revision) return result;

    result.provenance = Provenance::VerifiedBySolver;
    result.drc_after = after->drc.faults.size();
    result.drc_delta = std::ssize(after->drc.faults) - std::ssize(before.drc.faults);
    // Compare identities with multiplicity. A cleared short cannot pay for a new one.
    result.new_drc = difference(after->drc.faults, before.drc.faults).size();
    result.recovered_nets = difference(before.open_nets, after->open_nets);
    if (*result.new_drc) result.rejection = "New DRC violation";
    else if (!std::ranges::includes(before.open_nets, after->open_nets)) result.rejection = "New open net";
    else if (result.recovered_nets.empty()) result.rejection = "No open net recovered";
    else result.rejection.clear();
    return result;
}
}  // namespace

Measurement assess_trace_drop(const KiCadPcb& pcb, const TraceBudget& budget) {
    Measurement m{budget.at, {}, budget.max_drop_mv, Provenance::Unassessed, input_sha256(pcb.raw_text), {}, 0};
    if (!budget.ambient_c || !budget.rise_c || budget.segment >= pcb.segments.size() ||
        budget.current_ma <= 0 || budget.max_drop_mv <= 0) return m;
    const auto& trace = pcb.segments[budget.segment];
    if (trace.net_name != budget.at.net || !attached(pcb, budget.at.ref, budget.at.net)) return m;
    const auto loss = compute_resistive_loss(budget.current_ma / 1000.0, trace.width_um, budget.thickness_um,
                                              *budget.ambient_c, *budget.rise_c);
    // Round up to whole mV so a fractional excess cannot be reported as a pass.
    const double drop_mv = std::ceil(loss.voltage_drop_v_per_m * trace.length_um() / 1000.0);
    if (!loss.resolved || !(drop_mv > 0 && drop_mv <= std::numeric_limits<int>::max())) return m;
    m.measured = static_cast<int>(drop_mv);
    m.provenance = Provenance::VerifiedBySolver;
    m.source = "compute_resistive_loss, segment " + to_string(budget.segment) + ", " +
               to_string(budget.current_ma) + " mA, " + to_string(budget.thickness_um) + " um copper, " +
               to_string(*budget.ambient_c) + " C ambient, " + to_string(*budget.rise_c) + " C rise";
    return m;
}

Review run_red_team_review(string_view board, const Location& review_anchor, const Assess& assess,
                           const Advise& advise) {
    const auto pcb = read_kicad_pcb(board);
    if (!attached(pcb, review_anchor.ref, review_anchor.net))
        throw std::invalid_argument("Review anchor must name a connected pad");
    Review report;
    report.board_sha256 = input_sha256(board);
    for (std::size_t i = 0; i < rules.size(); ++i) {
        const auto d = static_cast<Discipline>(i);
        const auto& rule = rules[i];
        auto rows = assess ? assess(d, pcb, report.board_sha256) : std::vector<Measurement>{};
        if (rows.empty()) rows.emplace_back();
        for (auto& row : rows) {
            Severity severity = Severity::Unassessed;
            string action = "Supply board-specific evidence for " + string(rule.metric);
            const bool located = attached(pcb, row.at.ref, row.at.net);
            if (located && supported(row, d, report.board_sha256)) {
                const bool pass = rule.minimum ? *row.measured >= *row.limit : *row.measured <= *row.limit;
                severity = pass ? Severity::Pass : rule.failure;
                action = pass ? "Within limit" : rule.action;
            } else {
                row = {located ? row.at : review_anchor, {}, {}, Provenance::Unassessed, report.board_sha256, {}, 0};
            }
            report.findings.push_back({severity, d, row, std::move(action), {}});
            switch (severity) {
                case Severity::Blocker:
                case Severity::Critical: ++report.critical_count; break;
                case Severity::Warning: ++report.warning_count; break;
                case Severity::Unassessed: ++report.unassessed_count; break;
                case Severity::Pass: ++report.pass_count; break;
            }
        }
    }
    std::ranges::sort(report.findings);
    for (auto& f : report.findings)
        if (advise && f.severity != Severity::Pass) f.local_suggestion = advise(f);
    if (report.critical_count) report.signoff_verdict = Verdict::HoldBlockers;
    else if (!report.unassessed_count) report.signoff_verdict = Verdict::ReadyForHumanReview;
    return report;
}

RepairReport plan_unblock_repairs(string_view board, const RoutingState& before,
                                  const std::map<string, OpenNet>& diagnostics,
                                  const SwapContract& contract, const TrialVerifier& verify) {
    RepairReport report{input_sha256(board), before.drc.faults.size(), {}, {}};
    if (before.board_sha256 != report.board_sha256) throw std::invalid_argument("Stale routing baseline");
    const auto pcb = read_kicad_pcb(board);
    std::set<Repair> candidates;
    for (const auto& [net, open] : diagnostics) {
        if (!before.open_nets.contains(net) || open.conflict_ppm < 0 || open.conflict_ppm > 1000000 ||
            open.corridor_deficit_um < 0) throw std::invalid_argument("Invalid open-net diagnostic");
        auto add = [&](RepairKind kind, string action, std::vector<SwapMove> moves = {}) {
            candidates.insert({kind, net, open.conflict_ppm, std::move(moves),
                               {std::move(action), "Reroute " + net + " and refill zones",
                                "Verify locks, connectivity and zero new DRC violations"}});
        };
        for (const auto& permutation : open.swaps) {
            const auto checked = verify_swap_permutation(pcb, contract, permutation);
            if (!checked.accepted || std::ranges::none_of(checked.final_assignments, [&](const auto& a) {
                    return a.old_net == net && a.new_net != net;
                })) continue;
            const auto& pad = checked.moves.front().from;
            const bool pair = std::ranges::any_of(contract.groups, [&](const auto& g) {
                return g.type == SwapUnitType::Pairs && g.ref == pad.first &&
                    std::ranges::any_of(g.units, [&](const auto& u) {
                        return std::ranges::any_of(u.terminals, [&](const auto& t) { return t.second == pad.second; });
                    });
            });
            add(pair ? RepairKind::SwapDiffPairAssignment : RepairKind::SwapFpgaBankPins,
                "Apply verified permutation to schematic and PCB at " + pad.first, checked.moves);
        }
        if (open.corridor_deficit_um)
            add(RepairKind::WidenRoutingCorridor, "Widen corridor by " + to_string(open.corridor_deficit_um) + " um");
        if (open.allow_layer_change)
            add(RepairKind::AddMicroviaOrLayerChange, "Select a permitted via span and change routing layer");
        if (const auto* fp = pcb.find_footprint(open.blocking_passive); fp && !fp->locked && present(open.blocking_passive))
            add(RepairKind::RelocateBlockingPassive, "Move " + open.blocking_passive + " clear of the route");
    }
    for (const auto& repair : candidates) {
        auto trial = evaluate(repair, before, verify);
        auto& destination = trial.rejection.empty() ? report.ranked : report.rejected;
        destination.push_back(std::move(trial));
    }
    std::ranges::stable_sort(report.ranked, [](const Trial& a, const Trial& b) {
        if (a.recovered_nets.size() != b.recovered_nets.size())
            return a.recovered_nets.size() > b.recovered_nets.size();
        if (a.drc_after != b.drc_after) return a.drc_after < b.drc_after;
        return a.repair.conflict_ppm > b.repair.conflict_ppm;
    });
    return report;
}

InsertionPlan plan_codesign_insertion(const Design& design, const Insertion& request, const Catalogue& catalogue) {
    const auto& r = request;
    InsertionPlan plan;
    plan.board_sha256 = input_sha256(design.board);
    plan.anchor = r.anchor;
    plan.intent = r.intent;
    auto refuse = [&](string reason) {
        plan.refusal = std::move(reason);
        return plan;
    };
    const auto pcb = read_kicad_pcb(design.board);
    if (!attached(pcb, r.anchor, r.input)) return refuse("Anchor is not connected to input");
    if (!present(r.zone) || !present(r.keepout) || r.width_um <= 0 || r.clearance_um <= 0)
        return refuse("Missing placement or routing constraints");

    auto refs = design.schematic_refs;
    auto domains = design.domains;
    for (const auto& fp : pcb.footprints) refs.insert(fp.reference);
    for (const auto& pending : design.pending) {
        if (pending.board_sha256 != plan.board_sha256) return refuse("Stale pending edits");
        for (const auto& s : pending.schematic.symbols)
            if (!refs.insert(s.ref).second) return refuse("Pending RefDes conflict " + s.ref);
        for (const auto& [net, mv] : pending.schematic.new_nets)
            if (!domains.emplace(net, mv).second) return refuse("Pending net conflict " + net);
        for (const auto& [net, mv] : pending.domains)
            if (!domains.contains(net) || domains.at(net) != mv) return refuse("Pending voltage conflict " + net);
    }
    if (!domains.contains(r.input) || domains.at(r.input) <= 0 || !domains.contains(r.ground) ||
        domains.at(r.ground) != 0) return refuse("Unknown supply or ground domain");

    std::vector<BlockPart> parts;
    SchematicPatch schematic;
    PcbPatch layout;
    auto add = [&](const string& role, Connections pins) {
        const auto it = r.references.find(role);
        parts.push_back({role, it == r.references.end() ? "" : it->second, std::move(pins)});
    };
    const auto input_mv = domains.at(r.input);
    switch (r.intent) {
        case Intent::AddUsbCEsdAndReversePolarity:
            schematic.new_nets[r.output] = input_mv;
            add("vbus_tvs", {{"K", r.input}, {"A", r.ground}});
            add("series_diode", {{"A", r.input}, {"K", r.output}});
            break;
        case Intent::AddDecoupledLdoRail:
            if (r.output_mv <= 0 || r.output_mv >= input_mv) return refuse("Invalid LDO output voltage");
            schematic.new_nets[r.output] = r.output_mv;
            add("ldo", {{"IN", r.input}, {"OUT", r.output}, {"GND", r.ground}});
            add("input_cap", {{"P", r.input}, {"N", r.ground}});
            add("output_cap", {{"P", r.output}, {"N", r.ground}});
            break;
        case Intent::AddCanTransceiverProtection:
            if (r.input == r.output || !attached(pcb, r.anchor, r.output) ||
                !domains.contains(r.output) || domains.at(r.output) != input_mv)
                return refuse("Expected distinct CAN lines in the same voltage domain");
            add("can_tvs", {{"H", r.input}, {"L", r.output}, {"GND", r.ground}});
            break;
        case Intent::AddResetSupervisor:
            schematic.new_nets[r.output] = input_mv;
            add("supervisor", {{"VDD", r.input}, {"RESET", r.output}, {"GND", r.ground}});
            break;
        case Intent::Custom:
            parts = r.custom;
            schematic.new_nets = r.custom_nets;
            break;
    }
    if (parts.empty()) return refuse("Empty block");
    for (const auto& [net, mv] : schematic.new_nets) {
        if (!present(net) || mv <= 0 || pcb.find_net(net) || !pcb.pads_on_net(net).empty() ||
            !domains.emplace(net, mv).second) return refuse("Invalid or colliding net " + net);
    }
    std::ranges::sort(parts, {}, &BlockPart::ref);
    std::set<string> used;
    for (const auto& p : parts) {
        if (!present(p.ref) || !refs.insert(p.ref).second) return refuse("Missing or colliding RefDes " + p.ref);
        const auto part = catalogue ? catalogue(p.role) : std::nullopt;
        if (!part || !present(p.role) || !present(part->mpn) || !present(part->value) ||
            !present(part->symbol) || !present(part->footprint) || !present(part->datasheet) ||
            part->page <= 0 || part->rated_mv <= 0) return refuse("Unverified part " + p.ref);
        if (r.intent == Intent::AddDecoupledLdoRail && p.role == "ldo" && part->regulated_mv != r.output_mv)
            return refuse("Regulator output does not match requested rail");
        if (p.terminals.empty() || part->pins.size() != p.terminals.size()) return refuse("Incomplete pinout " + p.ref);
        Connections nets;
        for (const auto& [terminal, net] : p.terminals) {
            const auto pin = part->pins.find(terminal);
            if (pin == part->pins.end() || !present(pin->second) || !nets.emplace(pin->second, net).second)
                return refuse("Missing or duplicate pin " + p.ref);
            const auto domain = domains.find(net);
            if (domain == domains.end() || domain->second < 0 || domain->second > part->rated_mv)
                return refuse("Voltage domain mismatch at " + p.ref + " on " + net);
            used.insert(net);
        }
        schematic.symbols.push_back({p.ref, p.role, *part, nets});
        layout.footprints.push_back({p.ref, part->footprint, nets});
    }
    if (!used.contains(r.input) || std::ranges::any_of(schematic.new_nets, [&](const auto& n) {
            return !used.contains(n.first);
        })) return refuse("Disconnected insertion or unused net");

    for (const auto& net : used) plan.domains.emplace(net, domains.at(net));
    schematic.erc = {"Check power drivers and pin types", "Check polarity and unconnected pins", "Run KiCad ERC"};
    layout.zone = r.zone;
    layout.keepout = r.keepout;
    layout.width_um = r.width_um;
    layout.clearance_um = r.clearance_um;
    layout.verification = {"Run ngspice startup and transient checks", "Run KiCad ERC",
                           "Match schematic pins to PCB pads", "Refill zones and run KiCad DRC with zero new violations"};
    plan.schematic = std::move(schematic);
    plan.pcb = std::move(layout);
    return plan;
}

bool stage_insertion(Design& design, const Insertion& request, const Catalogue& catalogue,
                     const InsertionPlan& reviewed, bool approved) {
    if (!approved || !reviewed.refusal.empty() || reviewed != plan_codesign_insertion(design, request, catalogue))
        return false;
    design.pending.push_back(reviewed);
    return true;
}

bool Design::undo() {
    if (pending.empty()) return false;
    pending.pop_back();
    return true;
}

namespace {
string_view name(Provenance value) {
    constexpr std::array names{"VerifiedBySolver", "CitedDatasheet", "Unassessed"};
    return names.at(static_cast<std::size_t>(value));
}
string_view name(Severity value) {
    constexpr std::array names{"Blocker", "Critical", "Warning", "Unassessed", "Pass"};
    return names.at(static_cast<std::size_t>(value));
}
string_view name(Verdict value) {
    constexpr std::array names{"ReadyForHumanReview", "HoldBlockers", "IncompleteUnassessed"};
    return names.at(static_cast<std::size_t>(value));
}
string_view name(RepairKind value) {
    constexpr std::array names{"SwapFpgaBankPins", "SwapDiffPairAssignment", "WidenRoutingCorridor",
                               "AddMicroviaOrLayerChange", "RelocateBlockingPassive"};
    return names.at(static_cast<std::size_t>(value));
}
string_view name(Intent value) {
    constexpr std::array names{"AddUsbCEsdAndReversePolarity", "AddDecoupledLdoRail",
                               "AddCanTransceiverProtection", "AddResetSupervisor", "Custom"};
    return names.at(static_cast<std::size_t>(value));
}

string quote(string_view s) { return detail::plot_json_string(s); }

string object(std::initializer_list<std::pair<string_view, string>> fields) {
    string out = "{";
    for (const auto& [key, value] : fields) {
        if (out.size() > 1) out += ',';
        out += quote(key) + ":" + value;
    }
    return out + "}";
}

template<class Range, class Encode>
string array(const Range& range, Encode encode) {
    string out = "[";
    for (const auto& value : range) {
        if (out.size() > 1) out += ',';
        out += encode(value);
    }
    return out + "]";
}

string number(const auto& value) { return value ? to_string(*value) : "null"; }

string connections(const Connections& pins) {
    return array(pins, [](const auto& pin) {
        return object({{"pin", quote(pin.first)}, {"net", quote(pin.second)}});
    });
}

string finding_json(const Finding& f) {
    const auto& m = f.evidence;
    const auto& rule = rules.at(static_cast<std::size_t>(f.discipline));
    return object({{"board_sha256", quote(m.board_sha256)}, {"discipline", quote(rule.name)},
                   {"severity", quote(name(f.severity))}, {"provenance", quote(name(m.provenance))},
                   {"ref", quote(m.at.ref)}, {"net", quote(m.at.net)}, {"x_um", to_string(m.at.x_um)},
                   {"y_um", to_string(m.at.y_um)}, {"source", quote(m.source)}, {"page", to_string(m.datasheet_page)},
                   {"metric", quote(rule.metric)}, {"measured", number(m.measured)}, {"limit", number(m.limit)},
                   {"comparison", quote(rule.minimum ? ">=" : "<=")}, {"action", quote(f.action)},
                   {"local_suggestion", quote(f.local_suggestion)}});
}

string move_json(const SwapMove& move) {
    return object({{"from_ref", quote(move.from.first)}, {"from_pad", quote(move.from.second)},
                   {"to_ref", quote(move.to.first)}, {"to_pad", quote(move.to.second)}});
}

string symbol_json(const Symbol& symbol) {
    const auto& p = symbol.part;
    return object({{"ref", quote(symbol.ref)}, {"role", quote(symbol.role)}, {"symbol", quote(p.symbol)},
                   {"mpn", quote(p.mpn)}, {"value", quote(p.value)}, {"rated_mv", to_string(p.rated_mv)},
                   {"regulated_mv", to_string(p.regulated_mv)},
                   {"provenance", quote(name(Provenance::CitedDatasheet))}, {"datasheet", quote(p.datasheet)},
                   {"page", to_string(p.page)}, {"pins", connections(symbol.nets)}});
}

string html(string_view text) {
    string result;
    for (char c : text) {
        if (c == '&') result += "&amp;";
        else if (c == '<') result += "&lt;";
        else if (c == '>') result += "&gt;";
        else result += c;
    }
    return result;
}

string page(string_view title, const string& sha, const string& body, const string& json) {
    return "<!doctype html><html lang=\"en\"><meta charset=\"utf-8\"><title>" + html(title) +
           "</title><style>body{font:16px system-ui;max-width:64rem;margin:auto;padding:2rem;color:#172c38}"
           "article{border-top:1px solid #abc;padding:1rem 0}b{background:#e1eef6;padding:.2rem}"
           "pre{white-space:pre-wrap}body,pre{overflow-wrap:anywhere}</style><body><h1>" + html(title) +
           "</h1><p>Board SHA-256 <code>" + html(sha) + "</code></p>" + body +
           "<details><summary>Complete record (schema 1)</summary><pre>" + html(json) + "</pre></details></body></html>";
}

string checklist(const std::vector<string>& steps) {
    string out = "<ol>";
    for (const auto& step : steps) out += "<li>" + html(step) + "</li>";
    return out + "</ol>";
}
}  // namespace

string to_json(const Review& r) {
    return object({{"schema_version", "1"}, {"board_sha256", quote(r.board_sha256)},
                   {"signoff_verdict", quote(name(r.signoff_verdict))}, {"critical_count", to_string(r.critical_count)},
                   {"warning_count", to_string(r.warning_count)}, {"unassessed_count", to_string(r.unassessed_count)},
                   {"pass_count", to_string(r.pass_count)}, {"findings", array(r.findings, finding_json)}});
}

string to_json(const RepairReport& r) {
    auto trial = [](const Trial& t) {
        const auto& p = t.repair;
        return object({{"kind", quote(name(p.kind))}, {"net", quote(p.net)}, {"conflict_ppm", to_string(p.conflict_ppm)},
                       {"moves", array(p.moves, move_json)}, {"steps", array(p.steps, quote)},
                       {"provenance", quote(name(t.provenance))}, {"recovered_nets", array(t.recovered_nets, quote)},
                       {"connections_recovered", t.drc_after ? to_string(t.recovered_nets.size()) : "null"},
                       {"drc_after", number(t.drc_after)}, {"drc_delta", number(t.drc_delta)},
                       {"new_drc", number(t.new_drc)}, {"rejection", quote(t.rejection)}});
    };
    return object({{"schema_version", "1"}, {"board_sha256", quote(r.board_sha256)},
                   {"drc_before", to_string(r.drc_before)}, {"ranked", array(r.ranked, trial)},
                   {"rejected", array(r.rejected, trial)}});
}

string to_json(const InsertionPlan& p) {
    const auto& s = p.schematic;
    const auto& b = p.pcb;
    auto net = [](const auto& n) { return object({{"net", quote(n.first)}, {"mv", to_string(n.second)}}); };
    auto footprint = [](const Footprint& f) {
        return object({{"ref", quote(f.ref)}, {"package", quote(f.package)}, {"pads", connections(f.pads)}});
    };
    return object({{"schema_version", "1"}, {"board_sha256", quote(p.board_sha256)}, {"intent", quote(name(p.intent))},
                   {"anchor", quote(p.anchor)}, {"refusal", quote(p.refusal)}, {"domains", array(p.domains, net)},
                   {"human_approval_required", p.human_approval_required ? "true" : "false"},
                   {"schematic", object({{"symbols", array(s.symbols, symbol_json)}, {"new_nets", array(s.new_nets, net)},
                                         {"erc", array(s.erc, quote)}})},
                   {"pcb", object({{"footprints", array(b.footprints, footprint)}, {"zone", quote(b.zone)},
                                   {"keepout", quote(b.keepout)}, {"width_um", to_string(b.width_um)},
                                   {"clearance_um", to_string(b.clearance_um)}, {"verification", array(b.verification, quote)}})}});
}

string to_html(const Review& r) {
    string body = "<h2>" + html(name(r.signoff_verdict)) + "</h2><p>Critical or blocker " + to_string(r.critical_count) +
                  " | Warning " + to_string(r.warning_count) + " | Unassessed " + to_string(r.unassessed_count) +
                  " | Pass " + to_string(r.pass_count) + "</p>";
    for (const auto& f : r.findings) {
        const auto& m = f.evidence;
        const auto& rule = rules.at(static_cast<std::size_t>(f.discipline));
        body += "<article><b>" + html(name(f.severity)) + "</b> " + html(rule.name) + " <b>" +
                html(name(m.provenance)) + "</b><p>" + html(m.at.ref) + " / " + html(m.at.net) +
                " (" + to_string(m.at.x_um) + ", " + to_string(m.at.y_um) + " um)</p>";
        if (m.measured) body += "<p>" + html(rule.metric) + " " + number(m.measured) +
            (rule.minimum ? " | minimum " : " | maximum ") + number(m.limit) + " | " + html(m.source) +
            (m.datasheet_page ? " p. " + to_string(m.datasheet_page) : "") + "</p>";
        body += html(f.action);
        if (!f.local_suggestion.empty()) body += "<p>Local suggestion (unverified) " + html(f.local_suggestion) + "</p>";
        body += "</article>";
    }
    return page("Red-Team My Board", r.board_sha256, body, to_json(r));
}

string to_html(const RepairReport& r) {
    string body;
    for (const auto* list : {&r.ranked, &r.rejected}) {
        body += list == &r.ranked ? "<h2>Ranked repairs</h2>" : "<h2>Rejected</h2>";
        for (const auto& t : *list) {
            body += "<article><b>" + html(name(t.provenance)) + "</b> " + html(name(t.repair.kind)) +
                    " / " + html(t.repair.net) + " " + html(t.rejection);
            if (t.drc_after) body += "<p>+" + to_string(t.recovered_nets.size()) + " nets | DRC " +
                to_string(r.drc_before) + " to " + number(t.drc_after) + " | new " + number(t.new_drc) + "</p>";
            body += checklist(t.repair.steps) + "</article>";
        }
    }
    return page("Unblock Open Nets", r.board_sha256, body, to_json(r));
}

string to_html(const InsertionPlan& p) {
    string body = "<h2>" + html(name(p.intent)) + " at " + html(p.anchor) + "</h2>";
    if (!p.refusal.empty()) body += "<b>Refused</b> " + html(p.refusal);
    else {
        body += "<p>Human approval required. Stage both patches together. Undo once to remove both.</p>";
        for (const auto& s : p.schematic.symbols) {
            body += "<article><b>CitedDatasheet</b> " + html(s.ref + " " + s.part.mpn + " " + s.part.value +
                " / " + s.part.footprint + " / " + s.part.datasheet) + " p. " + to_string(s.part.page);
            for (const auto& [pin, net] : s.nets) body += "<p>Pin / pad " + html(pin) + " &rarr; " + html(net) + "</p>";
            body += "</article>";
        }
        body += "<h2>Schematic ERC</h2>" + checklist(p.schematic.erc) + "<h2>PCB and simulation</h2><p>Zone " +
                html(p.pcb.zone) + " | Keepout " + html(p.pcb.keepout) + " | Width " + to_string(p.pcb.width_um) +
                " um | Clearance " + to_string(p.pcb.clearance_um) + " um</p>" + checklist(p.pcb.verification);
    }
    return page("Co-design insertion", p.board_sha256, body, to_json(p));
}
}  // namespace kr::ai_workflows
