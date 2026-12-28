// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#include "kr/step_mesh_solder.hpp"
#include "kr/scene_asset_cache.hpp"

#include <catch2/catch_test_macros.hpp>

#include <algorithm>
#include <cmath>
#include <limits>
#include <stdexcept>

namespace {
using namespace kr;

// A cylindrical bore and the adjacent 45 degree countersink. Exact CAD radii
// are independent of the display chords. Use the same positions at the seam.
struct Bore {
    double radius = 1000;
    double clearance(double shaft_radius) const { return radius - shaft_radius; }

    StepSolid display() const {
        StepSolid solid{0x887766ff, {{71, true, {}}, {72, true, {}}}, {}};
        constexpr std::array<Vec3, 4> ring{{{1, 0, 0}, {0, 1, 0}, {-1, 0, 0}, {0, -1, 0}}};
        auto at = [&](int i, double z) {
            const auto v = ring[i % 4];
            const double r = radius + std::max(0.0, z);
            return Vec3{r * v.x, r * v.y, z};
        };
        for (int i = 0; i < 4; ++i) {
            for (int j = 0; j < 2; ++j) {
                const double low = j ? 0 : -500, high = j ? 100 : 0;
                const auto a = at(i, low), b = at(i + 1, low);
                const auto c = at(i + 1, high), d = at(i, high);
                solid.faces[j].triangles.push_back({a, d, c});
                solid.faces[j].triangles.push_back({a, c, b});
            }
            auto arc = [&](double low, double high) {
                const double z = (low + high) / 2;
                const double r = (radius + std::max(z, 0.0)) / std::sqrt(2.0);
                const auto a = ring[i], b = ring[(i + 1) % 4];
                solid.samples.push_back({at(i, low), at(i + 1, high),
                    {(a.x + b.x) * r, (a.y + b.y) * r, z}, std::uint64_t(i + 1)});
            };
            arc(0, 0);
            arc(-500, -500);
            arc(-500, 0);
            arc(0, 100);
            arc(100, 100);
        }
        return solid;
    }
};

std::vector<Vec3> normals(const StepMesh& mesh, Vec3 point) {
    std::vector<Vec3> result;
    for (const auto& v : mesh.vertices)
        if (v.position_um == point) result.push_back(v.normal);
    return result;
}

TEST_CASE("STEP bore and chamfer share positions but never share normals", "[step_mesh_solder]") {
    auto solid = Bore{}.display();
    const std::array placements{StepPlacement{&solid}};
    const auto assembly = build_step_assembly(placements);
    REQUIRE(assembly.prototypes.size() == 1);
    const auto& mesh = assembly.prototypes.front();
    REQUIRE(mesh.triangles.size() == 16);
    CHECK(mesh.vertices.size() == 16);
    const auto seam = normals(mesh, {1000, 0, 0});
    REQUIRE(seam.size() == 2);
    CHECK(seam[0].x < -0.9);
    CHECK(seam[0].z == 0);
    CHECK(seam[1].z > 0.6);
    for (const auto& v : mesh.vertices)
        CHECK(std::abs(std::hypot(v.normal.x, v.normal.y, v.normal.z) - 1) < 1e-12);

    // A very small normal angle is still a real boundary.
    const Vec3 origin{}, a{1, 0, 0}, b{0, 1, 0}, c{0, -1, 0.001};
    solid.faces = {{1, true, {{origin, a, b}}}, {2, true, {{origin, c, a}}}};
    const auto shallow = build_step_assembly(placements);
    const auto split = normals(shallow.prototypes.at(0), origin);
    REQUIRE(split.size() == 2);
    CHECK(split[0].y == 0);
    CHECK(split[1].y > 0);
    solid.faces = {{3, false, {{origin, a, b}, {origin, c, a}}}};
    CHECK(build_step_assembly(placements).prototypes.at(0).vertices.size() == 6);
}

TEST_CASE("STEP stores twenty equal standoffs once and accounts for colour", "[step_mesh_solder]") {
    auto solid = Bore{}.display(), copy = solid;
    std::reverse(copy.faces.begin(), copy.faces.end());
    copy.faces.front().face_id = 900;
    std::vector<StepPlacement> placements;
    for (int i = 0; i < 20; ++i) {
        SceneAssetRequest request;
        request.transform[3] = 3000 * i;
        placements.push_back({i % 2 ? &solid : &copy, request.transform});
    }
    const auto result = build_step_assembly(placements);
    REQUIRE(result.instances.size() == 20);
    CHECK(result.prototypes.size() == 1);
    CHECK(result.stored_triangles == 16);
    CHECK(result.budget_diagnostic.empty());
    for (std::size_t i = 0; i < placements.size(); ++i) {
        CHECK(result.instances[i].prototype == 0);
        CHECK(result.instances[i].transform == placements[i].transform);
    }
    CHECK(build_step_assembly(placements, 16).stored_triangles == 16);
    copy.rgba ^= 0x100;
    const auto two = build_step_assembly(placements, 32);
    REQUIRE(two.prototypes.size() == 2);
    CHECK(two.prototypes[0].rgba == copy.rgba);
    CHECK(two.instances.at(1).prototype == 1);
    const auto over = build_step_assembly(placements, 31);
    CHECK(over.instances.empty());
    CHECK(over.prototypes.empty());
    CHECK(over.budget_diagnostic.find("31") != std::string::npos);
    CHECK_FALSE(build_step_assembly(placements, 0).budget_diagnostic.empty());
    copy = solid;
    copy.faces[0].triangles[0][0].z -= 1;
    CHECK(build_step_assembly(placements).prototypes.size() == 2);
}

TEST_CASE("Zoom splits a CAD edge on both faces in only the focused instance", "[step_mesh_solder]") {
    const Bore cad;
    auto solid = cad.display();
    const double clearance = cad.clearance(915);
    const std::array placements{StepPlacement{&solid}, StepPlacement{&solid, {0, -1, 0, 5000,
                                                                           1, 0, 0, 0, 0, 0, 1, 0}}};
    StepFocus focus;
    focus.box_um = {{4290, 700, -1}, {4300, 710, 1}};
    focus.camera.target_um = {4293, 707, 0};
    focus.camera.distance_um = 100000;
    CHECK(build_step_assembly(placements, 600000, &focus).stored_triangles == 16);
    focus.camera.distance_um = 2500;
    const auto pose = focus.camera;
    const auto near_view = build_step_assembly(placements, 600000, &focus);
    REQUIRE(near_view.prototypes.size() == 2);
    CHECK(near_view.refined_instances == 1);
    CHECK(near_view.prototypes[0].triangles.size() == 16);
    CHECK(near_view.prototypes[1].triangles.size() == 24);
    auto check_winding = [](const StepMesh& mesh) {
        for (const auto& tri : mesh.triangles) {
            const auto a = mesh.vertices.at(tri[0]).position_um;
            const auto b = mesh.vertices.at(tri[1]).position_um;
            const auto c = mesh.vertices.at(tri[2]).position_um;
            const double nx = (b.y - a.y) * (c.z - a.z) - (b.z - a.z) * (c.y - a.y);
            const double ny = (b.z - a.z) * (c.x - a.x) - (b.x - a.x) * (c.z - a.z);
            const double nz = (b.x - a.x) * (c.y - a.y) - (b.y - a.y) * (c.x - a.x);
            CHECK(nx * (a.x + b.x + c.x) + ny * (a.y + b.y + c.y) < 0);
            if (std::max({a.z, b.z, c.z}) > 0) CHECK(nz > 0);
            else CHECK(nz == 0);
        }
    };
    check_winding(near_view.prototypes[1]);
    const auto mid = solid.samples.front().midpoint;
    const auto split = normals(near_view.prototypes[1], mid);
    REQUIRE(split.size() == 2);
    CHECK(split[0].z == 0);
    CHECK(split[1].z > 0);
    CHECK(normals(near_view.prototypes[0], mid).empty());
    CHECK(std::abs(std::hypot(mid.x, mid.y) - cad.radius) < 1e-9);
    CHECK(focus.camera == pose);
    CHECK(cad.clearance(915) == clearance);
    CHECK(solid.faces[0].triangles.size() == 8);
    const auto fallback = build_step_assembly(placements, 33, &focus);
    CHECK(fallback.stored_triangles == 16);
    CHECK(fallback.instances.size() == 2);
    CHECK(fallback.refined_instances == 0);
    CHECK(fallback.budget_diagnostic.find("base detail") != std::string::npos);
    auto partial = solid;
    partial.samples.resize(1);
    const std::array incomplete{StepPlacement{&partial, placements[1].transform}};
    CHECK_THROWS_AS(build_step_assembly(incomplete, 64, &focus), std::invalid_argument);
    focus.box_um = {{-10000, -10000, -10000}, {10000, 10000, 10000}};
    const auto all = build_step_assembly(placements, 64, &focus);
    CHECK(all.stored_triangles == 64);
    CHECK(all.refined_instances == 2);
    REQUIRE(all.prototypes.size() == 1);
    check_winding(all.prototypes.front());
}

TEST_CASE("STEP rejects invalid placement, projection and geometry", "[step_mesh_solder]") {
    StepSolid solid = Bore{}.display();
    std::array placements{StepPlacement{nullptr}};
    CHECK_THROWS_AS(build_step_assembly(placements), std::invalid_argument);
    placements[0] = {&solid};
    placements[0].transform[0] = 2;
    CHECK_THROWS_AS(build_step_assembly(placements), std::invalid_argument);
    placements[0].transform = step_identity;
    StepFocus focus;
    focus.camera.height = 0;
    CHECK_THROWS_AS(build_step_assembly(placements, 100, &focus), std::invalid_argument);
    focus.camera.height = 600;
    solid.samples.push_back(solid.samples[0]);
    solid.samples.back().midpoint.z = 2;
    CHECK_THROWS_AS(build_step_assembly(placements, 100, &focus), std::invalid_argument);
    solid.faces.front().triangles.front() = {};
    CHECK_THROWS_AS(build_step_assembly(placements), std::invalid_argument);
    solid.faces.front().triangles.front()[0].x = std::numeric_limits<double>::quiet_NaN();
    CHECK_THROWS_AS(build_step_assembly(placements), std::invalid_argument);
    solid.faces.clear();
    CHECK_THROWS_AS(build_step_assembly(placements), std::invalid_argument);
}

SolderComponent chip(std::string ref, double length, double width) {
    SolderComponent part{std::move(ref), true, {}};
    for (const int sign : {-1, 1}) {
        const double x = sign * length / 2, a = x - 350, b = x + 350, y = width / 2;
        part.pads.push_back({{a, -y}, {b, y}, 0, x,
            {{{a, -y, 0}, {b, -y, 0}, {b, y, 0}, {a, y, 0}}},
            {{{x, -y, 0}, {x, y, 0}, {x, y, 400}, {x, -y, 400}}}});
    }
    return part;
}

TEST_CASE("Illustrative solder is reversible and leaves source picking and bounds intact", "[step_mesh_solder]") {
    auto r = chip("R1", 1600, 800), c = chip("C1", 2000, 1250);
    std::reverse(c.pads.begin(), c.pads.end());
    c.transform = {0, -1, 0, 5000, 1, 0, 0, 0, 0, 0, 1, 0};
    auto through = r, misaligned = c;
    through.reference = "R2";
    through.smd = false;
    misaligned.reference = "C2";
    for (auto& v : misaligned.pads[1].terminal_face) v.x += 25.001;
    const std::array parts{r, c, through, misaligned};

    SceneAsset asset{std::string("glTF\0\2\0\0", 8), "R1"};
    const auto original = asset;
    Scene3DGeometry scene;
    auto& body = scene.primitives.emplace_back();
    body.selection.reference = "R1";
    body.bounds_um = {{-800, -400, 0}, {800, 400, 400}};
    const auto bounds = body.bounds_um;
    Scene3DCamera camera;
    camera.pitch_deg = 90;
    camera.distance_um = 5000;
    const auto pixel = project_world_to_pixel(camera, {0, 0, 200});
    const auto joint = project_world_to_pixel(camera, {1000, 0, 50});
    REQUIRE(pixel);
    REQUIRE(joint);
    const auto picked = pick_scene_geometry(scene, camera, *pixel);
    REQUIRE(picked);
    CHECK(picked->reference == "R1");
    CHECK_FALSE(pick_scene_geometry(scene, camera, *joint));

    SolderPreview preview;
    CHECK_FALSE(preview.enabled);
    CHECK_FALSE(preview.accumulation_reset_required);
    CHECK(preview.meshes.empty());
    preview.set_enabled(true, parts);
    CHECK(preview.group == "illustrative");
    CHECK(preview.accumulation_reset_required);
    CHECK(preview.components == 2);
    CHECK(preview.skipped == 2);
    CHECK(preview.joints == 4);
    REQUIRE(preview.meshes.size() == 4);
    CHECK(preview.meshes[0].triangles.size() == 28);
    for (const auto& v : preview.meshes[0].vertices) {
        CHECK(v.position_um.x >= -1150);
        CHECK(v.position_um.x <= -800);
        CHECK(v.position_um.z >= 0);
        CHECK(v.position_um.z <= 350);
    }
    CHECK(preview.meshes[2].vertices[0].position_um.x == 5625);
    const auto saved = preview.meshes[0].vertices[0].position_um;
    preview.set_enabled(true, parts);
    CHECK_FALSE(preview.accumulation_reset_required);
    CHECK(preview.components == 2);
    CHECK(preview.skipped == 2);
    CHECK(preview.joints == 4);
    CHECK(preview.meshes.at(0).vertices.at(0).position_um == saved);
    CHECK(pick_scene_geometry(scene, camera, *pixel) == picked);
    CHECK_FALSE(pick_scene_geometry(scene, camera, *joint));
    CHECK(scene.primitives.size() == 1);
    CHECK(body.bounds_um.min == bounds.min);
    CHECK(body.bounds_um.max == bounds.max);
    CHECK(asset == original);
    preview.set_enabled(false, parts);
    CHECK(preview.accumulation_reset_required);
    CHECK_FALSE(preview.enabled);
    CHECK(preview.meshes.empty());
    CHECK(preview.joints == 0);
    preview.set_enabled(false, parts);
    CHECK_FALSE(preview.accumulation_reset_required);
}

TEST_CASE("Both actual pad and terminal faces must qualify within 25 um", "[step_mesh_solder]") {
    auto part = chip("R10", 1600, 800);
    SolderPreview preview;
    auto qualified = [&](const SolderComponent& p) {
        preview.set_enabled(true, std::span{&p, 1});
        return preview.components == 1 && preview.joints == 2 && preview.skipped == 0;
    };
    for (auto& v : part.pads[0].terminal_face) v.x += 25;
    std::reverse(part.pads[1].pad_face.begin(), part.pads[1].pad_face.end());
    CHECK(qualified(part));
    auto bad = part;
    bad.pads[0].terminal_face[0].x -= 1;
    CHECK_FALSE(qualified(bad));
    bad = part;
    bad.pads[1].pad_face[0].z += 1;
    CHECK_FALSE(qualified(bad));
    bad = part;
    bad.pads[1].pad_face[0].x += 20;
    bad.pads[1].pad_face[0].y += 20;
    CHECK_FALSE(qualified(bad));
    bad = part;
    for (auto& v : bad.pads[0].pad_face) v.z += 25.001;
    CHECK_FALSE(qualified(bad));
    bad = part;
    bad.pads[1].terminal_face[3] = bad.pads[1].terminal_face[2];
    CHECK_FALSE(qualified(bad));
    bad = part;
    bad.pads[0].terminal_x_um = bad.pads[0].min_um.x;
    CHECK_FALSE(qualified(bad));
    bad = part;
    bad.pads[0] = bad.pads[1];
    CHECK_FALSE(qualified(bad));
    part.reference = "CR1";
    CHECK_FALSE(qualified(part));
    part.reference = "C3";
    part.pads.pop_back();
    CHECK_FALSE(qualified(part));
    CHECK(preview.meshes.empty());
    CHECK(preview.skipped == 1);
}
}  // namespace
