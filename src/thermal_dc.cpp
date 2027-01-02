// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#include "kr/thermal_dc.hpp"
#include "kr/thermal_bci_rom_fmu_idf.hpp"
#include <stdexcept>
#include "kr/thermal_validation.hpp"
#include "kr/operating_power.hpp"
#include "kr/board_workflow_checks.hpp"

#include "apple_vector.hpp"

#include <algorithm>
#include <array>
#include <bit>
#include <cmath>
#include <cstdint>
#include <iomanip>
#include <limits>
#include <locale>
#include <map>
#include <memory>
#include <numeric>
#include <queue>
#include <set>
#include <sstream>
#include <string>
#include <utility>
#include <vector>

namespace kr {

namespace {

constexpr double kPi = 3.14159265358979323846;
constexpr double kUmToM = 1e-6;
constexpr double kUm2ToMm2 = 1e-6;
constexpr double kM2ToMm2 = 1e6;
constexpr double kCapScaleNm2PerMm2 = 1e9;
constexpr std::int64_t kInfCap = (std::int64_t{1} << 58);

constexpr std::uint8_t kPrimTrack = 1u << 0;
constexpr std::uint8_t kPrimPour = 1u << 1;
constexpr std::uint8_t kPrimPad = 1u << 2;
constexpr std::uint8_t kPrimVia = 1u << 3;
constexpr std::uint8_t kTrackJunction = 1u << 4;

bool is_finite_pos(double v) { return std::isfinite(v) && v > 0.0; }
bool is_finite_nonneg(double v) { return std::isfinite(v) && v >= 0.0; }

// ---------------------------------------------------------------------------
// Locale-independent JSON helpers (always imbued with std::locale::classic())
// ---------------------------------------------------------------------------

std::string json_escape(std::string_view s) {
    std::ostringstream o;
    o.imbue(std::locale::classic());
    o << '"';
    for (unsigned char c : s) {
        if (c == '"' || c == '\\') {
            o << '\\' << static_cast<char>(c);
        } else if (c == '\n') {
            o << "\\n";
        } else if (c == '\r') {
            o << "\\r";
        } else if (c == '\t') {
            o << "\\t";
        } else if (c < 0x20u) {
            o << "\\u" << std::hex << std::setw(4) << std::setfill('0')
              << static_cast<int>(c) << std::dec;
        } else {
            o << static_cast<char>(c);
        }
    }
    o << '"';
    return o.str();
}

std::string json_num(double v, int sig_digits = 9) {
    if (!std::isfinite(v)) return "null";
    if (std::abs(v) < 1e-15) v = 0.0;
    std::ostringstream o;
    o.imbue(std::locale::classic());
    o << std::setprecision(sig_digits) << v;
    std::string s = o.str();
    if (s == "-0") s = "0";
    return s;
}

// ---------------------------------------------------------------------------
// Grid specification and indexing
// ---------------------------------------------------------------------------

struct GridSpec {
    Box domain_um;
    double cell_size_um = 0.0;
    double dx_um = 0.0;
    double dy_um = 0.0;
    double dx_m = 0.0;
    double dy_m = 0.0;
    int nx = 0;
    int ny = 0;
    int num_layers = 0;

    std::size_t total_cells() const {
        return static_cast<std::size_t>(num_layers) *
               static_cast<std::size_t>(ny) *
               static_cast<std::size_t>(nx);
    }

    std::size_t cell_index(int l, int ix, int iy) const {
        return (static_cast<std::size_t>(l) * static_cast<std::size_t>(ny) +
                static_cast<std::size_t>(iy)) *
                   static_cast<std::size_t>(nx) +
               static_cast<std::size_t>(ix);
    }

    Vec2 cell_center_um(int ix, int iy) const {
        return {
            domain_um.x0 + (static_cast<double>(ix) + 0.5) * dx_um,
            domain_um.y0 + (static_cast<double>(iy) + 0.5) * dy_um,
        };
    }

    // Use the same boundary for adjacent cells. End the last cell at the exact board edge.
    double footprint_overlap_um2(int ix, int iy, const Box& box) const {
        const double x0 = domain_um.x0 + ix * dx_um;
        const double y0 = domain_um.y0 + iy * dy_um;
        const double x1 = ix + 1 == nx ? domain_um.x1 : domain_um.x0 + (ix + 1) * dx_um;
        const double y1 = iy + 1 == ny ? domain_um.y1 : domain_um.y0 + (iy + 1) * dy_um;
        const double ox = std::min(x1, box.x1) - std::max(x0, box.x0);
        const double oy = std::min(y1, box.y1) - std::max(y0, box.y0);
        return ox > 0.0 && oy > 0.0 ? ox * oy : 0.0;
    }

    int clamp_ix(double x_um) const {
        const int ix = static_cast<int>(std::floor((x_um - domain_um.x0) / dx_um));
        return std::clamp(ix, 0, nx - 1);
    }

    int clamp_iy(double y_um) const {
        const int iy = static_cast<int>(std::floor((y_um - domain_um.y0) / dy_um));
        return std::clamp(iy, 0, ny - 1);
    }
};

std::vector<int> compute_dielectric_sublayers(
    const ThermalDcStackup& stackup,
    const ThermalDcOptions& opt) {
    const int L = stackup.num_layers();
    if (L <= 1) return {};
    const std::size_t n_diel = std::min(
        static_cast<std::size_t>(L - 1), stackup.dielectric_um.size());
    std::vector<int> counts(n_diel, 0);
    if (opt.max_dielectric_sublayers <= 0 || !is_finite_pos(opt.dielectric_sublayer_threshold_um)) {
        return counts;
    }
    const double max_steps = static_cast<double>(opt.max_dielectric_sublayers + 1);
    for (std::size_t l = 0; l < n_diel; ++l) {
        const double t_um = stackup.dielectric_um[l];
        if (t_um > opt.dielectric_sublayer_threshold_um) {
            const double steps_d = std::min(
                max_steps, std::ceil(t_um / opt.dielectric_sublayer_threshold_um));
            const int n_steps = std::max(1, static_cast<int>(steps_d));
            counts[l] = n_steps - 1;
        }
    }
    return counts;
}

std::vector<DielectricSublayerRef> dielectric_sublayer_reference_table() {
    // Measured on Item 150's finest verification grids (0.10 mm thick disc, 0.25 mm plate).
    return {
        {0, -14.601, -1.677, -1.194},
        {1, -6.430, -1.290, -1.704},
        {2, -3.616, -1.214, -1.803},
        {3, -2.338, -1.187, -1.837},
    };
}

double surface_length_m(BoardOrientation orientation, const GridSpec& grid) {
    constexpr double kNaN = std::numeric_limits<double>::quiet_NaN();
    if (grid.nx <= 0 || grid.ny <= 0 || !(grid.dx_m > 0.0) || !(grid.dy_m > 0.0)) {
        return kNaN;
    }
    const double width = grid.dx_m * grid.nx;
    const double height = grid.dy_m * grid.ny;
    if (orientation == BoardOrientation::Vertical) return height;
    if (orientation == BoardOrientation::TopUp || orientation == BoardOrientation::TopDown) {
        return width * height / (2.0 * (width + height));
    }
    return kNaN;
}

void init_surface_assumptions(
    ThermalDcAssumptions& a,
    const ThermalDcOptions& opt,
    const GridSpec* grid = nullptr) {
    if (!opt.surface_loss) return;
    constexpr double kNaN = std::numeric_limits<double>::quiet_NaN();
    a.film_coeff_w_m2k = kNaN;
    a.film_coeff_top_w_m2k = kNaN;
    a.film_coeff_bot_w_m2k = kNaN;
    auto& loss = a.surface_loss.emplace();
    loss.model = *opt.surface_loss;
    loss.length_m = grid != nullptr ? surface_length_m(loss.model.orientation, *grid) : kNaN;
    loss.top = {kNaN, kNaN, kNaN};
    loss.bottom = {kNaN, kNaN, kNaN};
    loss.rounds = 0;
    loss.residual_c = kNaN;
    if (std::isfinite(loss.model.air_speed_m_s) && loss.model.air_speed_m_s > 0.0) {
        a.forced_air = init_forced_air_report(
            loss.model.air_speed_m_s,
            loss.model.air_angle_deg,
            loss.model.air_channel_height_m,
            loss.model.convection_mode);
    }
}

ThermalDcAssumptions make_assumptions(
    const ThermalDcBoard& board,
    const GridSpec& grid,
    const ThermalDcOptions& opt,
    const std::vector<StillAirScopeExclusion>* precomputed_exclusions = nullptr) {
    ThermalDcAssumptions a;
    a.disclaimer = kThermalDcDisclaimer;
    a.film_coeff_w_m2k = board.materials.film_coeff_w_m2k;
    a.film_coeff_top_w_m2k = board.materials.effective_film_top();
    a.film_coeff_bot_w_m2k = board.materials.effective_film_bot();
    a.ambient_c = board.materials.ambient_c;
    a.via_plating_um = board.materials.via_plating_um;
    a.layer_names = board.stackup.layer_names;
    a.layer_thickness_um = board.stackup.layer_thickness_um;
    a.dielectric_um = board.stackup.dielectric_um;
    a.cell_size_um = grid.cell_size_um;
    a.dx_um = grid.dx_um;
    a.dy_um = grid.dy_um;
    a.nx = grid.nx;
    a.ny = grid.ny;
    a.num_layers = grid.num_layers;
    a.domain_um = grid.domain_um;
    a.max_dielectric_sublayers = opt.max_dielectric_sublayers;
    a.dielectric_sublayer_threshold_um = opt.dielectric_sublayer_threshold_um;
    a.dielectric_sublayers = compute_dielectric_sublayers(board.stackup, opt);
    int total_sheets = grid.num_layers;
    for (int m : a.dielectric_sublayers) total_sheets += m;
    a.total_thermal_sheets = total_sheets;
    a.dielectric_sublayer_reference = dielectric_sublayer_reference_table();
    a.grid_pitch_disclosure = format_grid_pitch_disclosure(grid.dx_um, grid.dy_um);
    if (opt.model_via_kind_and_fill) {
        std::set<std::string> notes;
        for (const auto& via : board.vias) {
            const auto bd = compute_via_barrel_conduction(
                via.via_type, via.drill_um, via.plating_um, via.filled,
                via.bore_fill_k_w_mk, via.bore_fill_sigma_s_m, board.materials);
            if (bd.used_nonstandard_plating_assumption && !bd.assumption_note.empty()) {
                notes.insert(bd.assumption_note);
            }
        }
        a.nonstandard_assumptions.assign(notes.begin(), notes.end());
    }
    init_surface_assumptions(a, opt, &grid);
    if (precomputed_exclusions != nullptr) {
        a.still_air_exclusions = *precomputed_exclusions;
    } else if (opt.surface_loss && opt.surface_loss->air_speed_m_s == 0.0) {
        a.still_air_exclusions = check_still_air_model_scope(board, opt).exclusions;
    }
    return a;
}

Box compute_board_domain(const ThermalDcBoard& board) {
    if (!board.domain_um.empty()) return board.domain_um;
    Box b;
    for (const auto& tr : board.tracks) {
        const double r = std::max(0.0, 0.5 * tr.width_um);
        b.add(Vec2{tr.start_um.x - r, tr.start_um.y - r});
        b.add(Vec2{tr.start_um.x + r, tr.start_um.y + r});
        b.add(Vec2{tr.end_um.x - r, tr.end_um.y - r});
        b.add(Vec2{tr.end_um.x + r, tr.end_um.y + r});
    }
    for (const auto& pour : board.pours) {
        for (const auto& p : pour.outline_um) b.add(p);
    }
    for (const auto& pad : board.pads) {
        b.add(pad.shape_um.bbox());
        b.add(pad.center_um);
    }
    for (const auto& via : board.vias) {
        const double r = 0.5 * std::max(via.diameter_um, via.drill_um);
        b.add(Vec2{via.pos_um.x - r, via.pos_um.y - r});
        b.add(Vec2{via.pos_um.x + r, via.pos_um.y + r});
    }
    for (const auto& hs : board.heat_sources) {
        b.add(hs.footprint_um);
    }
    for (const auto& ft : board.fixed_temps) {
        b.add(ft.region_um);
    }
    return b;
}

bool validate_board_and_build_grid(
    const ThermalDcBoard& board,
    const ThermalDcOptions& opt,
    GridSpec& out_grid,
    std::string& out_error) {
    const int L = board.stackup.num_layers();
    if (L <= 0) {
        out_error = "stackup must have at least one copper layer";
        return false;
    }
    for (int l = 0; l < L; ++l) {
        if (!is_finite_pos(board.stackup.layer_thickness_um[static_cast<std::size_t>(l)])) {
            out_error = "all copper layer thicknesses must be finite and positive";
            return false;
        }
    }
    if (L > 1) {
        if (static_cast<int>(board.stackup.dielectric_um.size()) != L - 1) {
            out_error = "stackup dielectric_um must have length num_layers - 1";
            return false;
        }
        for (int l = 0; l < L - 1; ++l) {
            if (!is_finite_pos(board.stackup.dielectric_um[static_cast<std::size_t>(l)])) {
                out_error = "all dielectric thicknesses must be finite and positive";
                return false;
            }
        }
    }
    const auto& m = board.materials;
    if (!is_finite_pos(m.copper_sigma_20c_s_m) || !std::isfinite(m.copper_alpha_per_c) ||
        !is_finite_pos(m.copper_k_w_mk) || !is_finite_pos(m.fr4_k_through_w_mk) ||
        !is_finite_nonneg(m.fr4_k_inplane_w_mk) || !is_finite_pos(m.via_plating_um) ||
        !is_finite_nonneg(m.effective_film_top()) || !is_finite_nonneg(m.effective_film_bot()) ||
        !std::isfinite(m.ambient_c)) {
        out_error = "material constants contain invalid or non-finite values";
        return false;
    }
    if (!is_finite_pos(opt.cell_size_um)) {
        out_error = "cell_size_um must be finite and positive";
        return false;
    }
    if (opt.cancelled && opt.cancelled()) {
        out_error = "solver canceled";
        return false;
    }
    if (opt.geometric_multigrid && opt.aggregation_multigrid) {
        out_error = "select only one multigrid method";
        return false;
    }
    if (opt.max_pcg_iters < 1 || !is_finite_nonneg(opt.pcg_rtol) ||
        !is_finite_nonneg(opt.pcg_atol)) {
        out_error = "invalid PCG tolerance or iteration limit";
        return false;
    }
    if (opt.max_cells_per_layer <= 0) {
        out_error = "max_cells_per_layer must be positive";
        return false;
    }
    if (opt.max_dielectric_sublayers < 0 || opt.max_dielectric_sublayers > 16) {
        out_error = "max_dielectric_sublayers must be in [0, 16]";
        return false;
    }
    if (!is_finite_pos(opt.dielectric_sublayer_threshold_um)) {
        out_error = "dielectric_sublayer_threshold_um must be finite and positive";
        return false;
    }

    const Box dom = compute_board_domain(board);
    if (dom.empty()) {
        out_error = "board has an empty spatial domain";
        return false;
    }
    const double lx = dom.x1 - dom.x0;
    const double ly = dom.y1 - dom.y0;
    if (!is_finite_pos(lx) || !is_finite_pos(ly)) {
        out_error = "board domain must have positive width and height";
        return false;
    }

    double cs = opt.cell_size_um;
    if (lx / cs > std::numeric_limits<int>::max() || ly / cs > std::numeric_limits<int>::max()) {
        out_error = "grid dimension exceeds the index limit";
        return false;
    }
    int nx = std::max(1, static_cast<int>(std::llround(lx / cs)));
    int ny = std::max(1, static_cast<int>(std::llround(ly / cs)));
    if (static_cast<std::int64_t>(nx) * static_cast<std::int64_t>(ny) > opt.max_cells_per_layer) {
        if (!opt.auto_coarsen) {
            out_error = "requested grid exceeds max_cells_per_layer";
            return false;
        }
        const double scale = std::sqrt(
            (static_cast<double>(nx) * static_cast<double>(ny)) /
            static_cast<double>(opt.max_cells_per_layer));
        cs *= scale * 1.01;
        nx = std::max(1, static_cast<int>(std::floor(lx / cs)));
        ny = std::max(1, static_cast<int>(std::floor(ly / cs)));
        while (static_cast<std::int64_t>(nx) * static_cast<std::int64_t>(ny) >
               opt.max_cells_per_layer) {
            if (nx >= ny && nx > 1) {
                --nx;
            } else if (ny > 1) {
                --ny;
            } else {
                break;
            }
        }
    }

    std::int64_t sheets = L;
    for (int count : compute_dielectric_sublayers(board.stackup, opt)) sheets += count;
    if (static_cast<std::int64_t>(nx) * ny > std::numeric_limits<int>::max() / sheets) {
        out_error = "grid size exceeds the index limit";
        return false;
    }
    out_grid.domain_um = dom;
    out_grid.cell_size_um = cs;
    out_grid.nx = nx;
    out_grid.ny = ny;
    out_grid.num_layers = L;
    out_grid.dx_um = lx / static_cast<double>(nx);
    out_grid.dy_um = ly / static_cast<double>(ny);
    out_grid.dx_m = out_grid.dx_um * kUmToM;
    out_grid.dy_m = out_grid.dy_um * kUmToM;
    return true;
}

// ---------------------------------------------------------------------------
// Geometry & rasterization helpers (deterministic 4x4 sub-cell bitmask union)
// ---------------------------------------------------------------------------

bool point_in_pour(Vec2 p, const CopperPour& pour) {
    if (pour.outline_um.size() < 3) return false;
    if (!point_in_polygon(p, pour.outline_um) &&
        dist_point_polyline_closed(p, pour.outline_um) > kZeroGap) {
        return false;
    }
    for (const auto& mask : pour.exclusions) {
        if (point_in_shape(p, mask)) return false;
    }
    for (const auto& hole : pour.holes_um) {
        if (hole.size() >= 3 && point_in_polygon(p, hole)) {
            return false;
        }
    }
    return true;
}

std::pair<int, int> pad_layer_span(const CopperPad& pad, int num_layers) {
    if (pad.top_layer >= 0 && pad.bot_layer >= pad.top_layer) {
        const int lo = std::clamp(pad.top_layer, 0, num_layers - 1);
        const int hi = std::clamp(pad.bot_layer, 0, num_layers - 1);
        return {lo, hi};
    }
    const int l = std::clamp(pad.layer, 0, num_layers - 1);
    return {l, l};
}

bool segment_hits_box(Vec2 a, Vec2 b, const Box& box, double radius) {
    const Box inflated = box.inflated(radius);
    if (inflated.contains(a) || inflated.contains(b)) return true;
    const Vec2 c0{box.x0, box.y0};
    const Vec2 c1{box.x1, box.y0};
    const Vec2 c2{box.x1, box.y1};
    const Vec2 c3{box.x0, box.y1};
    if (segments_intersect(a, b, c0, c1) || segments_intersect(a, b, c1, c2) ||
        segments_intersect(a, b, c2, c3) || segments_intersect(a, b, c3, c0)) {
        return true;
    }
    const double r_lim = radius + kZeroGap;
    return dist_segment_segment(a, b, c0, c1) <= r_lim ||
           dist_segment_segment(a, b, c1, c2) <= r_lim ||
           dist_segment_segment(a, b, c2, c3) <= r_lim ||
           dist_segment_segment(a, b, c3, c0) <= r_lim;
}

struct RasterizedCopper {
    std::vector<double> fill;               // [0, 1] per (l, iy, ix)
    std::vector<std::uint8_t> prim_mask;    // bitmask of kPrim*
    std::vector<int> track_idx;             // first track covering cell (-1 if none)
    std::vector<int> pour_idx;              // first pour covering cell (-1 if none)
    std::vector<int> pad_idx;               // first pad covering cell (-1 if none)
    std::vector<std::vector<std::size_t>> pad_cells;   // indexed by board.pads index
    std::vector<std::vector<std::size_t>> via_cells;   // indexed by board.vias index (layer-sorted)
};

RasterizedCopper rasterize_copper(
    const ThermalDcBoard& board,
    const GridSpec& grid,
    bool filter_net,
    std::string_view net_name) {
    const std::size_t n_cells = grid.total_cells();
    std::vector<std::uint16_t> submask(n_cells, std::uint16_t{0});
    std::vector<double> min_fill(n_cells, 0.0);

    RasterizedCopper out;
    out.fill.assign(n_cells, 0.0);
    out.prim_mask.assign(n_cells, std::uint8_t{0});
    out.track_idx.assign(n_cells, -1);
    out.pour_idx.assign(n_cells, -1);
    out.pad_idx.assign(n_cells, -1);
    out.pad_cells.resize(board.pads.size());
    out.via_cells.resize(board.vias.size());

    auto box_to_cell_range = [&](const Box& b, int& ix0, int& ix1, int& iy0, int& iy1) -> bool {
        if (b.empty()) return false;
        if (b.x1 < grid.domain_um.x0 || b.x0 > grid.domain_um.x1 ||
            b.y1 < grid.domain_um.y0 || b.y0 > grid.domain_um.y1) {
            return false;
        }
        ix0 = std::clamp(static_cast<int>(std::floor((b.x0 - grid.domain_um.x0) / grid.dx_um)),
                         0, grid.nx - 1);
        ix1 = std::clamp(static_cast<int>(std::floor((b.x1 - grid.domain_um.x0) / grid.dx_um)),
                         0, grid.nx - 1);
        iy0 = std::clamp(static_cast<int>(std::floor((b.y0 - grid.domain_um.y0) / grid.dy_um)),
                         0, grid.ny - 1);
        iy1 = std::clamp(static_cast<int>(std::floor((b.y1 - grid.domain_um.y0) / grid.dy_um)),
                         0, grid.ny - 1);
        return ix0 <= ix1 && iy0 <= iy1;
    };

    auto sub_point = [&](int ix, int iy, int sx, int sy) -> Vec2 {
        return {
            grid.domain_um.x0 + (static_cast<double>(ix) + (static_cast<double>(sx) + 0.5) * 0.25) * grid.dx_um,
            grid.domain_um.y0 + (static_cast<double>(iy) + (static_cast<double>(sy) + 0.5) * 0.25) * grid.dy_um,
        };
    };

    // 1. Pours
    for (std::size_t pi = 0; pi < board.pours.size(); ++pi) {
        const auto& pour = board.pours[pi];
        if (filter_net && pour.net != net_name) continue;
        if (pour.layer < 0 || pour.layer >= grid.num_layers) continue;
        if (pour.outline_um.size() < 3) continue;
        Box bb;
        for (const auto& p : pour.outline_um) bb.add(p);
        int ix0 = 0, ix1 = -1, iy0 = 0, iy1 = -1;
        if (!box_to_cell_range(bb, ix0, ix1, iy0, iy1)) continue;
        for (int iy = iy0; iy <= iy1; ++iy) {
            for (int ix = ix0; ix <= ix1; ++ix) {
                std::uint16_t m = 0;
                for (int sy = 0; sy < 4; ++sy) {
                    for (int sx = 0; sx < 4; ++sx) {
                        if (point_in_pour(sub_point(ix, iy, sx, sy), pour)) {
                            m |= static_cast<std::uint16_t>(1u << (sy * 4 + sx));
                        }
                    }
                }
                if (m != 0u) {
                    const std::size_t idx = grid.cell_index(pour.layer, ix, iy);
                    submask[idx] |= m;
                    out.prim_mask[idx] |= kPrimPour;
                    if (out.pour_idx[idx] < 0) out.pour_idx[idx] = static_cast<int>(pi);
                }
            }
        }
    }

    // 2. Tracks
    for (std::size_t ti = 0; ti < board.tracks.size(); ++ti) {
        const auto& tr = board.tracks[ti];
        if (filter_net && tr.net != net_name) continue;
        if (tr.layer < 0 || tr.layer >= grid.num_layers) continue;
        if (!is_finite_pos(tr.width_um)) continue;
        const double half_w = 0.5 * tr.width_um;
        Box bb;
        bb.add(tr.start_um);
        bb.add(tr.end_um);
        bb = bb.inflated(half_w + kZeroGap);
        int ix0 = 0, ix1 = -1, iy0 = 0, iy1 = -1;
        if (!box_to_cell_range(bb, ix0, ix1, iy0, iy1)) continue;
        const double thin_floor =
            std::clamp(tr.width_um / std::min(grid.dx_um, grid.dy_um), 1.0 / 16.0, 1.0);
        for (int iy = iy0; iy <= iy1; ++iy) {
            for (int ix = ix0; ix <= ix1; ++ix) {
                std::uint16_t m = 0;
                for (int sy = 0; sy < 4; ++sy) {
                    for (int sx = 0; sx < 4; ++sx) {
                        if (dist_point_segment(sub_point(ix, iy, sx, sy), tr.start_um, tr.end_um) <=
                            half_w + kZeroGap) {
                            m |= static_cast<std::uint16_t>(1u << (sy * 4 + sx));
                        }
                    }
                }
                const std::size_t idx = grid.cell_index(tr.layer, ix, iy);
                if (m != 0u) {
                    submask[idx] |= m;
                    out.prim_mask[idx] |= kPrimTrack;
                    if (out.track_idx[idx] < 0) out.track_idx[idx] = static_cast<int>(ti);
                    else out.prim_mask[idx] |= kTrackJunction;
                } else {
                    const Box cell_box{
                        grid.domain_um.x0 + static_cast<double>(ix) * grid.dx_um,
                        grid.domain_um.y0 + static_cast<double>(iy) * grid.dy_um,
                        grid.domain_um.x0 + static_cast<double>(ix + 1) * grid.dx_um,
                        grid.domain_um.y0 + static_cast<double>(iy + 1) * grid.dy_um,
                    };
                    if (segment_hits_box(tr.start_um, tr.end_um, cell_box, 0.0)) {
                        min_fill[idx] = std::max(min_fill[idx], thin_floor);
                        out.prim_mask[idx] |= kPrimTrack;
                        if (out.track_idx[idx] < 0) out.track_idx[idx] = static_cast<int>(ti);
                        else out.prim_mask[idx] |= kTrackJunction;
                    }
                }
            }
        }
    }

    // 3. Pads
    for (std::size_t pi = 0; pi < board.pads.size(); ++pi) {
        const auto& pad = board.pads[pi];
        if (filter_net && pad.net != net_name) continue;
        const auto [lo_l, hi_l] = pad_layer_span(pad, grid.num_layers);
        const Box bb = pad.shape_um.bbox().empty()
                           ? Box{pad.center_um.x, pad.center_um.y, pad.center_um.x, pad.center_um.y}
                           : pad.shape_um.bbox();
        int ix0 = 0, ix1 = -1, iy0 = 0, iy1 = -1;
        const bool has_range = box_to_cell_range(bb, ix0, ix1, iy0, iy1);
        for (int l = lo_l; l <= hi_l; ++l) {
            bool any_hit = false;
            if (has_range && !pad.shape_um.bbox().empty()) {
                for (int iy = iy0; iy <= iy1; ++iy) {
                    for (int ix = ix0; ix <= ix1; ++ix) {
                        std::uint16_t m = 0;
                        for (int sy = 0; sy < 4; ++sy) {
                            for (int sx = 0; sx < 4; ++sx) {
                                const Vec2 sp = sub_point(ix, iy, sx, sy);
                                if (point_in_shape(sp, pad.shape_um) ||
                                    dist_point_shape(sp, pad.shape_um) <= kZeroGap) {
                                    m |= static_cast<std::uint16_t>(1u << (sy * 4 + sx));
                                }
                            }
                        }
                        if (m != 0u) {
                            any_hit = true;
                            const std::size_t idx = grid.cell_index(l, ix, iy);
                            submask[idx] |= m;
                            out.prim_mask[idx] |= kPrimPad;
                            if (out.pad_idx[idx] < 0) out.pad_idx[idx] = static_cast<int>(pi);
                            out.pad_cells[pi].push_back(idx);
                        }
                    }
                }
            }
            if (!any_hit && grid.domain_um.contains(pad.center_um)) {
                const int ix = grid.clamp_ix(pad.center_um.x);
                const int iy = grid.clamp_iy(pad.center_um.y);
                const std::size_t idx = grid.cell_index(l, ix, iy);
                min_fill[idx] = std::max(min_fill[idx], 1.0 / 16.0);
                out.prim_mask[idx] |= kPrimPad;
                if (out.pad_idx[idx] < 0) out.pad_idx[idx] = static_cast<int>(pi);
                out.pad_cells[pi].push_back(idx);
            }
        }
        std::sort(out.pad_cells[pi].begin(), out.pad_cells[pi].end());
        out.pad_cells[pi].erase(
            std::unique(out.pad_cells[pi].begin(), out.pad_cells[pi].end()),
            out.pad_cells[pi].end());
    }

    // 4. Vias
    for (std::size_t vi = 0; vi < board.vias.size(); ++vi) {
        const auto& via = board.vias[vi];
        if (filter_net && via.net != net_name) continue;
        const int lo_l = std::clamp(std::min(via.top_layer, via.bot_layer), 0, grid.num_layers - 1);
        const int hi_l = std::clamp(std::max(via.top_layer, via.bot_layer), 0, grid.num_layers - 1);
        const double radius = 0.5 * std::max(via.diameter_um, via.drill_um);
        const Box bb{
            via.pos_um.x - radius, via.pos_um.y - radius,
            via.pos_um.x + radius, via.pos_um.y + radius};
        int ix0 = 0, ix1 = -1, iy0 = 0, iy1 = -1;
        const bool has_range = box_to_cell_range(bb, ix0, ix1, iy0, iy1);
        const bool center_in = grid.domain_um.contains(via.pos_um);
        const int c_ix = grid.clamp_ix(via.pos_um.x);
        const int c_iy = grid.clamp_iy(via.pos_um.y);

        for (int l = lo_l; l <= hi_l; ++l) {
            bool any_hit = false;
            if (has_range && radius > 0.0) {
                for (int iy = iy0; iy <= iy1; ++iy) {
                    for (int ix = ix0; ix <= ix1; ++ix) {
                        std::uint16_t m = 0;
                        for (int sy = 0; sy < 4; ++sy) {
                            for (int sx = 0; sx < 4; ++sx) {
                                if (norm(sub_point(ix, iy, sx, sy) - via.pos_um) <=
                                    radius + kZeroGap) {
                                    m |= static_cast<std::uint16_t>(1u << (sy * 4 + sx));
                                }
                            }
                        }
                        if (m != 0u) {
                            any_hit = true;
                            const std::size_t idx = grid.cell_index(l, ix, iy);
                            submask[idx] |= m;
                            out.prim_mask[idx] |= kPrimVia;
                            out.via_cells[vi].push_back(idx);
                        }
                    }
                }
            }
            if (!any_hit && center_in) {
                const std::size_t idx = grid.cell_index(l, c_ix, c_iy);
                min_fill[idx] = std::max(min_fill[idx], 1.0 / 16.0);
                out.prim_mask[idx] |= kPrimVia;
                out.via_cells[vi].push_back(idx);
            } else if (center_in) {
                const std::size_t idx = grid.cell_index(l, c_ix, c_iy);
                if (submask[idx] == 0u) min_fill[idx] = std::max(min_fill[idx], 1.0 / 16.0);
                out.prim_mask[idx] |= kPrimVia;
                out.via_cells[vi].push_back(idx);
            }
        }
        std::sort(out.via_cells[vi].begin(), out.via_cells[vi].end());
        out.via_cells[vi].erase(
            std::unique(out.via_cells[vi].begin(), out.via_cells[vi].end()),
            out.via_cells[vi].end());
    }

    for (std::size_t i = 0; i < n_cells; ++i) {
        const double frac = static_cast<double>(std::popcount(submask[i])) / 16.0;
        out.fill[i] = std::max(frac, min_fill[i]);
    }
    return out;
}

// ---------------------------------------------------------------------------
// Deterministic CSR sparse SPD matrix & Jacobi-preconditioned Conjugate Gradient
// ---------------------------------------------------------------------------

struct SymEdge {
    std::size_t u = 0;
    std::size_t v = 0;
    double g = 0.0;
};

struct CsrMatrix {
    std::size_t n = 0;
    std::vector<std::size_t> row_ptr;
    std::vector<std::size_t> col_idx;
    std::vector<double> values;
    std::vector<double> diag;
};

struct PcgResult {
    int iters = 0;
    double rel_residual = 0.0;
    bool converged = false;
    int levels = 0;
    bool cancelled = false;
};

CsrMatrix build_spd_csr(
    std::size_t n,
    const std::vector<SymEdge>& edges,
    const std::vector<double>& diag_shunt,
    const std::vector<std::uint8_t>& dirichlet_mask,
    const std::vector<double>& dirichlet_val,
    std::vector<double>& rhs) {
    struct RowEntry {
        std::size_t col = 0;
        double val = 0.0;
    };
    std::vector<std::vector<RowEntry>> rows(n);
    std::vector<double> diag(n, 0.0);

    for (std::size_t i = 0; i < n; ++i) {
        if (dirichlet_mask[i] != 0u) {
            diag[i] = 1.0;
            rhs[i] = dirichlet_val[i];
        } else {
            diag[i] = diag_shunt[i];
        }
    }

    for (const auto& e : edges) {
        if (e.u == e.v || e.g <= 0.0) continue;
        const bool du = (dirichlet_mask[e.u] != 0u);
        const bool dv = (dirichlet_mask[e.v] != 0u);
        if (!du && !dv) {
            diag[e.u] += e.g;
            diag[e.v] += e.g;
            rows[e.u].push_back({e.v, -e.g});
            rows[e.v].push_back({e.u, -e.g});
        } else if (du && !dv) {
            diag[e.v] += e.g;
            rhs[e.v] += e.g * dirichlet_val[e.u];
        } else if (!du && dv) {
            diag[e.u] += e.g;
            rhs[e.u] += e.g * dirichlet_val[e.v];
        }
    }

    CsrMatrix A;
    A.n = n;
    A.row_ptr.resize(n + 1, 0);
    A.diag.assign(n, 0.0);

    for (std::size_t i = 0; i < n; ++i) {
        auto& r = rows[i];
        r.push_back({i, diag[i]});
        std::stable_sort(r.begin(), r.end(), [](const RowEntry& a, const RowEntry& b) {
            return a.col < b.col;
        });
        // Merge duplicate columns deterministically.
        std::size_t write = 0;
        for (std::size_t k = 0; k < r.size(); ++k) {
            if (write > 0 && r[write - 1].col == r[k].col) {
                r[write - 1].val += r[k].val;
            } else {
                r[write++] = r[k];
            }
        }
        r.resize(write);
        A.row_ptr[i + 1] = A.row_ptr[i] + r.size();
        A.diag[i] = diag[i];
    }

    const std::size_t nnz = A.row_ptr[n];
    A.col_idx.reserve(nnz);
    A.values.reserve(nnz);
    for (std::size_t i = 0; i < n; ++i) {
        for (const auto& entry : rows[i]) {
            A.col_idx.push_back(entry.col);
            A.values.push_back(entry.val);
        }
    }
    return A;
}

void spmv(const CsrMatrix& A, const std::vector<double>& x, std::vector<double>& y) {
    for (std::size_t i = 0; i < A.n; ++i) {
        double sum = 0.0;
        const std::size_t begin = A.row_ptr[i];
        const std::size_t end = A.row_ptr[i + 1];
        for (std::size_t k = begin; k < end; ++k) {
            sum += A.values[k] * x[A.col_idx[k]];
        }
        y[i] = sum;
    }
}

double vec_dot(const std::vector<double>& a, const std::vector<double>& b) {
    double sum = 0.0;
    const std::size_t n = a.size();
    for (std::size_t i = 0; i < n; ++i) {
        sum += a[i] * b[i];
    }
    return sum;
}

// Group rows by conductance or by 2 x 2 squares on each layer.
// P copies one correction to those cells. P^T adds their residuals.
// Opposite Gauss-Seidel sweeps keep the V-cycle symmetric for PCG.
struct GridCycle {
    CsrMatrix coarse;
    std::vector<std::size_t> parent;
    std::vector<double> rhs, error;
    std::unique_ptr<GridCycle> next;
#if defined(KR_APPLE_CPU_TRIAL) && defined(__APPLE__) && defined(__aarch64__)
    std::vector<vDSP_Length> gather;
#endif

    // Pair each free row with its strongest free neighbor. If none is free,
    // use the group of the strongest neighbor. Column order breaks ties.
    std::size_t aggregate(const CsrMatrix& a) {
        std::size_t count = 0;
        for (std::size_t i = 0; i < a.n; ++i) {
            if (parent[i] != a.n) continue;
            const auto end = a.row_ptr[i + 1];
            std::size_t best = end, assigned = end;
            for (auto k = a.row_ptr[i]; k < end; ++k) {
                const auto j = a.col_idx[k];
                if (i == j) continue;
                // Off-diagonal entries are negative conductances.
                auto& edge = parent[j] == a.n ? best : assigned;
                if (edge == end || a.values[k] < a.values[edge]) edge = k;
            }
            if (best != end) {
                parent[i] = parent[a.col_idx[best]] = count++;
            } else if (assigned != end) {
                parent[i] = parent[a.col_idx[assigned]];
            }
        }
        return count;
    }

    int build(const CsrMatrix& a, std::size_t nx, std::size_t ny, std::size_t layers,
              const std::vector<std::size_t>* cells, const ThermalDcOptions& opt) {
        if (opt.cancelled && opt.cancelled()) return 0;
        if (a.n <= 16 || (!opt.aggregation_multigrid && nx == 1 && ny == 1)) return 1;
        const auto cx = (nx + 1) / 2, cy = (ny + 1) / 2;
        std::vector<std::size_t> ids;
        parent.resize(a.n, a.n);
        std::size_t n = 0;
        if (opt.aggregation_multigrid) {
            n = aggregate(a);
        } else {
            std::vector<std::size_t> index(cx * cy * layers, a.n);
            for (std::size_t i = 0; i < a.n; ++i) {
                // The first sweep solves isolated rows and fixed values exactly.
                if (a.row_ptr[i + 1] - a.row_ptr[i] == 1) continue;
                const auto g = cells ? (*cells)[i] : i;
                const auto id = (g / (nx * ny) * cy + g / nx % ny / 2) * cx + g % nx / 2;
                if (index[id] == a.n) {
                    index[id] = ids.size();
                    ids.push_back(id);
                }
                parent[i] = index[id];
            }
            n = ids.size();
        }
        if (n == 0) return 1;

        // Assemble P^T A P. Internal edges cancel. Keep the shunt to ground.
        std::vector<double> shunt(n);
        std::vector<SymEdge> edges;
        for (std::size_t i = 0; i < a.n; ++i) {
            if (parent[i] == a.n) continue;
            double sum = 0.0;
            for (auto k = a.row_ptr[i]; k < a.row_ptr[i + 1]; ++k) {
                const auto j = a.col_idx[k];
                sum += a.values[k];
                if (i < j && parent[i] != parent[j])
                    edges.push_back({parent[i], parent[j], -a.values[k]});
            }
            shunt[parent[i]] += std::max(0.0, sum);
        }
#if defined(KR_APPLE_CPU_TRIAL) && defined(__APPLE__) && defined(__aarch64__)
        // vDSP uses indices from 1. Keep the scalar loop for grids with fixed rows.
        if (a.n >= 256 && std::find(parent.begin(), parent.end(), a.n) == parent.end()) {
            gather.reserve(a.n);
            for (auto index : parent) gather.push_back(index + 1);
        }
#endif
        rhs.resize(n);
        error.resize(n);
        coarse = build_spd_csr(n, edges, shunt, std::vector<std::uint8_t>(n), error, rhs);
        next = std::make_unique<GridCycle>();
        const int depth = next->build(coarse, cx, cy, layers, &ids, opt);
        return depth == 0 ? 0 : depth + 1;
    }

    void apply(const CsrMatrix& a, const std::vector<double>& b, std::vector<double>& x) {
        std::fill(x.begin(), x.end(), 0.0);
        auto residual = [&](std::size_t i) {
            double r = b[i];
            for (auto k = a.row_ptr[i]; k < a.row_ptr[i + 1]; ++k)
                r -= a.values[k] * x[a.col_idx[k]];
            return r;
        };
        for (std::size_t i = 0; i < a.n; ++i) x[i] += residual(i) / a.diag[i];
        if (next) {
            std::fill(rhs.begin(), rhs.end(), 0.0);
            for (std::size_t i = 0; i < a.n; ++i)
                if (parent[i] != a.n) rhs[parent[i]] += residual(i);
            next->apply(coarse, rhs, error);
#if defined(KR_APPLE_CPU_TRIAL) && defined(__APPLE__) && defined(__aarch64__)
            // Add independent corrections. Keep the order of both Gauss-Seidel sweeps.
            if (!gather.empty()) {
                detail::prolongate(x, gather, error);
            } else
#endif
            {
                for (std::size_t i = 0; i < a.n; ++i)
                    if (parent[i] != a.n) x[i] += error[parent[i]];
            }
        }
        for (std::size_t i = a.n; i-- > 0;) x[i] += residual(i) / a.diag[i];
    }
};

PcgResult solve_pcg(const CsrMatrix& A, const std::vector<double>& b, std::vector<double>& x,
                    const ThermalDcOptions& opt, const GridSpec& grid,
                    const std::vector<std::size_t>* cells = nullptr) {
    const std::size_t n = A.n;
    std::vector<double> r(n), z(n), p(n), Ap(n);
    const double bnorm = std::sqrt(vec_dot(b, b));
    const double tol = opt.pcg_rtol * bnorm + opt.pcg_atol;
    auto true_norm = [&] {
        spmv(A, x, Ap);
        for (std::size_t i = 0; i < n; ++i) r[i] = b[i] - Ap[i];
        return std::sqrt(vec_dot(r, r));
    };
    double rnorm = true_norm();
    int levels = 0;
    auto result = [&](int iters, bool cancelled = false) {
        const double rel = bnorm > 0.0 ? rnorm / bnorm : rnorm;
        return PcgResult{iters, rel, !cancelled && std::isfinite(tol) && std::isfinite(rel) &&
                         rnorm <= tol, levels, cancelled};
    };
    if (!std::isfinite(tol) || !std::isfinite(rnorm) || rnorm <= tol) return result(0);

    GridCycle cycle;
    std::vector<double> inv_diag;
    if (opt.geometric_multigrid || opt.aggregation_multigrid) {
        levels = cycle.build(A, grid.nx, grid.ny, grid.num_layers, cells, opt);
        if (!levels) return result(0, true);
    } else {
        inv_diag.resize(n);
        for (std::size_t i = 0; i < n; ++i) inv_diag[i] = 1.0 / A.diag[i];
    }

    bool restart = true;
    double rz = 0.0;
    for (int iter = 0; iter < opt.max_pcg_iters; ++iter) {
        if (opt.cancelled && opt.cancelled()) {
            rnorm = true_norm();
            return result(iter, true);
        }
        if (levels) cycle.apply(A, r, z);
        else for (std::size_t i = 0; i < n; ++i) z[i] = inv_diag[i] * r[i];
        const double prev = rz;
        rz = vec_dot(r, z);
        if (restart) p = z;
        else {
            const double beta = rz / prev;
            for (std::size_t i = 0; i < n; ++i) p[i] = z[i] + beta * p[i];
        }
        spmv(A, p, Ap);
        const double pAp = vec_dot(p, Ap);
        if (!is_finite_pos(pAp) || !is_finite_pos(rz)) {
            rnorm = true_norm();
            return result(iter);
        }
        const double alpha = rz / pAp;
        for (std::size_t i = 0; i < n; ++i) {
            x[i] += alpha * p[i];
            r[i] -= alpha * Ap[i];
        }
        rnorm = std::sqrt(vec_dot(r, r));
        // Roundoff can make the recursive residual too small. Restart from b - Ax.
        restart = rnorm <= tol || !std::isfinite(rnorm);
        if (restart) {
            rnorm = true_norm();
            if (rnorm <= tol || !std::isfinite(rnorm)) return result(iter + 1);
        }
    }
    rnorm = true_norm();
    return result(opt.max_pcg_iters);
}

// ---------------------------------------------------------------------------
// Deterministic Dinic's max-flow / min-cut with fixed-point int64_t capacities
// ---------------------------------------------------------------------------

struct DinicEdge {
    int to = 0;
    int rev = 0;
    std::int64_t cap = 0;
};

class DinicGraph {
  public:
    explicit DinicGraph(int n) : adj_(static_cast<std::size_t>(n)) {}

    void add_directed(int u, int v, std::int64_t cap) {
        if (cap <= 0 || u == v) return;
        const int ru = static_cast<int>(adj_[static_cast<std::size_t>(v)].size());
        const int rv = static_cast<int>(adj_[static_cast<std::size_t>(u)].size());
        adj_[static_cast<std::size_t>(u)].push_back({v, ru, cap});
        adj_[static_cast<std::size_t>(v)].push_back({u, rv, 0});
    }

    void add_undirected(int u, int v, std::int64_t cap) {
        if (cap <= 0 || u == v) return;
        const int ru = static_cast<int>(adj_[static_cast<std::size_t>(v)].size());
        const int rv = static_cast<int>(adj_[static_cast<std::size_t>(u)].size());
        adj_[static_cast<std::size_t>(u)].push_back({v, ru, cap});
        adj_[static_cast<std::size_t>(v)].push_back({u, rv, cap});
    }

    std::optional<std::int64_t> max_flow(int s, int t, const ThermalDcOptions& opt) {
        const std::size_t n = adj_.size();
        std::vector<int> level(n, -1);
        std::vector<std::size_t> ptr(n, 0);
        std::vector<int> q(n, 0);

        struct Frame {
            int u = 0;
            int parent_idx = -1;
            std::size_t edge_i = 0;
            std::int64_t avail = 0;
        };
        std::vector<Frame> stack;
        stack.reserve(256);

        std::int64_t total_flow = 0;

        while (true) {
            if (opt.cancelled && opt.cancelled()) return std::nullopt;
            std::fill(level.begin(), level.end(), -1);
            std::size_t qh = 0, qt = 0;
            level[static_cast<std::size_t>(s)] = 0;
            q[qt++] = s;
            while (qh < qt) {
                const int u = q[qh++];
                const int next_lvl = level[static_cast<std::size_t>(u)] + 1;
                for (const auto& e : adj_[static_cast<std::size_t>(u)]) {
                    if (e.cap > 0 && level[static_cast<std::size_t>(e.to)] < 0) {
                        level[static_cast<std::size_t>(e.to)] = next_lvl;
                        q[qt++] = e.to;
                    }
                }
            }
            if (level[static_cast<std::size_t>(t)] < 0) break;

            std::fill(ptr.begin(), ptr.end(), std::size_t{0});

            // Iterative augmenting path search using current-arc pointers.
            while (true) {
                stack.clear();
                stack.push_back({s, -1, 0, kInfCap});
                std::int64_t pushed = 0;

                while (!stack.empty()) {
                    const int cur_frame_idx = static_cast<int>(stack.size()) - 1;
                    const int u = stack.back().u;
                    const std::int64_t avail = stack.back().avail;
                    if (u == t) {
                        pushed = avail;
                        // Augment along stack path.
                        for (std::size_t k = 1; k < stack.size(); ++k) {
                            const int pu = stack[k - 1].u;
                            const std::size_t ei = stack[k].edge_i;
                            auto& fe = adj_[static_cast<std::size_t>(pu)][ei];
                            fe.cap -= pushed;
                            adj_[static_cast<std::size_t>(fe.to)][static_cast<std::size_t>(fe.rev)].cap += pushed;
                        }
                        break;
                    }
                    auto& u_adj = adj_[static_cast<std::size_t>(u)];
                    std::size_t& pi = ptr[static_cast<std::size_t>(u)];
                    bool advanced = false;
                    while (pi < u_adj.size()) {
                        const auto& e = u_adj[pi];
                        if (e.cap > 0 &&
                            level[static_cast<std::size_t>(e.to)] ==
                                level[static_cast<std::size_t>(u)] + 1) {
                            const std::int64_t next_avail = std::min(avail, e.cap);
                            stack.push_back({e.to, cur_frame_idx, pi, next_avail});
                            advanced = true;
                            break;
                        }
                        ++pi;
                    }
                    if (!advanced) {
                        // Dead end in level graph; mark unusable in this BFS phase.
                        level[static_cast<std::size_t>(u)] = -1;
                        stack.pop_back();
                        if (!stack.empty()) {
                            ++ptr[static_cast<std::size_t>(stack.back().u)];
                        }
                    }
                }
                if (pushed == 0) break;
                total_flow += pushed;
                if (total_flow >= kInfCap) break;
            }
            if (total_flow >= kInfCap) break;
        }
        return total_flow;
    }

    std::vector<std::uint8_t> reachable_from(int s) const {
        const std::size_t n = adj_.size();
        std::vector<std::uint8_t> vis(n, std::uint8_t{0});
        std::vector<int> q;
        q.reserve(n);
        vis[static_cast<std::size_t>(s)] = std::uint8_t{1};
        q.push_back(s);
        for (std::size_t qh = 0; qh < q.size(); ++qh) {
            const int u = q[qh];
            for (const auto& e : adj_[static_cast<std::size_t>(u)]) {
                if (e.cap > 0 && vis[static_cast<std::size_t>(e.to)] == 0u) {
                    vis[static_cast<std::size_t>(e.to)] = std::uint8_t{1};
                    q.push_back(e.to);
                }
            }
        }
        return vis;
    }

  private:
    std::vector<std::vector<DinicEdge>> adj_;
};

std::int64_t mm2_to_cap(double area_mm2) {
    if (!std::isfinite(area_mm2) || area_mm2 <= 0.0) return 0;
    const double scaled = std::round(area_mm2 * kCapScaleNm2PerMm2);
    if (scaled >= static_cast<double>(kInfCap)) return kInfCap;
    return std::max<std::int64_t>(1, static_cast<std::int64_t>(scaled));
}

// ---------------------------------------------------------------------------
// Internal core solvers supporting optional warm-start vectors
// ---------------------------------------------------------------------------

double vertical_step_length_m(const ThermalDcStackup& stackup, int l) {
    const double t_diel = stackup.dielectric_um[static_cast<std::size_t>(l)];
    const double t_top = stackup.layer_thickness_um[static_cast<std::size_t>(l)];
    const double t_bot = stackup.layer_thickness_um[static_cast<std::size_t>(l + 1)];
    return (t_diel + 0.5 * (t_top + t_bot)) * kUmToM;
}

bool pad_canonical_less(const CopperPad& a, const CopperPad& b) {
    if (a.layer != b.layer) return a.layer < b.layer;
    if (a.top_layer != b.top_layer) return a.top_layer < b.top_layer;
    if (a.bot_layer != b.bot_layer) return a.bot_layer < b.bot_layer;
    if (a.center_um.x != b.center_um.x) return a.center_um.x < b.center_um.x;
    if (a.center_um.y != b.center_um.y) return a.center_um.y < b.center_um.y;
    if (a.drill_um != b.drill_um) return a.drill_um < b.drill_um;
    const Box ba = a.shape_um.bbox();
    const Box bb = b.shape_um.bbox();
    if (ba.x0 != bb.x0) return ba.x0 < bb.x0;
    if (ba.y0 != bb.y0) return ba.y0 < bb.y0;
    if (ba.x1 != bb.x1) return ba.x1 < bb.x1;
    if (ba.y1 != bb.y1) return ba.y1 < bb.y1;
    return a.id < b.id;
}

std::string join_net_names(const std::set<std::string>& nets) {
    std::string out;
    for (const auto& n : nets) {
        if (!out.empty()) out += ", ";
        out += n.empty() ? "(unconnected)" : n;
    }
    return out;
}

struct ActiveCellDsu {
    std::vector<std::size_t> parent;
    explicit ActiveCellDsu(std::size_t n) : parent(n) {
        std::iota(parent.begin(), parent.end(), std::size_t{0});
    }
    std::size_t find(std::size_t x) {
        while (parent[x] != x) {
            parent[x] = parent[parent[x]];
            x = parent[x];
        }
        return x;
    }
    void unite(std::size_t a, std::size_t b) {
        const std::size_t ra = find(a);
        const std::size_t rb = find(b);
        if (ra != rb) {
            if (ra < rb) parent[rb] = ra;
            else parent[ra] = rb;
        }
    }
};

DcNetSolveResult solve_dc_net_impl(
    const ThermalDcBoard& board,
    const GridSpec& grid,
    std::string_view net_name,
    const ThermalDcOptions& opt,
    const std::vector<double>* cell_temp_c,
    std::vector<double>* warm_active_v) {
    DcNetSolveResult res;
    res.net = std::string(net_name);
    res.pth_audited = opt.audit_pth;
    res.disclaimer = kThermalDcDisclaimer;
    res.assumptions = make_assumptions(board, grid, opt);

    const std::size_t n_cells = grid.total_cells();
    if (cell_temp_c != nullptr && cell_temp_c->size() != n_cells) {
        res.error = "cell_temp_c size does not match grid cell count";
        return res;
    }

    if (cell_temp_c && std::any_of(cell_temp_c->begin(), cell_temp_c->end(),
                                   [](double v) { return !std::isfinite(v); })) {
        res.error = "non-finite cell temperature";
        return res;
    }
    if (!is_finite_nonneg(opt.current_imbalance_tol_a)) {
        res.error = "invalid current balance tolerance";
        return res;
    }
    // Collect currents for this net.
    std::vector<NetPadCurrent> net_currents;
    for (const auto& pc : board.pad_currents) {
        if (pc.net == net_name) {
            if (pc.fixed_voltage_v && !std::isfinite(*pc.fixed_voltage_v)) {
                res.error = "non-finite pad voltage";
                return res;
            }
            if (!std::isfinite(pc.current_a)) {
                res.error = "non-finite pad current on net " + std::string(net_name);
                return res;
            }
            net_currents.push_back(pc);
        }
    }

    // Rasterize copper for this net only.
    const RasterizedCopper rc = rasterize_copper(board, grid, true, net_name);

    // Map active grid cells to compact indices [0..n_active-1].
    std::vector<int> grid_to_act(n_cells, -1);
    std::vector<std::size_t> act_to_grid;
    act_to_grid.reserve(n_cells / 4 + 16);
    for (std::size_t idx = 0; idx < n_cells; ++idx) {
        if (rc.fill[idx] > 0.0) {
            grid_to_act[idx] = static_cast<int>(act_to_grid.size());
            act_to_grid.push_back(idx);
        }
    }
    const std::size_t n_act = act_to_grid.size();
    res.active_cells = static_cast<int>(n_act);
    res.cell_active.assign(n_cells, std::uint8_t{0});
    res.cell_voltage_v.assign(n_cells, 0.0);
    res.cell_joule_w.assign(n_cells, 0.0);
    for (std::size_t idx : act_to_grid) {
        res.cell_active[idx] = std::uint8_t{1};
    }

    // Map net pad currents to board.pads indices and validate Kirchhoff balance.
    struct ResolvedPadLoad {
        std::vector<std::size_t> pad_indices;
        NetPadCurrent spec;
    };
    std::vector<ResolvedPadLoad> pad_loads;
    double sum_current = 0.0;
    double pos_current = 0.0;
    bool any_fixed_voltage = false;
    bool any_multi_pad = false;

    for (const auto& nc : net_currents) {
        const auto resolved = resolve_dc_terminal_pads(board, net_name, nc.ref, nc.pin);
        if (!resolved.ok) {
            res.error = resolved.error;
            return res;
        }
        for (std::size_t pi : resolved.pad_indices) {
            if (rc.pad_cells[pi].empty()) {
                res.error = "pad " + nc.ref + "-" + nc.pin + " has no active copper cells inside domain";
                return res;
            }
        }
        if (resolved.pad_indices.size() > 1) any_multi_pad = true;
        pad_loads.push_back({resolved.pad_indices, nc});
        sum_current += nc.current_a;
        if (nc.current_a > 0.0) pos_current += nc.current_a;
        if (nc.fixed_voltage_v.has_value()) any_fixed_voltage = true;
    }
    if (any_multi_pad) {
        res.assumptions.multi_pad_terminal_assumption = kMultiPadIdealLinkAssumption;
    }

    if (!std::isfinite(sum_current) || !std::isfinite(pos_current)) {
        res.error = "non-finite total current";
        return res;
    }
    res.total_current_a = pos_current;
    res.current_imbalance_a = sum_current;

    if (!any_fixed_voltage) {
        const double tol = std::max(opt.current_imbalance_tol_a, 1e-6 * pos_current);
        if (std::abs(sum_current) > tol) {
            std::ostringstream os;
            os.imbue(std::locale::classic());
            os << "Kirchhoff current imbalance on net " << net_name << ": sum(I) = "
               << sum_current << " A exceeds tolerance " << tol << " A";
            res.error = os.str();
            return res;
        }
    }

    if (board.jumpers.empty() && (n_act == 0 || (pos_current == 0.0 && !any_fixed_voltage))) {
        res.ok = true;
        for (const auto& pl : pad_loads) {
            if (pl.pad_indices.size() == 1) {
                const auto& pad = board.pads[pl.pad_indices.front()];
                res.pads.push_back({pad.ref, pad.pin, pad.layer, pad.center_um, pl.spec.current_a, 0.0, 1, {}});
            } else {
                Vec2 centroid{0.0, 0.0};
                DcPadResult dpr;
                dpr.ref = pl.spec.ref;
                dpr.pin = pl.spec.pin;
                dpr.layer = board.pads[pl.pad_indices.front()].layer;
                dpr.current_a = pl.spec.current_a;
                dpr.voltage_v = 0.0;
                dpr.pad_count = static_cast<int>(pl.pad_indices.size());
                dpr.pad_shares.reserve(pl.pad_indices.size());
                for (std::size_t pi : pl.pad_indices) {
                    const auto& pad = board.pads[pi];
                    centroid = centroid + pad.center_um;
                    dpr.pad_shares.push_back({pad.id, pad.layer, pad.top_layer, pad.bot_layer,
                                              pad.center_um, 0.0, 0.0});
                }
                dpr.center_um = centroid * (1.0 / static_cast<double>(pl.pad_indices.size()));
                res.pads.push_back(std::move(dpr));
            }
        }
        return res;
    }

    // Assemble symmetric electrical conductance edges over active cells.
    std::vector<SymEdge> edges;
    edges.reserve(n_act * 3);

    struct ViaCondEdge {
        std::size_t u_act = 0;
        std::size_t v_act = 0;
        double g = 0.0;
        double area_mm2 = 0.0;
        Vec2 pos_um;
        int layer = 0;
        int via_result_idx = -1;
    };
    std::vector<ViaCondEdge> via_edges;

    auto cell_temp = [&](std::size_t g_idx) -> double {
        return cell_temp_c ? (*cell_temp_c)[g_idx] : board.materials.ambient_c;
    };

    const int L = grid.num_layers;
    const int nx = grid.nx;
    const int ny = grid.ny;

    // Lateral edges on each copper layer.
    for (int l = 0; l < L; ++l) {
        const double t_m = board.stackup.layer_thickness_um[static_cast<std::size_t>(l)] * kUmToM;
        const double aspect_x = grid.dy_m / grid.dx_m;
        const double aspect_y = grid.dx_m / grid.dy_m;
        for (int iy = 0; iy < ny; ++iy) {
            for (int ix = 0; ix < nx; ++ix) {
                const std::size_t g0 = grid.cell_index(l, ix, iy);
                const int a0 = grid_to_act[g0];
                if (a0 < 0) continue;
                const double gs0 = rc.fill[g0] * board.materials.copper_sigma_at(cell_temp(g0)) * t_m;
                if (ix + 1 < nx) {
                    const std::size_t g1 = grid.cell_index(l, ix + 1, iy);
                    const int a1 = grid_to_act[g1];
                    if (a1 >= 0) {
                        const double gs1 =
                            rc.fill[g1] * board.materials.copper_sigma_at(cell_temp(g1)) * t_m;
                        const double g_edge = aspect_x * (2.0 * gs0 * gs1) / (gs0 + gs1);
                        edges.push_back({static_cast<std::size_t>(a0), static_cast<std::size_t>(a1), g_edge});
                    }
                }
                if (iy + 1 < ny) {
                    const std::size_t g1 = grid.cell_index(l, ix, iy + 1);
                    const int a1 = grid_to_act[g1];
                    if (a1 >= 0) {
                        const double gs1 =
                            rc.fill[g1] * board.materials.copper_sigma_at(cell_temp(g1)) * t_m;
                        const double g_edge = aspect_y * (2.0 * gs0 * gs1) / (gs0 + gs1);
                        edges.push_back({static_cast<std::size_t>(a0), static_cast<std::size_t>(a1), g_edge});
                    }
                }
            }
        }
    }

    // Vertical barrel edges from vias and plated through-hole pads of this net.
    auto add_barrel_edges = [&](Vec2 pos_um, double area_mm2, double extra_series_g_s,
                                int top_l, int bot_l, int via_res_idx) {
        if (!grid.domain_um.contains(pos_um)) return;
        const int lo = std::clamp(std::min(top_l, bot_l), 0, L - 1);
        const int hi = std::clamp(std::max(top_l, bot_l), 0, L - 1);
        if (hi <= lo) return;
        const double area_m2 = area_mm2 * 1e-6;
        if (!(area_m2 > 0.0) && !(extra_series_g_s > 0.0)) return;
        const int ix = grid.clamp_ix(pos_um.x);
        const int iy = grid.clamp_iy(pos_um.y);
        double total_len_m = 0.0;
        for (int l = lo; l < hi; ++l) total_len_m += vertical_step_length_m(board.stackup, l);
        for (int l = lo; l < hi; ++l) {
            const std::size_t g0 = grid.cell_index(l, ix, iy);
            const std::size_t g1 = grid.cell_index(l + 1, ix, iy);
            const int a0 = grid_to_act[g0];
            const int a1 = grid_to_act[g1];
            if (a0 < 0 || a1 < 0) continue;
            const double t_avg = 0.5 * (cell_temp(g0) + cell_temp(g1));
            const double sigma = board.materials.copper_sigma_at(t_avg);
            const double len_m = vertical_step_length_m(board.stackup, l);
            double g_via = sigma * area_m2 / len_m;
            if (extra_series_g_s > 0.0 && total_len_m > 0.0) {
                g_via += extra_series_g_s * (total_len_m / len_m);
            }
            edges.push_back({static_cast<std::size_t>(a0), static_cast<std::size_t>(a1), g_via});
            via_edges.push_back({static_cast<std::size_t>(a0), static_cast<std::size_t>(a1),
                                 g_via, area_mm2, pos_um, l, via_res_idx});
        }
    };

    for (std::size_t vi = 0; vi < board.vias.size(); ++vi) {
        const auto& via = board.vias[vi];
        if (via.net != net_name) continue;
        const int lo = std::clamp(std::min(via.top_layer, via.bot_layer), 0, L - 1);
        const int hi = std::clamp(std::max(via.top_layer, via.bot_layer), 0, L - 1);
        const double plating = (via.plating_um > 0.0) ? via.plating_um : board.materials.via_plating_um;
        const int vidx = static_cast<int>(res.vias.size());
        res.vias.push_back({
            via.id.empty() ? ("via_" + std::to_string(vi)) : via.id,
            via.pos_um, via.drill_um, via.diameter_um, plating, lo, hi, 0.0, 0.0, 0.0});
        // A cap or a resin fill does not give the barrel more copper.
        res.vias.back().copper_filled = via.filled &&
            via.bore_fill_sigma_s_m == board.materials.copper_sigma_20c_s_m &&
            via.bore_fill_k_w_mk == board.materials.copper_k_w_mk;
        if (!is_finite_pos(via.drill_um)) continue;
        double area_mm2 = 0.0;
        if (opt.model_via_kind_and_fill || via.filled || via.bore_fill_sigma_s_m > 0.0) {
            const auto bd = compute_via_barrel_conduction(
                via.via_type, via.drill_um, via.plating_um, via.filled,
                via.bore_fill_k_w_mk, via.bore_fill_sigma_s_m, board.materials);
            area_mm2 = bd.effective_electrical_area_mm2;
        } else {
            area_mm2 = ThermalDcMaterials::via_barrel_area_mm2(via.drill_um, plating);
        }
        add_barrel_edges(via.pos_um, area_mm2, 0.0, via.top_layer, via.bot_layer, vidx);
    }
    auto add_pth_pad_barrel = [&](const CopperPad& pad) {
        if (pad.net != net_name) return;
        if (pad.top_layer >= 0 && pad.bot_layer > pad.top_layer && is_finite_pos(pad.drill_um)) {
            const bool use_lead = opt.model_soldered_pth_leads || pad.soldered_lead;
            const double plating = (pad.plating_um > 0.0)
                                       ? pad.plating_um
                                       : (use_lead ? opt.pth_barrel_plating_um : board.materials.via_plating_um);
            const double area_mm2 = ThermalDcMaterials::via_barrel_area_mm2(pad.drill_um, plating);
            const double lead_g = use_lead
                                      ? ((pad.soldered_lead_conductance_s > 0.0)
                                             ? pad.soldered_lead_conductance_s
                                             : opt.pth_soldered_lead_conductance_s)
                                      : 0.0;
            int idx = -1;
            if (opt.audit_pth) {
                idx = static_cast<int>(res.vias.size());
                // Charge all current to the wall, even if a lead shares the load.
                res.vias.push_back({pad.ref + "." + pad.pin, pad.center_um, pad.drill_um,
                                    pad.drill_um, plating, pad.top_layer, pad.bot_layer});
                res.vias.back().pth = true;
            }
            add_barrel_edges(pad.center_um, area_mm2, lead_g, pad.top_layer, pad.bot_layer, idx);
        }
    };
    if (any_multi_pad) {
        std::vector<std::size_t> pth_order;
        for (std::size_t pi = 0; pi < board.pads.size(); ++pi) {
            const auto& pad = board.pads[pi];
            if (pad.net == net_name && pad.top_layer >= 0 && pad.bot_layer > pad.top_layer &&
                is_finite_pos(pad.drill_um)) {
                pth_order.push_back(pi);
            }
        }
        std::stable_sort(pth_order.begin(), pth_order.end(), [&](std::size_t a, std::size_t b) {
            return pad_canonical_less(board.pads[a], board.pads[b]);
        });
        for (std::size_t pi : pth_order) add_pth_pad_barrel(board.pads[pi]);
    } else {
        for (const auto& pad : board.pads) add_pth_pad_barrel(pad);
    }

    // Contract all active cells belonging to each multi-pad terminal into one ideal equipotential node.
    // Single-pad cases skip contraction so the matrix and output stay byte-identical.
    std::vector<std::size_t> act_to_var;
    std::vector<std::size_t> var_to_grid;
    std::vector<SymEdge> var_edges;
    if (any_multi_pad) {
        ActiveCellDsu dsu(n_act);
        for (const auto& pl : pad_loads) {
            if (pl.pad_indices.size() <= 1) continue;
            std::vector<std::size_t> term_act;
            for (std::size_t pi : pl.pad_indices) {
                for (std::size_t g_idx : rc.pad_cells[pi]) {
                    const int a = grid_to_act[g_idx];
                    if (a >= 0) term_act.push_back(static_cast<std::size_t>(a));
                }
            }
            std::sort(term_act.begin(), term_act.end());
            term_act.erase(std::unique(term_act.begin(), term_act.end()), term_act.end());
            for (std::size_t k = 1; k < term_act.size(); ++k) {
                dsu.unite(term_act[0], term_act[k]);
            }
        }
        std::vector<std::size_t> root_to_var(n_act, n_act);
        act_to_var.resize(n_act, 0);
        var_to_grid.reserve(n_act);
        for (std::size_t a = 0; a < n_act; ++a) {
            const std::size_t r = dsu.find(a);
            if (root_to_var[r] == n_act) {
                root_to_var[r] = var_to_grid.size();
                var_to_grid.push_back(act_to_grid[r]);
            }
            act_to_var[a] = root_to_var[r];
        }
        var_edges.reserve(edges.size());
        for (const auto& e : edges) {
            const std::size_t vu = act_to_var[e.u];
            const std::size_t vv = act_to_var[e.v];
            if (vu != vv) var_edges.push_back({vu, vv, e.g});
        }
    }

    const std::size_t n_vars = any_multi_pad ? var_to_grid.size() : n_act;
    const std::vector<SymEdge>& solve_edges = any_multi_pad ? var_edges : edges;
    const std::vector<std::size_t>& solve_grid_map = any_multi_pad ? var_to_grid : act_to_grid;
    auto var_of = [&](std::size_t a) -> std::size_t { return any_multi_pad ? act_to_var[a] : a; };

    // Keep the package edges in the heat model and the electrical solve.
    const auto copper_edges = edges.size();
    if (!board.jumpers.empty()) {
        ActiveCellDsu copper(n_vars);
        for (const auto& e : solve_edges) copper.unite(e.u, e.v);
        std::set<std::string> refs;
        for (const auto& j : board.jumpers) {
            if (j.ref.empty() || !refs.insert(j.ref).second || j.pin_a.empty() || j.pin_b.empty() ||
                j.pin_a == j.pin_b || !(j.resistance_mohm >= 20 && j.resistance_mohm <= 50) ||
                !(j.rated_a >= 0.5 && j.rated_a <= 2)) {
                res.error = "Invalid zero-ohm jumper or package rating for " + j.ref;
                return res;
            }
            std::optional<std::size_t> a, b;
            for (std::size_t i = 0; i < board.pads.size(); ++i) {
                const auto& pad = board.pads[i];
                if (pad.ref != j.ref || !pad.fitted || (pad.pin != j.pin_a && pad.pin != j.pin_b)) continue;
                auto& end = pad.pin == j.pin_a ? a : b;
                if (end) {
                    res.error = "More than one pad has the same jumper pin on " + j.ref;
                    return res;
                }
                end = i;
            }
            if (!a || !b || board.pads[*a].net.empty() || board.pads[*a].net != board.pads[*b].net) {
                res.error = "Put both fitted jumper pads on one analysis net for " + j.ref;
                return res;
            }
            if (board.pads[*a].net != net_name) continue;
            auto contact = [&](std::size_t index) -> int {
                const auto& pad = board.pads[index];
                if (!grid.domain_um.contains(pad.center_um) || pad.layer < 0 || pad.layer >= L) return -1;
                const auto cell = grid.cell_index(pad.layer, grid.clamp_ix(pad.center_um.x),
                                                  grid.clamp_iy(pad.center_um.y));
                const auto& cells = rc.pad_cells[index];
                return std::binary_search(cells.begin(), cells.end(), cell) ? grid_to_act[cell] : -1;
            };
            const int left = contact(*a);
            const int right = contact(*b);
            if (left < 0 || right < 0) {
                res.error = "No active cell at the jumper contact for " + j.ref;
                return res;
            }
            const auto u = static_cast<std::size_t>(left);
            const auto w = static_cast<std::size_t>(right);
            if (copper.find(var_of(u)) == copper.find(var_of(w))) {
                res.error = "Copper bypasses the jumper on this grid for " + j.ref;
                return res;
            }
            const double g = 1000.0 / j.resistance_mohm;
            edges.push_back({u, w, g});
            if (any_multi_pad) var_edges.push_back({var_of(u), var_of(w), g});
            res.jumpers.push_back({j, res.net});
        }
    }

    // Connected components over solver variables (deterministic BFS).
    std::vector<std::vector<std::size_t>> adj_vars(n_vars);
    for (const auto& e : solve_edges) {
        adj_vars[e.u].push_back(e.v);
        adj_vars[e.v].push_back(e.u);
    }
    std::vector<int> comp_id(n_vars, -1);
    int n_comps = 0;
    std::vector<std::size_t> q;
    q.reserve(n_vars);
    for (std::size_t i = 0; i < n_vars; ++i) {
        if (comp_id[i] >= 0) continue;
        comp_id[i] = n_comps;
        q.clear();
        q.push_back(i);
        for (std::size_t qh = 0; qh < q.size(); ++qh) {
            for (std::size_t nb : adj_vars[q[qh]]) {
                if (comp_id[nb] < 0) {
                    comp_id[nb] = n_comps;
                    q.push_back(nb);
                }
            }
        }
        ++n_comps;
    }

    if (opt.named_dc_case) {
        // A balanced island (or a zero load) also fails the reference path check.
        const NetPadCurrent* reference = nullptr;
        int component = -1;
        for (const auto& pl : pad_loads) {
            if (!pl.spec.fixed_voltage_v) continue;
            if (reference) {
                res.error = "multiple reference pads";
                return res;
            }
            reference = &pl.spec;
            const std::size_t a0 = static_cast<std::size_t>(
                grid_to_act[rc.pad_cells[pl.pad_indices.front()].front()]);
            component = comp_id[var_of(a0)];
        }
        if (!reference) {
            res.error = "missing reference pad";
            return res;
        }
        for (const auto& pl : pad_loads) {
            for (std::size_t pi : pl.pad_indices) {
                for (const auto idx : rc.pad_cells[pi]) {
                    const std::size_t v_idx = var_of(static_cast<std::size_t>(grid_to_act[idx]));
                    if (comp_id[v_idx] != component) {
                        res.error = "terminal " + pl.spec.ref + "-" + pl.spec.pin +
                                    " has no copper path to reference " + reference->ref + "-" + reference->pin;
                        return res;
                    }
                }
            }
        }
        res.cell_linear_a_mm.resize(n_cells);
        res.cell_copper_mm2.resize(n_cells);
    }

    // Assemble RHS currents and Dirichlet voltage references per component.
    std::vector<double> rhs(n_vars, 0.0);
    std::vector<std::uint8_t> dir_mask(n_vars, std::uint8_t{0});
    std::vector<double> dir_val(n_vars, 0.0);
    std::vector<double> comp_current(static_cast<std::size_t>(n_comps), 0.0);
    std::vector<double> comp_abs_current(static_cast<std::size_t>(n_comps), 0.0);
    std::vector<std::uint8_t> comp_has_dir(static_cast<std::size_t>(n_comps), std::uint8_t{0});
    std::vector<int> comp_sink_ref(static_cast<std::size_t>(n_comps), -1);

    for (const auto& pl : pad_loads) {
        if (pl.pad_indices.size() == 1) {
            const auto& cells = rc.pad_cells[pl.pad_indices.front()];
            double sum_w = 0.0;
            for (std::size_t g_idx : cells) {
                sum_w += rc.fill[g_idx];
            }
            if (!(sum_w > 0.0)) continue;
            for (std::size_t g_idx : cells) {
                const int a = grid_to_act[g_idx];
                if (a < 0) continue;
                const std::size_t vu = var_of(static_cast<std::size_t>(a));
                const int cid = comp_id[vu];
                const double frac = rc.fill[g_idx] / sum_w;
                if (pl.spec.fixed_voltage_v.has_value()) {
                    dir_mask[vu] = std::uint8_t{1};
                    dir_val[vu] = *pl.spec.fixed_voltage_v;
                    comp_has_dir[static_cast<std::size_t>(cid)] = std::uint8_t{1};
                } else {
                    const double ci = pl.spec.current_a * frac;
                    rhs[vu] += ci;
                    comp_current[static_cast<std::size_t>(cid)] += ci;
                    comp_abs_current[static_cast<std::size_t>(cid)] += std::abs(ci);
                    if (pl.spec.current_a < 0.0 && comp_sink_ref[static_cast<std::size_t>(cid)] < 0) {
                        comp_sink_ref[static_cast<std::size_t>(cid)] = static_cast<int>(vu);
                    }
                }
            }
        } else {
            const std::size_t a0 = static_cast<std::size_t>(
                grid_to_act[rc.pad_cells[pl.pad_indices.front()].front()]);
            const std::size_t vu = var_of(a0);
            const int cid = comp_id[vu];
            if (pl.spec.fixed_voltage_v.has_value()) {
                dir_mask[vu] = std::uint8_t{1};
                dir_val[vu] = *pl.spec.fixed_voltage_v;
                comp_has_dir[static_cast<std::size_t>(cid)] = std::uint8_t{1};
            } else {
                rhs[vu] += pl.spec.current_a;
                comp_current[static_cast<std::size_t>(cid)] += pl.spec.current_a;
                comp_abs_current[static_cast<std::size_t>(cid)] += std::abs(pl.spec.current_a);
                if (pl.spec.current_a < 0.0 && comp_sink_ref[static_cast<std::size_t>(cid)] < 0) {
                    comp_sink_ref[static_cast<std::size_t>(cid)] = static_cast<int>(vu);
                }
            }
        }
    }

    // Check per-component Kirchhoff conservation and ground one deterministic reference node
    // in every component without an explicit Dirichlet voltage.
    for (int cid = 0; cid < n_comps; ++cid) {
        const std::size_t c = static_cast<std::size_t>(cid);
        if (comp_has_dir[c] == 0u) {
            const double tol = std::max(opt.current_imbalance_tol_a, 1e-6 * comp_abs_current[c]);
            if (std::abs(comp_current[c]) > tol) {
                std::ostringstream os;
                os.imbue(std::locale::classic());
                os << "disconnected copper on net " << net_name << ": component " << cid
                   << " has unbalanced current " << comp_current[c] << " A";
                res.error = os.str();
                return res;
            }
            int ref_node = comp_sink_ref[c];
            if (ref_node < 0) {
                for (std::size_t i = 0; i < n_vars; ++i) {
                    if (comp_id[i] == cid) {
                        ref_node = static_cast<int>(i);
                        break;
                    }
                }
            }
            if (ref_node >= 0) {
                dir_mask[static_cast<std::size_t>(ref_node)] = std::uint8_t{1};
                dir_val[static_cast<std::size_t>(ref_node)] = 0.0;
            }
        }
    }

    std::vector<double> diag_shunt(n_vars, 0.0);
    const CsrMatrix A = build_spd_csr(n_vars, solve_edges, diag_shunt, dir_mask, dir_val, rhs);

    std::vector<double> v_var;
    if (!any_multi_pad) {
        if (warm_active_v != nullptr && warm_active_v->size() == n_act) {
            v_var = *warm_active_v;
        } else {
            v_var.assign(n_vars, 0.0);
        }
    } else {
        v_var.assign(n_vars, 0.0);
        if (warm_active_v != nullptr && warm_active_v->size() == n_act) {
            for (std::size_t a = 0; a < n_act; ++a) {
                v_var[act_to_var[a]] = (*warm_active_v)[a];
            }
        }
    }
    for (std::size_t i = 0; i < n_vars; ++i) {
        if (dir_mask[i] != 0u) v_var[i] = dir_val[i];
    }

    const PcgResult pcg = solve_pcg(A, rhs, v_var, opt, grid, &solve_grid_map);
    res.pcg_iters = pcg.iters;
    res.pcg_rel_residual = pcg.rel_residual;
    res.multigrid_levels = pcg.levels;
    if (!pcg.converged) {
        res.error = pcg.cancelled ? "solver canceled" : "DC PCG solver failed to converge on net " + std::string(net_name);
        return res;
    }

    std::vector<double> v_act;
    if (!any_multi_pad) {
        v_act = std::move(v_var);
    } else {
        v_act.resize(n_act);
        for (std::size_t a = 0; a < n_act; ++a) {
            v_act[a] = v_var[act_to_var[a]];
        }
    }
    if (warm_active_v != nullptr) {
        *warm_active_v = v_act;
    }

    // Scatter voltages back to full grid and record min/max.
    double min_v = std::numeric_limits<double>::infinity();
    double max_v = -std::numeric_limits<double>::infinity();
    for (std::size_t i = 0; i < n_act; ++i) {
        const double vi = v_act[i];
        res.cell_voltage_v[act_to_grid[i]] = vi;
        if (vi < min_v) min_v = vi;
        if (vi > max_v) max_v = vi;
    }
    res.min_voltage_v = min_v;
    res.max_voltage_v = max_v;

    // Extract per-active-cell copper boundary flux for multi-pad current sharing.
    std::vector<double> cell_net_current;
    if (any_multi_pad) {
        cell_net_current.assign(n_act, 0.0);
        for (const auto& e : edges) {
            const double i_uv = e.g * (v_act[e.u] - v_act[e.v]);
            cell_net_current[e.u] += i_uv;
            cell_net_current[e.v] -= i_uv;
        }
    }

    // Pad average voltages, multi-pad current shares, and voltage drop.
    double max_src_v = -std::numeric_limits<double>::infinity();
    double min_snk_v = std::numeric_limits<double>::infinity();
    bool has_src = false;
    bool has_snk = false;
    for (const auto& pl : pad_loads) {
        double pv = 0.0;
        if (pl.pad_indices.size() == 1) {
            const auto& pad = board.pads[pl.pad_indices.front()];
            double num = 0.0;
            double den = 0.0;
            for (std::size_t g_idx : rc.pad_cells[pl.pad_indices.front()]) {
                const int a = grid_to_act[g_idx];
                if (a < 0) continue;
                const double w = rc.fill[g_idx];
                num += w * v_act[static_cast<std::size_t>(a)];
                den += w;
            }
            pv = (den > 0.0) ? (num / den) : 0.0;
            res.pads.push_back({pad.ref, pad.pin, pad.layer, pad.center_um, pl.spec.current_a, pv, 1, {}});
        } else {
            const std::size_t a0 = static_cast<std::size_t>(
                grid_to_act[rc.pad_cells[pl.pad_indices.front()].front()]);
            pv = v_act[a0];
            if (pv == 0.0) pv = 0.0;

            std::map<std::size_t, int> cell_mult;
            for (std::size_t pi : pl.pad_indices) {
                for (std::size_t g_idx : rc.pad_cells[pi]) {
                    const int a = grid_to_act[g_idx];
                    if (a >= 0) ++cell_mult[static_cast<std::size_t>(a)];
                }
            }

            Vec2 centroid{0.0, 0.0};
            DcPadResult dpr;
            dpr.ref = pl.spec.ref;
            dpr.pin = pl.spec.pin;
            dpr.layer = board.pads[pl.pad_indices.front()].layer;
            dpr.current_a = pl.spec.current_a;
            dpr.voltage_v = pv;
            dpr.pad_count = static_cast<int>(pl.pad_indices.size());
            dpr.pad_shares.reserve(pl.pad_indices.size());
            for (std::size_t pi : pl.pad_indices) {
                const auto& pad = board.pads[pi];
                centroid = centroid + pad.center_um;
                double pad_i = 0.0;
                for (std::size_t g_idx : rc.pad_cells[pi]) {
                    const int a = grid_to_act[g_idx];
                    if (a < 0) continue;
                    const std::size_t au = static_cast<std::size_t>(a);
                    pad_i += cell_net_current[au] / static_cast<double>(cell_mult.at(au));
                }
                if (pad_i == 0.0) pad_i = 0.0;
                dpr.pad_shares.push_back({pad.id, pad.layer, pad.top_layer, pad.bot_layer,
                                          pad.center_um, pad_i, pv});
            }
            dpr.center_um = centroid * (1.0 / static_cast<double>(pl.pad_indices.size()));
            res.pads.push_back(std::move(dpr));
        }
        if (pl.spec.current_a > 0.0) {
            max_src_v = std::max(max_src_v, pv);
            has_src = true;
        } else if (pl.spec.current_a < 0.0 || pl.spec.fixed_voltage_v.has_value()) {
            min_snk_v = std::min(min_snk_v, pv);
            has_snk = true;
        }
    }
    res.delta_v_v = (has_src && has_snk) ? (max_src_v - min_snk_v) : (max_v - min_v);
    res.effective_resistance_ohm = (pos_current > 0.0) ? (res.delta_v_v / pos_current) : 0.0;

    // Per-cell Joule heating P = sum_{e=(u,v)} 0.5 * g_e * (V_u - V_v)^2 (exact conservation!).
    double total_joule = 0.0;
    for (const auto& e : edges) {
        const double dv = v_act[e.u] - v_act[e.v];
        const double pe = e.g * dv * dv;
        res.cell_joule_w[act_to_grid[e.u]] += 0.5 * pe;
        res.cell_joule_w[act_to_grid[e.v]] += 0.5 * pe;
        total_joule += pe;
    }
    res.total_joule_w = total_joule;
    for (std::size_t i = 0; i < res.jumpers.size(); ++i) {
        const auto& edge = edges[copper_edges + i];
        auto& row = res.jumpers[i];
        row.drop_v = std::abs(v_act[edge.u] - v_act[edge.v]);
        row.current_a = row.drop_v * edge.g;
        row.loss_w = row.current_a * row.drop_v;
        if (!std::isfinite(row.loss_w)) {
            res.error = "Invalid jumper loss for " + row.part.ref;
            return res;
        }
        row.over_current = row.current_a > row.part.rated_a;
    }

    // Peak current density J (A/mm^2) across lateral copper cells and via barrels.
    double max_j = 0.0;
    double max_lin_j = 0.0;
    Vec2 max_j_pos{};
    int max_j_layer = 0;
    bool max_j_via = false;

    for (int l = 0; l < L; ++l) {
        const double t_m = board.stackup.layer_thickness_um[static_cast<std::size_t>(l)] * kUmToM;
        const double aspect_x = grid.dy_m / grid.dx_m;
        const double aspect_y = grid.dx_m / grid.dy_m;
        for (int iy = 0; iy < ny; ++iy) {
            for (int ix = 0; ix < nx; ++ix) {
                const std::size_t g0 = grid.cell_index(l, ix, iy);
                const int a0 = grid_to_act[g0];
                if (a0 < 0) continue;
                const double f0 = rc.fill[g0];
                const double s0 = board.materials.copper_sigma_at(cell_temp(g0));
                const double gs0 = f0 * s0 * t_m;
                const double v0 = v_act[static_cast<std::size_t>(a0)];

                double jx_sum = 0.0;
                int jx_cnt = 0;
                if (ix > 0) {
                    const std::size_t gl = grid.cell_index(l, ix - 1, iy);
                    const int al = grid_to_act[gl];
                    if (al >= 0) {
                        const double fl = rc.fill[gl];
                        const double gsl = fl * board.materials.copper_sigma_at(cell_temp(gl)) * t_m;
                        const double g_edge = aspect_x * (2.0 * gsl * gs0) / (gsl + gs0);
                        const double i_face = g_edge * (v_act[static_cast<std::size_t>(al)] - v0);
                        const double f_face = (2.0 * fl * f0) / (fl + f0);
                        const double a_face_mm2 = (f_face * grid.dy_m * t_m) * kM2ToMm2;
                        if (a_face_mm2 > 0.0) {
                            jx_sum += i_face / a_face_mm2;
                            ++jx_cnt;
                        }
                    }
                }
                if (ix + 1 < nx) {
                    const std::size_t gr = grid.cell_index(l, ix + 1, iy);
                    const int ar = grid_to_act[gr];
                    if (ar >= 0) {
                        const double fr = rc.fill[gr];
                        const double gsr = fr * board.materials.copper_sigma_at(cell_temp(gr)) * t_m;
                        const double g_edge = aspect_x * (2.0 * gs0 * gsr) / (gs0 + gsr);
                        const double i_face = g_edge * (v0 - v_act[static_cast<std::size_t>(ar)]);
                        const double f_face = (2.0 * f0 * fr) / (f0 + fr);
                        const double a_face_mm2 = (f_face * grid.dy_m * t_m) * kM2ToMm2;
                        if (a_face_mm2 > 0.0) {
                            jx_sum += i_face / a_face_mm2;
                            ++jx_cnt;
                        }
                    }
                }

                double jy_sum = 0.0;
                int jy_cnt = 0;
                if (iy > 0) {
                    const std::size_t gd = grid.cell_index(l, ix, iy - 1);
                    const int ad = grid_to_act[gd];
                    if (ad >= 0) {
                        const double fd = rc.fill[gd];
                        const double gsd = fd * board.materials.copper_sigma_at(cell_temp(gd)) * t_m;
                        const double g_edge = aspect_y * (2.0 * gsd * gs0) / (gsd + gs0);
                        const double i_face = g_edge * (v_act[static_cast<std::size_t>(ad)] - v0);
                        const double f_face = (2.0 * fd * f0) / (fd + f0);
                        const double a_face_mm2 = (f_face * grid.dx_m * t_m) * kM2ToMm2;
                        if (a_face_mm2 > 0.0) {
                            jy_sum += i_face / a_face_mm2;
                            ++jy_cnt;
                        }
                    }
                }
                if (iy + 1 < ny) {
                    const std::size_t gu = grid.cell_index(l, ix, iy + 1);
                    const int au = grid_to_act[gu];
                    if (au >= 0) {
                        const double fu = rc.fill[gu];
                        const double gsu = fu * board.materials.copper_sigma_at(cell_temp(gu)) * t_m;
                        const double g_edge = aspect_y * (2.0 * gs0 * gsu) / (gs0 + gsu);
                        const double i_face = g_edge * (v0 - v_act[static_cast<std::size_t>(au)]);
                        const double f_face = (2.0 * f0 * fu) / (f0 + fu);
                        const double a_face_mm2 = (f_face * grid.dx_m * t_m) * kM2ToMm2;
                        if (a_face_mm2 > 0.0) {
                            jy_sum += i_face / a_face_mm2;
                            ++jy_cnt;
                        }
                    }
                }

                const double jx = jx_cnt > 0 ? (jx_sum / static_cast<double>(jx_cnt)) : 0.0;
                const double jy = jy_cnt > 0 ? (jy_sum / static_cast<double>(jy_cnt)) : 0.0;
                const double j_mag = std::sqrt(jx * jx + jy * jy);
                const double lin_mag = j_mag * t_m * 1000.0;
                if (lin_mag > max_lin_j) max_lin_j = lin_mag;
                if (opt.named_dc_case) {
                    res.cell_linear_a_mm[g0] = lin_mag;
                    res.cell_copper_mm2[g0] = f0 * grid.dx_m * grid.dy_m * kM2ToMm2;
                }
                if (j_mag > max_j) {
                    max_j = j_mag;
                    max_j_pos = grid.cell_center_um(ix, iy);
                    max_j_layer = l;
                    max_j_via = false;
                }
            }
        }
    }

    for (const auto& ve : via_edges) {
        const double signed_dv = v_act[ve.u_act] - v_act[ve.v_act];
        const double dv = std::abs(signed_dv);
        const double i_via = ve.g * dv;
        const double j_via = (ve.area_mm2 > 0.0) ? (i_via / ve.area_mm2) : 0.0;
        if (ve.via_result_idx >= 0) {
            auto& vr = res.vias[static_cast<std::size_t>(ve.via_result_idx)];
            if (i_via > vr.current_a) vr.current_a = i_via;
            if (j_via > vr.current_density_a_mm2) vr.current_density_a_mm2 = j_via;
            vr.voltage_drop_v += dv;
            vr.barrel_resistance_ohm += 1.0 / ve.g;
            vr.interval_current_a.push_back(ve.g * signed_dv);
        }
        if (j_via > max_j) {
            max_j = j_via;
            max_j_pos = ve.pos_um;
            max_j_layer = ve.layer;
            max_j_via = true;
        }
    }

    if (!std::isfinite(total_joule) || !std::isfinite(res.effective_resistance_ohm) ||
        !std::isfinite(max_j)) {
        res.error = "non-finite DC result";
        return res;
    }
    res.max_current_density_a_mm2 = max_j;
    res.max_linear_current_density_a_mm = max_lin_j;
    res.max_j_pos_um = max_j_pos;
    res.max_j_layer = max_j_layer;
    res.max_j_in_via = max_j_via;
    res.ok = true;
    return res;
}

struct PackageNodes {
    std::size_t source;
    std::size_t junction;
    std::size_t first_contact;
    std::size_t end_contact;
    double case_film;
    double case_area_m2;
    double case_uncovered_fraction;
    bool on_top;
    bool has_case;
    bool exposed;
};

struct SinkNodeCache {
    std::size_t spec_index = 0;
    std::size_t node = 0;
    double g_sa = 0.0;
    double conduction_diag = 0.0;
    double ref_temp_c = 25.0;
    double ref_offset_c = 0.0;
    std::string ref_temp_source;
    bool is_curve = false;
    bool has_active_contact = false;
};

struct ContactEdgeCache {
    std::size_t spec_index = 0;
    std::size_t sink_index = 0;
    std::size_t first_edge = 0;
    std::size_t end_edge = 0;
    bool active = false;
    double declared_overlap_mm2 = 0.0;
    double masked_area_mm2 = 0.0;
    double covered_fraction = 0.0;
    double interface_r_k_per_w = 0.0;
};

struct ThermalSystemCache {
    std::vector<int> dielectric_sublayers;
    std::vector<int> copper_sheet;
    int total_sheets = 0;
    std::size_t total_cells = 0;
    std::vector<PackageNodes> packages;
    std::vector<std::size_t> node_cells;
    std::vector<std::uint8_t> in_board;
    CsrMatrix A;
    std::vector<SymEdge> edges;
    std::size_t first_barrel = 0;
    std::size_t end_barrel = 0;
    std::vector<double> conduction_diag;
    std::vector<double> g_conv_top;
    std::vector<double> g_conv_bot;
    std::vector<double> g_rad_top;
    std::vector<double> g_rad_bot;
    std::vector<double> theta_air_top;
    std::vector<double> theta_air_bot;
    std::vector<double> uncovered_top;
    std::vector<double> uncovered_bot;
    std::vector<std::uint8_t> dir_mask;
    std::vector<double> dir_theta;
    std::vector<double> part_power_w;
    std::vector<SinkNodeCache> sinks;
    std::vector<ContactEdgeCache> contacts;
    std::vector<ThermalContactDiagnostic> contact_diagnostics;
    std::vector<StillAirScopeExclusion> still_air_exclusions;
    double q_parts_w = 0.0;
};

// Build the active board cell mask from the thermal outline and cutouts.
bool build_thermal_board_mask(
    const ThermalDcBoard& board,
    const GridSpec& grid,
    std::vector<std::uint8_t>& out_in_board,
    std::string& out_error) {
    out_in_board.clear();
    if (board.thermal_outline_um.empty() && board.thermal_cutouts_um.empty()) {
        return true;
    }
    auto valid_polygon = [](const std::vector<Vec2>& poly) {
        return poly.size() >= 3 && std::all_of(poly.begin(), poly.end(), [](Vec2 p) {
            return std::isfinite(p.x) && std::isfinite(p.y);
        });
    };
    if (!valid_polygon(board.thermal_outline_um) ||
        !std::all_of(board.thermal_cutouts_um.begin(), board.thermal_cutouts_um.end(), valid_polygon)) {
        out_error = "invalid thermal boundary";
        return false;
    }
    const int nx = grid.nx;
    const int ny = grid.ny;
    const auto plane = static_cast<std::size_t>(nx) * static_cast<std::size_t>(ny);
    out_in_board.resize(plane);
    for (int iy = 0; iy < ny; ++iy) {
        for (int ix = 0; ix < nx; ++ix) {
            const auto p = grid.cell_center_um(ix, iy);
            bool inside = point_in_polygon(p, board.thermal_outline_um);
            for (const auto& cut : board.thermal_cutouts_um) {
                if (point_in_polygon(p, cut)) inside = false;
            }
            out_in_board[grid.cell_index(0, ix, iy)] = inside;
        }
    }
    if (std::none_of(out_in_board.begin(), out_in_board.end(), [](auto v) { return v != 0; })) {
        out_error = "no cell center is on the board";
        return false;
    }
    return true;
}

struct PackageContacts {
    std::map<std::size_t, double> areas;
    int usable_pad_count = 0;
    bool exposed = false;
};

// Collect usable pad contacts on the mounting face of one package.
// Both add_package() and check_still_air_model_scope() share this filter.
PackageContacts collect_package_contacts(
    const ThermalDcBoard& board,
    const GridSpec& grid,
    const RasterizedCopper& rc,
    const std::vector<std::uint8_t>& in_board,
    const PartHeatSource& hs,
    std::size_t face_cell_offset) {
    PackageContacts out;
    if (hs.ref.empty() || hs.layer < 0 || hs.layer >= grid.num_layers) return out;
    const auto& data = hs.package;
    const auto plane = grid.total_cells() / static_cast<std::size_t>(grid.num_layers);
    for (std::size_t i = 0; i < board.pads.size(); ++i) {
        const auto& pad = board.pads[i];
        if (pad.ref != hs.ref) continue;
        const bool ep = data.exposed_pins.empty()
                            ? pad.exposed
                            : (std::find(data.exposed_pins.begin(),
                                         data.exposed_pins.end(),
                                         pad.pin) != data.exposed_pins.end());
        const auto on_face = [&](std::size_t cell) {
            return cell / plane == static_cast<std::size_t>(hs.layer) &&
                   (in_board.empty() || in_board[cell % plane]);
        };
        const auto& cells = rc.pad_cells[i];
        const auto count = std::count_if(cells.begin(), cells.end(), on_face);
        if (!count) continue;
        const double area = solid_union_area({pad.shape_um});
        if (!(area > 0.0) || !std::isfinite(area)) continue;
        ++out.usable_pad_count;
        if (ep) {
            if (!out.exposed) {
                out.areas.clear();
                out.exposed = true;
            }
        } else if (out.exposed) {
            continue;
        }
        for (auto cell : cells) {
            if (on_face(cell)) {
                out.areas[face_cell_offset + cell % plane] += area / static_cast<double>(count);
            }
        }
    }
    return out;
}

void append_vertical_stacking_exclusion(
    const ThermalDcBoard& board,
    const ThermalDcOptions& opt,
    std::vector<StillAirScopeExclusion>& exclusions) {
    if (!opt.surface_loss.has_value() ||
        opt.surface_loss->orientation != BoardOrientation::Vertical) {
        return;
    }
    std::vector<std::size_t> powered;
    for (std::size_t i = 0; i < board.heat_sources.size(); ++i) {
        const auto& hs = board.heat_sources[i];
        if (!(hs.power_w > 0.0)) continue;
        if (!is_finite_pos(hs.footprint_um.x1 - hs.footprint_um.x0) ||
            !is_finite_pos(hs.footprint_um.y1 - hs.footprint_um.y0)) {
            continue;
        }
        powered.push_back(i);
    }
    std::set<std::string> stacked_refs;
    for (std::size_t a = 0; a < powered.size(); ++a) {
        const auto& ha = board.heat_sources[powered[a]];
        for (std::size_t b = a + 1; b < powered.size(); ++b) {
            const auto& hb = board.heat_sources[powered[b]];
            if (ha.footprint_um.y1 <= hb.footprint_um.y0 ||
                hb.footprint_um.y1 <= ha.footprint_um.y0) {
                stacked_refs.insert(ha.ref.empty() ? ("part_" + std::to_string(powered[a])) : ha.ref);
                stacked_refs.insert(hb.ref.empty() ? ("part_" + std::to_string(powered[b])) : hb.ref);
            }
        }
    }
    if (!stacked_refs.empty()) {
        std::string refs;
        for (const auto& r : stacked_refs) {
            if (!refs.empty()) refs += ",";
            refs += r;
        }
        exclusions.push_back({
            "still_air.vertical_stacked_heat_sources",
            std::move(refs),
            "Uniform vertical still-air film does not model rising warm air between stacked heated parts.",
        });
    }
}

StillAirScopeCheck check_still_air_model_scope_on_grid(
    const ThermalDcBoard& board,
    const GridSpec& grid,
    const RasterizedCopper& rc,
    const std::vector<std::uint8_t>& in_board,
    const ThermalDcOptions& opt) {
    StillAirScopeCheck out;
    if (!opt.surface_loss.has_value() || !(opt.surface_loss->air_speed_m_s == 0.0)) {
        return out;
    }

    // Rule 1: Exclude powered two-resistor packages with no usable exposed thermal pad
    // and two or more usable lead pad contacts on the mounting face.
    for (const auto& hs : board.heat_sources) {
        if (!(hs.power_w > 0.0) || !hs.package.theta_jb_c_per_w.has_value() ||
            !hs.package.valid() || hs.ref.empty()) {
            continue;
        }
        const PackageContacts contacts =
            collect_package_contacts(board, grid, rc, in_board, hs, 0);
        if (!contacts.exposed && contacts.usable_pad_count >= 2) {
            out.exclusions.push_back({
                "still_air.non_exposed_leaded_package",
                hs.ref,
                "Two-resistor model without a usable exposed thermal pad predicts still-air junction temperature too low.",
            });
        }
    }

    // Rule 2: Exclude vertically stacked powered parts on a vertical board.
    append_vertical_stacking_exclusion(board, opt, out.exclusions);
    out.in_scope = out.exclusions.empty();
    return out;
}

// Use only the mounting face. A through pad must not count once per layer.
// Divide the pad area equally over its raster cells. Combine shared cells.
bool add_package(const ThermalDcBoard& board, const GridSpec& grid, const RasterizedCopper& rc,
                 std::size_t source, bool variable_surface, ThermalSystemCache& out,
                 std::vector<double>& shunt, std::string& error) {
    const auto& hs = board.heat_sources[source];
    const auto& data = hs.package;
    if (!data.theta_jb_c_per_w) return false;
    if (!data.valid()) {
        error = "invalid package thermal data for " + hs.ref;
        return false;
    }
    const auto plane = grid.total_cells() / grid.num_layers;
    const auto face = static_cast<std::size_t>(out.copper_sheet[hs.layer]) * plane;
    const PackageContacts contacts =
        collect_package_contacts(board, grid, rc, out.in_board, hs, face);
    const auto& areas = contacts.areas;
    const bool exposed = contacts.exposed;
    if (areas.empty()) return false;
    double total = 0;
    for (const auto& entry : areas) total += entry.second;

    // Append the extra rows after the board grid. Multigrid groups them with
    // a contact cell. The fine matrix retains each separate resistance.
    if (out.node_cells.empty()) {
        out.node_cells.resize(out.total_cells);
        std::iota(out.node_cells.begin(), out.node_cells.end(), std::size_t{0});
    }
    const auto junction = shunt.size();
    const auto first = out.edges.size();
    for (const auto& [cell, area] : areas) {
        out.edges.push_back({junction, cell, (area / total) / *data.theta_jb_c_per_w});
    }
    shunt.push_back(0);
    out.part_power_w.push_back(hs.power_w);
    out.node_cells.push_back(areas.begin()->first);
    PackageNodes nodes{source, junction, first, out.edges.size(), 0.0, 0.0, 1.0, hs.layer == 0, false, exposed};
    if (data.theta_jc_c_per_w) {
        const auto& box = hs.footprint_um;
        nodes.case_area_m2 = (box.x1 - box.x0) * (box.y1 - box.y0) * 1e-12;
        nodes.has_case = true;
        const double film = hs.layer == 0 ? board.materials.effective_film_top()
                                          : board.materials.effective_film_bot();
        nodes.case_film = variable_surface ? 0.0 : film * nodes.case_area_m2;
        out.edges.push_back({junction, junction + 1, 1.0 / *data.theta_jc_c_per_w});
        shunt.push_back(nodes.case_film);
        out.part_power_w.push_back(0);
        out.node_cells.push_back(areas.begin()->first);
    }
    out.packages.push_back(nodes);
    return true;
}


// Assemble opt-in heatsink/chassis nodes, contact edges, and surface area masks.
bool add_thermal_contacts(
    const ThermalDcBoard& board,
    const GridSpec& grid,
    const ThermalDcOptions& opt,
    ThermalSystemCache& out,
    std::vector<double>& diag_shunt,
    std::string& out_error) {
    if (!opt.thermal_contacts || opt.thermal_contacts->empty()) return true;
    const auto& cfg = *opt.thermal_contacts;
    const int nx = grid.nx;
    const int ny = grid.ny;
    const std::size_t n_cells = out.total_cells;
    const std::size_t plane = static_cast<std::size_t>(nx) * static_cast<std::size_t>(ny);
    const double a_cell_m2 = grid.dx_m * grid.dy_m;

    if (out.node_cells.empty()) {
        out.node_cells.resize(n_cells);
        std::iota(out.node_cells.begin(), out.node_cells.end(), std::size_t{0});
    }

    std::size_t default_cell = 0;
    if (!out.in_board.empty()) {
        for (std::size_t i = 0; i < plane; ++i) {
            if (out.in_board[i]) {
                default_cell = i;
                break;
            }
        }
    }

    std::map<std::string, std::size_t> sink_by_id;
    std::vector<double> nominal_q_by_sink(cfg.sinks.size(), 0.0);
    for (std::size_t si = 0; si < cfg.sinks.size(); ++si) {
        sink_by_id[cfg.sinks[si].id] = si;
    }

    std::map<std::string, std::size_t> pkg_by_ref;
    for (std::size_t pi = 0; pi < out.packages.size(); ++pi) {
        const auto& hs = board.heat_sources[out.packages[pi].source];
        if (!hs.ref.empty() && pkg_by_ref.find(hs.ref) == pkg_by_ref.end()) {
            pkg_by_ref[hs.ref] = pi;
        }
    }

    for (const auto& c : cfg.contacts) {
        if (!thermal_contact_is_active(c, nullptr)) continue;
        const auto sit = sink_by_id.find(c.sink_id);
        if (sit == sink_by_id.end()) continue;
        if (c.target == ThermalContactTarget::CaseTop) {
            const auto pit = pkg_by_ref.find(c.part_ref);
            if (pit != pkg_by_ref.end()) {
                nominal_q_by_sink[sit->second] +=
                    board.heat_sources[out.packages[pit->second].source].power_w;
            }
        }
    }

    out.sinks.clear();
    out.sinks.reserve(cfg.sinks.size());
    for (std::size_t si = 0; si < cfg.sinks.size(); ++si) {
        const auto& spec = cfg.sinks[si];
        double q_init = nominal_q_by_sink[si];
        if (q_init <= 0.0 && !spec.r_sa_curve.empty()) {
            q_init = 0.5 * (spec.r_sa_curve.front().power_w + spec.r_sa_curve.back().power_w);
        }
        const ResolvedSinkCurveEval ev = evaluate_sink_r_sa(spec, q_init);
        SinkNodeCache s;
        s.spec_index = si;
        s.node = diag_shunt.size();
        s.g_sa = 1.0 / ev.r_sa_k_per_w;
        s.ref_temp_c = resolve_sink_ref_temp_c(spec, board.materials.ambient_c, &s.ref_temp_source);
        s.ref_offset_c = s.ref_temp_c - board.materials.ambient_c;
        s.is_curve = ev.is_curve;
        diag_shunt.push_back(s.g_sa);
        out.part_power_w.push_back(0.0);
        out.node_cells.push_back(default_cell);
        out.sinks.push_back(std::move(s));
    }

    std::vector<double> covered_case_area_m2(out.packages.size(), 0.0);
    std::vector<double> cov_top;
    std::vector<double> cov_bot;

    out.contacts.clear();
    out.contacts.reserve(cfg.contacts.size());
    for (std::size_t ci = 0; ci < cfg.contacts.size(); ++ci) {
        const auto& c = cfg.contacts[ci];
        const std::size_t si = sink_by_id.at(c.sink_id);
        SinkNodeCache& sink = out.sinks[si];

        ContactEdgeCache ce;
        ce.spec_index = ci;
        ce.sink_index = si;
        ce.declared_overlap_mm2 = c.overlap_area_mm2.value_or(0.0);

        if (c.uncertain_geometry) {
            out.contact_diagnostics.push_back({
                ThermalContactDiagCode::UncertainGeometry,
                ThermalContactSeverity::Warning,
                c.id,
                "contact " + c.id + " is flagged as having uncertain mounting geometry",
            });
        }

        if (!thermal_contact_is_active(c, &out.contact_diagnostics)) {
            ce.active = false;
            out.contacts.push_back(ce);
            continue;
        }

        if (c.target == ThermalContactTarget::CaseTop) {
            const auto pit = pkg_by_ref.find(c.part_ref);
            if (pit == pkg_by_ref.end() || !out.packages[pit->second].has_case) {
                const std::string msg =
                    "case contact " + c.id + " requires theta_jb and theta_jc for part " + c.part_ref;
                out.contact_diagnostics.push_back({
                    ThermalContactDiagCode::MissingTarget,
                    ThermalContactSeverity::Error,
                    c.id,
                    msg,
                });
                out_error = msg;
                return false;
            }
            const std::size_t pi = pit->second;
            const auto& pkg = out.packages[pi];
            const double case_area_mm2 = pkg.case_area_m2 * 1e6;
            const double decl_mm2 = c.overlap_area_mm2.value_or(case_area_mm2);
            ce.declared_overlap_mm2 = decl_mm2;

            const auto r_if = compute_contact_interface_r_k_per_w(
                c, decl_mm2, out.contact_diagnostics, out_error);
            if (!r_if.has_value()) return false;

            if (decl_mm2 > case_area_mm2 * (1.0 + 1e-6)) {
                out.contact_diagnostics.push_back({
                    ThermalContactDiagCode::UncertainGeometry,
                    ThermalContactSeverity::Warning,
                    c.id,
                    "contact " + c.id + " declared overlap exceeds package case area",
                });
            } else if (decl_mm2 < case_area_mm2 * (1.0 - 1e-6)) {
                out.contact_diagnostics.push_back({
                    ThermalContactDiagCode::PartialOverlap,
                    ThermalContactSeverity::Warning,
                    c.id,
                    "contact " + c.id + " covers only part of the package case",
                });
            }

            const double eff_cov_mm2 = std::min(decl_mm2, case_area_mm2);
            covered_case_area_m2[pi] += eff_cov_mm2 * 1e-6;
            ce.masked_area_mm2 = eff_cov_mm2;
            ce.covered_fraction =
                (case_area_mm2 > 0.0) ? std::clamp(eff_cov_mm2 / case_area_mm2, 0.0, 1.0) : 0.0;
            ce.interface_r_k_per_w = *r_if;
            ce.active = true;
            ce.first_edge = out.edges.size();
            out.edges.push_back({pkg.junction + 1, sink.node, 1.0 / *r_if});
            ce.end_edge = out.edges.size();
            if (!sink.has_active_contact) {
                out.node_cells[sink.node] = out.node_cells[pkg.junction + 1];
                sink.has_active_contact = true;
            }
            out.contacts.push_back(ce);
        } else {
            struct CellOverlap {
                std::size_t cell;
                double area_m2;
            };
            std::vector<CellOverlap> overlaps;
            double geom_area_m2 = 0.0;
            for (int iy = 0; iy < ny; ++iy) {
                const double cy0 = grid.domain_um.y0 + static_cast<double>(iy) * grid.dy_um;
                const double cy1 = cy0 + grid.dy_um;
                const double oy = std::min(cy1, c.region_um.y1) - std::max(cy0, c.region_um.y0);
                if (oy <= 0.0) continue;
                for (int ix = 0; ix < nx; ++ix) {
                    if (!out.in_board.empty() && !out.in_board[grid.cell_index(0, ix, iy)]) continue;
                    const double cx0 = grid.domain_um.x0 + static_cast<double>(ix) * grid.dx_um;
                    const double cx1 = cx0 + grid.dx_um;
                    const double ox = std::min(cx1, c.region_um.x1) - std::max(cx0, c.region_um.x0);
                    if (ox <= 0.0) continue;
                    const double a_m2 = ox * oy * 1e-12;
                    overlaps.push_back({grid.cell_index(out.copper_sheet[c.layer], ix, iy), a_m2});
                    geom_area_m2 += a_m2;
                }
            }
            if (!(geom_area_m2 > 0.0)) {
                out.contact_diagnostics.push_back({
                    ThermalContactDiagCode::ZeroOverlap,
                    ThermalContactSeverity::Warning,
                    c.id,
                    "board contact " + c.id + " does not overlap active board cells; cooling credit is set to 0 W",
                });
                out.contact_diagnostics.push_back({
                    ThermalContactDiagCode::UncertainGeometry,
                    ThermalContactSeverity::Warning,
                    c.id,
                    "board contact " + c.id + " lies outside active board copper",
                });
                ce.active = false;
                out.contacts.push_back(ce);
                continue;
            }
            const double box_area_m2 =
                (c.region_um.x1 - c.region_um.x0) * (c.region_um.y1 - c.region_um.y0) * 1e-12;
            if (geom_area_m2 < box_area_m2 * (1.0 - 1e-6)) {
                out.contact_diagnostics.push_back({
                    ThermalContactDiagCode::UncertainGeometry,
                    ThermalContactSeverity::Warning,
                    c.id,
                    "board contact " + c.id + " extends outside the board outline or into a cutout",
                });
            }
            const double geom_mm2 = geom_area_m2 * 1e6;
            const double decl_mm2 = c.overlap_area_mm2.value_or(geom_mm2);
            ce.declared_overlap_mm2 = decl_mm2;

            const auto r_if = compute_contact_interface_r_k_per_w(
                c, decl_mm2, out.contact_diagnostics, out_error);
            if (!r_if.has_value()) return false;

            if (decl_mm2 > geom_mm2 * (1.0 + 1e-6)) {
                out.contact_diagnostics.push_back({
                    ThermalContactDiagCode::UncertainGeometry,
                    ThermalContactSeverity::Warning,
                    c.id,
                    "board contact " + c.id + " declared overlap exceeds active region area",
                });
            } else if (decl_mm2 < geom_mm2 * (1.0 - 1e-6)) {
                out.contact_diagnostics.push_back({
                    ThermalContactDiagCode::PartialOverlap,
                    ThermalContactSeverity::Warning,
                    c.id,
                    "board contact " + c.id + " covers only part of the board region",
                });
            }

            const double cov_ratio = std::clamp(decl_mm2 / geom_mm2, 0.0, 1.0);
            const double g_total = 1.0 / *r_if;
            ce.masked_area_mm2 = geom_mm2 * cov_ratio;
            ce.covered_fraction = cov_ratio;
            ce.interface_r_k_per_w = *r_if;
            ce.active = true;
            ce.first_edge = out.edges.size();

            std::vector<double>* cov_face = nullptr;
            if (c.layer == 0) {
                if (cov_top.empty()) cov_top.assign(plane, 0.0);
                cov_face = &cov_top;
            } else {
                if (cov_bot.empty()) cov_bot.assign(plane, 0.0);
                cov_face = &cov_bot;
            }
            for (const auto& ov : overlaps) {
                out.edges.push_back({ov.cell, sink.node, g_total * (ov.area_m2 / geom_area_m2)});
                (*cov_face)[ov.cell % plane] += (ov.area_m2 / a_cell_m2) * cov_ratio;
                if (!sink.has_active_contact) {
                    out.node_cells[sink.node] = ov.cell;
                    sink.has_active_contact = true;
                }
            }
            ce.end_edge = out.edges.size();
            out.contacts.push_back(ce);
        }
    }

    // Apply single-counted covered-area masks to package cases and outer board faces.
    for (std::size_t pi = 0; pi < out.packages.size(); ++pi) {
        auto& pkg = out.packages[pi];
        if (!pkg.has_case || !(covered_case_area_m2[pi] > 0.0)) continue;
        pkg.case_uncovered_fraction =
            std::clamp(1.0 - covered_case_area_m2[pi] / pkg.case_area_m2, 0.0, 1.0);
        if (!opt.surface_loss) {
            const double old_film = pkg.case_film;
            pkg.case_film = old_film * pkg.case_uncovered_fraction;
            diag_shunt[pkg.junction + 1] += (pkg.case_film - old_film);
        }
    }
    if (!cov_top.empty()) {
        out.uncovered_top.resize(plane);
        for (std::size_t i = 0; i < plane; ++i) {
            out.uncovered_top[i] = std::clamp(1.0 - cov_top[i], 0.0, 1.0);
            if (!opt.surface_loss) {
                const double old_g = out.g_conv_top[i];
                const double new_g = old_g * out.uncovered_top[i];
                out.g_conv_top[i] = new_g;
                diag_shunt[i] += (new_g - old_g);
            }
        }
    }
    if (!cov_bot.empty()) {
        out.uncovered_bot.resize(plane);
        const std::size_t last = n_cells - plane;
        for (std::size_t i = 0; i < plane; ++i) {
            out.uncovered_bot[i] = std::clamp(1.0 - cov_bot[i], 0.0, 1.0);
            if (!opt.surface_loss) {
                const double old_g = out.g_conv_bot[last + i];
                const double new_g = old_g * out.uncovered_bot[i];
                out.g_conv_bot[last + i] = new_g;
                diag_shunt[last + i] += (new_g - old_g);
            }
        }
    }
    return true;
}

struct CellLoad {
    std::size_t cell;
    double watts;
};
using SourceLoads = std::vector<std::vector<CellLoad>>;

bool build_thermal_system(
    const ThermalDcBoard& board,
    const GridSpec& grid,
    const ThermalDcOptions& opt,
    ThermalSystemCache& out,
    std::string& out_error,
    SourceLoads* supports = nullptr,
    std::vector<double>* copper_fill = nullptr) {
    const int L = grid.num_layers;
    const int nx = grid.nx;
    const int ny = grid.ny;
    const auto plane = static_cast<std::size_t>(nx) * static_cast<std::size_t>(ny);

    if (opt.surface_loss) {
        const auto& model = *opt.surface_loss;
        if ((model.orientation != BoardOrientation::Vertical &&
             model.orientation != BoardOrientation::TopUp &&
             model.orientation != BoardOrientation::TopDown) ||
            !is_finite_nonneg(model.emissivity) || model.emissivity > 1.0 ||
            !is_finite_pos(board.materials.ambient_c + 273.15) ||
            !is_finite_pos(board.materials.ambient_c + model.initial_rise_c + 273.15)) {
            out_error = "invalid surface orientation, emissivity or temperature";
            return false;
        }
        if (!validate_forced_air_params(
                model.air_speed_m_s,
                model.air_angle_deg,
                model.air_channel_height_m,
                model.convection_mode,
                out_error)) {
            return false;
        }
    }
    const bool has_contacts_cfg = opt.thermal_contacts && !opt.thermal_contacts->empty();
    if (has_contacts_cfg) {
        if (!validate_thermal_contacts(
                *opt.thermal_contacts, board.materials.ambient_c, L,
                out.contact_diagnostics, out_error)) {
            return false;
        }
    }
    const double h_top = opt.surface_loss ? 0.0 : board.materials.effective_film_top();
    const double h_bot = opt.surface_loss ? 0.0 : board.materials.effective_film_bot();
    if (!opt.surface_loss && !has_contacts_cfg && h_top <= 0.0 && h_bot <= 0.0 && board.fixed_temps.empty()) {
        out_error = "thermal solve requires positive outer-face film coefficient or fixed-temperature boundary";
        return false;
    }

    out.dielectric_sublayers = compute_dielectric_sublayers(board.stackup, opt);
    out.copper_sheet.assign(static_cast<std::size_t>(L), 0);
    int cur_sheet = 0;
    for (int l = 0; l < L; ++l) {
        out.copper_sheet[static_cast<std::size_t>(l)] = cur_sheet;
        ++cur_sheet;
        if (l + 1 < L) {
            cur_sheet += out.dielectric_sublayers[static_cast<std::size_t>(l)];
        }
    }
    out.total_sheets = cur_sheet;
    const std::size_t n_thermal = static_cast<std::size_t>(out.total_sheets) * plane;
    out.total_cells = n_thermal;

    // Rasterize all copper across all nets for thermal lateral sheet conductance.
    const RasterizedCopper rc = rasterize_copper(board, grid, false, {});

    if (copper_fill) *copper_fill = rc.fill;

    // Compute per-cell lateral sheet thermal conductance K_sq (W/K) on copper
    // sheets and optional internal FR-4 dielectric sub-layers.
    std::vector<double> k_sq(n_thermal, 0.0);
    const double k_cu = board.materials.copper_k_w_mk;
    const double k_fr4_xy = board.materials.fr4_k_inplane_w_mk;
    const double k_fr4_z = board.materials.fr4_k_through_w_mk;

    for (int l = 0; l < L; ++l) {
        const std::size_t ul = static_cast<std::size_t>(l);
        const int s_cu = out.copper_sheet[ul];
        const double t_cu_m = board.stackup.layer_thickness_um[ul] * kUmToM;
        double t_fr4_m = 0.0;
        if (L == 1) {
            t_fr4_m = std::max(0.0, board.stackup.single_layer_substrate_um) * kUmToM;
        } else {
            if (l > 0) {
                const int m_prev = out.dielectric_sublayers[ul - 1];
                const double t_prev = board.stackup.dielectric_um[ul - 1];
                const double dz_prev = (m_prev > 0) ? (t_prev / static_cast<double>(m_prev + 1)) : t_prev;
                t_fr4_m += 0.5 * dz_prev * kUmToM;
            }
            if (l + 1 < L) {
                const int m_next = out.dielectric_sublayers[ul];
                const double t_next = board.stackup.dielectric_um[ul];
                const double dz_next = (m_next > 0) ? (t_next / static_cast<double>(m_next + 1)) : t_next;
                t_fr4_m += 0.5 * dz_next * kUmToM;
            }
        }
        for (int iy = 0; iy < ny; ++iy) {
            for (int ix = 0; ix < nx; ++ix) {
                const std::size_t cidx = grid.cell_index(l, ix, iy);
                const std::size_t tidx = grid.cell_index(s_cu, ix, iy);
                const double f = rc.fill[cidx];
                const double k_layer = (f * k_cu + (1.0 - f) * k_fr4_xy) * t_cu_m + k_fr4_xy * t_fr4_m;
                k_sq[tidx] = std::max(k_layer, 1e-12);
            }
        }
        if (l + 1 < L) {
            const int m = out.dielectric_sublayers[ul];
            if (m > 0) {
                const double dz_m = (board.stackup.dielectric_um[ul] / static_cast<double>(m + 1)) * kUmToM;
                const double k_sub = std::max(k_fr4_xy * dz_m, 1e-12);
                for (int k = 1; k <= m; ++k) {
                    const int s_sub = s_cu + k;
                    for (int iy = 0; iy < ny; ++iy) {
                        for (int ix = 0; ix < nx; ++ix) {
                            k_sq[grid.cell_index(s_sub, ix, iy)] = k_sub;
                        }
                    }
                }
            }
        }
    }

    out.edges.clear();
    out.edges.reserve(n_thermal * 3);

    // Lateral thermal conduction edges on all copper sheets and FR-4 sub-layers.
    const double aspect_x = grid.dy_m / grid.dx_m;
    const double aspect_y = grid.dx_m / grid.dy_m;
    for (int s = 0; s < out.total_sheets; ++s) {
        for (int iy = 0; iy < ny; ++iy) {
            for (int ix = 0; ix < nx; ++ix) {
                const std::size_t g0 = grid.cell_index(s, ix, iy);
                const double k0 = k_sq[g0];
                if (ix + 1 < nx) {
                    const std::size_t g1 = grid.cell_index(s, ix + 1, iy);
                    const double k1 = k_sq[g1];
                    const double g_th = aspect_x * (2.0 * k0 * k1) / (k0 + k1);
                    out.edges.push_back({g0, g1, g_th});
                }
                if (iy + 1 < ny) {
                    const std::size_t g1 = grid.cell_index(s, ix, iy + 1);
                    const double k1 = k_sq[g1];
                    const double g_th = aspect_y * (2.0 * k0 * k1) / (k0 + k1);
                    out.edges.push_back({g0, g1, g_th});
                }
            }
        }
    }

    // Vertical dielectric thermal coupling between adjacent copper layers (and any sub-layers).
    const double a_cell_m2 = grid.dx_m * grid.dy_m;
    for (int l = 0; l + 1 < L; ++l) {
        const std::size_t ul = static_cast<std::size_t>(l);
        const int m = out.dielectric_sublayers[ul];
        const int s_top = out.copper_sheet[ul];
        const int s_bot = out.copper_sheet[ul + 1];
        const double t_diel_m = board.stackup.dielectric_um[ul] * kUmToM;
        const double t_top_m = board.stackup.layer_thickness_um[ul] * kUmToM;
        const double t_bot_m = board.stackup.layer_thickness_um[ul + 1] * kUmToM;
        if (m == 0) {
            const double r_spec = t_diel_m / k_fr4_z + 0.5 * (t_top_m + t_bot_m) / k_cu;
            const double g_z = a_cell_m2 / r_spec;
            for (int iy = 0; iy < ny; ++iy) {
                for (int ix = 0; ix < nx; ++ix) {
                    out.edges.push_back({grid.cell_index(s_top, ix, iy), grid.cell_index(s_bot, ix, iy), g_z});
                }
            }
        } else {
            const double dz_m = t_diel_m / static_cast<double>(m + 1);
            for (int step = 0; step <= m; ++step) {
                double r_spec = dz_m / k_fr4_z;
                if (step == 0) r_spec += 0.5 * t_top_m / k_cu;
                if (step == m) r_spec += 0.5 * t_bot_m / k_cu;
                const double g_z = a_cell_m2 / r_spec;
                const int s0 = s_top + step;
                const int s1 = s0 + 1;
                for (int iy = 0; iy < ny; ++iy) {
                    for (int ix = 0; ix < nx; ++ix) {
                        out.edges.push_back({grid.cell_index(s0, ix, iy), grid.cell_index(s1, ix, iy), g_z});
                    }
                }
            }
        }
    }

    // Vertical copper barrel thermal coupling from all vias & through-hole pads.
    out.first_barrel = out.edges.size();
    auto add_thermal_barrel = [&](Vec2 pos_um, double effective_area_mm2,
                                  int top_l, int bot_l) {
        if (!grid.domain_um.contains(pos_um)) return;
        const int lo = std::clamp(std::min(top_l, bot_l), 0, L - 1);
        const int hi = std::clamp(std::max(top_l, bot_l), 0, L - 1);
        if (hi <= lo) return;
        const double area_m2 = effective_area_mm2 * 1e-6;
        if (!(area_m2 > 0.0)) return;
        const int ix = grid.clamp_ix(pos_um.x);
        const int iy = grid.clamp_iy(pos_um.y);
        for (int l = lo; l < hi; ++l) {
            const double len_m = vertical_step_length_m(board.stackup, l);
            const double g_via = k_cu * area_m2 / len_m;
            const int s0 = out.copper_sheet[static_cast<std::size_t>(l)];
            const int s1 = out.copper_sheet[static_cast<std::size_t>(l + 1)];
            out.edges.push_back({grid.cell_index(s0, ix, iy), grid.cell_index(s1, ix, iy), g_via});
        }
    };
    for (const auto& via : board.vias) {
        if (!is_finite_pos(via.drill_um)) continue;
        double eff_area_mm2 = 0.0;
        if (opt.model_via_kind_and_fill || via.filled || via.bore_fill_k_w_mk > 0.0) {
            const auto bd = compute_via_barrel_conduction(
                via.via_type, via.drill_um, via.plating_um, via.filled,
                via.bore_fill_k_w_mk, via.bore_fill_sigma_s_m, board.materials);
            eff_area_mm2 = bd.effective_thermal_area_mm2;
        } else {
            const double plating = (via.plating_um > 0.0) ? via.plating_um : board.materials.via_plating_um;
            eff_area_mm2 = ThermalDcMaterials::via_barrel_area_mm2(via.drill_um, plating);
        }
        add_thermal_barrel(via.pos_um, eff_area_mm2, via.top_layer, via.bot_layer);
    }
    for (const auto& pad : board.pads) {
        if (pad.top_layer >= 0 && pad.bot_layer > pad.top_layer && is_finite_pos(pad.drill_um)) {
            const bool use_lead = opt.model_soldered_pth_leads || pad.soldered_lead;
            const double plating = (pad.plating_um > 0.0)
                                       ? pad.plating_um
                                       : (use_lead ? opt.pth_barrel_plating_um : board.materials.via_plating_um);
            double eff_area_mm2 = ThermalDcMaterials::via_barrel_area_mm2(pad.drill_um, plating);
            if (use_lead && pad.soldered_lead_thermal_k_w_mk > 0.0 && k_cu > 0.0) {
                const double inner_d_mm = std::max(0.0, (pad.drill_um - 2.0 * plating) * 1e-3);
                const double bore_mm2 = 0.25 * kPi * inner_d_mm * inner_d_mm;
                eff_area_mm2 += bore_mm2 * (pad.soldered_lead_thermal_k_w_mk / k_cu);
            }
            add_thermal_barrel(pad.center_um, eff_area_mm2, pad.top_layer, pad.bot_layer);
        }
    }

    if (!build_thermal_board_mask(board, grid, out.in_board, out_error)) {
        return false;
    }
    if (!out.in_board.empty()) {
        auto outside = [&](const SymEdge& e) {
            return !out.in_board[e.u % plane] || !out.in_board[e.v % plane];
        };
        if (supports) {
            const auto first = out.edges.begin() + static_cast<std::ptrdiff_t>(out.first_barrel);
            out.first_barrel -= static_cast<std::size_t>(std::count_if(out.edges.begin(), first, outside));
        }
        std::erase_if(out.edges, outside);
    }
    out.end_barrel = out.edges.size();

    out.still_air_exclusions.clear();
    if (opt.surface_loss && opt.surface_loss->air_speed_m_s == 0.0) {
        const StillAirScopeCheck scope =
            check_still_air_model_scope_on_grid(board, grid, rc, out.in_board, opt);
        out.still_air_exclusions = scope.exclusions;
        if (!opt.allow_out_of_scope_still_air && !scope.in_scope) {
            out_error = scope.refusal_message();
            return false;
        }
    }

    // Outer-face convective film conductance to ambient.
    out.g_conv_top.assign(n_thermal, 0.0);
    out.g_conv_bot.assign(n_thermal, 0.0);
    std::vector<double> diag_shunt(n_thermal, 0.0);
    const int s_first = out.copper_sheet[0];
    const int s_last = out.copper_sheet[static_cast<std::size_t>(L - 1)];
    for (int iy = 0; iy < ny; ++iy) {
        for (int ix = 0; ix < nx; ++ix) {
            const std::size_t top_idx = grid.cell_index(s_first, ix, iy);
            const std::size_t bot_idx = grid.cell_index(s_last, ix, iy);
            out.g_conv_top[top_idx] = h_top * a_cell_m2;
            out.g_conv_bot[bot_idx] = h_bot * a_cell_m2;
            diag_shunt[top_idx] += h_top * a_cell_m2;
            diag_shunt[bot_idx] += h_bot * a_cell_m2;
        }
    }

    // Optional Dirichlet fixed-temperature boundary cells (in theta = T - T_amb).
    out.dir_mask.assign(n_thermal, std::uint8_t{0});
    out.dir_theta.assign(n_thermal, 0.0);
    for (const auto& ft : board.fixed_temps) {
        if (ft.region_um.empty() || !std::isfinite(ft.temp_c)) {
            out_error = "invalid fixed temperature boundary";
            return false;
        }
        const int s0 = (ft.layer < 0)
                           ? 0
                           : out.copper_sheet[static_cast<std::size_t>(std::clamp(ft.layer, 0, L - 1))];
        const int s1 = (ft.layer < 0)
                           ? (out.total_sheets - 1)
                           : s0;
        for (int s = s0; s <= s1; ++s) {
            for (int iy = 0; iy < ny; ++iy) {
                for (int ix = 0; ix < nx; ++ix) {
                    if (ft.region_um.contains(grid.cell_center_um(ix, iy))) {
                        const std::size_t idx = grid.cell_index(s, ix, iy);
                        out.dir_mask[idx] = std::uint8_t{1};
                        out.dir_theta[idx] = ft.temp_c - board.materials.ambient_c;
                    }
                }
            }
        }
    }

    // Retain full grid indices. Isolate each exterior cell at ambient temperature.
    if (!out.in_board.empty()) {
        for (std::size_t i = 0; i < n_thermal; ++i) {
            if (out.in_board[i % plane]) continue;
            out.dir_mask[i] = 1;
            out.dir_theta[i] = 0;
            out.g_conv_top[i] = out.g_conv_bot[i] = 0;
        }
    }

    // Distribute the full load over the footprint area on the board.
    out.part_power_w.assign(n_thermal, 0.0);
    out.q_parts_w = 0.0;
    for (std::size_t source = 0; source < board.heat_sources.size(); ++source) {
        const auto& hs = board.heat_sources[source];
        if (!std::isfinite(hs.power_w) || hs.power_w < 0.0) {
            out_error = "part heat source power must be finite and non-negative";
            return false;
        }
        if (supports) supports->emplace_back();
        if (hs.power_w == 0.0 && !hs.package.theta_jb_c_per_w) continue;
        if (hs.layer < 0 || hs.layer >= L) {
            out_error = "part heat source layer out of range";
            return false;
        }
        const auto& box = hs.footprint_um;
        if (!is_finite_pos(box.x1 - box.x0) || !is_finite_pos(box.y1 - box.y0)) {
            out_error = "part heat source has an invalid footprint";
            return false;
        }
        if (add_package(board, grid, rc, source, opt.surface_loss.has_value(), out, diag_shunt, out_error)) {
            out.q_parts_w += hs.power_w;
            continue;
        }
        if (!out_error.empty()) return false;
        if (hs.power_w == 0.0) continue;
        const int s_hs = out.copper_sheet[static_cast<std::size_t>(hs.layer)];
        std::vector<std::pair<std::size_t, double>> cells;
        double area = 0.0;
        for (int iy = 0; iy < ny; ++iy) {
            for (int ix = 0; ix < nx; ++ix) {
                const double overlap = grid.footprint_overlap_um2(ix, iy, box);
                if (overlap > 0.0 &&
                    (out.in_board.empty() || out.in_board[grid.cell_index(0, ix, iy)])) {
                    cells.emplace_back(grid.cell_index(s_hs, ix, iy), overlap);
                    area += overlap;
                }
            }
        }
        if (!is_finite_pos(area)) {
            out_error = "heat source has no valid overlap with the board grid";
            return false;
        }
        for (const auto& [idx, overlap] : cells) {
            const double watts = hs.power_w * (overlap / area);
            out.part_power_w[idx] += watts;
            if (supports) supports->back().push_back({idx, watts});
        }
        out.q_parts_w += hs.power_w;
    }

    if (has_contacts_cfg) {
        if (!add_thermal_contacts(board, grid, opt, out, diag_shunt, out_error)) {
            return false;
        }
        const bool any_active_sink = std::any_of(
            out.sinks.begin(), out.sinks.end(),
            [](const SinkNodeCache& s) { return s.has_active_contact; });
        if (!opt.surface_loss && h_top <= 0.0 && h_bot <= 0.0 && board.fixed_temps.empty() && !any_active_sink) {
            out_error = "thermal solve requires positive outer-face film coefficient, fixed-temperature boundary, or active sink contact";
            return false;
        }
    }

    // Keep the sparsity pattern and the original conduction terms for all rounds.
    const auto nodes = diag_shunt.size();
    out.dir_mask.resize(nodes);
    out.dir_theta.resize(nodes);
    std::vector<double> dummy_rhs(nodes, 0.0);
    out.A = build_spd_csr(nodes, out.edges, diag_shunt, out.dir_mask, out.dir_theta, dummy_rhs);
    for (auto& sink : out.sinks) {
        sink.conduction_diag = out.A.diag[sink.node] - sink.g_sa;
    }
    if (opt.surface_loss) out.conduction_diag = out.A.diag;
    return true;
}

// Use air properties near 300 K. Evaluate the expansion coefficient at the film
// temperature. The vertical height is the Y span. Horizontal plates use A/P.
SurfaceFilm surface_film(const NaturalSurfaceLoss& model, bool top, double length_m,
                         double ambient_c, double face_c) {
    constexpr double k = 0.02624;  // W/(m K)
    constexpr double nu = 15.89e-6;  // m^2/s
    constexpr double pr = 0.707;
    constexpr double sigma = 5.670374419e-8;  // W/(m^2 K^4)
    const double ta = ambient_c + 273.15;
    const double ts = face_c + 273.15;
    const double ra = 9.80665 * std::abs(face_c - ambient_c) * length_m * length_m * length_m *
                      pr / (0.5 * (ts + ta) * nu * nu);
    double nusselt;
    if (model.orientation == BoardOrientation::Vertical) {
        // Churchill and Chu, vertical isothermal plate, full range.
        const double term = 0.825 + 0.387 * std::pow(ra, 1.0 / 6.0) /
            std::pow(1.0 + std::pow(0.492 / pr, 9.0 / 16.0), 8.0 / 27.0);
        nusselt = term * term;
    } else {
        // A cold face reverses the stable and unstable positions. Join the
        // two hot-up branches at their intersection. Use conduction at low Ra.
        const bool up = top == (model.orientation == BoardOrientation::TopUp);
        const double fourth_root = std::sqrt(std::sqrt(ra));
        nusselt = up == (face_c >= ambient_c)
            ? std::max(0.54 * fourth_root, 0.15 * std::cbrt(ra))
            : 0.27 * fourth_root;
        nusselt = std::max(1.0, nusselt);
    }
    // Factor T^4 - Ta^4. This also gives the limit at zero rise.
    return {face_c, k * nusselt / length_m,
            model.emissivity * sigma * (ts + ta) * (ts * ts + ta * ta)};
}

// Use the full sheet count for multigrid. Extra nodes share a contact cell.
PcgResult solve_thermal_pcg(GridSpec grid, const ThermalSystemCache& cache, const ThermalDcOptions& opt,
                            const std::vector<double>& rhs, std::vector<double>& theta) {
    grid.num_layers = cache.total_sheets;
    return solve_pcg(cache.A, rhs, theta, opt, grid,
                     cache.node_cells.empty() ? nullptr : &cache.node_cells);
}

bool solve_temperature(const GridSpec& grid, const ThermalSystemCache& cache, const ThermalDcOptions& opt,
                       const std::vector<double>& rhs, std::vector<double>& theta,
                       ThermalSolveResult& res) {
    const PcgResult pcg = solve_thermal_pcg(grid, cache, opt, rhs, theta);
    res.pcg_iters = pcg.iters;
    res.pcg_rel_residual = pcg.rel_residual;
    res.multigrid_levels = pcg.levels;
    if (!pcg.converged) {
        res.error = pcg.cancelled ? "solver canceled" : "thermal PCG solver failed to converge";
        return false;
    }
    return true;
}

// Update the two boundary diagonals from the original conduction matrix.
// A single-layer board has both terms on the same row.
void set_surface_films(ThermalSystemCache& cache, const GridSpec& grid,
                       const SurfaceLossReport& loss) {
    const double area = grid.dx_m * grid.dy_m;
    const auto plane = static_cast<std::size_t>(grid.nx) * grid.ny;
    const auto last = cache.total_cells - plane;
    const auto set_row = [&](std::size_t i) {
        if (cache.dir_mask[i]) return;
        const double diag = cache.conduction_diag[i] + cache.g_conv_top[i] + cache.g_conv_bot[i];
        auto& a = cache.A;
        a.diag[i] = diag;
        for (auto j = a.row_ptr[i]; j < a.row_ptr[i + 1]; ++j) {
            if (a.col_idx[j] == i) {
                a.values[j] = diag;
                break;
            }
        }
    };
    for (std::size_t i = 0; i < plane; ++i) {
        const double f_top = cache.uncovered_top.empty() ? 1.0 : cache.uncovered_top[i];
        const double f_bot = cache.uncovered_bot.empty() ? 1.0 : cache.uncovered_bot[i];
        cache.g_conv_top[i] = area * loss.top.total_w_m2k() * f_top;
        cache.g_conv_bot[last + i] = area * loss.bottom.total_w_m2k() * f_bot;
        set_row(i);
        if (last != 0) set_row(last + i);
    }
    for (auto& pkg : cache.packages) {
        if (!pkg.has_case) continue;
        const double h = pkg.on_top ? loss.top.total_w_m2k() : loss.bottom.total_w_m2k();
        pkg.case_film = h * pkg.case_area_m2 * pkg.case_uncovered_fraction;
        const std::size_t row = pkg.junction + 1;
        if (cache.dir_mask[row]) continue;
        const double diag = cache.conduction_diag[row] + pkg.case_film;
        auto& a = cache.A;
        a.diag[row] = diag;
        for (auto j = a.row_ptr[row]; j < a.row_ptr[row + 1]; ++j) {
            if (a.col_idx[j] == row) {
                a.values[j] = diag;
                break;
            }
        }
    }
}

// Fixed-temperature cells exchange heat with their own reservoir. Exclude
// them and the exterior cells from both the mean and the surface heat flow.
double mean_rise(const std::vector<double>& theta, const ThermalSystemCache& cache,
                 std::size_t first, std::size_t plane,
                 const std::vector<double>* uncovered = nullptr) {
    if (uncovered != nullptr && !uncovered->empty()) {
        double sum = 0.0;
        double weight = 0.0;
        for (std::size_t k = 0; k < plane; ++k) {
            const std::size_t i = first + k;
            if (cache.dir_mask[i]) continue;
            const double w = (*uncovered)[k];
            if (!(w > 0.0)) continue;
            sum += w * theta[i];
            weight += w;
        }
        return weight > 0.0 ? (sum / weight) : 0.0;
    }
    double sum = 0;
    std::size_t count = 0;
    for (auto i = first; i < first + plane; ++i) {
        if (cache.dir_mask[i]) continue;
        sum += theta[i];
        ++count;
    }
    return count == 0 ? 0.0 : sum / static_cast<double>(count);
}

constexpr int kSurfaceRoundLimit = 64;
constexpr double kSurfaceToleranceC = 1e-6;

bool solve_surface(const GridSpec& grid, ThermalSystemCache& cache, const ThermalDcOptions& opt,
                   const std::vector<double>& rhs, std::vector<double>& theta,
                   ThermalSolveResult& res) {
    const auto& model = *opt.surface_loss;
    const double ambient = res.assumptions.ambient_c;
    const auto plane = static_cast<std::size_t>(grid.nx) * grid.ny;
    if (!res.assumptions.surface_loss) init_surface_assumptions(res.assumptions, opt, &grid);
    auto& loss = *res.assumptions.surface_loss;
    double top = model.initial_rise_c;
    double bottom = top;
    for (int round = 1; round <= kSurfaceRoundLimit; ++round) {
        if (opt.cancelled && opt.cancelled()) {
            res.error = "solver canceled";
            return false;
        }
        const SurfaceFilm top_film = surface_film(model, true, loss.length_m, ambient, ambient + top);
        const SurfaceFilm bot_film = surface_film(model, false, loss.length_m, ambient, ambient + bottom);
        if (!is_finite_pos(top_film.total_w_m2k()) || !is_finite_pos(bot_film.total_w_m2k())) {
            res.error = "invalid surface coefficient";
            return false;
        }
        loss.rounds = round;
        loss.residual_c = std::numeric_limits<double>::quiet_NaN();
        loss.top = top_film;
        loss.bottom = bot_film;
        res.assumptions.film_coeff_top_w_m2k = loss.top.total_w_m2k();
        res.assumptions.film_coeff_bot_w_m2k = loss.bottom.total_w_m2k();
        set_surface_films(cache, grid, loss);
        if (!solve_temperature(grid, cache, opt, rhs, theta, res)) return false;
        const double next_top = mean_rise(
            theta, cache, 0, plane, cache.uncovered_top.empty() ? nullptr : &cache.uncovered_top);
        const double next_bottom = mean_rise(
            theta, cache, cache.total_cells - plane, plane,
            cache.uncovered_bot.empty() ? nullptr : &cache.uncovered_bot);
        if (!is_finite_pos(ambient + next_top + 273.15) ||
            !is_finite_pos(ambient + next_bottom + 273.15)) {
            res.error = "invalid absolute surface temperature";
            return false;
        }
        loss.residual_c = std::max(std::abs(next_top - top), std::abs(next_bottom - bottom));
        if (loss.residual_c <= kSurfaceToleranceC) return true;
        // Relax the update to keep radiation from causing oscillation.
        top = 0.5 * (top + next_top);
        bottom = 0.5 * (bottom + next_bottom);
    }
    res.error = "surface loss did not converge in 64 rounds";
    return false;
}

bool solve_surface_forced_air(
    const GridSpec& grid,
    ThermalSystemCache& cache,
    const ThermalDcOptions& opt,
    const std::vector<double>& rhs,
    std::vector<double>& theta,
    ThermalSolveResult& res) {
    constexpr double kForcedAirToleranceC = 1e-7;
    const auto& model = *opt.surface_loss;
    const double ambient = res.assumptions.ambient_c;
    const double area = grid.dx_m * grid.dy_m;
    const std::size_t plane = static_cast<std::size_t>(grid.nx) * static_cast<std::size_t>(grid.ny);
    const std::size_t last = cache.total_cells - plane;

    if (!res.assumptions.surface_loss) init_surface_assumptions(res.assumptions, opt, &grid);
    auto& loss = *res.assumptions.surface_loss;
    if (!res.assumptions.forced_air) {
        res.assumptions.forced_air = init_forced_air_report(
            model.air_speed_m_s, model.air_angle_deg,
            model.air_channel_height_m, model.convection_mode);
    }
    auto& fa = *res.assumptions.forced_air;

    const ForcedAirGridLayout layout = build_forced_air_grid_layout(
        grid.nx, grid.ny, grid.dx_m, grid.dy_m, cache.in_board,
        model.air_speed_m_s, model.air_angle_deg, model.air_channel_height_m);
    if (!(layout.flow_length_m > 0.0) || layout.h_forced_w_m2k.size() != plane) {
        res.error = "invalid forced-air board layout";
        return false;
    }

    fa.flow_length_m = layout.flow_length_m;
    fa.reynolds_l = forced_air_reynolds(model.air_speed_m_s, layout.flow_length_m);
    fa.nusselt_avg_closed_form =
        forced_air_plate_nusselt_avg(model.air_speed_m_s, layout.flow_length_m);
    fa.mean_forced_conv_w_m2k = layout.mean_forced_conv_w_m2k;

    cache.g_rad_top.assign(plane, 0.0);
    cache.g_rad_bot.assign(plane, 0.0);
    std::vector<double> g_conv_top_face(plane, 0.0);
    std::vector<double> g_conv_bot_face(plane, 0.0);
    std::vector<double> theta_air_top(plane, 0.0);
    std::vector<double> theta_air_bot(plane, 0.0);

    const bool has_mask = (cache.in_board.size() == plane);
    const auto set_row = [&](std::size_t row) {
        if (cache.dir_mask[row]) return;
        double diag = cache.conduction_diag[row];
        if (row < plane) diag += cache.g_conv_top[row] + cache.g_rad_top[row];
        if (row >= last) diag += cache.g_conv_bot[row] + cache.g_rad_bot[row - last];
        auto& a = cache.A;
        a.diag[row] = diag;
        for (auto j = a.row_ptr[row]; j < a.row_ptr[row + 1]; ++j) {
            if (a.col_idx[j] == row) {
                a.values[j] = diag;
                break;
            }
        }
    };

    double top = model.initial_rise_c;
    double bottom = top;
    for (int round = 1; round <= kSurfaceRoundLimit; ++round) {
        if (opt.cancelled && opt.cancelled()) {
            res.error = "solver canceled";
            return false;
        }
        const SurfaceFilm top_nat = surface_film(model, true, loss.length_m, ambient, ambient + top);
        const SurfaceFilm bot_nat = surface_film(model, false, loss.length_m, ambient, ambient + bottom);

        double sum_top_conv = 0.0;
        double sum_bot_conv = 0.0;
        std::size_t active_cells = 0;
        for (std::size_t i = 0; i < plane; ++i) {
            if (has_mask && cache.in_board[i] == 0u) {
                g_conv_top_face[i] = 0.0;
                g_conv_bot_face[i] = 0.0;
                cache.g_conv_top[i] = 0.0;
                cache.g_rad_top[i] = 0.0;
                cache.g_conv_bot[last + i] = 0.0;
                cache.g_rad_bot[i] = 0.0;
                continue;
            }
            const double h_ct = forced_air_combine_convection(
                layout.h_forced_w_m2k[i], top_nat.convection_w_m2k, model.convection_mode);
            const double h_cb = forced_air_combine_convection(
                layout.h_forced_w_m2k[i], bot_nat.convection_w_m2k, model.convection_mode);
            const double f_top = cache.uncovered_top.empty() ? 1.0 : cache.uncovered_top[i];
            const double f_bot = cache.uncovered_bot.empty() ? 1.0 : cache.uncovered_bot[i];
            g_conv_top_face[i] = area * h_ct * f_top;
            g_conv_bot_face[i] = area * h_cb * f_bot;
            cache.g_conv_top[i] = g_conv_top_face[i];
            cache.g_rad_top[i] = area * top_nat.radiation_w_m2k * f_top;
            cache.g_conv_bot[last + i] = g_conv_bot_face[i];
            cache.g_rad_bot[i] = area * bot_nat.radiation_w_m2k * f_bot;
            sum_top_conv += h_ct;
            sum_bot_conv += h_cb;
            ++active_cells;
            set_row(i);
            if (last != 0) set_row(last + i);
        }
        if (active_cells == 0) {
            res.error = "no active board cells for forced air";
            return false;
        }
        const double mean_top_conv = sum_top_conv / static_cast<double>(active_cells);
        const double mean_bot_conv = sum_bot_conv / static_cast<double>(active_cells);
        const SurfaceFilm top_film{ambient + top, mean_top_conv, top_nat.radiation_w_m2k};
        const SurfaceFilm bot_film{ambient + bottom, mean_bot_conv, bot_nat.radiation_w_m2k};
        if (!is_finite_pos(top_film.total_w_m2k()) || !is_finite_pos(bot_film.total_w_m2k())) {
            res.error = "invalid surface coefficient";
            return false;
        }

        loss.rounds = round;
        loss.residual_c = std::numeric_limits<double>::quiet_NaN();
        loss.top = top_film;
        loss.bottom = bot_film;
        res.assumptions.film_coeff_top_w_m2k = top_film.total_w_m2k();
        res.assumptions.film_coeff_bot_w_m2k = bot_film.total_w_m2k();

        for (auto& pkg : cache.packages) {
            if (!pkg.has_case) continue;
            const double h = pkg.on_top ? top_film.total_w_m2k() : bot_film.total_w_m2k();
            pkg.case_film = h * pkg.case_area_m2 * pkg.case_uncovered_fraction;
            const std::size_t row = pkg.junction + 1;
            if (cache.dir_mask[row]) continue;
            const double diag = cache.conduction_diag[row] + pkg.case_film;
            auto& a = cache.A;
            a.diag[row] = diag;
            for (auto j = a.row_ptr[row]; j < a.row_ptr[row + 1]; ++j) {
                if (a.col_idx[j] == row) {
                    a.values[j] = diag;
                    break;
                }
            }
        }

        std::vector<double> rhs_round = rhs;
        for (std::size_t i = 0; i < plane; ++i) {
            if (cache.dir_mask[i] == 0u) {
                rhs_round[i] += g_conv_top_face[i] * theta_air_top[i];
            }
            const std::size_t bi = last + i;
            if (cache.dir_mask[bi] == 0u) {
                rhs_round[bi] += g_conv_bot_face[i] * theta_air_bot[i];
            }
        }
        if (!solve_temperature(grid, cache, opt, rhs_round, theta, res)) return false;

        const double next_top = mean_rise(
            theta, cache, 0, plane, cache.uncovered_top.empty() ? nullptr : &cache.uncovered_top);
        const double next_bottom = mean_rise(
            theta, cache, last, plane, cache.uncovered_bot.empty() ? nullptr : &cache.uncovered_bot);
        if (!is_finite_pos(ambient + next_top + 273.15) ||
            !is_finite_pos(ambient + next_bottom + 273.15)) {
            res.error = "invalid absolute surface temperature";
            return false;
        }

        ForcedAirFaceMarchResult top_march =
            march_forced_air_face(layout, theta, 0, cache.dir_mask, g_conv_top_face);
        ForcedAirFaceMarchResult bot_march =
            march_forced_air_face(layout, theta, last, cache.dir_mask, g_conv_bot_face);

        double air_res = 0.0;
        for (std::size_t i = 0; i < plane; ++i) {
            if (cache.dir_mask[i] == 0u) {
                air_res = std::max(air_res, std::abs(top_march.theta_air_c[i] - theta_air_top[i]));
            }
            if (cache.dir_mask[last + i] == 0u) {
                air_res = std::max(air_res, std::abs(bot_march.theta_air_c[i] - theta_air_bot[i]));
            }
        }

        const double face_res =
            std::max(std::abs(next_top - top), std::abs(next_bottom - bottom));
        loss.residual_c = std::max(face_res, air_res);

        fa.rounds = round;
        fa.residual_c = loss.residual_c;
        fa.top_mean_conv_w_m2k = mean_top_conv;
        fa.bot_mean_conv_w_m2k = mean_bot_conv;
        fa.top_mean_rad_w_m2k = top_nat.radiation_w_m2k;
        fa.bot_mean_rad_w_m2k = bot_nat.radiation_w_m2k;
        fa.top_mean_air_rise_c = top_march.mean_air_rise_c;
        fa.bot_mean_air_rise_c = bot_march.mean_air_rise_c;
        fa.max_air_temp_c = ambient + std::max(top_march.max_air_rise_c, bot_march.max_air_rise_c);
        fa.q_air_top_w = top_march.q_air_exit_w;
        fa.q_air_bot_w = bot_march.q_air_exit_w;
        fa.q_air_total_w = fa.q_air_top_w + fa.q_air_bot_w;

        if (face_res <= kSurfaceToleranceC && air_res <= kForcedAirToleranceC) {
            // Keep the exact air rise vector used in the converged linear solve.
            cache.theta_air_top = std::move(theta_air_top);
            cache.theta_air_bot = std::move(theta_air_bot);
            return true;
        }
        top = 0.5 * (top + next_top);
        bottom = 0.5 * (bottom + next_bottom);
        theta_air_top = std::move(top_march.theta_air_c);
        theta_air_bot = std::move(bot_march.theta_air_c);
    }
    res.error = "forced-air surface loss did not converge in 64 rounds";
    return false;
}
ThermalSolveResult solve_thermal_with_cache(
    const ThermalDcBoard& board,
    const GridSpec& grid,
    ThermalSystemCache& cache,
    const ThermalDcOptions& opt,
    const std::vector<double>* extra_cell_power_w,
    std::vector<double>* warm_theta) {
    ThermalSolveResult res;
    res.disclaimer = kThermalDcDisclaimer;
    res.assumptions = make_assumptions(board, grid, opt, &cache.still_air_exclusions);

    const std::size_t n_copper = grid.total_cells();
    const std::size_t n_thermal = cache.total_cells;
    if (extra_cell_power_w != nullptr && extra_cell_power_w->size() != n_copper) {
        res.error = "extra_cell_power_w size does not match grid cell count";
        return res;
    }

    res.in_board = cache.in_board;
    const auto nodes = cache.A.n;
    std::vector<double> q_total = cache.part_power_w;
    if (extra_cell_power_w != nullptr) {
        for (int l = 0; l < grid.num_layers; ++l) {
            const int s = cache.copper_sheet[static_cast<std::size_t>(l)];
            for (int iy = 0; iy < grid.ny; ++iy) {
                for (int ix = 0; ix < grid.nx; ++ix) {
                    const std::size_t cidx = grid.cell_index(l, ix, iy);
                    const std::size_t tidx = grid.cell_index(s, ix, iy);
                    q_total[tidx] += (*extra_cell_power_w)[cidx];
                }
            }
        }
    }
    double q_in = 0.0;
    for (std::size_t i = 0; i < nodes; ++i) {
        const double qi = q_total[i];
        if (i < n_thermal && qi != 0 && !cache.in_board.empty() && !cache.in_board[i % cache.in_board.size()]) {
            res.error = "heat input outside the board";
            return res;
        }
        q_in += qi;
        if (!std::isfinite(q_in)) {
            res.error = "non-finite heat input";
            return res;
        }
    }

    // Lift Dirichlet boundary terms into RHS.
    std::vector<double> rhs = q_total;
    for (std::size_t i = 0; i < n_thermal; ++i) {
        if (cache.dir_mask[i] != 0u) rhs[i] = cache.dir_theta[i];
    }
    for (const auto& e : cache.edges) {
        const bool du = (cache.dir_mask[e.u] != 0u);
        const bool dv = (cache.dir_mask[e.v] != 0u);
        if (du && !dv) {
            rhs[e.v] += e.g * cache.dir_theta[e.u];
        } else if (!du && dv) {
            rhs[e.u] += e.g * cache.dir_theta[e.v];
        }
    }

    std::vector<double> theta;
    if (warm_theta != nullptr && warm_theta->size() == nodes) {
        theta = *warm_theta;
    } else {
        theta.assign(nodes, 0.0);
    }
    for (std::size_t i = 0; i < n_thermal; ++i) {
        if (cache.dir_mask[i] != 0u) theta[i] = cache.dir_theta[i];
    }

    const bool use_forced_air =
        opt.surface_loss && opt.surface_loss->air_speed_m_s > 0.0;
    auto solve_once = [&]() -> bool {
        if (use_forced_air) {
            return solve_surface_forced_air(grid, cache, opt, rhs, theta, res);
        }
        if (opt.surface_loss) {
            return solve_surface(grid, cache, opt, rhs, theta, res);
        }
        return solve_temperature(grid, cache, opt, rhs, theta, res);
    };

    auto set_sink_row = [&](const SinkNodeCache& sink) {
        const std::size_t row = sink.node;
        const double diag = sink.conduction_diag + sink.g_sa;
        cache.A.diag[row] = diag;
        for (auto j = cache.A.row_ptr[row]; j < cache.A.row_ptr[row + 1]; ++j) {
            if (cache.A.col_idx[j] == row) {
                cache.A.values[j] = diag;
                break;
            }
        }
        rhs[row] = q_total[row] + sink.g_sa * sink.ref_offset_c;
    };
    bool any_curve_sink = false;
    for (const auto& sink : cache.sinks) {
        set_sink_row(sink);
        if (sink.is_curve && sink.has_active_contact) any_curve_sink = true;
    }
    int sink_curve_rounds = cache.sinks.empty() ? 0 : 1;
    double sink_curve_residual_c = 0.0;
    if (any_curve_sink && opt.thermal_contacts) {
        const auto& cfg = *opt.thermal_contacts;
        std::vector<double> prev_sink_theta(cache.sinks.size(), 0.0);
        std::vector<double> next_r_sa(cache.sinks.size());
        bool curve_converged = false;
        for (int round = 1; round <= cfg.max_curve_rounds; ++round) {
            if (opt.cancelled && opt.cancelled()) {
                res.error = "solver canceled";
                return res;
            }
            sink_curve_rounds = round;
            if (!solve_once()) return res;
            double max_rel_dr = 0.0;
            double max_dt = 0.0;
            for (std::size_t si = 0; si < cache.sinks.size(); ++si) {
                const auto& sink = cache.sinks[si];
                if (!sink.is_curve || !sink.has_active_contact) continue;
                const double q_out_s = sink.g_sa * (theta[sink.node] - sink.ref_offset_c);
                const auto ev = evaluate_sink_r_sa(cfg.sinks[sink.spec_index], std::max(0.0, q_out_s));
                const double r_old = 1.0 / sink.g_sa;
                const double r_new = ev.r_sa_k_per_w;
                max_rel_dr = std::max(max_rel_dr, std::abs(r_new - r_old) / std::max(r_old, 1e-12));
                if (round > 1) {
                    max_dt = std::max(max_dt, std::abs(theta[sink.node] - prev_sink_theta[si]));
                }
                prev_sink_theta[si] = theta[sink.node];
                next_r_sa[si] = 0.5 * (r_old + r_new);
            }
            sink_curve_residual_c = max_dt;
            if (max_rel_dr <= cfg.curve_rel_tol && (round == 1 || max_dt <= 1e-7)) {
                curve_converged = true;
                break;
            }
            if (round == cfg.max_curve_rounds) break;
            // Change the conductance only if the next solve will use it.
            for (std::size_t si = 0; si < cache.sinks.size(); ++si) {
                auto& sink = cache.sinks[si];
                if (!sink.is_curve || !sink.has_active_contact) continue;
                sink.g_sa = 1.0 / next_r_sa[si];
                set_sink_row(sink);
            }
        }
        if (!curve_converged) {
            res.error = "sink thermal resistance curve did not converge";
            return res;
        }
    } else {
        if (!solve_once()) return res;
    }
    if (warm_theta != nullptr) {
        *warm_theta = theta;
    }

    // Convert theta -> T_c on copper layers and compute global energy conservation.
    const double t_amb = board.materials.ambient_c;
    const std::size_t plane = static_cast<std::size_t>(grid.nx) * static_cast<std::size_t>(grid.ny);
    for (std::size_t i = 0; i < n_thermal; ++i) {
        if (!std::isfinite(t_amb + theta[i])) {
            res.error = "non-finite cell temperature";
            return res;
        }
    }

    res.cell_temp_c.resize(n_copper);
    double min_t = std::numeric_limits<double>::infinity();
    double max_t = -std::numeric_limits<double>::infinity();
    int hot_l = 0;
    Vec2 hot_pos{};
    double q_conv_top = 0.0;
    double q_conv_bot = 0.0;
    double q_rad_top = 0.0;
    double q_rad_bot = 0.0;
    double q_dir = 0.0;
    const std::size_t last_plane = cache.total_cells - plane;

    for (int l = 0; l < grid.num_layers; ++l) {
        const int s = cache.copper_sheet[static_cast<std::size_t>(l)];
        for (int iy = 0; iy < grid.ny; ++iy) {
            for (int ix = 0; ix < grid.nx; ++ix) {
                const std::size_t idx = grid.cell_index(s, ix, iy);
                const double th = theta[idx];
                const double tc = t_amb + th;
                if (opt.surface_loss && tc <= -273.15) {
                    res.error = "invalid absolute cell temperature";
                    return res;
                }
                if (!std::isfinite(tc)) {
                    res.error = "non-finite cell temperature";
                    return res;
                }
                res.cell_temp_c[grid.cell_index(l, ix, iy)] = tc;
                if (!cache.in_board.empty() && !cache.in_board[grid.cell_index(0, ix, iy)]) continue;
                if (tc < min_t) min_t = tc;
                if (tc > max_t) {
                    max_t = tc;
                    hot_l = l;
                    hot_pos = grid.cell_center_um(ix, iy);
                }
                if (cache.dir_mask[idx] == 0u) {
                    if (use_forced_air) {
                        if (l == 0) {
                            q_conv_top += cache.g_conv_top[idx] * (th - cache.theta_air_top[idx]);
                            q_rad_top += cache.g_rad_top[idx] * th;
                        }
                        if (l + 1 == grid.num_layers) {
                            const std::size_t c2d = idx - last_plane;
                            q_conv_bot += cache.g_conv_bot[idx] * (th - cache.theta_air_bot[c2d]);
                            q_rad_bot += cache.g_rad_bot[c2d] * th;
                        }
                    } else {
                        q_conv_top += cache.g_conv_top[idx] * th;
                        q_conv_bot += cache.g_conv_bot[idx] * th;
                    }
                } else {
                    q_dir += q_total[idx];
                }
            }
        }
    }

    // Heat conducted from free cells into Dirichlet boundary cells.
    for (const auto& e : cache.edges) {
        const bool du = (cache.dir_mask[e.u] != 0u);
        const bool dv = (cache.dir_mask[e.v] != 0u);
        if (du && !dv) {
            q_dir += e.g * (theta[e.v] - theta[e.u]);
        } else if (!du && dv) {
            q_dir += e.g * (theta[e.u] - theta[e.v]);
        }
    }

    res.packages.resize(board.heat_sources.size());
    for (std::size_t i = 0; i < res.packages.size(); ++i)
        res.packages[i].to_board_w = board.heat_sources[i].power_w;
    for (const auto& pkg : cache.packages) {
        auto& part = res.packages[pkg.source];
        const auto& data = board.heat_sources[pkg.source].package;
        const double rise = theta[pkg.junction];
        part.junction_rise_c = rise;
        part.exposed = pkg.exposed;
        part.to_board_w = 0;
        for (auto k = pkg.first_contact; k < pkg.end_contact; ++k) {
            const auto& e = cache.edges[k];
            part.to_board_w += e.g * (rise - theta[e.v]);
        }
        if (data.theta_jc_c_per_w) {
            part.case_rise_c = theta[pkg.junction + 1];
            part.to_air_w = pkg.case_film * *part.case_rise_c;
            res.q_case_w += part.to_air_w;
        }
        if (data.t_j_max_c && *data.t_j_max_c > t_amb)
            part.margin_used = rise / (*data.t_j_max_c - t_amb);
    }
    res.q_sink_w = 0.0;
    std::optional<ThermalContactsReport> cr_opt;
    if (opt.thermal_contacts && !opt.thermal_contacts->empty()) {
        const auto& cfg = *opt.thermal_contacts;
        ThermalContactsReport cr;
        cr.disclaimer = kThermalDcDisclaimer;
        cr.sink_curve_rounds = sink_curve_rounds;
        cr.sink_curve_residual_c = sink_curve_residual_c;
        cr.diagnostics = cache.contact_diagnostics;
        cr.assumptions = default_thermal_contact_assumptions(cfg);
        std::vector<double> sink_q_in(cache.sinks.size(), 0.0);
        cr.contacts.reserve(cache.contacts.size());
        for (const auto& ce : cache.contacts) {
            const auto& cspec = cfg.contacts[ce.spec_index];
            const auto& sink = cache.sinks[ce.sink_index];
            ContactHeatFlowResult cres;
            cres.id = cspec.id;
            cres.sink_id = cspec.sink_id;
            cres.target = cspec.target;
            cres.part_ref = cspec.part_ref;
            cres.layer = cspec.layer;
            cres.confirmed = cspec.confirmed;
            cres.active = ce.active;
            cres.declared_overlap_mm2 = ce.declared_overlap_mm2;
            cres.masked_area_mm2 = ce.masked_area_mm2;
            cres.covered_fraction = ce.covered_fraction;
            cres.interface_r_k_per_w = ce.interface_r_k_per_w;
            cres.sink_temp_c = t_amb + theta[sink.node];
            cres.datasheet_source = cspec.datasheet_source;
            if (ce.active && ce.end_edge > ce.first_edge) {
                double q_c = 0.0;
                double g_sum = 0.0;
                double gt_sum = 0.0;
                for (std::size_t ei = ce.first_edge; ei < ce.end_edge; ++ei) {
                    const auto& e = cache.edges[ei];
                    q_c += e.g * (theta[e.u] - theta[e.v]);
                    g_sum += e.g;
                    gt_sum += e.g * theta[e.u];
                }
                cres.heat_flow_w = q_c;
                cres.contact_temp_c = t_amb + (g_sum > 0.0 ? (gt_sum / g_sum) : 0.0);
                sink_q_in[ce.sink_index] += q_c;
                cr.total_contact_heat_w += q_c;
            } else {
                cres.heat_flow_w = 0.0;
                cres.contact_temp_c = cres.sink_temp_c;
            }
            cr.contacts.push_back(std::move(cres));
        }
        cr.sinks.reserve(cache.sinks.size());
        for (std::size_t si = 0; si < cache.sinks.size(); ++si) {
            const auto& sink = cache.sinks[si];
            const auto& sspec = cfg.sinks[sink.spec_index];
            const double q_out_s = sink.g_sa * (theta[sink.node] - sink.ref_offset_c);
            res.q_sink_w += q_out_s;
            cr.total_sink_heat_out_w += q_out_s;
            const auto ev = evaluate_sink_r_sa(sspec, std::max(0.0, q_out_s));
            if (sink.has_active_contact && (ev.extrapolated_low || ev.extrapolated_high)) {
                cr.diagnostics.push_back({
                    ThermalContactDiagCode::CurveExtrapolated,
                    ThermalContactSeverity::Warning,
                    sspec.id,
                    "sink " + sspec.id + " heat load is outside rated curve range; R_sa is clamped",
                });
            }
            SinkNodeResult sres;
            sres.id = sspec.id;
            sres.kind = sspec.kind;
            sres.ref_temp_c = sink.ref_temp_c;
            sres.ref_temp_source = sink.ref_temp_source;
            sres.node_temp_c = t_amb + theta[sink.node];
            sres.node_temp_k = sres.node_temp_c + 273.15;
            sres.node_rise_c = theta[sink.node];
            sres.total_heat_in_w = sink_q_in[si];
            sres.total_heat_out_w = q_out_s;
            sres.energy_residual_w = sink_q_in[si] - q_out_s;
            sres.effective_r_sa_k_per_w = 1.0 / sink.g_sa;
            sres.is_curve = ev.is_curve;
            sres.extrapolated_low = sink.has_active_contact && ev.extrapolated_low;
            sres.extrapolated_high = sink.has_active_contact && ev.extrapolated_high;
            sres.curve_q_min_w = ev.q_min_w;
            sres.curve_q_max_w = ev.q_max_w;
            sres.datasheet_source = sspec.datasheet_source;
            cr.sinks.push_back(std::move(sres));
        }
        cr_opt = std::move(cr);
    }
    const double q_out = q_conv_top + q_conv_bot + q_rad_top + q_rad_bot + q_dir + res.q_case_w + res.q_sink_w;
    res.min_temp_c = min_t;
    res.max_temp_c = max_t;
    res.max_rise_c = max_t - t_amb;
    res.hottest_pos_um = hot_pos;
    res.hottest_layer = hot_l;
    res.q_in_w = q_in;
    res.q_out_w = q_out;
    res.q_conv_top_w = q_conv_top;
    res.q_conv_bot_w = q_conv_bot;
    if (use_forced_air) {
        res.q_rad_top_w = q_rad_top;
        res.q_rad_bot_w = q_rad_bot;
        if (auto& fa = res.assumptions.forced_air) {
            const double q_conv_total = q_conv_top + q_conv_bot;
            fa->air_energy_balance_rel_err =
                std::abs(fa->q_air_total_w - q_conv_total) /
                std::max(std::abs(q_conv_total), 1e-12);
        }
    } else if (const auto& loss = res.assumptions.surface_loss) {
        res.q_rad_top_w = q_conv_top * (loss->top.radiation_w_m2k / loss->top.total_w_m2k());
        res.q_rad_bot_w = q_conv_bot * (loss->bottom.radiation_w_m2k / loss->bottom.total_w_m2k());
        res.q_conv_top_w -= res.q_rad_top_w;
        res.q_conv_bot_w -= res.q_rad_bot_w;
    }
    res.q_dirichlet_w = q_dir;
    res.energy_balance_rel_err = std::abs(q_in - q_out) / std::max(std::abs(q_in), 1e-12);
    if (!std::isfinite(res.energy_balance_rel_err)) {
        res.error = "non-finite heat balance";
        return res;
    }
    if (cr_opt.has_value()) {
        cr_opt->ok = true;
        cr_opt->energy_balance_residual_w = q_in - q_out;
        cr_opt->energy_balance_rel_err = res.energy_balance_rel_err;
        cr_opt->board_max_rise_with_sink_c = res.max_rise_c;
        res.contacts_report = std::move(cr_opt);
    }
    res.ok = true;
    return res;
}

std::vector<PartThermalSummary> summarize_parts(
    const ThermalDcBoard& board, const GridSpec& grid, const ThermalSolveResult& thermal) {
    std::vector<PartThermalSummary> parts;
    parts.reserve(board.heat_sources.size());
    for (const auto& hs : board.heat_sources) {
        PartThermalSummary ps;
        ps.ref = hs.ref;
        ps.uuid = hs.uuid;
        ps.layer = hs.layer;
        ps.power_w = hs.power_w;
        ps.package = thermal.packages[parts.size()];
        double t_sum = 0.0;
        double t_max = -std::numeric_limits<double>::infinity();
        int count = 0;
        for (int iy = 0; iy < grid.ny; ++iy) {
            for (int ix = 0; ix < grid.nx; ++ix) {
                if (grid.footprint_overlap_um2(ix, iy, hs.footprint_um) > 0.0 &&
                    (thermal.in_board.empty() || thermal.in_board[grid.cell_index(0, ix, iy)])) {
                    const double tc = thermal.temp_at(hs.layer, ix, iy);
                    t_sum += tc;
                    if (tc > t_max) t_max = tc;
                    ++count;
                }
            }
        }
        if (count == 0 && !hs.footprint_um.empty()) {
            const Vec2 c{
                0.5 * (hs.footprint_um.x0 + hs.footprint_um.x1),
                0.5 * (hs.footprint_um.y0 + hs.footprint_um.y1),
            };
            const double tc = thermal.sample_temp_c(hs.layer, c);
            t_sum = tc;
            t_max = tc;
            count = 1;
        }
        ps.avg_temp_c = count > 0 ? (t_sum / static_cast<double>(count)) : board.materials.ambient_c;
        ps.max_temp_c = count > 0 ? t_max : board.materials.ambient_c;
        ps.avg_rise_c = ps.avg_temp_c - board.materials.ambient_c;
        ps.max_rise_c = ps.max_temp_c - board.materials.ambient_c;
        parts.push_back(std::move(ps));
    }
    return parts;
}

bool can_compare_without_sink(
    const ThermalDcBoard& board, const ThermalDcOptions& opt,
    std::optional<ThermalContactsReport>& report) {
    if (!report || !opt.thermal_contacts || !opt.thermal_contacts->compare_without_sink) {
        return false;
    }
    if (!opt.surface_loss && board.materials.effective_film_top() <= 0.0 &&
        board.materials.effective_film_bot() <= 0.0 && board.fixed_temps.empty()) {
        report->baseline_without_sink_note =
            "Board without sinks has zero outer film and no fixed temperature boundary.";
        return false;
    }
    return true;
}

void record_sink_comparison(
    ThermalContactsReport& cr, const std::vector<PartThermalSummary>& parts,
    const std::vector<PartThermalSummary>& baseline, double base_max_rise_c) {
    cr.baseline_without_sink_available = true;
    cr.board_max_rise_without_sink_c = base_max_rise_c;
    cr.board_max_rise_delta_c = cr.board_max_rise_with_sink_c - base_max_rise_c;
    cr.part_comparisons.reserve(parts.size());
    // Both solves use the same heat sources in the same order.
    for (std::size_t i = 0; i < parts.size(); ++i) {
        PartSinkComparison pc;
        pc.ref = parts[i].ref;
        pc.board_rise_with_sink_c = parts[i].max_rise_c;
        pc.board_rise_without_sink_c = baseline[i].max_rise_c;
        pc.board_rise_delta_c = pc.board_rise_with_sink_c - pc.board_rise_without_sink_c;
        pc.junction_rise_with_sink_c = parts[i].package.junction_rise_c;
        pc.junction_rise_without_sink_c = baseline[i].package.junction_rise_c;
        pc.case_rise_with_sink_c = parts[i].package.case_rise_c;
        pc.case_rise_without_sink_c = baseline[i].package.case_rise_c;
        cr.part_comparisons.push_back(std::move(pc));
    }
}

}  // namespace

// ---------------------------------------------------------------------------
// ThermalDcMaterials & cited primary-source table
// ---------------------------------------------------------------------------

double ThermalDcMaterials::copper_sigma_at(double temp_c) const {
    const double factor = std::max(0.1, 1.0 + copper_alpha_per_c * (temp_c - 20.0));
    return copper_sigma_20c_s_m / factor;
}

double ThermalDcMaterials::copper_resistivity_at(double temp_c) const {
    return 1.0 / copper_sigma_at(temp_c);
}

double ThermalDcMaterials::via_barrel_area_mm2(double drill_um, double plating_um) {
    if (!is_finite_pos(drill_um) || !is_finite_pos(plating_um)) return 0.0;
    if (2.0 * plating_um >= drill_um) {
        return (0.25 * kPi * drill_um * drill_um) * kUm2ToMm2;
    }
    return (kPi * (drill_um - plating_um) * plating_um) * kUm2ToMm2;
}

std::vector<MaterialConstantRef> cited_material_table(const ThermalDcMaterials& mat) {
    return {
        {
            "copper_electrical_conductivity_20c",
            mat.copper_sigma_20c_s_m,
            "S/m",
            "IEC 60028 (1925) International Annealed Copper Standard (100% IACS)",
            "Equivalently rho_20 = 1.7241379e-8 ohm*m at 20 C",
        },
        {
            "copper_temp_coeff_resistivity",
            mat.copper_alpha_per_c,
            "1/C",
            "IEC 60028 / NIST Handbook 100",
            "Linear resistivity model rho(T) = rho_20 * (1 + alpha * (T - 20))",
        },
        {
            "copper_thermal_conductivity",
            mat.copper_k_w_mk,
            "W/(m*K)",
            "CRC Handbook of Chemistry and Physics / Incropera & DeWitt",
            "Pure Cu 401 W/(m*K) at 300 K; electrodeposited PCB copper 385-401 W/(m*K)",
        },
        {
            "fr4_thermal_conductivity_through_plane",
            mat.fr4_k_through_w_mk,
            "W/(m*K)",
            "JEDEC JESD51-7 / IPC-2152 / Azar & Graebner",
            "Through-plane epoxy-glass FR-4 typical range 0.25-0.30 W/(m*K)",
        },
        {
            "fr4_thermal_conductivity_in_plane",
            mat.fr4_k_inplane_w_mk,
            "W/(m*K)",
            "JEDEC JESD51-7 / Azar & Graebner",
            "Woven E-glass FR-4 lateral in-plane thermal conductivity (~0.8 W/(m*K))",
        },
        {
            "via_copper_plating_thickness",
            mat.via_plating_um,
            "um",
            "IPC-6012 Class 2/3 plated-through-hole barrel specification",
            "Cylindrical barrel cross-section pi * (d_drill - t_plate) * t_plate",
        },
        {
            "surface_convection_film_coeff_top",
            mat.effective_film_top(),
            "W/(m^2*K)",
            "Incropera & DeWitt / JEDEC JESD51-2 horizontal natural convection in still air",
            "Pessimistic default 10.0 W/(m^2*K) per outer face; simulation assumption only",
        },
        {
            "surface_convection_film_coeff_bottom",
            mat.effective_film_bot(),
            "W/(m^2*K)",
            "Incropera & DeWitt / JEDEC JESD51-2 horizontal natural convection in still air",
            "Pessimistic default 10.0 W/(m^2*K) per outer face; simulation assumption only",
        },
        {
            "ambient_temperature",
            mat.ambient_c,
            "C",
            "JEDEC JESD51-2 / IPC-2152 nominal still-air room ambient",
            "Reference sink temperature T_amb",
        },
    };
}

// ---------------------------------------------------------------------------
// ThermalDcStackup & ThermalDcBoard builders
// ---------------------------------------------------------------------------

ThermalDcStackup ThermalDcStackup::make_uniform(
    int num_layers,
    double copper_um,
    double dielectric_each_um) {
    ThermalDcStackup s;
    if (num_layers <= 0) return s;
    s.layer_names.reserve(static_cast<std::size_t>(num_layers));
    s.layer_thickness_um.assign(static_cast<std::size_t>(num_layers), copper_um);
    s.layer_thickness_source.assign(
        static_cast<std::size_t>(num_layers), ThicknessSource::ExplicitOverride);
    for (int l = 0; l < num_layers; ++l) {
        if (l == 0) {
            s.layer_names.push_back("F.Cu");
        } else if (l == num_layers - 1) {
            s.layer_names.push_back("B.Cu");
        } else {
            s.layer_names.push_back("In" + std::to_string(l) + ".Cu");
        }
    }
    if (num_layers > 1) {
        s.dielectric_um.assign(static_cast<std::size_t>(num_layers - 1), dielectric_each_um);
    }
    return s;
}

ThermalDcStackup ThermalDcStackup::from_kicad_stackup(
    const KiCadStackup& stackup,
    const std::vector<std::string>& layer_order) {
    ThermalDcStackup out;
    std::vector<std::string> names = layer_order;
    if (names.empty()) {
        std::vector<const StackupCopperLayer*> sorted;
        sorted.reserve(stackup.copper_layers.size());
        for (const auto& cl : stackup.copper_layers) sorted.push_back(&cl);
        std::sort(sorted.begin(), sorted.end(), [](const StackupCopperLayer* a, const StackupCopperLayer* b) {
            if (a->copper_order != b->copper_order) return a->copper_order < b->copper_order;
            return a->stackup_index < b->stackup_index;
        });
        for (const auto* cl : sorted) {
            names.push_back(cl->canonical_name);
        }
    }
    if (names.empty()) {
        names = {"F.Cu", "B.Cu"};
    }

    const int L = static_cast<int>(names.size());
    out.layer_names = names;
    out.layer_thickness_um.resize(static_cast<std::size_t>(L), kDefaultOuterThicknessUm);
    out.layer_thickness_source.resize(
        static_cast<std::size_t>(L), ThicknessSource::DefaultFallback);

    for (int l = 0; l < L; ++l) {
        const bool is_outer = (l == 0 || l == L - 1);
        const auto resolved = resolve_layer_copper_thickness_um(
            stackup, names[static_cast<std::size_t>(l)], is_outer);
        out.layer_thickness_um[static_cast<std::size_t>(l)] = resolved.finished_thickness_um;
        out.layer_thickness_source[static_cast<std::size_t>(l)] = resolved.source;
    }

    if (L > 1) {
        const double board_t = stackup.board_thickness_um.value_or(kDefaultBoardThicknessUm);
        const double fallback_diel = std::max(50.0, board_t / static_cast<double>(L - 1));
        out.dielectric_um.resize(static_cast<std::size_t>(L - 1), fallback_diel);
        for (int l = 0; l + 1 < L; ++l) {
            const auto plies = stackup.dielectrics_between(
                names[static_cast<std::size_t>(l)], names[static_cast<std::size_t>(l + 1)]);
            double sum = 0.0;
            bool ok = !plies.empty();
            for (const auto* ply : plies) {
                if (ply->thickness_um.has_value() && is_finite_pos(*ply->thickness_um)) {
                    sum += *ply->thickness_um;
                } else {
                    ok = false;
                }
            }
            if (ok && sum > 0.0) {
                out.dielectric_um[static_cast<std::size_t>(l)] = sum;
            }
        }
    }
    return out;
}

bool PackageThermalData::valid() const {
    auto resistance = [](double r) { return r > 0 && std::isfinite(r) && std::isfinite(1.0 / r); };
    return !theta_jb_c_per_w || (resistance(*theta_jb_c_per_w) &&
        (!theta_jc_c_per_w || resistance(*theta_jc_c_per_w)) &&
        (!t_j_max_c || std::isfinite(*t_j_max_c)));
}

bool is_exposed_thermal_pad(const KiCadPad& pad) {
    auto marked = [](std::string_view text) {
        std::string name;
        for (char c : text) {
            if (c == '_' || c == '-' || c == ' ') continue;
            name += (c >= 'a' && c <= 'z') ? static_cast<char>(c - 'a' + 'A') : c;
        }
        return name == "EP" || name == "EPAD" || name == "EXPOSEDPAD" || name == "THERMALPAD";
    };
    return marked(pad.pad_number) || marked(pad.pin_function);
}

ThermalDcBoard ThermalDcBoard::from_kicad_pcb(const KiCadPcb& pcb) {
    ThermalDcBoard b;

    std::vector<std::string> copper_names;
    std::map<std::string, int> layer_map;
    std::vector<const KiCadLayer*> copper_layers;
    for (const auto& lay : pcb.layers) {
        if (lay.is_copper) copper_layers.push_back(&lay);
    }
    std::sort(copper_layers.begin(), copper_layers.end(),
              [](const KiCadLayer* x, const KiCadLayer* y) {
                  return x->copper_order < y->copper_order;
              });
    for (const auto* lay : copper_layers) {
        const int idx = static_cast<int>(copper_names.size());
        copper_names.push_back(lay->canonical_name);
        layer_map[lay->canonical_name] = idx;
    }
    b.stackup = ThermalDcStackup::from_kicad_stackup(pcb.stackup, copper_names);

    for (std::size_t i = 0; i < pcb.segments.size(); ++i) {
        const auto& seg = pcb.segments[i];
        const auto it = layer_map.find(seg.layer);
        if (it == layer_map.end()) continue;
        b.tracks.push_back({
            seg.net_name, it->second, seg.start_um, seg.end_um, seg.width_um,
            seg.uuid.empty() ? ("seg_" + std::to_string(i)) : seg.uuid,
        });
    }

    for (std::size_t zi = 0; zi < pcb.zones.size(); ++zi) {
        const auto& z = pcb.zones[zi];
        if (z.is_keepout) continue;
        for (std::size_t fi = 0; fi < z.filled_polygons.size(); ++fi) {
            const auto& fp = z.filled_polygons[fi];
            const auto it = layer_map.find(fp.layer);
            if (it == layer_map.end() || fp.pts_um.size() < 3) continue;
            CopperPour pour;
            pour.net = fp.net_name.empty() ? z.net_name : fp.net_name;
            pour.layer = it->second;
            pour.outline_um = fp.pts_um;
            pour.id = z.uuid.empty()
                          ? ("zone_" + std::to_string(zi) + "_" + std::to_string(fi))
                          : (z.uuid + "_" + std::to_string(fi));
            b.pours.push_back(std::move(pour));
        }
    }

    for (const auto& fp : pcb.footprints) {
        PowerInputs inputs;
        inputs.footprint = read_footprint_power(pcb, fp);
        const auto load = resolve_operating_power(fp.reference, std::move(inputs));
        if (load.watts && !fp.reference.empty()) b.load_inputs.emplace(fp.reference, load.inputs);
        const bool fp_dnp = fp.dnp || load.inputs.footprint.dnp;
        Box pad_bounds;
        for (const auto& pad : fp.pads) {
            if (pad.pad_type == "np_thru_hole") continue;
            int min_l = b.stackup.num_layers();
            int max_l = -1;
            for (const auto& ln : pad.copper_layers) {
                const auto it = layer_map.find(ln);
                if (it != layer_map.end()) {
                    min_l = std::min(min_l, it->second);
                    max_l = std::max(max_l, it->second);
                }
            }
            if (max_l < 0) continue;
            CopperPad cp;
            cp.net = pad.net_name;
            cp.ref = pad.footprint_ref.empty() ? fp.reference : pad.footprint_ref;
            cp.pin = pad.pad_number;
            cp.exposed = is_exposed_thermal_pad(pad);
            cp.fitted = !fp_dnp;
            cp.layer = min_l;
            if (max_l > min_l) {
                cp.top_layer = min_l;
                cp.bot_layer = max_l;
            }
            cp.shape_um = pad.copper_shape_world();
            cp.center_um = pad.position_um;
            cp.drill_um = pad.drill_um;
            cp.id = pad.uuid.empty() ? (cp.ref + "-" + cp.pin) : pad.uuid;
            if (load.watts) pad_bounds.add(cp.shape_um.bbox());
            b.pads.push_back(std::move(cp));
        }
        // Keep the pads of unfitted parts in the copper model.
        if (load.watts && !fp_dnp) {
            if (pad_bounds.empty()) {
                const auto pos = fp.position_um;
                pad_bounds = {pos.x - 500.0, pos.y - 500.0, pos.x + 500.0, pos.y + 500.0};
            }
            const int side = fp.layer == "B.Cu" ? std::max(0, b.stackup.num_layers() - 1) : 0;
            b.heat_sources.push_back({fp.reference, side, pad_bounds, *load.watts});
        }
    }

    for (std::size_t vi = 0; vi < pcb.vias.size(); ++vi) {
        const auto& v = pcb.vias[vi];
        int min_l = b.stackup.num_layers();
        int max_l = -1;
        for (const auto& ln : v.span_layers) {
            const auto it = layer_map.find(ln);
            if (it != layer_map.end()) {
                min_l = std::min(min_l, it->second);
                max_l = std::max(max_l, it->second);
            }
        }
        if (max_l < 0) {
            min_l = 0;
            max_l = std::max(0, b.stackup.num_layers() - 1);
        }
        CopperVia cv;
        cv.net = v.net_name;
        cv.pos_um = v.position_um;
        cv.drill_um = v.drill_um;
        cv.diameter_um = v.size_um;
        cv.top_layer = min_l;
        cv.bot_layer = max_l;
        cv.via_type = v.via_type.empty() ? std::string("through") : v.via_type;
        cv.filled = v.protection.filled == ViaFeature::Yes;
        cv.capped = v.protection.capped == ViaFeature::Yes;
        cv.id = v.uuid.empty() ? ("via_" + std::to_string(vi)) : v.uuid;
        b.vias.push_back(std::move(cv));
    }

    b.domain_um = compute_board_domain(b);
    return b;
}

// ---------------------------------------------------------------------------
// ThermalSolveResult helpers & enum names
// ---------------------------------------------------------------------------

double ThermalSolveResult::temp_at(int layer, int ix, int iy) const {
    if (layer < 0 || layer >= assumptions.num_layers ||
        ix < 0 || ix >= assumptions.nx ||
        iy < 0 || iy >= assumptions.ny) {
        return assumptions.ambient_c;
    }
    const std::size_t idx =
        (static_cast<std::size_t>(layer) * static_cast<std::size_t>(assumptions.ny) +
         static_cast<std::size_t>(iy)) *
            static_cast<std::size_t>(assumptions.nx) +
        static_cast<std::size_t>(ix);
    if (idx >= cell_temp_c.size()) return assumptions.ambient_c;
    return cell_temp_c[idx];
}

double ThermalSolveResult::sample_temp_c(int layer, Vec2 pos_um) const {
    if (assumptions.nx <= 0 || assumptions.ny <= 0 ||
        !(assumptions.dx_um > 0.0) || !(assumptions.dy_um > 0.0)) {
        return assumptions.ambient_c;
    }
    const double fx = (pos_um.x - assumptions.domain_um.x0) / assumptions.dx_um - 0.5;
    const double fy = (pos_um.y - assumptions.domain_um.y0) / assumptions.dy_um - 0.5;
    const double cx = std::clamp(fx, 0.0, static_cast<double>(assumptions.nx - 1));
    const double cy = std::clamp(fy, 0.0, static_cast<double>(assumptions.ny - 1));
    const int ix0 = static_cast<int>(std::floor(cx));
    const int iy0 = static_cast<int>(std::floor(cy));
    const int ix1 = std::min(ix0 + 1, assumptions.nx - 1);
    const int iy1 = std::min(iy0 + 1, assumptions.ny - 1);
    const double tx = cx - static_cast<double>(ix0);
    const double ty = cy - static_cast<double>(iy0);
    if (!in_board.empty()) {
        // Renormalize the weights near an insulated edge.
        double sum = 0, weight = 0;
        auto add = [&](int x, int y, double w) {
            if (in_board[static_cast<std::size_t>(y) * assumptions.nx + x]) {
                sum += w * temp_at(layer, x, y);
                weight += w;
            }
        };
        add(ix0, iy0, (1 - tx) * (1 - ty));
        add(ix1, iy0, tx * (1 - ty));
        add(ix0, iy1, (1 - tx) * ty);
        add(ix1, iy1, tx * ty);
        return weight > 0 ? sum / weight : assumptions.ambient_c;
    }
    const double t00 = temp_at(layer, ix0, iy0);
    const double t10 = temp_at(layer, ix1, iy0);
    const double t01 = temp_at(layer, ix0, iy1);
    const double t11 = temp_at(layer, ix1, iy1);
    const double t0 = t00 + tx * (t10 - t00);
    const double t1 = t01 + tx * (t11 - t01);
    return t0 + ty * (t1 - t0);
}

const char* bottleneck_primitive_kind_name(BottleneckPrimitiveKind kind) {
    switch (kind) {
        case BottleneckPrimitiveKind::Track: return "track";
        case BottleneckPrimitiveKind::PourNeck: return "pour_neck";
        case BottleneckPrimitiveKind::ThermalSpoke: return "thermal_spoke";
        case BottleneckPrimitiveKind::ViaBarrel: return "via_barrel";
        case BottleneckPrimitiveKind::PadExit: return "pad_exit";
        case BottleneckPrimitiveKind::Unknown: return "unknown";
    }
    return "unknown";
}

std::string StillAirScopeCheck::refusal_message() const {
    if (in_scope || exclusions.empty()) return {};
    std::string msg = "Board is outside still-air thermal model limits: ";
    for (std::size_t i = 0; i < exclusions.size(); ++i) {
        if (i > 0) msg += "; ";
        msg += exclusions[i].code + " (" + exclusions[i].ref + "): " + exclusions[i].reason;
    }
    return msg;
}

StillAirScopeCheck check_still_air_model_scope(
    const ThermalDcBoard& board,
    const ThermalDcOptions& opt) {
    StillAirScopeCheck out;
    if (!opt.surface_loss.has_value() || !(opt.surface_loss->air_speed_m_s == 0.0)) {
        return out;
    }

    GridSpec grid;
    std::vector<std::uint8_t> in_board;
    std::string err;
    if (validate_board_and_build_grid(board, opt, grid, err) &&
        build_thermal_board_mask(board, grid, in_board, err)) {
        const RasterizedCopper rc = rasterize_copper(board, grid, false, {});
        return check_still_air_model_scope_on_grid(board, grid, rc, in_board, opt);
    }

    // Fallback when the board grid or outline is not valid yet.
    const int num_layers = board.stackup.num_layers();
    for (const auto& hs : board.heat_sources) {
        if (!(hs.power_w > 0.0) || !hs.package.theta_jb_c_per_w.has_value() ||
            !hs.package.valid() || hs.ref.empty()) {
            continue;
        }
        bool has_exposed = false;
        int usable_pad_count = 0;
        for (const auto& pad : board.pads) {
            if (pad.ref != hs.ref) continue;
            const auto [lo_l, hi_l] =
                (num_layers > 0) ? pad_layer_span(pad, num_layers)
                                 : std::pair<int, int>{pad.layer, pad.layer};
            if (hs.layer < lo_l || hs.layer > hi_l) continue;
            const double area = solid_union_area({pad.shape_um});
            if (!(area > 0.0) || !std::isfinite(area)) continue;
            ++usable_pad_count;
            const bool is_ep = hs.package.exposed_pins.empty()
                                   ? pad.exposed
                                   : (std::find(hs.package.exposed_pins.begin(),
                                                hs.package.exposed_pins.end(),
                                                pad.pin) != hs.package.exposed_pins.end());
            if (is_ep) has_exposed = true;
        }
        if (!has_exposed && usable_pad_count >= 2) {
            out.exclusions.push_back({
                "still_air.non_exposed_leaded_package",
                hs.ref,
                "Two-resistor model without a usable exposed thermal pad predicts still-air junction temperature too low.",
            });
        }
    }

    append_vertical_stacking_exclusion(board, opt, out.exclusions);
    out.in_scope = out.exclusions.empty();
    return out;
}

// ---------------------------------------------------------------------------
// Public entry points: resolve_dc_terminal_pads, solve_dc_net, solve_thermal_steady, solve_coupled_thermal_dc
// ---------------------------------------------------------------------------

ResolvedTerminalPads resolve_dc_terminal_pads(
    const ThermalDcBoard& board,
    std::string_view net_name,
    std::string_view ref,
    std::string_view pin) {
    ResolvedTerminalPads out;
    std::vector<std::size_t> fitted_idx;
    std::vector<std::size_t> unfitted_idx;
    for (std::size_t pi = 0; pi < board.pads.size(); ++pi) {
        const auto& p = board.pads[pi];
        if (p.ref != ref || p.pin != pin) continue;
        if (p.fitted) fitted_idx.push_back(pi);
        else unfitted_idx.push_back(pi);
    }

    const std::string term = std::string(ref) + "-" + std::string(pin);
    std::vector<std::size_t>* active = nullptr;
    if (!fitted_idx.empty()) {
        active = &fitted_idx;
    } else if (unfitted_idx.empty()) {
        out.error = "missing pad " + term + " on " + std::string(net_name);
        return out;
    } else {
        std::set<std::string> nets;
        for (std::size_t pi : unfitted_idx) nets.insert(board.pads[pi].net);
        if (nets.size() > 1) {
            out.error = "terminal " + term + " has pads on different nets: " + join_net_names(nets);
            return out;
        }
        if (*nets.begin() != net_name) {
            const std::string actual = nets.begin()->empty() ? "(unconnected)" : *nets.begin();
            out.error = "pad " + term + " is on net " + actual + ", not " + std::string(net_name);
            return out;
        }
        if (unfitted_idx.size() > 1) {
            out.error = "unfitted terminal " + term + " has " + std::to_string(unfitted_idx.size()) +
                        " pads on " + std::string(net_name) + " and no fitted part to link them";
            return out;
        }
        active = &unfitted_idx;
    }

    std::set<std::string> nets;
    for (std::size_t pi : *active) nets.insert(board.pads[pi].net);
    if (nets.size() > 1) {
        out.error = "terminal " + term + " has pads on different nets: " + join_net_names(nets);
        return out;
    }
    if (*nets.begin() != net_name) {
        const std::string actual = nets.begin()->empty() ? "(unconnected)" : *nets.begin();
        out.error = "pad " + term + " is on net " + actual + ", not " + std::string(net_name);
        return out;
    }

    std::stable_sort(active->begin(), active->end(), [&](std::size_t a, std::size_t b) {
        return pad_canonical_less(board.pads[a], board.pads[b]);
    });
    out.ok = true;
    out.pad_indices = std::move(*active);
    return out;
}

DcNetSolveResult solve_dc_net(
    const ThermalDcBoard& board,
    std::string_view net_name,
    const ThermalDcOptions& opt,
    const std::vector<double>* cell_temp_c) {
    GridSpec grid;
    std::string err;
    if (!validate_board_and_build_grid(board, opt, grid, err)) {
        DcNetSolveResult res;
        res.net = std::string(net_name);
        res.disclaimer = kThermalDcDisclaimer;
        res.error = err;
        return res;
    }
    return solve_dc_net_impl(board, grid, net_name, opt, cell_temp_c, nullptr);
}

thermal_exchange::BoardModel thermal_exchange::extract_board(
    const ThermalDcBoard& board, const ThermalDcOptions& opt, const Vector& joule,
    double copper_cv, double laminate_cv) {
    GridSpec grid;
    ThermalSystemCache cache;
    std::string error;
    Vector fill;
    const auto& stack = board.stackup;
    if (opt.surface_loss || (opt.thermal_contacts && !opt.thermal_contacts->empty()) ||
        !board.fixed_temps.empty() || !board.thermal_outline_um.empty() || !board.thermal_cutouts_um.empty() ||
        std::any_of(board.heat_sources.begin(), board.heat_sources.end(),
                    [](const auto& source) { return source.package.theta_jb_c_per_w.has_value(); }))
        throw std::invalid_argument("BCI extraction requires rectangular sheets, direct loads and uniform films");
    if (!validate_board_and_build_grid(board, opt, grid, error))
        throw std::invalid_argument(error);
    if (!is_finite_pos(copper_cv) || !is_finite_pos(laminate_cv) ||
        !is_finite_nonneg(stack.single_layer_substrate_um) || joule.size() != grid.total_cells() ||
        !std::all_of(joule.begin(), joule.end(), is_finite_nonneg))
        throw std::invalid_argument("invalid heat capacity, substrate or Joule map");
    if (!build_thermal_system(board, grid, opt, cache, error, nullptr, &fill))
        throw std::invalid_argument(error);

    BoardModel model;
    auto& net = model.network;
    net.nodes.resize(cache.total_cells);
    net.links.reserve(cache.edges.size());
    for (const auto& edge : cache.edges)
        net.links.push_back({edge.u, edge.v, edge.g});

    auto& map = model.grid;
    map = {grid.nx, grid.ny, grid.dx_m, grid.dy_m, {}};
    map.copper.k_w_mk = board.materials.copper_k_w_mk;
    map.laminate.k_w_mk = board.materials.fr4_k_inplane_w_mk;
    map.laminate.k_z_w_mk = board.materials.fr4_k_through_w_mk;
    const auto plane = grid.total_cells() / grid.num_layers;
    const double area = grid.dx_m * grid.dy_m;
    for (int l = 0; l < grid.num_layers; ++l) {
        const auto first = plane * cache.copper_sheet[l];
        const double thickness = stack.layer_thickness_um[l] * kUmToM;
        auto& layer = map.layers.emplace_back(Layer{thickness, {}, {}});
        for (std::size_t i = 0; i < plane; ++i) {
            const auto cell = plane * l + i;
            const double f = fill[cell], part = cache.part_power_w[first + i];
            layer.samples.push_back({f, joule[cell], part});
            model.copper_nodes.push_back(first + i);
            auto& node = net.nodes[first + i];
            node.capacity_j_k += area * thickness * (f * copper_cv + (1 - f) * laminate_cv);
            node.exposed_m2 = area * ((l == 0) + (l + 1 == grid.num_layers));
            node.power_w = part + joule[cell];
        }
        // Share each dielectric interval equally between the two adjacent sheets.
        if (grid.num_layers == 1 && stack.single_layer_substrate_um > 0) {
            const double substrate = stack.single_layer_substrate_um * kUmToM;
            map.layers.push_back({substrate, {}, {}});
            for (auto& node : net.nodes) node.capacity_j_k += area * substrate * laminate_cv;
        } else if (l + 1 < grid.num_layers) {
            const double dielectric = stack.dielectric_um[l] * kUmToM;
            map.layers.push_back({dielectric, {}, {}});
            const int steps = cache.dielectric_sublayers[l] + 1;
            const double half = area * dielectric * laminate_cv / (2 * steps);
            for (std::size_t i = first; i < first + plane * steps; ++i) {
                net.nodes[i].capacity_j_k += half;
                net.nodes[i + plane].capacity_j_k += half;
            }
        }
    }
    return model;
}

ThermalSolveResult solve_thermal_steady(
    const ThermalDcBoard& board,
    const ThermalDcOptions& opt,
    const std::vector<double>* extra_cell_power_w) {
    GridSpec grid;
    std::string err;
    if (!validate_board_and_build_grid(board, opt, grid, err)) {
        ThermalSolveResult res;
        res.disclaimer = kThermalDcDisclaimer;
        init_surface_assumptions(res.assumptions, opt);
        res.error = err;
        return res;
    }
    ThermalSystemCache cache;
    if (!build_thermal_system(board, grid, opt, cache, err)) {
        ThermalSolveResult res;
        res.disclaimer = kThermalDcDisclaimer;
        res.assumptions = make_assumptions(board, grid, opt, &cache.still_air_exclusions);
        res.error = err;
        if (opt.thermal_contacts && !opt.thermal_contacts->empty()) {
            ThermalContactsReport cr;
            cr.ok = false;
            cr.error = err;
            cr.disclaimer = kThermalDcDisclaimer;
            cr.diagnostics = std::move(cache.contact_diagnostics);
            res.contacts_report = std::move(cr);
        }
        return res;
    }
    auto res = solve_thermal_with_cache(board, grid, cache, opt, extra_cell_power_w, nullptr);
    if (!res.ok) return res;
    if (can_compare_without_sink(board, opt, res.contacts_report)) {
        ThermalDcOptions base_opt = opt;
        base_opt.thermal_contacts.reset();
        const auto base = solve_thermal_steady(board, base_opt, extra_cell_power_w);
        if (base.ok) {
            record_sink_comparison(*res.contacts_report, summarize_parts(board, grid, res),
                                   summarize_parts(board, grid, base), base.max_rise_c);
        } else {
            res.contacts_report->baseline_without_sink_note = "Baseline solve without sink failed: " + base.error;
        }
    }
    return res;
}

// ---------------------------------------------------------------------------
// Exact Max-Flow / Min-Cut Bottleneck Analyzer (HeyPCB Quack Core pattern)
// ---------------------------------------------------------------------------

BottleneckResult find_current_bottleneck(
    const ThermalDcBoard& board,
    std::string_view net_name,
    const std::vector<PadRef>& source_pads,
    const std::vector<PadRef>& load_pads,
    double design_current_a,
    const ThermalDcOptions& opt) {
    BottleneckResult res;
    res.net = std::string(net_name);
    res.disclaimer = kThermalDcDisclaimer;
    res.design_current_a = std::max(0.0, design_current_a);

    GridSpec grid;
    std::string err;
    if (!validate_board_and_build_grid(board, opt, grid, err)) {
        res.error = err;
        return res;
    }
    res.assumptions = make_assumptions(board, grid, opt);

    if (source_pads.empty() || load_pads.empty()) {
        res.error = "source_pads and load_pads must both be non-empty";
        return res;
    }

    const RasterizedCopper rc = rasterize_copper(board, grid, true, net_name);
    const std::size_t n_cells = grid.total_cells();

    auto resolve_pad_set = [&](const std::vector<PadRef>& refs,
                               std::vector<std::size_t>& out_cells,
                               std::string& err_out) -> bool {
        for (const auto& pr : refs) {
            const auto rp = resolve_dc_terminal_pads(board, net_name, pr.ref, pr.pin);
            if (!rp.ok) {
                err_out = rp.error;
                return false;
            }
            for (std::size_t pi : rp.pad_indices) {
                for (std::size_t c : rc.pad_cells[pi]) {
                    out_cells.push_back(c);
                }
            }
        }
        std::sort(out_cells.begin(), out_cells.end());
        out_cells.erase(std::unique(out_cells.begin(), out_cells.end()), out_cells.end());
        return true;
    };

    std::vector<std::size_t> src_cells;
    std::vector<std::size_t> dst_cells;
    std::string pad_err;
    if (!resolve_pad_set(source_pads, src_cells, pad_err)) {
        res.error = "source " + pad_err;
        return res;
    }
    if (!resolve_pad_set(load_pads, dst_cells, pad_err)) {
        res.error = "load " + pad_err;
        return res;
    }
    if (src_cells.empty() || dst_cells.empty()) {
        res.error = "source or load pad set has no active copper cells inside domain";
        return res;
    }

    // Compact active copper cell nodes.
    std::vector<int> grid_to_node(n_cells, -1);
    std::vector<std::size_t> node_to_grid;
    node_to_grid.reserve(n_cells / 4 + 16);
    for (std::size_t idx = 0; idx < n_cells; ++idx) {
        if (rc.fill[idx] > 0.0) {
            grid_to_node[idx] = static_cast<int>(node_to_grid.size());
            node_to_grid.push_back(idx);
        }
    }
    int next_node = static_cast<int>(node_to_grid.size());

    // Allocate dedicated barrel nodes for each via and plated through-hole pad of this net
    // so vertical cross-section capacity equals EXACTLY pi * (d_drill - t_plate) * t_plate per barrel.
    struct BarrelSpec {
        std::string id;
        Vec2 pos_um;
        double area_mm2 = 0.0;
        int top_l = 0;
        int bot_l = 0;
        std::vector<std::size_t> touch_cells;
        std::vector<int> layer_nodes;  // size = bot_l - top_l + 1
    };
    std::vector<BarrelSpec> barrels;

    const int L = grid.num_layers;
    for (std::size_t vi = 0; vi < board.vias.size(); ++vi) {
        const auto& via = board.vias[vi];
        if (via.net != net_name) continue;
        const int lo = std::clamp(std::min(via.top_layer, via.bot_layer), 0, L - 1);
        const int hi = std::clamp(std::max(via.top_layer, via.bot_layer), 0, L - 1);
        if (hi <= lo || !is_finite_pos(via.drill_um)) continue;
        const double plating = (via.plating_um > 0.0) ? via.plating_um : board.materials.via_plating_um;
        const double area_mm2 = ThermalDcMaterials::via_barrel_area_mm2(via.drill_um, plating);
        if (!(area_mm2 > 0.0)) continue;

        BarrelSpec bs;
        bs.id = via.id.empty() ? ("via_" + std::to_string(vi)) : via.id;
        bs.pos_um = via.pos_um;
        bs.area_mm2 = area_mm2;
        bs.top_l = lo;
        bs.bot_l = hi;
        bs.touch_cells = rc.via_cells[vi];
        bs.layer_nodes.resize(static_cast<std::size_t>(hi - lo + 1));
        for (int l = lo; l <= hi; ++l) {
            bs.layer_nodes[static_cast<std::size_t>(l - lo)] = next_node++;
        }
        barrels.push_back(std::move(bs));
    }

    for (std::size_t pi = 0; pi < board.pads.size(); ++pi) {
        const auto& pad = board.pads[pi];
        if (pad.net != net_name) continue;
        if (!(pad.top_layer >= 0 && pad.bot_layer > pad.top_layer && is_finite_pos(pad.drill_um))) {
            continue;
        }
        const int lo = std::clamp(pad.top_layer, 0, L - 1);
        const int hi = std::clamp(pad.bot_layer, 0, L - 1);
        if (hi <= lo) continue;
        const double plating = (pad.plating_um > 0.0) ? pad.plating_um : board.materials.via_plating_um;
        const double area_mm2 = ThermalDcMaterials::via_barrel_area_mm2(pad.drill_um, plating);
        if (!(area_mm2 > 0.0)) continue;

        BarrelSpec bs;
        bs.id = pad.id.empty() ? (pad.ref + "-" + pad.pin) : pad.id;
        bs.pos_um = pad.center_um;
        bs.area_mm2 = area_mm2;
        bs.top_l = lo;
        bs.bot_l = hi;
        bs.touch_cells = rc.pad_cells[pi];
        bs.layer_nodes.resize(static_cast<std::size_t>(hi - lo + 1));
        for (int l = lo; l <= hi; ++l) {
            bs.layer_nodes[static_cast<std::size_t>(l - lo)] = next_node++;
        }
        barrels.push_back(std::move(bs));
    }

    const int super_s = next_node++;
    const int super_t = next_node++;

    DinicGraph graph(next_node);

    struct PhysicalCutEdge {
        int u = 0;
        int v = 0;
        double cap_mm2 = 0.0;
        int layer = 0;
        int bot_layer = 0;
        Vec2 pos_um;
        BottleneckPrimitiveKind kind = BottleneckPrimitiveKind::Unknown;
        std::string id;
    };
    std::vector<PhysicalCutEdge> phys_edges;
    phys_edges.reserve(node_to_grid.size() * 2 + barrels.size() * 2);

    auto classify_planar_edge = [&](std::size_t g0, std::size_t g1)
        -> std::pair<BottleneckPrimitiveKind, std::string> {
        const std::uint8_t m = static_cast<std::uint8_t>(rc.prim_mask[g0] | rc.prim_mask[g1]);
        const bool has_pad = ((rc.prim_mask[g0] & kPrimPad) != 0u) ^ ((rc.prim_mask[g1] & kPrimPad) != 0u);
        const bool has_pour = (m & kPrimPour) != 0u;
        const bool has_track = (m & kPrimTrack) != 0u;
        if (has_pad && has_pour && !has_track) {
            const int pi = rc.pour_idx[g0] >= 0 ? rc.pour_idx[g0] : rc.pour_idx[g1];
            const std::string id =
                (pi >= 0 && !board.pours[static_cast<std::size_t>(pi)].id.empty())
                    ? board.pours[static_cast<std::size_t>(pi)].id
                    : ("pour_" + std::to_string(std::max(0, pi)));
            return {BottleneckPrimitiveKind::ThermalSpoke, id};
        }
        if (has_pad && !has_pour) {
            const int pi = rc.pad_idx[g0] >= 0 ? rc.pad_idx[g0] : rc.pad_idx[g1];
            const std::string id =
                (pi >= 0) ? (board.pads[static_cast<std::size_t>(pi)].ref + "-" +
                             board.pads[static_cast<std::size_t>(pi)].pin)
                          : "pad";
            return {BottleneckPrimitiveKind::PadExit, id};
        }
        if (has_track && !has_pour) {
            const int ti = rc.track_idx[g0] >= 0 ? rc.track_idx[g0] : rc.track_idx[g1];
            const std::string id =
                (ti >= 0 && !board.tracks[static_cast<std::size_t>(ti)].id.empty())
                    ? board.tracks[static_cast<std::size_t>(ti)].id
                    : ("track_" + std::to_string(std::max(0, ti)));
            return {BottleneckPrimitiveKind::Track, id};
        }
        if (has_pour) {
            const int pi = rc.pour_idx[g0] >= 0 ? rc.pour_idx[g0] : rc.pour_idx[g1];
            const std::string id =
                (pi >= 0 && !board.pours[static_cast<std::size_t>(pi)].id.empty())
                    ? board.pours[static_cast<std::size_t>(pi)].id
                    : ("pour_" + std::to_string(std::max(0, pi)));
            return {BottleneckPrimitiveKind::PourNeck, id};
        }
        return {BottleneckPrimitiveKind::Unknown, ""};
    };

    // Project the cut face onto the normal section of a single 45-degree track.
    // Keep the full face at pads, pours, vias and junctions.
    auto projection = [&](std::size_t a, std::size_t b) {
        if (!opt.project_diagonal_tracks || rc.prim_mask[a] != kPrimTrack ||
            rc.prim_mask[b] != kPrimTrack || rc.track_idx[a] != rc.track_idx[b] ||
            rc.track_idx[a] < 0) return 1.0;
        const auto& tr = board.tracks[static_cast<std::size_t>(rc.track_idx[a])];
        const auto d = tr.end_um - tr.start_um;
        return std::abs(d.x) > kZeroGap && std::abs(std::abs(d.x) - std::abs(d.y)) <= kZeroGap
                   ? 1.0 / std::sqrt(2.0) : 1.0;
    };

    const int nx = grid.nx;
    const int ny = grid.ny;
    for (int l = 0; l < L; ++l) {
        const double t_um = board.stackup.layer_thickness_um[static_cast<std::size_t>(l)];
        for (int iy = 0; iy < ny; ++iy) {
            for (int ix = 0; ix < nx; ++ix) {
                const std::size_t g0 = grid.cell_index(l, ix, iy);
                const int n0 = grid_to_node[g0];
                if (n0 < 0) continue;
                const double f0 = rc.fill[g0];
                if (ix + 1 < nx) {
                    const std::size_t g1 = grid.cell_index(l, ix + 1, iy);
                    const int n1 = grid_to_node[g1];
                    if (n1 >= 0) {
                        const double f1 = rc.fill[g1];
                        const double f_face = (2.0 * f0 * f1) / (f0 + f1);
                        const double cap_mm2 = (f_face * grid.dy_um * t_um) * kUm2ToMm2 * projection(g0, g1);
                        const std::int64_t cap_q = mm2_to_cap(cap_mm2);
                        if (cap_q > 0) {
                            graph.add_undirected(n0, n1, cap_q);
                            const auto [kind, id] = classify_planar_edge(g0, g1);
                            const Vec2 pos{
                                grid.domain_um.x0 + static_cast<double>(ix + 1) * grid.dx_um,
                                grid.domain_um.y0 + (static_cast<double>(iy) + 0.5) * grid.dy_um,
                            };
                            phys_edges.push_back({n0, n1, cap_mm2, l, l, pos, kind, id});
                        }
                    }
                }
                if (iy + 1 < ny) {
                    const std::size_t g1 = grid.cell_index(l, ix, iy + 1);
                    const int n1 = grid_to_node[g1];
                    if (n1 >= 0) {
                        const double f1 = rc.fill[g1];
                        const double f_face = (2.0 * f0 * f1) / (f0 + f1);
                        const double cap_mm2 = (f_face * grid.dx_um * t_um) * kUm2ToMm2 * projection(g0, g1);
                        const std::int64_t cap_q = mm2_to_cap(cap_mm2);
                        if (cap_q > 0) {
                            graph.add_undirected(n0, n1, cap_q);
                            const auto [kind, id] = classify_planar_edge(g0, g1);
                            const Vec2 pos{
                                grid.domain_um.x0 + (static_cast<double>(ix) + 0.5) * grid.dx_um,
                                grid.domain_um.y0 + static_cast<double>(iy + 1) * grid.dy_um,
                            };
                            phys_edges.push_back({n0, n1, cap_mm2, l, l, pos, kind, id});
                        }
                    }
                }
            }
        }
    }

    // Wire via/PTH barrels into the flow graph.
    const std::size_t layer_stride = static_cast<std::size_t>(nx) * static_cast<std::size_t>(ny);
    for (const auto& bs : barrels) {
        for (std::size_t g_idx : bs.touch_cells) {
            const int n_cell = grid_to_node[g_idx];
            if (n_cell < 0) continue;
            const int l = static_cast<int>(g_idx / layer_stride);
            if (l < bs.top_l || l > bs.bot_l) continue;
            const int bn = bs.layer_nodes[static_cast<std::size_t>(l - bs.top_l)];
            graph.add_undirected(n_cell, bn, kInfCap);
        }
        const std::int64_t cap_q = mm2_to_cap(bs.area_mm2);
        for (int l = bs.top_l; l < bs.bot_l; ++l) {
            const int u = bs.layer_nodes[static_cast<std::size_t>(l - bs.top_l)];
            const int v = bs.layer_nodes[static_cast<std::size_t>(l + 1 - bs.top_l)];
            graph.add_undirected(u, v, cap_q);
            phys_edges.push_back({
                u, v, bs.area_mm2, l, l + 1, bs.pos_um,
                BottleneckPrimitiveKind::ViaBarrel, bs.id,
            });
        }
    }

    // Connect super-source to source pad cells and load pad cells to super-sink.
    std::set<int> src_nodes;
    for (std::size_t g_idx : src_cells) {
        const int n = grid_to_node[g_idx];
        if (n >= 0) {
            graph.add_directed(super_s, n, kInfCap);
            src_nodes.insert(n);
        }
    }
    bool direct_overlap = false;
    for (std::size_t g_idx : dst_cells) {
        const int n = grid_to_node[g_idx];
        if (n >= 0) {
            if (src_nodes.count(n) != 0u) direct_overlap = true;
            graph.add_directed(n, super_t, kInfCap);
        }
    }
    if (direct_overlap) {
        res.error = "source_pads and load_pads overlap on the same grid cell";
        return res;
    }

    const auto flow = graph.max_flow(super_s, super_t, opt);
    if (!flow) {
        res.error = "solver canceled";
        return res;
    }
    const std::int64_t flow_q = *flow;
    res.ok = true;
    if (flow_q <= 0) {
        res.connected = false;
        res.min_cross_section_mm2 = 0.0;
        return res;
    }
    res.connected = true;

    const std::vector<std::uint8_t> reach = graph.reachable_from(super_s);

    // Collect every physical edge crossing the exact S-T min-cut.
    std::vector<const PhysicalCutEdge*> cut_edges;
    double cut_sum_mm2 = 0.0;
    for (const auto& pe : phys_edges) {
        if (reach[static_cast<std::size_t>(pe.u)] != reach[static_cast<std::size_t>(pe.v)]) {
            cut_edges.push_back(&pe);
            cut_sum_mm2 += pe.cap_mm2;
        }
    }

    res.min_cross_section_mm2 =
        cut_sum_mm2 > 0.0 ? cut_sum_mm2 : (static_cast<double>(flow_q) / kCapScaleNm2PerMm2);

    // Cluster cut edges into physical bottleneck contributors:
    //  * ViaBarrels stay one contributor per via barrel.
    //  * Planar cut edges on the same layer within 1.75 cells cluster into one neck/track/spoke.
    std::vector<std::uint8_t> used(cut_edges.size(), std::uint8_t{0});
    const double cluster_radius = 1.75 * std::max(grid.dx_um, grid.dy_um);

    for (std::size_t i = 0; i < cut_edges.size(); ++i) {
        if (used[i] != 0u) continue;
        const auto* e0 = cut_edges[i];
        if (e0->kind == BottleneckPrimitiveKind::ViaBarrel) {
            used[i] = std::uint8_t{1};
            BottleneckContributor c;
            c.kind = BottleneckPrimitiveKind::ViaBarrel;
            c.id = e0->id;
            c.layer = e0->layer;
            c.bot_layer = e0->bot_layer;
            c.pos_um = e0->pos_um;
            c.cross_section_mm2 = e0->cap_mm2;
            const double t_um = board.stackup.layer_thickness_um[static_cast<std::size_t>(e0->layer)];
            c.equivalent_width_um = (t_um > 0.0) ? ((c.cross_section_mm2 * 1e6) / t_um) : 0.0;
            res.contributors.push_back(std::move(c));
            continue;
        }

        // BFS cluster of nearby planar cut edges on the same layer.
        std::vector<std::size_t> cluster;
        used[i] = std::uint8_t{1};
        cluster.push_back(i);
        for (std::size_t qh = 0; qh < cluster.size(); ++qh) {
            const auto* cur = cut_edges[cluster[qh]];
            for (std::size_t j = 0; j < cut_edges.size(); ++j) {
                if (used[j] != 0u) continue;
                const auto* cand = cut_edges[j];
                if (cand->kind == BottleneckPrimitiveKind::ViaBarrel) continue;
                if (cand->layer != cur->layer) continue;
                if (norm(cand->pos_um - cur->pos_um) <= cluster_radius) {
                    used[j] = std::uint8_t{1};
                    cluster.push_back(j);
                }
            }
        }

        double area_sum = 0.0;
        double wx = 0.0;
        double wy = 0.0;
        std::map<BottleneckPrimitiveKind, double> kind_weight;
        std::string best_id;
        double best_edge_cap = -1.0;
        for (std::size_t ci : cluster) {
            const auto* ce = cut_edges[ci];
            area_sum += ce->cap_mm2;
            wx += ce->cap_mm2 * ce->pos_um.x;
            wy += ce->cap_mm2 * ce->pos_um.y;
            kind_weight[ce->kind] += ce->cap_mm2;
            if (ce->cap_mm2 > best_edge_cap) {
                best_edge_cap = ce->cap_mm2;
                best_id = ce->id;
            }
        }
        BottleneckPrimitiveKind dom_kind = e0->kind;
        double dom_w = -1.0;
        for (const auto& [k, w] : kind_weight) {
            if (w > dom_w) {
                dom_w = w;
                dom_kind = k;
            }
        }
        const double t_um = board.stackup.layer_thickness_um[static_cast<std::size_t>(e0->layer)];
        BottleneckContributor c;
        c.kind = dom_kind;
        c.id = best_id;
        c.layer = e0->layer;
        c.bot_layer = e0->layer;
        c.pos_um = area_sum > 0.0 ? Vec2{wx / area_sum, wy / area_sum} : e0->pos_um;
        c.cross_section_mm2 = area_sum;
        c.equivalent_width_um = (t_um > 0.0) ? ((area_sum * 1e6) / t_um) : 0.0;
        res.contributors.push_back(std::move(c));
    }

    // Primary bottleneck summary (dominant contributor or capacity-weighted centroid).
    if (!res.contributors.empty()) {
        std::size_t best_idx = 0;
        for (std::size_t i = 1; i < res.contributors.size(); ++i) {
            if (res.contributors[i].cross_section_mm2 > res.contributors[best_idx].cross_section_mm2) {
                best_idx = i;
            }
        }
        const auto& primary = res.contributors[best_idx];
        res.bottleneck_layer = primary.layer;
        res.bottleneck_pos_um = primary.pos_um;
        res.primary_kind = primary.kind;
    }

    const double ref_t_um =
        board.stackup.layer_thickness_um[static_cast<std::size_t>(
            std::clamp(res.bottleneck_layer, 0, L - 1))];
    res.equivalent_width_um = (ref_t_um > 0.0) ? ((res.min_cross_section_mm2 * 1e6) / ref_t_um) : 0.0;

    // Estimate IPC-2152 ampacity & required width/area alongside the bottleneck.
    CurrentSizingConfig scfg;
    scfg.model = SizingModel::Ipc2152Universal;
    scfg.ambient_temp_c = board.materials.ambient_c;
    scfg.delta_t_c = opt.ipc2152_delta_t_c;
    const bool is_outer = (res.bottleneck_layer == 0 || res.bottleneck_layer == L - 1);

    if (res.equivalent_width_um > 0.0) {
        const auto amp = ampacity_a(res.equivalent_width_um, ref_t_um, is_outer, scfg);
        if (amp.resolved) {
            res.estimated_ampacity_a = amp.current_a;
        }
    }
    if (res.design_current_a > 0.0) {
        res.current_density_a_mm2 =
            (res.min_cross_section_mm2 > 0.0) ? (res.design_current_a / res.min_cross_section_mm2) : 0.0;
        const auto req = required_width_um(res.design_current_a, ref_t_um, is_outer, scfg);
        if (req.resolved) {
            res.required_width_um = req.width_um;
            res.required_cross_section_mm2 = req.cross_section_mm2;
        }
    }
    return res;
}

namespace {

// Solve the linear response to one part. Fixed temperatures have zero increment.
// This excludes Joule heat and other sources, even if their footprints overlap.
std::string attribute_heat(const ThermalDcBoard& board, const GridSpec& grid,
                           const ThermalSystemCache& cache, const ThermalDcOptions& opt,
                           const SourceLoads& supports,
                           ThermalAnalysis& analysis) {
    const auto plane = static_cast<std::size_t>(grid.nx) * grid.ny;
    const auto last_plane = cache.total_cells - plane;
    const auto nodes = cache.A.n;
    std::vector<const PackageNodes*> pkg_by_source(board.heat_sources.size(), nullptr);
    for (const auto& pkg : cache.packages) pkg_by_source[pkg.source] = &pkg;

    for (std::size_t i = 0; i < board.heat_sources.size(); ++i) {
        if (opt.cancelled && opt.cancelled()) return "solver canceled";
        const auto& part = board.heat_sources[i];
        auto& path = analysis.paths.emplace_back();
        path.ref = part.ref;
        path.power_w = part.power_w;
        if (part.power_w == 0.0) continue;

        std::vector<double> rhs(nodes), theta(nodes);
        std::vector<bool> inside(nodes);
        std::size_t inside_count = 0;
        if (const PackageNodes* pkg = pkg_by_source[i]) {
            inside[pkg->junction] = true;
            ++inside_count;
            rhs[pkg->junction] = part.power_w;
            if (pkg->has_case) {
                inside[pkg->junction + 1] = true;
                ++inside_count;
            }
            for (auto k = pkg->first_contact; k < pkg->end_contact; ++k) {
                const std::size_t c = cache.edges[k].v;
                if (!inside[c]) {
                    inside[c] = true;
                    ++inside_count;
                }
            }
        } else {
            const auto& cells = supports[i];
            inside_count = cells.size();
            for (const auto& [c, watts] : cells) {
                inside[c] = true;
                if (cache.dir_mask[c]) path.fixed_w += watts;
                else rhs[c] = watts;
            }
        }
        const auto pcg = solve_thermal_pcg(grid, cache, opt, rhs, theta);
        if (!pcg.converged)
            return pcg.cancelled ? "solver canceled" : "heat path solve failed for " + part.ref;

        auto add_cell_face = [&](std::size_t c) {
            if (cache.dir_mask[c]) return;
            double g = cache.g_conv_top[c] + cache.g_conv_bot[c];
            if (c < plane && !cache.g_rad_top.empty()) g += cache.g_rad_top[c];
            if (c >= last_plane && !cache.g_rad_bot.empty()) g += cache.g_rad_bot[c - last_plane];
            path.face_w += theta[c] * g;
        };
        if (const PackageNodes* pkg = pkg_by_source[i]) {
            if (pkg->has_case) path.face_w += theta[pkg->junction + 1] * pkg->case_film;
            for (auto k = pkg->first_contact; k < pkg->end_contact; ++k) {
                add_cell_face(cache.edges[k].v);
            }
        } else {
            for (const auto& load : supports[i]) add_cell_face(load.cell);
        }

        // Internal edges cancel. A fixed cell inside the footprint is a local sink.
        for (std::size_t j = 0; j < cache.edges.size(); ++j) {
            const auto& e = cache.edges[j];
            const double flux = e.g * (theta[e.u] - theta[e.v]);
            if (inside[e.u] && cache.dir_mask[e.u]) path.fixed_w -= flux;
            if (inside[e.v] && cache.dir_mask[e.v]) path.fixed_w += flux;
            if (inside[e.u] == inside[e.v]) continue;
            const double out = inside[e.u] ? flux : -flux;
            if (j >= cache.end_barrel) path.face_w += out;
            else if (j >= cache.first_barrel) path.barrel_w += out;
            else if (e.u / plane == e.v / plane) path.lateral_w += out;
            else path.laminate_w += out;
        }
        const double sum = path.lateral_w + path.laminate_w + path.barrel_w +
                           path.face_w + path.fixed_w;
        // The sum of the cell residuals is bounded by sqrt(count) times their norm.
        const double tolerance = opt.pcg_rtol * part.power_w +
                                 opt.pcg_atol * std::sqrt(static_cast<double>(inside_count));
        if (!std::isfinite(sum) || std::abs(sum - part.power_w) > tolerance + 1e-12)
            return "heat paths do not balance for " + part.ref;
    }
    return {};
}

std::string apply_thermal_edit(ThermalDcBoard& board, const ThermalEdit& edit,
                               const ThermalSolveResult& base, const ThermalDcOptions& opt) {
    const auto& a = base.assumptions;
    board.domain_um = a.domain_um;  // Keep the original grid for inferred domains.
    const auto* fill = std::get_if<ThermalCopperFill>(&edit.change);
    const auto* weight = std::get_if<ThermalCopperWeight>(&edit.change);
    if (fill || weight) {
        const auto& name = fill ? fill->layer : weight->layer;
        const auto& names = board.stackup.layer_names;
        if (name.empty() || std::count(names.begin(), names.end(), name) != 1)
            return "unknown or ambiguous copper layer";
        const auto idx = static_cast<std::size_t>(std::find(names.begin(), names.end(), name) - names.begin());
        if (idx >= board.stackup.layer_thickness_um.size()) return "invalid layer index";
        if (weight) {
            const double um = weight->oz_per_ft2 * kCopperOzToUm;
            if (!is_finite_pos(um)) return "invalid copper weight";
            board.stackup.layer_thickness_um[idx] = um;
            if (idx < board.stackup.layer_thickness_source.size())
                board.stackup.layer_thickness_source[idx] = ThicknessSource::ExplicitOverride;
        } else {
            const auto& b = fill->region_um;
            if (!(b.x0 < b.x1 && b.y0 < b.y1) || !a.domain_um.contains({b.x0, b.y0}) ||
                !a.domain_um.contains({b.x1, b.y1})) return "invalid fill rectangle";
            board.pours.push_back({"", static_cast<int>(idx),
                {{b.x0, b.y0}, {b.x1, b.y0}, {b.x1, b.y1}, {b.x0, b.y1}}, {}, edit.name});
        }
        return {};
    }

    const auto* load = std::get_if<ThermalPartLoad>(&edit.change);
    const auto* vias = std::get_if<ThermalViaArray>(&edit.change);
    if (!load && !vias) return "missing thermal edit";
    const auto& ref = load ? load->ref : vias->ref;
    PartHeatSource* target = nullptr;
    for (auto& hs : board.heat_sources) {
        if (hs.ref != ref) continue;
        if (target) return "ambiguous part reference";
        target = &hs;
    }
    if (!target || ref.empty()) return "unknown part reference";
    if (load) {
        if (!is_finite_nonneg(load->power_w)) return "invalid part load";
        target->power_w = load->power_w;
        return {};
    }

    const auto& b = target->footprint_um;
    if (a.num_layers < 2 || vias->columns < 1 || vias->rows < 1 ||
        vias->columns > 100000 / vias->rows || !is_finite_pos(vias->drill_um) ||
        !is_finite_pos(vias->diameter_um) || vias->diameter_um <= vias->drill_um)
        return "invalid through via array";
    const double dx = (b.x1 - b.x0) / vias->columns;
    const double dy = (b.y1 - b.y0) / vias->rows;
    if (!(dx >= vias->diameter_um && dy >= vias->diameter_um))
        return "via array does not fit the footprint";
    for (int y = 0; y < vias->rows; ++y) {
        if (opt.cancelled && opt.cancelled()) return "solver canceled";
        for (int x = 0; x < vias->columns; ++x) {
            const Vec2 pos{b.x0 + (x + 0.5) * dx, b.y0 + (y + 0.5) * dy};
            if (!a.domain_um.contains(pos)) return "via outside the domain";
            const int ix = std::min(a.nx - 1, static_cast<int>((pos.x - a.domain_um.x0) / a.dx_um));
            const int iy = std::min(a.ny - 1, static_cast<int>((pos.y - a.domain_um.y0) / a.dy_um));
            if (!base.in_board.empty() && !base.in_board[static_cast<std::size_t>(iy) * a.nx + ix])
                return "via outside the board mask";
            board.vias.push_back({"", pos, vias->drill_um, vias->diameter_um,
                                  0, a.num_layers - 1, -1.0, edit.name});
        }
    }
    return {};
}

ThermalDcReport solve_board(const ThermalDcBoard& board, const ThermalDcOptions& opt,
                            bool warm, ThermalAnalysis* analysis) {
    ThermalDcReport rep;
    rep.disclaimer = kThermalDcDisclaimer;
    rep.materials = cited_material_table(board.materials);
    if (opt.surface_loss) {
        std::erase_if(rep.materials, [](const MaterialConstantRef& m) {
            return m.name == "surface_convection_film_coeff_top" ||
                   m.name == "surface_convection_film_coeff_bottom";
        });
        init_surface_assumptions(rep.assumptions, opt);
    }
    rep.max_pcg_iters = opt.max_pcg_iters;
    rep.max_coupling_iters = opt.max_coupling_iters;
    rep.geometric_multigrid = opt.geometric_multigrid;
    rep.aggregation_multigrid = opt.aggregation_multigrid;
    rep.project_diagonal_tracks = opt.project_diagonal_tracks;

    GridSpec grid;
    std::string err;
    if (!validate_board_and_build_grid(board, opt, grid, err)) {
        rep.error = err;
        return rep;
    }
    const std::vector<StillAirScopeExclusion> no_exclusions;
    rep.assumptions = make_assumptions(board, grid, opt, &no_exclusions);

    ThermalSystemCache thermal_cache;
    SourceLoads supports;
    const bool built =
        build_thermal_system(board, grid, opt, thermal_cache, err, analysis ? &supports : nullptr);
    rep.assumptions.still_air_exclusions = thermal_cache.still_air_exclusions;
    if (!built) {
        rep.error = err;
        if (opt.thermal_contacts && !opt.thermal_contacts->empty()) {
            ThermalContactsReport cr;
            cr.ok = false;
            cr.error = err;
            cr.disclaimer = kThermalDcDisclaimer;
            cr.diagnostics = std::move(thermal_cache.contact_diagnostics);
            rep.contacts_report = std::move(cr);
        }
        return rep;
    }

    // Collect distinct active nets in deterministic sorted order.
    std::set<std::string> active_nets_set;
    for (const auto& pc : board.pad_currents) {
        if (!pc.net.empty()) active_nets_set.insert(pc.net);
    }
    std::vector<std::string> active_nets(active_nets_set.begin(), active_nets_set.end());

    const std::size_t n_cells = grid.total_cells();
    std::vector<double> cur_temp_c(n_cells, board.materials.ambient_c);
    std::vector<double> warm_theta(thermal_cache.A.n, 0.0);
    std::vector<std::vector<double>> warm_dc_v(active_nets.size());
    std::vector<DcNetSolveResult> last_dc(active_nets.size());
    ThermalSolveResult last_th;

    if (opt.max_coupling_iters < 1 || !is_finite_nonneg(opt.coupling_tol_c)) {
        rep.error = "invalid coupling tolerance or iteration limit";
        return rep;
    }
    double q_joule = 0.0;
    auto solve_step = [&] {
        q_joule = 0.0;
        std::vector<double> total_joule_grid(n_cells, 0.0);
        for (std::size_t ni = 0; ni < active_nets.size(); ++ni) {
            last_dc[ni] = solve_dc_net_impl(
                board, grid, active_nets[ni], opt, &cur_temp_c, warm ? &warm_dc_v[ni] : nullptr);
            if (!last_dc[ni].ok) {
                rep.error = last_dc[ni].error;
                last_dc.resize(ni + 1);
                return false;
            }
            q_joule += last_dc[ni].total_joule_w;
            for (std::size_t c = 0; c < n_cells; ++c) {
                total_joule_grid[c] += last_dc[ni].cell_joule_w[c];
            }
        }

        last_th = solve_thermal_with_cache(
            board, grid, thermal_cache, opt, &total_joule_grid, warm ? &warm_theta : nullptr);
        if (!last_th.ok) {
            rep.error = last_th.error;
            return false;
        }
        rep.final_coupling_delta_c = 0.0;
        if (!active_nets.empty()) {
            for (std::size_t c = 0; c < n_cells; ++c) {
                const double d = std::abs(last_th.cell_temp_c[c] - cur_temp_c[c]);
                rep.final_coupling_delta_c = std::max(rep.final_coupling_delta_c, d);
            }
        }
        if (!std::isfinite(last_th.max_temp_c) || last_th.max_temp_c > 1500.0) {
            rep.error = "coupled electro-thermal iteration diverged (thermal runaway > 1500 C)";
            return false;
        }
        cur_temp_c = last_th.cell_temp_c;
        return true;
    };

    for (int iter = 0; iter < opt.max_coupling_iters; ++iter) {
        rep.coupling_iters = iter + 1;
        if (!solve_step()) break;
        if (rep.final_coupling_delta_c <= opt.coupling_tol_c) {
            // Evaluate DC once more at the new temperature. Qualify this last field too.
            if (!active_nets.empty() && !solve_step()) break;
            if (rep.final_coupling_delta_c > opt.coupling_tol_c)
                rep.error = "final temperature change exceeds the coupling tolerance";
            break;
        }
    }
    if (rep.error.empty() && rep.final_coupling_delta_c > opt.coupling_tol_c)
        rep.error = "coupled solver reached the iteration limit";
    if (last_th.assumptions.surface_loss) {
        rep.assumptions = last_th.assumptions;
    }
    for (const auto& dc : last_dc) {
        if (!dc.assumptions.multi_pad_terminal_assumption.empty()) {
            rep.assumptions.multi_pad_terminal_assumption =
                dc.assumptions.multi_pad_terminal_assumption;
            break;
        }
    }
    rep.q_parts_w = thermal_cache.q_parts_w;
    rep.q_joule_w = q_joule;
    rep.q_in_w = last_th.q_in_w;
    rep.q_out_w = last_th.q_out_w;
    rep.energy_balance_rel_err = last_th.energy_balance_rel_err;
    rep.min_temp_c = last_th.min_temp_c;
    rep.max_temp_c = last_th.max_temp_c;
    rep.max_rise_c = last_th.max_rise_c;
    rep.hottest_pos_um = last_th.hottest_pos_um;
    rep.hottest_layer = last_th.hottest_layer;
    if (!rep.error.empty()) {
        rep.thermal_result = std::move(last_th);
        rep.dc_results = std::move(last_dc);
        return rep;
    }

    rep.parts = summarize_parts(board, grid, last_th);

    // Per-net coupled summaries + optional min-cut bottleneck analysis.
    for (std::size_t ni = 0; ni < active_nets.size(); ++ni) {
        const auto& dc = last_dc[ni];
        NetThermalDcSummary ns;
        ns.net = dc.net;
        ns.current_a = dc.total_current_a;
        ns.max_current_density_a_mm2 = dc.max_current_density_a_mm2;
        ns.max_linear_current_density_a_mm = dc.max_linear_current_density_a_mm;
        ns.max_j_pos_um = dc.max_j_pos_um;
        ns.max_j_layer = dc.max_j_layer;
        ns.voltage_drop_v = dc.delta_v_v;
        ns.effective_resistance_ohm = dc.effective_resistance_ohm;
        ns.total_joule_w = dc.total_joule_w;

        double net_max_t = board.materials.ambient_c;
        Vec2 net_hot_pos{};
        int net_hot_layer = 0;
        bool any_cell = false;
        for (int l = 0; l < grid.num_layers; ++l) {
            for (int iy = 0; iy < grid.ny; ++iy) {
                for (int ix = 0; ix < grid.nx; ++ix) {
                    const std::size_t idx = grid.cell_index(l, ix, iy);
                    if (dc.cell_active[idx] == 0u) continue;
                    const double tc = last_th.cell_temp_c[idx];
                    if (!any_cell || tc > net_max_t) {
                        any_cell = true;
                        net_max_t = tc;
                        net_hot_pos = grid.cell_center_um(ix, iy);
                        net_hot_layer = l;
                    }
                }
            }
        }
        ns.hottest_point_c = net_max_t;
        ns.hottest_pos_um = net_hot_pos;
        ns.hottest_layer = net_hot_layer;

        if (opt.compute_bottlenecks) {
            std::vector<PadRef> srcs;
            std::vector<PadRef> dsts;
            for (const auto& pc : board.pad_currents) {
                if (pc.net != dc.net) continue;
                if (pc.current_a > 0.0) {
                    srcs.push_back({pc.ref, pc.pin});
                } else if (pc.current_a < 0.0 || pc.fixed_voltage_v.has_value()) {
                    dsts.push_back({pc.ref, pc.pin});
                }
            }
            if (!srcs.empty() && !dsts.empty()) {
                BottleneckResult bn =
                    find_current_bottleneck(board, dc.net, srcs, dsts, dc.total_current_a, opt);
                if (!bn.ok) {
                    rep.error = bn.error;
                    return rep;
                }
                ns.min_cross_section_mm2 = bn.min_cross_section_mm2;
                ns.equivalent_width_um = bn.equivalent_width_um;
                ns.required_width_um = bn.required_width_um;
                ns.required_cross_section_mm2 = bn.required_cross_section_mm2;
                ns.estimated_ampacity_a = bn.estimated_ampacity_a;
                ns.bottleneck_layer = bn.bottleneck_layer;
                ns.bottleneck_pos_um = bn.bottleneck_pos_um;
                ns.bottleneck = std::move(bn);
            }
        }
        rep.nets.push_back(std::move(ns));
    }

    rep.contacts_report = last_th.contacts_report;
    if (can_compare_without_sink(board, opt, rep.contacts_report)) {
        ThermalDcOptions base_opt = opt;
        base_opt.thermal_contacts.reset();
        base_opt.check_grid_refinement = false;
        base_opt.report_heat_paths = false;
        base_opt.thermal_edits.clear();
        const auto base = solve_board(board, base_opt, warm, nullptr);
        if (base.ok) {
            record_sink_comparison(*rep.contacts_report, rep.parts, base.parts, base.max_rise_c);
        } else {
            rep.contacts_report->baseline_without_sink_note = "Baseline solve without sink failed: " + base.error;
        }
    }
    if (analysis)
        analysis->error = attribute_heat(board, grid, thermal_cache, opt, supports, *analysis);
    rep.ok = true;
    rep.converged = true;
    rep.dc_results = std::move(last_dc);
    rep.thermal_result = std::move(last_th);

    if (opt.check_grid_refinement) {
        ThermalDcOptions fine_opt = opt;
        fine_opt.check_grid_refinement = false;
        fine_opt.compute_bottlenecks = false;
        fine_opt.cell_size_um = 0.5 * grid.cell_size_um;
        const std::size_t fine_cells = static_cast<std::size_t>(grid.nx) * 2u *
                                       static_cast<std::size_t>(grid.ny) * 2u + 64u;
        if (fine_cells > static_cast<std::size_t>(fine_opt.max_cells_per_layer)) {
            fine_opt.max_cells_per_layer = static_cast<int>(std::min<std::size_t>(fine_cells, 2000000u));
        }
        // The finer grid checks only the base field. Do not replay the edits.
        const ThermalDcReport fine_rep = solve_board(board, fine_opt, warm, nullptr);
        ThermalGridRefinementReport gr;
        gr.coarse_cell_um = grid.cell_size_um;
        gr.fine_cell_um = fine_rep.ok ? fine_rep.assumptions.cell_size_um : fine_opt.cell_size_um;
        gr.grid_dependence_threshold_c = opt.grid_refinement_threshold_c;
        if (fine_rep.ok) {
            gr.performed = true;
            gr.max_board_temp_delta_c = std::abs(fine_rep.max_temp_c - rep.max_temp_c);
            std::map<std::string, const PartThermalSummary*> fine_by_ref;
            for (const auto& fp : fine_rep.parts) fine_by_ref[fp.ref] = &fp;
            for (const auto& cp : rep.parts) {
                const auto it = fine_by_ref.find(cp.ref);
                if (it == fine_by_ref.end()) continue;
                PartGridRefinementDelta d;
                d.ref = cp.ref;
                d.coarse_max_temp_c = cp.max_temp_c;
                d.fine_max_temp_c = it->second->max_temp_c;
                d.delta_max_temp_c = std::abs(d.fine_max_temp_c - d.coarse_max_temp_c);
                d.coarse_avg_temp_c = cp.avg_temp_c;
                d.fine_avg_temp_c = it->second->avg_temp_c;
                d.delta_avg_temp_c = std::abs(d.fine_avg_temp_c - d.coarse_avg_temp_c);
                if (d.delta_max_temp_c > gr.max_part_temp_delta_c) {
                    gr.max_part_temp_delta_c = d.delta_max_temp_c;
                    gr.worst_part_ref = d.ref;
                }
                gr.parts.push_back(std::move(d));
            }
            const double effective_delta =
                gr.parts.empty() ? gr.max_board_temp_delta_c : gr.max_part_temp_delta_c;
            gr.grid_dependent = (effective_delta > gr.grid_dependence_threshold_c);
            gr.note = gr.grid_dependent
                          ? "Thermal result depends on grid resolution; refine mesh before sign-off."
                          : "Thermal result changed within threshold on one-level finer grid.";
        } else {
            gr.note = "Grid refinement check failed: " + fine_rep.error;
            if (analysis && fine_rep.error == "solver canceled") analysis->error = fine_rep.error;
        }
        rep.grid_refinement = std::move(gr);
    }
    return rep;
}

bool heat_balanced(const ThermalDcReport& report) {
    return report.ok && report.converged &&
           std::abs(report.q_in_w - report.q_out_w) <= 1e-12 + 1e-6 * std::abs(report.q_in_w);
}

std::string compare_edits(const ThermalDcBoard& board, const ThermalDcOptions& opt,
                          const ThermalDcReport& base, ThermalAnalysis& result) {
    if (opt.thermal_edits.empty()) return {};
    ThermalDcOptions trial_opt = opt;
    trial_opt.check_grid_refinement = false;
    trial_opt.compute_bottlenecks = false;
    trial_opt.report_heat_paths = false;
    trial_opt.thermal_edits.clear();
    if (trial_opt.thermal_contacts) trial_opt.thermal_contacts->compare_without_sink = false;
    std::set<std::string> names;
    for (const auto& edit : opt.thermal_edits) {
        if (opt.cancelled && opt.cancelled()) return "solver canceled";
        if (edit.name.empty() || !names.insert(edit.name).second)
            return "edit names must be nonempty and unique";
        ThermalDcBoard changed = board;
        const auto error = apply_thermal_edit(changed, edit, base.thermal_result, opt);
        if (!error.empty()) return edit.name + ": " + error;

        // Build fresh geometry, loads and temperature-dependent DC coefficients.
        // Only successive iterations of this same board can share initial guesses.
        auto trial = solve_board(changed, trial_opt, true, nullptr);
        if (!heat_balanced(trial) && trial.error != "solver canceled") {
            if (opt.cancelled && opt.cancelled()) return "solver canceled";
            trial = solve_board(changed, trial_opt, false, nullptr);
        }
        if (!heat_balanced(trial))
            return edit.name + ": " + (trial.ok ? "heat balance failed" : trial.error);

        auto& row = result.scenarios.emplace_back();
        row.name = edit.name;
        for (std::size_t i = 0; i < base.parts.size(); ++i) {
            const auto& before = base.parts[i];
            const auto& after = trial.parts[i];
            row.parts.push_back({before.ref, after.avg_rise_c - before.avg_rise_c,
                                 after.max_rise_c - before.max_rise_c});
        }
    }
    return {};
}

}  // namespace

ThermalDcReport solve_coupled_thermal_dc(
    const ThermalDcBoard& board,
    const ThermalDcOptions& opt) {
    if (!opt.report_heat_paths && opt.thermal_edits.empty())
        return solve_board(board, opt, true, nullptr);

    ThermalAnalysis analysis;
    auto report = solve_board(board, opt, true, &analysis);
    if (!heat_balanced(report)) {
        analysis.error = report.ok ? "base heat balance failed" : report.error;
    } else if (analysis.error.empty()) {
        analysis.error = compare_edits(board, opt, report, analysis);
    }
    if (!analysis.error.empty()) {
        analysis.paths.clear();
        analysis.scenarios.clear();
    }
    report.analysis = std::move(analysis);
    return report;
}

// ---------------------------------------------------------------------------
// Locale-independent JSON report serialization
// ---------------------------------------------------------------------------

std::string ThermalAnalysis::to_json() const {
    std::ostringstream o;
    o.imbue(std::locale::classic());
    o << "{\"error\":" << (error.empty() ? "null" : json_escape(error)) << ",\"paths\":[";
    for (std::size_t i = 0; i < paths.size(); ++i) {
        const auto& p = paths[i];
        if (i) o << ",";
        o << "{\"ref\":" << json_escape(p.ref)
          << ",\"power_w\":" << json_num(p.power_w, 17)
          << ",\"lateral_w\":" << json_num(p.lateral_w, 17)
          << ",\"laminate_w\":" << json_num(p.laminate_w, 17)
          << ",\"barrel_w\":" << json_num(p.barrel_w, 17)
          << ",\"face_w\":" << json_num(p.face_w, 17)
          << ",\"fixed_w\":" << json_num(p.fixed_w, 17) << "}";
    }
    o << "],\"scenarios\":[";
    for (std::size_t i = 0; i < scenarios.size(); ++i) {
        const auto& row = scenarios[i];
        if (i) o << ",";
        o << "{\"name\":" << json_escape(row.name) << ",\"parts\":[";
        for (std::size_t j = 0; j < row.parts.size(); ++j) {
            const auto& p = row.parts[j];
            if (j) o << ",";
            o << "{\"ref\":" << json_escape(p.ref)
              << ",\"avg_delta_c\":" << json_num(p.avg_delta_c, 17)
              << ",\"max_delta_c\":" << json_num(p.max_delta_c, 17) << "}";
        }
        o << "]}";
    }
    o << "]}";
    return o.str();
}

std::string PackageThermalResult::to_json() const {
    const auto number = [](std::optional<double> v) { return v ? json_num(*v) : "null"; };
    std::ostringstream o;
    o << "{\"model\": " << json_escape(junction_rise_c ? "junction_pads" : "footprint_flux")
      << ", \"exposed\": " << (exposed ? "true" : "false")
      << ", \"junction_rise_c\": " << number(junction_rise_c)
      << ", \"case_rise_c\": " << number(case_rise_c)
      << ", \"margin_used\": " << number(margin_used)
      << ", \"to_board_w\": " << json_num(to_board_w)
      << ", \"to_air_w\": " << json_num(to_air_w) << "}";
    return o.str();
}

std::string SurfaceLossReport::to_json() const {
    const std::string orientation =
        model.orientation == BoardOrientation::Vertical ? "\"vertical\"" :
        model.orientation == BoardOrientation::TopUp ? "\"top_up\"" :
        model.orientation == BoardOrientation::TopDown ? "\"top_down\"" : "null";
    const auto face = [](const SurfaceFilm& film) {
        return "{\"temperature_c\":" + json_num(film.temperature_c) +
               ",\"convection_w_m2k\":" + json_num(film.convection_w_m2k) +
               ",\"radiation_w_m2k\":" + json_num(film.radiation_w_m2k) + "}";
    };
    const std::string top_json = rounds > 0 ? face(top) : "null";
    const std::string bottom_json = rounds > 0 ? face(bottom) : "null";
    return "{\"model\":\"natural_convection_and_radiation\",\"orientation\":" + orientation +
           ",\"emissivity\":" + json_num(model.emissivity) +
           ",\"initial_rise_c\":" + json_num(model.initial_rise_c) +
           ",\"length_m\":" + json_num(length_m) +
           ",\"rounds\":" + std::to_string(rounds) +
           ",\"round_limit\":" + std::to_string(kSurfaceRoundLimit) +
           ",\"tolerance_c\":" + json_num(kSurfaceToleranceC) +
           ",\"residual_c\":" + json_num(residual_c) +
           ",\"top\":" + top_json + ",\"bottom\":" + bottom_json + "}";
}

std::string format_jumpers_json(const std::vector<ZeroOhmJumperResult>& rows) {
    std::string out = "[";
    for (const auto& r : rows) {
        if (out.size() > 1) out += ',';
        out += "{\"ref\":" + json_escape(r.part.ref) + ",\"net\":" + json_escape(r.net) +
               ",\"resistance_mohm\":" + json_num(r.part.resistance_mohm) +
               ",\"rated_a\":" + json_num(r.part.rated_a) + ",\"drop_v\":" + json_num(r.drop_v) +
               ",\"current_a\":" + json_num(r.current_a) + ",\"loss_w\":" + json_num(r.loss_w) +
               ",\"over_current\":" + (r.over_current ? "true}" : "false}");
    }
    return out + "]";
}

std::string ThermalDcReport::to_json() const {
    std::ostringstream o;
    o.imbue(std::locale::classic());
    o << "{\n";
    o << "  \"disclaimer\": " << json_escape(disclaimer.empty() ? kThermalDcDisclaimer : disclaimer) << ",\n";
    o << "  \"ok\": " << (ok ? "true" : "false") << ",\n";
    o << "  \"converged\": " << (converged ? "true" : "false") << ",\n";
    o << "  \"error\": " << (error.empty() ? "null" : json_escape(error)) << ",\n";

    // Assumptions
    o << "  \"assumptions\": {\n";
    o << "    \"disclaimer\": " << json_escape(assumptions.disclaimer.empty() ? kThermalDcDisclaimer : assumptions.disclaimer) << ",\n";
    if (assumptions.surface_loss) {
        o << "    \"surface_loss\": " << assumptions.surface_loss->to_json() << ",\n";
    } else {
        o << "    \"film_coeff_w_m2k\": " << json_num(assumptions.film_coeff_w_m2k) << ",\n";
    }
    if (assumptions.forced_air) {
        o << "    \"forced_air\": " << assumptions.forced_air->to_json() << ",\n";
    }
    if (!assumptions.still_air_exclusions.empty()) {
        o << "    \"still_air_scope_exclusions\": [";
        for (std::size_t i = 0; i < assumptions.still_air_exclusions.size(); ++i) {
            if (i > 0) o << ", ";
            const auto& ex = assumptions.still_air_exclusions[i];
            o << "{\"code\": " << json_escape(ex.code)
              << ", \"ref\": " << json_escape(ex.ref)
              << ", \"reason\": " << json_escape(ex.reason) << "}";
        }
        o << "],\n";
    }
    o << "    \"film_coeff_top_w_m2k\": " << json_num(assumptions.film_coeff_top_w_m2k) << ",\n";
    o << "    \"film_coeff_bot_w_m2k\": " << json_num(assumptions.film_coeff_bot_w_m2k) << ",\n";
    o << "    \"ambient_c\": " << json_num(assumptions.ambient_c) << ",\n";
    o << "    \"via_plating_um\": " << json_num(assumptions.via_plating_um) << ",\n";
    o << "    \"cell_size_um\": " << json_num(assumptions.cell_size_um) << ",\n";
    o << "    \"dx_um\": " << json_num(assumptions.dx_um) << ",\n";
    o << "    \"dy_um\": " << json_num(assumptions.dy_um) << ",\n";
    o << "    \"nx\": " << assumptions.nx << ",\n";
    o << "    \"ny\": " << assumptions.ny << ",\n";
    o << "    \"num_layers\": " << assumptions.num_layers << ",\n";
    o << "    \"layer_names\": [";
    for (std::size_t i = 0; i < assumptions.layer_names.size(); ++i) {
        if (i > 0) o << ", ";
        o << json_escape(assumptions.layer_names[i]);
    }
    o << "],\n";
    o << "    \"layer_thickness_um\": [";
    for (std::size_t i = 0; i < assumptions.layer_thickness_um.size(); ++i) {
        if (i > 0) o << ", ";
        o << json_num(assumptions.layer_thickness_um[i]);
    }
    o << "],\n";
    o << "    \"dielectric_um\": [";
    for (std::size_t i = 0; i < assumptions.dielectric_um.size(); ++i) {
        if (i > 0) o << ", ";
        o << json_num(assumptions.dielectric_um[i]);
    }
    o << "],\n";
    o << "    \"max_dielectric_sublayers\": " << assumptions.max_dielectric_sublayers << ",\n";
    o << "    \"dielectric_sublayer_threshold_um\": " << json_num(assumptions.dielectric_sublayer_threshold_um) << ",\n";
    o << "    \"dielectric_sublayers\": [";
    for (std::size_t i = 0; i < assumptions.dielectric_sublayers.size(); ++i) {
        if (i > 0) o << ", ";
        o << assumptions.dielectric_sublayers[i];
    }
    o << "],\n";
    o << "    \"total_thermal_sheets\": " << assumptions.total_thermal_sheets << ",\n";
    o << "    \"dielectric_sublayer_reference\": [";
    for (std::size_t i = 0; i < assumptions.dielectric_sublayer_reference.size(); ++i) {
        const auto& r = assumptions.dielectric_sublayer_reference[i];
        o << (i == 0 ? "\n" : ",\n");
        o << "      {"
          << "\"sublayers\": " << r.sublayers
          << ", \"disc_error_pct\": " << json_num(r.disc_error_pct)
          << ", \"plate_top_peak_error_pct\": " << json_num(r.plate_top_peak_error_pct)
          << ", \"plate_bot_peak_error_pct\": " << json_num(r.plate_bot_peak_error_pct)
          << "}";
    }
    o << (assumptions.dielectric_sublayer_reference.empty() ? "],\n" : "\n    ],\n");
    o << "    \"grid_pitch_disclosure\": " << json_escape(assumptions.grid_pitch_disclosure) << ",\n";
    o << "    \"nonstandard_assumptions\": [";
    for (std::size_t i = 0; i < assumptions.nonstandard_assumptions.size(); ++i) {
        if (i > 0) o << ", ";
        o << json_escape(assumptions.nonstandard_assumptions[i]);
    }
    o << "],\n";
    if (!assumptions.multi_pad_terminal_assumption.empty()) {
        o << "    \"multi_pad_terminal_assumption\": "
          << json_escape(assumptions.multi_pad_terminal_assumption) << ",\n";
    }
    o << "    \"validation_comparison\": " << recorded_thermal_validation_summary().to_json() << "\n";
    o << "  },\n";

    // Solver & convergence
    o << "  \"solver\": {\n";
    o << "    \"max_pcg_iters\": " << max_pcg_iters << ",\n";
    o << "    \"max_coupling_iters\": " << max_coupling_iters << ",\n";
    o << "    \"geometric_multigrid\": " << (geometric_multigrid ? "true" : "false") << ",\n";
    o << "    \"aggregation_multigrid\": " << (aggregation_multigrid ? "true" : "false") << ",\n";
    o << "    \"project_diagonal_tracks\": " << (project_diagonal_tracks ? "true" : "false") << ",\n";
    o << "    \"thermal_multigrid_levels\": " << thermal_result.multigrid_levels << ",\n";
    o << "    \"dc\": [";
    for (std::size_t i = 0; i < dc_results.size(); ++i) {
        const auto& dc = dc_results[i];
        if (i) o << ", ";
        o << "{\"net\": " << json_escape(dc.net) << ", \"multigrid_levels\": " << dc.multigrid_levels
          << ", \"pcg_iters\": " << dc.pcg_iters
          << ", \"pcg_rel_residual\": " << json_num(dc.pcg_rel_residual, 17) << "}";
    }
    o << "],\n";
    o << "    \"coupling_iters\": " << coupling_iters << ",\n";
    o << "    \"final_coupling_delta_c\": " << json_num(final_coupling_delta_c) << ",\n";
    o << "    \"thermal_pcg_iters\": " << thermal_result.pcg_iters << ",\n";
    o << "    \"thermal_pcg_rel_residual\": " << json_num(thermal_result.pcg_rel_residual, 17) << "\n";
    o << "  },\n";

    // Energy balance
    o << "  \"energy_balance\": {\n";
    o << "    \"q_in_w\": " << json_num(q_in_w) << ",\n";
    o << "    \"q_parts_w\": " << json_num(q_parts_w) << ",\n";
    o << "    \"q_joule_w\": " << json_num(q_joule_w) << ",\n";
    o << "    \"q_out_w\": " << json_num(q_out_w) << ",\n";
    o << "    \"q_conv_top_w\": " << json_num(thermal_result.q_conv_top_w) << ",\n";
    o << "    \"q_conv_bot_w\": " << json_num(thermal_result.q_conv_bot_w) << ",\n";
    o << "    \"q_case_w\": " << json_num(thermal_result.q_case_w) << ",\n";
    if (assumptions.surface_loss) {
        o << "    \"q_rad_top_w\": " << json_num(thermal_result.q_rad_top_w) << ",\n";
        o << "    \"q_rad_bot_w\": " << json_num(thermal_result.q_rad_bot_w) << ",\n";
    }
    if (assumptions.forced_air) {
        o << "    \"q_air_top_w\": " << json_num(assumptions.forced_air->q_air_top_w) << ",\n";
        o << "    \"q_air_bot_w\": " << json_num(assumptions.forced_air->q_air_bot_w) << ",\n";
        o << "    \"q_air_total_w\": " << json_num(assumptions.forced_air->q_air_total_w) << ",\n";
        o << "    \"air_energy_balance_rel_err\": "
          << json_num(assumptions.forced_air->air_energy_balance_rel_err) << ",\n";
    }
    o << "    \"q_dirichlet_w\": " << json_num(thermal_result.q_dirichlet_w) << ",\n";
    if (contacts_report.has_value()) {
        o << "    \"q_sink_w\": " << json_num(thermal_result.q_sink_w) << ",\n";
    }
    o << "    \"rel_err\": " << json_num(energy_balance_rel_err) << "\n";
    o << "  },\n";

    if (analysis)
        o << "  \"thermal_analysis\": " << analysis->to_json() << ",\n";

    // Global temperature
    o << "  \"temperature\": {\n";
    o << "    \"min_temp_c\": " << json_num(min_temp_c) << ",\n";
    o << "    \"max_temp_c\": " << json_num(max_temp_c) << ",\n";
    o << "    \"max_rise_c\": " << json_num(max_rise_c) << ",\n";
    o << "    \"hottest_layer\": " << hottest_layer << ",\n";
    o << "    \"hottest_x_um\": " << json_num(hottest_pos_um.x) << ",\n";
    o << "    \"hottest_y_um\": " << json_num(hottest_pos_um.y) << "\n";
    o << "  },\n";

    // Parts
    o << "  \"parts\": [";
    for (std::size_t i = 0; i < parts.size(); ++i) {
        const auto& p = parts[i];
        o << (i == 0 ? "\n" : ",\n");
        o << "    {\n";
        o << "      \"ref\": " << json_escape(p.ref) << ",\n";
        o << "      \"layer\": " << p.layer << ",\n";
        o << "      \"power_w\": " << json_num(p.power_w) << ",\n";
        o << "      \"package\": " << p.package.to_json() << ",\n";
        o << "      \"avg_temp_c\": " << json_num(p.avg_temp_c) << ",\n";
        o << "      \"max_temp_c\": " << json_num(p.max_temp_c) << ",\n";
        o << "      \"avg_rise_c\": " << json_num(p.avg_rise_c) << ",\n";
        o << "      \"max_rise_c\": " << json_num(p.max_rise_c) << "\n";
        o << "    }";
    }
    o << (parts.empty() ? "],\n" : "\n  ],\n");

    // Nets
    o << "  \"nets\": [";
    for (std::size_t i = 0; i < nets.size(); ++i) {
        const auto& n = nets[i];
        o << (i == 0 ? "\n" : ",\n");
        o << "    {\n";
        o << "      \"net\": " << json_escape(n.net) << ",\n";
        o << "      \"current_a\": " << json_num(n.current_a) << ",\n";
        o << "      \"max_current_density_a_mm2\": " << json_num(n.max_current_density_a_mm2) << ",\n";
        o << "      \"max_j_layer\": " << n.max_j_layer << ",\n";
        o << "      \"max_j_x_um\": " << json_num(n.max_j_pos_um.x) << ",\n";
        o << "      \"max_j_y_um\": " << json_num(n.max_j_pos_um.y) << ",\n";
        o << "      \"voltage_drop_v\": " << json_num(n.voltage_drop_v) << ",\n";
        o << "      \"effective_resistance_ohm\": " << json_num(n.effective_resistance_ohm) << ",\n";
        if (i < dc_results.size() && !dc_results[i].jumpers.empty())
            o << "      \"jumpers\": " << format_jumpers_json(dc_results[i].jumpers) << ",\n";
        o << "      \"total_joule_w\": " << json_num(n.total_joule_w) << ",\n";
        o << "      \"hottest_point_c\": " << json_num(n.hottest_point_c) << ",\n";
        o << "      \"hottest_layer\": " << n.hottest_layer << ",\n";
        o << "      \"hottest_x_um\": " << json_num(n.hottest_pos_um.x) << ",\n";
        o << "      \"hottest_y_um\": " << json_num(n.hottest_pos_um.y) << ",\n";
        o << "      \"min_cross_section_mm2\": " << json_num(n.min_cross_section_mm2) << ",\n";
        o << "      \"equivalent_width_um\": " << json_num(n.equivalent_width_um) << ",\n";
        o << "      \"required_width_um\": " << json_num(n.required_width_um) << ",\n";
        o << "      \"required_cross_section_mm2\": " << json_num(n.required_cross_section_mm2) << ",\n";
        o << "      \"estimated_ampacity_a\": " << json_num(n.estimated_ampacity_a) << ",\n";
        o << "      \"bottleneck_layer\": " << n.bottleneck_layer << ",\n";
        o << "      \"bottleneck_x_um\": " << json_num(n.bottleneck_pos_um.x) << ",\n";
        o << "      \"bottleneck_y_um\": " << json_num(n.bottleneck_pos_um.y) << ",\n";
        o << "      \"contributors\": [";
        if (n.bottleneck.has_value()) {
            const auto& cs = n.bottleneck->contributors;
            for (std::size_t ci = 0; ci < cs.size(); ++ci) {
                const auto& c = cs[ci];
                o << (ci == 0 ? "\n" : ",\n");
                o << "        {"
                  << "\"kind\": " << json_escape(bottleneck_primitive_kind_name(c.kind))
                  << ", \"id\": " << json_escape(c.id)
                  << ", \"layer\": " << c.layer
                  << ", \"bot_layer\": " << c.bot_layer
                  << ", \"x_um\": " << json_num(c.pos_um.x)
                  << ", \"y_um\": " << json_num(c.pos_um.y)
                  << ", \"cross_section_mm2\": " << json_num(c.cross_section_mm2)
                  << ", \"equivalent_width_um\": " << json_num(c.equivalent_width_um)
                  << "}";
            }
            if (!cs.empty()) o << "\n      ";
        }
        o << "]\n";
        o << "    }";
    }
    o << (nets.empty() ? "],\n" : "\n  ],\n");

    // Cited materials
    o << "  \"materials\": [";
    for (std::size_t i = 0; i < materials.size(); ++i) {
        const auto& m = materials[i];
        o << (i == 0 ? "\n" : ",\n");
        o << "    {"
          << "\"name\": " << json_escape(m.name)
          << ", \"value\": " << json_num(m.value)
          << ", \"unit\": " << json_escape(m.unit)
          << ", \"source\": " << json_escape(m.source)
          << ", \"note\": " << json_escape(m.note)
          << "}";
    }
    o << (materials.empty() ? "]" : "\n  ]");
    if (grid_refinement.has_value()) {
        const auto& gr = *grid_refinement;
        o << ",\n  \"grid_refinement\": {\n";
        o << "    \"performed\": " << (gr.performed ? "true" : "false") << ",\n";
        o << "    \"coarse_cell_um\": " << json_num(gr.coarse_cell_um) << ",\n";
        o << "    \"fine_cell_um\": " << json_num(gr.fine_cell_um) << ",\n";
        o << "    \"max_part_temp_delta_c\": " << json_num(gr.max_part_temp_delta_c) << ",\n";
        o << "    \"worst_part_ref\": " << json_escape(gr.worst_part_ref) << ",\n";
        o << "    \"max_board_temp_delta_c\": " << json_num(gr.max_board_temp_delta_c) << ",\n";
        o << "    \"grid_dependence_threshold_c\": " << json_num(gr.grid_dependence_threshold_c) << ",\n";
        o << "    \"grid_dependent\": " << (gr.grid_dependent ? "true" : "false") << ",\n";
        o << "    \"note\": " << json_escape(gr.note) << ",\n";
        o << "    \"parts\": [";
        for (std::size_t i = 0; i < gr.parts.size(); ++i) {
            const auto& p = gr.parts[i];
            if (i > 0) o << ", ";
            o << "{\"ref\": " << json_escape(p.ref)
              << ", \"coarse_max_temp_c\": " << json_num(p.coarse_max_temp_c)
              << ", \"fine_max_temp_c\": " << json_num(p.fine_max_temp_c)
              << ", \"delta_max_temp_c\": " << json_num(p.delta_max_temp_c)
              << "}";
        }
        o << "]\n  }";
    }
    if (contacts_report.has_value()) {
        o << ",\n  \"thermal_contacts\": " << contacts_report->to_json();
    }
    o << "\n";
    o << "}\n";
    return o.str();
}

std::string ThermalBracketReport::to_json() const {
    std::ostringstream o;
    o.imbue(std::locale::classic());
    o << "{\n";
    o << "  \"ok\": " << (ok ? "true" : "false") << ",\n";
    o << "  \"error\": " << json_escape(error) << ",\n";
    o << "  \"disclaimer\": " << json_escape(disclaimer) << ",\n";
    o << "  \"assumptions\": {\n";
    o << "    \"disclaimer\": " << json_escape(assumptions.disclaimer) << ",\n";
    o << "    \"scenario_name\": " << json_escape(assumptions.scenario_name) << ",\n";
    o << "    \"ambient_c\": " << json_num(assumptions.ambient_c) << ",\n";
    o << "    \"load_current_a\": " << json_num(assumptions.load_current_a) << ",\n";
    o << "    \"film_coeff_top_w_m2k\": " << json_num(assumptions.film_coeff_top_w_m2k) << ",\n";
    o << "    \"cool_film_coeff_bot_w_m2k\": " << json_num(assumptions.cool_film_coeff_bot_w_m2k) << ",\n";
    o << "    \"hot_film_coeff_bot_w_m2k\": " << json_num(assumptions.hot_film_coeff_bot_w_m2k) << ",\n";
    o << "    \"heatsink_attached\": " << (assumptions.heatsink_attached ? "true" : "false") << ",\n";
    o << "    \"heatsink_note\": " << json_escape(assumptions.heatsink_note) << "\n";
    o << "  },\n";
    o << "  \"cool_end_max_temp_c\": " << json_num(cool_end.max_temp_c) << ",\n";
    o << "  \"hot_end_max_temp_c\": " << json_num(hot_end.max_temp_c) << ",\n";
    o << "  \"parts\": [";
    for (std::size_t i = 0; i < parts.size(); ++i) {
        const auto& p = parts[i];
        o << (i == 0 ? "\n" : ",\n");
        o << "    {\"ref\": " << json_escape(p.ref)
          << ", \"layer\": " << p.layer
          << ", \"x_um\": " << json_num(p.pos_um.x)
          << ", \"y_um\": " << json_num(p.pos_um.y)
          << ", \"power_w\": " << json_num(p.power_w)
          << ", \"cool_avg_temp_c\": " << json_num(p.cool_avg_temp_c)
          << ", \"cool_max_temp_c\": " << json_num(p.cool_max_temp_c)
          << ", \"hot_avg_temp_c\": " << json_num(p.hot_avg_temp_c)
          << ", \"hot_max_temp_c\": " << json_num(p.hot_max_temp_c)
          << ", \"delta_max_temp_c\": " << json_num(p.delta_max_temp_c())
          << "}";
    }
    o << (parts.empty() ? "]\n" : "\n  ]\n");
    o << "}\n";
    return o.str();
}

ThermalBracketReport solve_thermal_boundary_bracket(
    const ThermalDcBoard& board,
    const ThermalDcOptions& opt,
    double load_current_a,
    std::string scenario_name) {
    ThermalBracketReport report;
    report.disclaimer = kThermalDcDisclaimer;
    report.assumptions.disclaimer = kThermalDcDisclaimer;
    report.assumptions.scenario_name = std::move(scenario_name);
    report.assumptions.ambient_c = board.materials.ambient_c;

    const double h_top = board.materials.effective_film_top();
    if (!std::isfinite(h_top) || h_top < 0.0 || (h_top == 0.0 && board.fixed_temps.empty())) {
        report.error = "boundary bracket requires a positive top film coefficient or fixed temperature boundary";
        return report;
    }

    double effective_load_a = (std::isfinite(load_current_a) && load_current_a > 0.0) ? load_current_a : 0.0;
    if (effective_load_a == 0.0 && !board.pad_currents.empty()) {
        std::map<std::string, double> net_pos_a;
        for (const auto& pc : board.pad_currents) {
            if (std::isfinite(pc.current_a) && pc.current_a > 0.0) {
                net_pos_a[pc.net] += pc.current_a;
            }
        }
        for (const auto& [net, total_a] : net_pos_a) {
            (void)net;
            if (total_a > effective_load_a) effective_load_a = total_a;
        }
    }
    report.assumptions.load_current_a = effective_load_a;
    report.assumptions.film_coeff_top_w_m2k = h_top;
    report.assumptions.cool_film_coeff_bot_w_m2k = h_top;
    report.assumptions.hot_film_coeff_bot_w_m2k = 0.0;
    report.assumptions.heatsink_attached =
        opt.thermal_contacts.has_value() && !opt.thermal_contacts->contacts.empty();
    report.assumptions.heatsink_note =
        report.assumptions.heatsink_attached ? "heatsink attached" : "no heatsink";

    ThermalDcOptions bracket_opt = opt;
    // Boundary bracket explicitly sweeps fixed underside convection extremes.
    bracket_opt.surface_loss.reset();

    ThermalDcBoard cool_board = board;
    cool_board.materials.film_coeff_top_w_m2k = h_top;
    cool_board.materials.film_coeff_bot_w_m2k = h_top;

    ThermalDcBoard hot_board = board;
    hot_board.materials.film_coeff_top_w_m2k = h_top;
    hot_board.materials.film_coeff_bot_w_m2k = 0.0;

    report.cool_end = solve_coupled_thermal_dc(cool_board, bracket_opt);
    if (!report.cool_end.ok || !report.cool_end.converged) {
        report.error = report.cool_end.error.empty()
                           ? "cool-end boundary solve did not converge"
                           : ("cool-end solve failed: " + report.cool_end.error);
        return report;
    }

    report.hot_end = solve_coupled_thermal_dc(hot_board, bracket_opt);
    if (!report.hot_end.ok || !report.hot_end.converged) {
        report.error = report.hot_end.error.empty()
                           ? "hot-end boundary solve did not converge"
                           : ("hot-end solve failed: " + report.hot_end.error);
        return report;
    }

    std::map<std::string, Vec2> part_centers;
    for (const auto& hs : board.heat_sources) {
        if (!hs.ref.empty() && !hs.footprint_um.empty()) {
            part_centers.try_emplace(hs.ref,
                                     Vec2{0.5 * (hs.footprint_um.x0 + hs.footprint_um.x1),
                                          0.5 * (hs.footprint_um.y0 + hs.footprint_um.y1)});
        }
    }

    std::map<std::string, const PartThermalSummary*> cool_by_ref;
    for (const auto& p : report.cool_end.parts) {
        cool_by_ref.try_emplace(p.ref, &p);
    }

    report.parts.reserve(report.hot_end.parts.size());
    for (const auto& hp : report.hot_end.parts) {
        ThermalBracketPartRange r;
        r.ref = hp.ref;
        r.layer = hp.layer;
        r.power_w = hp.power_w;
        r.hot_avg_temp_c = hp.avg_temp_c;
        r.hot_max_temp_c = hp.max_temp_c;
        if (auto it = cool_by_ref.find(hp.ref); it != cool_by_ref.end()) {
            r.cool_avg_temp_c = it->second->avg_temp_c;
            r.cool_max_temp_c = it->second->max_temp_c;
        } else {
            r.cool_avg_temp_c = hp.avg_temp_c;
            r.cool_max_temp_c = hp.max_temp_c;
        }
        if (auto it = part_centers.find(hp.ref); it != part_centers.end()) {
            r.pos_um = it->second;
        } else {
            r.pos_um = report.hot_end.hottest_pos_um;
        }
        report.parts.push_back(std::move(r));
    }

    std::sort(report.parts.begin(), report.parts.end(),
              [](const ThermalBracketPartRange& a, const ThermalBracketPartRange& b) {
                  if (a.hot_max_temp_c != b.hot_max_temp_c) return a.hot_max_temp_c > b.hot_max_temp_c;
                  return a.ref < b.ref;
              });

    report.ok = true;
    return report;
}

}  // namespace kr
