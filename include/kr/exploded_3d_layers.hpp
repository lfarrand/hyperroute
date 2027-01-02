// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2027 Lee Farrand
#pragma once

// Wave 95 Plan Item 1109:
// Animated rotating exploded 3D PCB copper-layer stackup engine,
// deterministic turntable/explode-cycle animator, software rasterizer,
// zero-dependency APNG encoder, and offline turntable exporter.

#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <string>
#include <string_view>
#include <vector>

#include "kr/gui_quick_view.hpp"

namespace kr {

struct KiCadPcb;

enum class ExplodeEasing {
    Smoothstep = 0,
    Linear = 1,
};

struct ExplodedTurntableConfig {
    double explode_factor = 0.0;         // Manual explode factor in [0.0, 1.0].
    bool turntable_playing = false;      // Smoothly rotate camera around Z.
    bool explode_cycle = false;          // Smoothly cycle 0 -> 1 -> 0 along Z.
    double rpm = 6.0;                    // Turntable speed in revolutions per minute [0.5, 60.0].
    double cycle_period_sec = 8.0;       // Full collapse -> explode -> collapse duration [1.0, 120.0].
    ExplodeEasing easing = ExplodeEasing::Smoothstep;
    bool show_layer_labels = true;       // Show crisp per-layer callout labels.
    bool reduced_motion = false;         // Snap cleanly to static non-animated pose.
    double reduced_motion_explode = 0.75;// Static explode pose when reduced_motion && explode_cycle.
    double base_yaw_deg = -35.0;         // Initial / static camera yaw in degrees.
    double base_pitch_deg = 32.0;        // Camera pitch in degrees.
    double max_layer_gap_mm = 0.0;       // <= 0 auto-scales from board size & layer count.
    int fps = 24;                        // Export frame rate [1, 60].
    int frame_count = 72;                // Export frame count [1, 360].
    int width = 640;                     // Export image width [128, 1920].
    int height = 480;                    // Export image height [128, 1080].
    int threads = 1;                     // Deterministic worker threads (1t == Nt).
    bool dark_theme = true;              // Background & badge palette.
};

struct ExplodedLayerPlane {
    int layer_index = 0;                 // 0 = top (F.Cu), N-1 = bottom (B.Cu).
    std::string canonical_name;          // e.g., "F.Cu", "In1.Cu", "B.Cu".
    std::string display_label;           // e.g., "Front Copper", "Ground", "Power", "Back Copper".
    GuiLayerColor color;
    double assembled_z_mm = 0.0;         // Physical Z at t = 0.0.
    double z_mm = 0.0;                   // Exploded Z at current t.
    std::uint8_t plane_alpha = 0;        // Translucent plane fill alpha.
    bool visible = true;
};

struct ExplodedViaBarrel {
    float x_mm = 0.0f;
    float y_mm = 0.0f;
    float size_mm = 0.6f;
    float drill_mm = 0.3f;
    int start_layer_idx = 0;             // Upper connected layer index (smaller index, higher Z).
    int end_layer_idx = 0;               // Lower connected layer index (larger index, lower Z).
    double z_top_mm = 0.0;               // Anchored exactly to layers[start_layer_idx].z_mm.
    double z_bot_mm = 0.0;               // Anchored exactly to layers[end_layer_idx].z_mm.
    bool is_thru_hole_pad = false;       // True for through-hole component pad barrels.
};

struct ExplodedLayerLabel2D {
    int layer_index = 0;
    std::string canonical_name;
    std::string display_label;
    GuiLayerColor color;
    GuiVec2 anchor_screen{};             // Projected 3D point on the layer edge.
    GuiVec2 label_screen{};              // De-overlapped badge anchor point in screen space.
    double z_mm = 0.0;
    float depth = 0.0f;
    bool visible = false;
};

struct ExplodedStackupFrame {
    double explode_t = 0.0;
    double yaw_deg = 0.0;
    double pitch_deg = 0.0;
    std::vector<ExplodedLayerPlane> layers;
    std::vector<ExplodedViaBarrel> via_barrels;
    std::vector<ExplodedLayerLabel2D> labels;
    std::vector<GuiQuick3DDrawItem> draw_items;
};

struct ExplodedTurntableState {
    ExplodedTurntableConfig config;
    double elapsed_sec = 0.0;
    double active_explode_t = 0.0;
    bool orbit_overridden = false;

    void set_explode_factor(double t);
    void set_turntable_playing(bool playing, const GuiCamera3D* current_cam = nullptr);
    void set_explode_cycle(bool enabled);
    void set_reduced_motion(bool enabled, GuiCamera3D* cam = nullptr);
    void notify_orbit_override(const GuiCamera3D& cam);
    void step(double dt_sec, GuiCamera3D& cam);
    double current_explode_t() const;
};

struct ApngFrameInput {
    int width = 0;
    int height = 0;
    std::uint16_t delay_num = 1;
    std::uint16_t delay_den = 24;
    std::vector<std::uint8_t> rgba;
};

struct ExplodedTurntableExportResult {
    bool ok = false;
    std::string error;
    std::filesystem::path apng_path;
    std::filesystem::path manifest_path;
    std::vector<std::filesystem::path> frame_png_paths;
    std::string apng_sha256;
    std::string manifest_sha256;
    std::vector<std::string> frame_sha256s;
    int frame_count = 0;
    int width = 0;
    int height = 0;
    int fps = 0;
    int layer_count = 0;
    std::size_t via_barrel_count = 0;
};

// Crisp per-layer human-readable label derived from KiCad stackup/layer metadata.
std::string exploded_layer_display_label(std::string_view canonical_name,
                                         int layer_index,
                                         int total_layers,
                                         std::string_view user_name = {},
                                         std::string_view raw_type = {},
                                         std::string_view dominant_zone_net = {});

// Derive per-layer labels directly from a parsed KiCadPcb.
std::vector<std::string> derive_exploded_layer_labels(const KiCadPcb& pcb);

// Distinct high-contrast color palette per copper layer for exploded translucent planes.
GuiLayerColor exploded_layer_color(std::string_view canonical_name,
                                   int layer_index,
                                   int total_layers,
                                   std::string_view display_label = {});

// Pure deterministic easing and frame animation functions.
double exploded_ease(double u, ExplodeEasing easing);
double exploded_angle_deg(int frame, const ExplodedTurntableConfig& cfg);
double exploded_factor_at_frame(int frame, const ExplodedTurntableConfig& cfg);

// Compute automatic inter-layer explosion gap (mm) scaled to board size and layer count.
double exploded_auto_layer_gap_mm(const GuiQuickBoardScene& scene);

// Compute strictly monotonic descending layer Z coordinates (mm) for any t in [0.0, 1.0].
std::vector<double> exploded_layer_z_positions_mm(const GuiQuickBoardScene& scene,
                                                  double explode_t,
                                                  double max_layer_gap_mm = 0.0);

// Fit a 3D camera to contain the full exploded envelope (at max_explode_t) across all yaw angles.
GuiCamera3D exploded_fit_camera(const GuiQuickBoardScene& scene,
                                double max_explode_t,
                                double yaw_deg,
                                double pitch_deg,
                                float view_w,
                                float view_h,
                                double max_layer_gap_mm = 0.0);

// Build an exploded copper-layer 3D stackup frame with translucent planes, copper geometry,
// continuous spanning via barrels, and projected per-layer callout labels.
ExplodedStackupFrame build_exploded_stackup_frame(const GuiQuickBoardScene& scene,
                                                  const GuiLayerFilter& filter,
                                                  const GuiCamera3D& cam,
                                                  double explode_t,
                                                  bool show_layer_labels,
                                                  float origin_x,
                                                  float origin_y,
                                                  float view_w,
                                                  float view_h,
                                                  double max_layer_gap_mm = 0.0);

// Deterministically rasterize an ExplodedStackupFrame to top-to-bottom 8-bit RGBA pixels.
std::vector<std::uint8_t> rasterize_exploded_frame_rgba(const ExplodedStackupFrame& frame,
                                                        int width,
                                                        int height,
                                                        bool dark_theme = true);

// Zero-dependency deterministic W3C APNG encoder (IHDR + acTL + fcTL/IDAT/fdAT + IEND).
std::vector<std::uint8_t> encode_apng_rgba(const std::vector<ApngFrameInput>& frames,
                                           std::uint32_t num_plays = 0);

// Export a deterministic rotating exploded turntable APNG + manifest JSON (and optional PNG frames).
// Byte-identical across repeated runs and 1t == Nt.
ExplodedTurntableExportResult export_exploded_turntable(const GuiQuickBoardScene& scene,
                                                        const std::filesystem::path& output_path,
                                                        const ExplodedTurntableConfig& cfg,
                                                        bool write_frame_sequence = false);

}  // namespace kr
