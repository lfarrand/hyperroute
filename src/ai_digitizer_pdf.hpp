// SPDX-License-Identifier: AGPL-3.0-or-later
#pragma once
#include "kr/ai_vlm_datasheet_digitizer.hpp"
#include "kr/ai_visual_lasso.hpp"

namespace kr::ai_vlm {

struct PdfScan {
    std::filesystem::path source;
    std::string sha256;
    unsigned page = 0, pages = 0, width = 0, height = 0, dpi = 0;
    std::vector<std::uint8_t> pixels;
    OverlayBox ink{};
    std::optional<RegionKind> heading;

    RasterPage raster() const { return {sha256, page, width, height, dpi, pixels}; }
};

// The page number starts at 1. Crop and cell coordinates start at the top left.
PdfScan scan_page(const std::filesystem::path&, int page, int dpi);
struct Region {
    RegionKind kind;
    OverlayBox box;
};
Region locate(const PdfScan&, const VisionStream&, const std::atomic_bool&);
Digitization transcribe(const PdfScan&, OverlayBox, const Target&, const VisionStream&,
                        const std::atomic_bool&);
} // namespace kr::ai_vlm
