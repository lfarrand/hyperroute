// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#include <catch2/catch_test_macros.hpp>
#include <catch2/matchers/catch_matchers_string.hpp>

#include "sparse_lu_accelerate.hpp"

#include <algorithm>
#include <bit>
#include <cstdint>
#include <iomanip>
#include <iostream>
#include <limits>
#include <new>
#include <numbers>
#include <sstream>

#ifdef KR_TEST_SPICE_ACCELERATE
#include <Availability.h>
#include <cstdlib>
#include <sys/resource.h>
#endif

namespace {
using namespace kr;
using Complex = std::complex<double>;
using Step = SpiceLUStep<double>;
using Status = AccelerateStatus;
using Order = AccelerateOrder;
using Scaling = AccelerateScaling;
using Support = AccelerateSupport;

template<class T>
void check_result(const SpiceLUComparison<T>& result, bool available, [[maybe_unused]] AccelerateOptions options = {}) {
    REQUIRE(result.status == (available ? Status::accepted : Status::unavailable));
    REQUIRE(result.trial.size() == (available ? result.solution.size() : 0));
    CHECK(result.stats.worst <= 1);
    CHECK((result.stats.factor_bytes > 0) == available);
#ifdef KR_TEST_SPICE_ACCELERATE
    if (!available || !std::getenv("KR_ACCELERATE_REPORT")) return;
    const auto& s = result.stats;
    rusage usage{};
    REQUIRE(getrusage(RUSAGE_SELF, &usage) == 0);
    const char* orders[] = {"automatic", "AMD", "METIS", "MT-METIS"};
    const char* scalings[] = {"standard", "Hungarian", "Hungarian+order"};
    std::ostringstream log;
    log << std::setprecision(17) << "LU stats sdk=" << __MAC_OS_X_VERSION_MAX_ALLOWED << " pivot=TPP"
        << " order=" << orders[static_cast<unsigned>(options.order)]
        << " scaling=" << scalings[static_cast<unsigned>(options.scaling)]
        << " peak_rss_bytes=" << usage.ru_maxrss << " factor_bytes=" << s.factor_bytes
        << " workspace_bytes=" << s.workspace_bytes << " fill=unavailable"
        << " symbolic_s=" << s.symbolic_seconds << " numeric_s=" << s.numeric_seconds
        << " combined_s=" << s.combined_seconds << " solve_s=" << s.solve_seconds
        << " residual=" << s.worst << " analyses=" << s.analyses << " factors=" << s.factorizations
        << " solves=" << s.solves;
    for (const auto* values : {&result.solution, &result.trial}) {
        log << "\nLU trial";
        for (const auto& value : *values) {
            log << ' ' << std::bit_cast<std::uint64_t>(std::real(value))
                << ' ' << std::bit_cast<std::uint64_t>(std::imag(value));
        }
    }
    std::cout << log.str() << '\n';
#endif
}
}  // namespace

TEST_CASE("Sparse Schur solves each port before the dense update", "[sparse_lu_accelerate][apple_wave]") {
    const SpiceCsc<double> a(3, [](auto add) {
        add(0, 0, 2);
        add(0, 1, 1);
        add(1, 1, 4);
        add(2, 2, 8);
    });
    // A X = B. The rows of X are (1, 2), (3, 4) and (5, 6).
    const std::vector<double> b{5, 8, 12, 16, 40, 48}, c{1, 2, 3, 0, -1, 1}, d{23, 27, 0, 7};
    CHECK(spice_schur(a, 2, b, c, d) == std::vector<double>{1, -1, -2, 5});
    CHECK_THROWS_AS(spice_schur(a, 0, {}, {}, {}), std::invalid_argument);
    CHECK_THROWS_AS(spice_schur(a, 2, {}, c, d), std::invalid_argument);
    CHECK_THROWS_AS(spice_schur(a, 2, b, {}, d), std::invalid_argument);
    CHECK_THROWS_AS(spice_schur(a, 2, b, c, {}), std::invalid_argument);
    const SpiceCsc<double> singular(3, [](auto) {});
    CHECK_THROWS_AS(spice_schur(singular, 2, b, c, d), std::runtime_error);
}

TEST_CASE("Accelerate requires both a compatible SDK and runtime", "[sparse_lu_accelerate][lu_parity]") {
    auto expected = Support::unavailable;
#if defined(KR_TEST_SPICE_ACCELERATE) && __MAC_OS_X_VERSION_MAX_ALLOWED >= 150500
    if (__builtin_available(macOS 15.5, *)) expected = Support::lu;
#if __MAC_OS_X_VERSION_MAX_ALLOWED >= 260000
    if (__builtin_available(macOS 26.0, *)) expected = Support::lu26;
#endif
#endif
    CHECK(spice_accelerate_support() == expected);
}

TEST_CASE("Accelerate rejects the whole trial and returns the portable analysis", "[sparse_lu_accelerate]") {
    const SpiceCsc<double> a(2, [](auto add) { add(0, 0, 1); add(1, 1, 1); });
    const Step steps[]{{a, {1, 2, 3, 4}}, {a, {5, 6}, 1, {0}, true}};
    auto check = [&](detail::AccelerateTrial<double> run, Status expected,
                     Support support = Support::lu, AccelerateOptions options = {}) {
        const auto result = detail::check_spice_accelerate<double>(steps, options, support, run);
        CHECK(result.status == expected);
        CHECK(result.solution == std::vector<double>{1, 2, 3, 4, 5, 6});
        if (expected == Status::accepted) CHECK(result.trial == result.solution);
        else CHECK(result.trial.empty());
    };
    const detail::AccelerateTrial<double> identity = [](auto input, auto, auto& out, auto&) {
        for (const auto& step : input) out.insert(out.end(), step.rhs.begin(), step.rhs.end());
    };
    check(identity, Status::accepted);
    check(identity, Status::unavailable, Support::unavailable);
    check(nullptr, Status::unavailable);
    check(identity, Status::unavailable, Support::lu, {Order::mt_metis});
    check(identity, Status::unavailable, Support::lu, {Order::automatic, Scaling::hungarian});
    check(identity, Status::accepted, Support::lu26, {Order::mt_metis, Scaling::hungarian_and_order});
    check([](auto, auto, auto&, auto&) { throw std::bad_alloc(); }, Status::allocation);
    check([](auto, auto, auto& out, auto&) { out = {1, 2}; throw Status::factor; }, Status::factor);
    check([](auto, auto, auto& out, auto&) { out = {1, 2, 3, 4}; }, Status::solve);
    check([](auto, auto, auto& out, auto&) { out = {1, 2, 3, 4, 5, 6, 7}; }, Status::solve);
    check([](auto, auto, auto& out, auto&) { out = {1, 2, 3, 5, 5, 6}; }, Status::residual);
    check([](auto, auto, auto& out, auto&) {
        out = {1, 2, 3, 4, 5, std::numeric_limits<double>::infinity()};
    }, Status::nonfinite);
    const Step invalid[]{{a, {1, 2, 3}}};
    CHECK_THROWS_AS(compare_spice_accelerate<double>(invalid), std::invalid_argument);
}

TEST_CASE("Accelerate rejects missing offsets and invalid row counts before a solve", "[sparse_lu_accelerate]") {
    SpiceCsc<double> a(1, [](auto) {});
    Step steps[]{{a, {1}}};
    a.offsets.clear();
    CHECK_THROWS_AS(compare_spice_accelerate<double>(steps), std::invalid_argument);
    a.offsets.push_back(0);
    CHECK_THROWS_AS(compare_spice_accelerate<double>(steps), std::invalid_argument);
    // Keep the right side conformable so only the row limit can reject it.
    a.offsets.resize(SpiceCsc<double>::max_rows+2);
    steps[0].rhs.resize(SpiceCsc<double>::max_rows+1);
    CHECK_THROWS_AS(compare_spice_accelerate<double>(steps), std::invalid_argument);
}

TEST_CASE("A small residual cannot hide a large Accelerate waveform error", "[sparse_lu_accelerate]") {
    const SpiceCsc<double> a(1, [](auto add) { add(0, 0, 1e-16); });
    const Step steps[]{{a, {1e-16}}};
    const auto result = detail::check_spice_accelerate<double>(steps, {}, Support::lu,
        [](auto, auto, auto& out, auto&) { out = {2}; });
    CHECK(result.status == Status::mismatch);
    CHECK(result.trial.empty());
    CHECK(result.solution == std::vector<double>{1});
}

TEST_CASE("Accelerate cannot mask a singular sample in the portable analysis", "[sparse_lu_accelerate][lu_parity]") {
    const SpiceCsc<double> a(1, [](auto add) { add(0, 0, 1); });
    const SpiceCsc<double> empty(1, [](auto) {});
    const Step steps[]{{a, {2}}, {empty, {1}, 7}};
    CHECK_THROWS_WITH(compare_spice_accelerate<double>(steps), "Singular SPICE matrix at sample 7, row 0");
    // Both columns are populated. The second pivot fails inside the framework.
    const SpiceCsc<double> singular(2, [](auto add) {
        add(0, 0, 1); add(1, 0, 1); add(0, 1, 1); add(1, 1, 1);
    });
    const Step pivot[]{{a, {2}}, {singular, {1, 1}, 8}};
    CHECK_THROWS_WITH(compare_spice_accelerate<double>(pivot), "Singular SPICE matrix at sample 8, row 1");
}

TEST_CASE("Accelerate applies the voltage tolerance only to voltage rows", "[sparse_lu_accelerate]") {
    const SpiceCsc<double> a(1, [](auto add) { add(0, 0, 1); });
    Step steps[]{{a, {0}, 0, {0}}};
    auto trial = [&] {
        return detail::check_spice_accelerate<double>(steps, {}, Support::lu,
            [](auto, auto, auto& out, auto&) { out = {5e-10}; });
    };
    const auto voltage = trial();
    CHECK(voltage.status == Status::accepted);
    CHECK(voltage.stats.worst > .49);
    CHECK(voltage.solution == std::vector<double>{0});
    steps[0].voltage_rows.clear();
    const auto current = trial();
    CHECK(current.status == Status::residual);
    CHECK(current.trial.empty());
    CHECK(current.solution == voltage.solution);
}

TEST_CASE("Accelerate checks low resistance circuits and changed patterns", "[sparse_lu_accelerate][lu_parity]") {
    auto rc = [](double g) {
        return SpiceCsc<double>(3, [g](auto add) {
            add(0, 0, g);
            add(0, 1, -g);
            add(1, 0, -g);
            add(1, 1, g+.001);
            add(0, 2, 1);
            add(2, 0, 1);
        });
    };
    const auto a = rc(1000), b = rc(10000);
    const SpiceCsc<double> c(3, [](auto add) {
        add(0, 0, 1); add(0, 1, 1); add(0, 2, 1);
        add(1, 1, 1); add(1, 2, 1); add(2, 2, 1);
    });
    const Step steps[]{{a, {0, 0, 1}, 0, {2}}, {a, {0, 0, 2}, 1, {2}},
                       {b, {0, 0, 1}, 2, {2}}, {c, {6, 5, 3}, 3}};
    const auto support = spice_accelerate_support();
    for (auto order : {Order::automatic, Order::amd, Order::metis, Order::mt_metis}) {
        for (auto scaling : {Scaling::standard, Scaling::hungarian, Scaling::hungarian_and_order}) {
            CAPTURE(order, scaling);
            const auto result = compare_spice_accelerate<double>(steps, {order, scaling});
            const bool available = support == Support::lu26 ||
                (support == Support::lu && order != Order::mt_metis && scaling == Scaling::standard);
            check_result(result, available, {order, scaling});
            REQUIRE(result.solution.size() == 12);
            CHECK(std::abs(result.solution[2]+1./1000.001) < 5e-12);
            CHECK(std::abs(result.solution[8]+10./10000.001) < 5e-12);
            CHECK(result.solution[9] == 1);
            if (available) {
                CHECK(result.stats.solves == 4);
                CHECK(result.stats.factorizations == 3);
                CHECK(result.stats.analyses == (scaling == Scaling::hungarian_and_order ? 3 : 2));
            }
        }
    }
}

TEST_CASE("Accelerate checks complex batches and ordinary transpose columns", "[sparse_lu_accelerate][lu_parity]") {
    auto matrix = [](double d) {
        return SpiceCsc<Complex>(2, [d](auto add) {
            add(0, 1, Complex(1, 2));
            add(1, 0, Complex(2, -1));
            add(1, 1, d);
        });
    };
    const auto a = matrix(3), b = matrix(4);
    const std::vector<Complex> rhs{{2, 4}, {9, 1}, {1, 2}, {3, 0}};
    const std::vector<Complex> noise{{4, -2}, {5, 3}, {2, -1}, {3, 0}};
    const SpiceLUStep<Complex> steps[]{{a, rhs}, {a, noise, 1, {}, true}, {b, rhs, 2}};
    // Independent elimination for [0 u; v d]. A transpose swaps u and v.
    const auto direct = detail::check_spice_accelerate<Complex>(steps, {}, Support::lu,
        [](auto input, auto, auto& out, auto&) {
            for (const auto& step : input) {
                const auto& values = step.matrix.values;
                const auto u = values[step.transpose ? 0 : 1], v = values[step.transpose ? 1 : 0];
                for (std::size_t i = 0; i < step.rhs.size(); i += 2) {
                    const auto y = step.rhs[i]/u;
                    out.push_back((step.rhs[i+1]-values[2]*y)/v);
                    out.push_back(y);
                }
            }
        });
    REQUIRE(direct.status == Status::accepted);
    auto corrupt = noise;
    corrupt[3] += Complex(0, 1);
    const SpiceLUStep<Complex> bad[]{{a, corrupt, 1, {}, true}};
    const auto rejected = detail::check_spice_accelerate<Complex>(bad, {}, Support::lu,
        [](auto, auto, auto& out, auto&) { out = {{1, 1}, {2, 0}, {0, 0}, {1, 0}}; });
    CHECK(rejected.status == Status::residual);
    CHECK(rejected.trial.empty());
    SpiceSparseLU<Complex> portable;
    auto reference = portable.solve(a, {corrupt[0], corrupt[1]}, 1, {}, true);
    const auto second = portable.solve(a, {corrupt[2], corrupt[3]}, 1, {}, true);
    reference.insert(reference.end(), second.begin(), second.end());
    CHECK(rejected.solution == reference);
    const auto result = compare_spice_accelerate<Complex>(steps);
    const bool available = spice_accelerate_support() != Support::unavailable;
    check_result(result, available);
    const std::vector<Complex> expected{{1, 1}, {2, 0}, {0, 0}, {1, 0}};
    REQUIRE(result.solution.size() == 12);
    CHECK(std::equal(expected.begin(), expected.end(), result.solution.begin()));
    CHECK(std::equal(expected.begin(), expected.end(), result.solution.begin()+4));
    if (available) {
        CHECK(result.stats.analyses == 1);
        CHECK(result.stats.factorizations == 2);
        CHECK(result.stats.solves == 6);
    }
    for (std::size_t i = 0; i < 8; i += 2) {
        const auto& input = i < 4 ? rhs : noise;
        const SpiceLUStep<Complex> single[]{{a, {input[i%4], input[i%4+1]}, 0, {}, i >= 4}};
        const auto separate = compare_spice_accelerate<Complex>(single);
        check_result(separate, available);
        for (std::size_t j = 0; j < 2; ++j) {
            CHECK(separate.solution[j] == result.solution[i+j]);
            if (available) CHECK(std::abs(separate.trial[j]-result.trial[i+j]) < 1e-12);
        }
    }
}

TEST_CASE("Accelerate checks a 4096 section RC ladder", "[sparse_lu_accelerate][lu_parity]") {
    constexpr std::size_t count = 4096;
    const Complex y(0, 2*std::numbers::pi*30e-12);
    // Eliminate the known 1 V input. Each section has a 1 kOhm series
    // resistor and a 1 pF shunt capacitor. The far end is open.
    const SpiceCsc<Complex> ladder(count, [&](auto add) {
        for (std::size_t i = 0; i < count; ++i) {
            add(i, i, (i+1 == count ? .001 : .002)+y);
            if (i) {
                add(i-1, i, -.001);
                add(i, i-1, -.001);
            }
        }
    });
    std::vector<Complex> rhs(count);
    rhs[0] = .001;
    const SpiceLUStep<Complex> steps[]{{ladder, rhs}};
    const auto result = compare_spice_accelerate<Complex>(steps);
    check_result(result, spice_accelerate_support() != Support::unavailable);
    Complex voltage = 1, current = 0;
    for (std::size_t i = 0; i < count; ++i) {
        current += y*voltage;
        voltage += 1000.*current;
    }
    REQUIRE(result.solution.size() == count);
    CHECK(std::abs(result.solution.back()-1./voltage) < 1e-8);
}
