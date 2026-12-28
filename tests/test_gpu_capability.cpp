// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
// Plan item 210: result classes, capability flags, the selection of a variant and the "gpu"
// object of --report, on fake devices. No GPU is necessary.
#include <catch2/catch_test_macros.hpp>
#include <catch2/matchers/catch_matchers_string.hpp>

#include <algorithm>
#include <array>
#include <cstdio>
#include <map>
#include <set>
#include <string>
#include <vector>

#include "fixtures.hpp"
#include "kr/dsn_reader.hpp"
#include "kr/gpu_capability.hpp"
#include "kr/router.hpp"

using namespace kr::gpu;
using Catch::Matchers::ContainsSubstring;

namespace {

Capabilities every_flag() {
    Capabilities c;
    c.unified_memory = c.ray_traversal = c.int64 = c.atomics64 = c.float64 = c.conservative_raster = Flag::Yes;
    c.max_buffer_bytes = 1 << 20;
    return c;
}

// One variant for each flag, from the fastest to the plain one that needs nothing.
struct FlagCase {
    std::string_view name;
    Flag Capabilities::*flag;
    double microseconds;
};
constexpr std::array kFlags{
    FlagCase{"unified_memory", &Capabilities::unified_memory, 10}, FlagCase{"ray_traversal", &Capabilities::ray_traversal, 20},
    FlagCase{"int64", &Capabilities::int64, 30}, FlagCase{"atomics64", &Capabilities::atomics64, 40},
    FlagCase{"float64", &Capabilities::float64, 50},
    FlagCase{"conservative_raster", &Capabilities::conservative_raster, 60}};
constexpr std::array kVariants{
    Variant{"plain", "fake", {}},
    Variant{"unified_memory", "fake", {.unified_memory = true}},
    Variant{"ray_traversal", "fake", {.ray_traversal = true}},
    Variant{"int64", "fake", {.int64 = true}},
    Variant{"atomics64", "fake", {.atomics64 = true}},
    Variant{"float64", "fake", {.float64 = true}},
    Variant{"conservative_raster", "fake", {.conservative_raster = true}},
    Variant{"other", "different engine", {}},
};
constexpr Workload kWork{"work", ResultClass::Filter, kVariants};

Trial fake_run(const Variant& v) {
    for (const auto& f : kFlags)
        if (f.name == v.name) return {true, f.microseconds, {}};
    return {true, 100, {}};
}

const VariantReport& row(const WorkloadReport& r, std::string_view name) {
    const auto it = std::find_if(r.variants.begin(), r.variants.end(), [&](const auto& v) { return v.name == name; });
    REQUIRE(it != r.variants.end());
    return *it;
}

}  // namespace

TEST_CASE("gpu capability: each workload has one class and each variant is in one engine", "[gpu_capability]") {
    std::map<std::string_view, char> classes;
    std::set<std::string_view> variants;
    for (const auto& w : workloads()) {
        CHECK(classes.emplace(w.name, static_cast<char>(w.result_class)).second);
        for (const auto& v : w.variants) CHECK(variants.insert(v.name).second);
    }
    CHECK(classes == std::map<std::string_view, char>{
                         {"cell_prices", 'A'}, {"track_clearance_rays", 'B'}, {"conflict_mis", 'C'}, {"bga_escape", 'C'}, {"pex_transient", 'D'}});
    CHECK(cell_prices().name == "cell_prices");
    CHECK(variants == std::set<std::string_view>{"metal-shared", "hip-staged", "hip-mapped", "cuda-staged",
                                                 "level-zero-staged", "vulkan-fp64", "cuda-cudss"});
}

TEST_CASE("gpu capability: a fake device gets the fastest variant that its flags allow", "[gpu_capability]") {
    // Each of the 64 devices, with a clear flag that is "no" and then "not known".
    for (const Flag clear : {Flag::No, Flag::Unknown}) {
        for (unsigned mask = 0; mask < 1u << kFlags.size(); ++mask) {
            Capabilities device;
            std::string_view expected = "plain";
            for (std::size_t i = kFlags.size(); i-- > 0;) {
                const bool set = (mask >> i & 1u) != 0;
                device.*kFlags[i].flag = set ? Flag::Yes : clear;
                if (set) expected = kFlags[i].name;
            }
            INFO("mask " << mask);
            int runs = 0;
            const auto r = select_variant(kWork, "fake", device, "", [&](const Variant& v) { ++runs; return fake_run(v); });
            CHECK(r.variant == expected);
            CHECK(r.selection == (mask ? "fastest" : "only"));
            CHECK(r.name == "work");
            CHECK(r.result_class == ResultClass::Filter);
            REQUIRE(r.variants.size() == kFlags.size() + 1);  // not the one of the different engine
            int permitted = 1;
            for (std::size_t i = 0; i < kFlags.size(); ++i) {
                const bool set = (mask >> i & 1u) != 0;
                permitted += set;
                const auto& v = row(r, kFlags[i].name);
                CHECK(v.permitted == set);
                CHECK(v.reason == (set ? "" : "needs " + std::string(kFlags[i].name)));
                CHECK(v.class_test.has_value() == set);
            }
            CHECK(runs == permitted);  // a variant without its flags never starts
        }
    }
}

TEST_CASE("gpu capability: all missing flags and a small buffer are named", "[gpu_capability]") {
    const Requirements all{true, true, true, true, true, true, 4096};
    CHECK(missing_flags(all, every_flag()).empty());
    CHECK(missing_flags(all, {}) == "needs unified_memory, ray_traversal, int64, atomics64, float64, conservative_raster, "
                                    "a buffer of 4096 bytes");
    auto device = every_flag();
    device.max_buffer_bytes = 4096;
    CHECK(missing_flags(all, device).empty());
    device.max_buffer_bytes = 4095;
    CHECK(missing_flags(all, device) == "needs a buffer of 4096 bytes");
}

TEST_CASE("gpu capability: a forced variant is the only one that runs", "[gpu_capability]") {
    for (const auto& forced : kVariants) {
        std::vector<std::string_view> ran;
        const auto r = select_variant(kWork, "fake", every_flag(), forced.name, [&](const Variant& v) {
            ran.push_back(v.name);
            return fake_run(v);
        });
        if (forced.engine != "fake") {
            CHECK(r.variant == "cpu");
            CHECK(r.selection == "none");
            CHECK(ran.empty());
            continue;
        }
        CHECK(r.variant == forced.name);
        CHECK(r.selection == "forced");
        CHECK(ran == std::vector{forced.name});
        for (const auto& v : r.variants)
            CHECK(v.reason == (v.name == forced.name ? "" : "a different variant is forced"));
    }
    // A name does not replace a flag.
    const auto refused = select_variant(kWork, "fake", {}, "float64", fake_run);
    CHECK(refused.variant == "cpu");
    CHECK(refused.selection == "none");
    CHECK(row(refused, "float64").reason == "needs float64");
}

TEST_CASE("gpu capability: a variant that fails its class test is never selected", "[gpu_capability]") {
    const auto fails = [](std::string_view name, Trial with) {
        return [name, with](const Variant& v) { return v.name == name ? with : fake_run(v); };
    };
    // The fastest variant gives a wrong bit, does not open, or fails while it is timed.
    for (const Trial& t : {Trial{false, 1, "binary32 mismatch at cell 3"}, Trial{{}, 0, "no memory"},
                           Trial{true, 0, "native GPU command failed"}}) {
        const auto r = select_variant(kWork, "fake", every_flag(), "", fails("unified_memory", t));
        CHECK(r.variant == "ray_traversal");
        const auto& bad = row(r, "unified_memory");
        CHECK_FALSE(bad.permitted);
        CHECK(bad.reason == t.failure);
        CHECK(bad.class_test == t.class_test);
        CHECK_FALSE(bad.calibration_us.has_value());
    }
    // A trial without a reason and without a pass is not permitted.
    for (const Trial& t : {Trial{false, 1, {}}, Trial{{}, 1, {}}}) {
        const auto r = select_variant(kWork, "fake", every_flag(), "", fails("unified_memory", t));
        CHECK(r.variant == "ray_traversal");
        CHECK(row(r, "unified_memory").reason == "the class test did not pass");
    }
    // No variant is left: the CPU does the work.
    const auto none = select_variant(kWork, "fake", every_flag(), "", [](const Variant&) { return Trial{false, 1, "bad"}; });
    CHECK(none.variant == "cpu");
    CHECK(none.selection == "none");
}

TEST_CASE("gpu capability: equal times keep the order of the table", "[gpu_capability]") {
    const auto r = select_variant(kWork, "fake", every_flag(), "", [](const Variant&) { return Trial{true, 7, {}}; });
    CHECK(r.variant == "plain");
    CHECK(r.selection == "fastest");
}

TEST_CASE("gpu capability: ray hardware of AMD devices comes from the architecture name", "[gpu_capability]") {
    for (const auto* arch : {"gfx1030", "gfx1036", "gfx1100", "gfx1151", "gfx1200", "gfx1201"})
        CHECK(amd_ray_traversal(arch) == Flag::Yes);
    for (const auto* arch : {"gfx803", "gfx906", "gfx90a", "gfx942", "gfx1010"}) CHECK(amd_ray_traversal(arch) == Flag::No);
    for (const auto* arch : {"", "gfx", "gfx1300", "amdgcnspirv"}) CHECK(amd_ray_traversal(arch) == Flag::Unknown);
}

TEST_CASE("gpu capability: the report gives the device, the flags and each variant", "[gpu_capability]") {
    Report report;
    report.status = "failed";
    report.reason = "device \"lost\"";
    report.engine = "hip";
    report.device.emplace();
    std::snprintf(report.device->name, sizeof(report.device->name), "%s", "Fake \\ card");
    std::snprintf(report.device->driver, sizeof(report.device->driver), "%s", "HIP 7");
    auto& flags = report.device->flags;
    flags.unified_memory = Flag::No;
    flags.max_buffer_bytes = 17095983104;
    flags.ray_traversal = flags.int64 = flags.atomics64 = flags.float64 = flags.watchdog = Flag::Yes;
    flags.watchdog_ms = 2000;
    WorkloadReport w;
    w.name = "cell_prices";
    w.variant = "hip-staged";
    w.selection = "only";
    w.batches = 12;
    w.results_used = 3456;
    w.variants = {{"hip-staged", true, "", true, 12.5}, {"hip-mapped", false, "bits", false, {}}, {"x", false, "flag", {}, {}}};
    report.workloads = {w, WorkloadReport{}};
    CHECK(kr::detail::gpu_json(report) ==
          R"({"schema_version": 1, "status": "failed", "reason": "device \"lost\"", "engine": "hip", )"
          R"("device": {"name": "Fake \\ card", "driver": "HIP 7", "flags": {"unified_memory": false, )"
          R"("max_buffer_bytes": 17095983104, "ray_traversal": true, "int64": true, "atomics64": true, "float64": true, )"
          R"("conservative_raster": null, "watchdog": true, "watchdog_limit_ms": 2000}}, "workloads": [)"
          R"({"name": "cell_prices", "class": "A", "variant": "hip-staged", "selection": "only", "batches": 12, )"
          R"("results_used": 3456, "variants": [)"
          R"({"name": "hip-staged", "permitted": true, "reason": null, "class_test": "passed", "calibration_us": 12.5}, )"
          R"({"name": "hip-mapped", "permitted": false, "reason": "bits", "class_test": "failed", "calibration_us": null}, )"
          R"({"name": "x", "permitted": false, "reason": "flag", "class_test": null, "calibration_us": null}]}, )"
          R"({"name": "", "class": "A", "variant": "cpu", "selection": "none", "batches": 0, "results_used": 0, )"
          R"("variants": []}]})");
    // A device that answers nothing gives null for each value that is not known.
    report.device = Device{};
    CHECK_THAT(kr::detail::gpu_json(report),
               ContainsSubstring(R"("driver": null, "flags": {"unified_memory": null, "max_buffer_bytes": null, )") &&
                   ContainsSubstring(R"("watchdog": null, "watchdog_limit_ms": null}})"));
}

#ifndef KR_NATIVE_GPU
TEST_CASE("gpu capability: the default build reports that it has no GPU module", "[gpu_capability]") {
    const auto board = kr::read_dsn(krtest::make_dsn({}));
    const auto result = kr::route_board(board, {});
    CHECK(kr::detail::gpu_json(result.gpu) ==
          R"({"schema_version": 1, "status": "not_built", "reason": null, "engine": "cpu", "device": null, "workloads": []})");
}
#endif
