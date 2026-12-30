// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#pragma once

#include "kr/ai_native_runtime.hpp"
#include "kr/ai_progressive_verify.hpp"

#include <filesystem>
#include <set>

namespace kr::gui_ai_trust {

// The editor supplies the actual disjoint or overlapping copper/land tiles
// of each changed entity in both snapshots. Coordinates are integer micrometres.
struct Tile {
    std::int32_t left, bottom, right, top;
};
struct Entity {
    std::string id;
    bool via;
    std::vector<Tile> footprint;
};
struct GhostDiff {
    std::vector<Entity> before, after;
    std::multiset<std::string> drc_before, drc_after; // stable violation identities
    std::optional<double> impedance_ohm;
};
struct Ribbon {
    std::int64_t via_delta = 0;
    std::size_t new_drc_violations = 0;
    std::optional<double> impedance_ohm;
    double touched_area_mm2 = 0;
    std::set<std::string> touched_entity_ids, dimmed_entity_ids;
    unsigned undo_steps = 1;
};
Ribbon summarize(const GhostDiff&, const std::set<std::string>& board_ids);

struct Evidence {
    ai_runtime::SandboxAttestation sandbox;
    std::string hrpack_sha256;
    bool ed25519_verified = false;
    std::optional<std::uint64_t> network_sockets, bytes_sent;
};
struct Inspector {
    ai_runtime::Isolation isolation;
    Evidence evidence;
    bool offline_verified;
    std::string label;
};
// On click and refresh, sample the supervisor and active pack verifier in
// one call. Missing counters, a stopped worker or a failed probe deny the badge.
Inspector inspect(const std::function<Evidence()>& probe);

struct PendingDiff {
    std::string board_sha256, payload;
    bool stale_requires_reverify = true;
    // A restored preview still needs the live verification gate before Apply.
    bool apply_allowed(const ai_progressive::Verification& verification,
                       std::string_view current_board_sha256, std::uint64_t revision) const;
};
struct Session {
    std::vector<std::string> conversations, pinned_pdf_citations;
    std::vector<PendingDiff> unapplied;
};
// Opaque records retain the editor's exact serialization. Use an application-
// private local directory. Fail on a missing, corrupt or oversized session.
void save(const std::filesystem::path& target, const Session&);
// Read the current file, never a cached board hash. Missing board means stale.
Session recover(const std::filesystem::path& target, const std::filesystem::path& board_file);

enum class Mode { Running, Paused, Ram, Nvme };
struct Pressure {
    bool heavy_render = false;
    // Headroom after renderer, system and allocator reserves. Spill needs
    // RAM scratch even for disk, restore needs both RAM scratch and VRAM.
    std::uint64_t ram_free = 0, vram_free = 0, scratch = 0, kv_bytes = 0;
};
struct Controls {
    std::function<bool()> pause; // drain background work and release leases
    std::function<bool(Mode)> spill;
    std::function<bool(Mode)> resume; // reacquire using the current prefix key
};
struct YieldState {
    Mode mode = Mode::Running;
    std::string indicator;
};
// Run on the resource manager thread. A failed restore stays paused and
// is retried on the next pressure sample.
YieldState update(Mode previous, Pressure, const Controls&);

} // namespace kr::gui_ai_trust
