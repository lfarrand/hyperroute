// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#include "kr/project_view_only.hpp"
#include "gui_png.hpp"

#include <algorithm>
#include <cstddef>
#include <filesystem>
#include <fstream>
#include <vector>

namespace fs = std::filesystem;

namespace kr {

namespace {

void append_be32(std::vector<std::uint8_t>& out, std::uint32_t v) {
    out.push_back(static_cast<std::uint8_t>((v >> 24) & 0xFFu));
    out.push_back(static_cast<std::uint8_t>((v >> 16) & 0xFFu));
    out.push_back(static_cast<std::uint8_t>((v >> 8) & 0xFFu));
    out.push_back(static_cast<std::uint8_t>(v & 0xFFu));
}

std::uint32_t crc32_ieee(const std::uint8_t* data, std::size_t len) {
    static const auto table = []() {
        std::vector<std::uint32_t> t(256);
        for (std::uint32_t i = 0; i < 256; ++i) {
            std::uint32_t c = i;
            for (int k = 0; k < 8; ++k) {
                c = (c & 1u) ? (0xEDB88320u ^ (c >> 1)) : (c >> 1);
            }
            t[i] = c;
        }
        return t;
    }();
    std::uint32_t crc = 0xFFFFFFFFu;
    for (std::size_t i = 0; i < len; ++i) {
        crc = table[(crc ^ data[i]) & 0xFFu] ^ (crc >> 8);
    }
    return crc ^ 0xFFFFFFFFu;
}

void append_chunk(std::vector<std::uint8_t>& png,
                  const char type[4],
                  const std::uint8_t* payload,
                  std::size_t len) {
    append_be32(png, static_cast<std::uint32_t>(len));
    const std::size_t type_pos = png.size();
    png.insert(png.end(), type, type + 4);
    if (len > 0) png.insert(png.end(), payload, payload + len);
    const std::uint32_t crc = crc32_ieee(png.data() + type_pos, 4 + len);
    append_be32(png, crc);
}

std::uint32_t adler32_update(std::uint32_t adler, const std::uint8_t* data, std::size_t len) {
    constexpr std::uint32_t kMod = 65521u;
    std::uint32_t s1 = adler & 0xFFFFu;
    std::uint32_t s2 = (adler >> 16) & 0xFFFFu;
    for (std::size_t i = 0; i < len; ++i) {
        s1 += data[i];
        if (s1 >= kMod) s1 -= kMod;
        s2 += s1;
        if (s2 >= kMod) s2 -= kMod;
    }
    return (s2 << 16) | s1;
}

}  // namespace

std::vector<std::uint8_t> gui_zlib_store(std::span<const std::uint8_t> raw) {
    // Build RFC 1950 zlib stream with uncompressed RFC 1951 stored blocks (max 65535 bytes each).
    const auto num_blocks = std::max<std::size_t>(1, (raw.size() + 65534u) / 65535u);
    std::vector<std::uint8_t> zstream(2u + num_blocks * 5u + raw.size() + 4u);
    std::size_t zoff = 0;
    zstream[zoff++] = 0x78u;  // CMF: deflate, 32K window
    zstream[zoff++] = 0x01u;  // FLG: no dict, check bits

    std::size_t pos = 0;
    do {
        const std::size_t chunk = std::min<std::size_t>(65535u, raw.size() - pos);
        const bool is_final = (pos + chunk == raw.size());
        zstream[zoff++] = is_final ? 0x01u : 0x00u;
        const std::uint16_t len16 = static_cast<std::uint16_t>(chunk);
        const std::uint16_t nlen16 = static_cast<std::uint16_t>(~len16);
        zstream[zoff++] = static_cast<std::uint8_t>(len16 & 0xFFu);
        zstream[zoff++] = static_cast<std::uint8_t>((len16 >> 8) & 0xFFu);
        zstream[zoff++] = static_cast<std::uint8_t>(nlen16 & 0xFFu);
        zstream[zoff++] = static_cast<std::uint8_t>((nlen16 >> 8) & 0xFFu);
        std::copy(raw.data() + pos, raw.data() + pos + chunk, zstream.data() + zoff);
        zoff += chunk;
        pos += chunk;
    } while (pos < raw.size());
    const std::uint32_t adler = adler32_update(1u, raw.data(), raw.size());
    zstream[zoff++] = static_cast<std::uint8_t>((adler >> 24) & 0xFFu);
    zstream[zoff++] = static_cast<std::uint8_t>((adler >> 16) & 0xFFu);
    zstream[zoff++] = static_cast<std::uint8_t>((adler >> 8) & 0xFFu);
    zstream[zoff++] = static_cast<std::uint8_t>(adler & 0xFFu);

    return zstream;
}

bool gui_write_png_rgba(const std::string& path,
                        int width,
                        int height,
                        const std::uint8_t* rgba_pixels,
                        int row_stride_bytes,
                        std::string& error) {
    if (width <= 0 || height <= 0 || width > 32768 || height > 32768 ||
        !rgba_pixels || row_stride_bytes < width * 4) {
        error = "invalid image dimensions or buffer";
        return false;
    }

    const std::size_t raw_row = 1u + static_cast<std::size_t>(width) * 4u;
    const std::size_t raw_total = raw_row * static_cast<std::size_t>(height);
    std::vector<std::uint8_t> raw(raw_total);
    for (int y = 0; y < height; ++y) {
        const std::size_t dst_off = static_cast<std::size_t>(y) * raw_row;
        raw[dst_off] = 0u;  // filter type 0 (None)
        const std::uint8_t* row =
            rgba_pixels + static_cast<std::size_t>(y) * static_cast<std::size_t>(row_stride_bytes);
        std::copy(row, row + static_cast<std::size_t>(width) * 4u, raw.data() + dst_off + 1u);
    }

    const auto zstream = gui_zlib_store(raw);

    std::vector<std::uint8_t> png;
    png.reserve(zstream.size() + 64u);
    static constexpr std::uint8_t kSig[8] = {137, 80, 78, 71, 13, 10, 26, 10};
    png.insert(png.end(), kSig, kSig + 8);

    std::vector<std::uint8_t> ihdr;
    append_be32(ihdr, static_cast<std::uint32_t>(width));
    append_be32(ihdr, static_cast<std::uint32_t>(height));
    ihdr.push_back(8u);  // bit depth
    ihdr.push_back(6u);  // color type: RGBA
    ihdr.push_back(0u);  // compression
    ihdr.push_back(0u);  // filter
    ihdr.push_back(0u);  // interlace
    append_chunk(png, "IHDR", ihdr.data(), ihdr.size());
    append_chunk(png, "IDAT", zstream.data(), zstream.size());
    append_chunk(png, "IEND", nullptr, 0);

    std::error_code ec;
    const fs::path p(path);
    if (inspect::locked(p)) {
        error = inspect::refusal;
        return false;
    }
    if (p.has_parent_path()) fs::create_directories(p.parent_path(), ec);
    std::ofstream out(p, std::ios::binary | std::ios::trunc);
    if (!out) {
        error = "cannot open PNG output path '" + path + "'";
        return false;
    }
    out.write(reinterpret_cast<const char*>(png.data()), static_cast<std::streamsize>(png.size()));
    if (!out.good()) {
        error = "failed writing PNG file '" + path + "'";
        return false;
    }
    return true;
}

}  // namespace kr
