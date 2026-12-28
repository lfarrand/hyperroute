// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#pragma once

#include <cstdlib>
#include <memory>
#include <optional>
#include <string>
#include <system_error>

namespace krtest {

// Keep the distinction between an absent variable and an empty value.
inline std::optional<std::string> environment(const char* name) {
#ifdef _MSC_VER
    char* value = nullptr;
    std::size_t size = 0;
    const auto error = _dupenv_s(&value, &size, name);
    if (error) throw std::system_error(error, std::generic_category(), name);
    const std::unique_ptr<char, decltype(&std::free)> owner(value, &std::free);
#else
    const char* value = std::getenv(name);
#endif
    if (!value) return std::nullopt;
    return std::string(value);
}

}  // namespace krtest
