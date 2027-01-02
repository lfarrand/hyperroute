// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#pragma once

#include "kr/enclosure_code_mode.hpp"
#include "kr/enclosure_dfm.hpp"
#include "kr/gui_theme.hpp"

#include <functional>
#include <map>
#include <optional>
#include <string>
#include <string_view>

namespace kr {

enum class EnclosurePreset { SnapFit, BossesVents, DinRail, Custom };

namespace detail {
double enclosure_preview_scale(double width, double height, double projected_w, double projected_h);
}

struct EnclosurePreviewTriangle {
    std::array<Vec2, 3> points;
    double depth, light;
    unsigned edges; // bit i starts a visible crease at points[i]
};

class GuiEnclosureStudio {
  public:
    using ExportHook = std::function<void(EnclosureFormat, const std::string&)>;
    explicit GuiEnclosureStudio(EnclosureCodeOptions options = {});
    void select(EnclosurePreset, const KiCadPcb&);
    void edit(std::string_view, const KiCadPcb&);
    void rebuild(const KiCadPcb&);
    std::string_view script() const { return buffer_.data(); }
    const auto& solid() const { return solid_; }
    const auto& diagnostic() const { return diagnostic_; }
    size_t error_line() const { return error_line_; }
    EnclosurePreset preset() const { return preset_; }
    std::string badge() const;
    void export_to(EnclosureFormat, const ExportHook&) const;
    void orbit(double dx, double dy, double wheel);
    std::vector<EnclosurePreviewTriangle> preview(double width, double height) const;
    bool wireframe = false;

    // Manufacturing-process DFM & bought/existing STEP PCB-drift audit (Item 911).
    void set_process(EnclosureProcess process, const KiCadPcb& board);
    void set_process(EnclosureProcess process);
    EnclosureProcess process() const { return process_; }
    void set_cnc_cutter_radius_mm(double radius_mm, const KiCadPcb& board);
    void set_cnc_cutter_radius_mm(double radius_mm);
    double cnc_cutter_radius_mm() const { return cnc_cutter_radius_mm_; }
    void set_process_params(double draft_deg, double bend_radius_mm, double bend_relief_mm, const KiCadPcb& board);
    void load_reference_step(std::string_view step_ascii,
                             const KiCadPcb& board,
                             const std::map<std::string, std::string>& role_map = {},
                             double pcb_bottom_z_mm = -1.0,
                             const StepDriftOptions& drift_options = {});
    void clear_reference_step();
    bool has_reference_step() const { return reference_housing_.has_value(); }
    const EnclosureDfmReport& dfm_report() const { return dfm_report_; }
    const std::optional<EnclosureDfmReport>& step_drift_report() const { return step_drift_report_; }
    std::string dfm_report_json() const;

    // Define KR_HAS_IMGUI for the panel implementation. Increment revision
    // on board edits so that unchanged scripts follow live placement changes.
    void draw(const KiCadPcb&, const GuiThemeTokens&, const ExportHook&, size_t revision = 0);

  private:
    void run_audits(const KiCadPcb& board);

    EnclosureCodeOptions options_;
    std::array<char, 65537> buffer_{};
    std::optional<EnclosureSolid> solid_;
    std::vector<unsigned> edges_;
    std::string diagnostic_, export_error_;
    size_t error_line_ = 0;
    std::optional<size_t> revision_;
    EnclosurePreset preset_ = EnclosurePreset::Custom;
    EnclosureProcess process_ = EnclosureProcess::FDM;
    double cnc_cutter_radius_mm_ = 1.5;
    double draft_deg_ = 0.0;
    double bend_radius_mm_ = 0.0;
    double bend_relief_mm_ = 0.0;
    EnclosureDfmReport dfm_report_;
    std::optional<StepHousingModel> reference_housing_;
    double reference_pcb_bottom_z_mm_ = -1.0;
    StepDriftOptions drift_options_;
    std::optional<EnclosureDfmReport> step_drift_report_;
    double yaw_ = -.6, pitch_ = .65, zoom_ = 1;
};

} // namespace kr
