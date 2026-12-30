// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#include "kr/ai_visual_lasso.hpp"

#include "kr/live_view.hpp"
#include "strict_json.hpp"

#include <catch2/catch_test_macros.hpp>

#include <array>
#include <fstream>
#include <limits>
#include <numeric>

namespace {
using namespace kr::ai_vlm;
using kr::Vec2;
using kr::Box;
using kr::Shape;
namespace proto = kr::ai_worker_proto;
namespace fs = std::filesystem;
const std::string revision(64, 'c');
constexpr auto nan_mm = std::numeric_limits<double>::quiet_NaN();

struct Scene {
    std::vector<std::uint8_t> pixels = std::vector<std::uint8_t>(400 * 320 * 4);
    LassoCanvas canvas{{400, 320, pixels, ViewKind::Copper2D, revision, 1, {0, 0, 40}}, {20, 30}, 2};
    kr::Board board;
    std::array<kr::LivePartInfo, 2> parts{};
    std::vector<InspectionFeature> features{
        {EntityKind::Silkscreen, Shape::rect(1.6, 1.7, 1.9, 2.1), 1},
        {EntityKind::Polarity, Shape::circle({2.3, 2}, 0.1), 1},
        {EntityKind::SplitPlane, Shape::capsule({4, 3}, {4, 6}, 0), 1},
        {EntityKind::ThermalCell, Shape::rect(6, 1, 6.5, 1.5), 1, 85},
        {EntityKind::ThermalCell, Shape::rect(7, 1, 7.5, 1.5), 1, 99},
        {EntityKind::ThermalCell, Shape::rect(6.5, 1, 7, 1.5), 1, 90},
        {EntityKind::ThermalCell, Shape::circle({7, 4}, 0.25), 1, 91},
        {EntityKind::ThermalCell, Shape::circle({7, 6}, 0.1), 1, 84},
        {EntityKind::Silkscreen, Shape::circle({2, 2}, 0.4), 2},
        {EntityKind::ThermalCell, Shape::rect(9, 2, 9.5, 3), 1, 200},
        {EntityKind::SplitPlane, Shape::capsule({8, 1}, {8, 7.1}, 0), 1}
    };
    std::atomic<bool> cancel{false};

    Scene() {
        std::iota(pixels.begin(), pixels.end(), 0);
        board.layers = {{"F.Cu"}, {"GND", true}, {"B.Cu"}};
        board.nets.resize(3);
        board.nets[0].name = "SW";
        board.nets[1].name = "GND";
        board.nets[2].name = "OUTSIDE";
        parts[0].ref = "U1";
        parts[0].x = parts[0].y = 2000;
        parts[1].ref = "U9";
        parts[1].x = 9001;
        parts[1].y = 2000;
        board.pads = {
            {"U1", "A", 0, {2020, 2000}, {{0, Shape::rect(1500, 1500, 2500, 2500)}}},
            {"U1", "B", 1, {2800, 2000}, {{0, Shape::circle({2800, 2000}, 200)}}},
            {"U9", "C", 2, {8995, 2000}, {{0, Shape::circle({8995, 2000}, 10)}}},
            {"U8", "D", 2, {9050, 3000}, {{0, Shape::rect(8400, 2800, 8700, 3200)}}}
        };
        board.fixed_wires = {{0, 0, 200, {{2000, 4000}, {6000, 5000}}},
                             {2, 1, 200, {{2000, 4000}, {6000, 5000}}}};
    }

    LassoInspectionRequest capture() const {
        return capture_lasso(canvas, {200, 170}, {40, 50}, {revision, board, parts}, features);
    }
};

struct Scratch {
    fs::path path = fs::temp_directory_path() /
        ("hr-lasso-" + std::to_string(std::chrono::steady_clock::now().time_since_epoch().count()));
    Scratch() { REQUIRE(fs::create_directory(path)); }
    ~Scratch() {
        std::error_code ec;
        fs::remove_all(path, ec);
    }
};

std::string read_file(const fs::path& path) {
    std::ifstream in(path, std::ios::binary);
    return {std::istreambuf_iterator<char>(in), {}};
}

proto::Response reply(proto::Event event, std::string token = {}) {
    proto::Response r;
    r.event = event;
    r.id = "stream";
    r.token = std::move(token);
    return r;
}
}  // namespace

TEST_CASE("Lasso pixel edges survive pan, zoom, reflection and HiDPI", "[lasso]") {
    Scene s;
    auto& c = s.canvas;
    for (const int scale : {1, 2}) {
        c.framebuffer_scale = scale;
        c.frame.width = 200 * scale;
        c.frame.height = 160 * scale;
        c.frame.rgba_bytes = std::span{s.pixels}.first(c.frame.width * c.frame.height * 4);
        for (auto view : {ViewKind::Copper2D, ViewKind::Schematic, ViewKind::Assembly3D, ViewKind::ThermalIR}) {
            c.frame.view = view;
            for (bool flip : {false, true}) for (bool down : {false, true}) {
                c.frame.transform = {-43.85, 95.73, 17.7 * scale, down, flip};
                const Vec2 point{57.125, 79.75};
                const Vec2 world{-43.85 + (flip ? 162.875 : 37.125) / 17.7,
                                 95.73 + (down ? 49.75 : 110.25) / 17.7};
                CHECK(kr::norm(c.screen_to_world(point) - world) < 1e-10);
                CHECK(kr::norm(c.world_to_screen(world) - point) < 1e-10);
                const auto r = capture_lasso(c, {197, 158}, {41, 49}, {revision, s.board});
                const auto& crop = r.tile.crop;
                CHECK(crop.left == 21u * scale);
                CHECK(crop.top == 19u * scale);
                CHECK(crop.width == 156u * scale);
                CHECK(crop.height == 109u * scale);
                CHECK(kr::norm(crop.crop_to_world({16.125 * scale, 30.75 * scale}) - world) < 1e-10);
                CHECK(r.tile.rgba_bytes.front() == s.pixels[(crop.top * c.frame.width + crop.left) * 4]);
            }
        }
    }
    const auto full = capture_lasso(c, {-1, -2}, {999, 888}, {revision, s.board});
    CHECK(full.tile.rgba_bytes == s.pixels);
    CHECK_FALSE(c.drag_mm({0, 10}, {15, 70}));
}

TEST_CASE("Lasso rejects stale, empty and malformed captures", "[lasso]") {
    Scene s;
    CHECK_THROWS(capture_lasso(s.canvas, {20, 30}, {20, 50}, {revision, s.board}));
    CHECK_THROWS(capture_lasso(s.canvas, {20, 30}, {50, 50}, {"old", s.board}));
    s.features.front().shape_mm.pts.front().x = nan_mm;
    CHECK_THROWS(s.capture());
    s.features.front().shape_mm = Shape::circle({nan_mm, 1}, 1);
    CHECK_THROWS(s.capture());
    s.features.front().kind = EntityKind::Pad;
    CHECK_THROWS(s.capture());
    s.canvas.framebuffer_scale = 0;
    CHECK_THROWS(s.canvas.screen_to_world({1, 2}));
}

TEST_CASE("Lasso metadata and lossless PNG use only the selected region and visible layers", "[lasso]") {
    Scene s;
    auto r = s.capture();
    const auto& e = r.manifest.entities;
    REQUIRE(e.size() == 12);
    CHECK(e[0].refdes == "U1");
    CHECK(e[1].net_name == "SW");
    CHECK(e[1].pad_mm->x == 2.02);
    CHECK(e[2].net_name == "GND");
    CHECK(e[3].kind == EntityKind::Segment);
    CHECK(e[6].kind == EntityKind::SplitPlane);
    CHECK(e[8].temperature_c == 99);
    CHECK(r.layer_stack == std::vector<std::string>{"F.Cu", "GND", "B.Cu"});
    Scratch scratch;
    const auto path = scratch.path / "one.png";
    auto wire = proto::decode_request(proto::encode(r.package("814", path)));
    CHECK(wire.op == proto::Operation::infer_vision);
    CHECK(wire.image_path == path.string());
    CHECK(wire.image_width == 0);
    CHECK(wire.image_height == 0);
    CHECK(wire.rgba_hex.empty());
    CHECK(wire.board_sha256 == revision);
    CHECK(wire.roi_bounds_mm == std::vector<float>{1, 1, 9, 7});
    CHECK(wire.grammar.starts_with("root ::="));
    CHECK(wire.geometry_context.find("OUTSIDE") == std::string::npos);
    CHECK(wire.geometry_context.find("U9") == std::string::npos);
    kr::detail::JsonValue context;
    std::string error;
    REQUIRE(kr::detail::StrictJsonParser(wire.geometry_context).parse(context, error));
    const auto& rows = context.obj_val.at("entities").arr_val;
    CHECK(rows.size() == e.size());
    CHECK(rows.at(1).obj_val.at("pad_mm").arr_val.at(0).num_val == 2.02);
    CHECK(rows.at(8).obj_val.at("temperature_c").num_val == 99);
    const auto png = read_file(path);
    REQUIRE(png.starts_with("\x89PNG\r\n\x1a\n"));
    CHECK(png.substr(16, 8) == std::string("\0\0\1\x40\0\0\0\xf0", 8));
    CHECK(png.substr(49, 1280) == std::string(reinterpret_cast<const char*>(r.tile.rgba_bytes.data()), 1280));
    s.capture().package("other", scratch.path / "two.png");
    CHECK(png == read_file(scratch.path / "two.png"));
    CHECK_THROWS(r.package("814", path));
    r.tile.rgba_bytes.clear();
    CHECK_THROWS(r.package("814", path));
}

TEST_CASE("Spatial inspection groups touching hot cells and anchors every issue", "[lasso]") {
    Scene s;
    const auto r = s.capture();
    const auto result = inspect_lasso(r, s.cancel);
    REQUIRE(result.source() == InspectionSource::Spatial);
    const auto rows = result.findings();
    REQUIRE(rows.size() == 6);
    CHECK(rows[0].hazard == Hazard::Clearance);
    CHECK(rows[0].explanation == "Copper gap 0.1 mm below 0.2 mm");
    CHECK(rows[1].hazard == Hazard::Silkscreen);
    CHECK(rows[2].hazard == Hazard::Polarity);
    CHECK(rows[3].hazard == Hazard::ReturnPath);
    CHECK(rows[4].hazard == Hazard::Hotspot);
    CHECK(rows[4].object == 8);
    CHECK(rows[4].explanation == "Peak 99 C across 3 hot cells");
    CHECK(rows[5].object == 10);
    const auto repeat = inspect_lasso(s.capture(), s.cancel);
    REQUIRE(repeat.findings().size() == rows.size());
    for (std::size_t i = 0; i < rows.size(); ++i)
        CHECK(rows[i].explanation == repeat.findings()[i].explanation);

    auto polys = result.project(s.canvas, {40, 18});
    REQUIRE(polys.size() == 4);
    CHECK(polys[0].findings == std::vector<std::size_t>{0, 1, 2});
    CHECK(polys[0].world_mm[0].x == 1.5);
    CHECK(polys[0].hit({60, 70}));
    CHECK(polys[1].hit({100, 120}));
    CHECK_FALSE(polys[1].hit({66, 129})); // inside diagonal bounding box only
    for (std::size_t i = 0; i < polys.size(); ++i) {
        REQUIRE(polys[i].label);
        const Box a = *polys[i].label;
        CHECK(polys[i].hit({a.x0, a.y0}));
        for (const auto& p : polys) {
            const auto covered = [&](Vec2 vertex) { return a.contains(vertex); };
            CHECK_FALSE(std::any_of(p.screen.begin(), p.screen.end(), covered));
        }
        for (std::size_t j = 0; j < i; ++j) {
            const Box b = *polys[j].label;
            CHECK((a.x1 < b.x0 || a.x0 > b.x1 || a.y1 < b.y0 || a.y0 > b.y1));
        }
    }
    const auto dense = result.project(s.canvas, {95, 100});
    CHECK_FALSE(dense[0].label);
    CHECK(dense[0].hit({60, 70}));
    const auto packed = result.project(s.canvas);
    REQUIRE(packed[0].label);
    CHECK(packed[0].label->y0 > 60); // skipped the hot cells at the top right
    CHECK_FALSE(packed.back().label);
    CHECK_THROWS(result.project(s.canvas, {0, 1}));
    s.canvas.frame.transform.origin_x_mm = 40;
    CHECK(result.project(s.canvas).empty());
    s.canvas.frame.transform.origin_x_mm = 0;
    s.canvas.frame.transform = {-1, -1, 35, false, true};
    const auto moved = result.project(s.canvas);
    REQUIRE_FALSE(moved.empty());
    CHECK(moved[0].hit(s.canvas.world_to_screen({2, 2})));
    CHECK(kr::norm(s.canvas.screen_to_world(moved[0].screen[0]) - moved[0].world_mm[0]) < 1e-10);
    s.canvas.frame.layer_mask = 2;
    CHECK(result.project(s.canvas).empty());
    s.canvas.frame.layer_mask = 1;
    s.canvas.frame.board_sha256 = "stale";
    CHECK(result.project(s.canvas).empty());
}

TEST_CASE("Clearance respects layer, net, rule and hole geometry", "[lasso]") {
    Scene s;
    s.features.clear();
    s.board.fixed_wires.clear();
    s.board.nets[0].clearance = s.board.nets[1].clearance = 100;
    CHECK(inspect_lasso(s.capture(), s.cancel).findings().empty());
    s.board.nets[1].clearance = 110;
    CHECK(inspect_lasso(s.capture(), s.cancel).findings().size() == 1);
    s.board.pads[1].net = 0;
    CHECK(inspect_lasso(s.capture(), s.cancel).findings().empty());
    s.board.pads[1].net = 1;
    s.board.pads[1].copper[0].layer = 1;
    s.canvas.frame.layer_mask = 3;
    CHECK(inspect_lasso(s.capture(), s.cancel).findings().empty());
    s.board.pads[0].copper[0].shape.holes.push_back(Shape::circle({2000, 2000}, 250));
    s.features.push_back({EntityKind::Silkscreen, Shape::circle({2, 2}, 0.1), 1});
    CHECK(inspect_lasso(s.capture(), s.cancel).findings().empty());
    s.features[0].shape_mm.a.x = 2.35;
    const auto polys = inspect_lasso(s.capture(), s.cancel).project(s.canvas);
    REQUIRE(polys.size() == 1);
    CHECK_FALSE(polys[0].hit({60, 70}));
    CHECK(polys[0].hit({67, 70}));
}

TEST_CASE("Vision accepts only verified object relations and drops invented polygons", "[lasso]") {
    Scene s;
    Scratch scratch;
    auto run = [&](std::string text) {
        int reads = 0;
        VisionStream stream{"stream", scratch.path, [](const proto::Request& r) {
            CHECK(fs::exists(r.image_path));
            CHECK(r.op == proto::Operation::infer_vision);
        }, [&](auto) -> std::optional<proto::Response> {
            if (++reads == 1) return {};
            if (reads == 2) return reply(proto::Event::token, text.substr(0, 2));
            if (reads == 3) return reply(proto::Event::token, text.substr(2));
            return reply(proto::Event::done);
        }};
        auto result = inspect_lasso(s.capture(), s.cancel, stream);
        CHECK(fs::is_empty(scratch.path));
        return result;
    };
    const auto result = run(R"([[3,3,6],[3,3,6],[0,1,2],[1,1,5],[0,1,999],[4,8,8],[4,9,9]])");
    CHECK(result.source() == InspectionSource::Vision);
    REQUIRE(result.findings().size() == 3);
    CHECK(result.findings()[0].hazard == Hazard::Clearance);
    CHECK(result.findings()[1].hazard == Hazard::ReturnPath);
    CHECK(result.findings()[2].hazard == Hazard::Hotspot);
    CHECK(result.project(s.canvas).size() == 3);
    const auto forged = run(R"([{"refdes":"U1","net":"GND","polygon":[[1,1],[9,1],[9,7]]},
        [0,1,2,{"refdes":"U9"}],[0,1,2,[[0,0]]],[3,1,6],[4,11,11],[0,1,1],[1,-1,4],[0,1.0,2]])");
    CHECK(forged.source() == InspectionSource::Vision);
    CHECK(forged.project(s.canvas).empty());
    CHECK(run("[[0,1,2]] trailing").source() == InspectionSource::Rejected);
    CHECK(run(R"({"polygon":[[1,1],[2,2],[3,3]]})").project(s.canvas).empty());
}

TEST_CASE("Vision cancellation sends the active ID once and drains the terminal event", "[lasso]") {
    Scene s;
    Scratch scratch;
    int reads = 0;
    std::vector<proto::Operation> sent;
    VisionStream stream{"stream", scratch.path, [&](const proto::Request& request) {
        CHECK(request.id == "stream");
        sent.push_back(request.op);
    }, [&](auto) {
        s.cancel = true;
        return ++reads < 3 ? reply(proto::Event::token, "[[0,1,2]]") : reply(proto::Event::done);
    }};
    const auto result = inspect_lasso(s.capture(), s.cancel, stream);
    CHECK(result.source() == InspectionSource::Cancelled);
    CHECK(result.findings().empty());
    CHECK(reads == 3);
    CHECK(fs::is_empty(scratch.path));
    CHECK(inspect_lasso(s.capture(), s.cancel, stream).source() == InspectionSource::Cancelled);
    CHECK(sent == std::vector<proto::Operation>{proto::Operation::infer_vision, proto::Operation::cancel});
    s.cancel = false;
    stream.read = [](auto) { return reply(proto::Event::error); };
    CHECK(inspect_lasso(s.capture(), s.cancel, stream).findings().size() == 6);
    stream.read = [](auto) -> std::optional<proto::Response> { throw std::runtime_error("offline"); };
    CHECK(inspect_lasso(s.capture(), s.cancel, stream).source() == InspectionSource::Spatial);
    stream.read = [](auto) {
        auto response = reply(proto::Event::done);
        response.cancelled = true;
        return response;
    };
    CHECK(inspect_lasso(s.capture(), s.cancel, stream).source() == InspectionSource::Cancelled);
    stream.read = [](auto) {
        auto response = reply(proto::Event::done);
        response.id = "stale";
        return response;
    };
    CHECK(inspect_lasso(s.capture(), s.cancel, stream).source() == InspectionSource::Rejected);
    stream.read = [](auto) { return reply(proto::Event::done); };
    stream.timeout = std::chrono::milliseconds(0);
    CHECK(inspect_lasso(s.capture(), s.cancel, stream).source() == InspectionSource::Spatial);
    CHECK(sent.back() == proto::Operation::cancel);
    stream.id.clear();
    CHECK(inspect_lasso(s.capture(), s.cancel, stream).source() == InspectionSource::Spatial);
    CHECK(fs::is_empty(scratch.path));
}

#ifdef KR_NATIVE_WORKER
TEST_CASE("Local worker reports capabilities and falls back without a projector", "[lasso]") {
    proto::NativeWorkerClient worker(KR_NATIVE_WORKER);
    proto::Request probe;
    probe.id = "probe814";
    worker.send(probe);
    const auto caps = worker.read(std::chrono::seconds(15));
    REQUIRE(caps);
    REQUIRE(caps->event == proto::Event::capabilities);
    CHECK_FALSE(caps->fixture);
    CHECK(caps->sandbox_enforced);
    CHECK((!caps->mtmd || caps->llamacpp));
    Scene s;
    Scratch scratch;
    std::string worker_error;
    VisionStream stream{"stream", scratch.path, [&](const auto& request) { worker.send(request); },
                         [&](auto timeout) {
                             auto event = worker.read(timeout);
                             if (event) worker_error = event->error;
                             return event;
                         }};
    const auto result = inspect_lasso(s.capture(), s.cancel, stream);
    CHECK(result.source() == InspectionSource::Spatial);
    CHECK(result.findings().size() == 6);
    CHECK(worker_error == "vision_unavailable");
    CHECK(worker.shutdown());
}
#endif
