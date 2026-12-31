// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#include "kr/studio_post_stage.hpp"
#include <catch2/catch_test_macros.hpp>
#include <chrono>
#include <fstream>
#include <set>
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
} // namespace
