// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#include "kr/portable_from_chars.hpp"

#include <cerrno>
#include <cfenv>
#include <cmath>
#include <cstdint>
#include <cstdlib>
#include <limits>
#include <locale.h>
#include <memory>
#include <new>
#include <string_view>
#include <type_traits>
#ifdef __APPLE__
#include <xlocale.h>
#endif

namespace kr {
namespace {

#if !defined(_WIN32)
struct NumericLocale {
#ifdef _WIN32
    _locale_t handle = _create_locale(LC_ALL, "C");
    ~NumericLocale() { if (handle) _free_locale(handle); }
#else
    locale_t handle = newlocale(LC_ALL_MASK, "C", nullptr);
    ~NumericLocale() { if (handle) freelocale(handle); }
#endif
};

bool digit(char c) { return c >= '0' && c <= '9'; }
bool letter(char c) { return (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z'); }

bool starts(const char* p, const char* end, std::string_view word) {
    for (char c : word) {
        if (p == end || (*p != c && *p != c - 'a' + 'A')) return false;
        ++p;
    }
    return true;
}

template<class T>
T convert(const char* s, const NumericLocale& loc) {
#ifdef _WIN32
    if constexpr (std::is_same_v<T, float>) return _strtof_l(s, nullptr, loc.handle);
    else return _strtod_l(s, nullptr, loc.handle);
#else
    if constexpr (std::is_same_v<T, float>) return strtof_l(s, nullptr, loc.handle);
    else return strtod_l(s, nullptr, loc.handle);
#endif
}
#endif

template<class T>
std::from_chars_result parse(const char* first, const char* last, T& value, std::chars_format fmt) {
    using Format = std::chars_format;
    const std::from_chars_result invalid{first, std::errc::invalid_argument};
    if (first == last || (fmt != Format::general && fmt != Format::fixed && fmt != Format::scientific))
        return invalid;
#if defined(_WIN32)
    T parsed{};
    const auto res = std::from_chars(first, last, parsed, fmt);
    if (res.ec == std::errc{}) value = parsed;
    return res;
#else
    const bool negative = *first == '-';
    const char* p = first + negative;
    if (starts(p, last, "inf")) {
        p += 3;
        if (starts(p, last, "inity")) p += 5;
        value = negative ? -std::numeric_limits<T>::infinity() : std::numeric_limits<T>::infinity();
        return {p, {}};
    }
    if (starts(p, last, "nan")) {
        p += 3;
        if (p != last && *p == '(') {
            const char* q = p + 1;
            while (q != last && (digit(*q) || letter(*q) || *q == '_')) ++q;
            if (q != last && *q == ')') p = q + 1;
        }
        const T nan = std::numeric_limits<T>::quiet_NaN();
        value = negative ? -nan : nan;
        return {p, {}};
    }

    // Scan the decimal grammar ourselves. In particular, "0x1p2" consumes
    // just the zero, and "1e+" leaves the exponent marker unconsumed.
    const char* begin = p;
    while (p != last && digit(*p)) ++p;
    const char* point = p;
    if (p != last && *p == '.') {
        ++p;
        while (p != last && digit(*p)) ++p;
    }
    if (point == begin && p - begin <= 1) return invalid;
    const char* mantissa_end = p;
    std::uint64_t exponent = 0;
    bool minus = false;
    if (fmt != Format::fixed && p != last && (*p == 'e' || *p == 'E')) {
        const char* q = p + 1;
        minus = q != last && *q == '-';
        if (q != last && (*q == '+' || minus)) ++q;
        if (q != last && digit(*q)) {
            // A larger exponent cannot be cancelled by the length of a view.
            constexpr auto limit = std::uint64_t{1} << 63;
            do {
                const auto d = static_cast<unsigned>(*q++ - '0');
                exponent = exponent > (limit - d) / 10 ? limit : exponent * 10 + d;
            } while (q != last && digit(*q));
            p = q;
        }
    }
    if (fmt == Format::scientific && p == mantissa_end) return invalid;

    // Any binary64 rounding midpoint needs fewer than 800 significant
    // decimal digits (at most 54 bits times 5^1075). One sticky digit
    // distinguishes an exact midpoint from a nonzero discarded tail.
    constexpr unsigned keep = 800;
    constexpr unsigned suffix = 16;
    char local[128];
    std::unique_ptr<char[]> heap;
    char* text = local;
    if (mantissa_end - begin > static_cast<int>(sizeof local - suffix)) {
        heap.reset(new (std::nothrow) char[keep + suffix]);
        if (!heap) return {p, std::errc::not_enough_memory};
        text = heap.get();
    }
    std::uint64_t leading = 0;
    unsigned count = 0;
    bool sticky = false;
    for (const char* q = begin; q != mantissa_end; ++q) {
        if (*q == '.') continue;
        if (!count && *q == '0') ++leading;
        else if (count < keep) text[count++] = *q;
        else if (*q != '0') sticky = true;
    }
    if (!count) {
        value = negative ? -T{0} : T{0};
        return {p, {}};
    }
    if (sticky) text[count++] = '1';

    // Keep positive and negative shifts separate until cancellation. The
    // number of leading plus retained digits fits in the original range.
    const auto up = static_cast<std::uint64_t>(point - begin) + (minus ? 0 : exponent);
    const auto down = leading + count + (minus ? exponent : 0);
    const auto shift = up >= down ? up - down : down - up;
    const std::from_chars_result range{p, std::errc::result_out_of_range};
    if (shift > 1200) return range;
    text[count++] = 'e';
    if (up < down) text[count++] = '-';
    *std::to_chars(text + count, text + count + 4, static_cast<unsigned>(shift)).ptr = '\0';

    const int saved_errno = errno;
    static const NumericLocale locale;
    if (!locale.handle) return {p, std::errc::not_enough_memory};
    // strto*_l observes the caller's rounding mode and can raise exceptions.
    // Use the default environment for this conversion, then restore both.
    std::fenv_t env{};
    if (std::fegetenv(&env) != 0) return {p, std::errc::not_supported};
    std::fesetenv(FE_DFL_ENV);
    const T result = convert<T>(text, locale);
    std::fesetenv(&env);
    errno = saved_errno;
    // ERANGE is permitted for a correctly rounded, nonzero subnormal.
    if (!std::isfinite(result) || result == 0) return range;
    value = negative ? -result : result;
    return {p, {}};
#endif
}

}  // namespace

std::from_chars_result from_chars_double(const char* first, const char* last, double& value) noexcept {
    return parse(first, last, value, std::chars_format::general);
}

std::from_chars_result from_chars_float(const char* first, const char* last, float& value) noexcept {
    return parse(first, last, value, std::chars_format::general);
}

std::from_chars_result from_chars_double(const char* first, const char* last, double& value,
                                         std::chars_format format) noexcept {
    return parse(first, last, value, format);
}

std::from_chars_result from_chars_float(const char* first, const char* last, float& value,
                                        std::chars_format format) noexcept {
    return parse(first, last, value, format);
}

}  // namespace kr
