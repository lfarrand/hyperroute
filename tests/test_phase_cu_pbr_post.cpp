// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#include "kr/cli.hpp"
#include "kr/studio_post_stage.hpp"
#include "kr/studio_rt_pathtracer.hpp"
#include <catch2/catch_test_macros.hpp>
#include <algorithm>
#include <chrono>
#include <bit>
#include <cstdlib>
#include <fstream>
#include <set>
#include <sstream>
#include <stdexcept>
#include <string_view>

namespace {
using namespace kr;
using namespace studio_math;
namespace fs = std::filesystem;
using S = StudioSurface;
struct Temp {
    fs::path root =
        fs::temp_directory_path() /
        ("kr-cu-" + std::to_string(std::chrono::steady_clock::now().time_since_epoch().count()));
    Temp() { REQUIRE(fs::create_directory(root)); }
    ~Temp() {
        std::error_code ec;
        fs::remove_all(root, ec);
    }
    void put(const char* name, std::string_view text) { std::ofstream(root / name) << text; }
    StudioModelRoots roots() const { return {root, {root}, 42, false}; }
};
KiCadPcb model_board(std::string model) {
    return read_kicad_pcb(
        "(kicad_pcb (footprint Part (layer F.Cu) (at 10 20 90) (property Reference R1) " + model + "))");
}
KiCadFootprint package(std::string ref, std::string name, int count = 2) {
    KiCadFootprint f;
    f.reference = ref;
    f.library_id = name;
    f.value = ref[0] == 'L' ? "2R2" : "100a";
    for (int i = 0; i < count; ++i) {
        auto& p = f.pads.emplace_back();
        p.size_um = {600, 500};
        p.pad_number = std::to_string(i + 1);
        p.local_position_um = {i < count / 2 ? -800. : 800., (i % (count / 2)) * 800.};
        p.pad_type = "smd";
    }
    return f;
}
TEST_CASE("Local VRML shape instances keep authored normals, optics and KiCad placement", "[cu]") {
    Temp tmp;
    tmp.put("p.wrl", R"(#VRML V2.0 utf8
 Transform { translation 1 0 0 children [
 DEF One Shape { appearance Appearance { material DEF Lens Material {
 diffuseColor 0.2 0.5 0.8 specularColor 1 1 1 transparency 0.35 shininess 0.6 } }
 geometry DEF Mesh IndexedFaceSet {
 coord Coordinate { point [ 0 0 0, 1 0 0, 1 1 0, 0 1 0 ] }
 normal Normal { vector [0 1 1] } normalIndex [0 0 0 0 -1]
 coordIndex [0 1 2 3 -1] } }
 Group { children [Transform { rotation 0 0 1 1.57 center 1 0 0 scaleOrientation 1 0 0 1 scale 2 1 1 children [ USE One ] }]}
 Shape {appearance Appearance {material USE Lens} geometry USE Mesh}
 ] }
 Shape {geometry IndexedFaceSet {coord Coordinate {point [0 0 0 1 0 0 0 1 0]} coordIndex [0 1 2] ccw FALSE}}
 )");
    auto board = model_board(
        R"((model "${KIPRJMOD}/p.wrl" (offset (xyz 1 2 3)) (rotate (xyz 0 0 0)) (scale (xyz 2 1 1))))");
    auto bottom = board.footprints.front();
    bottom.layer = "B.Cu";
    board.footprints.push_back(bottom);
    auto parts = studio_load_parts(board, tmp.roots());
    auto& a = parts.assembly;
    REQUIRE(parts.loaded == 2);
    REQUIRE(parts.diagnostics.empty());
    REQUIRE(a.prototypes.size() == 2);
    REQUIRE(a.stored_triangles == 3);
    REQUIRE(a.instances.size() == 8);
    auto pos = point(a.instances[0].transform, {});
    CHECK(std::abs(pos.x - 8000) < 1e-6);
    CHECK(std::abs(pos.y - 13920) < 1e-6);
    CHECK(pos.z == 3820);
    auto back = point(a.instances[4].transform, {});
    CHECK(std::abs(back.x - 12000) < 1e-6);
    CHECK(back.z == -3820);
    CHECK(parts.materials.front().surface == S::Lens);
    CHECK(std::abs(parts.materials.front().transmission - .35) < 1e-6);
    CHECK(a.prototypes.front().vertices[0].normal.y > .7);
    CHECK(parts.models().at(1).prototypes.size() == 2);
}
TEST_CASE("Facets inherit STEP styles and resolve once across aliases", "[cu]") {
    Temp tmp;
    tmp.put("part.stp", R"(DATA;
 #1=CARTESIAN_POINT('',(0.,0.,0.));
 #2=CARTESIAN_POINT('',(1.,0.,0.));
 #3=CARTESIAN_POINT('',(1.,1.,0.));
 #4=CARTESIAN_POINT('',(0.,1.,0.));
 #5=POLY_LOOP('',(#1,#2,#3,#4));
 #6=FACE_OUTER_BOUND('',#5,.F.);
 #7=FACE('',(#6));#8=CLOSED_SHELL('',(#7));#9=FACETED_BREP('',#8);
 #10=COLOUR_RGB('',.63,.64,.65);#11=FILL_AREA_STYLE_COLOUR('',#10);
 #12=STYLED_ITEM('',(#11),#9);ENDSEC;)");
    auto board = model_board(
        R"((model "${KICAD10_3DMODEL_DIR}/part.stp") (model "./part.stp" (rotate (xyz 0 0 90))) (model bad hide))");
    auto parts = studio_load_parts(board, tmp.roots());
    REQUIRE(parts.loaded == 2);
    REQUIRE(parts.assembly.prototypes.size() == 1);
    REQUIRE(parts.materials[0].surface == S::Steel);
    CHECK(parts.assembly.stored_triangles == 2);
    CHECK(parts.assembly.prototypes[0].vertices.front().normal.z < 0);
    CHECK(std::abs(point(parts.assembly.instances.at(1).transform, {1000, 0, 0}).x - 11000) < 1e-6);
}
TEST_CASE("One VRML mesh keeps distinct face paints and a concave outline", "[cu]") {
    Temp tmp;
    tmp.put("shape.wrl", R"(Shape {
 appearance Appearance { material Material {diffuseColor 0.98 0.94 0.93}}
 geometry DEF Lead IndexedFaceSet {
 coord Coordinate {point [0 0 0  2 0 0  2 2 0  1 0.6 0  0 2 0]}
 coordIndex [0 1 2 3 4 -1] }}
 Shape { appearance Appearance { material Material {diffuseColor 0.04 0.05 0.06}}
 geometry USE Lead })");
    auto board = model_board("(model shape.wrl (hide no))");
    board.footprints[0].library_id = "USB";
    auto parts = studio_load_parts(board, tmp.roots());
    REQUIRE(parts.assembly.stored_triangles == 3);
    REQUIRE(parts.materials.size() == 2);
    CHECK(parts.materials[0].surface == S::Cream);
    CHECK(parts.materials[1].surface == S::Nylon);
    auto models = parts.models();
    REQUIRE(models.at(0).prototypes.size() == 2);
    CHECK(models.at(0).prototypes[0].rgba != models.at(0).prototypes[1].rgba);
    CHECK(studio_load_parts(model_board("(model missing)"), tmp.roots()).diagnostics.size() == 2);
}
TEST_CASE("VRML face colors follow colorIndex and reuse both meshes", "[cu][872]") {
    Temp tmp;
    tmp.put("two.wrl", R"(Shape {
      appearance Appearance { material Material { shininess 0.8 } }
      geometry DEF Shell IndexedFaceSet {
        coord Coordinate { point [0 0 0, 1 0 0, 1 1 0, 0 1 0] }
        coordIndex [0 1 2 -1, 0 2 3 -1]
        colorPerVertex FALSE
        color Color { color [0.02 0.03 0.04, 0.71 0.72 0.73] }
        colorIndex [1, 0] } }
      Shape { geometry USE Shell })");
    auto parts = studio_load_parts(model_board("(model two.wrl)"), tmp.roots());
    REQUIRE(parts.loaded == 1);
    REQUIRE(parts.assembly.stored_triangles == 2);
    REQUIRE(parts.materials.size() == 4);
    CHECK(parts.materials[0].metalness == 1);
    CHECK(parts.materials[1].metalness == 0);
    CHECK(parts.materials[2].base_rgb == parts.materials[0].base_rgb);
    CHECK(parts.materials[3].base_rgb == parts.materials[1].base_rgb);
    CHECK(parts.materials[0].roughness < parts.materials[2].roughness);
    auto roots = tmp.roots();
    roots.triangle_budget = 3;
    auto limited = studio_load_parts(model_board("(model two.wrl)"), roots);
    CHECK(limited.loaded == 0);
    CHECK(limited.assembly.instances.empty());
    CHECK(limited.assembly.prototypes.empty());
}

TEST_CASE("A circular B-rep strip tessellates into a smooth cylinder", "[cu]") {
    Temp tmp;
    tmp.put("pin.step", R"(/* ring */
 #1=CARTESIAN_POINT('',(0.,0.,0.));#2=CARTESIAN_POINT('',(0.,0.,1.));
 #3=CARTESIAN_POINT('',(1.,0.,0.));#4=CARTESIAN_POINT('',(1.,0.,1.));
 #5=DIRECTION('',(0.,0.,1.));
 #6=AXIS2_PLACEMENT_3D('',#1,#5,$);#7=AXIS2_PLACEMENT_3D('',#2,#5,$);
 #8=CIRCLE('',#6,1.);#9=CIRCLE('',#7,1.);
 #10=VERTEX_POINT('',#3);#11=VERTEX_POINT('',#4);
 #12=EDGE_CURVE('',#10,#10,#8,.T.);#13=EDGE_CURVE('',#11,#11,#9,.T.);
 #14=ORIENTED_EDGE('',*,*,#12,.T.);#15=ORIENTED_EDGE('',*,*,#13,.F.);
 #16=EDGE_LOOP('',(#14,#15));#17=FACE_OUTER_BOUND('',#16,.T.);
 #18=CYLINDRICAL_SURFACE('',#6,1.);#19=ADVANCED_FACE('',(#17),#18,.T.);)");
    auto parts = studio_load_parts(model_board("(model pin.step)"), tmp.roots());
    REQUIRE(parts.loaded == 1);
    auto& m = parts.assembly.prototypes.at(0);
    REQUIRE(m.triangles.size() >= 60);
    auto roots = tmp.roots();
    roots.triangle_budget = 30;
    auto coarse = studio_load_parts(model_board("(model pin.step)"), roots);
    REQUIRE(coarse.loaded == 1);
    CHECK(coarse.assembly.stored_triangles == 24);
    roots.triangle_budget = 10;
    auto small = studio_load_parts(model_board("(model pin.step)"), roots);
    CHECK(small.loaded == 0);
    CHECK(small.assembly.stored_triangles == 0);
    for (auto& v : m.vertices) {
        CHECK(dot(v.normal, {v.position_um.x, v.position_um.y, 0}) > 990);
    }
    auto n =
        studio_interpolate(m.vertices[0].normal, m.vertices[1].normal, m.vertices[2].normal, .2, .3);
    CHECK(std::abs(dot(n, n) - 1) < 1e-10);
    CHECK(n.y > 0);
    CHECK(n.y < m.vertices[1].normal.y);
}
TEST_CASE("A STEP rim sweeps its repeated circular seam around the axis", "[cu]") {
    Temp tmp;
    tmp.put("rim.step", R"(
 #1=CARTESIAN_POINT('',(0.,0.,0.));#2=CARTESIAN_POINT('',(2.,0.,0.));
 #3=CARTESIAN_POINT('',(3.,0.,0.));#4=CARTESIAN_POINT('',(2.,0.,1.));
 #5=DIRECTION('',(0.,0.,1.));#6=DIRECTION('',(0.,-1.,0.));
 #7=AXIS2_PLACEMENT_3D('',#2,#6,$);#8=CIRCLE('',#7,1.);
 #9=AXIS2_PLACEMENT_3D('',#1,#5,$);#10=VERTEX_POINT('',#3);#11=VERTEX_POINT('',#4);
 #12=EDGE_CURVE('',#10,#11,#8,.T.);#13=ORIENTED_EDGE('',*,*,#12,.T.);
 #14=ORIENTED_EDGE('',*,*,#12,.F.);#15=EDGE_LOOP('',(#13,#14));
 #16=FACE_BOUND('',#15,.T.);#17=TOROIDAL_SURFACE('',#9,2.,1.);
 #18=ADVANCED_FACE('',(#16),#17,.T.);)");
    auto parts = studio_load_parts(model_board("(model rim.step)"), tmp.roots());
    REQUIRE(parts.loaded == 1);
    CHECK(parts.assembly.stored_triangles == 480);
    Box3 bounds;
    for (auto& v : parts.assembly.prototypes[0].vertices)
        bounds.add(v.position_um);
    CHECK(bounds.min.x < -2999);
    CHECK(bounds.max.z == 1000);
}
TEST_CASE("Offline failures report the footprint and retain fallback geometry", "[cu]") {
    Temp tmp;
    tmp.put("bad.step", "DATA;");
    tmp.put("bad.wrl", "Transform {");
    tmp.put("p.xyz", "?");
    auto b = model_board(
        R"((model missing.wrl)(model "${UNKNOWN}/p.wrl")(model bad.step)(model bad.wrl)(model p.xyz)(model "../escape.step")(model "//server/path"))");
    auto f = package("C2", "0402");
    f.top_level_index = 1;
    b.footprints = {f};
    auto p = studio_load_parts(b, tmp.roots());
    CHECK(p.loaded == 0);
    CHECK(p.diagnostics.size() == 7);
    CHECK(p.fallback == 1);
    CHECK(p.diagnostics[0].starts_with("C2 missing.wrl"));
}
TEST_CASE("Generated packages seat toes on pads, split creases and preserve marks", "[cu]") {
    KiCadPcb b;
    auto chip = package("R1", "0603");
    b.footprints = {chip,
                    chip,
                    package("L1", "Inductor"),
                    package("C5", "MLCC"),
                    package("U7", "SOIC", 8),
                    package("U9", "BGA", 4),
                    package("J1", "JST"),
                    package("J2", "Header"),
                    package("D1", "LED"),
                    package("J3", "USB"),
                    package("U8", "QFP", 4)};
    b.footprints[1].layer = "B.Cu";
    for (auto& p : b.footprints[1].pads) {
        std::swap(p.local_position_um.x, p.local_position_um.y);
        p.rotation_deg = 90;
    }
    for (auto& p : b.footprints[7].pads) {
        p.pad_type = "thru_hole";
        p.drill_um = 300;
    }
    b.footprints[10].pads[1].local_position_um = {0, 1000};
    b.footprints[10].pads[3].local_position_um = {0, -1000};
    b.footprints.emplace_back().dnp = true;
    auto p = studio_load_parts(b);
    REQUIRE(p.diagnostics.empty());
    CHECK(p.fallback == 11);
    CHECK(p.joints >= 28);
    std::set<S> kinds;
    bool sharp = false, letters = false;
    for (size_t i = 0; i < p.materials.size(); ++i) {
        auto& mat = p.materials[i];
        kinds.insert(mat.surface);
        auto& inst = p.assembly.instances[i];
        auto& m = p.assembly.prototypes.at(inst.prototype);
        if (mat.surface == S::Etch && p.footprints[i] == 2 && m.triangles.size() == 64) letters = true;
        if (mat.surface == S::Solder) {
            CHECK(mat.metalness == 1);
            CHECK(mat.roughness == .14);
            if (!p.footprints[i])
                for (auto& v : m.vertices) {
                    auto q = point(inst.transform, v.position_um);
                    CHECK(std::abs(q.x) <= 1100);
                    CHECK(std::abs(q.y) <= 250);
                    CHECK(q.z >= 820);
                }
        }
        if (!p.footprints[i] && mat.surface == S::Nylon)
            for (auto& v : m.vertices)
                if (v.normal.z == 1) sharp = true;
    }
    CHECK(kinds.size() == 9);
    CHECK(sharp);
    CHECK(letters);
    CHECK(p.models().size() == 11);
}
TEST_CASE("Studio uses local models and keeps each optical finish across device changes", "[cu][872]") {
    Temp tmp;
    tmp.put("cap.wrl", R"(#VRML V2.0 utf8
        Shape { appearance Appearance { material Material {
          diffuseColor 0.1 0.4 0.7 transparency 0.35 specularColor 0.5 0.5 0.5 } }
          geometry IndexedFaceSet {
            coord Coordinate { point [-1 -1 0, 1 -1 0, 0 1 0] }
            normal Normal { vector [-0.6 0 0.8, 0.6 0 0.8, 0 0 1] }
            coordIndex [0 1 2 -1] } })");
    std::string text = R"((kicad_pcb (general (thickness 1.6))
        (layers (0 "F.Cu" signal) (2 "B.Cu" signal) (25 "Edge.Cuts" user))
        (gr_rect (start 0 0) (end 12 10) (stroke (width 0.05) (type default)) (layer "Edge.Cuts"))
        (footprint "LED" (layer "F.Cu") (at 6 5) (property "Reference" "D1")
          (model "${KIPRJMOD}/cap.wrl" (scale (xyz 2 1 1)) (offset (xyz 0 0 1)))
          (model "https://example.invalid/cap.wrl")
          (model "//host/share/model.step"))))";
    auto pcb = read_kicad_pcb(text);
    auto parts = studio_load_parts(pcb, tmp.roots());
    REQUIRE(parts.loaded == 1);
    REQUIRE(parts.diagnostics.size() == 2);
    REQUIRE(parts.materials[0].transmission == .35);
    studio::Settings s;
    s.width = 3;
    s.height = 1;
    s.spp = 128;
    s.camera.eye_um = {6000, 5000, 20000};
    s.camera.target_um = {6000, 5000, 0};
    s.camera.ortho_width_um = 3000;
    auto a = studio::render_pcb(pcb, s, tmp.roots());
    REQUIRE(a.normal.size() == 3);
    CHECK(a.normal[0].x < -.04f);
    CHECK(a.normal[2].x > .04f);
    CHECK(std::abs(a.normal[1].x) < .01f);
    CHECK(std::abs(a.albedo[1].z - .49f) < .0001f);
    auto baked = studio::bake(pcb);
    parts.materials[0].metalness = 1;
    auto b = studio::render(baked, s, parts);
    CHECK(b.albedo == a.albedo);
    CHECK(b.normal == a.normal);
    CHECK(b.rgb != a.rgb);
    for (auto p : b.rgb) CHECK(std::isfinite(p.x + p.y + p.z));

    auto models = std::make_shared<StudioModels>(std::move(parts).take_models());
    auto& model = models->at(0);
    REQUIRE(model.library);
    REQUIRE(model.materials[0].metalness == 1);
    Scene3DGeometry scene;
    scene.board_bounds_um = {{0, 0, -800}, {12000, 10000, 2000}};
    auto& obj = scene.primitives.emplace_back();
    obj.selection.kind = GuiPcbKind::Part;
    StudioMeshReport report;
    auto geometry = std::make_shared<Scene3DGeometry>(
        enrich_scene_with_component_meshes(scene, report, nullptr, nullptr, models.get()));
    CHECK(report.model_body_count == 1);
    auto omitted = pcb;
    omitted.footprints.front().dnp = true;
    StudioMeshReport other;
    CHECK(enrich_scene_with_component_meshes(scene, other, nullptr, nullptr, models.get(), &omitted)
              .primitives.empty());
    CHECK(geometry->primitives[0].bounds_um.max == Vec3{11080, 7540, 1820});
    StudioSettings shot;
    shot.width = 112;
    shot.height = 96;
    shot.camera = StudioCamera::Top;
    shot.sample_count = 2;
    shot.use_gpu = true;
    StudioGpuOptions options{true, 1, 256, models};
    auto pixels = [&] {
        std::vector<Vec3> image(shot.width * shot.height);
        auto backend = make_studio_gpu_backend(options);
        REQUIRE(backend(*geometry, shot, 0, image, {}));
        REQUIRE(std::all_of(image.begin(), image.end(),
                            [](Vec3 p) { return std::isfinite(p.x + p.y + p.z); }));
        return image;
    };
    auto first = pixels();
    options.cpu_threads = 4;
    CHECK(pixels() == first);
    model.materials[0].metalness = 0;
    auto cpu = pixels();
    CHECK(cpu != first);
    auto cpu_backend = make_studio_gpu_backend(options);
    StudioRenderer worker([](auto&&...) { return false; }, {}, cpu_backend);
    worker.submit(geometry, shot);
    while (worker.progress().busy) std::this_thread::yield();
    REQUIRE(worker.progress().frame);
    CHECK_FALSE(worker.progress().frame->used_gpu);
#ifdef __APPLE__
    options.cpu_reference = false;
    auto device = make_studio_gpu_backend(options);
    std::vector<Vec3> metal(cpu.size());
    if (device(*geometry, shot, 0, metal, {})) {
        CHECK(pixels() == metal);
        double error = 0;
        for (size_t i = 0; i < metal.size(); ++i) {
            auto delta = sub(cpu[i], metal[i]);
            error += std::abs(delta.x) + std::abs(delta.y) + std::abs(delta.z);
        }
        CHECK(error / (3 * metal.size()) < .005);
    } else {
        CHECK_FALSE(std::getenv("KR_REQUIRE_STUDIO_GPU"));
    }
#endif
    tmp.put("board.kicad_pcb", text);
    std::ostringstream out, err;
    auto code = run_cli({"--studio-render", (tmp.root / "board.kicad_pcb").string(), "--output",
                         (tmp.root / "still.png").string(), "--width", "48", "--height", "32",
                         "--spp", "1"}, out, err);
    INFO(err.str());
    REQUIRE(code == kExitOk);
    CHECK(out.str().find("loaded_models=1") != std::string::npos);
}

TEST_CASE("Studio keeps the 2R2 glyphs on the ferrite lid and joins the leads to the pads",
          "[cu][872]") {
    KiCadPcb pcb;
    auto header = package("J1", "PinHeader");
    for (auto& pad : header.pads) {
        pad.pad_type = "thru_hole";
        pad.size_um = {1500, 1500};
        pad.drill_um = 800;
    }
    pcb.footprints = {package("L1", "Inductor"), header, package("U1", "SOIC", 8)};
    auto parts = studio_load_parts(pcb);
    REQUIRE(parts.fallback == 3);
    REQUIRE(parts.joints == 12);
    double lid = 0;
    size_t rings = 0, toes = 0, glyphs = 0;
    for (size_t i = 0; i < parts.materials.size(); ++i) {
        auto& inst = parts.assembly.instances[i];
        auto& mesh = parts.assembly.prototypes.at(inst.prototype);
        auto surface = parts.materials[i].surface;
        if (surface == S::Ferrite)
            for (auto v : mesh.vertices) lid = std::max(lid, v.position_um.z);
        if (surface == S::Etch && parts.footprints[i] == 0 && mesh.triangles.size() == 64) {
            ++glyphs;
            Box3 box;
            for (auto v : mesh.vertices) box.add(v.position_um);
            REQUIRE(box.min.z == lid + 1);
            REQUIRE(box.max.z == box.min.z);
            double pitch = (box.max.y - box.min.y) / 5;
            // Read the occupied cells from the triangles. Each cell has two faces.
            std::array<std::string, 5> rows;
            rows.fill(std::string(11, '.'));
            for (auto t : mesh.triangles) {
                Vec3 center{};
                for (auto j : t) center = add(center, mul(mesh.vertices[j].position_um, 1. / 3));
                auto row = size_t((box.max.y - center.y) / pitch);
                auto col = size_t((center.x - box.min.x) / pitch);
                rows.at(row).at(col) = '#';
            }
            CHECK(rows == std::array<std::string, 5>{"###.##..###", "..#.#.#...#", "###.##..###",
                                                     "#...#.#.#..", "###.#.#.###"});
        }
        if (surface != S::Solder) continue;
        if (parts.footprints[i] == 1) {
            ++rings;
            double wall = .85 * 400 / std::sqrt(2.);
            for (auto v : mesh.vertices) {
                auto p = v.position_um;
                CHECK(std::hypot(p.x, p.y) <= 690.0001);
                CHECK(point(inst.transform, p).z <= -820);
                if (p.z == 120) CHECK(std::abs(std::max(std::abs(p.x), std::abs(p.y)) - wall) < .001);
            }
            CHECK(mesh.vertices.front().position_um.z == 120);
        } else {
            ++toes;
            auto a = mesh.vertices.at(0).position_um;
            auto mid = mesh.vertices.at(3 * 6).position_um;
            auto end = std::min_element(mesh.vertices.begin(), mesh.vertices.end(),
                [](auto& u, auto& v) { return u.position_um.z < v.position_um.z; })->position_um;
            CHECK(a.z > mid.z);
            CHECK(mid.z > end.z);
            CHECK(end.z == 0);
            CHECK(mid.z < (a.z + end.z) / 2);
            CHECK(mid.x < (a.x + end.x) / 2);
            CHECK(point(inst.transform, end).z == 820);
        }
    }
    CHECK(glyphs == 1);
    CHECK(rings == 2);
    CHECK(toes == 10);
}

TEST_CASE("KiCad 10 library STEP and exported VRML agree on pads and model axes", "[cu][872]") {
    auto file = std::getenv("KR_STUDIO_LIVE_BOARD");
    if (!file) SKIP("Set KR_STUDIO_LIVE_BOARD to the three-part KiCad coupon");
    std::ifstream stream(file);
    REQUIRE(stream.good());
    std::string text(std::istreambuf_iterator<char>{stream}, {});
    StudioModelRoots roots;
    roots.project = fs::path(file).parent_path();
    auto step = studio_load_parts(read_kicad_pcb(text), roots);
    auto transformed = [&](std::string model) {
        auto board = model_board("(model \"" + model +
                                 "\" (offset (xyz 1 2 3)) (scale (xyz 2 3 4)) (rotate (xyz 90 0 90)))");
        auto opts = roots;
        opts.solder = false;
        auto parts = studio_load_parts(board, opts);
        REQUIRE(parts.loaded == 1);
        auto pos = point(parts.assembly.instances.at(0).transform, {100, 200, 300});
        // Scale, turn about X and Z, translate, then turn the footprint.
        CHECK(std::abs(pos.x - 8200) < 1.e-6);
        CHECK(std::abs(pos.y - 17800) < 1.e-6);
        CHECK(std::abs(pos.z - 3220) < 1.e-6);
    };
    transformed("${KICAD10_3DMODEL_DIR}/Resistor_SMD.3dshapes/R_0603_1608Metric.step");
    transformed("${KIPRJMOD}/models/R_0603_1608Metric.wrl");
    REQUIRE(step.loaded == 3);
    REQUIRE(step.joints == 6);
    for (size_t i = 0; i < text.size();) {
        i = text.find("${KICAD10_3DMODEL_DIR}/", i);
        if (i == std::string::npos) break;
        auto end = text.find(".step", i);
        REQUIRE(end != std::string::npos);
        auto name = fs::path(text.substr(i, end - i)).filename().string();
        text.replace(i, end + 5 - i, "${KIPRJMOD}/models/" + name + ".wrl");
    }
    auto wrl = studio_load_parts(read_kicad_pcb(text), roots);
    REQUIRE(wrl.loaded == 3);
    REQUIRE(wrl.joints == 6);
    auto boxes = [](const StudioParts& p) {
        std::map<size_t, Box3> result;
        bool plated = false;
        for (size_t i = 0; i < p.materials.size(); ++i) {
            auto& inst = p.assembly.instances[i];
            auto& mesh = p.assembly.prototypes.at(inst.prototype);
            auto mat = p.materials[i];
            if (mat.metalness == 1 && mat.base_rgb.x > .7 && mat.base_rgb.z < .3) plated = true;
            if (mat.surface == S::Solder) continue;
            for (auto v : mesh.vertices)
                result[p.footprints[i]].add(point(inst.transform, v.position_um));
        }
        CHECK(plated);
        return result;
    };
    auto a = boxes(step), b = boxes(wrl);
    REQUIRE(a.size() == 3);
    for (auto& [id, box] : a) {
        auto lo = sub(box.min, b.at(id).min), hi = sub(box.max, b.at(id).max);
        CHECK(dot(lo, lo) < 1);
        CHECK(dot(hi, hi) < 1);
    }
}

StudioAov frame(unsigned w = 16, unsigned h = 8) {
    size_t n = size_t(w) * h;
    return {w, h, std::vector<Vec3>(n, {.3, .3, .3}), std::vector<Vec3>(n, {.3, .3, .3}),
            std::vector<Vec3>(n, {0, 0, 1})};
}
TEST_CASE("Pin-one bowl is below the lid and curved toes stay inside circular pads", "[cu]") {
    KiCadPcb b;
    b.footprints = {package("U1", "QFN", 4), package("C1", "0402")};
    for (auto& p : b.footprints[1].pads) {
        p.pad_shape = "circle";
        p.size_um = {500, 500};
    }
    auto scene = studio_load_parts(b);
    REQUIRE(scene.fallback == 2);
    bool recessed = false, toe = false;
    for (size_t i = 0; i < scene.materials.size(); ++i) {
        auto& inst = scene.assembly.instances[i];
        auto& m = scene.assembly.prototypes[inst.prototype];
        if (scene.materials[i].surface == S::Epoxy)
            for (auto& v : m.vertices) {
                if (v.position_um.z > 1300 && v.position_um.z < 1395) recessed = true;
            }
        if (scene.footprints[i] == 1 && scene.materials[i].surface == S::Solder) {
            toe = true;
            for (auto& v : m.vertices) {
                auto p = point(inst.transform, v.position_um);
                CHECK(std::hypot(std::abs(p.x) - 800, p.y) <= 250);
            }
        }
    }
    CHECK(recessed);
    CHECK(toe);
}
TEST_CASE("Filmic encoding, float scanlines and both PNG depths", "[cu]") {
    Temp tmp;
    auto a = frame(256, 3);
    for (size_t i = 0; i < 256; ++i)
        a.radiance[i] = {i * .01, i * .02, i * .1};
    auto read = [&](auto name) {
        std::ifstream file(tmp.root / name, std::ios::binary);
        return std::string(std::istreambuf_iterator<char>(file), {});
    };
    for (auto tone : {StudioTone::AgX, StudioTone::ACES}) {
        auto dark = studio_tone({-.1, 0, 0}, tone), mid = studio_tone({.18, .18, .18}, tone),
             bright = studio_tone({8, 8, 8}, tone);
        CHECK(dark.x == 0);
        CHECK(mid.x > .2);
        CHECK(mid.x < .8);
        CHECK(bright.x > mid.x);
        CHECK(bright.x <= 1);
    }
    for (auto bits : {8u, 16u}) {
        studio_png(a, tmp.root / "a.png", bits);
        auto png = read("a.png");
        CHECK(png.substr(1, 3) == "PNG");
        CHECK(unsigned(png.at(24)) == bits);
        CHECK(png.find("IEND") != std::string::npos);
        studio_png(a, tmp.root / "a.png", bits);
        CHECK(read("a.png") == png);
    }
    std::fill(a.radiance.begin() + 256, a.radiance.end(), Vec3{});
    a.radiance.front() = {-.33, 11, 150};
    studio_exr(a, tmp.root / "raw.exr");
    studio_exr(a, tmp.root / "rle.exr", true);
    auto raw = read("raw.exr"), packed = read("rle.exr");
    CHECK(raw.size() > packed.size());
    CHECK(raw.substr(0, 4) == std::string("\x76\x2f\x31\x01", 4));
    CHECK(raw.find("dataWindow") != std::string::npos);
    CHECK_THROWS(studio_png(a, tmp.root / "bad", 12));
    a.normal[0].x = INFINITY;
    CHECK_FALSE(a.valid());
    CHECK_THROWS(studio_exr(a, tmp.root / "bad"));
}
TEST_CASE("Guides isolate high contrast edges from noisy flat areas", "[cu]") {
    auto a = frame();
    a.radiance[0].x = .34;
    a.radiance[1].x = .27;
    a.radiance[3].x = 10;
    for (size_t i = 0; i < a.radiance.size(); ++i)
        if (i % 16 >= 8) {
            a.albedo[i] = {1, 1, 1};
            a.radiance[i] = {.35, .35, .35};
        }
    auto v = studio_denoise(a);
    CHECK(v[0].x < .34);
    CHECK(v[1].x > .27);
    CHECK(std::abs(v[3].x - 10) < 1e-5);
    CHECK(std::abs(v[8].x - .35) < 1e-10);
    a.normal[0] = {1, 0, 0};
    CHECK(std::abs(studio_denoise(a)[0].x - .34) < 1e-10);
    CHECK(studio_denoise(a, 1, {}, [] { return true; }).empty());
    CHECK(studio_denoise(a, 1, [](auto...) { return false; }) == studio_denoise(a, 1));
    CHECK(studio_denoise(a, 1,
                         [](auto, auto, auto, auto dst, auto) {
                             dst[0] = {2, 3, 4};
                             return true;
                         })[0]
              .x == 2);
    CHECK_THROWS(studio_denoise(a, 9));
}
TEST_CASE("Tabletop patterns converge under wide pixel footprints", "[cu]") {
    for (auto s : {StudioStage::DarkCuttingMat, StudioStage::BrushedAluminumBench,
                   StudioStage::WarmWalnutDesk, StudioStage::InfiniteStudioSweep}) {
        auto fine = studio_table(s, {0, 0}, {.01, .01}), wide = studio_table(s, {0, 0}, {200, 200}),
             shift = studio_table(s, {.7, 1.1}, {200, 200});
        CHECK(std::abs(wide.base_rgb.x - shift.base_rgb.x) < .0001);
        if (s == StudioStage::DarkCuttingMat) CHECK(fine.base_rgb.x > 2 * wide.base_rgb.x);
    }
}
StudioParts target() {
    StudioParts parts;
    StepMesh m{0xffffffff,
               {{{-5000, -5000, 100}, {}}, {{5000, -5000, 100}, {}}, {{0, 5000, 100}, {}}},
               {{0, 1, 2}}};
    studio_smooth(m);
    parts.assembly.prototypes.push_back(m);
    parts.place(0, step_identity, studio_optics(S::Mask), 0);
    return parts;
}
const Box3 bounds{{-5000, -5000, -200}, {5000, 5000, 200}};
TEST_CASE("Studio orbit keeps the focus ray on the camera axis after a pan", "[874]") {
    StudioShot shot;
    shot.preset = StudioPreset::Top;
    shot.yaw_deg = 90;
    shot.pitch_deg = 45;
    auto first = studio_lens(bounds, shot);
    CHECK(first.forward.x > .7);
    CHECK(first.forward.z < -.7);
    CHECK(std::abs(dot(first.forward, first.right)) < 1e-9);
    shot.zoom = 2;
    shot.pan_x = .25;
    shot.pan_y = -.125;
    auto lens = studio_lens(bounds, shot);
    CHECK(lens.pixel_slope == first.pixel_slope / 2);
    CHECK(lens.focus_um == first.focus_um);
    auto shift = sub(lens.target, first.target);
    CHECK(std::abs(dot(shift, lens.right) + .25 * shot.width * lens.pixel_slope * lens.focus_um) < 1e-8);
    CHECK(std::abs(dot(shift, lens.down) - .125 * shot.height * lens.pixel_slope * lens.focus_um) < 1e-8);
    CHECK(std::abs(dot(sub(lens.target, lens.eye), lens.forward) - lens.focus_um) < 1e-8);
}

TEST_CASE("Camera changes invalidate stale viewport batches and focus on the closest surface", "[cu]") {
    StudioDock dock;
    StudioShot shot;
    shot.width = 16;
    shot.height = 8;
    shot.spp = 2;
    for (auto preset : {StudioPreset::HeroMacro, StudioPreset::Studio, StudioPreset::Iso,
                        StudioPreset::Bottom, StudioPreset::Top}) {
        shot.preset = preset;
        auto lens = studio_lens(bounds, shot);
        CHECK(lens.focus_um > 0);
        CHECK(std::abs(dot(lens.forward, lens.down)) < 1e-9);
    }
    shot.focal_mm = 120;
    shot.f_stop = 1;
    dock.configure(shot);
    auto first = dock.request();
    CHECK(first.shot.focal_mm == 105);
    CHECK(first.shot.f_stop == 1.8);
    REQUIRE(dock.present(first, frame()));
    CHECK_FALSE(dock.present(first, frame()));
    auto second = dock.request();
    auto a = frame();
    a.radiance[0].x = .7;
    REQUIRE(dock.present(second, std::move(a)));
    CHECK(dock.frame().radiance[0].x == .5);
    CHECK(dock.request().shot.spp == 0);
    CHECK_FALSE(dock.focus(bounds, target(), {0, 0}));
    REQUIRE(dock.focus(bounds, target(), {7.5, 3.5}));
    CHECK(second.cancelled());
    CHECK(dock.frame().radiance.empty());
    CHECK_FALSE(dock.present(first, frame()));
    CHECK(std::abs(dock.request().shot.focus_um - studio_lens(bounds, first.shot).focus_um + 100) <
          1e-6);
    CHECK(dock.still(false).shot.width == 2048);
    CHECK(dock.still(true).shot.height == 1920);
    shot.width = 0;
    CHECK_THROWS(dock.configure(shot));
}
#ifdef __APPLE__
TEST_CASE("Metal interpolates a rounded surface and preserves deterministic linear AOVs",
          "[cu][metal]") {
    StudioShot shot;
    shot.preset = StudioPreset::Top;
    shot.width = 128;
    shot.height = 128;
    shot.spp = 4;
    shot.f_stop = 16;
    auto parts = target();
    auto& m = parts.assembly.prototypes[0];
    m = {0xffffffff, {}, {}};
    // Cylinder along Y, viewed from above. Each normal should interpolate
    // continuously even between the coarse ten-degree angular samples.
    for (int i = -9; i <= 9; ++i) {
        double a = i * std::acos(-1.) / 18;
        for (double y : {-4500., 4500.})
            m.vertices.push_back({{4000 * sin(a), y, 4000 * cos(a)}, {}});
        if (i == -9) continue;
        size_t k = m.vertices.size() - 4;
        m.triangles.push_back({k, k + 2, k + 1});
        m.triangles.push_back({k + 1, k + 2, k + 3});
    }
    studio_smooth(m);
    shot.focus_um = studio_lens(bounds, shot).focus_um - 4000;
    StudioBatch job{shot, 0, 1, [] { return false; }};
    StudioAov a;
    try {
        a = studio_metal_rt(parts, bounds, job);
    } catch (const std::runtime_error& e) {
        if (std::string_view(e.what()).find("Metal ray tracing unavailable") != std::string_view::npos) {
            job.cancelled = [] { return true; };
            CHECK_FALSE(studio_metal_rt(parts, bounds, job).valid());
            CHECK_THROWS(studio_metal_rt({}, bounds, job));
            SKIP("Metal ray tracing unavailable on this host");
        }
        throw;
    }
    REQUIRE(a.valid());
    auto b = studio_metal_rt(parts, bounds, job);
    CHECK(a.normal == b.normal);
    CHECK(a.radiance == b.radiance);
    for (int i = 48; i < 80; ++i) {
        auto n = a.normal[64 * 128 + i];
        auto next = a.normal[64 * 128 + i + 1];
        CHECK(n.z > .85);
        CHECK(next.x > n.x);
        CHECK(next.x - n.x < .06);
    }
    job.cancelled = [] { return true; };
    CHECK_FALSE(studio_metal_rt(parts, bounds, job).valid());
    CHECK_THROWS(studio_metal_rt({}, bounds, job));
}
#endif

TEST_CASE("Studio film curves preserve metal highlights and finite luminance", "[873]") {
    for (auto tone : {StudioTone::AgX, StudioTone::ACES}) {
        for (Vec3 base : {Vec3{1, 1, 1}, Vec3{.48, .50, .52}, Vec3{.98, .78, .34}}) {
            double previous = 0;
            auto luminance = [&](double exposure) {
                auto c = studio_tone(mul(base, exposure), tone);
                return dot(c, {.2126, .7152, .0722});
            };
            for (int i = -256; i <= 192; ++i) {
                double y = luminance(std::exp2(i / 16.));
                REQUIRE(y >= previous - 1e-10);
                REQUIRE(y <= 1);
                previous = y;
            }
            CHECK(luminance(32) > luminance(8));
            CHECK(luminance(32) - luminance(8) < luminance(1) - luminance(.18));
        }
        auto c = studio_tone({NAN, INFINITY, -INFINITY}, tone, NAN);
        CHECK(std::isfinite(c.x + c.y + c.z));
    }
}

TEST_CASE("Studio PNG and EXR retain their encoded and linear pixels", "[873]") {
    Temp tmp;
    auto a = frame(2, 1);
    a.radiance = {{.12, .34, 8.5}, {-.25, .23, 2}};
    StudioShot shot;
    shot.bits = 16;
    shot.tone = StudioTone::ACES;
    auto bytes = [&](const char* name) {
        std::ifstream f(tmp.root / name, std::ios::binary);
        return std::string(std::istreambuf_iterator<char>(f), {});
    };
    studio_save(a, shot, tmp.root / "out.png");
    auto png = bytes("out.png");
    REQUIRE(png.at(24) == 16);
    auto idat = png.find("IDAT");
    REQUIRE(idat != std::string::npos);
    size_t pos = idat + 4 + 2 + 5;
    REQUIRE(png.at(pos++) == 0);
    for (auto rgb : a.radiance) {
        auto c = studio_tone(rgb, shot.tone);
        for (auto channel : {c.x, c.y, c.z}) {
            auto value = 256 * std::uint8_t(png.at(pos)) + std::uint8_t(png.at(pos + 1));
            REQUIRE(value == std::lround(channel * 65535));
            pos += 2;
        }
    }
    studio_save(a, shot, tmp.root / "out.EXR");
    auto exr = bytes("out.EXR");
    auto little = [&](size_t at) {
        std::uint32_t n = 0;
        for (unsigned j = 0; j < 4; ++j) n |= std::uint32_t(std::uint8_t(exr.at(at + j))) << (8 * j);
        return n;
    };
    REQUIRE(little(0) == 20000630);
    REQUIRE(little(4) == 2);
    pos = 8;
    while (exr.at(pos)) {
        pos = exr.find(char(0), pos) + 1;
        pos = exr.find(char(0), pos) + 1;
        pos += 4 + little(pos);
    }
    auto row = little(pos + 1);
    REQUIRE(little(row) == 0);
    REQUIRE(little(row + 4) == 24);
    pos = row + 8;
    for (auto channel : {&Vec3::z, &Vec3::y, &Vec3::x})
        for (auto rgb : a.radiance) {
            REQUIRE(std::bit_cast<float>(little(pos)) == float(rgb.*channel));
            pos += 4;
        }
    for (auto name : {"cancel.png", "cancel.exr"}) {
        studio_save(a, shot, tmp.root / name, [] { return true; });
        CHECK_FALSE(fs::exists(tmp.root / name));
    }
    CHECK_THROWS(studio_save(a, shot, tmp.root / "x.jpg"));
    CHECK_THROWS(studio_save(a, shot, tmp.root / "absent" / "x.png"));
}

TEST_CASE("Stage variance decreases as the footprint grows", "[873]") {
    for (auto stage : {StudioStage::DarkCuttingMat, StudioStage::BrushedAluminumBench,
                       StudioStage::WarmWalnutDesk, StudioStage::InfiniteStudioSweep}) {
        auto variance = [&](double width) {
            double sum = 0, square = 0;
            for (int i = -100; i < 100; ++i) {
                auto sample = studio_table(stage, {i * .072, i * .051}, {width, width});
                double x = sample.roughness + sample.base_rgb.y;
                sum += x;
                square += x * x;
            }
            return std::abs(square / 200 - sum * sum / 40000);
        };
        auto fine = variance(.001), wide = variance(50);
        if (stage == StudioStage::InfiniteStudioSweep) CHECK(fine < 1.e-12);
        else CHECK(wide < .01 * fine);
    }
}

TEST_CASE("Studio AOVs follow the camera and retain silkscreen edges during filtering", "[873]") {
    auto pcb = read_kicad_pcb_file(KR_SOURCE_DIR "/tests/fixtures/native-front.kicad_pcb");
    StudioShot shot;
    shot.width = 72;
    shot.height = 48;
    shot.spp = 16;
    shot.accelerate = false;
    shot.emblem = true;
    auto scene = studio_scene(pcb, {}, shot);
    bool gpu = false;
    auto cpu = studio_trace(scene, {shot, 0, 1, {}}, gpu);
    REQUIRE(cpu.valid());
    CHECK_FALSE(gpu);
    CHECK(std::count_if(cpu.normal.begin(), cpu.normal.end(), [](auto n) { return n.z > .9; }) > 100);
    auto local = cpu;
    REQUIRE(studio_filter(local, StudioFilter::Local) == StudioFilter::Local);
    CHECK(local.radiance != cpu.radiance);
    CHECK(local.albedo == cpu.albedo);
    auto optional = cpu;
    auto actual = studio_filter(optional, StudioFilter::Oidn);
    if (actual == StudioFilter::Local) CHECK(optional.radiance == local.radiance);
    else CHECK(actual == StudioFilter::Oidn);
    CHECK(optional.valid());
    auto ink = frame();
    for (size_t i = 4; i < ink.radiance.size(); i += ink.width)
        ink.albedo[i] = ink.radiance[i] = {.85, .84, .78};
    auto filtered = studio_denoise(ink);
    CHECK(std::abs(filtered[4].x - .85) < 1e-12);
    CHECK(std::abs(filtered[5].x - .3) < 1e-12);
    CHECK_THROWS(studio_filter(ink = {}, StudioFilter::Local));
    StudioDock dock;
    dock.configure(shot);
    auto previous = dock.request();
    shot.finish = studio::Finish::HASL;
    shot.colour = studio::Mask::Purple;
    dock.configure(shot);
    CHECK(previous.cancelled());
    CHECK_FALSE(dock.present(previous, cpu));
    auto changed = studio_scene(pcb, {}, shot);
    CHECK(changed.board.metal_rgb != scene.board.metal_rgb);
    CHECK(changed.board.mask_rgb != scene.board.mask_rgb);
    REQUIRE(dock.focus(scene.bounds, {}, {36, 24}, scene.board.triangles));
    CHECK(dock.request().shot.focus_um > 0);
    CHECK_FALSE(dock.focus(scene.bounds, {}, {-1, 0}, scene.board.triangles));
    shot.tone = StudioTone::ACES;
    shot.bits = 16;
    dock.configure(shot);
    auto still = dock.still(true);
    CHECK(still.bits == shot.bits);
    CHECK(still.tone == shot.tone);
    auto cancelled = dock.request();
    dock.cancel();
    CHECK_FALSE(studio_trace(scene, cancelled, gpu).valid());
    auto settings = studio::studio_setup(scene.board, 16, 16);
    settings.first_sample = 1u << 24;
    CHECK_THROWS(studio::render(scene.board, settings));
    settings.first_sample = 0;
    settings.threads = 1;
    unsigned checks = 0;
    settings.cancelled = [&] { return ++checks >= 4; };
    CHECK(studio::render(scene.board, settings).rgb.empty());
    CHECK(checks >= 4);
    shot.rig = StudioRig::Overcast;
    shot.preset = StudioPreset::Bottom;
    shot.spp = 1;
    CHECK(studio_trace(changed, {shot, 4, 2, {}}, gpu).valid());
}

#ifdef __APPLE__
TEST_CASE("Hardware board rays agree with CPU colour and both guides", "[873][metal]") {
    auto pcb = read_kicad_pcb_file(KR_SOURCE_DIR "/tests/fixtures/native-front.kicad_pcb");
    auto scene = studio_scene(pcb, {}, {});
    auto s = studio::studio_setup(scene.board, 64, 48);
    s.spp = 16;
    s.stage = StudioStage::BrushedAluminumBench;
    s.floor_z = -2500;
    auto cpu = studio::render(scene.board, s, scene.parts);
    s.metal = s.gpu = true;
    auto device = studio::render(scene.board, s, scene.parts);
    if (device.error == "Metal ray tracing unavailable" && !std::getenv("KR_REQUIRE_STUDIO_GPU"))
        SKIP("Metal ray tracing unavailable");
    INFO(device.error);
    REQUIRE(device.used_gpu);
    for (auto plane : {&studio::Frame::rgb, &studio::Frame::normal, &studio::Frame::albedo}) {
        auto& a = cpu.*plane;
        auto& b = device.*plane;
        REQUIRE(a.size() == 64 * 48);
        REQUIRE(b.size() == a.size());
        double difference = 0;
        for (size_t i = 0; i < a.size(); ++i)
            difference += std::abs(a[i].x - b[i].x) + std::abs(a[i].y - b[i].y) + std::abs(a[i].z - b[i].z);
        REQUIRE(std::isfinite(difference));
        CHECK(difference / (3 * a.size()) < .005);
    }
    auto repeat = studio::render(scene.board, s, scene.parts);
    CHECK(repeat.rgb == device.rgb);
    CHECK(repeat.normal == device.normal);
    CHECK(repeat.albedo == device.albedo);
}
#endif

TEST_CASE("Studio CLI repeats 16-bit stills across thread counts and writes linear EXR", "[873]") {
    Temp tmp;
    const std::string input = KR_SOURCE_DIR "/tests/fixtures/native-front.kicad_pcb";
    auto run = [&](std::vector<std::string> flags) {
        std::ostringstream out, err;
        flags.insert(flags.begin(), {"--studio-render", input});
        int code = run_cli(flags, out, err);
        INFO(err.str());
        return code;
    };
    auto png = tmp.root / "photo.png";
    std::string first;
    for (auto threads : {"1", "4", "1"}) {
        REQUIRE(run({"--output", png.string(), "--width", "48", "--height", "32", "--spp", "16",
                     "--tone-map", "aces", "--png-bits", "16", "--camera", "Iso", "--stage", "bench",
                     "--finish", "silver", "--mask-color", "blue", "--lighting", "rim", "--emblem", "on",
                     "--focal-mm", "60", "--focus-mm", "50", "--f-stop", "5.6", "--denoise", "local",
                     "--studio-device", "cpu", "--threads", threads}) == kExitOk);
        std::ifstream f(png, std::ios::binary);
        std::string data(std::istreambuf_iterator<char>{f}, {});
        REQUIRE(data.at(24) == 16);
        if (first.empty()) first = data;
        REQUIRE(data == first);
    }
    std::ifstream metadata(tmp.root / "photo.json");
    std::string record(std::istreambuf_iterator<char>{metadata}, {});
    CHECK(record.find(R"("camera": "Iso")") != std::string::npos);
    CHECK(record.find(R"("sample_count": 16)") != std::string::npos);
    auto exr = tmp.root / "still.exr";
    CHECK(run({"--output", exr.string(), "--width", "32", "--height", "18", "--spp", "1",
               "--camera", "HeroMacro", "--stage", "sweep", "--denoise", "off"}) == kExitOk);
    CHECK(fs::file_size(exr) > 32 * 18 * 12);
    for (auto flag : {"--f-stop", "--camera", "--stage", "--tone-map", "--focus-mm", "--png-bits",
                      "--width", "--spp", "--unknown", "--studio-render"})
        CHECK(run({"--output", png.string(), flag, "nan"}) == kExitUsage);
    CHECK(run({"--output", png.string(), "--width", "32", "--height", "18", "--spp", "1",
               "--orbit-yaw", "-20", "--orbit-pitch", "12", "--pan-x", ".1", "--pan-y", "-.1",
               "--studio-zoom", "1.5", "--focus-x", ".5", "--focus-y", ".5"}) == kExitOk);
    CHECK(run({"--output", png.string(), "--focus-y", "0"}) == kExitUsage);
    CHECK(run({"--output", png.string(), "--focus-y", "0", "--focus-x", "1", "--focus-mm", "1"}) == kExitUsage);
    CHECK(run({"--output", png.string(), "--studio-zoom", "0"}) == kExitUsage);
    CHECK(run({"--output", input}) == kExitUsage);
    CHECK(run({"--output", png.string(), "--height"}) == kExitUsage);
    CHECK(run({"--output", png.string(), "--width", "4096", "--height", "4096"}) == kExitUsage);
    CHECK(run({"--output", (tmp.root / "absent" / "x.png").string(), "--width", "1", "--height", "1",
               "--spp", "1"}) != kExitOk);
}
} // namespace
