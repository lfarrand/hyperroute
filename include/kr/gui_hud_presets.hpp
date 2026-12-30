// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#pragma once

#include "kr/os_accessibility.hpp"

#include <array>
#include <cstddef>
#include <optional>
#include <span>
#include <string>
#include <string_view>

namespace kr {

enum class HudPreset { Exploded = 1, Assembled, Copper, BottomIO, Silkscreen, Pads, TopLogic, Mechanical };
enum class HudOverlay { None, Field, Cutaway, Thermal };

struct HudCommand {
    char key;
    std::string_view label;
};
inline constexpr std::array<HudCommand, 8> hud_presets{{
    {'1', "Exploded"}, {'2', "Assembled"}, {'3', "Copper/Coils"}, {'4', "Bottom I/O"},
    {'5', "Silkscreen"}, {'6', "Pads/Finish"}, {'7', "Top Logic"}, {'8', "Mechanical/Shields"}
}};
inline constexpr std::array<HudCommand, 3> hud_overlays{{
    {'F', "EM Field"}, {'C', "Housing Cutaway"}, {'T', "Electro-Thermal"}
}};

enum class HudParameter {
    Spread, Enclosure, Opacity, Zoom, ZPlane, Scale, SectionOffset, Axis, LoadCase, Ambient, Layer, Count
};

struct HudControl {
    HudParameter parameter;
    std::string_view label;
    int minimum, maximum;
    std::string_view unit;
    // Empty for sliders. Otherwise the value is a zero-based index into the choices.
    std::span<const std::string_view> choices;
};

struct GuiHudPresetState {
    GuiHudPresetState();
    bool collapsed = true;
    HudPreset preset = HudPreset::Assembled;
    HudOverlay overlay = HudOverlay::None;
    char shortcut = 'H';
    std::array<int, static_cast<std::size_t>(HudParameter::Count)> values{};
    bool operator==(const GuiHudPresetState&) const = default;
};

struct HudTokens {
    GuiColor surface, text, control, canvas;
    int font_px;
    unsigned transition_ms;
    // Lower bounds over arbitrary sRGB backdrops, including the opaque fallback.
    double text_contrast, control_contrast;
};

struct HudLayout {
    ControlBox pill{}, caption{}, drawer{}, slot{};
    std::array<ControlBox, 8> presets{};  // two columns, row major
    std::array<ControlBox, 3> overlays{}, rows{};
    double unobstructed_percent;
    HudTokens tokens;
};

class GuiHudPresetController {
public:
    const GuiHudPresetState& state() const { return state_; }

    // The board pill and the View menu share this command, even while collapsed.
    HudCommand view_command() const;
    void toggle_inspector() { state_.collapsed = !state_.collapsed; }
    bool set_shortcut(char key);
    // Dispatch only canvas key presses. Leave Tab traversal in shell controls to the host.
    bool key_down(char key, bool text_input_focused, bool modified = false);
    bool activate(char command);

    std::span<const HudControl> controls() const;
    int value(HudParameter parameter) const;
    bool set_value(HudParameter parameter, int value);

    // Physical pixels. Return no layout if the minimum targets cannot fit.
    // Glass is only for studio chrome. Use opaque chrome above circuit geometry.
    std::optional<HudLayout> layout(TextExtent viewport, const OsAppearance& appearance,
                                    bool over_circuit = false) const;
    // Static studio snapshot. Empty if the viewport cannot accommodate the HUD.
    std::string preview_html(TextExtent viewport, const OsAppearance& appearance) const;
    std::string to_json() const;
    bool restore_json(std::string_view json, std::string& error);

private:
    GuiHudPresetState state_;
};

}  // namespace kr
