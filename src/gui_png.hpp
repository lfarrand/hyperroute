// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#pragma once

#include <cstdint>
#include <string>

namespace kr {

// Write a lossless 8-bit RGBA PNG file with zero external dependencies (uncompressed zlib blocks).
// Pixels are laid out top-to-bottom, left-to-right, 4 bytes per pixel (R, G, B, A).
bool gui_write_png_rgba(const std::string& path,
                        int width,
                        int height,
                        const std::uint8_t* rgba_pixels,
                        int row_stride_bytes,
                        std::string& error);

}  // namespace kr
