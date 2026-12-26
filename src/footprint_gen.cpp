// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#include "kr/footprint_gen.hpp"

#include <algorithm>
#include <array>
#include <cctype>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <iomanip>
#include <limits>
#include <locale>
#include <sstream>
#include <stdexcept>
#include <tuple>
#include <utility>

#include "kr/version.hpp"
#include "strict_json.hpp"

namespace kr {

namespace {

std::string ascii_lower(std::string_view sv) {
    std::string out;
    out.reserve(sv.size());
    for (unsigned char c : sv) {
        out.push_back(static_cast<char>(std::tolower(c)));
    }
    return out;
}

std::string ascii_upper(std::string_view sv) {
    std::string out;
    out.reserve(sv.size());
    for (unsigned char c : sv) {
        out.push_back(static_cast<char>(std::toupper(c)));
    }
    return out;
}

std::int64_t llround_nm(double v) {
    return static_cast<std::int64_t>(std::llround(v));
}

std::int64_t mm_to_nm(double mm) {
    return llround_nm(mm * static_cast<double>(kNmPerMm));
}

std::int64_t rms3_nm(std::int64_t a, std::int64_t b, std::int64_t c) {
    const double da = static_cast<double>(a);
    const double db = static_cast<double>(b);
    const double dc = static_cast<double>(c);
    return llround_nm(std::sqrt(da * da + db * db + dc * dc));
}

std::int64_t round_outward_grid(std::int64_t value_nm, std::int64_t grid_nm) {
    if (grid_nm <= 0) return value_nm;
    if (value_nm >= 0) {
        return ((value_nm + grid_nm - 1) / grid_nm) * grid_nm;
    }
    const std::int64_t pos = -value_nm;
    return -(((pos + grid_nm - 1) / grid_nm) * grid_nm);
}

std::string quote_sexpr(std::string_view sv) {
    std::string out;
    out.reserve(sv.size() + 2);
    out.push_back('"');
    for (char c : sv) {
        if (c == '"' || c == '\\') out.push_back('\\');
        out.push_back(c);
    }
    out.push_back('"');
    return out;
}

std::string json_escape(std::string_view sv) {
    std::string out;
    out.reserve(sv.size() + 2);
    out.push_back('"');
    for (unsigned char c : sv) {
        switch (c) {
            case '"':  out += "\\\""; break;
            case '\\': out += "\\\\"; break;
            case '\b': out += "\\b"; break;
            case '\f': out += "\\f"; break;
            case '\n': out += "\\n"; break;
            case '\r': out += "\\r"; break;
            case '\t': out += "\\t"; break;
            default:
                if (c < 0x20u) {
                    char buf[8];
                    std::snprintf(buf, sizeof(buf), "\\u%04x", static_cast<unsigned>(c));
                    out += buf;
                } else {
                    out.push_back(static_cast<char>(c));
                }
                break;
        }
    }
    out.push_back('"');
    return out;
}

// Compact portable SHA-1 for deterministic RFC-4122 UUIDv5 generation.
std::array<std::uint8_t, 20> sha1_bytes(const std::uint8_t* data, std::size_t len) {
    auto rotl32 = [](std::uint32_t v, unsigned s) -> std::uint32_t {
        return (v << s) | (v >> (32u - s));
    };
    std::uint32_t h0 = 0x67452301U;
    std::uint32_t h1 = 0xEFCDAB89U;
    std::uint32_t h2 = 0x98BADCFEU;
    std::uint32_t h3 = 0x10325476U;
    std::uint32_t h4 = 0xC3D2E1F0U;

    const std::uint64_t bit_len = static_cast<std::uint64_t>(len) * 8ULL;
    std::vector<std::uint8_t> msg(data, data + len);
    msg.push_back(0x80u);
    while ((msg.size() % 64u) != 56u) msg.push_back(0x00u);
    for (int i = 7; i >= 0; --i) {
        msg.push_back(static_cast<std::uint8_t>((bit_len >> (i * 8)) & 0xFFu));
    }

    std::uint32_t w[80];
    for (std::size_t off = 0; off < msg.size(); off += 64u) {
        for (int i = 0; i < 16; ++i) {
            const std::size_t idx = off + static_cast<std::size_t>(i) * 4u;
            w[i] = (static_cast<std::uint32_t>(msg[idx]) << 24) |
                   (static_cast<std::uint32_t>(msg[idx + 1]) << 16) |
                   (static_cast<std::uint32_t>(msg[idx + 2]) << 8) |
                   static_cast<std::uint32_t>(msg[idx + 3]);
        }
        for (int i = 16; i < 80; ++i) {
            w[i] = rotl32(w[i - 3] ^ w[i - 8] ^ w[i - 14] ^ w[i - 16], 1);
        }
        std::uint32_t a = h0;
        std::uint32_t b = h1;
        std::uint32_t c = h2;
        std::uint32_t d = h3;
        std::uint32_t e = h4;
        for (int i = 0; i < 80; ++i) {
            std::uint32_t f = 0;
            std::uint32_t k = 0;
            if (i < 20) {
                f = (b & c) | ((~b) & d);
                k = 0x5A827999U;
            } else if (i < 40) {
                f = b ^ c ^ d;
                k = 0x6ED9EBA1U;
            } else if (i < 60) {
                f = (b & c) | (b & d) | (c & d);
                k = 0x8F1BBCDCU;
            } else {
                f = b ^ c ^ d;
                k = 0xCA62C1D6U;
            }
            const std::uint32_t tmp = rotl32(a, 5) + f + e + k + w[i];
            e = d;
            d = c;
            c = rotl32(b, 30);
            b = a;
            a = tmp;
        }
        h0 += a;
        h1 += b;
        h2 += c;
        h3 += d;
        h4 += e;
    }

    std::array<std::uint8_t, 20> out{};
    const std::uint32_t hs[5] = {h0, h1, h2, h3, h4};
    for (int i = 0; i < 5; ++i) {
        out[static_cast<std::size_t>(i) * 4u + 0u] = static_cast<std::uint8_t>((hs[i] >> 24) & 0xFFu);
        out[static_cast<std::size_t>(i) * 4u + 1u] = static_cast<std::uint8_t>((hs[i] >> 16) & 0xFFu);
        out[static_cast<std::size_t>(i) * 4u + 2u] = static_cast<std::uint8_t>((hs[i] >> 8) & 0xFFu);
        out[static_cast<std::size_t>(i) * 4u + 3u] = static_cast<std::uint8_t>(hs[i] & 0xFFu);
    }
    return out;
}

std::string footprint_uuid(std::string_view fp_name, std::string_view key) {
    // Fixed HyperRoute IPC-7351 footprint namespace UUID (RFC-4122).
    static constexpr std::uint8_t kNs[16] = {
        0x48, 0x52, 0x73, 0x51, 0x04, 0x01, 0x41, 0x10,
        0x9f, 0x22, 0x6b, 0xa7, 0xb8, 0x10, 0x9d, 0xad,
    };
    std::vector<std::uint8_t> buf;
    buf.reserve(16 + fp_name.size() + 1 + key.size());
    buf.insert(buf.end(), std::begin(kNs), std::end(kNs));
    for (char ch : fp_name) buf.push_back(static_cast<std::uint8_t>(static_cast<unsigned char>(ch)));
    buf.push_back(static_cast<std::uint8_t>(':'));
    for (char ch : key) buf.push_back(static_cast<std::uint8_t>(static_cast<unsigned char>(ch)));
    auto d = sha1_bytes(buf.data(), buf.size());
    d[6] = static_cast<std::uint8_t>((d[6] & 0x0Fu) | 0x50u);
    d[8] = static_cast<std::uint8_t>((d[8] & 0x3Fu) | 0x80u);
    char out[40];
    std::snprintf(out, sizeof(out),
                  "%02x%02x%02x%02x-%02x%02x-%02x%02x-%02x%02x-%02x%02x%02x%02x%02x%02x",
                  d[0], d[1], d[2], d[3], d[4], d[5], d[6], d[7],
                  d[8], d[9], d[10], d[11], d[12], d[13], d[14], d[15]);
    return std::string(out);
}

// IPC-7351B/C fillet goals and courtyard excess (1 nm integers).
struct IpcGoalsNm {
    std::int64_t toe_nm = 0;
    std::int64_t heel_nm = 0;
    std::int64_t side_nm = 0;
    std::int64_t courtyard_excess_nm = 250000;
};

IpcGoalsNm ipc_goals_chip(std::int64_t body_len_nm, IpcDensity density) {
    const bool small_chip = body_len_nm < 1600000;
    if (small_chip) {
        switch (density) {
            case IpcDensity::Most:    return {300000, 0, 50000, 200000};
            case IpcDensity::Nominal: return {200000, 0, 0, 150000};
            case IpcDensity::Least:   return {100000, 0, 0, 100000};
        }
    }
    switch (density) {
        case IpcDensity::Most:    return {550000, 0, 50000, 500000};
        case IpcDensity::Nominal: return {350000, 0, 0, 250000};
        case IpcDensity::Least:   return {150000, 0, -50000, 100000};
    }
    return {350000, 0, 0, 250000};
}

IpcGoalsNm ipc_goals_gullwing(std::int64_t pitch_nm, IpcDensity density) {
    const bool fine_pitch = pitch_nm > 0 && pitch_nm <= 625000;
    if (fine_pitch) {
        switch (density) {
            case IpcDensity::Most:    return {550000, 450000, 10000, 500000};
            case IpcDensity::Nominal: return {350000, 350000, -20000, 250000};
            case IpcDensity::Least:   return {150000, 250000, -40000, 100000};
        }
    }
    switch (density) {
        case IpcDensity::Most:    return {550000, 450000, 50000, 500000};
        case IpcDensity::Nominal: return {350000, 350000, 30000, 250000};
        case IpcDensity::Least:   return {150000, 250000, 10000, 100000};
    }
    return {350000, 350000, 30000, 250000};
}

IpcGoalsNm ipc_goals_qfn(IpcDensity density) {
    switch (density) {
        case IpcDensity::Most:    return {400000, 0, -40000, 500000};
        case IpcDensity::Nominal: return {300000, 0, -40000, 250000};
        case IpcDensity::Least:   return {200000, 0, -40000, 100000};
    }
    return {300000, 0, -40000, 250000};
}

struct IpcBgaParams {
    double pad_ratio = 0.80;
    std::int64_t courtyard_excess_nm = 500000;
};

IpcBgaParams ipc_bga_params(IpcDensity density) {
    switch (density) {
        case IpcDensity::Most:    return {0.85, 1000000};
        case IpcDensity::Nominal: return {0.80, 500000};
        case IpcDensity::Least:   return {0.75, 250000};
    }
    return {0.80, 500000};
}

struct IpcThtParams {
    std::int64_t hole_excess_nm = 200000;
    std::int64_t annular_min_nm = 250000;
    std::int64_t fab_allowance_nm = 100000;
    std::int64_t courtyard_excess_nm = 250000;
};

IpcThtParams ipc_tht_params(IpcDensity density) {
    switch (density) {
        case IpcDensity::Most:    return {250000, 300000, 100000, 500000};
        case IpcDensity::Nominal: return {200000, 250000, 100000, 250000};
        case IpcDensity::Least:   return {150000, 200000, 100000, 100000};
    }
    return {200000, 250000, 100000, 250000};
}

struct TwoTerminalLand {
    std::int64_t z_max_nm = 0;
    std::int64_t g_min_nm = 0;
    std::int64_t pad_len_nm = 0;
    std::int64_t pad_wid_nm = 0;
    std::int64_t center_span_nm = 0;
};

TwoTerminalLand solve_ipc_two_side_land(const DimTolNm& span,
                                        const DimTolNm& lead_len,
                                        const DimTolNm& lead_wid,
                                        const IpcGoalsNm& goals,
                                        std::int64_t fab_tol_nm,
                                        std::int64_t place_tol_nm) {
    const std::int64_t s_max_nm = span.max_nm() - 2 * lead_len.min_nm();
    const std::int64_t c_l_nm = span.range_nm();
    const std::int64_t c_t_nm = lead_len.range_nm();
    const std::int64_t c_w_nm = lead_wid.range_nm();
    const std::int64_t c_s_nm = llround_nm(std::sqrt(
        static_cast<double>(c_l_nm) * static_cast<double>(c_l_nm) +
        2.0 * static_cast<double>(c_t_nm) * static_cast<double>(c_t_nm)));

    TwoTerminalLand res;
    res.z_max_nm = span.min_nm() + 2 * goals.toe_nm + rms3_nm(c_l_nm, fab_tol_nm, place_tol_nm);
    res.g_min_nm = s_max_nm - 2 * goals.heel_nm - rms3_nm(c_s_nm, fab_tol_nm, place_tol_nm);
    res.pad_len_nm = (res.z_max_nm - res.g_min_nm) / 2;
    res.pad_wid_nm = lead_wid.min_nm() + 2 * goals.side_nm + rms3_nm(c_w_nm, fab_tol_nm, place_tol_nm);
    res.center_span_nm = (res.z_max_nm + res.g_min_nm) / 2;
    return res;
}

double compute_roundrect_ratio(std::int64_t width_nm, std::int64_t height_nm) {
    const std::int64_t min_dim = std::min(width_nm, height_nm);
    if (min_dim <= 0) return 0.0;
    const std::int64_t max_radius_nm = 250000;  // 0.25 mm IPC/KLC cap.
    const std::int64_t desired_nm = std::min(max_radius_nm, min_dim / 4);
    double ratio = static_cast<double>(desired_nm) / static_cast<double>(min_dim);
    ratio = std::clamp(ratio, 0.0, 0.25);
    return std::round(ratio * 1000.0) / 1000.0;
}

std::string jedec_bga_row_label(int row_idx) {
    static constexpr char kLetters[] = "ABCDEFGHJKLMNPRTUVWY";
    static constexpr int kBase = 20;
    if (row_idx < kBase) {
        return std::string(1, kLetters[row_idx]);
    }
    const int hi = (row_idx / kBase) - 1;
    const int lo = row_idx % kBase;
    std::string out;
    out.push_back(kLetters[hi % kBase]);
    out.push_back(kLetters[lo]);
    return out;
}

struct BoxNm {
    std::int64_t x0 = std::numeric_limits<std::int64_t>::max();
    std::int64_t y0 = std::numeric_limits<std::int64_t>::max();
    std::int64_t x1 = std::numeric_limits<std::int64_t>::min();
    std::int64_t y1 = std::numeric_limits<std::int64_t>::min();

    bool valid() const { return x0 <= x1 && y0 <= y1; }
    void add_point(std::int64_t x, std::int64_t y) {
        x0 = std::min(x0, x);
        y0 = std::min(y0, y);
        x1 = std::max(x1, x);
        y1 = std::max(y1, y);
    }
    void add_rect(std::int64_t rx0, std::int64_t ry0, std::int64_t rx1, std::int64_t ry1) {
        add_point(std::min(rx0, rx1), std::min(ry0, ry1));
        add_point(std::max(rx0, rx1), std::max(ry0, ry1));
    }
};

struct PadKeepout {
    bool is_circle = false;
    std::int64_t cx = 0;
    std::int64_t cy = 0;
    std::int64_t rx = 0;  // Half-width or circle radius (mask opening).
    std::int64_t ry = 0;  // Half-height or circle radius (mask opening).
};

// Distance from a point to a pad's solder-mask opening (<= 0 when inside).
double point_to_keepout_nm(double px, double py, const PadKeepout& k) {
    if (k.is_circle) {
        const double dx = px - static_cast<double>(k.cx);
        const double dy = py - static_cast<double>(k.cy);
        return std::hypot(dx, dy) - static_cast<double>(k.rx);
    }
    const double dx = std::max(0.0, std::abs(px - static_cast<double>(k.cx)) - static_cast<double>(k.rx));
    const double dy = std::max(0.0, std::abs(py - static_cast<double>(k.cy)) - static_cast<double>(k.ry));
    if (dx > 0.0 || dy > 0.0) return std::hypot(dx, dy);
    const double inside_x = static_cast<double>(k.rx) - std::abs(px - static_cast<double>(k.cx));
    const double inside_y = static_cast<double>(k.ry) - std::abs(py - static_cast<double>(k.cy));
    return -std::min(inside_x, inside_y);
}

// Minimum distance from an axis-aligned or general segment to a pad's solder-mask opening.
double segment_to_keepout_nm(double x0, double y0, double x1, double y1, const PadKeepout& k) {
    const double vx = x1 - x0;
    const double vy = y1 - y0;
    const double len2 = vx * vx + vy * vy;
    if (len2 <= 1e-6) return point_to_keepout_nm(x0, y0, k);

    if (k.is_circle) {
        double t = ((static_cast<double>(k.cx) - x0) * vx + (static_cast<double>(k.cy) - y0) * vy) / len2;
        t = std::clamp(t, 0.0, 1.0);
        return point_to_keepout_nm(x0 + t * vx, y0 + t * vy, k);
    }

    // Evaluate endpoints and clamped box-edge projections.
    double best = std::min(point_to_keepout_nm(x0, y0, k), point_to_keepout_nm(x1, y1, k));
    const double bx0 = static_cast<double>(k.cx - k.rx);
    const double bx1 = static_cast<double>(k.cx + k.rx);
    const double by0 = static_cast<double>(k.cy - k.ry);
    const double by1 = static_cast<double>(k.cy + k.ry);

    auto test_t = [&](double t) {
        t = std::clamp(t, 0.0, 1.0);
        best = std::min(best, point_to_keepout_nm(x0 + t * vx, y0 + t * vy, k));
    };
    if (std::abs(vx) > 1e-6) {
        test_t((bx0 - x0) / vx);
        test_t((bx1 - x0) / vx);
        test_t((static_cast<double>(k.cx) - x0) / vx);
    }
    if (std::abs(vy) > 1e-6) {
        test_t((by0 - y0) / vy);
        test_t((by1 - y0) / vy);
        test_t((static_cast<double>(k.cy) - y0) / vy);
    }
    const double corners[4][2] = {{bx0, by0}, {bx1, by0}, {bx1, by1}, {bx0, by1}};
    for (const auto& c : corners) {
        const double t = ((c[0] - x0) * vx + (c[1] - y0) * vy) / len2;
        test_t(t);
    }
    return best;
}

// Compute the parameter interval [t0, t1] in [0, 1] where segment (x0,y0)->(x1,y1) violates
// clearance `inflate` from keepout `k`.
bool blocked_interval_on_segment(double x0, double y0, double x1, double y1,
                                 const PadKeepout& k, double inflate,
                                 double& out_t0, double& out_t1) {
    const double vx = x1 - x0;
    const double vy = y1 - y0;
    if (k.is_circle) {
        const double r = static_cast<double>(k.rx) + inflate;
        const double fx = x0 - static_cast<double>(k.cx);
        const double fy = y0 - static_cast<double>(k.cy);
        const double a = vx * vx + vy * vy;
        if (a <= 1e-6) return false;
        const double b = 2.0 * (fx * vx + fy * vy);
        const double c = fx * fx + fy * fy - r * r;
        const double disc = b * b - 4.0 * a * c;
        if (disc <= 0.0) return false;
        const double s = std::sqrt(disc);
        const double t0 = std::max(0.0, (-b - s) / (2.0 * a));
        const double t1 = std::min(1.0, (-b + s) / (2.0 * a));
        if (t1 <= t0) return false;
        out_t0 = t0;
        out_t1 = t1;
        return true;
    }

    // Conservative axis-aligned expanded box around rectangular mask opening.
    const double bx0 = static_cast<double>(k.cx - k.rx) - inflate;
    const double bx1 = static_cast<double>(k.cx + k.rx) + inflate;
    const double by0 = static_cast<double>(k.cy - k.ry) - inflate;
    const double by1 = static_cast<double>(k.cy + k.ry) + inflate;
    double t0 = 0.0;
    double t1 = 1.0;

    auto clip_axis = [&](double p0, double dp, double lo, double hi) -> bool {
        if (std::abs(dp) <= 1e-9) {
            return p0 >= lo && p0 <= hi;
        }
        double u0 = (lo - p0) / dp;
        double u1 = (hi - p0) / dp;
        if (u0 > u1) std::swap(u0, u1);
        t0 = std::max(t0, u0);
        t1 = std::min(t1, u1);
        return t1 > t0;
    };
    if (!clip_axis(x0, vx, bx0, bx1)) return false;
    if (!clip_axis(y0, vy, by0, by1)) return false;
    out_t0 = t0;
    out_t1 = t1;
    return true;
}

// Clip one silkscreen segment against all pad mask keepouts and append surviving segments.
void emit_clipped_silk_segment(std::int64_t x0_nm, std::int64_t y0_nm,
                               std::int64_t x1_nm, std::int64_t y1_nm,
                               std::int64_t stroke_nm,
                               std::int64_t clearance_nm,
                               const std::vector<PadKeepout>& keepouts,
                               std::vector<FootprintLine>& out_lines) {
    const double dx = static_cast<double>(x1_nm - x0_nm);
    const double dy = static_cast<double>(y1_nm - y0_nm);
    const double total_len = std::hypot(dx, dy);
    if (total_len < 150000.0) return;

    const double inflate = static_cast<double>(clearance_nm) + 0.5 * static_cast<double>(stroke_nm);
    std::vector<std::pair<double, double>> blocked;
    for (const auto& k : keepouts) {
        double bt0 = 0.0;
        double bt1 = 0.0;
        if (blocked_interval_on_segment(static_cast<double>(x0_nm), static_cast<double>(y0_nm),
                                        static_cast<double>(x1_nm), static_cast<double>(y1_nm),
                                        k, inflate, bt0, bt1)) {
            blocked.emplace_back(bt0, bt1);
        }
    }
    std::sort(blocked.begin(), blocked.end());

    // Merge overlapping blocked intervals and emit free gaps >= 0.15 mm.
    std::vector<std::pair<double, double>> merged;
    for (const auto& iv : blocked) {
        if (merged.empty() || iv.first > merged.back().second) {
            merged.push_back(iv);
        } else {
            merged.back().second = std::max(merged.back().second, iv.second);
        }
    }

    double cur = 0.0;
    auto push_piece = [&](double a, double b) {
        if ((b - a) * total_len < 150000.0) return;
        FootprintLine ln;
        ln.layer = "F.SilkS";
        ln.x0_nm = llround_nm(static_cast<double>(x0_nm) + a * dx);
        ln.y0_nm = llround_nm(static_cast<double>(y0_nm) + a * dy);
        ln.x1_nm = llround_nm(static_cast<double>(x0_nm) + b * dx);
        ln.y1_nm = llround_nm(static_cast<double>(y0_nm) + b * dy);
        ln.stroke_nm = stroke_nm;
        out_lines.push_back(ln);
    };
    for (const auto& iv : merged) {
        if (iv.first > cur) push_piece(cur, iv.first);
        cur = std::max(cur, iv.second);
    }
    if (cur < 1.0) push_piece(cur, 1.0);
}

// Compute minimum copper-to-copper gap between distinct copper pads.
std::int64_t compute_min_pad_gap_nm(const std::vector<FootprintPad>& pads) {
    double best = 1e18;
    for (std::size_t i = 0; i < pads.size(); ++i) {
        if (pads[i].is_paste_window) continue;
        for (std::size_t j = i + 1; j < pads.size(); ++j) {
            if (pads[j].is_paste_window) continue;
            const auto& a = pads[i];
            const auto& b = pads[j];
            double gap = 0.0;
            if (a.shape == "circle" && b.shape == "circle") {
                const double dist = std::hypot(static_cast<double>(a.x_nm - b.x_nm),
                                               static_cast<double>(a.y_nm - b.y_nm));
                gap = dist - 0.5 * static_cast<double>(a.width_nm + b.width_nm);
            } else {
                const double dx = std::max(0.0, std::abs(static_cast<double>(a.x_nm - b.x_nm)) -
                                                0.5 * static_cast<double>(a.width_nm + b.width_nm));
                const double dy = std::max(0.0, std::abs(static_cast<double>(a.y_nm - b.y_nm)) -
                                                0.5 * static_cast<double>(a.height_nm + b.height_nm));
                gap = std::hypot(dx, dy);
            }
            best = std::min(best, gap);
        }
    }
    return best < 1e17 ? llround_nm(best) : 0;
}

std::string default_reference_prefix(const FootprintSpec& spec) {
    if (!spec.reference_prefix.empty()) return spec.reference_prefix;
    switch (spec.family) {
        case PackageFamily::Chip:
            if (spec.polarity == PolarityStyle::CathodeAnode) return "D";
            if (spec.polarity == PolarityStyle::PlusMinus) return "C";
            return "R";
        case PackageFamily::Sot:
            return spec.pin_count <= 3 ? "Q" : "U";
        case PackageFamily::Soic:
        case PackageFamily::Tssop:
        case PackageFamily::Qfp:
        case PackageFamily::Qfn:
        case PackageFamily::Bga:
            return "U";
        case PackageFamily::ThtRadial:
            return spec.polarity == PolarityStyle::PlusMinus ? "C" : "C";
        case PackageFamily::ThtAxial:
            return spec.polarity == PolarityStyle::CathodeAnode ? "D" : "R";
        case PackageFamily::PinHeader:
            return "J";
    }
    return "U";
}

std::string auto_footprint_name(const FootprintSpec& spec) {
    const std::string dens = ipc_density_code(spec.density);
    auto fmt_d = [](std::int64_t nm) { return format_nm_as_mm(nm); };
    switch (spec.family) {
        case PackageFamily::Chip: {
            const std::string pfx = default_reference_prefix(spec);
            return pfx + "_Chip_" + fmt_d(spec.body_x_nm.nominal_nm) + "x" +
                   fmt_d(spec.body_y_nm.nominal_nm) + "mm_" + dens;
        }
        case PackageFamily::Sot:
            return "SOT-" + std::to_string(spec.pin_count) + "_P" + fmt_d(spec.pitch_nm) + "mm_" + dens;
        case PackageFamily::Soic:
            return "SOIC-" + std::to_string(spec.pin_count) + "_" + fmt_d(spec.body_x_nm.nominal_nm) + "x" +
                   fmt_d(spec.body_y_nm.nominal_nm) + "mm_P" + fmt_d(spec.pitch_nm) + "mm_" + dens;
        case PackageFamily::Tssop: {
            std::string ep_tag = (spec.ep_width_nm > 0 && spec.ep_length_nm > 0) ? "-1EP" : "";
            return "TSSOP-" + std::to_string(spec.pin_count) + ep_tag + "_" + fmt_d(spec.body_x_nm.nominal_nm) +
                   "x" + fmt_d(spec.body_y_nm.nominal_nm) + "mm_P" + fmt_d(spec.pitch_nm) + "mm_" + dens;
        }
        case PackageFamily::Qfp:
            return "QFP-" + std::to_string(spec.pin_count) + "_" + fmt_d(spec.body_x_nm.nominal_nm) + "x" +
                   fmt_d(spec.body_y_nm.nominal_nm) + "mm_P" + fmt_d(spec.pitch_nm) + "mm_" + dens;
        case PackageFamily::Qfn: {
            const std::string fam = spec.dual_row_dfn ? "DFN-" : "QFN-";
            std::string ep_tag = (spec.ep_width_nm > 0 && spec.ep_length_nm > 0) ? "-1EP" : "";
            return fam + std::to_string(spec.pin_count) + ep_tag + "_" + fmt_d(spec.body_x_nm.nominal_nm) + "x" +
                   fmt_d(spec.body_y_nm.nominal_nm) + "mm_P" + fmt_d(spec.pitch_nm) + "mm_" + dens;
        }
        case PackageFamily::Bga:
            return "BGA-" + std::to_string(spec.pins_x * spec.pins_y) + "_" + fmt_d(spec.body_x_nm.nominal_nm) +
                   "x" + fmt_d(spec.body_y_nm.nominal_nm) + "mm_P" + fmt_d(spec.pitch_nm) + "mm_" + dens;
        case PackageFamily::ThtRadial: {
            const std::string pfx = (spec.polarity == PolarityStyle::PlusMinus) ? "CP_Radial" : "C_Radial";
            return pfx + "_D" + fmt_d(spec.body_diameter_nm) + "mm_P" + fmt_d(spec.lead_spacing_nm) + "mm_" + dens;
        }
        case PackageFamily::ThtAxial: {
            const std::string pfx = (spec.polarity == PolarityStyle::CathodeAnode) ? "D_Axial" : "R_Axial";
            return pfx + "_L" + fmt_d(spec.body_x_nm.nominal_nm) + "mm_P" + fmt_d(spec.lead_spacing_nm) +
                   "mm_" + dens;
        }
        case PackageFamily::PinHeader: {
            const int rows = std::max(1, spec.pins_y);
            const int cols = std::max(1, spec.pins_x);
            return "PinHeader_" + std::to_string(rows) + "x" + std::to_string(cols) + "_P" +
                   fmt_d(spec.pitch_nm) + "mm_Vertical_" + dens;
        }
    }
    return "Footprint_" + dens;
}

// Compute effective solder-mask margin capped so adjacent pads keep >= min_mask_bridge_nm.
std::int64_t compute_effective_mask_margin(const FootprintSpec& spec, std::int64_t min_pad_gap_nm) {
    std::int64_t margin = spec.solder_mask_margin_nm;
    if (margin > 0 && min_pad_gap_nm > 0) {
        const std::int64_t max_safe = (min_pad_gap_nm - spec.min_mask_bridge_nm) / 2;
        if (max_safe < margin) {
            margin = std::max<std::int64_t>(0, max_safe);
        }
    }
    return margin;
}

// Compute effective solder-paste margin for regular SMD signal pads.
std::int64_t compute_effective_paste_margin(const FootprintSpec& spec,
                                            std::int64_t pad_w_nm,
                                            std::int64_t pad_l_nm) {
    if (spec.family == PackageFamily::Bga) return 0;  // IPC-7351B BGA paste is 1:1 with NSMD pad.
    std::int64_t margin = spec.solder_paste_margin_nm;
    const std::int64_t min_side = std::min(pad_w_nm, pad_l_nm);
    if (margin < 0 && min_side > 0) {
        // Keep paste opening at least 80% of the narrowest pad dimension.
        const std::int64_t max_shrink = -(min_side / 10);
        if (margin < max_shrink) margin = max_shrink;
    }
    return margin;
}

// Add exposed thermal pad and segmented solder-paste apertures (50% to 75% coverage).
void append_thermal_pad_and_paste(const FootprintSpec& spec,
                                  std::int64_t mask_margin_nm,
                                  std::vector<FootprintPad>& pads,
                                  FootprintMetrics& metrics) {
    if (spec.ep_width_nm <= 0 || spec.ep_length_nm <= 0) return;

    FootprintPad ep;
    ep.number = spec.ep_pad_name.empty() ? std::to_string(spec.pin_count + 1) : spec.ep_pad_name;
    ep.type = "smd";
    ep.shape = "rect";
    ep.x_nm = 0;
    ep.y_nm = 0;
    ep.width_nm = spec.ep_width_nm;
    ep.height_nm = spec.ep_length_nm;
    ep.solder_mask_margin_nm = mask_margin_nm;
    ep.has_mask_margin = true;
    ep.layers = {"F.Cu", "F.Mask"};
    ep.is_thermal_pad = true;
    pads.push_back(ep);

    constexpr std::int64_t kMaxApertureNm = 1400000;  // 1.40 mm max aperture side.
    int cols = std::max(1, static_cast<int>((spec.ep_width_nm + kMaxApertureNm - 1) / kMaxApertureNm));
    int rows = std::max(1, static_cast<int>((spec.ep_length_nm + kMaxApertureNm - 1) / kMaxApertureNm));
    if (spec.ep_width_nm >= 1600000 && cols < 2) cols = 2;
    if (spec.ep_length_nm >= 1600000 && rows < 2) rows = 2;

    const double scale = std::sqrt(std::clamp(spec.target_paste_ratio, 0.50, 0.75));
    const double cell_w = static_cast<double>(spec.ep_width_nm) / static_cast<double>(cols);
    const double cell_l = static_cast<double>(spec.ep_length_nm) / static_cast<double>(rows);
    const std::int64_t win_w_nm = std::max<std::int64_t>(100000, llround_nm(cell_w * scale));
    const std::int64_t win_l_nm = std::max<std::int64_t>(100000, llround_nm(cell_l * scale));

    for (int r = 0; r < rows; ++r) {
        const std::int64_t cy_nm = llround_nm(
            -0.5 * static_cast<double>(spec.ep_length_nm) + (static_cast<double>(r) + 0.5) * cell_l);
        for (int c = 0; c < cols; ++c) {
            const std::int64_t cx_nm = llround_nm(
                -0.5 * static_cast<double>(spec.ep_width_nm) + (static_cast<double>(c) + 0.5) * cell_w);
            FootprintPad pw;
            pw.number = "";
            pw.type = "smd";
            pw.shape = "rect";
            pw.x_nm = cx_nm;
            pw.y_nm = cy_nm;
            pw.width_nm = win_w_nm;
            pw.height_nm = win_l_nm;
            pw.layers = {"F.Paste"};
            pw.is_paste_window = true;
            pads.push_back(pw);
        }
    }

    const double ep_area = static_cast<double>(spec.ep_width_nm) * static_cast<double>(spec.ep_length_nm);
    const double paste_area = static_cast<double>(rows * cols) *
                              static_cast<double>(win_w_nm) * static_cast<double>(win_l_nm);
    metrics.has_thermal_pad = true;
    metrics.paste_grid_rows = rows;
    metrics.paste_grid_cols = cols;
    metrics.paste_window_width_nm = win_w_nm;
    metrics.paste_window_length_nm = win_l_nm;
    metrics.thermal_paste_ratio = ep_area > 0.0 ? (paste_area / ep_area) : 0.0;
}

// Compute minimum silkscreen-to-mask clearance across all F.SilkS geometry.
std::int64_t compute_min_silk_to_mask_nm(const GeneratedFootprint& fp,
                                         const std::vector<PadKeepout>& keepouts) {
    if (keepouts.empty()) return 0;
    double best = 1e18;
    for (const auto& ln : fp.lines) {
        if (ln.layer != "F.SilkS") continue;
        const double half_s = 0.5 * static_cast<double>(ln.stroke_nm);
        for (const auto& k : keepouts) {
            const double d = segment_to_keepout_nm(
                static_cast<double>(ln.x0_nm), static_cast<double>(ln.y0_nm),
                static_cast<double>(ln.x1_nm), static_cast<double>(ln.y1_nm), k) - half_s;
            best = std::min(best, d);
        }
    }
    for (const auto& ci : fp.circles) {
        if (ci.layer != "F.SilkS") continue;
        const double half_s = 0.5 * static_cast<double>(ci.stroke_nm);
        const double r = static_cast<double>(ci.radius_nm);
        for (const auto& k : keepouts) {
            double d = 0.0;
            if (ci.filled) {
                d = point_to_keepout_nm(static_cast<double>(ci.cx_nm),
                                        static_cast<double>(ci.cy_nm), k) - (r + half_s);
            } else {
                const double dx_c = std::abs(static_cast<double>(ci.cx_nm - k.cx));
                const double dy_c = std::abs(static_cast<double>(ci.cy_nm - k.cy));
                const double d_far = k.is_circle
                    ? (std::hypot(dx_c, dy_c) + static_cast<double>(k.rx))
                    : std::hypot(dx_c + static_cast<double>(k.rx), dy_c + static_cast<double>(k.ry));
                const double d_near = std::max(0.0, point_to_keepout_nm(static_cast<double>(ci.cx_nm),
                                                                        static_cast<double>(ci.cy_nm), k));
                if (r >= d_far) {
                    d = (r - d_far) - half_s;
                } else if (r <= d_near) {
                    d = (d_near - r) - half_s;
                } else {
                    d = -half_s;
                }
            }
            best = std::min(best, d);
        }
    }
    for (const auto& tx : fp.texts) {
        if (tx.layer != "F.SilkS") continue;
        const double half_w = 0.5 * (static_cast<double>(std::max<std::size_t>(1, tx.text.size())) *
                                     static_cast<double>(tx.size_nm) * 0.85 +
                                     static_cast<double>(tx.thickness_nm));
        const double half_h = 0.5 * (static_cast<double>(tx.size_nm) + static_cast<double>(tx.thickness_nm));
        const double x0 = static_cast<double>(tx.x_nm) - half_w;
        const double x1 = static_cast<double>(tx.x_nm) + half_w;
        const double y0 = static_cast<double>(tx.y_nm) - half_h;
        const double y1 = static_cast<double>(tx.y_nm) + half_h;
        for (const auto& k : keepouts) {
            double d = std::min({
                segment_to_keepout_nm(x0, y0, x1, y0, k),
                segment_to_keepout_nm(x1, y0, x1, y1, k),
                segment_to_keepout_nm(x1, y1, x0, y1, k),
                segment_to_keepout_nm(x0, y1, x0, y0, k),
            });
            best = std::min(best, d);
        }
    }
    return best < 1e17 ? llround_nm(best) : 0;
}

// Serialize GeneratedFootprint into deterministic KiCad 10 .kicad_mod text.
std::string serialize_kicad_mod(const GeneratedFootprint& fp, std::string_view model_path) {
    std::ostringstream o;
    o.imbue(std::locale::classic());

    const bool is_tht = (fp.spec.family == PackageFamily::ThtRadial ||
                         fp.spec.family == PackageFamily::ThtAxial ||
                         fp.spec.family == PackageFamily::PinHeader);

    // Position Reference text cleanly above courtyard and silkscreen, Value cleanly below.
    std::int64_t top_edge_nm = fp.metrics.courtyard_min_y_nm;
    std::int64_t bot_edge_nm = fp.metrics.courtyard_max_y_nm;
    for (const auto& ln : fp.lines) {
        if (ln.layer == "F.SilkS") {
            top_edge_nm = std::min({top_edge_nm, ln.y0_nm - ln.stroke_nm, ln.y1_nm - ln.stroke_nm});
            bot_edge_nm = std::max({bot_edge_nm, ln.y0_nm + ln.stroke_nm, ln.y1_nm + ln.stroke_nm});
        }
    }
    for (const auto& ci : fp.circles) {
        if (ci.layer == "F.SilkS") {
            top_edge_nm = std::min(top_edge_nm, ci.cy_nm - ci.radius_nm - ci.stroke_nm);
            bot_edge_nm = std::max(bot_edge_nm, ci.cy_nm + ci.radius_nm + ci.stroke_nm);
        }
    }
    const std::int64_t ref_y_nm = top_edge_nm - 950000;
    const std::int64_t val_y_nm = bot_edge_nm + 950000;

    const std::string descr = fp.spec.description.empty()
        ? (std::string("IPC-7351 ") + ipc_density_name(fp.spec.density) + " " +
           package_family_name(fp.spec.family) + " footprint")
        : fp.spec.description;
    const std::string tags = fp.spec.tags.empty()
        ? (std::string("ipc-7351 ") + package_family_name(fp.spec.family) + " " +
           ipc_density_name(fp.spec.density))
        : fp.spec.tags;

    o << "(footprint " << quote_sexpr(fp.name) << "\n";
    o << "\t(version 20260206)\n";
    o << "\t(generator \"hyperroute\")\n";
    o << "\t(generator_version " << quote_sexpr(KR_VERSION) << ")\n";
    o << "\t(layer \"F.Cu\")\n";
    o << "\t(descr " << quote_sexpr(descr) << ")\n";
    o << "\t(tags " << quote_sexpr(tags) << ")\n";

    // Standard KiCad 10 footprint properties.
    o << "\t(property \"Reference\" \"REF**\"\n";
    o << "\t\t(at 0 " << format_nm_as_mm(ref_y_nm) << " 0)\n";
    o << "\t\t(layer \"F.SilkS\")\n";
    o << "\t\t(uuid " << quote_sexpr(footprint_uuid(fp.name, "prop:Reference")) << ")\n";
    o << "\t\t(effects\n\t\t\t(font\n\t\t\t\t(size 1 1)\n\t\t\t\t(thickness 0.15)\n\t\t\t)\n\t\t)\n";
    o << "\t)\n";

    o << "\t(property \"Value\" " << quote_sexpr(fp.name) << "\n";
    o << "\t\t(at 0 " << format_nm_as_mm(val_y_nm) << " 0)\n";
    o << "\t\t(layer \"F.Fab\")\n";
    o << "\t\t(uuid " << quote_sexpr(footprint_uuid(fp.name, "prop:Value")) << ")\n";
    o << "\t\t(effects\n\t\t\t(font\n\t\t\t\t(size 1 1)\n\t\t\t\t(thickness 0.15)\n\t\t\t)\n\t\t)\n";
    o << "\t)\n";

    o << "\t(property \"Datasheet\" \"\"\n";
    o << "\t\t(at 0 0 0)\n";
    o << "\t\t(layer \"F.Fab\")\n";
    o << "\t\t(hide yes)\n";
    o << "\t\t(uuid " << quote_sexpr(footprint_uuid(fp.name, "prop:Datasheet")) << ")\n";
    o << "\t\t(effects\n\t\t\t(font\n\t\t\t\t(size 1.27 1.27)\n\t\t\t\t(thickness 0.15)\n\t\t\t)\n\t\t)\n";
    o << "\t)\n";

    o << "\t(property \"Description\" " << quote_sexpr(descr) << "\n";
    o << "\t\t(at 0 0 0)\n";
    o << "\t\t(layer \"F.Fab\")\n";
    o << "\t\t(hide yes)\n";
    o << "\t\t(uuid " << quote_sexpr(footprint_uuid(fp.name, "prop:Description")) << ")\n";
    o << "\t\t(effects\n\t\t\t(font\n\t\t\t\t(size 1.27 1.27)\n\t\t\t\t(thickness 0.15)\n\t\t\t)\n\t\t)\n";
    o << "\t)\n";

    o << "\t(attr " << (is_tht ? "through_hole" : "smd") << ")\n";
    o << "\t(duplicate_pad_numbers_are_jumpers no)\n";

    // Deterministic emission order: F.Fab, F.SilkS, F.CrtYd graphics, then texts, then pads.
    const char* kLayerOrder[3] = {"F.Fab", "F.SilkS", "F.CrtYd"};
    std::size_t line_idx = 0;
    std::size_t rect_idx = 0;
    std::size_t circle_idx = 0;
    std::size_t poly_idx = 0;
    for (const char* lyr : kLayerOrder) {
        for (const auto& rc : fp.rects) {
            if (rc.layer != lyr) continue;
            o << "\t(fp_rect\n";
            o << "\t\t(start " << format_nm_as_mm(rc.x0_nm) << " " << format_nm_as_mm(rc.y0_nm) << ")\n";
            o << "\t\t(end " << format_nm_as_mm(rc.x1_nm) << " " << format_nm_as_mm(rc.y1_nm) << ")\n";
            o << "\t\t(stroke\n\t\t\t(width " << format_nm_as_mm(rc.stroke_nm) << ")\n\t\t\t(type solid)\n\t\t)\n";
            o << "\t\t(fill " << (rc.filled ? "yes" : "no") << ")\n";
            o << "\t\t(layer " << quote_sexpr(rc.layer) << ")\n";
            o << "\t\t(uuid " << quote_sexpr(footprint_uuid(fp.name, "rect:" + std::to_string(rect_idx++))) << ")\n";
            o << "\t)\n";
        }
        for (const auto& ln : fp.lines) {
            if (ln.layer != lyr) continue;
            o << "\t(fp_line\n";
            o << "\t\t(start " << format_nm_as_mm(ln.x0_nm) << " " << format_nm_as_mm(ln.y0_nm) << ")\n";
            o << "\t\t(end " << format_nm_as_mm(ln.x1_nm) << " " << format_nm_as_mm(ln.y1_nm) << ")\n";
            o << "\t\t(stroke\n\t\t\t(width " << format_nm_as_mm(ln.stroke_nm) << ")\n\t\t\t(type solid)\n\t\t)\n";
            o << "\t\t(layer " << quote_sexpr(ln.layer) << ")\n";
            o << "\t\t(uuid " << quote_sexpr(footprint_uuid(fp.name, "line:" + std::to_string(line_idx++))) << ")\n";
            o << "\t)\n";
        }
        for (const auto& ci : fp.circles) {
            if (ci.layer != lyr) continue;
            o << "\t(fp_circle\n";
            o << "\t\t(center " << format_nm_as_mm(ci.cx_nm) << " " << format_nm_as_mm(ci.cy_nm) << ")\n";
            o << "\t\t(end " << format_nm_as_mm(ci.cx_nm + ci.radius_nm) << " " << format_nm_as_mm(ci.cy_nm) << ")\n";
            o << "\t\t(stroke\n\t\t\t(width " << format_nm_as_mm(ci.stroke_nm) << ")\n\t\t\t(type solid)\n\t\t)\n";
            o << "\t\t(fill " << (ci.filled ? "yes" : "no") << ")\n";
            o << "\t\t(layer " << quote_sexpr(ci.layer) << ")\n";
            o << "\t\t(uuid " << quote_sexpr(footprint_uuid(fp.name, "circle:" + std::to_string(circle_idx++))) << ")\n";
            o << "\t)\n";
        }
        for (const auto& pl : fp.polys) {
            if (pl.layer != lyr) continue;
            o << "\t(fp_poly\n\t\t(pts\n";
            for (const auto& pt : pl.pts_nm) {
                o << "\t\t\t(xy " << format_nm_as_mm(pt.first) << " " << format_nm_as_mm(pt.second) << ")\n";
            }
            o << "\t\t)\n";
            o << "\t\t(stroke\n\t\t\t(width " << format_nm_as_mm(pl.stroke_nm) << ")\n\t\t\t(type solid)\n\t\t)\n";
            o << "\t\t(fill " << (pl.filled ? "yes" : "no") << ")\n";
            o << "\t\t(layer " << quote_sexpr(pl.layer) << ")\n";
            o << "\t\t(uuid " << quote_sexpr(footprint_uuid(fp.name, "poly:" + std::to_string(poly_idx++))) << ")\n";
            o << "\t)\n";
        }
    }

    for (std::size_t ti = 0; ti < fp.texts.size(); ++ti) {
        const auto& tx = fp.texts[ti];
        o << "\t(fp_text " << tx.kind << " " << quote_sexpr(tx.text) << "\n";
        o << "\t\t(at " << format_nm_as_mm(tx.x_nm) << " " << format_nm_as_mm(tx.y_nm) << " 0)\n";
        o << "\t\t(layer " << quote_sexpr(tx.layer) << ")\n";
        o << "\t\t(uuid " << quote_sexpr(footprint_uuid(fp.name, "text:" + std::to_string(ti))) << ")\n";
        o << "\t\t(effects\n\t\t\t(font\n\t\t\t\t(size " << format_nm_as_mm(tx.size_nm) << " "
          << format_nm_as_mm(tx.size_nm) << ")\n\t\t\t\t(thickness "
          << format_nm_as_mm(tx.thickness_nm) << ")\n\t\t\t)\n\t\t)\n";
        o << "\t)\n";
    }

    for (std::size_t pi = 0; pi < fp.pads.size(); ++pi) {
        const auto& pad = fp.pads[pi];
        o << "\t(pad " << quote_sexpr(pad.number) << " " << pad.type << " " << pad.shape << "\n";
        o << "\t\t(at " << format_nm_as_mm(pad.x_nm) << " " << format_nm_as_mm(pad.y_nm) << ")\n";
        o << "\t\t(size " << format_nm_as_mm(pad.width_nm) << " " << format_nm_as_mm(pad.height_nm) << ")\n";
        if (pad.drill_nm > 0) {
            o << "\t\t(drill " << format_nm_as_mm(pad.drill_nm) << ")\n";
        }
        o << "\t\t(layers";
        for (const auto& ly : pad.layers) o << " " << quote_sexpr(ly);
        o << ")\n";
        if (pad.shape == "roundrect" && pad.roundrect_rratio > 0.0) {
            o << "\t\t(roundrect_rratio " << std::fixed << std::setprecision(3) << pad.roundrect_rratio << ")\n";
        }
        if (pad.has_mask_margin) {
            o << "\t\t(solder_mask_margin " << format_nm_as_mm(pad.solder_mask_margin_nm) << ")\n";
        }
        if (pad.has_paste_margin) {
            o << "\t\t(solder_paste_margin " << format_nm_as_mm(pad.solder_paste_margin_nm) << ")\n";
        }
        o << "\t\t(uuid " << quote_sexpr(footprint_uuid(fp.name, "pad:" + std::to_string(pi) + ":" + pad.number))
          << ")\n";
        o << "\t)\n";
    }

    if (!model_path.empty()) {
        o << "\t(model " << quote_sexpr(model_path) << "\n"
          << "\t\t(offset (xyz 0 0 0))\n\t\t(scale (xyz 1 1 1))\n\t\t(rotate (xyz 0 0 0))\n\t)\n";
    }
    o << "\t(embedded_fonts no)\n";
    o << ")\n";
    return o.str();
}

}  // namespace

const char* ipc_density_name(IpcDensity density) {
    switch (density) {
        case IpcDensity::Least:   return "least";
        case IpcDensity::Nominal: return "nominal";
        case IpcDensity::Most:    return "most";
    }
    return "nominal";
}

const char* ipc_density_code(IpcDensity density) {
    switch (density) {
        case IpcDensity::Least:   return "L";
        case IpcDensity::Nominal: return "N";
        case IpcDensity::Most:    return "M";
    }
    return "N";
}

bool parse_ipc_density(std::string_view text, IpcDensity& out) {
    const std::string low = ascii_lower(text);
    if (low == "least" || low == "l" || low == "c") {
        out = IpcDensity::Least;
        return true;
    }
    if (low == "nominal" || low == "n" || low == "b") {
        out = IpcDensity::Nominal;
        return true;
    }
    if (low == "most" || low == "m" || low == "a") {
        out = IpcDensity::Most;
        return true;
    }
    return false;
}

const char* package_family_name(PackageFamily family) {
    switch (family) {
        case PackageFamily::Chip:      return "chip";
        case PackageFamily::Sot:       return "sot";
        case PackageFamily::Soic:      return "soic";
        case PackageFamily::Tssop:     return "tssop";
        case PackageFamily::Qfp:       return "qfp";
        case PackageFamily::Qfn:       return "qfn";
        case PackageFamily::Bga:       return "bga";
        case PackageFamily::ThtRadial: return "tht_radial";
        case PackageFamily::ThtAxial:  return "tht_axial";
        case PackageFamily::PinHeader: return "pin_header";
    }
    return "chip";
}

bool parse_package_family(std::string_view text, PackageFamily& out) {
    const std::string low = ascii_lower(text);
    if (low == "chip") { out = PackageFamily::Chip; return true; }
    if (low == "sot") { out = PackageFamily::Sot; return true; }
    if (low == "soic") { out = PackageFamily::Soic; return true; }
    if (low == "tssop") { out = PackageFamily::Tssop; return true; }
    if (low == "qfp" || low == "lqfp" || low == "tqfp") { out = PackageFamily::Qfp; return true; }
    if (low == "qfn" || low == "dfn") { out = PackageFamily::Qfn; return true; }
    if (low == "bga") { out = PackageFamily::Bga; return true; }
    if (low == "tht_radial" || low == "radial") { out = PackageFamily::ThtRadial; return true; }
    if (low == "tht_axial" || low == "axial") { out = PackageFamily::ThtAxial; return true; }
    if (low == "pin_header" || low == "header") { out = PackageFamily::PinHeader; return true; }
    return false;
}

const char* polarity_style_name(PolarityStyle style) {
    switch (style) {
        case PolarityStyle::None:         return "none";
        case PolarityStyle::Pin1Only:     return "pin1";
        case PolarityStyle::PlusMinus:    return "plus_minus";
        case PolarityStyle::CathodeAnode: return "cathode_anode";
    }
    return "none";
}

bool parse_polarity_style(std::string_view text, PolarityStyle& out) {
    const std::string low = ascii_lower(text);
    if (low == "none") { out = PolarityStyle::None; return true; }
    if (low == "pin1" || low == "pin_1") { out = PolarityStyle::Pin1Only; return true; }
    if (low == "plus_minus" || low == "polarized") { out = PolarityStyle::PlusMinus; return true; }
    if (low == "cathode_anode" || low == "diode") { out = PolarityStyle::CathodeAnode; return true; }
    return false;
}

std::string format_nm_as_mm(std::int64_t nm) {
    if (nm == 0) return "0";
    const bool neg = nm < 0;
    const std::uint64_t abs_nm = neg
        ? (static_cast<std::uint64_t>(-(nm + 1)) + 1ULL)
        : static_cast<std::uint64_t>(nm);
    const std::uint64_t whole = abs_nm / 1000000ULL;
    const std::uint64_t frac = abs_nm % 1000000ULL;

    std::string out;
    if (neg) out.push_back('-');
    out += std::to_string(whole);
    if (frac != 0) {
        char fbuf[8];
        std::snprintf(fbuf, sizeof(fbuf), "%06llu", static_cast<unsigned long long>(frac));
        std::string fstr(fbuf);
        while (!fstr.empty() && fstr.back() == '0') fstr.pop_back();
        out.push_back('.');
        out += fstr;
    }
    return out;
}

std::vector<std::string> list_footprint_presets() {
    return {
        "0201", "0402", "0603", "0805", "1206", "1210", "1812", "2010", "2512",
        "SOT-23", "SOT-23-5", "SOT-23-6", "SOT-223",
        "SOIC-8", "SOIC-14", "SOIC-16",
        "TSSOP-8", "TSSOP-14", "TSSOP-16", "TSSOP-20",
        "LQFP-32", "LQFP-48",
        "QFN-24", "QFN-32", "DFN-8",
        "BGA-64",
        "THT-Radial-5mm", "THT-Axial-10mm", "THT-Axial-Diode-10mm",
        "PinHeader-1x4", "PinHeader-2x5",
    };
}

bool lookup_footprint_preset(std::string_view preset_name,
                             FootprintSpec& out,
                             IpcDensity density) {
    const std::string key = ascii_upper(preset_name);
    FootprintSpec s;
    s.density = density;
    const std::string dcode = ipc_density_code(density);

    auto make_chip = [&](const char* code, double bx, double by, double bh,
                         double tl, double tol_l, double tol_w, double tol_t) {
        s.family = PackageFamily::Chip;
        s.name = std::string("R_") + code + "_" + dcode;
        s.description = std::string("IPC-7351 ") + ipc_density_name(density) + " chip " + code;
        s.tags = std::string("chip ") + code + " smd ipc-7351";
        s.reference_prefix = "R";
        s.polarity = PolarityStyle::None;
        s.pin_count = 2;
        s.body_x_nm = {mm_to_nm(bx), mm_to_nm(tol_l)};
        s.body_y_nm = {mm_to_nm(by), mm_to_nm(tol_w)};
        s.body_height_nm = mm_to_nm(bh);
        s.lead_span_x_nm = s.body_x_nm;
        s.lead_length_nm = {mm_to_nm(tl), mm_to_nm(tol_t)};
        s.lead_width_nm = s.body_y_nm;
        out = s;
        return true;
    };

    if (key == "0201") return make_chip("0201", 0.60, 0.30, 0.25, 0.15, 0.03, 0.03, 0.03);
    if (key == "0402") return make_chip("0402", 1.00, 0.50, 0.35, 0.25, 0.05, 0.05, 0.05);
    if (key == "0603") return make_chip("0603", 1.60, 0.80, 0.45, 0.35, 0.10, 0.10, 0.10);
    if (key == "0805") return make_chip("0805", 2.00, 1.25, 0.55, 0.40, 0.10, 0.10, 0.10);
    if (key == "1206") return make_chip("1206", 3.20, 1.60, 0.60, 0.50, 0.15, 0.15, 0.15);
    if (key == "1210") return make_chip("1210", 3.20, 2.50, 0.60, 0.50, 0.15, 0.15, 0.15);
    if (key == "1812") return make_chip("1812", 4.50, 3.20, 0.65, 0.60, 0.20, 0.20, 0.20);
    if (key == "2010") return make_chip("2010", 5.00, 2.50, 0.65, 0.60, 0.20, 0.20, 0.20);
    if (key == "2512") return make_chip("2512", 6.35, 3.20, 0.65, 0.60, 0.20, 0.20, 0.20);

    if (key == "SOT-23" || key == "SOT-23-5" || key == "SOT-23-6") {
        s.family = PackageFamily::Sot;
        s.polarity = PolarityStyle::Pin1Only;
        s.pitch_nm = mm_to_nm(0.95);
        s.body_y_nm = {mm_to_nm(2.90), mm_to_nm(0.10)};
        s.body_height_nm = mm_to_nm(1.10);
        s.lead_length_nm = {mm_to_nm(0.45), mm_to_nm(0.10)};
        s.lead_width_nm = {mm_to_nm(0.40), mm_to_nm(0.05)};
        if (key == "SOT-23") {
            s.pin_count = 3;
            s.reference_prefix = "Q";
            s.body_x_nm = {mm_to_nm(1.30), mm_to_nm(0.10)};
            s.lead_span_x_nm = {mm_to_nm(2.40), mm_to_nm(0.15)};
        } else {
            s.pin_count = (key == "SOT-23-5") ? 5 : 6;
            s.reference_prefix = "U";
            s.body_x_nm = {mm_to_nm(1.60), mm_to_nm(0.10)};
            s.lead_span_x_nm = {mm_to_nm(2.80), mm_to_nm(0.15)};
        }
        s.name = key + "_" + dcode;
        out = s;
        return true;
    }
    if (key == "SOT-223") {
        s.family = PackageFamily::Sot;
        s.name = "SOT-223_" + dcode;
        s.reference_prefix = "U";
        s.polarity = PolarityStyle::Pin1Only;
        s.pin_count = 4;
        s.pitch_nm = mm_to_nm(2.30);
        s.body_x_nm = {mm_to_nm(3.50), mm_to_nm(0.15)};
        s.body_y_nm = {mm_to_nm(6.50), mm_to_nm(0.15)};
        s.body_height_nm = mm_to_nm(1.80);
        s.lead_span_x_nm = {mm_to_nm(7.00), mm_to_nm(0.20)};
        s.lead_length_nm = {mm_to_nm(0.90), mm_to_nm(0.15)};
        s.lead_width_nm = {mm_to_nm(0.75), mm_to_nm(0.08)};
        s.tab_width_nm = {mm_to_nm(3.00), mm_to_nm(0.10)};
        s.tab_length_nm = {mm_to_nm(0.90), mm_to_nm(0.15)};
        out = s;
        return true;
    }

    if (key == "SOIC-8" || key == "SOIC-14" || key == "SOIC-16") {
        s.family = PackageFamily::Soic;
        s.reference_prefix = "U";
        s.polarity = PolarityStyle::Pin1Only;
        s.pin_count = (key == "SOIC-8") ? 8 : (key == "SOIC-14" ? 14 : 16);
        s.pitch_nm = mm_to_nm(1.27);
        s.body_x_nm = {mm_to_nm(3.90), mm_to_nm(0.10)};
        const double by = (key == "SOIC-8") ? 4.90 : (key == "SOIC-14" ? 8.65 : 9.90);
        s.body_y_nm = {mm_to_nm(by), mm_to_nm(0.10)};
        s.body_height_nm = mm_to_nm(1.75);
        s.lead_span_x_nm = {mm_to_nm(6.00), mm_to_nm(0.20)};
        s.lead_length_nm = {mm_to_nm(0.65), mm_to_nm(0.15)};
        s.lead_width_nm = {mm_to_nm(0.41), mm_to_nm(0.05)};
        s.name = key + "_3.9x" + format_nm_as_mm(s.body_y_nm.nominal_nm) + "mm_P1.27mm_" + dcode;
        out = s;
        return true;
    }

    if (key == "TSSOP-8" || key == "TSSOP-14" || key == "TSSOP-16" || key == "TSSOP-20") {
        s.family = PackageFamily::Tssop;
        s.reference_prefix = "U";
        s.polarity = PolarityStyle::Pin1Only;
        s.pin_count = (key == "TSSOP-8") ? 8 : (key == "TSSOP-14" ? 14 : (key == "TSSOP-16" ? 16 : 20));
        s.pitch_nm = mm_to_nm(0.65);
        s.body_x_nm = {mm_to_nm(4.40), mm_to_nm(0.10)};
        const double by = (key == "TSSOP-8") ? 3.00 : (key == "TSSOP-14" ? 5.00 : (key == "TSSOP-16" ? 5.00 : 6.50));
        s.body_y_nm = {mm_to_nm(by), mm_to_nm(0.10)};
        s.body_height_nm = mm_to_nm(1.20);
        s.lead_span_x_nm = {mm_to_nm(6.40), mm_to_nm(0.20)};
        s.lead_length_nm = {mm_to_nm(0.60), mm_to_nm(0.15)};
        s.lead_width_nm = {mm_to_nm(0.245), mm_to_nm(0.055)};
        s.name = key + "_4.4x" + format_nm_as_mm(s.body_y_nm.nominal_nm) + "mm_P0.65mm_" + dcode;
        out = s;
        return true;
    }

    if (key == "LQFP-32" || key == "LQFP-48") {
        s.family = PackageFamily::Qfp;
        s.reference_prefix = "U";
        s.polarity = PolarityStyle::Pin1Only;
        s.pin_count = (key == "LQFP-32") ? 32 : 48;
        s.pins_x = s.pin_count / 4;
        s.pins_y = s.pin_count / 4;
        s.pitch_nm = mm_to_nm((key == "LQFP-32") ? 0.80 : 0.50);
        s.body_x_nm = {mm_to_nm(7.00), mm_to_nm(0.10)};
        s.body_y_nm = {mm_to_nm(7.00), mm_to_nm(0.10)};
        s.body_height_nm = mm_to_nm(1.60);
        s.lead_span_x_nm = {mm_to_nm(9.00), mm_to_nm(0.20)};
        s.lead_span_y_nm = {mm_to_nm(9.00), mm_to_nm(0.20)};
        s.lead_length_nm = {mm_to_nm(0.60), mm_to_nm(0.15)};
        s.lead_width_nm = (key == "LQFP-32")
            ? DimTolNm{mm_to_nm(0.37), mm_to_nm(0.07)}
            : DimTolNm{mm_to_nm(0.22), mm_to_nm(0.04)};
        s.name = key + "_7x7mm_P" + format_nm_as_mm(s.pitch_nm) + "mm_" + dcode;
        out = s;
        return true;
    }

    if (key == "QFN-24" || key == "QFN-32" || key == "DFN-8") {
        s.family = PackageFamily::Qfn;
        s.reference_prefix = "U";
        s.polarity = PolarityStyle::Pin1Only;
        if (key == "DFN-8") {
            s.dual_row_dfn = true;
            s.pin_count = 8;
            s.pins_x = 0;
            s.pins_y = 4;
            s.pitch_nm = mm_to_nm(0.65);
            s.body_x_nm = {mm_to_nm(3.00), mm_to_nm(0.05)};
            s.body_y_nm = {mm_to_nm(3.00), mm_to_nm(0.05)};
            s.body_height_nm = mm_to_nm(0.90);
            s.lead_span_x_nm = s.body_x_nm;
            s.lead_length_nm = {mm_to_nm(0.40), mm_to_nm(0.05)};
            s.lead_width_nm = {mm_to_nm(0.30), mm_to_nm(0.05)};
            s.ep_width_nm = mm_to_nm(1.60);
            s.ep_length_nm = mm_to_nm(2.40);
            s.name = "DFN-8-1EP_3x3mm_P0.65mm_" + dcode;
        } else if (key == "QFN-24") {
            s.pin_count = 24;
            s.pins_x = 6;
            s.pins_y = 6;
            s.pitch_nm = mm_to_nm(0.50);
            s.body_x_nm = {mm_to_nm(4.00), mm_to_nm(0.05)};
            s.body_y_nm = {mm_to_nm(4.00), mm_to_nm(0.05)};
            s.body_height_nm = mm_to_nm(0.90);
            s.lead_span_x_nm = s.body_x_nm;
            s.lead_span_y_nm = s.body_y_nm;
            s.lead_length_nm = {mm_to_nm(0.40), mm_to_nm(0.05)};
            s.lead_width_nm = {mm_to_nm(0.25), mm_to_nm(0.05)};
            s.ep_width_nm = mm_to_nm(2.65);
            s.ep_length_nm = mm_to_nm(2.65);
            s.name = "QFN-24-1EP_4x4mm_P0.5mm_" + dcode;
        } else {
            s.pin_count = 32;
            s.pins_x = 8;
            s.pins_y = 8;
            s.pitch_nm = mm_to_nm(0.50);
            s.body_x_nm = {mm_to_nm(5.00), mm_to_nm(0.05)};
            s.body_y_nm = {mm_to_nm(5.00), mm_to_nm(0.05)};
            s.body_height_nm = mm_to_nm(0.90);
            s.lead_span_x_nm = s.body_x_nm;
            s.lead_span_y_nm = s.body_y_nm;
            s.lead_length_nm = {mm_to_nm(0.40), mm_to_nm(0.05)};
            s.lead_width_nm = {mm_to_nm(0.25), mm_to_nm(0.05)};
            s.ep_width_nm = mm_to_nm(3.45);
            s.ep_length_nm = mm_to_nm(3.45);
            s.name = "QFN-32-1EP_5x5mm_P0.5mm_" + dcode;
        }
        out = s;
        return true;
    }

    if (key == "BGA-64") {
        s.family = PackageFamily::Bga;
        s.name = "BGA-64_8x8mm_P0.8mm_" + dcode;
        s.reference_prefix = "U";
        s.polarity = PolarityStyle::Pin1Only;
        s.pins_x = 8;
        s.pins_y = 8;
        s.pin_count = 64;
        s.pitch_nm = mm_to_nm(0.80);
        s.ball_diameter_nm = mm_to_nm(0.45);
        s.body_x_nm = {mm_to_nm(8.00), mm_to_nm(0.10)};
        s.body_y_nm = {mm_to_nm(8.00), mm_to_nm(0.10)};
        s.body_height_nm = mm_to_nm(1.20);
        out = s;
        return true;
    }

    if (key == "THT-RADIAL-5MM") {
        s.family = PackageFamily::ThtRadial;
        s.name = "CP_Radial_D10mm_P5mm_" + dcode;
        s.reference_prefix = "C";
        s.polarity = PolarityStyle::PlusMinus;
        s.pin_count = 2;
        s.body_diameter_nm = mm_to_nm(10.00);
        s.body_height_nm = mm_to_nm(12.50);
        s.lead_spacing_nm = mm_to_nm(5.00);
        s.lead_diameter_nm = mm_to_nm(0.60);
        out = s;
        return true;
    }

    if (key == "THT-AXIAL-10MM") {
        s.family = PackageFamily::ThtAxial;
        s.name = "R_Axial_L6.3mm_D2.5mm_P10.16mm_" + dcode;
        s.reference_prefix = "R";
        s.polarity = PolarityStyle::None;
        s.pin_count = 2;
        s.body_x_nm = {mm_to_nm(6.30), mm_to_nm(0.20)};
        s.body_y_nm = {mm_to_nm(2.50), mm_to_nm(0.15)};
        s.body_height_nm = mm_to_nm(2.50);
        s.lead_spacing_nm = mm_to_nm(10.16);
        s.lead_diameter_nm = mm_to_nm(0.60);
        out = s;
        return true;
    }

    if (key == "THT-AXIAL-DIODE-10MM") {
        s.family = PackageFamily::ThtAxial;
        s.name = "D_Axial_L5mm_D2.5mm_P10.16mm_" + dcode;
        s.reference_prefix = "D";
        s.polarity = PolarityStyle::CathodeAnode;
        s.pin_count = 2;
        s.body_x_nm = {mm_to_nm(5.00), mm_to_nm(0.20)};
        s.body_y_nm = {mm_to_nm(2.50), mm_to_nm(0.15)};
        s.body_height_nm = mm_to_nm(2.50);
        s.lead_spacing_nm = mm_to_nm(10.16);
        s.lead_diameter_nm = mm_to_nm(0.80);
        out = s;
        return true;
    }

    if (key == "PINHEADER-1X4" || key == "PINHEADER-2X5") {
        s.family = PackageFamily::PinHeader;
        s.reference_prefix = "J";
        s.polarity = PolarityStyle::Pin1Only;
        s.pitch_nm = mm_to_nm(2.54);
        s.pins_y = (key == "PINHEADER-1X4") ? 1 : 2;
        s.pins_x = (key == "PINHEADER-1X4") ? 4 : 5;
        s.pin_count = s.pins_x * s.pins_y;
        // 0.64 mm square pin diagonal = 0.64 * sqrt(2) = 0.905097 mm.
        s.lead_diameter_nm = llround_nm(640000.0 * std::sqrt(2.0));
        s.body_x_nm = {static_cast<std::int64_t>(s.pins_x) * s.pitch_nm, mm_to_nm(0.15)};
        s.body_y_nm = {static_cast<std::int64_t>(s.pins_y) * s.pitch_nm, mm_to_nm(0.15)};
        s.body_height_nm = mm_to_nm(8.50);
        s.name = "PinHeader_" + std::to_string(s.pins_y) + "x" + std::to_string(s.pins_x) +
                 "_P2.54mm_Vertical_" + dcode;
        out = s;
        return true;
    }

    return false;
}

bool parse_footprint_spec_json(std::string_view json_text,
                               FootprintSpec& out,
                               std::string& error) {
    detail::JsonValue root;
    detail::StrictJsonParser parser(json_text);
    if (!parser.parse(root, error)) return false;
    if (root.kind != detail::JsonValue::Kind::Object) {
        error = "footprint spec must be a JSON object";
        return false;
    }

    const auto& obj = root.obj_val;
    FootprintSpec spec;

    // Optional density first so preset lookup inherits it.
    if (const auto it = obj.find("density"); it != obj.end()) {
        if (it->second.kind != detail::JsonValue::Kind::String ||
            !parse_ipc_density(it->second.str_val, spec.density)) {
            error = "invalid density (expected least, nominal or most)";
            return false;
        }
    }

    if (const auto it = obj.find("preset"); it != obj.end()) {
        if (it->second.kind != detail::JsonValue::Kind::String) {
            error = "preset must be a string";
            return false;
        }
        if (!lookup_footprint_preset(it->second.str_val, spec, spec.density)) {
            error = "unknown footprint preset '" + it->second.str_val + "'";
            return false;
        }
    }

    auto read_mm = [&](const std::string& key, std::int64_t& dst) -> bool {
        const auto it = obj.find(key);
        if (it == obj.end()) return true;
        if (it->second.kind != detail::JsonValue::Kind::Number || !std::isfinite(it->second.num_val)) {
            error = "field '" + key + "' must be a finite number";
            return false;
        }
        dst = mm_to_nm(it->second.num_val);
        return true;
    };

    auto read_int = [&](const std::string& key, int& dst) -> bool {
        const auto it = obj.find(key);
        if (it == obj.end()) return true;
        if (it->second.kind != detail::JsonValue::Kind::Number || !std::isfinite(it->second.num_val)) {
            error = "field '" + key + "' must be an integer";
            return false;
        }
        const double rounded = std::round(it->second.num_val);
        if (std::abs(it->second.num_val - rounded) > 1e-9 || rounded < 0.0 || rounded > 10000.0) {
            error = "field '" + key + "' is out of integer range";
            return false;
        }
        dst = static_cast<int>(rounded);
        return true;
    };

    auto read_str = [&](const std::string& key, std::string& dst) -> bool {
        const auto it = obj.find(key);
        if (it == obj.end()) return true;
        if (it->second.kind != detail::JsonValue::Kind::String) {
            error = "field '" + key + "' must be a string";
            return false;
        }
        dst = it->second.str_val;
        return true;
    };

    // Check unknown keys strictly.
    static const std::array<const char*, 43> kAllowedKeys = {
        "schema_version", "preset", "family", "density", "name", "description", "tags",
        "reference_prefix", "polarity", "dual_row_dfn",
        "body_x_mm", "body_x_tol_mm", "body_y_mm", "body_y_tol_mm",
        "body_diameter_mm", "body_height_mm",
        "lead_span_x_mm", "lead_span_x_tol_mm", "lead_span_y_mm", "lead_span_y_tol_mm",
        "lead_length_mm", "lead_length_tol_mm", "lead_width_mm", "lead_width_tol_mm",
        "tab_width_mm", "tab_width_tol_mm", "tab_length_mm", "tab_length_tol_mm",
        "pitch_mm", "pitch_y_mm", "pin_count", "pins_x", "pins_y",
        "ep_width_mm", "ep_length_mm", "ep_pad_name", "target_paste_ratio",
        "ball_diameter_mm", "lead_diameter_mm", "lead_spacing_mm",
        "fab_tol_mm", "place_tol_mm", "solder_mask_margin_mm",
    };
    static const std::array<const char*, 5> kAllowedExtraKeys = {
        "min_mask_bridge_mm", "solder_paste_margin_mm", "silk_clearance_mm",
        "courtyard_grid_mm", "silk_stroke_mm",
    };
    for (const auto& [k, _] : obj) {
        const bool ok1 = std::find(kAllowedKeys.begin(), kAllowedKeys.end(), k) != kAllowedKeys.end();
        const bool ok2 = std::find(kAllowedExtraKeys.begin(), kAllowedExtraKeys.end(), k) != kAllowedExtraKeys.end();
        if (!ok1 && !ok2) {
            error = "unknown key '" + k + "' in footprint spec";
            return false;
        }
    }

    if (const auto it = obj.find("schema_version"); it != obj.end()) {
        int sv = 0;
        if (!read_int("schema_version", sv) || sv != 1) {
            error = "schema_version must be 1";
            return false;
        }
    }
    if (const auto it = obj.find("family"); it != obj.end()) {
        if (it->second.kind != detail::JsonValue::Kind::String ||
            !parse_package_family(it->second.str_val, spec.family)) {
            error = "invalid package family";
            return false;
        }
        if (ascii_lower(it->second.str_val) == "dfn") spec.dual_row_dfn = true;
    }
    if (const auto it = obj.find("dual_row_dfn"); it != obj.end()) {
        if (it->second.kind != detail::JsonValue::Kind::Bool) {
            error = "dual_row_dfn must be a boolean";
            return false;
        }
        spec.dual_row_dfn = it->second.bool_val;
    }
    if (const auto it = obj.find("polarity"); it != obj.end()) {
        if (it->second.kind != detail::JsonValue::Kind::String ||
            !parse_polarity_style(it->second.str_val, spec.polarity)) {
            error = "invalid polarity (expected none, pin1, plus_minus or cathode_anode)";
            return false;
        }
    }
    if (const auto it = obj.find("target_paste_ratio"); it != obj.end()) {
        if (it->second.kind != detail::JsonValue::Kind::Number || !std::isfinite(it->second.num_val)) {
            error = "target_paste_ratio must be a finite number";
            return false;
        }
        spec.target_paste_ratio = it->second.num_val;
    }

    if (!read_str("name", spec.name) ||
        !read_str("description", spec.description) ||
        !read_str("tags", spec.tags) ||
        !read_str("reference_prefix", spec.reference_prefix) ||
        !read_str("ep_pad_name", spec.ep_pad_name)) {
        return false;
    }

    if (!read_mm("body_x_mm", spec.body_x_nm.nominal_nm) ||
        !read_mm("body_x_tol_mm", spec.body_x_nm.tol_nm) ||
        !read_mm("body_y_mm", spec.body_y_nm.nominal_nm) ||
        !read_mm("body_y_tol_mm", spec.body_y_nm.tol_nm) ||
        !read_mm("body_diameter_mm", spec.body_diameter_nm) ||
        !read_mm("body_height_mm", spec.body_height_nm) ||
        !read_mm("lead_span_x_mm", spec.lead_span_x_nm.nominal_nm) ||
        !read_mm("lead_span_x_tol_mm", spec.lead_span_x_nm.tol_nm) ||
        !read_mm("lead_span_y_mm", spec.lead_span_y_nm.nominal_nm) ||
        !read_mm("lead_span_y_tol_mm", spec.lead_span_y_nm.tol_nm) ||
        !read_mm("lead_length_mm", spec.lead_length_nm.nominal_nm) ||
        !read_mm("lead_length_tol_mm", spec.lead_length_nm.tol_nm) ||
        !read_mm("lead_width_mm", spec.lead_width_nm.nominal_nm) ||
        !read_mm("lead_width_tol_mm", spec.lead_width_nm.tol_nm) ||
        !read_mm("tab_width_mm", spec.tab_width_nm.nominal_nm) ||
        !read_mm("tab_width_tol_mm", spec.tab_width_nm.tol_nm) ||
        !read_mm("tab_length_mm", spec.tab_length_nm.nominal_nm) ||
        !read_mm("tab_length_tol_mm", spec.tab_length_nm.tol_nm) ||
        !read_mm("pitch_mm", spec.pitch_nm) ||
        !read_mm("pitch_y_mm", spec.pitch_y_nm) ||
        !read_mm("ep_width_mm", spec.ep_width_nm) ||
        !read_mm("ep_length_mm", spec.ep_length_nm) ||
        !read_mm("ball_diameter_mm", spec.ball_diameter_nm) ||
        !read_mm("lead_diameter_mm", spec.lead_diameter_nm) ||
        !read_mm("lead_spacing_mm", spec.lead_spacing_nm) ||
        !read_mm("fab_tol_mm", spec.fab_tol_nm) ||
        !read_mm("place_tol_mm", spec.place_tol_nm) ||
        !read_mm("solder_mask_margin_mm", spec.solder_mask_margin_nm) ||
        !read_mm("min_mask_bridge_mm", spec.min_mask_bridge_nm) ||
        !read_mm("solder_paste_margin_mm", spec.solder_paste_margin_nm) ||
        !read_mm("silk_clearance_mm", spec.silk_clearance_nm) ||
        !read_mm("courtyard_grid_mm", spec.courtyard_grid_nm) ||
        !read_mm("silk_stroke_mm", spec.silk_stroke_nm)) {
        return false;
    }

    if (!read_int("pin_count", spec.pin_count) ||
        !read_int("pins_x", spec.pins_x) ||
        !read_int("pins_y", spec.pins_y)) {
        return false;
    }

    out = spec;
    return validate_footprint_spec(out, error);
}

bool validate_footprint_spec(const FootprintSpec& spec, std::string& error) {
    if (spec.fab_tol_nm < 0 || spec.place_tol_nm < 0 || spec.silk_clearance_nm < 0 ||
        spec.silk_stroke_nm <= 0 || spec.fab_stroke_nm <= 0 || spec.courtyard_stroke_nm <= 0 ||
        spec.min_mask_bridge_nm < 0 || spec.courtyard_grid_nm < 0) {
        error = "process tolerances and stroke widths must be valid non-negative values";
        return false;
    }
    if ((spec.ep_width_nm > 0 || spec.ep_length_nm > 0) &&
        (spec.ep_width_nm <= 0 || spec.ep_length_nm <= 0)) {
        error = "exposed thermal pad requires positive width and length";
        return false;
    }
    if (spec.ep_width_nm > 0 &&
        (!std::isfinite(spec.target_paste_ratio) ||
         spec.target_paste_ratio < 0.50 || spec.target_paste_ratio > 0.75)) {
        error = "target_paste_ratio must be in [0.50, 0.75]";
        return false;
    }

    switch (spec.family) {
        case PackageFamily::Chip:
            if (spec.body_x_nm.nominal_nm <= 0 || spec.body_y_nm.nominal_nm <= 0 ||
                spec.lead_length_nm.nominal_nm <= 0) {
                error = "chip package requires positive body_x, body_y and lead_length";
                return false;
            }
            return true;
        case PackageFamily::Sot:
            if (spec.pin_count < 3 || spec.pin_count > 6 || spec.pitch_nm <= 0 ||
                spec.lead_span_x_nm.nominal_nm <= 0 || spec.lead_length_nm.nominal_nm <= 0 ||
                spec.lead_width_nm.nominal_nm <= 0 || spec.body_x_nm.nominal_nm <= 0 ||
                spec.body_y_nm.nominal_nm <= 0) {
                error = "sot package requires 3..6 pins and positive body, pitch and lead dimensions";
                return false;
            }
            return true;
        case PackageFamily::Soic:
        case PackageFamily::Tssop:
            if (spec.pin_count < 4 || (spec.pin_count % 2) != 0 || spec.pitch_nm <= 0 ||
                spec.lead_span_x_nm.nominal_nm <= 0 || spec.lead_length_nm.nominal_nm <= 0 ||
                spec.lead_width_nm.nominal_nm <= 0 || spec.body_x_nm.nominal_nm <= 0 ||
                spec.body_y_nm.nominal_nm <= 0) {
                error = "dual-row gull-wing package requires even pin_count >= 4 and positive dimensions";
                return false;
            }
            return true;
        case PackageFamily::Qfp: {
            const int px = spec.pins_x > 0 ? spec.pins_x : (spec.pin_count / 4);
            const int py = spec.pins_y > 0 ? spec.pins_y : (spec.pin_count / 4);
            if (px < 1 || py < 1 || 2 * (px + py) != spec.pin_count || spec.pitch_nm <= 0 ||
                spec.lead_span_x_nm.nominal_nm <= 0 || spec.lead_length_nm.nominal_nm <= 0 ||
                spec.lead_width_nm.nominal_nm <= 0 || spec.body_x_nm.nominal_nm <= 0 ||
                spec.body_y_nm.nominal_nm <= 0) {
                error = "qfp package requires valid pins_x/pins_y matching pin_count and positive dimensions";
                return false;
            }
            return true;
        }
        case PackageFamily::Qfn: {
            const int px = spec.dual_row_dfn ? 0 : (spec.pins_x > 0 ? spec.pins_x : (spec.pin_count / 4));
            const int py = spec.dual_row_dfn ? (spec.pins_y > 0 ? spec.pins_y : (spec.pin_count / 2))
                                             : (spec.pins_y > 0 ? spec.pins_y : (spec.pin_count / 4));
            if (py < 1 || (!spec.dual_row_dfn && px < 1) || 2 * (px + py) != spec.pin_count ||
                spec.pitch_nm <= 0 || spec.lead_length_nm.nominal_nm <= 0 ||
                spec.lead_width_nm.nominal_nm <= 0 || spec.body_x_nm.nominal_nm <= 0 ||
                spec.body_y_nm.nominal_nm <= 0) {
                error = "qfn/dfn package requires valid pin counts and positive body, pitch and lead dimensions";
                return false;
            }
            return true;
        }
        case PackageFamily::Bga:
            if (spec.pins_x < 2 || spec.pins_y < 2 || spec.pitch_nm <= 0 ||
                spec.ball_diameter_nm <= 0 || spec.body_x_nm.nominal_nm <= 0 ||
                spec.body_y_nm.nominal_nm <= 0) {
                error = "bga package requires pins_x >= 2, pins_y >= 2 and positive pitch, ball and body";
                return false;
            }
            return true;
        case PackageFamily::ThtRadial:
            if (spec.body_diameter_nm <= 0 || spec.lead_spacing_nm <= 0 || spec.lead_diameter_nm <= 0) {
                error = "tht_radial package requires positive body_diameter, lead_spacing and lead_diameter";
                return false;
            }
            return true;
        case PackageFamily::ThtAxial:
            if (spec.body_x_nm.nominal_nm <= 0 || spec.body_y_nm.nominal_nm <= 0 ||
                spec.lead_spacing_nm <= 0 || spec.lead_diameter_nm <= 0) {
                error = "tht_axial package requires positive body, lead_spacing and lead_diameter";
                return false;
            }
            return true;
        case PackageFamily::PinHeader:
            if (spec.pins_x < 1 || spec.pins_y < 1 || spec.pins_y > 2 ||
                spec.pitch_nm <= 0 || spec.lead_diameter_nm <= 0) {
                error = "pin_header requires pins_y in 1..2, pins_x >= 1 and positive pitch and lead_diameter";
                return false;
            }
            return true;
    }
    return false;
}

GeneratedFootprint generate_footprint(const FootprintSpec& input_spec, std::string_view model_path) {
    std::string err;
    if (!validate_footprint_spec(input_spec, err)) {
        throw std::invalid_argument("footprint_gen: " + err);
    }

    FootprintSpec spec = input_spec;
    if (spec.family == PackageFamily::Chip) {
        if (spec.lead_span_x_nm.nominal_nm <= 0) spec.lead_span_x_nm = spec.body_x_nm;
        if (spec.lead_width_nm.nominal_nm <= 0) spec.lead_width_nm = spec.body_y_nm;
    } else if (spec.family == PackageFamily::Qfp) {
        if (spec.pins_x <= 0) spec.pins_x = spec.pin_count / 4;
        if (spec.pins_y <= 0) spec.pins_y = spec.pin_count / 4;
        if (spec.lead_span_y_nm.nominal_nm <= 0) spec.lead_span_y_nm = spec.lead_span_x_nm;
    } else if (spec.family == PackageFamily::Qfn) {
        if (spec.dual_row_dfn) {
            spec.pins_x = 0;
            if (spec.pins_y <= 0) spec.pins_y = spec.pin_count / 2;
        } else {
            if (spec.pins_x <= 0) spec.pins_x = spec.pin_count / 4;
            if (spec.pins_y <= 0) spec.pins_y = spec.pin_count / 4;
        }
        if (spec.lead_span_x_nm.nominal_nm <= 0) spec.lead_span_x_nm = spec.body_x_nm;
        if (spec.lead_span_y_nm.nominal_nm <= 0) spec.lead_span_y_nm = spec.body_y_nm;
    } else if (spec.family == PackageFamily::Bga) {
        spec.pin_count = spec.pins_x * spec.pins_y;
        if (spec.pitch_y_nm <= 0) spec.pitch_y_nm = spec.pitch_nm;
    } else if (spec.family == PackageFamily::PinHeader) {
        spec.pin_count = spec.pins_x * spec.pins_y;
        if (spec.pitch_y_nm <= 0) spec.pitch_y_nm = spec.pitch_nm;
        if (spec.body_x_nm.nominal_nm <= 0) {
            spec.body_x_nm = {static_cast<std::int64_t>(spec.pins_x) * spec.pitch_nm, 150000};
        }
        if (spec.body_y_nm.nominal_nm <= 0) {
            spec.body_y_nm = {static_cast<std::int64_t>(spec.pins_y) * spec.pitch_y_nm, 150000};
        }
    }

    GeneratedFootprint out;
    out.spec = spec;
    out.name = spec.name.empty() ? auto_footprint_name(spec) : spec.name;

    std::int64_t courtyard_excess_nm = 250000;
    bool is_circular_body = false;
    std::int64_t body_half_x_nm = spec.body_x_nm.nominal_nm / 2;
    std::int64_t body_half_y_nm = spec.body_y_nm.nominal_nm / 2;
    std::int64_t body_radius_nm = spec.body_diameter_nm / 2;

    // 1. Compute pads according to IPC-7351B/C or IPC-7251 formulas.
    switch (spec.family) {
        case PackageFamily::Chip: {
            const IpcGoalsNm goals = ipc_goals_chip(spec.body_x_nm.nominal_nm, spec.density);
            const TwoTerminalLand land = solve_ipc_two_side_land(
                spec.lead_span_x_nm, spec.lead_length_nm, spec.lead_width_nm,
                goals, spec.fab_tol_nm, spec.place_tol_nm);
            courtyard_excess_nm = goals.courtyard_excess_nm;
            out.metrics.z_max_nm = land.z_max_nm;
            out.metrics.g_min_nm = land.g_min_nm;
            out.metrics.pad_length_nm = land.pad_len_nm;
            out.metrics.pad_width_nm = land.pad_wid_nm;
            out.metrics.pad_center_span_nm = land.center_span_nm;

            const std::int64_t cx = land.center_span_nm / 2;
            const double rr = compute_roundrect_ratio(land.pad_len_nm, land.pad_wid_nm);
            const std::string p1_name = (spec.polarity == PolarityStyle::CathodeAnode) ? "K"
                                      : (spec.polarity == PolarityStyle::PlusMinus ? "+" : "1");
            const std::string p2_name = (spec.polarity == PolarityStyle::CathodeAnode) ? "A"
                                      : (spec.polarity == PolarityStyle::PlusMinus ? "-" : "2");
            for (int idx = 0; idx < 2; ++idx) {
                FootprintPad p;
                p.number = (idx == 0) ? p1_name : p2_name;
                p.type = "smd";
                p.shape = "roundrect";
                p.x_nm = (idx == 0) ? -cx : cx;
                p.y_nm = 0;
                p.width_nm = land.pad_len_nm;
                p.height_nm = land.pad_wid_nm;
                p.roundrect_rratio = rr;
                p.layers = {"F.Cu", "F.Mask", "F.Paste"};
                out.pads.push_back(std::move(p));
            }
            break;
        }
        case PackageFamily::Sot: {
            const IpcGoalsNm goals = ipc_goals_gullwing(spec.pitch_nm, spec.density);
            const TwoTerminalLand land = solve_ipc_two_side_land(
                spec.lead_span_x_nm, spec.lead_length_nm, spec.lead_width_nm,
                goals, spec.fab_tol_nm, spec.place_tol_nm);
            courtyard_excess_nm = goals.courtyard_excess_nm;
            out.metrics.z_max_nm = land.z_max_nm;
            out.metrics.g_min_nm = land.g_min_nm;
            out.metrics.pad_length_nm = land.pad_len_nm;
            out.metrics.pad_width_nm = land.pad_wid_nm;
            out.metrics.pad_center_span_nm = land.center_span_nm;

            const std::int64_t cx = land.center_span_nm / 2;
            const double rr = compute_roundrect_ratio(land.pad_len_nm, land.pad_wid_nm);
            auto add_pad = [&](int num, std::int64_t x, std::int64_t y, std::int64_t w, std::int64_t h) {
                FootprintPad p;
                p.number = std::to_string(num);
                p.type = "smd";
                p.shape = "roundrect";
                p.x_nm = x;
                p.y_nm = y;
                p.width_nm = w;
                p.height_nm = h;
                p.roundrect_rratio = compute_roundrect_ratio(w, h);
                p.layers = {"F.Cu", "F.Mask", "F.Paste"};
                out.pads.push_back(std::move(p));
            };

            if (spec.pin_count == 3) {
                add_pad(1, -cx, -spec.pitch_nm, land.pad_len_nm, land.pad_wid_nm);
                add_pad(2, -cx, spec.pitch_nm, land.pad_len_nm, land.pad_wid_nm);
                add_pad(3, cx, 0, land.pad_len_nm, land.pad_wid_nm);
            } else if (spec.pin_count == 4 && spec.tab_width_nm.nominal_nm > 0) {
                add_pad(1, -cx, -spec.pitch_nm, land.pad_len_nm, land.pad_wid_nm);
                add_pad(2, -cx, 0, land.pad_len_nm, land.pad_wid_nm);
                add_pad(3, -cx, spec.pitch_nm, land.pad_len_nm, land.pad_wid_nm);
                const DimTolNm tab_len = spec.tab_length_nm.nominal_nm > 0 ? spec.tab_length_nm : spec.lead_length_nm;
                const TwoTerminalLand tab_land = solve_ipc_two_side_land(
                    spec.lead_span_x_nm, tab_len, spec.tab_width_nm,
                    goals, spec.fab_tol_nm, spec.place_tol_nm);
                add_pad(4, tab_land.center_span_nm / 2, 0, tab_land.pad_len_nm, tab_land.pad_wid_nm);
            } else if (spec.pin_count == 5) {
                add_pad(1, -cx, -spec.pitch_nm, land.pad_len_nm, land.pad_wid_nm);
                add_pad(2, -cx, 0, land.pad_len_nm, land.pad_wid_nm);
                add_pad(3, -cx, spec.pitch_nm, land.pad_len_nm, land.pad_wid_nm);
                add_pad(4, cx, spec.pitch_nm, land.pad_len_nm, land.pad_wid_nm);
                add_pad(5, cx, -spec.pitch_nm, land.pad_len_nm, land.pad_wid_nm);
            } else {
                const int left_n = (spec.pin_count + 1) / 2;
                const int right_n = spec.pin_count - left_n;
                for (int i = 0; i < left_n; ++i) {
                    const std::int64_t y = llround_nm((static_cast<double>(i) - 0.5 * (left_n - 1)) *
                                                      static_cast<double>(spec.pitch_nm));
                    add_pad(i + 1, -cx, y, land.pad_len_nm, land.pad_wid_nm);
                }
                for (int i = 0; i < right_n; ++i) {
                    const std::int64_t y = llround_nm((0.5 * (right_n - 1) - static_cast<double>(i)) *
                                                      static_cast<double>(spec.pitch_nm));
                    add_pad(left_n + i + 1, cx, y, land.pad_len_nm, land.pad_wid_nm);
                }
            }
            (void)rr;
            break;
        }
        case PackageFamily::Soic:
        case PackageFamily::Tssop: {
            const IpcGoalsNm goals = ipc_goals_gullwing(spec.pitch_nm, spec.density);
            const TwoTerminalLand land = solve_ipc_two_side_land(
                spec.lead_span_x_nm, spec.lead_length_nm, spec.lead_width_nm,
                goals, spec.fab_tol_nm, spec.place_tol_nm);
            courtyard_excess_nm = goals.courtyard_excess_nm;
            out.metrics.z_max_nm = land.z_max_nm;
            out.metrics.g_min_nm = land.g_min_nm;
            out.metrics.pad_length_nm = land.pad_len_nm;
            out.metrics.pad_width_nm = land.pad_wid_nm;
            out.metrics.pad_center_span_nm = land.center_span_nm;

            const int half_n = spec.pin_count / 2;
            const std::int64_t cx = land.center_span_nm / 2;
            const double rr = compute_roundrect_ratio(land.pad_len_nm, land.pad_wid_nm);
            for (int i = 0; i < half_n; ++i) {
                FootprintPad p;
                p.number = std::to_string(i + 1);
                p.type = "smd";
                p.shape = "roundrect";
                p.x_nm = -cx;
                p.y_nm = llround_nm((static_cast<double>(i) - 0.5 * (half_n - 1)) *
                                    static_cast<double>(spec.pitch_nm));
                p.width_nm = land.pad_len_nm;
                p.height_nm = land.pad_wid_nm;
                p.roundrect_rratio = rr;
                p.layers = {"F.Cu", "F.Mask", "F.Paste"};
                out.pads.push_back(std::move(p));
            }
            for (int i = 0; i < half_n; ++i) {
                FootprintPad p;
                p.number = std::to_string(half_n + i + 1);
                p.type = "smd";
                p.shape = "roundrect";
                p.x_nm = cx;
                p.y_nm = llround_nm((0.5 * (half_n - 1) - static_cast<double>(i)) *
                                    static_cast<double>(spec.pitch_nm));
                p.width_nm = land.pad_len_nm;
                p.height_nm = land.pad_wid_nm;
                p.roundrect_rratio = rr;
                p.layers = {"F.Cu", "F.Mask", "F.Paste"};
                out.pads.push_back(std::move(p));
            }
            break;
        }
        case PackageFamily::Qfp:
        case PackageFamily::Qfn: {
            const IpcGoalsNm goals = (spec.family == PackageFamily::Qfp)
                ? ipc_goals_gullwing(spec.pitch_nm, spec.density)
                : ipc_goals_qfn(spec.density);
            const TwoTerminalLand land_x = solve_ipc_two_side_land(
                spec.lead_span_x_nm, spec.lead_length_nm, spec.lead_width_nm,
                goals, spec.fab_tol_nm, spec.place_tol_nm);
            const TwoTerminalLand land_y = solve_ipc_two_side_land(
                spec.lead_span_y_nm, spec.lead_length_nm, spec.lead_width_nm,
                goals, spec.fab_tol_nm, spec.place_tol_nm);
            courtyard_excess_nm = goals.courtyard_excess_nm;
            out.metrics.z_max_nm = land_x.z_max_nm;
            out.metrics.g_min_nm = land_x.g_min_nm;
            out.metrics.pad_length_nm = land_x.pad_len_nm;
            out.metrics.pad_width_nm = land_x.pad_wid_nm;
            out.metrics.pad_center_span_nm = land_x.center_span_nm;

            const std::int64_t cx = land_x.center_span_nm / 2;
            const std::int64_t cy = land_y.center_span_nm / 2;
            const double rrx = compute_roundrect_ratio(land_x.pad_len_nm, land_x.pad_wid_nm);
            const double rry = compute_roundrect_ratio(land_y.pad_wid_nm, land_y.pad_len_nm);

            int pin = 1;
            // Left edge: top to bottom.
            for (int i = 0; i < spec.pins_y; ++i) {
                FootprintPad p;
                p.number = std::to_string(pin++);
                p.type = "smd";
                p.shape = "roundrect";
                p.x_nm = -cx;
                p.y_nm = llround_nm((static_cast<double>(i) - 0.5 * (spec.pins_y - 1)) *
                                    static_cast<double>(spec.pitch_nm));
                p.width_nm = land_x.pad_len_nm;
                p.height_nm = land_x.pad_wid_nm;
                p.roundrect_rratio = rrx;
                p.layers = {"F.Cu", "F.Mask", "F.Paste"};
                out.pads.push_back(std::move(p));
            }
            // Bottom edge: left to right.
            for (int i = 0; i < spec.pins_x; ++i) {
                FootprintPad p;
                p.number = std::to_string(pin++);
                p.type = "smd";
                p.shape = "roundrect";
                p.x_nm = llround_nm((static_cast<double>(i) - 0.5 * (spec.pins_x - 1)) *
                                    static_cast<double>(spec.pitch_nm));
                p.y_nm = cy;
                p.width_nm = land_y.pad_wid_nm;
                p.height_nm = land_y.pad_len_nm;
                p.roundrect_rratio = rry;
                p.layers = {"F.Cu", "F.Mask", "F.Paste"};
                out.pads.push_back(std::move(p));
            }
            // Right edge: bottom to top.
            for (int i = 0; i < spec.pins_y; ++i) {
                FootprintPad p;
                p.number = std::to_string(pin++);
                p.type = "smd";
                p.shape = "roundrect";
                p.x_nm = cx;
                p.y_nm = llround_nm((0.5 * (spec.pins_y - 1) - static_cast<double>(i)) *
                                    static_cast<double>(spec.pitch_nm));
                p.width_nm = land_x.pad_len_nm;
                p.height_nm = land_x.pad_wid_nm;
                p.roundrect_rratio = rrx;
                p.layers = {"F.Cu", "F.Mask", "F.Paste"};
                out.pads.push_back(std::move(p));
            }
            // Top edge: right to left.
            for (int i = 0; i < spec.pins_x; ++i) {
                FootprintPad p;
                p.number = std::to_string(pin++);
                p.type = "smd";
                p.shape = "roundrect";
                p.x_nm = llround_nm((0.5 * (spec.pins_x - 1) - static_cast<double>(i)) *
                                    static_cast<double>(spec.pitch_nm));
                p.y_nm = -cy;
                p.width_nm = land_y.pad_wid_nm;
                p.height_nm = land_y.pad_len_nm;
                p.roundrect_rratio = rry;
                p.layers = {"F.Cu", "F.Mask", "F.Paste"};
                out.pads.push_back(std::move(p));
            }
            break;
        }
        case PackageFamily::Bga: {
            const IpcBgaParams bp = ipc_bga_params(spec.density);
            const std::int64_t pad_d_nm = llround_nm(static_cast<double>(spec.ball_diameter_nm) * bp.pad_ratio);
            courtyard_excess_nm = bp.courtyard_excess_nm;
            out.metrics.pad_width_nm = pad_d_nm;
            out.metrics.pad_length_nm = pad_d_nm;
            out.metrics.pad_center_span_nm = static_cast<std::int64_t>(spec.pins_x - 1) * spec.pitch_nm;
            out.metrics.z_max_nm = out.metrics.pad_center_span_nm + pad_d_nm;
            out.metrics.g_min_nm = spec.pitch_nm - pad_d_nm;

            for (int r = 0; r < spec.pins_y; ++r) {
                const std::string rlabel = jedec_bga_row_label(r);
                const std::int64_t y = llround_nm((static_cast<double>(r) - 0.5 * (spec.pins_y - 1)) *
                                                  static_cast<double>(spec.pitch_y_nm));
                for (int c = 0; c < spec.pins_x; ++c) {
                    const std::int64_t x = llround_nm((static_cast<double>(c) - 0.5 * (spec.pins_x - 1)) *
                                                      static_cast<double>(spec.pitch_nm));
                    FootprintPad p;
                    p.number = rlabel + std::to_string(c + 1);
                    p.type = "smd";
                    p.shape = "circle";
                    p.x_nm = x;
                    p.y_nm = y;
                    p.width_nm = pad_d_nm;
                    p.height_nm = pad_d_nm;
                    p.layers = {"F.Cu", "F.Mask", "F.Paste"};
                    out.pads.push_back(std::move(p));
                }
            }
            break;
        }
        case PackageFamily::ThtRadial:
        case PackageFamily::ThtAxial: {
            is_circular_body = (spec.family == PackageFamily::ThtRadial);
            const IpcThtParams tp = ipc_tht_params(spec.density);
            const std::int64_t hole_nm = spec.lead_diameter_nm + tp.hole_excess_nm;
            const std::int64_t pad_d_nm = hole_nm + 2 * tp.annular_min_nm + tp.fab_allowance_nm;
            courtyard_excess_nm = tp.courtyard_excess_nm;
            out.metrics.drill_diameter_nm = hole_nm;
            out.metrics.pad_width_nm = pad_d_nm;
            out.metrics.pad_length_nm = pad_d_nm;
            out.metrics.pad_center_span_nm = spec.lead_spacing_nm;
            out.metrics.z_max_nm = spec.lead_spacing_nm + pad_d_nm;
            out.metrics.g_min_nm = spec.lead_spacing_nm - pad_d_nm;

            const std::int64_t cx = spec.lead_spacing_nm / 2;
            const std::string p1_name = (spec.polarity == PolarityStyle::PlusMinus) ? "+"
                                      : (spec.polarity == PolarityStyle::CathodeAnode ? "K" : "1");
            const std::string p2_name = (spec.polarity == PolarityStyle::PlusMinus) ? "-"
                                      : (spec.polarity == PolarityStyle::CathodeAnode ? "A" : "2");
            for (int i = 0; i < 2; ++i) {
                FootprintPad p;
                p.number = (i == 0) ? p1_name : p2_name;
                p.type = "thru_hole";
                p.shape = (i == 0 && spec.polarity != PolarityStyle::None) ? "roundrect" : "circle";
                p.x_nm = (i == 0) ? -cx : cx;
                p.y_nm = 0;
                p.width_nm = pad_d_nm;
                p.height_nm = pad_d_nm;
                p.drill_nm = hole_nm;
                if (p.shape == "roundrect") p.roundrect_rratio = 0.25;
                p.layers = {"*.Cu", "*.Mask"};
                out.pads.push_back(std::move(p));
            }
            break;
        }
        case PackageFamily::PinHeader: {
            const IpcThtParams tp = ipc_tht_params(spec.density);
            const std::int64_t hole_nm = spec.lead_diameter_nm + tp.hole_excess_nm;
            const std::int64_t pad_d_nm = hole_nm + 2 * tp.annular_min_nm + tp.fab_allowance_nm;
            courtyard_excess_nm = tp.courtyard_excess_nm;
            out.metrics.drill_diameter_nm = hole_nm;
            out.metrics.pad_width_nm = pad_d_nm;
            out.metrics.pad_length_nm = pad_d_nm;
            out.metrics.pad_center_span_nm = static_cast<std::int64_t>(spec.pins_x - 1) * spec.pitch_nm;
            out.metrics.z_max_nm = out.metrics.pad_center_span_nm + pad_d_nm;
            out.metrics.g_min_nm = spec.pitch_nm - pad_d_nm;

            for (int c = 0; c < spec.pins_x; ++c) {
                const std::int64_t x = llround_nm((static_cast<double>(c) - 0.5 * (spec.pins_x - 1)) *
                                                  static_cast<double>(spec.pitch_nm));
                for (int r = 0; r < spec.pins_y; ++r) {
                    const int pin_num = c * spec.pins_y + r + 1;
                    const std::int64_t y = llround_nm((static_cast<double>(r) - 0.5 * (spec.pins_y - 1)) *
                                                      static_cast<double>(spec.pitch_y_nm));
                    FootprintPad p;
                    p.number = std::to_string(pin_num);
                    p.type = "thru_hole";
                    p.shape = (pin_num == 1) ? "roundrect" : "circle";
                    p.x_nm = x;
                    p.y_nm = y;
                    p.width_nm = pad_d_nm;
                    p.height_nm = pad_d_nm;
                    p.drill_nm = hole_nm;
                    if (p.shape == "roundrect") p.roundrect_rratio = 0.25;
                    p.layers = {"*.Cu", "*.Mask"};
                    out.pads.push_back(std::move(p));
                }
            }
            break;
        }
    }

    // 2. Append thermal pad (with segmented paste windows) before computing min pad gap.
    const bool has_ep = (spec.ep_width_nm > 0 && spec.ep_length_nm > 0);
    if (has_ep) {
        // Temporary mask margin; updated right after min gap check.
        append_thermal_pad_and_paste(spec, spec.solder_mask_margin_nm, out.pads, out.metrics);
    }

    // 3. Apply IPC solder-mask expansion and solder-paste reduction across all pads.
    const std::int64_t min_pad_gap_nm = compute_min_pad_gap_nm(out.pads);
    const std::int64_t eff_mask_nm = compute_effective_mask_margin(spec, min_pad_gap_nm);
    const std::int64_t eff_paste_nm = compute_effective_paste_margin(
        spec, out.metrics.pad_width_nm, out.metrics.pad_length_nm);

    out.metrics.min_pad_gap_nm = min_pad_gap_nm;
    out.metrics.solder_mask_margin_nm = eff_mask_nm;
    out.metrics.solder_paste_margin_nm = (spec.family == PackageFamily::ThtRadial ||
                                          spec.family == PackageFamily::ThtAxial ||
                                          spec.family == PackageFamily::PinHeader) ? 0 : eff_paste_nm;
    out.metrics.min_mask_bridge_nm = min_pad_gap_nm > 0
        ? std::max<std::int64_t>(0, min_pad_gap_nm - 2 * std::max<std::int64_t>(0, eff_mask_nm))
        : 0;

    for (auto& pad : out.pads) {
        if (pad.is_paste_window) continue;
        pad.solder_mask_margin_nm = eff_mask_nm;
        pad.has_mask_margin = true;
        if (pad.type == "smd" && !pad.is_thermal_pad) {
            pad.solder_paste_margin_nm = eff_paste_nm;
            pad.has_paste_margin = true;
        }
    }

    // 4. Fabrication outline (F.Fab) and internal ${REFERENCE} text.
    BoxNm envelope;
    if (is_circular_body) {
        FootprintCircle fc;
        fc.layer = "F.Fab";
        fc.cx_nm = 0;
        fc.cy_nm = 0;
        fc.radius_nm = body_radius_nm;
        fc.stroke_nm = spec.fab_stroke_nm;
        fc.filled = false;
        out.circles.push_back(fc);
        envelope.add_rect(-body_radius_nm, -body_radius_nm, body_radius_nm, body_radius_nm);
    } else {
        const std::int64_t bx0 = -body_half_x_nm;
        const std::int64_t by0 = -body_half_y_nm;
        const std::int64_t bx1 = body_half_x_nm;
        const std::int64_t by1 = body_half_y_nm;
        const bool bevel_pin1 = (spec.polarity == PolarityStyle::Pin1Only);
        const std::int64_t bevel_nm = bevel_pin1
            ? std::min({std::int64_t{1000000}, body_half_x_nm / 2, body_half_y_nm / 2})
            : 0;
        if (bevel_nm >= 100000) {
            FootprintPoly fp_body;
            fp_body.layer = "F.Fab";
            fp_body.stroke_nm = spec.fab_stroke_nm;
            fp_body.filled = false;
            fp_body.pts_nm = {
                {bx0 + bevel_nm, by0},
                {bx1, by0},
                {bx1, by1},
                {bx0, by1},
                {bx0, by0 + bevel_nm},
                {bx0 + bevel_nm, by0},
            };
            out.polys.push_back(std::move(fp_body));
        } else {
            FootprintRect fr;
            fr.layer = "F.Fab";
            fr.x0_nm = bx0;
            fr.y0_nm = by0;
            fr.x1_nm = bx1;
            fr.y1_nm = by1;
            fr.stroke_nm = spec.fab_stroke_nm;
            fr.filled = false;
            out.rects.push_back(fr);
        }
        envelope.add_rect(bx0, by0, bx1, by1);
    }

    // Add all copper pads to the IPC courtyard envelope.
    for (const auto& pad : out.pads) {
        if (pad.is_paste_window) continue;
        envelope.add_rect(pad.x_nm - pad.width_nm / 2, pad.y_nm - pad.height_nm / 2,
                          pad.x_nm + pad.width_nm / 2, pad.y_nm + pad.height_nm / 2);
    }

    // F.Fab user reference label centered inside body.
    {
        const std::int64_t body_min_side = is_circular_body
            ? (2 * body_radius_nm)
            : std::min(2 * body_half_x_nm, 2 * body_half_y_nm);
        const std::int64_t fsz = std::clamp(body_min_side / 4, std::int64_t{250000}, std::int64_t{1000000});
        FootprintText fab_ref;
        fab_ref.kind = "user";
        fab_ref.text = "${REFERENCE}";
        fab_ref.layer = "F.Fab";
        fab_ref.x_nm = 0;
        fab_ref.y_nm = 0;
        fab_ref.size_nm = fsz;
        fab_ref.thickness_nm = std::max<std::int64_t>(40000, llround_nm(static_cast<double>(fsz) * 0.15));
        out.texts.push_back(std::move(fab_ref));
    }

    // 5. IPC-7351 Courtyard polygon (F.CrtYd) with exact courtyard excess.
    const std::int64_t cy_x0 = round_outward_grid(envelope.x0 - courtyard_excess_nm, spec.courtyard_grid_nm);
    const std::int64_t cy_y0 = round_outward_grid(envelope.y0 - courtyard_excess_nm, spec.courtyard_grid_nm);
    const std::int64_t cy_x1 = round_outward_grid(envelope.x1 + courtyard_excess_nm, spec.courtyard_grid_nm);
    const std::int64_t cy_y1 = round_outward_grid(envelope.y1 + courtyard_excess_nm, spec.courtyard_grid_nm);
    out.metrics.courtyard_excess_nm = courtyard_excess_nm;
    out.metrics.courtyard_min_x_nm = cy_x0;
    out.metrics.courtyard_max_x_nm = cy_x1;
    out.metrics.courtyard_min_y_nm = cy_y0;
    out.metrics.courtyard_max_y_nm = cy_y1;

    {
        FootprintRect crtyd;
        crtyd.layer = "F.CrtYd";
        crtyd.x0_nm = cy_x0;
        crtyd.y0_nm = cy_y0;
        crtyd.x1_nm = cy_x1;
        crtyd.y1_nm = cy_y1;
        crtyd.stroke_nm = spec.courtyard_stroke_nm;
        crtyd.filled = false;
        out.rects.push_back(crtyd);
    }

    // 6. Build exact pad solder-mask keepouts for silkscreen clipping.
    std::vector<PadKeepout> keepouts;
    for (const auto& pad : out.pads) {
        if (pad.is_paste_window) continue;
        const std::int64_t m_exp = std::max<std::int64_t>(0, pad.solder_mask_margin_nm);
        PadKeepout k;
        k.is_circle = (pad.shape == "circle");
        k.cx = pad.x_nm;
        k.cy = pad.y_nm;
        k.rx = pad.width_nm / 2 + m_exp;
        k.ry = pad.height_nm / 2 + m_exp;
        keepouts.push_back(k);
    }

    // 7. Emit F.SilkS outline clipped clear of copper and mask openings.
    const std::int64_t silk_off_nm = 110000;  // 0.11 mm outside F.Fab body (KLC F5.1).
    if (is_circular_body) {
        // Verify circular outline clears all pad mask keepouts; expand if needed.
        std::int64_t silk_r_nm = body_radius_nm + silk_off_nm;
        for (const auto& k : keepouts) {
            const std::int64_t pad_outer = llround_nm(std::hypot(static_cast<double>(k.cx),
                                                                 static_cast<double>(k.cy))) +
                                           std::max(k.rx, k.ry);
            const std::int64_t req_r = pad_outer + spec.silk_clearance_nm + spec.silk_stroke_nm / 2;
            if (silk_r_nm < req_r &&
                std::abs(silk_r_nm - pad_outer) < spec.silk_clearance_nm + spec.silk_stroke_nm / 2) {
                silk_r_nm = req_r;
            }
        }
        FootprintCircle sc;
        sc.layer = "F.SilkS";
        sc.cx_nm = 0;
        sc.cy_nm = 0;
        sc.radius_nm = silk_r_nm;
        sc.stroke_nm = spec.silk_stroke_nm;
        sc.filled = false;
        out.circles.push_back(sc);
    } else {
        std::int64_t sx0 = -body_half_x_nm - silk_off_nm;
        std::int64_t sy0 = -body_half_y_nm - silk_off_nm;
        std::int64_t sx1 = body_half_x_nm + silk_off_nm;
        std::int64_t sy1 = body_half_y_nm + silk_off_nm;

        // For 2-terminal chip passives, place top/bottom silkscreen bars clear of pad Y masks.
        if (spec.family == PackageFamily::Chip) {
            const std::int64_t pad_mask_half_y = out.metrics.pad_width_nm / 2 +
                                                 std::max<std::int64_t>(0, eff_mask_nm);
            const std::int64_t min_sy = pad_mask_half_y + spec.silk_clearance_nm +
                                        spec.silk_stroke_nm / 2 + 5000;
            sy0 = std::min(sy0, -min_sy);
            sy1 = std::max(sy1, min_sy);
            emit_clipped_silk_segment(sx0, sy0, sx1, sy0, spec.silk_stroke_nm,
                                      spec.silk_clearance_nm, keepouts, out.lines);
            emit_clipped_silk_segment(sx0, sy1, sx1, sy1, spec.silk_stroke_nm,
                                      spec.silk_clearance_nm, keepouts, out.lines);
        } else {
            emit_clipped_silk_segment(sx0, sy0, sx1, sy0, spec.silk_stroke_nm,
                                      spec.silk_clearance_nm, keepouts, out.lines);
            emit_clipped_silk_segment(sx1, sy0, sx1, sy1, spec.silk_stroke_nm,
                                      spec.silk_clearance_nm, keepouts, out.lines);
            emit_clipped_silk_segment(sx1, sy1, sx0, sy1, spec.silk_stroke_nm,
                                      spec.silk_clearance_nm, keepouts, out.lines);
            emit_clipped_silk_segment(sx0, sy1, sx0, sy0, spec.silk_stroke_nm,
                                      spec.silk_clearance_nm, keepouts, out.lines);
        }
    }

    // 8. Emit visible external pin-1 or polarity marker aligned with Item 197.
    if (spec.polarity != PolarityStyle::None && !out.pads.empty()) {
        const FootprintPad& p1 = out.pads.front();
        const std::int64_t mask_exp = std::max<std::int64_t>(0, p1.solder_mask_margin_nm);
        const std::int64_t p1_left = p1.x_nm - p1.width_nm / 2 - mask_exp;
        const std::int64_t p1_top = p1.y_nm - p1.height_nm / 2 - mask_exp;

        if (spec.polarity == PolarityStyle::Pin1Only) {
            const std::int64_t dot_r_nm = 180000;  // 0.18 mm filled pin-1 dot.
            const std::int64_t dot_pad_gap = spec.silk_clearance_nm + dot_r_nm + spec.silk_stroke_nm / 2;
            const std::int64_t dot_body_gap = 250000 + dot_r_nm + spec.silk_stroke_nm / 2;
            std::int64_t mx_nm = 0;
            std::int64_t my_nm = 0;

            if (spec.family == PackageFamily::Bga) {
                mx_nm = -body_half_x_nm - dot_body_gap;
                my_nm = -body_half_y_nm - dot_body_gap;
            } else if (spec.family == PackageFamily::Sot ||
                       spec.family == PackageFamily::Soic ||
                       spec.family == PackageFamily::Tssop) {
                mx_nm = p1.x_nm;
                my_nm = std::min(-body_half_y_nm - dot_body_gap, p1_top - dot_pad_gap);
            } else {
                // QFP, QFN, DFN, PinHeader: place dot directly outboard (-X) of pin 1.
                mx_nm = std::min(-body_half_x_nm - dot_body_gap, p1_left - dot_pad_gap);
                my_nm = p1.y_nm;
            }

            // Push further outward if any nearby pad keepout is within clearance.
            const double min_center_dist = static_cast<double>(dot_pad_gap);
            for (int iter = 0; iter < 8; ++iter) {
                bool clear = true;
                for (const auto& k : keepouts) {
                    if (point_to_keepout_nm(static_cast<double>(mx_nm), static_cast<double>(my_nm), k) <
                        min_center_dist - 1.0) {
                        clear = false;
                        break;
                    }
                }
                if (clear) break;
                if (spec.family == PackageFamily::Sot ||
                    spec.family == PackageFamily::Soic ||
                    spec.family == PackageFamily::Tssop) {
                    my_nm -= 100000;
                } else {
                    mx_nm -= 100000;
                }
            }

            FootprintCircle dot;
            dot.layer = "F.SilkS";
            dot.cx_nm = mx_nm;
            dot.cy_nm = my_nm;
            dot.radius_nm = dot_r_nm;
            dot.stroke_nm = spec.silk_stroke_nm;
            dot.filled = true;
            out.circles.push_back(dot);
            out.metrics.has_pin1_or_polarity_marker = true;
            out.metrics.marker_x_nm = mx_nm;
            out.metrics.marker_y_nm = my_nm;
        } else if (spec.polarity == PolarityStyle::PlusMinus) {
            // Visible external '+' text glyph near '+' pad with >= 0.15 mm stroke width.
            const std::int64_t glyph_size_nm = 1000000;
            const std::int64_t glyph_th_nm = 150000;
            const std::int64_t half_box_nm = 575000;
            const std::int64_t body_left = is_circular_body ? -body_radius_nm : -body_half_x_nm;
            const std::int64_t mx_nm = std::min(body_left - silk_off_nm - spec.silk_clearance_nm - half_box_nm,
                                                p1_left - spec.silk_clearance_nm - half_box_nm);
            FootprintText plus_txt;
            plus_txt.kind = "user";
            plus_txt.text = "+";
            plus_txt.layer = "F.SilkS";
            plus_txt.x_nm = mx_nm;
            plus_txt.y_nm = 0;
            plus_txt.size_nm = glyph_size_nm;
            plus_txt.thickness_nm = glyph_th_nm;
            out.texts.push_back(std::move(plus_txt));
            out.metrics.has_pin1_or_polarity_marker = true;
            out.metrics.marker_x_nm = mx_nm;
            out.metrics.marker_y_nm = 0;
        } else if (spec.polarity == PolarityStyle::CathodeAnode) {
            // Visible external cathode bar near 'K' pad outside F.Fab body and pad mask.
            const std::int64_t bar_stroke_nm = std::max<std::int64_t>(150000, spec.silk_stroke_nm);
            const std::int64_t body_left = is_circular_body ? -body_radius_nm : -body_half_x_nm;
            const std::int64_t mx_nm = std::min(body_left - 250000 - bar_stroke_nm / 2,
                                                p1_left - spec.silk_clearance_nm - bar_stroke_nm / 2);
            const std::int64_t bar_half_y = std::max<std::int64_t>(400000, body_half_y_nm);
            FootprintLine bar;
            bar.layer = "F.SilkS";
            bar.x0_nm = mx_nm;
            bar.y0_nm = -bar_half_y;
            bar.x1_nm = mx_nm;
            bar.y1_nm = bar_half_y;
            bar.stroke_nm = bar_stroke_nm;
            out.lines.push_back(bar);
            out.metrics.has_pin1_or_polarity_marker = true;
            out.metrics.marker_x_nm = mx_nm;
            out.metrics.marker_y_nm = 0;
        }
    }

    // 9. Measure final silkscreen-to-mask clearance and serialize .kicad_mod.
    out.metrics.min_silk_to_mask_clearance_nm = compute_min_silk_to_mask_nm(out, keepouts);
    out.kicad_mod = serialize_kicad_mod(out, model_path);
    return out;
}

std::string footprint_metrics_json(const GeneratedFootprint& fp) {
    const auto& m = fp.metrics;
    std::ostringstream o;
    o.imbue(std::locale::classic());
    o << "{\n";
    o << "  \"schema_version\": 1,\n";
    o << "  \"name\": " << json_escape(fp.name) << ",\n";
    o << "  \"family\": " << json_escape(package_family_name(fp.spec.family)) << ",\n";
    o << "  \"density\": " << json_escape(ipc_density_name(fp.spec.density)) << ",\n";
    o << "  \"density_code\": " << json_escape(ipc_density_code(fp.spec.density)) << ",\n";
    o << "  \"polarity\": " << json_escape(polarity_style_name(fp.spec.polarity)) << ",\n";
    o << "  \"pad_count\": " << fp.pads.size() << ",\n";
    o << "  \"pad_width_mm\": " << format_nm_as_mm(m.pad_width_nm) << ",\n";
    o << "  \"pad_length_mm\": " << format_nm_as_mm(m.pad_length_nm) << ",\n";
    o << "  \"z_max_mm\": " << format_nm_as_mm(m.z_max_nm) << ",\n";
    o << "  \"g_min_mm\": " << format_nm_as_mm(m.g_min_nm) << ",\n";
    o << "  \"pad_center_span_mm\": " << format_nm_as_mm(m.pad_center_span_nm) << ",\n";
    o << "  \"drill_diameter_mm\": " << format_nm_as_mm(m.drill_diameter_nm) << ",\n";
    o << "  \"solder_mask_margin_mm\": " << format_nm_as_mm(m.solder_mask_margin_nm) << ",\n";
    o << "  \"solder_paste_margin_mm\": " << format_nm_as_mm(m.solder_paste_margin_nm) << ",\n";
    o << "  \"courtyard_excess_mm\": " << format_nm_as_mm(m.courtyard_excess_nm) << ",\n";
    o << "  \"courtyard_min_x_mm\": " << format_nm_as_mm(m.courtyard_min_x_nm) << ",\n";
    o << "  \"courtyard_max_x_mm\": " << format_nm_as_mm(m.courtyard_max_x_nm) << ",\n";
    o << "  \"courtyard_min_y_mm\": " << format_nm_as_mm(m.courtyard_min_y_nm) << ",\n";
    o << "  \"courtyard_max_y_mm\": " << format_nm_as_mm(m.courtyard_max_y_nm) << ",\n";
    o << "  \"min_pad_gap_mm\": " << format_nm_as_mm(m.min_pad_gap_nm) << ",\n";
    o << "  \"min_mask_bridge_mm\": " << format_nm_as_mm(m.min_mask_bridge_nm) << ",\n";
    o << "  \"min_silk_to_mask_clearance_mm\": " << format_nm_as_mm(m.min_silk_to_mask_clearance_nm) << ",\n";
    o << "  \"has_thermal_pad\": " << (m.has_thermal_pad ? "true" : "false") << ",\n";
    o << "  \"paste_grid_rows\": " << m.paste_grid_rows << ",\n";
    o << "  \"paste_grid_cols\": " << m.paste_grid_cols << ",\n";
    o << "  \"paste_window_width_mm\": " << format_nm_as_mm(m.paste_window_width_nm) << ",\n";
    o << "  \"paste_window_length_mm\": " << format_nm_as_mm(m.paste_window_length_nm) << ",\n";
    o << "  \"thermal_paste_ratio\": " << std::fixed << std::setprecision(6) << m.thermal_paste_ratio << ",\n";
    o << "  \"has_pin1_or_polarity_marker\": " << (m.has_pin1_or_polarity_marker ? "true" : "false") << ",\n";
    o << "  \"marker_x_mm\": " << format_nm_as_mm(m.marker_x_nm) << ",\n";
    o << "  \"marker_y_mm\": " << format_nm_as_mm(m.marker_y_nm) << "\n";
    o << "}\n";
    return o.str();
}

}  // namespace kr
