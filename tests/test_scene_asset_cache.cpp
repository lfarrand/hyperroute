// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#include "kr/scene_asset_cache.hpp"
#include "kr/scene_2d.hpp"
#include "test_environment.hpp"

#include <catch2/catch_test_macros.hpp>

#include <atomic>
#include <chrono>
#include <filesystem>
#include <fstream>
#include <future>
#include <stdexcept>
#include <thread>
#include <utility>

namespace {
using namespace kr;
namespace fs = std::filesystem;
using Status = SceneAssetStatus;

struct Project {
    fs::path dir = krtest::create_test_directory(fs::temp_directory_path() /
        ("kr-assets-" + std::to_string(std::chrono::steady_clock::now().time_since_epoch().count())));
    ~Project() {
        std::error_code ec;
        fs::remove_all(dir, ec);
    }
    void write(const std::string& file, const std::string& bytes) const {
        std::ofstream out(dir / file, std::ios::binary);
        out.exceptions(std::ios::badbit | std::ios::failbit);
        out << bytes;
        out.close();
    }
};

TEST_CASE("Parallel fixtures with the same directory name keep separate files", "[scene_asset_cache]") {
    Project project;
    const auto base = project.dir / "same-tick";
    const auto first = krtest::create_test_directory(base);
    const auto second = krtest::create_test_directory(base);
    CHECK(fs::is_directory(first));
    CHECK(fs::is_directory(second));
    CHECK_FALSE(fs::equivalent(first, second));
}

SceneAssetRequest model(std::string id = "U1") {
    SceneAssetRequest r;
    r.object_id = std::move(id);
    r.exporter_version = "1";
    r.paths = {"part.step"};
    return r;
}

// Keep the binary model bytes and the exact placement for the clean comparison.
SceneAsset component(const SceneAssetRequest& request, const SceneAssetFiles& files) {
    SceneAsset asset{files.at(0).value_or("absent"), request.object_id};
    for (auto value : request.transform)
        asset.geometry.append(reinterpret_cast<const char*>(&value), sizeof(value));
    for (auto value : request.datum_um)
        asset.geometry.append(reinterpret_cast<const char*>(&value), sizeof(value));
    asset.geometry.append(reinterpret_cast<const char*>(&request.thickness_um), sizeof(request.thickness_um));
    asset.geometry += request.exporter_version;
    return asset;
}

SceneAsset sheet(const SceneAssetRequest& request, const SceneAssetFiles& files) {
    scene2d::Scene scene;
    scene.view = scene2d::View::sheet;
    scene.instances = {{request.object_id}};
    for (const auto& file : files) {
        if (!file) continue;
        const auto id = static_cast<std::uint32_t>(scene.objects.size());
        scene.objects.push_back({*file, 0});
        scene.primitives.push_back({id, scene2d::Shape::line, 5 * id, 5});
        scene.coordinates.insert(scene.coordinates.end(), {0, 0, 10, static_cast<int>(id), 1});
    }
    const auto count = static_cast<std::uint32_t>(scene.primitives.size());
    scene.layers = {{"wires", 255, {0, count, count, count, count}}};
    return {scene2d::encode(scene), request.object_id};
}

TEST_CASE("A copper edit keeps both component exports and object links", "[scene_asset_cache]") {
    Project project;
    const std::string bytes("mesh\0data", 9);
    project.write("part.step", bytes);
    SceneAssetCache cache(project.dir, 65536);
    auto first = model(), second = model("U2");
    second.transform[3] = 100;
    int builds = 0;
    auto build = [&](const auto& r, const auto& files) {
        ++builds;
        return component(r, files);
    };
    const auto a = cache.get(1, first, build);
    const auto b = cache.get(1, second, build);
    REQUIRE(a.status == Status::built);
    REQUIRE(b.status == Status::built);
    auto compare = [&](std::uint64_t revision, const std::string& copper, Status expected) {
        const auto x = cache.get(revision, first, build);
        const auto y = cache.get(revision, second, build);
        REQUIRE(x.status == expected);
        REQUIRE(y.status == Status::hit);
        CHECK(x.revision == revision);
        CHECK(y.asset == b.asset);
        const auto clean_x = component(first, {bytes}), clean_y = component(second, {bytes});
        CHECK(copper + x.asset->geometry + y.asset->geometry == copper + clean_x.geometry + clean_y.geometry);
        CHECK(x.asset->object_links == clean_x.object_links);
        CHECK(y.asset->object_links == clean_y.object_links);
    };
    compare(2, "new copper", Status::hit);
    CHECK(builds == 2);
    first.transform[7] += 500;
    compare(3, "new copper", Status::built);
    compare(3, "new copper", Status::hit);
    CHECK(builds == 3);
    first.datum_um[2] = -0.0;
    compare(4, "", Status::built);
    first.thickness_um = 800;
    compare(5, "", Status::built);
    first.exporter_version = "2";
    compare(6, "", Status::built);
    first.object_id = "U3";
    compare(7, "", Status::built);
}

TEST_CASE("A model change removes all placements even with the same time and size", "[scene_asset_cache]") {
    Project project;
    SceneAssetCache cache(project.dir, 65536);
    auto r = model();
    auto get = [&] { return cache.get(1, r, component); };
    CHECK(get().asset->geometry.starts_with("absent"));
    CHECK(get().status == Status::hit);
    project.write("part.step", "");
    CHECK(get().status == Status::built);
    project.write("part.step", "AAA");
    CHECK(get().status == Status::built);
    const auto time = fs::last_write_time(project.dir / "part.step");
    r.transform[3] = 1;
    CHECK(get().status == Status::built);
    project.write("part.step", "BBB");
    fs::last_write_time(project.dir / "part.step", time);
    const auto updated = get();
    REQUIRE(updated.status == Status::built);
    CHECK(*updated.asset == component(r, {{"BBB"}}));
    CHECK(get().status == Status::hit);
    r.transform[3] = 0;
    CHECK(get().status == Status::built);
    fs::remove(project.dir / "part.step");
    cache.refresh();
    CHECK(cache.bytes() == 0);
    CHECK(get().status == Status::built);
}

TEST_CASE("A new child sheet updates both parents and keeps unrelated assets", "[scene_asset_cache]") {
    Project project;
    project.write("top.kicad_sch", "R1");
    SceneAssetCache cache(project.dir, 65536);
    auto r = model("/");
    r.kind = SceneAssetKind::sheet;
    r.paths = {"top.kicad_sch", "sub/child.kicad_sch"};
    auto get = [&] { return cache.get(1, r, sheet); };
    CHECK(cache.get(1, model(), component).status == Status::built);
    const auto before = cache.bytes();
    REQUIRE(get().status == Status::built);
    CHECK(*get().asset == sheet(r, {{"R1"}, std::nullopt}));
    r.object_id = "/two";
    CHECK(get().status == Status::built);
    CHECK(get().status == Status::hit);
    fs::create_directory(project.dir / "sub");
    project.write(r.paths[1], "C2");
    cache.refresh();
    CHECK(cache.bytes() == before);
    CHECK(cache.get(1, model(), component).status == Status::hit);
    for (const auto* id : {"/", "/two"}) {
        r.object_id = id;
        REQUIRE(get().status == Status::built);
        const auto result = get();
        REQUIRE(result.status == Status::hit);
        CHECK(*result.asset == sheet(r, {{"R1"}, {"C2"}}));
        CHECK(scene2d::decode(result.asset->geometry).objects.at(1).id == "C2");
    }
    fs::remove(project.dir / r.paths[1]);
    CHECK(get().status == Status::built);
    CHECK(*get().asset == sheet(r, {{"R1"}, std::nullopt}));
}

TEST_CASE("The byte limit evicts the first request and excludes large entries", "[scene_asset_cache]") {
    Project project;
    SceneAssetCache measure(project.dir, 65536);
    measure.get(1, model(), component);
    const auto size = measure.bytes();
    REQUIRE(size > 0);
    SceneAssetCache cache(project.dir, size * 2);
    auto get = [&](const char* id) { return cache.get(1, model(id), component); };
    CHECK(get("U1").status == Status::built);
    CHECK(get("U2").status == Status::built);
    CHECK(get("U1").status == Status::hit);
    CHECK(get("U3").status == Status::built);
    CHECK(cache.bytes() == size * 2);
    CHECK(get("U2").status == Status::hit);
    CHECK(get("U1").status == Status::built);
    CHECK(cache.bytes() == size * 2);
    SceneAssetCache small(project.dir, size - 1);
    CHECK(small.get(1, model(), component).status == Status::built);
    CHECK(small.get(1, model(), component).status == Status::built);
    CHECK(small.bytes() == 0);
}

TEST_CASE("The request order controls eviction when exports finish in reverse order", "[scene_asset_cache]") {
    Project project;
    SceneAssetCache measure(project.dir, 65536);
    measure.get(1, model(), component);
    SceneAssetCache cache(project.dir, measure.bytes());
    const auto oldest = cache.get(1, model(), [&](const auto& r, const auto& files) {
        const auto middle = cache.get(1, model("U2"), [&](const auto& second, const auto& data) {
            CHECK(cache.get(1, model("U3"), component).status == Status::built);
            return component(second, data);
        });
        CHECK(middle.status == Status::built);
        return component(r, files);
    });
    CHECK(oldest.status == Status::built);
    CHECK(cache.get(1, model("U3"), component).status == Status::hit);
    CHECK(cache.bytes() == measure.bytes());
}

TEST_CASE("An old file cannot replace a new export in the same revision", "[scene_asset_cache]") {
    Project project;
    SceneAssetCache cache(project.dir, 65536);
    project.write("part.step", "AAA");
    auto old = cache.get(2, model(), [&](const auto& r, const auto& files) {
        project.write("part.step", "BBB");
        CHECK(cache.get(2, r, component).status == Status::built);
        return component(r, files);
    });
    CHECK(old.status == Status::stale);
    const auto current = cache.get(2, model(), component);
    REQUIRE(current.status == Status::hit);
    CHECK(*current.asset == component(model(), {{"BBB"}}));
}

TEST_CASE("Two workers share one export", "[scene_asset_cache]") {
    Project project;
    SceneAssetCache cache(project.dir, 65536);
    std::promise<void> started, release;
    auto gate = release.get_future().share();
    std::atomic<int> builds = 0;
    auto run = [&] {
        return cache.get(5, model(), [&](const auto& r, const auto& files) {
            if (++builds == 1) started.set_value();
            gate.wait();
            return component(r, files);
        });
    };
    auto first = std::async(std::launch::async, run);
    started.get_future().wait();
    auto second = std::async(std::launch::async, run);
    const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(5);
    while (!cache.joined_requests() && std::chrono::steady_clock::now() < deadline) std::this_thread::yield();
    release.set_value();
    const auto a = first.get(), b = second.get();
    CHECK(builds == 1);
    CHECK(a.status == Status::built);
    CHECK(b.status == Status::joined);
    CHECK(a.asset == b.asset);
}

TEST_CASE("A late export cannot replace the current result", "[scene_asset_cache]") {
    Project project;
    SceneAssetCache cache(project.dir, 65536);
    SceneAssetResult current{};
    const auto old = cache.get(7, model(), [&](const auto& r, const auto& files) {
        cache.advance(8);
        cache.advance(6);
        current = cache.get(8, r, component);
        return component(r, files);
    });
    CHECK(old.revision == 7);
    CHECK(old.status == Status::stale);
    CHECK_FALSE(old.asset);
    CHECK(cache.get(7, model(), component).status == Status::stale);
    REQUIRE(current.status == Status::built);
    CHECK(cache.get(8, model(), component).asset == current.asset);
    auto other = model("U2");
    auto changed = cache.get(8, other, [&](const auto& r, const auto& files) {
        project.write("part.step", "replacement");
        return component(r, files);
    });
    CHECK(changed.status == Status::stale);
    CHECK(cache.bytes() == 0);
    CHECK(*cache.get(8, other, component).asset == component(other, {{"replacement"}}));
}

TEST_CASE("A failed export permits a new request", "[scene_asset_cache]") {
    Project project;
    SceneAssetCache cache(project.dir, 65536);
    auto fail = [](const auto&, const auto&) -> SceneAsset { throw std::runtime_error("Export failed."); };
    CHECK_THROWS_AS(cache.get(1, model(), fail), std::runtime_error);
    CHECK(cache.bytes() == 0);
    CHECK(cache.get(1, model(), component).status == Status::built);
}

TEST_CASE("The cache checks the approved directory before each export and hit", "[scene_asset_cache]") {
    Project project;
    project.write("part.step", "model");
    SceneAssetCache cache(project.dir, 65536);
    auto r = model();
    for (int pass = 0; pass < 2; ++pass) {
        for (const auto* path : {"../part.step", "a/../part.step", "/part.step", "C:/part.step",
                                 "\\\\share\\part.step", "file://part.step", "$HOME/part.step", "a./part.step"}) {
            r.paths = {path};
            CHECK_THROWS_AS(cache.get(1, r, component), std::invalid_argument);
        }
        r.paths.clear();
        CHECK_THROWS_AS(cache.get(1, r, component), std::invalid_argument);
        CHECK(cache.get(1, model(), component).asset);
    }
    CHECK_THROWS_AS(SceneAssetCache(project.dir / "part.step", 1024), std::invalid_argument);
    Project outside;
    outside.write("part.step", "model");
    fs::remove(project.dir / "part.step");
    std::error_code ec;
    fs::create_symlink(outside.dir / "part.step", project.dir / "part.step", ec);
#ifdef _WIN32
    if (ec.value() == 1314 || ec == std::errc::operation_not_permitted)
        SKIP("Windows requires permission to create a link.");
#endif
    REQUIRE_FALSE(ec);
    CHECK_THROWS_AS(cache.get(1, model(), component), std::invalid_argument);
    CHECK(cache.bytes() == 0);
    CHECK_THROWS_AS(cache.get(1, model(), component), std::invalid_argument);
}
}  // namespace
