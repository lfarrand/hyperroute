// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#pragma once

#include <cstdint>
#include <string>
#include <string_view>

namespace krtest {

// Single stored member. Recompute lengths, directory offsets and CRC after
// mutating a payload so that the parser can get past all container checks.
inline std::string project_archive(std::string_view name, std::string_view data) {
    std::string out;
    auto put = [&](std::size_t value, int bytes) {
        for (int i = 0; i < bytes; ++i) {
            out.push_back(static_cast<char>(value & 255));
            value >>= 8;
        }
    };
    std::uint32_t crc = 0xffffffffu;
    for (unsigned char c : data) {
        crc ^= c;
        for (int i = 0; i < 8; ++i) crc = (crc >> 1) ^ ((crc & 1) ? 0xedb88320u : 0u);
    }
    auto header = [&] {
        put(20, 2);
        put(0, 8);
        put(crc ^ 0xffffffffu, 4);
        put(data.size(), 4);
        put(data.size(), 4);
        put(name.size(), 2);
        put(0, 2);
    };
    out += "PK\003\004";
    header();
    out += name;
    out += data;
    const auto directory = out.size();
    out += "PK\001\002";
    put(20, 2);
    header();
    put(0, 14);
    out += name;
    const auto size = out.size() - directory;
    out += "PK\005\006";
    put(0, 4);
    put(1, 2);
    put(1, 2);
    put(size, 4);
    put(directory, 4);
    put(0, 2);
    return out;
}

}  // namespace krtest
