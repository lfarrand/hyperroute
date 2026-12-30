// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#include "kr/portable_from_chars.hpp"

#include <catch2/catch_test_macros.hpp>

#include <array>
#include <bit>
#include <cerrno>
#include <cfenv>
#include <clocale>
#include <cmath>
#include <cstdint>
#include <limits>
#include <random>
#include <string>
#include <string_view>
#include <type_traits>

namespace {

using Format = std::chars_format;
using Error = std::errc;
using namespace std::string_view_literals;

template<class T>
auto bits(T v) {
    return std::bit_cast<std::conditional_t<sizeof(T) == 4, std::uint32_t, std::uint64_t>>(v);
}

template<class T>
auto read(std::string_view s, T& result, Format fmt = Format::general) {
    const auto* a = s.data();
    const auto* b = s.empty() ? a : a + s.size();
    if constexpr (std::is_same_v<T, float>) {
        return fmt == Format::general ? kr::from_chars_float(a, b, result) : kr::from_chars_float(a, b, result, fmt);
    } else {
        return fmt == Format::general ? kr::from_chars_double(a, b, result) : kr::from_chars_double(a, b, result, fmt);
    }
}

template<class T>
void check(std::string_view s, std::size_t consumed, T expected, Error ec = {}, Format fmt = Format::general) {
    CAPTURE(s, sizeof(T), consumed);
    T v = -T{123.5};
    const auto r = read(s, v, fmt);
    REQUIRE(r.ptr == (consumed ? s.data() + consumed : s.data()));
    REQUIRE(r.ec == ec);
    REQUIRE(bits(v) == bits(ec == Error{} ? expected : -T{123.5}));
}

template<class T>
void grammar() {
    for (auto s : {"", " ", " 1", "\t2", "\v3", "\f4", "\n5", "\r6", "+1", "+inf", "-+1", "-", ".", "-.",
                   "e1", ".e3", "--1", "in", "nax", "N", "na", ",25"})
        check<T>(s, 0, 0, Error::invalid_argument);
    check<T>({}, 0, 0, Error::invalid_argument);
    check<T>("0x1.2p4", 1, 0);
    check<T>("-0XAp-2", 2, -T{0});
    check<T>("1.0", 0, 0, Error::invalid_argument, Format::hex);
    check<T>("-.125E+2;", 8, -12.5);
    check<T>("1.e-", 2, 1);
    check<T>("1e+2", 1, 1, {}, Format::fixed);
    check<T>("-7636763831018152878.14555500784366180435e148!", 41,
             T(-7636763831018152878.14555500784366180435L), {}, Format::fixed);
    check<T>("1e+2", 4, 100, {}, Format::scientific);
    check<T>("1e+", 0, 0, Error::invalid_argument, Format::scientific);
    check<T>("1.2.3", 3, T(1.2));
    check<T>("1\0.25"sv, 1, 1);
    check<T>("-000e99999999999999999999999", 28, -T{0});
    check<T>("123e9999?", 8, 0, Error::result_out_of_range);
    check<T>("-5e-9999!", 8, 0, Error::result_out_of_range);
    check<T>("InFiNiTy!", 8, std::numeric_limits<T>::infinity());
    check<T>("-infinit", 4, -std::numeric_limits<T>::infinity());
    const T nan = std::numeric_limits<T>::quiet_NaN();
    check<T>("-NaN(foo_123)", 13, -nan);
    check<T>("nan()", 5, nan);
    check<T>("NaN(bad-payload)", 3, nan);
    check<T>("nan(unclosed", 3, nan);
    check<T>("nan!", 3, nan);
    const std::array<char, 5> exact{'-', '1', 'e', '-', '2'};
    check<T>({exact.data(), exact.size()}, 5, T(-0.01));
    check<T>({exact.data(), 4}, 2, -1);
    check<T>(std::string(10000, '1') + "e-9999", 10006, T(10.0 / 9));
    check<T>("0." + std::string(10000, '0') + "1e10001", 10009, 1);
    check<T>("1" + std::string(10000, '0') + "e-10000", 10008, 1);
    check<T>("1e-" + std::string(10000, '9'), 10003, 0, Error::result_out_of_range);
    check<T>("1e+" + std::string(10000, '9'), 10003, 0, Error::result_out_of_range);
}

TEST_CASE("Decimal prefix, bounded views, special values and unchanged outputs", "[portable]") {
    grammar<double>();
    grammar<float>();
}

TEST_CASE("IEEE boundaries round once, including midway values with distant tails", "[portable]") {
    using D = std::numeric_limits<double>;
    using F = std::numeric_limits<float>;
    check<double>("1.7976931348623157e308", 22, D::max());
    check<double>("1.7976931348623159e308", 22, 0, Error::result_out_of_range);
    check<double>("2.2250738585072014e-308", 23, D::min());
    check<double>("4.9406564584124654e-324", 23, D::denorm_min());
    check<double>("2.4703282292062327e-324", 23, 0, Error::result_out_of_range);
    check<double>("-2.4703282292062328e-324", 24, -D::denorm_min());
    check<float>("3.4028235e38", 12, F::max());
    check<float>("3.4028236e38", 12, 0, Error::result_out_of_range);
    check<float>("1.17549435e-38", 14, F::min());
    check<float>("-1e-45", 6, -F::denorm_min());
    check<float>("7e-46", 5, 0, Error::result_out_of_range);
    check<float>("8e-46", 5, F::denorm_min());
    const std::string d = "1.00000000000000011102230246251565404236316680908203125";
    const std::string f = "1.000000059604644775390625";
    const auto tail = std::string(4096, '0') + "1";
    check<double>(d, d.size(), 1);
    check<double>(d + tail, d.size() + tail.size(), std::nextafter(1., 2.));
    check<float>(f, f.size(), 1);
    check<float>(f + tail, f.size() + tail.size(), std::nextafter(1.f, 2.f));
}

// 2^-k = 5^k * 10^-k. Construct exact halfway values without using
// any floating-point operations or parsing the expected answer.
template<class T>
void halfway_to_minimum(int k) {
    std::string digits = "1";
    for (int i = 0; i < k; ++i) {
        int carry = 0;
        for (auto it = digits.rbegin(); it != digits.rend(); ++it) {
            const int v = (*it - '0') * 5 + carry;
            *it = static_cast<char>('0' + v % 10);
            carry = v / 10;
        }
        if (carry) digits.insert(digits.begin(), static_cast<char>('0' + carry));
    }
    auto mid = "0." + std::string(k - digits.size(), '0') + digits;
    check<T>(mid, mid.size(), 0, Error::result_out_of_range);
    mid.append(1024, '0');
    mid.push_back('1');
    check<T>(mid, mid.size(), std::numeric_limits<T>::denorm_min());
}

TEST_CASE("A distant nonzero digit decides the tie at zero", "[portable]") {
    halfway_to_minimum<float>(150);
    halfway_to_minimum<double>(1075);
}

template<class T>
void round_trip() {
    using UInt = decltype(bits(T{}));
    std::mt19937_64 rng(0xc0ffee);
    for (int i = 0; i < 12000; ++i) {
        UInt u = static_cast<UInt>(rng());
        if (i % 3 == 0) u &= bits(std::numeric_limits<T>::min()) - 1;
        const T value = std::bit_cast<T>(u);
        if (!std::isfinite(value)) continue;
        char buf[400];
        const auto r = std::to_chars(buf, buf + sizeof buf, value, i % 2 ? Format::scientific : Format::general);
        REQUIRE(r.ec == Error{});
        const auto len = static_cast<std::size_t>(r.ptr - buf);
        check<T>({buf, len}, len, value);
    }
}

TEST_CASE("Finite bit patterns round trip in general and scientific notation", "[portable]") {
    round_trip<double>();
    round_trip<float>();
}

TEST_CASE("The caller's locale, exception flags and rounding mode survive conversion", "[portable]") {
    struct Restore {
        std::string name = std::setlocale(LC_NUMERIC, nullptr);
        std::fenv_t env{};
        Restore() { std::fegetenv(&env); }
        ~Restore() { std::fesetenv(&env); std::setlocale(LC_NUMERIC, name.c_str()); }
    } restore;
    if (std::setlocale(LC_NUMERIC, "de_DE.UTF-8") || std::setlocale(LC_NUMERIC, "German_Germany.1252")) {
        REQUIRE(std::string_view(std::localeconv()->decimal_point) == ",");
        for (int n = 1; n <= 1024; ++n) {
            const auto s = std::to_string(n);
            check<double>(s + ",75", s.size(), n);
            check<float>(s + ".75!", s.size() + 3, n + .75f);
        }
    } else {
        WARN("German numeric locale is unavailable");
    }
    for (int mode : {FE_DOWNWARD, FE_UPWARD, FE_TOWARDZERO}) {
        REQUIRE(std::fesetround(mode) == 0);
        std::feclearexcept(FE_ALL_EXCEPT);
        errno = EDOM;
        double v = 0;
        const auto r = read("0.1", v);
        const int saved = errno;
        const int flags = std::fetestexcept(FE_ALL_EXCEPT);
        REQUIRE(saved == EDOM);
        REQUIRE(flags == 0);
        REQUIRE(std::fegetround() == mode);
        REQUIRE(r.ec == Error{});
        REQUIRE(bits(v) == bits(0.1));
    }
}

// A second build on newer Apple platforms compares against the SDK too.
// Older deployment targets must have no reference to that unavailable symbol.
#if !defined(__APPLE__) || __ENVIRONMENT_MAC_OS_X_VERSION_MIN_REQUIRED__ >= 260000
template<class T>
void compare(std::string_view s, Format fmt) {
    T reference = 7, actual = 7;
    // Some libc++ versions stop at 'e' in fixed mode but use the exponent
    // for rounding long mantissas. Bound the reference at that delimiter.
    auto prefix = fmt == Format::fixed ? s.substr(0, s.find_first_of("eE")) : s;
    const auto expected = std::from_chars(prefix.data(), prefix.data() + prefix.size(), reference, fmt);
    const auto got = read(s, actual, fmt);
    CAPTURE(s, sizeof(T), static_cast<int>(fmt));
    REQUIRE(got.ptr == expected.ptr);
    REQUIRE(got.ec == expected.ec);
    REQUIRE(bits(actual) == bits(got.ec == Error{} ? reference : T{7}));
}

TEST_CASE("Native floating from_chars agrees on prefixes and binary rounding", "[portable]") {
    std::mt19937_64 random(0x137);
    for (auto fmt : {Format::general, Format::fixed, Format::scientific}) {
        for (int i = 0; i < 5000; ++i) {
            std::string s = i % 2 ? "-" : "";
            s += std::to_string(random()) + "." + std::to_string(random());
            s += "e" + std::to_string(static_cast<int>(random() % 750) - 385) + "!";
            if (i % 4 == 0) s.resize(random() % s.size());
            if (i % 5 == 0 && !s.empty()) s[random() % s.size()] = "a+- .e,"[random() % 7];
            compare<float>(s, fmt);
            compare<double>(s, fmt);
        }
    }
}
#endif

}  // namespace
