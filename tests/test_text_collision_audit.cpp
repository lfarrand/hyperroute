// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#include "kr/text_collision_audit.hpp"

#include "kr/cli.hpp"
#include "kr/gui_options.hpp"

#include <catch2/catch_test_macros.hpp>

#include <atomic>
#include <chrono>
#include <cstdint>
#include <fstream>
#include <random>
#include <sstream>

namespace {
namespace fs = std::filesystem;
using namespace kr;

struct Drawings {
    static fs::path unique_dir() {
        static std::atomic<std::uint64_t> seq{0};
        return fs::temp_directory_path() /
            ("kr-text-" + std::to_string(std::chrono::steady_clock::now().time_since_epoch().count()) + "-" +
             std::to_string(std::random_device{}()) + "-" + std::to_string(++seq));
    }
    fs::path dir = unique_dir();
    fs::path sch = dir / "root.kicad_sch", pcb = dir / "board.kicad_pcb", child = dir / "child.kicad_sch";

    Drawings() { REQUIRE(fs::create_directory(dir)); }
    ~Drawings() {
        std::error_code ec;
        fs::remove_all(dir, ec);
        CHECK_FALSE(ec);
    }

    static void write(const fs::path& path, const std::string& data) {
        std::ofstream out(path, std::ios::binary);
        out << data;
        out.close();
        REQUIRE(out.good());
    }

    static std::string read(const fs::path& path) {
        std::ifstream in(path, std::ios::binary);
        REQUIRE(in.good());
        return {std::istreambuf_iterator<char>(in), {}};
    }

    TextCollisionAudit board(const std::string& body) const {
        write(pcb, "(kicad_pcb " + body + ")");
        return audit_text_collisions(pcb);
    }
};

const std::string pen = "(effects (font (size 2.1 2.1) (thickness 0.21)))";

void pair_is(const DrawingAudit& d, const std::string& a, const std::string& b) {
    REQUIRE(d.unavailable.empty());
    REQUIRE(d.collisions.size() == 1);
    const auto& pair = d.collisions.front();
    CHECK(pair.first.find(a) != std::string::npos);
    CHECK(pair.second.find(b) != std::string::npos);
    CHECK(pair.svg.starts_with("<svg "));
    CHECK(pair.svg.find("viewBox=") != std::string::npos);
    CHECK(pair.svg.find("#006abb") != std::string::npos);
    CHECK(pair.svg.find("#df4514") != std::string::npos);
    CHECK(pair.svg.ends_with("</svg>"));
}

TEST_CASE("text collision: repeated sheet uses its own annotation and transformed body", "[text_collision]") {
    Drawings f;
    const auto sheet = [](std::string id) {
        return "(sheet (uuid " + id + ") (at 0 0) (size 4 4)"
               "(property Sheetfile child.kicad_sch (hide yes)))";
    };
    f.write(f.sch, "(kicad_sch (uuid root)" + sheet("a") + sheet("b") + ")");
    const std::string child = R"((kicad_sch (uuid child)
      (lib_symbols (symbol "Part"
        (symbol "Part_1_1" (polyline (uuid line) (pts (xy 0 -2) (xy 0 -3))))
        (symbol "Part_2_1" (rectangle (uuid box) (start 5 5) (end 6 6)))))
      (symbol (lib_id "Part") (uuid chip) (at 10 10 90) (mirror y)
        (property "Reference" "?" (at 8 10 0) (effects (font (size 2.1 2.1))))
        (property "Value" "I" (at 8 10 90) (hide yes))
        (instances (project "root" (path "/root/a" (reference "I") (unit 1))
                                   (path "/root/b" (reference "W") (unit 2)))))))";
    f.write(f.child, child);
    const auto audit = audit_text_collisions(f.sch);
    INFO(audit.json());
    REQUIRE(audit.drawings.size() == 3);
    CHECK(audit.drawings[0].collisions.empty());
    CHECK(audit.drawings[1].scope == "/root/a");
    CHECK(audit.drawings[2].scope == "/root/b");
    pair_is(audit.drawings[1], "chip/Reference/", "chip/polyline/line");
    CHECK(audit.drawings[1].collisions[0].first.ends_with(" IA"));
    CHECK(audit.drawings[2].unavailable.empty());
    CHECK(audit.drawings[2].collisions.empty());
    CHECK(f.read(f.child) == child);
}

TEST_CASE("text collision: a vertical value crosses a label but hidden fields never count", "[text_collision]") {
    Drawings f;
    const std::string source = R"((kicad_sch (uuid root)
      (lib_symbols (symbol "Part" (symbol "Part_1_1" (circle (center 10 10) (radius 1)))))
      (symbol (lib_id Part) (uuid part) (at 0 0 0)
        (property Value I (uuid value) (at 0 0 90) (effects (font (size 2.1 2.1))))
        (property Reference I (at 0 0 0) (effects (font (face missing)) hide))
        (property Hidden I (at 0 0 90) hide))
      (global_label I (uuid net) (shape output) (at 0.0125 0 0) (effects (font (size 2.1 2.1))))))";
    f.write(f.sch, source);
    const auto audit = audit_text_collisions(f.sch);
    REQUIRE_FALSE(audit.passed());
    pair_is(audit.drawings.at(0), "part/Value/value I", "global_label/net I");
    auto clear = source;
    clear.replace(clear.find("0 0 90"), 6, "0 0 0");
    f.write(f.sch, clear);
    CHECK(audit_text_collisions(f.sch).passed());
}

TEST_CASE("text collision: exact pen gap and empty glyph space stay clear", "[text_collision]") {
    Drawings f;
    const auto check = [&](const std::string& x, const std::string& word = "I") {
        f.write(f.sch, "(kicad_sch (uuid root) (label " + word + " (uuid a) (at 0 0)" + pen +
                       ")(label I (uuid b) (at " + x + " 0)" + pen + "))");
        return audit_text_collisions(f.sch);
    };
    CHECK(check("0.211").passed());
    CHECK(check("0", "II").passed());
    pair_is(check("0.209").drawings.at(0), "label/a I", "label/b I");
}

const std::string front = R"((footprint "A" (at 10 10 90) (uuid front)
  (property Reference I (uuid ref) (layer "F.Fab") (at 2 0 0)
    (effects (font (size 2.1 2.1) (thickness 0.21))))
  (fp_rect (uuid outline) (start -2 -3) (end 2 3) (stroke (width 0.1)) (layer "F.Fab"))
  (fp_text user I (layer "F.Fab") (at 2 0 0) (effects hide))
  (property Value I (layer "F.Fab") (at 2 0 0) (hide yes))))";

TEST_CASE("text collision: fabrication reference only checks its own outline and same face", "[text_collision]") {
    Drawings f;
    const auto audit = f.board(front + R"(
      (footprint "B" (uuid back) (at 10 8) (layer "B.Cu")
        (property Reference I (hide yes) (layer "F.Fab"))
        (fp_text user "${REFERENCE}" (uuid plotted) (layer "B.Fab") (at 0 0)
          (effects (font (size 2.1 2.1)) (justify mirror)))
        (fp_circle (center 0 0) (end 4 0) (layer "B.Fab")))
      (gr_text I (uuid adjacent) (at 10 8) (layer "B.Fab") (effects (font (size 1 1))))
      (footprint "Other" (at 10 8)
        (fp_line (start -2 0) (end 2 0) (layer "F.Fab"))))");
    REQUIRE(audit.drawings.size() == 2);
    CHECK(audit.drawings[0].scope == "F.Fab");
    CHECK(audit.drawings[1].scope == "B.Fab");
    pair_is(audit.drawings[0], "front/Reference/ref I", "front/fp_rect/outline");
    pair_is(audit.drawings[1], "back/fp_text/plotted I", "gr_text/adjacent I");
    CHECK_FALSE(audit.passed());
    CHECK(audit.json().find("\"svg\":\"<svg") != std::string::npos);
}

TEST_CASE("text collision: mirrored bearings and opposite faces have clear controls", "[text_collision]") {
    Drawings f;
    const std::string body = R"((footprint "B" (at 0 0) (uuid back)
        (fp_text reference I (uuid plotted) (layer "B.Fab") (at 0 0)
          (effects (font (size 2.1 2.1) (thickness 0.21)) (justify left mirror)))
        (fp_poly (pts (xy -5 -5) (xy 5 -5) (xy 5 5) (xy -5 5)) (layer "B.Fab"))
        (fp_arc (start -5 0) (mid 0 -5) (end 5 0) (layer "B.Fab")))
        (gr_text I (at -0.638 0) (layer "F.Fab") (effects (font (size 1 1))))
        (gr_text I (at 0.638 0) (layer "B.Fab") (effects (font (size 1 1)))))";
    CHECK(f.board(body).passed());
    auto moved = body;
    moved.insert(moved.rfind("0.638"), "-");
    pair_is(f.board(moved).drawings.at(1), "back/fp_text/plotted", "gr_text/");
}

TEST_CASE("text collision: unavailable font and body never give a pass", "[text_collision]") {
    Drawings f;
    auto audit = f.board(R"((footprint "Missing"
      (property Reference I (uuid one) (layer "F.Fab") (at 1 1) (effects (font (size 1 1))))
      (property Reference I (uuid two) (layer "B.Fab") (at 1 1)
        (effects (font (size 1 1) (face "Absent"))))
      (fp_text user I (layer "F.Fab") (at 1 1) (hide yes))))");
    CHECK_FALSE(audit.passed());
    CHECK(audit.drawings.at(0).unavailable.at(0).find("body outline unavailable") != std::string::npos);
    CHECK(audit.drawings.at(1).unavailable.at(0).find("Absent") != std::string::npos);
    CHECK(audit.drawings[0].collisions.empty());
    f.write(f.sch, R"((kicad_sch (uuid root) (label I (at 0 0) (effects (font (face "Missing") (size 1 1))))))");
    CHECK_FALSE(audit_text_collisions(f.sch).passed());
    f.write(f.sch, R"((kicad_sch (uuid root) (label I (at 0 0))))");
    CHECK_FALSE(audit_text_collisions(f.sch).passed());
    CHECK_THROWS(audit_text_collisions(f.dir / "missing.kicad_pcb"));
    f.write(f.pcb, "(other)");
    CHECK_THROWS(audit_text_collisions(f.pcb));
    CHECK_THROWS(audit_text_collisions(f.dir / "unknown"));
}

TEST_CASE("text collision: reflected field selects the pin name and no other stroke", "[text_collision]") {
    Drawings f;
    const std::string source = R"((kicad_sch (uuid root)
      (lib_symbols (symbol Part (pin_names (offset 1.016)) (pin_numbers (hide yes))
        (symbol Part_1_1 (pin input line (uuid in) (at -5 0 0) (length 5)
          (name I (effects (font (size 1.27 1.27)))) (number 1)))))
      (symbol (lib_id Part) (uuid part) (at 0 0 0) (mirror y)
        (property Value I (at -1.016 0 0) (effects (font (size 1.27 1.27)) (justify left))))))";
    f.write(f.sch, source);
    pair_is(audit_text_collisions(f.sch).drawings.at(0), "part/pin/in/1/name", "part/Value");
    auto clear = source;
    clear.replace(clear.find("justify left"), 12, "justify right");
    f.write(f.sch, clear);
    CHECK(audit_text_collisions(f.sch).passed());
}

TEST_CASE("text collision: a curved outline and a reflected field select the plotted objects", "[text_collision]") {
    Drawings f;
    const auto audit = f.board(R"((footprint "B" (uuid body) (at 25 25 90)
      (fp_text reference I (layer "B.Fab") (at 0 0 90)
        (effects (font (size 2.1 2.1) (thickness 0.21)) (justify mirror)))
      (fp_arc (uuid bend) (start -2 2) (mid 0 0) (end 2 2) (layer "B.Fab"))))");
    pair_is(audit.drawings.at(1), "body/fp_text/", "body/fp_arc/bend");
    const auto broken = f.board(R"((footprint A (uuid part)
      (fp_text reference I (layer "F.Fab") (at 0 0) (effects (font (size 1 1))))
      (fp_circle (layer "F.Fab") (center 0 0) (end 0 0))
      (fp_poly (layer "F.Fab") (pts (xy 0 0)))
      (fp_line (layer "F.Fab") (start 0 0))
      (fp_arc (layer "F.Fab") (start 0 0) (mid 0 1) (end 0 2))
      (fp_curve (layer "F.Fab") (start 0 0) (end 0 1)))
      (gr_text_box "box" (layer "B.Fab")))");
    CHECK_FALSE(broken.passed());
    CHECK(broken.drawings[0].unavailable.size() == 6);
    CHECK(broken.drawings[1].unavailable.size() == 1);
}

TEST_CASE("text collision: no substituted type or unresolved reference can pass", "[text_collision]") {
    Drawings f;
    const auto audit = f.board(R"((footprint "A"
      (fp_text user "%R" (layer "B.Fab") (at 0 0))
      (fp_text reference "" (layer "B.Fab") (at 0 0))
      (property Value "quote\"here" (layer "B.Fab") (at 0 0) (effects (font (italic yes) (size 1 1))))
      (fp_text user "Ω" (layer "B.Fab") (at 0 0) (effects (font (size 1 1))))
      (fp_text user "I" (layer "B.Fab") (at 0 0) (effects (font (size 1 1) (bold yes))))))");
    CHECK_FALSE(audit.passed());
    CHECK(audit.drawings[1].unavailable.size() == 4);
    CHECK(audit.json().find("quote\\\"here") != std::string::npos);
}

TEST_CASE("text collision: solid symbol ink covers a field but a hollow outline does not", "[text_collision]") {
    Drawings f;
    std::string drawing = R"((kicad_sch (uuid root)
      (lib_symbols (symbol Part (symbol Part_1_1
        (rectangle (uuid area) (start -3 -3) (end 3 3) (fill (type outline))))))
      (symbol (uuid chip) (lib_id Part) (at 0 0)
        (property Value I (at 0 0) (effects (font (size 1 1)))))))";
    f.write(f.sch, drawing);
    pair_is(audit_text_collisions(f.sch).drawings.at(0), "chip/Value", "chip/rectangle/area");
    drawing.replace(drawing.find("outline"), 7, "background");
    f.write(f.sch, drawing);
    CHECK(audit_text_collisions(f.sch).passed());
}

TEST_CASE("text collision: CLI protects every sheet and GUI selects the read-only audit", "[text_collision]") {
    Drawings f;
    const std::string source = "(kicad_sch (uuid root) (sheet (uuid a) (at 0 0) (size 4 4)"
                               "(property Sheetfile child.kicad_sch (hide yes))))";
    f.write(f.sch, source);
    f.write(f.child, "(kicad_sch (uuid sub))");
    std::ostringstream out, err;
    const std::string option = "--text-collisions";
    CHECK(run_cli({option}, out, err) == kExitUsage);
    CHECK(run_cli({option, f.sch.string(), "--sch-in", f.sch.string()}, out, err) == kExitUsage);
    CHECK(run_cli({option, f.sch.string(), "--report", f.child.string()}, out, err) == kExitUsage);
    CHECK(f.read(f.child) == "(kicad_sch (uuid sub))");
    CHECK(run_cli({option, f.sch.string()}, out, err) == kExitOk);
    CHECK(out.str().find("\"passed\":true") != std::string::npos);
    CHECK(run_cli({option, f.pcb.string()}, out, err) == kExitError);
    f.write(f.pcb, "(kicad_pcb " + front + ")");
    GuiOptionState state;
    state.set_string("text_collisions", f.pcb.string());
    state.set_string("report", (f.dir / "audit.json").string());
    CHECK_FALSE(gui_has_validation_errors(gui_validate_state(state)));
    CHECK(run_cli(gui_build_cli_args(state), out, err) == kExitDrcFailed);
    CHECK(f.read(f.dir / "audit.json").find("fp_rect/outline") != std::string::npos);
    CHECK(f.read(f.pcb) == "(kicad_pcb " + front + ")");
    CHECK(run_cli({option, f.sch.string(), "--report", (f.dir / "missing" / "x").string()}, out, err) == kExitError);
}
}  // namespace
