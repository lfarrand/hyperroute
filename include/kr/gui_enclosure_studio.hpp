// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#pragma once

#include "kr/enclosure_code_mode.hpp"
#include "kr/gui_theme.hpp"
#include "kr/live_pcb_canvas.hpp"

#include <functional>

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

struct LiveCanvasDock {
    explicit LiveCanvasDock(const KiCadPcb& pcb);
    LiveCanvasDock(const LiveCanvasDock&) = delete;
    LiveCanvasDock& operator=(const LiveCanvasDock&) = delete;
    LiveBoard board;
    std::unique_ptr<McadReviewPanel> panel;
    std::string file, instance, document, target, counter, error;
    int kind = 0;
    bool dragging = false;
    std::array<int, 4> edit{};
    void draw();
    void draw_review();
    void publish(bool rollback);
};

class GuiEnclosureStudio {
  public:
    using ExportHook = std::function<void(EnclosureFormat, const std::string&)>;
    explicit GuiEnclosureStudio(EnclosureCodeOptions options = {});
    GuiEnclosureStudio(const GuiEnclosureStudio& other);
    GuiEnclosureStudio(GuiEnclosureStudio&&) noexcept = default;
    GuiEnclosureStudio& operator=(GuiEnclosureStudio&&) noexcept = default;
    ~GuiEnclosureStudio() = default;
    void swap_code_mode(GuiEnclosureStudio& other) noexcept;
    void select(EnclosurePreset, const KiCadPcb&);
    void edit(std::string_view, const KiCadPcb&);
    void rebuild(const KiCadPcb&);
    std::string_view script() const { return buffer_.data(); }
    const auto& options() const { return options_; }
    const auto& solid() const { return solid_; }
    const auto& diagnostic() const { return diagnostic_; }
    size_t error_line() const { return error_line_; }
    EnclosurePreset preset() const { return preset_; }
    std::string badge() const;
    void export_to(EnclosureFormat, const ExportHook&) const;
    void orbit(double dx, double dy, double wheel);
    std::vector<EnclosurePreviewTriangle> preview(double width, double height) const;
    bool wireframe = false;
    LiveCanvasDock* live() { return live_.get(); }

    // Define KR_HAS_IMGUI for the panel implementation. Increment revision
    // on board edits so that unchanged scripts follow live placement changes.
    void draw(const KiCadPcb&, const GuiThemeTokens&, const ExportHook&, size_t revision = 0);

  private:
    std::unique_ptr<LiveCanvasDock> live_;
    EnclosureCodeOptions options_;
    std::array<char, 65537> buffer_{};
    std::optional<EnclosureSolid> solid_;
    std::vector<unsigned> edges_;
    std::string diagnostic_, export_error_;
    size_t error_line_ = 0;
    std::optional<size_t> revision_;
    EnclosurePreset preset_ = EnclosurePreset::Custom;
    double yaw_ = -.6, pitch_ = .65, zoom_ = 1;
};

} // namespace kr
