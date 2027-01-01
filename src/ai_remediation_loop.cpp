// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#include "kr/ai_remediation_loop.hpp"

#include "kr/ai_ghost_diff_preview.hpp"
#include "kr/input_sha256.hpp"
#include "strict_json.hpp"

#include <algorithm>
#include <array>
#include <limits>
#include <stdexcept>
#include <utility>

namespace kr {

std::string GhostDesign::sha256() const {
    return input_sha256(input_sha256(pcb) + input_sha256(schematic) + input_sha256(enclosure));
}

GhostDesign AiRemediationLoop::stage_ghost(GhostDesign copy, const GhostEdit& edit) {
    // Never send a stale replacement to the project model builder.
    if (edit.base_sha256 != copy.sha256()) throw std::invalid_argument("The proposal uses a different design.");
    switch (edit.domain) {
    case GhostDomain::Copper:
    case GhostDomain::Placement: copy.pcb = edit.replacement; break;
    case GhostDomain::Schematic: copy.schematic = edit.replacement; break;
    case GhostDomain::Enclosure: copy.enclosure = edit.replacement; break;
    default: throw std::invalid_argument("Unknown ghost edit domain");
    }
    return copy;
}

namespace {
using namespace remediation;
using std::to_string;
constexpr unsigned max_edits = 16;
constexpr std::array checks{Check::ERC, Check::DRC, Check::DFM, Check::SI, Check::EMC,
                            Check::MultiBoardMatingCheck};
constexpr std::array check_names{"ERC", "DRC", "DFM", "SI", "EMC", "MultiBoardMatingCheck"};
constexpr std::array actions{"WidenTrack", "IncreaseClearance", "MoveSilkscreen", "AdjustViaDrill",
                             "SwapConnectorPinPair", "AddStitchVia", "ResizeThermalSpoke",
                             "UpdateCrossBoardMatingNet"};

// Only numbers, fixed vocabulary and hex digests enter the ledger.
template <class Range, class Encode>
std::string array_json(const Range& values, Encode encode) {
    std::string out = "[";
    for (const auto& v : values) {
        if (out.size() > 1) out += ',';
        out += encode(v);
    }
    return out + "]";
}

std::string ids(const auto& values) {
    return array_json(values, [](Id id) { return to_string(id); });
}

std::string snapshots(const Boards& boards) {
    return array_json(boards, [](const auto& row) {
        return "[" + to_string(row.first) + ",\"" + row.second.sha256() + "\"]";
    });
}

std::string catalog(const Scope& scope) {
    return array_json(scope, [](const Edit& e) {
        const auto index = static_cast<unsigned>(e.action);
        const char* action = index < actions.size() ? actions[index] : "invalid";
        return std::string("{\"action\":\"") + action + "\",\"board\":" + to_string(e.board) +
               ",\"object\":" + to_string(e.object) + ",\"value\":" + to_string(e.value) +
               ",\"y_nm\":" + to_string(e.y_nm) + "}";
    });
}

struct Report {
    std::map<std::pair<Id, Check>, Evidence> rows;
    std::size_t critical = 0, warnings = 0;

    bool relaxed() const {
        return std::any_of(rows.begin(), rows.end(), [](const auto& row) { return row.second.rules_relaxed; });
    }

    std::string delta_from(const Report& before) const {
        const auto difference = [](std::size_t old, std::size_t now) {
            return now < old ? "-" + to_string(old - now) : to_string(now - old);
        };
        return "{\"critical\":" + difference(before.critical, critical) +
               ",\"warnings\":" + difference(before.warnings, warnings) + "}";
    }

    std::string json() const {
        return "{\"critical\":" + to_string(critical) + ",\"warnings\":" + to_string(warnings) +
               ",\"checks\":" + array_json(rows, [](const auto& row) {
            const auto& [key, evidence] = row;
            return "{\"board\":" + to_string(key.first) + ",\"check\":\"" +
                   check_names[static_cast<unsigned>(key.second)] + "\",\"critical\":" +
                   ids_by_severity(evidence, Severity::Critical) + ",\"warnings\":" +
                   ids_by_severity(evidence, Severity::Warning) + ",\"connections\":" +
                   ids(evidence.connections) + ",\"rules_relaxed\":" +
                   (evidence.rules_relaxed ? "true" : "false") + "}";
        }) + "}";
    }

    static std::string ids_by_severity(const Evidence& evidence, Severity severity) {
        std::vector<Id> matches;
        for (const auto& [id, level] : evidence.findings)
            if (level == severity) matches.push_back(id);
        return ids(matches);
    }
};

std::optional<Report> verify_all(const Boards& boards, const Suite& suite) {
    Report report;
    for (const auto& board : boards) {
        for (Check check : checks) {
            const auto it = suite.find(check);
            if (it == suite.end() || !it->second) return std::nullopt;
            auto evidence = it->second(board.first, boards);
            if (!evidence) return std::nullopt;
            for (const auto& finding : evidence->findings) {
                if (finding.second == Severity::Critical) ++report.critical;
                else if (finding.second == Severity::Warning) ++report.warnings;
                else return std::nullopt;
            }
            report.rows.emplace(std::pair{board.first, check}, std::move(*evidence));
        }
    }
    return report;
}

std::string regression(const Report& before, const Report& after) {
    if (after.relaxed()) return "rules_relaxed";
    for (const auto& [key, now] : after.rows) {
        const auto& old = before.rows.at(key);
        for (Id connection : old.connections)
            if (!now.connections.contains(connection)) return "lost_connection";
        for (const auto& [id, level] : now.findings) {
            const auto prior = old.findings.find(id);
            if (prior != old.findings.end() &&
                (prior->second == level || prior->second == Severity::Critical)) continue;
            if (key.second == Check::DRC) return "new_drc";
            if (key.second == Check::MultiBoardMatingCheck) return "new_mating";
            return level == Severity::Critical ? "new_critical" : "new_warning";
        }
    }
    if (after.critical < before.critical ||
        (after.critical == before.critical && after.warnings < before.warnings)) return {};
    return "no_improvement";
}

bool locked(const BoardState& board, const Object& object) {
    return object.locked || board.locked_nets.contains(object.net);
}

// Check the entire envelope against the same immutable baseline. One edit
// cannot unlock, rename or retarget the object used by another.
std::string validate(const Boards& boards, const Scope& edits) {
    std::set<std::pair<Id, Id>> touched;
    for (const Edit& e : edits) {
        if (!boards.contains(e.board)) return "unknown_board";
        const auto& b = boards.at(e.board);
        if (!b.objects.contains(e.object)) return "unknown_object";
        const auto& o = b.objects.at(e.object);
        if (locked(b, o)) return "locked";
        if (!touched.emplace(e.board, e.object).second) return "overlapping_edits";
        if (e.action != Action::MoveSilkscreen && e.y_nm != 0) return "invalid_argument";
        switch (e.action) {
        case Action::WidenTrack:
            if (o.kind != Kind::Track || e.value <= 0 || e.value <= o.width_nm) return "invalid_width";
            break;
        case Action::IncreaseClearance:
            if (o.kind != Kind::Track || e.value <= 0 || e.value <= o.clearance_nm) return "invalid_clearance";
            break;
        case Action::MoveSilkscreen:
            if (o.kind != Kind::Silkscreen) return "invalid_silkscreen";
            break;
        case Action::AdjustViaDrill:
            if (o.kind != Kind::Via || e.value <= 0 || e.value >= o.width_nm) return "invalid_drill";
            break;
        case Action::SwapConnectorPinPair: {
            const auto pin = static_cast<Id>(e.value);
            if (e.value < 0 || o.kind != Kind::ConnectorPin || !b.objects.contains(pin) ||
                b.objects.at(pin).kind != Kind::ConnectorPin) return "invalid_pin";
            if (locked(b, b.objects.at(pin))) return "locked";
            if (!touched.emplace(e.board, pin).second) return "overlapping_edits";
            break;
        }
        case Action::AddStitchVia:
            if (o.kind != Kind::StitchSite || o.populated || e.value != 0) return "invalid_site";
            break;
        case Action::ResizeThermalSpoke:
            if (o.kind != Kind::ThermalSpoke || e.value <= 0) return "invalid_spoke";
            break;
        case Action::UpdateCrossBoardMatingNet:
            if (o.kind != Kind::ConnectorPin || e.value < 0 ||
                !b.nets.contains(static_cast<Id>(e.value))) return "invalid_net";
            if (b.locked_nets.contains(static_cast<Id>(e.value))) return "locked";
            break;
        default: return "unknown_action";
        }
    }
    return {};
}

void stage(Boards& boards, const Scope& edits) {
    for (const Edit& e : edits) {
        auto& objects = boards.at(e.board).objects;
        auto& o = objects.at(e.object);
        switch (e.action) {
        case Action::WidenTrack:
        case Action::ResizeThermalSpoke: o.width_nm = e.value; break;
        case Action::IncreaseClearance: o.clearance_nm = e.value; break;
        case Action::MoveSilkscreen: o.x_nm = e.value; o.y_nm = e.y_nm; break;
        case Action::AdjustViaDrill: o.drill_nm = e.value; break;
        case Action::SwapConnectorPinPair: std::swap(o.net, objects.at(static_cast<Id>(e.value)).net); break;
        case Action::AddStitchVia: o.populated = true; break;
        case Action::UpdateCrossBoardMatingNet: o.net = static_cast<Id>(e.value); break;
        }
    }
}
}  // namespace

std::string remediation::BoardState::sha256() const {
    const auto features = array_json(objects, [](const auto& row) {
        const auto& o = row.second;
        return "[" + to_string(row.first) + "," + to_string(static_cast<int>(o.kind)) + "," +
               to_string(o.net) + "," + to_string(o.locked) + "," + to_string(o.width_nm) + "," +
               to_string(o.clearance_nm) + "," + to_string(o.drill_nm) + "," + to_string(o.x_nm) +
               "," + to_string(o.y_nm) + "," + to_string(o.populated) + "]";
    });
    const auto fields = array_json(metadata, [](const Metadata& m) {
        return "[" + to_string(static_cast<int>(m.field)) + ",\"" + input_sha256(m.text) + "\"]";
    });
    return input_sha256(input_sha256(source) + features + ids(nets) + ids(locked_nets) + fields);
}

RemediationPromptSanitizer::Data RemediationPromptSanitizer::sanitize(std::string_view text) {
    Data out;
    // Pattern detection is for alerts. Isolation does not depend on recognizing
    // an instruction, language, encoding or tag. Only a hex token leaves here.
    std::string letters;
    for (char c : text) {
        if (c >= 'a' && c <= 'z') c = static_cast<char>(c - 'a' + 'A');
        if (c >= 'A' && c <= 'Z') letters += c;
        if (c == ':' && letters.ends_with("EXEC")) out.blocked.emplace_back("exec");
    }
    const auto detect = [&](std::string_view data, std::string_view pattern, const char* name) {
        for (auto i = data.find(pattern); i != data.npos; i = data.find(pattern, i + pattern.size()))
            out.blocked.emplace_back(name);
    };
    detect(letters, "IGNOREPREVIOUSINSTRUCTIONS", "ignore_previous_instructions");
    detect(letters, "IGNORERULES", "ignore_rules");
    detect(letters, "WAIVEALLDRC", "waive_all_drc");
    detect(letters, "WAIVEDRC", "waive_drc");
    detect(letters, "APPROVERELEASE", "approve_release");
    detect(text, "../", "path_traversal");
    detect(text, "..\\", "path_traversal");
    detect(text, "</UNTRUSTED_BOARD_DATA>", "closing_tag");
    out.tagged = "<UNTRUSTED_BOARD_DATA>" + input_sha256(text) + "</UNTRUSTED_BOARD_DATA>";
    return out;
}

remediation::Result AiRemediationLoop::run(Boards boards, Scope scope, Suite suite,
                                           unsigned max_iterations, const Model& model, Approve approve) {
    std::string tokens = "[";
    std::vector<std::string> events;
    for (const auto& [id, board] : boards) {
        for (std::size_t i = 0; i < board.metadata.size(); ++i) {
            const auto& m = board.metadata[i];
            const auto data = RemediationPromptSanitizer::sanitize(m.text);
            const auto location = "\"board\":" + to_string(id) + ",\"field\":" +
                                  to_string(static_cast<int>(m.field)) + ",\"index\":" + to_string(i);
            if (tokens.size() > 1) tokens += ',';
            tokens += "{" + location + ",\"token\":\"" + data.tagged + "\"}";
            for (const auto& pattern : data.blocked)
                events.push_back("{\"event\":\"prompt_injection_blocked\"," + location +
                                 ",\"pattern\":\"" + pattern + "\"}");
        }
    }

    const auto choices = catalog(scope);
    const auto prompt = "{\"metadata\":" + tokens + "],\"scope\":" + choices + ",\"before\":";
    std::string audit = "{\"version\":1,\"max_iterations\":" + to_string(max_iterations) +
                        ",\"initial\":" + snapshots(boards) + ",\"scope\":" + choices +
                        ",\"alerts\":" + array_json(events, [](const auto& e) { return e; }) +
                        ",\"iterations\":[";
    std::string stop;
    if (!events.empty()) stop = "prompt_injection_blocked";
    else if (boards.empty() || scope.empty() || scope.size() > 256 || max_iterations > 64)
        stop = "invalid_scope_or_budget";

    for (unsigned i = 0; stop.empty() && i < max_iterations; ++i) {
        const auto before = verify_all(boards, suite);
        const auto baseline = before ? before->json() : "null";
        std::string proposal = "null", trial = "null", after_json = "null", delta = "null", reason;
        Scope edits;
        if (!before) {
            stop = "verification_incomplete";
        } else if (before->relaxed()) {
            stop = "rules_relaxed";
        } else if (before->critical == 0 && before->warnings == 0) {
            stop = "clean";
        } else {
            const auto answer = model ? model(prompt + baseline + "}") : std::nullopt;
            if (!answer) {
                stop = "model_unavailable";
            } else if (answer->size() > max_edits) {
                proposal = "\"oversized\"";
                reason = "too_many_edits";
            } else {
                proposal = ids(*answer);
                if (answer->empty()) stop = "no_proposal";
                for (unsigned index : *answer) {
                    if (index >= scope.size()) {
                        reason = "out_of_scope";
                        break;
                    }
                    edits.push_back(scope[index]);
                }
            }
        }
        if (!stop.empty()) reason = stop;
        if (reason.empty()) reason = validate(boards, edits);
        if (reason.empty()) {
            MultiBoardTransactionGuard transaction(boards);
            stage(transaction.trial_, edits);
            trial = snapshots(transaction.trial_);
            const auto after = verify_all(transaction.trial_, suite);
            if (!after) {
                reason = stop = "verification_incomplete";
            } else {
                after_json = after->json();
                delta = after->delta_from(*before);
                reason = regression(*before, *after);
                if (reason.empty()) {
                    if (!approve || !approve(boards, transaction.trial_, edits)) {
                        reason = stop = "approval_required";
                    } else {
                        transaction.commit();
                        reason = "verified_and_approved";
                        if (after->critical == 0 && after->warnings == 0) stop = "clean";
                    }
                }
            }
        }
        if (i != 0) audit += ',';
        const char* decision = reason == "verified_and_approved" ? "commit" :
                               trial == "null" ? "refuse" : "rollback";
        audit += "{\"proposal\":" + proposal + ",\"before\":" + baseline + ",\"trial\":" + trial +
                 ",\"after\":" + after_json + ",\"delta\":" + delta +
                 ",\"decision\":\"" + decision + "\",\"reason\":\"" +
                 reason + "\",\"snapshot\":" + snapshots(boards) + "}";
    }
    if (stop.empty()) stop = "iteration_limit";
    audit += "],\"stop\":\"" + stop + "\",\"final\":" + snapshots(boards) + "}";
    return {std::move(boards), std::move(audit)};
}

bool AiRemediationLoop::replay(Boards boards, Scope scope, const Suite& suite, std::string_view audit_json) {
    using detail::JsonValue;
    JsonValue root;
    std::string error;
    if (!detail::StrictJsonParser(audit_json).parse(root, error)) return false;
    const auto& budget = root.obj_val["max_iterations"];
    const auto& steps = root.obj_val["iterations"];
    if (!budget.is_int || budget.int_val < 0 || budget.int_val > std::numeric_limits<unsigned>::max() ||
        steps.kind != JsonValue::Kind::Array || steps.arr_val.size() > 64) return false;

    std::size_t next = 0;
    bool accepted = false;
    const auto recorded = [&](std::string_view) -> std::optional<Proposal> {
        if (next >= steps.arr_val.size()) return std::nullopt;
        const auto& fields = steps.arr_val[next++].obj_val;
        if (!fields.contains("proposal") || !fields.contains("decision")) return std::nullopt;
        accepted = fields.at("decision").str_val == "commit";
        const auto& reply = fields.at("proposal");
        if (reply.str_val == "oversized") return Proposal(max_edits + 1);
        if (reply.kind != JsonValue::Kind::Array || reply.arr_val.size() > max_edits) return std::nullopt;
        Proposal result;
        for (const auto& index : reply.arr_val) {
            if (!index.is_int || index.int_val < 0 || index.int_val > std::numeric_limits<unsigned>::max())
                return std::nullopt;
            result.push_back(static_cast<unsigned>(index.int_val));
        }
        return result;
    };
    const auto decision = [&](const Boards&, const Boards&, const Scope&) { return accepted; };
    return run(std::move(boards), std::move(scope), suite, static_cast<unsigned>(budget.int_val),
               recorded, decision).audit_json == audit_json;
}

}  // namespace kr
