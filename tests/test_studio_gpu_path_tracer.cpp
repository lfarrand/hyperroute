// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#include "kr/studio_gpu_path_tracer.hpp"
#include "kr/placement_io.hpp"

#include <catch2/catch_test_macros.hpp>

#include <cmath>
#include <cstdlib>
#include <fstream>
#include <random>

namespace {
using namespace kr;

Scene3DGeometry sample_board() {
    Scene3DGeometry board;
    auto add = [&](GuiPcbKind kind, Box3 box, std::string ref = {}) -> Scene3DPrimitive& {
        auto& obj = board.primitives.emplace_back();
        obj.bounds_um = box;
        obj.selection.kind = kind;
        obj.selection.reference = ref;
        board.board_bounds_um.merge(box);
        return obj;
    };
    add(GuiPcbKind::Edge, {{-4000, -3000, -800}, {4000, 3000, 800}});
    add(GuiPcbKind::Part, {{-1200, -800, 820}, {800, 1200, 1820}}, "U1");
    add(GuiPcbKind::Pad, {{-2000, -500, 790}, {-1000, 500, 820}});
    add(GuiPcbKind::Via, {{1500, 500, -820}, {2500, 1500, 820}}).shape_2d =
        Shape::circle({2000, 1000}, 500);
    add(GuiPcbKind::Segment, {{-3500, 1700, 790}, {3500, 2300, 820}}).shape_2d =
        Shape::capsule({-3200, 2000}, {3200, 2000}, 300);
    add(GuiPcbKind::Segment, {{-3500, -2600, 830}, {3500, -2300, 850}}).layer = "F.SilkS";
    return board;
}

StudioSettings settings() {
    StudioSettings s;
    s.width = 72;
    s.height = 48;
    s.sample_count = 4;
    s.aperture_um = 400;
    s.focus_offset_um = 100;
    s.use_gpu = true;
    return s;
}

StudioGpu reference(unsigned threads = 1) {
    StudioGpuOptions options;
    options.cpu_reference = true;
    options.cpu_threads = threads;
    options.tile_pixels = 97;
    return make_studio_gpu_backend(options);
}

TEST_CASE("Studio passes are deterministic across tile schedules and respect the camera",
          "[studio_gpu]") {
    auto a = reference(), b = reference(3);
    auto scene = sample_board();
    auto s = settings();
    std::vector<Vec3> x(s.width * s.height), y(x);
    for (auto camera :
         {StudioCamera::Studio, StudioCamera::Bottom, StudioCamera::Iso, StudioCamera::Top}) {
        s.camera = camera;
        REQUIRE(a(scene, s, 0, x, {}));
        REQUIRE(b(scene, s, 0, y, {}));
        CHECK(x == y);
        REQUIRE(b(scene, s, 1, y, {}));
        CHECK(x != y);
    }
    s.mask_transmission = 1;
    REQUIRE(b(scene, s, 0, y, {}));
    CHECK(x != y);
    s.seed++;
    REQUIRE(a(scene, s, 0, x, {}));
    CHECK(x != y);
    CHECK_FALSE(a(scene, s, 4, x, {}));
    CHECK_FALSE(a(scene, s, 0, {}, {}));
    CHECK_FALSE(a(scene, s, 1, x, [] { return true; }));
    int polls = 0;
    CHECK_FALSE(a(scene, s, 1, x, [&] { return ++polls == 4; }));
    polls = 0;
    CHECK_FALSE(a(scene, s, 0, x, [&] { return ++polls == 10; }));
    REQUIRE(b(scene, s, 0, y, {}));
    polls = 0;
    CHECK_THROWS_AS(b(scene, s, 1, y,
                      [&]() -> bool {
                          if (++polls == 3) throw std::runtime_error("interrupted");
                          return false;
                      }),
                    std::runtime_error);
    scene.primitives.front().bounds_um = {};
    CHECK_FALSE(a(scene, s, 0, x, {}));
}

TEST_CASE("Studio body bounds follow assembly data and retain both board sides", "[studio_gpu]") {
    auto scene = sample_board();
    PlacementBoard placement;
    placement.outlines = {{{-4000, -3000}, {4000, -3000}, {4000, 3000}, {-4000, 3000}}};
    placement.cutouts = {Shape::circle({2800, -1800}, 300)};
    auto& part = placement.parts.emplace_back();
    part.front_courtyard.bbox_um = {-1100, -700, 1100, 700};
    part.pads.resize(2);
    part.pads[0].drill_um = 300;
    PartHeights heights;
    heights.parts.push_back({2.5, "property"});
    StudioMeshReport report;
    auto body = enrich_scene_with_component_meshes(scene, report, &placement, &heights);
    CHECK(report.fallback_body_count == 1);
    CHECK(report.model_body_count == 0);
    CHECK(body.primitives[1].bounds_um.max == Vec3{1100, 700, 3320});
    CHECK(body.primitives[1].triangle_count == 28);
    CHECK(scene.primitives[1].bounds_um.max.z == 1820);
    scene.primitives[1].layer = "B.Cu";
    scene.primitives[1].bounds_um = {{-500, -500, -1820}, {500, 500, -820}};
    auto bottom = enrich_scene_with_component_meshes(scene, report, nullptr, &heights);
    CHECK(bottom.primitives[1].bounds_um.min.z == -3320);
    CHECK(bottom.primitives[1].shape_2d.has_value());
    auto s = settings();
    std::vector<Vec3> pixels(s.width * s.height);
    for (auto ref : {"R1", "C1", "D1", "J1"}) {
        body.primitives[1].selection.reference = ref;
        REQUIRE(reference()(body, s, 0, pixels, {}));
    }
    KiCadPcb artwork;
    artwork.root = parse_kicad_sexpr(R"((board
        (gr_line (start 0 0) (end 1 1) (width 0.2) (layer "F.SilkS"))
        (gr_line (start 0 0) (end 1 1) (width 0.2) (layer "F.Cu"))))");
    auto marked = enrich_scene_with_component_meshes(scene, report, nullptr, nullptr, nullptr, &artwork);
    REQUIRE(marked.primitives.size() == scene.primitives.size() + 1);
    CHECK(marked.primitives.back().layer == "F.SilkS");
}

TEST_CASE("Studio models transform shared triangles and replace placeholders", "[studio_gpu]") {
    auto models = std::make_shared<StudioModels>();
    auto& assembly = (*models)[0];
    auto& mesh = assembly.prototypes.emplace_back();
    mesh.rgba = 0xff4000ff;
    mesh.vertices = {{{0, 0, 0}, {}}, {{2000, 0, 0}, {}}, {{0, 2000, 0}, {}}};
    mesh.triangles = {{0, 1, 2}, {1, 1, 2}};
    auto transform = step_identity;
    transform[11] = 2400;
    assembly.instances.push_back({0, transform});
    transform[3] = -2000;
    assembly.instances.push_back({0, transform});
    StudioMeshReport report;
    auto board =
        enrich_scene_with_component_meshes(sample_board(), report, nullptr, nullptr, models.get());
    REQUIRE(report.model_body_count == 1);
    CHECK(report.fallback_body_count == 0);
    CHECK(board.primitives[1].bounds_um.min == Vec3{-2000, 0, 2400});
    CHECK(board.primitives[1].triangle_count == 2);
    auto s = settings();
    s.camera = StudioCamera::Top;
    StudioGpuOptions options;
    options.cpu_reference = true;
    options.models = models;
    std::vector<Vec3> a(s.width * s.height), b(a);
    REQUIRE(make_studio_gpu_backend(options)(board, s, 0, a, {}));
    REQUIRE(reference()(board, s, 0, b, {}));
    CHECK(a != b);
}

TEST_CASE("Studio device samples match the reference and cancellation stops between tiles",
          "[studio_gpu]") {
    auto scene = sample_board();
    auto s = settings();
    StudioGpuOptions options;
    options.tile_pixels = 101;
    auto gpu = make_studio_gpu_backend(options);
    std::vector<Vec3> x(s.width * s.height), y(x), z(x);
    bool available = gpu(scene, s, 0, x, {});
#ifdef __APPLE__
    if (!available && !std::getenv("KR_REQUIRE_STUDIO_GPU")) SKIP("No compatible device");
    REQUIRE(available);
    REQUIRE(gpu(scene, s, 0, y, {}));
    CHECK(x == y);
    REQUIRE(reference()(scene, s, 0, z, {}));
    // A small fraction of edge rays may cross a boundary after float rounding.
    double error = 0;
    for (std::size_t i = 0; i < x.size(); ++i)
        error += std::abs(x[i].x - z[i].x) + std::abs(x[i].y - z[i].y) + std::abs(x[i].z - z[i].z);
    CHECK(error / (3 * x.size()) < 0.005);
    int polls = 0;
    CHECK_FALSE(gpu(scene, s, 1, y, [&] { return ++polls == 4; }));
    CHECK(y.back() == x.back());
#else
    CHECK_FALSE(available);
#endif
}

TEST_CASE("Studio worker publishes a complete filtered still with a sidecar", "[studio_gpu]") {
    auto scene = std::make_shared<Scene3DGeometry>(sample_board());
    StudioRenderer worker(make_studio_gpu_backend());
    auto s = settings();
    s.filter = StudioFilter::Oidn;
    worker.submit(scene, s);
    StudioProgress status;
    while ((status = worker.progress()).busy)
        std::this_thread::yield();
    REQUIRE(status.error.empty());
    REQUIRE(status.frame);
    CHECK(status.frame->spp == s.sample_count);
    CHECK(status.frame->oidn_fallback);
    CHECK(status.frame->filter == StudioFilter::Local);
#ifdef __APPLE__
    if (std::getenv("KR_REQUIRE_STUDIO_GPU")) CHECK(status.frame->used_gpu);
#else
    CHECK_FALSE(status.frame->used_gpu);
#endif
    namespace fs = std::filesystem;
    auto dir = fs::temp_directory_path() / ("studio-gpu-" + std::to_string(std::random_device{}()));
    REQUIRE(fs::create_directory(dir));
    write_studio_still(*status.frame, dir / "test.png");
    CHECK(fs::file_size(dir / "test.png") > 32);
    CHECK(fs::file_size(dir / "test.json") > 0);
    fs::remove_all(dir);
}
} // namespace
