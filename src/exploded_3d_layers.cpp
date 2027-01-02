// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2027 Lee Farrand

#include "kr/exploded_3d_layers.hpp"

#include "gui_png.hpp"
#include "kr/input_sha256.hpp"
#include "kr/kicad_pcb.hpp"
#include "kr/project_view_only.hpp"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <fstream>
#include <iomanip>
#include <limits>
#include <map>
#include <sstream>
#include <thread>
#include <utility>

namespace fs = std::filesystem;

namespace kr {

namespace {

constexpr float kPiF = 3.14159265358979323846f;
constexpr float kDegToRadF = kPiF / 180.0f;
constexpr float kNearPlaneMm = 0.5f;

std::string to_lower_ascii(std::string_view sv) {
    std::string out;
    out.reserve(sv.size());
    for (unsigned char ch : sv) {
        if (ch >= 'A' && ch <= 'Z') out.push_back(static_cast<char>(ch - 'A' + 'a'));
        else out.push_back(static_cast<char>(ch));
    }
    return out;
}

bool contains_any(std::string_view haystack_lower, std::initializer_list<std::string_view> needles) {
    for (auto n : needles) {
        if (haystack_lower.find(n) != std::string_view::npos) return true;
    }
    return false;
}

bool is_ground_token(std::string_view text) {
    const std::string low = to_lower_ascii(text);
    return contains_any(low, {"gnd", "ground", "vss", "earth", "agnd", "dgnd", "pgnd"});
}

bool is_power_token(std::string_view text) {
    const std::string low = to_lower_ascii(text);
    return contains_any(low, {"pwr", "power", "vcc", "vdd", "3v3", "3.3v", "5v", "12v", "vbus", "vbat", "vin", "+3v", "+5v", "+12v", "1v8", "2v5"});
}

struct Vec3f {
    float x = 0.0f;
    float y = 0.0f;
    float z = 0.0f;
};

Vec3f v3_sub(Vec3f a, Vec3f b) { return {a.x - b.x, a.y - b.y, a.z - b.z}; }
Vec3f v3_cross(Vec3f a, Vec3f b) {
    return {a.y * b.z - a.z * b.y, a.z * b.x - a.x * b.z, a.x * b.y - a.y * b.x};
}
float v3_dot(Vec3f a, Vec3f b) { return a.x * b.x + a.y * b.y + a.z * b.z; }
Vec3f v3_norm(Vec3f a) {
    const float len = std::sqrt(a.x * a.x + a.y * a.y + a.z * a.z);
    if (len < 1e-6f) return {0.0f, 0.0f, 1.0f};
    return {a.x / len, a.y / len, a.z / len};
}

void compute_camera_basis(const GuiCamera3D& cam, Vec3f& right, Vec3f& up, Vec3f& forward, Vec3f& eye) {
    const float yaw = cam.yaw_deg * kDegToRadF;
    const float pitch = cam.pitch_deg * kDegToRadF;
    const float cp = std::cos(pitch);
    const float sp = std::sin(pitch);
    const float cy = std::cos(yaw);
    const float sy = std::sin(yaw);

    const Vec3f view_dir = v3_norm({cp * sy, -cp * cy, sp});
    eye = {view_dir.x * cam.distance_mm, view_dir.y * cam.distance_mm, view_dir.z * cam.distance_mm};
    forward = {-view_dir.x, -view_dir.y, -view_dir.z};
    right = v3_norm({cy, sy, 0.0f});
    up = v3_norm(v3_cross(right, forward));
}

Vec3f world_to_cam_space(const GuiCamera3D& cam, const Vec3f& right, const Vec3f& up,
                         const Vec3f& forward, const Vec3f& eye,
                         float wx_mm, float wy_mm, float wz_mm) {
    if (cam.inspect_plane) {
        return {wx_mm - cam.target_x_mm, (cam.target_y_mm - wy_mm) * (cam.pitch_deg < 0.0f ? -1.0f : 1.0f),
                cam.distance_mm};
    }
    const Vec3f p{wx_mm - cam.target_x_mm, -(wy_mm - cam.target_y_mm), wz_mm - cam.target_z_mm};
    const Vec3f rel = v3_sub(p, eye);
    return {v3_dot(rel, right), v3_dot(rel, up), v3_dot(rel, forward)};
}

GuiProjected3D project_cam_space(Vec3f cp, float fov_deg,
                                 float origin_x, float origin_y, float view_w, float view_h) {
    GuiProjected3D out;
    if (cp.z <= kNearPlaneMm - 1e-4f) {
        out.visible = false;
        return out;
    }
    const float focal = (std::max(1.0f, view_h) * 0.5f) / std::tan(fov_deg * 0.5f * kDegToRadF);
    const float scale = focal / cp.z;
    out.sx = origin_x + view_w * 0.5f + cp.x * scale;
    out.sy = origin_y + view_h * 0.5f - cp.y * scale;
    out.depth = cp.z;
    out.scale_px_per_mm = scale;
    out.visible = true;
    return out;
}

std::vector<Vec3f> clip_poly_near(const std::vector<Vec3f>& in_pts, float z_near = kNearPlaneMm) {
    std::vector<Vec3f> out;
    const std::size_t n = in_pts.size();
    if (n < 3) return out;
    out.reserve(n + 2);
    for (std::size_t i = 0; i < n; ++i) {
        const Vec3f& a = in_pts[i];
        const Vec3f& b = in_pts[(i + 1) % n];
        const bool a_in = (a.z >= z_near);
        const bool b_in = (b.z >= z_near);
        if (a_in && b_in) {
            out.push_back(b);
        } else if (a_in && !b_in) {
            const float denom = b.z - a.z;
            const float t = (std::fabs(denom) > 1e-6f) ? ((z_near - a.z) / denom) : 0.0f;
            out.push_back({a.x + t * (b.x - a.x), a.y + t * (b.y - a.y), z_near});
        } else if (!a_in && b_in) {
            const float denom = b.z - a.z;
            const float t = (std::fabs(denom) > 1e-6f) ? ((z_near - a.z) / denom) : 0.0f;
            out.push_back({a.x + t * (b.x - a.x), a.y + t * (b.y - a.y), z_near});
            out.push_back(b);
        }
    }
    return out;
}

bool clip_segment_near(Vec3f& a, Vec3f& b, float z_near = kNearPlaneMm) {
    const bool a_in = (a.z >= z_near);
    const bool b_in = (b.z >= z_near);
    if (!a_in && !b_in) return false;
    if (a_in && b_in) return true;
    const float denom = b.z - a.z;
    const float t = (std::fabs(denom) > 1e-6f) ? ((z_near - a.z) / denom) : 0.0f;
    const Vec3f cut{a.x + t * (b.x - a.x), a.y + t * (b.y - a.y), z_near};
    if (!a_in) a = cut;
    else b = cut;
    return true;
}

bool project_clipped_poly(const std::vector<Vec3f>& cam_poly, float fov_deg,
                          float origin_x, float origin_y, float view_w, float view_h,
                          std::vector<GuiVec2>& out_screen, float& out_avg_depth) {
    const std::vector<Vec3f> clipped = clip_poly_near(cam_poly);
    if (clipped.size() < 3) return false;
    out_screen.clear();
    out_screen.reserve(clipped.size());
    float dsum = 0.0f;
    for (const auto& cp : clipped) {
        const auto p = project_cam_space(cp, fov_deg, origin_x, origin_y, view_w, view_h);
        if (!p.visible) return false;
        out_screen.push_back({p.sx, p.sy});
        dsum += p.depth;
    }
    out_avg_depth = dsum / static_cast<float>(clipped.size());
    return true;
}

float screen_signed_area(const std::vector<GuiVec2>& pts) {
    if (pts.size() < 3) return 0.0f;
    double area = 0.0;
    for (std::size_t i = 0; i < pts.size(); ++i) {
        const auto& a = pts[i];
        const auto& b = pts[(i + 1) % pts.size()];
        area += static_cast<double>(a.x) * static_cast<double>(b.y) -
                static_cast<double>(b.x) * static_cast<double>(a.y);
    }
    return static_cast<float>(area * 0.5);
}

GuiLayerColor shade_color(GuiLayerColor c, float factor) {
    auto ch = [factor](std::uint8_t v) -> std::uint8_t {
        const float scaled = std::clamp(static_cast<float>(v) * factor, 0.0f, 255.0f);
        return static_cast<std::uint8_t>(std::lround(scaled));
    };
    return {ch(c.r), ch(c.g), ch(c.b), c.a};
}

GuiLayerColor part_base_color(const GuiQuickPart& part) {
    const std::string lib = to_lower_ascii(part.footprint);
    const std::string ref = to_lower_ascii(part.ref);
    if (lib.find("connector") != std::string::npos || lib.find("pinheader") != std::string::npos ||
        lib.find("usb") != std::string::npos || (!ref.empty() && (ref[0] == 'j' || ref[0] == 'p'))) {
        return {74, 86, 104, 230};
    }
    if (lib.find("cap") != std::string::npos || (!ref.empty() && ref[0] == 'c')) {
        return {138, 102, 66, 230};
    }
    if (lib.find("res") != std::string::npos || (!ref.empty() && ref[0] == 'r')) {
        return {64, 72, 86, 230};
    }
    return {46, 52, 64, 230};
}

double wrap_yaw_deg(double deg) {
    double w = std::fmod(deg, 360.0);
    if (w > 180.0) w -= 360.0;
    if (w < -180.0) w += 360.0;
    return w;
}

// ---------------------------------------------------------------------------
// Deterministic 5x7 ASCII bitmap font for software rasterized layer badges
// ---------------------------------------------------------------------------

std::array<std::uint8_t, 7> glyph_5x7(char ch) {
    if (ch >= 'a' && ch <= 'z') ch = static_cast<char>(ch - 'a' + 'A');
    switch (ch) {
        case 'A': return {0x0E, 0x11, 0x11, 0x1F, 0x11, 0x11, 0x11};
        case 'B': return {0x1E, 0x11, 0x11, 0x1E, 0x11, 0x11, 0x1E};
        case 'C': return {0x0E, 0x11, 0x10, 0x10, 0x10, 0x11, 0x0E};
        case 'D': return {0x1C, 0x12, 0x11, 0x11, 0x11, 0x12, 0x1C};
        case 'E': return {0x1F, 0x10, 0x10, 0x1E, 0x10, 0x10, 0x1F};
        case 'F': return {0x1F, 0x10, 0x10, 0x1E, 0x10, 0x10, 0x10};
        case 'G': return {0x0E, 0x11, 0x10, 0x17, 0x11, 0x11, 0x0F};
        case 'H': return {0x11, 0x11, 0x11, 0x1F, 0x11, 0x11, 0x11};
        case 'I': return {0x0E, 0x04, 0x04, 0x04, 0x04, 0x04, 0x0E};
        case 'J': return {0x07, 0x02, 0x02, 0x02, 0x12, 0x12, 0x0C};
        case 'K': return {0x11, 0x12, 0x14, 0x18, 0x14, 0x12, 0x11};
        case 'L': return {0x10, 0x10, 0x10, 0x10, 0x10, 0x10, 0x1F};
        case 'M': return {0x11, 0x1B, 0x15, 0x15, 0x11, 0x11, 0x11};
        case 'N': return {0x11, 0x19, 0x15, 0x13, 0x11, 0x11, 0x11};
        case 'O': return {0x0E, 0x11, 0x11, 0x11, 0x11, 0x11, 0x0E};
        case 'P': return {0x1E, 0x11, 0x11, 0x1E, 0x10, 0x10, 0x10};
        case 'Q': return {0x0E, 0x11, 0x11, 0x11, 0x15, 0x12, 0x0D};
        case 'R': return {0x1E, 0x11, 0x11, 0x1E, 0x14, 0x12, 0x11};
        case 'S': return {0x0F, 0x10, 0x10, 0x0E, 0x01, 0x01, 0x1E};
        case 'T': return {0x1F, 0x04, 0x04, 0x04, 0x04, 0x04, 0x04};
        case 'U': return {0x11, 0x11, 0x11, 0x11, 0x11, 0x11, 0x0E};
        case 'V': return {0x11, 0x11, 0x11, 0x11, 0x11, 0x0A, 0x04};
        case 'W': return {0x11, 0x11, 0x11, 0x15, 0x15, 0x1B, 0x11};
        case 'X': return {0x11, 0x11, 0x0A, 0x04, 0x0A, 0x11, 0x11};
        case 'Y': return {0x11, 0x11, 0x0A, 0x04, 0x04, 0x04, 0x04};
        case 'Z': return {0x1F, 0x01, 0x02, 0x04, 0x08, 0x10, 0x1F};
        case '0': return {0x0E, 0x11, 0x13, 0x15, 0x19, 0x11, 0x0E};
        case '1': return {0x04, 0x0C, 0x04, 0x04, 0x04, 0x04, 0x0E};
        case '2': return {0x0E, 0x11, 0x01, 0x02, 0x04, 0x08, 0x1F};
        case '3': return {0x1E, 0x01, 0x01, 0x0E, 0x01, 0x01, 0x1E};
        case '4': return {0x02, 0x06, 0x0A, 0x12, 0x1F, 0x02, 0x02};
        case '5': return {0x1F, 0x10, 0x1E, 0x01, 0x01, 0x11, 0x0E};
        case '6': return {0x06, 0x08, 0x10, 0x1E, 0x11, 0x11, 0x0E};
        case '7': return {0x1F, 0x01, 0x02, 0x04, 0x08, 0x08, 0x08};
        case '8': return {0x0E, 0x11, 0x11, 0x0E, 0x11, 0x11, 0x0E};
        case '9': return {0x0E, 0x11, 0x11, 0x0F, 0x01, 0x02, 0x0C};
        case '.': return {0x00, 0x00, 0x00, 0x00, 0x00, 0x0C, 0x0C};
        case '-': return {0x00, 0x00, 0x00, 0x1F, 0x00, 0x00, 0x00};
        case '_': return {0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x1F};
        case '/': return {0x01, 0x02, 0x02, 0x04, 0x08, 0x08, 0x10};
        case '(': return {0x02, 0x04, 0x08, 0x08, 0x08, 0x04, 0x02};
        case ')': return {0x08, 0x04, 0x02, 0x02, 0x02, 0x04, 0x08};
        case '+': return {0x00, 0x04, 0x04, 0x1F, 0x04, 0x04, 0x00};
        case ':': return {0x00, 0x0C, 0x0C, 0x00, 0x0C, 0x0C, 0x00};
        case '%': return {0x18, 0x19, 0x02, 0x04, 0x08, 0x13, 0x03};
        default:  return {0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00};
    }
}

void blend_pixel(std::vector<std::uint8_t>& rgba, int width, int height,
                 int x, int y, std::uint8_t r, std::uint8_t g, std::uint8_t b, std::uint8_t a) {
    if (x < 0 || y < 0 || x >= width || y >= height || a == 0) return;
    const std::size_t off = (static_cast<std::size_t>(y) * static_cast<std::size_t>(width) +
                             static_cast<std::size_t>(x)) * 4u;
    if (a == 255) {
        rgba[off + 0] = r;
        rgba[off + 1] = g;
        rgba[off + 2] = b;
        rgba[off + 3] = 255;
        return;
    }
    const std::uint32_t alpha = a;
    const std::uint32_t inv = 255u - alpha;
    rgba[off + 0] = static_cast<std::uint8_t>((alpha * r + inv * rgba[off + 0] + 127u) / 255u);
    rgba[off + 1] = static_cast<std::uint8_t>((alpha * g + inv * rgba[off + 1] + 127u) / 255u);
    rgba[off + 2] = static_cast<std::uint8_t>((alpha * b + inv * rgba[off + 2] + 127u) / 255u);
    rgba[off + 3] = 255u;
}

void raster_line(std::vector<std::uint8_t>& rgba, int width, int height,
                 float x0, float y0, float x1, float y1,
                 float stroke_w, GuiLayerColor col) {
    if (col.a == 0) return;
    const float half_w = std::max(0.5f, stroke_w * 0.5f);
    const float pad = half_w + 1.5f;
    const int min_x = std::max(0, static_cast<int>(std::floor(std::min(x0, x1) - pad)));
    const int max_x = std::min(width - 1, static_cast<int>(std::ceil(std::max(x0, x1) + pad)));
    const int min_y = std::max(0, static_cast<int>(std::floor(std::min(y0, y1) - pad)));
    const int max_y = std::min(height - 1, static_cast<int>(std::ceil(std::max(y0, y1) + pad)));
    const float dx = x1 - x0;
    const float dy = y1 - y0;
    const float len_sq = dx * dx + dy * dy;

    for (int y = min_y; y <= max_y; ++y) {
        const float py = static_cast<float>(y) + 0.5f;
        for (int x = min_x; x <= max_x; ++x) {
            const float px = static_cast<float>(x) + 0.5f;
            float t = 0.0f;
            if (len_sq > 1e-6f) {
                t = std::clamp(((px - x0) * dx + (py - y0) * dy) / len_sq, 0.0f, 1.0f);
            }
            const float cx = x0 + t * dx;
            const float cy = y0 + t * dy;
            const float dist = std::sqrt((px - cx) * (px - cx) + (py - cy) * (py - cy));
            if (dist <= half_w + 0.75f) {
                const float cov = std::clamp((half_w + 0.75f - dist) / 1.25f, 0.0f, 1.0f);
                const auto eff_a = static_cast<std::uint8_t>(std::lround(static_cast<float>(col.a) * cov));
                blend_pixel(rgba, width, height, x, y, col.r, col.g, col.b, eff_a);
            }
        }
    }
}

void raster_poly(std::vector<std::uint8_t>& rgba, int width, int height,
                 const std::vector<GuiVec2>& poly, GuiLayerColor fill, GuiLayerColor stroke, float stroke_w) {
    if (poly.size() < 3) return;
    if (fill.a > 0) {
        float min_y_f = poly[0].y;
        float max_y_f = poly[0].y;
        for (const auto& pt : poly) {
            min_y_f = std::min(min_y_f, pt.y);
            max_y_f = std::max(max_y_f, pt.y);
        }
        const int y_start = std::max(0, static_cast<int>(std::floor(min_y_f)));
        const int y_end = std::min(height - 1, static_cast<int>(std::ceil(max_y_f)));
        std::vector<float> nodes;
        nodes.reserve(poly.size());
        for (int y = y_start; y <= y_end; ++y) {
            const float sy = static_cast<float>(y) + 0.5f;
            nodes.clear();
            for (std::size_t i = 0; i < poly.size(); ++i) {
                const auto& a = poly[i];
                const auto& b = poly[(i + 1) % poly.size()];
                if ((a.y <= sy && b.y > sy) || (b.y <= sy && a.y > sy)) {
                    const float t = (sy - a.y) / (b.y - a.y);
                    nodes.push_back(a.x + t * (b.x - a.x));
                }
            }
            std::sort(nodes.begin(), nodes.end());
            for (std::size_t i = 0; i + 1 < nodes.size(); i += 2) {
                const int x0 = std::max(0, static_cast<int>(std::ceil(nodes[i] - 0.5f)));
                const int x1 = std::min(width - 1, static_cast<int>(std::floor(nodes[i + 1] - 0.5f)));
                for (int x = x0; x <= x1; ++x) {
                    blend_pixel(rgba, width, height, x, y, fill.r, fill.g, fill.b, fill.a);
                }
            }
        }
    }
    if (stroke.a > 0 && stroke_w > 0.0f) {
        for (std::size_t i = 0; i < poly.size(); ++i) {
            const auto& a = poly[i];
            const auto& b = poly[(i + 1) % poly.size()];
            raster_line(rgba, width, height, a.x, a.y, b.x, b.y, stroke_w, stroke);
        }
    }
}

void raster_circle(std::vector<std::uint8_t>& rgba, int width, int height,
                   float cx, float cy, float radius,
                   GuiLayerColor fill, GuiLayerColor stroke, float stroke_w) {
    const float outer = radius + (stroke.a > 0 ? stroke_w * 0.5f : 0.0f) + 1.5f;
    const int min_x = std::max(0, static_cast<int>(std::floor(cx - outer)));
    const int max_x = std::min(width - 1, static_cast<int>(std::ceil(cx + outer)));
    const int min_y = std::max(0, static_cast<int>(std::floor(cy - outer)));
    const int max_y = std::min(height - 1, static_cast<int>(std::ceil(cy + outer)));
    const float half_sw = std::max(0.5f, stroke_w * 0.5f);

    for (int y = min_y; y <= max_y; ++y) {
        const float dy = (static_cast<float>(y) + 0.5f) - cy;
        for (int x = min_x; x <= max_x; ++x) {
            const float dx = (static_cast<float>(x) + 0.5f) - cx;
            const float d = std::sqrt(dx * dx + dy * dy);
            if (fill.a > 0 && d <= radius + 0.75f) {
                const float cov = std::clamp(radius + 0.75f - d, 0.0f, 1.0f);
                const auto eff_a = static_cast<std::uint8_t>(std::lround(static_cast<float>(fill.a) * cov));
                blend_pixel(rgba, width, height, x, y, fill.r, fill.g, fill.b, eff_a);
            }
            if (stroke.a > 0 && stroke_w > 0.0f) {
                const float ring_d = std::fabs(d - radius);
                if (ring_d <= half_sw + 0.75f) {
                    const float cov = std::clamp(half_sw + 0.75f - ring_d, 0.0f, 1.0f);
                    const auto eff_a = static_cast<std::uint8_t>(std::lround(static_cast<float>(stroke.a) * cov));
                    blend_pixel(rgba, width, height, x, y, stroke.r, stroke.g, stroke.b, eff_a);
                }
            }
        }
    }
}

void raster_rect(std::vector<std::uint8_t>& rgba, int width, int height,
                 int x0, int y0, int x1, int y1, GuiLayerColor fill, GuiLayerColor border) {
    const int rx0 = std::max(0, x0);
    const int ry0 = std::max(0, y0);
    const int rx1 = std::min(width - 1, x1);
    const int ry1 = std::min(height - 1, y1);
    for (int y = ry0; y <= ry1; ++y) {
        for (int x = rx0; x <= rx1; ++x) {
            const bool is_edge = (x == x0 || x == x1 || y == y0 || y == y1);
            const GuiLayerColor c = (is_edge && border.a > 0) ? border : fill;
            blend_pixel(rgba, width, height, x, y, c.r, c.g, c.b, c.a);
        }
    }
}

void raster_text(std::vector<std::uint8_t>& rgba, int width, int height,
                 int x0, int y0, std::string_view text, GuiLayerColor color, int scale = 1) {
    int cursor = x0;
    for (char ch : text) {
        const auto rows = glyph_5x7(ch);
        for (int r = 0; r < 7; ++r) {
            for (int c = 0; c < 5; ++c) {
                if ((rows[static_cast<std::size_t>(r)] & (1u << (4 - c))) != 0u) {
                    for (int sy = 0; sy < scale; ++sy) {
                        for (int sx = 0; sx < scale; ++sx) {
                            blend_pixel(rgba, width, height, cursor + c * scale + sx, y0 + r * scale + sy,
                                        color.r, color.g, color.b, color.a);
                        }
                    }
                }
            }
        }
        cursor += 6 * scale;
    }
}

// ---------------------------------------------------------------------------
// Deterministic RFC 1950 / RFC 1951 fixed-Huffman zlib compressor + APNG writer
// ---------------------------------------------------------------------------

void append_be16(std::vector<std::uint8_t>& out, std::uint16_t v) {
    out.push_back(static_cast<std::uint8_t>((v >> 8) & 0xFFu));
    out.push_back(static_cast<std::uint8_t>(v & 0xFFu));
}

void append_be32(std::vector<std::uint8_t>& out, std::uint32_t v) {
    out.push_back(static_cast<std::uint8_t>((v >> 24) & 0xFFu));
    out.push_back(static_cast<std::uint8_t>((v >> 16) & 0xFFu));
    out.push_back(static_cast<std::uint8_t>((v >> 8) & 0xFFu));
    out.push_back(static_cast<std::uint8_t>(v & 0xFFu));
}

std::uint32_t crc32_ieee(const std::uint8_t* data, std::size_t len) {
    static const std::array<std::uint32_t, 256> table = []() {
        std::array<std::uint32_t, 256> t{};
        for (std::uint32_t i = 0; i < 256u; ++i) {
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

std::uint32_t adler32_compute(const std::uint8_t* data, std::size_t len) {
    constexpr std::uint32_t kMod = 65521u;
    std::uint32_t s1 = 1u;
    std::uint32_t s2 = 0u;
    for (std::size_t i = 0; i < len; ++i) {
        s1 += data[i];
        if (s1 >= kMod) s1 -= kMod;
        s2 += s1;
        if (s2 >= kMod) s2 -= kMod;
    }
    return (s2 << 16) | s1;
}

void append_png_chunk(std::vector<std::uint8_t>& png,
                      const char type[4],
                      const std::uint8_t* payload,
                      std::size_t len) {
    append_be32(png, static_cast<std::uint32_t>(len));
    const std::size_t type_pos = png.size();
    png.insert(png.end(), type, type + 4);
    if (len > 0) png.insert(png.end(), payload, payload + len);
    const std::uint32_t crc = crc32_ieee(png.data() + type_pos, 4u + len);
    append_be32(png, crc);
}

struct BitWriter {
    std::vector<std::uint8_t> bytes;
    std::uint64_t bitbuf = 0;
    int bitcount = 0;

    void write_bits(std::uint32_t val, int nbits) {
        bitbuf |= (static_cast<std::uint64_t>(val) << bitcount);
        bitcount += nbits;
        while (bitcount >= 8) {
            bytes.push_back(static_cast<std::uint8_t>(bitbuf & 0xFFu));
            bitbuf >>= 8;
            bitcount -= 8;
        }
    }

    void write_bits_msb(std::uint32_t code, int nbits) {
        std::uint32_t rev = 0;
        for (int i = 0; i < nbits; ++i) {
            rev = (rev << 1) | ((code >> i) & 1u);
        }
        write_bits(rev, nbits);
    }

    void write_fixed_litlen(int sym) {
        if (sym <= 143) {
            write_bits_msb(static_cast<std::uint32_t>(48 + sym), 8);
        } else if (sym <= 255) {
            write_bits_msb(static_cast<std::uint32_t>(400 + (sym - 144)), 9);
        } else if (sym <= 279) {
            write_bits_msb(static_cast<std::uint32_t>(sym - 256), 7);
        } else {
            write_bits_msb(static_cast<std::uint32_t>(192 + (sym - 280)), 8);
        }
    }

    void write_match(int len, int dist) {
        static constexpr std::array<int, 29> kLenBase = {
            3, 4, 5, 6, 7, 8, 9, 10, 11, 13, 15, 17, 19, 23, 27, 31,
            35, 43, 51, 59, 67, 83, 99, 115, 131, 163, 195, 227, 258
        };
        static constexpr std::array<int, 29> kLenExtra = {
            0, 0, 0, 0, 0, 0, 0, 0, 1, 1, 1, 1, 2, 2, 2, 2,
            3, 3, 3, 3, 4, 4, 4, 4, 5, 5, 5, 5, 0
        };
        static constexpr std::array<int, 30> kDistBase = {
            1, 2, 3, 4, 5, 7, 9, 13, 17, 25, 33, 49, 65, 97, 129, 193,
            257, 385, 513, 769, 1025, 1537, 2049, 3073, 4097, 6145, 8193, 12289, 16385, 24577
        };
        static constexpr std::array<int, 30> kDistExtra = {
            0, 0, 0, 0, 1, 1, 2, 2, 3, 3, 4, 4, 5, 5, 6, 6,
            7, 7, 8, 8, 9, 9, 10, 10, 11, 11, 12, 12, 13, 13
        };

        int lcode = 28;
        if (len < 258) {
            for (int i = 0; i < 28; ++i) {
                if (len < kLenBase[static_cast<std::size_t>(i + 1)]) {
                    lcode = i;
                    break;
                }
            }
        }
        write_fixed_litlen(257 + lcode);
        const int lex = kLenExtra[static_cast<std::size_t>(lcode)];
        if (lex > 0) {
            write_bits(static_cast<std::uint32_t>(len - kLenBase[static_cast<std::size_t>(lcode)]), lex);
        }

        int dcode = 29;
        for (int i = 0; i < 29; ++i) {
            if (dist < kDistBase[static_cast<std::size_t>(i + 1)]) {
                dcode = i;
                break;
            }
        }
        write_bits_msb(static_cast<std::uint32_t>(dcode), 5);
        const int dex = kDistExtra[static_cast<std::size_t>(dcode)];
        if (dex > 0) {
            write_bits(static_cast<std::uint32_t>(dist - kDistBase[static_cast<std::size_t>(dcode)]), dex);
        }
    }

    void flush() {
        if (bitcount > 0) {
            bytes.push_back(static_cast<std::uint8_t>(bitbuf & 0xFFu));
            bitbuf = 0;
            bitcount = 0;
        }
    }
};

// Fast deterministic RFC 1950 zlib compressor using fixed-Huffman LZ77 with pixel/row stride matching.
std::vector<std::uint8_t> zlib_compress_deterministic(std::span<const std::uint8_t> raw, std::size_t row_stride) {
    BitWriter bw;
    bw.bytes.reserve(raw.size() / 4u + 32u);
    bw.bytes.push_back(0x78u);  // CMF: deflate, 32K window
    bw.bytes.push_back(0x01u);  // FLG: no dict, check bits

    bw.write_bits(1u, 1);  // BFINAL = 1
    bw.write_bits(1u, 2);  // BTYPE = 01 (fixed Huffman)

    const std::size_t n = raw.size();
    const std::size_t candidates_buf[3] = {1u, 4u, row_stride};
    std::size_t pos = 0;
    while (pos < n) {
        int best_len = 0;
        int best_dist = 0;
        const std::size_t max_len = std::min<std::size_t>(258u, n - pos);
        if (max_len >= 3u) {
            for (std::size_t dist : candidates_buf) {
                if (dist == 0u || dist > pos || dist > 32768u) continue;
                const std::size_t src = pos - dist;
                if (raw[src] != raw[pos] || raw[src + 1u] != raw[pos + 1u] || raw[src + 2u] != raw[pos + 2u]) {
                    continue;
                }
                std::size_t mlen = 3u;
                while (mlen < max_len && raw[src + mlen] == raw[pos + mlen]) {
                    ++mlen;
                }
                if (static_cast<int>(mlen) > best_len) {
                    best_len = static_cast<int>(mlen);
                    best_dist = static_cast<int>(dist);
                    if (mlen == max_len) break;
                }
            }
        }
        if (best_len >= 3) {
            bw.write_match(best_len, best_dist);
            pos += static_cast<std::size_t>(best_len);
        } else {
            bw.write_fixed_litlen(raw[pos]);
            ++pos;
        }
    }
    bw.write_fixed_litlen(256);  // End of block
    bw.flush();

    const std::uint32_t adler = adler32_compute(raw.data(), raw.size());
    append_be32(bw.bytes, adler);

    const std::size_t stored_est = 2u + std::max<std::size_t>(1u, (raw.size() + 65534u) / 65535u) * 5u + raw.size() + 4u;
    if (bw.bytes.size() >= stored_est) {
        return gui_zlib_store(raw);
    }
    return bw.bytes;
}

std::vector<std::uint8_t> build_png_scanlines_rgba(const std::uint8_t* rgba, int width, int height) {
    const std::size_t row_bytes = static_cast<std::size_t>(width) * 4u;
    const std::size_t raw_row = 1u + row_bytes;
    std::vector<std::uint8_t> raw(raw_row * static_cast<std::size_t>(height));
    for (int y = 0; y < height; ++y) {
        const std::size_t dst = static_cast<std::size_t>(y) * raw_row;
        const std::uint8_t* src = rgba + static_cast<std::size_t>(y) * row_bytes;
        raw[dst] = 0u;  // Filter type 0 (None) pairs optimally with pixel-stride LZ77
        std::copy(src, src + row_bytes, raw.data() + dst + 1u);
    }
    return raw;
}

std::vector<std::uint8_t> encode_single_png_rgba(const std::uint8_t* rgba, int width, int height) {
    const auto raw = build_png_scanlines_rgba(rgba, width, height);
    const std::size_t raw_row = 1u + static_cast<std::size_t>(width) * 4u;
    const auto zstream = zlib_compress_deterministic(raw, raw_row);

    std::vector<std::uint8_t> png;
    png.reserve(zstream.size() + 64u);
    static constexpr std::uint8_t kSig[8] = {137u, 80u, 78u, 71u, 13u, 10u, 26u, 10u};
    png.insert(png.end(), kSig, kSig + 8);

    std::vector<std::uint8_t> ihdr;
    append_be32(ihdr, static_cast<std::uint32_t>(width));
    append_be32(ihdr, static_cast<std::uint32_t>(height));
    ihdr.push_back(8u);  // bit depth
    ihdr.push_back(6u);  // RGBA
    ihdr.push_back(0u);
    ihdr.push_back(0u);
    ihdr.push_back(0u);
    append_png_chunk(png, "IHDR", ihdr.data(), ihdr.size());
    append_png_chunk(png, "IDAT", zstream.data(), zstream.size());
    append_png_chunk(png, "IEND", nullptr, 0u);
    return png;
}

bool write_binary_file(const fs::path& path, std::span<const std::uint8_t> data, std::string& error) {
    if (inspect::locked(path)) {
        error = inspect::refusal;
        return false;
    }
    std::error_code ec;
    if (path.has_parent_path()) fs::create_directories(path.parent_path(), ec);
    std::ofstream out(path, std::ios::binary | std::ios::trunc);
    if (!out) {
        error = "cannot open output file '" + path.string() + "'";
        return false;
    }
    if (!data.empty()) {
        out.write(reinterpret_cast<const char*>(data.data()), static_cast<std::streamsize>(data.size()));
    }
    if (!out.good()) {
        error = "failed writing output file '" + path.string() + "'";
        return false;
    }
    return true;
}

void write_json_escaped(std::ostringstream& o, std::string_view s) {
    o << '"';
    for (unsigned char ch : s) {
        switch (ch) {
            case '"': o << "\\\""; break;
            case '\\': o << "\\\\"; break;
            case '\b': o << "\\b"; break;
            case '\f': o << "\\f"; break;
            case '\n': o << "\\n"; break;
            case '\r': o << "\\r"; break;
            case '\t': o << "\\t"; break;
            default:
                if (ch < 0x20u) {
                    o << "\\u00" << std::hex << std::setw(2) << std::setfill('0') << static_cast<int>(ch) << std::dec;
                } else {
                    o << static_cast<char>(ch);
                }
                break;
        }
    }
    o << '"';
}

}  // namespace

std::string exploded_layer_display_label(std::string_view canonical_name,
                                         int layer_index,
                                         int total_layers,
                                         std::string_view user_name,
                                         std::string_view raw_type,
                                         std::string_view dominant_zone_net) {
    if (canonical_name == "F.Cu" || layer_index == 0) {
        return "Front Copper";
    }
    if (canonical_name == "B.Cu" || (total_layers > 1 && layer_index == total_layers - 1)) {
        return "Back Copper";
    }
    if (!user_name.empty() && user_name != canonical_name) {
        if (is_ground_token(user_name)) return "Ground";
        if (is_power_token(user_name)) return "Power";
        return std::string(user_name);
    }
    if (!dominant_zone_net.empty()) {
        if (is_ground_token(dominant_zone_net)) return "Ground";
        if (is_power_token(dominant_zone_net)) return "Power";
    }
    const std::string low_type = to_lower_ascii(raw_type);
    if (low_type == "power") {
        // Common 4-layer / multi-layer convention: first inner power plane is Ground, next is Power.
        return (layer_index == 1) ? "Ground" : "Power";
    }
    return "Inner " + std::to_string(std::max(1, layer_index));
}

std::vector<std::string> derive_exploded_layer_labels(const KiCadPcb& pcb) {
    const auto names = pcb.copper_layer_names();
    std::vector<std::string> out;
    if (names.empty()) return out;

    // Count zone polygons per (layer, net) to infer Ground / Power roles when user_name is absent.
    std::map<std::string, std::map<std::string, std::size_t>> zone_net_counts;
    for (const auto& zone : pcb.zones) {
        if (zone.is_keepout || zone.net_name.empty()) continue;
        for (const auto& lyr : zone.layers) {
            zone_net_counts[lyr][zone.net_name] += std::max<std::size_t>(1u, zone.filled_polygons.size());
        }
        for (const auto& poly : zone.filled_polygons) {
            if (!poly.layer.empty()) {
                zone_net_counts[poly.layer][zone.net_name] += 1u;
            }
        }
    }

    std::map<std::string, const KiCadLayer*> layer_meta;
    for (const auto& lyr : pcb.layers) {
        if (lyr.is_copper) layer_meta[lyr.canonical_name] = &lyr;
    }

    const int total = static_cast<int>(names.size());
    out.reserve(names.size());
    for (int i = 0; i < total; ++i) {
        const std::string& cname = names[static_cast<std::size_t>(i)];
        std::string_view user_name;
        std::string_view raw_type;
        if (const auto it = layer_meta.find(cname); it != layer_meta.end() && it->second) {
            user_name = it->second->user_name;
            raw_type = it->second->raw_type;
        }
        std::string dominant_net;
        std::size_t best_count = 0;
        if (const auto zit = zone_net_counts.find(cname); zit != zone_net_counts.end()) {
            for (const auto& [net, cnt] : zit->second) {
                if (cnt > best_count || (cnt == best_count && net < dominant_net)) {
                    best_count = cnt;
                    dominant_net = net;
                }
            }
        }
        out.push_back(exploded_layer_display_label(cname, i, total, user_name, raw_type, dominant_net));
    }
    return out;
}

GuiLayerColor exploded_layer_color(std::string_view canonical_name,
                                   int layer_index,
                                   int total_layers,
                                   std::string_view display_label) {
    if (canonical_name == "F.Cu" || layer_index == 0) {
        return {232, 82, 74, 240};     // Front Copper: vivid coral-red
    }
    if (canonical_name == "B.Cu" || (total_layers > 1 && layer_index == total_layers - 1)) {
        return {66, 152, 245, 240};    // Back Copper: crisp cobalt blue
    }
    if (is_ground_token(display_label)) {
        return {64, 206, 134, 235};    // Ground: emerald green
    }
    if (is_power_token(display_label)) {
        return {240, 184, 56, 235};    // Power: warm amber-gold
    }
    static constexpr std::array<GuiLayerColor, 10> kInnerPalette = {{
        {56, 206, 214, 235},   // In1 cyan
        {240, 184, 56, 235},   // In2 amber
        {182, 118, 242, 235},  // In3 violet
        {86, 216, 128, 235},   // In4 mint
        {244, 132, 72, 235},   // In5 tangerine
        {236, 102, 174, 235},  // In6 magenta
        {134, 198, 72, 235},   // In7 lime
        {102, 164, 236, 235},  // In8 sky
        {238, 164, 112, 235},  // In9 peach
        {152, 146, 242, 235},  // In10 periwinkle
    }};
    const std::size_t idx = static_cast<std::size_t>(std::max(0, layer_index - 1)) % kInnerPalette.size();
    return kInnerPalette[idx];
}

double exploded_ease(double u, ExplodeEasing easing) {
    const double c = std::clamp(u, 0.0, 1.0);
    if (easing == ExplodeEasing::Linear) return c;
    return c * c * (3.0 - 2.0 * c);
}

double exploded_angle_deg(int frame, const ExplodedTurntableConfig& cfg) {
    if (cfg.reduced_motion) {
        return wrap_yaw_deg(cfg.base_yaw_deg);
    }
    const int safe_fps = std::clamp(cfg.fps, 1, 60);
    const double safe_rpm = std::clamp(cfg.rpm, 0.5, 60.0);
    const double t_sec = static_cast<double>(std::max(0, frame)) / static_cast<double>(safe_fps);
    const double deg_per_sec = safe_rpm * 6.0;  // 360 deg / 60 sec
    return wrap_yaw_deg(cfg.base_yaw_deg + deg_per_sec * t_sec);
}

double exploded_factor_at_frame(int frame, const ExplodedTurntableConfig& cfg) {
    if (cfg.reduced_motion) {
        const double static_t = cfg.explode_cycle ? cfg.reduced_motion_explode : cfg.explode_factor;
        return std::clamp(static_t, 0.0, 1.0);
    }
    if (!cfg.explode_cycle) {
        return std::clamp(cfg.explode_factor, 0.0, 1.0);
    }
    const int safe_fps = std::clamp(cfg.fps, 1, 60);
    const double period = std::clamp(cfg.cycle_period_sec, 1.0, 120.0);
    const double t_sec = static_cast<double>(std::max(0, frame)) / static_cast<double>(safe_fps);
    const double phase = std::fmod(t_sec, period) / period;
    const double tri = (phase < 0.5) ? (phase * 2.0) : ((1.0 - phase) * 2.0);
    return exploded_ease(tri, cfg.easing);
}

double exploded_auto_layer_gap_mm(const GuiQuickBoardScene& scene) {
    const double span = std::max({10.0, scene.width_mm(), scene.height_mm()});
    const int n_layers = std::max(2, static_cast<int>(scene.copper_layers.size()));
    const double target_total_span = std::clamp(span * 0.42, 12.0, 64.0);
    const double gap = target_total_span / static_cast<double>(n_layers - 1);
    return std::clamp(gap, 2.5, 16.0);
}

std::vector<double> exploded_layer_z_positions_mm(const GuiQuickBoardScene& scene,
                                                  double explode_t,
                                                  double max_layer_gap_mm) {
    const std::size_t n = scene.copper_layers.empty() ? 2u : scene.copper_layers.size();
    const double t = std::clamp(explode_t, 0.0, 1.0);
    const double half_t = std::max(0.2, scene.board_thickness_mm * 0.5);

    std::vector<double> assembled(n, 0.0);
    if (n == 1u) {
        assembled[0] = half_t;
    } else if (scene.copper_layer_z_mm.size() == n) {
        assembled = scene.copper_layer_z_mm;
        // Enforce strict monotonic descending order even if input had duplicate Z values.
        for (std::size_t i = 1; i < n; ++i) {
            if (!(assembled[i] < assembled[i - 1] - 1e-4)) {
                const double frac = static_cast<double>(i) / static_cast<double>(n - 1u);
                assembled[i] = half_t - frac * (2.0 * half_t);
            }
        }
    } else {
        for (std::size_t i = 0; i < n; ++i) {
            const double frac = static_cast<double>(i) / static_cast<double>(n - 1u);
            assembled[i] = half_t - frac * (2.0 * half_t);
        }
    }

    const double gap = (max_layer_gap_mm > 0.0) ? max_layer_gap_mm : exploded_auto_layer_gap_mm(scene);
    const double extra_gap = gap * t;
    const double center_idx = 0.5 * static_cast<double>(n - 1u);

    std::vector<double> z(n, 0.0);
    for (std::size_t i = 0; i < n; ++i) {
        z[i] = assembled[i] + (center_idx - static_cast<double>(i)) * extra_gap;
    }
    return z;
}

void ExplodedTurntableState::set_explode_factor(double t) {
    config.explode_factor = std::clamp(t, 0.0, 1.0);
    config.explode_cycle = false;
    active_explode_t = config.explode_factor;
}

void ExplodedTurntableState::set_turntable_playing(bool playing, const GuiCamera3D* current_cam) {
    if (config.reduced_motion && playing) {
        config.turntable_playing = false;
        return;
    }
    config.turntable_playing = playing;
    if (playing) {
        orbit_overridden = false;
        if (current_cam) {
            config.base_yaw_deg = current_cam->yaw_deg;
            config.base_pitch_deg = current_cam->pitch_deg;
        }
    }
}

void ExplodedTurntableState::set_explode_cycle(bool enabled) {
    config.explode_cycle = enabled;
    if (config.reduced_motion) {
        active_explode_t = enabled ? std::clamp(config.reduced_motion_explode, 0.0, 1.0)
                                   : std::clamp(config.explode_factor, 0.0, 1.0);
    } else if (!enabled) {
        active_explode_t = std::clamp(config.explode_factor, 0.0, 1.0);
    }
}

void ExplodedTurntableState::set_reduced_motion(bool enabled, GuiCamera3D* cam) {
    config.reduced_motion = enabled;
    if (enabled) {
        config.turntable_playing = false;
        active_explode_t = config.explode_cycle ? std::clamp(config.reduced_motion_explode, 0.0, 1.0)
                                                : std::clamp(config.explode_factor, 0.0, 1.0);
        if (cam) {
            cam->yaw_deg = static_cast<float>(wrap_yaw_deg(config.base_yaw_deg));
            cam->pitch_deg = static_cast<float>(std::clamp(config.base_pitch_deg, -89.0, 89.0));
        }
    }
}

void ExplodedTurntableState::notify_orbit_override(const GuiCamera3D& cam) {
    orbit_overridden = true;
    config.turntable_playing = false;
    config.base_yaw_deg = cam.yaw_deg;
    config.base_pitch_deg = cam.pitch_deg;
}

void ExplodedTurntableState::step(double dt_sec, GuiCamera3D& cam) {
    if (config.reduced_motion) {
        active_explode_t = config.explode_cycle ? std::clamp(config.reduced_motion_explode, 0.0, 1.0)
                                                : std::clamp(config.explode_factor, 0.0, 1.0);
        return;
    }
    const double safe_dt = std::clamp(dt_sec, 0.0, 0.25);
    if (config.turntable_playing && !orbit_overridden) {
        const double deg_per_sec = std::clamp(config.rpm, 0.5, 60.0) * 6.0;
        cam.yaw_deg = static_cast<float>(wrap_yaw_deg(static_cast<double>(cam.yaw_deg) + deg_per_sec * safe_dt));
    }
    if (config.explode_cycle) {
        elapsed_sec += safe_dt;
        const double period = std::clamp(config.cycle_period_sec, 1.0, 120.0);
        const double phase = std::fmod(elapsed_sec, period) / period;
        const double tri = (phase < 0.5) ? (phase * 2.0) : ((1.0 - phase) * 2.0);
        active_explode_t = exploded_ease(tri, config.easing);
    } else {
        active_explode_t = std::clamp(config.explode_factor, 0.0, 1.0);
    }
}

double ExplodedTurntableState::current_explode_t() const {
    if (config.reduced_motion) {
        return config.explode_cycle ? std::clamp(config.reduced_motion_explode, 0.0, 1.0)
                                    : std::clamp(config.explode_factor, 0.0, 1.0);
    }
    return config.explode_cycle ? std::clamp(active_explode_t, 0.0, 1.0)
                                : std::clamp(config.explode_factor, 0.0, 1.0);
}

GuiCamera3D exploded_fit_camera(const GuiQuickBoardScene& scene,
                                double max_explode_t,
                                double yaw_deg,
                                double pitch_deg,
                                float view_w,
                                float view_h,
                                double max_layer_gap_mm) {
    GuiCamera3D cam;
    cam.target_x_mm = static_cast<float>(scene.center_x_mm());
    cam.target_y_mm = static_cast<float>(scene.center_y_mm());
    cam.target_z_mm = 0.0f;
    cam.yaw_deg = static_cast<float>(wrap_yaw_deg(yaw_deg));
    cam.pitch_deg = static_cast<float>(std::clamp(pitch_deg, -89.0, 89.0));

    const auto zs = exploded_layer_z_positions_mm(scene, max_explode_t, max_layer_gap_mm);
    const double base_z_max = zs.empty() ? scene.board_thickness_mm * 0.5 : zs.front();
    const double base_z_min = zs.empty() ? -scene.board_thickness_mm * 0.5 : zs.back();
    double z_max = base_z_max;
    double z_min = base_z_min;
    for (const auto& part : scene.parts) {
        if (part.on_back) z_min = std::min(z_min, base_z_min - static_cast<double>(part.height_mm));
        else z_max = std::max(z_max, base_z_max + static_cast<double>(part.height_mm));
    }

    const float safe_w = std::max(64.0f, view_w);
    const float safe_h = std::max(64.0f, view_h);
    // Reserve ~22% horizontal room on the right for crisp per-layer callout labels.
    const float half_usable_w = safe_w * 0.36f;
    const float half_usable_h = safe_h * 0.42f;
    const float tan_half_fov = std::tan(cam.fov_deg * 0.5f * kDegToRadF);
    const float focal = (safe_h * 0.5f) / std::max(1e-4f, tan_half_fov);

    const float hx = std::max(1.0f, static_cast<float>(scene.width_mm() * 0.5));
    const float hy = std::max(1.0f, static_cast<float>(scene.height_mm() * 0.5));
    const float rad_xy = std::sqrt(hx * hx + hy * hy);
    const float half_z = static_cast<float>(std::max(std::fabs(z_max), std::fabs(z_min)));

    // Compute rotation-invariant bounding distance so full 360° turntable rotation never clips.
    float req_dist = 16.0f;
    for (int sample = 0; sample < 8; ++sample) {
        GuiCamera3D probe = cam;
        probe.yaw_deg = static_cast<float>(sample * 45);
        probe.distance_mm = 100.0f;
        Vec3f right{}, up{}, forward{}, eye{};
        compute_camera_basis(probe, right, up, forward, eye);
        for (int ix = 0; ix < 2; ++ix) {
            const float px = ix == 0 ? -rad_xy : rad_xy;
            for (int iy = 0; iy < 2; ++iy) {
                const float py = iy == 0 ? -rad_xy : rad_xy;
                for (int iz = 0; iz < 2; ++iz) {
                    const float pz = iz == 0 ? -half_z : half_z;
                    const Vec3f c{px, py, pz};
                    const float rx = std::fabs(v3_dot(c, right));
                    const float ry = std::fabs(v3_dot(c, up));
                    const float rz = v3_dot(c, forward);
                    const float dx = rx * (focal / half_usable_w) - rz;
                    const float dy = ry * (focal / half_usable_h) - rz;
                    const float dz = 4.0f - rz;
                    req_dist = std::max({req_dist, dx, dy, dz});
                }
            }
        }
    }
    cam.distance_mm = std::clamp(req_dist, 16.0f, 5000.0f);
    return cam;
}

ExplodedStackupFrame build_exploded_stackup_frame(const GuiQuickBoardScene& scene,
                                                  const GuiLayerFilter& filter,
                                                  const GuiCamera3D& cam,
                                                  double explode_t,
                                                  bool show_layer_labels,
                                                  float origin_x,
                                                  float origin_y,
                                                  float view_w,
                                                  float view_h,
                                                  double max_layer_gap_mm) {
    ExplodedStackupFrame frame;
    frame.explode_t = std::clamp(explode_t, 0.0, 1.0);
    frame.yaw_deg = cam.yaw_deg;
    frame.pitch_deg = cam.pitch_deg;

    if (!scene.loaded || view_w <= 1.0f || view_h <= 1.0f) return frame;

    const std::size_t n_layers = scene.copper_layers.empty() ? 2u : scene.copper_layers.size();
    const auto assembled_z = exploded_layer_z_positions_mm(scene, 0.0, max_layer_gap_mm);
    const auto exploded_z = exploded_layer_z_positions_mm(scene, frame.explode_t, max_layer_gap_mm);

    frame.layers.reserve(n_layers);
    for (std::size_t i = 0; i < n_layers; ++i) {
        ExplodedLayerPlane lp;
        lp.layer_index = static_cast<int>(i);
        lp.canonical_name = (i < scene.copper_layers.size())
            ? scene.copper_layers[i]
            : (i == 0u ? "F.Cu" : "B.Cu");
        if (i < scene.copper_layer_labels.size() && !scene.copper_layer_labels[i].empty()) {
            lp.display_label = scene.copper_layer_labels[i];
        } else {
            lp.display_label = exploded_layer_display_label(lp.canonical_name, static_cast<int>(i),
                                                            static_cast<int>(n_layers));
        }
        lp.color = exploded_layer_color(lp.canonical_name, static_cast<int>(i),
                                        static_cast<int>(n_layers), lp.display_label);
        lp.assembled_z_mm = assembled_z[i];
        lp.z_mm = exploded_z[i];
        lp.plane_alpha = static_cast<std::uint8_t>(std::lround(42.0 + 36.0 * frame.explode_t));
        lp.visible = filter.is_copper_visible(static_cast<int>(i));
        frame.layers.push_back(std::move(lp));
    }

    auto clamp_layer = [&](int idx) -> int {
        return std::clamp(idx, 0, static_cast<int>(n_layers) - 1);
    };

    // Collect continuous via barrels (both vias and through-hole pads) anchored strictly to layer Zs.
    if (filter.show_vias) {
        for (const auto& via : scene.vias) {
            const int s_idx = clamp_layer(std::min(via.start_layer_idx, via.end_layer_idx));
            const int e_idx = clamp_layer(std::max(via.start_layer_idx, via.end_layer_idx));
            ExplodedViaBarrel vb;
            vb.x_mm = via.x;
            vb.y_mm = via.y;
            vb.size_mm = via.size_mm;
            vb.drill_mm = via.drill_mm;
            vb.start_layer_idx = s_idx;
            vb.end_layer_idx = e_idx;
            vb.z_top_mm = frame.layers[static_cast<std::size_t>(s_idx)].z_mm;
            vb.z_bot_mm = frame.layers[static_cast<std::size_t>(e_idx)].z_mm;
            vb.is_thru_hole_pad = false;
            frame.via_barrels.push_back(vb);
        }
    }
    if (filter.show_pads) {
        for (const auto& pad : scene.pads) {
            if (!pad.thru_hole) continue;
            ExplodedViaBarrel vb;
            vb.x_mm = pad.x;
            vb.y_mm = pad.y;
            vb.size_mm = std::max(0.35f, std::min(pad.sx, pad.sy));
            vb.drill_mm = std::max(0.15f, pad.drill_mm);
            vb.start_layer_idx = 0;
            vb.end_layer_idx = static_cast<int>(n_layers) - 1;
            vb.z_top_mm = frame.layers.front().z_mm;
            vb.z_bot_mm = frame.layers.back().z_mm;
            vb.is_thru_hole_pad = true;
            frame.via_barrels.push_back(vb);
        }
    }

    // Build camera basis and compute per-layer 2D label projections.
    Vec3f right{}, up{}, forward{}, eye{};
    compute_camera_basis(cam, right, up, forward, eye);
    auto to_cam = [&](float wx, float wy, float wz) -> Vec3f {
        return world_to_cam_space(cam, right, up, forward, eye, wx, wy, wz);
    };

    const bool viewing_top = (cam.pitch_deg >= 0.0f);
    const float top_z = static_cast<float>(frame.layers.front().z_mm);
    const float bot_z = static_cast<float>(frame.layers.back().z_mm);

    // Project each layer's right-most screen-space outline vertex for crisp callout badges.
    frame.labels.reserve(n_layers);
    for (std::size_t i = 0; i < n_layers; ++i) {
        const auto& lp = frame.layers[i];
        ExplodedLayerLabel2D lbl;
        lbl.layer_index = lp.layer_index;
        lbl.canonical_name = lp.canonical_name;
        lbl.display_label = lp.display_label;
        lbl.color = lp.color;
        lbl.z_mm = lp.z_mm;

        bool found_anchor = false;
        GuiProjected3D best_proj{};
        auto test_anchor = [&](float wx, float wy) {
            const auto proj = project_cam_space(to_cam(wx, wy, static_cast<float>(lp.z_mm)),
                                                cam.fov_deg, origin_x, origin_y, view_w, view_h);
            if (!proj.visible) return;
            if (!found_anchor || proj.sx > best_proj.sx) {
                found_anchor = true;
                best_proj = proj;
            }
        };
        for (const auto& poly : scene.outline_polygons_mm) {
            for (const auto& v : poly) test_anchor(v.x, v.y);
        }
        if (!found_anchor) {
            test_anchor(static_cast<float>(scene.max_x_mm), static_cast<float>(scene.center_y_mm()));
        }
        if (found_anchor) {
            lbl.anchor_screen = {best_proj.sx, best_proj.sy};
            lbl.label_screen = {
                std::min(origin_x + view_w - 118.0f, best_proj.sx + 26.0f),
                std::clamp(best_proj.sy, origin_y + 18.0f, origin_y + view_h - 18.0f),
            };
            lbl.depth = best_proj.depth;
            lbl.visible = show_layer_labels && lp.visible;
        }
        frame.labels.push_back(std::move(lbl));
    }

    // De-overlap visible callout labels vertically so badges never collide even on 12-layer stacks.
    std::vector<std::size_t> visible_lbl_idx;
    for (std::size_t i = 0; i < frame.labels.size(); ++i) {
        if (frame.labels[i].visible) visible_lbl_idx.push_back(i);
    }
    std::sort(visible_lbl_idx.begin(), visible_lbl_idx.end(), [&](std::size_t a, std::size_t b) {
        if (frame.labels[a].label_screen.y != frame.labels[b].label_screen.y) {
            return frame.labels[a].label_screen.y < frame.labels[b].label_screen.y;
        }
        return a < b;
    });
    const float min_label_sep = std::clamp(view_h / std::max(14.0f, static_cast<float>(n_layers + 2u)), 14.0f, 24.0f);
    for (std::size_t k = 1; k < visible_lbl_idx.size(); ++k) {
        auto& prev = frame.labels[visible_lbl_idx[k - 1]];
        auto& cur = frame.labels[visible_lbl_idx[k]];
        if (cur.label_screen.y < prev.label_screen.y + min_label_sep) {
            cur.label_screen.y = prev.label_screen.y + min_label_sep;
        }
    }
    if (!visible_lbl_idx.empty()) {
        const float overflow = frame.labels[visible_lbl_idx.back()].label_screen.y - (origin_y + view_h - 14.0f);
        if (overflow > 0.0f) {
            for (std::size_t idx : visible_lbl_idx) {
                frame.labels[idx].label_screen.y = std::max(origin_y + 14.0f,
                                                            frame.labels[idx].label_screen.y - overflow);
            }
        }
    }

    // At t == 0.0, reuse exact assembled board rendering for seamless collapse back to solid PCB.
    if (frame.explode_t <= 1e-4) {
        frame.draw_items = gui_build_3d_scene_items(scene, filter, cam, origin_x, origin_y, view_w, view_h);
        return frame;
    }

    // True back-to-front layer bucketing for exploded translucent stackup:
    // Each copper layer i gets a stride of 20 bucket levels, and the Z-gap between layer i and i+1
    // gets a dedicated inter-layer bucket so spanning via barrels pass cleanly between planes!
    auto layer_order_rank = [&](int layer_idx) -> int {
        const int clamped = clamp_layer(layer_idx);
        return viewing_top ? (static_cast<int>(n_layers) - 1 - clamped) : clamped;
    };
    auto plane_bucket = [&](int layer_idx) -> int {
        return 100 + layer_order_rank(layer_idx) * 20;
    };
    auto copper_bucket = [&](int layer_idx) -> int {
        return plane_bucket(layer_idx) + 4;
    };
    auto pad_bucket = [&](int layer_idx) -> int {
        return plane_bucket(layer_idx) + 8;
    };
    auto gap_bucket = [&](int upper_idx, int lower_idx) -> int {
        const int r_u = plane_bucket(upper_idx);
        const int r_l = plane_bucket(lower_idx);
        return (r_u + r_l) / 2;
    };
    const int kBucketBackParts = viewing_top ? 40 : (100 + static_cast<int>(n_layers) * 20 + 20);
    const int kBucketFrontParts = viewing_top ? (100 + static_cast<int>(n_layers) * 20 + 20) : 40;
    const Vec3f light_dir = v3_norm({0.45f, 0.35f, 0.82f});

    auto& items = frame.draw_items;

    // 1. Translucent color-coded plane per copper layer
    for (std::size_t li = 0; li < n_layers; ++li) {
        const auto& lp = frame.layers[li];
        if (!lp.visible) continue;
        const float z = static_cast<float>(lp.z_mm);
        for (const auto& poly : scene.outline_polygons_mm) {
            if (poly.size() < 3) continue;
            std::vector<Vec3f> cam_poly;
            cam_poly.reserve(poly.size());
            for (const auto& v : poly) cam_poly.push_back(to_cam(v.x, v.y, z));
            std::vector<GuiVec2> screen_poly;
            float avg_depth = 0.0f;
            if (!project_clipped_poly(cam_poly, cam.fov_deg, origin_x, origin_y, view_w, view_h,
                                      screen_poly, avg_depth)) {
                continue;
            }
            GuiQuick3DDrawItem plane;
            plane.kind = GuiQuick3DDrawItem::Kind::Poly;
            plane.bucket = plane_bucket(lp.layer_index);
            plane.depth = avg_depth;
            plane.fill = {lp.color.r, lp.color.g, lp.color.b, lp.plane_alpha};
            plane.stroke = {lp.color.r, lp.color.g, lp.color.b, 225};
            plane.stroke_w = 1.4f;
            plane.poly = std::move(screen_poly);
            items.push_back(std::move(plane));
        }
    }

    // 2. Copper pours on each layer's exploded Z plane
    if (filter.show_pours) {
        for (const auto& tri : scene.pours) {
            const int li = clamp_layer(tri.layer);
            const auto& lp = frame.layers[static_cast<std::size_t>(li)];
            if (!lp.visible) continue;
            const float z = static_cast<float>(lp.z_mm);
            GuiQuick3DDrawItem item;
            if (!project_clipped_poly({to_cam(tri.a.x, tri.a.y, z), to_cam(tri.b.x, tri.b.y, z),
                                       to_cam(tri.c.x, tri.c.y, z)},
                                      cam.fov_deg, origin_x, origin_y, view_w, view_h,
                                      item.poly, item.depth)) {
                continue;
            }
            item.kind = GuiQuick3DDrawItem::Kind::Poly;
            item.bucket = copper_bucket(li) - 1;
            item.fill = {lp.color.r, lp.color.g, lp.color.b, 92};
            item.stroke = {0, 0, 0, 0};
            items.push_back(std::move(item));
        }
    }

    // 3. Copper tracks on each layer's exploded Z plane
    for (const auto& tr : scene.tracks) {
        const int li = clamp_layer(tr.layer_idx);
        const auto& lp = frame.layers[static_cast<std::size_t>(li)];
        if (!lp.visible) continue;
        const float z = static_cast<float>(lp.z_mm);
        Vec3f c1 = to_cam(tr.x1, tr.y1, z);
        Vec3f c2 = to_cam(tr.x2, tr.y2, z);
        if (!clip_segment_near(c1, c2)) continue;
        const auto p1 = project_cam_space(c1, cam.fov_deg, origin_x, origin_y, view_w, view_h);
        const auto p2 = project_cam_space(c2, cam.fov_deg, origin_x, origin_y, view_w, view_h);
        if (!p1.visible || !p2.visible) continue;

        GuiQuick3DDrawItem ln;
        ln.kind = GuiQuick3DDrawItem::Kind::Line;
        ln.bucket = copper_bucket(li);
        ln.depth = 0.5f * (p1.depth + p2.depth);
        ln.a = {p1.sx, p1.sy};
        ln.b = {p2.sx, p2.sy};
        ln.stroke_w = std::clamp(tr.width_mm * 0.5f * (p1.scale_px_per_mm + p2.scale_px_per_mm), 1.1f, 10.0f);
        ln.stroke = lp.color;
        items.push_back(std::move(ln));
    }

    // 4. Pads on their connected exploded copper layer(s)
    if (filter.show_pads) {
        auto emit_pad_on_layer = [&](const GuiQuickPad& pad, int li) {
            const auto& lp = frame.layers[static_cast<std::size_t>(li)];
            if (!lp.visible) return;
            const float z = static_cast<float>(lp.z_mm);
            const std::vector<GuiVec2> outline = gui_pad_outline_world_mm(pad);
            std::vector<Vec3f> cam_poly;
            cam_poly.reserve(outline.size());
            for (const auto& pt : outline) cam_poly.push_back(to_cam(pt.x, pt.y, z));
            std::vector<GuiVec2> screen_poly;
            float avg_depth = 0.0f;
            if (!project_clipped_poly(cam_poly, cam.fov_deg, origin_x, origin_y, view_w, view_h,
                                      screen_poly, avg_depth)) {
                return;
            }
            GuiQuick3DDrawItem poly_item;
            poly_item.kind = GuiQuick3DDrawItem::Kind::Poly;
            poly_item.bucket = pad_bucket(li);
            poly_item.depth = avg_depth - 0.02f;
            poly_item.fill = pad.thru_hole ? GuiLayerColor{232, 192, 92, 240} : GuiLayerColor{236, 198, 108, 232};
            poly_item.stroke = {112, 86, 36, 210};
            poly_item.stroke_w = 0.7f;
            poly_item.poly = std::move(screen_poly);
            items.push_back(std::move(poly_item));

            if (pad.drill_mm > 0.05f) {
                const auto ctr = project_cam_space(to_cam(pad.x, pad.y, z), cam.fov_deg,
                                                   origin_x, origin_y, view_w, view_h);
                if (ctr.visible) {
                    GuiQuick3DDrawItem hole;
                    hole.kind = GuiQuick3DDrawItem::Kind::Circle;
                    hole.bucket = pad_bucket(li) + 1;
                    hole.depth = ctr.depth - 0.03f;
                    hole.a = {ctr.sx, ctr.sy};
                    hole.radius_px = std::clamp(0.5f * pad.drill_mm * ctr.scale_px_per_mm, 0.9f, 9.0f);
                    hole.fill = {18, 22, 28, 245};
                    hole.stroke = {0, 0, 0, 0};
                    items.push_back(std::move(hole));
                }
            }
        };

        for (const auto& pad : scene.pads) {
            if (pad.thru_hole) {
                emit_pad_on_layer(pad, 0);
                if (n_layers > 1u) emit_pad_on_layer(pad, static_cast<int>(n_layers) - 1);
            } else {
                emit_pad_on_layer(pad, clamp_layer(pad.layer_idx));
            }
        }
    }

    // 5. Continuous spanning via barrels & annular rings across Z gaps
    for (const auto& vb : frame.via_barrels) {
        // Split continuous barrel into adjacent layer-gap spans so depth ordering between translucent planes is exact.
        for (int li = vb.start_layer_idx; li < vb.end_layer_idx; ++li) {
            const float z_hi = static_cast<float>(frame.layers[static_cast<std::size_t>(li)].z_mm);
            const float z_lo = static_cast<float>(frame.layers[static_cast<std::size_t>(li + 1)].z_mm);
            Vec3f c_hi = to_cam(vb.x_mm, vb.y_mm, z_hi);
            Vec3f c_lo = to_cam(vb.x_mm, vb.y_mm, z_lo);
            if (!clip_segment_near(c_hi, c_lo)) continue;
            const auto p_hi = project_cam_space(c_hi, cam.fov_deg, origin_x, origin_y, view_w, view_h);
            const auto p_lo = project_cam_space(c_lo, cam.fov_deg, origin_x, origin_y, view_w, view_h);
            if (!p_hi.visible || !p_lo.visible) continue;

            const float avg_scale = 0.5f * (p_hi.scale_px_per_mm + p_lo.scale_px_per_mm);
            const float outer_w = std::clamp(vb.size_mm * avg_scale * 0.72f, 1.5f, 7.5f);
            GuiQuick3DDrawItem barrel;
            barrel.kind = GuiQuick3DDrawItem::Kind::Line;
            barrel.bucket = gap_bucket(li, li + 1);
            barrel.depth = 0.5f * (p_hi.depth + p_lo.depth);
            barrel.a = {p_hi.sx, p_hi.sy};
            barrel.b = {p_lo.sx, p_lo.sy};
            barrel.stroke_w = outer_w;
            barrel.stroke = vb.is_thru_hole_pad ? GuiLayerColor{216, 178, 88, 200}
                                                : GuiLayerColor{238, 198, 102, 232};
            items.push_back(std::move(barrel));
        }

        if (!vb.is_thru_hole_pad) {
            for (int li = vb.start_layer_idx; li <= vb.end_layer_idx; ++li) {
                const auto& lp = frame.layers[static_cast<std::size_t>(li)];
                if (!lp.visible) continue;
                const auto cap = project_cam_space(to_cam(vb.x_mm, vb.y_mm, static_cast<float>(lp.z_mm)),
                                                   cam.fov_deg, origin_x, origin_y, view_w, view_h);
                if (!cap.visible) continue;
                GuiQuick3DDrawItem ring;
                ring.kind = GuiQuick3DDrawItem::Kind::Circle;
                ring.bucket = pad_bucket(li);
                ring.depth = cap.depth - 0.03f;
                ring.a = {cap.sx, cap.sy};
                ring.radius_px = std::clamp(0.5f * vb.size_mm * cap.scale_px_per_mm, 1.5f, 9.0f);
                ring.fill = {232, 196, 106, 244};
                ring.stroke = {42, 34, 20, 220};
                ring.stroke_w = 0.9f;
                items.push_back(std::move(ring));

                if (vb.drill_mm > 0.05f) {
                    GuiQuick3DDrawItem drill;
                    drill.kind = GuiQuick3DDrawItem::Kind::Circle;
                    drill.bucket = pad_bucket(li) + 1;
                    drill.depth = cap.depth - 0.04f;
                    drill.a = {cap.sx, cap.sy};
                    drill.radius_px = std::clamp(0.5f * vb.drill_mm * cap.scale_px_per_mm, 0.8f, 6.0f);
                    drill.fill = {18, 22, 28, 245};
                    drill.stroke = {0, 0, 0, 0};
                    items.push_back(std::move(drill));
                }
            }
        }
    }

    // 6. Translucent ghost component bodies riding cleanly on F.Cu / B.Cu as layers explode
    if (filter.show_parts) {
        const float part_alpha_scale = static_cast<float>(1.0 - 0.55 * frame.explode_t);
        for (const auto& part : scene.parts) {
            if (part.height_mm < 0.35f) continue;
            const float z0 = part.on_back ? (bot_z - part.height_mm) : (top_z + 0.08f);
            const float z1 = part.on_back ? (bot_z - 0.08f) : (top_z + 0.08f + part.height_mm);
            const float x0 = part.min_x;
            const float x1 = part.max_x;
            const float y0 = part.min_y;
            const float y1 = part.max_y;
            if (x1 - x0 < 0.2f || y1 - y0 < 0.2f) continue;

            const Vec3f cam_corners[8] = {
                to_cam(x0, y0, z0), to_cam(x1, y0, z0), to_cam(x1, y1, z0), to_cam(x0, y1, z0),
                to_cam(x0, y0, z1), to_cam(x1, y0, z1), to_cam(x1, y1, z1), to_cam(x0, y1, z1),
            };
            GuiLayerColor base = part_base_color(part);
            base.a = static_cast<std::uint8_t>(std::lround(static_cast<float>(base.a) * part_alpha_scale));
            const int bucket = part.on_back ? kBucketBackParts : kBucketFrontParts;

            struct FaceDef { int idx[4]; Vec3f normal; };
            static constexpr FaceDef kFaces[6] = {
                {{4, 5, 6, 7}, {0.0f, 0.0f, 1.0f}},
                {{0, 3, 2, 1}, {0.0f, 0.0f, -1.0f}},
                {{0, 1, 5, 4}, {0.0f, 1.0f, 0.0f}},
                {{2, 3, 7, 6}, {0.0f, -1.0f, 0.0f}},
                {{1, 2, 6, 5}, {1.0f, 0.0f, 0.0f}},
                {{3, 0, 4, 7}, {-1.0f, 0.0f, 0.0f}},
            };
            for (const auto& f : kFaces) {
                const std::vector<Vec3f> face_cam = {
                    cam_corners[f.idx[0]], cam_corners[f.idx[1]],
                    cam_corners[f.idx[2]], cam_corners[f.idx[3]],
                };
                std::vector<GuiVec2> screen_poly;
                float avg_depth = 0.0f;
                if (!project_clipped_poly(face_cam, cam.fov_deg, origin_x, origin_y, view_w, view_h,
                                          screen_poly, avg_depth)) {
                    continue;
                }
                if (screen_signed_area(screen_poly) <= 0.1f) continue;
                const float ndl = std::max(0.0f, v3_dot(f.normal, light_dir));
                const float lit = 0.52f + 0.58f * ndl;
                GuiQuick3DDrawItem face;
                face.kind = GuiQuick3DDrawItem::Kind::Poly;
                face.bucket = bucket;
                face.depth = avg_depth;
                face.fill = shade_color(base, lit);
                face.stroke = shade_color(base, lit * 0.65f);
                face.stroke_w = 0.7f;
                face.poly = std::move(screen_poly);
                items.push_back(std::move(face));
            }
        }
    }

    std::stable_sort(items.begin(), items.end(), [](const GuiQuick3DDrawItem& a, const GuiQuick3DDrawItem& b) {
        if (a.bucket != b.bucket) return a.bucket < b.bucket;
        return a.depth > b.depth;
    });
    return frame;
}

std::vector<std::uint8_t> rasterize_exploded_frame_rgba(const ExplodedStackupFrame& frame,
                                                        int width,
                                                        int height,
                                                        bool dark_theme) {
    if (width <= 0 || height <= 0) return {};
    std::vector<std::uint8_t> rgba(static_cast<std::size_t>(width) * static_cast<std::size_t>(height) * 4u, 255u);

    // 1. Vertical studio gradient backdrop
    for (int y = 0; y < height; ++y) {
        const double v = (height > 1) ? static_cast<double>(y) / static_cast<double>(height - 1) : 0.0;
        const std::uint8_t r = dark_theme
            ? static_cast<std::uint8_t>(std::lround(17.0 - 8.0 * v))
            : static_cast<std::uint8_t>(std::lround(226.0 + 14.0 * v));
        const std::uint8_t g = dark_theme
            ? static_cast<std::uint8_t>(std::lround(22.0 - 10.0 * v))
            : static_cast<std::uint8_t>(std::lround(232.0 + 12.0 * v));
        const std::uint8_t b = dark_theme
            ? static_cast<std::uint8_t>(std::lround(31.0 - 14.0 * v))
            : static_cast<std::uint8_t>(std::lround(240.0 + 9.0 * v));
        const std::size_t row_off = static_cast<std::size_t>(y) * static_cast<std::size_t>(width) * 4u;
        for (int x = 0; x < width; ++x) {
            const std::size_t off = row_off + static_cast<std::size_t>(x) * 4u;
            rgba[off + 0] = r;
            rgba[off + 1] = g;
            rgba[off + 2] = b;
            rgba[off + 3] = 255u;
        }
    }

    // 2. Painter-ordered 3D scene items
    for (const auto& item : frame.draw_items) {
        if (item.kind == GuiQuick3DDrawItem::Kind::Poly) {
            raster_poly(rgba, width, height, item.poly, item.fill, item.stroke, item.stroke_w);
        } else if (item.kind == GuiQuick3DDrawItem::Kind::Line) {
            raster_line(rgba, width, height, item.a.x, item.a.y, item.b.x, item.b.y, item.stroke_w, item.stroke);
        } else if (item.kind == GuiQuick3DDrawItem::Kind::Circle) {
            raster_circle(rgba, width, height, item.a.x, item.a.y, item.radius_px,
                          item.fill, item.stroke, item.stroke_w);
        }
    }

    // 3. Per-layer callout leader lines and crisp badge pills
    for (const auto& lbl : frame.labels) {
        if (!lbl.visible) continue;
        const std::string text = lbl.display_label + " (" + lbl.canonical_name + ")";
        const int text_w = static_cast<int>(text.size()) * 6;
        const int box_x0 = std::clamp(static_cast<int>(std::lround(lbl.label_screen.x)), 6,
                                      std::max(6, width - text_w - 18));
        const int box_y0 = std::clamp(static_cast<int>(std::lround(lbl.label_screen.y)) - 8, 4,
                                      std::max(4, height - 18));
        const int box_x1 = std::min(width - 4, box_x0 + text_w + 12);
        const int box_y1 = std::min(height - 4, box_y0 + 15);

        const GuiLayerColor leader_col{lbl.color.r, lbl.color.g, lbl.color.b, 210};
        raster_line(rgba, width, height, lbl.anchor_screen.x, lbl.anchor_screen.y,
                    static_cast<float>(box_x0), static_cast<float>((box_y0 + box_y1) / 2), 1.2f, leader_col);
        raster_circle(rgba, width, height, lbl.anchor_screen.x, lbl.anchor_screen.y, 2.5f,
                      lbl.color, {18, 22, 28, 230}, 0.8f);

        const GuiLayerColor bg = dark_theme ? GuiLayerColor{16, 21, 30, 226} : GuiLayerColor{248, 250, 252, 236};
        const GuiLayerColor fg = dark_theme ? GuiLayerColor{236, 242, 250, 255} : GuiLayerColor{22, 28, 38, 255};
        raster_rect(rgba, width, height, box_x0, box_y0, box_x1, box_y1, bg, lbl.color);
        raster_rect(rgba, width, height, box_x0 + 2, box_y0 + 3, box_x0 + 5, box_y1 - 3, lbl.color, lbl.color);
        raster_text(rgba, width, height, box_x0 + 9, box_y0 + 4, text, fg, 1);
    }

    return rgba;
}

std::vector<std::uint8_t> encode_apng_rgba(const std::vector<ApngFrameInput>& frames,
                                           std::uint32_t num_plays) {
    if (frames.empty()) return {};
    const int width = frames.front().width;
    const int height = frames.front().height;
    if (width <= 0 || height <= 0 || width > 32768 || height > 32768) return {};
    const std::size_t expected_bytes = static_cast<std::size_t>(width) * static_cast<std::size_t>(height) * 4u;
    for (const auto& f : frames) {
        if (f.width != width || f.height != height || f.rgba.size() != expected_bytes) return {};
    }

    std::vector<std::uint8_t> apng;
    static constexpr std::uint8_t kSig[8] = {137u, 80u, 78u, 71u, 13u, 10u, 26u, 10u};
    apng.insert(apng.end(), kSig, kSig + 8);

    // IHDR
    std::vector<std::uint8_t> ihdr;
    append_be32(ihdr, static_cast<std::uint32_t>(width));
    append_be32(ihdr, static_cast<std::uint32_t>(height));
    ihdr.push_back(8u);  // 8-bit
    ihdr.push_back(6u);  // RGBA
    ihdr.push_back(0u);
    ihdr.push_back(0u);
    ihdr.push_back(0u);
    append_png_chunk(apng, "IHDR", ihdr.data(), ihdr.size());

    // acTL (Animation Control)
    std::vector<std::uint8_t> actl;
    append_be32(actl, static_cast<std::uint32_t>(frames.size()));
    append_be32(actl, num_plays);
    append_png_chunk(apng, "acTL", actl.data(), actl.size());

    std::uint32_t seq = 0u;
    const std::size_t raw_row = 1u + static_cast<std::size_t>(width) * 4u;
    for (std::size_t i = 0; i < frames.size(); ++i) {
        const auto& f = frames[i];
        const std::uint16_t d_num = f.delay_num == 0u ? 1u : f.delay_num;
        const std::uint16_t d_den = f.delay_den == 0u ? 24u : f.delay_den;

        // fcTL (Frame Control)
        std::vector<std::uint8_t> fctl;
        fctl.reserve(26u);
        append_be32(fctl, seq++);
        append_be32(fctl, static_cast<std::uint32_t>(width));
        append_be32(fctl, static_cast<std::uint32_t>(height));
        append_be32(fctl, 0u);  // x_offset
        append_be32(fctl, 0u);  // y_offset
        append_be16(fctl, d_num);
        append_be16(fctl, d_den);
        fctl.push_back(0u);     // APNG_DISPOSE_OP_NONE
        fctl.push_back(0u);     // APNG_BLEND_OP_SOURCE
        append_png_chunk(apng, "fcTL", fctl.data(), fctl.size());

        const auto raw = build_png_scanlines_rgba(f.rgba.data(), width, height);
        const auto zstream = zlib_compress_deterministic(raw, raw_row);
        if (i == 0u) {
            append_png_chunk(apng, "IDAT", zstream.data(), zstream.size());
        } else {
            std::vector<std::uint8_t> fdat;
            fdat.reserve(4u + zstream.size());
            append_be32(fdat, seq++);
            fdat.insert(fdat.end(), zstream.begin(), zstream.end());
            append_png_chunk(apng, "fdAT", fdat.data(), fdat.size());
        }
    }

    append_png_chunk(apng, "IEND", nullptr, 0u);
    return apng;
}

ExplodedTurntableExportResult export_exploded_turntable(const GuiQuickBoardScene& scene,
                                                        const fs::path& output_path,
                                                        const ExplodedTurntableConfig& cfg,
                                                        bool write_frame_sequence) {
    ExplodedTurntableExportResult res;
    if (!scene.loaded) {
        res.error = "board scene is not loaded";
        return res;
    }
    if (output_path.empty()) {
        res.error = "output path is empty";
        return res;
    }

    const int width = std::clamp(cfg.width, 128, 1920);
    const int height = std::clamp(cfg.height, 128, 1080);
    const int fps = std::clamp(cfg.fps, 1, 60);
    const int frame_count = cfg.reduced_motion ? 1 : std::clamp(cfg.frame_count, 1, 360);
    const int threads = std::clamp(cfg.threads, 1, 64);

    ExplodedTurntableConfig eff = cfg;
    eff.width = width;
    eff.height = height;
    eff.fps = fps;
    eff.frame_count = frame_count;
    eff.threads = threads;

    std::string ext = to_lower_ascii(output_path.extension().string());
    const bool output_is_dir = (ext != ".apng" && ext != ".png");
    const bool emit_frames = write_frame_sequence || output_is_dir;

    fs::path apng_path;
    fs::path manifest_path;
    fs::path frames_dir;
    if (output_is_dir) {
        apng_path = output_path / "turntable.apng";
        manifest_path = output_path / "manifest.json";
        frames_dir = output_path / "frames";
    } else {
        apng_path = output_path;
        manifest_path = output_path;
        manifest_path.replace_extension(".manifest.json");
        frames_dir = output_path.parent_path() / (output_path.stem().string() + "_frames");
    }

    // Fit camera to the maximum explode extent so no frame clips during turntable rotation.
    double max_t = 0.0;
    for (int f = 0; f < frame_count; ++f) {
        max_t = std::max(max_t, exploded_factor_at_frame(f, eff));
    }
    const GuiCamera3D base_cam = exploded_fit_camera(scene, max_t, eff.base_yaw_deg, eff.base_pitch_deg,
                                                     static_cast<float>(width), static_cast<float>(height),
                                                     eff.max_layer_gap_mm);

    GuiLayerFilter filter;
    filter.reset_for_scene(scene);

    struct RenderedFrame {
        double angle_deg = 0.0;
        double explode_t = 0.0;
        std::size_t via_barrels = 0;
        std::vector<std::uint8_t> rgba;
        std::string rgba_sha256;
        std::vector<std::uint8_t> png_bytes;
        std::string png_sha256;
    };

    std::vector<RenderedFrame> rendered(static_cast<std::size_t>(frame_count));

    auto render_one = [&](int f) {
        const double yaw = exploded_angle_deg(f, eff);
        const double t = exploded_factor_at_frame(f, eff);
        GuiCamera3D cam = base_cam;
        cam.yaw_deg = static_cast<float>(yaw);
        const ExplodedStackupFrame sf = build_exploded_stackup_frame(
            scene, filter, cam, t, eff.show_layer_labels,
            0.0f, 0.0f, static_cast<float>(width), static_cast<float>(height), eff.max_layer_gap_mm);
        auto& out_f = rendered[static_cast<std::size_t>(f)];
        out_f.angle_deg = yaw;
        out_f.explode_t = t;
        out_f.via_barrels = sf.via_barrels.size();
        out_f.rgba = rasterize_exploded_frame_rgba(sf, width, height, eff.dark_theme);
        out_f.rgba_sha256 = input_sha256(std::string_view(
            reinterpret_cast<const char*>(out_f.rgba.data()), out_f.rgba.size()));
        if (emit_frames) {
            out_f.png_bytes = encode_single_png_rgba(out_f.rgba.data(), width, height);
            out_f.png_sha256 = input_sha256(std::string_view(
                reinterpret_cast<const char*>(out_f.png_bytes.data()), out_f.png_bytes.size()));
        }
    };

    if (threads == 1 || frame_count == 1) {
        for (int f = 0; f < frame_count; ++f) render_one(f);
    } else {
        const int workers = std::min(threads, frame_count);
        std::vector<std::thread> pool;
        pool.reserve(static_cast<std::size_t>(workers));
        for (int w = 0; w < workers; ++w) {
            pool.emplace_back([&, w, workers]() {
                for (int f = w; f < frame_count; f += workers) {
                    render_one(f);
                }
            });
        }
        for (auto& th : pool) th.join();
    }

    std::vector<ApngFrameInput> apng_frames;
    apng_frames.reserve(static_cast<std::size_t>(frame_count));
    for (int f = 0; f < frame_count; ++f) {
        ApngFrameInput item;
        item.width = width;
        item.height = height;
        item.delay_num = 1u;
        item.delay_den = static_cast<std::uint16_t>(fps);
        item.rgba = rendered[static_cast<std::size_t>(f)].rgba;
        apng_frames.push_back(std::move(item));
    }

    const std::vector<std::uint8_t> apng_bytes = encode_apng_rgba(apng_frames, 0u);
    if (apng_bytes.empty()) {
        res.error = "APNG encoding failed";
        return res;
    }

    std::string io_err;
    if (!write_binary_file(apng_path, apng_bytes, io_err)) {
        res.error = io_err;
        return res;
    }
    const std::string apng_hash = input_sha256(std::string_view(
        reinterpret_cast<const char*>(apng_bytes.data()), apng_bytes.size()));

    if (emit_frames) {
        res.frame_png_paths.reserve(static_cast<std::size_t>(frame_count));
        for (int f = 0; f < frame_count; ++f) {
            std::ostringstream fname;
            fname << "frame_" << std::setw(4) << std::setfill('0') << f << ".png";
            const fs::path fpath = frames_dir / fname.str();
            if (!write_binary_file(fpath, rendered[static_cast<std::size_t>(f)].png_bytes, io_err)) {
                res.error = io_err;
                return res;
            }
            res.frame_png_paths.push_back(fpath);
        }
    }

    // Build deterministic manifest JSON (suitable for reproducible MP4 encoding and verification).
    const auto z0 = exploded_layer_z_positions_mm(scene, 0.0, eff.max_layer_gap_mm);
    const auto z1 = exploded_layer_z_positions_mm(scene, 1.0, eff.max_layer_gap_mm);
    const std::size_t n_layers = scene.copper_layers.empty() ? 2u : scene.copper_layers.size();

    std::ostringstream manifest;
    manifest.imbue(std::locale::classic());
    manifest << std::fixed << std::setprecision(4);
    manifest << "{\n"
             << "  \"schema\": \"kr.exploded_turntable.v1\",\n"
             << "  \"board_name\": ";
    write_json_escaped(manifest, scene.file_name);
    manifest << ",\n  \"board_sha256\": ";
    write_json_escaped(manifest, scene.board_sha256);
    manifest << ",\n  \"width\": " << width
             << ",\n  \"height\": " << height
             << ",\n  \"fps\": " << fps
             << ",\n  \"frame_count\": " << frame_count
             << ",\n  \"rpm\": " << eff.rpm
             << ",\n  \"explode_cycle\": " << (eff.explode_cycle ? "true" : "false")
             << ",\n  \"reduced_motion\": " << (eff.reduced_motion ? "true" : "false")
             << ",\n  \"easing\": \"" << (eff.easing == ExplodeEasing::Linear ? "linear" : "smoothstep") << "\""
             << ",\n  \"apng_file\": ";
    write_json_escaped(manifest, apng_path.filename().string());
    manifest << ",\n  \"apng_sha256\": \"" << apng_hash << "\""
             << ",\n  \"ffmpeg_mp4_command\": \"ffmpeg -y -framerate " << fps
             << " -i frames/frame_%04d.png -c:v libx264 -pix_fmt yuv420p -crf 18 turntable.mp4\""
             << ",\n  \"layers\": [\n";
    for (std::size_t i = 0; i < n_layers; ++i) {
        const std::string cname = (i < scene.copper_layers.size())
            ? scene.copper_layers[i]
            : (i == 0u ? "F.Cu" : "B.Cu");
        const std::string label = (i < scene.copper_layer_labels.size() && !scene.copper_layer_labels[i].empty())
            ? scene.copper_layer_labels[i]
            : exploded_layer_display_label(cname, static_cast<int>(i), static_cast<int>(n_layers));
        manifest << "    {\"index\": " << i << ", \"name\": ";
        write_json_escaped(manifest, cname);
        manifest << ", \"label\": ";
        write_json_escaped(manifest, label);
        manifest << ", \"assembled_z_mm\": " << z0[i]
                 << ", \"exploded_z_mm\": " << z1[i] << "}";
        if (i + 1u < n_layers) manifest << ',';
        manifest << '\n';
    }
    manifest << "  ],\n  \"frames\": [\n";
    res.frame_sha256s.reserve(static_cast<std::size_t>(frame_count));
    for (int f = 0; f < frame_count; ++f) {
        const auto& rf = rendered[static_cast<std::size_t>(f)];
        res.frame_sha256s.push_back(rf.rgba_sha256);
        manifest << "    {\"index\": " << f
                 << ", \"angle_deg\": " << rf.angle_deg
                 << ", \"explode_t\": " << rf.explode_t
                 << ", \"via_barrels\": " << rf.via_barrels
                 << ", \"rgba_sha256\": \"" << rf.rgba_sha256 << "\"";
        if (emit_frames) {
            std::ostringstream fname;
            fname << "frame_" << std::setw(4) << std::setfill('0') << f << ".png";
            manifest << ", \"file\": \"frames/" << fname.str()
                     << "\", \"png_sha256\": \"" << rf.png_sha256 << "\"";
        }
        manifest << "}";
        if (f + 1 < frame_count) manifest << ',';
        manifest << '\n';
    }
    manifest << "  ]\n}\n";

    const std::string manifest_str = manifest.str();
    const std::span<const std::uint8_t> manifest_span(
        reinterpret_cast<const std::uint8_t*>(manifest_str.data()), manifest_str.size());
    if (!write_binary_file(manifest_path, manifest_span, io_err)) {
        res.error = io_err;
        return res;
    }

    res.ok = true;
    res.apng_path = apng_path;
    res.manifest_path = manifest_path;
    res.apng_sha256 = apng_hash;
    res.manifest_sha256 = input_sha256(manifest_str);
    res.frame_count = frame_count;
    res.width = width;
    res.height = height;
    res.fps = fps;
    res.layer_count = static_cast<int>(n_layers);
    res.via_barrel_count = rendered.empty() ? 0u : rendered.front().via_barrels;
    return res;
}

}  // namespace kr
