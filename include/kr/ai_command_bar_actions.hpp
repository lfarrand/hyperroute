// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#pragma once

#include "kr/exact_geometry.hpp"

#include <array>
#include <cstddef>
#include <cstdint>
#include <functional>
#include <map>
#include <optional>
#include <set>
#include <string>
#include <string_view>
#include <vector>

namespace kr::ai_command_bar {

using Point = exact::Point; // nm
enum class Editor { Pcb, Schematic };
enum class SelectionKind { Component, Net, DrcMarker, Region, Pin, EmptyCanvas };
struct Selection {
    Editor editor;
    SelectionKind kind;
    std::string id; // object or net
    Point cursor{}, region_end{};
};
enum class Kind { Part, Decoupler, Stub, Via, Pin, Marker };
struct Object {
    Kind kind;
    std::string net;
    Point at;
    std::int64_t width_nm = 0;
    std::string note{}; // marker text or schematic review annotation
    bool operator==(const Object&) const = default;
};
struct Net {
    std::int64_t skew_nm = 0, limit_nm = 0;
    std::string rule{}; // resolved .kicad_dru expression
    bool return_gap = false;
    bool operator==(const Net&) const = default;
};
struct Board {
    std::string revision; // also binds host data outside the projection
    std::map<std::string, Object> objects;
    std::map<std::string, Net> nets;
    int pull_nm = 1000000, stub_nm = 250000, via_nm = 500000;
    bool operator==(const Board&) const = default;
};
std::string snapshot_bytes(const Board&);
std::string digest(const Board&);

struct Delta {
    std::string id;
    std::optional<Object> before;
    Object after;
    bool operator==(const Delta&) const = default;
};
struct Action {
    std::string id, label;
    int score;
    std::optional<Delta> edit; // explanations are read-only
    bool operator==(const Action&) const = default;
};
struct Catalog {
    std::vector<Action> ranked;
    std::size_t work = 0;        // graph nodes, edges and actions visited
    std::int64_t latency_ns = 0; // telemetry only
    std::vector<Action> top_three() const;
    std::vector<Action> search(std::string_view query) const;
};
// Quantized object -> net -> action graph convolution. The host can supply
// local Tier 2 weights, or disable the residual ranker with nullopt.
struct Weights {
    std::int8_t selected = 6, marker = 3, issue = 5, readout = 2;
    int accumulate(int messages, bool hit, bool finding) const;
    int residual(int messages, bool fault) const;
};
Catalog synthesize(const Board&, const Selection&, std::optional<Weights> = Weights{});

// Trusted synchronous CPU host. Report stable violation identities (including
// severity) for the entire snapshot, and absolute nonnegative solver readings.
// No model-provided verdicts. Missing, incomplete or stale reports cannot apply.
struct Report {
    std::string board_sha256;
    std::set<std::string> violations;
    std::int64_t hpwl_nm = 0, thermal_mk = 0, current_ma = 0;
    bool complete = false;
};
using Verify = std::function<Report(const Board&)>;
struct GhostPreview {
    Action action;
    std::string before_sha256, after_sha256;
    std::size_t drc_before = 0, drc_after = 0, new_violations = 0;
    std::int64_t hpwl_delta_nm = 0, thermal_delta_mk = 0, current_delta_ma = 0;
    bool verified = false;
    bool operator==(const GhostPreview&) const = default;
};
struct Transaction {
    std::string action_id, before_sha256, after_sha256;
};
enum class Key { Open, Filter, ArrowUp, ArrowDown, Tab, HoverPreview, EnterApply, EscapeCancel, Undo };

// Single editor thread. Map Ctrl+K and Cmd+K to Open. The board must outlive
// this session. Replace the selection by opening a fresh session.
class CommandBar {
public:
    CommandBar(Board&, Selection, Verify, std::optional<Weights> = Weights{});
    bool key(Key, std::string text = {}); // Filter text or optional hover ID
    bool open() const { return open_; }
    const std::vector<Action>& items() const { return items_; }
    std::size_t index() const { return index_; }
    const std::optional<GhostPreview>& preview() const { return ghost_; }
    const std::optional<Transaction>& transaction() const { return last_; }
    bool undo_last();

private:
    Board& live_;
    Selection selection_;
    Verify verify_;
    std::optional<Weights> weights_;
    Catalog catalog_;
    std::vector<Action> items_;
    std::string base_;
    std::size_t index_ = 0;
    bool open_ = false;
    std::optional<GhostPreview> ghost_;
    std::optional<Transaction> last_;
    std::optional<Board> undo_;
    GhostPreview evaluate(Board& copy) const;
};

struct Rect {
    int x, y, width, height;
    bool operator==(const Rect&) const = default;
};
// Pixel coordinates. No layout when the viewport cannot contain the controls.
std::optional<std::array<Rect, 3>> radial(int x, int y, int width, int height, int dpi_percent);
struct Theme {
    std::uint32_t text, fill, focus; // sRGB 0xRRGGBB
    bool accessible() const;
};
inline constexpr Theme light{0x151515, 0xffffff, 0x1652ac};
inline constexpr Theme dark{0xffffff, 0x191919, 0x69ceff};

} // namespace kr::ai_command_bar
