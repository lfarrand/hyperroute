// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#pragma once

#include <cstddef>
#include <cstdint>
#include <functional>
#include <map>
#include <optional>
#include <set>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace kr::dru_author {

using Names = std::set<std::string>;
enum class Kind { Track, Via, Pad, Zone, Marker };
enum class Origin { Board, Netclass, Custom };
enum class AuthorStatus { Refused, Verified, PendingDrc };

// Slot-0 snapshot. Each multilayer object has one entry per copper layer, sharing its id.
// Measurements are finished dimensions in nm, keyed by constraint. Include passing checks.
// A marker is a selection proxy for its offending item, never additional copper.
struct Measurements {
    std::map<std::string, std::int64_t> actual_nm;
    Names already_flagged;
};

struct Object {
    std::string id, net, layer;
    Kind kind = Kind::Track;
    Names courtyards = {};
    Measurements checks = {};
    bool drilled = false;
    std::optional<std::size_t> offender = {};
};

struct Net {
    Names classes;
    std::string diff_pair = {}; // exact KiCad pair base, e.g. USB
};

struct Board {
    std::map<std::string, Net> nets;
    Names layers, courtyards;
    std::vector<Object> objects;
    // Ordered indices (smaller first). Supply surface paths for creepage, shortest
    // copper/hole distances for clearance. No Euclidean substitute for a surface path.
    std::map<std::pair<std::size_t, std::size_t>, Measurements> distances;
};

struct Rule {
    std::string name, constraint, minimum = {}; // Limit. Only diff_pair_uncoupled uses a maximum.
    std::string condition = {}, layer = {}, severity = "error";
    int priority = 0;
    Origin origin = Origin::Custom;
    std::string source_file = {};
    int line = 0;
};

struct Context {
    // Local equivalent trace geometry. Missing geometry yields absent estimates.
    double width_mm = 0, gap_mm = 0, dielectric_mm = 0, epsilon_r = 0;
    double copper_oz = 0, thickness_um = 0;                        // finished thickness takes precedence
    std::optional<double> current_a = {}, reference_coverage = {}; // fraction [0,1]
    bool crosses_split = false;
};

struct Override {
    Rule rule;
    std::string reason;
};

struct Explanation {
    std::optional<Rule> winner;
    std::vector<Override> overridden;
    std::optional<double> z0_ohm, zdiff_ohm, j_a_mm2, delta_T_c;
    std::string return_path, text;
};

// Prepare once per board revision. Throws invalid_argument on unsupported active rules.
// The snapshot must outlive the inspector and remain immutable.
class Inspector {
  public:
    // Append optional file rules after the supplied tiers in declaration order.
    Inspector(const Board& board, const std::vector<Rule>& active, std::string_view deck = {},
              std::string_view source_file = {});
    Inspector(Board&&, const std::vector<Rule>&, std::string_view = {}, std::string_view = {}) = delete;
    Explanation explain(std::size_t selected, std::string_view constraint, const Context& context,
                        std::optional<std::size_t> other = {}) const;

  private:
    const Board& board_;
    std::vector<Rule> rules_;
    std::vector<std::function<bool(const Object&, const Object*)>> matches_;
};

void append_physics(Explanation&, const Object&, const Context&);

struct Impact {
    Names affected_nets, affected_pads, affected_tracks, affected_vias, affected_zones;
    Names affected_layers, newly_flagged_drc_items; // item ids, both ends for pair violations
    std::size_t unaffected_net_count = 0;
    bool operator==(const Impact&) const = default;
};

struct Result {
    AuthorStatus status = AuthorStatus::Refused;
    std::vector<std::string> questions;
    std::string dru;
    Impact preview;
};

// Constrained subset, one minimum or via prohibition per rule. Priority is author
// metadata. KiCad 10 applies the last matching rule, so export in ascending priority.
// Input extensions (priority N), AB.NetClass and non-mm dimensions are lowered to
// comments, explicit A/B predicates and exact mm. Only Result::dru is for export.
// Mixed boolean operators require grouping. Physical dimensions are minimums.
// A requested impedance labels the geometry. It is not an impedance certification.
std::string_view kicad_dru_v1_gbnf();
Result author(const Board&, const std::vector<Rule>&);
// This draft has scope only. KiCad must measure the actual DRC changes before approval.
Result scope_english(const Board&, std::string_view prompt);
Result parse_and_preview(const Board&, std::string_view dru);
// Only an offline callback is permitted. Empty output requests the deterministic
// fallback. Nonempty output must agree with the independently parsed request.
using Generator = std::function<std::string(std::string_view prompt, std::string_view grammar)>;
Result author_english(const Board&, std::string_view prompt, const Generator& generate = {});
// Reparse the actual export, recompute every membership and compare with the approved
// preview. Optionally enforce a separate, caller-supplied allowlist as well.
bool verify_zero_unintended_scope_leak(const Board&, const Result&, const Names* allowed = nullptr);

// POSIX optional hook. Runs pcb drc on a private copy with the proposed rule deck.
// Returns the report (including violations), nullopt on failure or unsupported host.
// CLI success alone does not establish rule validity.
std::optional<std::string> kicad_cli_drc(const Board&, const Result&, const std::string& pcb_path);

} // namespace kr::dru_author
