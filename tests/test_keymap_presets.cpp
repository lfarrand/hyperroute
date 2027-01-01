// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2027 Lee Farrand
#include "kr/keymap_presets.hpp"

#include <catch2/catch_test_macros.hpp>
#include <catch2/matchers/catch_matchers.hpp>
#include <algorithm>
#include <stdexcept>

namespace {
using namespace kr;
constexpr KeymapPreset presets[] = {KeymapPreset::HyperRouteDefault, KeymapPreset::KiCad10,
                                    KeymapPreset::AltiumTwoKeyChords, KeymapPreset::EagleAliases};

TEST_CASE("Every desktop binding has exactly one reachable leaf and all its hints", "[keymap][915]") {
    for (const auto preset : presets) for (const bool mac : {false, true}) {
        Keymap map(preset, 5, mac);
        const auto& bindings = map.bindings();
        REQUIRE(bindings.size() == 20);
        std::uint64_t tick = 0;
        for (const auto& [id, keys] : bindings) {
            CAPTURE(id, mac);
            REQUIRE_FALSE(keys.empty());
            std::string prefix;
            for (std::size_t n = 0; n < keys.size(); ++n) {
                const auto event = map.press(keys[n], ++tick);
                REQUIRE(event.consumed);
                if (n + 1 == keys.size()) {
                    CHECK(event.command_id == id);
                    CHECK(map.hints(tick).empty());
                    CHECK(map.prefix(tick).empty());
                    break;
                }
                REQUIRE(event.command_id.empty());
                prefix += (n ? " " : "") + keys[n];
                CHECK(map.prefix(tick) == prefix);
                const auto hints = map.hints(tick);
                std::size_t count = 0;
                for (const auto& [other, sequence] : bindings) {
                    if (sequence.size() <= n || !std::equal(keys.begin(), keys.begin() + n + 1, sequence.begin()))
                        continue;
                    REQUIRE(sequence.size() > n + 1);
                    ++count;
                    CHECK(std::count_if(hints.begin(), hints.end(), [&](const auto& h) {
                        return h.key == sequence[n + 1] && h.command_id == other && !h.label.empty();
                    }) == 1);
                }
                CHECK(count == hints.size());
            }
            if (keys.size() == 1) continue;
            map.press(keys.front(), ++tick);
            CHECK(map.press("Escape", ++tick) == KeymapEvent{true, {}});
            CHECK(map.hints(tick).empty());
            map.press(keys.front(), ++tick);
            CHECK_FALSE(map.hints(tick + 4).empty());
            tick += 5;
            CHECK(map.prefix(tick).empty());
            map.press(keys.front(), ++tick);
            CHECK(map.press(keys[1], ++tick, true) == KeymapEvent{});
            CHECK(map.hints(tick).empty());
        }
    }
}

TEST_CASE("Custom bindings report both sides and preserve a live chord on error", "[keymap][915]") {
    Keymap map(KeymapPreset::AltiumTwoKeyChords);
    map.import_json(R"({"part":["F12"],"clear":[]})");
    const auto saved = map.export_json();
    map.press("P", 0);
    for (const auto& [input, expected] : std::map<std::string, std::string>{
             {R"({"via":["p","t"]})", "Duplicate conflict between via [P T] and route [P T]"},
             {R"({"via":["P"]})", "Prefix conflict between via [P] and route [P T]"},
             {R"({"via":["P","T","X"]})", "Prefix conflict between via [P T X] and route [P T]"},
             {R"({"route":["Shift+Ctrl+r"],"move":["Ctrl+Shift+R"]})",
              "Duplicate conflict between move [Ctrl+Shift+R] and route [Ctrl+Shift+R]"}}) {
        CHECK_THROWS_WITH(map.import_json(input), expected);
        CHECK(map.export_json() == saved);
        CHECK(map.prefix(1) == "P");
    }
    for (auto bad : {"null", R"({"part":["NotAKey"]})", R"({"part":["Ctrl+Escape"]})",
                     R"({"part":["?"]})", R"({"part":["Ctrl+Equal"]})", R"({"via":["V"],})", R"({"part":[]}false)"}) {
        CHECK_THROWS_AS(map.import_json(bad), std::invalid_argument);
    }
    std::string long_sequence = R"({"route":["Q")";
    for (int n = 1; n < 32; ++n) long_sequence += R"(,"Q")";
    Keymap limit;
    limit.import_json(long_sequence + "]}");
    CHECK(limit.bindings().at("route").size() == 32);
    CHECK_THROWS_AS(limit.import_json(long_sequence + R"(,"Q"]})"), std::invalid_argument);
    CHECK(map.press("V", 2).command_id == "via");
    map.import_json(saved);
    CHECK(map.press("F12", 3).command_id == "part");
    CHECK(map.export_json() == saved);
    map.press("P", 4);
    CHECK_THROWS_AS(map.set_timeout(0), std::invalid_argument);
    CHECK(map.prefix(4) == "P");
    map.set_timeout(2);
    CHECK(map.prefix(4).empty());
    map.press("P", 5);
    CHECK(map.hints(7).empty());
    map.press("P", 8);
    map.select(KeymapPreset::KiCad10);
    CHECK(map.prefix(8).empty());
    CHECK(map.export_json() == "{}");
}

TEST_CASE("Repeated event streams give identical commands, consumed flags and HUDs", "[keymap][915]") {
    const auto replay = [] {
        std::vector<std::pair<KeymapEvent, std::vector<ChordHint>>> log;
        Keymap map;
        for (auto preset : presets) {
            map.select(preset);
            std::uint64_t tick = 0;
            for (const auto key : {"P", "T", "P", "V", "E", "M", "D", "R", "Esc", "R", "O", "U", "T", "E"}) {
                const auto event = map.press(key, ++tick);
                log.emplace_back(event, map.hints(tick));
            }
        }
        return log;
    };
    const auto first = replay();
    CHECK(first == replay());
    CHECK(first == replay());
}
} // namespace
