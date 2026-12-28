// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#include "kr/gui_quick_view.hpp"

#include <algorithm>
#include <cmath>
#include <filesystem>
#include <fstream>
#include <limits>
#include <map>
#include <sstream>

#include "board_shapes.hpp"
#include "gui_runner.hpp"
#include "kr/kicad_pcb.hpp"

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

GuiPadShape parse_pad_shape(std::string_view shape) {
    if (shape == "circle") return GuiPadShape::Circle;
    if (shape == "oval") return GuiPadShape::Oval;
    if (shape == "roundrect") return GuiPadShape::RoundRect;
    if (shape == "trapezoid" || shape == "custom") return GuiPadShape::Trapezoid;
    return GuiPadShape::Rect;
}

float estimate_part_height_mm(const KiCadFootprint& fp, float span_x_mm, float span_y_mm) {
    const std::string lib = to_lower_ascii(fp.library_id);
    const std::string ref = to_lower_ascii(fp.reference);
    bool has_th = false;
    for (const auto& pad : fp.pads) {
        if (pad.pad_type == "thru_hole") {
            has_th = true;
            break;
        }
    }
    if (lib.find("mountinghole") != std::string::npos || lib.find("testpoint") != std::string::npos ||
        lib.find("fiducial") != std::string::npos) {
        return 0.25f;
    }
    if (lib.find("connector") != std::string::npos || lib.find("pinheader") != std::string::npos ||
        lib.find("pinsocket") != std::string::npos || lib.find("usb") != std::string::npos ||
        lib.find("terminal") != std::string::npos || (!ref.empty() && (ref[0] == 'j' || ref[0] == 'p'))) {
        return has_th ? 6.2f : 3.6f;
    }
    if (lib.find("electrolytic") != std::string::npos || lib.find("cp_radial") != std::string::npos ||
        lib.find("to-220") != std::string::npos || lib.find("to-92") != std::string::npos) {
        return 5.5f;
    }
    if (lib.find("dip-") != std::string::npos || lib.find("socket") != std::string::npos) {
        return 4.2f;
    }
    if (lib.find("qfp") != std::string::npos || lib.find("qfn") != std::string::npos ||
        lib.find("bga") != std::string::npos || lib.find("soic") != std::string::npos ||
        lib.find("ssop") != std::string::npos || (!ref.empty() && ref[0] == 'u')) {
        return has_th ? 4.0f : 1.8f;
    }
    if (lib.find("inductor") != std::string::npos || (!ref.empty() && ref[0] == 'l')) {
        return std::clamp(std::min(span_x_mm, span_y_mm) * 0.55f, 1.5f, 4.5f);
    }
    if (has_th) return 3.2f;
    const float footprint_scale = std::min(span_x_mm, span_y_mm);
    return std::clamp(footprint_scale * 0.45f, 0.7f, 2.2f);
}

GuiLayerColor part_base_color(const GuiQuickPart& part) {
    const std::string lib = to_lower_ascii(part.footprint);
    const std::string ref = to_lower_ascii(part.ref);
    if (lib.find("connector") != std::string::npos || lib.find("pinheader") != std::string::npos ||
        lib.find("usb") != std::string::npos || (!ref.empty() && (ref[0] == 'j' || ref[0] == 'p'))) {
        return {74, 86, 104, 245};
    }
    if (lib.find("cap") != std::string::npos || (!ref.empty() && ref[0] == 'c')) {
        return {138, 102, 66, 245};
    }
    if (lib.find("res") != std::string::npos || (!ref.empty() && ref[0] == 'r')) {
        return {64, 72, 86, 245};
    }
    return {46, 52, 64, 248};
}

GuiLayerColor shade_color(GuiLayerColor c, float factor) {
    auto ch = [factor](std::uint8_t v) -> std::uint8_t {
        const float scaled = std::clamp(static_cast<float>(v) * factor, 0.0f, 255.0f);
        return static_cast<std::uint8_t>(std::lround(scaled));
    };
    return {ch(c.r), ch(c.g), ch(c.b), c.a};
}

// Signed 2D area of a polygon in screen coordinates (+X right, +Y down).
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

    // Camera offset from target in 3D world space (+X right, +Y north/up-of-board, +Z above board).
    const Vec3f view_dir = v3_norm({cp * sy, -cp * cy, sp});
    eye = {view_dir.x * cam.distance_mm, view_dir.y * cam.distance_mm, view_dir.z * cam.distance_mm};
    forward = {-view_dir.x, -view_dir.y, -view_dir.z};
    right = v3_norm({cy, sy, 0.0f});
    up = v3_norm(v3_cross(right, forward));
}

Vec3f world_to_cam_space(const GuiCamera3D& cam, const Vec3f& right, const Vec3f& up,
                         const Vec3f& forward, const Vec3f& eye,
                         float wx_mm, float wy_mm, float wz_mm) {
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

// Sutherland-Hodgman near-plane clipping in camera space (keeps cam_z >= z_near).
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

void extract_footprint_bounds_mm(const KiCadFootprint& fp, const KiCadSExpr* fp_node,
                                 float& min_x, float& min_y, float& max_x, float& max_y) {
    bool any = false;
    auto grow = [&](double x_mm, double y_mm) {
        const float xf = static_cast<float>(x_mm);
        const float yf = static_cast<float>(y_mm);
        if (!any) {
            min_x = max_x = xf;
            min_y = max_y = yf;
            any = true;
        } else {
            min_x = std::min(min_x, xf);
            max_x = std::max(max_x, xf);
            min_y = std::min(min_y, yf);
            max_y = std::max(max_y, yf);
        }
    };

    const double fp_x = fp.position_um.x * 0.001;
    const double fp_y = fp.position_um.y * 0.001;
    const double rad = -fp.rotation_deg * (3.14159265358979323846 / 180.0);
    const double c = std::cos(rad);
    const double s = std::sin(rad);
    auto local_to_world_pt = [&](double lx, double ly) -> std::pair<double, double> {
        return {fp_x + lx * c - ly * s, fp_y + lx * s + ly * c};
    };
    auto local_to_world = [&](double lx, double ly) {
        const auto [wx, wy] = local_to_world_pt(lx, ly);
        grow(wx, wy);
    };

    if (fp_node && fp_node->is_list) {
        for (const auto& item : fp_node->items) {
            if (!item.is_list || item.items.empty()) continue;
            const std::string& head = item.head();
            if (head != "fp_line" && head != "fp_rect" && head != "fp_circle" && head != "fp_poly") continue;
            const auto* layer_node = item.find("layer");
            if (!layer_node || layer_node->size() < 2) continue;
            const std::string& lyr = layer_node->atom_at(1);
            if (lyr != "F.CrtYd" && lyr != "B.CrtYd" && lyr != "F.Fab" && lyr != "B.Fab") continue;

            if (head == "fp_line") {
                if (const auto* st = item.find("start"); st && st->size() >= 3) {
                    local_to_world(st->number_at(1), st->number_at(2));
                }
                if (const auto* en = item.find("end"); en && en->size() >= 3) {
                    local_to_world(en->number_at(1), en->number_at(2));
                }
            } else if (head == "fp_rect") {
                const auto* st = item.find("start");
                const auto* en = item.find("end");
                if (st && en && st->size() >= 3 && en->size() >= 3) {
                    const double x0 = st->number_at(1);
                    const double y0 = st->number_at(2);
                    const double x1 = en->number_at(1);
                    const double y1 = en->number_at(2);
                    // Transform all four corners so rotated rectangles keep full width and height.
                    local_to_world(x0, y0);
                    local_to_world(x1, y0);
                    local_to_world(x1, y1);
                    local_to_world(x0, y1);
                }
            } else if (head == "fp_circle") {
                const auto* ctr = item.find("center");
                const auto* en = item.find("end");
                if (ctr && en && ctr->size() >= 3 && en->size() >= 3) {
                    const double cx = ctr->number_at(1), cy = ctr->number_at(2);
                    const double r = std::hypot(en->number_at(1) - cx, en->number_at(2) - cy);
                    // A circle is rotation-invariant around its transformed world center.
                    const auto [wcx, wcy] = local_to_world_pt(cx, cy);
                    grow(wcx - r, wcy - r);
                    grow(wcx + r, wcy + r);
                }
            } else if (head == "fp_poly") {
                if (const auto* pts = item.find("pts")) {
                    for (const auto& pt : pts->items) {
                        if (pt.is_list && pt.head() == "xy" && pt.size() >= 3) {
                            local_to_world(pt.number_at(1), pt.number_at(2));
                        }
                    }
                }
            }
        }
    }

    if (!any) {
        for (const auto& pad : fp.pads) {
            GuiQuickPad qp;
            qp.x = static_cast<float>(pad.position_um.x * 0.001);
            qp.y = static_cast<float>(pad.position_um.y * 0.001);
            qp.sx = static_cast<float>(std::max(0.25, pad.size_um.x * 0.001));
            qp.sy = static_cast<float>(std::max(0.25, pad.size_um.y * 0.001));
            qp.rot_deg = static_cast<float>(pad.rotation_deg);
            qp.shape = parse_pad_shape(pad.pad_shape);
            for (const auto& pt : gui_pad_outline_world_mm(qp)) {
                grow(pt.x, pt.y);
            }
        }
    }
    if (!any) {
        grow(fp_x - 0.8, fp_y - 0.8);
        grow(fp_x + 0.8, fp_y + 0.8);
    }
}

}  // namespace

std::vector<GuiVec2> gui_pad_outline_world_mm(const GuiQuickPad& pad) {
    const float hx = std::max(0.05f, pad.sx * 0.5f);
    const float hy = std::max(0.05f, pad.sy * 0.5f);
    const float rad = -pad.rot_deg * kDegToRadF;
    const float c = std::cos(rad);
    const float s = std::sin(rad);

    std::vector<GuiVec2> local;
    auto push_arc = [&](float cx, float cy, float r, float a0, float a1, int segs) {
        for (int k = 0; k <= segs; ++k) {
            const float a = a0 + (a1 - a0) * (static_cast<float>(k) / static_cast<float>(segs));
            local.push_back({cx + r * std::cos(a), cy + r * std::sin(a)});
        }
    };

    if (pad.shape == GuiPadShape::Circle) {
        constexpr int kSegs = 16;
        local.reserve(kSegs);
        for (int k = 0; k < kSegs; ++k) {
            const float a = (2.0f * kPiF * static_cast<float>(k)) / static_cast<float>(kSegs);
            local.push_back({hx * std::cos(a), hy * std::sin(a)});
        }
    } else if (pad.shape == GuiPadShape::Oval) {
        if (std::fabs(hx - hy) < 1e-4f) {
            constexpr int kSegs = 16;
            local.reserve(kSegs);
            for (int k = 0; k < kSegs; ++k) {
                const float a = (2.0f * kPiF * static_cast<float>(k)) / static_cast<float>(kSegs);
                local.push_back({hx * std::cos(a), hy * std::sin(a)});
            }
        } else if (hx > hy) {
            // Horizontal stadium/capsule: semicircles at +span and -span along X.
            const float r = hy;
            const float span = hx - r;
            local.reserve(18);
            push_arc(span, 0.0f, r, -0.5f * kPiF, 0.5f * kPiF, 8);
            push_arc(-span, 0.0f, r, 0.5f * kPiF, 1.5f * kPiF, 8);
        } else {
            // Vertical stadium/capsule: semicircles at +span and -span along Y.
            const float r = hx;
            const float span = hy - r;
            local.reserve(18);
            push_arc(0.0f, span, r, 0.0f, kPiF, 8);
            push_arc(0.0f, -span, r, kPiF, 2.0f * kPiF, 8);
        }
    } else if (pad.shape == GuiPadShape::RoundRect) {
        const float r = std::clamp(pad.roundrect_rratio, 0.0f, 0.5f) * std::min(pad.sx, pad.sy);
        if (r > 1e-3f) {
            const float ix = std::max(0.0f, hx - r);
            const float iy = std::max(0.0f, hy - r);
            local.reserve(16);
            push_arc(ix, iy, r, 0.0f, 0.5f * kPiF, 3);
            push_arc(-ix, iy, r, 0.5f * kPiF, kPiF, 3);
            push_arc(-ix, -iy, r, kPiF, 1.5f * kPiF, 3);
            push_arc(ix, -iy, r, 1.5f * kPiF, 2.0f * kPiF, 3);
        } else {
            local = {{-hx, -hy}, {hx, -hy}, {hx, hy}, {-hx, hy}};
        }
    } else {
        // Rect (and Trapezoid rotated bounding-rectangle preview approximation).
        local = {{-hx, -hy}, {hx, -hy}, {hx, hy}, {-hx, hy}};
    }

    std::vector<GuiVec2> world;
    world.reserve(local.size());
    for (const auto& pt : local) {
        world.push_back({pad.x + pt.x * c - pt.y * s, pad.y + pt.x * s + pt.y * c});
    }
    return world;
}

GuiLayerColor gui_copper_layer_color(std::string_view layer_name, int copper_order) {
    if (layer_name == "F.Cu") return {216, 74, 74, 240};
    if (layer_name == "B.Cu") return {66, 134, 232, 240};
    static constexpr GuiLayerColor kInnerPalette[] = {
        {222, 170, 44, 230},
        {48, 182, 140, 230},
        {172, 110, 224, 230},
        {232, 128, 64, 230},
        {78, 192, 214, 230},
        {214, 96, 162, 230},
    };
    constexpr int kCount = static_cast<int>(sizeof(kInnerPalette) / sizeof(kInnerPalette[0]));
    const int idx = std::max(0, copper_order - 1) % kCount;
    return kInnerPalette[idx];
}

void GuiLayerFilter::reset_for_scene(const GuiQuickBoardScene& scene) {
    copper_visible.assign(scene.copper_layers.size(), true);
    show_pads = true;
    show_vias = true;
    show_parts = true;
    show_refs = true;
}

bool GuiLayerFilter::is_copper_visible(int layer_idx) const {
    if (layer_idx < 0 || static_cast<std::size_t>(layer_idx) >= copper_visible.size()) return true;
    return copper_visible[static_cast<std::size_t>(layer_idx)];
}

bool gui_load_quick_board_text(std::string_view kicad_pcb_text, const std::string& display_name,
                               GuiQuickBoardScene& out, std::string& error) {
    out = GuiQuickBoardScene{};
    error.clear();

    try {
        const KiCadPcb pcb = read_kicad_pcb(kicad_pcb_text, UnknownBoardToken::Preserve);

        GuiQuickBoardScene loaded;
        loaded.file_name = display_name;
        loaded.copper_layers = pcb.copper_layer_names();
        if (loaded.copper_layers.empty()) {
            loaded.copper_layers = {"F.Cu", "B.Cu"};
        }
        loaded.layer_count = loaded.copper_layers.size();

        if (pcb.stackup.board_thickness_um.has_value() && *pcb.stackup.board_thickness_um > 100.0) {
            loaded.board_thickness_mm = *pcb.stackup.board_thickness_um * 0.001;
        } else {
            loaded.board_thickness_mm = 1.6;
        }

        loaded.copper_layer_z_mm.resize(loaded.copper_layers.size(), 0.0);
        const double half_t = loaded.board_thickness_mm * 0.5;
        if (loaded.copper_layers.size() == 1) {
            loaded.copper_layer_z_mm[0] = half_t;
        } else {
            for (std::size_t i = 0; i < loaded.copper_layers.size(); ++i) {
                const double frac = static_cast<double>(i) / static_cast<double>(loaded.copper_layers.size() - 1);
                loaded.copper_layer_z_mm[i] = half_t - frac * loaded.board_thickness_mm;
            }
        }

        std::map<std::string, int> layer_map;
        for (std::size_t i = 0; i < loaded.copper_layers.size(); ++i) {
            layer_map[loaded.copper_layers[i]] = static_cast<int>(i);
        }
        auto find_layer_idx = [&](std::string_view name) -> int {
            const auto it = layer_map.find(std::string(name));
            if (it != layer_map.end()) return it->second;
            if (name == "B.Cu" && !loaded.copper_layers.empty()) return static_cast<int>(loaded.copper_layers.size() - 1);
            return 0;
        };

        bool has_bounds = false;
        auto grow_bounds = [&](double x_mm, double y_mm) {
            if (!std::isfinite(x_mm) || !std::isfinite(y_mm)) return;
            if (!has_bounds) {
                loaded.min_x_mm = loaded.max_x_mm = x_mm;
                loaded.min_y_mm = loaded.max_y_mm = y_mm;
                has_bounds = true;
            } else {
                loaded.min_x_mm = std::min(loaded.min_x_mm, x_mm);
                loaded.max_x_mm = std::max(loaded.max_x_mm, x_mm);
                loaded.min_y_mm = std::min(loaded.min_y_mm, y_mm);
                loaded.max_y_mm = std::max(loaded.max_y_mm, y_mm);
            }
        };

        // Extract Edge.Cuts outline edges and closed substrate polygon(s).
        const detail::EdgeCuts cuts = detail::read_edge_cuts(pcb);
        loaded.outline_edges_mm.reserve(cuts.segments.size());
        for (const auto& seg : cuts.segments) {
            const double x1 = seg.a.x * 0.001;
            const double y1 = seg.a.y * 0.001;
            const double x2 = seg.b.x * 0.001;
            const double y2 = seg.b.y * 0.001;
            loaded.outline_edges_mm.push_back({static_cast<float>(x1), static_cast<float>(y1),
                                               static_cast<float>(x2), static_cast<float>(y2)});
            grow_bounds(x1, y1);
            grow_bounds(x2, y2);
        }
        if (cuts.outline.size() >= 3) {
            std::vector<GuiVec2> poly;
            poly.reserve(cuts.outline.size());
            for (const auto& pt : cuts.outline) {
                const double x = pt.x * 0.001;
                const double y = pt.y * 0.001;
                poly.push_back({static_cast<float>(x), static_cast<float>(y)});
                grow_bounds(x, y);
            }
            loaded.outline_polygons_mm.push_back(std::move(poly));
        }

        // Tracks (straight segments + chorded arcs)
        loaded.tracks.reserve(pcb.segments.size() + pcb.arcs.size() * 8u);
        for (const auto& seg : pcb.segments) {
            const double x1 = seg.start_um.x * 0.001;
            const double y1 = seg.start_um.y * 0.001;
            const double x2 = seg.end_um.x * 0.001;
            const double y2 = seg.end_um.y * 0.001;
            loaded.tracks.push_back({
                static_cast<float>(x1), static_cast<float>(y1),
                static_cast<float>(x2), static_cast<float>(y2),
                static_cast<float>(std::max(0.05, seg.width_um * 0.001)),
                find_layer_idx(seg.layer),
            });
            grow_bounds(x1, y1);
            grow_bounds(x2, y2);
        }
        for (const auto& arc : pcb.arcs) {
            const auto chords = arc.chords(false);
            const int lyr = find_layer_idx(arc.layer);
            for (const auto& ch : chords) {
                const double x1 = ch.start_um.x * 0.001;
                const double y1 = ch.start_um.y * 0.001;
                const double x2 = ch.end_um.x * 0.001;
                const double y2 = ch.end_um.y * 0.001;
                loaded.tracks.push_back({
                    static_cast<float>(x1), static_cast<float>(y1),
                    static_cast<float>(x2), static_cast<float>(y2),
                    static_cast<float>(std::max(0.05, ch.width_um * 0.001)),
                    lyr,
                });
                grow_bounds(x1, y1);
                grow_bounds(x2, y2);
            }
        }
        loaded.track_count = pcb.segments.size() + pcb.arcs.size();

        // Vias
        loaded.vias.reserve(pcb.vias.size());
        for (const auto& via : pcb.vias) {
            const double x = via.position_um.x * 0.001;
            const double y = via.position_um.y * 0.001;
            const int s_idx = find_layer_idx(via.start_layer.empty() ? "F.Cu" : via.start_layer);
            const int e_idx = find_layer_idx(via.end_layer.empty() ? "B.Cu" : via.end_layer);
            loaded.vias.push_back({
                static_cast<float>(x), static_cast<float>(y),
                static_cast<float>(std::max(0.2, via.size_um * 0.001)),
                static_cast<float>(std::max(0.1, via.drill_um * 0.001)),
                std::min(s_idx, e_idx),
                std::max(s_idx, e_idx),
            });
            grow_bounds(x, y);
        }
        loaded.via_count = loaded.vias.size();

        // Footprints & pads
        loaded.parts.reserve(pcb.footprints.size());
        for (const auto& fp : pcb.footprints) {
            const KiCadSExpr* fp_node =
                (fp.top_level_index < pcb.root.items.size()) ? &pcb.root.items[fp.top_level_index] : nullptr;
            GuiQuickPart part;
            part.ref = fp.reference;
            part.value = fp.value;
            part.footprint = fp.library_id;
            part.on_back = (fp.layer == "B.Cu");
            extract_footprint_bounds_mm(fp, fp_node, part.min_x, part.min_y, part.max_x, part.max_y);
            part.cx = 0.5f * (part.min_x + part.max_x);
            part.cy = 0.5f * (part.min_y + part.max_y);
            part.height_mm = estimate_part_height_mm(fp, part.max_x - part.min_x, part.max_y - part.min_y);
            grow_bounds(part.min_x, part.min_y);
            grow_bounds(part.max_x, part.max_y);
            loaded.parts.push_back(std::move(part));

            for (const auto& pad : fp.pads) {
                const double px = pad.position_um.x * 0.001;
                const double py = pad.position_um.y * 0.001;
                const bool th = (pad.pad_type == "thru_hole" || pad.pad_type == "np_thru_hole");
                int lyr = fp.layer == "B.Cu" ? static_cast<int>(loaded.copper_layers.size() - 1) : 0;
                if (!th && !pad.copper_layers.empty()) {
                    lyr = find_layer_idx(pad.copper_layers.front());
                }
                loaded.pads.push_back({
                    static_cast<float>(px),
                    static_cast<float>(py),
                    static_cast<float>(std::max(0.15, pad.size_um.x * 0.001)),
                    static_cast<float>(std::max(0.15, pad.size_um.y * 0.001)),
                    static_cast<float>(pad.rotation_deg),
                    static_cast<float>(std::max(0.0, pad.drill_um * 0.001)),
                    static_cast<float>(pad.roundrect_rratio.value_or(0.25)),
                    lyr,
                    th,
                    parse_pad_shape(pad.pad_shape),
                    fp.reference,
                });
                grow_bounds(px, py);
            }
        }
        loaded.component_count = loaded.parts.size();
        loaded.pad_count = loaded.pads.size();

        std::size_t named_nets = 0;
        for (const auto& net : pcb.nets) {
            if (!net.name.empty()) ++named_nets;
        }
        loaded.net_count = named_nets;

        if (!has_bounds) {
            loaded.min_x_mm = 0.0;
            loaded.max_x_mm = 100.0;
            loaded.min_y_mm = 0.0;
            loaded.max_y_mm = 80.0;
        }
        if (loaded.outline_polygons_mm.empty()) {
            const float x0 = static_cast<float>(loaded.min_x_mm);
            const float y0 = static_cast<float>(loaded.min_y_mm);
            const float x1 = static_cast<float>(loaded.max_x_mm);
            const float y1 = static_cast<float>(loaded.max_y_mm);
            loaded.outline_polygons_mm.push_back({{x0, y0}, {x1, y0}, {x1, y1}, {x0, y1}});
            if (loaded.outline_edges_mm.empty()) {
                loaded.outline_edges_mm = {{x0, y0, x1, y0}, {x1, y0, x1, y1}, {x1, y1, x0, y1}, {x0, y1, x0, y0}};
            }
        }

        loaded.loaded = true;
        out = std::move(loaded);
        return true;
    } catch (const std::exception& ex) {
        out = GuiQuickBoardScene{};
        error = std::string("Cannot load KiCad board: ") + ex.what();
        return false;
    }
}

bool gui_load_quick_board_file(const std::string& path, GuiQuickBoardScene& out, std::string& error) {
    out = GuiQuickBoardScene{};
    error.clear();
    if (path.empty()) {
        error = "Board file path is empty.";
        return false;
    }
    try {
        const auto p = gui_path(path);
        std::ifstream in(p, std::ios::binary);
        if (!in) {
            error = "Cannot open board file '" + path + "'.";
            return false;
        }
        std::ostringstream ss;
        ss << in.rdbuf();
        if (!gui_load_quick_board_text(ss.str(), gui_path_text(p.filename()), out, error)) {
            return false;
        }
        out.file_path = path;
        return true;
    } catch (const std::exception& ex) {
        out = GuiQuickBoardScene{};
        error = std::string("Cannot read board file: ") + ex.what();
        return false;
    }
}

std::string gui_default_routed_pcb_path(const std::string& pcb_in_path) {
    if (pcb_in_path.empty()) return {};
    auto p = gui_path(pcb_in_path);
    return gui_path_text(p.replace_extension(".routed.kicad_pcb"));
}

bool gui_quick_open_board(const std::string& path,
                          GuiOptionState& opt_state,
                          GuiQuickBoardScene& scene,
                          GuiLayerFilter& filter,
                          GuiQuickBoardSync& sync) {
    GuiQuickBoardScene loaded;
    std::string err;
    if (!gui_load_quick_board_file(path, loaded, err)) {
        scene = GuiQuickBoardScene{};
        sync.synced_pcb_in = path;
        sync.auto_pcb_out.clear();
        sync.load_failed = true;
        sync.load_error = err;
        opt_state.set_string("pcb_in", path);
        opt_state.set_string("pcb_out", "");
        return false;
    }

    const bool board_changed = (path != sync.synced_pcb_in);
    const std::string new_default_out = gui_default_routed_pcb_path(path);
    const std::string cur_out = opt_state.value("pcb_out").str_val;

    // When opening a different board via Open / Open Another, always reset --pcb-out to
    // the new board's default output path so routing never overwrites a previous board's output.
    if (board_changed || cur_out.empty()) {
        opt_state.set_string("pcb_out", new_default_out);
    }
    opt_state.set_string("pcb_in", path);

    scene = std::move(loaded);
    filter.reset_for_scene(scene);
    sync.synced_pcb_in = path;
    sync.auto_pcb_out = new_default_out;
    sync.load_failed = false;
    sync.load_error.clear();
    return true;
}

bool gui_quick_sync_from_options(GuiOptionState& opt_state,
                                 GuiQuickBoardScene& scene,
                                 GuiLayerFilter& filter,
                                 GuiQuickBoardSync& sync,
                                 bool* changed) {
    if (changed) *changed = false;
    const std::string opt_pcb_in = opt_state.value("pcb_in").str_val;

    if (opt_pcb_in.empty()) {
        const bool was_nonempty = scene.loaded || !sync.synced_pcb_in.empty() || sync.load_failed;
        scene = GuiQuickBoardScene{};
        sync.synced_pcb_in.clear();
        sync.auto_pcb_out.clear();
        sync.load_failed = false;
        sync.load_error.clear();
        if (changed) *changed = was_nonempty;
        return true;
    }

    if (opt_pcb_in == sync.synced_pcb_in && (scene.loaded || sync.load_failed)) {
        return !sync.load_failed;
    }

    const std::string prev_auto_out = sync.auto_pcb_out;
    const std::string prev_default_out = gui_default_routed_pcb_path(sync.synced_pcb_in);
    const std::string new_default_out = gui_default_routed_pcb_path(opt_pcb_in);
    const std::string cur_out = opt_state.value("pcb_out").str_val;

    // Replace stale default output belonging to the old board; preserve an explicit user output
    // if the user set a distinct custom --pcb-out alongside the new --pcb-in.
    if (cur_out.empty() || cur_out == prev_auto_out || (!prev_default_out.empty() && cur_out == prev_default_out)) {
        opt_state.set_string("pcb_out", new_default_out);
    }

    GuiQuickBoardScene loaded;
    std::string err;
    if (!gui_load_quick_board_file(opt_pcb_in, loaded, err)) {
        scene = GuiQuickBoardScene{};
        sync.synced_pcb_in = opt_pcb_in;
        sync.auto_pcb_out = new_default_out;
        sync.load_failed = true;
        sync.load_error = err;
        if (changed) *changed = true;
        return false;
    }

    scene = std::move(loaded);
    filter.reset_for_scene(scene);
    sync.synced_pcb_in = opt_pcb_in;
    sync.auto_pcb_out = new_default_out;
    sync.load_failed = false;
    sync.load_error.clear();
    if (changed) *changed = true;
    return true;
}

bool gui_quick_build_route_args(const GuiOptionState& opt_state,
                                const GuiQuickBoardScene& scene,
                                const GuiQuickBoardSync& sync,
                                std::vector<std::string>& out_args,
                                std::string& error) {
    out_args.clear();
    error.clear();
    if (sync.load_failed) {
        error = sync.load_error.empty() ? "Selected board failed to load." : sync.load_error;
        return false;
    }
    if (!scene.loaded || scene.file_path.empty()) {
        error = "Open a valid KiCad board before routing.";
        return false;
    }
    const std::string& pcb_in = opt_state.value("pcb_in").str_val;
    if (pcb_in != scene.file_path) {
        error = "Displayed board and --pcb-in option are out of sync.";
        return false;
    }
    std::string pcb_out = opt_state.value("pcb_out").str_val;
    if (pcb_out.empty()) {
        pcb_out = gui_default_routed_pcb_path(pcb_in);
    }
    std::error_code ec;
    const auto input = gui_path(pcb_in);
    const auto output = gui_path(pcb_out);
    if (!fs::is_regular_file(input, ec)) {
        error = "Cannot find the displayed board. Open the board again.";
        return false;
    }
    if (pcb_out == pcb_in || fs::equivalent(input, output, ec)) {
        error = "Output path (--pcb-out) must differ from input board (--pcb-in).";
        return false;
    }
    if (fs::is_directory(output, ec)) {
        error = "Select an output board file, not a directory.";
        return false;
    }
    out_args = {"--pcb-in", pcb_in, "--pcb-out", pcb_out, "--autoroute", "--progress"};
    return true;
}

bool gui_quick_build_webgl_args(const GuiOptionState& opt_state,
                                const GuiQuickBoardScene& scene,
                                const GuiQuickBoardSync& sync,
                                std::vector<std::string>& out_args,
                                std::string& error) {
    out_args.clear();
    error.clear();
    if (sync.load_failed) {
        error = sync.load_error.empty() ? "Selected board failed to load." : sync.load_error;
        return false;
    }
    if (!scene.loaded || scene.file_path.empty()) {
        error = "Open a valid KiCad board before opening the WebGL 3D viewer.";
        return false;
    }
    const std::string& pcb_in = opt_state.value("pcb_in").str_val;
    if (pcb_in != scene.file_path) {
        error = "Displayed board and --pcb-in option are out of sync.";
        return false;
    }
    out_args = {"--live-board", scene.file_path};
    return true;
}

void GuiCamera2D::fit(const GuiQuickBoardScene& scene, float view_w, float view_h, float margin_frac) {
    center_x_mm = static_cast<float>(scene.center_x_mm());
    center_y_mm = static_cast<float>(scene.center_y_mm());
    const float bw = std::max(1.0f, static_cast<float>(scene.width_mm()));
    const float bh = std::max(1.0f, static_cast<float>(scene.height_mm()));
    const float usable_w = std::max(32.0f, view_w * (1.0f - 2.0f * margin_frac));
    const float usable_h = std::max(32.0f, view_h * (1.0f - 2.0f * margin_frac));
    px_per_mm = std::clamp(std::min(usable_w / bw, usable_h / bh), 0.25f, 400.0f);
}

GuiVec2 GuiCamera2D::world_to_screen(float wx_mm, float wy_mm, float origin_x, float origin_y,
                                     float view_w, float view_h) const {
    return {
        origin_x + view_w * 0.5f + (wx_mm - center_x_mm) * px_per_mm,
        origin_y + view_h * 0.5f + (wy_mm - center_y_mm) * px_per_mm,
    };
}

GuiVec2 GuiCamera2D::screen_to_world(float sx, float sy, float origin_x, float origin_y,
                                     float view_w, float view_h) const {
    const float scale = std::max(0.01f, px_per_mm);
    return {
        center_x_mm + (sx - (origin_x + view_w * 0.5f)) / scale,
        center_y_mm + (sy - (origin_y + view_h * 0.5f)) / scale,
    };
}

void GuiCamera2D::pan_pixels(float dx_px, float dy_px) {
    const float scale = std::max(0.01f, px_per_mm);
    center_x_mm -= dx_px / scale;
    center_y_mm -= dy_px / scale;
}

void GuiCamera2D::zoom_at_screen(float factor, float sx, float sy, float origin_x, float origin_y,
                                 float view_w, float view_h) {
    if (!std::isfinite(factor) || factor <= 0.0f) return;
    const GuiVec2 before = screen_to_world(sx, sy, origin_x, origin_y, view_w, view_h);
    px_per_mm = std::clamp(px_per_mm * factor, 0.25f, 400.0f);
    const GuiVec2 after = screen_to_world(sx, sy, origin_x, origin_y, view_w, view_h);
    center_x_mm += (before.x - after.x);
    center_y_mm += (before.y - after.y);
}

void GuiCamera3D::fit(const GuiQuickBoardScene& scene, GuiCamera3DPreset preset,
                      float view_w, float view_h, float margin_frac) {
    target_x_mm = static_cast<float>(scene.center_x_mm());
    target_y_mm = static_cast<float>(scene.center_y_mm());
    target_z_mm = 0.0f;
    switch (preset) {
        case GuiCamera3DPreset::Iso:
            yaw_deg = -32.0f;
            pitch_deg = 42.0f;
            break;
        case GuiCamera3DPreset::Top:
            yaw_deg = 0.0f;
            pitch_deg = 88.5f;
            break;
        case GuiCamera3DPreset::Bottom:
            yaw_deg = 0.0f;
            pitch_deg = -88.5f;
            break;
    }

    const float safe_w = std::max(32.0f, view_w);
    const float safe_h = std::max(32.0f, view_h);
    const float keep = std::clamp(1.0f - 2.0f * margin_frac, 0.2f, 0.98f);
    const float half_usable_w = safe_w * 0.5f * keep;
    const float half_usable_h = safe_h * 0.5f * keep;
    const float tan_half_fov = std::tan(fov_deg * 0.5f * kDegToRadF);
    const float focal = (safe_h * 0.5f) / std::max(1e-4f, tan_half_fov);

    const float hx = std::max(0.5f, static_cast<float>(scene.width_mm() * 0.5));
    const float hy = std::max(0.5f, static_cast<float>(scene.height_mm() * 0.5));
    float z_min = -static_cast<float>(scene.board_thickness_mm * 0.5);
    float z_max = static_cast<float>(scene.board_thickness_mm * 0.5);
    for (const auto& part : scene.parts) {
        if (part.on_back) z_min = std::min(z_min, -static_cast<float>(scene.board_thickness_mm * 0.5) - part.height_mm);
        else z_max = std::max(z_max, static_cast<float>(scene.board_thickness_mm * 0.5) + part.height_mm);
    }

    distance_mm = 100.0f;
    Vec3f right{}, up{}, forward{}, eye{};
    compute_camera_basis(*this, right, up, forward, eye);

    float req_dist = 12.0f;
    for (int ix = 0; ix < 2; ++ix) {
        const float px = ix == 0 ? -hx : hx;
        for (int iy = 0; iy < 2; ++iy) {
            const float py = iy == 0 ? -hy : hy;
            for (int iz = 0; iz < 2; ++iz) {
                const float pz = iz == 0 ? z_min : z_max;
                const Vec3f c{px, py, pz};
                const float rx = std::fabs(v3_dot(c, right));
                const float ry = std::fabs(v3_dot(c, up));
                const float rz = v3_dot(c, forward);
                const float dx = rx * (focal / half_usable_w) - rz;
                const float dy = ry * (focal / half_usable_h) - rz;
                const float dz = 2.0f - rz;
                req_dist = std::max({req_dist, dx, dy, dz});
            }
        }
    }
    distance_mm = std::clamp(req_dist, 12.0f, 5000.0f);
}

void GuiCamera3D::orbit_pixels(float dx_px, float dy_px) {
    yaw_deg += dx_px * 0.45f;
    while (yaw_deg > 180.0f) yaw_deg -= 360.0f;
    while (yaw_deg < -180.0f) yaw_deg += 360.0f;
    pitch_deg = std::clamp(pitch_deg + dy_px * 0.45f, -89.0f, 89.0f);
}

void GuiCamera3D::pan_pixels(float dx_px, float dy_px, float view_h) {
    const float safe_h = std::max(1.0f, view_h);
    const float mm_per_px = (2.0f * distance_mm * std::tan(fov_deg * 0.5f * kDegToRadF)) / safe_h;
    Vec3f right{}, up{}, forward{}, eye{};
    compute_camera_basis(*this, right, up, forward, eye);
    const float move_x = (-dx_px * right.x + dy_px * up.x) * mm_per_px;
    const float move_y = (-dx_px * right.y + dy_px * up.y) * mm_per_px;
    target_x_mm += move_x;
    target_y_mm -= move_y;
}

void GuiCamera3D::zoom_factor(float factor) {
    if (!std::isfinite(factor) || factor <= 0.0f) return;
    distance_mm = std::clamp(distance_mm / factor, 5.0f, 5000.0f);
}

GuiProjected3D GuiCamera3D::project(float wx_mm, float wy_mm, float wz_mm,
                                    float origin_x, float origin_y, float view_w, float view_h) const {
    Vec3f right{}, up{}, forward{}, eye{};
    compute_camera_basis(*this, right, up, forward, eye);
    const Vec3f cp = world_to_cam_space(*this, right, up, forward, eye, wx_mm, wy_mm, wz_mm);
    return project_cam_space(cp, fov_deg, origin_x, origin_y, view_w, view_h);
}

std::vector<GuiQuick3DDrawItem> gui_build_3d_scene_items(
    const GuiQuickBoardScene& scene,
    const GuiLayerFilter& filter,
    const GuiCamera3D& cam,
    float origin_x, float origin_y,
    float view_w, float view_h) {
    std::vector<GuiQuick3DDrawItem> items;
    if (!scene.loaded || view_w <= 1.0f || view_h <= 1.0f) return items;

    Vec3f right{}, up{}, forward{}, eye{};
    compute_camera_basis(cam, right, up, forward, eye);
    auto to_cam = [&](float wx, float wy, float wz) -> Vec3f {
        return world_to_cam_space(cam, right, up, forward, eye, wx, wy, wz);
    };

    const bool viewing_top = (cam.pitch_deg >= 0.0f);
    const float half_t = static_cast<float>(scene.board_thickness_mm * 0.5);
    const Vec3f light_dir = v3_norm({0.45f, 0.35f, 0.82f});

    const int kBucketBackParts = viewing_top ? 10 : 70;
    const int kBucketFrontParts = viewing_top ? 70 : 10;
    const int kBucketBotFace = viewing_top ? 30 : 40;
    const int kBucketTopFace = viewing_top ? 40 : 30;
    const int kBucketSideEdges = 35;
    const int kBucketTopCu = viewing_top ? 60 : 20;
    const int kBucketBotCu = viewing_top ? 20 : 60;
    const int kBucketInnerCu = 50;

    // 1. Extruded PCB substrate slab with near-plane polygon clipping
    for (const auto& poly : scene.outline_polygons_mm) {
        if (poly.size() < 3) continue;
        std::vector<Vec3f> top_cam, bot_cam;
        top_cam.reserve(poly.size());
        bot_cam.reserve(poly.size());
        for (const auto& v : poly) {
            top_cam.push_back(to_cam(v.x, v.y, half_t));
            bot_cam.push_back(to_cam(v.x, v.y, -half_t));
        }

        std::vector<GuiVec2> screen_poly;
        float avg_depth = 0.0f;
        if (project_clipped_poly(top_cam, cam.fov_deg, origin_x, origin_y, view_w, view_h, screen_poly, avg_depth)) {
            GuiQuick3DDrawItem top_face;
            top_face.kind = GuiQuick3DDrawItem::Kind::Poly;
            top_face.bucket = kBucketTopFace;
            top_face.depth = avg_depth;
            top_face.fill = {26, 94, 56, 250};
            top_face.stroke = {72, 168, 110, 210};
            top_face.stroke_w = 1.2f;
            top_face.poly = screen_poly;
            items.push_back(std::move(top_face));
        }

        if (project_clipped_poly(bot_cam, cam.fov_deg, origin_x, origin_y, view_w, view_h, screen_poly, avg_depth)) {
            GuiQuick3DDrawItem bot_face;
            bot_face.kind = GuiQuick3DDrawItem::Kind::Poly;
            bot_face.bucket = kBucketBotFace;
            bot_face.depth = avg_depth;
            bot_face.fill = {18, 66, 40, 245};
            bot_face.stroke = {52, 128, 84, 190};
            bot_face.stroke_w = 1.0f;
            bot_face.poly = screen_poly;
            items.push_back(std::move(bot_face));
        }

        for (std::size_t i = 0; i < poly.size(); ++i) {
            const std::size_t j = (i + 1) % poly.size();
            const std::vector<Vec3f> side_cam = {top_cam[i], top_cam[j], bot_cam[j], bot_cam[i]};
            if (!project_clipped_poly(side_cam, cam.fov_deg, origin_x, origin_y, view_w, view_h, screen_poly, avg_depth)) {
                continue;
            }
            const Vec3f edge_dir = v3_norm({poly[j].x - poly[i].x, -(poly[j].y - poly[i].y), 0.0f});
            const Vec3f normal = v3_norm({edge_dir.y, -edge_dir.x, 0.0f});
            const float lit = 0.55f + 0.45f * std::fabs(v3_dot(normal, light_dir));
            GuiQuick3DDrawItem side;
            side.kind = GuiQuick3DDrawItem::Kind::Poly;
            side.bucket = kBucketSideEdges;
            side.depth = avg_depth;
            side.fill = shade_color({118, 138, 96, 255}, lit);
            side.stroke = shade_color({82, 102, 70, 220}, lit);
            side.stroke_w = 0.8f;
            side.poly = screen_poly;
            items.push_back(std::move(side));
        }
    }

    auto layer_z = [&](int layer_idx) -> float {
        if (layer_idx >= 0 && static_cast<std::size_t>(layer_idx) < scene.copper_layer_z_mm.size()) {
            float z = static_cast<float>(scene.copper_layer_z_mm[static_cast<std::size_t>(layer_idx)]);
            if (layer_idx == 0) z += 0.04f;
            else if (static_cast<std::size_t>(layer_idx) + 1 == scene.copper_layers.size()) z -= 0.04f;
            return z;
        }
        return half_t + 0.04f;
    };
    auto layer_bucket = [&](int layer_idx) -> int {
        if (layer_idx <= 0) return kBucketTopCu;
        if (static_cast<std::size_t>(layer_idx) + 1 >= scene.copper_layers.size()) return kBucketBotCu;
        return kBucketInnerCu;
    };

    // 2. Copper tracks (near-plane clipped segments)
    for (const auto& tr : scene.tracks) {
        if (!filter.is_copper_visible(tr.layer_idx)) continue;
        const float z = layer_z(tr.layer_idx);
        Vec3f c1 = to_cam(tr.x1, tr.y1, z);
        Vec3f c2 = to_cam(tr.x2, tr.y2, z);
        if (!clip_segment_near(c1, c2)) continue;
        const auto p1 = project_cam_space(c1, cam.fov_deg, origin_x, origin_y, view_w, view_h);
        const auto p2 = project_cam_space(c2, cam.fov_deg, origin_x, origin_y, view_w, view_h);
        if (!p1.visible || !p2.visible) continue;
        const std::string_view lname = (tr.layer_idx >= 0 &&
            static_cast<std::size_t>(tr.layer_idx) < scene.copper_layers.size())
            ? std::string_view(scene.copper_layers[static_cast<std::size_t>(tr.layer_idx)])
            : std::string_view("F.Cu");
        GuiLayerColor col = gui_copper_layer_color(lname, tr.layer_idx);
        const int bkt = layer_bucket(tr.layer_idx);
        if (bkt == kBucketInnerCu) col.a = 150;

        GuiQuick3DDrawItem ln;
        ln.kind = GuiQuick3DDrawItem::Kind::Line;
        ln.bucket = bkt;
        ln.depth = 0.5f * (p1.depth + p2.depth);
        ln.a = {p1.sx, p1.sy};
        ln.b = {p2.sx, p2.sy};
        ln.stroke_w = std::clamp(tr.width_mm * 0.5f * (p1.scale_px_per_mm + p2.scale_px_per_mm), 1.0f, 12.0f);
        ln.stroke = col;
        items.push_back(std::move(ln));
    }

    // 3. Pads (true rotated pad shape polygons + drill holes)
    if (filter.show_pads) {
        for (const auto& pad : scene.pads) {
            if (!pad.thru_hole && !filter.is_copper_visible(pad.layer_idx)) continue;
            const float z = pad.thru_hole ? (viewing_top ? half_t + 0.06f : -half_t - 0.06f) : layer_z(pad.layer_idx);
            const std::vector<GuiVec2> outline = gui_pad_outline_world_mm(pad);
            std::vector<Vec3f> cam_poly;
            cam_poly.reserve(outline.size());
            for (const auto& pt : outline) {
                cam_poly.push_back(to_cam(pt.x, pt.y, z));
            }
            std::vector<GuiVec2> screen_poly;
            float avg_depth = 0.0f;
            if (!project_clipped_poly(cam_poly, cam.fov_deg, origin_x, origin_y, view_w, view_h, screen_poly, avg_depth)) {
                continue;
            }
            const int bkt = pad.thru_hole ? (viewing_top ? kBucketTopCu : kBucketBotCu) : layer_bucket(pad.layer_idx);
            GuiQuick3DDrawItem poly_item;
            poly_item.kind = GuiQuick3DDrawItem::Kind::Poly;
            poly_item.bucket = bkt;
            poly_item.depth = avg_depth - 0.05f;
            poly_item.fill = pad.thru_hole ? GuiLayerColor{218, 178, 86, 245} : GuiLayerColor{226, 186, 98, 235};
            poly_item.stroke = {120, 92, 42, 220};
            poly_item.stroke_w = 0.7f;
            poly_item.poly = std::move(screen_poly);
            items.push_back(std::move(poly_item));

            if (pad.drill_mm > 0.05f) {
                const auto ctr = project_cam_space(to_cam(pad.x, pad.y, z), cam.fov_deg, origin_x, origin_y, view_w, view_h);
                if (ctr.visible) {
                    GuiQuick3DDrawItem hole;
                    hole.kind = GuiQuick3DDrawItem::Kind::Circle;
                    hole.bucket = bkt;
                    hole.depth = ctr.depth - 0.07f;
                    hole.a = {ctr.sx, ctr.sy};
                    hole.radius_px = std::clamp(0.5f * pad.drill_mm * ctr.scale_px_per_mm, 0.9f, 10.0f);
                    hole.fill = {18, 22, 28, 250};
                    hole.stroke = {0, 0, 0, 0};
                    items.push_back(std::move(hole));
                }
            }
        }
    }

    // 4. Vias (plated barrel + annular ring + drill hole)
    if (filter.show_vias) {
        for (const auto& via : scene.vias) {
            const float z_top = layer_z(via.start_layer_idx);
            const float z_bot = layer_z(via.end_layer_idx);
            Vec3f ct = to_cam(via.x, via.y, z_top);
            Vec3f cb = to_cam(via.x, via.y, z_bot);
            if (clip_segment_near(ct, cb)) {
                const auto pt = project_cam_space(ct, cam.fov_deg, origin_x, origin_y, view_w, view_h);
                const auto pb = project_cam_space(cb, cam.fov_deg, origin_x, origin_y, view_w, view_h);
                if (pt.visible && pb.visible) {
                    GuiQuick3DDrawItem barrel;
                    barrel.kind = GuiQuick3DDrawItem::Kind::Line;
                    barrel.bucket = kBucketSideEdges;
                    barrel.depth = 0.5f * (pt.depth + pb.depth);
                    barrel.a = {pt.sx, pt.sy};
                    barrel.b = {pb.sx, pb.sy};
                    barrel.stroke_w = std::clamp(via.size_mm * 0.5f * (pt.scale_px_per_mm + pb.scale_px_per_mm), 1.2f, 8.0f);
                    barrel.stroke = {205, 172, 92, 220};
                    items.push_back(std::move(barrel));
                }
            }

            const float z_cap = viewing_top ? z_top : z_bot;
            const auto cap = project_cam_space(to_cam(via.x, via.y, z_cap), cam.fov_deg, origin_x, origin_y, view_w, view_h);
            if (cap.visible) {
                const int bkt = viewing_top ? kBucketTopCu : kBucketBotCu;
                GuiQuick3DDrawItem ring;
                ring.kind = GuiQuick3DDrawItem::Kind::Circle;
                ring.bucket = bkt;
                ring.depth = cap.depth - 0.06f;
                ring.a = {cap.sx, cap.sy};
                ring.radius_px = std::clamp(0.5f * via.size_mm * cap.scale_px_per_mm, 1.5f, 10.0f);
                ring.fill = {222, 188, 102, 248};
                ring.stroke = {32, 36, 44, 240};
                ring.stroke_w = 1.0f;
                items.push_back(std::move(ring));
            }
        }
    }

    // 5. Shaded 3D component body boxes with near-plane face clipping
    if (filter.show_parts) {
        for (const auto& part : scene.parts) {
            if (part.height_mm < 0.35f) continue;
            const float z0 = part.on_back ? (-half_t - part.height_mm) : (half_t + 0.08f);
            const float z1 = part.on_back ? (-half_t - 0.08f) : (half_t + 0.08f + part.height_mm);
            const float x0 = part.min_x;
            const float x1 = part.max_x;
            const float y0 = part.min_y;
            const float y1 = part.max_y;
            if (x1 - x0 < 0.2f || y1 - y0 < 0.2f) continue;

            const Vec3f cam_corners[8] = {
                to_cam(x0, y0, z0), to_cam(x1, y0, z0), to_cam(x1, y1, z0), to_cam(x0, y1, z0),
                to_cam(x0, y0, z1), to_cam(x1, y0, z1), to_cam(x1, y1, z1), to_cam(x0, y1, z1),
            };

            const GuiLayerColor base = part_base_color(part);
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
                if (!project_clipped_poly(face_cam, cam.fov_deg, origin_x, origin_y, view_w, view_h, screen_poly, avg_depth)) {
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
                face.stroke_w = 0.8f;
                face.poly = std::move(screen_poly);
                items.push_back(std::move(face));
            }
        }
    }

    // Painter's order: ascending bucket, then descending camera depth (farther first).
    std::stable_sort(items.begin(), items.end(), [](const GuiQuick3DDrawItem& a, const GuiQuick3DDrawItem& b) {
        if (a.bucket != b.bucket) return a.bucket < b.bucket;
        return a.depth > b.depth;
    });
    return items;
}

}  // namespace kr
