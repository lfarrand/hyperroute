// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2027 Lee Farrand
#include "kr/gui_schematic_themes.hpp"

namespace kr {

const std::array<SchematicTheme, 8>& schematic_themes() {
    const auto rgb = [](unsigned c) {
        return GuiColor::from_rgba8(static_cast<std::uint8_t>(c >> 16), static_cast<std::uint8_t>(c >> 8),
                                    static_cast<std::uint8_t>(c));
    };
    // Background, wires, pins, component outlines, labels, net names, selection.
    static const std::array<SchematicTheme, 8> themes{{
        {"Altium Midnight", rgb(0x101828), rgb(0x63e6ac), rgb(0xffac83), rgb(0xffdf80), rgb(0xe2ebff), rgb(0x85cdff), rgb(0xff83ce)},
        {"Gruvbox Dark", rgb(0x282828), rgb(0xb8bb26), rgb(0xfe8019), rgb(0xfabd2f), rgb(0xebdbb2), rgb(0x83a598), rgb(0xfb94ac)},
        {"Nord Dark", rgb(0x2e3440), rgb(0x88c0d0), rgb(0xd8a1bd), rgb(0xebcb8b), rgb(0xeceff4), rgb(0xa3be8c), rgb(0xff9a85)},
        {"One Dark", rgb(0x282c34), rgb(0x98c379), rgb(0xe8979d), rgb(0x61afef), rgb(0xd8dee9), rgb(0xcba6f7), rgb(0xffd68a)},
        {"Tokyo Night", rgb(0x1a1b26), rgb(0x7aa2f7), rgb(0xff9e64), rgb(0xbb9af7), rgb(0xc0caf5), rgb(0x7dcfff), rgb(0x9ece6a)},
        {"Solarized Dark", rgb(0x002b36), rgb(0x42c7b5), rgb(0xd7ae50), rgb(0x78baf5), rgb(0xeee8d5), rgb(0xc4cf75), rgb(0xff8fbd)},
        {"Dracula Dark", rgb(0x282a36), rgb(0x50fa7b), rgb(0xffb86c), rgb(0xbd93f9), rgb(0xf8f8f2), rgb(0x8be9fd), rgb(0xff79c6)},
        {"High-Contrast Obsidian", rgb(0x000000), rgb(0x00ffff), rgb(0xffff00), rgb(0xffffff), rgb(0xffefa8), rgb(0x72ff72), rgb(0xff85ff)}
    }};
    return themes;
}

GuiThemeTokens SchematicTheme::canvas() const {
    auto t = gui_theme_tokens(GuiThemeId::Dark);
    t.canvas_bg = t.card_elevated_bg = background;
    t.status_ok_fg = wire;
    t.accent_subtle_fg = pin;
    t.accent_secondary_fg = body;
    t.text_primary = t.text_secondary = label;
    t.accent_primary = net;
    t.focus_ring = selection;
    return t;
}

}  // namespace kr
