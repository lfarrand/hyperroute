// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#include "kr/gui_schematic.hpp"

#include <catch2/catch_test_macros.hpp>

#include <algorithm>
#include <chrono>
#include <cmath>
#include <fstream>
#include <iterator>

namespace {
using namespace kr::schematic;
namespace fs = std::filesystem;

struct Files {
    fs::path dir = fs::temp_directory_path() /
        ("kr-schematic-" + std::to_string(std::chrono::steady_clock::now().time_since_epoch().count()));
    fs::path root = dir / "mixer.kicad_sch";
    fs::path child = dir / "channel.kicad_sch";

    Files() { REQUIRE(fs::create_directory(dir)); }
    ~Files() {
        std::error_code ec;
        fs::remove_all(dir, ec);
        CHECK_FALSE(ec);
    }

    static void write(const fs::path& path, const std::string& bytes) {
        std::ofstream out(path, std::ios::binary);
        out << bytes;
        out.close();
        REQUIRE(out.good());
    }

    static std::string read(const fs::path& path) {
        std::ifstream in(path, std::ios::binary);
        REQUIRE(in.good());
        return {std::istreambuf_iterator<char>(in), {}};
    }
};

std::string block(const std::string& id, const std::string& file) {
    return "(sheet (uuid " + id + ") (at 0 0) (size 10 5)"
           "(property \"Sheetname\" \"Channel\" (at 0 0))"
           "(property \"Sheetfile\" \"" + file + "\" (at 0 5))"
           "(pin \"OUT\" output (at 10 2 0)))";
}

bool near(Point a, Point b) { return std::hypot(a.x - b.x, a.y - b.y) < 1e-8; }

TEST_CASE("Repeated sheet paths select the annotated unit and retain independent cameras", "[gui_schematic]") {
    Files f;
    const auto root = "(kicad_sch (uuid root)" + block("a", "channel.kicad_sch") +
                      block("b", "channel.kicad_sch") + ")\r\n";
    const auto child = "(kicad_sch (uuid channel)" + block("nested", "amp.kicad_sch") + ")";
    const std::string amp = R"((kicad_sch (uuid amp)
      (lib_symbols (symbol "cached"
        (symbol "IC_0_1" (rectangle (start 0 0) (end 1 1) (fill (type background))))
        (symbol "IC_1_1" (pin input line (at -5.08 -2.54 90) (length 2.54) (name "IN") (number "1")))
        (symbol "IC_2_1" (pin input clock (at -5.08 -2.54 90) (length 2.54) (name "IN") (number "5")))
        (symbol "IC_2_2" (pin input line (at 0 0 0) (length 5) (name "X") (number "9")))))
      (symbol (lib_id "Device:IC") (lib_name "cached") (uuid chip) (at 83.82 83.82 90) (mirror x)
        (unit 1) (property "Reference" "U?" (at 80 80))
        (instances
          (project "another" (path "/root/b/nested" (reference "U90") (unit 1)))
          (project "older" (path "/root/b/nested" (reference "U91") (unit 1)))
          (project "mixer"
            (path "/root/a/nested" (reference "U2") (unit 1))
            (path "/root/b/nested" (reference "U3") (unit 2)))))
      (wire (pts (xy 86.36 78.74) (xy 94 78.74)))
      (wire (pts (xy 90 75) (xy 90 82)))
      (junction (at 94 78.74) (diameter 0))
      (label "SIG" (at 94 78.74 90) (effects (justify left)))))";
    Files::write(f.root, root);
    Files::write(f.child, child);
    Files::write(f.dir / "amp.kicad_sch", amp);
    Viewer viewer;
    viewer.open(f.root);
    REQUIRE(viewer.sheets().size() == 5);
    REQUIRE(viewer.current().pins.at(0).name == "OUT");
    for (const auto& sheet : viewer.sheets()) REQUIRE(sheet.issues.empty());
    viewer.visit(2);
    auto& a = viewer.current();
    REQUIRE(a.path == "/root/a/nested");
    REQUIRE(a.pins.size() == 1);
    // KiCad 10.0.9 SVG for the rotated, mirrored audio jack from the multichannel demo.
    CHECK(near(a.pins[0].contact, {86.36, 78.74}));
    CHECK(near(a.pins[0].body, {83.82, 78.74}));
    REQUIRE(a.strokes.size() == 5);
    CHECK(near(a.strokes[2].points[0], a.pins[0].contact));
    CHECK(a.strokes.back().ink == Ink::Junction);
    CHECK(near(a.strokes.back().points[0], {94, 78.74}));
    CHECK(a.texts.back().vertical);
    CHECK(a.texts.back().value == "SIG");
    for (double dpi : {1.0, 1.5}) {
        a.fit({800 * dpi, 600 * dpi});
        const Point cursor = a.camera.project(a.pins[0].contact);
        for (double zoom : {2.0, 0.25, 4.0}) {
            a.camera.zoom(cursor, zoom);
            CHECK(near(a.camera.project(a.strokes[2].points[0]), cursor));
            viewer.pick(cursor, 4 * dpi);
            REQUIRE(viewer.selected());
            CHECK(viewer.selected()->unit == 1);
            CHECK(viewer.selected()->reference == "U2");
            CHECK(viewer.selected()->symbol_id == "chip");
            viewer.pick(a.camera.project({90, 78.74}), 4 * dpi);
            CHECK_FALSE(viewer.selected());
        }
    }
    const auto saved = a.camera;
    viewer.visit(4);
    auto& b = viewer.current();
    REQUIRE(b.path == "/root/b/nested");
    CHECK(b.camera.scale == 0);
    REQUIRE(b.pins.size() == 1);
    b.fit({400, 200});
    viewer.pick(b.camera.project({85, 78.74}), 2);
    REQUIRE(viewer.selected());
    CHECK(viewer.selected()->number == "5");
    CHECK(viewer.selected()->unit == 2);
    CHECK(viewer.selected()->reference == "U3");
    CHECK(b.texts[b.texts.size() - 2].value == "U3B");
    viewer.back();
    CHECK_FALSE(viewer.selected());
    CHECK(viewer.current().path == "/root/b");
    viewer.visit(2);
    viewer.open(f.root);
    CHECK(viewer.current().path == "/root/a/nested");
    CHECK(near(viewer.current().camera.center, saved.center));
    CHECK(viewer.current().camera.scale == saved.scale);
    CHECK(Files::read(f.root) == root);
    CHECK(Files::read(f.child) == child);
    CHECK(Files::read(f.dir / "amp.kicad_sch") == amp);
}

TEST_CASE("Sheet UUIDs ignore hex case in the tree, annotations and saved view", "[gui_schematic]") {
    Files f;
    const std::string root = "203cc2bf-f6fc-43f5-9a16-6804dfef98e8";
    const std::string child = "28f12a69-adb8-432e-b16f-23450e62f642";
    const std::string upper = "28F12A69-ADB8-432E-B16F-23450E62F642";
    const auto path = "/" + root + "/" + child;
    Files::write(f.root, "(kicad_sch (uuid 203CC2BF-F6FC-43F5-9A16-6804DFEF98E8)" +
                         block(upper, "channel.kicad_sch") + ")");
    const std::string start = R"((kicad_sch (uuid child)
      (lib_symbols (symbol "OpAmp"
        (symbol "Amp_1_1" (pin input line (at 0 0 0) (length 2) (name "IN") (number "2")))
        (symbol "Amp_2_1" (pin input line (at 0 0 0) (length 2) (name "IN") (number "6")))))
      (symbol (lib_id "OpAmp") (at 20 30 0) (unit 1) (property "Reference" "IC2" (at 0 0)))";
    const auto annotation = "(path \"" + path + "\" (reference \"IC3\") (unit 2))";
    const auto other = "(project \"Mixer\" (path \"" + path + "\" (reference \"IC2\") (unit 1)))";
    const auto write_annotation = [&](const std::string& records) {
        Files::write(f.child, start + "(instances " + other + "(project \"mixer\" " + records + "))))");
    };
    write_annotation(annotation);
    Viewer v;
    v.open(f.root);
    REQUIRE(v.sheets().size() == 2);
    v.visit(1);
    const auto check_pin = [&] {
        auto& s = v.current();
        REQUIRE(s.path == path);
        CHECK(s.name == "Channel");
        REQUIRE(s.issues.empty());
        REQUIRE(s.pins.size() == 1);
        v.pick(s.camera.project({20, 30}), 3);
        REQUIRE(v.selected());
        CHECK(v.selected()->number == "6");
        CHECK(v.selected()->unit == 2);
        CHECK(v.selected()->reference == "IC3");
        CHECK(s.texts.back().value == "IC3B");
    };
    v.current().fit({800, 600});
    v.current().camera.zoom({50, 20}, 3);
    const auto camera = v.current().camera;
    check_pin();

    const auto alias = "(path \"/203CC2BF-f6fc-43f5-9a16-6804DFEF98E8/" + upper +
                       "\" (reference \"IC3\") (unit 2))";
    Files::write(f.root, "(kicad_sch (uuid " + root + ")" + block(child, "channel.kicad_sch") +
                         block(upper, "absent.kicad_sch") + ")");
    write_annotation(alias);
    v.open(f.root);
    REQUIRE(v.sheets().size() == 2);
    CHECK(v.sheets()[0].issues.at(0).find("duplicate") != std::string::npos);
    CHECK(near(v.current().camera.center, camera.center));
    CHECK(v.current().camera.scale == camera.scale);
    check_pin();

    // Neither the saved property nor the similarly named project identifies this pin.
    const auto check_unresolved = [&] {
        v.open(f.root);
        REQUIRE(v.current().path == path);
        CHECK_FALSE(v.current().issues.empty());
        CHECK(v.current().pins.empty());
        CHECK(v.current().texts.empty());
        v.pick(camera.project({20, 30}), 3);
        CHECK_FALSE(v.selected());
    };
    write_annotation(alias + "(path \"" + path + "\" (reference \"IC2\") (unit 1))");
    check_unresolved();
    write_annotation("(path \"/different\" (reference \"IC2\") (unit 1))");
    check_unresolved();
    write_annotation("(path \"" + path + "\" (unit 1))");
    check_unresolved();
    Files::write(f.child, start + "))");
    check_unresolved();
}

TEST_CASE("Visible vector geometry and stacked pins use sheet coordinates", "[gui_schematic]") {
    Files f;
    Files::write(f.root, R"((kicad_sch (uuid root)
      (lib_symbols (symbol "power:GND" (power)
        (pin_names (hide yes)) (pin_numbers hide)
        (symbol "GND_0_1"
          (polyline (pts (xy 0 0) (xy 0 -2)) (stroke (width 0.25) (type solid)))
          (arc (start 0 0) (mid 1 1) (end 2 0))
          (circle (center 0 0) (radius 0.5) (fill (type outline)))
          (pin power_in line (at 0 0 90) (length 0) (hide yes)))))
      (symbol (lib_id "power:GND") (at 3 4 0) (mirror y)
        (property "Reference" "#P1" (at 0 0) (effects (hide yes)))
        (property "Value" "GND" (at 3 7 0)))
      (bus (pts (xy 0 0) (xy 4 0)) (stroke (width 0)))
      (bus_entry (at 4 0) (size -1 1))
      (no_connect (at 0 3))
      (global_label "RESET" (at 1 2 0))
      (hierarchical_label "OUT" (at 4 5 0))
      (text "Note" (at 5 7 0) (effects (font (size 2 2))))
      (sheet (uuid x) (at 0 0) (size 10 10)
        (property "Sheetname" "test" (at 0 0))
        (property "Sheetfile" "absent.kicad_sch" (at 0 10))
        (pin "a" input (at 0 1 180)) (pin "b" input (at 0 1 180)))))");
    Viewer v;
    v.open(f.root);
    auto& s = v.current();
    REQUIRE(s.issues.empty());
    REQUIRE(s.strokes.size() == 11);
    CHECK(near(s.strokes[0].points.back(), {3, 6}));
    CHECK(near(s.strokes[1].points.front(), {2, 4}));
    CHECK(s.strokes[1].radius == 1);
    CHECK(s.strokes[2].fill == Fill::Solid);
    CHECK(s.strokes[3].ink == Ink::Bus);
    CHECK(near(s.strokes[4].points.back(), {3, 1}));
    CHECK(near(s.strokes[7].points.front(), {4, 5}));
    CHECK(near(s.strokes[7].points[3], {5.27, 5}));
    CHECK(s.texts[0].value == "GND");
    CHECK(s.texts[1].value == "RESET");
    CHECK(s.texts[2].value == "OUT");
    CHECK(s.texts[5].value == "File: absent.kicad_sch");
    CHECK(s.texts[3].height == 2);
    REQUIRE(s.pins.size() == 2);
    s.fit({600, 400});
    for (auto name : {"a", "b", "a"}) {
        v.pick(s.camera.project({0, 1}), 4);
        REQUIRE(v.selected());
        CHECK(v.selected()->number == name);
    }
    v.visit(1);
    CHECK_FALSE(v.current().issues.empty());
}

TEST_CASE("A reflected, inverted pin ends at the bubble and selects through it", "[gui_schematic]") {
    Files f;
    Files::write(f.root, R"((kicad_sch (uuid root)
      (lib_symbols (symbol "Connector"
        (symbol "CONN_1_2"
          (pin passive inverted (at -8.89 2.54 0) (length 6.35) (name "") (number "1")))))
      (symbol (lib_id "Connector") (at 41.91 66.04 0) (mirror y) (unit 1) (body_style 2)
        (property "Reference" "P102" (at 43.18 66.04 90)))))");
    Viewer v;
    v.open(f.root);
    auto& s = v.current();
    REQUIRE(s.issues.empty());
    REQUIRE(s.strokes.size() == 2);
    REQUIRE(s.texts.size() == 2);
    // KiCad 10.0.9 complex_hierarchy, P102. The last 1.27 mm belongs to the bubble.
    CHECK(near(s.strokes[0].points.at(0), {45.085, 63.5}));
    CHECK(s.strokes[0].radius == 0.635);
    CHECK(near(s.strokes[1].points.at(0), {50.8, 63.5}));
    CHECK(near(s.strokes[1].points.at(1), {45.72, 63.5}));
    s.fit({800, 600});
    v.pick(s.camera.project({45.085, 63.5}), 3);
    REQUIRE(v.selected());
    CHECK(v.selected()->reference == "P102");
}

TEST_CASE("A broken sheet stays local and a failed reload retains the last view", "[gui_schematic]") {
    Files f;
    Files::write(f.root, "(kicad_sch (uuid root)" + block("a", "channel.kicad_sch") +
                 block("b", "mixer.kicad_sch") + block("a", "channel.kicad_sch") +
                 "(image (at 0 0)) (wire (pts (xy 2 2))) (symbol (lib_id X) (at 0 0)))");
    Files::write(f.child, "(kicad_sch (uuid child))");
    Viewer v;
    v.open(f.root);
    REQUIRE(v.sheets().size() == 3);
    REQUIRE(v.current().issues.size() == 4);
    CHECK(v.current().issues[0].find("image") != std::string::npos);
    CHECK(v.sheets()[2].issues.at(0).find("Recursive") != std::string::npos);
    v.visit(1);
    REQUIRE(v.current().issues.empty());
    CHECK(v.current().strokes.empty());
    REQUIRE_THROWS(v.visit(3));
    Files::write(f.root, "(kicad_pcb)");
    REQUIRE_THROWS(v.open(f.root));
    CHECK(v.current().path == "/root/a");
    Files::write(f.root, "(kicad_sch (uuid \"\"))");
    REQUIRE_THROWS(v.open(f.root));
    Files::write(f.root, "(kicad_sch (uuid root))");
    v.open(f.root);
    CHECK(v.current().path == "/root");
    CHECK_FALSE(v.current().issues.empty());
}
}  // namespace
