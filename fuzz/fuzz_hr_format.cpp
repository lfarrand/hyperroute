// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#include "kr/hr_format.hpp"

#include <cstdlib>

extern "C" int LLVMFuzzerTestOneInput(const std::uint8_t* data, std::size_t size) {
    const kr::HrReadLimits limits{1 << 20, 1 << 20, 2 << 20, 2 << 20, 32768, 65536};
    const std::string_view bytes(reinterpret_cast<const char*>(data), size);
    kr::KiCadPcb board;
    try {
        kr::inspect_hr_bytes(bytes, limits);
        board = kr::read_hr_bytes(bytes, limits);
    } catch (const std::exception&) {
        return 0;  // malformed or over budget
    }
    const auto encoded = kr::write_hr_bytes(board);
    const auto copy = kr::read_hr_bytes(encoded);
    if (copy.raw_text != board.raw_text || kr::write_hr_bytes(copy) != encoded) std::abort();
    return 0;
}
