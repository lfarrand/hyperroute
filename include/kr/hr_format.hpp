// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#pragma once

#include "kr/kicad_pcb.hpp"

#include <cstdint>
#include <filesystem>
#include <stdexcept>

namespace kr {

inline constexpr std::string_view hr_magic{"HRPCB\0\r\n", 8};

struct HrReadLimits {
    std::size_t file_bytes = 256u << 20;
    std::size_t section_bytes = 128u << 20;
    std::size_t total_bytes = 256u << 20;
    std::size_t board_bytes = 256u << 20;
    std::size_t strings = 2'000'000;
    std::size_t entities = 8'000'000;  // lists and atoms, including nested records
};

struct HrWriteOptions {
    bool compress = true;
};

struct HrInfo {
    std::uint64_t file_bytes, board_bytes, entities, layers, nets, footprints, segments, arcs, vias, zones;
};

struct HrError : std::runtime_error {
    using std::runtime_error::runtime_error;
};

// Inspection checks the envelope and metadata only. A full read checks all bytes.
HrInfo inspect_hr_bytes(std::string_view bytes, HrReadLimits limits = {});
HrInfo inspect_hr_file(const std::filesystem::path& path, HrReadLimits limits = {});
KiCadPcb read_hr_bytes(std::string_view bytes, HrReadLimits limits = {},
                      UnknownBoardToken policy = UnknownBoardToken::Reject);
KiCadPcb read_hr_file(const std::filesystem::path& path, HrReadLimits limits = {},
                     UnknownBoardToken policy = UnknownBoardToken::Reject);
std::string write_hr_bytes(const KiCadPcb& pcb, HrWriteOptions options = {});
void write_hr_file(const std::filesystem::path& path, const KiCadPcb& pcb, HrWriteOptions options = {});

}  // namespace kr
