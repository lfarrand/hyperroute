// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#pragma once

#include <array>
#include <cstddef>
#include <cstdint>
#include <limits>
#include <map>
#include <optional>
#include <string>
#include <vector>

namespace kr {

struct ThermalDcReport;

enum class OverlayQuantity { Thermal, IrDrop };
enum class OverlayStatus { Ready, Stale, Unavailable };

struct OverlayScenario {
    std::string name;
    double ambient_c = 25;
    bool operator==(const OverlayScenario&) const = default;
};

struct OverlayBoard {
    std::string sha256;
    std::vector<std::string> layers;  // Expected stack, front to back
    bool fill_current = false;
};

struct OverlayRail {
    std::string rail_name;
    double drop_mv = std::numeric_limits<double>::quiet_NaN();
    std::optional<double> budget_mv;
    double joule_loss_w = std::numeric_limits<double>::quiet_NaN();
    std::optional<bool> passes() const;
};

struct ThermalOverlayCase {
    OverlayScenario scenario;
    OverlayBoard solved_board;
    bool converged = false;
    std::string solver;
    std::size_t nx = 0, ny = 0;
    double x0_mm = 0, y0_mm = 0, dx_mm = 0, dy_mm = 0;
    // (layer * ny + iy) * nx + ix. Non-finite samples are voids. An empty
    // vector means this quantity was not solved. Never pad a partial stack.
    std::vector<double> temperature_c, drop_mv;
    std::vector<OverlayRail> rails;
    std::optional<double> total_joule_w;

    static ThermalOverlayCase from_report(const ThermalDcReport& report, std::string name,
                                          std::string sha256, bool fill_current,
                                          const std::map<std::string, double>& budgets_mv = {});
};

struct OverlayScale {
    double low, high;
};

struct ThermalOverlayView {
    OverlayScenario scenario;
    OverlayQuantity quantity = OverlayQuantity::Thermal;
    bool bottom = false;
    std::vector<std::string> layers;  // Empty selects the whole stack
    std::optional<OverlayScale> fixed_c, fixed_mv;
};

struct OverlayPoint {
    double x_mm, y_mm;
};

struct OverlayPick {
    OverlayPoint board;
    std::size_t ix, iy;
    std::vector<std::optional<double>> layer_values;  // Whole stack in the active unit
    std::vector<std::string> winners;
    std::optional<double> maximum;
};

struct OverlayStop {
    double value;
    std::uint32_t rgb;
    std::string label;
};

struct ThermalOverlayFrame {
    OverlayStatus status = OverlayStatus::Unavailable;
    std::string reason, unit;
    std::size_t nx = 0, ny = 0;
    // Board order, independent of the camera. Winner IDs for cell i occupy
    // [offsets[i], offsets[i+1]) in stack order, even on a bottom view.
    std::vector<double> maximum;
    std::vector<std::size_t> offsets, winner_ids;
    std::optional<OverlayPick> peak;
    std::array<OverlayStop, 5> legend{};
    std::vector<std::uint8_t> rgba;  // Canvas order, transparent holes
};

struct ThermalOverlayDelta {
    double peak_c, joule_w;
    std::map<std::string, double> rail_mv;
};

// Own the solved snapshots so invalidation cannot leave dangling grid references.
class ThermalIrOverlayEngine {
public:
    ThermalIrOverlayEngine(OverlayBoard board, std::vector<ThermalOverlayCase> cases);
    void update_board(OverlayBoard board);
    void select(ThermalOverlayView view);
    const ThermalOverlayFrame& frame() const { return frame_; }
    const ThermalOverlayView& view() const { return view_; }
    const std::vector<ThermalOverlayCase>& scenarios() const { return cases_; }

    // Board picks retain sub-cell precision. Canvas pixel picks use cell centres.
    std::optional<OverlayPick> pick(OverlayPoint point) const;
    std::optional<OverlayPick> pick_pixel(std::size_t column, std::size_t row) const;
    void pin(OverlayPoint point) { pin_ = point; }
    std::optional<OverlayPick> pinned() const;
    bool solo_winner(std::size_t tie_index = 0);
    void restore_composite();

    static std::uint32_t inferno(std::uint8_t index);  // 0xRRGGBB
    // Candidate minus baseline, always using the complete thermal stacks.
    std::optional<ThermalOverlayDelta> delta_from(const ThermalIrOverlayEngine& baseline) const;
    std::string json(const ThermalIrOverlayEngine* baseline = nullptr) const;
    std::string svg() const;

private:
    void rebuild();
    OverlayPoint centre(std::size_t ix, std::size_t iy) const;
    OverlayBoard board_;
    std::vector<ThermalOverlayCase> cases_;
    std::vector<std::optional<double>> peaks_c_;  // Whole-stack KPIs for frequent pointer readouts
    ThermalOverlayView view_;
    std::optional<OverlayPoint> pin_;
    std::optional<std::string> solo_;
    std::size_t active_ = 0;
    ThermalOverlayFrame frame_;
};

}  // namespace kr
