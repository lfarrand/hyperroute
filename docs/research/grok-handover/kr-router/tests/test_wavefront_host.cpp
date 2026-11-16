#include <catch2/catch_test_macros.hpp>
#include "kr/wavefront.hpp"

// Host-side smoke tests for the Wavefront abstraction.
// Device-side (HIP/Metal) tests live in separate backend-specific suites.

TEST_CASE("Host Wavefront is well-defined", "[wavefront]") {
    auto wf = kr::Wavefront::this_wavefront();
    REQUIRE(wf.wave_size() >= 1);
    REQUIRE(wf.lane() >= 0);
}

TEST_CASE("Host exclusive_scan_and_total returns sensible values", "[wavefront]") {
    auto wf = kr::Wavefront::this_wavefront();
    auto res = wf.exclusive_scan_and_total(5);
    // Host fallback returns {0, contribution}
    REQUIRE(res.total == 5);
}
