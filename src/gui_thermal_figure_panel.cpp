// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#include "gui_thermal_figure_panel.hpp"

#include "gui_dialogs.hpp"
#include "misc/cpp/imgui_stdlib.h"

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstdlib>

namespace kr {
namespace {

ImU32 rgb_to_imu32(std::uint32_t rgb, std::uint8_t alpha = 255u) {
    return IM_COL32((rgb >> 16) & 0xFFu, (rgb >> 8) & 0xFFu, rgb & 0xFFu, alpha);
}

bool parse_optional_double(const std::string& text, std::optional<double>& out) {
    const auto first = text.find_first_not_of(" \t\r\n");
    if (first == std::string::npos) {
        out.reset();
        return true;
    }
    char* end = nullptr;
    const double v = std::strtod(text.c_str() + first, &end);
    if (!end || end == text.c_str() + first || !std::isfinite(v)) return false;
    const std::string rest(end);
    if (rest.find_first_not_of(" \t\r\n") != std::string::npos) return false;
    out = v;
    return true;
}

}  // namespace

void GuiThermalFigurePanel::clear() {
    composer_ = {};
    board_hash_.clear();
    status_.clear();
    error_.clear();
    measured_inputs_.clear();
    roi_drag_ = RoiDragMode::None;
    dragging_badge_id_.clear();
}

bool GuiThermalFigurePanel::load_bracket(const KiCadPcb& pcb,
                                         const std::string& board_hash,
                                         ThermalBracketReport bracket,
                                         std::string title) {
    error_.clear();
    status_.clear();
    auto geom = ThermalFigureBoardGeometry::from_kicad_pcb(pcb);
    if (!composer_.load(std::move(geom), std::move(bracket), std::move(title))) {
        error_ = composer_.error();
        return false;
    }
    board_hash_ = board_hash;
    measured_inputs_.clear();
    const auto sc = composer_.active_scale();
    scale_low_c_ = static_cast<float>(sc.low);
    scale_high_c_ = static_cast<float>(sc.high);
    status_ = "Solved paired cool-end and hot-end thermal bracket.";
    return true;
}

bool GuiThermalFigurePanel::solve_from_pcb(const KiCadPcb& pcb,
                                           const std::string& board_hash,
                                           const std::string& title) {
    error_.clear();
    status_.clear();
    auto geom = ThermalFigureBoardGeometry::from_kicad_pcb(pcb);
    ThermalDcBoard model = ThermalDcBoard::from_kicad_pcb(pcb);
    if (!geom.bounds_um.empty()) model.domain_um.add(geom.bounds_um);
    if (model.heat_sources.empty() && model.pad_currents.empty()) {
        error_ = "Board has no footprint power properties or DC currents to simulate.";
        return false;
    }
    model.materials.ambient_c = ambient_c_;
    model.materials.film_coeff_w_m2k = std::max(0.5, h_top_w_m2k_);
    model.materials.film_coeff_top_w_m2k = std::max(0.5, h_top_w_m2k_);

    ThermalDcOptions opt;
    opt.cell_size_um = 500.0;
    opt.auto_coarsen = true;
    opt.max_cells_per_layer = 16384;
    opt.compute_bottlenecks = false;

    auto bracket = solve_thermal_boundary_bracket(model, opt, load_current_a_, title);
    if (!bracket.ok) {
        error_ = bracket.error;
        return false;
    }
    return load_bracket(pcb, board_hash, std::move(bracket), title);
}

void GuiThermalFigurePanel::draw_board_pane(
    ImDrawList* dl,
    ImVec2 origin,
    ImVec2 size,
    const ThermalFigurePaneMap& map,
    bool draw_roi,
    const Box* roi_px,
    bool draw_callouts,
    const std::vector<PlacedCalloutBadge>* badges) const {
    const ImVec2 pmax(origin.x + size.x, origin.y + size.y);
    dl->PushClipRect(origin, pmax, true);
    dl->AddRectFilled(origin, pmax, IM_COL32(235, 240, 244, 255));

    const auto to_im = [&](Vec2 w) {
        const Vec2 p = map.world_to_px(w);
        return ImVec2(origin.x + static_cast<float>(p.x), origin.y + static_cast<float>(p.y));
    };

    const auto& geom = composer_.geometry();
    // Board substrate
    if (geom.outline_um.size() >= 3) {
        std::vector<ImVec2> pts;
        pts.reserve(geom.outline_um.size());
        for (const auto& p : geom.outline_um) pts.push_back(to_im(p));
        dl->AddConcavePolyFilled(pts.data(), static_cast<int>(pts.size()), IM_COL32(22, 38, 30, 255));
    } else {
        const Box bb = map.world_box_to_px(geom.bounds_um);
        dl->AddRectFilled(ImVec2(origin.x + static_cast<float>(bb.x0), origin.y + static_cast<float>(bb.y0)),
                          ImVec2(origin.x + static_cast<float>(bb.x1), origin.y + static_cast<float>(bb.y1)),
                          IM_COL32(22, 38, 30, 255));
    }

    const auto& cfg = composer_.config();
    if (cfg.show_copper) {
        const bool front_prim = !cfg.bottom_view;
        for (const auto& pour : geom.pours) {
            if (pour.pts_um.size() < 3) continue;
            std::vector<ImVec2> pts;
            pts.reserve(pour.pts_um.size());
            for (const auto& p : pour.pts_um) pts.push_back(to_im(p));
            const bool prim = (pour.is_front == front_prim);
            dl->AddConcavePolyFilled(pts.data(), static_cast<int>(pts.size()),
                                     prim ? IM_COL32(47, 102, 68, 215) : IM_COL32(34, 73, 94, 115));
        }
        for (const auto& tr : geom.tracks) {
            const float w = std::max(1.2f, static_cast<float>(tr.width_um * map.scale_px_per_um));
            const bool prim = (tr.is_front == front_prim);
            dl->AddLine(to_im(tr.a_um), to_im(tr.b_um),
                        prim ? IM_COL32(69, 142, 94, 235) : IM_COL32(50, 101, 130, 140), w);
        }
        for (const auto& pad : geom.pads) {
            const ImVec2 c = to_im(pad.pos_um);
            const float pw = std::max(2.0f, static_cast<float>(pad.size_um.x * map.scale_px_per_um));
            const float ph = std::max(2.0f, static_cast<float>(pad.size_um.y * map.scale_px_per_um));
            const bool prim = (pad.is_front == front_prim);
            const ImU32 col = prim ? IM_COL32(207, 168, 74, 240) : IM_COL32(143, 138, 106, 165);
            if (pad.is_circle) {
                dl->AddCircleFilled(c, 0.5f * std::max(pw, ph), col);
            } else {
                dl->AddRectFilled(ImVec2(c.x - 0.5f * pw, c.y - 0.5f * ph),
                                  ImVec2(c.x + 0.5f * pw, c.y + 0.5f * ph), col,
                                  0.14f * std::min(pw, ph));
            }
            if (pad.drill_um > 0.0) {
                dl->AddCircleFilled(c, std::max(1.0f, static_cast<float>(0.5 * pad.drill_um * map.scale_px_per_um)),
                                    IM_COL32(14, 21, 25, 255));
            }
        }
        for (const auto& via : geom.vias) {
            const ImVec2 c = to_im(via.pos_um);
            dl->AddCircleFilled(c, std::max(1.5f, static_cast<float>(0.5 * via.diameter_um * map.scale_px_per_um)),
                                IM_COL32(198, 204, 210, 240));
            dl->AddCircleFilled(c, std::max(0.8f, static_cast<float>(0.5 * via.drill_um * map.scale_px_per_um)),
                                IM_COL32(14, 21, 25, 255));
        }
    }

    // Translucent thermal heatmap overlay sampled on a crisp interactive display grid.
    const std::uint8_t heat_alpha =
        static_cast<std::uint8_t>(std::clamp(std::lround(cfg.heatmap_opacity * 255.0), 0L, 255L));
    if (heat_alpha > 0u) {
        const OverlayScale sc = composer_.active_scale();
        const double span = sc.high - sc.low;
        const int gx = std::clamp(static_cast<int>(size.x / 6.0f), 16, 120);
        const int gy = std::clamp(static_cast<int>(size.y / 6.0f), 16, 120);
        const float cw = size.x / static_cast<float>(gx);
        const float ch = size.y / static_cast<float>(gy);
        for (int iy = 0; iy < gy; ++iy) {
            const float y0 = origin.y + static_cast<float>(iy) * ch;
            const float y1 = origin.y + static_cast<float>(iy + 1) * ch;
            for (int ix = 0; ix < gx; ++ix) {
                const float x0 = origin.x + static_cast<float>(ix) * cw;
                const float x1 = origin.x + static_cast<float>(ix + 1) * cw;
                const Vec2 wpt = map.px_to_world({(static_cast<double>(ix) + 0.5) * cw,
                                                  (static_cast<double>(iy) + 0.5) * ch});
                const auto val = composer_.sample_value(cfg.mode, wpt);
                if (!val) continue;
                const double t = span > 0.0 ? (*val - sc.low) / span : 0.5;
                dl->AddRectFilled(ImVec2(x0, y0), ImVec2(x1 + 0.5f, y1 + 0.5f),
                                  rgb_to_imu32(sample_thermal_colormap(cfg.colormap, t), heat_alpha));
            }
        }
    }

    // Board outline
    for (const auto& es : geom.edge_segments) {
        dl->AddLine(to_im(es.a_um), to_im(es.b_um), IM_COL32(31, 41, 55, 240), 1.5f);
    }

    // White silkscreen on top of heatmap
    if (cfg.show_silkscreen) {
        const bool show_front = !cfg.bottom_view;
        for (const auto& sl : geom.silk_lines) {
            if (sl.is_front != show_front) continue;
            const float w = std::clamp(static_cast<float>(sl.width_um * map.scale_px_per_um), 1.0f, 2.5f);
            dl->AddLine(to_im(sl.a_um), to_im(sl.b_um), IM_COL32(255, 255, 255, 238), w);
        }
        for (const auto& st : geom.silk_texts) {
            if (st.is_front != show_front || st.text.empty()) continue;
            const ImVec2 p = to_im(st.pos_um);
            const ImVec2 ts = ImGui::CalcTextSize(st.text.c_str());
            const ImVec2 tp(p.x - 0.5f * ts.x, p.y - 0.5f * ts.y);
            dl->AddText(ImVec2(tp.x + 1.0f, tp.y + 1.0f), IM_COL32(11, 16, 22, 200), st.text.c_str());
            dl->AddText(tp, IM_COL32(255, 255, 255, 245), st.text.c_str());
        }
    }

    // Black ROI zoom box with corner handles in Pane (a)
    if (draw_roi && roi_px) {
        const ImVec2 r0(origin.x + static_cast<float>(roi_px->x0),
                        origin.y + static_cast<float>(roi_px->y0));
        const ImVec2 r1(origin.x + static_cast<float>(roi_px->x1),
                        origin.y + static_cast<float>(roi_px->y1));
        dl->AddRect(ImVec2(r0.x - 1.5f, r0.y - 1.5f), ImVec2(r1.x + 1.5f, r1.y + 1.5f),
                    IM_COL32(255, 255, 255, 220), 0.0f, 0, 5.0f);
        dl->AddRect(r0, r1, IM_COL32(0, 0, 0, 255), 0.0f, 0, 2.8f);
        const ImVec2 corners[4] = {r0, ImVec2(r1.x, r0.y), ImVec2(r0.x, r1.y), r1};
        for (const auto& hc : corners) {
            dl->AddRectFilled(ImVec2(hc.x - 4.0f, hc.y - 4.0f), ImVec2(hc.x + 4.0f, hc.y + 4.0f),
                              IM_COL32(255, 255, 255, 255));
            dl->AddRect(ImVec2(hc.x - 4.0f, hc.y - 4.0f), ImVec2(hc.x + 4.0f, hc.y + 4.0f),
                        IM_COL32(0, 0, 0, 255), 0.0f, 0, 1.5f);
        }
    }

    // Leader-line callouts and dark rounded pill badges in Pane (b)
    if (draw_callouts && badges) {
        for (const auto& b : *badges) {
            for (std::size_t i = 0; i + 1 < b.leader_pts_px.size(); ++i) {
                const ImVec2 a(origin.x + static_cast<float>(b.leader_pts_px[i].x),
                               origin.y + static_cast<float>(b.leader_pts_px[i].y));
                const ImVec2 c(origin.x + static_cast<float>(b.leader_pts_px[i + 1].x),
                               origin.y + static_cast<float>(b.leader_pts_px[i + 1].y));
                dl->AddLine(a, c, IM_COL32(11, 15, 23, 200), 3.6f);
                dl->AddLine(a, c, IM_COL32(255, 255, 255, 250), 1.6f);
            }
            const ImVec2 ap(origin.x + static_cast<float>(b.anchor_px.x),
                            origin.y + static_cast<float>(b.anchor_px.y));
            if (b.is_peak_hotspot) {
                dl->AddCircle(ap, 10.5f, IM_COL32(11, 15, 23, 230), 24, 3.0f);
                dl->AddCircle(ap, 10.5f, IM_COL32(255, 255, 255, 255), 24, 1.6f);
                dl->AddLine(ImVec2(ap.x - 15.0f, ap.y), ImVec2(ap.x - 5.5f, ap.y), IM_COL32(255, 255, 255, 255), 1.6f);
                dl->AddLine(ImVec2(ap.x + 5.5f, ap.y), ImVec2(ap.x + 15.0f, ap.y), IM_COL32(255, 255, 255, 255), 1.6f);
                dl->AddLine(ImVec2(ap.x, ap.y - 15.0f), ImVec2(ap.x, ap.y - 5.5f), IM_COL32(255, 255, 255, 255), 1.6f);
                dl->AddLine(ImVec2(ap.x, ap.y + 5.5f), ImVec2(ap.x, ap.y + 15.0f), IM_COL32(255, 255, 255, 255), 1.6f);
                dl->AddCircleFilled(ap, 2.2f, IM_COL32(255, 255, 255, 255));
            } else {
                dl->AddCircleFilled(ap, 5.2f, IM_COL32(255, 255, 255, 255));
                dl->AddCircleFilled(ap, 3.1f, IM_COL32(17, 24, 39, 255));
            }
            const ImVec2 b0(origin.x + static_cast<float>(b.badge_rect_px.x0),
                            origin.y + static_cast<float>(b.badge_rect_px.y0));
            const ImVec2 b1(origin.x + static_cast<float>(b.badge_rect_px.x1),
                            origin.y + static_cast<float>(b.badge_rect_px.y1));
            const float rad = 0.5f * (b1.y - b0.y);
            dl->AddRectFilled(b0, b1, IM_COL32(20, 27, 38, 238), rad);
            dl->AddRect(b0, b1, IM_COL32(255, 255, 255, 245), rad, 0, 1.5f);
            const ImVec2 ts = ImGui::CalcTextSize(b.text.c_str());
            dl->AddText(ImVec2(0.5f * (b0.x + b1.x) - 0.5f * ts.x,
                               0.5f * (b0.y + b1.y) - 0.5f * ts.y),
                        IM_COL32(255, 255, 255, 255), b.text.c_str());
        }
    }

    dl->PopClipRect();
    dl->AddRect(origin, pmax, IM_COL32(51, 65, 85, 255), 0.0f, 0, 1.5f);
}

void GuiThermalFigurePanel::render(const GuiPcb& pcb,
                                   const std::string& title_hint,
                                   const GuiThemeTokens& tokens,
                                   float ui_scale) {
    (void)tokens;
    const float s = std::max(0.75f, ui_scale);

    // Clear stale solve if the user loaded a different board revision.
    if (!board_hash_.empty() && pcb.board_hash() != board_hash_) {
        clear();
    }

    // Toolbar: Solve + Scenario controls + View mode + Colormap + Opacity + Export
    const bool has_board = !pcb.board_hash().empty();
    ImGui::BeginDisabled(!has_board);
    if (ImGui::Button("Solve Thermal Bracket")) {
        solve_from_pcb(pcb.board(), pcb.board_hash(), title_hint);
    }
    ImGui::EndDisabled();
    ImGui::SameLine();
    ImGui::SetNextItemWidth(76.0f * s);
    float amb_f = static_cast<float>(ambient_c_);
    if (ImGui::DragFloat("Amb °C", &amb_f, 0.5f, -40.0f, 125.0f, "%.1f")) ambient_c_ = amb_f;
    ImGui::SameLine();
    ImGui::SetNextItemWidth(72.0f * s);
    float htop_f = static_cast<float>(h_top_w_m2k_);
    if (ImGui::DragFloat("h_top", &htop_f, 0.5f, 1.0f, 100.0f, "%.1f")) h_top_w_m2k_ = htop_f;
    ImGui::SameLine();
    ImGui::SetNextItemWidth(68.0f * s);
    float load_f = static_cast<float>(load_current_a_);
    if (ImGui::DragFloat("Load A", &load_f, 0.5f, 0.0f, 500.0f, "%.1f")) load_current_a_ = load_f;

    if (composer_.ready()) {
        ImGui::SameLine();
        if (ImGui::Button("Export SVG")) {
            std::string path;
            if (gui_pick_path_dialog(GuiDialogMode::SaveFile, "Export Thermal Figure (SVG)",
                                     "SVG Vector Figure (*.svg)", "thermal_figure.svg", path)) {
                std::string err;
                if (composer_.export_svg_file(path, err)) {
                    status_ = "Exported SVG: " + path;
                    error_.clear();
                } else {
                    error_ = err;
                }
            }
        }
        ImGui::SameLine();
        if (ImGui::Button("Export PNG")) {
            std::string path;
            if (gui_pick_path_dialog(GuiDialogMode::SaveFile, "Export Thermal Figure (PNG)",
                                     "High-DPI PNG (*.png)", "thermal_figure.png", path)) {
                std::string err;
                if (composer_.export_png(path, err)) {
                    status_ = "Exported PNG: " + path;
                    error_.clear();
                } else {
                    error_ = err;
                }
            }
        }
        ImGui::SameLine();
        if (ImGui::Button("Export PDF")) {
            std::string path;
            if (gui_pick_path_dialog(GuiDialogMode::SaveFile, "Export Thermal Figure (PDF)",
                                     "Publication PDF (*.pdf)", "thermal_figure.pdf", path)) {
                std::string err;
                if (composer_.export_pdf(path, err)) {
                    status_ = "Exported PDF: " + path;
                    error_.clear();
                } else {
                    error_ = err;
                }
            }
        }
    }

    if (!error_.empty()) {
        ImGui::TextColored(ImVec4(0.95f, 0.35f, 0.35f, 1.0f), "%s", error_.c_str());
    } else if (!status_.empty()) {
        ImGui::TextDisabled("%s", status_.c_str());
    }

    if (!composer_.ready()) {
        ImGui::Separator();
        ImGui::TextWrapped(
            has_board
                ? "Click 'Solve Thermal Bracket' to evaluate cool-end (free-air underside) vs. "
                  "hot-end (insulated underside) steady-state temperatures and open the synchronized "
                  "(a) Top view + (b) PCB view hotspot figure."
                : "Open a local .kicad_pcb board with footprint power properties to launch the "
                  "Thermal Hotspot Inspector.");
        return;
    }

    // Second toolbar row: Mode, Colormap, Opacity, Scale lock, ROI/Probe resets
    auto& cfg = composer_.config();
    static constexpr const char* kModes[] = {"Hot end", "Cool end", "Delta-T spread"};
    int mode_idx = static_cast<int>(cfg.mode);
    ImGui::SetNextItemWidth(135.0f * s);
    if (ImGui::Combo("Mode", &mode_idx, kModes, IM_ARRAYSIZE(kModes))) {
        composer_.set_mode(static_cast<ThermalFigureMode>(mode_idx));
    }
    ImGui::SameLine();
    static constexpr const char* kMaps[] = {"Thermal Classic", "Inferno", "Turbo", "Viridis"};
    int map_idx = static_cast<int>(cfg.colormap);
    ImGui::SetNextItemWidth(145.0f * s);
    if (ImGui::Combo("Colormap", &map_idx, kMaps, IM_ARRAYSIZE(kMaps))) {
        composer_.set_colormap(static_cast<ThermalColormap>(map_idx));
    }
    ImGui::SameLine();
    ImGui::SetNextItemWidth(110.0f * s);
    float op_pct = static_cast<float>(cfg.heatmap_opacity * 100.0);
    if (ImGui::SliderFloat("Opacity", &op_pct, 0.0f, 100.0f, "%.0f%%")) {
        composer_.set_heatmap_opacity(op_pct / 100.0);
    }
    ImGui::SameLine();
    if (ImGui::Checkbox("Lock scale", &lock_scale_)) {
        if (lock_scale_ && scale_low_c_ < scale_high_c_) {
            composer_.set_locked_scale(OverlayScale{scale_low_c_, scale_high_c_});
        } else {
            composer_.set_locked_scale(std::nullopt);
        }
    }
    if (lock_scale_) {
        ImGui::SameLine();
        ImGui::SetNextItemWidth(62.0f * s);
        bool sc_changed = ImGui::DragFloat("##ScaleMin", &scale_low_c_, 1.0f, -40.0f, 300.0f, "%.0f");
        ImGui::SameLine();
        ImGui::SetNextItemWidth(62.0f * s);
        sc_changed |= ImGui::DragFloat("##ScaleMax", &scale_high_c_, 1.0f, -40.0f, 300.0f, "%.0f");
        if (sc_changed && scale_low_c_ < scale_high_c_) {
            composer_.set_locked_scale(OverlayScale{scale_low_c_, scale_high_c_});
        }
    }
    ImGui::SameLine();
    if (ImGui::Button("Reset ROI")) composer_.reset_roi_to_hotspot();
    ImGui::SameLine();
    if (ImGui::Button("Auto-Seed")) composer_.auto_seed_probes(5);
    ImGui::SameLine();
    if (ImGui::Button("Reset Badges")) composer_.reset_badge_positions();

    ImGui::Separator();

    const ImVec2 avail = ImGui::GetContentRegionAvail();
    const float caption_reserve = 56.0f * s;
    const float split_h = std::max(260.0f * s, avail.y - caption_reserve);

    if (ImGui::BeginTable("##ThermalFigureSplit", 2,
                          ImGuiTableFlags_Resizable | ImGuiTableFlags_BordersInnerV,
                          ImVec2(0.0f, split_h))) {
        ImGui::TableSetupColumn("LeftOverview", ImGuiTableColumnFlags_WidthStretch, 0.47f);
        ImGui::TableSetupColumn("RightInset", ImGuiTableColumnFlags_WidthStretch, 0.53f);
        ImGui::TableNextRow();

        // Compute right-pane dimensions first so Pane (a) ROI box matches Pane (b) aspect 1:1.
        const float est_pane_b_w = std::max(200.0f, avail.x * 0.50f);
        const float est_pane_b_h = std::max(200.0f, split_h - 32.0f * s);

        // ---------------- Left Column: (a) Top view + Colorbar + Table ----------------
        ImGui::TableSetColumnIndex(0);
        ImGui::TextUnformatted("(a) Top view (drag or resize black ROI box)");
        const float left_w = std::max(160.0f, ImGui::GetContentRegionAvail().x);
        const float pane_a_h = std::max(140.0f, split_h * 0.48f);
        const ImVec2 pane_a_origin = ImGui::GetCursorScreenPos();
        ImGui::InvisibleButton("##ThermalPaneA", ImVec2(left_w, pane_a_h),
                               ImGuiButtonFlags_MouseButtonLeft);

        const auto map_a = composer_.pane_a_map(left_w, pane_a_h);
        const Box roi_a_px = composer_.roi_box_in_pane_a_px(left_w, pane_a_h, est_pane_b_w, est_pane_b_h);

        // Interactive ROI drag / corner resize handling
        const auto& io = ImGui::GetIO();
        const Vec2 local_m{io.MousePos.x - pane_a_origin.x, io.MousePos.y - pane_a_origin.y};
        if (ImGui::IsItemActivated()) {
            const double hit_r = 10.0;
            const auto near_pt = [&](double x, double y) {
                return std::hypot(local_m.x - x, local_m.y - y) <= hit_r;
            };
            roi_drag_start_um_ = composer_.roi_um();
            roi_drag_start_world_ = map_a.px_to_world(local_m);
            if (near_pt(roi_a_px.x0, roi_a_px.y0)) roi_drag_ = RoiDragMode::ResizeTL;
            else if (near_pt(roi_a_px.x1, roi_a_px.y0)) roi_drag_ = RoiDragMode::ResizeTR;
            else if (near_pt(roi_a_px.x0, roi_a_px.y1)) roi_drag_ = RoiDragMode::ResizeBL;
            else if (near_pt(roi_a_px.x1, roi_a_px.y1)) roi_drag_ = RoiDragMode::ResizeBR;
            else if (local_m.x >= roi_a_px.x0 && local_m.x <= roi_a_px.x1 &&
                     local_m.y >= roi_a_px.y0 && local_m.y <= roi_a_px.y1) {
                roi_drag_ = RoiDragMode::Move;
            } else {
                // Center ROI on clicked location
                const Vec2 c = roi_drag_start_world_;
                const double rw = roi_drag_start_um_.x1 - roi_drag_start_um_.x0;
                const double rh = roi_drag_start_um_.y1 - roi_drag_start_um_.y0;
                composer_.set_roi_um({c.x - 0.5 * rw, c.y - 0.5 * rh, c.x + 0.5 * rw, c.y + 0.5 * rh});
                roi_drag_start_um_ = composer_.roi_um();
                roi_drag_ = RoiDragMode::Move;
            }
        }
        if (ImGui::IsItemActive() && ImGui::IsMouseDragging(ImGuiMouseButton_Left) &&
            roi_drag_ != RoiDragMode::None) {
            const Vec2 cur_w = map_a.px_to_world(local_m);
            Box next = roi_drag_start_um_;
            if (roi_drag_ == RoiDragMode::Move) {
                const Vec2 d = cur_w - roi_drag_start_world_;
                next.x0 += d.x; next.x1 += d.x; next.y0 += d.y; next.y1 += d.y;
            } else if (roi_drag_ == RoiDragMode::ResizeTL) {
                next.x0 = cur_w.x; next.y0 = cur_w.y;
            } else if (roi_drag_ == RoiDragMode::ResizeTR) {
                next.x1 = cur_w.x; next.y0 = cur_w.y;
            } else if (roi_drag_ == RoiDragMode::ResizeBL) {
                next.x0 = cur_w.x; next.y1 = cur_w.y;
            } else if (roi_drag_ == RoiDragMode::ResizeBR) {
                next.x1 = cur_w.x; next.y1 = cur_w.y;
            }
            composer_.set_roi_um(next);
        }
        if (ImGui::IsItemDeactivated()) roi_drag_ = RoiDragMode::None;

        const Box updated_roi_a_px = composer_.roi_box_in_pane_a_px(left_w, pane_a_h, est_pane_b_w, est_pane_b_h);
        draw_board_pane(ImGui::GetWindowDrawList(), pane_a_origin, ImVec2(left_w, pane_a_h),
                        map_a, true, &updated_roi_a_px, false, nullptr);

        // Continuous Colorbar
        ImGui::Spacing();
        const float cbar_h = 16.0f * s;
        const ImVec2 cbar_pos = ImGui::GetCursorScreenPos();
        auto* dl = ImGui::GetWindowDrawList();
        constexpr int kSteps = 64;
        const float step_w = left_w / static_cast<float>(kSteps);
        for (int i = 0; i < kSteps; ++i) {
            const double t = static_cast<double>(i) / static_cast<double>(kSteps - 1);
            dl->AddRectFilled(ImVec2(cbar_pos.x + i * step_w, cbar_pos.y),
                              ImVec2(cbar_pos.x + (i + 1) * step_w + 0.5f, cbar_pos.y + cbar_h),
                              rgb_to_imu32(sample_thermal_colormap(cfg.colormap, t)));
        }
        dl->AddRect(cbar_pos, ImVec2(cbar_pos.x + left_w, cbar_pos.y + cbar_h), IM_COL32(71, 85, 105, 255));
        const auto stops = composer_.colorbar_stops();
        for (std::size_t i = 0; i < stops.size(); ++i) {
            const float tx = cbar_pos.x + static_cast<float>(i) * 0.25f * left_w;
            const ImVec2 ts = ImGui::CalcTextSize(stops[i].label.c_str());
            float lx = tx - 0.5f * ts.x;
            if (i == 0) lx = cbar_pos.x;
            else if (i + 1 == stops.size()) lx = cbar_pos.x + left_w - ts.x;
            dl->AddText(ImVec2(lx, cbar_pos.y + cbar_h + 2.0f), ImGui::GetColorU32(ImGuiCol_Text),
                        stops[i].label.c_str());
        }
        ImGui::Dummy(ImVec2(left_w, cbar_h + ImGui::GetFontSize() + 6.0f));

        // Simulated vs. Optional Measured Table
        ImGui::Checkbox("Show / Edit Measured Column", &edit_measured_);
        const bool show_meas_col = edit_measured_ || composer_.has_measured_values();
        const auto rows = composer_.table_rows();
        const int col_count = show_meas_col ? 3 : 2;
        if (ImGui::BeginTable("##BracketTable", col_count,
                              ImGuiTableFlags_Borders | ImGuiTableFlags_RowBg | ImGuiTableFlags_ScrollY,
                              ImVec2(0.0f, std::max(80.0f, ImGui::GetContentRegionAvail().y - 26.0f * s)))) {
            ImGui::TableSetupColumn("Component / Role", ImGuiTableColumnFlags_WidthStretch, 0.50f);
            ImGui::TableSetupColumn("Simulated", ImGuiTableColumnFlags_WidthStretch, 0.30f);
            if (show_meas_col) {
                ImGui::TableSetupColumn("Measured (°C)", ImGuiTableColumnFlags_WidthStretch, 0.20f);
            }
            ImGui::TableHeadersRow();
            for (const auto& r : rows) {
                ImGui::TableNextRow();
                ImGui::TableSetColumnIndex(0);
                const std::string lbl = r.role.empty() ? r.label : (r.label + " (" + r.role + ")");
                ImGui::TextUnformatted(lbl.c_str());
                ImGui::TableSetColumnIndex(1);
                ImGui::TextUnformatted(r.simulated_range_text.c_str());
                if (show_meas_col) {
                    ImGui::TableSetColumnIndex(2);
                    auto& buf = measured_inputs_[r.probe_id];
                    if (buf.empty() && r.measured_temp_c) {
                        char tmp[32];
                        std::snprintf(tmp, sizeof(tmp), "%.1f", *r.measured_temp_c);
                        buf = tmp;
                    }
                    ImGui::PushID(r.probe_id.c_str());
                    ImGui::SetNextItemWidth(-1.0f);
                    if (ImGui::InputTextWithHint("##meas", "--", &buf)) {
                        std::optional<double> parsed;
                        if (parse_optional_double(buf, parsed)) {
                            composer_.set_probe_measured(r.probe_id, parsed);
                        }
                    }
                    ImGui::PopID();
                }
            }
            ImGui::EndTable();
        }
        ImGui::TextWrapped("Note: %s", composer_.disclaimer_text().c_str());

        // ---------------- Right Column: (b) PCB view (Zoomed Hotspot Inset) ----------------
        ImGui::TableSetColumnIndex(1);
        ImGui::TextUnformatted("(b) PCB view (click to add probe, drag badge to move, right-click badge to remove)");
        const ImVec2 pane_b_size(std::max(160.0f, ImGui::GetContentRegionAvail().x),
                                 std::max(160.0f, ImGui::GetContentRegionAvail().y));
        const ImVec2 pane_b_origin = ImGui::GetCursorScreenPos();
        ImGui::InvisibleButton("##ThermalPaneB", pane_b_size,
                               ImGuiButtonFlags_MouseButtonLeft | ImGuiButtonFlags_MouseButtonRight);

        const auto map_b = composer_.pane_b_map(pane_b_size.x, pane_b_size.y);
        auto badges = composer_.layout_callouts(pane_b_size.x, pane_b_size.y);

        const Vec2 bm{io.MousePos.x - pane_b_origin.x, io.MousePos.y - pane_b_origin.y};
        auto hit_badge = [&]() -> const PlacedCalloutBadge* {
            for (auto it = badges.rbegin(); it != badges.rend(); ++it) {
                const Box& br = it->badge_rect_px;
                if (bm.x >= br.x0 && bm.x <= br.x1 && bm.y >= br.y0 && bm.y <= br.y1) return &(*it);
            }
            return nullptr;
        };

        if (ImGui::IsItemHovered() && ImGui::IsMouseClicked(ImGuiMouseButton_Right)) {
            if (const auto* hb = hit_badge()) {
                composer_.remove_probe(hb->probe_id);
                badges = composer_.layout_callouts(pane_b_size.x, pane_b_size.y);
            }
        }
        if (ImGui::IsItemActivated() && ImGui::IsMouseDown(ImGuiMouseButton_Left)) {
            if (const auto* hb = hit_badge()) {
                dragging_badge_id_ = hb->probe_id;
            } else {
                dragging_badge_id_.clear();
                const Vec2 world_click = map_b.px_to_world(bm);
                composer_.add_probe(world_click);
                badges = composer_.layout_callouts(pane_b_size.x, pane_b_size.y);
            }
        }
        if (ImGui::IsItemActive() && ImGui::IsMouseDragging(ImGuiMouseButton_Left) &&
            !dragging_badge_id_.empty()) {
            composer_.move_probe_badge(dragging_badge_id_, bm, pane_b_size.x, pane_b_size.y);
            badges = composer_.layout_callouts(pane_b_size.x, pane_b_size.y);
        }
        if (ImGui::IsItemDeactivated()) dragging_badge_id_.clear();

        if (ImGui::IsItemHovered() && dragging_badge_id_.empty()) {
            const Vec2 wpt = map_b.px_to_world(bm);
            const auto ct = composer_.sample_cool_c(wpt);
            const auto ht = composer_.sample_hot_c(wpt);
            if (ct && ht) {
                ImGui::SetTooltip("(%.2f, %.2f) mm\nCool end: %.1f °C\nHot end: %.1f °C\nSpread: +%.1f K",
                                  wpt.x / 1000.0, wpt.y / 1000.0, *ct, *ht, *ht - *ct);
            }
        }

        draw_board_pane(ImGui::GetWindowDrawList(), pane_b_origin, pane_b_size,
                        map_b, false, nullptr, true, &badges);

        ImGui::EndTable();
    }

    ImGui::Separator();
    ImGui::TextWrapped("%s", composer_.caption_text().c_str());
}

}  // namespace kr
