// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#include "kr/ai_answer_verifier.hpp"
#include "kr/ai_tool_orchestrator.hpp"

#include "kr/board_input.hpp"
#include "kr/current_sizing.hpp"
#include "ai_answer_decode.hpp"

#include <algorithm>
#include <cmath>
#include <exception>
#include <map>
#include <set>

namespace kr::activity {
namespace {
using Json = detail::JsonValue;
using answer_detail::Rows;
using answer_detail::max_bytes;
using answer_detail::max_items;
using answer_detail::max_rows;
using answer_detail::proposal;
using answer_detail::role;

bool digest(std::string_view s) {
    return s.size() == 64 && s.find_first_not_of("0123456789abcdef") == s.npos;
}

// No free text, escapes, control characters or instruction fields enter the
// decoder table, query arguments or display. Reject an unsafe ID intact.
bool identifier(std::string_view s) {
    constexpr auto alphabet = "abcdefghijklmnopqrstuvwxyzABCDEFGHIJKLMNOPQRSTUVWXYZ0123456789_./+-";
    return !s.empty() && s.size() <= 96 && s.find_first_not_of(alphabet) == s.npos;
}

bool valid(const AnswerRow& row) {
    if (const auto* p = std::get_if<PartValue>(&row.item))
        return identifier(p->ref) && identifier(p->value);
    if (const auto* c = std::get_if<Connection>(&row.item))
        return (c->kind == Connection::Kind::pad || c->kind == Connection::Kind::pin) &&
               identifier(c->ref) && identifier(c->number) && identifier(c->net);
    if (const auto* n = std::get_if<NetValue>(&row.item))
        return identifier(n->net) && identifier(n->unit) && n->value >= 0 &&
               (n->kind == NetValue::Kind::copper_loss
                    ? n->current_ma > 0 && n->thickness_um > 0
                    : (n->kind == NetValue::Kind::width || n->kind == NetValue::Kind::clearance) &&
                      !n->current_ma && !n->thickness_um);
    if (const auto* f = std::get_if<SheetClaim>(&row.item))
        return (f->kind == SheetClaim::Kind::fault || (!row.prerequisite &&
                (f->kind == SheetClaim::Kind::check_power_pin || f->kind == SheetClaim::Kind::check_signal_pin))) &&
               identifier(f->id) && identifier(f->ref) && identifier(f->pin) && identifier(f->net) &&
               digest(f->document_sha256) && digest(f->page_sha256) && f->page > 0;
    const auto& check = std::get<CheckOpens>(row.item);
    return !row.prerequisite && identifier(check.net) && digest(check.selection_sha256);
}

bool valid_turn(const AnswerTurn& t) {
    Inspector reader;
    return digest(t.id) && digest(t.revision_sha256) && digest(t.rules_sha256) &&
           digest(t.grant_sha256) && identifier(t.selected.name) &&
           t.project.find_first_not_of("/\\") < 2 &&
           !reader.query(t.selected, t.selected.revision, t.project).empty() &&
           t.rows.size() <= max_rows && std::all_of(t.rows.begin(), t.rows.end(), valid);
}

std::string pin_class(const SheetClaim& claim) {
    return claim.kind == SheetClaim::Kind::check_power_pin ? "power" : "signal";
}

// A closed grammar. The only variable symbols are indices into this turn's
// table. No schema or regular expression comes from the model or the project.
struct Grammar {
    std::string start, refusal;
    std::vector<std::string> symbols;

    explicit Grammar(const AnswerTurn& turn) {
        const auto header = "{\"turn\":\"" + turn.id + "\",";
        start = header + "\"items\":[";
        refusal = header + "\"refuse\":true}";
        for (const auto& row : turn.rows)
            symbols.push_back("{\"" + role(row) + "\":" + std::to_string(symbols.size()) + "}");
    }

    bool prefix(std::string_view s) const {
        if (refusal.starts_with(s)) return true;
        if (symbols.empty()) return false;
        if (!s.starts_with(start)) return start.starts_with(s);
        s.remove_prefix(start.size());
        for (std::size_t count = 0; count < max_items; ++count) {
            const auto before = s.size();
            for (const auto& symbol : symbols) {
                if (symbol.starts_with(s)) return true;
                if (s.starts_with(symbol)) {
                    s.remove_prefix(symbol.size());
                    break;
                }
            }
            if (s.size() == before) return false;
            if (std::string_view("]}").starts_with(s)) return true;
            if (!s.starts_with(',')) return false;
            s.remove_prefix(1);
        }
        return false;
    }
};

std::optional<AnswerTurn> snapshot(const Inspector& inspector, const AnswerHost::Current& current) {
    if (!inspector.assistant_enabled() || !current) return {};
    try {
        return current();
    } catch (const std::exception&) {
        return {};
    }
}

std::string generate(const Inspector& inspector, const AnswerHost& host, const AnswerTurn& turn) {
    const Grammar grammar(turn);
    std::string frame;
    const auto allowed = [&](std::string_view token) {
        return !token.empty() && token.size() <= max_bytes - frame.size() &&
               grammar.prefix(frame + std::string(token));
    };
    while (!frame.ends_with("]}") && frame != grammar.refusal) {
        auto token = host.next(turn.id, turn.rows, frame, allowed);
        if (!allowed(token) || snapshot(inspector, host.current) != turn) return {};
        frame += token;
    }
    return frame;
}

// Build one strict batch from host IDs, never from model strings. Check the
// exact returned fields too. In particular a net leaf can resolve to a
// different, hierarchical name.
using Fields = std::map<std::string, std::string>;
struct Query {
    std::string type;
    Fields fields;
};

Query query_for(const AnswerRow& row) {
    if (const auto* p = std::get_if<PartValue>(&row.item))
        return {"part", {{"ref", p->ref}, {"value", p->value}}};
    if (const auto* c = std::get_if<Connection>(&row.item)) {
        const bool pad = c->kind == Connection::Kind::pad;
        return {pad ? "pcb_pad" : "pin_net", {{"ref", c->ref}, {pad ? "pad" : "pin", c->number},
                                              {"net", c->net}}};
    }
    if (const auto* f = std::get_if<SheetClaim>(&row.item))
        return {"pin_net", {{"ref", f->ref}, {"pin", f->pin}, {"net", f->net}}};
    const auto* n = std::get_if<NetValue>(&row.item);
    return {"net", {{"net", n ? n->net : std::get<CheckOpens>(row.item).net}}};
}

bool matches(const Json& value, const Fields& fields) {
    for (const auto& [key, expected] : fields) {
        const auto it = value.obj_val.find(key);
        if (it == value.obj_val.end() || it->second.str_val != expected) return false;
    }
    return true;
}

bool integer(const Json& value, long long expected) {
    return value.is_int && value.int_val == expected;
}

std::string check_design(const AnswerTurn& turn, const AnswerHost& host, const Rows& rows,
                         KiCadDesignRules& rules) {
    const bool part = turn.selected.subject == Subject::footprint;
    std::vector<Query> queries{{part ? "part" : "net", {{part ? "ref" : "net", turn.selected.name}}}};
    for (auto index : rows) queries.push_back(query_for(turn.rows[index]));
    const auto claim_id = [&](std::size_t i) { return i ? std::to_string(rows[i - 1]) : "selection"; };
    std::string claims = "[";
    for (std::size_t i = 0; i < queries.size(); ++i) {
        const auto& q = queries[i];
        if (claims.size() > 1) claims += ',';
        claims += "{\"type\":\"" + q.type + "\",\"claim_id\":\"" + claim_id(i) + "\"";
        if (q.type == "part" || q.type == "net") claims += ",\"source\":\"pcb\"";
        for (const auto& [key, value] : q.fields) claims += ",\"" + key + "\":\"" + value + "\"";
        claims += '}';
    }
    claims += ']';
    if (!host.query) return "The local checker is unavailable.";
    const auto reply = host.query({"-B", "tools/design_query_mcp.py", "--project=" + turn.project,
                                   "verify_claims", "--strict", "--claims", claims});
    Json root;
    std::string error;
    auto& data = root.obj_val;
    if (reply.size() > 65536 || !detail::StrictJsonParser(reply).parse(root, error) ||
        !matches(root, {{"schema", "hyperroute-design-query"}, {"operation", "verify_claims"},
                        {"status", "ok"}, {"input_manifest_sha256", turn.selected.manifest}}) ||
        !integer(data["schema_version"], 1) || data["truncated"].kind != Json::Kind::Bool ||
        data["truncated"].bool_val || data["results"].arr_val.size() != queries.size())
        return "The design evidence is missing, incomplete or stale.";
    int boards = 0, projects = 0;
    for (auto& file : data["input_files"].arr_val) {
        if (file.obj_val["role"].str_val == "project") {
            if (++projects != 1 || file.obj_val["sha256"].str_val != turn.rules_sha256)
                return "The project rules changed.";
        }
        if (file.obj_val["role"].str_val != "pcb") continue;
        if (file.obj_val["sha256"].str_val != turn.revision_sha256) return "The board changed.";
        ++boards;
    }
    if (boards != 1) return "The board revision is ambiguous.";
    for (std::size_t i = 0; i < queries.size(); ++i) {
        auto& result = data["results"].arr_val[i];
        const auto& q = queries[i];
        if (!integer(result.obj_val["index"], static_cast<long long>(i)) ||
            !matches(result, {{"claim_id", claim_id(i)}, {"type", q.type}}))
            return "The citation does not match the query.";
        if (result.obj_val["status"].str_val == "refuted") return "The design refutes the claim.";
        if (result.obj_val["status"].str_val != "confirmed" || !matches(result.obj_val["evidence"], q.fields))
            return "The design does not confirm the exact objects and values.";
    }
    if (std::any_of(rows.begin(), rows.end(), [&](auto i) {
            return std::holds_alternative<NetValue>(turn.rows[i].item);
        })) {
        Json project;
        if (projects != 1 || host.project_rules.size() > 1024 * 1024 ||
            input_sha256(host.project_rules) != turn.rules_sha256 ||
            !detail::StrictJsonParser(host.project_rules).parse(project, error))
            return "The project rules are missing, invalid or stale.";
        rules = parse_kicad_project_rules(host.project_rules);
        std::set<std::string> names;
        for (const auto& cls : rules.net_classes)
            if (!names.insert(cls.name).second) return "The net class is ambiguous.";
    }
    return {};
}

std::string check_value(const AnswerHost& host, const KiCadDesignRules& rules, const NetValue& n) {
    // Follow the class priority order. Do not use the router's fallback
    // dimensions as evidence of a value in the project.
    auto classes = rules.net_classes_for_net(n.net);
    classes.push_back("Default");
    std::optional<double> dimension;
    for (const auto& name : classes) {
        const auto* cls = rules.find_net_class(name);
        if (!cls) return "The net class is missing.";
        dimension = n.kind == NetValue::Kind::clearance ? cls->clearance_um : cls->track_width_um;
        if (dimension) break;
    }
    if (!dimension || !std::isfinite(*dimension) || *dimension <= 0) return "The class dimension is unavailable.";
    if (n.kind != NetValue::Kind::copper_loss) {
        if (n.unit != "um" || *dimension != n.value) return "The rule value or unit differs.";
        return {};
    }
    if (host.solver_expired && host.solver_expired()) return "The solver timed out.";
    const auto loss = compute_resistive_loss(n.current_ma / 1000.0, *dimension, n.thickness_um, 25, 10);
    if (host.solver_expired && host.solver_expired()) return "The solver timed out.";
    if (!loss.resolved || !std::isfinite(loss.loss_w_per_m)) return "The solver has no result.";
    if (n.unit != "uW/m" || std::round(loss.loss_w_per_m * 1e6) != n.value)
        return "The loss estimate or unit differs.";
    return {};
}

std::string check_source(const AnswerHost& host, const AnswerTurn& t, const AnswerRow& row,
                         const KiCadDesignRules& rules) {
    if (const auto* n = std::get_if<NetValue>(&row.item)) return check_value(host, rules, *n);
    const auto* f = std::get_if<SheetClaim>(&row.item);
    const auto* check = std::get_if<CheckOpens>(&row.item);
    if (!f && !check) return {};
    if (!host.evidence) return "The local source is unavailable.";
    const auto reply = host.evidence(row);
    Json root;
    std::string error;
    if (reply.size() > 4096 || !detail::StrictJsonParser(reply).parse(root, error) ||
        !matches(root, {{"turn", t.id}, {"revision_sha256", t.revision_sha256}}))
        return "The source is missing or stale.";
    if (f) {
        if (!matches(root, {{"id", f->id}, {"ref", f->ref}, {"pin", f->pin}, {"net", f->net},
                            {"document_sha256", f->document_sha256}, {"page_sha256", f->page_sha256}}) ||
            !integer(root.obj_val["page"], f->page)) return "The citation or page differs.";
        if (f->kind == SheetClaim::Kind::fault) {
            if (!matches(root, {{"page_check", "verified"}, {"circuit_check", "holds"}, {"status", "confirmed"}}))
                return "The page or circuit condition is unproven.";
        } else if (!matches(root, {{"status", "review"}, {"class", pin_class(*f)}})) {
            return "The pin class lacks local evidence.";
        }
    } else if (!matches(root, {{"net", check->net}, {"selection_sha256", check->selection_sha256},
                               {"status", "resolved"}})) {
        return "The open connections are ambiguous or stale.";
    }
    return {};
}

// Render only the checked host fields. Neither a checker reason nor a model
// fragment is display text. All string substitutions passed identifier or digest.
std::string render(const AnswerRow& row) {
    if (const auto* p = std::get_if<PartValue>(&row.item))
        return "PCB value of " + p->ref + " = " + p->value;
    if (const auto* c = std::get_if<Connection>(&row.item))
        return c->ref + (c->kind == Connection::Kind::pad ? " pad " : " pin ") + c->number +
               " connects to " + c->net;
    if (const auto* n = std::get_if<NetValue>(&row.item)) {
        const auto value = std::to_string(n->value) + " " + n->unit;
        if (n->kind == NetValue::Kind::copper_loss)
            return n->net + " estimated loss at class width, " + std::to_string(n->current_ma) +
                   " mA, " + std::to_string(n->thickness_um) + " um copper, 25 C ambient and 10 C rise = " + value;
        return n->net + (n->kind == NetValue::Kind::width ? " class width = " : " class clearance = ") + value;
    }
    if (const auto* f = std::get_if<SheetClaim>(&row.item)) {
        const auto label = f->kind == SheetClaim::Kind::fault ? "Condition " + f->id + " holds for " :
                           "Check the " + pin_class(*f) + " class from " + f->id + " for ";
        return label + f->ref + " pin " + f->pin + " on " + f->net + ", document " + f->document_sha256 +
               ", page " + std::to_string(f->page) + " " + f->page_sha256;
    }
    const auto& c = std::get<CheckOpens>(row.item);
    return "Check open connections on " + c.net + " in selection " + c.selection_sha256;
}

std::string unknown(const std::string& reason) {
    return "{\"status\":\"unknown\",\"reason\":\"" + reason + "\"}";
}

std::string report(const AnswerTurn& turn, const Rows& rows) {
    std::string facts, required, proposals;
    for (auto i : rows) {
        const auto& row = turn.rows[i];
        auto& list = row.prerequisite ? required : proposal(row) ? proposals : facts;
        if (!list.empty()) list += ',';
        list += "\"" + render(row) + "\"";
    }
    return "{\"status\":\"review\",\"turn\":\"" + turn.id + "\",\"manifest\":\"" + turn.selected.manifest +
           "\",\"revision_sha256\":\"" + turn.revision_sha256 + "\",\"rules_sha256\":\"" + turn.rules_sha256 +
           "\",\"verified_facts\":[" + facts + "],\"verified_prerequisites\":[" + required +
           "],\"unverified_proposals\":[" + proposals + "]}";
}

std::string verify(const Inspector& inspector, const AnswerHost& host, const AnswerTurn& turn) {
    if (!valid_turn(turn) || !host.next) return unknown("Invalid selection, grant or answer table.");
    const auto rows = answer_detail::decode(generate(inspector, host, turn), turn);
    if (!rows) return unknown("Unsupported answer or object ID.");
    if (rows->empty()) return "{\"status\":\"refused\"}";
    KiCadDesignRules rules;
    const auto issue = check_design(turn, host, *rows, rules);
    if (!issue.empty()) return unknown(issue);
    for (auto i : *rows) {
        if (snapshot(inspector, host.current) != turn) return unknown("The turn changed.");
        const auto reason = check_source(host, turn, turn.rows[i], rules);
        if (!reason.empty()) return unknown(reason);
    }
    return report(turn, *rows);
}
}  // namespace

AnswerReview CircuitAdvisorBridge::answer(const Inspector& inspector, const AnswerHost& host) {
    AnswerReview review;
    review.turn_ = snapshot(inspector, host.current);
    if (review.turn_) {
        try {
            review.report_ = verify(inspector, host, *review.turn_);
        } catch (const std::exception&) {
            review.report_ = unknown("The local check failed.");
        }
        if (snapshot(inspector, host.current) != review.turn_) review.reject();
    }
    return review;
}

std::string AnswerReview::display(const Inspector& inspector, const AnswerHost::Current& current) const {
    if (!turn_ || snapshot(inspector, current) != turn_)
        return unknown("The turn is unavailable, stale or rejected.");
    return report_;
}

void AnswerReview::reject() {
    turn_.reset();
    report_.clear();
}
}  // namespace kr::activity

namespace kr::ai {
// Check each display label against the object that the tool selected.
// The board index also distinguishes duplicate physical pad numbers.
bool verified_targets(const EngineeringEvidence& row, const EngineeringHost& host, const EngineeringCall& call) {
    const auto& b = host.board;
    if (row.targets.empty() || row.targets.size() != row.citations.size()) return false;
    for (std::size_t i = 0; i < row.targets.size(); ++i) {
        const auto& t = row.targets[i];
        std::string name;
        if (t.kind == "pad") {
            if (t.index >= b.pads.size()) return false;
            const auto& p = b.pads[t.index];
            if (p.ref != t.ref || p.pin != t.pin || !t.position ||
                t.position->x != p.pos.x || t.position->y != p.pos.y ||
                (p.net >= 0 ? b.nets.at(p.net).name != t.net : !t.net.empty())) return false;
            if (std::holds_alternative<Topology>(call)) {
                auto it = row.facts.fields.find("net_" + std::to_string(i + 1));
                if (it == row.facts.fields.end() || it->second != t.net) return false;
            }
            name = p.ref + ".pin" + p.pin;
        } else if (t.kind == "component") {
            const auto* part = std::get_if<Derating>(&call);
            if (!part || part->mission != t.index || t.index >= host.missions.size() ||
                host.missions[t.index].reference != t.ref) return false;
            name = t.ref;
        } else if (t.kind == "datasheet") {
            const auto* sheet = std::get_if<Datasheet>(&call);
            if (!sheet || !host.lookup) return false;
            const auto source = host.lookup(*sheet);
            if (!source || sheet->part != t.index || source->key.part != t.index || source->key.table != sheet->table ||
                source->key.row != sheet->row || source->file != t.file || source->page != t.page) return false;
            if (const auto* value = std::get_if<ai_reasoning::Quantity>(&source->value)) {
                const auto it = row.facts.numbers.find(source->field);
                if (it == row.facts.numbers.end() || it->second.unit != value->unit ||
                    it->second.value != value->value) return false;
            } else {
                const auto it = row.facts.fields.find(source->field);
                if (it == row.facts.fields.end() || it->second != std::get<std::string>(source->value)) return false;
            }
            name = t.file + " p." + std::to_string(t.page);
        } else {
            const auto* circuit = std::get_if<NgspiceProbe>(&call);
            const auto* edit = std::get_if<DrcCopy>(&call);
            const auto* trace = std::get_if<TraceImpedance>(&call);
            if (!((t.kind == "circuit" && circuit && circuit->circuit == t.index) ||
                  (t.kind == "edit" && edit && edit->edit == t.index) ||
                  (t.kind == "wire" && t.index < b.fixed_wires.size()) ||
                  (t.kind == "keepout" && t.index < b.keepouts.size()) ||
                  (t.kind == "trace" && trace && trace->trace == t.index && t.index < host.traces.size()))) return false;
            name = t.kind + ":" + std::to_string(t.index);
        }
        if (row.citations[i] != "[" + name + "]") return false;
    }
    return true;
}
}  // namespace kr::ai
