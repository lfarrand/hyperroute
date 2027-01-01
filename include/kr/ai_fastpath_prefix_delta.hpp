// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#pragma once

#include "kr/ai_kv_offload_manager.hpp"
#include "kr/ai_kv_quant_planner.hpp"

#include <chrono>
#include <cstdint>
#include <map>
#include <optional>
#include <set>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace kr::ai_fastpath {

struct Digests {
    std::string electrical_topology_sha256, cosmetic_annotation_sha256;
};

// Stable, complete canonical bytes from the board exporter for each category.
// Include placement and copper geometry. Never put annotation text in Slot 0.
struct BoardFacts {
    std::string nets, pads, traces, vias, zones, clearances, values, mpns, stackup, rules;
    std::string silkscreen, text, viewport, visibility;
};
Digests digest(const BoardFacts& facts);

using Pin = std::pair<std::string, std::string>;
using PackageValue = std::pair<std::string, std::string>;

// Publish together as one immutable snapshot per electrical revision. Missing
// keys mean unknown. Publish explicit zero counts and empty BOM sets if known.
struct BoardIndex {
    Digests revision;
    std::map<Pin, std::set<std::string>> pin_nets;
    std::map<PackageValue, std::set<std::string>> capacitors;
    std::map<std::string, std::uint64_t> via_counts;
    struct SolverCache {
        std::string electrical_topology_sha256;
        std::map<std::string, std::uint64_t> drop_uv;
    };
    std::optional<SolverCache> solver;
    bool complete_connectivity = false; // A full editor capture can answer missing pins without inference.
};

enum class Route { Direct, EscalateToLocalAI };
struct QueryResult {
    Route route = Route::EscalateToLocalAI;
    std::string answer;
    std::chrono::microseconds elapsed{};
    std::string badge() const;
};
QueryResult query(const BoardIndex&, std::string_view prompt);

struct Qualification {
    std::string export_sha256;
    bool q8_0_qualified = false;
};
struct Prefix {
    // model_pack_sha256 identifies the exact export. The board and KV
    // fields are replaced from the live revision and qualification below.
    ai_kv_offload::KvPrefixKey key;
    std::size_t full_prefix_tokens = 0;
    ai_kv_quant::KvQuantType requested = ai_kv_quant::KvQuantType::FP16;
    Qualification qualification;
    bool cross_layer_sharing = false;
};
struct PrefixUse {
    ai_kv_offload::Lease lease;
    std::size_t reused_tokens;
    bool prefilled;
};

// Acquire on every board revision before dispatch. The caller releases the
// lease through Slot0Manager. No lease permits inference after a failed acquire.
PrefixUse acquire(ai_kv_offload::Slot0Manager&, const Digests&, const Prefix&,
                  ai_kv_offload::Consumer, std::uint64_t now_ms);

} // namespace kr::ai_fastpath
