// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2027 Lee Farrand
#include "gui_padstack_editor.hpp"
#include "kr/input_sha256.hpp"
#include "kr/kicad_pcb.hpp"
#include "kr/padstack_library_editor.hpp"

#include <catch2/catch_test_macros.hpp>
#include <algorithm>
#include <fstream>
#include <future>
#include <random>

namespace {
using namespace kr;
namespace fs = std::filesystem;

HrPad post() {
    return {"post", 1, 500000, 20000,         50000,
            0,      0, 0,      FabFace::Back, std::vector<HrPadLayer>(2, {false, 1200000, 200000})};
}

HrPad revision() {
    auto p = post();
    ++p.revision;
    p.drill_nm = 550000;
    p.layers.front().diameter_nm = 1400000;
    p.layers.front().antipad_nm = 250000;
    p.layers.back().diameter_nm = 1350000;
    return p;
}

std::string board(const HrPad& def, std::string extra = {}, std::string pitch = "15") {
    std::string bytes = R"pcb((kicad_pcb (version 20260206) (generator "pcbnew")
 (general (thickness 1.6))
 (layers (0 "F.Cu" signal) (2 "B.Cu" signal) (1 "F.Mask" user) (3 "B.Mask" user) (25 "Edge.Cuts" user))
 (net 1 "N")
)pcb";
    auto footprint = [&](std::string ref, std::string x) {
        bytes += " (footprint \"post\" (layer \"F.Cu\") (at " + x + " 10)\n";
        bytes += "  (property \"Reference\" \"" + ref + "\" (at 0 -2) (layer \"F.SilkS\"))\n  ";
        bytes += hrpad_property(def, "1") + "\n";
        bytes +=
            "  (pad \"1\" thru_hole circle (at 0.000 0 90) (net 1 \"N\") " + hrpad_geometry(def) + "))\n";
    };
    footprint("J1", "10");
    footprint("J2", pitch);
    return bytes + extra + R"pcb(
 (gr_rect (start 5 5) (end 25 25) (stroke (width 0.05) (type default)) (fill no) (layer "Edge.Cuts")))
)pcb";
}

const std::string track = R"((segment (start 10 10) (end 15 10) (width 0.2) (layer "F.Cu") (net 1)))";
const std::string via = R"((via (at 11.5 10) (size 0.5) (drill 0.25) (layers "F.Cu" "B.Cu") (net 1)))";

bool contains(const std::vector<std::string>& holds, const std::string& text) {
    return std::any_of(holds.begin(), holds.end(), [&](const auto& h) { return h.find(text) != h.npos; });
}

TEST_CASE("Standalone face overrides use canonical bytes in one and four workers", "[hrpad]") {
    auto p = post();
    p.layers[0].paste_ppm = 600000;
    p.layers[1].mask_expansion_nm = 70000;
    p.layers[1].paste_ppm = 0;
    auto work = [&] { return HrPad::parse(" \n" + p.json()).json() + p.sha256(); };
    auto serial = work();
    std::vector<std::future<std::string>> workers;
    for (int i = 0; i < 4; ++i) workers.push_back(std::async(std::launch::async, work));
    for (auto& w : workers) REQUIRE(w.get() == serial);
    REQUIRE(HrPad::parse(p.json()) == p);
    REQUIRE(p.sha256() != post().sha256());
    REQUIRE_THROWS(hrpad_geometry(p));
    p.layers[1].mask_expansion_nm.reset();
    CHECK(hrpad_geometry(p).find("F.Paste") != std::string::npos);
    CHECK(hrpad_geometry(p).find("B.Paste") == std::string::npos);
    p.layers[1].paste_ppm = 100000;
    REQUIRE_THROWS(hrpad_geometry(p));
    p.layers[1].paste_ppm = -1;
    REQUIRE_THROWS(p.json());
    p = post();
    p.plating_nm = 0;
    REQUIRE_THROWS(hrpad_geometry(p));
    auto bytes = p.json();
    bytes[bytes.find("version\":1") + 9] = '2';
    REQUIRE_THROWS(HrPad::parse(bytes));
    REQUIRE_THROWS(hrpad_property(p, ""));
}

TEST_CASE("KiCad save defaults preserve the binding and the original formatting", "[hrpad]") {
    auto p = post();
    p.paste_ppm = 700000;
    for (auto& layer : p.layers) {
        layer.spokes = 4;
        layer.spoke_width_nm = 200000;
        layer.angle_deg = 45;
    }
    auto bytes = board(p, track);
    REQUIRE(bytes.find("*.Paste") != std::string::npos);
    REQUIRE(bytes.find("thermal_bridge_angle") == std::string::npos);
    bytes.insert(bytes.find("(net 1 \"N\") (size"), "(remove_unused_layers no) ");
    auto changed = p;
    ++changed.revision;
    changed.layers.front().angle_deg = 30;
    changed.layers.front().paste_ppm = 0;
    HrPadLibrary lib({p}, {{"resaved", bytes}});
    REQUIRE(lib.approve(lib.preview(changed)));
    CHECK(lib.boards().at("resaved").find("(thermal_bridge_angle 30)") != std::string::npos);
    CHECK(lib.boards().at("resaved").find("B.Paste") != std::string::npos);
    CHECK(lib.rollback());
    CHECK(lib.boards().at("resaved") == bytes);
    bytes.replace(bytes.find("layers no"), 9, "layers yes");
    REQUIRE_THROWS(HrPadLibrary({p}, {{"resaved", bytes}}));
}

TEST_CASE("Native diff requires every board, binding, original byte and exact new geometry", "[hrpad]") {
    const auto p = post(), next = revision();
    const auto original = board(p, track);
    auto unrelated = p;
    unrelated.id = "other";
    const HrPadBoards boards{
        {"first.kicad_pcb", original}, {"other", board(unrelated)}, {"second", original + "\n"}};
    HrPadLibrary lib({p, unrelated}, boards);
    REQUIRE_FALSE(lib.rollback());
    REQUIRE(lib.verify().empty());
    REQUIRE_THROWS(lib.preview(p));
    const auto diff = lib.preview(next);
    REQUIRE(diff.holds.empty());
    REQUIRE(diff.changes.size() == 4);
    CHECK(diff.changes.front().board == "first.kicad_pcb");
    CHECK(diff.changes.back().board == "second");
    CHECK(diff.changes.back().before.footprint == "J2");
    CHECK(diff.old_layers[0].annular_nm == 350000);
    CHECK(diff.new_layers[0].annular_nm == 425000);
    CHECK(diff.new_layers[0].hole_nm == 550000);
    CHECK(diff.new_layers[0].land.antipad_nm == 250000);
    for (const auto& c : diff.changes) {
        CHECK(c.before.location == c.after.location);
        CHECK(c.before.sha256 == p.sha256());
        CHECK(c.after.sha256 == next.sha256());
        CHECK(c.original_pad.find("(drill 0.460000)") != std::string::npos);
        CHECK(c.proposed_pad.find("(drill 0.510000)") != std::string::npos);
    }
    REQUIRE(lib.boards() == boards);
    REQUIRE_FALSE(lib.approve({}));
    auto moved = boards;
    auto& first = moved.at("first.kicad_pcb");
    first.replace(first.find("at 10 10"), 8, "at 11 10");
    HrPadLibrary repositioned({p, unrelated}, moved);
    REQUIRE_FALSE(repositioned.approve(diff));
    REQUIRE(repositioned.boards() == moved);
    auto altered = diff;
    altered.changes.pop_back();
    REQUIRE_FALSE(lib.approve(altered));
    altered = diff;
    altered.changes.front().after.location.x_nm++;
    REQUIRE_FALSE(lib.approve(altered));
    altered = diff;
    altered.changes.back().after.location.pin = "2";
    REQUIRE_FALSE(lib.approve(altered));
    altered = diff;
    altered.changes[1].proposed_pad += " ";
    REQUIRE_FALSE(lib.approve(altered));
    REQUIRE(lib.boards() == boards);
    REQUIRE_FALSE(lib.rollback());
    REQUIRE(lib.approve(diff));
    REQUIRE_FALSE(lib.approve(diff));
    REQUIRE(lib.verify().empty());
    REQUIRE(lib.boards().at("first.kicad_pcb") == board(next, track));
    REQUIRE(lib.boards().at("other") == boards.at("other"));
    REQUIRE(lib.definition("post") == next);
    const auto before = read_kicad_pcb(original);
    REQUIRE(lib.rollback());
    REQUIRE_FALSE(lib.rollback());
    REQUIRE(lib.boards() == boards);
    REQUIRE(lib.definition("post") == p);
    const auto after = read_kicad_pcb(lib.boards().at("first.kicad_pcb"));
    for (const auto& fp : before.footprints) {
        const auto* restored = after.find_footprint(fp.reference);
        REQUIRE(restored);
        CHECK(input_sha256(original.substr(fp.byte_start, fp.byte_end - fp.byte_start)) ==
              input_sha256(
                  after.raw_text.substr(restored->byte_start, restored->byte_end - restored->byte_start)));
    }
}

TEST_CASE("A footprint can reference the same definition twice without changing its other pins", "[hrpad]") {
    const auto p = post();
    auto other = p;
    other.id = "aux";
    std::string bytes = board(p);
    const auto add = [](const HrPad& pad, const std::string& pin, const std::string& at) {
        return hrpad_property(pad, pin) + " (pad \"" + pin + "\" thru_hole circle (at " + at + ") " +
               hrpad_geometry(pad) + ")";
    };
    const auto aux = add(other, "A3", "-2.50 3");
    bytes.insert(bytes.find("))\n (footprint") + 1, add(p, "A2", "-2.50 0") + aux);
    HrPadLibrary lib({p, other}, {{"mixed", bytes}});
    const auto review = lib.preview(revision());
    REQUIRE(review.changes.size() == 3);
    CHECK(review.changes[1].before.location.pin == "A2");
    CHECK(review.changes[1].before.location.x_nm == -2500000);
    REQUIRE(lib.approve(review));
    const auto& updated = lib.boards().at("mixed");
    CHECK(updated.find(aux) != std::string::npos);
    CHECK(updated.find("(at -2.50 0)") != std::string::npos);
    REQUIRE(lib.rollback());
    CHECK(lib.boards().at("mixed") == bytes);
}

TEST_CASE("Binding-only updates also require a clean approved diff", "[hrpad]") {
    const auto p = post(), next = revision();
    const auto sha = p.sha256();
    PadBinding a{"U1", p.id, sha, {"1", 0, 0}}, b{"U1", p.id, sha, {"2", 1500000, 0}};
    PadstackEditor close({p}, {a, b}, 150000);
    auto diff = close.preview(next);
    REQUIRE(diff.front().clearance_hold);
    REQUIRE_FALSE(close.apply(next, diff));
    b.location.x_nm = 2000000;
    PadstackEditor clear({p}, {a, b}, 150000);
    REQUIRE_FALSE(clear.apply(next, diff));
    REQUIRE(clear.apply(next, clear.preview(next)));
    REQUIRE(clear.undo());
    REQUIRE(clear.bindings().front() == a);
    auto other = p;
    other.id = "long";
    other.layers.resize(4, p.layers.front());
    b.padstack_id = other.id;
    b.sha256 = other.sha256();
    PadstackEditor mixed({p, other}, {a, b}, 150000);
    REQUIRE(mixed.preview(next).front().clearance_hold);
}

TEST_CASE("Clearance and annular gates hold the whole transaction before commit", "[hrpad]") {
    HrPadBoards boards{{"safe", board(post())}, {"dense", board(post(), {}, "11.45")}};
    HrPadLibrary lib({post()}, boards);
    REQUIRE(lib.verify().empty());
    auto diff = lib.preview(revision());
    REQUIRE(contains(diff.holds, "dense J1.1 F.Cu clearance to J2.1"));
    REQUIRE_FALSE(lib.approve(diff));
    diff.holds.clear();
    REQUIRE_FALSE(lib.approve(diff));
    auto bad = revision();
    bad.layers.back().diameter_nm = 849999;
    diff = lib.preview(bad);
    REQUIRE(contains(diff.holds, "B.Cu annular ring"));
    REQUIRE_FALSE(lib.approve(diff));
    REQUIRE(lib.boards() == boards);
    REQUIRE_FALSE(lib.rollback());
    HrPadLibrary separate({post()}, {{"near", board(post(), R"(
 (footprint "test" (layer "F.Cu") (at 11.4 10)
 (property "Reference" "R4") (pad "2" smd rect (at 0 0) (size 1 1) (layers "F.Cu"))))")}});
    REQUIRE(contains(separate.preview(revision()).holds, "clearance to R4.2"));
    HrPadLibrary custom({post()}, {{"custom", board(post(), R"(
 (footprint "test" (layer "F.Cu") (at 14 12)
 (property "Reference" "R7") (pad "1" smd custom (at 0 0) (size 1 1) (layers "F.Cu"))))")}});
    REQUIRE(contains(custom.preview(revision()).holds, "unsupported neighbour"));
}

TEST_CASE("Embedded annuli check track interiors, copper widths, arcs and via spans", "[hrpad]") {
    auto next = revision();
    auto& f = next.layers[0];
    f.ring_inner_nm = 1000000;
    f.route_outer_nm = 1100000;
    auto& b = next.layers.back();
    b.ring_inner_nm = 1000000;
    b.via_outer_nm = 1250000;
    const auto arc = R"((arc (start 10 10) (mid 11 11) (end 12 10) (width 0.2) (layer "F.Cu") (net 1)))";
    HrPadLibrary lib({post()}, {{"routed", board(post(), track + via)}, {"arc", board(post(), arc)}});
    const auto diff = lib.preview(next);
    REQUIRE(contains(diff.holds, "routed J1.1 F.Cu route keepout"));
    REQUIRE(contains(diff.holds, "arc J1.1 F.Cu route keepout"));
    REQUIRE(contains(diff.holds, "B.Cu via keepout"));
    REQUIRE_FALSE(contains(diff.holds, "F.Cu via keepout"));
    REQUIRE_FALSE(lib.approve(diff));
    HrPadLibrary placement({next}, {{"board", board(next, track + via)}});
    REQUIRE(contains(placement.verify(), "via keepout"));
    REQUIRE(contains(placement.verify(), "route keepout"));
    f.route_outer_nm = 0;
    --b.via_outer_nm;
    REQUIRE(lib.preview(next).holds.empty());
    auto other = track;
    other.replace(other.find("net 1"), 5, "net 0");
    REQUIRE(
        contains(HrPadLibrary({post()}, {{"project", board(post(), other)}}).verify(), "clearance to route"));
}

TEST_CASE("Invalid sources cannot supply a binding or a different pad center", "[hrpad]") {
    auto p = post();
    REQUIRE_THROWS(HrPadLibrary({p, p}, {}));
    REQUIRE_THROWS(HrPadLibrary({p}, {}, {-1, 0}));
    REQUIRE_THROWS(HrPadLibrary({p}, {{"x", board(revision())}}));
    auto reject = [&](std::string from, std::string to) {
        auto bytes = board(p);
        bytes.replace(bytes.find(from), from.size(), to);
        REQUIRE_THROWS(HrPadLibrary({p}, {{"x", bytes}}));
    };
    reject("HRPAD.1", "HRPAD.3");
    auto equivalent = board(p);
    equivalent.replace(equivalent.find("0.460000"), 8, "0.46");
    REQUIRE(HrPadLibrary({p}, {{"x", equivalent}}).verify().empty());
    reject("J2", "J1");
    reject("circle", "oval");
    reject("(at 0.000 0 90)", "(at 1 2) (at 2 3)");
    reject("(drill 0.460000)", "(drill 0.460000 (offset 0.1 0))");
    reject("(size 1.200000 1.200000)", "(size 1.3 1.3)");
    reject("(solder_mask_margin 0.050000)", "");
    reject("(solder_mask_margin 0.050000)", "(offset 1 2)");
    reject("(net 1 \"N\") (size", "(clearance 0.5) (size");
    reject("HRPAD.1", "HRPAD.");
    p.layers.resize(4, p.layers[0]);
    REQUIRE_THROWS(HrPadLibrary({p}, {{"x", board(p)}}));
}

TEST_CASE("Editor shows effective cuts, mask, paste, plating and thermal geometry", "[hrpad]") {
    auto p = post();
    p.layers.resize(4, p.layers.front());
    p.layers[1].plane = true;
    p.layers[1].spokes = 4;
    p.layers[1].spoke_width_nm = 150000;
    p.backdrill_nm = 700000;
    p.stop_layer = 2;
    p.layers.front().paste_ppm = 500000;
    p.layers[1].route_outer_nm = 1300000;
    p.layers[1].via_outer_nm = 1500000;
    auto view = padstack_view(p);
    REQUIRE(view.layers.size() == 4);
    REQUIRE(view.layers.back().barrel_nm == 0);
    REQUIRE(view.layers.back().hole_nm == 700000);
    REQUIRE(view.layers.front().barrel_nm == 20000);
    REQUIRE(view.layers.front().mask_diameter_nm == 1300000);
    REQUIRE(view.layers.front().paste_diameter_nm == 600000);
    REQUIRE(view.layers[1].mask_diameter_nm == 0);
    REQUIRE(view.radius_nm == 1500000);
    REQUIRE(view.spans[1].size() == 7);
    REQUIRE(view.spans.front().front().outer_nm == 230000);
    REQUIRE(hrpad_geometry(p).find("(backdrill") != std::string::npos);
    REQUIRE(hrpad_geometry(p).find("thermal_bridge_width") != std::string::npos);
    p.layers[1].mask_expansion_nm = 100;
    REQUIRE_THROWS(p.json());
}

TEST_CASE("GUI edits invalidate approval and undo restores a native snapshot", "[hrpad]") {
    const auto bytes = board(post(), track);
    GuiPadstackEditor model(post(), {{"sample.kicad_pcb", bytes}});
    REQUIRE_FALSE(model.approve());
    REQUIRE_FALSE(model.rollback());
    REQUIRE_FALSE(model.undo());
    REQUIRE_FALSE(model.redo());
    model.edit(post());
    model.edit(revision());
    model.preview();
    REQUIRE(model.review());
    REQUIRE(model.undo());
    REQUIRE_FALSE(model.review());
    REQUIRE(model.redo());
    REQUIRE(model.draft() == revision());
    auto other = revision();
    other.id = "copy";
    model.edit(other);
    REQUIRE_THROWS(model.preview());
    REQUIRE(model.undo());
    model.edit(revision());
    model.preview();
    REQUIRE(model.approve());
    REQUIRE_FALSE(model.undo());
    REQUIRE(model.library().boards().begin()->second == board(revision(), track));
    REQUIRE(model.rollback());
    REQUIRE(model.library().boards().begin()->second == bytes);
}

struct Scratch {
    fs::path dir = fs::temp_directory_path() / ("hrpad-" + std::to_string(std::random_device{}()));
    Scratch() { REQUIRE(fs::create_directory(dir)); }
    ~Scratch() {
        std::error_code ec;
        fs::remove_all(dir, ec);
    }
};

TEST_CASE("Offline authoring and snapshot export preserve source files", "[hrpad]") {
    Scratch temp;
    const auto out = temp.dir / "new", path = temp.dir / "project.kicad_pcb";
    const auto bytes = board(post(), track);
    std::ofstream(path, std::ios::binary) << bytes;
    GuiPadstackEditor(post()).export_snapshot(out);
    const auto file = out / "post.hrpad";
    REQUIRE(fs::exists(file));
    PadstackPanel panel;
    REQUIRE_THROWS(panel.load());
    panel.inputs = path.string();
    REQUIRE_THROWS(panel.load());
    panel.inputs = file.string() + "\r\n\n" + path.string();
    panel.load();
    panel.model.edit(revision());
    REQUIRE_THROWS(panel.model.export_snapshot(temp.dir / "update"));
    panel.model.preview();
    REQUIRE(panel.model.approve());
    panel.model.export_snapshot(temp.dir / "update");
    REQUIRE_THROWS(panel.model.export_snapshot(out));
    auto read = [](const fs::path& p) {
        std::ifstream in(p, std::ios::binary);
        return std::string(std::istreambuf_iterator<char>(in), {});
    };
    CHECK(read(temp.dir / "update" / "1-project.kicad_pcb") == board(revision(), track));
    CHECK(read(temp.dir / "update" / "post.hrpad") == revision().json());
    CHECK(read(file) == post().json());
    CHECK(read(path) == bytes);
    panel.inputs += "\n" + path.string();
    REQUIRE_THROWS(panel.load());
    auto copy = post();
    copy.id = "copy";
    GuiPadstackEditor duplicate(post(), {}, {}, {copy});
    duplicate.edit(copy);
    REQUIRE_THROWS(duplicate.export_snapshot(temp.dir / "duplicate"));
    REQUIRE_FALSE(fs::exists(temp.dir / "duplicate.staging"));
    panel.inputs = (temp.dir / "missing").string();
    REQUIRE_THROWS(panel.load());
}
} // namespace

TEST_CASE("A plated chamfer uses the shortest distance to each copper edge", "[hrpad][903]") {
    const auto original = post();
    auto pad = original;
    ++pad.revision;
    for (auto& land : pad.layers) {
        land.diameter_nm = 1400000;
        land.height_nm = 1200000;
        land.chamfer_nm = 550000;
    }
    auto restored = HrPad::parse(pad.json());
    REQUIRE(restored == pad);
    CHECK(restored.sha256() == pad.sha256());
    CHECK(restored.json() == pad.json());
    CHECK(original.json().find("chamfer_nm") == std::string::npos);
    const auto shape = pad.layers.front().copper({});
    REQUIRE(shape.pts.size() == 8);
    CHECK(shape.pts[0].x == -150);
    CHECK(shape.pts[0].y == -600);
    CHECK(shape.pts[2].x == 700);
    CHECK(shape.pts[2].y == -50);
    const auto ring = 750000 / std::sqrt(2.) - 250000;
    CHECK(PadstackEditor::section(pad).front().annular_nm == ring);
    CHECK(hrpad_geometry(pad).find("(chamfer_ratio 0.4583333333)") != std::string::npos);
    const auto bytes = board(original, track);
    HrPadLibrary library({original}, {{"test", bytes}});
    auto review = library.preview(pad);
    REQUIRE(review.changes.size() == 2);
    REQUIRE(library.approve(review));
    auto updated = library.boards().at("test");
    CHECK(updated.find("thru_hole roundrect") != std::string::npos);
    CHECK(updated.find("(shape roundrect)") != std::string::npos);
    CHECK(HrPadLibrary({restored}, {{"test", updated}}).verify().empty());
    auto bad = updated;
    bad.replace(bad.find("0.4583333333"), 12, "0.45");
    CHECK_THROWS(HrPadLibrary({restored}, {{"test", bad}}));
    auto round = original;
    round.revision = 3;
    CHECK(library.approve(library.preview(round)));
    CHECK(library.boards().at("test").find("chamfer") == std::string::npos);
    HrPadLibrary strict({original}, {{"test", bytes}}, {280331, 200000});
    auto rejected = strict.preview(pad);
    CHECK(contains(rejected.holds, "annular ring"));
    CHECK_FALSE(strict.approve(rejected));
    HrPadLibrary exact({original}, {{"test", bytes}}, {280330, 200000});
    CHECK(exact.preview(pad).holds.empty());
    // A probe at the cut corner clears the bevel. A closer probe touches copper.
    auto probe = [&](std::string at) {
        HrPadLibrary test(
            {original},
            {{"test",
              board(original, "(via (at " + at + ") (size 0.2) (drill 0.1) (layers \"F.Cu\" \"B.Cu\"))")}});
        return test.preview(pad).holds;
    };
    CHECK(probe("10.6 10.6").empty());
    CHECK(contains(probe("10.58 10.58"), "clearance to via"));
    auto invalid = pad;
    invalid.drill_nm = 1100000;
    CHECK_THROWS(invalid.json());
    invalid = pad;
    invalid.layers.back().chamfer_nm = 600000;
    CHECK_THROWS(invalid.json());
    invalid = pad;
    invalid.layers.front().height_nm = 0;
    CHECK_THROWS(invalid.json());
    invalid = pad;
    invalid.plating_nm = 0;
    CHECK_THROWS(invalid.json());
}
