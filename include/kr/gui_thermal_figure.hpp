// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#pragma once
// Headless-testable split thermal overview, synchronized hotspot inset,
// boundary-bracket table, and SVG/PNG/PDF publication figure composer
// (Plan Item 1125).

#include "kr/geometry.hpp"
#include "kr/gui_thermal_overlay.hpp"
#include "kr/kicad_pcb.hpp"
#include "kr/thermal_dc.hpp"

#include <array>
#include <cstddef>
#include <cstdint>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace kr {

enum class ThermalColormap {
    ThermalClassic = 0,  // Green -> yellow -> orange -> red (publication PCB thermal ramp)
    Inferno = 1,         // Perceptually uniform CVD-safe Inferno (CC0)
    Turbo = 2,           // Smooth high-contrast perceptual rainbow
    Viridis = 3,         // Perceptually uniform CVD-safe Viridis (CC0)
};

const char* thermal_colormap_name(ThermalColormap cm);

// Sample an sRGB 0xRRGGBB color at normalized t in [0, 1]. Deterministic across platforms.
std::uint32_t sample_thermal_colormap(ThermalColormap cm, double t_01);

enum class ThermalFigureMode {
    HotEnd = 0,       // Insulated / table-resting underside (h_bot = 0 W/m^2K)
    CoolEnd = 1,      // Free-air underside (h_bot = h_top)
    DeltaSpread = 2,  // Bracket spread: T_hot - T_cool (K / deg C)
};

const char* thermal_figure_mode_name(ThermalFigureMode mode);

struct ThermalFigureSegment {
    Vec2 a_um;
    Vec2 b_um;
    double width_um = 150.0;
    std::string layer;
    bool is_front = true;
};

struct ThermalFigurePolygon {
    std::vector<Vec2> pts_um;
    std::vector<std::vector<Vec2>> holes_um;
    std::string layer;
    bool is_front = true;
};

struct ThermalFigurePad {
    Vec2 pos_um;
    Vec2 size_um;
    double rotation_deg = 0.0;
    double drill_um = 0.0;
    bool is_circle = false;
    bool is_front = true;
    std::string ref;
};

struct ThermalFigureVia {
    Vec2 pos_um;
    double diameter_um = 600.0;
    double drill_um = 300.0;
};

struct ThermalFigureSilkText {
    Vec2 pos_um;
    std::string text;
    double height_um = 1000.0;
    double rotation_deg = 0.0;
    bool is_front = true;
};

struct ThermalFigurePart {
    std::string ref;
    std::string value;
    Vec2 pos_um;
    Box bbox_um;
    bool is_front = true;
};

struct ThermalFigureBoardGeometry {
    Box bounds_um;
    std::vector<Vec2> outline_um;
    std::vector<ThermalFigureSegment> edge_segments;
    std::vector<ThermalFigurePolygon> pours;
    std::vector<ThermalFigureSegment> tracks;
    std::vector<ThermalFigurePad> pads;
    std::vector<ThermalFigureVia> vias;
    std::vector<ThermalFigureSegment> silk_lines;
    std::vector<ThermalFigureSilkText> silk_texts;
    std::vector<ThermalFigurePart> parts;

    static ThermalFigureBoardGeometry from_kicad_pcb(const KiCadPcb& pcb);
    static ThermalFigureBoardGeometry from_thermal_board(const ThermalDcBoard& board);
};

struct ThermalCalloutProbe {
    std::string id;
    std::string label;
    std::string role;
    Vec2 anchor_um;
    double cool_temp_c = 0.0;
    double hot_temp_c = 0.0;
    std::optional<double> measured_temp_c;  // Optional user-supplied measurement; never fabricated.
    bool is_peak_hotspot = false;
    bool pinned_by_user = false;
    // Normalized center in [0,1]x[0,1] within Pane (b) when manually dragged by user.
    std::optional<Vec2> custom_badge_center_norm;

    double value_for_mode(ThermalFigureMode mode) const;
};

struct PlacedCalloutBadge {
    std::string probe_id;
    std::string text;
    Vec2 anchor_px;
    Box badge_rect_px;
    std::vector<Vec2> leader_pts_px;
    bool is_peak_hotspot = false;
};

struct ThermalBracketTableRow {
    std::string probe_id;
    std::string label;
    std::string role;
    double cool_temp_c = 0.0;
    double hot_temp_c = 0.0;
    std::optional<double> measured_temp_c;
    std::string simulated_range_text;
    std::string measured_text;
};

struct ThermalFigurePaneMap {
    Box visible_world_um;
    double width_px = 1.0;
    double height_px = 1.0;
    double scale_px_per_um = 1.0;
    bool bottom_view = false;

    Vec2 world_to_px(Vec2 world_um) const;
    Vec2 px_to_world(Vec2 px) const;
    Box world_box_to_px(Box world_box_um) const;
};

struct ThermalFigureConfig {
    std::string title = "PCB Thermal Simulation";
    ThermalColormap colormap = ThermalColormap::ThermalClassic;
    ThermalFigureMode mode = ThermalFigureMode::HotEnd;
    double heatmap_opacity = 0.68;  // Clamped to [0, 1]
    bool bottom_view = false;
    bool show_copper = true;
    bool show_silkscreen = true;
    std::optional<OverlayScale> locked_scale_c;
};

class ThermalFigureComposer {
public:
    ThermalFigureComposer() = default;

    bool load(ThermalFigureBoardGeometry geometry,
              ThermalBracketReport bracket,
              std::string title = {});

    bool ready() const { return ready_; }
    const std::string& error() const { return error_; }

    ThermalFigureConfig& config() { return config_; }
    const ThermalFigureConfig& config() const { return config_; }

    void set_colormap(ThermalColormap cm) { config_.colormap = cm; }
    void set_mode(ThermalFigureMode mode) { config_.mode = mode; }
    void set_heatmap_opacity(double opacity_01);
    void set_bottom_view(bool bottom) { config_.bottom_view = bottom; }
    void set_locked_scale(std::optional<OverlayScale> scale);

    OverlayScale active_scale() const;
    std::array<OverlayStop, 5> colorbar_stops() const;

    Box board_bounds_um() const { return geometry_.bounds_um; }
    Box roi_um() const { return roi_um_; }
    void set_roi_um(Box roi);
    void drag_roi_um(Vec2 delta_um);
    void reset_roi_to_hotspot();

    // Synchronized world <-> pixel coordinate maps for Pane (a) and Pane (b).
    // effective_roi_um fits roi_um_ to Pane (b)'s aspect ratio so Pane (a)'s
    // black zoom box frames the exact world area visible in Pane (b).
    Box effective_roi_um(double pane_b_w_px, double pane_b_h_px) const;
    ThermalFigurePaneMap pane_a_map(double pane_w_px, double pane_h_px) const;
    ThermalFigurePaneMap pane_b_map(double pane_w_px, double pane_h_px) const;
    Box roi_box_in_pane_a_px(double pane_a_w_px, double pane_a_h_px,
                             double pane_b_w_px, double pane_b_h_px) const;

    // Bilinear interpolation of the solved temperature / delta field.
    // Returns std::nullopt outside the board domain or on void/NaN cells.
    std::optional<double> sample_cool_c(Vec2 world_um) const;
    std::optional<double> sample_hot_c(Vec2 world_um) const;
    std::optional<double> sample_value(ThermalFigureMode mode, Vec2 world_um) const;

    const ThermalFigureBoardGeometry& geometry() const { return geometry_; }
    const ThermalBracketReport& bracket() const { return bracket_; }

    // Probe management and collision-avoiding badge layout.
    void auto_seed_probes(std::size_t max_probes = 5);
    const std::vector<ThermalCalloutProbe>& probes() const { return probes_; }
    std::string add_probe(Vec2 world_um, std::string label = {}, std::string role = {});
    bool remove_probe(std::string_view probe_id);
    bool set_probe_measured(std::string_view probe_id, std::optional<double> measured_c);
    bool move_probe_badge(std::string_view probe_id, Vec2 pane_b_center_px,
                          double pane_b_w_px, double pane_b_h_px);
    void reset_badge_positions();

    std::vector<PlacedCalloutBadge> layout_callouts(double pane_b_w_px, double pane_b_h_px) const;
    std::vector<ThermalBracketTableRow> table_rows() const;
    bool has_measured_values() const;
    std::string disclaimer_text() const;
    std::string caption_text() const;

    // Deterministic publication figure exporters (SVG, high-DPI PNG, vector/hybrid PDF).
    std::string export_svg(int width_px = 1600, int height_px = 1040) const;
    bool export_svg_file(const std::string& path, std::string& error,
                         int width_px = 1600, int height_px = 1040) const;
    std::vector<std::uint8_t> render_rgba(int width_px = 1600, int height_px = 1040) const;
    bool export_png(const std::string& path, std::string& error,
                    int width_px = 1600, int height_px = 1040) const;
    std::string export_pdf_bytes(int width_px = 1600, int height_px = 1040) const;
    bool export_pdf(const std::string& path, std::string& error,
                    int width_px = 1600, int height_px = 1040) const;
    bool export_by_extension(const std::string& path, std::string& error,
                             int width_px = 1600, int height_px = 1040) const;

private:
    struct PlaneField {
        int nx = 0;
        int ny = 0;
        Box domain_um;
        double dx_um = 0.0;
        double dy_um = 0.0;
        std::vector<double> values;  // ny * nx, NaN on board voids
        double min_val = 0.0;
        double max_val = 0.0;
        bool valid = false;

        std::optional<double> sample(Vec2 world_um) const;
    };

    static PlaneField build_plane_field(const ThermalDcReport& report);
    static PlaneField build_delta_field(const PlaneField& cool, const PlaneField& hot);
    const PlaneField& active_field() const;
    void render_board_pane_rgba(std::vector<std::uint8_t>& rgba, int img_w, int img_h,
                                int ox, int oy, int pw, int ph,
                                const ThermalFigurePaneMap& map,
                                bool draw_roi_box,
                                const Box* roi_px_in_pane,
                                bool draw_callouts,
                                const std::vector<PlacedCalloutBadge>* badges) const;

    bool ready_ = false;
    std::string error_;
    ThermalFigureConfig config_;
    ThermalFigureBoardGeometry geometry_;
    ThermalBracketReport bracket_;
    PlaneField cool_field_;
    PlaneField hot_field_;
    PlaneField delta_field_;
    Box roi_um_;
    std::vector<ThermalCalloutProbe> probes_;
    int next_probe_seq_ = 1;
};

}  // namespace kr
