// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#pragma once

#include <cstddef>
#include <filesystem>
#include <string>
#include <string_view>
#include <vector>

namespace kr {
struct KiCadPcb;

// See the HyperLynx 2.10 subset in docs/ARCHITECTURE.md.
// A refusal returns no text and zero counts.
struct HypExportCounts {
    std::size_t outline_segments = 0, outline_arcs = 0, copper_layers = 0, dielectrics = 0;
    std::size_t devices = 0, padstacks = 0, lands = 0, nets = 0;
    std::size_t segments = 0, arcs = 0, vias = 0, pins = 0, polygons = 0, voids = 0;
    bool operator==(const HypExportCounts&) const = default;
};

enum class HypDisposition { Omitted, Approximated, Refused };
struct HypLoss {
    std::string object_id, reason;
    HypDisposition disposition;
};
struct HypExportReport {
    HypExportCounts counts;
    std::vector<HypLoss> losses;
    std::string text;
    bool ok() const { return !text.empty(); }
};

HypExportReport export_hyp(const KiCadPcb& pcb);
// Read the records and check the exact bytes against the native board.
bool verify_hyp_export(const KiCadPcb& pcb, std::string_view text);
// No output is opened on validation failure. I/O errors throw.
HypExportReport write_hyp_checked(const KiCadPcb& pcb, const std::filesystem::path& path);

}  // namespace kr
