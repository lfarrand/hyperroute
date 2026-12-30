// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#include "kr/keymap_presets.hpp"
#include "strict_json.hpp"

#include <algorithm>
#include <array>
#include <stdexcept>
#include <tuple>

namespace kr {
namespace {
struct Command {
    const char *id, *label, *category;
    std::array<const char*, 4> keys;
};

constexpr Command commands[] = {
    {"route", "Place track", "Route", {"R", "X", "P T", "route"}},
    {"via", "Place via", "Route", {"V", "V", "P V", "via"}},
    {"part", "Place part", "Place", {"P", "A", "P P", "part"}},
    {"move", "Move", "Edit", {"M", "M", "E M", "move"}},
    {"rules", "Design rules", "Design", {"Ctrl+R", "Ctrl+R", "D R", "rules"}},
    {"clear", "Reset error markers", "Tools", {"Shift+M", "Shift+M", "T M", "clear"}},
    {"fit", "Fit board", "View", {"Ctrl+0", "Home", "V F", "fit"}},
    {"ripup", "Remove routing", "Route", {"U", "Shift+Delete", "U", "ripup"}},
    {"ratsnest", "Show connections", "View", {"N", "N", "N", "ratsnest"}},
    {"drc", "Check rules", "Tools", {"D", "Ctrl+Shift+D", "T D", "drc"}},
    {"grid", "Toggle grid", "View", {"G", "Ctrl+Shift+G", "G", "grid"}},
    {"copy", "Copy", "Edit", {"Ctrl+C", "Ctrl+C", "Ctrl+C", "copy"}},
    {"delete", "Delete", "Edit", {"Delete", "Delete", "Delete", "delete"}},
    {"undo", "Undo", "Edit", {"Ctrl+Z", "Ctrl+Z", "Ctrl+Z", "undo"}},
    {"redo", "Redo", "Edit", {"Ctrl+Shift+Z", "Ctrl+Shift+Z", "Ctrl+Shift+Z", "redo"}},
    {"save", "Save", "File", {"Ctrl+S", "Ctrl+S", "Ctrl+S", "save"}},
    {"save-as", "Save as", "File", {"Ctrl+Shift+S", "Ctrl+Shift+S", "Ctrl+Shift+S", "Ctrl+Shift+S"}},
    {"copy-cli", "Copy CLI", "Edit", {"Ctrl+Alt+K C", "Ctrl+Alt+K C", "Ctrl+Alt+K C", "Ctrl+Alt+K C"}},
    {"export-gerber", "Export Gerber", "File", {"Ctrl+Alt+K E", "Ctrl+Alt+K E", "Ctrl+Alt+K E", "Ctrl+Alt+K E"}},
    {"palette", "Find command", "Tools", {"Ctrl+K", "Ctrl+K", "Ctrl+K", "Ctrl+K"}}};

// Use ASCII names for punctuation so JSON and event keys have one spelling.
std::string stroke(std::string_view key) {
    constexpr std::array<std::string_view, 4> mods{"Ctrl", "Cmd", "Alt", "Shift"};
    unsigned mask = 0;
    for (;;) {
        auto i = key.find('+');
        if (i == key.npos) break;
        auto it = std::find(mods.begin(), mods.end(), key.substr(0, i));
        if (it == mods.end()) return {};
        unsigned bit = 1u << (it - mods.begin());
        if (mask & bit) return {};
        mask |= bit;
        key.remove_prefix(i + 1);
    }
    if (key.empty() || key.size() > 32 || key == "Esc" || key == "Escape" ||
        std::find(mods.begin(), mods.end(), key) != mods.end() ||
        key.find_first_not_of("abcdefghijklmnopqrstuvwxyzABCDEFGHIJKLMNOPQRSTUVWXYZ0123456789") != key.npos)
        return {};
    std::string out;
    for (unsigned i = 0; i < mods.size(); ++i)
        if (mask & (1u << i)) {
            out += mods[i];
            out += '+';
        }
    if (key.size() == 1 && key.front() >= 'a' && key.front() <= 'z')
        out += static_cast<char>(key.front() - 'a' + 'A');
    else
        out += key;
    return out;
}
} // namespace

Keymap::Keymap(KeymapPreset preset, std::uint64_t timeout, bool command_primary)
    : timeout_(timeout), command_primary_(command_primary) {
    if (!timeout) throw std::invalid_argument("Chord timeout must be positive");
    select(preset);
}

void Keymap::select(KeymapPreset preset) { rebuild(preset, {}); }

void Keymap::rebuild(KeymapPreset preset, Bindings edits) {
    Bindings active;
    std::vector<Node> tree(1);
    for (const auto& c : commands) {
        auto& keys = active[c.id];
        std::string_view s = c.keys.at(static_cast<std::size_t>(preset));
        if (auto it = edits.find(c.id); it != edits.end()) {
            keys = it->second;
            if (keys.empty()) continue;
        } else if (preset == KeymapPreset::CommandAliasEda && s.find('+') == s.npos) {
            for (char ch : s) keys.push_back(stroke({&ch, 1}));
        } else {
            while (!s.empty()) {
                auto i = s.find(' ');
                auto& key = keys.emplace_back(s.substr(0, i));
                if (command_primary_ && key.starts_with("Ctrl+")) key.replace(0, 4, "Cmd");
                if (i == s.npos) break;
                s.remove_prefix(i + 1);
            }
        }
        auto conflict = [&](std::string kind, const std::string& other) {
            throw std::invalid_argument(kind + " binding for " + c.id + " and " + other);
        };
        std::size_t n = 0;
        for (auto& key : keys) {
            auto& node = tree[n];
            if (!node.command.empty()) conflict("Prefix", node.command);
            node.hints.push_back({key, c.id, c.label, c.category});
            auto [pos, inserted] = node.children.emplace(key, tree.size());
            n = pos->second;
            if (inserted) tree.emplace_back();
        }
        if (!tree[n].command.empty()) conflict("Duplicate", tree[n].command);
        if (!tree[n].children.empty()) conflict("Prefix", tree[n].hints.front().command_id);
        tree[n].command = c.id;
    }
    for (auto& [id, keys] : edits)
        if (!active.contains(id)) throw std::invalid_argument("Unknown command " + id);
    for (auto& node : tree)
        std::sort(node.hints.begin(), node.hints.end(), [](const auto& a, const auto& b) {
            return std::tie(a.key, a.command_id) < std::tie(b.key, b.command_id);
        });
    preset_ = preset;
    overrides_ = std::move(edits);
    bindings_ = std::move(active);
    nodes_ = std::move(tree);
    cancel();
}

void Keymap::expire(std::uint64_t tick) {
    if (tick < last_ || tick - last_ >= timeout_) cancel();
}

KeymapEvent Keymap::press(std::string_view key, std::uint64_t tick, bool focused) {
    expire(tick);
    if (focused || key == "Esc" || key == "Escape") {
        bool consumed = !focused && current_ != 0;
        cancel();
        return {consumed, {}};
    }
    const auto& next = nodes_[current_].children;
    auto it = next.find(stroke(key));
    if (it == next.end()) {
        cancel();
        return {};
    }
    current_ = it->second;
    last_ = tick;
    auto& command = nodes_[current_].command;
    if (!command.empty()) cancel();
    return {true, command};
}

std::vector<ChordHint> Keymap::hints(std::uint64_t tick) {
    expire(tick);
    return current_ ? nodes_[current_].hints : std::vector<ChordHint>{};
}

void Keymap::import_json(std::string_view text) {
    using Kind = detail::JsonValue::Kind;
    detail::JsonValue root;
    std::string error;
    if (!detail::StrictJsonParser(text).parse(root, error) || root.kind != Kind::Object)
        throw std::invalid_argument("Expected keymap object " + error);
    Bindings edits;
    for (auto& [id, value] : root.obj_val) {
        if (value.kind != Kind::Array || value.arr_val.size() > 32)
            throw std::invalid_argument("Expected up to 32 strokes for " + id);
        auto& keys = edits[id];
        for (auto& k : value.arr_val) {
            auto key = stroke(k.str_val);
            if (k.kind != Kind::String || key.empty()) throw std::invalid_argument("Invalid stroke for " + id);
            keys.push_back(std::move(key));
        }
    }
    rebuild(preset_, std::move(edits));
}

std::string Keymap::export_json() const {
    std::string out = "{";
    for (auto& [id, keys] : overrides_) {
        if (out.size() > 1) out += ',';
        out += '"';
        out += id;
        out += "\":[";
        for (auto& key : keys) {
            if (out.back() != '[') out += ',';
            out += '"';
            out += key;
            out += '"';
        }
        out += ']';
    }
    return out + "}";
}
} // namespace kr
