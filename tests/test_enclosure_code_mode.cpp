// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#include "kr/gui_enclosure_studio.hpp"

#include <catch2/catch_approx.hpp>
#include <catch2/catch_test_macros.hpp>

#include <bit>
#include <charconv>
#include "kr/portable_from_chars.hpp"
#include <cmath>
#include <cstdint>
#include <algorithm>

namespace {
using namespace kr;
using Catch::Approx;
using Format = EnclosureFormat;

KiCadPcb fixture(bool parts = true) {
    std::string source = R"((kicad_pcb (version 20240108) (general (thickness 1.6))
        (gr_rect (start 10 20) (end 90 70) (layer Edge.Cuts)))";
    if (parts)
        source += R"(
        (footprint "MountingHole" (layer "F.Cu") (at 16 26) (property "Reference" "H1")
          (pad "1" np_thru_hole circle (at 0 0) (size 3 3) (drill 3) (layers "*.Cu")))
        (footprint "MountingHole" (layer "F.Cu") (at 84 64) (property "Reference" "H2")
          (pad "1" np_thru_hole circle (at 0 0) (size 3.2 3.2) (drill 3.2) (layers "*.Cu")))
        (footprint "Connector" (layer "F.Cu") (at 50 20) (property "Reference" "J1")
          (property "EnclosureBody" "9 5 4") (property "EnclosurePort" "edge 10 5 2 1 0"))
        (footprint "part" (layer "F.Cu") (at 62 38) (property "Reference" "U1")
          (property "Height" "6 mm") (fp_rect (start -2 -2) (end 2 2) (layer "F.CrtYd") (width 0.1))))";
    return read_kicad_pcb(source + ")");
}

uint32_t little(std::string_view s, size_t p, int n = 4) {
    uint32_t result = 0;
    for (int i = 0; i < n; ++i) result |= uint32_t(static_cast<unsigned char>(s.at(p + i))) << (i * 8);
    return result;
}

EnclosureMesh read_stl(std::string_view s) {
    auto count = little(s, 80);
    REQUIRE(s.size() == 84 + size_t(count) * 50);
    EnclosureMesh mesh(count);
    for (size_t i = 0; i < count; ++i)
        for (int j = 0; j < 9; ++j) mesh[i][j / 3][j % 3] = std::bit_cast<float>(little(s, 96 + 50 * i + 4 * j));
    return mesh;
}

EnclosureMesh read_package(std::string_view bytes) {
    REQUIRE(bytes.substr(bytes.size() - 22, 4) == "PK\5\6");
    REQUIRE(little(bytes, bytes.size() - 12, 2) == 3);
    size_t pos = 0;
    std::string_view xml;
    for (int i = 0; i < 3; ++i) {
        REQUIRE(bytes.substr(pos, 4) == "PK\3\4");
        REQUIRE(little(bytes, pos + 8, 2) == 0);
        auto length = little(bytes, pos + 18);
        auto path = bytes.substr(pos + 30, little(bytes, pos + 26, 2));
        pos += 30 + path.size();
        if (path == "3D/3dmodel.model") xml = bytes.substr(pos, length);
        pos += length;
    }
    REQUIRE(bytes.substr(pos, 4) == "PK\1\2");
    REQUIRE(xml.find("unit=\"millimeter\"") != xml.npos);
    auto numbers = [](std::string_view record, auto& target) {
        for (auto& x : target) {
            record.remove_prefix(record.find("=\"") + 2);
            auto [end, ec] = kr::from_chars_portable(record.data(), record.data() + record.size(), x);
            if (ec != std::errc{} || end == record.data() + record.size() || *end != '"')
                FAIL("Invalid mesh coordinate or triangle index");
        }
    };
    std::vector<EnclosurePoint> points;
    EnclosureMesh mesh;
    while ((pos = xml.find("<vertex ")) != xml.npos) {
        xml.remove_prefix(pos + 8);
        numbers(xml, points.emplace_back());
    }
    while ((pos = xml.find("<triangle ")) != xml.npos) {
        xml.remove_prefix(pos + 10);
        std::array<size_t, 3> t;
        numbers(xml, t);
        mesh.push_back({points.at(t[0]), points.at(t[1]), points.at(t[2])});
    }
    return mesh;
}

void check_step(std::string_view text, size_t triangles) {
    REQUIRE(text.starts_with("ISO-10303-21;\nHEADER;"));
    REQUIRE(text.ends_with("ENDSEC;\nEND-ISO-10303-21;\n"));
    for (auto key : {"AUTOMOTIVE_DESIGN", "CLOSED_SHELL", "MANIFOLD_SOLID_BREP", "SI_UNIT(.MILLI.,.METRE.)"})
        REQUIRE(text.find(key) != text.npos);
    size_t count = 0, faces = 0;
    text.remove_prefix(text.find("DATA;\n") + 6);
    while (text.starts_with("#")) {
        auto record = text.substr(0, text.find('\n'));
        text.remove_prefix(record.size() + 1);
        if (!record.ends_with(";")) FAIL("Unterminated STEP record");
        if (record.find("=ADVANCED_FACE(") != record.npos) ++faces;
        auto parse = [&]() {
            size_t id = 0;
            auto [end, ec] = std::from_chars(record.data() + 1, record.data() + record.size(), id);
            if (ec != std::errc{}) throw std::runtime_error("Missing entity");
            record.remove_prefix(size_t(end - record.data()));
            return id;
        };
        auto id = parse();
        if (id != ++count || !record.starts_with("=")) FAIL("Non-contiguous entity");
        for (size_t p; (p = record.find('#')) != record.npos;) {
            record.remove_prefix(p);
            auto ref = parse();
            if (!ref || ref >= id) FAIL("Unresolved entity reference");
        }
    }
    CHECK(faces == triangles);
}

TEST_CASE("Live case bindings yield one closed solid and repeatable manufacturing files", "[enclosure-code]") {
    auto board = fixture();
    auto b = enclosure_board_bindings(board);
    REQUIRE(b.mounting_holes.size() == 2);
    REQUIRE(b.connectors.size() == 1);
    CHECK(b.outline.size() == 4);
    CHECK(b.width == 80);
    CHECK(b.depth == 50);
    CHECK(b.thickness == Approx(1.6));
    CHECK(b.mounting_holes[0].ref == "H1");
    CHECK(b.mounting_holes[0].x == 16);
    CHECK(b.connectors[0].side == 2);
    CHECK(b.connectors[0].width == 10);
    auto script = generate_starter_enclosure_script(board);
    CHECK(std::count(script.begin(), script.end(), '\n') <= 30);
    auto a = compile_enclosure_script(board, script);
    auto again = compile_enclosure_script(board, script);
    auto& v = a.body().verification;
    CHECK(v.valid());
    CHECK(v.components == 1);
    CHECK(v.boundary_edges == 0);
    CHECK(v.non_manifold_edges == 0);
    CHECK(v.non_manifold_vertices == 0);
    CHECK(v.degenerate_triangles == 0);
    CHECK(v.bounds == EnclosureBounds{{{7, 17, 0}, {93, 73, 23.6}}});
    CHECK(a.body().mass_g == Approx(v.volume_mm3 * .00104));
    CHECK(a.collisions().empty());
    CHECK(a.min_wall_mm() >= .8);
    size_t patches = 0;
    for (auto& f : a.faces())
        if (f.radius_mm == Approx(1.2)) ++patches;
    CHECK(patches >= 32);
    REQUIRE(a.exportable());
    for (auto format : {Format::Step, Format::Stl, Format::ThreeMF, Format::Obj}) {
        auto bytes = a.export_bytes(format);
        REQUIRE(bytes == again.export_bytes(format));
        if (format == Format::ThreeMF) CHECK((read_package(bytes) == a.body().mesh));
        if (format == Format::Step) check_step(bytes, a.body().mesh.size());
        if (format == Format::Stl) {
            auto check = ParametricEnclosureAuthor::verify(read_stl(bytes));
            CHECK(check.valid());
            CHECK(check.volume_mm3 == Approx(v.volume_mm3).epsilon(.0001));
        }
        if (format == Format::Obj) CHECK(bytes.find("\nf ") != bytes.npos);
    }
    board.footprints[0].pads[0].position_um.x += 2000;
    board.footprints[2].position_um.x += 3000;
    auto moved = compile_enclosure_script(board, script);
    CHECK((a.body().mesh != moved.body().mesh));
}

TEST_CASE("Profile booleans, edge treatments and exact planar measures", "[enclosure-code]") {
    auto board = fixture(false);
    auto build = [&](std::string_view s) { return compile_enclosure_script(board, s); };
    auto box = build("box(0,0,0,8,6,4)\njoin box(4,0,0,8,6,4)\nintersect box(2,1,1,9,4,5)\ncut box(4,2,0,2,2,6)");
    CHECK(box.body().verification.volume_mm3 == Approx((9 * 4 - 4) * 3));
    CHECK(box.min_wall_mm() == Approx(1));
    CHECK(box.body().verification.bounds == EnclosureBounds{{{2, 1, 1}, {11, 5, 4}}});
    CHECK(build("box(0,0,0,10,10,10)\nchamfer_edges(2)").body().verification.volume_mm3 == Approx(920));
    auto rounded = build("box(0,0,0,10,10,10)\nfillet_edges(2)\nshell(1)");
    CHECK(rounded.body().verification.valid());
    CHECK(rounded.min_wall_mm() == Approx(std::cos(std::acos(-1) / 32)).epsilon(.001));
    auto tube = build("cylinder(0,0,0,5,12)\nhole(0,0,-1,3,15)");
    CHECK(tube.body().verification.volume_mm3 == Approx(16 * std::sin(std::acos(-1) / 16) * 16 * 12));
    CHECK(build("box(0,0,0,10,10,10)\nslot(2,2,-1,6,2,12)").body().verification.euler == 0);
    CHECK(build("for v in board.outline\nlet p = v.x + v.y\nend\nbox(0,0,0,2,2,2)").exportable());
    CHECK(build("box(0,0,0,5,5,2)\nfor c in board.connectors\nlet u = 1/c.width\nend").exportable());
}

TEST_CASE("Component envelopes use solid occupancy and board side", "[enclosure-code]") {
    auto board = fixture();
    auto hit = compile_enclosure_script(board, "box(60,36,13,4,4,1)");
    REQUIRE(hit.collisions().size() == 1);
    CHECK(hit.collisions()[0].reference == "U1");
    CHECK(hit.collisions()[0].interference_mm > 0);
    CHECK(compile_enclosure_script(board, "box(60,36,14,4,4,1)").collisions().empty());
    CHECK(compile_enclosure_script(board, "let pcb_bottom = 16\nbox(60,36,13,4,4,1)").collisions().empty());
    auto& fp = board.footprints.emplace_back();
    fp.reference = "B1";
    fp.position_um = {30000, 30000};
    fp.layer = "B.Cu";
    auto& pad = fp.pads.emplace_back();
    pad.position_um = fp.position_um;
    pad.size_um = {2000, 2000};
    pad.pad_type = "smd";
    auto low = compile_enclosure_script(board, "box(29,29,3,2,2,2)");
    REQUIRE(low.collisions().size() == 1);
    CHECK(low.collisions().front().reference == "B1");
    auto check = compile_enclosure_script(
        board, "for c in board.connectors\nlet n = c.ref == \"J1\"\nbox(c.x,c.y,8,n,2,3)\nend");
    CHECK(check.collisions().size() == 1);
    board.footprints.back().dnp = true;
    CHECK(compile_enclosure_script(board, "box(29,29,3,2,2,2)").collisions().empty());
}

TEST_CASE("Reject invalid topology and withhold thin manufacturing outputs", "[enclosure-code]") {
    auto b = fixture(false);
    for (auto script :
         {"box(0,0,0,20,10,.3)", "box(0,0,0,20,10,6)\nshell(.4)", "box(0,0,0,20,10,6)\ncut box(.5,1,-1,10,3,8)"}) {
        auto thin = compile_enclosure_script(b, script);
        CHECK_FALSE(thin.exportable());
        for (auto f : {Format::Step, Format::ThreeMF, Format::Obj, Format::Stl})
            CHECK_THROWS_AS(thin.export_bytes(f), std::invalid_argument);
    }
    for (auto script : {"box(0,0,0,1,1,1)\nbox(1,1,0,1,1,1)", "box(0,0,0,2,2,2)\nbox(5,5,0,2,2,2)",
                        "box(0,0,0,3,3,3)\ncut box(0,0,0,3,3,3)"})
        CHECK_THROWS_AS(compile_enclosure_script(b, script), EnclosureCodeError);
}

TEST_CASE("Bounded grammar rejects host calls, runaway loops and arithmetic errors", "[enclosure-code]") {
    auto b = fixture();
    for (auto bad : {"",
                     "read(\"x\")",
                     "socket(1)",
                     "system(1)",
                     "while 1",
                     "recurse()",
                     "let a = a",
                     "let x = 1/0",
                     "let a = 1e99",
                     "let = 1",
                     "let a = 1\nlet a = 2",
                     "end",
                     "for h in board.mounting_holes",
                     "for h in files\nend",
                     "for n of board.outline\nend",
                     "box(0,0,0,1,2,3) extra",
                     "box(0,1)",
                     "box(0,0,0,1,2,3,4,5,6)",
                     "hole(1,2,3,4,5)",
                     "box(0,0,0,-1,1,1)",
                     "fillet_edges(1)",
                     "box(0,0,0,2,2,2)\nfillet_edges(2)",
                     "box(0,0,0,2,2,2)\nshell(2)",
                     "vent_array(0,0,0,1,1,1,1.2,2)",
                     "box(0,0,0,.000001,1,1)",
                     "box(1,2,3,4,5,6",
                     "box(0,0,0,1,1,1)\nvent_array(0,0,0,1,1,1,999999,2)"})
        CHECK_THROWS_AS(compile_enclosure_script(b, bad), EnclosureCodeError);
    CHECK_THROWS_AS(compile_enclosure_script(b, "let x = " + std::string(1000, '-') + "1"), EnclosureCodeError);
    CHECK_THROWS_AS(compile_enclosure_script(b, std::string(70000, ' ')), EnclosureCodeError);
    auto script = generate_starter_enclosure_script(b);
    for (auto field : {&EnclosureCodeOptions::max_script_bytes, &EnclosureCodeOptions::max_instructions,
                       &EnclosureCodeOptions::max_iterations, &EnclosureCodeOptions::max_operations,
                       &EnclosureCodeOptions::max_work, &EnclosureCodeOptions::max_triangles}) {
        EnclosureCodeOptions options;
        options.*field = 1;
        CHECK_THROWS_AS(compile_enclosure_script(b, script, options), EnclosureCodeError);
    }
    CHECK_THROWS_AS(compile_enclosure_script(fixture(false), "for c in board.connectors\nbad(1)\nend"),
                    EnclosureCodeError);
    CHECK_THROWS_AS(compile_enclosure_script({}, script), EnclosureCodeError);
}

TEST_CASE("Enclosure preview stays finite for collapsed projected bounds", "[enclosure-code]") {
    const auto scale = detail::enclosure_preview_scale(400, 300, 0, 0);
    CHECK(std::isfinite(scale));
    CHECK(scale > 0);
    CHECK(detail::enclosure_preview_scale(400, 300, 0, 30) == Approx(9.2));
    CHECK(detail::enclosure_preview_scale(400, 300, 40, 0) == Approx(9.2));
}

TEST_CASE("Studio edit, rebuild, orbit, presets and gated export", "[enclosure-code]") {
    auto b = fixture();
    GuiEnclosureStudio studio;
    CHECK(studio.preview(400, 300).empty());
    for (auto p : {EnclosurePreset::BossesVents, EnclosurePreset::SnapFit, EnclosurePreset::DinRail}) {
        studio.select(p, b);
        INFO(studio.badge());
        REQUIRE(studio.solid());
        CHECK(studio.preset() == p);
        CHECK(studio.badge().find("1 solid body, manifold verified") != std::string::npos);
        CHECK(studio.solid()->exportable());
    }
    studio.select(EnclosurePreset::Custom, b);
    studio.edit("box(0,0,0,5,6,7)", b);
    auto view = studio.preview(400, 300);
    REQUIRE_FALSE(view.empty());
    studio.orbit(10, 20, 1);
    studio.wireframe = true;
    auto wire = studio.preview(400, 300);
    CHECK(wire.size() > view.size());
    int edges = 0;
    for (auto& triangle : wire) edges += std::popcount(triangle.edges);
    CHECK(edges == 12);
    CHECK(view.front().points[0].x != wire.front().points[0].x);
    std::string bytes;
    auto save = [&](Format format, const std::string& s) {
        CHECK(format == Format::Stl);
        bytes = s;
    };
    studio.export_to(Format::Stl, save);
    CHECK_FALSE(bytes.empty());
    studio.edit("box(0,0,0,5,5,.1)", b);
    CHECK(studio.badge().find("wall below limit") != std::string::npos);
    studio.edit("# comment\nlet f = 1/0", b);
    CHECK_FALSE(studio.solid());
    CHECK(studio.error_line() == 2);
    CHECK(studio.diagnostic().find("zero") != std::string::npos);
    CHECK_THROWS_AS(studio.export_to(Format::Stl, save), std::invalid_argument);
    CHECK_THROWS_AS(studio.edit(std::string(65537, 'x'), b), EnclosureCodeError);
    studio.select(EnclosurePreset::SnapFit, {});
    CHECK_FALSE(studio.solid());
}
} // namespace

#ifdef KR_HAS_IMGUI
#include "imgui.h"

TEST_CASE("Render shaded and wireframe studio panels without a device", "[enclosure-code]") {
    auto* context = ImGui::CreateContext();
    auto& io = ImGui::GetIO();
    io.DisplaySize = {1024, 900};
    io.IniFilename = nullptr;
    io.Fonts->Build();
    kr::GuiEnclosureStudio studio;
    auto board = fixture();
    for (int i = 0; i < 3; ++i) {
        if (i == 2) studio.edit("box(60,36,13,4,4,1)", board);
        ImGui::NewFrame();
        ImGui::SetNextWindowSize({900, 840});
        ImGui::Begin("Enclosure");
        studio.wireframe = i != 0;
        studio.draw(board, {}, {}, i);
        ImGui::End();
        ImGui::Render();
        CHECK(ImGui::GetDrawData()->TotalVtxCount > 100);
        CHECK(studio.solid().has_value());
    }
    ImGui::DestroyContext(context);
}
#endif

namespace {
KiCadPcb live_fixture() {
    return read_kicad_pcb(R"((kicad_pcb (version 20260206) (general (thickness 1.6))
        (layers (0 "F.Cu" signal) (2 "B.Cu" signal) (25 "Edge.Cuts" user))
        (gr_rect (start 0 0) (end 40 30) (layer "Edge.Cuts") (uuid "edge"))
        (footprint "Part" (layer "F.Cu") (at 10 12 90) (uuid "chip")
            (property "Reference" "U1") (property "Height" "2")
            (fp_rect (start -1 -2) (end 1 2) (layer "F.CrtYd") (width 0.1)))
        (footprint "Part" (layer "B.Cu") (at 22 12) (uuid "back")
            (property "Reference" "J1")
            (pad "1" smd rect (at 0 0) (size 1 2) (layers "B.Cu")))
        (footprint "MountingHole" (layer "F.Cu") (at 6 6) (uuid "hole")
            (property "Reference" "H1")
            (pad "" np_thru_hole circle (at 0 0) (size 2 2) (drill 2) (layers "*.Cu" "*.Mask")))
        (zone (net "") (layer "F.Cu") (uuid "keep")
            (keepout (footprints not_allowed))
            (polygon (pts (xy 2 20) (xy 5 20) (xy 5 24) (xy 2 24))))))");
}

TEST_CASE("The live studio connects footprints and the local IDX baseline", "[item867]") {
    LiveCanvasDock dock(live_fixture());
    auto& c = dock.board.canvas;
    INFO(dock.board.idx_error);
    REQUIRE(dock.panel);
    CHECK(c.instances().size() == 2);
    CHECK(c.view.focus_x_nm == 20000000);
    CHECK(c.pose("J1").origin.z == Approx(-1.6));
    CHECK(c.pose("U1").x.y == Approx(-1));
    CHECK(dock.board.host.board.items.at("hole").kind == IdxKind::MountingHole);
    LiveCanvasDock unsupported(fixture());
    CHECK_FALSE(unsupported.panel);
    CHECK_FALSE(unsupported.board.idx_error.empty());
    CHECK_FALSE(unsupported.board.canvas.instances().empty());
}
} // namespace

#ifdef KR_HAS_IMGUI
#include "imgui_internal.h"
#include <numbers>
#include "kr/package_3d.hpp"
#include <fstream>
#include <filesystem>
#include <random>

TEST_CASE("Native live dock drives the same camera and IDX review", "[item867][enclosure-code]") {
    auto* context = ImGui::CreateContext();
    struct Restore {
        ~Restore() { ImGui::DestroyContext(); }
    } restore;
    auto& io = ImGui::GetIO();
    io.DisplaySize = {1500, 2200};
    io.IniFilename = nullptr;
    io.Fonts->Build();
    auto pcb = live_fixture();
    GuiEnclosureStudio studio;
    auto draw = [&](const char* button = "", const std::string& row = "") {
        if (*button) {
            if (!studio.live() || std::string_view(button) == "Close live assembly") {
                auto* window = ImGui::FindWindowByName("Studio");
                REQUIRE(window);
                auto* ptr = &studio;
                ImGui::ActivateItemByID(ImHashStr(button, 0, ImHashData(&ptr, sizeof(ptr), window->ID)));
            } else {
                ImGuiWindow* controls = nullptr;
                for (auto* w : context->Windows)
                    if (w->ParentWindow == ImGui::FindWindowByName("Studio") &&
                        std::string_view(w->Name).find("##LiveControls") != std::string_view::npos)
                        controls = w;
                REQUIRE(controls);
                const auto seed = row.empty() ? controls->ID : ImHashStr(row.c_str(), 0, controls->ID);
                ImGui::ActivateItemByID(ImHashStr(button, 0, seed));
            }
        }
        ImGui::NewFrame();
        ImGui::SetNextWindowSize({1300, 2100});
        ImGui::Begin("Studio");
        studio.draw(pcb, {}, {});
        ImGui::End();
        ImGui::Render();
    };
    draw();
    draw("Live PCB and MCAD");
    REQUIRE(studio.live());
    auto& d = *studio.live();
    REQUIRE(d.panel);
    auto& c = d.board.canvas;
    c.select("U1");
    draw("3  Assembly");
    CHECK(c.view.mode == CanvasViewMode::View3D);
    draw("Rotate 15 deg");
    CHECK(c.pose("U1").x.x == Approx(std::sin(std::numbers::pi / 12)));
    draw("2  Plan");
    CHECK(c.view.mode == CanvasViewMode::View2D);
    io.AddKeyEvent(ImGuiKey_3, true);
    draw();
    CHECK(c.view.mode == CanvasViewMode::View3D);
    io.AddKeyEvent(ImGuiKey_3, false);
    io.AddKeyEvent(ImGuiKey_2, true);
    draw();
    CHECK(c.view.mode == CanvasViewMode::View2D);
    io.AddKeyEvent(ImGuiKey_2, false);
    draw();
    ImGuiWindow* viewport = nullptr;
    for (auto* w : context->Windows)
        if (std::string_view(w->Name).find("##LiveCanvas") != std::string_view::npos) viewport = w;
    REQUIRE(viewport);
    auto centre = viewport->InnerRect.GetCenter();
    auto xy = c.project(c.pose("U1").origin);
    float x = centre.x + float(xy.x), y = centre.y + float(xy.y);
    for (int button : {0, 1}) {
        io.AddMousePosEvent(x, y);
        draw();
        io.AddMouseButtonEvent(button, true);
        draw();
        x += 12;
        io.AddMousePosEvent(x, y);
        draw();
        io.AddMouseButtonEvent(button, false);
        draw();
    }
    CHECK(c.pose("U1").origin.x > 10);
    CHECK(c.yaw_deg > -30);
    draw("Target");
    io.AddKeyEvent(ImGuiKey_Escape, true);
    draw();
    io.AddKeyEvent(ImGuiKey_Escape, false);
    draw("Select");
    io.AddKeyEvent(ImGuiKey_Escape, true);
    draw();
    io.AddKeyEvent(ImGuiKey_Escape, false);
    draw();
    d.file = "https://example.invalid/model";
    draw("Import STEP / GLB");
    CHECK_FALSE(d.error.empty());
    d.file.clear();
    draw("Load fold sidecar");
    CHECK_FALSE(d.error.empty());
    FootprintSpec spec;
    REQUIRE(lookup_footprint_preset("SOIC-8", spec));
    auto dir = std::filesystem::temp_directory_path() /
               ("hr-item867-" + std::to_string(std::random_device{}()));
    REQUIRE(std::filesystem::create_directory(dir));
    auto tmp = dir / "sink.glb";
    {
        std::ofstream out(tmp, std::ios::binary);
        out << generate_package_3d(generate_footprint(spec)).glb;
    }
    d.file = tmp.string();
    d.instance = "sink";
    draw("Import STEP / GLB");
    std::filesystem::remove(tmp);
    std::filesystem::remove(dir);
    INFO(d.error);
    REQUIRE(d.error.empty());
    CHECK(c.view.selection.contains("sink"));
    c.drag({-10, -3, 0}, 0);
    draw();
    CHECK_FALSE(c.query().contacts.empty());
    const auto& host = d.board.host;
    const auto original = idx_json(host.board);
    draw("Copy baseline to editor");
    CHECK(d.document == idx_xml(host.board));
    auto changes = host.board.items;
    changes.at("chip").points.front().x += 1000000;
    d.document = idx_xml(idx_propose(host.board, "from-mcad", changes));
    draw("Trust and preview IDX");
    REQUIRE(d.panel->rows().size() == 1);
    draw("Counter", "from-mcad/chip");
    REQUIRE(d.counter == "from-mcad/chip");
    d.edit = {2000000, 0, 0, 0};
    draw("Send counter");
    REQUIRE(d.panel->rows().size() == 2);
    draw("Export IDX to editor", "local-1");
    CHECK(read_idx_xml(d.document).items.at("chip").points[0].x == 12000000);
    draw("Accept", "local-1");
    CHECK(idx_json(host.board) == original);
    draw("Commit");
    CHECK(host.board.items.at("chip").points[0].x == 12000000);
    CHECK(c.pose("U1").origin.x == Approx(12));
    CHECK(c.pose("U1").x.y == Approx(-1));
    draw("Roll back");
    CHECK(c.pose("U1").origin.x == Approx(10));
    CHECK(idx_json(host.board) == original);
    for (auto key : {"hole", "edge", "keep", "chip"}) {
        d.target = key;
        d.edit = std::array<int, 4>{1000000, 0, 0, 0};
        if (d.target == "edge") d.edit = {0, 0, 45000000, 30000000};
        if (d.target == "keep") d.edit = {3000000, 20000000, 6000000, 24000000};
        auto id = "local-" + std::to_string(d.panel->rows().size());
        draw("Propose");
        INFO(d.error);
        REQUIRE(d.error.empty());
        draw("Reject", id);
        REQUIRE(d.panel->diff(id).state == McadState::REJECTED);
    }
    draw("Commit");
    CHECK_FALSE(d.error.empty());
    CHECK(idx_json(host.board) == original);
    d.target = "edge";
    d.edit = {0, 0, 45000000, 30000000};
    auto next = "local-" + std::to_string(d.panel->rows().size());
    draw("Propose");
    draw("Accept", next);
    draw("Commit");
    CHECK(d.board.outlines_mm[0][1].x == 45);
    draw("Roll back");
    CHECK(d.board.outlines_mm[0][1].x == 40);
    d.target = "chip";
    d.edit = {12000000, 0, 0, 0};
    next = "local-" + std::to_string(d.panel->rows().size());
    draw("Propose");
    REQUIRE(d.panel->diff(next).counter_offset_nm);
    draw("Export IDX to editor", next);
    CHECK(read_idx_xml(d.document).items.at("chip") != d.panel->diff(next).proposed);
    draw("Close live assembly");
    REQUIRE_FALSE(studio.live());
    pcb = fixture(false);
    draw("Live PCB and MCAD");
    REQUIRE(studio.live());
    auto& folded = studio.live()->board.canvas;
    folded.folds(R"({
        "schema_version":2,"stiffeners":[],"coverlay_openings":[],
        "stackup_zones":[
          {"kind":"rigid","polygon_nm":[[10000000,20000000],[45000000,20000000],[45000000,70000000],[10000000,70000000]],
           "copper_layers":["F.Cu","B.Cu"]},
          {"kind":"flex","polygon_nm":[[45000000,20000000],[55000000,20000000],[55000000,70000000],[45000000,70000000]],
           "dielectric_nm":50000,"copper_layers":["F.Cu","B.Cu"]},
          {"kind":"rigid","polygon_nm":[[55000000,20000000],[90000000,20000000],[90000000,70000000],[55000000,70000000]],
           "copper_layers":["F.Cu","B.Cu"]}],
        "bend_zones":[{"polygon_nm":[[50000000,20000000],[54000000,20000000],[54000000,70000000],[50000000,70000000]],
            "axis_nm":[[50000000,20000000],[50000000,70000000]],"min_radius_nm":500000,"angle_deg":90}],
        "fold_sequence":{"root_region":0,"steps":[
            {"bend":0,"parent":0,"child":2,"radius_nm":1000000,"neutral_z_nm":0}],
            "bodies":{"region-0":0,"region-2":2}}
    })",
                 1.6);
    folded.scrub(.5);
    draw();
    CHECK(folded.fraction() == .5);
    CHECK_THROWS(studio.live()->publish(false));
}
#endif
