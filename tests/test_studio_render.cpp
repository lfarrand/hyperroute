// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#include "kr/studio_render.hpp"
#include "kr/cli.hpp"

#include <catch2/catch_test_macros.hpp>

#include <algorithm>
#include <chrono>
#include <cmath>
#include <fstream>
#include <iterator>
#include <sstream>
#include <stdexcept>

namespace {
using namespace kr;
using namespace std::chrono_literals;

std::shared_ptr<Scene3DGeometry> board(std::uint64_t revision = 42) {
    auto g = std::make_shared<Scene3DGeometry>();
    g->revision_id = revision;
    auto add = [&](GuiPcbKind kind, Box3 bounds, std::string ref = {}) {
        auto& p = g->primitives.emplace_back();
        p.selection.kind = kind;
        p.selection.reference = ref;
        p.bounds_um = bounds;
        g->board_bounds_um.merge(bounds);
    };
    add(GuiPcbKind::Edge, {{-5000, -3000, -800}, {5000, 3000, 800}});
    add(GuiPcbKind::Segment, {{-4000, -1000, 780}, {-1000, 1000, 820}});
    add(GuiPcbKind::Part, {{0, -2000, 820}, {3000, 0, 2400}}, "SH1");
    add(GuiPcbKind::Pad, {{1000, 1000, 780}, {3000, 2000, 820}});
    add(GuiPcbKind::Part, {{-500, 1400, 820}, {500, 2300, 1800}}, "R1");
    add(GuiPcbKind::Via, {{-4800, 1200, -820}, {-3200, 2800, 820}});
    g->primitives.back().shape_2d = Shape::circle({-4000, 2000}, 800);
    return g;
}

StudioSettings settings() {
    StudioSettings s;
    s.width = 60;
    s.height = 40;
    s.sample_count = 4;
    s.seed = 123;
    return s;
}

template <class Predicate>
bool until(Predicate predicate) {
    const auto end = std::chrono::steady_clock::now() + 5s;
    while (!predicate()) {
        if (std::chrono::steady_clock::now() >= end) return false;
        std::this_thread::sleep_for(1ms);
    }
    return true;
}

auto finish(StudioRenderer& worker) {
    REQUIRE(until([&] { return !worker.progress().busy; }));
    const auto p = worker.progress();
    REQUIRE(p.error.empty());
    REQUIRE(p.frame);
    return p.frame;
}

auto render(StudioSettings s, std::shared_ptr<const Scene3DGeometry> scene = board()) {
    StudioRenderer worker;
    worker.submit(scene, s);
    return finish(worker);
}

int red(const StudioFrame& f, int x, int y) {
    return f.rgba.at((y * f.settings.width + x) * 4);
}

TEST_CASE("All studio cameras give distinct views of the board", "[studio_render]") {
    auto s = settings();
    std::vector<std::vector<std::uint8_t>> images;
    for (unsigned i = 0; i < 8; ++i) {
        s.camera = static_cast<StudioCamera>(i);
        const auto v = studio_view(board()->board_bounds_um, s);
        REQUIRE(v.um_per_pixel > 0);
        const auto image = render(s);
        REQUIRE(image->rgba.size() == 4 * s.width * s.height);
        REQUIRE(image->rgba == render(s)->rgba);
        REQUIRE(std::find(images.begin(), images.end(), image->rgba) == images.end());
        images.push_back(image->rgba);
        auto empty = board();
        empty->primitives.clear();
        REQUIRE(image->rgba != render(s, empty)->rgba);
    }
}

TEST_CASE("The top view puts mat lines on the board millimetres", "[studio_render]") {
    auto s = settings();
    s.camera = StudioCamera::Top;
    s.width = 240;
    s.height = 192;
    s.filter = StudioFilter::None;
    s.sample_count = 12;
    const auto v = studio_view(board()->board_bounds_um, s);
    REQUIRE(std::abs(v.um_per_pixel - 50) < 1e-10);
    const auto image = render(s);
    // At row 8 the mat is clear of the board and horizontal grid lines.
    std::vector<int> lines;
    for (int x = 1; x < 239; ++x) {
        if (red(*image, x, 8) > 160 && red(*image, x - 1, 8) <= 160) lines.push_back(x);
    }
    REQUIRE(lines.size() == 11);
    REQUIRE(lines[5] == 119);
    for (std::size_t i = 1; i < lines.size(); ++i)
        REQUIRE(lines[i] - lines[i - 1] == 20);
}

TEST_CASE("The mask transmits copper colour at the raised surface", "[studio_render]") {
    auto s = settings();
    s.camera = StudioCamera::Top;
    s.filter = StudioFilter::None;
    s.sample_count = 32;
    const auto image = render(s);
    auto scene = board();
    scene->primitives[1].bounds_um.max.z = 799;
    REQUIRE(red(*image, 17, 20) > red(*render(s, scene), 17, 20) + 60);
    s.mask_transmission = 0;
    REQUIRE(red(*image, 17, 20) > red(*render(s), 17, 20) + 60);
    s.mask_transmission = 1;
    REQUIRE(red(*image, 17, 20) + 30 < red(*render(s), 17, 20));
    scene->primitives[2].selection.reference = "U1";
    REQUIRE(red(*image, 37, 15) > red(*render(s, scene), 37, 15) + 100);
    REQUIRE(red(*image, 40, 27) > 180);
    s.aperture_um = 350;
    const auto focused = render(s);
    s.focus_offset_um = 1500;
    REQUIRE(focused->rgba != render(s)->rgba);
}

TEST_CASE("Progressive CPU samples repeat at each preview count", "[studio_render]") {
    auto s = settings();
    s.filter = StudioFilter::Oidn;
    s.sample_count = 32;
    std::atomic<int> pass{0}, allow{1};
    StudioRenderer worker({}, [&](auto, auto, auto, auto, const StudioCancel& cancel) {
        const int n = ++pass;
        until([&] { return cancel() || allow >= n; });
        return false;
    });
    REQUIRE(worker.progress().label() == "0 spp");
    worker.submit(board(), s);
    for (const int count : {1, 2, 4, 8, 16}) {
        REQUIRE(until([&] { return pass > allow; }));
        const auto preview = worker.progress();
        REQUIRE(preview.busy);
        REQUIRE(preview.label() == std::to_string(count) + " spp");
        REQUIRE(preview.frame->oidn_fallback);
        REQUIRE(preview.frame->filter == StudioFilter::Local);
        auto direct = s;
        direct.sample_count = count;
        direct.filter = StudioFilter::Local;
        REQUIRE(preview.frame->rgba == render(direct)->rgba);
        ++allow;
    }
    const auto final = finish(worker);
    REQUIRE(worker.progress().label() == "32 spp");
    REQUIRE(final->rgba == render(s)->rgba);
    ++s.seed;
    REQUIRE(final->rgba != render(s)->rgba);
}

TEST_CASE("A device failure discards all device samples", "[studio_render]") {
    auto s = settings();
    s.use_gpu = true;
    s.sample_count = 3;
    StudioRenderer worker([](const auto&, const auto&, auto sample, auto output, const auto&) {
        std::fill(output.begin(), output.end(), Vec3{1, 0, 0});
        return sample == 0;
    });
    worker.submit(board(), s);
    const auto image = finish(worker);
    REQUIRE_FALSE(image->used_gpu);
    REQUIRE(image->rgba == render(s)->rgba);
    REQUIRE(image->spp == 3);
}

TEST_CASE("The filter keeps a sharp edge and removes local noise", "[studio_render]") {
    auto s = settings();
    s.width = 5;
    s.height = 1;
    s.use_gpu = true;
    auto gpu = [](const auto&, const auto&, auto sample, auto output, const auto&) {
        output[0] = output[2] = {};
        output[1] = {0.09, 0, 0};
        output[3] = output[4] = {1, sample % 2 ? 1.0 : 0.0, 1};
        return true;
    };
    StudioRenderer worker(gpu, [](auto, auto, auto in, auto out, const auto&) {
        std::copy(in.begin(), in.end(), out.begin());
        return true;
    });
    worker.submit(board(), s);
    const auto local = finish(worker);
    REQUIRE(local->used_gpu);
    REQUIRE(red(*local, 1, 0) < 70);
    REQUIRE(red(*local, 2, 0) < 60);
    REQUIRE(red(*local, 3, 0) > 250);
    s.filter = StudioFilter::Oidn;
    worker.submit(board(), s);
    const auto filtered = finish(worker);
    REQUIRE_FALSE(filtered->oidn_fallback);
    REQUIRE(filtered->filter == StudioFilter::Oidn);
    REQUIRE(red(*filtered, 1, 0) == 77);
    REQUIRE(filtered->rgba[13] == 180);
}

TEST_CASE("The interactive worker can pan during export and reload", "[studio_render]") {
    Scene3DWorker viewport(std::make_shared<SimulatedGraphicsBackend>());
    auto design = std::make_shared<GuiDesign>();
    design->board = R"((kicad_pcb (version 20260206) (generator "pcbnew")
        (layers (0 "F.Cu" signal) (2 "B.Cu" signal) (25 "Edge.Cuts" user))
        (gr_rect (start 0 0) (end 40 20) (stroke (width 0.05) (type default)) (layer "Edge.Cuts"))))";
    SceneRenderRequest request;
    request.revision_id = 7;
    request.snapshot = std::make_shared<const GuiSnapshot>(7, design);
    REQUIRE(viewport.try_submit(request) == SubmitStatus::Queued);
    std::optional<FrameLease> lease;
    REQUIRE(until([&] { return (lease = viewport.poll_latest_frame()).has_value(); }));
    const auto geometry = lease->geometry();
    lease.reset();

    std::atomic<int> started{0}, stopped{0};
    StudioRenderer worker([&](const auto&, const auto&, auto, auto, const StudioCancel& cancel) {
        ++started;
        if (until(cancel)) ++stopped;
        return false;
    });
    auto s = settings();
    s.use_gpu = true;
    worker.submit(geometry, s);
    REQUIRE(until([&] { return started == 1; }));
    request.kind = SceneJobKind::UpdateCamera;
    request.snapshot.reset();
    request.camera.target_um.x += 5000;
    REQUIRE(viewport.try_submit(request) == SubmitStatus::Queued);
    REQUIRE(until([&] { return (lease = viewport.poll_latest_frame()).has_value(); }));
    REQUIRE(lease->camera() == request.camera);
    REQUIRE(worker.progress().busy);

    s.camera = StudioCamera::Right;
    worker.submit(geometry, s);
    REQUIRE(until([&] { return stopped == 1 && started == 2; }));
    viewport.set_active_revision(8);
    REQUIRE_FALSE(lease->is_current());
    worker.submit(board(8), s);
    REQUIRE(until([&] { return stopped == 2 && started == 3; }));
    worker.cancel();
    REQUIRE_FALSE(worker.progress().busy);
    REQUIRE_FALSE(worker.progress().frame);
    REQUIRE(until([&] { return stopped == 3; }));
    s.use_gpu = false;
    worker.submit(board(9), s);
    const auto image = finish(worker);
    REQUIRE(image->revision == 9);
    REQUIRE(image->settings.camera == StudioCamera::Right);
    REQUIRE(image->rgba == render(s)->rgba);
}

TEST_CASE("Cancel an active CPU pass and start with a clean buffer", "[studio_render]") {
    auto s = settings();
    s.sample_count = 1000000;
    StudioRenderer worker;
    worker.submit(board(), s);
    REQUIRE(until([&] { return worker.progress().frame != nullptr; }));
    const auto old = worker.progress().frame;
    REQUIRE_THROWS_AS(write_studio_still(*old, "partial.png"), std::invalid_argument);
    s.sample_count = 5;
    s.camera = StudioCamera::Bottom;
    worker.submit(board(70), s);
    const auto image = finish(worker);
    REQUIRE(image->revision == 70);
    REQUIRE(old->revision == 42);
    REQUIRE(image->rgba == render(s)->rgba);
}

TEST_CASE("Invalid input and backend errors do not stop the worker", "[studio_render]") {
    StudioRenderer worker([](const auto&, const auto&, auto, auto, const auto&) -> bool {
        throw std::runtime_error("Device error");
    });
    auto s = settings();
    REQUIRE_THROWS_AS(worker.submit(nullptr, s), std::invalid_argument);
    REQUIRE_THROWS_AS(studio_view({}, s), std::invalid_argument);
    s.width = 0;
    REQUIRE_THROWS_AS(worker.submit(board(), s), std::invalid_argument);
    s = settings();
    s.focus_offset_um = 1e6;
    REQUIRE_THROWS_AS(worker.submit(board(), s), std::invalid_argument);
    s = settings();
    s.use_gpu = true;
    worker.submit(board(), s);
    REQUIRE(until([&] { return !worker.progress().busy; }));
    REQUIRE(worker.progress().error == "Device error");
    s.use_gpu = false;
    auto bad = board();
    bad->primitives.front().bounds_um = {};
    worker.submit(bad, s);
    REQUIRE(until([&] { return !worker.progress().busy; }));
    REQUIRE(worker.progress().error == "Invalid object bounds");
    worker.submit(board(), s);
    REQUIRE(finish(worker)->revision == 42);
}

TEST_CASE("The still and its record use the actual settings", "[studio_render]") {
    namespace fs = std::filesystem;
    const auto dir = fs::temp_directory_path() /
        ("kr-studio-" + std::to_string(std::chrono::steady_clock::now().time_since_epoch().count()));
    REQUIRE(fs::create_directory(dir));
    const auto png = dir / "board.png";
    const auto json = dir / "board.json";
    auto s = settings();
    s.width = 317;
    s.height = 129;
    s.camera = StudioCamera::Iso;
    s.filter = StudioFilter::Oidn;
    s.use_gpu = true;
    auto read = [](const auto& path) {
        std::ifstream in(path, std::ios::binary);
        return std::string(std::istreambuf_iterator<char>(in), {});
    };
    const auto image = render(s);
    write_studio_still(*image, png);
    const auto bytes = read(png);
    REQUIRE(bytes.substr(0, 8) == "\x89PNG\r\n\x1a\n");
    REQUIRE(bytes.substr(12, 4) == "IHDR");
    REQUIRE(bytes.substr(16, 8) == std::string("\0\0\x01\x3d\0\0\0\x81", 8));
    REQUIRE(bytes.substr(bytes.size() - 8, 4) == "IEND");
    REQUIRE(read(json) == R"({
  "revision": 42,
  "camera": "Iso",
  "seed": 123,
  "backend": "cpu",
  "filter": "local",
  "width": 317,
  "height": 129,
  "sample_count": 4
}
)");
    write_studio_still(*render(s), png);
    REQUIRE(read(png) == bytes);
    REQUIRE_THROWS_AS(write_studio_still(*image, png / "bad.png"), std::runtime_error);
    REQUIRE_THROWS_AS(write_studio_still(*image, dir / "bad.jpg"), std::invalid_argument);
    const auto mixed = dir / "render.PnG";
    std::ostringstream out, err;
    const int code = run_cli({"--studio-render", KR_SOURCE_DIR "/tests/fixtures/native-front.kicad_pcb",
                              "--output", mixed.string(), "--width", "64", "--height", "48", "--spp", "1"}, out, err);
    INFO(err.str());
    REQUIRE(code == kExitOk);
    CHECK(read(mixed).substr(0, 8) == bytes.substr(0, 8));
    fs::remove_all(dir);
}
}  // namespace
