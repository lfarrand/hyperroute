// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand

#include "test_environment.hpp"
#include "kr/scene_2d.hpp"

#include <catch2/catch_test_macros.hpp>

#include <cstdlib>
#include <iostream>
#include <stdexcept>

namespace kr::detail {
const char* scene_2d_js();
}

namespace {
using namespace kr::scene2d;
using Word = std::uint32_t;

Scene fixture(View view) {
    Scene s;
    s.view = view;
    s.revision = 0xfedcba9876543210ull;
    s.tolerance_nm = 500;
    s.objects = {{"U1"}, {"P1", none, 0}, {"Z1"}};
    s.layers = {{"B.Cu", 128, {1, 2, 3, 3, 3}}, {"F.Cu", 255, {3, 6, 7, 8, 9}}};
    if (view == View::sheet) {
        s.instances = {{"/"}, {"/a", 0}, {"/b", 0}};
        s.objects = {{"U1", 1}, {"P1", 1, 0}, {"U1", 2}};
        s.layers[0].id = "wires";
        s.layers[1].id = "notes";
    }
    s.coordinates = {
        -10,-10, 10,-10, 10,10, -10,10,     // zone
        0,0, 10,6, 3,45000,                 // rounded pad
        -3,-3, 3,-3, 3,3, -3,3,            // cutout
        0,0, 5, 0,0, 3,4, 1,                // circle and line
        1,1, 2,3, 4,1, 2,                   // three-point arc
        0,0, 2, 5,5, 8,-90000,              // hole and label
        10,20, 300,150, 2,1};               // image
    s.primitives = {
        {2, Shape::polygon, 0, 8}, {1, Shape::round_rect, 8, 6}, {2, Shape::polygon, 14, 8},
        {1, Shape::circle, 22, 3}, {0, Shape::line, 25, 5}, {1, Shape::arc, 30, 7},
        {1, Shape::circle, 37, 3}, {0, Shape::label, 40, 4, "1 \xce\xa9"},
        {0, Shape::image, 44, 6, {}, std::string("\xff\0\x03\xff\x07\0\x80\0", 8)}};
    return s;
}

// The Node test also runs these exact packets with the script that the server embeds.
void emit(bool valid, const std::string& bytes) {
    if (!krtest::environment("KR_EMIT_2D")) return;
    std::cout << "verify(" << (valid ? "true" : "false") << ",[";
    for (unsigned char b : bytes) std::cout << unsigned(b) << ',';
    std::cout << "]);\n";
}

TEST_CASE("2D scene readers preserve the display and reject invalid references", "[scene_2d]") {
    if (krtest::environment("KR_EMIT_2D"))
        std::cout << "\n// BEGIN HR2D\n" << kr::detail::scene_2d_js();
    Scene empty;
    empty.layers.push_back({"empty"});
    for (const auto& s : {fixture(View::board), fixture(View::sheet), empty}) {
        const auto bytes = encode(s);
        CHECK(decode(bytes) == s);
        CHECK(encode(decode(bytes)) == bytes);
        std::size_t i = 0;
        paint(bytes, [&](const Scene& scene, const Layer& layer, Word first) {
            CHECK(scene == s);
            CHECK(layer == s.layers.at(i));
            CHECK(first == (i ? s.layers.at(i - 1).ends.back() : 0));
            return layer.id;
        }, [&](const std::string& id, double opacity) {
            CHECK(id == s.layers.at(i).id);
            CHECK(opacity == s.layers.at(i).opacity / 255.0);
            ++i;
        });
        CHECK(i == s.layers.size());
        emit(true, bytes);
    }

    auto reject = [](const std::string& bytes) {
        CHECK_THROWS_AS(paint(bytes, [](const Scene&, const Layer&, Word) {
            FAIL("Invalid data reached display");
            return 0;
        }, [](int, double) {}), std::invalid_argument);
        emit(false, bytes);
    };
    auto set_word = [](std::string& bytes, Word word, Word value) {
        for (int i = 0; i < 4; ++i) bytes.at(4 * word + i) = char((value >> (8 * i)) & 255);
    };
    auto mutate = [&](std::string bytes, Word word, Word value) {
        CAPTURE(word, value);
        set_word(bytes, word, value);
        reject(bytes);
    };
    const auto b = encode(fixture(View::board));
    const auto s = encode(fixture(View::sheet));
    constexpr Word layer = 14 + 3 * 3, primitive = layer + 7 * 2, coords = primitive + 5 * 9;
    reject("");
    reject(b.substr(0, 4 * coords + 1));
    reject(b.substr(0, b.size() - 1));
    reject(b + "x");
    // Each individual count fits. Their sum exceeds the packet budget.
    auto oversized = b;
    set_word(oversized, 11, 8388608);
    set_word(oversized, 13, 33554432);
    reject(oversized);
    for (Word j : {0, 1, 2, 3, 7, 8, 9, 10, 11, 12, 13}) mutate(b, j, none);
    mutate(b, 6, 0);
    mutate(b, 2, 1);
    mutate(b, 14, 0);                     // empty identity
    mutate(b, 15, 0);                     // sheet link on a board
    mutate(b, 16, 1);                     // cycle via P1
    mutate(b, 19, none - 1);
    mutate(s, 15, 0);                     // root parent
    mutate(s, 17, 1);                     // sheet cycle
    mutate(s, 21, 3);                     // bad sheet
    mutate(s, 28, 0);                     // parent on another sheet
    mutate(s, 27, 1);                     // duplicate U1 on the same sheet
    mutate(b, layer + 1, 256);
    mutate(b, layer + 2, 2);              // pad in a zone range
    mutate(b, layer + 3, 0);              // reversed range
    mutate(b, layer + 7 + 6, 10);
    mutate(b, layer + 7 + 6, 8);          // unclaimed image
    mutate(b, primitive, 3);              // bad object
    mutate(b, primitive + 1, 99);
    mutate(b, primitive + 2, none);
    mutate(b, primitive + 3, none);
    mutate(b, primitive + 4, 1);
    mutate(b, primitive + 5 + 2, 7);      // overlap
    mutate(b, primitive + 5 + 1, 99);
    mutate(b, primitive + 7 * 5 + 4, 0);
    mutate(b, primitive + 8 * 5 + 4, 4);
    mutate(b, coords + 12, 4);            // excessive pad radius
    mutate(b, coords + 24, 0);
    mutate(b, coords + 29, none);
    mutate(b, coords + 36, 0);
    mutate(b, coords + 42, 0);
    mutate(b, coords + 48, 0x7fffffff);
    for (const auto& invalid : {std::string("\0x", 2), std::string("\xc0\x80"), std::string("\xe0\xa0"),
                                std::string("\xc2x"), std::string("\xed\xa0\x80x"), std::string("\xf4\x90\x80\x80")}) {
        auto bad = b;
        bad.replace(4 * (coords + 50) + (invalid.size() == 4 ? 6 : 0), invalid.size(), invalid);
        reject(bad);
    }
    auto bad = fixture(View::board);
    bad.primitives[0].rgba = "data";
    CHECK_THROWS_AS(encode(bad), std::invalid_argument);
    bad = fixture(View::board);
    bad.layers[1].id = bad.layers[0].id;
    CHECK_THROWS_AS(encode(bad), std::invalid_argument);
    auto duplicate = b;
    duplicate[4 * (coords + 50) + 10] = 'B';
    reject(duplicate);
    if (krtest::environment("KR_EMIT_2D")) std::cout << "// END HR2D\n";
}
}  // namespace
