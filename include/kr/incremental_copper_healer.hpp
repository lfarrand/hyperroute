// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2027 Lee Farrand
#pragma once

#include "kr/zone_refiller.hpp"

#include <memory>
#include <optional>

namespace kr::zone {

// Use one index in the input snapshot. A via land is a round stroke.
// Keep the drill as a separate stroke. Use one entry for each layer.
struct InstanceRule {
    enum class Kind { Zone, Pad, Stroke };
    Kind kind;
    std::size_t index;
    std::optional<Nm> clearance_nm{};
    std::optional<Connection> connection{};
    std::optional<int> spokes{};
    std::optional<Nm> spoke_width_nm{};
    std::optional<int> angle_deg{};
    std::optional<Nm> thermal_gap_nm{};
};

// All input clearances are floors. Reject a smaller value.
Board resolve_instances(Board board, const std::vector<InstanceRule>& rules);

struct TileCounts {
    std::size_t rebuilt = 0, reused = 0;
};

class IncrementalCopperHealer {
public:
    explicit IncrementalCopperHealer(unsigned threads = 1);
    ~IncrementalCopperHealer();
    // Supply the complete new snapshot. An error keeps the last good result.
    const std::vector<Fill>& update(Board board, const std::vector<InstanceRule>& rules = {});
    const Board& board() const;
    const std::vector<Fill>& fills() const;
    TileCounts counts() const;

private:
    struct State;
    std::unique_ptr<State> state_;
};

// Replace only saved fill nodes. Keep the zone settings and unknown fields.
void append_healed_fills(const KiCadPcb& source, const Board& board, const std::vector<Fill>& fills,
                         KiCadEditSet& edits);
}  // namespace kr::zone
