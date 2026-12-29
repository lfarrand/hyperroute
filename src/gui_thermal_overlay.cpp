// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#include "kr/gui_thermal_overlay.hpp"

#include "aperture_check.hpp"
#include "kr/thermal_dc.hpp"

#include <algorithm>
#include <charconv>
#include <cmath>
#include <iomanip>
#include <limits>
#include <locale>
#include <set>
#include <sstream>
#include <string_view>
#include <utility>

namespace kr {
namespace {

constexpr double missing = std::numeric_limits<double>::quiet_NaN();

// Inferno, N. J. Smith and S. van der Walt (CC0), BIDS/colormap,
// colormaps.py, _inferno_data. Each sRGB channel rounded to nearest byte.
constexpr std::array<std::uint32_t, 256> palette{
    0x000004, 0x010005, 0x010106, 0x010108, 0x02010a, 0x02020c, 0x02020e, 0x030210,
    0x040312, 0x040314, 0x050417, 0x060419, 0x07051b, 0x08051d, 0x09061f, 0x0a0722,
    0x0b0724, 0x0c0826, 0x0d0829, 0x0e092b, 0x10092d, 0x110a30, 0x120a32, 0x140b34,
    0x150b37, 0x160b39, 0x180c3c, 0x190c3e, 0x1b0c41, 0x1c0c43, 0x1e0c45, 0x1f0c48,
    0x210c4a, 0x230c4c, 0x240c4f, 0x260c51, 0x280b53, 0x290b55, 0x2b0b57, 0x2d0b59,
    0x2f0a5b, 0x310a5c, 0x320a5e, 0x340a5f, 0x360961, 0x380962, 0x390963, 0x3b0964,
    0x3d0965, 0x3e0966, 0x400a67, 0x420a68, 0x440a68, 0x450a69, 0x470b6a, 0x490b6a,
    0x4a0c6b, 0x4c0c6b, 0x4d0d6c, 0x4f0d6c, 0x510e6c, 0x520e6d, 0x540f6d, 0x550f6d,
    0x57106e, 0x59106e, 0x5a116e, 0x5c126e, 0x5d126e, 0x5f136e, 0x61136e, 0x62146e,
    0x64156e, 0x65156e, 0x67166e, 0x69166e, 0x6a176e, 0x6c186e, 0x6d186e, 0x6f196e,
    0x71196e, 0x721a6e, 0x741a6e, 0x751b6e, 0x771c6d, 0x781c6d, 0x7a1d6d, 0x7c1d6d,
    0x7d1e6d, 0x7f1e6c, 0x801f6c, 0x82206c, 0x84206b, 0x85216b, 0x87216b, 0x88226a,
    0x8a226a, 0x8c2369, 0x8d2369, 0x8f2469, 0x902568, 0x922568, 0x932667, 0x952667,
    0x972766, 0x982766, 0x9a2865, 0x9b2964, 0x9d2964, 0x9f2a63, 0xa02a63, 0xa22b62,
    0xa32c61, 0xa52c60, 0xa62d60, 0xa82e5f, 0xa92e5e, 0xab2f5e, 0xad305d, 0xae305c,
    0xb0315b, 0xb1325a, 0xb3325a, 0xb43359, 0xb63458, 0xb73557, 0xb93556, 0xba3655,
    0xbc3754, 0xbd3853, 0xbf3952, 0xc03a51, 0xc13a50, 0xc33b4f, 0xc43c4e, 0xc63d4d,
    0xc73e4c, 0xc83f4b, 0xca404a, 0xcb4149, 0xcc4248, 0xce4347, 0xcf4446, 0xd04545,
    0xd24644, 0xd34743, 0xd44842, 0xd54a41, 0xd74b3f, 0xd84c3e, 0xd94d3d, 0xda4e3c,
    0xdb503b, 0xdd513a, 0xde5238, 0xdf5337, 0xe05536, 0xe15635, 0xe25734, 0xe35933,
    0xe45a31, 0xe55c30, 0xe65d2f, 0xe75e2e, 0xe8602d, 0xe9612b, 0xea632a, 0xeb6429,
    0xeb6628, 0xec6726, 0xed6925, 0xee6a24, 0xef6c23, 0xef6e21, 0xf06f20, 0xf1711f,
    0xf1731d, 0xf2741c, 0xf3761b, 0xf37819, 0xf47918, 0xf57b17, 0xf57d15, 0xf67e14,
    0xf68013, 0xf78212, 0xf78410, 0xf8850f, 0xf8870e, 0xf8890c, 0xf98b0b, 0xf98c0a,
    0xf98e09, 0xfa9008, 0xfa9207, 0xfa9407, 0xfb9606, 0xfb9706, 0xfb9906, 0xfb9b06,
    0xfb9d07, 0xfc9f07, 0xfca108, 0xfca309, 0xfca50a, 0xfca60c, 0xfca80d, 0xfcaa0f,
    0xfcac11, 0xfcae12, 0xfcb014, 0xfcb216, 0xfcb418, 0xfbb61a, 0xfbb81d, 0xfbba1f,
    0xfbbc21, 0xfbbe23, 0xfac026, 0xfac228, 0xfac42a, 0xfac62d, 0xf9c72f, 0xf9c932,
    0xf9cb35, 0xf8cd37, 0xf8cf3a, 0xf7d13d, 0xf7d340, 0xf6d543, 0xf6d746, 0xf5d949,
    0xf5db4c, 0xf4dd4f, 0xf4df53, 0xf4e156, 0xf3e35a, 0xf3e55d, 0xf2e661, 0xf2e865,
    0xf2ea69, 0xf1ec6d, 0xf1ed71, 0xf1ef75, 0xf1f179, 0xf2f27d, 0xf2f482, 0xf3f586,
    0xf3f68a, 0xf4f88e, 0xf5f992, 0xf6fa96, 0xf8fb9a, 0xf9fc9d, 0xfafda1, 0xfcffa4,
};

std::string number(double v) {
    if (!std::isfinite(v)) return "null";
    char buffer[64];
    const auto end = std::to_chars(buffer, buffer + sizeof buffer, v, std::chars_format::general).ptr;
    return {buffer, end};
}

bool digest(const std::string& value) {
    return value.size() == 64 && value.find_first_not_of("0123456789abcdefABCDEF") == std::string::npos;
}

bool complete_grid(const ThermalOverlayCase& c, std::size_t count) {
    // Validate untrusted extents without multiplying them first.
    const auto layers = c.solved_board.layers.size();
    return layers && c.nx && c.ny && count % layers == 0 &&
           count / layers / c.nx == c.ny && (count / layers) % c.nx == 0;
}

bool valid_axis(double origin, double pitch, std::size_t n) {
    const double end = origin + n * pitch;
    return std::isfinite(origin) && std::isfinite(end) && pitch > 0 && std::isnormal(pitch) &&
           origin + pitch * 0.5 > origin && end - pitch * 0.5 < end;
}

// Compare with the grid's actual edges. Dividing (100.1 - 100) by 0.1,
// for example, rounds a pick on an internal edge into the preceding cell.
std::optional<std::size_t> cell_at(double point, double origin, double pitch, std::size_t count) {
    if (!(point >= origin && point < origin + pitch * count)) return {};
    std::size_t lo = 0, hi = count;
    while (hi - lo > 1) {
        const auto mid = lo + (hi - lo) / 2;
        if (point < origin + pitch * mid) hi = mid;
        else lo = mid;
    }
    return lo;
}

bool same_grid(const ThermalDcAssumptions& a, const ThermalDcAssumptions& b) {
    return a.nx == b.nx && a.ny == b.ny && a.layer_names == b.layer_names &&
           a.num_layers == b.num_layers && a.ambient_c == b.ambient_c &&
           a.dx_um == b.dx_um && a.dy_um == b.dy_um &&
           a.domain_um.x0 == b.domain_um.x0 && a.domain_um.y0 == b.domain_um.y0;
}

bool valid_rails(const ThermalOverlayCase& c) {
    std::set<std::string> names;
    for (const auto& r : c.rails) {
        if (r.rail_name.empty() || !names.insert(r.rail_name).second ||
            !std::isfinite(r.drop_mv) || r.drop_mv < 0 ||
            !std::isfinite(r.joule_loss_w) || r.joule_loss_w < 0 ||
            (r.budget_mv && (!std::isfinite(*r.budget_mv) || *r.budget_mv < 0))) return false;
    }
    return !c.total_joule_w || (std::isfinite(*c.total_joule_w) && *c.total_joule_w >= 0);
}

const std::vector<double>& field(const ThermalOverlayCase& c, OverlayQuantity quantity) {
    return quantity == OverlayQuantity::Thermal ? c.temperature_c : c.drop_mv;
}

std::optional<double> thermal_peak(const ThermalOverlayCase& c) {
    if (!complete_grid(c, c.temperature_c.size())) return {};
    std::optional<double> value;
    for (double v : c.temperature_c)
        if (std::isfinite(v) && (!value || v > *value)) value = v;
    return value;
}

const char* status_name(OverlayStatus status) {
    if (status == OverlayStatus::Ready) return "READY";
    return status == OverlayStatus::Stale ? "STALE" : "UNAVAILABLE";
}

std::size_t display_x(std::size_t x, std::size_t width, bool bottom) {
    return bottom ? width - 1 - x : x;
}

std::uint32_t colour(double value, OverlayScale scale) {
    const double t = scale.low == scale.high ? 0.5 :
        (std::clamp(value, scale.low, scale.high) - scale.low) / (scale.high - scale.low);
    return palette[static_cast<std::size_t>(t * 255 + 0.5)];
}

}  // namespace

std::optional<bool> OverlayRail::passes() const {
    if (!budget_mv) return {};
    return drop_mv <= *budget_mv;
}

ThermalOverlayCase ThermalOverlayCase::from_report(const ThermalDcReport& report, std::string name,
                                                  std::string sha256, bool fill_current,
                                                  const std::map<std::string, double>& budgets_mv) {
    const auto& a = report.assumptions;
    const auto& t = report.thermal_result;
    ThermalOverlayCase c;
    c.scenario = {std::move(name), a.ambient_c};
    c.solved_board = {std::move(sha256), a.layer_names, fill_current};
    c.solver = "thermal_dc";
    if (!report.ok || !report.converged || !t.ok || !same_grid(a, t.assumptions) || a.nx <= 0 || a.ny <= 0 ||
        a.num_layers <= 0 || static_cast<std::size_t>(a.num_layers) != a.layer_names.size()) return c;
    c.nx = static_cast<std::size_t>(a.nx);
    c.ny = static_cast<std::size_t>(a.ny);
    c.x0_mm = a.domain_um.x0 / 1000;
    c.y0_mm = a.domain_um.y0 / 1000;
    c.dx_mm = a.dx_um / 1000;
    c.dy_mm = a.dy_um / 1000;
    const auto n = t.cell_temp_c.size();
    if (!complete_grid(c, n) || (!t.in_board.empty() && t.in_board.size() != c.nx * c.ny)) return c;
    c.temperature_c = t.cell_temp_c;
    c.total_joule_w = report.q_joule_w;
    if (!report.dc_results.empty()) c.drop_mv.assign(n, missing);
    for (const auto& dc : report.dc_results) {
        if (!dc.ok || !same_grid(a, dc.assumptions) || dc.cell_active.size() != n || dc.cell_voltage_v.size() != n ||
            !std::isfinite(dc.max_voltage_v)) return c;
        OverlayRail rail{dc.net, dc.delta_v_v * 1000, {}, dc.total_joule_w};
        if (auto it = budgets_mv.find(dc.net); it != budgets_mv.end()) rail.budget_mv = it->second;
        c.rails.push_back(rail);
        for (std::size_t i = 0; i < n; ++i) {
            if (!dc.cell_active[i]) continue;
            const double drop = (dc.max_voltage_v - dc.cell_voltage_v[i]) * 1000;
            if (std::isfinite(drop) && (!std::isfinite(c.drop_mv[i]) || drop > c.drop_mv[i]))
                c.drop_mv[i] = drop;
        }
    }
    if (!t.in_board.empty()) {
        for (std::size_t i = 0; i < n; ++i) {
            if (t.in_board[i % t.in_board.size()]) continue;
            c.temperature_c[i] = missing;
            if (!c.drop_mv.empty()) c.drop_mv[i] = missing;
        }
    }
    c.converged = true;
    return c;
}

std::uint32_t ThermalIrOverlayEngine::inferno(std::uint8_t index) { return palette[index]; }

ThermalIrOverlayEngine::ThermalIrOverlayEngine(OverlayBoard board, std::vector<ThermalOverlayCase> cases)
    : board_(std::move(board)), cases_(std::move(cases)) {
    for (const auto& c : cases_) peaks_c_.push_back(thermal_peak(c));
    if (!cases_.empty()) view_.scenario = cases_.front().scenario;
    rebuild();
}

void ThermalIrOverlayEngine::update_board(OverlayBoard board) {
    board_ = std::move(board);
    rebuild();
}

void ThermalIrOverlayEngine::select(ThermalOverlayView view) {
    view_ = std::move(view);
    solo_.reset();
    rebuild();
}

void ThermalIrOverlayEngine::rebuild() {
    frame_ = {};
    auto& f = frame_;
    const bool thermal = view_.quantity == OverlayQuantity::Thermal;
    f.unit = thermal ? "°C" : "mV";
    const auto fail = [&](std::string reason, OverlayStatus status = OverlayStatus::Unavailable) {
        f.status = status;
        f.reason = std::move(reason);
    };
    active_ = cases_.size();
    for (std::size_t i = 0; i < cases_.size(); ++i) {
        if (cases_[i].scenario != view_.scenario) continue;
        if (active_ != cases_.size()) return fail("Duplicate load case and ambient");
        active_ = i;
    }
    if (active_ == cases_.size() || view_.scenario.name.empty() || !std::isfinite(view_.scenario.ambient_c))
        return fail("Select a solved load case and ambient");
    const auto& c = cases_[active_];
    if (!digest(board_.sha256) || !digest(c.solved_board.sha256)) return fail("Missing board SHA-256");
    if (board_.sha256 != c.solved_board.sha256) return fail("Board changed. Solve again", OverlayStatus::Stale);
    if (!board_.fill_current || !c.solved_board.fill_current)
        return fail("Refill copper and solve again", OverlayStatus::Stale);
    if (!c.converged || !valid_rails(c)) return fail("Invalid solve. Check the load case");
    const auto& values = field(c, view_.quantity);
    const auto& layers = board_.layers;
    const std::set<std::string> ids(layers.begin(), layers.end());
    if (layers != c.solved_board.layers || ids.size() != layers.size() || ids.contains("") ||
        !complete_grid(c, values.size()) || !valid_axis(c.x0_mm, c.dx_mm, c.nx) || !valid_axis(c.y0_mm, c.dy_mm, c.ny))
        return fail("Incomplete layer grid. Solve again");
    for (const auto& layer : view_.layers)
        if (!ids.contains(layer)) return fail("Selected layer is missing");
    std::vector<std::size_t> selected;
    for (std::size_t i = 0; i < layers.size(); ++i) {
        if (solo_ ? *solo_ == layers[i] : view_.layers.empty() ||
            std::find(view_.layers.begin(), view_.layers.end(), layers[i]) != view_.layers.end())
            selected.push_back(i);
    }
    const auto& fixed = thermal ? view_.fixed_c : view_.fixed_mv;
    if (fixed && (!(fixed->low < fixed->high) || !std::isfinite(fixed->high - fixed->low)))
        return fail("Choose finite increasing scale limits");
    const auto plane = c.nx * c.ny;
    double low = std::numeric_limits<double>::infinity(), high = -low;
    std::size_t peak = 0;
    f.maximum.assign(plane, missing);
    f.offsets.reserve(plane + 1);
    f.winner_ids.reserve(plane);
    for (std::size_t i = 0; i < plane; ++i) {
        f.offsets.push_back(f.winner_ids.size());
        double& best = f.maximum[i];
        for (auto layer : selected) {
            const double v = values[layer * plane + i];
            if (!std::isfinite(v)) continue;
            if (!std::isfinite(best) || v > best) {
                f.winner_ids.resize(f.offsets.back());
                best = v;
            }
            if (v == best) f.winner_ids.push_back(layer);
        }
        if (best < low) low = best;
        if (best > high) {
            peak = i;
            high = best;
        }
    }
    if (!std::isfinite(high - low)) {
        f.maximum.clear();
        f.offsets.clear();
        f.winner_ids.clear();
        return fail("No usable range on selected layers");
    }
    f.offsets.push_back(f.winner_ids.size());
    f.status = OverlayStatus::Ready;
    f.nx = c.nx;
    f.ny = c.ny;
    f.peak = pick(centre(peak % c.nx, peak / c.nx));
    const auto scale = fixed.value_or(OverlayScale{low, high});
    for (std::size_t i = 0; i < f.legend.size(); ++i) {
        const double v = std::lerp(scale.low, scale.high, i * 0.25);
        f.legend[i] = {v, colour(v, scale), number(v) + " " + f.unit};
    }
    f.rgba.resize(plane * 4);
    for (std::size_t i = 0; i < plane; ++i) {
        if (!std::isfinite(f.maximum[i])) continue;
        const auto rgb = colour(f.maximum[i], scale);
        const auto p = 4 * (i / c.nx * c.nx + display_x(i % c.nx, c.nx, view_.bottom));
        f.rgba[p] = static_cast<std::uint8_t>(rgb >> 16);
        f.rgba[p + 1] = static_cast<std::uint8_t>(rgb >> 8);
        f.rgba[p + 2] = static_cast<std::uint8_t>(rgb);
        f.rgba[p + 3] = 255;
    }
}

OverlayPoint ThermalIrOverlayEngine::centre(std::size_t ix, std::size_t iy) const {
    const auto& c = cases_[active_];
    return {c.x0_mm + (ix + 0.5) * c.dx_mm, c.y0_mm + (iy + 0.5) * c.dy_mm};
}

std::optional<OverlayPick> ThermalIrOverlayEngine::pick(OverlayPoint point) const {
    const auto& f = frame_;
    if (f.status != OverlayStatus::Ready) return {};
    const auto& c = cases_[active_];
    const auto x = cell_at(point.x_mm, c.x0_mm, c.dx_mm, c.nx);
    const auto y = cell_at(point.y_mm, c.y0_mm, c.dy_mm, c.ny);
    if (!x || !y) return {};
    OverlayPick p{point, *x, *y, {}, {}, {}};
    const auto i = p.iy * c.nx + p.ix;
    if (std::isfinite(f.maximum[i])) p.maximum = f.maximum[i];
    for (auto j = f.offsets[i]; j < f.offsets[i + 1]; ++j)
        p.winners.push_back(board_.layers[f.winner_ids[j]]);
    const auto& values = field(c, view_.quantity);
    for (std::size_t j = i; j < values.size(); j += f.maximum.size()) {
        p.layer_values.emplace_back();
        if (std::isfinite(values[j])) p.layer_values.back() = values[j];
    }
    return p;
}

std::optional<OverlayPick> ThermalIrOverlayEngine::pick_pixel(std::size_t column, std::size_t row) const {
    if (column >= frame_.nx || row >= frame_.ny) return {};
    return pick(centre(display_x(column, frame_.nx, view_.bottom), row));
}

std::optional<OverlayPick> ThermalIrOverlayEngine::pinned() const {
    return pin_ ? pick(*pin_) : std::nullopt;
}

bool ThermalIrOverlayEngine::solo_winner(std::size_t tie_index) {
    const auto p = pinned();
    if (!p || tie_index >= p->winners.size()) return false;
    solo_ = p->winners[tie_index];
    rebuild();
    return true;
}

void ThermalIrOverlayEngine::restore_composite() {
    solo_.reset();
    rebuild();
}

std::optional<ThermalOverlayDelta> ThermalIrOverlayEngine::delta_from(const ThermalIrOverlayEngine& baseline) const {
    if (frame_.status != OverlayStatus::Ready || baseline.frame_.status != OverlayStatus::Ready ||
        view_.scenario != baseline.view_.scenario) return {};
    const auto& a = baseline.cases_[baseline.active_];
    const auto& b = cases_[active_];
    const auto before = baseline.peaks_c_[baseline.active_], after = peaks_c_[active_];
    if (!before || !after || !a.total_joule_w || !b.total_joule_w || a.rails.size() != b.rails.size() ||
        !std::isfinite(*after - *before)) return {};
    ThermalOverlayDelta d{*after - *before, *b.total_joule_w - *a.total_joule_w, {}};
    for (const auto& rail : a.rails) d.rail_mv.emplace(rail.rail_name, -rail.drop_mv);
    for (const auto& rail : b.rails) {
        auto it = d.rail_mv.find(rail.rail_name);
        if (it == d.rail_mv.end()) return {};
        it->second += rail.drop_mv;
    }
    return d;
}

namespace {
using detail::plot_json_string;

void write_pick(std::ostream& out, const std::optional<OverlayPick>& p) {
    if (!p) {
        out << "null";
        return;
    }
    out << "{\"x_mm\":" << number(p->board.x_mm) << ",\"y_mm\":" << number(p->board.y_mm)
        << ",\"ix\":" << p->ix << ",\"iy\":" << p->iy
        << ",\"value\":" << number(p->maximum.value_or(missing)) << ",\"winners\":[";
    for (std::size_t i = 0; i < p->winners.size(); ++i)
        out << (i ? "," : "") << plot_json_string(p->winners[i]);
    out << "],\"layer_values\":[";
    for (std::size_t i = 0; i < p->layer_values.size(); ++i)
        out << (i ? "," : "") << number(p->layer_values[i].value_or(missing));
    out << "]}";
}

std::string xml(std::string_view text) {
    std::string result;
    for (char c : text) {
        if (c == '&') result += "&amp;";
        else if (c == '<') result += "&lt;";
        else if (c == '>') result += "&gt;";
        else if (static_cast<unsigned char>(c) >= 32) result += c;
    }
    return result;
}

std::string hex_rgb(std::uint32_t rgb) {
    std::string s = "#000000";
    for (int i = 6; i > 0; --i) {
        s[i] = "0123456789abcdef"[rgb & 15];
        rgb >>= 4;
    }
    return s;
}
}  // namespace

std::string ThermalIrOverlayEngine::json(const ThermalIrOverlayEngine* baseline) const {
    std::ostringstream out;
    out.imbue(std::locale::classic());
    out << std::boolalpha << "{\"schema_version\":1,\"provenance\":\"SIMULATED\",\"disclaimer\":"
        << plot_json_string(kThermalDcDisclaimer) << ",\"status\":\"" << status_name(frame_.status)
        << "\",\"reason\":" << plot_json_string(frame_.reason)
        << ",\"board_sha256\":" << plot_json_string(board_.sha256)
        << ",\"case\":" << plot_json_string(view_.scenario.name)
        << ",\"ambient_c\":" << number(view_.scenario.ambient_c)
        << ",\"bottom\":" << view_.bottom << ",\"unit\":" << plot_json_string(frame_.unit)
        << ",\"scenarios\":[";
    for (std::size_t i = 0; i < cases_.size(); ++i) {
        const auto& c = cases_[i];
        out << (i ? "," : "") << "{\"name\":" << plot_json_string(c.scenario.name)
            << ",\"ambient_c\":" << number(c.scenario.ambient_c)
            << ",\"selected\":" << (view_.scenario == c.scenario) << "}";
    }
    out << "]";
    if (active_ < cases_.size()) {
        const auto& c = cases_[active_];
        out << ",\"solved_sha256\":" << plot_json_string(c.solved_board.sha256)
            << ",\"solver\":" << plot_json_string(c.solver);
    }
    if (frame_.status != OverlayStatus::Ready) return out.str() + "}";
    const auto& c = cases_[active_];
    const auto& fixed = view_.quantity == OverlayQuantity::Thermal ? view_.fixed_c : view_.fixed_mv;
    out << ",\"nx\":" << c.nx << ",\"ny\":" << c.ny
        << ",\"x0_mm\":" << number(c.x0_mm) << ",\"y0_mm\":" << number(c.y0_mm)
        << ",\"dx_mm\":" << number(c.dx_mm) << ",\"dy_mm\":" << number(c.dy_mm)
        << ",\"solo\":" << (solo_ ? plot_json_string(*solo_) : "null") << ",\"layers\":[";
    for (std::size_t i = 0; i < board_.layers.size(); ++i)
        out << (i ? "," : "") << plot_json_string(board_.layers[i]);
    out << "],\"fixed_scale\":" << fixed.has_value()
        << ",\"selected_layers\":[";
    const auto& selection = view_.layers.empty() ? board_.layers : view_.layers;
    for (std::size_t i = 0; i < selection.size(); ++i)
        out << (i ? "," : "") << plot_json_string(selection[i]);
    out << "],\"peak\":";
    write_pick(out, frame_.peak);
    out << ",\"pin\":";
    write_pick(out, pinned());
    out << ",\"legend\":[";
    for (std::size_t i = 0; i < frame_.legend.size(); ++i) {
        const auto& stop = frame_.legend[i];
        out << (i ? "," : "") << "{\"value\":" << number(stop.value)
            << ",\"label\":" << plot_json_string(stop.label) << ",\"rgb\":\"" << hex_rgb(stop.rgb) << "\"}";
    }
    out << "],\"peak_c\":" << number(peaks_c_[active_].value_or(missing))
        << ",\"total_joule_w\":" << number(c.total_joule_w.value_or(missing)) << ",\"rails\":[";
    for (std::size_t i = 0; i < c.rails.size(); ++i) {
        const auto& r = c.rails[i];
        const auto pass = r.passes();
        out << (i ? "," : "") << "{\"rail_name\":" << plot_json_string(r.rail_name)
            << ",\"drop_mV\":" << number(r.drop_mv) << ",\"budget_mV\":" << number(r.budget_mv.value_or(missing))
            << ",\"joule_loss_W\":" << number(r.joule_loss_w)
            << ",\"status\":\"" << (!pass ? "UNASSESSED" : *pass ? "PASS" : "FAIL") << "\"}";
    }
    out << "],\"delta\":";
    if (const auto d = baseline ? delta_from(*baseline) : std::nullopt) {
        out << "{\"baseline_sha256\":" << plot_json_string(baseline->board_.sha256)
            << ",\"peak_c\":" << number(d->peak_c) << ",\"joule_w\":" << number(d->joule_w)
            << ",\"rail_mV\":{";
        bool first = true;
        for (const auto& [name, mv] : d->rail_mv) {
            out << (first ? "" : ",") << plot_json_string(name) << ":" << number(mv);
            first = false;
        }
        out << "}}";
    } else {
        out << "null";
    }
    out << "}";
    return out.str();
}

std::string ThermalIrOverlayEngine::svg() const {
    std::ostringstream out;
    out.imbue(std::locale::classic());
    out << std::setprecision(12);
    const auto& f = frame_;
    const auto scenario = view_.scenario.name + "  " + number(view_.scenario.ambient_c) + " °C";
    const auto title = std::string("SIMULATED   ") + status_name(f.status) + "   " +
                       (view_.quantity == OverlayQuantity::Thermal ? "Thermal" : "IR Drop");
    const auto extra = cases_.size() > 1 ? 48 * ((cases_.size() + 3) / 4) : 0;
    out << R"(<svg xmlns="http://www.w3.org/2000/svg" viewBox="0 0 960 )" << 600 + extra << R"(" role="img">)"
        << "<title>" << title << " · " << xml(scenario) << "</title>"
        << "<desc>" << kThermalDcDisclaimer << "</desc>"
        << R"(<style>svg{color-scheme:light dark}text{font:16px system-ui,sans-serif;font-variant-numeric:tabular-nums;fill:CanvasText}</style>)"
        << R"(<rect width="100%" height="100%" fill="white" style="fill:Canvas"/>)"
        << R"(<text x="32" y="40">)" << title << "</text>"
        << R"(<text x="928" y="40" text-anchor="end">)" << xml(scenario) << "</text>";
    if (extra) {
        out << R"(<g id="scenarios">)";
        for (std::size_t i = 0; i < cases_.size(); ++i) {
            const auto& key = cases_[i].scenario;
            const auto left = 32 + 224 * (i % 4), top = 60 + 48 * (i / 4);
            const bool active = key == view_.scenario;
            out << "<rect x=\"" << left << "\" y=\"" << top
                << R"(" width="208" height="36" rx="18" fill="none" stroke="CanvasText" stroke-width=")"
                << (active ? 3 : 1) << "\"/><text x=\"" << left + 104 << "\" y=\"" << top + 24
                << R"(" text-anchor="middle">)" << (active ? "✓ " : "") << xml(key.name) << "  "
                << number(key.ambient_c) << " °C</text>";
        }
        out << "</g>";
    }
    out << "<g transform=\"translate(0 " << extra << ")\">";
    if (!f.peak) {
        out << R"(<text x="32" y="92">)" << xml(f.reason) << "</text></g></svg>";
        return out.str();
    }
    const auto& c = cases_[active_];
    const auto& peak = *f.peak;
    out << R"(<text x="32" y="84">Peak )" << number(*peak.maximum) << " " << f.unit
        << "  ·  " << number(peak.board.x_mm) << " mm, " << number(peak.board.y_mm) << " mm";
    for (const auto& layer : peak.winners) out << "  ·  " << xml(layer);
    out << "</text>";
    const double aspect = (c.nx * c.dx_mm) / (c.ny * c.dy_mm);
    const double w = std::min(880.0, 376 * aspect) / c.nx;
    const double h = std::min(376.0, 880 / aspect) / c.ny;
    const double left = 480 - c.nx * w / 2, top = 300 - c.ny * h / 2;
    out << R"(<g shape-rendering="crispEdges">)";
    for (std::size_t i = 0; i < f.maximum.size(); ++i) {
        const auto* p = f.rgba.data() + 4 * i;
        if (!p[3]) continue;
        const auto row = i / c.nx;
        out << "<rect x=\"" << left + i % c.nx * w << "\" y=\"" << top + row * h
            << "\" width=\"" << w << "\" height=\"" << h << "\" fill=\""
            << hex_rgb((p[0] << 16) | (p[1] << 8) | p[2]) << "\"/>";
    }
    const double x = left + (display_x(peak.ix, c.nx, view_.bottom) + 0.5) * w;
    const double y = top + (peak.iy + 0.5) * h;
    out << "</g><g id=\"bullseye\" fill=\"none\" transform=\"translate(" << x << " " << y << ")\">"
        << R"(<circle r="12" stroke="black" stroke-width="6"/><circle r="12" stroke="white" stroke-width="3"/>)"
        << R"(<circle r="3" fill="black" stroke="white" stroke-width="2"/></g>)";
    // Use the exact same quantizer as the raster, including flat fields.
    out << R"(<g id="inferno" shape-rendering="crispEdges">)";
    const OverlayScale range{f.legend.front().value, f.legend.back().value};
    for (int i = 0; i < 256; ++i) {
        const auto v = std::lerp(range.low, range.high, i / 255.0);
        out << "<rect x=\"" << 96 + 3 * i << "\" y=\"520\" width=\"3\" height=\"16\" fill=\""
            << hex_rgb(colour(v, range)) << "\"/>";
    }
    out << "</g>";
    for (std::size_t i = 0; i < f.legend.size(); ++i) {
        const auto tick = 96 + 192 * i;
        out << "<path d=\"M" << tick << " 538v8\" stroke=\"CanvasText\"/>"
            << "<text x=\"" << tick << "\" y=\"572\" text-anchor=\"middle\">" << f.legend[i].label << "</text>";
    }
    out << "</g></svg>";
    return out.str();
}

}  // namespace kr
