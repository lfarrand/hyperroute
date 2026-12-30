// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#pragma once

#include <compare>
#include <cstddef>
#include <cstdint>
#include <functional>
#include <map>
#include <set>
#include <string>
#include <vector>

namespace kr {
class MultiBoardEcoPropagator;

namespace multiboard_eco {

enum class Direction { passive, in, out, bidirectional };
enum class Polarity { none, positive, negative };
enum class Mapping { direct_stack_mirror, one_to_one_cable, crossover_tx_rx_swap, keyed_pin_map };

struct Signal {
    std::string system_net_name;
    std::string local_net_name;
    Direction direction = Direction::passive;
    std::string voltage_domain;
    Polarity diff_pair_role = Polarity::none;
    std::string pair_id;
    double max_current_A = 0;  // Required carrying capacity along the connection.
    bool operator==(const Signal&) const = default;
};

struct Pin {
    Signal signal;  // Signal{} is an NC contact.
    // Fixed physical limits stay with the contact during a swap. With no list,
    // an active consumer retains its original voltage domain.
    std::set<std::string> allowed_domains;
    double current_limit_A = 0;  // Zero means unspecified.
    bool operator==(const Pin&) const = default;
};

struct Connector {
    std::string key;
    std::vector<Pin> pins;  // Physical row order, numbered from 1.
    bool operator==(const Connector&) const = default;
};

struct BoardSnapshot {
    std::uint64_t revision = 0;
    std::string snapshot_sha256;
    std::map<std::string, Connector> connectors;
    bool operator==(const BoardSnapshot&) const = default;
};

struct Port {
    std::string board_id;
    std::string connector;
    auto operator<=>(const Port&) const = default;
};

struct Endpoint {
    Port port;
    std::size_t pin = 0;
    auto operator<=>(const Endpoint&) const = default;
};

struct Mate {
    Port a, b;
    Mapping mapping = Mapping::one_to_one_cable;
    // Keyed: one B pin per A pin. Crossover: the two positions to exchange
    // (default 1 and 2). Other contacts of a crossover go straight through.
    std::vector<std::size_t> pin_map;
    bool operator==(const Mate&) const = default;
};

struct System {
    // Use a distinct board_id per installed instance. Equal nonempty local
    // net names join contacts only within that instance.
    std::map<std::string, BoardSnapshot> boards;
    std::map<std::string, Mate> mates;
    bool operator==(const System&) const = default;
};

struct Edit {
    Endpoint endpoint;
    Signal replacement;  // Submit both ends of a swap in the same preview.
};

struct Change {
    Endpoint endpoint;
    Signal before, after;
    bool operator==(const Change&) const = default;
};

struct BoardPatch {
    std::string board_id;
    std::uint64_t revision;
    std::string baseline_sha256, result_sha256;
    std::vector<Change> changes;
    bool operator==(const BoardPatch&) const = default;
};

enum class Status {
    ok, invalid_snapshot, invalid_pin, key_mismatch, pin_count_mismatch, invalid_mapping,
    ambiguous_edit, voltage_mismatch, overcurrent, driver_contention, broken_pair,
    open_signal, signal_mismatch, conflict_hold, cancelled
};

struct Audit {
    Status status = Status::ok;
    Endpoint witness;
    std::size_t checked_contacts = 0;
    std::size_t opens = 0;
    std::size_t mismatches = 0;
};

class Preview {
public:
    const Audit& audit() const { return audit_; }
    const std::vector<BoardPatch>& patches() const { return patches_; }

private:
    friend class kr::MultiBoardEcoPropagator;
    Preview() = default;
    System baseline_;
    Audit audit_;
    std::vector<BoardPatch> patches_;
};

using Cancel = std::function<bool()>;

}  // namespace multiboard_eco

class MultiBoardEcoPropagator {
public:
    static multiboard_eco::Audit audit(const multiboard_eco::System& system);
    static multiboard_eco::Preview preview(const multiboard_eco::System& baseline,
                                          const std::vector<multiboard_eco::Edit>& edits);
    // Applying a reviewed preview is the approval step. Both operations check
    // the complete live snapshot, stage privately and publish in one swap.
    static multiboard_eco::Status apply(multiboard_eco::System& live, const multiboard_eco::Preview& plan,
                                       const multiboard_eco::Cancel& cancel = {});
    static multiboard_eco::Status undo(multiboard_eco::System& live, const multiboard_eco::Preview& plan,
                                      const multiboard_eco::Cancel& cancel = {});
};

}  // namespace kr
