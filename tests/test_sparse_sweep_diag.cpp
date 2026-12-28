// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#include <catch2/catch_approx.hpp>
#include <catch2/catch_test_macros.hpp>

#include "kr/sparse_sweep_diag.hpp"
#include "sparse_lu.hpp"
#include "strict_json.hpp"

#include <algorithm>
#include <future>
#include <limits>
#include <numbers>

namespace {
using kr::SparseSweepDiagnostics;
using kr::SparseSweepSample;
using kr::SpiceCsc;
using kr::SweepAxis;
using kr::detail::JsonValue;
using Values = std::vector<double>;
using Indices = std::vector<std::size_t>;
using Complex = std::complex<double>;

auto parse(const std::string& text) {
    JsonValue value;
    std::string error;
    INFO(text);
    REQUIRE(kr::detail::StrictJsonParser(text).parse(value, error));
    return value.obj_val;
}

Indices indices(const JsonValue& value) {
    Indices result;
    for (const auto& entry : value.arr_val) result.push_back(static_cast<std::size_t>(entry.int_val));
    return result;
}

auto sample(const SpiceCsc<double>& a, const Values& b, bool factor = true) {
    return SparseSweepSample<double>{a.offsets, a.rows, a.values, b, SweepAxis::Step, factor};
}

auto shunts(double h) {
    return SpiceCsc<double>(2, [&](auto add) {
        add(0, 0, 1000+h);
        add(1, 1, 1000+h);
        add(0, 1, -1000);
        add(1, 0, -1000);
    });
}
}  // namespace

TEST_CASE("Sparse sweep distinguishes a lost shunt from rounding", "[sparse_sweep]") {
    const Values b{1, 1}, ohms{.001};
    for (const double h : {1e-3, 1e-5}) {
        const auto a = shunts(h);
        auto s = sample(a, b);
        s.ohms = ohms;
        const auto record = parse(SparseSweepDiagnostics<double>().observe(s));
        CHECK(record.at("condition_inf_unscaled").num_val == Catch::Approx((2000+h)/h).epsilon(1e-7));
        CHECK(record.at("sub_milliohm").int_val == 0);
        CHECK(record.at("matrix_components").obj_val.at("rounded").int_val == 2);
        CHECK(record.at("fp64").obj_val.at("factor").str_val == "ok");
        const auto status = record.at("fp32").obj_val.at("factor").str_val;
        if (h == 1e-5) {
            CHECK(status == "zero_pivot");
            CHECK(record.at("lost_row_sums").int_val == 2);
            CHECK_FALSE(record.contains("refinement"));
        } else {
            CHECK(status == "ok");
            CHECK(record.at("lost_row_sums").int_val == 0);
            CHECK(record.at("refinement").arr_val.size() <= 5);
        }
    }
}

TEST_CASE("Sparse sweep checks a correction against the original milliohm circuit", "[sparse_sweep]") {
    SparseSweepDiagnostics<double> diag;
    kr::SpiceSparseLU<double> lu;
    const Values b{0, 0, 1};
    const Indices sources{2};
    for (const double r : {.001, .0001, .0002}) {
        const double g = 1/r;
        const Values resistance{r};
        const SpiceCsc<double> a(3, [&](auto add) {
            add(0, 0, g); add(0, 1, -g); add(1, 0, -g); add(1, 1, g+.001);
            add(0, 2, 1); add(2, 0, 1);
        });
        const auto x = lu.solve(a, b, 0, {2});
        auto s = sample(a, b);
        s.axis = SweepAxis::Component;
        s.ideal_sources = sources;
        s.ohms = resistance;
        s.solution = x;
        const auto record = parse(diag.observe(s));
        CHECK(record.at("residual_component_inf").num_val < 1e-10);
        CHECK(indices(record.at("ideal_sources")) == sources);
        CHECK(indices(record.at("zero_diagonal")) == sources);
        CHECK(record.at("sub_milliohm").int_val == (r < .001 ? 1 : 0));
        CHECK(record.at("min_ohms").num_val == r);
        const auto& steps = record.at("refinement").arr_val;
        REQUIRE(steps.size() >= 2);
        CHECK(steps[0].obj_val.at("error_inf").num_val == Catch::Approx(2.34e-5).epsilon(.01));
        CHECK(steps[1].obj_val.at("error_inf").num_val < 1e-10);
        CHECK(steps[1].obj_val.at("residual_inf").num_val < 1e-10);
        if (r != .001) {
            const auto& delta = record.at("previous").obj_val;
            CHECK(delta.at("coefficients").int_val == 4);
            CHECK(delta.at("rows").int_val == 2);
            CHECK(delta.at("columns").int_val == 2);
            CHECK(delta.at("response_bytes").int_val == 48);
            CHECK(delta.at("repeated_set").bool_val == (r == .0002));
        }
    }
    CHECK(lu.stats().factorizations == 3);
    const auto hist = parse(diag.distribution()).at("component").obj_val.at("factor").obj_val;
    CHECK(hist.at("repeats").int_val == 1);
    CHECK(hist.at("changed_rows").obj_val.at("2").int_val == 2);
}

TEST_CASE("Sparse sweep separates RHS, final short step, structure and variable order", "[sparse_sweep]") {
    SparseSweepDiagnostics<double> diag;
    auto rc = [](double dt, bool upper) {
        return SpiceCsc<double>(2, [&](auto add) {
            add(0, 0, 1); add(1, 1, 1+1e-12/dt);
            add(upper ? 0 : 1, upper ? 1 : 0, -1);
        });
    };
    const Values before{0, 1}, after{1, 1};
    const auto a = rc(1e-9, true), short_step = rc(.5e-9, true), moved = rc(.5e-9, false);
    CHECK(parse(diag.observe(sample(a, before))).at("previous").kind == JsonValue::Kind::Null);
    const auto rhs = parse(diag.observe(sample(a, after, false))).at("factor").obj_val;
    CHECK(rhs.at("rhs").int_val == 1);
    CHECK(rhs.at("rows").int_val == 0);
    const auto step = parse(diag.observe(sample(short_step, after)));
    CHECK(step.at("previous").obj_val.at("rhs").int_val == 0);
    CHECK(step.at("factor").obj_val.at("rhs").int_val == 1);
    CHECK(step.at("previous").obj_val.at("coefficients").int_val == 1);
    const auto change = parse(diag.observe(sample(moved, after, false))).at("previous").obj_val;
    CHECK(change.at("added").int_val == 1);
    CHECK(change.at("removed").int_val == 1);
    CHECK(change.at("coefficients").int_val == 0);
    CHECK(change.at("rows").int_val == 2);
    const auto back = parse(diag.observe(sample(short_step, after, false)));
    CHECK(back.at("previous").obj_val.at("rows").int_val == 2);
    CHECK(back.at("factor").obj_val.at("rows").int_val == 0);
    auto s = sample(short_step, after);
    const Indices order{1, 0}, identity{0, 1};
    s.order = identity;
    CHECK_FALSE(parse(diag.observe(s)).at("previous").obj_val.at("order_changed").bool_val);
    s.order = order;
    CHECK(parse(diag.observe(s)).at("previous").obj_val.at("order_changed").bool_val);
    s.transpose = true;
    const auto direction = parse(diag.observe(s)).at("previous").obj_val;
    CHECK(direction.at("transpose_changed").bool_val);
    CHECK_FALSE(direction.at("order_changed").bool_val);
    const auto hist = parse(diag.distribution()).at("step").obj_val.at("previous").obj_val;
    CHECK(hist.at("reordered").int_val == 1);
    CHECK(hist.at("structure").int_val == 2);
    CHECK(hist.at("changed_columns").obj_val.at("2").int_val == 2);
    CHECK(hist.at("changed_rhs").obj_val.at("1").int_val == 1);
}

TEST_CASE("Sparse sweep bounds the exact set history and distinguishes equal set sizes", "[sparse_sweep]") {
    SparseSweepDiagnostics<double> diag;
    SpiceCsc<double> a(9, [](auto add) {
        for (std::size_t i = 0; i < 9; ++i) add(i, i, 1);
    });
    const Values b(9, 1);
    diag.observe(sample(a, b));
    for (auto& value : a.values) {
        value = 2;
        CHECK_FALSE(parse(diag.observe(sample(a, b))).at("previous").obj_val.at("repeated_set").bool_val);
    }
    a.values[0] = 3;
    CHECK_FALSE(parse(diag.observe(sample(a, b))).at("previous").obj_val.at("repeated_set").bool_val);
    a.values[1] = 4;
    CHECK_FALSE(parse(diag.observe(sample(a, b))).at("previous").obj_val.at("repeated_set").bool_val);
    a.values[0] = 5;
    CHECK(parse(diag.observe(sample(a, b))).at("previous").obj_val.at("repeated_set").bool_val);
}

TEST_CASE("Sparse sweep stops a failed trial without a nonfinite JSON number", "[sparse_sweep]") {
    const Values b{1, 1};
    const SpiceCsc<double> overflow(2, [](auto add) {
        add(0, 0, 1); add(1, 0, -1); add(0, 1, 3e38); add(1, 1, 3e38);
    });
    const auto report = parse(SparseSweepDiagnostics<double>().observe(sample(overflow, b)));
    CHECK(report.at("fp32").obj_val.at("factor").str_val == "overflow");
    CHECK(report.at("fp64").obj_val.at("factor").str_val == "ok");
    const Values one{1}, zero{0};
    const SpiceCsc<double> tiny(1, [](auto add) { add(0, 0, 1e-40); });
    CHECK(parse(SparseSweepDiagnostics<double>().observe(sample(tiny, one))).at("stop").str_val == "out_of_range");
    const SpiceCsc<double> subnormal(1, [](auto add) { add(0, 0, std::numeric_limits<double>::denorm_min()); });
    const auto condition = parse(SparseSweepDiagnostics<double>().observe(sample(subnormal, zero)));
    CHECK(condition.at("condition_inf_unscaled").kind == JsonValue::Kind::Null);
}

TEST_CASE("Sparse sweep reports null for overflow in a computed FP64 residual", "[sparse_sweep]") {
    const SpiceCsc<double> large(1, [](auto add) { add(0, 0, 1e200); });
    const Values one{1}, supplied{1e200};
    auto s = sample(large, one);
    s.solution = supplied;
    const auto product = parse(SparseSweepDiagnostics<double>().observe(s));
    CHECK(product.at("residual_component_inf").kind == JsonValue::Kind::Null);
    CHECK(product.at("reference_residual_inf").kind == JsonValue::Kind::Number);

    // Elimination cancels the last coefficient in row 1. Direct evaluation
    // of that row overflows at b[1] - x[0] before it can add x[2].
    const SpiceCsc<double> cancellation(3, [](auto add) {
        add(0, 0, 1); add(0, 2, -1);
        add(1, 0, 1); add(1, 1, 1); add(1, 2, -1);
        add(2, 2, 1);
    });
    const Values b{0, -1e308, 1e308};
    const auto report = parse(SparseSweepDiagnostics<double>().observe(sample(cancellation, b)));
    CHECK(report.at("fp64").obj_val.at("factor").str_val == "ok");
    CHECK(report.at("reference_residual_inf").kind == JsonValue::Kind::Null);
    CHECK(report.at("condition_inf_unscaled").num_val == 6);
}

TEST_CASE("Sparse sweep stops when a correction exceeds the FP32 range", "[sparse_sweep]") {
    // The two right sides round to the same float. Only the correction
    // sees their difference, which gives a second unknown above FLT_MAX.
    const SpiceCsc<double> a(2, [](auto add) {
        add(0, 0, 1); add(1, 0, 1); add(1, 1, 1e-35);
    });
    const Values b{1e20, 1e20 + 1e10};
    const auto report = parse(SparseSweepDiagnostics<double>().observe(sample(a, b)));
    CHECK(report.at("stop").str_val == "out_of_range");
    const auto& steps = report.at("refinement").arr_val;
    REQUIRE(steps.size() == 1);
    CHECK(steps.front().obj_val.at("error_inf").num_val > 1e44);
    CHECK(steps.front().obj_val.at("residual_inf").num_val > 0);
}

TEST_CASE("Sparse sweep separates structural and numerical singularities from source zeros", "[sparse_sweep]") {
    const Values b{0, 1};
    const SpiceCsc<double> ideal(2, [](auto add) { add(0, 1, 1); add(1, 0, 1); });
    const auto source = parse(SparseSweepDiagnostics<double>().observe(sample(ideal, b)));
    CHECK(indices(source.at("zero_diagonal")) == Indices{0, 1});
    CHECK(source.at("btf").obj_val.at("structural_rank").int_val == 2);
    CHECK(source.at("condition_inf_unscaled").num_val == 1);
    CHECK(source.at("fp64").obj_val.at("factor").str_val == "ok");
    CHECK(source.at("stop").str_val == "zero_residual");
    const SpiceCsc<double> deficient(2, [](auto add) { add(0, 0, 1); add(0, 1, 2); });
    for (const auto& a : {deficient, shunts(0)}) {
        const auto record = parse(SparseSweepDiagnostics<double>().observe(sample(a, b)));
        CHECK(record.at("btf").obj_val.at("structural_rank").int_val == (a.rows.size() == 2 ? 1 : 2));
        CHECK(record.at("fp64").obj_val.at("factor").str_val == "zero_pivot");
        CHECK_FALSE(record.contains("condition_inf_unscaled"));
    }
}

TEST_CASE("Sparse sweep preserves coupling after a maximum transversal", "[sparse_sweep]") {
    // Column 1 forces column 0 to give up its first row. The leading
    // two-by-two block also depends on the last singleton.
    const SpiceCsc<double> a(4, [](auto add) {
        add(0, 0, 1); add(1, 0, 1); add(0, 1, 1);
        add(2, 2, 3); add(2, 3, 1); add(3, 2, 1); add(3, 3, 2);
        add(3, 1, 2);
    });
    const Values b{3, 1, 4, 7}, x{1, 2, 1, 1};
    auto s = sample(a, b);
    s.solution = x;
    const auto record = parse(SparseSweepDiagnostics<double>().observe(s));
    const auto& block = record.at("btf").obj_val;
    CHECK(block.at("structural_rank").int_val == 4);
    CHECK(indices(block.at("sizes")) == Indices{2, 1, 1});
    CHECK(indices(block.at("columns")) == Indices{2, 3, 1, 0});
    CHECK(indices(block.at("rows")) == Indices{3, 2, 0, 1});
    CHECK(block.at("coupling_entries").int_val == 2);
    CHECK(record.at("residual_component_inf").num_val == 0);
    const Values wrong{1, 2, 1, 0};
    s.solution = wrong;
    CHECK(parse(SparseSweepDiagnostics<double>().observe(s)).at("residual_component_inf").num_val == 2);
}

TEST_CASE("Sparse sweep retains extreme finite components and rejects corrupt samples", "[sparse_sweep]") {
    const SpiceCsc<double> a(1, [](auto add) { add(0, 0, 1); });
    SparseSweepDiagnostics<double> diag;
    for (double value : {1e-200, 1e200, -0.0}) {
        const Values b{value};
        const auto text = diag.observe(sample(a, b));
        CHECK(text.find(":-0") == std::string::npos);
        const auto record = parse(text);
        CHECK(record.at("rhs_component_inf").num_val == std::abs(value));
        const auto& components = record.at("rhs_components").obj_val;
        CHECK(components.at("to_zero").int_val == (value == 1e-200 ? 1 : 0));
        CHECK(components.at("out_of_range").int_val == (value == 1e200 ? 1 : 0));
        if (value == 1e-200) CHECK(record.at("stop").str_val == "stalled");
    }
    const Values zero{0}, bad{std::numeric_limits<double>::quiet_NaN()}, huge{std::numeric_limits<double>::infinity()};
    const Indices outside{1}, broken{0, 2}, duplicate{1, 1};
    const auto original = diag.distribution();
    CHECK_THROWS_AS(diag.observe(sample(a, bad)), std::invalid_argument);
    auto s = sample(a, zero);
    s.values = huge;
    CHECK_THROWS_AS(diag.observe(s), std::invalid_argument);
    s = sample(a, zero);
    s.solution = bad;
    CHECK_THROWS_AS(diag.observe(s), std::invalid_argument);
    s = sample(a, zero);
    s.ohms = zero;
    CHECK_THROWS_AS(diag.observe(s), std::invalid_argument);
    s = sample(a, zero);
    s.ideal_sources = outside;
    CHECK_THROWS_AS(diag.observe(s), std::invalid_argument);
    s = sample(a, zero);
    s.offsets = broken;
    CHECK_THROWS_AS(diag.observe(s), std::invalid_argument);
    s = sample(a, zero);
    s.rows = outside;
    CHECK_THROWS_AS(diag.observe(s), std::invalid_argument);
    const auto two = shunts(.001);
    const Values pair{1, 1};
    auto invalid = sample(two, pair);
    invalid.order = duplicate;
    CHECK_THROWS_AS(diag.observe(invalid), std::invalid_argument);
    const Indices offsets{0, 5, 4};
    invalid = sample(two, pair);
    invalid.offsets = offsets;
    CHECK_THROWS_AS(diag.observe(invalid), std::invalid_argument);
    CHECK(diag.distribution() == original);
}

TEST_CASE("Sparse sweep uses the ordinary complex transpose and both FP64 components", "[sparse_sweep]") {
    SpiceCsc<Complex> a(2, [](auto add) {
        add(0, 1, Complex(1, 2)); add(1, 0, Complex(2, -1)); add(1, 1, 3);
    });
    const std::vector<Complex> x{{1, 1}, {2, 0}}, b{{4, -2}, {5, 3}};
    SparseSweepDiagnostics<Complex> diag;
    SparseSweepSample<Complex> s{a.offsets, a.rows, a.values, b, SweepAxis::Frequency, true, {}, {}, {}, x, true};
    CHECK(parse(diag.observe(s)).at("residual_component_inf").num_val == 0);
    a.values[1] += Complex(0, .5);
    a.values[2] += 1;
    const auto diff = parse(diag.observe(s)).at("previous").obj_val;
    CHECK(diff.at("response_bytes").int_val == 32);
    CHECK(diff.at("rows").int_val == 1);
    CHECK(diff.at("columns").int_val == 2);
}

TEST_CASE("Sparse sweep records agree on independent workers for the 4096 section AC ladder", "[sparse_sweep]") {
    auto ladder = [] {
        constexpr std::size_t n = 4099;
        SparseSweepDiagnostics<Complex> diag;
        kr::SpiceSparseLU<Complex> lu;
        std::vector<Complex> b(n);
        b[2] = 1;
        std::vector<std::string> records;
        for (double f : {1., 15.5, 30.}) {
            const SpiceCsc<Complex> a(n, [&](auto add) {
                add(0, 0, 1); add(1, 2, 1); add(2, 1, 1); add(2, 0, -1);
                for (std::size_t i = 3; i < n; ++i) {
                    const auto j = i == 3 ? 1 : i-1;
                    add(j, j, .001); add(j, i, -.001); add(i, j, -.001); add(i, i, .001);
                    const Complex y(0, 2*std::numbers::pi*f*1e-12);
                    add(i, i, y); add(i, 0, -y);
                }
            });
            const auto x = lu.solve(a, b, records.size(), {2});
            records.push_back(diag.observe({a.offsets, a.rows, a.values, b, SweepAxis::Frequency, true,
                                            {}, {}, {}, x}));
        }
        return records;
    };
    const auto baseline = ladder();
    auto worker = std::async(std::launch::async, ladder);
    CHECK(ladder() == baseline);
    CHECK(worker.get() == baseline);
    const auto record = parse(baseline.back());
    CHECK_FALSE(record.contains("btf"));
    CHECK(record.at("residual_component_inf").num_val < 1e-15);
    const auto& change = record.at("factor").obj_val;
    CHECK(change.at("rows").int_val == 4096);
    CHECK(change.at("columns").int_val == 4097);
    CHECK(change.at("coefficients").int_val == 8192);
    CHECK(change.at("response_bytes").int_val == 268632064);
    CHECK(change.at("repeated_set").bool_val);
}
