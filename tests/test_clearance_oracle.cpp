#include "clearance_reference.hpp"

#include <catch2/catch_test_macros.hpp>

namespace {

using namespace clearance_reference;

TEST_CASE("Clearance reference resolves exact rational distances", "[clearance_oracle]") {
    const Solid disk{{{0, 0}}, 2};
    const Solid other{{{3, 4}}, 1};
    REQUIRE(compare(disk, other, 1) == 1);
    REQUIRE(compare(disk, other, 2) == 0);
    REQUIRE(compare(disk, other, 3) == -1);

    // The foot on (0,0)..(3,4) is interior. The height is 3/5 nm.
    const auto h = distance2({0, 1}, {{0, 0}, {3, 4}});
    REQUIRE(h.numerator == 9);
    REQUIRE(h.denominator == 25);
    REQUIRE(h.compare(1) == -1);
    REQUIRE(compare({{{-5, -5}, {5, -5}, {5, 5}, {-5, 5}}, 0}, disk, 1) == -1);
    REQUIRE(meet({{-1, -1}, {1, 1}}, {{-1, 1}, {1, -1}}));
    REQUIRE_FALSE(meet({{0, 0}, {1, 1}}, {{2, 2}, {3, 3}}));
    REQUIRE_THROWS_AS(distance2({12001, 0}, {{0, 0}, {1, 1}}), std::out_of_range);
}

}  // namespace
