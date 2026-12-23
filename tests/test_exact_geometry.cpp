// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#include "kr/exact_geometry.hpp"

#include <catch2/catch_test_macros.hpp>

#include "exact_rational_reference.hpp"

#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>
#include <limits>
#include <mutex>
#include <stdexcept>
#include <string>
#include <thread>
#include <unordered_map>
#include <utility>
#include <vector>

namespace {

using kr::exact::Candidate;
using kr::exact::Contact;
using kr::exact::contact;
using kr::exact::Crossing;
using kr::exact::crossing;
using kr::exact::orientation;
using kr::exact::Point;

constexpr std::int64_t kMin = std::numeric_limits<std::int64_t>::min();
constexpr std::int64_t kMax = std::numeric_limits<std::int64_t>::max();

// SplitMix64. The standard distributions can give different numbers in each standard library.
struct Random {
    std::uint64_t state;
    std::uint64_t next() {
        std::uint64_t z = (state += 0x9e3779b97f4a7c15u);
        z = (z ^ (z >> 30)) * 0xbf58476d1ce4e5b9u;
        z = (z ^ (z >> 27)) * 0x94d049bb133111ebu;
        return z ^ (z >> 31);
    }
    std::int64_t from(std::int64_t low, std::int64_t high) {
        return low + static_cast<std::int64_t>(next() % static_cast<std::uint64_t>(high - low + 1));
    }
    std::int64_t within(std::int64_t limit) { return from(-limit, limit); }
};

struct Case {
    std::array<Point, 4> p;
    std::int64_t radius;
};

Point along(Point origin, Point step, std::int64_t count) {
    return {origin.x + step.x * count, origin.y + step.y * count};
}

// Each case depends only on its index. Most of the eight kinds are at or near a limit, because
// random points almost never give a contact.
Case make_case(std::uint64_t index) {
    Random r{index * 0x2545f4914f6cdd1du};
    Case c{};
    const auto random_points = [&](auto coordinate) {
        for (Point& p : c.p) {
            p.x = coordinate();
            p.y = coordinate();
        }
    };
    const Point origin{r.within(std::int64_t{1} << 61), r.within(std::int64_t{1} << 61)};
    // A 3-4-5 direction gives integer distances. Exchange and reflect the axes.
    Point unit{3, 4};
    if (r.next() % 2) std::swap(unit.x, unit.y);
    if (r.next() % 2) unit.x = -unit.x;
    if (r.next() % 2) unit.y = -unit.y;
    const Point normal{-unit.y, unit.x};
    switch (index % 8) {
        case 0:  // a small grid
            random_points([&] { return r.within(3); });
            c.radius = r.from(0, 5);
            break;
        case 1:  // the coordinate range of a KiCad board
            random_points([&] { return r.from(-(std::int64_t{1} << 31), (std::int64_t{1} << 31) - 1); });
            c.radius = r.from(0, (std::int64_t{1} << 31) - 1);
            break;
        case 2:  // all bits
            random_points([&] { return static_cast<std::int64_t>(r.next()); });
            c.radius = static_cast<std::int64_t>(r.next() >> 1);
            break;
        case 3: {  // the coordinate limits
            constexpr std::int64_t values[] = {kMin, kMin + 1, -1, 0, 1, kMax - 1, kMax};
            constexpr std::int64_t radii[] = {0, 1, kMax - 1, kMax};
            random_points([&] { return values[r.next() % 7]; });
            c.radius = radii[r.next() % 4];
            break;
        }
        case 4: {  // on one long line, or one unit from it
            const Point step{r.within(1 << 30), r.within(1 << 30)};
            for (Point& p : c.p) p = along(origin, step, r.within(1 << 28));
            const std::int64_t offset = r.from(0, 1);  // half of the cases are all on the line
            for (std::size_t i = 2; i < 4; ++i) {
                c.p[i].x += r.within(offset);
                c.p[i].y += r.within(offset);
            }
            c.radius = r.from(0, 2);
            break;
        }
        case 5: {  // c is on ab, or is one of its ends
            const Point step{r.within(1 << 30), r.within(1 << 30)};
            const std::int64_t count = r.from(0, 4);
            c.p[0] = origin;
            c.p[1] = along(origin, step, count);
            c.p[2] = along(origin, step, r.from(0, count));
            c.p[3] = {c.p[2].x + r.within(1 << 30), c.p[2].y + r.within(1 << 30)};
            c.radius = r.from(0, 1);
            break;
        }
        case 6: {  // the nearest point is inside ab, at the radius or one unit from it
            const std::int64_t gap = r.from(1, 1 << 28);
            c.p[0] = along(origin, unit, -r.from(1, 1 << 28));
            c.p[1] = along(origin, unit, r.from(1, 1 << 28));
            c.p[2] = along(origin, normal, gap);
            c.p[3] = along(origin, normal, -r.from(0, 1 << 28));
            c.radius = 5 * gap + r.within(1);
            break;
        }
        default: {  // the nearest point is b, at the radius or one unit from it
            const std::int64_t gap = r.from(1, 1 << 28);
            c.p[0] = along(origin, unit, -r.from(0, 1 << 28));
            c.p[1] = origin;
            c.p[2] = along(origin, unit, gap);
            c.p[3] = along(origin, normal, r.within(1 << 28));
            c.radius = 5 * gap + r.within(1);
            break;
        }
    }
    return c;
}

// One byte: two bits for each of the three tests.
std::uint8_t pack(int side, int meeting, int distance) {
    return static_cast<std::uint8_t>((side + 1) | (meeting << 2) | (distance << 4));
}

std::uint8_t production(const Case& c) {
    const auto [a, b, p, q] = c.p;
    return pack(orientation(a, b, p), static_cast<int>(crossing(a, b, p, q)),
                static_cast<int>(contact(a, b, p, c.radius)));
}

std::uint8_t reference(const Case& c) {
    namespace ref = exact_reference;
    const auto vec = [&](std::size_t i) { return ref::Vec{c.p[i].x, c.p[i].y}; };
    const auto a = vec(0), b = vec(1), p = vec(2), q = vec(3);
    const int order = ref::distance_minus(a, b, p, c.radius);
    return pack(ref::orientation(a, b, p), ref::crossing(a, b, p, q), order > 0 ? 0 : order == 0 ? 1 : 2);
}

constexpr std::size_t kCases = 1'000'000;

template <class Test>
std::vector<std::uint8_t> run(std::size_t threads, Test test) {
    std::vector<std::uint8_t> bytes(kCases);
    std::vector<std::thread> workers;
    for (std::size_t t = 0; t < threads; ++t)
        workers.emplace_back([&bytes, test, t, threads] {
            for (std::size_t i = kCases * t / threads; i < kCases * (t + 1) / threads; ++i)
                bytes[i] = test(make_case(i));
        });
    for (auto& w : workers) w.join();
    return bytes;
}

// FNV-1a, 64 bits.
template <class Bytes>
std::uint64_t digest(const Bytes& bytes) {
    std::uint64_t h = 0xcbf29ce484222325u;
    for (const auto b : bytes) h = (h ^ static_cast<std::uint8_t>(b)) * 0x100000001b3u;
    return h;
}

}  // namespace

TEST_CASE("Exact geometry agrees with rational arithmetic on one million cases", "[exact_geometry]") {
    const auto one = run(1, production);
    const auto sixteen = run(16, production);
    REQUIRE((one == sixteen));

    const auto expected = run(16, reference);
    const auto wrong = std::mismatch(one.begin(), one.end(), expected.begin());
    if (wrong.first != one.end()) {
        const Case c = make_case(static_cast<std::uint64_t>(wrong.first - one.begin()));
        for (const Point p : c.p) UNSCOPED_INFO(p.x << ", " << p.y);
        UNSCOPED_INFO("radius " << c.radius);
        FAIL("case " << wrong.first - one.begin() << ": " << int{*wrong.first} << " is not " << int{*wrong.second});
    }

    // Each result must occur many times. If one does not, the comparison above does not test it.
    std::array<std::size_t, 3> sides{}, distances{};
    std::array<std::size_t, 4> meetings{};
    for (const auto b : expected) {
        ++sides[b & 3];
        ++meetings[(b >> 2) & 3];
        ++distances[b >> 4];
    }
    for (const auto n : sides) CHECK(n > 10'000);
    for (const auto n : meetings) CHECK(n > 10'000);
    for (const auto n : distances) CHECK(n > 10'000);

    // The same bytes on each platform. Change this value only if make_case changes on purpose.
    CHECK(digest(one) == 0x077d628a0292303du);
}

TEST_CASE("Exact orientation at and near a line", "[exact_geometry]") {
    CHECK(orientation({0, 0}, {10, 0}, {5, 1}) == 1);
    CHECK(orientation({0, 0}, {10, 0}, {5, -1}) == -1);
    CHECK(orientation({0, 0}, {10, 0}, {25, 0}) == 0);
    CHECK(orientation({7, 7}, {7, 7}, {1, 2}) == 0);

    // The cross product is 1, but each of its two products is approximately 2^120.
    const std::int64_t n = std::int64_t{1} << 60;
    CHECK(orientation({0, 0}, {n, n - 1}, {n + 1, n}) == 1);
    CHECK(orientation({0, 0}, {n + 1, n}, {n, n - 1}) == -1);
    // The same test in floating point finds a point on the line.
    CHECK(static_cast<double>(n) * static_cast<double>(n) ==
          static_cast<double>(n - 1) * static_cast<double>(n + 1));

    // Each difference is 2^64 - 1.
    CHECK(orientation({kMin, kMin}, {kMax, kMax}, {kMin, kMax}) == 1);
    CHECK(orientation({kMin, kMin}, {kMax, kMax}, {kMax, kMin}) == -1);
    CHECK(orientation({kMin, kMin}, {kMax, kMax}, {0, 0}) == 0);
    CHECK(orientation({kMin, kMin}, {kMax, kMax}, {0, 1}) == 1);
}

TEST_CASE("Exact crossing separates contact, crossing and overlap", "[exact_geometry]") {
    CHECK(crossing({0, 0}, {4, 4}, {0, 4}, {4, 0}) == Crossing::Cross);
    CHECK(crossing({0, 0}, {4, 0}, {2, 0}, {2, 5}) == Crossing::Touch);    // a T junction
    CHECK(crossing({0, 0}, {4, 0}, {4, 0}, {9, 7}) == Crossing::Touch);    // a common end
    CHECK(crossing({0, 0}, {4, 0}, {4, 0}, {9, 0}) == Crossing::Touch);    // in line, a common end
    CHECK(crossing({0, 0}, {4, 0}, {3, 0}, {9, 0}) == Crossing::Overlap);
    CHECK(crossing({0, 0}, {0, 9}, {0, 3}, {0, 4}) == Crossing::Overlap);  // one in the other
    CHECK(crossing({0, 0}, {4, 0}, {5, 0}, {9, 0}) == Crossing::Apart);
    CHECK(crossing({0, 0}, {4, 0}, {0, 1}, {4, 1}) == Crossing::Apart);
    CHECK(crossing({0, 0}, {4, 0}, {2, 1}, {2, 5}) == Crossing::Apart);
    CHECK(crossing({2, 0}, {2, 0}, {0, 0}, {4, 0}) == Crossing::Touch);    // a point on a segment
    CHECK(crossing({2, 1}, {2, 1}, {0, 0}, {4, 0}) == Crossing::Apart);
    CHECK(crossing({5, 0}, {5, 0}, {0, 0}, {4, 0}) == Crossing::Apart);
    CHECK(crossing({2, 1}, {2, 1}, {2, 1}, {2, 1}) == Crossing::Touch);
    CHECK(crossing({2, 1}, {2, 1}, {2, 2}, {2, 2}) == Crossing::Apart);
    CHECK(crossing({kMin, kMin}, {kMax, kMax}, {kMin, kMax}, {kMax, kMin}) == Crossing::Cross);
    CHECK(crossing({kMin, 0}, {kMax, 0}, {0, 0}, {0, kMax}) == Crossing::Touch);
    CHECK(crossing({kMin, 0}, {kMax, 0}, {0, 1}, {0, kMax}) == Crossing::Apart);
}

TEST_CASE("Exact contact changes at one unit", "[exact_geometry]") {
    const Point a{0, 0}, b{30, 40};
    // The nearest point is (15, 20). The distance is 25.
    CHECK(contact(a, b, {-5, 35}, 24) == Contact::Apart);
    CHECK(contact(a, b, {-5, 35}, 25) == Contact::Tangent);
    CHECK(contact(a, b, {-5, 35}, 26) == Contact::Inside);
    // The nearest point is an end. The infinite line is nearer.
    CHECK(contact(a, b, {33, 44}, 4) == Contact::Apart);
    CHECK(contact(a, b, {33, 44}, 5) == Contact::Tangent);
    CHECK(contact(a, b, {-3, -4}, 5) == Contact::Tangent);
    CHECK(contact(a, b, {-3, -4}, 6) == Contact::Inside);
    // The distance is 1/5 of a unit: more than 0 and less than 1.
    CHECK(contact({0, 0}, {3, 4}, {1, 1}, 0) == Contact::Apart);
    CHECK(contact({0, 0}, {3, 4}, {1, 1}, 1) == Contact::Inside);
    CHECK(contact(a, b, {3, 4}, 0) == Contact::Tangent);
    CHECK(contact(a, a, {3, 4}, 5) == Contact::Tangent);
    // Coordinate and radius limits.
    CHECK(contact({kMin, 0}, {kMax, 0}, {0, kMax}, kMax) == Contact::Tangent);
    CHECK(contact({kMin, 0}, {kMax, 0}, {0, kMax}, kMax - 1) == Contact::Apart);
    CHECK(contact({kMin, 0}, {kMax, 0}, {0, kMin}, kMax) == Contact::Apart);
    CHECK(contact({kMin, kMin}, {kMax, kMax}, {kMax, kMin}, kMax) == Contact::Apart);
    CHECK_THROWS_AS(contact(a, b, a, -1), std::invalid_argument);
}

TEST_CASE("Exact results do not depend on the order of the points", "[exact_geometry]") {
    std::size_t wrong = 0;
    for (std::uint64_t i = 0; i < 20'000; ++i) {
        const auto [p, radius] = make_case(i);
        const auto [a, b, c, d] = p;
        const int side = orientation(a, b, c);
        wrong += orientation(b, c, a) != side || orientation(c, a, b) != side || orientation(b, a, c) != -side;
        wrong += contact(a, b, c, radius) != contact(b, a, c, radius);
        const Crossing expected = crossing(a, b, c, d);
        for (const Crossing other : {crossing(b, a, c, d), crossing(a, b, d, c), crossing(b, a, d, c),
                                     crossing(c, d, a, b), crossing(d, c, a, b), crossing(c, d, b, a),
                                     crossing(d, c, b, a)})
            wrong += other != expected;
    }
    CHECK(wrong == 0);
}

namespace {

std::string text(const std::vector<Candidate>& candidates) {
    std::string out;
    for (const auto& c : candidates) {
        out += c.net;
        for (const Point p : c.path) out += ' ' + std::to_string(p.x) + ',' + std::to_string(p.y);
        out += '\n';
    }
    return out;
}

Candidate make_candidate(std::uint64_t index) {
    static constexpr const char* nets[] = {"GND", "/A", "/a", "+3V3", "Z\xc3\xa9ro"};
    Random r{index};
    Candidate c{nets[r.next() % 5], {{0, 0}, {r.within(3), r.within(3)}, {4, 4}}};
    if (index % 50 == 0) c.path[1] = {kMin, kMax};
    return c;
}

}  // namespace

TEST_CASE("Candidates sort by length, net name and points", "[exact_geometry]") {
    const std::vector<Candidate> expected = {
        {"B", {}},                                 // length 0
        {"B", {{0, 0}, {4, 0}}},                   // shorter than each path of net A
        {"A", {{0, 0}, {0, 5}, {5, 5}}},           // four candidates with length 10
        {"A", {{0, 0}, {5, 0}, {5, 5}}},           // the same length and net as its mirror image
        {"B", {{0, 0}, {0, 5}, {5, 5}}},           // the same path as net A
        {"\xc3\xa9", {{0, 0}, {6, 8}}},            // a byte above 127 is after all ASCII bytes
        {"A", {{0, 0}, {11, 0}}},
        {"B", {{kMin, kMin}, {kMax, 0}}},  // from here, the length needs more than 64 bits
        {"A", {{kMin, kMin}, {kMax, kMax}}},
        {"A", {{kMin, kMin}, {kMax, kMax}, {kMin, kMin}}},
    };
    auto order = expected;
    std::reverse(order.begin(), order.end());
    for (int turn = 0; turn < 50; ++turn) {
        auto actual = order;
        kr::exact::order_candidates(actual);
        REQUIRE((actual == expected));
        Random r{static_cast<std::uint64_t>(turn)};
        for (std::size_t i = order.size(); i > 1; --i) std::swap(order[i - 1], order[r.next() % i]);
    }
    std::vector<Candidate> none;
    kr::exact::order_candidates(none);
    CHECK(none.empty());
}

TEST_CASE("Threads and hash tables do not change the candidate order", "[exact_geometry]") {
    constexpr std::uint64_t count = 4000;
    const auto collect = [](std::uint64_t threads) {
        std::vector<Candidate> found;
        std::mutex mutex;
        std::vector<std::thread> workers;
        for (std::uint64_t t = 0; t < threads; ++t)
            workers.emplace_back([&, t] {
                for (std::uint64_t i = t; i < count; i += threads) {
                    auto c = make_candidate(i);
                    const std::lock_guard lock(mutex);
                    found.push_back(std::move(c));  // in the order of arrival
                }
            });
        for (auto& w : workers) w.join();
        kr::exact::order_candidates(found);
        return text(found);
    };
    const std::string one = collect(1);
    CHECK((collect(16) == one));

    for (const std::uint64_t salt : {0u, 1u, 0x5bd1e995u}) {
        const auto hash = [salt](std::uint64_t v) { return static_cast<std::size_t>(Random{v ^ salt}.next()); };
        std::unordered_map<std::uint64_t, Candidate, decltype(hash)> table(16, hash);
        for (std::uint64_t i = 0; i < count; ++i) table.emplace(i, make_candidate(i));
        std::vector<Candidate> found;
        for (const auto& entry : table) found.push_back(entry.second);
        kr::exact::order_candidates(found);
        CHECK((text(found) == one));
    }
    // The same bytes on each platform.
    CHECK(digest(one) == 0x196da1fc4dbae2ccu);
}
