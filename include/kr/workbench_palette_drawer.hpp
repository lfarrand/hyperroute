// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#pragma once

#include <array>
#include <cstdint>
#include <deque>
#include <filesystem>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace kr {
struct FabCapabilityProfile;
struct FabTierLimit;

namespace workbench {

enum class Platform { MacOS, Windows, Linux };
std::string_view palette_shortcut(Platform platform);

enum class Target { Panel, Tool, Net, Part, View, Option, Cli };
struct Command {
    Target target;
    std::string id, label;
    std::string keywords = {};
};

// Supply command-map IDs and design targets. Only the caller dispatches the
// selection from Enter. Search has no command callbacks or option-search state.
class Palette {
public:
    explicit Palette(std::vector<Command> commands);
    // Return true only when this key opens the palette. The host owns focus.
    bool open(Platform platform, char key, bool cmd, bool ctrl, bool shift = false, bool alt = false);
    void search(std::string_view query);
    const std::vector<Command>& matches() const { return matches_; }
    void step(bool forward);
    std::optional<Command> enter() const;

private:
    std::vector<Command> commands_, matches_;
    std::size_t cursor_ = 0;
};

enum class Tab { BOM, Lifecycle, Checks, Terminal, Fab };
enum class Chip { All, Issues, Out, Unmatched, Extended };
struct BomPart {
    std::string reference, part;  // empty part means unmatched
    std::optional<std::size_t> stock;
    bool extended = false;
    bool issue = false;
};
struct BomGroup {
    std::string part;
    std::vector<std::string> references;
    std::optional<std::size_t> stock;
    bool extended, issue;
    bool matches(Chip chip) const;
};
std::vector<BomGroup> group_bom(std::vector<BomPart> parts);

struct Revision {
    std::uint64_t board, rules;
    bool operator==(const Revision&) const = default;
};
struct Check {
    std::size_t count;
    Revision revision;
    bool stale(Revision current) const { return revision != current; }
};
enum class Stream { Output, Error };
struct Output {
    std::string command;
    Stream stream;
    std::string text;
};

class Drawer {
public:
    explicit Drawer(std::size_t capacity = 256) : capacity_(capacity) {}
    void select(Tab tab);
    void toggle() { collapsed = !collapsed; }
    void append(Output line);
    const std::deque<Output>& terminal() const { return terminal_; }
    // Tab badges count references, lifecycle alerts, current findings,
    // retained output records and fabrication rows for review, respectively.
    std::size_t count(Tab tab) const;
    bool collapsed = true;
    Tab active = Tab::BOM;
    std::vector<BomGroup> bom;
    std::size_t lifecycle_alerts = 0, fab_reviews = 0;
    Revision current{};
    std::optional<Check> drc, erc, audit;

private:
    std::size_t capacity_;
    std::deque<Output> terminal_;
};

enum class Rule { ViaHole, TrackWidth, SilkTextHeight, SilkLineWidth, Layers };
enum class Tier { Base, Higher };
enum class Verdict { Unsupported, Meets, Stricter, Tighten, LayerMismatch };

// Lengths in um. Price limits are independent of manufacturing capability.
// A missing tier stays empty. A capability can specify an exact layer count.
struct Limits {
    std::optional<double> via_hole, track_width, silk_text_height, silk_line_width, layers;
    bool exact_layers = false;
};
Limits price_limits(const std::vector<FabTierLimit>& limits);
Limits capability_limits(const FabCapabilityProfile& profile, int copper_layers);
struct Profile {
    std::string id;
    Limits base, higher;
};
struct Comparison {
    std::optional<double> limit;
    Verdict verdict;
};
struct Row {
    Rule rule;
    std::optional<double> board;
    Comparison base, higher;
};
struct Files {
    std::string project;
    std::optional<std::string> custom;  // absent .kicad_dru is distinct from empty
    bool operator==(const Files&) const = default;
};
struct Change {
    Rule rule;
    bool custom;
    std::size_t offset;  // byte offset in the original file
    std::string before, after;
};

// Review owns the exact bytes to write. Apply requires a single selected rule.
// KiCad's global through-hole floor affects plated component holes as well
// as vias. Silk line width uses a separate assertion for graphic strokes.
// Write and Undo reject external edits. A repeated Write keeps the undo record.
// Replace must atomically rename its source or throw without changing the target.
class Review {
public:
    using Replace = void (*)(const std::filesystem::path&, const std::filesystem::path&);
    Review(std::filesystem::path project, int copper_layers, const Profile& profile,
           Tier tier, const std::vector<Rule>& selected);
    const std::array<Row, 5>& rows() const { return rows_; }
    const std::vector<Change>& changes() const { return changes_; }
    const Files& before() const { return before_; }
    const Files& after() const { return after_; }
    bool apply();
    bool write(Replace replace = nullptr);
    bool undo(Replace replace = nullptr);

private:
    Files read() const;
    void commit(Replace replace);
    std::filesystem::path project_, custom_;
    Files before_, after_;
    std::array<Row, 5> rows_{};
    std::vector<Change> changes_;
    bool single_, written_ = false;
};

}  // namespace workbench
}  // namespace kr
