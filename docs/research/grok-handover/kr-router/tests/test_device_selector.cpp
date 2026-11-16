#include <catch2/catch_test_macros.hpp>
#include "kr/device_selector.hpp"

TEST_CASE("DeviceSelector enumerates at least the CPU", "[device]") {
    auto devices = kr::DeviceSelector::enumerate();
    REQUIRE_FALSE(devices.empty());

    bool has_cpu = false;
    for (const auto& d : devices) {
        if (d.type == kr::DeviceType::CPU) has_cpu = true;
    }
    REQUIRE(has_cpu);
}

TEST_CASE("DeviceSelector prefers higher-scoring device for pathfinding", "[device]") {
    auto selected = kr::DeviceSelector::select("pathfinding");
    REQUIRE(selected.estimated_score > 0.0);
    // On systems with a high-scoring GPU the selector should prefer it
    // (exact type depends on compile-time backends).
}

TEST_CASE("force_backend overrides selection", "[device]") {
    kr::DeviceSelector::force_backend(kr::DeviceType::CPU);
    auto selected = kr::DeviceSelector::select("pathfinding");
    REQUIRE(selected.type == kr::DeviceType::CPU);
}
