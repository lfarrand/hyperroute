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
#include "kr/kicad_pcb.hpp"

namespace fs = std::filesystem;

namespace kr {

namespace {

constexpr float kPiF = 3.14159265358979323846f;
constexpr float kDegToRadF = kPiF / 180.0f;

std::string to_lower_ascii(std::string_view sv) {
    std::string out;
    out.reserve(sv.size());
    for (unsigned char ch : sv) {
        if (ch >= 'A' && ch <= 'Z') out.push_back(static_cast<char>(ch - 'A' + 'a'));
        else out.push_back(static_cast<char>(ch));
    }
    return out;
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
    // At yaw=0, pitch=89: eye sits directly above target with slight -Y offset so +Y_world maps upward on screen.
    const Vec3f view_dir = v3_norm({cp * sy, -cp * cy, sp});
    eye = {view_dir.x * cam.distance_mm, view_dir.y * cam.distance_mm, view_dir.z * cam.distance_mm};
    forward = {-view_dir.x, -view_dir.y, -view_dir.z};
    right = v3_norm({cy, sy, 0.0f});
    up = v3_norm(v3_cross(right, forward));
}

bool extract_footprint_bounds_mm(const KiCadFootprint& fp, const KiCadSExpr* fp_node,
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
    auto local_to_world = [&](double lx, double ly) {
        grow(fp_x + lx * c - ly * s, fp_y + lx * s + ly * c);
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

            if (head == "fp_line" || head == "fp_rect") {
                if (const auto* st = item.find("start"); st && st->size() >= 3) {
                    local_to_world(st->number_at(1), st->number_at(2));
                }
                if (const auto* en = item.find("end"); en && en->size() >= 3) {
                    local_to_world(en->number_at(1), en->number_at(2));
                }
            } else if (head == "fp_circle") {
                const auto* ctr = item.find("center");
                const auto* en = item.find("end");
                if (ctr && en && ctr->size() >= 3 && en->size() >= 3) {
                    const double cx = ctr->number_at(1), cy = ctr->number_at(2);
                    const double r = std::hypot(en->number_at(1) - cx, en->number_at(2) - cy);
                    local_to_world(cx - r, cy - r);
                    local_to_world(cx + r, cy + r);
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
            const double px = pad.position_um.x * 0.001;
            const double py = pad.position_um.y * 0.001;
            const double hx = std::max(0.25, pad.size_um.x * 0.0005);
            const double hy = std::max(0.25, pad.size_um.y * 0.0005);
            grow(px - hx, py - hy);
            grow(px + hx, py + hy);
        }
    }
    if (!any) {
        grow(fp_x - 0.8, fp_y - 0.8);
        grow(fp_x + 0.8, fp_y + 0.8);
    }
    return true;
}

}  // namespace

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

    KiCadPcb pcb;
    try {
        pcb = read_kicad_pcb(kicad_pcb_text, UnknownBoardToken::Preserve);
    } catch (const std::exception& ex) {
        error = std::string("Cannot parse KiCad board: ") + ex.what();
        return false;
    }

    out.file_name = display_name;
    out.copper_layers = pcb.copper_layer_names();
    if (out.copper_layers.empty()) {
        out.copper_layers = {"F.Cu", "B.Cu"};
    }
    out.layer_count = out.copper_layers.size();

    if (pcb.stackup.board_thickness_um.has_value() && *pcb.stackup.board_thickness_um > 100.0) {
        out.board_thickness_mm = *pcb.stackup.board_thickness_um * 0.001;
    } else {
        out.board_thickness_mm = 1.6;
    }

    out.copper_layer_z_mm.resize(out.copper_layers.size(), 0.0);
    const double half_t = out.board_thickness_mm * 0.5;
    if (out.copper_layers.size() == 1) {
        out.copper_layer_z_mm[0] = half_t;
    } else {
        for (std::size_t i = 0; i < out.copper_layers.size(); ++i) {
            const double frac = static_cast<double>(i) / static_cast<double>(out.copper_layers.size() - 1);
            out.copper_layer_z_mm[i] = half_t - frac * out.board_thickness_mm;
        }
    }

    std::map<std::string, int> layer_map;
    for (std::size_t i = 0; i < out.copper_layers.size(); ++i) {
        layer_map[out.copper_layers[i]] = static_cast<int>(i);
    }
    auto find_layer_idx = [&](std::string_view name) -> int {
        const auto it = layer_map.find(std::string(name));
        if (it != layer_map.end()) return it->second;
        if (name == "B.Cu" && !out.copper_layers.empty()) return static_cast<int>(out.copper_layers.size() - 1);
        return 0;
    };

    bool has_bounds = false;
    auto grow_bounds = [&](double x_mm, double y_mm) {
        if (!std::isfinite(x_mm) || !std::isfinite(y_mm)) return;
        if (!has_bounds) {
            out.min_x_mm = out.max_x_mm = x_mm;
            out.min_y_mm = out.max_y_mm = y_mm;
            has_bounds = true;
        } else {
            out.min_x_mm = std::min(out.min_x_mm, x_mm);
            out.max_x_mm = std::max(out.max_x_mm, x_mm);
            out.min_y_mm = std::min(out.min_y_mm, y_mm);
            out.max_y_mm = std::max(out.max_y_mm, y_mm);
        }
    };

    // Extract Edge.Cuts outline edges and closed substrate polygon(s).
    const detail::EdgeCuts cuts = detail::read_edge_cuts(pcb);
    out.outline_edges_mm.reserve(cuts.segments.size());
    for (const auto& seg : cuts.segments) {
        const double x1 = seg.a.x * 0.001;
        const double y1 = seg.a.y * 0.001;
        const double x2 = seg.b.x * 0.001;
        const double y2 = seg.b.y * 0.001;
        out.outline_edges_mm.push_back({static_cast<float>(x1), static_cast<float>(y1),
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
        out.outline_polygons_mm.push_back(std::move(poly));
    }

    // Tracks (straight segments + chorded arcs)
    out.tracks.reserve(pcb.segments.size() + pcb.arcs.size() * 8u);
    for (const auto& seg : pcb.segments) {
        const double x1 = seg.start_um.x * 0.001;
        const double y1 = seg.start_um.y * 0.001;
        const double x2 = seg.end_um.x * 0.001;
        const double y2 = seg.end_um.y * 0.001;
        out.tracks.push_back({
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
            out.tracks.push_back({
                static_cast<float>(x1), static_cast<float>(y1),
                static_cast<float>(x2), static_cast<float>(y2),
                static_cast<float>(std::max(0.05, ch.width_um * 0.001)),
                lyr,
            });
            grow_bounds(x1, y1);
            grow_bounds(x2, y2);
        }
    }
    out.track_count = pcb.segments.size() + pcb.arcs.size();

    // Vias
    out.vias.reserve(pcb.vias.size());
    for (const auto& via : pcb.vias) {
        const double x = via.position_um.x * 0.001;
        const double y = via.position_um.y * 0.001;
        const int s_idx = find_layer_idx(via.start_layer.empty() ? "F.Cu" : via.start_layer);
        const int e_idx = find_layer_idx(via.end_layer.empty() ? "B.Cu" : via.end_layer);
        out.vias.push_back({
            static_cast<float>(x), static_cast<float>(y),
            static_cast<float>(std::max(0.2, via.size_um * 0.001)),
            static_cast<float>(std::max(0.1, via.drill_um * 0.001)),
            std::min(s_idx, e_idx),
            std::max(s_idx, e_idx),
        });
        grow_bounds(x, y);
    }
    out.via_count = out.vias.size();

    // Footprints & pads
    out.parts.reserve(pcb.footprints.size());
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
        out.parts.push_back(std::move(part));

        for (const auto& pad : fp.pads) {
            const double px = pad.position_um.x * 0.001;
            const double py = pad.position_um.y * 0.001;
            const bool th = (pad.pad_type == "thru_hole" || pad.pad_type == "np_thru_hole");
            int lyr = fp.layer == "B.Cu" ? static_cast<int>(out.copper_layers.size() - 1) : 0;
            if (!th && !pad.copper_layers.empty()) {
                lyr = find_layer_idx(pad.copper_layers.front());
            }
            out.pads.push_back({
                static_cast<float>(px),
                static_cast<float>(py),
                static_cast<float>(std::max(0.15, pad.size_um.x * 0.001)),
                static_cast<float>(std::max(0.15, pad.size_um.y * 0.001)),
                static_cast<float>(pad.rotation_deg),
                static_cast<float>(std::max(0.0, pad.drill_um * 0.001)),
                lyr,
                th,
                pad.pad_shape == "circle" || pad.pad_shape == "oval",
                fp.reference,
            });
            grow_bounds(px, py);
        }
    }
    out.component_count = out.parts.size();
    out.pad_count = out.pads.size();

    std::size_t named_nets = 0;
    for (const auto& net : pcb.nets) {
        if (!net.name.empty()) ++named_nets;
    }
    out.net_count = named_nets;

    if (!has_bounds) {
        out.min_x_mm = 0.0;
        out.max_x_mm = 100.0;
        out.min_y_mm = 0.0;
        out.max_y_mm = 80.0;
    }
    // If Edge.Cuts had no closed loop, synthesize a clean bounding substrate polygon.
    if (out.outline_polygons_mm.empty()) {
        const float x0 = static_cast<float>(out.min_x_mm);
        const float y0 = static_cast<float>(out.min_y_mm);
        const float x1 = static_cast<float>(out.max_x_mm);
        const float y1 = static_cast<float>(out.max_y_mm);
        out.outline_polygons_mm.push_back({{x0, y0}, {x1, y0}, {x1, y1}, {x0, y1}});
        if (out.outline_edges_mm.empty()) {
            out.outline_edges_mm = {{x0, y0, x1, y0}, {x1, y0, x1, y1}, {x1, y1, x0, y1}, {x0, y1, x0, y0}};
        }
    }

    out.loaded = true;
    return true;
}

bool gui_load_quick_board_file(const std::string& path, GuiQuickBoardScene& out, std::string& error) {
    out = GuiQuickBoardScene{};
    error.clear();
    if (path.empty()) {
        error = "Board file path is empty.";
        return false;
    }
    const fs::path p(path);
    std::ifstream in(p, std::ios::binary);
    if (!in) {
        error = "Cannot open board file '" + path + "'.";
        return false;
    }
    std::ostringstream ss;
    ss << in.rdbuf();
    if (!gui_load_quick_board_text(ss.str(), p.filename().string(), out, error)) {
        return false;
    }
    out.file_path = path;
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

void GuiCamera3D::fit(const GuiQuickBoardScene& scene, GuiCamera3DPreset preset) {
    target_x_mm = static_cast<float>(scene.center_x_mm());
    target_y_mm = static_cast<float>(scene.center_y_mm());
    target_z_mm = 0.0f;
    const float diag = std::max(10.0f, static_cast<float>(std::hypot(scene.width_mm(), scene.height_mm())));
    const float half_fov = std::max(0.1f, (fov_deg * 0.5f) * kDegToRadF);
    distance_mm = std::clamp((diag * 0.62f) / std::tan(half_fov), 12.0f, 5000.0f);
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
    // Shift target in board XY plane along camera right and up vectors.
    const float move_x = (-dx_px * right.x + dy_px * up.x) * mm_per_px;
    const float move_y = (-dx_px * right.y + dy_px * up.y) * mm_per_px;
    target_x_mm += move_x;
    target_y_mm -= move_y;  // KiCad Y-down corresponds to -Y in 3D world
}

void GuiCamera3D::zoom_factor(float factor) {
    if (!std::isfinite(factor) || factor <= 0.0f) return;
    distance_mm = std::clamp(distance_mm / factor, 5.0f, 5000.0f);
}

GuiProjected3D GuiCamera3D::project(float wx_mm, float wy_mm, float wz_mm,
                                    float origin_x, float origin_y, float view_w, float view_h) const {
    Vec3f right{}, up{}, forward{}, eye{};
    compute_camera_basis(*this, right, up, forward, eye);

    const Vec3f p{wx_mm - target_x_mm, -(wy_mm - target_y_mm), wz_mm - target_z_mm};
    const Vec3f rel = v3_sub(p, eye);
    const float cam_x = v3_dot(rel, right);
    const float cam_y = v3_dot(rel, up);
    const float cam_z = v3_dot(rel, forward);

    GuiProjected3D out;
    if (cam_z <= 0.5f) {
        out.visible = false;
        return out;
    }
    const float focal = (std::max(1.0f, view_h) * 0.5f) / std::tan(fov_deg * 0.5f * kDegToRadF);
    const float scale = focal / cam_z;
    out.sx = origin_x + view_w * 0.5f + cam_x * scale;
    out.sy = origin_y + view_h * 0.5f - cam_y * scale;
    out.depth = cam_z;
    out.scale_px_per_mm = scale;
    out.visible = true;
    return out;
}

std::vector<GuiQuick3DDrawItem> gui_build_3d_scene_items(
    const GuiQuickBoardScene& scene,
    const GuiLayerFilter& filter,
    const GuiCamera3D& cam,
    float origin_x, float origin_y,
    float view_w, float view_h) {
    std::vector<GuiQuick3DDrawItem> items;
    if (!scene.loaded || view_w <= 1.0f || view_h <= 1.0f) return items;

    const bool viewing_top = (cam.pitch_deg >= 0.0f);
    const float half_t = static_cast<float>(scene.board_thickness_mm * 0.5);
    const Vec3f light_dir = v3_norm({0.45f, 0.35f, 0.82f});

    // Bucket ordering:
    //  viewing_top == true:
    //    10: back components
    //    20: bottom copper (subtle)
    //    30: board bottom face
    //    35: board side edges
    //    40: board top face
    //    50: inner copper layers
    //    60: top copper (tracks, pads, vias)
    //    70: front components (sorted back-to-front by depth)
    //  viewing_top == false (from underneath):
    //    10: front components
    //    20: top copper
    //    30: board top face
    //    35: board side edges
    //    40: board bottom face
    //    50: inner copper layers
    //    60: bottom copper (tracks, pads, vias)
    //    70: back components
    const int kBucketBackParts = viewing_top ? 10 : 70;
    const int kBucketFrontParts = viewing_top ? 70 : 10;
    const int kBucketBotFace = viewing_top ? 30 : 40;
    const int kBucketTopFace = viewing_top ? 40 : 30;
    const int kBucketSideEdges = 35;
    const int kBucketTopCu = viewing_top ? 60 : 20;
    const int kBucketBotCu = viewing_top ? 20 : 60;
    const int kBucketInnerCu = 50;

    // 1. Extruded PCB substrate slab (bottom face, side edges, top face)
    for (const auto& poly : scene.outline_polygons_mm) {
        if (poly.size() < 3) continue;
        std::vector<GuiVec2> top_pts, bot_pts;
        top_pts.reserve(poly.size());
        bot_pts.reserve(poly.size());
        float top_depth_sum = 0.0f;
        float bot_depth_sum = 0.0f;
        bool ok = true;
        for (const auto& v : poly) {
            const auto pt = cam.project(v.x, v.y, half_t, origin_x, origin_y, view_w, view_h);
            const auto pb = cam.project(v.x, v.y, -half_t, origin_x, origin_y, view_w, view_h);
            if (!pt.visible || !pb.visible) {
                ok = false;
                break;
            }
            top_pts.push_back({pt.sx, pt.sy});
            bot_pts.push_back({pb.sx, pb.sy});
            top_depth_sum += pt.depth;
            bot_depth_sum += pb.depth;
        }
        if (!ok) continue;

        GuiQuick3DDrawItem top_face;
        top_face.kind = GuiQuick3DDrawItem::Kind::Poly;
        top_face.bucket = kBucketTopFace;
        top_face.depth = top_depth_sum / static_cast<float>(poly.size());
        top_face.fill = {26, 94, 56, 250};
        top_face.stroke = {72, 168, 110, 210};
        top_face.stroke_w = 1.2f;
        top_face.poly = top_pts;
        items.push_back(std::move(top_face));

        GuiQuick3DDrawItem bot_face;
        bot_face.kind = GuiQuick3DDrawItem::Kind::Poly;
        bot_face.bucket = kBucketBotFace;
        bot_face.depth = bot_depth_sum / static_cast<float>(poly.size());
        bot_face.fill = {18, 66, 40, 245};
        bot_face.stroke = {52, 128, 84, 190};
        bot_face.stroke_w = 1.0f;
        bot_face.poly = bot_pts;
        items.push_back(std::move(bot_face));

        // Side edge quads around substrate perimeter
        for (std::size_t i = 0; i < poly.size(); ++i) {
            const std::size_t j = (i + 1) % poly.size();
            const Vec3f edge_dir = v3_norm({poly[j].x - poly[i].x, -(poly[j].y - poly[i].y), 0.0f});
            const Vec3f normal = v3_norm({edge_dir.y, -edge_dir.x, 0.0f});
            const float lit = 0.55f + 0.45f * std::fabs(v3_dot(normal, light_dir));
            GuiQuick3DDrawItem side;
            side.kind = GuiQuick3DDrawItem::Kind::Poly;
            side.bucket = kBucketSideEdges;
            const auto p0 = cam.project(poly[i].x, poly[i].y, half_t, origin_x, origin_y, view_w, view_h);
            const auto p1 = cam.project(poly[j].x, poly[j].y, half_t, origin_x, origin_y, view_w, view_h);
            const auto p2 = cam.project(poly[j].x, poly[j].y, -half_t, origin_x, origin_y, view_w, view_h);
            const auto p3 = cam.project(poly[i].x, poly[i].y, -half_t, origin_x, origin_y, view_w, view_h);
            side.depth = 0.25f * (p0.depth + p1.depth + p2.depth + p3.depth);
            side.fill = shade_color({118, 138, 96, 255}, lit);  // FR-4 edge tint
            side.stroke = shade_color({82, 102, 70, 220}, lit);
            side.stroke_w = 0.8f;
            side.poly = {{p0.sx, p0.sy}, {p1.sx, p1.sy}, {p2.sx, p2.sy}, {p3.sx, p3.sy}};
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

    // 2. Copper tracks
    for (const auto& tr : scene.tracks) {
        if (!filter.is_copper_visible(tr.layer_idx)) continue;
        const float z = layer_z(tr.layer_idx);
        const auto p1 = cam.project(tr.x1, tr.y1, z, origin_x, origin_y, view_w, view_h);
        const auto p2 = cam.project(tr.x2, tr.y2, z, origin_x, origin_y, view_w, view_h);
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

    // 3. Pads
    if (filter.show_pads) {
        for (const auto& pad : scene.pads) {
            if (!pad.thru_hole && !filter.is_copper_visible(pad.layer_idx)) continue;
            const float z = pad.thru_hole ? (viewing_top ? half_t + 0.06f : -half_t - 0.06f) : layer_z(pad.layer_idx);
            const auto p = cam.project(pad.x, pad.y, z, origin_x, origin_y, view_w, view_h);
            if (!p.visible) continue;
            const float r_px = std::clamp(0.5f * std::max(pad.sx, pad.sy) * p.scale_px_per_mm, 1.3f, 14.0f);
            GuiQuick3DDrawItem circ;
            circ.kind = GuiQuick3DDrawItem::Kind::Circle;
            circ.bucket = pad.thru_hole ? (viewing_top ? kBucketTopCu : kBucketBotCu) : layer_bucket(pad.layer_idx);
            circ.depth = p.depth - 0.05f;
            circ.a = {p.sx, p.sy};
            circ.radius_px = r_px;
            circ.fill = pad.thru_hole ? GuiLayerColor{218, 178, 86, 245} : GuiLayerColor{226, 186, 98, 235};
            circ.stroke = {120, 92, 42, 220};
            circ.stroke_w = 0.8f;
            items.push_back(std::move(circ));
        }
    }

    // 4. Vias (plated barrel + annular pad)
    if (filter.show_vias) {
        for (const auto& via : scene.vias) {
            const float z_top = layer_z(via.start_layer_idx);
            const float z_bot = layer_z(via.end_layer_idx);
            const auto pt = cam.project(via.x, via.y, z_top, origin_x, origin_y, view_w, view_h);
            const auto pb = cam.project(via.x, via.y, z_bot, origin_x, origin_y, view_w, view_h);
            if (!pt.visible || !pb.visible) continue;

            GuiQuick3DDrawItem barrel;
            barrel.kind = GuiQuick3DDrawItem::Kind::Line;
            barrel.bucket = kBucketSideEdges;
            barrel.depth = 0.5f * (pt.depth + pb.depth);
            barrel.a = {pt.sx, pt.sy};
            barrel.b = {pb.sx, pb.sy};
            barrel.stroke_w = std::clamp(via.size_mm * 0.5f * (pt.scale_px_per_mm + pb.scale_px_per_mm), 1.2f, 8.0f);
            barrel.stroke = {205, 172, 92, 220};
            items.push_back(std::move(barrel));

            const auto& cap = viewing_top ? pt : pb;
            GuiQuick3DDrawItem ring;
            ring.kind = GuiQuick3DDrawItem::Kind::Circle;
            ring.bucket = viewing_top ? kBucketTopCu : kBucketBotCu;
            ring.depth = cap.depth - 0.06f;
            ring.a = {cap.sx, cap.sy};
            ring.radius_px = std::clamp(0.5f * via.size_mm * cap.scale_px_per_mm, 1.5f, 10.0f);
            ring.fill = {222, 188, 102, 248};
            ring.stroke = {32, 36, 44, 240};
            ring.stroke_w = 1.0f;
            items.push_back(std::move(ring));
        }
    }

    // 5. Shaded 3D component body boxes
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

            const Vec3f corners[8] = {
                {x0, y0, z0}, {x1, y0, z0}, {x1, y1, z0}, {x0, y1, z0},
                {x0, y0, z1}, {x1, y0, z1}, {x1, y1, z1}, {x0, y1, z1},
            };
            GuiProjected3D proj[8];
            bool all_vis = true;
            for (int k = 0; k < 8; ++k) {
                proj[k] = cam.project(corners[k].x, corners[k].y, corners[k].z, origin_x, origin_y, view_w, view_h);
                if (!proj[k].visible) {
                    all_vis = false;
                    break;
                }
            }
            if (!all_vis) continue;

            const GuiLayerColor base = part_base_color(part);
            const int bucket = part.on_back ? kBucketBackParts : kBucketFrontParts;
            // 6 faces with outward normals in 3D world space (+X right, +Y=-KiCadY north, +Z up)
            struct FaceDef { int idx[4]; Vec3f normal; };
            static constexpr FaceDef kFaces[6] = {
                {{4, 5, 6, 7}, {0.0f, 0.0f, 1.0f}},   // top (+Z)
                {{0, 3, 2, 1}, {0.0f, 0.0f, -1.0f}},  // bottom (-Z)
                {{0, 1, 5, 4}, {0.0f, 1.0f, 0.0f}},   // north (y0)
                {{2, 3, 7, 6}, {0.0f, -1.0f, 0.0f}},  // south (y1)
                {{1, 2, 6, 5}, {1.0f, 0.0f, 0.0f}},   // east (x1)
                {{3, 0, 4, 7}, {-1.0f, 0.0f, 0.0f}},  // west (x0)
            };

            for (const auto& f : kFaces) {
                std::vector<GuiVec2> quad = {
                    {proj[f.idx[0]].sx, proj[f.idx[0]].sy},
                    {proj[f.idx[1]].sx, proj[f.idx[1]].sy},
                    {proj[f.idx[2]].sx, proj[f.idx[2]].sy},
                    {proj[f.idx[3]].sx, proj[f.idx[3]].sy},
                };
                // Back-face cull in screen space (+X right, +Y down => front-facing has positive signed area).
                if (screen_signed_area(quad) <= 0.1f) continue;

                const float ndl = std::max(0.0f, v3_dot(f.normal, light_dir));
                const float lit = 0.52f + 0.58f * ndl;
                GuiQuick3DDrawItem face;
                face.kind = GuiQuick3DDrawItem::Kind::Poly;
                face.bucket = bucket;
                face.depth = 0.25f * (proj[f.idx[0]].depth + proj[f.idx[1]].depth +
                                      proj[f.idx[2]].depth + proj[f.idx[3]].depth);
                face.fill = shade_color(base, lit);
                face.stroke = shade_color(base, lit * 0.65f);
                face.stroke_w = 0.8f;
                face.poly = std::move(quad);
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
