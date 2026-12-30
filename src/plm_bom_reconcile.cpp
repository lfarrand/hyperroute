// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#include "kr/plm_bom_reconcile.hpp"

#include "assembly_csv.hpp"
#include "kr/input_sha256.hpp"
#include "strict_json.hpp"

#include <algorithm>
#include <charconv>
#include <limits>
#include <set>
#include <stdexcept>
#include <utility>

namespace kr {
namespace {

using Json = detail::JsonValue;
using Kind = Json::Kind;
using Line = PlmBomLine;
using Strings = std::vector<std::string>;

const Strings columns{"bom_revision", "line_id", "ipn", "revision", "value", "manufacturer", "mpn",
                      "aml", "refdes", "quantity", "variant", "dnp", "unit_cost_micros",
                      "lead_time_days", "lifecycle"};

void check_text(std::string_view text, std::string_view field, bool allow_empty = false) {
    if ((!allow_empty && text.empty()) || text.starts_with(' ') || text.ends_with(' ') ||
        std::any_of(text.begin(), text.end(), [](unsigned char c) { return c < 32; }))
        throw std::invalid_argument("Missing or invalid " + std::string(field));
}

// All payload strings pass check_text before serialization.
std::string quote(std::string_view text) {
    std::string out = "\"";
    for (char c : text) {
        if (c == '"' || c == '\\') out += '\\';
        out += c;
    }
    return out + '"';
}

std::string array_json(const Strings& values) {
    std::string out = "[";
    for (const auto& value : values) {
        if (out.size() > 1) out += ',';
        out += quote(value);
    }
    return out + ']';
}

std::string csv_row(const Strings& cells) {
    std::string out;
    for (const auto& cell : cells) {
        if (!out.empty()) out += ',';
        out += '"';
        for (char c : cell) {
            if (c == '"') out += '"';
            out += c;
        }
        out += '"';
    }
    return out + '\n';
}

Strings cells(const Line& line) {
    return {line.line_id, line.ipn, line.revision, line.value, line.manufacturer, line.mpn,
            array_json(line.aml), array_json(line.refdes), std::to_string(line.quantity),
            line.variant, line.dnp ? "true" : "false", std::to_string(line.unit_cost_micros),
            std::to_string(line.lead_time_days), line.lifecycle};
}

std::string line_json(const Line* line) {
    if (!line) return "null";
    std::string out = "{";
    const auto values = cells(*line);
    for (std::size_t i = 0; i < values.size(); ++i) {
        if (i) out += ',';
        const auto& key = columns[i + 1];
        out += quote(key) + ':';
        const bool literal = key == "aml" || key == "refdes" || key == "quantity" ||
                             key == "dnp" || key == "unit_cost_micros" || key == "lead_time_days";
        out += literal ? values[i] : quote(values[i]);
    }
    return out + '}';
}

Json parse(std::string_view bytes) {
    Json value;
    std::string error;
    if (!detail::StrictJsonParser(bytes).parse(value, error))
        throw std::invalid_argument("Invalid BOM JSON: " + error);
    return value;
}

const Json& field(const Json& obj, const char* key, Kind kind) {
    const auto it = obj.obj_val.find(key);
    if (it == obj.obj_val.end() || it->second.kind != kind)
        throw std::invalid_argument(std::string("Missing or invalid ") + key);
    return it->second;
}

Strings strings(const Json& array) {
    if (array.kind != Kind::Array) throw std::invalid_argument("Expected a BOM array");
    Strings result;
    for (const auto& item : array.arr_val) {
        if (item.kind != Kind::String) throw std::invalid_argument("Expected a BOM string");
        result.push_back(item.str_val);
    }
    return result;
}

template<class T>
T number(std::string_view text) {
    T value{};
    const auto end = text.data() + text.size();
    const auto result = std::from_chars(text.data(), end, value);
    if (result.ec != std::errc{} || result.ptr != end)
        throw std::invalid_argument("Invalid BOM integer");
    return value;
}

Line read_line(const Strings& row) {
    if (row.size() != columns.size() || (row[11] != "true" && row[11] != "false"))
        throw std::invalid_argument("Invalid BOM row or DNP flag");
    return {row[1], row[2], row[3], row[4], row[5], row[6], strings(parse(row[7])),
            strings(parse(row[8])), number<int>(row[9]), row[10], row[11] == "true",
            number<std::int64_t>(row[12]), number<int>(row[13]), row[14]};
}

void normalize(Strings& values, const char* name) {
    for (const auto& value : values) check_text(value, name);
    std::sort(values.begin(), values.end());
    if (std::adjacent_find(values.begin(), values.end()) != values.end())
        throw std::invalid_argument("Duplicate " + std::string(name));
}

using Placements = std::set<std::pair<std::string, std::string>>;

bool unique_refs(Placements& seen, const Line& line) {
    for (const auto& ref : line.refdes)
        if (!seen.emplace(line.variant, ref).second) return false;
    return true;
}

}  // namespace

PlmBomSnapshot::PlmBomSnapshot(std::string revision, std::vector<Line> lines)
    : revision_(std::move(revision)) {
    check_text(revision_, "bom_revision");
    Placements seen;
    for (auto& line : lines) {
        check_text(line.line_id, "line_id");
        check_text(line.ipn, "ipn");
        check_text(line.revision, "revision");
        check_text(line.value, "value", true);
        check_text(line.manufacturer, "manufacturer");
        check_text(line.mpn, "mpn");
        check_text(line.variant, "variant", true);
        check_text(line.lifecycle, "lifecycle");
        normalize(line.aml, "AML entry");
        normalize(line.refdes, "RefDes");
        if (line.quantity <= 0 || static_cast<std::size_t>(line.quantity) != line.refdes.size())
            throw std::invalid_argument("Quantity/RefDes mismatch on " + line.line_id);
        if (!unique_refs(seen, line))
            throw std::invalid_argument("Duplicate RefDes on " + line.line_id);
        if (line.unit_cost_micros < 0 || line.lead_time_days < 0)
            throw std::invalid_argument("Negative unit cost or lead time on " + line.line_id);
        if (!lines_.try_emplace(line.line_id, std::move(line)).second)
            throw std::invalid_argument("Ambiguous line_id " + line.line_id);
    }
    sha256_ = input_sha256(json());
}

std::string PlmBomSnapshot::json() const {
    std::string out = "{\"bom_revision\":" + quote(revision_) + ",\"lines\":[";
    for (const auto& [id, line] : lines_) {
        if (out.back() != '[') out += ',';
        out += line_json(&line);
    }
    return out + "]}\n";
}

std::string PlmBomSnapshot::csv() const {
    std::string out = csv_row(columns);
    if (lines_.empty()) {
        Strings row(columns.size());
        row.front() = revision_;
        return out + csv_row(row);
    }
    for (const auto& [id, line] : lines_) {
        auto row = cells(line);
        row.insert(row.begin(), revision_);
        out += csv_row(row);
    }
    return out;
}

PlmBomSnapshot PlmBomSnapshot::from_csv(std::string_view bytes) {
    const auto rows = detail::read_csv(bytes, "PLM BOM");
    if (rows.size() < 2 || rows.front() != columns || rows[1].size() != columns.size())
        throw std::invalid_argument("Invalid BOM CSV header or missing revision");
    const auto& revision = rows[1][0];
    std::vector<Line> lines;
    for (std::size_t i = 1; i < rows.size(); ++i) {
        const auto& row = rows[i];
        if (row.front() != revision) throw std::invalid_argument("Mixed BOM revisions");
        if (rows.size() == 2 && std::all_of(row.begin() + 1, row.end(),
                                           [](const auto& cell) { return cell.empty(); })) break;
        lines.push_back(read_line(row));
    }
    PlmBomSnapshot result(revision, std::move(lines));
    result.sha256_ = input_sha256(bytes);
    return result;
}

PlmBomSnapshot PlmBomSnapshot::from_json(std::string_view bytes) {
    const auto root = parse(bytes);
    if (root.obj_val.size() != 2) throw std::invalid_argument("Invalid BOM snapshot fields");
    const auto& revision = field(root, "bom_revision", Kind::String).str_val;
    std::vector<Line> lines;
    for (const auto& obj : field(root, "lines", Kind::Array).arr_val) {
        if (obj.obj_val.size() != columns.size() - 1)
            throw std::invalid_argument("Invalid BOM line fields");
        const auto text = [&](const char* key) { return field(obj, key, Kind::String).str_val; };
        const auto integer = [&](const char* key) {
            const auto& value = field(obj, key, Kind::Number);
            if (!value.is_int) throw std::invalid_argument("Expected integer " + std::string(key));
            return value.int_val;
        };
        const auto count = [&](const char* key) {
            const auto value = integer(key);
            if (value < 0 || value > std::numeric_limits<int>::max())
                throw std::invalid_argument("Out of range " + std::string(key));
            return static_cast<int>(value);
        };
        lines.push_back({text("line_id"), text("ipn"), text("revision"), text("value"),
                         text("manufacturer"), text("mpn"), strings(field(obj, "aml", Kind::Array)),
                         strings(field(obj, "refdes", Kind::Array)), count("quantity"), text("variant"),
                         field(obj, "dnp", Kind::Bool).bool_val, integer("unit_cost_micros"),
                         count("lead_time_days"), text("lifecycle")});
    }
    PlmBomSnapshot result(revision, std::move(lines));
    result.sha256_ = input_sha256(bytes);
    return result;
}

namespace {

const Line* lookup(const PlmBomSnapshot& snapshot, const std::string& id) {
    const auto it = snapshot.lines().find(id);
    return it == snapshot.lines().end() ? nullptr : &it->second;
}

bool same(const Line* a, const Line* b) {
    return a && b ? *a == *b : a == b;
}

std::set<std::string> line_ids(const PlmBomSnapshot& baseline, const PlmBomSnapshot& released,
                               const PlmBomSnapshot& candidate) {
    std::set<std::string> ids;
    for (const auto* snapshot : {&baseline, &released, &candidate})
        for (const auto& [id, line] : snapshot->lines()) ids.insert(id);
    return ids;
}

std::string action(const Line* before, const Line* after) {
    if (same(before, after)) return "NO_CHANGE";
    if (!before) return "ADD";
    if (!after) return "REMOVE";
    if (before->revision != after->revision || before->ipn != after->ipn ||
        before->value != after->value) return "REVISE_REV";
    if (before->quantity != after->quantity || before->refdes != after->refdes ||
        before->variant != after->variant || before->dnp != after->dnp) return "REVISE_QTY";
    if (before->manufacturer != after->manufacturer || before->mpn != after->mpn ||
        before->aml != after->aml) return "UPDATE_AML";
    return "REVISE_REV";  // Cost, lead time or lifecycle only.
}

Strings changed_fields(const Line* before, const Line* after) {
    if (!before || !after) return before == after ? Strings{} : Strings{"presence"};
    const auto a = cells(*before);
    const auto b = cells(*after);
    Strings fields;
    for (std::size_t i = 0; i < a.size(); ++i)
        if (a[i] != b[i]) fields.push_back(columns[i + 1]);
    return fields;
}

struct Totals {
    std::int64_t cost = 0;
    int lead = 0;

    void add(const Line* line) {
        if (!line || line->dnp) return;
        if (line->unit_cost_micros > (std::numeric_limits<std::int64_t>::max() - cost) / line->quantity)
            throw std::overflow_error("PLM BOM cost overflow");
        cost += line->unit_cost_micros * line->quantity;
        lead = std::max(lead, line->lead_time_days);
    }
};

std::string provenance(const PlmBomSnapshot& snapshot) {
    return "{\"bom_revision\":" + quote(snapshot.revision()) +
           ",\"sha256\":" + quote(snapshot.sha256()) + '}';
}

std::string decision_json(const PlmConflictAcknowledgement& decision) {
    return "{\"line_id\":" + quote(decision.line_id) +
           ",\"conflict_sha256\":" + quote(decision.conflict_sha256) +
           ",\"resolution\":" + quote(decision.resolution) +
           ",\"reviewer_id\":" + quote(decision.reviewer_id) +
           ",\"sequence\":" + std::to_string(decision.sequence) + '}';
}

}  // namespace

PlmBomReconciler::PlmBomReconciler(PlmBomSnapshot approved_baseline, PlmBomSnapshot plm_released_export,
                                   PlmBomSnapshot engineering_candidate)
    : baseline_(std::move(approved_baseline)), released_(std::move(plm_released_export)),
      candidate_(std::move(engineering_candidate)) {
    if (baseline_.revision() != released_.revision())
        throw std::invalid_argument("STALE_BASELINE: expected " + baseline_.revision() +
                                    ", PLM exported " + released_.revision());
    const auto binding = baseline_.sha256() + released_.sha256() + candidate_.sha256();
    for (const auto& id : line_ids(baseline_, released_, candidate_)) {
        const auto* current = lookup(released_, id);
        // Even a production-only change would be overwritten by a full candidate import.
        if (!same(current, lookup(baseline_, id)) && !same(current, lookup(candidate_, id)))
            conflicts_.emplace(id, input_sha256(binding + id));
    }
}

void PlmBomReconciler::validate(const PlmConflictAcknowledgement& decision) const {
    const auto conflict = conflicts_.find(decision.line_id);
    if (conflict == conflicts_.end() || conflict->second != decision.conflict_sha256)
        throw std::invalid_argument("Unknown or stale PLM conflict");
    check_text(decision.reviewer_id, "reviewer_id");
    if (decision.sequence <= 0 || (decision.resolution != "KEEP_PLM" &&
        decision.resolution != "USE_ENGINEERING" && decision.resolution != "REVOKE"))
        throw std::invalid_argument("Invalid PLM resolution or sequence");
    const auto previous = decisions_.find(decision.line_id);
    if (previous != decisions_.end()) {
        if (previous->second == decision) return;
        if (previous->second.sequence >= decision.sequence)
            throw std::invalid_argument("Stale or contradictory PLM acknowledgement");
    }
}

void PlmBomReconciler::acknowledge(const PlmConflictAcknowledgement& decision) {
    validate(decision);
    decisions_.insert_or_assign(decision.line_id, decision);
}

void PlmBomReconciler::import_acknowledgements(std::string_view json) {
    const auto array = parse(json);
    if (array.kind != Kind::Array) throw std::invalid_argument("Expected PLM acknowledgement array");
    auto next = decisions_;
    std::set<std::string> seen;
    for (const auto& obj : array.arr_val) {
        const auto& sequence = field(obj, "sequence", Kind::Number);
        if (obj.obj_val.size() != 5 || !sequence.is_int || sequence.int_val < 1 ||
            sequence.int_val > std::numeric_limits<int>::max())
            throw std::invalid_argument("Invalid PLM acknowledgement");
        const auto text = [&](const char* key) { return field(obj, key, Kind::String).str_val; };
        const PlmConflictAcknowledgement decision{text("line_id"), text("conflict_sha256"),
            text("resolution"), text("reviewer_id"), static_cast<int>(sequence.int_val)};
        validate(decision);
        if (!seen.insert(decision.line_id).second)
            throw std::invalid_argument("Duplicate PLM decision in batch");
        next.insert_or_assign(decision.line_id, decision);
    }
    decisions_.swap(next);
}

PlmBomHandoff PlmBomReconciler::handoff() const {
    PlmBomHandoff result;
    result.redlines_csv = csv_row({"line_id", "action", "approval_state", "revision_before",
        "revision_after", "quantity_before", "quantity_after", "quantity_delta", "changed_fields",
        "plm_released_export", "engineering_candidate", "resolved_line", "conflict_sha256"});
    Totals before, after;
    Placements placements;
    bool pending = false, duplicate = false;
    std::string lines = "[";
    for (const auto& id : line_ids(baseline_, released_, candidate_)) {
        const auto* base = lookup(baseline_, id);
        const auto* current = lookup(released_, id);
        const auto* proposed = lookup(candidate_, id);
        const auto conflict = conflicts_.find(id);
        const bool concurrent = conflict != conflicts_.end();
        const auto decision = decisions_.find(id);
        const bool revoked = decision != decisions_.end() && decision->second.resolution == "REVOKE";
        const bool held = concurrent && (decision == decisions_.end() || revoked);
        const auto* target = held ? nullptr :
            (concurrent && decision->second.resolution == "KEEP_PLM" ? current : proposed);
        const std::string state = revoked ? "REVOKED" : held ? "PENDING" :
                                  concurrent ? "ACKNOWLEDGED" : "NOT_REQUIRED";
        const std::string operation = held ? "CONFLICT_HOLD" : action(current, target);
        const std::string digest = concurrent ? conflict->second : "";
        const auto fields = array_json(changed_fields(current, held ? proposed : target));
        const int delta = (target ? target->quantity : 0) - (current ? current->quantity : 0);
        pending |= held;
        before.add(current);
        after.add(target);
        if (target && !unique_refs(placements, *target)) duplicate = true;

        const auto released_json = line_json(current);
        const auto candidate_json = line_json(proposed);
        const auto resolved_json = line_json(target);
        if (lines.size() > 1) lines += ',';
        lines += "{\"line_id\":" + quote(id) + ",\"action\":" + quote(operation) +
                 ",\"approval_state\":" + quote(state) +
                 ",\"conflict\":" + (concurrent ? "\"CONCURRENT_CONFLICT\"" : "null") +
                 ",\"conflict_sha256\":" + (concurrent ? quote(digest) : "null") +
                 ",\"changed_fields\":" + fields +
                 ",\"quantity_delta\":" + (held ? "null" : std::to_string(delta)) +
                 ",\"approved_baseline\":" + line_json(base) +
                 ",\"plm_released_export\":" + released_json +
                 ",\"engineering_candidate\":" + candidate_json +
                 ",\"resolved_line\":" + resolved_json + '}';
        if (operation != "NO_CHANGE") {
            result.redlines_csv += csv_row({id, operation, state, current ? current->revision : "",
                target ? target->revision : "", current ? std::to_string(current->quantity) : "",
                target ? std::to_string(target->quantity) : "", held ? "" : std::to_string(delta),
                fields, released_json, candidate_json, resolved_json, digest});
        }
    }
    std::string acknowledgements = "[";
    for (const auto& [id, decision] : decisions_) {
        if (acknowledgements.size() > 1) acknowledgements += ',';
        acknowledgements += decision_json(decision);
    }
    result.ready_for_plm_import = !pending && !duplicate;
    const bool ready = result.ready_for_plm_import;
    result.manifest_json =
        "{\"schema_version\":1,\"type\":\"PLM_CHANGE_ORDER\",\"approved_baseline\":" + provenance(baseline_) +
        ",\"plm_released_export\":" + provenance(released_) +
        ",\"engineering_candidate\":" + provenance(candidate_) +
        ",\"approval_state\":" + (ready ? "\"READY\"" : "\"HOLD\"") +
        ",\"ready_for_plm_import\":" + (ready ? "true" : "false") +
        ",\"duplicate_refdes\":" + (duplicate ? "true" : "false") +
        ",\"cost_delta_micros\":" + (ready ? std::to_string(after.cost - before.cost) : "null") +
        ",\"lead_time_delta_days\":" + (ready ? std::to_string(after.lead - before.lead) : "null") +
        ",\"conflict_acknowledgements\":" + acknowledgements + "],\"lines\":" + lines + "]}\n";
    return result;
}

}  // namespace kr
