// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#pragma once

#include <cstddef>
#include <cstdint>
#include <string>
#include <string_view>
#include <vector>

#include "kr/gui_quick_view.hpp"

namespace kr {

struct GuiTriIndex {
    std::uint32_t i0 = 0;
    std::uint32_t i1 = 0;
    std::uint32_t i2 = 0;
};

struct GuiTriangulatedPoly {
    std::vector<GuiVec2> vertices;
    std::vector<GuiTriIndex> tris;
    std::string net_name;
    float min_x = 0.0f;
    float min_y = 0.0f;
    float max_x = 0.0f;
    float max_y = 0.0f;
    double area_mm2 = 0.0;
};

// Signed 2D polygon area in mm^2 (shoelace formula).
double gui_polygon_signed_area_mm2(const std::vector<GuiVec2>& ring);

// Sum of triangle areas in mm^2 for a triangulated polygon mesh.
double gui_triangulated_area_mm2(const GuiTriangulatedPoly& mesh);

// Deterministic Z-order ear-clipping triangulator for concave, L/U-shaped, and
// KiCad fractured keyhole-bridge filled_polygon rings. Returns empty mesh on
// degenerate/zero-area inputs.
GuiTriangulatedPoly gui_triangulate_polygon(const std::vector<GuiVec2>& ring);

struct GuiLayerTrack {
    float x1 = 0.0f;
    float y1 = 0.0f;
    float x2 = 0.0f;
    float y2 = 0.0f;
    float width_mm = 0.25f;
    std::string net_name;
};

struct GuiLayerPad {
    GuiQuickPad pad;
    bool npth = false;
    bool drill_is_oval = false;
    float drill_sx_mm = 0.0f;
    float drill_sy_mm = 0.0f;
    std::string net_name;
};

struct GuiLayerVia {
    float x = 0.0f;
    float y = 0.0f;
    float size_mm = 0.6f;
    float drill_mm = 0.3f;
    std::string net_name;
};

struct GuiCopperLayerData {
    std::string name;
    int copper_order = 0;
    std::string role_subtitle;
    GuiLayerColor color{};
    bool is_plane_layer = false;

    std::vector<GuiTriangulatedPoly> filled_zones;
    std::vector<GuiLayerTrack> tracks;
    std::vector<GuiLayerPad> pads;         // Copper pads present on this layer (SMD, connect, thru_hole)
    std::vector<GuiLayerPad> drill_holes;  // Plated and non-plated drill holes cutting through this layer
    std::vector<GuiLayerVia> vias;         // Vias whose span includes this layer

    std::size_t smd_pad_count = 0;
    std::size_t track_count = 0;
    std::size_t filled_zone_count = 0;
};

// Headless per-layer board snapshot for the Multi-Layer Copper Preview Grid.
// All coordinates are in millimetres in KiCad board space (+X right, +Y down).
struct GuiLayerGridScene {
    bool loaded = false;
    std::string file_path;
    std::string file_name;

    double min_x_mm = 0.0;
    double max_x_mm = 0.0;
    double min_y_mm = 0.0;
    double max_y_mm = 0.0;

    std::vector<std::vector<GuiVec2>> outline_polygons_mm;
    std::vector<GuiEdgeLine> outline_edges_mm;
    std::vector<GuiCopperLayerData> layers;  // Exact front-to-back stackup order (F.Cu, In1.Cu, ..., B.Cu)

    double width_mm() const { return max_x_mm > min_x_mm ? (max_x_mm - min_x_mm) : 0.0; }
    double height_mm() const { return max_y_mm > min_y_mm ? (max_y_mm - min_y_mm) : 0.0; }
    double center_x_mm() const { return 0.5 * (min_x_mm + max_x_mm); }
    double center_y_mm() const { return 0.5 * (min_y_mm + max_y_mm); }
};

// High-contrast per-layer copper palette matching the multi-layer preview grid,
// with deterministic palette cycling for 10/12/16+ copper layers.
GuiLayerColor gui_layer_grid_color(std::string_view layer_name, int copper_order);

// Net classification helpers used for accurate data-driven layer role subtitles.
bool gui_is_ground_net_name(std::string_view net_name);
std::string gui_extract_power_voltage_label(std::string_view net_name, double* out_volts = nullptr);
bool gui_is_power_net_name(std::string_view net_name);

// Load a .kicad_pcb into a per-layer copper preview scene (never throws uncaught exceptions).
bool gui_load_layer_grid_text(std::string_view kicad_pcb_text,
                              const std::string& display_name,
                              GuiLayerGridScene& out,
                              std::string& error);
bool gui_load_layer_grid_file(const std::string& path,
                              GuiLayerGridScene& out,
                              std::string& error);

// Keep GuiLayerGridScene strictly synchronized with Quick Start's loaded board scene.
bool gui_layer_grid_sync_from_quick_scene(const GuiQuickBoardScene& quick_scene,
                                          GuiLayerGridScene& grid_scene,
                                          std::string& error);

enum class GuiLayerGridColumns {
    One = 1,
    Two = 2,
    Four = 4,
};

struct GuiLayerGridCamera {
    float center_x_mm = 0.0f;
    float center_y_mm = 0.0f;
    float px_per_mm = 6.0f;

    void fit(const GuiLayerGridScene& scene, float tile_w, float tile_h, float margin_frac = 0.04f);
    GuiVec2 world_to_screen(float wx_mm, float wy_mm, float origin_x, float origin_y,
                            float view_w, float view_h) const;
    GuiVec2 screen_to_world(float sx, float sy, float origin_x, float origin_y,
                            float view_w, float view_h) const;
    void pan_pixels(float dx_px, float dy_px);
    void zoom_at_screen(float factor, float sx, float sy, float origin_x, float origin_y,
                        float view_w, float view_h);
};

struct GuiLayerGridState {
    GuiLayerGridScene scene;
    GuiLayerGridCamera camera;
    GuiLayerGridColumns columns = GuiLayerGridColumns::Two;
    int solo_layer_idx = -1;
    bool needs_fit = true;
    float last_tile_w = 0.0f;
    float last_tile_h = 0.0f;

    void reset_view() {
        solo_layer_idx = -1;
        needs_fit = true;
        last_tile_w = 0.0f;
        last_tile_h = 0.0f;
    }
};

// Responsive column clamp so narrow viewports and high UI zoom keep tiles readable.
int gui_effective_grid_columns(GuiLayerGridColumns requested,
                               std::size_t layer_count,
                               float avail_w,
                               float min_tile_w);

// Compute tile canvas height preserving board aspect ratio within [min_h, max_h].
float gui_compute_tile_height(const GuiLayerGridScene& scene,
                              float tile_w,
                              float min_h,
                              float max_h);

}  // namespace kr
