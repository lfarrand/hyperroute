// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#include "kr/parts_db_binding.hpp"

#include "assembly_csv.hpp"
#include "kr/input_sha256.hpp"
#include "rule_json.hpp"

#include <algorithm>
#include <array>
#include <chrono>
#include <stdexcept>
#include <utility>

namespace kr {
namespace {
using namespace parts_db;
using namespace std::string_view_literals;

constexpr std::array field_names{
    "MPN"sv, "Manufacturer"sv, "Value"sv, "Tolerance"sv, "Rating"sv, "Lifecycle"sv, "UnitCost"sv,
    "FootprintRef"sv, "SymbolRef"sv, "PinoutSha256"sv, "ComplianceFlags"sv, "ApprovedAlternates"sv,
    "DatasheetSha256"sv, "DatasheetUrl"sv, "DNP"sv
};
constexpr std::array policy_names{"AUTO_SYNC_FROM_DB"sv, "PROMPT_ON_CHANGE"sv, "LOCAL_OVERRIDE_LOCKED"sv, "IGNORE"sv};
constexpr std::array null_names{"KEEP_LOCAL"sv, "CLEAR"sv, "REJECT"sv};
constexpr std::array status_names{"CURRENT"sv, "SAFE_UPDATE_AVAILABLE"sv, "BREAKING_CHANGE_HOLD"sv,
                                  "LOCAL_OVERRIDE_CONFLICT"sv, "MISSING_IN_DB"sv, "UNBOUND"sv};
constexpr std::array action_names{"AUTO"sv, "PROMPT"sv, "LOCKED"sv, "CONFLICT"sv, "HOLD"sv, "KEEP_NULL"sv};

template<class Enum, std::size_t N>
std::string_view name(const std::array<std::string_view, N>& names, Enum value) {
    return names.at(static_cast<std::size_t>(value));
}

void require(bool condition, const std::string& message) {
    if (!condition) throw std::invalid_argument(message);
}

void nonempty(std::string_view text) {
    require(text.find_first_not_of(" \t\r\n") != text.npos, "empty parts database identifier or unit");
}

void check_utc(std::string_view utc) {
    constexpr auto pattern = "0000-00-00T00:00:00Z"sv;
    require(utc.size() == pattern.size(), "expected UTC publication time");
    for (std::size_t i = 0; i < utc.size(); ++i)
        require(pattern[i] == '0' ? utc[i] >= '0' && utc[i] <= '9' : utc[i] == pattern[i], "invalid UTC time");
    auto number = [&](std::size_t offset, std::size_t width = 2) {
        return std::stoi(std::string(utc.substr(offset, width)));
    };
    const auto date = std::chrono::year(number(0, 4)) / number(5) / number(8);
    require(date.ok() && number(11) < 24 && number(14) < 60 && number(17) < 60, "invalid publication date");
}

std::string quote(std::string_view text) {
    constexpr char hex[] = "0123456789abcdef";
    std::string out = "\"";
    for (unsigned char c : text) {
        if (c < 32) {
            out += "\\u00";
            out += hex[c >> 4];
            out += hex[c & 15];
        } else {
            if (c == '"' || c == '\\') out += '\\';
            out += static_cast<char>(c);
        }
    }
    return out + '"';
}

std::string boolean(bool value) { return value ? "true" : "false"; }

void validate_cell(Field field, const Cell& cell) {
    if (std::holds_alternative<std::monostate>(cell)) return;
    const auto* text = std::get_if<std::string>(&cell);
    bool valid = text != nullptr;
    switch (field) {
    case Field::UnitCost:
    case Field::Rating:
    case Field::Tolerance:
    case Field::Value:
        valid = std::holds_alternative<Quantity>(cell) || (field == Field::Value && text);
        break;
    case Field::ComplianceFlags:
    case Field::ApprovedAlternates:
        valid = std::holds_alternative<List>(cell);
        break;
    case Field::PinoutSha256:
    case Field::DatasheetSha256:
        valid = text && text->size() == 64 && text->find_first_not_of("0123456789abcdef") == text->npos;
        break;
    case Field::DNP: valid = std::holds_alternative<bool>(cell); break;
    default: break;
    }
    require(valid, "invalid cell type or hash for " + std::string(name(field_names, field)));
    if (const auto* q = std::get_if<Quantity>(&cell)) {
        nonempty(q->unit);
        std::string_view digits = q->decimal;
        if (digits.starts_with('-')) digits.remove_prefix(1);
        require(!digits.empty() && digits.front() != '.' && digits.back() != '.' &&
                digits.find_first_not_of("0123456789.") == digits.npos && digits.find('.') == digits.rfind('.'),
                "expected a decimal quantity");
    }
}

std::string cell_json(const Cell& cell) {
    if (const auto* text = std::get_if<std::string>(&cell)) return quote(*text);
    if (const auto* q = std::get_if<Quantity>(&cell))
        return "{\"decimal\":" + quote(q->decimal) + ",\"unit\":" + quote(q->unit) + "}";
    if (const auto* list = std::get_if<List>(&cell)) {
        std::string result = "[";
        for (const auto& item : *list) {
            if (result.size() > 1) result += ',';
            result += quote(item);
        }
        return result + ']';
    }
    if (const auto* flag = std::get_if<bool>(&cell)) return boolean(*flag);
    return "null";
}

std::string fields_json(const Fields& fields) {
    std::string out = "{";
    for (const auto& [field, value] : fields) {
        validate_cell(field, value);
        if (out.size() > 1) out += ',';
        out += quote(name(field_names, field)) + ":" + cell_json(value);
    }
    return out + '}';
}

Cell parse_cell(const detail::JsonValue& value) {
    using Kind = detail::JsonValue::Kind;
    switch (value.kind) {
    case Kind::Null: return {};
    case Kind::String: return value.str_val;
    case Kind::Bool: return value.bool_val;
    case Kind::Object:
        rule_json::fields(value, {"decimal", "unit"});
        return Quantity{rule_json::text(value, "decimal"), rule_json::text(value, "unit")};
    case Kind::Array: {
        List list;
        for (const auto& item : value.arr_val) {
            require(item.kind == Kind::String, "expected a string list");
            list.push_back(item.str_val);
        }
        return list;
    }
    default: throw std::invalid_argument("use decimal and unit for numeric fields");
    }
}

Fields parse_fields(const detail::JsonValue& object) {
    require(object.kind == detail::JsonValue::Kind::Object, "expected a fields object");
    Fields fields;
    for (const auto& [key, value] : object.obj_val) {
        const auto it = std::find(field_names.begin(), field_names.end(), key);
        require(it != field_names.end(), "unknown part field: " + key);
        fields.emplace(static_cast<Field>(it - field_names.begin()), parse_cell(value));
    }
    return fields;
}
}  // namespace

namespace parts_db {

Row Row::from_columns(std::string part_key, std::string_view fields_json) {
    detail::JsonValue object;
    std::string error;
    if (!detail::StrictJsonParser(fields_json).parse(object, error)) throw std::invalid_argument(error);
    return {std::move(part_key), parse_fields(object)};
}

Snapshot::Snapshot(std::string db_id, std::string db_version, std::string published_utc,
                   std::vector<Row> rows, std::string_view expected_sha256)
    : id_(std::move(db_id)), version_(std::move(db_version)), utc_(std::move(published_utc)) {
    nonempty(id_);
    nonempty(version_);
    check_utc(utc_);
    for (auto& row : rows) {
        nonempty(row.part_key);
        require(rows_.emplace(row.part_key, std::move(row.fields)).second, "duplicate part key: " + row.part_key);
    }
    digest_ = input_sha256(json());
    require(expected_sha256.empty() || expected_sha256 == digest_, "parts snapshot digest mismatch");
}

const Fields* Snapshot::find(const std::string& part_key) const {
    const auto it = rows_.find(part_key);
    return it == rows_.end() ? nullptr : &it->second;
}

std::string Snapshot::json() const {
    std::string out = "{\"schema_version\":1,\"db_id\":" + quote(id_) + ",\"db_version\":" + quote(version_) +
                      ",\"published_utc\":" + quote(utc_);
    if (!digest_.empty()) out += ",\"snapshot_sha256\":" + quote(digest_);
    out += ",\"rows\":[";
    for (const auto& [key, fields] : rows_) {
        if (out.back() != '[') out += ',';
        out += "{\"part_key\":" + quote(key) + ",\"fields\":" + fields_json(fields) + "}";
    }
    return out + "]}";
}

Snapshot Snapshot::from_json(std::string_view json) {
    using namespace rule_json;
    const auto root = parse(json, {"schema_version", "db_id", "db_version", "published_utc", "snapshot_sha256", "rows"});
    std::vector<Row> rows;
    for (const auto& row : get(root, "rows", Kind::Array).arr_val) {
        fields(row, {"part_key", "fields"});
        rows.push_back({text(row, "part_key"), parse_fields(get(row, "fields", Kind::Object))});
    }
    return {text(root, "db_id"), text(root, "db_version"), text(root, "published_utc"),
            std::move(rows), text(root, "snapshot_sha256")};
}

Snapshot Snapshot::from_csv(std::string db_id, std::string db_version, std::string published_utc,
                            std::string_view csv, std::string_view expected_sha256) {
    const auto table = detail::read_csv(csv, "parts database");
    require(!table.empty() && table.front() == detail::Row{"part_key", "fields_json"}, "invalid parts header");
    std::vector<Row> rows;
    for (std::size_t i = 1; i < table.size(); ++i) {
        require(table[i].size() == 2, "expected two columns");
        rows.push_back(Row::from_columns(table[i][0], table[i][1]));
    }
    return {std::move(db_id), std::move(db_version), std::move(published_utc), std::move(rows), expected_sha256};
}

std::string design_json(const Design& design) {
    std::string out = "{";
    for (const auto& [id, instance] : design) {
        nonempty(id);
        if (out.size() > 1) out += ',';
        out += quote(id) + ":{\"fields\":" + fields_json(instance.fields);
        if (instance.binding) {
            const auto& b = *instance.binding;
            nonempty(b.db_id);
            nonempty(b.part_key);
            nonempty(b.pinned_db_version);
            out += ",\"db_id\":" + quote(b.db_id) + ",\"part_key\":" + quote(b.part_key) +
                   ",\"pinned_db_version\":" + quote(b.pinned_db_version) +
                   ",\"pinned_sha256\":" + quote(b.pinned_sha256) + ",\"mappings\":{";
            for (const auto& [field, rule] : b.mappings) {
                if (out.back() != '{') out += ',';
                out += quote(name(field_names, field)) + ":[" + quote(name(policy_names, rule.policy)) +
                       "," + quote(name(null_names, rule.on_null)) + "]";
            }
            out += '}';
        }
        out += '}';
    }
    return out + '}';
}

}  // namespace parts_db

namespace {
std::optional<Cell> lookup(const Fields& fields, Field field) {
    const auto it = fields.find(field);
    if (it == fields.end()) return std::nullopt;
    return it->second;
}

bool structural(Field field) {
    return field == Field::FootprintRef || field == Field::SymbolRef || field == Field::PinoutSha256;
}

bool electrical(Field field) {
    return structural(field) || field == Field::Rating || field == Field::Value || field == Field::Tolerance;
}

bool is_null(const std::optional<Cell>& value) {
    return value && std::holds_alternative<std::monostate>(*value);
}

// Only an explicit database null can request a clear. A missing column
// supplies no update. Never treat an independent designer edit as consent.
std::optional<Change> compare(Field field, Mapping rule, const Fields& pinned,
                              const Fields& local, const Fields& incoming) {
    Change change{field, rule.policy, lookup(pinned, field), lookup(local, field),
                  lookup(incoming, field), Action::HOLD};
    const auto& before = change.pinned;
    const auto& here = change.local;
    const auto& next = change.incoming;
    // A price-only refresh cannot acknowledge a changed electrical specification
    // or a different package. A pin table is never a refresh target.
    if (structural(field) && (before != next || (next && here && here != next))) return change;
    if (electrical(field) && before && next && !is_null(next) && before != next) return change;
    if (rule.policy == Policy::IGNORE || !next) return std::nullopt;
    if (rule.policy != Policy::LOCAL_OVERRIDE_LOCKED && is_null(next) && rule.on_null == NullPolicy::REJECT)
        throw std::invalid_argument("null rejected for " + std::string(name(field_names, field)));
    if (here == next && !(is_null(next) && rule.on_null == NullPolicy::CLEAR)) return std::nullopt;
    if (rule.policy == Policy::LOCAL_OVERRIDE_LOCKED) {
        change.action = Action::LOCKED;
    } else if (is_null(next) && rule.on_null != NullPolicy::CLEAR) {
        change.action = Action::KEEP_NULL;
    } else if (is_null(next) && !here) {
        return std::nullopt;
    } else if (electrical(field)) {
        change.action = Action::HOLD;
    } else if (here && here != before) {
        change.action = Action::CONFLICT;
    } else {
        change.action = rule.policy == Policy::AUTO_SYNC_FROM_DB ? Action::AUTO : Action::PROMPT;
    }
    return change;
}

Audit inspect(const Instance& instance, const Snapshot& pinned, const Snapshot& target) {
    const auto& b = *instance.binding;
    Audit audit;
    audit.db_id = b.db_id;
    audit.part_key = b.part_key;
    audit.pinned_db_version = b.pinned_db_version;
    audit.pinned_sha256 = pinned.snapshot_sha256();
    const auto* before = pinned.find(b.part_key);
    const auto* after = target.find(b.part_key);
    if (!before || !after || lookup(*after, Field::Lifecycle) == Cell{std::string("RETIRED")}) {
        audit.status = Status::MISSING_IN_DB;
        return audit;
    }
    audit.status = Status::CURRENT;
    auto rules = b.mappings;
    for (auto field : {Field::FootprintRef, Field::SymbolRef, Field::PinoutSha256,
                       Field::Value, Field::Rating, Field::Tolerance})
        rules.try_emplace(field, Mapping{Policy::IGNORE});
    for (const auto& [field, rule] : rules) {
        auto change = compare(field, rule, *before, instance.fields, *after);
        if (!change) continue;
        switch (change->action) {
        case Action::HOLD: audit.status = Status::BREAKING_CHANGE_HOLD; break;
        case Action::LOCKED:
        case Action::CONFLICT:
            if (audit.status != Status::BREAKING_CHANGE_HOLD) audit.status = Status::LOCAL_OVERRIDE_CONFLICT;
            break;
        case Action::AUTO:
        case Action::PROMPT:
            if (audit.status == Status::CURRENT) audit.status = Status::SAFE_UPDATE_AVAILABLE;
            break;
        case Action::KEEP_NULL: break;
        }
        audit.changes.push_back(std::move(*change));
    }
    return audit;
}

void stage(Instance& instance, Audit& audit, const Snapshot& target, std::set<Field>* requested) {
    if (audit.status == Status::BREAKING_CHANGE_HOLD) return;
    bool updated = false, pending = false;
    for (auto& change : audit.changes) {
        if (change.action == Action::CONFLICT) pending = true;
        if (change.action != Action::AUTO && change.action != Action::PROMPT) continue;
        change.selected = requested ? requested->erase(change.field) != 0 : change.action == Action::AUTO;
        if (!change.selected) {
            pending = true;
            continue;
        }
        if (is_null(change.incoming)) instance.fields.erase(change.field);
        else instance.fields[change.field] = *change.incoming;
        updated = true;
    }
    // A partial refresh must retain the base for outstanding three-way comparisons.
    if (updated && !pending && target.db_version() != audit.pinned_db_version) {
        instance.binding->pinned_db_version = target.db_version();
        instance.binding->pinned_sha256 = target.snapshot_sha256();
        audit.advance_pin = true;
    }
}
}  // namespace

PartsDbBindingEngine::PartsDbBindingEngine(Snapshot target, std::vector<Snapshot> history)
    : target_(std::move(target)) {
    for (auto& prior : history) {
        require(prior.db_id() == target_.db_id() && prior.published_utc() < target_.published_utc(),
                "expected an earlier snapshot of the same database");
        const auto version = prior.db_version();
        require(version != target_.db_version() && history_.emplace(version, std::move(prior)).second,
                "ambiguous database version: " + version);
    }
}

PartsDbBindingEngine::Refresh PartsDbBindingEngine::preview(const Design& design,
                                                          const std::optional<Selection>& selection) const {
    Refresh refresh;
    refresh.baseline_ = input_sha256(design_json(design));
    refresh.staged_ = design;
    refresh.db_id_ = target_.db_id();
    refresh.version_ = target_.db_version();
    refresh.digest_ = target_.snapshot_sha256();
    auto remaining = selection;
    for (const auto& [id, instance] : design) {
        auto& audit = refresh.audit_[id];
        if (!instance.binding) continue;
        const auto& b = *instance.binding;
        if (b.db_id != target_.db_id()) {
            audit.db_id = b.db_id;
            audit.part_key = b.part_key;
            audit.pinned_db_version = b.pinned_db_version;
            audit.status = Status::MISSING_IN_DB;
            continue;
        }
        const Snapshot* pinned = &target_;
        if (b.pinned_db_version != target_.db_version()) {
            const auto it = history_.find(b.pinned_db_version);
            require(it != history_.end(), "unknown pinned version: " + b.pinned_db_version);
            pinned = &it->second;
        }
        require(b.pinned_sha256.empty() || b.pinned_sha256 == pinned->snapshot_sha256(),
                "pinned snapshot digest mismatch for " + id);
        audit = inspect(instance, *pinned, target_);
        if (remaining && !remaining->contains(id)) continue;
        stage(refresh.staged_.at(id), audit, target_, remaining ? &remaining->at(id) : nullptr);
        if (remaining && remaining->at(id).empty()) remaining->erase(id);
    }
    require(!remaining || remaining->empty(), "selection contains unknown, blocked or unchanged fields");
    refresh.result_ = input_sha256(design_json(refresh.staged_));
    return refresh;
}

void PartsDbBindingEngine::Refresh::commit(Design& live) {
    if (state_ != State::Preview || input_sha256(design_json(live)) != baseline_)
        throw std::logic_error("stale parts refresh or already committed");
    if (baseline_ != result_) live.swap(staged_);
    state_ = State::Committed;
}

void PartsDbBindingEngine::Refresh::rollback(Design& live) {
    // Map references survive swap. Refuse a saved copy modified through an
    // outstanding reference to a pre-commit instance.
    if (state_ != State::Committed || input_sha256(design_json(live)) != result_ ||
        input_sha256(design_json(staged_)) != baseline_)
        throw std::logic_error("stale parts rollback or no committed refresh");
    if (baseline_ != result_) live.swap(staged_);
    state_ = State::RolledBack;
}

std::string PartsDbBindingEngine::Refresh::json() const {
    std::string out = "{\"schema_version\":1,\"baseline_sha256\":" + quote(baseline_) +
                      ",\"result_sha256\":" + quote(result_) + ",\"db_id\":" + quote(db_id_) +
                      ",\"db_version\":" + quote(version_) + ",\"snapshot_sha256\":" + quote(digest_) +
                      ",\"instances\":[";
    for (const auto& [id, audit] : audit_) {
        if (out.back() != '[') out += ',';
        out += "{\"instance_id\":" + quote(id) + ",\"db_id\":" + quote(audit.db_id) +
               ",\"part_key\":" + quote(audit.part_key) + ",\"pinned_db_version\":" + quote(audit.pinned_db_version) +
               ",\"pinned_sha256\":" + quote(audit.pinned_sha256) + ",\"status\":" + quote(name(status_names, audit.status)) +
               ",\"advance_pin\":" + boolean(audit.advance_pin) + ",\"changes\":[";
        for (const auto& change : audit.changes) {
            if (out.back() != '[') out += ',';
            out += "{\"field\":" + quote(name(field_names, change.field)) +
                   ",\"policy\":" + quote(name(policy_names, change.policy)) +
                   ",\"action\":" + quote(name(action_names, change.action)) +
                   ",\"selected\":" + boolean(change.selected);
            if (change.pinned) out += ",\"pinned\":" + cell_json(*change.pinned);
            if (change.local) out += ",\"local\":" + cell_json(*change.local);
            if (change.incoming) out += ",\"incoming\":" + cell_json(*change.incoming);
            out += '}';
        }
        out += "]}";
    }
    return out + "]}\n";
}

namespace {
std::string csv_field(std::string_view value) {
    std::string out = "\"";
    for (char c : value) {
        if (c == '"') out += '"';
        out += c;
    }
    return out + '"';
}

std::string csv_cell(const std::optional<Cell>& value) {
    return value ? csv_field(cell_json(*value)) : "";
}
}  // namespace

std::string PartsDbBindingEngine::Refresh::csv() const {
    std::string out = "baseline_sha256,result_sha256,target_db_id,db_version,snapshot_sha256,instance_id,"
                      "db_id,part_key,pinned_db_version,pinned_sha256,status,advance_pin,field,policy,action,"
                      "selected,pinned_json,local_json,incoming_json\n";
    const auto prefix = baseline_ + "," + result_ + "," + csv_field(db_id_) + "," + csv_field(version_) + "," + digest_ + ",";
    for (const auto& [id, audit] : audit_) {
        const auto row = prefix + csv_field(id) + "," + csv_field(audit.db_id) + "," + csv_field(audit.part_key) +
                         "," + csv_field(audit.pinned_db_version) + "," + audit.pinned_sha256 + "," +
                         std::string(name(status_names, audit.status)) + "," + boolean(audit.advance_pin);
        if (audit.changes.empty()) out += row + ",,,,,,,\n";
        for (const auto& change : audit.changes) {
            out += row + "," + std::string(name(field_names, change.field)) + "," +
                   std::string(name(policy_names, change.policy)) + "," + std::string(name(action_names, change.action)) +
                   "," + boolean(change.selected) + "," + csv_cell(change.pinned) + "," + csv_cell(change.local) +
                   "," + csv_cell(change.incoming) + "\n";
        }
    }
    return out;
}

}  // namespace kr
