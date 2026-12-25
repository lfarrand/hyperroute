// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#pragma once
// Part datasheet lookup model, provenance tracking, deterministic local JSON
// cache, KiCad board query extraction, and independent reference audit gate
// (Plan Item 43, Step T2 — PR 1 of 2).
//
// Conventions:
//  * All numeric electrical/thermal ratings use SI units:
//    Amperes (A), Volts (V), Ohms (ohm), Watts (W), Farads (F), Henries (H),
//    degrees Celsius (C), and thermal resistance in C/W.
//  * Every numeric rating carries std::optional<double> + PartValueQualification
//    so missing values are never conflated with 0.0 and typical vs maximum specs
//    are explicitly distinguished. Typical values are never allowed in maximum
//    limit fields.
//  * Cache serialization uses canonical sorted-key JSON (schema_version == 1),
//    locale-independent formatting, strict validation on read, and atomic
//    temp-file + rename writes so concurrent or interrupted runs never corrupt
//    an existing cache file.
//  * Zero network code lives in this library; offline cache hits perform zero
//    provider calls and reproduce identical results across platforms and runs.

#include <cstdint>
#include <map>
#include <memory>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

#include "kr/kicad_pcb.hpp"

namespace kr {

inline constexpr int kPartDataSchemaVersion = 1;
inline constexpr int kDefaultNegativeCacheTtlDays = 30;

// ---------------------------------------------------------------------------
// Enums & string conversions
// ---------------------------------------------------------------------------

enum class PartValueQualification {
    ExactMax,
    TypicalOnly,
    MinGuaranteed,
    Nominal,
    InferredFallback,
    Unknown,
};

const char* part_value_qualification_name(PartValueQualification q);
std::optional<PartValueQualification> parse_part_value_qualification(std::string_view text);

enum class PartRole {
    Unknown,
    Resistor,
    Capacitor,
    Inductor,
    FerriteBead,
    Fuse,
    Diode,
    Mosfet,
    Bjt,
    LdoRegulator,
    SwitchingRegulator,
    Microcontroller,
    Fpga,
    Connector,
    Led,
    Crystal,
    IcOther,
};

const char* part_role_name(PartRole role);
std::optional<PartRole> parse_part_role(std::string_view text);

// ---------------------------------------------------------------------------
// Canonical part query key & board extraction
// ---------------------------------------------------------------------------

struct PartQueryKey {
    std::string mpn;
    std::string manufacturer;
    std::string value;
    std::string footprint_name;
    std::string package_hint;

    // Optional vendor/board metadata extracted from KiCad footprint properties
    // (not hashed into canonical identity, preserved for downstream fetchers).
    std::string lcsc_pn;
    std::string digikey_pn;
    std::string mouser_pn;
    std::string datasheet_url;
    std::vector<std::string> references;

    // Optional nominal passive fallback parsed from `value` (tagged Nominal).
    std::optional<double> nominal_resistance_ohm;
    std::optional<double> nominal_capacitance_f;
    std::optional<double> nominal_inductance_h;
    PartRole inferred_role = PartRole::Unknown;
};

// Return a whitespace-trimmed, ASCII-normalized copy of `key`'s identity fields.
PartQueryKey normalize_part_query_key(const PartQueryKey& key);

// Stable canonical string identity over (mpn, manufacturer, value, footprint_name, package_hint).
std::string canonical_part_key(const PartQueryKey& key);

// Deterministic 64-character lowercase SHA-256 hex digest of canonical_part_key(key).
std::string canonical_part_hash(const PartQueryKey& key);

// Parsed nominal passive component value (e.g. "10k", "4.7uF", "100n", "2.2uH", "0R05", "100mR").
struct ParsedPassiveValue {
    PartRole role = PartRole::Unknown;
    std::optional<double> resistance_ohm;
    std::optional<double> capacitance_f;
    std::optional<double> inductance_h;
    PartValueQualification qualification = PartValueQualification::Nominal;
};

std::optional<ParsedPassiveValue> parse_passive_value(
    std::string_view value_text,
    std::string_view ref_hint = {});

// Extract the PartQueryKey for a single footprint on `pcb` using the same
// normalization, package-hint inference, and property aliases as
// extract_board_part_queries().
PartQueryKey extract_footprint_part_query(const KiCadPcb& pcb, const KiCadFootprint& fp);

// Extract deduplicated, deterministically sorted PartQueryKeys from a KiCadPcb.
// Reads Reference, Value, footprint library ID, and optional MPN/Manufacturer/
// LCSC/DigiKey/Mouser/Datasheet properties from footprint S-expressions, and
// parses nominal passive values into optional fallback fields.
std::vector<PartQueryKey> extract_board_part_queries(const KiCadPcb& pcb);

// ---------------------------------------------------------------------------
// Qualified values, provenance, derating & part record
// ---------------------------------------------------------------------------

struct PartQualifiedValue {
    std::optional<double> value;
    PartValueQualification qualification = PartValueQualification::Unknown;
    std::string conditions;
    std::string unit;

    bool has_value() const { return value.has_value(); }
    bool is_usable_as_max_bound() const {
        return value.has_value() && qualification == PartValueQualification::ExactMax;
    }
    bool is_typical_only() const {
        return value.has_value() && qualification == PartValueQualification::TypicalOnly;
    }
};

struct PartProvenance {
    std::string provider;
    std::string source_url;
    std::string datasheet_ref;
    std::string excerpt;
    std::string fetched_utc;
    bool reviewed_by_manufacturer = false;
    bool typical_vs_max_warning = false;
    bool user_corrected = false;
    std::string read_method;  // "structured_field", "datasheet_answer", "default", "user_correction"
    int schema_version = kPartDataSchemaVersion;
};

struct PartDeratingPoint {
    double temp_c = 0.0;
    double derating_factor = 1.0;  // strictly in [0.0, 1.0]
};

struct PartDcBiasPoint {
    double dc_voltage_v = 0.0;   // Applied DC bias magnitude in Volts (>= 0)
    double capacitance_f = 0.0;  // Effective capacitance in Farads (>= 0)
};

struct PartDcBiasCapacitance {
    std::vector<PartDcBiasPoint> points;  // Strictly increasing dc_voltage_v >= 0
    PartValueQualification qualification = PartValueQualification::Unknown;
    std::string conditions;               // e.g. "1 kHz, 0.5 Vrms, 25 C"
    std::string source;                   // Source citation (e.g. datasheet figure/table)
    std::string unit = "F";

    bool empty() const { return points.empty(); }
};

struct PartLayoutRuleNote {
    std::string text;
    int page_number = 0;  // 1-based datasheet page citation (0 = uncited)
    std::string section_ref;
};

struct PartThermalElectricalRecord {
    PartQueryKey key;
    PartRole role = PartRole::Unknown;
    PartProvenance provenance;
    std::vector<PartProvenance> secondary_provenances;
    bool not_found = false;

    // Electrical ratings (SI units; missing => value == std::nullopt).
    PartQualifiedValue max_current_a;
    PartQualifiedValue saturation_current_a;
    PartQualifiedValue rms_current_a;
    PartQualifiedValue dc_resistance_ohm;   // DCR / ESR / Rds_on
    PartQualifiedValue rds_on_max_ohm;      // Strictly maximum Rds_on (never TypicalOnly)
    PartQualifiedValue v_ref_v;
    PartQualifiedValue v_out_nominal_v;
    PartQualifiedValue v_in_min_v;
    PartQualifiedValue v_in_max_v;
    PartQualifiedValue efficiency_typical;  // Unitless fraction in [0.0, 1.0]
    PartQualifiedValue quiescent_current_a;
    PartQualifiedValue dropout_v;
    PartQualifiedValue rated_voltage_v;     // Strictly maximum rated DC voltage (never TypicalOnly)
    PartQualifiedValue max_power_w;
    PartQualifiedValue nominal_resistance_ohm;
    PartQualifiedValue nominal_capacitance_f;
    PartQualifiedValue nominal_inductance_h;
    PartQualifiedValue esl_h;               // Equivalent series inductance in Henries (capacitors)
    PartDcBiasCapacitance dc_bias_capacitance;

    // Thermal ratings.
    PartQualifiedValue t_j_max_c;
    PartQualifiedValue t_ambient_max_c;
    PartQualifiedValue t_case_max_c;
    PartQualifiedValue theta_ja_c_per_w;
    PartQualifiedValue theta_jc_c_per_w;
    PartQualifiedValue theta_jb_c_per_w;
    std::vector<PartDeratingPoint> derating_curve;

    // Deterministic pin-number -> role map (e.g. "1" -> "VIN", "2" -> "SW", "3" -> "GND").
    std::map<std::string, std::string> pin_roles;

    // Optional datasheet layout guidance notes with page citations (Plan item 115).
    std::vector<PartLayoutRuleNote> layout_rules;

    // Piecewise-linear derating factor in [0, 1] at `temp_c` from validated `derating_curve`.
    // Returns std::nullopt if `derating_curve` is empty, invalid, or `temp_c` is non-finite.
    std::optional<double> derated_limit_at(double temp_c) const;

    // Convenience: derated current/power limit using ExactMax rating * derated_limit_at(temp_c).
    std::optional<double> derated_current_limit_a(double temp_c) const;
    std::optional<double> derated_power_limit_w(double temp_c) const;

    // Effective capacitance in Farads at applied DC bias `dc_voltage_v` (uses |dc_voltage_v|).
    // Returns std::nullopt when dc_bias_capacitance is empty, invalid, dc_voltage_v is non-finite,
    // or |dc_voltage_v| lies outside the measured voltage range (never extrapolates).
    std::optional<double> capacitance_at_dc_bias_f(double dc_voltage_v) const;

    // True if provenance flags typical_vs_max_warning or any electrical/thermal field is TypicalOnly.
    bool has_typical_warning() const;
};

// Strictly validate a record: schema_version == 1, finite values, non-negative impedances/currents/
// thermal resistances, efficiency in [0, 1], monotonic valid derating curve, no TypicalOnly in
// maximum-bound fields, and non-empty citation for datasheet_answer entries.
bool validate_part_record(const PartThermalElectricalRecord& record,
                          std::vector<std::string>* errors = nullptr);

// Construct an explicit labelled fallback record (read_method == "default") from a PartQueryKey's
// nominal passive values and inferred role. Default records are never written into PartDataCache.
PartThermalElectricalRecord make_nominal_fallback_record(const PartQueryKey& key);

// Look up a named numeric rating field on `record` by its canonical JSON field name
// (e.g. "max_current_a", "dc_resistance_ohm", "theta_ja_c_per_w"). Returns nullptr if unknown.
const PartQualifiedValue* find_part_rating_field(const PartThermalElectricalRecord& record,
                                                 std::string_view field_name);

// ---------------------------------------------------------------------------
// Deterministic local disk cache
// ---------------------------------------------------------------------------

struct PartCacheStats {
    std::uint64_t lookups = 0;
    std::uint64_t hits = 0;
    std::uint64_t misses = 0;
    std::uint64_t stale_misses = 0;
    std::uint64_t provider_calls = 0;
    std::uint64_t rejected_entries = 0;
};

class PartDataCache {
public:
    // Load and strictly validate a canonical schema_version == 1 JSON cache document.
    // Replaces existing cache contents only when parsing and validation succeed completely.
    bool load_from_string(std::string_view json_text, std::string* error = nullptr);
    bool load_from_file(const std::string& path, std::string* error = nullptr);

    // Serialize cache to canonical sorted-key, locale-independent JSON (schema_version == 1).
    std::string serialize_canonical_json() const;

    // Atomically persist cache to `path` via sibling temp file + atomic rename.
    // Existing file at `path` is preserved untouched on any write or rename error.
    bool save_to_file(const std::string& path, std::string* error = nullptr) const;

    // Deterministic lookup updating `stats_`. If an entry has `not_found == true`,
    // `now_utc` (ISO-8601 "YYYY-MM-DDTHH:MM:SSZ") is compared against `fetched_utc`
    // and expired entries (>= negative_cache_ttl_days old) count as stale_misses.
    std::optional<PartThermalElectricalRecord> get(
        const PartQueryKey& key,
        std::string_view now_utc = {},
        int negative_cache_ttl_days = kDefaultNegativeCacheTtlDays);

    bool contains(const PartQueryKey& key) const;
    const PartThermalElectricalRecord* peek(const PartQueryKey& key) const;

    // Validate and store a record. Rejects invalid records, rejects read_method == "default",
    // and preserves existing user_corrected == true entries unless force_overwrite_user is true.
    bool put(const PartThermalElectricalRecord& record,
             bool force_overwrite_user = false,
             std::string* error = nullptr);

    bool erase(const PartQueryKey& key);
    void clear();

    std::size_t size() const { return entries_.size(); }
    bool empty() const { return entries_.empty(); }
    std::vector<PartThermalElectricalRecord> entries() const;

    const PartCacheStats& stats() const { return stats_; }
    PartCacheStats& mutable_stats() { return stats_; }
    void reset_stats() { stats_ = {}; }

private:
    std::map<std::string, PartThermalElectricalRecord> entries_;
    PartCacheStats stats_;
};

// ---------------------------------------------------------------------------
// Pluggable provider interface & composite cache-first orchestrator
// ---------------------------------------------------------------------------

enum class PartLookupStatus {
    Found,
    NotFound,
    ProviderUnavailable,
    BudgetExceeded,
    InvalidResponse,
};

const char* part_lookup_status_name(PartLookupStatus status);

struct PartLookupOutcome {
    PartLookupStatus status = PartLookupStatus::NotFound;
    std::optional<PartThermalElectricalRecord> record;
    bool from_cache = false;
    std::string error;
};

class PartLookupProvider {
public:
    virtual ~PartLookupProvider() = default;
    virtual std::string name() const = 0;
    virtual PartLookupOutcome lookup(const PartQueryKey& key) = 0;
};

// Offline provider that never initiates network calls and always reports ProviderUnavailable.
class OfflineOnlyProvider final : public PartLookupProvider {
public:
    std::string name() const override { return "offline"; }
    PartLookupOutcome lookup(const PartQueryKey& key) override;
};

struct CompositeLookupOptions {
    bool refresh = false;
    bool allow_fallback_on_unavailable = false;
    int max_provider_calls = -1;  // < 0 => unlimited
    int negative_cache_ttl_days = kDefaultNegativeCacheTtlDays;
    std::string now_utc;
};

class CompositeCacheProvider {
public:
    CompositeCacheProvider(PartDataCache& cache,
                           std::vector<PartLookupProvider*> providers,
                           CompositeLookupOptions options = {});

    PartLookupOutcome lookup(const PartQueryKey& key);
    std::vector<PartLookupOutcome> resolve_all(const std::vector<PartQueryKey>& keys);

    void reset_run_state();
    std::uint64_t run_provider_calls() const { return run_provider_calls_; }

private:
    PartDataCache& cache_;
    std::vector<PartLookupProvider*> providers_;
    CompositeLookupOptions options_;
    std::uint64_t run_provider_calls_ = 0;
    std::map<std::string, PartLookupOutcome> run_memo_;
};

// ---------------------------------------------------------------------------
// Independent reference audit comparison (Plan Item 43 <= 2 / 50 error gate)
// ---------------------------------------------------------------------------

struct PartAuditReferenceField {
    PartQueryKey key;
    std::string field_name;
    double expected_value = 0.0;
    PartValueQualification expected_qualification = PartValueQualification::ExactMax;
    double rel_tol = 0.02;
    double abs_tol = 1e-12;
    bool is_max_bound_field = false;
};

struct PartAuditMismatch {
    std::string canonical_key;
    std::string field_name;
    std::string reason;
    double expected_value = 0.0;
    std::optional<double> actual_value;
    PartValueQualification expected_qualification = PartValueQualification::Unknown;
    PartValueQualification actual_qualification = PartValueQualification::Unknown;
};

struct AuditSummary {
    int total_checked = 0;
    int exact_matches = 0;
    int mismatches = 0;
    int typical_as_max_violations = 0;
    int missing_fields = 0;
    int max_allowed_mismatches = 2;
    bool passed = false;
    std::vector<PartAuditMismatch> details;
};

// Compare cached records against an independent audited reference table.
// Passes iff mismatches <= max_allowed_mismatches AND typical_as_max_violations == 0.
AuditSummary compare_against_reference(
    const PartDataCache& cache,
    const std::vector<PartAuditReferenceField>& reference,
    int max_allowed_mismatches = 2);

}  // namespace kr
