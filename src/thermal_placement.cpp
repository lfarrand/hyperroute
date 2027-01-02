// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#include "kr/thermal_placement.hpp"

#include <algorithm>
#include <array>
#include <bit>
#include <cmath>
#include <cstdint>
#include <iomanip>
#include <limits>
#include <locale>
#include <map>
#include <numeric>
#include <set>
#include <sstream>
#include <thread>
#include <utility>

namespace kr {

namespace {

constexpr double kEps = 1e-9;
constexpr double kCoordEps = 1e-6;
constexpr double kUmToM = 1e-6;

bool is_finite_pos(double v) { return std::isfinite(v) && v > 0.0; }
bool is_finite_nonneg(double v) { return std::isfinite(v) && v >= 0.0; }

// Explicit deterministic PRNG (SplitMix64): identical across all platforms and standard libraries.
struct SplitMix64 {
    std::uint64_t state = 0;

    explicit SplitMix64(std::uint64_t s) : state(s) {}

    std::uint64_t next_u64() {
        std::uint64_t z = (state += 0x9e3779b97f4a7c15ULL);
        z = (z ^ (z >> 30)) * 0xbf58476d1ce4e5b9ULL;
        z = (z ^ (z >> 27)) * 0x94d049bb133111ebULL;
        return z ^ (z >> 31);
    }

    // Uniform in [0.0, 1.0).
    double next_unit() {
        return static_cast<double>(next_u64() >> 11) * (1.0 / 9007199254740992.0);
    }

    std::size_t next_index(std::size_t bound) {
        if (bound <= 1) return 0;
        return static_cast<std::size_t>(next_u64() % static_cast<std::uint64_t>(bound));
    }
};

// Platform-independent 64-bit FNV-1a + SplitMix finalizer (never std::hash).
struct DetHasher {
    std::uint64_t h = 0xcbf29ce484222325ULL;

    void feed_u8(std::uint8_t b) {
        h ^= static_cast<std::uint64_t>(b);
        h *= 0x100000001b3ULL;
    }

    void feed_u64(std::uint64_t v) {
        for (int s = 0; s < 64; s += 8) {
            feed_u8(static_cast<std::uint8_t>((v >> s) & 0xffu));
        }
    }

    void feed_double(double v) {
        if (std::isnan(v)) {
            feed_u64(0x7ff8000000000000ULL);
            return;
        }
        if (v == 0.0) v = 0.0;  // Canonicalize -0.0 to +0.0.
        feed_u64(std::bit_cast<std::uint64_t>(v));
    }

    void feed_string(std::string_view s) {
        feed_u64(static_cast<std::uint64_t>(s.size()));
        for (unsigned char c : s) {
            feed_u8(static_cast<std::uint8_t>(c));
        }
    }

    std::uint64_t finish() const {
        std::uint64_t z = h;
        z = (z ^ (z >> 30)) * 0xbf58476d1ce4e5b9ULL;
        z = (z ^ (z >> 27)) * 0x94d049bb133111ebULL;
        return z ^ (z >> 31);
    }
};

// Locale-independent JSON helpers (always imbued with std::locale::classic()).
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

void write_json_double(std::ostringstream& os, double v) {
    if (!std::isfinite(v)) {
        os << "null";
        return;
    }
    if (std::abs(v) < 1e-15) v = 0.0;
    std::ostringstream tmp;
    tmp.imbue(std::locale::classic());
    tmp << std::setprecision(9) << v;
    std::string s = tmp.str();
    if (s == "-0") s = "0";
    os << s;
}

std::string hex_u64(std::uint64_t v) {
    std::ostringstream os;
    os.imbue(std::locale::classic());
    os << std::hex << std::setw(16) << std::setfill('0') << v;
    return os.str();
}

double polygon_abs_area(const std::vector<Vec2>& poly) {
    if (poly.size() < 3) return 0.0;
    double area2 = 0.0;
    const std::size_t n = poly.size();
    for (std::size_t i = 0; i < n; ++i) {
        const Vec2& a = poly[i];
        const Vec2& b = poly[(i + 1) % n];
        area2 += a.x * b.y - b.x * a.y;
    }
    return 0.5 * std::abs(area2);
}

bool validate_thermal_options(const ThermalPlacementOptions& opt, std::string& err) {
    if (!is_finite_pos(opt.film_coeff_w_m2k)) {
        err = "film_coeff_w_m2k must be finite and positive";
        return false;
    }
    if (!std::isfinite(opt.ambient_temp_c)) {
        err = "ambient_temp_c must be finite";
        return false;
    }
    if (!is_finite_nonneg(opt.wirelength_weight) || !is_finite_nonneg(opt.thermal_weight) ||
        !is_finite_nonneg(opt.spreading_weight) || !is_finite_nonneg(opt.limit_violation_weight) ||
        !is_finite_nonneg(opt.limit_approach_band_c)) {
        err = "thermal placement weights and bands must be finite and non-negative";
        return false;
    }
    if (opt.full_solve_every_k_steps < 1) {
        err = "full_solve_every_k_steps must be at least 1";
        return false;
    }
    if (opt.max_thermal_passes < 0 || opt.max_swap_candidates_per_part < 0) {
        err = "max_thermal_passes and max_swap_candidates_per_part must be non-negative";
        return false;
    }
    if (!is_finite_pos(opt.thermal_cell_size_um) || opt.max_cells_per_layer < 1 ||
        opt.max_pcg_iters < 1 || !is_finite_pos(opt.pcg_rtol)) {
        err = "thermal solver grid and PCG options must be finite and positive";
        return false;
    }
    if (opt.threads < 1) {
        err = "threads must be at least 1";
        return false;
    }
    if (!validate_forced_air_params(
            opt.air_speed_m_s,
            opt.air_angle_deg,
            opt.air_channel_height_m,
            ForcedAirConvectionMode::MixedWithNatural,
            err)) {
        return false;
    }
    return true;
}

bool validate_copper_model(const ThermalPlacementCopperModel& copper, std::string& err) {
    const int L = copper.stackup.num_layers();
    if (L < 1) {
        err = "copper model stackup must have at least one layer";
        return false;
    }
    for (int l = 0; l < L; ++l) {
        if (!is_finite_pos(copper.stackup.layer_thickness_um[static_cast<std::size_t>(l)])) {
            err = "stackup layer copper thicknesses must be finite and positive";
            return false;
        }
    }
    if (L > 1) {
        if (static_cast<int>(copper.stackup.dielectric_um.size()) != L - 1) {
            err = "stackup dielectric_um size must equal num_layers - 1";
            return false;
        }
        for (int l = 0; l < L - 1; ++l) {
            if (!is_finite_pos(copper.stackup.dielectric_um[static_cast<std::size_t>(l)])) {
                err = "stackup dielectric thicknesses must be finite and positive";
                return false;
            }
        }
    }
    if (!copper.layer_copper_fill_fraction.empty()) {
        if (static_cast<int>(copper.layer_copper_fill_fraction.size()) != L) {
            err = "layer_copper_fill_fraction size must match stackup layer count";
            return false;
        }
        for (int l = 0; l < L; ++l) {
            const double f = copper.layer_copper_fill_fraction[static_cast<std::size_t>(l)];
            if (!std::isfinite(f) || f < 0.0 || f > 1.0) {
                err = "layer_copper_fill_fraction entries must be finite and in [0, 1]";
                return false;
            }
        }
    }
    return true;
}

void mirror_pad_layers(CopperPad& pad, int layers) {
    if (pad.top_layer >= 0 && pad.bot_layer >= pad.top_layer) {
        const int top = layers - 1 - pad.bot_layer;
        pad.bot_layer = layers - 1 - pad.top_layer;
        pad.layer = pad.top_layer = top;
    } else {
        pad.layer = layers - 1 - pad.layer;
    }
}

void place_package_pads(const PlacerPart& part, const std::string& part_key,
                        const ThermalPlacementCopperModel& copper,
                        int layers, std::vector<CopperPad>& pads) {
    const Transform pose{part.pos_um, part.angle_deg, part.side == PlacerSide::Back};
    auto origin = copper.pad_poses.find(part_key);
    if (origin == copper.pad_poses.end() && !part.ref.empty()) {
        origin = copper.pad_poses.find(part.ref);
    }
    if (origin != copper.pad_poses.end()) {
        // Compose the new pose with the inverse of the actual routed pose.
        // An X reflection changes the sign of the preceding rotation.
        const Transform& old = origin->second;
        const bool flip = pose.mirror_x != old.mirror_x;
        Transform delta{{}, pose.rot_deg + (flip ? old.rot_deg : -old.rot_deg), flip};
        delta.offset = pose.offset - delta.apply(old.offset);
        for (auto& pad : pads) {
            if (pad.ref != part.ref) continue;
            pad.center_um = delta.apply(pad.center_um);
            pad.shape_um = delta.apply(pad.shape_um);
            if (flip) mirror_pad_layers(pad, layers);
        }
        return;
    }

    // Callers without a board pose can supply front-side shapes at each pin.
    // Consume each occurrence once, in footprint order.
    std::map<std::string, std::vector<std::size_t>> supplied;
    for (std::size_t k = pads.size(); k > 0; --k) {
        if (pads[k - 1].ref == part.ref) supplied[pads[k - 1].pin].push_back(k - 1);
    }
    for (const auto& pin : part.pins) {
        const Vec2 pos = placer_part_pin_world(part, pin);
        auto& matches = supplied[pin.name];
        if (!matches.empty()) {
            auto& pad = pads[matches.back()];
            matches.pop_back();
            Transform move = pose;
            move.offset = pos - Transform{{}, pose.rot_deg, pose.mirror_x}.apply(pad.center_um);
            pad.shape_um = move.apply(pad.shape_um);
            pad.center_um = pos;
            if (pose.mirror_x) mirror_pad_layers(pad, layers);
        } else if (pin.local_shape_um || pin.pad_radius_um > 0) {
            CopperPad pad;
            pad.ref = part.ref;
            pad.pin = pin.name;
            pad.net = pin.net_name;
            pad.layer = pin.layer >= 0 ? pin.layer : 0;
            pad.top_layer = pin.top_layer;
            pad.bot_layer = pin.bot_layer;
            pad.drill_um = pin.drill_um;
            pad.exposed = pin.exposed;
            pad.center_um = pos;
            pad.shape_um = pin.local_shape_um ? pose.apply(*pin.local_shape_um)
                                              : Shape::circle(pos, pin.pad_radius_um);
            if (part.side != pin.pad_side) mirror_pad_layers(pad, layers);
            pads.push_back(std::move(pad));
        }
    }
}

bool needs_heat_source(const ThermalPartSpec* spec) {
    return spec && (spec->power_specified || spec->power_w > 0 || spec->package.theta_jb_c_per_w);
}

bool validate_part_specs(const std::vector<ThermalPartSpec>& specs, std::string& err) {
    std::map<std::string, int> seen;
    for (const auto& s : specs) {
        if (s.ref.empty() && s.uuid.empty()) {
            err = "ThermalPartSpec ref must not be empty";
            return false;
        }
        const std::string key = !s.uuid.empty() ? ("uuid:" + s.uuid) : ("ref:" + s.ref);
        const std::string label = !s.ref.empty() ? s.ref : s.uuid;
        if (++seen[key] > 1) {
            err = "duplicate ThermalPartSpec entry for ref '" + label + "'";
            return false;
        }
        if (!is_finite_nonneg(s.power_w)) {
            err = "part '" + label + "' power_w must be finite and non-negative";
            return false;
        }
        if (!is_finite_nonneg(s.margin_c)) {
            err = "part '" + label + "' margin_c must be finite and non-negative";
            return false;
        }
        if (s.ambient_temp_c.has_value() && !std::isfinite(*s.ambient_temp_c)) {
            err = "part '" + label + "' ambient_temp_c must be finite";
            return false;
        }
        if (s.temp_limit_c.has_value() && !std::isfinite(*s.temp_limit_c)) {
            err = "part '" + label + "' temp_limit_c must be finite";
            return false;
        }
        if (s.package_area_mm2.has_value() && !is_finite_pos(*s.package_area_mm2)) {
            err = "part '" + label + "' package_area_mm2 must be finite and positive";
            return false;
        }
        if (!s.package.valid()) {
            err = "invalid package thermal data for " + label;
            return false;
        }
        if (s.theta_ja_c_per_w.has_value() && !is_finite_nonneg(*s.theta_ja_c_per_w)) {
            err = "part '" + label + "' theta_ja_c_per_w must be finite and non-negative";
            return false;
        }
    }
    return true;
}

bool validate_board_area(const PlacerBoard& board, Box& out_domain, std::string& err) {
    if (!board.has_valid_outline() || polygon_abs_area(board.outline_um) <= kCoordEps) {
        err = "board outline must be a valid polygon with positive area";
        return false;
    }
    out_domain = board.outline_bbox();
    if (out_domain.empty() || !is_finite_pos(out_domain.x1 - out_domain.x0) ||
        !is_finite_pos(out_domain.y1 - out_domain.y0)) {
        err = "board outline bounding box must have positive width and height";
        return false;
    }
    return true;
}

// Canonical ascending (ref, key) mapping: canon_to_orig[canon_i] = index in board.parts.
std::vector<std::size_t> build_canonical_part_order(const PlacerBoard& board,
                                                    const PlacerIdentityTable& ids) {
    std::vector<std::size_t> order(board.parts.size());
    std::iota(order.begin(), order.end(), std::size_t{0});
    std::sort(order.begin(), order.end(), [&](std::size_t a, std::size_t b) {
        if (board.parts[a].ref != board.parts[b].ref) {
            return board.parts[a].ref < board.parts[b].ref;
        }
        if (ids.parts[a].key != ids.parts[b].key) {
            return ids.parts[a].key < ids.parts[b].key;
        }
        return a < b;
    });
    return order;
}

std::vector<std::size_t> build_canonical_part_order(const PlacerBoard& board) {
    const PlacerIdentityTable ids = resolve_placer_identities(board);
    return build_canonical_part_order(board, ids);
}

std::vector<const ThermalPartSpec*> match_specs_canonical(
    const PlacerBoard& board,
    const PlacerIdentityTable& ids,
    const std::vector<std::size_t>& canon_to_orig,
    const std::vector<ThermalPartSpec>& specs) {
    std::vector<std::size_t> orig_to_canon(board.parts.size(), 0);
    for (std::size_t ci = 0; ci < canon_to_orig.size(); ++ci) {
        orig_to_canon[canon_to_orig[ci]] = ci;
    }
    std::vector<const ThermalPartSpec*> matched(canon_to_orig.size(), nullptr);
    for (const auto& s : specs) {
        PartMatch m;
        if (!s.uuid.empty()) {
            m = resolve_part_selector(ids, s.uuid);
        } else {
            m = resolve_part_selector(ids, s.ref);
        }
        if (m.kind == PartMatchKind::Unique) {
            matched[orig_to_canon[m.index]] = &s;
        }
    }
    return matched;
}

std::vector<const ThermalPartSpec*> match_specs_canonical(
    const PlacerBoard& board,
    const std::vector<std::size_t>& canon_to_orig,
    const std::vector<ThermalPartSpec>& specs) {
    const PlacerIdentityTable ids = resolve_placer_identities(board);
    return match_specs_canonical(board, ids, canon_to_orig, specs);
}

Box part_thermal_footprint(const PlacerPart& part, const ThermalPartSpec* spec, const Box& domain) {
    Box b = placer_part_courtyard_world(part);
    const double bw = b.x1 - b.x0;
    const double bh = b.y1 - b.y0;
    if (spec != nullptr && spec->package_area_mm2.has_value()) {
        const double area_um2 = (*spec->package_area_mm2) * 1e6;
        const double aspect = (bw > kCoordEps && bh > kCoordEps) ? (bw / bh) : 1.0;
        const double w = std::sqrt(area_um2 * aspect);
        const double h = area_um2 / std::max(w, kCoordEps);
        b = {part.pos_um.x - 0.5 * w, part.pos_um.y - 0.5 * h,
             part.pos_um.x + 0.5 * w, part.pos_um.y + 0.5 * h};
    }
    // Clamp inside board domain while maintaining a valid positive-area box.
    const double cx0 = std::clamp(b.x0, domain.x0, domain.x1);
    const double cx1 = std::clamp(b.x1, domain.x0, domain.x1);
    const double cy0 = std::clamp(b.y0, domain.y0, domain.y1);
    const double cy1 = std::clamp(b.y1, domain.y0, domain.y1);
    Box clamped{std::min(cx0, cx1), std::min(cy0, cy1), std::max(cx0, cx1), std::max(cy0, cy1)};
    if (clamped.x1 - clamped.x0 < 1.0) {
        const double mx = std::clamp(part.pos_um.x, domain.x0, domain.x1);
        clamped.x0 = std::max(domain.x0, mx - 0.5);
        clamped.x1 = std::min(domain.x1, mx + 0.5);
    }
    if (clamped.y1 - clamped.y0 < 1.0) {
        const double my = std::clamp(part.pos_um.y, domain.y0, domain.y1);
        clamped.y0 = std::max(domain.y0, my - 0.5);
        clamped.y1 = std::min(domain.y1, my + 0.5);
    }
    return clamped;
}

// Deterministic 3x3 midpoint quadrature inside a part's footprint box.
std::array<Vec2, 9> footprint_quadrature_3x3(const Box& b) {
    constexpr std::array<double, 3> kFrac{1.0 / 6.0, 0.5, 5.0 / 6.0};
    const double w = b.x1 - b.x0;
    const double h = b.y1 - b.y0;
    std::array<Vec2, 9> pts{};
    int idx = 0;
    for (int iy = 0; iy < 3; ++iy) {
        const double y = b.y0 + kFrac[static_cast<std::size_t>(iy)] * h;
        for (int ix = 0; ix < 3; ++ix) {
            const double x = b.x0 + kFrac[static_cast<std::size_t>(ix)] * w;
            pts[static_cast<std::size_t>(idx++)] = Vec2{x, y};
        }
    }
    return pts;
}

ThermalDcOptions make_dc_options(const ThermalPlacementOptions& opt) {
    ThermalDcOptions dc_opt;
    dc_opt.cell_size_um = opt.thermal_cell_size_um;
    dc_opt.max_cells_per_layer = opt.max_cells_per_layer;
    dc_opt.auto_coarsen = opt.auto_coarsen;
    dc_opt.max_pcg_iters = opt.max_pcg_iters;
    dc_opt.pcg_rtol = opt.pcg_rtol;
    dc_opt.pcg_atol = 1e-13;
    dc_opt.compute_bottlenecks = false;
    if (opt.max_dielectric_sublayers >= 0) {
        dc_opt.max_dielectric_sublayers = opt.max_dielectric_sublayers;
        dc_opt.dielectric_sublayer_threshold_um = opt.dielectric_sublayer_threshold_um;
    }
    return dc_opt;
}

struct PreparedThermalDcModel {
    ThermalDcBoard board;
    std::vector<double> layer_fill_used;
    std::vector<bool> layer_used_explicit;
    double decay_length_um = 25000.0;
};

PreparedThermalDcModel build_thermal_dc_model(
    const Box& domain,
    const ThermalPlacementCopperModel& copper,
    const ThermalPlacementOptions& opt,
    std::vector<CopperPad> pads) {
    PreparedThermalDcModel prep;
    ThermalDcBoard& dc = prep.board;
    dc.domain_um = domain;
    dc.stackup = copper.stackup;
    dc.materials.film_coeff_w_m2k =
        opt.air_speed_m_s > 0.0
            ? forced_air_placement_film_w_m2k(
                  domain, opt.air_speed_m_s, opt.air_angle_deg, opt.film_coeff_w_m2k)
            : opt.film_coeff_w_m2k;
    dc.materials.ambient_c = opt.ambient_temp_c;
    dc.pours = copper.pours;
    dc.tracks = copper.tracks;
    dc.pads = std::move(pads);
    dc.vias = copper.vias;
    dc.fixed_temps = copper.fixed_temps;

    const int L = dc.stackup.num_layers();
    prep.layer_used_explicit.assign(static_cast<std::size_t>(L), false);
    prep.layer_fill_used.assign(static_cast<std::size_t>(L), 0.5);

    for (const auto& p : copper.pours) {
        if (p.layer >= 0 && p.layer < L && p.outline_um.size() >= 3) {
            prep.layer_used_explicit[static_cast<std::size_t>(p.layer)] = true;
        }
    }
    for (const auto& t : copper.tracks) {
        if (t.layer >= 0 && t.layer < L) {
            prep.layer_used_explicit[static_cast<std::size_t>(t.layer)] = true;
        }
    }
    for (const auto& pad : dc.pads) {
        if (pad.top_layer >= 0 && pad.bot_layer >= pad.top_layer) {
            const int lo = std::clamp(pad.top_layer, 0, L - 1);
            const int hi = std::clamp(pad.bot_layer, 0, L - 1);
            for (int l = lo; l <= hi; ++l) {
                prep.layer_used_explicit[static_cast<std::size_t>(l)] = true;
            }
        } else if (pad.layer >= 0 && pad.layer < L) {
            prep.layer_used_explicit[static_cast<std::size_t>(pad.layer)] = true;
        }
    }

    const double k_cu = dc.materials.copper_k_w_mk;
    const double k_fr4_xy = dc.materials.fr4_k_inplane_w_mk;
    const double dom_area = std::max(1.0, (domain.x1 - domain.x0) * (domain.y1 - domain.y0));

    double total_k_sheet = 0.0;
    for (int l = 0; l < L; ++l) {
        const std::size_t ul = static_cast<std::size_t>(l);
        const double orig_t_um = copper.stackup.layer_thickness_um[ul];
        double est_fill = 0.5;
        if (!prep.layer_used_explicit[ul]) {
            const double f = copper.layer_copper_fill_fraction.empty()
                                 ? 0.5
                                 : copper.layer_copper_fill_fraction[ul];
            est_fill = f;
            prep.layer_fill_used[ul] = f;
            if (f > 0.0) {
                CopperPour full_pour;
                full_pour.net = "ASSUMED_FILL_L" + std::to_string(l);
                full_pour.layer = l;
                full_pour.outline_um = {
                    {domain.x0, domain.y0},
                    {domain.x1, domain.y0},
                    {domain.x1, domain.y1},
                    {domain.x0, domain.y1},
                };
                full_pour.id = full_pour.net;
                dc.pours.push_back(std::move(full_pour));
                if (f < 1.0) {
                    // Exact effective copper thickness matching item 45's in-plane conductance
                    // (f * k_cu + (1 - f) * k_fr4_xy) * t_cu when rasterized fill == 1.0.
                    const double scale = (f * k_cu + (1.0 - f) * k_fr4_xy) / k_cu;
                    dc.stackup.layer_thickness_um[ul] = orig_t_um * scale;
                }
            }
        } else {
            // Estimate area fraction from explicit pours on layer l for healing length scaling.
            double pour_area = 0.0;
            for (const auto& p : copper.pours) {
                if (p.layer == l && p.outline_um.size() >= 3) {
                    pour_area += polygon_abs_area(p.outline_um);
                }
            }
            est_fill = std::clamp(pour_area / dom_area, 0.1, 1.0);
            prep.layer_fill_used[ul] = est_fill;
        }
        double t_fr4_m = 0.0;
        if (L == 1) {
            t_fr4_m = std::max(0.0, copper.stackup.single_layer_substrate_um) * kUmToM;
        } else {
            if (l > 0) t_fr4_m += 0.5 * copper.stackup.dielectric_um[ul - 1] * kUmToM;
            if (l + 1 < L) t_fr4_m += 0.5 * copper.stackup.dielectric_um[ul] * kUmToM;
        }
        total_k_sheet +=
            (est_fill * k_cu + (1.0 - est_fill) * k_fr4_xy) * (orig_t_um * kUmToM) +
            k_fr4_xy * t_fr4_m;
    }

    const double h_total = std::max(1e-6, 2.0 * opt.film_coeff_w_m2k);
    const double l_th_m = std::sqrt(std::max(1e-9, total_k_sheet) / h_total);
    prep.decay_length_um = std::clamp(l_th_m * 1e6, 5000.0, 500000.0);
    return prep;
}

int side_to_layer(PlacerSide side, int num_layers) {
    if (num_layers <= 1 || side == PlacerSide::Front) return 0;
    return num_layers - 1;
}

double sample_part_full_rise_c(
    const ThermalSolveResult& full_res,
    int layer,
    const Box& footprint,
    double ambient_c) {
    const auto pts = footprint_quadrature_3x3(footprint);
    double sum_t = 0.0;
    for (int k = 0; k < 9; ++k) {
        sum_t += full_res.sample_temp_c(layer, pts[static_cast<std::size_t>(k)]);
    }
    const double avg_t = sum_t * (1.0 / 9.0);
    return std::max(0.0, avg_t - ambient_c);
}

// Compute single-part thermal penalty contribution (smooth barrier + spreading).
double part_thermal_penalty(
    double power_w,
    double neighbor_rise_c,
    double predicted_rise_c,
    double predicted_temp_c,
    const std::optional<double>& limit_c,
    double margin_c,
    const ThermalPlacementOptions& opt) {
    double p = 0.0;
    if (power_w > 0.0 && opt.spreading_weight > 0.0) {
        // Weight mutual neighbor heating 4x stronger than self-heating so hot sources strongly
        // repel each other and avoid adiabatic corners without letting an unlimited heat source's
        // self-rise override a temperature-limited part's derating margin.
        const double eff_self = std::max(0.0, predicted_rise_c - neighbor_rise_c);
        p += opt.spreading_weight * power_w * (0.25 * eff_self + neighbor_rise_c);
    }
    if (limit_c.has_value() && opt.limit_violation_weight > 0.0) {
        const double eff_limit = (*limit_c) - margin_c;
        const double margin_excess = std::max(0.0, predicted_temp_c - eff_limit);
        const double hard_excess = std::max(0.0, predicted_temp_c - (*limit_c));
        if (margin_excess > 0.0) {
            p += opt.limit_violation_weight *
                 (2.0 * margin_excess + 0.5 * margin_excess * margin_excess +
                  2.0 * hard_excess * hard_excess);
        }
        if (opt.limit_approach_band_c > kEps) {
            const double band_start = eff_limit - opt.limit_approach_band_c;
            if (predicted_temp_c > band_start) {
                const double u = std::clamp(
                    (predicted_temp_c - band_start) / opt.limit_approach_band_c, 0.0, 1.0);
                p += 0.5 * opt.limit_violation_weight * opt.limit_approach_band_c * u * u;
            }
        }
    }
    return p;
}

std::uint64_t compute_state_hash(
    const PlacerBoard& board,
    const std::vector<std::size_t>& canon_to_orig,
    const std::vector<ThermalPartEval>& evals,
    double hpwl_um) {
    DetHasher hasher;
    hasher.feed_double(hpwl_um);
    hasher.feed_u64(static_cast<std::uint64_t>(canon_to_orig.size()));
    for (std::size_t ci = 0; ci < canon_to_orig.size(); ++ci) {
        const auto& part = board.parts[canon_to_orig[ci]];
        hasher.feed_string(part.ref);
        hasher.feed_double(part.pos_um.x);
        hasher.feed_double(part.pos_um.y);
        hasher.feed_double(part.angle_deg);
        hasher.feed_u8(part.side == PlacerSide::Front ? 0u : 1u);
        if (ci < evals.size()) {
            hasher.feed_double(evals[ci].kernel_rise_c);
            hasher.feed_double(evals[ci].predicted_rise_c);
            hasher.feed_double(evals[ci].full_solver_rise_c);
        }
    }
    return hasher.finish();
}

// Fast O(N) rejection for candidate courtyard placement before calling full verify_placement_legality().
bool quick_courtyard_screen(
    const PlacerBoard& board,
    std::size_t moved_idx,
    const Box& outline_bb,
    const PlacerOptions& options) {
    const double outline_margin_um = options.outline_margin_um;
    const auto& p = board.parts[moved_idx];
    const Box cb = placer_part_courtyard_world(p);
    if (!p.allow_body_overhang) {
        if (cb.x0 < outline_bb.x0 + outline_margin_um - kCoordEps ||
            cb.x1 > outline_bb.x1 - outline_margin_um + kCoordEps ||
            cb.y0 < outline_bb.y0 + outline_margin_um - kCoordEps ||
            cb.y1 > outline_bb.y1 - outline_margin_um + kCoordEps) {
            return false;
        }
    }
    const bool p_th = std::any_of(p.pins.begin(), p.pins.end(),
                                  [](const PlacerPin& pin) { return pin.through_hole; });
    for (std::size_t j = 0; j < board.parts.size(); ++j) {
        if (j == moved_idx) continue;
        const auto& q = board.parts[j];
        const bool q_th = std::any_of(q.pins.begin(), q.pins.end(),
                                      [](const PlacerPin& pin) { return pin.through_hole; });
        if (!p_th && !q_th && p.side != q.side) continue;
        const Box qb = placer_part_courtyard_world(q);
        const double courtyard_margin_um = placer_pair_gap_um(board, p, q, options);
        const double dx = std::max(0.0, std::max(cb.x0 - qb.x1, qb.x0 - cb.x1));
        const double dy = std::max(0.0, std::max(cb.y0 - qb.y1, qb.y0 - cb.y1));
        if (dx * dx + dy * dy < std::max(0.0, courtyard_margin_um - kCoordEps) *
                                    std::max(0.0, courtyard_margin_um - kCoordEps)) {
            return false;
        }
        const double ox = std::min(cb.x1, qb.x1) - std::max(cb.x0, qb.x0);
        const double oy = std::min(cb.y1, qb.y1) - std::max(cb.y0, qb.y0);
        if (ox > kCoordEps && oy > kCoordEps) {
            return false;
        }
    }
    return true;
}

double snap_to_grid(double v, double origin, double grid_um) {
    if (!(grid_um > kCoordEps)) return v;
    return origin + std::round((v - origin) / grid_um) * grid_um;
}

std::vector<int> allowed_angles_for(const PlacerPart& part) {
    if (!part.allowed_rotations_deg.empty()) {
        std::vector<int> out = part.allowed_rotations_deg;
        std::sort(out.begin(), out.end());
        out.erase(std::unique(out.begin(), out.end()), out.end());
        return out;
    }
    return {0, 90, 180, 270};
}

}  // namespace

// ---------------------------------------------------------------------------
// ThermalPlacementKernel::sample_rise_c_per_w
// ---------------------------------------------------------------------------

double ThermalPlacementKernel::sample_rise_c_per_w(
    PlacerSide source_side,
    PlacerSide observer_side,
    Vec2 delta_um) const {
    if (!ok || nx <= 0 || ny <= 0 || !(dx_um > 0.0) || !(dy_um > 0.0)) {
        return 0.0;
    }
    const std::vector<double>* grid = nullptr;
    if (source_side == PlacerSide::Front) {
        grid = (observer_side == PlacerSide::Front) ? &front_to_front : &front_to_back;
    } else {
        grid = (observer_side == PlacerSide::Front) ? &back_to_front : &back_to_back;
    }
    if (grid->size() != static_cast<std::size_t>(nx) * static_cast<std::size_t>(ny)) {
        return 0.0;
    }

    const double fx = static_cast<double>(center_ix) + delta_um.x / dx_um;
    const double fy = static_cast<double>(center_iy) + delta_um.y / dy_um;
    const double max_x = static_cast<double>(nx - 1);
    const double max_y = static_cast<double>(ny - 1);
    const double cx = std::clamp(fx, 0.0, max_x);
    const double cy = std::clamp(fy, 0.0, max_y);

    const int ix0 = static_cast<int>(std::floor(cx));
    const int iy0 = static_cast<int>(std::floor(cy));
    const int ix1 = std::min(ix0 + 1, nx - 1);
    const int iy1 = std::min(iy0 + 1, ny - 1);
    const double tx = cx - static_cast<double>(ix0);
    const double ty = cy - static_cast<double>(iy0);

    auto at = [&](int ix, int iy) -> double {
        return (*grid)[static_cast<std::size_t>(iy) * static_cast<std::size_t>(nx) +
                       static_cast<std::size_t>(ix)];
    };

    const double v00 = at(ix0, iy0);
    const double v10 = at(ix1, iy0);
    const double v01 = at(ix0, iy1);
    const double v11 = at(ix1, iy1);
    const double v0 = v00 + tx * (v10 - v00);
    const double v1 = v01 + tx * (v11 - v01);
    double val = v0 + ty * (v1 - v0);

    // Smooth healing-length exponential tail when displacement exceeds the center-sampled domain.
    const double ex = (fx - cx) * dx_um;
    const double ey = (fy - cy) * dy_um;
    if (std::abs(ex) > kEps || std::abs(ey) > kEps) {
        const double excess_r = norm(Vec2{ex, ey});
        val *= std::exp(-excess_r / std::max(1.0, decay_length_um));
    }
    return std::max(0.0, val);
}

double ThermalPlacementKernel::sample_local_k_norm(Vec2 pos_um) const {
    if (!has_uneven_copper || cond_nx <= 0 || cond_ny <= 0 ||
        local_k_norm.size() != static_cast<std::size_t>(cond_nx) * static_cast<std::size_t>(cond_ny)) {
        return 1.0;
    }
    const double lx = std::max(1.0, domain_um.x1 - domain_um.x0);
    const double ly = std::max(1.0, domain_um.y1 - domain_um.y0);
    const double c_dx = lx / static_cast<double>(cond_nx);
    const double c_dy = ly / static_cast<double>(cond_ny);
    const double fx = std::clamp((pos_um.x - domain_um.x0) / c_dx - 0.5, 0.0,
                                 static_cast<double>(cond_nx - 1));
    const double fy = std::clamp((pos_um.y - domain_um.y0) / c_dy - 0.5, 0.0,
                                 static_cast<double>(cond_ny - 1));
    const int ix0 = static_cast<int>(std::floor(fx));
    const int iy0 = static_cast<int>(std::floor(fy));
    const int ix1 = std::min(ix0 + 1, cond_nx - 1);
    const int iy1 = std::min(iy0 + 1, cond_ny - 1);
    const double tx = fx - static_cast<double>(ix0);
    const double ty = fy - static_cast<double>(iy0);
    auto at = [&](int ix, int iy) -> double {
        return local_k_norm[static_cast<std::size_t>(iy) * static_cast<std::size_t>(cond_nx) +
                            static_cast<std::size_t>(ix)];
    };
    const double v0 = at(ix0, iy0) + tx * (at(ix1, iy0) - at(ix0, iy0));
    const double v1 = at(ix0, iy1) + tx * (at(ix1, iy1) - at(ix0, iy1));
    return std::clamp(v0 + ty * (v1 - v0), 0.25, 4.0);
}

// ---------------------------------------------------------------------------
// build_thermal_placement_kernel
// ---------------------------------------------------------------------------

// Use one cell near the center of each occupied tile. The locations depend
// only on the geometry. The part positions and powers do not select samples.
static bool build_green_samples(ThermalPlacementKernel& kernel, const ThermalDcBoard& dc,
                                const ThermalDcOptions& opt) {
    kernel.zero_load = solve_thermal_steady(dc, opt);
    if (!kernel.zero_load.ok) {
        kernel.error = kernel.zero_load.error;
        return false;
    }
    const auto& base = kernel.zero_load;
    const auto& g = base.assumptions;
    const auto plane = static_cast<std::size_t>(g.nx) * g.ny;
    std::vector<double> load(base.cell_temp_c.size());
    constexpr int tiles = 4;
    for (int ty = 0; ty < tiles; ++ty) {
        for (int tx = 0; tx < tiles; ++tx) {
            const int x0 = g.nx * tx / tiles, x1 = g.nx * (tx + 1) / tiles;
            const int y0 = g.ny * ty / tiles, y1 = g.ny * (ty + 1) / tiles;
            double best = std::numeric_limits<double>::infinity();
            std::size_t cell = plane;
            Vec2 pos{};
            for (int y = y0; y < y1; ++y) {
                for (int x = x0; x < x1; ++x) {
                    const auto i = static_cast<std::size_t>(y) * g.nx + x;
                    if (!base.in_board[i]) continue;
                    const double dx = x + 0.5 - 0.5 * (x0 + x1);
                    const double dy = y + 0.5 - 0.5 * (y0 + y1);
                    const double d2 = dx * dx + dy * dy;
                    if (d2 >= best) continue;
                    best = d2;
                    cell = i;
                    pos = {g.domain_um.x0 + (x + 0.5) * g.dx_um,
                           g.domain_um.y0 + (y + 0.5) * g.dy_um};
                }
            }
            if (cell == plane) continue;
            for (int layer = 0; layer < g.num_layers; layer += std::max(1, g.num_layers - 1)) {
                const auto i = static_cast<std::size_t>(layer) * plane + cell;
                load[i] = 1.0;
                auto unit = solve_thermal_steady(dc, opt, &load);
                load[i] = 0.0;
                if (!unit.ok) {
                    kernel.error = unit.error;
                    return false;
                }
                kernel.green_samples.push_back({pos, layer, std::move(unit)});
            }
        }
    }
    return true;
}

// Interpolate the boundary contribution only. Keep the local free-field response
// at the actual source. Subtract the zero-load field once per unit impulse.
static double green_correction(const ThermalPlacementKernel& kernel, PlacerSide source_side,
                               PlacerSide observer_side, Vec2 source, Vec2 observer, double base) {
    const int layer = side_to_layer(source_side, kernel.num_layers);
    const int target = side_to_layer(observer_side, kernel.num_layers);
    double sum = 0, weights = 0;
    for (const auto& sample : kernel.green_samples) {
        if (sample.layer != layer) continue;
        const Vec2 d = source - sample.source_um;
        const double w = 1.0 / std::max(1.0, dot(d, d));
        const double unit = sample.response.sample_temp_c(target, observer);
        const double direct = kernel.sample_rise_c_per_w(source_side, observer_side,
                                                       observer - sample.source_um);
        sum += w * (unit - base - direct);
        weights += w;
    }
    return sum / weights;
}

ThermalPlacementKernel build_thermal_placement_kernel(
    const PlacerBoard& board,
    const ThermalPlacementCopperModel& copper,
    const ThermalPlacementOptions& options) {
    ThermalPlacementKernel kern;
    kern.simulated = true;
    kern.disclaimer = kThermalDcDisclaimer;
    kern.film_coeff_w_m2k = options.film_coeff_w_m2k;
    kern.ambient_temp_c = options.ambient_temp_c;

    Box domain;
    if (!validate_board_area(board, domain, kern.error) ||
        !validate_copper_model(copper, kern.error) ||
        !validate_thermal_options(options, kern.error)) {
        kern.ok = false;
        return kern;
    }

    PreparedThermalDcModel prep = build_thermal_dc_model(domain, copper, options, copper.pads);
    if (options.empirical_green) {
        prep.board.thermal_outline_um = board.outline_um;
        prep.board.thermal_cutouts_um = board.cutouts_um;
    }
    const ThermalDcOptions dc_opt = make_dc_options(options);

    // Build an open-field uniform equivalent-copper reference board padded by >= 3 thermal
    // healing lengths with an ambient Dirichlet outer rim so the unit-heat (1 W) impulse
    // response K_free(dx, dy) decays cleanly to zero with no spurious outer-box reflection.
    // Summing Neumann mirror images across the board rectangle [x0, x1] x [y0, y1] then
    // reproduces finite-board adiabatic edge/corner reflections and global energy balance.
    const double lx = domain.x1 - domain.x0;
    const double ly = domain.y1 - domain.y0;
    const double max_dim = std::max(lx, ly);
    const double pad = std::clamp(3.5 * prep.decay_length_um, 1.5 * max_dim, 5.0 * max_dim);
    const Box pad_domain{domain.x0 - pad, domain.y0 - pad,
                         domain.x1 + pad, domain.y1 + pad};
    const double plx = pad_domain.x1 - pad_domain.x0;
    const double ply = pad_domain.y1 - pad_domain.y0;

    ThermalDcOptions kern_dc_opt = dc_opt;
    kern_dc_opt.auto_coarsen = true;
    kern_dc_opt.max_cells_per_layer = std::max(dc_opt.max_cells_per_layer, 8000);
    double cs = kern_dc_opt.cell_size_um;
    int nx = std::max(1, static_cast<int>(std::llround(plx / cs)));
    int ny = std::max(1, static_cast<int>(std::llround(ply / cs)));
    if (static_cast<std::int64_t>(nx) * static_cast<std::int64_t>(ny) >
            kern_dc_opt.max_cells_per_layer) {
        const double scale = std::sqrt(
            (static_cast<double>(nx) * static_cast<double>(ny)) /
            static_cast<double>(kern_dc_opt.max_cells_per_layer));
        cs *= scale * 1.01;
        nx = std::max(1, static_cast<int>(std::floor(plx / cs)));
        ny = std::max(1, static_cast<int>(std::floor(ply / cs)));
        while (static_cast<std::int64_t>(nx) * static_cast<std::int64_t>(ny) >
               kern_dc_opt.max_cells_per_layer) {
            if (nx >= ny && nx > 1) {
                --nx;
            } else if (ny > 1) {
                --ny;
            } else {
                break;
            }
        }
    }
    const double dx_um = plx / static_cast<double>(nx);
    const double dy_um = ply / static_cast<double>(ny);
    const int center_ix = nx / 2;
    const int center_iy = ny / 2;
    const Box unit_cell{
        pad_domain.x0 + static_cast<double>(center_ix) * dx_um,
        pad_domain.y0 + static_cast<double>(center_iy) * dy_um,
        pad_domain.x0 + static_cast<double>(center_ix + 1) * dx_um,
        pad_domain.y0 + static_cast<double>(center_iy + 1) * dy_um,
    };

    // Build uniform equivalent-copper reference board over pad_domain using the board's
    // exact stackup and each layer's effective fill fraction (from explicit pours or stated fill).
    ThermalPlacementCopperModel ref_copper;
    ref_copper.stackup = copper.stackup;
    ref_copper.layer_copper_fill_fraction = prep.layer_fill_used;
    // Ambient Dirichlet rim around the far boundary of pad_domain prevents artificial bounce-back.
    if (nx >= 5 && ny >= 5) {
        const double rim_x = 1.01 * dx_um;
        const double rim_y = 1.01 * dy_um;
        ref_copper.fixed_temps.push_back(FixedTempBoundary{
            -1, {pad_domain.x0, pad_domain.y0, pad_domain.x0 + rim_x, pad_domain.y1},
            options.ambient_temp_c});
        ref_copper.fixed_temps.push_back(FixedTempBoundary{
            -1, {pad_domain.x1 - rim_x, pad_domain.y0, pad_domain.x1, pad_domain.y1},
            options.ambient_temp_c});
        ref_copper.fixed_temps.push_back(FixedTempBoundary{
            -1, {pad_domain.x0, pad_domain.y0, pad_domain.x1, pad_domain.y0 + rim_y},
            options.ambient_temp_c});
        ref_copper.fixed_temps.push_back(FixedTempBoundary{
            -1, {pad_domain.x0, pad_domain.y1 - rim_y, pad_domain.x1, pad_domain.y1},
            options.ambient_temp_c});
    }
    PreparedThermalDcModel kern_prep = build_thermal_dc_model(pad_domain, ref_copper, options, ref_copper.pads);

    const int L = kern_prep.board.stackup.num_layers();
    const int bot_layer = L - 1;

    // Front (layer 0) 1 W unit impulse solve.
    ThermalDcBoard front_board = kern_prep.board;
    front_board.heat_sources.push_back(PartHeatSource{"__UNIT_FRONT__", 0, unit_cell, 1.0});
    const ThermalSolveResult front_res = solve_thermal_steady(front_board, kern_dc_opt);
    if (!front_res.ok) {
        kern.ok = false;
        kern.error = "front unit-heat kernel solve failed: " + front_res.error;
        return kern;
    }

    const int rnx = front_res.assumptions.nx;
    const int rny = front_res.assumptions.ny;
    const std::size_t n2d = static_cast<std::size_t>(rnx) * static_cast<std::size_t>(rny);

    // Store the board's actual placement domain in kern.domain_um (for Neumann image bounds).
    kern.domain_um = domain;
    kern.nx = rnx;
    kern.ny = rny;
    kern.num_layers = L;
    kern.dx_um = front_res.assumptions.dx_um;
    kern.dy_um = front_res.assumptions.dy_um;
    kern.center_ix = std::clamp(center_ix, 0, rnx - 1);
    kern.center_iy = std::clamp(center_iy, 0, rny - 1);
    kern.center_um = {
        pad_domain.x0 + (static_cast<double>(kern.center_ix) + 0.5) * kern.dx_um,
        pad_domain.y0 + (static_cast<double>(kern.center_iy) + 0.5) * kern.dy_um,
    };
    kern.decay_length_um = prep.decay_length_um;
    const double area_m2 = std::max(1e-12, (lx * kUmToM) * (ly * kUmToM));
    kern.board_avg_rise_c_per_w = 1.0 / (2.0 * options.film_coeff_w_m2k * area_m2);
    kern.layer_fill_used = std::move(prep.layer_fill_used);
    kern.layer_used_explicit_copper = std::move(prep.layer_used_explicit);

    // Build normalized local lateral sheet conductance map when explicit copper pours exist.
    bool any_explicit = false;
    for (bool ex : kern.layer_used_explicit_copper) {
        if (ex) {
            any_explicit = true;
            break;
        }
    }
    if (any_explicit && !copper.pours.empty()) {
        const int cnx = std::clamp(static_cast<int>(std::llround(lx / std::max(1000.0, options.thermal_cell_size_um))), 4, 60);
        const int cny = std::clamp(static_cast<int>(std::llround(ly / std::max(1000.0, options.thermal_cell_size_um))), 4, 60);
        const double c_dx = lx / static_cast<double>(cnx);
        const double c_dy = ly / static_cast<double>(cny);
        const double k_cu = prep.board.materials.copper_k_w_mk;
        const double k_fr4_xy = prep.board.materials.fr4_k_inplane_w_mk;
        std::vector<double> k_map(static_cast<std::size_t>(cnx) * static_cast<std::size_t>(cny), 0.0);
        double k_sum = 0.0;
        double k_min = std::numeric_limits<double>::infinity();
        double k_max = 0.0;

        for (int iy = 0; iy < cny; ++iy) {
            const double py = domain.y0 + (static_cast<double>(iy) + 0.5) * c_dy;
            for (int ix = 0; ix < cnx; ++ix) {
                const double px = domain.x0 + (static_cast<double>(ix) + 0.5) * c_dx;
                const Vec2 pt{px, py};
                double k_cell = 0.0;
                for (int l = 0; l < L; ++l) {
                    const std::size_t ul = static_cast<std::size_t>(l);
                    const double t_cu_m = copper.stackup.layer_thickness_um[ul] * kUmToM;
                    double f = kern.layer_fill_used[ul];
                    if (kern.layer_used_explicit_copper[ul]) {
                        bool covered = false;
                        for (const auto& pour : copper.pours) {
                            if (pour.layer != l || pour.outline_um.size() < 3) continue;
                            if (point_in_polygon(pt, pour.outline_um) ||
                                dist_point_polyline_closed(pt, pour.outline_um) <= kZeroGap) {
                                bool in_hole = false;
                                for (const auto& hole : pour.holes_um) {
                                    if (hole.size() >= 3 && point_in_polygon(pt, hole)) {
                                        in_hole = true;
                                        break;
                                    }
                                }
                                if (!in_hole) {
                                    covered = true;
                                    break;
                                }
                            }
                        }
                        f = covered ? 1.0 : 0.0;
                    }
                    double t_fr4_m = 0.0;
                    if (L == 1) {
                        t_fr4_m = std::max(0.0, copper.stackup.single_layer_substrate_um) * kUmToM;
                    } else {
                        if (l > 0) t_fr4_m += 0.5 * copper.stackup.dielectric_um[ul - 1] * kUmToM;
                        if (l + 1 < L) t_fr4_m += 0.5 * copper.stackup.dielectric_um[ul] * kUmToM;
                    }
                    k_cell += (f * k_cu + (1.0 - f) * k_fr4_xy) * t_cu_m + k_fr4_xy * t_fr4_m;
                }
                const std::size_t cidx =
                    static_cast<std::size_t>(iy) * static_cast<std::size_t>(cnx) +
                    static_cast<std::size_t>(ix);
                k_map[cidx] = k_cell;
                k_sum += k_cell;
                k_min = std::min(k_min, k_cell);
                k_max = std::max(k_max, k_cell);
            }
        }
        const double k_avg = k_sum / static_cast<double>(k_map.size());
        if (k_avg > 0.0 && (k_max - k_min) > 0.05 * k_avg) {
            kern.cond_nx = cnx;
            kern.cond_ny = cny;
            kern.has_uneven_copper = true;
            kern.local_k_norm.resize(k_map.size(), 1.0);
            for (std::size_t k = 0; k < k_map.size(); ++k) {
                kern.local_k_norm[k] = k_map[k] / k_avg;
            }
        }
    }

    kern.front_to_front.resize(n2d, 0.0);
    kern.front_to_back.resize(n2d, 0.0);
    for (int iy = 0; iy < rny; ++iy) {
        for (int ix = 0; ix < rnx; ++ix) {
            const std::size_t idx =
                static_cast<std::size_t>(iy) * static_cast<std::size_t>(rnx) +
                static_cast<std::size_t>(ix);
            kern.front_to_front[idx] =
                std::max(0.0, front_res.temp_at(0, ix, iy) - options.ambient_temp_c);
            kern.front_to_back[idx] =
                std::max(0.0, front_res.temp_at(bot_layer, ix, iy) - options.ambient_temp_c);
        }
    }

    if (L > 1) {
        ThermalDcBoard back_board = kern_prep.board;
        back_board.heat_sources.push_back(
            PartHeatSource{"__UNIT_BACK__", bot_layer, unit_cell, 1.0});
        const ThermalSolveResult back_res = solve_thermal_steady(back_board, kern_dc_opt);
        if (!back_res.ok) {
            kern.ok = false;
            kern.error = "back unit-heat kernel solve failed: " + back_res.error;
            return kern;
        }
        kern.back_to_front.resize(n2d, 0.0);
        kern.back_to_back.resize(n2d, 0.0);
        for (int iy = 0; iy < rny; ++iy) {
            for (int ix = 0; ix < rnx; ++ix) {
                const std::size_t idx =
                    static_cast<std::size_t>(iy) * static_cast<std::size_t>(rnx) +
                    static_cast<std::size_t>(ix);
                kern.back_to_front[idx] =
                    std::max(0.0, back_res.temp_at(0, ix, iy) - options.ambient_temp_c);
                kern.back_to_back[idx] =
                    std::max(0.0, back_res.temp_at(bot_layer, ix, iy) - options.ambient_temp_c);
            }
        }
    } else {
        kern.back_to_front = kern.front_to_front;
        kern.back_to_back = kern.front_to_front;
    }

    kern.peak_self_rise_c_per_w =
        kern.front_to_front[static_cast<std::size_t>(kern.center_iy) *
                                static_cast<std::size_t>(rnx) +
                            static_cast<std::size_t>(kern.center_ix)];
    if (options.empirical_green && !build_green_samples(kern, prep.board, dc_opt)) return kern;
    kern.ok = true;
    return kern;
}

// ---------------------------------------------------------------------------
// evaluate_thermal_superposition (1t == Nt bit-identical)
// ---------------------------------------------------------------------------

ThermalSuperpositionResult evaluate_thermal_superposition(
    const PlacerBoard& board,
    const std::vector<ThermalPartSpec>& part_specs,
    const ThermalPlacementKernel& kernel,
    const ThermalPlacementOptions& options,
    const FullSolveCorrection* correction) {
    ThermalSuperpositionResult res;
    res.simulated = true;
    res.disclaimer = kThermalDcDisclaimer;

    if (!kernel.ok) {
        res.ok = false;
        res.error = kernel.error.empty() ? "invalid ThermalPlacementKernel" : kernel.error;
        return res;
    }
    if (!validate_thermal_options(options, res.error) ||
        !validate_part_specs(part_specs, res.error)) {
        res.ok = false;
        return res;
    }

    const PlacerIdentityTable ids = resolve_placer_identities(board);
    const std::vector<std::size_t> canon_to_orig = build_canonical_part_order(board, ids);
    const std::size_t n = canon_to_orig.size();
    const std::vector<const ThermalPartSpec*> matched =
        match_specs_canonical(board, ids, canon_to_orig, part_specs);

    // Precompute per-part footprints, quadrature samples, and residual offsets in canonical order.
    struct PartPrecomp {
        PlacerSide side = PlacerSide::Front;
        Vec2 pos_um{0.0, 0.0};
        Box footprint;
        std::array<Vec2, 9> pts{};
        double diag_um = 0.0;
        double power_w = 0.0;
        double ambient_c = 25.0;
        std::optional<double> limit_c;
        double margin_c = 5.0;
        std::optional<double> theta_ja;
        double residual_c = 0.0;
        double full_rise_c = 0.0;
        bool has_full_rise = false;
        const PackageThermalResult* package = nullptr;
    };

    std::map<std::string_view, std::size_t> corr_idx_by_key;
    const bool use_corr_keys = correction != nullptr &&
                               correction->canonical_keys.size() == correction->residual_c.size();
    if (correction != nullptr && correction->valid) {
        auto finite = [](const std::vector<double>& values) {
            return std::all_of(values.begin(), values.end(), [](double v) { return std::isfinite(v); });
        };
        if (correction->canonical_refs.size() != correction->residual_c.size() ||
            !finite(correction->residual_c) || !finite(correction->full_rise_c) ||
            !finite(correction->kernel_rise_c)) {
            res.error = "invalid thermal correction";
            return res;
        }
        const auto& keys = use_corr_keys ? correction->canonical_keys : correction->canonical_refs;
        for (std::size_t k = 0; k < keys.size(); ++k) {
            corr_idx_by_key.emplace(keys[k], k);
        }
    }

    std::vector<PartPrecomp> pre(n);
    for (std::size_t i = 0; i < n; ++i) {
        const auto orig_i = canon_to_orig[i];
        const auto& part = board.parts[orig_i];
        const ThermalPartSpec* sp = matched[i];
        pre[i].side = part.side;
        pre[i].pos_um = part.pos_um;
        pre[i].footprint = part_thermal_footprint(part, sp, kernel.domain_um);
        pre[i].pts = footprint_quadrature_3x3(pre[i].footprint);
        pre[i].diag_um = norm(Vec2{pre[i].footprint.x1 - pre[i].footprint.x0,
                                   pre[i].footprint.y1 - pre[i].footprint.y0});
        pre[i].power_w = (sp != nullptr) ? sp->power_w : 0.0;
        pre[i].ambient_c =
            (sp != nullptr && sp->ambient_temp_c.has_value()) ? *sp->ambient_temp_c
                                                              : options.ambient_temp_c;
        if (sp != nullptr) {
            pre[i].limit_c = sp->temp_limit_c;
            pre[i].margin_c = sp->margin_c;
            pre[i].theta_ja = sp->theta_ja_c_per_w;
        }
        const std::string_view lookup = use_corr_keys ? std::string_view(ids.parts[orig_i].key)
                                                      : std::string_view(part.ref);
        const auto cit = corr_idx_by_key.find(lookup);
        if (cit != corr_idx_by_key.end()) {
            const std::size_t ck = cit->second;
            pre[i].residual_c = correction->residual_c[ck];
            if (ck < correction->packages.size()) {
                pre[i].package = &correction->packages[ck];
                if (pre[i].package->junction_rise_c) {
                    // The correction already includes the package rise.
                    pre[i].theta_ja.reset();
                    if (sp && !sp->temp_limit_c && sp->package.t_j_max_c)
                        pre[i].limit_c = sp->package.t_j_max_c;
                }
            }
            if (ck < correction->full_rise_c.size()) {
                pre[i].full_rise_c = correction->full_rise_c[ck];
                pre[i].has_full_rise = true;
            }
        }
    }

    res.parts.resize(n);
    std::vector<double> per_part_pen(n, 0.0);

    // Deterministic per-target evaluation: sums j = 0..n-1 in strict ascending canonical order.
    auto eval_range = [&](std::size_t i_begin, std::size_t i_end) {
        for (std::size_t i = i_begin; i < i_end; ++i) {
            const auto& pi = pre[i];
            const bool empirical = !kernel.green_samples.empty();
            const double base = empirical ? kernel.zero_load.sample_temp_c(
                side_to_layer(pi.side, kernel.num_layers), pi.pos_um) : kernel.ambient_temp_c;
            double self_rise = 0.0;
            double neighbor_rise = 0.0;

            for (std::size_t j = 0; j < n; ++j) {
                const auto& pj = pre[j];
                if (!(pj.power_w > 0.0)) continue;

                double k_ij = 0.0;
                const double center_dist = norm(pi.pos_um - pj.pos_um);
                const bool use_full_quad =
                    (i == j) || (center_dist < 2.0 * (pi.diag_um + pj.diag_um));
                if (use_full_quad) {
                    double sum_k = 0.0;
                    for (int oi = 0; oi < 9; ++oi) {
                        const Vec2 op = pi.pts[static_cast<std::size_t>(oi)];
                        for (int sj = 0; sj < 9; ++sj) {
                            const Vec2 sp = pj.pts[static_cast<std::size_t>(sj)];
                            sum_k += kernel.sample_rise_c_per_w(pj.side, pi.side, op - sp);
                        }
                    }
                    k_ij = sum_k * (1.0 / 81.0);
                } else {
                    double sum_k = 0.0;
                    for (int sj = 0; sj < 9; ++sj) {
                        const Vec2 sp = pj.pts[static_cast<std::size_t>(sj)];
                        sum_k += kernel.sample_rise_c_per_w(pj.side, pi.side, pi.pos_um - sp);
                    }
                    k_ij = sum_k * (1.0 / 9.0);
                }

                if (empirical) {
                    const double correction_k = green_correction(
                        kernel, pj.side, pi.side, pj.pos_um, pi.pos_um, base);
                    k_ij = std::max(0.0, k_ij + correction_k);
                } else {
                    // Method-of-images Neumann (adiabatic edge) superposition across the board
                    // rectangle [x0, x1] x [y0, y1], automatically sized by the thermal healing
                    // length so finite-board boundary reflections and global energy balance converge.
                    const double bx0 = kernel.domain_um.x0;
                    const double bx1 = kernel.domain_um.x1;
                    const double by0 = kernel.domain_um.y0;
                    const double by1 = kernel.domain_um.y1;
                    const double blx = std::max(1.0, bx1 - bx0);
                    const double bly = std::max(1.0, by1 - by0);
                    const int mx_max = std::clamp(
                        static_cast<int>(std::ceil(3.0 * kernel.decay_length_um / blx)), 2, 5);
                    const int my_max = std::clamp(
                        static_cast<int>(std::ceil(3.0 * kernel.decay_length_um / bly)), 2, 5);

                    auto reflect_1d = [](double s, int m, double lo, double hi) -> double {
                        if ((m & 1) == 0) {
                            return s + static_cast<double>(m) * (hi - lo);
                        }
                        return static_cast<double>(m + 1) * hi - static_cast<double>(m - 1) * lo - s;
                    };

                    double mirror_k = 0.0;
                    for (int my = -my_max; my <= my_max; ++my) {
                        const double iy_pos = reflect_1d(pj.pos_um.y, my, by0, by1);
                        for (int mx = -mx_max; mx <= mx_max; ++mx) {
                            if (mx == 0 && my == 0) continue;
                            const double ix_pos = reflect_1d(pj.pos_um.x, mx, bx0, bx1);
                            mirror_k += kernel.sample_rise_c_per_w(
                                pj.side, pi.side, pi.pos_um - Vec2{ix_pos, iy_pos});
                        }
                    }
                    k_ij += mirror_k;

                    // On uneven-copper boards, modulate the local spreading excess above the
                    // energy-conserving board average symmetrically by local sheet conductance.
                    if (kernel.has_uneven_copper && kernel.board_avg_rise_c_per_w > 0.0) {
                        const double ki_norm = kernel.sample_local_k_norm(pi.pos_um);
                        const double kj_norm = kernel.sample_local_k_norm(pj.pos_um);
                        const double inv_geom = 1.0 / std::sqrt(ki_norm * kj_norm);
                        const double r_avg = kernel.board_avg_rise_c_per_w;
                        k_ij = std::max(0.0, r_avg + (k_ij - r_avg) * inv_geom);
                    }
                }

                if (options.air_speed_m_s > 0.0) {
                    if (i == j) {
                        k_ij *= forced_air_placement_self_factor(
                            kernel.domain_um, pi.footprint,
                            options.air_speed_m_s, options.air_angle_deg);
                    } else {
                        k_ij += forced_air_placement_advection_c_per_w(
                            pj.pos_um, pj.footprint, pi.side == pj.side,
                            pi.pos_um, pi.footprint,
                            options.air_speed_m_s, options.air_angle_deg,
                            options.air_channel_height_m);
                    }
                }
                const double contrib = pj.power_w * k_ij;
                if (i == j) {
                    self_rise = contrib;
                } else {
                    neighbor_rise += contrib;
                }
            }

            const double kernel_rise = self_rise + neighbor_rise + (base - kernel.ambient_temp_c);
            double pred_rise = std::max(0.0, kernel_rise + pi.residual_c);
            if (pi.theta_ja.has_value() && pi.power_w > 0.0) {
                const double ja_rise = pi.power_w * (*pi.theta_ja) + neighbor_rise;
                if (ja_rise > pred_rise) {
                    pred_rise = ja_rise;
                }
            }
            const double pred_temp = pi.ambient_c + pred_rise;

            ThermalPartEval ev;
            ev.ref = board.parts[canon_to_orig[i]].ref;
            ev.uuid = ids.parts[canon_to_orig[i]].key;
            ev.side = pi.side;
            ev.pos_um = pi.pos_um;
            ev.power_w = pi.power_w;
            if (pi.package) ev.package = *pi.package;
            ev.ambient_temp_c = pi.ambient_c;
            ev.simulated = true;
            ev.self_rise_c = self_rise;
            ev.neighbor_rise_c = neighbor_rise;
            ev.kernel_rise_c = kernel_rise;
            ev.residual_offset_c = pi.residual_c;
            ev.predicted_rise_c = pred_rise;
            ev.predicted_temp_c = pred_temp;
            ev.full_solver_rise_c = pi.has_full_rise ? pi.full_rise_c : pred_rise;
            ev.full_solver_temp_c = pi.ambient_c + ev.full_solver_rise_c;
            ev.limit_c = pi.limit_c;
            ev.margin_c = pi.margin_c;
            if (pi.limit_c.has_value()) {
                ev.margin_violation_c = std::max(0.0, pred_temp - ((*pi.limit_c) - pi.margin_c));
                ev.limit_violation_c = std::max(0.0, pred_temp - (*pi.limit_c));
            }

            per_part_pen[i] = part_thermal_penalty(
                pi.power_w, neighbor_rise, pred_rise, pred_temp, pi.limit_c, pi.margin_c, options);
            res.parts[i] = std::move(ev);
        }
    };

    const int n_threads = std::min(options.threads, static_cast<int>(n));
    if (n_threads <= 1 || n < 2) {
        eval_range(0, n);
    } else {
        std::vector<std::thread> workers;
        workers.reserve(static_cast<std::size_t>(n_threads - 1));
        const std::size_t chunk = (n + static_cast<std::size_t>(n_threads) - 1) /
                                  static_cast<std::size_t>(n_threads);
        for (int t = 1; t < n_threads; ++t) {
            const std::size_t b = static_cast<std::size_t>(t) * chunk;
            const std::size_t e = std::min(n, b + chunk);
            if (b < e) {
                workers.emplace_back([&, b, e]() { eval_range(b, e); });
            }
        }
        eval_range(0, std::min(n, chunk));
        for (auto& w : workers) {
            w.join();
        }
    }

    // Strict canonical sequential reduction over 0..n-1.
    double peak_all = 0.0;
    double peak_lim = 0.0;
    double max_mviol = 0.0;
    double total_pen = 0.0;
    bool any_limited = false;
    for (std::size_t i = 0; i < n; ++i) {
        const auto& ev = res.parts[i];
        if (!std::isfinite(ev.kernel_rise_c) || !std::isfinite(ev.predicted_temp_c) ||
            !std::isfinite(ev.full_solver_temp_c) || !std::isfinite(ev.margin_violation_c) ||
            !std::isfinite(ev.limit_violation_c)) {
            res.error = "non-finite part temperature";
            return res;
        }
        peak_all = std::max(peak_all, ev.predicted_rise_c);
        if (ev.limit_c.has_value()) {
            any_limited = true;
            peak_lim = std::max(peak_lim, ev.predicted_rise_c);
            max_mviol = std::max(max_mviol, ev.margin_violation_c);
        }
        total_pen += per_part_pen[i];
    }
    if (any_limited && options.limit_violation_weight > 0.0) {
        // Directly penalize the worst-case temperature-limited part so reducing the sum
        // across cool limited parts cannot trade away the hottest limited part's margin.
        total_pen += 0.5 * options.limit_violation_weight * peak_lim;
    }

    if (!std::isfinite(total_pen) || !std::isfinite(peak_all)) {
        res.error = "non-finite thermal placement result";
        return res;
    }
    res.peak_rise_c = peak_all;
    res.peak_limited_rise_c = peak_lim;
    res.max_margin_violation_c = max_mviol;
    res.thermal_penalty = total_pen;
    res.deterministic_hash =
        compute_state_hash(board, canon_to_orig, res.parts, compute_weighted_hpwl(board));
    res.ok = true;
    return res;
}

// ---------------------------------------------------------------------------
// solve_placement_thermal_full & compute_full_solver_correction
// ---------------------------------------------------------------------------

ThermalSolveResult solve_placement_thermal_full(
    const PlacerBoard& board,
    const std::vector<ThermalPartSpec>& part_specs,
    const ThermalPlacementCopperModel& copper,
    const ThermalPlacementOptions& options) {
    ThermalSolveResult res;
    res.disclaimer = kThermalDcDisclaimer;

    Box domain;
    if (!validate_board_area(board, domain, res.error) ||
        !validate_copper_model(copper, res.error) ||
        !validate_thermal_options(options, res.error) ||
        !validate_part_specs(part_specs, res.error)) {
        res.ok = false;
        return res;
    }

    const int L = copper.stackup.num_layers();
    auto pads = copper.pads;
    std::vector<PartHeatSource> sources;
    const PlacerIdentityTable ids = resolve_placer_identities(board);
    const std::vector<std::size_t> canon_to_orig = build_canonical_part_order(board, ids);
    const std::vector<const ThermalPartSpec*> matched =
        match_specs_canonical(board, ids, canon_to_orig, part_specs);

    for (std::size_t ci = 0; ci < canon_to_orig.size(); ++ci) {
        const ThermalPartSpec* sp = matched[ci];
        if (!needs_heat_source(sp)) continue;
        const auto orig_i = canon_to_orig[ci];
        const auto& part = board.parts[orig_i];
        PartHeatSource hs;
        hs.ref = part.ref;
        hs.uuid = ids.parts[orig_i].key;
        hs.layer = side_to_layer(part.side, L);
        hs.footprint_um = part_thermal_footprint(part, sp, domain);
        hs.power_w = sp->power_w;
        hs.package = sp->package;
        if (hs.package.theta_jb_c_per_w) {
            place_package_pads(part, ids.parts[orig_i].key, copper, L, pads);
        }
        sources.push_back(std::move(hs));
    }

    // Determine the layers with explicit copper after all pad moves.
    auto prep = build_thermal_dc_model(domain, copper, options, std::move(pads));
    prep.board.heat_sources = std::move(sources);
    if (options.empirical_green) {
        prep.board.thermal_outline_um = board.outline_um;
        prep.board.thermal_cutouts_um = board.cutouts_um;
    }
    ThermalDcOptions dc_opt = make_dc_options(options);
    if (options.air_speed_m_s > 0.0) {
        NaturalSurfaceLoss sl;
        sl.orientation = BoardOrientation::TopUp;
        sl.emissivity = 0.9;
        sl.air_speed_m_s = options.air_speed_m_s;
        sl.air_angle_deg = options.air_angle_deg;
        sl.air_channel_height_m = options.air_channel_height_m;
        sl.convection_mode = ForcedAirConvectionMode::MixedWithNatural;
        dc_opt.surface_loss = sl;
    }
    if (options.thermal_contacts && !options.thermal_contacts->empty()) {
        dc_opt.thermal_contacts = options.thermal_contacts;
    }
    return solve_thermal_steady(prep.board, dc_opt);
}

FullSolveCorrection compute_full_solver_correction(
    const PlacerBoard& board,
    const std::vector<ThermalPartSpec>& part_specs,
    const ThermalPlacementKernel& kernel,
    const ThermalPlacementCopperModel& copper,
    const ThermalPlacementOptions& options,
    int step_index,
    int prior_solve_count) {
    FullSolveCorrection corr;
    corr.simulated = true;
    corr.step_at_last_solve = step_index;
    corr.full_solve_count = prior_solve_count;

    if (!kernel.ok) return corr;

    const ThermalSolveResult full_res =
        solve_placement_thermal_full(board, part_specs, copper, options);
    if (!full_res.ok) return corr;

    const ThermalSuperpositionResult bare =
        evaluate_thermal_superposition(board, part_specs, kernel, options, nullptr);
    if (!bare.ok) return corr;

    const PlacerIdentityTable ids = resolve_placer_identities(board);
    const std::vector<std::size_t> canon_to_orig = build_canonical_part_order(board, ids);
    const std::vector<const ThermalPartSpec*> matched =
        match_specs_canonical(board, ids, canon_to_orig, part_specs);
    const std::size_t n = canon_to_orig.size();
    const int L = kernel.num_layers;

    corr.canonical_refs.resize(n);
    corr.canonical_keys.resize(n);
    corr.kernel_rise_c.resize(n, 0.0);
    corr.full_rise_c.resize(n, 0.0);
    corr.packages.resize(n);
    std::size_t source = 0;
    corr.residual_c.resize(n, 0.0);

    double max_err = 0.0;
    double sum_sq = 0.0;
    for (std::size_t i = 0; i < n; ++i) {
        const auto orig_i = canon_to_orig[i];
        const auto& part = board.parts[orig_i];
        const ThermalPartSpec* sp = matched[i];
        const Box fp = part_thermal_footprint(part, sp, kernel.domain_um);
        const int layer = side_to_layer(part.side, L);
        if (needs_heat_source(sp))
            corr.packages[i] = full_res.packages.at(source++);
        const double full_rise = corr.packages[i].junction_rise_c.value_or(
            sample_part_full_rise_c(full_res, layer, fp, options.ambient_temp_c));
        const double kern_rise = bare.parts[i].kernel_rise_c;
        const double delta = full_rise - kern_rise;

        corr.canonical_refs[i] = part.ref;
        corr.canonical_keys[i] = ids.parts[orig_i].key;
        corr.kernel_rise_c[i] = kern_rise;
        corr.full_rise_c[i] = full_rise;
        corr.residual_c[i] = delta;

        const double abs_d = std::abs(delta);
        max_err = std::max(max_err, abs_d);
        sum_sq += delta * delta;
    }

    corr.contacts_report = full_res.contacts_report;
    corr.max_abs_error_c = max_err;
    corr.rms_error_c = (n > 0) ? std::sqrt(sum_sq / static_cast<double>(n)) : 0.0;
    if (!std::isfinite(corr.rms_error_c) || !std::isfinite(corr.max_abs_error_c)) return corr;
    corr.full_solve_count = prior_solve_count + 1;
    corr.valid = true;
    return corr;
}

// ---------------------------------------------------------------------------
// Internal thermal refinement helper (shared by place_board_with_thermals and sweep)
// ---------------------------------------------------------------------------

namespace {

ThermalPlacementResult refine_from_start_board(
    const PlacerBoard& reference_board,
    const PlacerBoard& start_board,
    const PlacerReport& base_placer_report,
    bool base_ok,
    const Box& domain,
    const std::vector<std::size_t>& canon_to_orig,
    const std::vector<ThermalPartSpec>& part_specs,
    const FloorplanSpec& floorplan,
    const PlacerOptions& placer_options,
    const ThermalPlacementCopperModel& copper,
    const ThermalPlacementOptions& thermal_options,
    const ThermalPlacementKernel& kernel) {
    ThermalPlacementResult out;
    out.kernel = kernel;
    out.report.simulated = true;
    out.report.disclaimer = kThermalDcDisclaimer;
    out.report.film_coeff_w_m2k = thermal_options.film_coeff_w_m2k;
    out.report.ambient_temp_c = thermal_options.ambient_temp_c;
    out.report.wirelength_weight = thermal_options.wirelength_weight;
    out.report.thermal_weight = thermal_options.thermal_weight;
    out.report.threads = thermal_options.threads;
    out.report.placer_report = base_placer_report;

    PlacerBoard work = start_board;

    FullSolveCorrection corr = compute_full_solver_correction(
        work, part_specs, kernel, copper, thermal_options, 0, 0);
    if (!corr.valid) {
        out.ok = false;
        out.report.ok = false;
        out.report.error = "initial full 3D thermal solve failed";
        return out;
    }

    const ThermalSuperpositionResult init_eval = evaluate_thermal_superposition(
        work, part_specs, kernel, thermal_options, &corr);
    // The decoupling rule keeps its strength while the thermal search moves the parts.
    const auto wire_cost = [&](const PlacerBoard& b) {
        return compute_weighted_hpwl(b) + compute_decoupling_cost(b, floorplan);
    };
    out.report.initial_hpwl_um = compute_weighted_hpwl(work);
    out.report.initial_peak_rise_c = init_eval.peak_rise_c;
    out.report.initial_peak_limited_rise_c = init_eval.peak_limited_rise_c;
    out.report.initial_thermal_penalty = init_eval.thermal_penalty;

    const std::vector<std::uint8_t> movable_mask =
        classify_movable_mask(reference_board, placer_options.mode, &floorplan, placer_options.fiducials_mode);
    // The parts of a datasheet layout keep their positions.
    std::set<std::string> layout_refs;
    if (const auto& layout = out.report.placer_report.layout; layout && !layout->released) {
        for (const LayoutPartResult& row : layout->parts) {
            layout_refs.insert(row.target.ic_ref);
            layout_refs.insert(row.target.part_ref);
        }
    }
    std::vector<std::size_t> movable_canon;
    for (std::size_t ci = 0; ci < canon_to_orig.size(); ++ci) {
        const std::size_t oi = canon_to_orig[ci];
        const auto& part = reference_board.parts[oi];
        if (oi < movable_mask.size() && movable_mask[oi] &&
            !is_global_fiducial_part(part) &&
            (part.ref.empty() || !layout_refs.contains(part.ref))) {
            movable_canon.push_back(ci);
        }
    }

    auto combined_obj = [&](double hpwl_um, double therm_pen) -> double {
        return thermal_options.wirelength_weight * (hpwl_um * 1e-3) +
               thermal_options.thermal_weight * therm_pen;
    };

    ThermalPlacementOptions eval_single_opt = thermal_options;
    eval_single_opt.threads = 1;

    int accepted_total = 0;
    int steps_since_full = 0;
    int passes_run = 0;
    int moves_accepted = 0;
    int swaps_accepted = 0;
    int rots_accepted = 0;

    if (base_ok && !movable_canon.empty() && placer_options.mode != PlacerMode::Off) {
        double best_hpwl = wire_cost(work);
        double best_pen = init_eval.thermal_penalty;
        double best_obj = combined_obj(best_hpwl, best_pen);

        const double lx = domain.x1 - domain.x0;
        const double ly = domain.y1 - domain.y0;
        const double l_max = std::max(lx, ly);
        const double grid_um =
            (placer_options.placement_grid_um > kCoordEps) ? placer_options.placement_grid_um : 250.0;

        // Precompute a deterministic 5x4 coarse interior anchor lattice across the board.
        std::vector<Vec2> board_anchors;
        board_anchors.reserve(20);
        for (int ay = 0; ay < 4; ++ay) {
            const double fy = 0.1 + 0.8 * (static_cast<double>(ay) / 3.0);
            for (int ax = 0; ax < 5; ++ax) {
                const double fx = 0.1 + 0.8 * (static_cast<double>(ax) / 4.0);
                board_anchors.push_back(Vec2{
                    snap_to_grid(domain.x0 + fx * lx, domain.x0, grid_um),
                    snap_to_grid(domain.y0 + fy * ly, domain.y0, grid_um),
                });
            }
        }

        auto maybe_refresh_correction = [&]() {
            if (steps_since_full >= thermal_options.full_solve_every_k_steps) {
                FullSolveCorrection next_corr = compute_full_solver_correction(
                    work, part_specs, kernel, copper, thermal_options,
                    accepted_total, corr.full_solve_count);
                if (next_corr.valid) {
                    corr = std::move(next_corr);
                    steps_since_full = 0;
                    const ThermalSuperpositionResult re = evaluate_thermal_superposition(
                        work, part_specs, kernel, thermal_options, &corr);
                    best_hpwl = wire_cost(work);
                    best_pen = re.thermal_penalty;
                    best_obj = combined_obj(best_hpwl, best_pen);
                }
            }
        };

        const std::array<double, 9> radii{
            0.45 * l_max, 0.25 * l_max, 0.12 * l_max, 0.06 * l_max, 0.03 * l_max,
            8.0 * grid_um, 4.0 * grid_um, 2.0 * grid_um, 1.0 * grid_um};
        const std::array<Vec2, 8> dirs{{
            {1.0, 0.0}, {-1.0, 0.0}, {0.0, 1.0}, {0.0, -1.0},
            {0.7071067811865475, 0.7071067811865475},
            {-0.7071067811865475, 0.7071067811865475},
            {0.7071067811865475, -0.7071067811865475},
            {-0.7071067811865475, -0.7071067811865475},
        }};

        for (int pass = 0; pass < thermal_options.max_thermal_passes; ++pass) {
            ++passes_run;
            bool pass_improved = false;

            // Phase A: Multi-scale legal moves & jumps for each movable part in canonical order.
            for (std::size_t ci : movable_canon) {
                const std::size_t orig_i = canon_to_orig[ci];
                const Vec2 cur_pos = work.parts[orig_i].pos_um;

                std::vector<Vec2> cands;
                cands.reserve(radii.size() * dirs.size() + board_anchors.size());
                auto push_unique = [&](Vec2 p) {
                    p.x = std::clamp(snap_to_grid(p.x, domain.x0, grid_um), domain.x0, domain.x1);
                    p.y = std::clamp(snap_to_grid(p.y, domain.y0, grid_um), domain.y0, domain.y1);
                    if (std::abs(p.x - cur_pos.x) < kCoordEps &&
                        std::abs(p.y - cur_pos.y) < kCoordEps) {
                        return;
                    }
                    for (const Vec2& q : cands) {
                        if (std::abs(p.x - q.x) < kCoordEps && std::abs(p.y - q.y) < kCoordEps) {
                            return;
                        }
                    }
                    cands.push_back(p);
                };

                for (double r : radii) {
                    for (const Vec2& d : dirs) {
                        push_unique(cur_pos + d * r);
                    }
                }
                for (const Vec2& a : board_anchors) {
                    push_unique(a);
                }

                // Filter cheaply by courtyard screen first.
                std::vector<Vec2> plausible;
                plausible.reserve(cands.size());
                PlacerBoard probe = work;
                for (const Vec2& p : cands) {
                    probe.parts[orig_i].pos_um = p;
                    if (quick_courtyard_screen(probe, orig_i, domain, placer_options)) {
                        plausible.push_back(p);
                    }
                }

                struct MoveEval {
                    bool legal = false;
                    double obj = std::numeric_limits<double>::infinity();
                    double hpwl = 0.0;
                    double pen = 0.0;
                };
                const std::size_t m = plausible.size();
                std::vector<MoveEval> evals(m);

                auto score_slice = [&](std::size_t b, std::size_t e) {
                    PlacerBoard local = work;
                    for (std::size_t k = b; k < e; ++k) {
                        local.parts[orig_i].pos_um = plausible[k];
                        const PlacerLegalityReport leg = verify_placement_legality(
                            local, floorplan, placer_options, &reference_board);
                        if (!leg.ok) continue;
                        const double h = wire_cost(local);
                        const ThermalSuperpositionResult sp = evaluate_thermal_superposition(
                            local, part_specs, kernel, eval_single_opt, &corr);
                        if (!sp.ok) continue;
                        evals[k] = {true, combined_obj(h, sp.thermal_penalty), h,
                                    sp.thermal_penalty};
                    }
                };

                const int nt = std::min(thermal_options.threads, static_cast<int>(m));
                if (nt <= 1 || m < 4) {
                    score_slice(0, m);
                } else {
                    std::vector<std::thread> workers;
                    workers.reserve(static_cast<std::size_t>(nt - 1));
                    const std::size_t chunk =
                        (m + static_cast<std::size_t>(nt) - 1) / static_cast<std::size_t>(nt);
                    for (int t = 1; t < nt; ++t) {
                        const std::size_t b = static_cast<std::size_t>(t) * chunk;
                        const std::size_t e = std::min(m, b + chunk);
                        if (b < e) {
                            workers.emplace_back([&, b, e]() { score_slice(b, e); });
                        }
                    }
                    score_slice(0, std::min(m, chunk));
                    for (auto& w : workers) {
                        w.join();
                    }
                }

                // Deterministic canonical selection: first strictly improving candidate wins ties.
                std::size_t best_k = m;
                double cand_best_obj = best_obj - kEps;
                for (std::size_t k = 0; k < m; ++k) {
                    if (evals[k].legal && evals[k].obj < cand_best_obj) {
                        cand_best_obj = evals[k].obj;
                        best_k = k;
                    }
                }
                if (best_k < m) {
                    work.parts[orig_i].pos_um = plausible[best_k];
                    best_obj = evals[best_k].obj;
                    best_hpwl = evals[best_k].hpwl;
                    best_pen = evals[best_k].pen;
                    ++moves_accepted;
                    ++accepted_total;
                    ++steps_since_full;
                    pass_improved = true;
                    maybe_refresh_correction();
                }
            }

            // Phase B: Legal pairwise swaps in canonical order.
            if (thermal_options.max_swap_candidates_per_part > 0 && movable_canon.size() >= 2) {
                for (std::size_t ai = 0; ai < movable_canon.size(); ++ai) {
                    const std::size_t orig_a = canon_to_orig[movable_canon[ai]];
                    int tried = 0;
                    for (std::size_t bi = ai + 1;
                         bi < movable_canon.size() &&
                         tried < thermal_options.max_swap_candidates_per_part;
                         ++bi) {
                        ++tried;
                        const std::size_t orig_b = canon_to_orig[movable_canon[bi]];
                        PlacerBoard cand = work;
                        std::swap(cand.parts[orig_a].pos_um, cand.parts[orig_b].pos_um);
                        const PlacerLegalityReport leg = verify_placement_legality(
                            cand, floorplan, placer_options, &reference_board);
                        if (!leg.ok) continue;
                        const double h = wire_cost(cand);
                        const ThermalSuperpositionResult sp = evaluate_thermal_superposition(
                            cand, part_specs, kernel, thermal_options, &corr);
                        if (!sp.ok) continue;
                        const double obj = combined_obj(h, sp.thermal_penalty);
                        if (obj < best_obj - kEps) {
                            work = std::move(cand);
                            best_obj = obj;
                            best_hpwl = h;
                            best_pen = sp.thermal_penalty;
                            ++swaps_accepted;
                            ++accepted_total;
                            ++steps_since_full;
                            pass_improved = true;
                            maybe_refresh_correction();
                        }
                    }
                }
            }

            // Phase C: Legal quarter-turn rotations (and optional side flip).
            for (std::size_t ci : movable_canon) {
                const std::size_t orig_i = canon_to_orig[ci];
                const auto angles = allowed_angles_for(work.parts[orig_i]);
                std::vector<PlacerSide> sides{work.parts[orig_i].side};
                if (placer_options.allow_side_flip && work.parts[orig_i].allow_side_flip) {
                    sides.push_back(work.parts[orig_i].side == PlacerSide::Front
                                        ? PlacerSide::Back
                                        : PlacerSide::Front);
                }

                double best_rot_obj = best_obj - kEps;
                bool found_rot = false;
                double chosen_angle = work.parts[orig_i].angle_deg;
                PlacerSide chosen_side = work.parts[orig_i].side;
                double chosen_hpwl = best_hpwl;
                double chosen_pen = best_pen;

                for (PlacerSide s : sides) {
                    for (int ang : angles) {
                        const double da = static_cast<double>(ang);
                        if (s == work.parts[orig_i].side &&
                            std::abs(da - work.parts[orig_i].angle_deg) < kCoordEps) {
                            continue;
                        }
                        PlacerBoard cand = work;
                        cand.parts[orig_i].side = s;
                        cand.parts[orig_i].angle_deg = da;
                        const PlacerLegalityReport leg = verify_placement_legality(
                            cand, floorplan, placer_options, &reference_board);
                        if (!leg.ok) continue;
                        const double h = wire_cost(cand);
                        const ThermalSuperpositionResult sp = evaluate_thermal_superposition(
                            cand, part_specs, kernel, thermal_options, &corr);
                        if (!sp.ok) continue;
                        const double obj = combined_obj(h, sp.thermal_penalty);
                        if (obj < best_rot_obj) {
                            best_rot_obj = obj;
                            chosen_angle = da;
                            chosen_side = s;
                            chosen_hpwl = h;
                            chosen_pen = sp.thermal_penalty;
                            found_rot = true;
                        }
                    }
                }

                if (found_rot) {
                    work.parts[orig_i].angle_deg = chosen_angle;
                    work.parts[orig_i].side = chosen_side;
                    best_obj = best_rot_obj;
                    best_hpwl = chosen_hpwl;
                    best_pen = chosen_pen;
                    ++rots_accepted;
                    ++accepted_total;
                    ++steps_since_full;
                    pass_improved = true;
                    maybe_refresh_correction();
                }
            }

            if (!pass_improved) {
                if (steps_since_full > 0) {
                    FullSolveCorrection next_corr = compute_full_solver_correction(
                        work, part_specs, kernel, copper, thermal_options,
                        accepted_total, corr.full_solve_count);
                    if (next_corr.valid) {
                        corr = std::move(next_corr);
                        steps_since_full = 0;
                        const ThermalSuperpositionResult re = evaluate_thermal_superposition(
                            work, part_specs, kernel, thermal_options, &corr);
                        best_hpwl = wire_cost(work);
                        best_pen = re.thermal_penalty;
                        best_obj = combined_obj(best_hpwl, best_pen);
                    }
                } else {
                    break;
                }
            }
        }
    }

    // Authoritative final full 3D thermal solve if the board changed since the last solve.
    if (steps_since_full > 0) {
        FullSolveCorrection final_corr = compute_full_solver_correction(
            work, part_specs, kernel, copper, thermal_options,
            accepted_total, corr.full_solve_count);
        if (final_corr.valid) {
            corr = std::move(final_corr);
        }
    }

    const ThermalSuperpositionResult final_eval = evaluate_thermal_superposition(
        work, part_specs, kernel, thermal_options, &corr);
    const PlacerLegalityReport final_legality =
        verify_placement_legality(work, floorplan, placer_options, &reference_board);
    const double final_hpwl = compute_weighted_hpwl(work);
    if (auto& decoupling = out.report.placer_report.decoupling) {
        const bool released = decoupling->released;
        decoupling = evaluate_decoupling(work, floorplan, placer_options,
                                         base_placer_report.unplaced_parts, &reference_board);
        decoupling->released = released;
    }
    if (auto& layout = out.report.placer_report.layout; layout && layout->stopped.empty()) {
        const bool released = layout->released;
        layout = evaluate_layout(work, floorplan, placer_options, base_placer_report.unplaced_parts, &reference_board);
        layout->released = released;
    }

    out.board = std::move(work);
    out.final_correction = corr;
    out.report.hpwl_um = final_hpwl;
    out.report.final_peak_rise_c = final_eval.peak_rise_c;
    out.report.final_peak_limited_rise_c = final_eval.peak_limited_rise_c;
    out.report.final_thermal_penalty = final_eval.thermal_penalty;
    out.report.kernel_vs_full_max_err_c = corr.max_abs_error_c;
    out.report.kernel_vs_full_rms_err_c = corr.rms_error_c;
    out.report.full_solves_run = corr.full_solve_count;
    out.report.thermal_passes_run = passes_run;
    out.report.moves_accepted = moves_accepted;
    out.report.swaps_accepted = swaps_accepted;
    out.report.rotations_accepted = rots_accepted;
    out.report.legality = final_legality;
    out.report.parts = final_eval.parts;
    out.report.contacts_report = corr.contacts_report;
    out.report.deterministic_hash =
        compute_state_hash(out.board, canon_to_orig, out.report.parts, final_hpwl);

    out.report.ok = base_ok && final_legality.ok && final_eval.ok;
    if (!out.report.ok && out.report.error.empty()) {
        out.report.error = !base_placer_report.error.empty()
                               ? base_placer_report.error
                               : "thermal placement legality check failed";
    }
    out.ok = out.report.ok;
    return out;
}

}  // namespace

// ---------------------------------------------------------------------------
// place_board_with_thermals
// ---------------------------------------------------------------------------

ThermalPlacementResult place_board_with_thermals(
    const PlacerBoard& board,
    const std::vector<ThermalPartSpec>& part_specs,
    const FloorplanSpec& floorplan,
    const PlacerOptions& placer_options,
    const ThermalPlacementCopperModel& copper,
    const ThermalPlacementOptions& thermal_options) {
    ThermalPlacementResult out;
    out.board = board;
    out.report.simulated = true;
    out.report.disclaimer = kThermalDcDisclaimer;
    out.report.film_coeff_w_m2k = thermal_options.film_coeff_w_m2k;
    out.report.ambient_temp_c = thermal_options.ambient_temp_c;
    out.report.wirelength_weight = thermal_options.wirelength_weight;
    out.report.thermal_weight = thermal_options.thermal_weight;
    out.report.threads = thermal_options.threads;

    Box domain;
    std::string err;
    if (!validate_placer_board(board, placer_options, &err) ||
        !validate_board_area(board, domain, err) ||
        !validate_copper_model(copper, err) ||
        !validate_thermal_options(thermal_options, err) ||
        !validate_part_specs(part_specs, err)) {
        out.ok = false;
        out.report.ok = false;
        out.report.error = err;
        return out;
    }
    if (!floorplan.empty()) {
        const FloorplanFeasibilityResult feas =
            check_floorplan_feasibility(board, floorplan, placer_options);
        if (!feas.ok) {
            out.ok = false;
            out.report.ok = false;
            out.report.error = feas.diagnostics.empty() ? "floorplan feasibility check failed"
                                                        : feas.diagnostics.front().detail;
            return out;
        }
    }

    const std::vector<std::size_t> canon_to_orig = build_canonical_part_order(board);
    const std::vector<const ThermalPartSpec*> matched =
        match_specs_canonical(board, canon_to_orig, part_specs);

    bool any_positive_power = false;
    for (const ThermalPartSpec* sp : matched) {
        if (sp != nullptr && sp->power_w > 0.0) {
            any_positive_power = true;
            break;
        }
    }

    // Exact zero-power / zero-weight invariance: delegate directly to item 46's place_board()
    // and return a byte-for-byte identical board placement.
    if (!any_positive_power || thermal_options.thermal_weight == 0.0) {
        PlacerResult base = place_board(board, floorplan, placer_options);
        out.ok = base.ok;
        out.board = std::move(base.board);
        out.report.ok = base.ok;
        out.report.used_zero_power_fast_path = true;
        out.report.error = base.report.error;
        out.report.initial_hpwl_um = base.report.initial_weighted_hpwl_um;
        out.report.hpwl_um = base.report.final_weighted_hpwl_um;
        out.report.legality = base.report.legality;
        out.report.placer_report = std::move(base.report);

        const PlacerIdentityTable out_ids = resolve_placer_identities(out.board);
        out.report.parts.resize(canon_to_orig.size());
        for (std::size_t i = 0; i < canon_to_orig.size(); ++i) {
            const auto orig_i = canon_to_orig[i];
            const auto& part = out.board.parts[orig_i];
            const ThermalPartSpec* sp = matched[i];
            ThermalPartEval ev;
            ev.ref = part.ref;
            ev.uuid = out_ids.parts[orig_i].key;
            ev.side = part.side;
            ev.pos_um = part.pos_um;
            ev.power_w = (sp != nullptr) ? sp->power_w : 0.0;
            ev.ambient_temp_c = (sp != nullptr && sp->ambient_temp_c.has_value())
                                    ? *sp->ambient_temp_c
                                    : thermal_options.ambient_temp_c;
            ev.simulated = true;
            ev.predicted_temp_c = ev.ambient_temp_c;
            ev.full_solver_temp_c = ev.ambient_temp_c;
            if (sp != nullptr) {
                ev.limit_c = sp->temp_limit_c;
                ev.margin_c = sp->margin_c;
            }
            out.report.parts[i] = std::move(ev);
        }

        // If powers are non-zero but thermal_weight == 0, still populate authoritative full-solver
        // temperatures for accurate comparison without modifying a single placement coordinate.
        if (any_positive_power && out.ok) {
            out.kernel = build_thermal_placement_kernel(out.board, copper, thermal_options);
            if (out.kernel.ok) {
                out.final_correction = compute_full_solver_correction(
                    out.board, part_specs, out.kernel, copper, thermal_options, 0, 0);
                const ThermalSuperpositionResult sp_eval = evaluate_thermal_superposition(
                    out.board, part_specs, out.kernel, thermal_options, &out.final_correction);
                if (sp_eval.ok) {
                    out.report.parts = sp_eval.parts;
                    out.report.initial_peak_rise_c = sp_eval.peak_rise_c;
                    out.report.final_peak_rise_c = sp_eval.peak_rise_c;
                    out.report.initial_peak_limited_rise_c = sp_eval.peak_limited_rise_c;
                    out.report.final_peak_limited_rise_c = sp_eval.peak_limited_rise_c;
                    out.report.initial_thermal_penalty = sp_eval.thermal_penalty;
                    out.report.final_thermal_penalty = sp_eval.thermal_penalty;
                    out.report.kernel_vs_full_max_err_c = out.final_correction.max_abs_error_c;
                    out.report.kernel_vs_full_rms_err_c = out.final_correction.rms_error_c;
                    out.report.full_solves_run = out.final_correction.full_solve_count;
                    out.report.contacts_report = out.final_correction.contacts_report;
                }
            }
        }
        out.report.deterministic_hash = compute_state_hash(
            out.board, canon_to_orig, out.report.parts, out.report.hpwl_um);
        return out;
    }

    // 1. Build unit-heat thermal impulse kernel from item 45's solver.
    const ThermalPlacementKernel kernel =
        build_thermal_placement_kernel(board, copper, thermal_options);
    if (!kernel.ok) {
        out.ok = false;
        out.report.ok = false;
        out.report.error = kernel.error;
        return out;
    }

    // 2. Run item 46's hard-constraint-preserving baseline placement.
    const PlacerResult base = place_board(board, floorplan, placer_options);

    // 3. Refine thermally with periodic full-3D solver corrections.
    return refine_from_start_board(
        board, base.board, base.report, base.ok, domain, canon_to_orig,
        part_specs, floorplan, placer_options, copper, thermal_options, kernel);
}

// ---------------------------------------------------------------------------
// spearman_rank_correlation
// ---------------------------------------------------------------------------

double spearman_rank_correlation(
    const std::vector<double>& a,
    const std::vector<double>& b) {
    const std::size_t n = a.size();
    if (n != b.size() || n < 2) return 0.0;
    for (std::size_t i = 0; i < n; ++i) {
        if (!std::isfinite(a[i]) || !std::isfinite(b[i])) return 0.0;
    }

    auto fractional_ranks = [&](const std::vector<double>& v) -> std::vector<double> {
        std::vector<std::size_t> order(n);
        std::iota(order.begin(), order.end(), std::size_t{0});
        std::sort(order.begin(), order.end(), [&](std::size_t i, std::size_t j) {
            if (v[i] != v[j]) return v[i] < v[j];
            return i < j;
        });
        std::vector<double> ranks(n, 0.0);
        std::size_t i = 0;
        while (i < n) {
            std::size_t j = i + 1;
            while (j < n && v[order[j]] == v[order[i]]) {
                ++j;
            }
            const double avg_rank = 0.5 * static_cast<double>(i + j - 1) + 1.0;
            for (std::size_t k = i; k < j; ++k) {
                ranks[order[k]] = avg_rank;
            }
            i = j;
        }
        return ranks;
    };

    const std::vector<double> ra = fractional_ranks(a);
    const std::vector<double> rb = fractional_ranks(b);
    const double mean = 0.5 * static_cast<double>(n + 1);

    double num = 0.0;
    double da2 = 0.0;
    double db2 = 0.0;
    for (std::size_t i = 0; i < n; ++i) {
        const double xa = ra[i] - mean;
        const double xb = rb[i] - mean;
        num += xa * xb;
        da2 += xa * xa;
        db2 += xb * xb;
    }
    const double denom = std::sqrt(da2 * db2);
    if (!(denom > 0.0)) return 0.0;
    return std::clamp(num / denom, -1.0, 1.0);
}

// ---------------------------------------------------------------------------
// sweep_thermal_weight_tradeoff
// ---------------------------------------------------------------------------

ThermalTradeoffSweepResult sweep_thermal_weight_tradeoff(
    const PlacerBoard& board,
    const std::vector<ThermalPartSpec>& part_specs,
    const std::vector<double>& thermal_weights,
    const FloorplanSpec& floorplan,
    const PlacerOptions& placer_options,
    const ThermalPlacementCopperModel& copper,
    const ThermalPlacementOptions& base_thermal_options) {
    ThermalTradeoffSweepResult res;
    res.simulated = true;
    res.disclaimer = kThermalDcDisclaimer;

    if (thermal_weights.empty()) {
        res.ok = false;
        res.error = "thermal_weights must not be empty";
        return res;
    }
    for (double w : thermal_weights) {
        if (!is_finite_nonneg(w)) {
            res.ok = false;
            res.error = "all thermal_weights must be finite and non-negative";
            return res;
        }
    }

    Box domain;
    if (!validate_placer_board(board, placer_options, &res.error) ||
        !validate_board_area(board, domain, res.error) ||
        !validate_copper_model(copper, res.error) ||
        !validate_thermal_options(base_thermal_options, res.error) ||
        !validate_part_specs(part_specs, res.error)) {
        res.ok = false;
        return res;
    }
    if (!floorplan.empty()) {
        const FloorplanFeasibilityResult feas =
            check_floorplan_feasibility(board, floorplan, placer_options);
        if (!feas.ok) {
            res.ok = false;
            res.error = feas.diagnostics.empty() ? "floorplan feasibility check failed"
                                                 : feas.diagnostics.front().detail;
            return res;
        }
    }

    const std::vector<std::size_t> canon_to_orig = build_canonical_part_order(board);
    const std::vector<const ThermalPartSpec*> matched =
        match_specs_canonical(board, canon_to_orig, part_specs);
    bool any_positive_power = false;
    bool any_limited = false;
    for (const ThermalPartSpec* sp : matched) {
        if (sp != nullptr && sp->power_w > 0.0) any_positive_power = true;
        if (sp != nullptr && sp->temp_limit_c.has_value()) any_limited = true;
    }

    ThermalPlacementKernel shared_kernel;
    if (any_positive_power) {
        shared_kernel = build_thermal_placement_kernel(board, copper, base_thermal_options);
        if (!shared_kernel.ok) {
            res.ok = false;
            res.error = shared_kernel.error;
            return res;
        }
    }
    const PlacerResult base_placer = place_board(board, floorplan, placer_options);

    auto primary_rise = [&](const ThermalPlacementResult& r) -> double {
        return any_limited ? r.report.final_peak_limited_rise_c : r.report.final_peak_rise_c;
    };

    auto cand_obj = [&](const ThermalPlacementResult& r, double w) -> double {
        return base_thermal_options.wirelength_weight * (r.report.hpwl_um * 1e-3) +
               w * r.report.final_thermal_penalty;
    };

    // Compare two legal candidates at thermal weight w: lower combined objective wins,
    // with deterministic tie-breaks favoring lower limited rise, lower peak rise, then lower HPWL.
    auto cand_better = [&](const ThermalPlacementResult& a,
                           const ThermalPlacementResult& b,
                           double w) -> bool {
        const double oa = cand_obj(a, w);
        const double ob = cand_obj(b, w);
        if (std::abs(oa - ob) > kEps) return oa < ob;
        if (std::abs(a.report.final_peak_limited_rise_c - b.report.final_peak_limited_rise_c) > kEps) {
            return a.report.final_peak_limited_rise_c < b.report.final_peak_limited_rise_c;
        }
        if (std::abs(a.report.final_peak_rise_c - b.report.final_peak_rise_c) > kEps) {
            return a.report.final_peak_rise_c < b.report.final_peak_rise_c;
        }
        return a.report.hpwl_um < b.report.hpwl_um - kCoordEps;
    };

    res.points.reserve(thermal_weights.size());
    bool all_ok = true;
    bool have_prev = false;
    double prev_w = -1.0;
    ThermalPlacementResult prev_run;

    for (double w : thermal_weights) {
        ThermalPlacementOptions opt = base_thermal_options;
        opt.thermal_weight = w;

        ThermalPlacementResult chosen;
        if (!any_positive_power || w == 0.0) {
            chosen = place_board_with_thermals(
                board, part_specs, floorplan, placer_options, copper, opt);
        } else {
            ThermalPlacementResult cold = refine_from_start_board(
                board, base_placer.board, base_placer.report, base_placer.ok,
                domain, canon_to_orig, part_specs, floorplan, placer_options,
                copper, opt, shared_kernel);

            if (have_prev && prev_run.ok && prev_run.report.legality.ok && w > prev_w) {
                // Warm-start from the previous weight's legal placement as well as cold-starting
                // from item 46's baseline so higher weights never get trapped in a hotter local
                // minimum than a lower weight already solved.
                ThermalPlacementResult warm = refine_from_start_board(
                    board, prev_run.board, base_placer.report, base_placer.ok,
                    domain, canon_to_orig, part_specs, floorplan, placer_options,
                    copper, opt, shared_kernel);

                // Also consider carrying forward prev_run unchanged at weight w (exact legal
                // fallback if neither refinement improved the exact full-solver objective).
                ThermalPlacementResult carry = prev_run;
                carry.report.thermal_weight = w;

                const double prev_rise = primary_rise(prev_run);
                std::vector<const ThermalPlacementResult*> pool;
                if (warm.ok && warm.report.legality.ok) pool.push_back(&warm);
                if (cold.ok && cold.report.legality.ok) pool.push_back(&cold);
                pool.push_back(&carry);

                // Prefer candidates on the monotone Pareto frontier (primary rise <= prev_rise)
                // when sweeping upward in thermal weight.
                const ThermalPlacementResult* best_ptr = nullptr;
                for (const ThermalPlacementResult* cand : pool) {
                    if (primary_rise(*cand) > prev_rise + kEps) continue;
                    if (best_ptr == nullptr || cand_better(*cand, *best_ptr, w)) {
                        best_ptr = cand;
                    }
                }
                if (best_ptr == nullptr) {
                    best_ptr = &carry;
                }
                chosen = *best_ptr;
            } else {
                chosen = std::move(cold);
            }
        }

        ThermalTradeoffPoint pt;
        pt.thermal_weight = w;
        pt.ok = chosen.ok;
        pt.legal = chosen.report.legality.ok;
        pt.simulated = true;
        pt.hpwl_um = chosen.report.hpwl_um;
        pt.peak_all_rise_c = chosen.report.final_peak_rise_c;
        pt.peak_limited_rise_c = chosen.report.final_peak_limited_rise_c;
        pt.kernel_vs_full_max_err_c = chosen.report.kernel_vs_full_max_err_c;
        pt.deterministic_hash = chosen.report.deterministic_hash;
        for (const auto& pe : chosen.report.parts) {
            pt.max_margin_violation_c = std::max(pt.max_margin_violation_c, pe.margin_violation_c);
        }
        if (!chosen.ok) {
            all_ok = false;
            if (res.error.empty()) res.error = chosen.report.error;
        }
        res.points.push_back(pt);

        if (chosen.ok && chosen.report.legality.ok) {
            prev_run = std::move(chosen);
            prev_w = w;
            have_prev = true;
        }
    }

    res.ok = all_ok;
    return res;
}

// ---------------------------------------------------------------------------
// evaluate_kernel_ranking_correlation (N >= 20 candidate benchmark)
// ---------------------------------------------------------------------------

ThermalRankingCorrelationResult evaluate_kernel_ranking_correlation(
    const PlacerBoard& board,
    const std::vector<ThermalPartSpec>& part_specs,
    const FloorplanSpec& floorplan,
    const PlacerOptions& placer_options,
    const ThermalPlacementCopperModel& copper,
    const ThermalPlacementOptions& thermal_options,
    int num_candidates,
    std::uint64_t seed) {
    ThermalRankingCorrelationResult res;
    res.simulated = true;
    res.disclaimer = kThermalDcDisclaimer;

    if (num_candidates < 2) {
        res.ok = false;
        res.error = "num_candidates must be at least 2";
        return res;
    }

    Box domain;
    if (!validate_placer_board(board, placer_options, &res.error) ||
        !validate_board_area(board, domain, res.error) ||
        !validate_copper_model(copper, res.error) ||
        !validate_thermal_options(thermal_options, res.error) ||
        !validate_part_specs(part_specs, res.error)) {
        res.ok = false;
        return res;
    }

    const ThermalPlacementKernel kernel =
        build_thermal_placement_kernel(board, copper, thermal_options);
    if (!kernel.ok) {
        res.ok = false;
        res.error = kernel.error;
        return res;
    }

    // Obtain a legal baseline placement to perturb deterministically.
    PlacerBoard baseline = board;
    if (!verify_placement_legality(baseline, floorplan, placer_options, &board).ok) {
        const PlacerResult pr = place_board(board, floorplan, placer_options);
        if (!pr.ok) {
            res.ok = false;
            res.error = "failed to build legal baseline placement: " + pr.report.error;
            return res;
        }
        baseline = pr.board;
    }

    const std::vector<std::size_t> canon_to_orig = build_canonical_part_order(baseline);
    const std::vector<const ThermalPartSpec*> matched =
        match_specs_canonical(baseline, canon_to_orig, part_specs);
    const std::vector<std::uint8_t> movable_mask =
        classify_movable_mask(board, placer_options.mode, &floorplan, placer_options.fiducials_mode);

    std::vector<std::size_t> movable_orig;
    for (std::size_t ci = 0; ci < canon_to_orig.size(); ++ci) {
        const std::size_t oi = canon_to_orig[ci];
        if (oi < movable_mask.size() && movable_mask[oi] && !is_global_fiducial_part(board.parts[oi])) {
            movable_orig.push_back(oi);
        }
    }

    bool any_limited = false;
    for (const ThermalPartSpec* sp : matched) {
        if (sp != nullptr && sp->temp_limit_c.has_value()) {
            any_limited = true;
            break;
        }
    }

    // Deterministically generate `num_candidates` diverse legal placements using SplitMix64.
    const double lx = domain.x1 - domain.x0;
    const double ly = domain.y1 - domain.y0;
    const double grid_um =
        (placer_options.placement_grid_um > kCoordEps) ? placer_options.placement_grid_um : 250.0;
    SplitMix64 rng(seed ^ 0x4852544845524dULL);

    std::vector<PlacerBoard> cand_boards;
    cand_boards.reserve(static_cast<std::size_t>(num_candidates));
    cand_boards.push_back(baseline);

    for (int c = 1; c < num_candidates; ++c) {
        PlacerBoard cand = baseline;
        if (!movable_orig.empty()) {
            // Relocate every movable part to a random legal position across the board.
            for (std::size_t pass = 0; pass < 2; ++pass) {
                for (std::size_t oi : movable_orig) {
                    const Vec2 saved = cand.parts[oi].pos_um;
                    for (int attempt = 0; attempt < 48; ++attempt) {
                        const double rx = domain.x0 + rng.next_unit() * lx;
                        const double ry = domain.y0 + rng.next_unit() * ly;
                        cand.parts[oi].pos_um = {
                            snap_to_grid(rx, domain.x0, grid_um),
                            snap_to_grid(ry, domain.y0, grid_um),
                        };
                        // Restore even a quick rejection on the last attempt.
                        if (quick_courtyard_screen(cand, oi, domain, placer_options) &&
                            verify_placement_legality(cand, floorplan, placer_options, &board).ok) {
                            break;
                        }
                        cand.parts[oi].pos_um = saved;
                    }
                }
            }
            // Also try a deterministic swap for extra variety.
            if (movable_orig.size() >= 2) {
                const std::size_t a = movable_orig[rng.next_index(movable_orig.size())];
                const std::size_t b = movable_orig[rng.next_index(movable_orig.size())];
                if (a != b) {
                    std::swap(cand.parts[a].pos_um, cand.parts[b].pos_um);
                    if (!verify_placement_legality(cand, floorplan, placer_options, &board).ok) {
                        std::swap(cand.parts[a].pos_um, cand.parts[b].pos_um);
                    }
                }
            }
        }
        cand_boards.push_back(std::move(cand));
    }

    // Score every candidate with both bare superposed kernel and item 45's full 3D solver.
    ThermalPlacementOptions single_opt = thermal_options;
    single_opt.threads = 1;

    const std::size_t nc = cand_boards.size();
    res.candidates.resize(nc);
    // Each worker needs a separate memory location for each result.
    std::vector<std::uint8_t> cand_ok(nc, 0);

    auto eval_cand_slice = [&](std::size_t b, std::size_t e) {
        for (std::size_t c = b; c < e; ++c) {
            const PlacerBoard& cb = cand_boards[c];
            const ThermalSuperpositionResult bare =
                evaluate_thermal_superposition(cb, part_specs, kernel, single_opt, nullptr);
            const FullSolveCorrection full = compute_full_solver_correction(
                cb, part_specs, kernel, copper, single_opt, static_cast<int>(c), 0);
            if (!bare.ok || !full.valid) continue;

            double kern_score = 0.0;
            double full_score = 0.0;
            for (std::size_t i = 0; i < bare.parts.size(); ++i) {
                if (any_limited && !bare.parts[i].limit_c.has_value()) continue;
                kern_score = std::max(kern_score, bare.parts[i].kernel_rise_c);
                full_score = std::max(full_score, full.full_rise_c[i]);
            }

            ThermalRankingCandidate rc;
            rc.candidate_index = static_cast<int>(c);
            rc.legal = verify_placement_legality(cb, floorplan, placer_options, &board).ok;
            rc.hpwl_um = compute_weighted_hpwl(cb);
            rc.kernel_score_c = kern_score;
            rc.full_solver_score_c = full_score;
            rc.max_part_abs_err_c = full.max_abs_error_c;
            rc.rms_part_err_c = full.rms_error_c;
            res.candidates[c] = rc;
            cand_ok[c] = 1;
        }
    };

    const int nt = std::min(thermal_options.threads, static_cast<int>(nc));
    if (nt <= 1 || nc < 2) {
        eval_cand_slice(0, nc);
    } else {
        std::vector<std::thread> workers;
        workers.reserve(static_cast<std::size_t>(nt - 1));
        const std::size_t chunk =
            (nc + static_cast<std::size_t>(nt) - 1) / static_cast<std::size_t>(nt);
        for (int t = 1; t < nt; ++t) {
            const std::size_t b = static_cast<std::size_t>(t) * chunk;
            const std::size_t e = std::min(nc, b + chunk);
            if (b < e) {
                workers.emplace_back([&, b, e]() { eval_cand_slice(b, e); });
            }
        }
        eval_cand_slice(0, std::min(nc, chunk));
        for (auto& w : workers) {
            w.join();
        }
    }

    std::vector<double> kern_scores;
    std::vector<double> full_scores;
    kern_scores.reserve(nc);
    full_scores.reserve(nc);
    double max_part_err = 0.0;
    double sum_rms2 = 0.0;
    double max_score_err = 0.0;

    for (std::size_t c = 0; c < nc; ++c) {
        if (!cand_ok[c]) {
            res.ok = false;
            res.error = "thermal evaluation failed on ranking candidate " + std::to_string(c);
            return res;
        }
        const auto& rc = res.candidates[c];
        kern_scores.push_back(rc.kernel_score_c);
        full_scores.push_back(rc.full_solver_score_c);
        max_part_err = std::max(max_part_err, rc.max_part_abs_err_c);
        sum_rms2 += rc.rms_part_err_c * rc.rms_part_err_c;
        max_score_err = std::max(max_score_err, std::abs(rc.full_solver_score_c - rc.kernel_score_c));
    }

    res.num_candidates = static_cast<int>(nc);
    res.spearman_rho = spearman_rank_correlation(kern_scores, full_scores);
    res.max_temp_error_c = max_part_err;
    res.rms_temp_error_c = std::sqrt(sum_rms2 / static_cast<double>(nc));
    res.max_score_error_c = max_score_err;
    res.ok = true;
    return res;
}

// ---------------------------------------------------------------------------
// Locale-independent deterministic JSON serializers
// ---------------------------------------------------------------------------

std::string ThermalPlacementReport::to_json() const {
    std::ostringstream os;
    os.imbue(std::locale::classic());

    os << "{\n";
    os << "  \"schema_version\": " << schema_version << ",\n";
    os << "  \"ok\": " << (ok ? "true" : "false") << ",\n";
    os << "  \"simulated\": " << (simulated ? "true" : "false") << ",\n";
    os << "  \"used_zero_power_fast_path\": " << (used_zero_power_fast_path ? "true" : "false") << ",\n";
    os << "  \"error\": " << json_escape(error) << ",\n";
    os << "  \"disclaimer\": " << json_escape(disclaimer) << ",\n";

    os << "  \"film_coeff_w_m2k\": ";
    write_json_double(os, film_coeff_w_m2k);
    os << ",\n";
    os << "  \"ambient_temp_c\": ";
    write_json_double(os, ambient_temp_c);
    os << ",\n";
    os << "  \"wirelength_weight\": ";
    write_json_double(os, wirelength_weight);
    os << ",\n";
    os << "  \"thermal_weight\": ";
    write_json_double(os, thermal_weight);
    os << ",\n";
    os << "  \"threads\": " << threads << ",\n";

    os << "  \"initial_hpwl_um\": ";
    write_json_double(os, initial_hpwl_um);
    os << ",\n";
    os << "  \"hpwl_um\": ";
    write_json_double(os, hpwl_um);
    os << ",\n";
    os << "  \"initial_peak_rise_c\": ";
    write_json_double(os, initial_peak_rise_c);
    os << ",\n";
    os << "  \"final_peak_rise_c\": ";
    write_json_double(os, final_peak_rise_c);
    os << ",\n";
    os << "  \"initial_peak_limited_rise_c\": ";
    write_json_double(os, initial_peak_limited_rise_c);
    os << ",\n";
    os << "  \"final_peak_limited_rise_c\": ";
    write_json_double(os, final_peak_limited_rise_c);
    os << ",\n";
    os << "  \"initial_thermal_penalty\": ";
    write_json_double(os, initial_thermal_penalty);
    os << ",\n";
    os << "  \"final_thermal_penalty\": ";
    write_json_double(os, final_thermal_penalty);
    os << ",\n";

    os << "  \"kernel_vs_full_max_err_c\": ";
    write_json_double(os, kernel_vs_full_max_err_c);
    os << ",\n";
    os << "  \"kernel_vs_full_rms_err_c\": ";
    write_json_double(os, kernel_vs_full_rms_err_c);
    os << ",\n";
    os << "  \"full_solves_run\": " << full_solves_run << ",\n";
    os << "  \"thermal_passes_run\": " << thermal_passes_run << ",\n";
    os << "  \"moves_accepted\": " << moves_accepted << ",\n";
    os << "  \"swaps_accepted\": " << swaps_accepted << ",\n";
    os << "  \"rotations_accepted\": " << rotations_accepted << ",\n";
    os << "  \"deterministic_hash\": " << json_escape(hex_u64(deterministic_hash)) << ",\n";
    os << "  \"legal\": " << (legality.ok ? "true" : "false") << ",\n";

    os << "  \"parts\": [\n";
    for (std::size_t i = 0; i < parts.size(); ++i) {
        const auto& p = parts[i];
        os << "    {\"ref\": " << json_escape(p.ref)
           << ", \"side\": " << json_escape(placer_side_name(p.side))
           << ", \"simulated\": " << (p.simulated ? "true" : "false")
           << ", \"x_um\": ";
        write_json_double(os, p.pos_um.x);
        os << ", \"y_um\": ";
        write_json_double(os, p.pos_um.y);
        os << ", \"power_w\": ";
        write_json_double(os, p.power_w);
        os << ", \"kernel_rise_c\": ";
        write_json_double(os, p.kernel_rise_c);
        os << ", \"predicted_rise_c\": ";
        write_json_double(os, p.predicted_rise_c);
        os << ", \"full_solver_rise_c\": ";
        write_json_double(os, p.full_solver_rise_c);
        if (p.package) os << ", \"package\": " << p.package->to_json();
        os << ", \"limit_c\": ";
        if (p.limit_c.has_value()) {
            write_json_double(os, *p.limit_c);
        } else {
            os << "null";
        }
        os << ", \"margin_violation_c\": ";
        write_json_double(os, p.margin_violation_c);
        os << "}" << (i + 1 < parts.size() ? "," : "") << "\n";
    }
    os << "  ]";
    if (contacts_report.has_value()) {
        os << ",\n  \"thermal_contacts\": " << contacts_report->to_json() << "\n";
    } else {
        os << "\n";
    }
    os << "}\n";
    return os.str();
}

std::string ThermalTradeoffSweepResult::to_json() const {
    std::ostringstream os;
    os.imbue(std::locale::classic());
    os << "{\n";
    os << "  \"ok\": " << (ok ? "true" : "false") << ",\n";
    os << "  \"simulated\": " << (simulated ? "true" : "false") << ",\n";
    os << "  \"error\": " << json_escape(error) << ",\n";
    os << "  \"disclaimer\": " << json_escape(disclaimer) << ",\n";
    os << "  \"points\": [\n";
    for (std::size_t i = 0; i < points.size(); ++i) {
        const auto& p = points[i];
        os << "    {\"thermal_weight\": ";
        write_json_double(os, p.thermal_weight);
        os << ", \"ok\": " << (p.ok ? "true" : "false")
           << ", \"legal\": " << (p.legal ? "true" : "false")
           << ", \"simulated\": " << (p.simulated ? "true" : "false")
           << ", \"hpwl_um\": ";
        write_json_double(os, p.hpwl_um);
        os << ", \"peak_all_rise_c\": ";
        write_json_double(os, p.peak_all_rise_c);
        os << ", \"peak_limited_rise_c\": ";
        write_json_double(os, p.peak_limited_rise_c);
        os << ", \"max_margin_violation_c\": ";
        write_json_double(os, p.max_margin_violation_c);
        os << ", \"kernel_vs_full_max_err_c\": ";
        write_json_double(os, p.kernel_vs_full_max_err_c);
        os << ", \"deterministic_hash\": " << json_escape(hex_u64(p.deterministic_hash))
           << "}" << (i + 1 < points.size() ? "," : "") << "\n";
    }
    os << "  ]\n";
    os << "}\n";
    return os.str();
}

std::string ThermalRankingCorrelationResult::to_json() const {
    std::ostringstream os;
    os.imbue(std::locale::classic());
    os << "{\n";
    os << "  \"ok\": " << (ok ? "true" : "false") << ",\n";
    os << "  \"simulated\": " << (simulated ? "true" : "false") << ",\n";
    os << "  \"error\": " << json_escape(error) << ",\n";
    os << "  \"disclaimer\": " << json_escape(disclaimer) << ",\n";
    os << "  \"num_candidates\": " << num_candidates << ",\n";
    os << "  \"spearman_rho\": ";
    write_json_double(os, spearman_rho);
    os << ",\n";
    os << "  \"max_temp_error_c\": ";
    write_json_double(os, max_temp_error_c);
    os << ",\n";
    os << "  \"rms_temp_error_c\": ";
    write_json_double(os, rms_temp_error_c);
    os << ",\n";
    os << "  \"max_score_error_c\": ";
    write_json_double(os, max_score_error_c);
    os << ",\n";
    os << "  \"candidates\": [\n";
    for (std::size_t i = 0; i < candidates.size(); ++i) {
        const auto& c = candidates[i];
        os << "    {\"index\": " << c.candidate_index
           << ", \"legal\": " << (c.legal ? "true" : "false")
           << ", \"hpwl_um\": ";
        write_json_double(os, c.hpwl_um);
        os << ", \"kernel_score_c\": ";
        write_json_double(os, c.kernel_score_c);
        os << ", \"full_solver_score_c\": ";
        write_json_double(os, c.full_solver_score_c);
        os << ", \"max_part_abs_err_c\": ";
        write_json_double(os, c.max_part_abs_err_c);
        os << ", \"rms_part_err_c\": ";
        write_json_double(os, c.rms_part_err_c);
        os << "}" << (i + 1 < candidates.size() ? "," : "") << "\n";
    }
    os << "  ]\n";
    os << "}\n";
    return os.str();
}

}  // namespace kr
