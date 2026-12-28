// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#pragma once

#include "kr/gui_pcb.hpp"

#include <array>
#include <bitset>
#include <cstddef>
#include <cstdint>
#include <map>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace kr {

enum class InactiveLayers { Show, Dim, Hide };
enum class LayerGroup { All, Front, Back, Copper, Fab };
enum class PcbFilter { Footprints, Pads, Tracks, Vias, Zones, Graphics, Text, LockedItems };
enum class SheetFilter { Symbols, WiresAndBuses, Labels, Graphics, Text };

class SelectionFilter {
public:
    SelectionFilter() { all_pcb(); all_sheet(); }
    void all_pcb() { pcb_.set(); }
    void none_pcb() { pcb_.reset(); }
    void all_sheet() { sheet_.set(); }
    void none_sheet() { sheet_.reset(); }
    void set(PcbFilter type, bool on) { pcb_.set(static_cast<std::size_t>(type), on); }
    void set(SheetFilter type, bool on) { sheet_.set(static_cast<std::size_t>(type), on); }
    bool selects(PcbFilter type, bool locked) const;
    bool selects(SheetFilter type) const { return sheet_.test(static_cast<std::size_t>(type)); }
    // A filter can restrict selection only. It cannot give permission to edit.
    static bool can_edit(bool locked, bool edit_allowed) { return !locked && edit_allowed; }

private:
    std::bitset<8> pcb_;
    std::bitset<5> sheet_;
};

struct FocusChip {
    enum class Kind { Net, Part };
    Kind kind;
    std::string name;
    std::uint32_t rgb;
    bool operator==(const FocusChip&) const = default;
};

struct CanvasView {
    std::map<std::string, bool, std::less<>> layers;
    std::string active;
    InactiveLayers inactive = InactiveLayers::Show;
    bool flipped = false;
    double background = 0.18;
    std::vector<FocusChip> chips;
    bool operator==(const CanvasView&) const = default;
};

class CanvasFocus {
public:
    struct Hint { std::string_view keys, action; };
    static constexpr std::array<Hint, 3> bottom_hints{{
        {"Ctrl + K", "Search"}, {"Ctrl + click", "Add a net"}, {"Esc", "Exit Focus Mode"}}};

    explicit CanvasFocus(CanvasView view);
    const CanvasView& view() const { return view_; }
    void group(LayerGroup preset);
    void activate(std::string name);
    void show(std::string_view name, bool visible);
    void inactive(InactiveLayers mode) { view_.inactive = mode; }
    InactiveLayers presentation(std::string_view name) const;
    void flip() { view_.flipped = !view_.flipped; }
    Vec2 screen(const GuiCamera& camera, Vec2 board_um) const;
    Vec2 world(const GuiCamera& camera, Vec2 pixel) const;

    void focus(std::vector<std::string> nets, std::vector<std::string> parts);
    std::string_view banner() const { return prior_ ? "Focus Mode" : ""; }
    void background(double intensity);
    double intensity(std::string_view net, std::string_view part) const;
    void escape();

private:
    CanvasView view_;
    std::optional<CanvasView> prior_;
};

enum class AnchorState { Current, Moved, Changed, Missing, Ambiguous };
struct NoteLeader {
    AnchorState state;
    Vec2 label_um;
    // Draw a line only if the target is unique and its identity is valid.
    std::optional<Vec2> target_um;
};

struct CanvasAnchor {
    enum class Kind { Pad, Segment };
    Kind kind;
    std::string document, uuid, fingerprint;
    Vec2 position_um;
    std::string board_sha256, project_sha256, rules_sha256;
};

// Make one index for each revision. Never use a display index as an identity.
class CanvasAnchors {
public:
    CanvasAnchors(std::string document, const GuiDesign& design);

private:
    friend class CanvasNotes;
    std::string document_;
    std::map<std::string, std::optional<CanvasAnchor>, std::less<>> objects_;
};

struct CanvasNote {
    CanvasAnchor anchor;
    Vec2 label_um;
    std::string text;
    // This decision applies to the saved anchor. Check the current state before use.
    bool resolved = false;
};

class CanvasNotes {
public:
    // The display number is the position in the list. The first number is 1.
    std::size_t attach(const CanvasAnchors& board, CanvasAnchor::Kind kind, std::string_view uuid,
                  Vec2 label_um, std::string text);
    std::size_t size() const { return notes_.size(); }
    const CanvasNote& note(std::size_t number) const { return notes_.at(number - 1); }
    void reorder(std::size_t from, std::size_t to);
    NoteLeader leader(std::size_t number, const CanvasAnchors& board) const;
    void resolve(std::size_t number, const CanvasAnchors& board);
    std::string save() const;
    static CanvasNotes load(std::string_view json);

private:
    std::vector<CanvasNote> notes_;
};

}  // namespace kr
