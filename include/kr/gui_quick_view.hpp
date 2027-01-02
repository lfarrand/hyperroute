// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#pragma once

#include <cstddef>
#include <cstdint>
#include <string>
#include <string_view>
#include <vector>

#include "kr/gui_options.hpp"

namespace kr {
struct GuiCamera;

struct KiCadPcb;
// Read-only geometry for the three preview modes. Routing still uses the original file.
bool gui_is_dsn(std::string_view path);
KiCadPcb gui_preview_board(std::string_view text, std::string_view filename = {}, std::string_view session = {});

struct GuiVec2 {
    float x = 0.0f;
    float y = 0.0f;
};

struct GuiLayerColor {
    std::uint8_t r = 200;
    std::uint8_t g = 200;
    std::uint8_t b = 200;
    std::uint8_t a = 255;
};

struct GuiEdgeLine {
    float x1 = 0.0f;
    float y1 = 0.0f;
    float x2 = 0.0f;
    float y2 = 0.0f;
};

struct GuiQuickTrack {
    float x1 = 0.0f;
    float y1 = 0.0f;
    float x2 = 0.0f;
    float y2 = 0.0f;
    float width_mm = 0.25f;
    int layer_idx = 0;
};

// Pad outline shape preserved for both 2D and 3D preview rendering.
// Note: Trapezoid and custom pad shapes use a rotated bounding-rectangle preview approximation.
enum class GuiPadShape {
    Circle = 0,
    Oval = 1,
    Rect = 2,
    RoundRect = 3,
    Trapezoid = 4,
    Polygon = 5,
};

struct GuiQuickPad {
    float x = 0.0f;
    float y = 0.0f;
    float sx = 1.0f;
    float sy = 1.0f;
    float rot_deg = 0.0f;
    float drill_mm = 0.0f;
    float roundrect_rratio = 0.25f;
    int layer_idx = 0;
    bool thru_hole = false;
    GuiPadShape shape = GuiPadShape::Rect;
    std::string ref;
    std::vector<GuiVec2> polygon_mm{};  // DSN vertices in board coordinates.
};

// Build the rotated world-space polygon outline (in mm, KiCad Y-down) for a pad.
// Circle emits a 16-gon; Oval emits a stadium/capsule along the major axis; Rect emits
// 4 corners; RoundRect emits rounded corners using roundrect_rratio; Trapezoid uses a
// rotated bounding-rectangle preview approximation.
std::vector<GuiVec2> gui_pad_outline_world_mm(const GuiQuickPad& pad);
bool gui_pad_hit_world_mm(const GuiQuickPad& pad, GuiVec2 point);

struct GuiQuickVia {
    float x = 0.0f;
    float y = 0.0f;
    float size_mm = 0.6f;
    float drill_mm = 0.3f;
    int start_layer_idx = 0;
    int end_layer_idx = 0;
};

struct GuiQuickPart {
    std::string ref;
    std::string value;
    std::string footprint;
    float min_x = 0.0f;
    float min_y = 0.0f;
    float max_x = 0.0f;
    float max_y = 0.0f;
    float cx = 0.0f;
    float cy = 0.0f;
    float height_mm = 1.5f;
    bool on_back = false;
};

// Lightweight headless snapshot of a KiCad board for the Quick Start 2D and 3D views.
// All coordinates are in millimetres in KiCad board space (+X right, +Y down).
struct GuiQuickBoardScene {
    bool loaded = false;
    std::string file_path;
    std::string file_name;
    std::string board_sha256;

    double min_x_mm = 0.0;
    double max_x_mm = 0.0;
    double min_y_mm = 0.0;
    double max_y_mm = 0.0;
    double board_thickness_mm = 1.6;

    std::vector<std::string> copper_layers;
    std::vector<std::string> copper_layer_labels;
    std::vector<double> copper_layer_z_mm;
    std::vector<std::vector<GuiVec2>> outline_polygons_mm;
    std::vector<GuiEdgeLine> outline_edges_mm;

    struct PourTriangle { int layer; GuiVec2 a, b, c; };
    std::vector<PourTriangle> pours;
    std::vector<GuiQuickTrack> tracks;
    std::vector<GuiQuickPad> pads;
    std::vector<GuiQuickVia> vias;
    std::vector<GuiQuickPart> parts;

    std::size_t layer_count = 0;
    std::size_t component_count = 0;
    std::size_t pad_count = 0;
    std::size_t track_count = 0;
    std::size_t via_count = 0;
    std::size_t net_count = 0;

    double width_mm() const { return max_x_mm > min_x_mm ? (max_x_mm - min_x_mm) : 0.0; }
    double height_mm() const { return max_y_mm > min_y_mm ? (max_y_mm - min_y_mm) : 0.0; }
    double center_x_mm() const { return 0.5 * (min_x_mm + max_x_mm); }
    double center_y_mm() const { return 0.5 * (min_y_mm + max_y_mm); }
};

bool gui_load_quick_board_file(const std::string& path, GuiQuickBoardScene& out, std::string& error);
bool gui_load_quick_board_text(std::string_view kicad_pcb_text, const std::string& display_name,
                               GuiQuickBoardScene& out, std::string& error);

GuiLayerColor gui_copper_layer_color(std::string_view layer_name, int copper_order);

struct GuiLayerFilter {
    std::vector<bool> copper_visible;
    bool show_pads = true;
    bool show_vias = true;
    bool show_pours = true;
    bool show_parts = true;
    bool show_refs = true;

    void reset_for_scene(const GuiQuickBoardScene& scene);
    bool is_copper_visible(int layer_idx) const;
};

// Synchronizes Quick Start preview state with GuiOptionState (--pcb-in and --pcb-out)
// across Open Another, All Options edits, presets, CLI import, and Reset.
struct GuiQuickBoardSync {
    std::string synced_pcb_in;
    std::string auto_pcb_out;
    bool load_failed = false;
    std::string load_error;
};

bool gui_preview_session(GuiQuickBoardScene& scene, const std::string& session, std::string& error);

std::string gui_default_routed_pcb_path(const std::string& pcb_in_path);

// Open a KiCad board directly from Quick Start (Open / Open Another / Recent Boards).
// Updates --pcb-in and resets --pcb-out to the new board's default routed path when switching boards.
bool gui_quick_open_board(const std::string& path,
                          GuiOptionState& opt_state,
                          GuiQuickBoardScene& scene,
                          GuiLayerFilter& filter,
                          GuiQuickBoardSync& sync);

// Reconcile Quick Start preview against current GuiOptionState (--pcb-in / --pcb-out) after
// All Options edits, preset application, CLI import, or Reset. Sets `changed` when the scene updates.
bool gui_quick_sync_from_options(GuiOptionState& opt_state,
                                 GuiQuickBoardScene& scene,
                                 GuiLayerFilter& filter,
                                 GuiQuickBoardSync& sync,
                                 bool* changed = nullptr);

// Build verified CLI arguments for Quick Start "Route Board" and "Open WebGL 3D".
// Refuses when the board failed to load or when preview and options disagree.
bool gui_quick_build_route_args(const GuiOptionState& opt_state,
                                const GuiQuickBoardScene& scene,
                                const GuiQuickBoardSync& sync,
                                std::vector<std::string>& out_args,
                                std::string& error);

bool gui_quick_build_webgl_args(const GuiOptionState& opt_state,
                                const GuiQuickBoardScene& scene,
                                const GuiQuickBoardSync& sync,
                                std::vector<std::string>& out_args,
                                std::string& error);

struct GuiCamera2D {
    float center_x_mm = 0.0f;
    float center_y_mm = 0.0f;
    float px_per_mm = 6.0f;
    double theta_deg = 0;
    GuiCamera camera(float width, float height) const;

    void fit(const GuiQuickBoardScene& scene, float view_w, float view_h, float margin_frac = 0.08f);
    GuiVec2 world_to_screen(float wx_mm, float wy_mm, float origin_x, float origin_y,
                            float view_w, float view_h) const;
    GuiVec2 screen_to_world(float sx, float sy, float origin_x, float origin_y,
                            float view_w, float view_h) const;
    void pan_pixels(float dx_px, float dy_px);
    void zoom_at_screen(float factor, float sx, float sy, float origin_x, float origin_y,
                        float view_w, float view_h);
};

enum class GuiCamera3DPreset {
    Iso = 0,
    Top = 1,
    Bottom = 2,
};

struct GuiProjected3D {
    float sx = 0.0f;
    float sy = 0.0f;
    float depth = 0.0f;
    float scale_px_per_mm = 0.0f;
    bool visible = false;
};

struct GuiCamera3D {
    float target_x_mm = 0.0f;
    float target_y_mm = 0.0f;
    float target_z_mm = 0.0f;
    float yaw_deg = -35.0f;
    float pitch_deg = 42.0f;
    float distance_mm = 160.0f;
    float fov_deg = 38.0f;
    bool inspect_plane = false;  // Project every height onto the same board plane.

    // Fit camera distance to contain the full 3D board box within BOTH viewport width and height.
    void fit(const GuiQuickBoardScene& scene,
             GuiCamera3DPreset preset = GuiCamera3DPreset::Iso,
             float view_w = 640.0f,
             float view_h = 480.0f,
             float margin_frac = 0.08f);
    void orbit_pixels(float dx_px, float dy_px);
    void pan_pixels(float dx_px, float dy_px, float view_h);
    void zoom_factor(float factor);
    GuiProjected3D project(float wx_mm, float wy_mm, float wz_mm,
                           float origin_x, float origin_y, float view_w, float view_h) const;
};

struct GuiQuick3DDrawItem {
    enum class Kind { Poly = 0, Line = 1, Circle = 2 };

    Kind kind = Kind::Poly;
    int bucket = 0;         // Coarse Z-layer bucket for crisp non-fighting PCB painter order.
    float depth = 0.0f;     // Camera-space depth (larger = farther from camera).
    float stroke_w = 1.0f;
    float radius_px = 1.0f;
    GuiLayerColor fill{0, 0, 0, 0};
    GuiLayerColor stroke{0, 0, 0, 0};
    GuiVec2 a{};
    GuiVec2 b{};
    std::vector<GuiVec2> poly;
};

// Build painter-ordered 2D screen primitives for the interactive in-window 3D board view.
std::vector<GuiQuick3DDrawItem> gui_build_3d_scene_items(
    const GuiQuickBoardScene& scene,
    const GuiLayerFilter& filter,
    const GuiCamera3D& cam,
    float origin_x, float origin_y,
    float view_w, float view_h);

}  // namespace kr
