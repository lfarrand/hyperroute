// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#include "kr/ic_layout_stream.hpp"

#include "kr/input_sha256.hpp"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>
#include <cstring>
#include <limits>
#include <map>
#include <set>
#include <string>
#include <string_view>
#include <vector>

namespace kr::ic_stream {
namespace {

constexpr std::string_view kOasisMagic = "%SEMI-OASIS\r\n";

// SEMI P39 record IDs
constexpr std::uint8_t kOasPad = 0;
constexpr std::uint8_t kOasStart = 1;
constexpr std::uint8_t kOasEnd = 2;
constexpr std::uint8_t kOasCellNameImplicit = 3;
constexpr std::uint8_t kOasCellNameExplicit = 4;
constexpr std::uint8_t kOasTextStringImplicit = 5;
constexpr std::uint8_t kOasTextStringExplicit = 6;
constexpr std::uint8_t kOasPropNameImplicit = 7;
constexpr std::uint8_t kOasPropNameExplicit = 8;
constexpr std::uint8_t kOasPropStringImplicit = 9;
constexpr std::uint8_t kOasPropStringExplicit = 10;
constexpr std::uint8_t kOasLayerName1 = 11;
constexpr std::uint8_t kOasLayerName2 = 12;
constexpr std::uint8_t kOasCellByRef = 13;
constexpr std::uint8_t kOasCellByName = 14;
constexpr std::uint8_t kOasXyAbsolute = 15;
constexpr std::uint8_t kOasXyRelative = 16;
constexpr std::uint8_t kOasPlacement = 17;
constexpr std::uint8_t kOasPlacementTransformed = 18;
constexpr std::uint8_t kOasText = 19;
constexpr std::uint8_t kOasRectangle = 20;
constexpr std::uint8_t kOasPolygon = 21;
constexpr std::uint8_t kOasPath = 22;
constexpr std::uint8_t kOasProperty = 28;
constexpr std::uint8_t kOasLastProperty = 29;
constexpr std::uint8_t kOasCblock = 34;

std::uint32_t ieee_crc32(const std::uint8_t* data, std::size_t len) {
    static const std::array<std::uint32_t, 256> kTable = [] {
        std::array<std::uint32_t, 256> t{};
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
        crc = kTable[(crc ^ data[i]) & 0xFFu] ^ (crc >> 8);
    }
    return crc ^ 0xFFFFFFFFu;
}

std::uint32_t checksum32(const std::uint8_t* data, std::size_t len) {
    std::uint32_t sum = 0;
    for (std::size_t i = 0; i < len; ++i) sum += data[i];
    return sum;
}

void write_u32_le(std::string& out, std::uint32_t v) {
    out.push_back(static_cast<char>(v & 0xFFu));
    out.push_back(static_cast<char>((v >> 8) & 0xFFu));
    out.push_back(static_cast<char>((v >> 16) & 0xFFu));
    out.push_back(static_cast<char>((v >> 24) & 0xFFu));
}

void write_uint(std::string& out, std::uint64_t v) {
    do {
        std::uint8_t b = static_cast<std::uint8_t>(v & 0x7Fu);
        v >>= 7;
        if (v != 0) b |= 0x80u;
        out.push_back(static_cast<char>(b));
    } while (v != 0);
}

void write_sint(std::string& out, std::int64_t v) {
    const bool neg = v < 0;
    const std::uint64_t mag =
        neg ? (static_cast<std::uint64_t>(-(v + 1)) + 1ULL) : static_cast<std::uint64_t>(v);
    std::uint8_t first = static_cast<std::uint8_t>(((mag & 0x3Fu) << 1) | (neg ? 1u : 0u));
    std::uint64_t rem = mag >> 6;
    if (rem != 0) first |= 0x80u;
    out.push_back(static_cast<char>(first));
    if (rem != 0) write_uint(out, rem);
}

void write_string(std::string& out, std::string_view s) {
    write_uint(out, static_cast<std::uint64_t>(s.size()));
    out.append(s.data(), s.size());
}

void write_real(std::string& out, double v) {
    const double r = std::round(v);
    if (v > 0.0 && std::fabs(v - r) < 1e-12 && r < 4503599627370496.0) {
        write_uint(out, 0);
        write_uint(out, static_cast<std::uint64_t>(r));
        return;
    }
    if (v == 0.0) {
        write_uint(out, 0);
        write_uint(out, 0);
        return;
    }
    // Type 7: IEEE-754 64-bit little-endian double
    write_uint(out, 7);
    std::uint64_t bits = 0;
    std::memcpy(&bits, &v, sizeof(bits));
    for (int i = 0; i < 8; ++i) {
        out.push_back(static_cast<char>((bits >> (8 * i)) & 0xFFu));
    }
}

void write_gdelta(std::string& out, std::int64_t dx, std::int64_t dy) {
    // Use 1-value directional g-delta when axis-aligned or exact 45-degree diagonal.
    int dir = -1;
    std::uint64_t mag = 0;
    if (dy == 0 && dx >= 0) {
        dir = 0;
        mag = static_cast<std::uint64_t>(dx);
    } else if (dx == 0 && dy >= 0) {
        dir = 1;
        mag = static_cast<std::uint64_t>(dy);
    } else if (dy == 0 && dx < 0) {
        dir = 2;
        mag = static_cast<std::uint64_t>(-(dx + 1)) + 1ULL;
    } else if (dx == 0 && dy < 0) {
        dir = 3;
        mag = static_cast<std::uint64_t>(-(dy + 1)) + 1ULL;
    }
    if (dir >= 0 && mag < (1ULL << 59)) {
        write_uint(out, (mag << 4) | (static_cast<std::uint64_t>(dir) << 1));
        return;
    }
    // 2-value general g-delta: bit0=1, bit1=sign(dx), bits2+=|dx|, then s-int(dy).
    const bool neg_x = dx < 0;
    const std::uint64_t mag_x =
        neg_x ? (static_cast<std::uint64_t>(-(dx + 1)) + 1ULL) : static_cast<std::uint64_t>(dx);
    std::uint8_t first = static_cast<std::uint8_t>(((mag_x & 0x1Fu) << 2) | (neg_x ? 2u : 0u) | 1u);
    std::uint64_t rem = mag_x >> 5;
    if (rem != 0) first |= 0x80u;
    out.push_back(static_cast<char>(first));
    if (rem != 0) write_uint(out, rem);
    write_sint(out, dy);
}

void write_point_list_gdelta(std::string& out, const std::vector<StreamPoint>& pts) {
    // Type 4 = general g-delta list. Caller guarantees pts.size() >= 2.
    write_uint(out, 4);
    write_uint(out, static_cast<std::uint64_t>(pts.size() - 1));
    for (std::size_t i = 1; i < pts.size(); ++i) {
        write_gdelta(out, pts[i].x - pts[i - 1].x, pts[i].y - pts[i - 1].y);
    }
}

void write_array_repetition(std::string& out, const StreamArrayRef& arr) {
    const bool cols_only = (arr.cols >= 2 && arr.rows == 1);
    const bool rows_only = (arr.cols == 1 && arr.rows >= 2);
    if (arr.cols >= 2 && arr.rows >= 2 &&
        arr.col_step_y_dbu == 0 && arr.col_step_x_dbu > 0 &&
        arr.row_step_x_dbu == 0 && arr.row_step_y_dbu > 0) {
        // Type 1: regular 2D grid
        write_uint(out, 1);
        write_uint(out, static_cast<std::uint64_t>(arr.cols - 2));
        write_uint(out, static_cast<std::uint64_t>(arr.rows - 2));
        write_uint(out, static_cast<std::uint64_t>(arr.col_step_x_dbu));
        write_uint(out, static_cast<std::uint64_t>(arr.row_step_y_dbu));
        return;
    }
    if (cols_only && arr.col_step_y_dbu == 0 && arr.col_step_x_dbu > 0) {
        // Type 2: regular 1D X-array
        write_uint(out, 2);
        write_uint(out, static_cast<std::uint64_t>(arr.cols - 2));
        write_uint(out, static_cast<std::uint64_t>(arr.col_step_x_dbu));
        return;
    }
    if (rows_only && arr.row_step_x_dbu == 0 && arr.row_step_y_dbu > 0) {
        // Type 3: regular 1D Y-array
        write_uint(out, 3);
        write_uint(out, static_cast<std::uint64_t>(arr.rows - 2));
        write_uint(out, static_cast<std::uint64_t>(arr.row_step_y_dbu));
        return;
    }
    if (arr.cols >= 2 && arr.rows >= 2) {
        // Type 8: arbitrary 2D
        write_uint(out, 8);
        write_uint(out, static_cast<std::uint64_t>(arr.cols - 2));
        write_uint(out, static_cast<std::uint64_t>(arr.rows - 2));
        write_gdelta(out, arr.col_step_x_dbu, arr.col_step_y_dbu);
        write_gdelta(out, arr.row_step_x_dbu, arr.row_step_y_dbu);
        return;
    }
    if (cols_only) {
        // Type 9: arbitrary 1D along col vector
        write_uint(out, 9);
        write_uint(out, static_cast<std::uint64_t>(arr.cols - 2));
        write_gdelta(out, arr.col_step_x_dbu, arr.col_step_y_dbu);
        return;
    }
    // Type 9: arbitrary 1D along row vector
    write_uint(out, 9);
    write_uint(out, static_cast<std::uint64_t>(arr.rows - 2));
    write_gdelta(out, arr.row_step_x_dbu, arr.row_step_y_dbu);
}

bool try_as_rectangle(const StreamPolygon& poly,
                      std::int64_t& x,
                      std::int64_t& y,
                      std::int64_t& w,
                      std::int64_t& h) {
    if (poly.points.size() != 4) return false;
    std::int64_t min_x = poly.points[0].x, max_x = poly.points[0].x;
    std::int64_t min_y = poly.points[0].y, max_y = poly.points[0].y;
    for (const auto& p : poly.points) {
        min_x = std::min(min_x, p.x);
        max_x = std::max(max_x, p.x);
        min_y = std::min(min_y, p.y);
        max_y = std::max(max_y, p.y);
    }
    if (max_x <= min_x || max_y <= min_y) return false;
    bool c00 = false, c10 = false, c11 = false, c01 = false;
    for (std::size_t i = 0; i < 4; ++i) {
        const auto& a = poly.points[i];
        const auto& b = poly.points[(i + 1) % 4];
        if (a.x != b.x && a.y != b.y) return false;
        if (a.x == min_x && a.y == min_y) c00 = true;
        else if (a.x == max_x && a.y == min_y) c10 = true;
        else if (a.x == max_x && a.y == max_y) c11 = true;
        else if (a.x == min_x && a.y == max_y) c01 = true;
        else return false;
    }
    if (!(c00 && c10 && c11 && c01)) return false;
    x = min_x;
    y = min_y;
    w = max_x - min_x;
    h = max_y - min_y;
    return true;
}

double normalize_angle_deg(double deg) {
    if (!std::isfinite(deg)) return 0.0;
    double a = std::fmod(deg, 360.0);
    if (a < 0.0) a += 360.0;
    if (std::fabs(a - 360.0) < 1e-9 || std::fabs(a) < 1e-9) a = 0.0;
    return a;
}

int exact_orthogonal_angle_code(double angle_deg) {
    const double a = normalize_angle_deg(angle_deg);
    if (std::fabs(a - 0.0) < 1e-9) return 0;
    if (std::fabs(a - 90.0) < 1e-9) return 1;
    if (std::fabs(a - 180.0) < 1e-9) return 2;
    if (std::fabs(a - 270.0) < 1e-9) return 3;
    return -1;
}

// ---------------------------------------------------------------------------
// Strict OASIS binary reader helpers
// ---------------------------------------------------------------------------

struct OasReader {
    const std::uint8_t* data = nullptr;
    std::size_t size = 0;
    std::size_t pos = 0;
    FindingCode err_code = FindingCode::CorruptedStream;
    std::string err_msg;

    bool fail(FindingCode code, std::string msg) {
        err_code = code;
        err_msg = std::move(msg);
        return false;
    }

    bool read_byte(std::uint8_t& out) {
        if (pos >= size) return fail(FindingCode::TruncatedStream, "unexpected EOF in OASIS stream");
        out = data[pos++];
        return true;
    }

    bool read_uint(std::uint64_t& out) {
        out = 0;
        int shift = 0;
        for (int i = 0; i < 10; ++i) {
            std::uint8_t b = 0;
            if (!read_byte(b)) return false;
            if (i == 9 && (b & 0xFEu) != 0) {
                return fail(FindingCode::CorruptedStream, "OASIS unsigned integer exceeds 64 bits");
            }
            out |= static_cast<std::uint64_t>(b & 0x7Fu) << shift;
            if ((b & 0x80u) == 0) return true;
            shift += 7;
        }
        return fail(FindingCode::CorruptedStream, "unterminated OASIS unsigned integer");
    }

    bool read_sint(std::int64_t& out) {
        std::uint8_t first = 0;
        if (!read_byte(first)) return false;
        const bool neg = (first & 1u) != 0;
        std::uint64_t mag = static_cast<std::uint64_t>((first >> 1) & 0x3Fu);
        if ((first & 0x80u) != 0) {
            std::uint64_t hi = 0;
            if (!read_uint(hi)) return false;
            if (hi > (std::numeric_limits<std::uint64_t>::max() >> 6)) {
                return fail(FindingCode::PrecisionOrOverflow, "OASIS signed integer overflows 64 bits");
            }
            mag |= (hi << 6);
        }
        if (neg) {
            if (mag > static_cast<std::uint64_t>(std::numeric_limits<std::int64_t>::max()) + 1ULL) {
                return fail(FindingCode::PrecisionOrOverflow, "OASIS negative signed integer overflow");
            }
            out = (mag == static_cast<std::uint64_t>(std::numeric_limits<std::int64_t>::max()) + 1ULL)
                      ? std::numeric_limits<std::int64_t>::min()
                      : -static_cast<std::int64_t>(mag);
        } else {
            if (mag > static_cast<std::uint64_t>(std::numeric_limits<std::int64_t>::max())) {
                return fail(FindingCode::PrecisionOrOverflow, "OASIS positive signed integer overflow");
            }
            out = static_cast<std::int64_t>(mag);
        }
        return true;
    }

    bool read_string(std::string& out) {
        std::uint64_t len = 0;
        if (!read_uint(len)) return false;
        if (len > size - pos) {
            return fail(FindingCode::TruncatedStream, "OASIS string extends past EOF");
        }
        out.assign(reinterpret_cast<const char*>(data + pos), static_cast<std::size_t>(len));
        pos += static_cast<std::size_t>(len);
        return true;
    }

    bool read_real(double& out) {
        std::uint64_t rtype = 0;
        if (!read_uint(rtype)) return false;
        switch (rtype) {
            case 0: {
                std::uint64_t v = 0;
                if (!read_uint(v)) return false;
                out = static_cast<double>(v);
                return true;
            }
            case 1: {
                std::uint64_t v = 0;
                if (!read_uint(v)) return false;
                out = -static_cast<double>(v);
                return true;
            }
            case 2:
            case 3: {
                std::uint64_t d = 0;
                if (!read_uint(d)) return false;
                if (d == 0) return fail(FindingCode::CorruptedStream, "OASIS real reciprocal divide by zero");
                out = (rtype == 2 ? 1.0 : -1.0) / static_cast<double>(d);
                return true;
            }
            case 4:
            case 5: {
                std::uint64_t n = 0, d = 0;
                if (!read_uint(n) || !read_uint(d)) return false;
                if (d == 0) return fail(FindingCode::CorruptedStream, "OASIS real ratio divide by zero");
                out = (rtype == 4 ? 1.0 : -1.0) * static_cast<double>(n) / static_cast<double>(d);
                return true;
            }
            case 6: {
                if (size - pos < 4) return fail(FindingCode::TruncatedStream, "truncated OASIS float32");
                std::uint32_t bits = static_cast<std::uint32_t>(data[pos]) |
                                     (static_cast<std::uint32_t>(data[pos + 1]) << 8) |
                                     (static_cast<std::uint32_t>(data[pos + 2]) << 16) |
                                     (static_cast<std::uint32_t>(data[pos + 3]) << 24);
                pos += 4;
                float f = 0.0f;
                std::memcpy(&f, &bits, sizeof(f));
                if (!std::isfinite(f)) return fail(FindingCode::PrecisionOrOverflow, "non-finite OASIS float32");
                out = static_cast<double>(f);
                return true;
            }
            case 7: {
                if (size - pos < 8) return fail(FindingCode::TruncatedStream, "truncated OASIS float64");
                std::uint64_t bits = 0;
                for (int i = 0; i < 8; ++i) {
                    bits |= static_cast<std::uint64_t>(data[pos + static_cast<std::size_t>(i)]) << (8 * i);
                }
                pos += 8;
                double d = 0.0;
                std::memcpy(&d, &bits, sizeof(d));
                if (!std::isfinite(d)) return fail(FindingCode::PrecisionOrOverflow, "non-finite OASIS float64");
                out = d;
                return true;
            }
            default:
                return fail(FindingCode::CorruptedStream, "invalid OASIS real type");
        }
    }

    bool read_gdelta(std::int64_t& dx, std::int64_t& dy) {
        std::uint8_t first = 0;
        if (!read_byte(first)) return false;
        if ((first & 1u) == 0) {
            const int dir = static_cast<int>((first >> 1) & 0x7u);
            std::uint64_t mag = static_cast<std::uint64_t>((first >> 4) & 0x7u);
            if ((first & 0x80u) != 0) {
                std::uint64_t hi = 0;
                if (!read_uint(hi)) return false;
                if (hi > (static_cast<std::uint64_t>(std::numeric_limits<std::int64_t>::max()) >> 3)) {
                    return fail(FindingCode::PrecisionOrOverflow, "OASIS g-delta magnitude overflow");
                }
                mag |= (hi << 3);
            }
            const std::int64_t m = static_cast<std::int64_t>(mag);
            switch (dir) {
                case 0: dx = m; dy = 0; break;
                case 1: dx = 0; dy = m; break;
                case 2: dx = -m; dy = 0; break;
                case 3: dx = 0; dy = -m; break;
                case 4: dx = m; dy = m; break;
                case 5: dx = -m; dy = m; break;
                case 6: dx = -m; dy = -m; break;
                case 7: dx = m; dy = -m; break;
            }
            return true;
        }
        const bool neg_x = (first & 2u) != 0;
        std::uint64_t mag_x = static_cast<std::uint64_t>((first >> 2) & 0x1Fu);
        if ((first & 0x80u) != 0) {
            std::uint64_t hi = 0;
            if (!read_uint(hi)) return false;
            if (hi > (static_cast<std::uint64_t>(std::numeric_limits<std::int64_t>::max()) >> 5)) {
                return fail(FindingCode::PrecisionOrOverflow, "OASIS g-delta dx overflow");
            }
            mag_x |= (hi << 5);
        }
        dx = neg_x ? -static_cast<std::int64_t>(mag_x) : static_cast<std::int64_t>(mag_x);
        return read_sint(dy);
    }

    bool read_point_list(std::vector<StreamPoint>& rel_pts) {
        std::uint64_t ptype = 0, count = 0;
        if (!read_uint(ptype) || !read_uint(count)) return false;
        if (count == 0 || count > 10000000ULL) {
            return fail(FindingCode::CorruptedStream, "invalid OASIS point-list count");
        }
        rel_pts.clear();
        rel_pts.reserve(static_cast<std::size_t>(count) + 1);
        std::int64_t cx = 0, cy = 0;
        rel_pts.push_back({0, 0});

        switch (ptype) {
            case 0:
            case 1: {
                bool horiz = (ptype == 0);
                for (std::uint64_t i = 0; i < count; ++i) {
                    std::int64_t d = 0;
                    if (!read_sint(d)) return false;
                    if (horiz) cx += d;
                    else cy += d;
                    rel_pts.push_back({cx, cy});
                    horiz = !horiz;
                }
                return true;
            }
            case 2: {
                for (std::uint64_t i = 0; i < count; ++i) {
                    std::uint64_t v = 0;
                    if (!read_uint(v)) return false;
                    const int dir = static_cast<int>(v & 3u);
                    const std::int64_t m = static_cast<std::int64_t>(v >> 2);
                    if (dir == 0) cx += m;
                    else if (dir == 1) cy += m;
                    else if (dir == 2) cx -= m;
                    else cy -= m;
                    rel_pts.push_back({cx, cy});
                }
                return true;
            }
            case 3: {
                for (std::uint64_t i = 0; i < count; ++i) {
                    std::uint64_t v = 0;
                    if (!read_uint(v)) return false;
                    const int dir = static_cast<int>(v & 7u);
                    const std::int64_t m = static_cast<std::int64_t>(v >> 3);
                    if (dir == 0) cx += m;
                    else if (dir == 1) cy += m;
                    else if (dir == 2) cx -= m;
                    else if (dir == 3) cy -= m;
                    else if (dir == 4) { cx += m; cy += m; }
                    else if (dir == 5) { cx -= m; cy += m; }
                    else if (dir == 6) { cx -= m; cy -= m; }
                    else { cx += m; cy -= m; }
                    rel_pts.push_back({cx, cy});
                }
                return true;
            }
            case 4: {
                for (std::uint64_t i = 0; i < count; ++i) {
                    std::int64_t dx = 0, dy = 0;
                    if (!read_gdelta(dx, dy)) return false;
                    cx += dx;
                    cy += dy;
                    rel_pts.push_back({cx, cy});
                }
                return true;
            }
            case 5: {
                std::int64_t pdx = 0, pdy = 0;
                for (std::uint64_t i = 0; i < count; ++i) {
                    std::int64_t ddx = 0, ddy = 0;
                    if (!read_gdelta(ddx, ddy)) return false;
                    pdx += ddx;
                    pdy += ddy;
                    cx += pdx;
                    cy += pdy;
                    rel_pts.push_back({cx, cy});
                }
                return true;
            }
            default:
                return fail(FindingCode::CorruptedStream, "invalid OASIS point-list type");
        }
    }
};

struct OasRepetition {
    bool is_grid = false;
    std::int32_t cols = 1;
    std::int32_t rows = 1;
    std::int64_t col_dx = 0;
    std::int64_t col_dy = 0;
    std::int64_t row_dx = 0;
    std::int64_t row_dy = 0;
    std::vector<StreamPoint> offsets;  // For non-grid repetitions (types 4-7, 10-11)
};

bool read_repetition(OasReader& rd, OasRepetition& modal_rep, OasRepetition& out) {
    std::uint64_t rtype = 0;
    if (!rd.read_uint(rtype)) return false;
    if (rtype == 0) {
        out = modal_rep;
        return true;
    }
    OasRepetition rep;
    switch (rtype) {
        case 1: {
            std::uint64_t xd = 0, yd = 0, xs = 0, ys = 0;
            if (!rd.read_uint(xd) || !rd.read_uint(yd) || !rd.read_uint(xs) || !rd.read_uint(ys)) {
                return false;
            }
            if (xd > 1000000 || yd > 1000000) {
                return rd.fail(FindingCode::PrecisionOrOverflow, "OASIS repetition dimension overflow");
            }
            rep.is_grid = true;
            rep.cols = static_cast<std::int32_t>(xd + 2);
            rep.rows = static_cast<std::int32_t>(yd + 2);
            rep.col_dx = static_cast<std::int64_t>(xs);
            rep.row_dy = static_cast<std::int64_t>(ys);
            break;
        }
        case 2: {
            std::uint64_t xd = 0, xs = 0;
            if (!rd.read_uint(xd) || !rd.read_uint(xs)) return false;
            if (xd > 1000000) return rd.fail(FindingCode::PrecisionOrOverflow, "OASIS rep2 overflow");
            rep.is_grid = true;
            rep.cols = static_cast<std::int32_t>(xd + 2);
            rep.rows = 1;
            rep.col_dx = static_cast<std::int64_t>(xs);
            break;
        }
        case 3: {
            std::uint64_t yd = 0, ys = 0;
            if (!rd.read_uint(yd) || !rd.read_uint(ys)) return false;
            if (yd > 1000000) return rd.fail(FindingCode::PrecisionOrOverflow, "OASIS rep3 overflow");
            rep.is_grid = true;
            rep.cols = 1;
            rep.rows = static_cast<std::int32_t>(yd + 2);
            rep.row_dy = static_cast<std::int64_t>(ys);
            break;
        }
        case 8: {
            std::uint64_t nd = 0, md = 0;
            std::int64_t ndx = 0, ndy = 0, mdx = 0, mdy = 0;
            if (!rd.read_uint(nd) || !rd.read_uint(md) ||
                !rd.read_gdelta(ndx, ndy) || !rd.read_gdelta(mdx, mdy)) {
                return false;
            }
            if (nd > 1000000 || md > 1000000) {
                return rd.fail(FindingCode::PrecisionOrOverflow, "OASIS rep8 overflow");
            }
            rep.is_grid = true;
            rep.cols = static_cast<std::int32_t>(nd + 2);
            rep.rows = static_cast<std::int32_t>(md + 2);
            rep.col_dx = ndx;
            rep.col_dy = ndy;
            rep.row_dx = mdx;
            rep.row_dy = mdy;
            break;
        }
        case 9: {
            std::uint64_t d = 0;
            std::int64_t dx = 0, dy = 0;
            if (!rd.read_uint(d) || !rd.read_gdelta(dx, dy)) return false;
            if (d > 1000000) return rd.fail(FindingCode::PrecisionOrOverflow, "OASIS rep9 overflow");
            rep.is_grid = true;
            if (dx == 0 && dy != 0) {
                rep.cols = 1;
                rep.rows = static_cast<std::int32_t>(d + 2);
                rep.row_dx = dx;
                rep.row_dy = dy;
            } else {
                rep.cols = static_cast<std::int32_t>(d + 2);
                rep.rows = 1;
                rep.col_dx = dx;
                rep.col_dy = dy;
            }
            break;
        }
        case 10: {
            std::uint64_t d = 0;
            if (!rd.read_uint(d)) return false;
            if (d > 1000000) return rd.fail(FindingCode::PrecisionOrOverflow, "OASIS rep10 overflow");
            rep.offsets.push_back({0, 0});
            std::int64_t cx = 0, cy = 0;
            for (std::uint64_t i = 0; i < d + 1; ++i) {
                std::int64_t dx = 0, dy = 0;
                if (!rd.read_gdelta(dx, dy)) return false;
                cx += dx;
                cy += dy;
                rep.offsets.push_back({cx, cy});
            }
            break;
        }
        default:
            return rd.fail(FindingCode::CorruptedStream, "unsupported or invalid OASIS repetition type");
    }
    modal_rep = rep;
    out = std::move(rep);
    return true;
}

struct OasModalState {
    bool xy_absolute = true;
    std::int32_t layer = 0;
    std::int32_t datatype = 0;
    std::int32_t textlayer = 0;
    std::int32_t texttype = 0;
    std::int64_t geom_x = 0;
    std::int64_t geom_y = 0;
    std::int64_t geom_w = 0;
    std::int64_t geom_h = 0;
    std::int64_t text_x = 0;
    std::int64_t text_y = 0;
    std::int64_t place_x = 0;
    std::int64_t place_y = 0;
    std::string text_str;
    std::string place_cell;
    std::int64_t path_halfwidth = 0;
    std::int64_t path_start_ext = 0;
    std::int64_t path_end_ext = 0;
    bool path_start_halfw = false;
    bool path_end_halfw = false;
    std::vector<StreamPoint> poly_pts;
    std::vector<StreamPoint> path_pts;
    OasRepetition rep;
};

std::vector<StreamPoint> expand_rep_offsets(const OasRepetition& rep) {
    std::vector<StreamPoint> pts;
    if (rep.is_grid) {
        pts.reserve(static_cast<std::size_t>(rep.cols) * static_cast<std::size_t>(rep.rows));
        for (std::int32_t r = 0; r < rep.rows; ++r) {
            for (std::int32_t c = 0; c < rep.cols; ++c) {
                pts.push_back({c * rep.col_dx + r * rep.row_dx,
                               c * rep.col_dy + r * rep.row_dy});
            }
        }
    } else {
        pts = rep.offsets;
    }
    return pts;
}

}  // namespace

StreamWriteResult write_oasis_bytes(const StreamLibrary& library,
                                    std::int64_t grid_step_dbu,
                                    bool use_crc32) {
    StreamWriteResult res;
    res.format = StreamFormat::Oasis;
    res.findings = validate_stream_library(library, StreamFormat::Oasis, grid_step_dbu);
    if (!res.findings.empty()) return res;

    std::string out;
    out.reserve(4096);

    // 1. Magic header
    out.append(kOasisMagic.data(), kOasisMagic.size());

    // 2. START record (id=1): version "1.0", unit = dbu_per_um, offset-flag = 1 (table offsets in END)
    out.push_back(static_cast<char>(kOasStart));
    write_string(out, "1.0");
    write_real(out, static_cast<double>(library.dbu_per_um));
    write_uint(out, 1);

    // 3. Deterministic cell ordering
    std::vector<const StreamCell*> ordered_cells;
    ordered_cells.reserve(library.cells.size());
    for (const auto& cell : library.cells) ordered_cells.push_back(&cell);
    std::sort(ordered_cells.begin(), ordered_cells.end(),
              [](const StreamCell* a, const StreamCell* b) { return a->name < b->name; });

    for (const StreamCell* cell : ordered_cells) {
        // CELL record by inline name (id=14)
        out.push_back(static_cast<char>(kOasCellByName));
        write_string(out, cell->name);

        // Polygons / Rectangles
        for (const StreamPolygon& poly : cell->polygons) {
            std::int64_t rx = 0, ry = 0, rw = 0, rh = 0;
            if (try_as_rectangle(poly, rx, ry, rw, rh)) {
                // RECTANGLE (id=20): info-byte S W H X Y R D L
                const bool square = (rw == rh);
                std::uint8_t info = 0x01u | 0x02u | 0x08u | 0x10u | 0x40u;  // L D Y X W
                if (square) info |= 0x80u;                                  // S
                else info |= 0x20u;                                         // H
                out.push_back(static_cast<char>(kOasRectangle));
                out.push_back(static_cast<char>(info));
                write_uint(out, static_cast<std::uint64_t>(poly.layer));
                write_uint(out, static_cast<std::uint64_t>(poly.datatype));
                write_uint(out, static_cast<std::uint64_t>(rw));
                if (!square) write_uint(out, static_cast<std::uint64_t>(rh));
                write_sint(out, rx);
                write_sint(out, ry);
            } else {
                // POLYGON (id=21): info-byte 0 0 P X Y R D L
                std::vector<StreamPoint> open = poly.points;
                if (open.size() >= 2 && open.front() == open.back()) open.pop_back();
                const std::uint8_t info = 0x01u | 0x02u | 0x08u | 0x10u | 0x20u;  // L D Y X P
                out.push_back(static_cast<char>(kOasPolygon));
                out.push_back(static_cast<char>(info));
                write_uint(out, static_cast<std::uint64_t>(poly.layer));
                write_uint(out, static_cast<std::uint64_t>(poly.datatype));
                write_point_list_gdelta(out, open);
                write_sint(out, open.front().x);
                write_sint(out, open.front().y);
            }
        }

        // Paths
        for (const StreamPath& path : cell->paths) {
            // PATH (id=22): info-byte E W P X Y R D L
            const std::uint8_t info = 0x01u | 0x02u | 0x08u | 0x10u | 0x20u | 0x40u | 0x80u;
            out.push_back(static_cast<char>(kOasPath));
            out.push_back(static_cast<char>(info));
            write_uint(out, static_cast<std::uint64_t>(path.layer));
            write_uint(out, static_cast<std::uint64_t>(path.datatype));
            write_uint(out, static_cast<std::uint64_t>(path.width_dbu / 2));
            // Extension scheme: 0x05 = flush/flush (01 01), 0x0A = half-width/half-width (10 10)
            const std::uint8_t ext_scheme =
                (path.end_type == PathEndType::Flush) ? 0x05u : 0x0Au;
            out.push_back(static_cast<char>(ext_scheme));
            write_point_list_gdelta(out, path.points);
            write_sint(out, path.points.front().x);
            write_sint(out, path.points.front().y);
        }

        // SREF -> PLACEMENT (id=17 orthogonal mag=1, else id=18)
        for (const StreamInstance& inst : cell->instances) {
            const int ortho = exact_orthogonal_angle_code(inst.transform.angle_deg);
            const bool unit_mag = std::fabs(inst.transform.magnification - 1.0) < 1e-12;
            if (ortho >= 0 && unit_mag) {
                // id=17: C(7) N(6)=0 X(5) Y(4) R(3)=0 A1(2) A0(1) F(0)
                const std::uint8_t info =
                    static_cast<std::uint8_t>(0x80u | 0x20u | 0x10u |
                                              (static_cast<unsigned>(ortho) << 1) |
                                              (inst.transform.mirror_x ? 1u : 0u));
                out.push_back(static_cast<char>(kOasPlacement));
                out.push_back(static_cast<char>(info));
                write_string(out, inst.cell_name);
                write_sint(out, inst.transform.x_dbu);
                write_sint(out, inst.transform.y_dbu);
            } else {
                // id=18: C(7) N(6)=0 X(5) Y(4) R(3)=0 M(2) A(1) F(0)
                const double angle = normalize_angle_deg(inst.transform.angle_deg);
                const bool has_m = !unit_mag;
                const bool has_a = std::fabs(angle) > 1e-9;
                const std::uint8_t info =
                    static_cast<std::uint8_t>(0x80u | 0x20u | 0x10u |
                                              (has_m ? 0x04u : 0u) |
                                              (has_a ? 0x02u : 0u) |
                                              (inst.transform.mirror_x ? 1u : 0u));
                out.push_back(static_cast<char>(kOasPlacementTransformed));
                out.push_back(static_cast<char>(info));
                write_string(out, inst.cell_name);
                if (has_m) write_real(out, inst.transform.magnification);
                if (has_a) write_real(out, angle);
                write_sint(out, inst.transform.x_dbu);
                write_sint(out, inst.transform.y_dbu);
            }
        }

        // AREF -> PLACEMENT + REPETITION
        for (const StreamArrayRef& arr : cell->arrays) {
            const bool is_multi = (arr.cols > 1 || arr.rows > 1);
            const int ortho = exact_orthogonal_angle_code(arr.transform.angle_deg);
            const bool unit_mag = std::fabs(arr.transform.magnification - 1.0) < 1e-12;
            if (ortho >= 0 && unit_mag) {
                const std::uint8_t info =
                    static_cast<std::uint8_t>(0x80u | 0x20u | 0x10u |
                                              (is_multi ? 0x08u : 0u) |
                                              (static_cast<unsigned>(ortho) << 1) |
                                              (arr.transform.mirror_x ? 1u : 0u));
                out.push_back(static_cast<char>(kOasPlacement));
                out.push_back(static_cast<char>(info));
                write_string(out, arr.cell_name);
                write_sint(out, arr.transform.x_dbu);
                write_sint(out, arr.transform.y_dbu);
                if (is_multi) write_array_repetition(out, arr);
            } else {
                const double angle = normalize_angle_deg(arr.transform.angle_deg);
                const bool has_m = !unit_mag;
                const bool has_a = std::fabs(angle) > 1e-9;
                const std::uint8_t info =
                    static_cast<std::uint8_t>(0x80u | 0x20u | 0x10u |
                                              (is_multi ? 0x08u : 0u) |
                                              (has_m ? 0x04u : 0u) |
                                              (has_a ? 0x02u : 0u) |
                                              (arr.transform.mirror_x ? 1u : 0u));
                out.push_back(static_cast<char>(kOasPlacementTransformed));
                out.push_back(static_cast<char>(info));
                write_string(out, arr.cell_name);
                if (has_m) write_real(out, arr.transform.magnification);
                if (has_a) write_real(out, angle);
                write_sint(out, arr.transform.x_dbu);
                write_sint(out, arr.transform.y_dbu);
                if (is_multi) write_array_repetition(out, arr);
            }
        }

        // TEXT (id=19): info-byte 0 C(6) N(5)=0 X(4) Y(3) R(2)=0 T(1) L(0)
        for (const StreamText& txt : cell->texts) {
            const std::uint8_t info = 0x40u | 0x10u | 0x08u | 0x02u | 0x01u;
            out.push_back(static_cast<char>(kOasText));
            out.push_back(static_cast<char>(info));
            write_string(out, txt.text);
            write_uint(out, static_cast<std::uint64_t>(txt.layer));
            write_uint(out, static_cast<std::uint64_t>(txt.texttype));
            write_sint(out, txt.transform.x_dbu);
            write_sint(out, txt.transform.y_dbu);
        }
    }

    // 4. END record (id=2): strictly 256 bytes per SEMI P39 Section 6.2
    out.push_back(static_cast<char>(kOasEnd));
    // 12 table-offset zero u-ints (offset-flag was 1 in START)
    for (int i = 0; i < 12; ++i) write_uint(out, 0);
    // Remaining bytes before validation scheme + signature:
    // With CRC32: 1 (id) + 12 (offsets) + 2 (len varint for 236) + 236 (pad) + 1 (scheme) + 4 (crc) = 256.
    // Without CRC32: 1 (id) + 12 (offsets) + 2 (len varint for 240) + 240 (pad) + 1 (scheme) = 256.
    const std::size_t pad_len = use_crc32 ? 236u : 240u;
    write_uint(out, pad_len);
    out.append(pad_len, '\0');
    if (use_crc32) {
        write_uint(out, 1);  // validation-scheme = 1 (CRC32)
        const std::uint32_t crc = ieee_crc32(reinterpret_cast<const std::uint8_t*>(out.data()), out.size());
        write_u32_le(out, crc);
    } else {
        write_uint(out, 0);  // validation-scheme = 0 (none)
    }

    res.ok = true;
    res.stream_sha256 = kr::input_sha256(out);
    res.stats = compute_stream_stats(library);
    res.bytes = std::move(out);
    return res;
}

StreamReadResult read_oasis_bytes(std::string_view bytes) {
    StreamReadResult res;
    res.format = StreamFormat::Oasis;
    res.stream_bytes = bytes.size();
    res.stream_sha256 = kr::input_sha256(bytes);

    auto fail = [&](FindingCode code, const std::string& cell, const std::string& subject,
                    const std::string& msg) -> StreamReadResult {
        res.ok = false;
        res.findings.push_back({code, FindingSeverity::Error, cell, subject, msg});
        return res;
    };

    if (bytes.size() < kOasisMagic.size() + 256) {
        return fail(FindingCode::TruncatedStream, "", "MAGIC",
                    "OASIS stream is shorter than required magic + 256-byte END record");
    }
    if (bytes.size() > kMaxStreamBytes) {
        return fail(FindingCode::CorruptedStream, "", "stream",
                    "OASIS stream exceeds maximum allowed size");
    }
    if (bytes.substr(0, kOasisMagic.size()) != kOasisMagic) {
        return fail(FindingCode::CorruptedStream, "", "MAGIC",
                    "invalid OASIS magic header (expected %SEMI-OASIS\\r\\n)");
    }

    OasReader rd;
    rd.data = reinterpret_cast<const std::uint8_t*>(bytes.data());
    rd.size = bytes.size();
    rd.pos = kOasisMagic.size();

    bool seen_start = false;
    bool seen_end = false;
    std::uint64_t offset_flag = 0;

    std::map<std::uint64_t, std::string> cellname_table;
    std::map<std::uint64_t, std::string> textstring_table;
    std::uint64_t next_cellname_id = 0;
    std::uint64_t next_textstring_id = 0;

    bool in_cell = false;
    StreamCell cur_cell;
    OasModalState modal;

    auto flush_cell = [&]() {
        if (in_cell) {
            res.library.cells.push_back(std::move(cur_cell));
            cur_cell = StreamCell{};
            in_cell = false;
        }
    };

    while (rd.pos < rd.size) {
        const std::size_t rec_start = rd.pos;
        std::uint8_t rec_id = 0;
        if (!rd.read_byte(rec_id)) {
            return fail(rd.err_code, cur_cell.name, "record", rd.err_msg);
        }

        if (seen_end) {
            return fail(FindingCode::CorruptedStream, "", "END",
                        "unexpected trailing bytes after OASIS END record");
        }

        if (rec_id == kOasPad) continue;

        if (!seen_start) {
            if (rec_id != kOasStart) {
                return fail(FindingCode::CorruptedStream, "", "START",
                            "first OASIS record after magic must be START (1)");
            }
            std::string version;
            double unit = 0.0;
            if (!rd.read_string(version) || !rd.read_real(unit) || !rd.read_uint(offset_flag)) {
                return fail(rd.err_code, "", "START", rd.err_msg);
            }
            if (version != "1.0") {
                return fail(FindingCode::CorruptedStream, "", "START",
                            "unsupported OASIS version: " + version);
            }
            if (!std::isfinite(unit) || unit <= 0.0) {
                return fail(FindingCode::PrecisionOrOverflow, "", "START",
                            "OASIS START unit must be positive and finite");
            }
            const std::int64_t dbu_per_um = static_cast<std::int64_t>(std::llround(unit));
            if (dbu_per_um <= 0 ||
                std::fabs(unit - static_cast<double>(dbu_per_um)) / unit > 1e-6) {
                return fail(FindingCode::PrecisionOrOverflow, "", "START",
                            "OASIS START unit is not an exact integer DBU/um");
            }
            if (offset_flag == 0) {
                for (int i = 0; i < 12; ++i) {
                    std::uint64_t dummy = 0;
                    if (!rd.read_uint(dummy)) {
                        return fail(rd.err_code, "", "START", rd.err_msg);
                    }
                }
            } else if (offset_flag != 1) {
                return fail(FindingCode::CorruptedStream, "", "START",
                            "invalid OASIS offset-flag (must be 0 or 1)");
            }
            res.library.dbu_per_um = dbu_per_um;
            res.library.user_unit_um = 1.0;
            seen_start = true;
            continue;
        }

        switch (rec_id) {
            case kOasEnd: {
                flush_cell();
                if (offset_flag == 1) {
                    for (int i = 0; i < 12; ++i) {
                        std::uint64_t dummy = 0;
                        if (!rd.read_uint(dummy)) {
                            return fail(rd.err_code, "", "END", rd.err_msg);
                        }
                    }
                }
                std::string pad_str;
                std::uint64_t val_scheme = 0;
                if (!rd.read_string(pad_str) || !rd.read_uint(val_scheme)) {
                    return fail(rd.err_code, "", "END", rd.err_msg);
                }
                const std::size_t crc_input_len = rd.pos;
                if (val_scheme == 1 || val_scheme == 2) {
                    if (rd.size - rd.pos < 4) {
                        return fail(FindingCode::TruncatedStream, "", "END",
                                    "truncated OASIS validation signature");
                    }
                    const std::uint32_t expected =
                        static_cast<std::uint32_t>(rd.data[rd.pos]) |
                        (static_cast<std::uint32_t>(rd.data[rd.pos + 1]) << 8) |
                        (static_cast<std::uint32_t>(rd.data[rd.pos + 2]) << 16) |
                        (static_cast<std::uint32_t>(rd.data[rd.pos + 3]) << 24);
                    rd.pos += 4;
                    const std::uint32_t actual =
                        (val_scheme == 1) ? ieee_crc32(rd.data, crc_input_len)
                                          : checksum32(rd.data, crc_input_len);
                    if (actual != expected) {
                        return fail(FindingCode::CorruptedStream, "", "END",
                                    "OASIS END integrity checksum/CRC32 mismatch");
                    }
                } else if (val_scheme != 0) {
                    return fail(FindingCode::CorruptedStream, "", "END",
                                "invalid OASIS validation scheme");
                }
                if (rd.pos - rec_start != 256u) {
                    return fail(FindingCode::CorruptedStream, "", "END",
                                "OASIS END record must be exactly 256 bytes");
                }
                seen_end = true;
                break;
            }

            case kOasCellNameImplicit: {
                std::string name;
                if (!rd.read_string(name)) return fail(rd.err_code, "", "CELLNAME", rd.err_msg);
                cellname_table[next_cellname_id++] = std::move(name);
                break;
            }
            case kOasCellNameExplicit: {
                std::string name;
                std::uint64_t id = 0;
                if (!rd.read_string(name) || !rd.read_uint(id)) {
                    return fail(rd.err_code, "", "CELLNAME", rd.err_msg);
                }
                cellname_table[id] = std::move(name);
                break;
            }
            case kOasTextStringImplicit: {
                std::string s;
                if (!rd.read_string(s)) return fail(rd.err_code, "", "TEXTSTRING", rd.err_msg);
                textstring_table[next_textstring_id++] = std::move(s);
                break;
            }
            case kOasTextStringExplicit: {
                std::string s;
                std::uint64_t id = 0;
                if (!rd.read_string(s) || !rd.read_uint(id)) {
                    return fail(rd.err_code, "", "TEXTSTRING", rd.err_msg);
                }
                textstring_table[id] = std::move(s);
                break;
            }
            case kOasPropNameImplicit:
            case kOasPropStringImplicit: {
                std::string s;
                if (!rd.read_string(s)) return fail(rd.err_code, "", "PROP", rd.err_msg);
                break;
            }
            case kOasPropNameExplicit:
            case kOasPropStringExplicit: {
                std::string s;
                std::uint64_t id = 0;
                if (!rd.read_string(s) || !rd.read_uint(id)) {
                    return fail(rd.err_code, "", "PROP", rd.err_msg);
                }
                break;
            }
            case kOasLayerName1:
            case kOasLayerName2: {
                std::string s;
                if (!rd.read_string(s)) return fail(rd.err_code, "", "LAYERNAME", rd.err_msg);
                // Interval specifications for layer and datatype (2 intervals)
                for (int k = 0; k < 2; ++k) {
                    std::uint64_t itype = 0;
                    if (!rd.read_uint(itype)) return fail(rd.err_code, "", "LAYERNAME", rd.err_msg);
                    if (itype == 1 || itype == 2 || itype == 3) {
                        std::uint64_t v = 0;
                        if (!rd.read_uint(v)) return fail(rd.err_code, "", "LAYERNAME", rd.err_msg);
                    } else if (itype == 4) {
                        std::uint64_t a = 0, b = 0;
                        if (!rd.read_uint(a) || !rd.read_uint(b)) {
                            return fail(rd.err_code, "", "LAYERNAME", rd.err_msg);
                        }
                    }
                }
                break;
            }

            case kOasCellByRef: {
                flush_cell();
                std::uint64_t ref = 0;
                if (!rd.read_uint(ref)) return fail(rd.err_code, "", "CELL", rd.err_msg);
                auto it = cellname_table.find(ref);
                if (it == cellname_table.end() || it->second.empty()) {
                    return fail(FindingCode::MissingCellReference, "", "CELL",
                                "OASIS CELL reference ID not found in CELLNAME table");
                }
                cur_cell = StreamCell{};
                cur_cell.name = it->second;
                in_cell = true;
                modal = OasModalState{};
                break;
            }
            case kOasCellByName: {
                flush_cell();
                std::string name;
                if (!rd.read_string(name)) return fail(rd.err_code, "", "CELL", rd.err_msg);
                if (name.empty()) {
                    return fail(FindingCode::CorruptedStream, "", "CELL", "empty OASIS CELL name");
                }
                cur_cell = StreamCell{};
                cur_cell.name = std::move(name);
                in_cell = true;
                modal = OasModalState{};
                break;
            }

            case kOasXyAbsolute:
                modal.xy_absolute = true;
                break;
            case kOasXyRelative:
                modal.xy_absolute = false;
                break;

            case kOasRectangle: {
                if (!in_cell) {
                    return fail(FindingCode::CorruptedStream, "", "RECTANGLE",
                                "RECTANGLE outside CELL");
                }
                std::uint8_t info = 0;
                if (!rd.read_byte(info)) return fail(rd.err_code, cur_cell.name, "RECTANGLE", rd.err_msg);
                const bool s_flag = (info & 0x80u) != 0;
                const bool w_flag = (info & 0x40u) != 0;
                const bool h_flag = (info & 0x20u) != 0;
                const bool x_flag = (info & 0x10u) != 0;
                const bool y_flag = (info & 0x08u) != 0;
                const bool r_flag = (info & 0x04u) != 0;
                const bool d_flag = (info & 0x02u) != 0;
                const bool l_flag = (info & 0x01u) != 0;

                if (l_flag) {
                    std::uint64_t l = 0;
                    if (!rd.read_uint(l)) return fail(rd.err_code, cur_cell.name, "RECTANGLE", rd.err_msg);
                    if (l > static_cast<std::uint64_t>(std::numeric_limits<std::int32_t>::max())) {
                        return fail(FindingCode::UnmappedLayerDatatype, cur_cell.name, "RECTANGLE",
                                    "layer exceeds int32");
                    }
                    modal.layer = static_cast<std::int32_t>(l);
                }
                if (d_flag) {
                    std::uint64_t d = 0;
                    if (!rd.read_uint(d)) return fail(rd.err_code, cur_cell.name, "RECTANGLE", rd.err_msg);
                    if (d > static_cast<std::uint64_t>(std::numeric_limits<std::int32_t>::max())) {
                        return fail(FindingCode::UnmappedLayerDatatype, cur_cell.name, "RECTANGLE",
                                    "datatype exceeds int32");
                    }
                    modal.datatype = static_cast<std::int32_t>(d);
                }
                if (w_flag) {
                    std::uint64_t w = 0;
                    if (!rd.read_uint(w)) return fail(rd.err_code, cur_cell.name, "RECTANGLE", rd.err_msg);
                    modal.geom_w = static_cast<std::int64_t>(w);
                }
                if (s_flag) {
                    modal.geom_h = modal.geom_w;
                } else if (h_flag) {
                    std::uint64_t h = 0;
                    if (!rd.read_uint(h)) return fail(rd.err_code, cur_cell.name, "RECTANGLE", rd.err_msg);
                    modal.geom_h = static_cast<std::int64_t>(h);
                }
                if (x_flag) {
                    std::int64_t x = 0;
                    if (!rd.read_sint(x)) return fail(rd.err_code, cur_cell.name, "RECTANGLE", rd.err_msg);
                    modal.geom_x = modal.xy_absolute ? x : (modal.geom_x + x);
                }
                if (y_flag) {
                    std::int64_t y = 0;
                    if (!rd.read_sint(y)) return fail(rd.err_code, cur_cell.name, "RECTANGLE", rd.err_msg);
                    modal.geom_y = modal.xy_absolute ? y : (modal.geom_y + y);
                }
                if (modal.geom_w <= 0 || modal.geom_h <= 0) {
                    return fail(FindingCode::PrecisionOrOverflow, cur_cell.name, "RECTANGLE",
                                "RECTANGLE width/height must be positive");
                }
                std::vector<StreamPoint> offsets = {{0, 0}};
                if (r_flag) {
                    OasRepetition rep;
                    if (!read_repetition(rd, modal.rep, rep)) {
                        return fail(rd.err_code, cur_cell.name, "RECTANGLE", rd.err_msg);
                    }
                    offsets = expand_rep_offsets(rep);
                }
                for (const StreamPoint& off : offsets) {
                    const std::int64_t x0 = modal.geom_x + off.x;
                    const std::int64_t y0 = modal.geom_y + off.y;
                    StreamPolygon poly;
                    poly.layer = modal.layer;
                    poly.datatype = modal.datatype;
                    poly.points = {{x0, y0},
                                   {x0 + modal.geom_w, y0},
                                   {x0 + modal.geom_w, y0 + modal.geom_h},
                                   {x0, y0 + modal.geom_h}};
                    cur_cell.polygons.push_back(std::move(poly));
                }
                break;
            }

            case kOasPolygon: {
                if (!in_cell) {
                    return fail(FindingCode::CorruptedStream, "", "POLYGON",
                                "POLYGON outside CELL");
                }
                std::uint8_t info = 0;
                if (!rd.read_byte(info)) return fail(rd.err_code, cur_cell.name, "POLYGON", rd.err_msg);
                const bool p_flag = (info & 0x20u) != 0;
                const bool x_flag = (info & 0x10u) != 0;
                const bool y_flag = (info & 0x08u) != 0;
                const bool r_flag = (info & 0x04u) != 0;
                const bool d_flag = (info & 0x02u) != 0;
                const bool l_flag = (info & 0x01u) != 0;

                if (l_flag) {
                    std::uint64_t l = 0;
                    if (!rd.read_uint(l)) return fail(rd.err_code, cur_cell.name, "POLYGON", rd.err_msg);
                    modal.layer = static_cast<std::int32_t>(l);
                }
                if (d_flag) {
                    std::uint64_t d = 0;
                    if (!rd.read_uint(d)) return fail(rd.err_code, cur_cell.name, "POLYGON", rd.err_msg);
                    modal.datatype = static_cast<std::int32_t>(d);
                }
                if (p_flag) {
                    if (!rd.read_point_list(modal.poly_pts)) {
                        return fail(rd.err_code, cur_cell.name, "POLYGON", rd.err_msg);
                    }
                }
                if (x_flag) {
                    std::int64_t x = 0;
                    if (!rd.read_sint(x)) return fail(rd.err_code, cur_cell.name, "POLYGON", rd.err_msg);
                    modal.geom_x = modal.xy_absolute ? x : (modal.geom_x + x);
                }
                if (y_flag) {
                    std::int64_t y = 0;
                    if (!rd.read_sint(y)) return fail(rd.err_code, cur_cell.name, "POLYGON", rd.err_msg);
                    modal.geom_y = modal.xy_absolute ? y : (modal.geom_y + y);
                }
                if (modal.poly_pts.size() < 3) {
                    return fail(FindingCode::CorruptedStream, cur_cell.name, "POLYGON",
                                "POLYGON has < 3 vertices");
                }
                std::vector<StreamPoint> offsets = {{0, 0}};
                if (r_flag) {
                    OasRepetition rep;
                    if (!read_repetition(rd, modal.rep, rep)) {
                        return fail(rd.err_code, cur_cell.name, "POLYGON", rd.err_msg);
                    }
                    offsets = expand_rep_offsets(rep);
                }
                for (const StreamPoint& off : offsets) {
                    StreamPolygon poly;
                    poly.layer = modal.layer;
                    poly.datatype = modal.datatype;
                    poly.points.reserve(modal.poly_pts.size());
                    for (const StreamPoint& rp : modal.poly_pts) {
                        poly.points.push_back({modal.geom_x + off.x + rp.x,
                                               modal.geom_y + off.y + rp.y});
                    }
                    if (poly.points.size() >= 2 && poly.points.front() == poly.points.back()) {
                        poly.points.pop_back();
                    }
                    cur_cell.polygons.push_back(std::move(poly));
                }
                break;
            }

            case kOasPath: {
                if (!in_cell) {
                    return fail(FindingCode::CorruptedStream, "", "PATH", "PATH outside CELL");
                }
                std::uint8_t info = 0;
                if (!rd.read_byte(info)) return fail(rd.err_code, cur_cell.name, "PATH", rd.err_msg);
                const bool e_flag = (info & 0x80u) != 0;
                const bool w_flag = (info & 0x40u) != 0;
                const bool p_flag = (info & 0x20u) != 0;
                const bool x_flag = (info & 0x10u) != 0;
                const bool y_flag = (info & 0x08u) != 0;
                const bool r_flag = (info & 0x04u) != 0;
                const bool d_flag = (info & 0x02u) != 0;
                const bool l_flag = (info & 0x01u) != 0;

                if (l_flag) {
                    std::uint64_t l = 0;
                    if (!rd.read_uint(l)) return fail(rd.err_code, cur_cell.name, "PATH", rd.err_msg);
                    modal.layer = static_cast<std::int32_t>(l);
                }
                if (d_flag) {
                    std::uint64_t d = 0;
                    if (!rd.read_uint(d)) return fail(rd.err_code, cur_cell.name, "PATH", rd.err_msg);
                    modal.datatype = static_cast<std::int32_t>(d);
                }
                if (w_flag) {
                    std::uint64_t hw = 0;
                    if (!rd.read_uint(hw)) return fail(rd.err_code, cur_cell.name, "PATH", rd.err_msg);
                    modal.path_halfwidth = static_cast<std::int64_t>(hw);
                }
                if (e_flag) {
                    std::uint8_t ext = 0;
                    if (!rd.read_byte(ext)) return fail(rd.err_code, cur_cell.name, "PATH", rd.err_msg);
                    const unsigned ss = (ext >> 2) & 3u;
                    const unsigned ee = ext & 3u;
                    if (ss == 1) { modal.path_start_halfw = false; modal.path_start_ext = 0; }
                    else if (ss == 2) { modal.path_start_halfw = true; }
                    else if (ss == 3) {
                        modal.path_start_halfw = false;
                        if (!rd.read_sint(modal.path_start_ext)) {
                            return fail(rd.err_code, cur_cell.name, "PATH", rd.err_msg);
                        }
                    }
                    if (ee == 1) { modal.path_end_halfw = false; modal.path_end_ext = 0; }
                    else if (ee == 2) { modal.path_end_halfw = true; }
                    else if (ee == 3) {
                        modal.path_end_halfw = false;
                        if (!rd.read_sint(modal.path_end_ext)) {
                            return fail(rd.err_code, cur_cell.name, "PATH", rd.err_msg);
                        }
                    }
                }
                if (p_flag) {
                    if (!rd.read_point_list(modal.path_pts)) {
                        return fail(rd.err_code, cur_cell.name, "PATH", rd.err_msg);
                    }
                }
                if (x_flag) {
                    std::int64_t x = 0;
                    if (!rd.read_sint(x)) return fail(rd.err_code, cur_cell.name, "PATH", rd.err_msg);
                    modal.geom_x = modal.xy_absolute ? x : (modal.geom_x + x);
                }
                if (y_flag) {
                    std::int64_t y = 0;
                    if (!rd.read_sint(y)) return fail(rd.err_code, cur_cell.name, "PATH", rd.err_msg);
                    modal.geom_y = modal.xy_absolute ? y : (modal.geom_y + y);
                }
                if (modal.path_halfwidth <= 0 || modal.path_pts.size() < 2) {
                    return fail(FindingCode::CorruptedStream, cur_cell.name, "PATH",
                                "PATH missing positive half-width or >= 2 points");
                }
                std::vector<StreamPoint> offsets = {{0, 0}};
                if (r_flag) {
                    OasRepetition rep;
                    if (!read_repetition(rd, modal.rep, rep)) {
                        return fail(rd.err_code, cur_cell.name, "PATH", rd.err_msg);
                    }
                    offsets = expand_rep_offsets(rep);
                }
                const bool is_hw = (modal.path_start_halfw && modal.path_end_halfw) ||
                                   (modal.path_start_ext == modal.path_halfwidth &&
                                    modal.path_end_ext == modal.path_halfwidth);
                for (const StreamPoint& off : offsets) {
                    StreamPath path;
                    path.layer = modal.layer;
                    path.datatype = modal.datatype;
                    path.width_dbu = modal.path_halfwidth * 2;
                    path.end_type = is_hw ? PathEndType::HalfWidth : PathEndType::Flush;
                    path.points.reserve(modal.path_pts.size());
                    for (const StreamPoint& rp : modal.path_pts) {
                        path.points.push_back({modal.geom_x + off.x + rp.x,
                                               modal.geom_y + off.y + rp.y});
                    }
                    cur_cell.paths.push_back(std::move(path));
                }
                break;
            }

            case kOasText: {
                if (!in_cell) {
                    return fail(FindingCode::CorruptedStream, "", "TEXT", "TEXT outside CELL");
                }
                std::uint8_t info = 0;
                if (!rd.read_byte(info)) return fail(rd.err_code, cur_cell.name, "TEXT", rd.err_msg);
                const bool c_flag = (info & 0x40u) != 0;
                const bool n_flag = (info & 0x20u) != 0;
                const bool x_flag = (info & 0x10u) != 0;
                const bool y_flag = (info & 0x08u) != 0;
                const bool r_flag = (info & 0x04u) != 0;
                const bool t_flag = (info & 0x02u) != 0;
                const bool l_flag = (info & 0x01u) != 0;

                if (c_flag) {
                    if (n_flag) {
                        std::uint64_t ref = 0;
                        if (!rd.read_uint(ref)) return fail(rd.err_code, cur_cell.name, "TEXT", rd.err_msg);
                        auto it = textstring_table.find(ref);
                        if (it == textstring_table.end()) {
                            return fail(FindingCode::CorruptedStream, cur_cell.name, "TEXT",
                                        "unknown OASIS TEXTSTRING reference");
                        }
                        modal.text_str = it->second;
                    } else {
                        if (!rd.read_string(modal.text_str)) {
                            return fail(rd.err_code, cur_cell.name, "TEXT", rd.err_msg);
                        }
                    }
                }
                if (l_flag) {
                    std::uint64_t l = 0;
                    if (!rd.read_uint(l)) return fail(rd.err_code, cur_cell.name, "TEXT", rd.err_msg);
                    modal.textlayer = static_cast<std::int32_t>(l);
                }
                if (t_flag) {
                    std::uint64_t t = 0;
                    if (!rd.read_uint(t)) return fail(rd.err_code, cur_cell.name, "TEXT", rd.err_msg);
                    modal.texttype = static_cast<std::int32_t>(t);
                }
                if (x_flag) {
                    std::int64_t x = 0;
                    if (!rd.read_sint(x)) return fail(rd.err_code, cur_cell.name, "TEXT", rd.err_msg);
                    modal.text_x = modal.xy_absolute ? x : (modal.text_x + x);
                }
                if (y_flag) {
                    std::int64_t y = 0;
                    if (!rd.read_sint(y)) return fail(rd.err_code, cur_cell.name, "TEXT", rd.err_msg);
                    modal.text_y = modal.xy_absolute ? y : (modal.text_y + y);
                }
                std::vector<StreamPoint> offsets = {{0, 0}};
                if (r_flag) {
                    OasRepetition rep;
                    if (!read_repetition(rd, modal.rep, rep)) {
                        return fail(rd.err_code, cur_cell.name, "TEXT", rd.err_msg);
                    }
                    offsets = expand_rep_offsets(rep);
                }
                for (const StreamPoint& off : offsets) {
                    StreamText txt;
                    txt.layer = modal.textlayer;
                    txt.texttype = modal.texttype;
                    txt.text = modal.text_str;
                    txt.transform.x_dbu = modal.text_x + off.x;
                    txt.transform.y_dbu = modal.text_y + off.y;
                    cur_cell.texts.push_back(std::move(txt));
                }
                break;
            }

            case kOasPlacement:
            case kOasPlacementTransformed: {
                if (!in_cell) {
                    return fail(FindingCode::CorruptedStream, "", "PLACEMENT",
                                "PLACEMENT outside CELL");
                }
                std::uint8_t info = 0;
                if (!rd.read_byte(info)) {
                    return fail(rd.err_code, cur_cell.name, "PLACEMENT", rd.err_msg);
                }
                const bool c_flag = (info & 0x80u) != 0;
                const bool n_flag = (info & 0x40u) != 0;
                const bool x_flag = (info & 0x20u) != 0;
                const bool y_flag = (info & 0x10u) != 0;
                const bool r_flag = (info & 0x08u) != 0;
                const bool flip = (info & 0x01u) != 0;

                if (c_flag) {
                    if (n_flag) {
                        std::uint64_t ref = 0;
                        if (!rd.read_uint(ref)) {
                            return fail(rd.err_code, cur_cell.name, "PLACEMENT", rd.err_msg);
                        }
                        auto it = cellname_table.find(ref);
                        if (it == cellname_table.end()) {
                            return fail(FindingCode::MissingCellReference, cur_cell.name, "PLACEMENT",
                                        "unknown OASIS CELLNAME reference in PLACEMENT");
                        }
                        modal.place_cell = it->second;
                    } else {
                        if (!rd.read_string(modal.place_cell)) {
                            return fail(rd.err_code, cur_cell.name, "PLACEMENT", rd.err_msg);
                        }
                    }
                }
                double mag = 1.0;
                double angle = 0.0;
                if (rec_id == kOasPlacement) {
                    const unsigned aa = (info >> 1) & 3u;
                    angle = static_cast<double>(aa) * 90.0;
                } else {
                    const bool m_flag = (info & 0x04u) != 0;
                    const bool a_flag = (info & 0x02u) != 0;
                    if (m_flag) {
                        if (!rd.read_real(mag)) {
                            return fail(rd.err_code, cur_cell.name, "PLACEMENT", rd.err_msg);
                        }
                        if (!std::isfinite(mag) || mag <= 0.0) {
                            return fail(FindingCode::PrecisionOrOverflow, cur_cell.name, "PLACEMENT",
                                        "non-positive OASIS placement magnification");
                        }
                    }
                    if (a_flag) {
                        if (!rd.read_real(angle)) {
                            return fail(rd.err_code, cur_cell.name, "PLACEMENT", rd.err_msg);
                        }
                        angle = normalize_angle_deg(angle);
                    }
                }
                if (x_flag) {
                    std::int64_t x = 0;
                    if (!rd.read_sint(x)) return fail(rd.err_code, cur_cell.name, "PLACEMENT", rd.err_msg);
                    modal.place_x = modal.xy_absolute ? x : (modal.place_x + x);
                }
                if (y_flag) {
                    std::int64_t y = 0;
                    if (!rd.read_sint(y)) return fail(rd.err_code, cur_cell.name, "PLACEMENT", rd.err_msg);
                    modal.place_y = modal.xy_absolute ? y : (modal.place_y + y);
                }
                StreamTransform tf;
                tf.x_dbu = modal.place_x;
                tf.y_dbu = modal.place_y;
                tf.mirror_x = flip;
                tf.angle_deg = angle;
                tf.magnification = mag;

                if (r_flag) {
                    OasRepetition rep;
                    if (!read_repetition(rd, modal.rep, rep)) {
                        return fail(rd.err_code, cur_cell.name, "PLACEMENT", rd.err_msg);
                    }
                    if (rep.is_grid) {
                        StreamArrayRef arr;
                        arr.cell_name = modal.place_cell;
                        arr.transform = tf;
                        arr.cols = rep.cols;
                        arr.rows = rep.rows;
                        arr.col_step_x_dbu = rep.col_dx;
                        arr.col_step_y_dbu = rep.col_dy;
                        arr.row_step_x_dbu = rep.row_dx;
                        arr.row_step_y_dbu = rep.row_dy;
                        cur_cell.arrays.push_back(std::move(arr));
                    } else {
                        for (const StreamPoint& off : rep.offsets) {
                            StreamTransform itf = tf;
                            itf.x_dbu += off.x;
                            itf.y_dbu += off.y;
                            cur_cell.instances.push_back({modal.place_cell, itf});
                        }
                    }
                } else {
                    cur_cell.instances.push_back({modal.place_cell, tf});
                }
                break;
            }

            case kOasLastProperty:
                break;

            case kOasProperty:
                return fail(FindingCode::CorruptedStream, cur_cell.name, "PROPERTY",
                            "unexpected OASIS PROPERTY record in clean-room stream");

            case kOasCblock:
                return fail(FindingCode::CorruptedStream, cur_cell.name, "CBLOCK",
                            "compressed OASIS CBLOCK streams are unsupported; export uncompressed OASIS");

            default:
                return fail(FindingCode::CorruptedStream, cur_cell.name, "record",
                            "unknown or invalid OASIS record ID");
        }
    }

    if (!seen_start || !seen_end) {
        return fail(FindingCode::TruncatedStream, cur_cell.name, "END",
                    "incomplete OASIS stream (missing START or END record)");
    }

    // Infer top cell(s): unique root not referenced by any placement/array.
    std::set<std::string> referenced;
    for (const auto& cell : res.library.cells) {
        for (const auto& inst : cell.instances) referenced.insert(inst.cell_name);
        for (const auto& arr : cell.arrays) referenced.insert(arr.cell_name);
    }
    std::vector<std::string> roots;
    for (const auto& cell : res.library.cells) {
        if (!referenced.contains(cell.name)) roots.push_back(cell.name);
    }
    std::sort(roots.begin(), roots.end());
    if (!roots.empty()) {
        res.library.top_cell = roots.front();
    } else if (!res.library.cells.empty()) {
        res.library.top_cell = res.library.cells.front().name;
    }

    auto val_findings = validate_stream_library(res.library, StreamFormat::Oasis, 1);
    if (!val_findings.empty()) {
        res.findings = std::move(val_findings);
        res.ok = false;
        return res;
    }

    res.stats = compute_stream_stats(res.library);
    res.ok = true;
    return res;
}

}  // namespace kr::ic_stream
