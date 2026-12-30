// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#pragma once

#include <map>
#include <optional>
#include <set>
#include <string>
#include <string_view>
#include <variant>
#include <vector>

namespace kr::parts_db {

// A closed set of typed, like-for-like mappings. No arbitrary property name
// can alias an electrical field, a component identity or a pin table.
enum class Field {
    MPN, Manufacturer, Value, Tolerance, Rating, Lifecycle, UnitCost, FootprintRef, SymbolRef,
    PinoutSha256, ComplianceFlags, ApprovedAlternates, DatasheetSha256, DatasheetUrl, DNP
};

// Preserve the exact decimal spelling and unit, without floating point rounding.
struct Quantity {
    std::string decimal;
    std::string unit;
    bool operator==(const Quantity&) const = default;
};
using List = std::vector<std::string>;
using Cell = std::variant<std::monostate, std::string, Quantity, List, bool>;
using Fields = std::map<Field, Cell>;

struct Row {
    std::string part_key;  // Full IPN or part UUID, including package identity.
    Fields fields;
    // Accept the two TEXT columns of a read-only SQLite or CSV view.
    static Row from_columns(std::string part_key, std::string_view fields_json);
};

// A local table with one (part_key, fields_json) row per part. The digest
// covers the canonical JSON including the publication metadata, excluding itself.
class Snapshot {
public:
    Snapshot(std::string db_id, std::string db_version, std::string published_utc,
             std::vector<Row> rows, std::string_view expected_sha256 = {});
    static Snapshot from_csv(std::string db_id, std::string db_version, std::string published_utc,
                             std::string_view csv, std::string_view expected_sha256 = {});
    static Snapshot from_json(std::string_view json);

    const std::string& db_id() const { return id_; }
    const std::string& db_version() const { return version_; }
    const std::string& published_utc() const { return utc_; }
    const std::string& snapshot_sha256() const { return digest_; }
    const Fields* find(const std::string& part_key) const;
    std::string json() const;

private:
    std::string id_, version_, utc_, digest_;
    std::map<std::string, Fields> rows_;
};

enum class Policy { AUTO_SYNC_FROM_DB, PROMPT_ON_CHANGE, LOCAL_OVERRIDE_LOCKED, IGNORE };
enum class NullPolicy { KEEP_LOCAL, CLEAR, REJECT };
struct Mapping {
    Policy policy = Policy::PROMPT_ON_CHANGE;
    NullPolicy on_null = NullPolicy::KEEP_LOCAL;
};

struct Binding {
    std::string db_id, part_key, pinned_db_version;
    std::map<Field, Mapping> mappings;
    // Optional on initial binding. A completed refresh records it so that
    // subsequent loads cannot silently substitute a reissued version.
    std::string pinned_sha256 = {};
};

struct Instance {
    Fields fields;
    std::optional<Binding> binding;
};
using Design = std::map<std::string, Instance>;  // Stable schematic or board instance IDs.
using Selection = std::map<std::string, std::set<Field>>;
std::string design_json(const Design& design);

enum class Status {
    CURRENT, SAFE_UPDATE_AVAILABLE, BREAKING_CHANGE_HOLD, LOCAL_OVERRIDE_CONFLICT, MISSING_IN_DB, UNBOUND
};
enum class Action { AUTO, PROMPT, LOCKED, CONFLICT, HOLD, KEEP_NULL };

struct Change {
    Field field;
    Policy policy;
    std::optional<Cell> pinned, local, incoming;  // Absent column differs from an explicit null.
    Action action;
    bool selected = false;
};
struct Audit {
    std::string db_id, part_key, pinned_db_version, pinned_sha256;
    Status status = Status::UNBOUND;
    std::vector<Change> changes;
    bool advance_pin = false;
};

}  // namespace kr::parts_db

namespace kr {

class PartsDbBindingEngine {
public:
    // Provide all versions pinned by the design and one target for this database.
    explicit PartsDbBindingEngine(parts_db::Snapshot target, std::vector<parts_db::Snapshot> history = {});

    class Refresh {
    public:
        const auto& audit() const { return audit_; }
        const std::string& baseline_sha256() const { return baseline_; }
        const std::string& result_sha256() const { return result_; }
        std::string json() const;
        std::string csv() const;

        // Each operation checks the entire live design before a single swap.
        // A stale or out-of-order operation throws without changing either side.
        void commit(parts_db::Design& live);
        void rollback(parts_db::Design& live);

    private:
        friend class PartsDbBindingEngine;
        Refresh() = default;
        std::map<std::string, parts_db::Audit> audit_;
        std::string baseline_, result_, db_id_, version_, digest_;
        parts_db::Design staged_;
        enum class State { Preview, Committed, RolledBack } state_ = State::Preview;
    };

    // Default selects only safe AUTO fields. An explicit selection replaces it
    // and counts as approval for the named PROMPT fields. Invalid selections,
    // ambiguous keys and invalid input throw std::invalid_argument.
    Refresh preview(const parts_db::Design& design,
                    const std::optional<parts_db::Selection>& selection = std::nullopt) const;

private:
    parts_db::Snapshot target_;
    std::map<std::string, parts_db::Snapshot> history_;
};

}  // namespace kr
