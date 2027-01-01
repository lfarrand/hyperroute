// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#pragma once

#include <cstdint>
#include <filesystem>
#include <functional>
#include <map>
#include <optional>
#include <set>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace kr::ai_design {

inline constexpr int schema_version = 1;
inline constexpr std::string_view intent_filename = ".hrintent.json";

struct Anchor {
    std::string layer, refdes, net;
    std::int64_t x_um = 0, y_um = 0;
    bool valid() const;
};

// The host supplies immutable canonical bytes for a single editor revision.
// All callbacks here and in the review room are trusted offline C++ adapters.
struct Revision {
    std::string board, schematic, firmware;
    std::string insulation = {};
    std::string board_sha256() const;
    std::string digest() const;
};

struct GhostFix {
    std::string handle, before_sha256, after_sha256;
    bool zero_drc_verified = false;
};

struct CopyChecks {
    // Apply a candidate only to the supplied copy. Return its host handle.
    std::function<std::string(std::string_view id, std::string& board_copy)> propose;
    // nullopt on incomplete DRC. The caller also reruns the governing check.
    std::function<std::optional<unsigned>(const Revision&)> drc;
    std::optional<GhostFix> verify(const Revision&, std::string_view id,
                                   const std::function<bool(const Revision&)>& resolved) const;
};

// Coordinates range from -1,000,000,000 to +1,000,000,000 nm per axis.
struct PointNm {
    std::int64_t x = 0, y = 0;
    bool operator==(const PointNm&) const = default;
};

// Each pin is independently auditable. Multiple pins may govern one object.
// Units and comparison direction are intrinsic to the metric, never inferred.
// Distances use nm (1 mm = 1,000,000 nm) and temperatures use millidegrees C.
// Rail objects are net names. Thermal objects are component reference designators.
enum class Metric {
    VoltageMv,
    MaxRippleMv,
    MaxIrDropMv,
    MaxCurrentMa,
    MinCreepageNm,
    MinClearanceNm,
    MaxJunctionMc,
    MaxCaseMc,
    MaxAmbientMc,
    Keepout,
    QuietAnalog,
    Pinmux,
    MinSequenceUs,
    BootPolarity,
    VoltageWindowMv,
    DeratedCurrentMa
};

struct Requirement {
    std::string id, object; // stable refdes, net, safety class, pin or ordered rail pair
    Metric metric{};
    std::int64_t limit = 0;
    std::string standard;
    std::int64_t working_mv = 0;
    std::string expected;            // pinmux function or high/low
    std::vector<PointNm> polygon_nm; // two opposite corners for a box, otherwise simple polygon
    std::set<std::string> excluded_nets, layers;
    std::int64_t upper_mv = 0, percent = 0;
    bool operator==(const Requirement&) const = default;
};

class IntentContract {
public:
    // Both entry points reject the entire document on any invalid pin.
    static IntentContract parse(std::string_view json);
    static IntentContract author(std::string_view structured_output);
    static std::string gbnf();
    static IntentContract card(const Requirement&);
    using Generator = std::function<std::string(std::string_view, std::string_view)>;
    static IntentContract english(std::string_view id, std::string_view sentence, const Generator& = {});
    static IntentContract load(const std::filesystem::path& directory);
    // Append only. Reject duplicate IDs and invalid files before the atomic write.
    void append_to(const std::filesystem::path& directory) const;
    std::string json() const;
    const auto& pins() const { return pins_; }

private:
    IntentContract() = default;
    std::map<std::string, Requirement> pins_;
};

struct CopperSpan {
    Anchor anchor;
    PointNm start_nm, end_nm; // closed span, point when both ends coincide
};

struct Reading {
    Anchor anchor;
    std::optional<std::int64_t> value;
    std::string state;
    // Host supplies the complete set of occupied spans, including copper width.
    // An absent inventory is distinct from an assessed empty layer.
    std::optional<std::vector<CopperSpan>> copper;
    // Exact shape checks can supply the number of contacts directly.
    std::optional<std::size_t> contacts = {};
    std::string reason = {};
};
using MeasureIntent = std::function<Reading(const Revision&, const Requirement&)>;

enum class Assessment { Unassessed, Pass, Drift };
struct DriftPill {
    std::string requirement_id, object, metric, measured, limit;
    Anchor anchor;
    std::optional<GhostFix> fix;
};
struct IntentResult {
    Assessment assessment = Assessment::Unassessed;
    std::optional<DriftPill> pill;
    std::string verification_sha256, measured, required, reason;
};
using IntentReport = std::map<std::string, IntentResult>;

// Invoke on each watch revision, including schematic and firmware edits.
IntentReport check_intent(const IntentContract&, const Revision&, const MeasureIntent&,
                          const CopyChecks& = {});

struct EcoObject {
    std::string fingerprint;
    std::set<std::string> subjects; // all affected nets, objects and classes
    bool operator==(const EcoObject&) const = default;
};
struct EcoRevision {
    Revision revision;
    IntentContract contract;
    std::map<std::string, EcoObject> layout, schematic, firmware;
};
struct EcoChange {
    std::string domain, object, before, after;
    // "*" denotes a revision change with no object diff, checked against all pins.
    // Absent digest on the side where the requirement did not exist.
    std::map<std::string, std::pair<std::string, std::string>> verification;
    bool operator==(const EcoChange&) const = default;
};
std::vector<EcoChange> eco_changelog(const EcoRevision&, const EcoRevision&, const MeasureIntent&);

} // namespace kr::ai_design
