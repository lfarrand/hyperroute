// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#pragma once

#include <charconv>

namespace kr {

// Like floating-point std::from_chars in general format. The range need not
// be NUL-terminated. On error the destination retains its original bits.
std::from_chars_result from_chars_double(const char* first, const char* last, double& value) noexcept;
std::from_chars_result from_chars_float(const char* first, const char* last, float& value) noexcept;

// Decimal formats only. Fixed stops before an exponent, scientific requires one.
std::from_chars_result from_chars_double(const char* first, const char* last, double& value,
                                         std::chars_format format) noexcept;
std::from_chars_result from_chars_float(const char* first, const char* last, float& value,
                                        std::chars_format format) noexcept;

}  // namespace kr
