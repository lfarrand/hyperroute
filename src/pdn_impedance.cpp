// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#include "kr/pdn_impedance.hpp"

#include "board_shapes.hpp"
#include "pdn_ports.hpp"
#include "strict_json.hpp"
#include "kr/commutation_loop.hpp"
#include "kr/current_infer.hpp"
#include "kr/decoupling_names.hpp"
#include "kr/geometry.hpp"

#include <algorithm>
#include <cctype>
#include <charconv>
#include "kr/portable_from_chars.hpp"
#include <cmath>
#include <cstdio>
#include <iomanip>
#include <limits>
#include <locale>
#include <map>
#include <queue>
#include <set>
#include <sstream>
#include <stdexcept>
#include <tuple>
#include <utility>

namespace kr {
namespace {

constexpr double kPi = 3.14159265358979323846;
constexpr double kMu0 = 4.0 * kPi * 1e-7;          // H/m
constexpr double kMu0NhPerMm = 4.0 * kPi * 1e-1;   // nH/mm
constexpr double kEps0 = 8.8541878128e-12;         // F/m
constexpr double kC0 = 2.99792458e8;               // m/s
constexpr double kCopperRhoOhmM = 1.724e-8;        // Annealed copper at 20 C
constexpr double kConnectTolUm = 5.0;
constexpr double kDefaultEr = 4.4;
constexpr double kDefaultBoardThicknessMm = 1.6;
constexpr double kDefaultViaDrillMm = 0.3;

const char* kKillCriterionNote =
    "Relative comparison only with no pass or fail verdict: no published measured board "
    "with a complete stackup, part list and impedance curve was available for hardware "
    "correlation (plan item 343 kill criterion).";

std::vector<std::string> default_model_limits() {
    return {
        "No IC package model (leadframe, BGA balls and package substrate parasitics are excluded).",
        "No on-die capacitance or on-die power grid impedance.",
        "No distributed power/ground plane cavity modes above the stated upper frequency limit "
        "(quarter-wave lumped limit).",
        kKillCriterionNote,
    };
}

std::string ascii_lower(std::string_view sv) {
    std::string out;
    out.reserve(sv.size());
    for (unsigned char c : sv) {
        if (c >= 'A' && c <= 'Z') out.push_back(static_cast<char>(c - 'A' + 'a'));
        else out.push_back(static_cast<char>(c));
    }
    return out;
}

std::string fmt_num(double v, int prec = 6) {
    if (!std::isfinite(v)) return "0";
    if (std::abs(v) < 1e-18) v = 0.0;
    std::ostringstream o;
    o.imbue(std::locale::classic());
    o << std::fixed << std::setprecision(prec) << v;
    std::string s = o.str();
    if (s.find('.') != std::string::npos) {
        s.erase(s.find_last_not_of('0') + 1);
        if (!s.empty() && s.back() == '.') s.pop_back();
    }
    return (s == "-0" || s.empty()) ? "0" : s;
}

std::string fmt_sci(double v, int prec = 9) {
    if (!std::isfinite(v)) return "0";
    if (std::abs(v) < 1e-30) return "0";
    std::ostringstream o;
    o.imbue(std::locale::classic());
    o << std::scientific << std::setprecision(prec) << v;
    return o.str();
}

std::string fmt_freq(double hz) {
    if (!std::isfinite(hz) || hz <= 0.0) return "0 Hz";
    if (hz >= 1.0e9) return fmt_num(hz * 1e-9, 3) + " GHz";
    if (hz >= 1.0e6) return fmt_num(hz * 1e-6, 3) + " MHz";
    if (hz >= 1.0e3) return fmt_num(hz * 1e-3, 3) + " kHz";
    return fmt_num(hz, 2) + " Hz";
}

std::string fmt_cap(double f) {
    if (!std::isfinite(f) || f <= 0.0) return "0 F";
    if (f >= 1.0e-3) return fmt_num(f * 1e3, 3) + " mF";
    if (f >= 1.0e-6) return fmt_num(f * 1e6, 3) + " uF";
    if (f >= 1.0e-9) return fmt_num(f * 1e9, 3) + " nF";
    return fmt_num(f * 1e12, 3) + " pF";
}

std::string json_escape(std::string_view s) {
    static constexpr char kHex[] = "0123456789abcdef";
    std::string out = "\"";
    out.reserve(s.size() + 2);
    for (const char ch : s) {
        const auto byte = static_cast<unsigned char>(ch);
        if (ch == '"' || ch == '\\') {
            out.push_back('\\');
            out.push_back(ch);
        } else if (ch == '\n') {
            out += "\\n";
        } else if (ch == '\r') {
            out += "\\r";
        } else if (ch == '\t') {
            out += "\\t";
        } else if (byte < 0x20) {
            out += "\\u00";
            out.push_back(kHex[byte >> 4]);
            out.push_back(kHex[byte & 0xF]);
        } else {
            out.push_back(ch);
        }
    }
    out.push_back('"');
    return out;
}

std::string html_escape(std::string_view s) {
    std::string out;
    out.reserve(s.size());
    for (const char ch : s) {
        switch (ch) {
            case '&': out += "&amp;"; break;
            case '<': out += "&lt;"; break;
            case '>': out += "&gt;"; break;
            case '"': out += "&quot;"; break;
            case '\'': out += "&#39;"; break;
            default: out.push_back(ch); break;
        }
    }
    return out;
}

std::string json_opt_num(const std::optional<double>& v, int prec = 6) {
    if (!v || !std::isfinite(*v)) return "null";
    return fmt_num(*v, prec);
}

std::string json_opt_str(std::string_view s) {
    return s.empty() ? "null" : json_escape(s);
}

void add_unique(std::vector<std::string>& vec, const std::string& item) {
    if (std::find(vec.begin(), vec.end(), item) == vec.end()) {
        vec.push_back(item);
    }
}

bool contains_token(std::string_view haystack, std::string_view needle) {
    std::size_t pos = 0;
    while ((pos = haystack.find(needle, pos)) != std::string_view::npos) {
        const bool left_ok = (pos == 0) || !std::isdigit(static_cast<unsigned char>(haystack[pos - 1]));
        const std::size_t end = pos + needle.size();
        const bool right_ok = (end == haystack.size()) || !std::isdigit(static_cast<unsigned char>(haystack[end]));
        if (left_ok && right_ok) return true;
        pos = end;
    }
    return false;
}

bool footprint_has_dnp_attr(const KiCadPcb& pcb, const KiCadFootprint& fp) {
    if (!pcb.root.is_list || fp.top_level_index >= pcb.root.size()) return false;
    const KiCadSExpr& node = pcb.root.items[fp.top_level_index];
    if (!node.is_list) return false;
    const auto* attr = node.find("attr");
    if (!attr || !attr->is_list) return false;
    for (std::size_t i = 1; i < attr->items.size(); ++i) {
        if (!attr->items[i].is_list && attr->items[i].atom == "dnp") return true;
    }
    return false;
}

// An invalid declaration still identifies a feedthrough. Keep it out of the shunt model.
std::optional<FeedthroughSpec> board_feedthrough(const KiCadPcb& pcb, const KiCadFootprint& fp) {
    if (fp.top_level_index >= pcb.root.size()) return {};
    const KiCadSExpr* field = nullptr;
    for (const auto* prop : pcb.root.items[fp.top_level_index].find_all("property")) {
        if (prop->size() < 2 || prop->items[1].atom != "HR_Feedthrough") continue;
        if (field || prop->size() < 3) return FeedthroughSpec{};
        field = prop;
    }
    if (!field) return {};
    using Kind = detail::JsonValue::Kind;
    detail::JsonValue root;
    std::string error;
    if (!detail::StrictJsonParser(field->items[2].atom).parse(root, error)) return FeedthroughSpec{};
    FeedthroughSpec spec;
    auto& p = spec.part;
    auto& s = spec.stack;
    const std::pair<const char*, double*> fields[] = {
        {"arm_h", &p.arm_h}, {"arm_ohm", &p.arm_ohm}, {"ground_h", &p.ground_h},
        {"esr_ohm", &p.esr_ohm}, {"capacitance_f", &p.capacitance_f}, {"rated_a", &p.rated_a},
        {"max_drop_v", &p.max_drop_v}, {"baseline_esl_h", &p.baseline_esl_h},
        {"baseline_esr_ohm", &p.baseline_esr_ohm}, {"via_h", &s.via_h},
        {"stub_h_per_mm", &s.stub_h_per_mm}, {"reference_width_mm", &s.reference_width_mm},
        {"shared_h", &s.shared_h}, {"dc_a", &spec.dc_a}
    };
    const auto& obj = root.obj_val;
    if (obj.size() != std::size(fields) + 2) return FeedthroughSpec{};
    for (const auto& [name, dest] : fields) {
        const auto it = obj.find(name);
        if (it == obj.end() || it->second.kind != Kind::Number) return FeedthroughSpec{};
        *dest = it->second.num_val;
    }
    if (obj.contains("ground")) spec.ground = obj.at("ground").str_val;
    if (obj.contains("return_layer")) s.return_layer = obj.at("return_layer").str_val;
    return spec;
}

bool feedthrough_candidate(const KiCadFootprint& fp, const PartQueryKey& part, bool capacitor) {
    if (fp.pads.size() != 4 && !capacitor) return false;
    const auto name = ascii_lower(part.footprint_name + " " + part.mpn + " " + part.value);
    if (name.find("nfm") != std::string::npos || name.find("x2y") != std::string::npos ||
        name.find("feedthrough") != std::string::npos) return true;
    if (!capacitor || fp.pads.size() != 4) return false;
    std::vector<Vec2> ground, line;
    for (const auto& pad : fp.pads)
        (is_canonical_ground_net(pad.net_name) ? ground : line).push_back(pad.position_um);
    return ground.size() == 2 && segments_intersect(ground[0], ground[1], line[0], line[1]);
}

bool zone_is_teardrop(const KiCadPcb& pcb, const KiCadZone& z) {
    if (z.name == "$teardrop_padvia$") return true;
    if (z.top_level_index > 0 && z.top_level_index < pcb.root.size()) {
        const auto& znode = pcb.root.items[z.top_level_index];
        if (const auto* attr = znode.find("attr"); attr && attr->find("teardrop")) return true;
    }
    return false;
}

double polygon_area_mm2(const std::vector<Vec2>& pts_um) {
    if (pts_um.size() < 3) return 0.0;
    double area2 = 0.0;
    for (std::size_t i = 0; i < pts_um.size(); ++i) {
        const Vec2& a = pts_um[i];
        const Vec2& b = pts_um[(i + 1) % pts_um.size()];
        area2 += a.x * b.y - b.x * a.y;
    }
    return std::abs(area2) * 0.5 * 1e-6;
}

bool point_in_or_on_poly(Vec2 p, const Shape& poly, double tol_um) {
    if (point_in_shape(p, poly)) return true;
    return dist_point_shape(p, poly) <= tol_um;
}

// Compute dielectric height (mm) and weighted epsilon_r between two copper layers.
struct LayerPairDielectric {
    double height_mm = kDefaultBoardThicknessMm;
    double epsilon_r = kDefaultEr;
    std::string source = "default_assumption";
};

LayerPairDielectric resolve_layer_pair_dielectric(const KiCadPcb& pcb,
                                                  std::string_view layer_a,
                                                  std::string_view layer_b,
                                                  double default_cu_um) {
    LayerPairDielectric out;
    if (layer_a == layer_b) {
        out.height_mm = 0.0;
        out.source = "same_layer";
        return out;
    }
    const auto plies = pcb.stackup.dielectrics_between(layer_a, layer_b);
    if (!plies.empty()) {
        double h_um = 0.0;
        double inv_er_sum = 0.0;
        bool all_h = true;
        bool all_er = true;
        for (const StackupDielectricLayer* ply : plies) {
            if (!ply || !ply->thickness_um || *ply->thickness_um <= 0.0) {
                all_h = false;
                break;
            }
            h_um += *ply->thickness_um;
            if (ply->epsilon_r && *ply->epsilon_r > 0.0) {
                inv_er_sum += (*ply->thickness_um) / (*ply->epsilon_r);
            } else {
                all_er = false;
            }
        }
        if (all_h && h_um > 0.0) {
            // Series-capacitor effective permittivity across dielectric plies.
            out.height_mm = h_um * 1e-3;
            out.epsilon_r = (all_er && inv_er_sum > 0.0) ? (h_um / inv_er_sum) : kDefaultEr;
            out.source = all_er ? "stackup" : "stackup_height_default_er";
            return out;
        }
    }
    const auto copper_names = pcb.copper_layer_names();
    if (pcb.stackup.board_thickness_um && *pcb.stackup.board_thickness_um > 0.0 &&
        copper_names.size() >= 2) {
        const auto ita = std::find(copper_names.begin(), copper_names.end(), layer_a);
        const auto itb = std::find(copper_names.begin(), copper_names.end(), layer_b);
        if (ita != copper_names.end() && itb != copper_names.end()) {
            const double span = static_cast<double>(std::abs(itb - ita));
            const double total = static_cast<double>(copper_names.size() - 1);
            const double usable_um = std::max(50.0, *pcb.stackup.board_thickness_um - 2.0 * default_cu_um);
            out.height_mm = (usable_um * (span / total)) * 1e-3;
            out.epsilon_r = kDefaultEr;
            out.source = "board_thickness_fallback";
            return out;
        }
    }
    out.height_mm = kDefaultBoardThicknessMm;
    out.epsilon_r = kDefaultEr;
    out.source = "default_assumption";
    return out;
}

double copper_thickness_mm(const KiCadPcb& pcb, std::string_view layer, double default_cu_um) {
    if (const auto* cu = pcb.stackup.find_copper(layer); cu && cu->thickness_um && *cu->thickness_um > 0.0) {
        return *cu->thickness_um * 1e-3;
    }
    return std::max(default_cu_um, 1.0) * 1e-3;
}

// Compute board bounding box span (mm) from Edge.Cuts or copper extents.
double compute_board_max_span_mm(const KiCadPcb& pcb) {
    double x0 = std::numeric_limits<double>::infinity();
    double y0 = std::numeric_limits<double>::infinity();
    double x1 = -std::numeric_limits<double>::infinity();
    double y1 = -std::numeric_limits<double>::infinity();
    auto expand = [&](Vec2 p) {
        x0 = std::min(x0, p.x);
        y0 = std::min(y0, p.y);
        x1 = std::max(x1, p.x);
        y1 = std::max(y1, p.y);
    };
    const detail::EdgeCuts ec = detail::read_edge_cuts(pcb);
    for (const auto& pt : ec.outline) expand(pt);
    for (const auto& seg : ec.segments) {
        expand(seg.a);
        expand(seg.b);
    }
    if (!std::isfinite(x0)) {
        for (const auto& fp : pcb.footprints) {
            expand(fp.position_um);
            for (const auto& pad : fp.pads) expand(pad.position_um);
        }
        for (const auto& seg : pcb.segments) {
            expand(seg.start_um);
            expand(seg.end_um);
        }
    }
    if (!std::isfinite(x0)) return 50.0;
    const double dx_mm = std::max(0.0, (x1 - x0) * 1e-3);
    const double dy_mm = std::max(0.0, (y1 - y0) * 1e-3);
    const double span = std::max(dx_mm, dy_mm);
    return (span > 1.0) ? span : 50.0;
}

struct FilledZonePoly {
    std::string layer;
    std::string net_name;
    std::vector<Vec2> pts_um;
    Shape shape;
    double area_mm2 = 0.0;
    double x0_um = 0.0;
    double y0_um = 0.0;
    double x1_um = 0.0;
    double y1_um = 0.0;
};

std::vector<FilledZonePoly> collect_filled_zones(const KiCadPcb& pcb, std::string_view net_name) {
    std::vector<FilledZonePoly> out;
    for (const auto& z : pcb.zones) {
        if (z.is_keepout || z.net_name != net_name || zone_is_teardrop(pcb, z)) continue;
        for (const auto& fp : z.filled_polygons) {
            if (fp.pts_um.size() < 3) continue;
            FilledZonePoly item;
            item.layer = !fp.layer.empty() ? fp.layer : (!z.layers.empty() ? z.layers.front() : "");
            item.net_name = z.net_name;
            item.pts_um = fp.pts_um;
            item.shape = Shape::polygon(fp.pts_um);
            item.area_mm2 = polygon_area_mm2(fp.pts_um);
            item.x0_um = fp.pts_um.front().x;
            item.y0_um = fp.pts_um.front().y;
            item.x1_um = item.x0_um;
            item.y1_um = item.y0_um;
            for (const auto& p : fp.pts_um) {
                item.x0_um = std::min(item.x0_um, p.x);
                item.y0_um = std::min(item.y0_um, p.y);
                item.x1_um = std::max(item.x1_um, p.x);
                item.y1_um = std::max(item.y1_um, p.y);
            }
            if (item.area_mm2 > 0.1) out.push_back(std::move(item));
        }
    }
    return out;
}

// Estimate overlap area (mm^2) between two sets of filled zone polygons on different layers
// using deterministic grid sampling inside bounding-box intersection.
double estimate_zone_overlap_mm2(const std::vector<FilledZonePoly>& a_polys,
                                 const std::vector<FilledZonePoly>& b_polys,
                                 double& out_max_span_mm) {
    double total_area = 0.0;
    double ox0 = std::numeric_limits<double>::infinity();
    double oy0 = std::numeric_limits<double>::infinity();
    double ox1 = -std::numeric_limits<double>::infinity();
    double oy1 = -std::numeric_limits<double>::infinity();

    for (const auto& a : a_polys) {
        for (const auto& b : b_polys) {
            const double ix0 = std::max(a.x0_um, b.x0_um);
            const double iy0 = std::max(a.y0_um, b.y0_um);
            const double ix1 = std::min(a.x1_um, b.x1_um);
            const double iy1 = std::min(a.y1_um, b.y1_um);
            if (ix1 <= ix0 + 10.0 || iy1 <= iy0 + 10.0) continue;
            constexpr int kGridN = 24;
            const double dx = (ix1 - ix0) / static_cast<double>(kGridN);
            const double dy = (iy1 - iy0) / static_cast<double>(kGridN);
            int hits = 0;
            for (int gx = 0; gx < kGridN; ++gx) {
                const double x = ix0 + (static_cast<double>(gx) + 0.5) * dx;
                for (int gy = 0; gy < kGridN; ++gy) {
                    const double y = iy0 + (static_cast<double>(gy) + 0.5) * dy;
                    const Vec2 pt{x, y};
                    if (point_in_shape(pt, a.shape) && point_in_shape(pt, b.shape)) {
                        ++hits;
                        ox0 = std::min(ox0, x);
                        oy0 = std::min(oy0, y);
                        ox1 = std::max(ox1, x);
                        oy1 = std::max(oy1, y);
                    }
                }
            }
            if (hits > 0) {
                const double cell_mm2 = (dx * 1e-3) * (dy * 1e-3);
                total_area += static_cast<double>(hits) * cell_mm2;
            }
        }
    }
    if (std::isfinite(ox0) && ox1 > ox0 && oy1 > oy0) {
        out_max_span_mm = std::max((ox1 - ox0) * 1e-3, (oy1 - oy0) * 1e-3);
    } else {
        out_max_span_mm = 0.0;
    }
    return total_area;
}

PdnPlanePairModel build_plane_pair_model(const KiCadPcb& pcb,
                                         std::string_view rail_net,
                                         std::string_view return_net,
                                         double default_cu_um) {
    PdnPlanePairModel model;
    const auto rail_zones = collect_filled_zones(pcb, rail_net);
    const auto ret_zones = collect_filled_zones(pcb, return_net);
    const double board_span_mm = compute_board_max_span_mm(pcb);

    // Group filled zones by copper layer.
    std::map<std::string, std::vector<FilledZonePoly>> rail_by_layer;
    for (const auto& z : rail_zones) rail_by_layer[z.layer].push_back(z);
    std::map<std::string, std::vector<FilledZonePoly>> ret_by_layer;
    for (const auto& z : ret_zones) ret_by_layer[z.layer].push_back(z);

    double best_cap_f = 0.0;
    for (const auto& [r_layer, r_list] : rail_by_layer) {
        for (const auto& [g_layer, g_list] : ret_by_layer) {
            if (r_layer == g_layer) continue;
            double span_mm = 0.0;
            const double area_mm2 = estimate_zone_overlap_mm2(r_list, g_list, span_mm);
            if (area_mm2 <= 1.0) continue;
            const LayerPairDielectric diel = resolve_layer_pair_dielectric(pcb, r_layer, g_layer, default_cu_um);
            if (diel.height_mm <= 0.0) continue;
            const double area_m2 = area_mm2 * 1e-6;
            const double h_m = diel.height_mm * 1e-3;
            const double cap_f = kEps0 * diel.epsilon_r * area_m2 / h_m;
            if (cap_f > best_cap_f) {
                best_cap_f = cap_f;
                model.present = true;
                model.supply_layer = r_layer;
                model.return_layer = g_layer;
                model.overlap_area_mm2 = area_mm2;
                model.max_span_mm = (span_mm > 1.0) ? span_mm : board_span_mm;
                model.dielectric_height_mm = diel.height_mm;
                model.epsilon_r = diel.epsilon_r;
                model.dielectric_source = diel.source;
                model.capacitance_f = cap_f;
                // Plane spreading inductance coefficient: mu_0 * h / (2 * pi) in H.
                model.spreading_inductance_per_ln_h = (kMu0 * h_m) / (2.0 * kPi);
                // Small physical copper sheet ESR floor for plane pair.
                const double t_m = copper_thickness_mm(pcb, r_layer, default_cu_um) * 1e-3;
                model.esr_ohm = std::max(1e-4, 2.0 * kCopperRhoOhmM / std::max(t_m, 1e-6));
            }
        }
    }

    if (!model.present) {
        model.max_span_mm = board_span_mm;
        const auto cu_layers = pcb.copper_layer_names();
        if (cu_layers.size() >= 2) {
            const LayerPairDielectric diel =
                resolve_layer_pair_dielectric(pcb, cu_layers.front(), cu_layers[1], default_cu_um);
            model.dielectric_height_mm = diel.height_mm;
            model.epsilon_r = diel.epsilon_r;
            model.dielectric_source = diel.source;
        }
        // Record return plane layer if ground pour exists even without a supply plane.
        double best_ret_area = 0.0;
        for (const auto& [g_layer, g_list] : ret_by_layer) {
            double area = 0.0;
            for (const auto& z : g_list) area += z.area_mm2;
            if (area > best_ret_area) {
                best_ret_area = area;
                model.return_layer = g_layer;
            }
        }
    }

    // First plane half-wave cavity mode: f_10 = c0 / (2 * L_max * sqrt(er)).
    // Quarter-wave lumped validity limit: f_qw = f_10 / 2 = c0 / (4 * L_max * sqrt(er)).
    const double span_m = std::max(model.max_span_mm, 1.0) * 1e-3;
    const double vp = kC0 / std::sqrt(std::max(model.epsilon_r, 1.0));
    model.first_cavity_mode_hz = vp / (2.0 * span_m);
    model.quarter_wave_limit_hz = vp / (4.0 * span_m);
    return model;
}

// ---------------------------------------------------------------------------
// Deterministic single-net copper path graph for mounting & pin-to-cap paths
// ---------------------------------------------------------------------------

struct NetCopperNode {
    std::string layer;
    Vec2 pos_um;
};

struct NetCopperEdge {
    int to = -1;
    double length_mm = 0.0;
    double width_mm = 0.25;
    double r_ohm = 0.0;
    double l_h = 0.0;
    bool is_via = false;
    bool is_pour = false;
};

struct NetCopperGraph {
    std::string net_name;
    std::vector<NetCopperNode> nodes;
    std::vector<std::vector<NetCopperEdge>> adj;
    std::vector<FilledZonePoly> zones;
    std::optional<std::string> return_plane_layer;
    std::map<std::string, double> height_to_return_mm;

    int add_or_find_node(std::string_view layer, Vec2 pos_um) {
        for (std::size_t i = 0; i < nodes.size(); ++i) {
            if (nodes[i].layer == layer && norm(nodes[i].pos_um - pos_um) <= kConnectTolUm) {
                return static_cast<int>(i);
            }
        }
        const int id = static_cast<int>(nodes.size());
        nodes.push_back({std::string(layer), pos_um});
        adj.emplace_back();
        return id;
    }

    void add_edge(int u, int v, double len_mm, double w_mm, double r_ohm, double l_h,
                  bool is_via, bool is_pour) {
        if (u == v || u < 0 || v < 0) return;
        adj[static_cast<std::size_t>(u)].push_back({v, len_mm, w_mm, r_ohm, l_h, is_via, is_pour});
        adj[static_cast<std::size_t>(v)].push_back({u, len_mm, w_mm, r_ohm, l_h, is_via, is_pour});
    }
};

double track_dc_resistance_ohm(double length_mm, double width_mm, double thickness_mm) {
    const double area_m2 = std::max(width_mm * 1e-3, 1e-6) * std::max(thickness_mm * 1e-3, 1e-6);
    return kCopperRhoOhmM * (std::max(length_mm, 0.0) * 1e-3) / area_m2;
}

double via_dc_resistance_ohm(double height_mm, double drill_mm, double plating_mm = 0.025) {
    const double r_outer = std::max(drill_mm * 0.5, 0.05) * 1e-3;
    const double r_inner = std::max(r_outer - plating_mm * 1e-3, r_outer * 0.5);
    const double area_m2 = kPi * (r_outer * r_outer - r_inner * r_inner);
    return kCopperRhoOhmM * (std::max(height_mm, 0.0) * 1e-3) / std::max(area_m2, 1e-12);
}

NetCopperGraph build_net_copper_graph(const KiCadPcb& pcb,
                                      std::string_view net_name,
                                      std::string_view return_plane_layer,
                                      double default_cu_um) {
    NetCopperGraph g;
    g.net_name = std::string(net_name);
    g.zones = collect_filled_zones(pcb, net_name);
    if (!return_plane_layer.empty()) {
        g.return_plane_layer = std::string(return_plane_layer);
        for (const auto& layer : pcb.copper_layer_names()) {
            if (layer != return_plane_layer) {
                const auto d = resolve_layer_pair_dielectric(pcb, layer, return_plane_layer, default_cu_um);
                if (d.height_mm > 0.0) g.height_to_return_mm[layer] = d.height_mm;
            }
        }
    }

    auto layer_height_opt = [&](const std::string& layer) -> std::optional<double> {
        const auto it = g.height_to_return_mm.find(layer);
        if (it != g.height_to_return_mm.end()) return it->second;
        return std::nullopt;
    };

    const auto add_segment_edge = [&](Vec2 a_um, Vec2 b_um, const std::string& layer, double width_um) {
        const double len_mm = norm(b_um - a_um) * 1e-3;
        if (len_mm <= 1e-6) return;
        const double w_mm = std::max(width_um * 1e-3, 0.05);
        const double t_mm = copper_thickness_mm(pcb, layer, default_cu_um);
        const double r = track_dc_resistance_ohm(len_mm, w_mm, t_mm);
        const double l = estimate_pdn_track_inductance_h(len_mm, w_mm, layer_height_opt(layer), t_mm);
        const int u = g.add_or_find_node(layer, a_um);
        const int v = g.add_or_find_node(layer, b_um);
        g.add_edge(u, v, len_mm, w_mm, r, l, false, false);
    };

    // 1. Segments on net.
    for (const auto& seg : pcb.segments) {
        if (seg.net_name != net_name) continue;
        add_segment_edge(seg.start_um, seg.end_um, seg.layer, seg.width_um);
    }

    // 2. Arcs on net (approximated by chords).
    for (const auto& arc : pcb.arcs) {
        if (arc.net_name != net_name) continue;
        add_segment_edge(arc.start_um, arc.mid_um, arc.layer, arc.width_um);
        add_segment_edge(arc.mid_um, arc.end_um, arc.layer, arc.width_um);
    }

    // 3. Vias on net (connect spanning copper layers).
    const auto all_cu = pcb.copper_layer_names();
    for (const auto& via : pcb.vias) {
        if (via.net_name != net_name) continue;
        std::vector<std::string> layers;
        if (!via.start_layer.empty() && !via.end_layer.empty()) {
            const auto it0 = std::find(all_cu.begin(), all_cu.end(), via.start_layer);
            const auto it1 = std::find(all_cu.begin(), all_cu.end(), via.end_layer);
            if (it0 != all_cu.end() && it1 != all_cu.end()) {
                const auto lo = std::min(it0, it1);
                const auto hi = std::max(it0, it1);
                for (auto it = lo; it <= hi; ++it) layers.push_back(*it);
            } else {
                layers.push_back(via.start_layer);
                if (via.end_layer != via.start_layer) layers.push_back(via.end_layer);
            }
        } else {
            layers = all_cu;
        }
        const double drill_mm = (via.drill_um > 0.0) ? (via.drill_um * 1e-3) : kDefaultViaDrillMm;
        for (std::size_t i = 0; i + 1 < layers.size(); ++i) {
            const auto diel = resolve_layer_pair_dielectric(pcb, layers[i], layers[i + 1], default_cu_um);
            const double h_mm = std::max(diel.height_mm, 0.05);
            const auto est = estimate_single_via_inductance_nh(h_mm, drill_mm * 0.5);
            const double l_h = est.ok ? (est.inductance_nh * 1e-9) : (0.5e-9 * h_mm);
            const double r = via_dc_resistance_ohm(h_mm, drill_mm);
            const int u = g.add_or_find_node(layers[i], via.position_um);
            const int v = g.add_or_find_node(layers[i + 1], via.position_um);
            g.add_edge(u, v, h_mm, drill_mm, r, l_h, true, false);
        }
    }

    // 4. Pad centers on net (including THT cross-layer pad barrels).
    for (const auto& fp : pcb.footprints) {
        for (const auto& pad : fp.pads) {
            if (pad.net_name != net_name || !is_decoupling_copper_pad(pad)) continue;
            std::vector<std::string> pad_layers;
            if (pad.pad_type == "thru_hole") {
                pad_layers = all_cu;
            } else if (!pad.copper_layers.empty()) {
                pad_layers = pad.copper_layers;
            } else if (!fp.layer.empty()) {
                pad_layers.push_back(fp.layer);
            }
            const double pad_tol_um = std::max(pad.size_um.x, pad.size_um.y) * 0.5 + kConnectTolUm;
            std::vector<int> pad_layer_nodes;
            for (const auto& pl : pad_layers) {
                const int pid = g.add_or_find_node(pl, pad.position_um);
                pad_layer_nodes.push_back(pid);
                // Connect pad center to any nearby graph node on the same layer inside pad footprint.
                for (std::size_t ni = 0; ni < g.nodes.size(); ++ni) {
                    if (static_cast<int>(ni) == pid || g.nodes[ni].layer != pl) continue;
                    const double d_um = norm(g.nodes[ni].pos_um - pad.position_um);
                    if (d_um <= pad_tol_um) {
                        const double d_mm = d_um * 1e-3;
                        const double w_mm = std::max(std::min(pad.size_um.x, pad.size_um.y) * 1e-3, 0.2);
                        const double t_mm = copper_thickness_mm(pcb, pl, default_cu_um);
                        const double r = track_dc_resistance_ohm(d_mm, w_mm, t_mm);
                        const double l = (d_mm > 1e-4)
                                             ? estimate_pdn_track_inductance_h(d_mm, w_mm, layer_height_opt(pl), t_mm)
                                             : 0.0;
                        g.add_edge(pid, static_cast<int>(ni), d_mm, w_mm, r, l, false, false);
                    }
                }
            }
            if (pad.pad_type == "thru_hole" && pad_layer_nodes.size() >= 2) {
                const double drill_mm = (pad.drill_um > 0.0) ? (pad.drill_um * 1e-3) : 0.6;
                for (std::size_t i = 0; i + 1 < pad_layer_nodes.size(); ++i) {
                    const auto diel = resolve_layer_pair_dielectric(
                        pcb, pad_layers[i], pad_layers[i + 1], default_cu_um);
                    const double h_mm = std::max(diel.height_mm, 0.05);
                    const auto est = estimate_single_via_inductance_nh(h_mm, drill_mm * 0.5);
                    const double l_h = est.ok ? (est.inductance_nh * 1e-9) : (0.5e-9 * h_mm);
                    g.add_edge(pad_layer_nodes[i], pad_layer_nodes[i + 1], h_mm, drill_mm,
                               via_dc_resistance_ohm(h_mm, drill_mm), l_h, true, false);
                }
            }
        }
    }

    // 5. Filled zone pours: connect every node inside a filled polygon through a low-impedance
    //    plane-spreading hub node per zone polygon.
    for (const auto& z : g.zones) {
        std::vector<int> inside_nodes;
        for (std::size_t ni = 0; ni < g.nodes.size(); ++ni) {
            if (g.nodes[ni].layer != z.layer) continue;
            if (point_in_or_on_poly(g.nodes[ni].pos_um, z.shape, 25.0)) {
                inside_nodes.push_back(static_cast<int>(ni));
            }
        }
        if (inside_nodes.size() < 2) continue;
        // Connect pairs directly with plane spreading inductance (capped to star hub for large counts).
        const double h_mm = layer_height_opt(z.layer).value_or(0.2);
        const double l_per_ln = (kMu0 * (h_mm * 1e-3)) / (2.0 * kPi);
        const double t_m = copper_thickness_mm(pcb, z.layer, default_cu_um) * 1e-3;
        const double r_sheet = kCopperRhoOhmM / std::max(t_m, 1e-6);

        if (inside_nodes.size() <= 48) {
            for (std::size_t i = 0; i < inside_nodes.size(); ++i) {
                for (std::size_t j = i + 1; j < inside_nodes.size(); ++j) {
                    const int u = inside_nodes[i];
                    const int v = inside_nodes[j];
                    const double d_mm = norm(g.nodes[static_cast<std::size_t>(u)].pos_um -
                                             g.nodes[static_cast<std::size_t>(v)].pos_um) * 1e-3;
                    const double ratio = std::max(1.0, d_mm / 0.15);
                    const double l_h = l_per_ln * std::log(ratio);
                    const double r_ohm = (r_sheet / kPi) * std::log(ratio);
                    g.add_edge(u, v, d_mm, 5.0, r_ohm, l_h, false, true);
                }
            }
        } else {
            Vec2 centroid{0.0, 0.0};
            for (int id : inside_nodes) {
                centroid.x += g.nodes[static_cast<std::size_t>(id)].pos_um.x;
                centroid.y += g.nodes[static_cast<std::size_t>(id)].pos_um.y;
            }
            centroid.x /= static_cast<double>(inside_nodes.size());
            centroid.y /= static_cast<double>(inside_nodes.size());
            const int hub = static_cast<int>(g.nodes.size());
            g.nodes.push_back({z.layer, centroid});
            g.adj.emplace_back();
            for (int id : inside_nodes) {
                const double d_mm = norm(g.nodes[static_cast<std::size_t>(id)].pos_um - centroid) * 1e-3;
                const double ratio = std::max(1.0, d_mm / 0.15);
                const double l_h = 0.5 * l_per_ln * std::log(ratio);
                const double r_ohm = 0.5 * (r_sheet / kPi) * std::log(ratio);
                g.add_edge(id, hub, d_mm, 5.0, r_ohm, l_h, false, true);
            }
        }
    }

    return g;
}

struct CopperPathMetric {
    bool connected = false;
    double length_mm = 0.0;
    double track_length_mm = 0.0;
    double r_ohm = 0.0;
    double l_h = 0.0;
    int via_count = 0;
    bool ends_on_pour = false;
    Vec2 contact_um;
};

// Shortest-inductance deterministic Dijkstra on `g` from `src_nodes` to `dst_set`.
CopperPathMetric shortest_copper_path(const NetCopperGraph& g,
                                      const std::vector<int>& src_nodes,
                                      const std::set<int>& dst_set) {
    CopperPathMetric out;
    if (src_nodes.empty() || dst_set.empty()) return out;

    const std::size_t n = g.nodes.size();
    std::vector<double> best_l(n, std::numeric_limits<double>::infinity());
    std::vector<double> best_len(n, std::numeric_limits<double>::infinity());
    std::vector<int> parent(n, -1);
    std::vector<NetCopperEdge> pedge(n);

    struct State {
        double l_h = 0.0;
        double len_mm = 0.0;
        int node = -1;
        bool operator>(const State& o) const {
            if (std::abs(l_h - o.l_h) > 1e-18) return l_h > o.l_h;
            if (std::abs(len_mm - o.len_mm) > 1e-9) return len_mm > o.len_mm;
            return node > o.node;
        }
    };

    std::priority_queue<State, std::vector<State>, std::greater<State>> pq;
    for (int s : src_nodes) {
        if (s < 0 || static_cast<std::size_t>(s) >= n) continue;
        best_l[static_cast<std::size_t>(s)] = 0.0;
        best_len[static_cast<std::size_t>(s)] = 0.0;
        pq.push({0.0, 0.0, s});
    }

    int hit = -1;
    while (!pq.empty()) {
        const State cur = pq.top();
        pq.pop();
        const std::size_t u = static_cast<std::size_t>(cur.node);
        if (cur.l_h > best_l[u] + 1e-18) continue;
        if (dst_set.count(cur.node) > 0) {
            hit = cur.node;
            break;
        }
        for (const auto& e : g.adj[u]) {
            const double nl = cur.l_h + e.l_h;
            const double nlen = cur.len_mm + e.length_mm;
            const std::size_t v = static_cast<std::size_t>(e.to);
            if (nl + 1e-18 < best_l[v] ||
                (std::abs(nl - best_l[v]) <= 1e-18 && nlen + 1e-9 < best_len[v])) {
                best_l[v] = nl;
                best_len[v] = nlen;
                parent[v] = cur.node;
                pedge[v] = e;
                pq.push({nl, nlen, e.to});
            }
        }
    }

    if (hit < 0) return out;
    out.connected = true;
    out.contact_um = g.nodes[static_cast<std::size_t>(hit)].pos_um;
    int cur = hit;
    while (parent[static_cast<std::size_t>(cur)] >= 0) {
        const auto& e = pedge[static_cast<std::size_t>(cur)];
        out.length_mm += e.length_mm;
        if (!e.is_via && !e.is_pour) out.track_length_mm += e.length_mm;
        out.r_ohm += e.r_ohm;
        out.l_h += e.l_h;
        if (e.is_via) ++out.via_count;
        if (e.is_pour) out.ends_on_pour = true;
        cur = parent[static_cast<std::size_t>(cur)];
    }
    return out;
}

std::vector<int> find_pad_nodes(const NetCopperGraph& g,
                                const KiCadPcb& pcb,
                                const KiCadFootprint& fp,
                                const KiCadPad& pad) {
    std::vector<int> out;
    std::vector<std::string> pad_layers;
    if (pad.pad_type == "thru_hole") {
        pad_layers = pcb.copper_layer_names();
    } else if (!pad.copper_layers.empty()) {
        pad_layers = pad.copper_layers;
    } else if (!fp.layer.empty()) {
        pad_layers.push_back(fp.layer);
    }
    const double tol_um = std::max(pad.size_um.x, pad.size_um.y) * 0.5 + kConnectTolUm;
    for (std::size_t i = 0; i < g.nodes.size(); ++i) {
        if (std::find(pad_layers.begin(), pad_layers.end(), g.nodes[i].layer) == pad_layers.end()) continue;
        if (norm(g.nodes[i].pos_um - pad.position_um) <= tol_um) {
            out.push_back(static_cast<int>(i));
        }
    }
    return out;
}

std::set<int> find_zone_nodes(const NetCopperGraph& g, std::string_view layer = {}) {
    std::set<int> out;
    for (const auto& z : g.zones) {
        if (!layer.empty() && z.layer != layer) continue;
        for (std::size_t i = 0; i < g.nodes.size(); ++i) {
            if (g.nodes[i].layer != z.layer) continue;
            if (point_in_or_on_poly(g.nodes[i].pos_um, z.shape, 25.0)) {
                out.insert(static_cast<int>(i));
            }
        }
    }
    return out;
}

// Find nearest via on `net_name` within `max_dist_mm` of `pos_um`.
const KiCadVia* find_nearest_via(const KiCadPcb& pcb,
                                 std::string_view net_name,
                                 Vec2 pos_um,
                                 double max_dist_mm) {
    const KiCadVia* best = nullptr;
    double best_d = max_dist_mm * 1000.0;
    for (const auto& v : pcb.vias) {
        if (v.net_name != net_name) continue;
        const double d = norm(v.position_um - pos_um);
        if (d <= best_d) {
            best_d = d;
            best = &v;
        }
    }
    return best;
}

// Compute capacitor mounting stub impedance (pads -> vias/planes), including Sierra Circuits
// via-pair coupling when both supply and ground vias sit near the capacitor.
struct MountEstimate {
    double r_ohm = 0.0;
    double l_h = 0.0;
    double track_length_mm = 0.0;
    int via_count = 0;
};

MountEstimate estimate_capacitor_mount(const KiCadPcb& pcb,
                                       const KiCadFootprint& fp,
                                       const KiCadPad& supply_pad,
                                       const KiCadPad& return_pad,
                                       const NetCopperGraph& rail_graph,
                                       const NetCopperGraph& ret_graph,
                                       const PdnPlanePairModel& plane,
                                       double default_cu_um) {
    MountEstimate est;
    const auto ret_pad_nodes = find_pad_nodes(ret_graph, pcb, fp, return_pad);
    const auto ret_zone_nodes = find_zone_nodes(ret_graph, plane.return_layer);
    const CopperPathMetric ret_to_plane = shortest_copper_path(ret_graph, ret_pad_nodes, ret_zone_nodes);

    const auto sup_pad_nodes = find_pad_nodes(rail_graph, pcb, fp, supply_pad);
    const auto sup_zone_nodes = plane.present ? find_zone_nodes(rail_graph, plane.supply_layer) : std::set<int>{};
    const CopperPathMetric sup_to_plane =
        plane.present ? shortest_copper_path(rail_graph, sup_pad_nodes, sup_zone_nodes) : CopperPathMetric{};

    // Track segments of mounting stubs.
    if (ret_to_plane.connected) {
        est.r_ohm += ret_to_plane.r_ohm;
        est.l_h += ret_to_plane.l_h;
        est.track_length_mm += ret_to_plane.track_length_mm;
        est.via_count += ret_to_plane.via_count;
    }
    if (sup_to_plane.connected) {
        est.r_ohm += sup_to_plane.r_ohm;
        est.l_h += sup_to_plane.l_h;
        est.track_length_mm += sup_to_plane.track_length_mm;
        est.via_count += sup_to_plane.via_count;
    }

    // When both a nearby supply via and a nearby return via exist, replace the sum of two
    // isolated single-via self-inductances with the coupled via-pair loop inductance
    // (Sierra Circuits equation: 0.4 * h * (ln(2 * D / d) + 0.25) nH).
    const KiCadVia* v_sup = find_nearest_via(pcb, rail_graph.net_name, supply_pad.position_um, 4.0);
    const KiCadVia* v_ret = find_nearest_via(pcb, ret_graph.net_name, return_pad.position_um, 4.0);
    if (v_sup && v_ret && ret_to_plane.via_count > 0 && sup_to_plane.via_count > 0) {
        const double pitch_mm = norm(v_sup->position_um - v_ret->position_um) * 1e-3;
        const double d_sup = (v_sup->drill_um > 0.0) ? (v_sup->drill_um * 1e-3) : kDefaultViaDrillMm;
        const double d_ret = (v_ret->drill_um > 0.0) ? (v_ret->drill_um * 1e-3) : kDefaultViaDrillMm;
        const double drill_mm = 0.5 * (d_sup + d_ret);
        if (pitch_mm > drill_mm) {
            const auto d_s = resolve_layer_pair_dielectric(pcb, fp.layer, plane.supply_layer, default_cu_um);
            const auto d_r = resolve_layer_pair_dielectric(pcb, fp.layer, plane.return_layer, default_cu_um);
            const double h_pair_mm = std::max(0.05, 0.5 * (d_s.height_mm + d_r.height_mm));
            const auto single_s = estimate_single_via_inductance_nh(std::max(0.05, d_s.height_mm), d_sup * 0.5);
            const auto single_r = estimate_single_via_inductance_nh(std::max(0.05, d_r.height_mm), d_ret * 0.5);
            const double sum_single_h =
                (single_s.ok ? single_s.inductance_nh * 1e-9 : 0.0) +
                (single_r.ok ? single_r.inductance_nh * 1e-9 : 0.0);
            const double pair_h = estimate_pdn_via_pair_inductance_h(h_pair_mm, pitch_mm, drill_mm);
            // Adjust via inductance to the coupled via-pair value (keeping non-negative track L).
            est.l_h = std::max(0.0, est.l_h - sum_single_h) + pair_h;
        }
    }

    return est;
}

// ---------------------------------------------------------------------------
// Peak detection & susceptance-based physical cause attribution
// ---------------------------------------------------------------------------

struct BranchSusceptance {
    std::string label;
    bool is_vrm = false;
    bool is_plane = false;
    double b_siemens = 0.0;  // Im(Y) > 0 capacitive, < 0 inductive
};

std::vector<BranchSusceptance> compute_branch_susceptances(const PdnPinNetwork& net, double freq_hz) {
    std::vector<BranchSusceptance> out;
    const double w = 2.0 * kPi * freq_hz;
    if (net.vrm.enabled && (net.vrm.r_ohm > 0.0 || net.vrm.l_h > 0.0)) {
        const std::complex<double> z(net.vrm.r_ohm, w * net.vrm.l_h);
        if (std::abs(z) > 1e-18) {
            const std::complex<double> y = 1.0 / z;
            out.push_back({"VRM", true, false, y.imag()});
        }
    }
    if (net.plane_capacitance_f > 0.0) {
        const std::complex<double> z(net.plane_esr_ohm, w * net.plane_esl_h - 1.0 / (w * net.plane_capacitance_f));
        if (std::abs(z) > 1e-18) {
            const std::complex<double> y = 1.0 / z;
            out.push_back({"plane_pair", false, true, y.imag()});
        }
    }
    for (const auto& c : net.capacitors) {
        if (c.effective_capacitance_f <= 0.0) continue;
        const std::complex<double> z(c.total_r_ohm(),
                                     w * c.total_l_h() - 1.0 / (w * c.effective_capacitance_f));
        if (std::abs(z) > 1e-18) {
            const std::complex<double> y = 1.0 / z;
            std::string lbl = c.reference.empty() ? fmt_cap(c.effective_capacitance_f)
                                                  : (c.reference + " (" + fmt_cap(c.effective_capacitance_f) + ")");
            out.push_back({std::move(lbl), false, false, y.imag()});
        }
    }
    return out;
}

// Golden-section search on log10(f) to refine a local maximum or minimum of |Z(f)|.
std::pair<double, double> refine_extremum(const PdnPinNetwork& net,
                                          double f_lo,
                                          double f_hi,
                                          bool find_max) {
    constexpr double kInvPhi = 0.6180339887498948482;
    double a = std::log10(f_lo);
    double b = std::log10(f_hi);
    double c = b - kInvPhi * (b - a);
    double d = a + kInvPhi * (b - a);
    double fc = std::abs(evaluate_pdn_network_impedance(net, std::pow(10.0, c)));
    double fd = std::abs(evaluate_pdn_network_impedance(net, std::pow(10.0, d)));
    for (int iter = 0; iter < 32; ++iter) {
        const bool pick_left = find_max ? (fc > fd) : (fc < fd);
        if (pick_left) {
            b = d;
            d = c;
            fd = fc;
            c = b - kInvPhi * (b - a);
            fc = std::abs(evaluate_pdn_network_impedance(net, std::pow(10.0, c)));
        } else {
            a = c;
            c = d;
            fc = fd;
            d = a + kInvPhi * (b - a);
            fd = std::abs(evaluate_pdn_network_impedance(net, std::pow(10.0, d)));
        }
    }
    const double f_best = std::pow(10.0, 0.5 * (a + b));
    return {f_best, std::abs(evaluate_pdn_network_impedance(net, f_best))};
}

PdnResonancePeak classify_antiresonance(const PdnPinNetwork& net,
                                        double freq_hz,
                                        double z_ohm,
                                        double prominence_ratio) {
    PdnResonancePeak pk;
    pk.type = PdnPeakType::ParallelAntiResonance;
    pk.freq_hz = freq_hz;
    pk.impedance_ohm = z_ohm;
    pk.prominence_ratio = prominence_ratio;

    const auto branches = compute_branch_susceptances(net, freq_hz);
    std::vector<BranchSusceptance> ind_branches;
    std::vector<BranchSusceptance> cap_branches;
    double total_ind = 0.0;
    double total_cap = 0.0;
    for (const auto& b : branches) {
        if (b.b_siemens < 0.0) {
            ind_branches.push_back(b);
            total_ind += -b.b_siemens;
        } else if (b.b_siemens > 0.0) {
            cap_branches.push_back(b);
            total_cap += b.b_siemens;
        }
    }
    std::sort(ind_branches.begin(), ind_branches.end(),
              [](const BranchSusceptance& a, const BranchSusceptance& b) {
                  const double aa = std::abs(a.b_siemens);
                  const double bb = std::abs(b.b_siemens);
                  if (aa != bb) return aa > bb;
                  return a.label < b.label;
              });
    std::sort(cap_branches.begin(), cap_branches.end(),
              [](const BranchSusceptance& a, const BranchSusceptance& b) {
                  const double aa = std::abs(a.b_siemens);
                  const double bb = std::abs(b.b_siemens);
                  if (aa != bb) return aa > bb;
                  return a.label < b.label;
              });

    bool dom_vrm = false;
    bool dom_plane = false;
    bool dom_ind_cap = false;
    bool dom_cap_cap = false;

    for (const auto& b : ind_branches) {
        if (total_ind > 0.0 && std::abs(b.b_siemens) >= 0.15 * total_ind) {
            pk.inductive_contributors.push_back(b.label);
            if (b.is_vrm) dom_vrm = true;
            else if (!b.is_plane) dom_ind_cap = true;
        }
    }
    if (pk.inductive_contributors.empty() && !ind_branches.empty()) {
        pk.inductive_contributors.push_back(ind_branches.front().label);
        dom_vrm = ind_branches.front().is_vrm;
        dom_ind_cap = !ind_branches.front().is_vrm && !ind_branches.front().is_plane;
    }

    for (const auto& b : cap_branches) {
        if (total_cap > 0.0 && std::abs(b.b_siemens) >= 0.15 * total_cap) {
            pk.capacitive_contributors.push_back(b.label);
            if (b.is_plane) dom_plane = true;
            else if (!b.is_vrm) dom_cap_cap = true;
        }
    }
    if (pk.capacitive_contributors.empty() && !cap_branches.empty()) {
        pk.capacitive_contributors.push_back(cap_branches.front().label);
        dom_plane = cap_branches.front().is_plane;
        dom_cap_cap = !cap_branches.front().is_vrm && !cap_branches.front().is_plane;
    }

    auto join_names = [](const std::vector<std::string>& names) {
        std::string s;
        for (std::size_t i = 0; i < names.size(); ++i) {
            if (i) s += ", ";
            s += names[i];
        }
        return s.empty() ? std::string("none") : s;
    };

    if (dom_vrm && !dom_ind_cap && dom_cap_cap) {
        pk.cause = PdnPeakCause::VrmBulkResonance;
        pk.description = "VRM inductance resonates with bulk capacitance: " +
                         join_names(pk.inductive_contributors) + " (inductive) against " +
                         join_names(pk.capacitive_contributors) + " (capacitive).";
    } else if (dom_ind_cap && dom_plane && !dom_cap_cap) {
        pk.cause = PdnPeakCause::CapPlaneAntiResonance;
        pk.description = "Capacitor inductance resonates with plane pair capacitance: " +
                         join_names(pk.inductive_contributors) + " (inductive) against " +
                         join_names(pk.capacitive_contributors) + " (capacitive).";
    } else if (dom_ind_cap && dom_cap_cap) {
        pk.cause = PdnPeakCause::ParallelCapAntiResonance;
        pk.description = "Parallel anti-resonance between capacitor groups: " +
                         join_names(pk.inductive_contributors) + " (above SRF, inductive) against " +
                         join_names(pk.capacitive_contributors) + " (below SRF, capacitive).";
    } else {
        pk.cause = PdnPeakCause::CombinedResonance;
        pk.description = "Parallel anti-resonance: " + join_names(pk.inductive_contributors) +
                         " (inductive) against " + join_names(pk.capacitive_contributors) + " (capacitive).";
    }
    return pk;
}

PdnResonancePeak classify_series_resonance(const PdnPinNetwork& net,
                                           double freq_hz,
                                           double z_ohm,
                                           double prominence_ratio) {
    PdnResonancePeak pk;
    pk.type = PdnPeakType::SeriesResonance;
    pk.cause = PdnPeakCause::CapacitorSeriesResonance;
    pk.freq_hz = freq_hz;
    pk.impedance_ohm = z_ohm;
    pk.prominence_ratio = prominence_ratio;

    // Identify capacitors whose individual SRF sits closest to freq_hz (within 35%).
    std::vector<std::pair<double, std::string>> near_caps;
    for (const auto& c : net.capacitors) {
        const double srf = c.srf_hz();
        if (srf <= 0.0) continue;
        const double rel = std::abs(std::log10(srf) - std::log10(freq_hz));
        std::string lbl = c.reference.empty() ? fmt_cap(c.effective_capacitance_f)
                                              : (c.reference + " (" + fmt_cap(c.effective_capacitance_f) + ")");
        near_caps.push_back({rel, std::move(lbl)});
    }
    std::sort(near_caps.begin(), near_caps.end());
    for (const auto& [rel, lbl] : near_caps) {
        if (rel <= 0.15) {
            pk.capacitive_contributors.push_back(lbl);
            pk.inductive_contributors.push_back(lbl);
        }
    }
    if (pk.capacitive_contributors.empty() && !near_caps.empty()) {
        pk.capacitive_contributors.push_back(near_caps.front().second);
        pk.inductive_contributors.push_back(near_caps.front().second);
    }
    std::string names;
    for (std::size_t i = 0; i < pk.capacitive_contributors.size(); ++i) {
        if (i) names += ", ";
        names += pk.capacitive_contributors[i];
    }
    pk.description = "Capacitor series self-resonance (SRF) of " +
                     (names.empty() ? std::string("network") : names) + ".";
    return pk;
}

double parse_positive_double_strict(std::string_view sv, const char* label) {
    if (sv.empty()) {
        throw std::invalid_argument(std::string("missing ") + label + " in --pdn-target");
    }
    double val = 0.0;
    const auto res = kr::from_chars_double(sv.data(), sv.data() + sv.size(), val);
    if (res.ec != std::errc{} || res.ptr != sv.data() + sv.size() || !std::isfinite(val) || val <= 0.0) {
        throw std::invalid_argument(std::string("invalid ") + label + " '" + std::string(sv) +
                                    "' in --pdn-target (must be finite and > 0)");
    }
    return val;
}

}  // namespace

std::vector<detail::PlaneContact> detail::pdn_plane_contacts(
        const KiCadPcb& pcb, const PdnRailImpedanceReport& rail, const std::vector<const KiCadPad*>& pads) {
    const auto graph = build_net_copper_graph(pcb, rail.rail_net, rail.plane_pair.return_layer,
                                              PdnImpedanceOptions{}.default_copper_thickness_um);
    const auto zones = find_zone_nodes(graph, rail.plane_pair.supply_layer);
    std::vector<PlaneContact> contacts;
    for (const auto* pad : pads) {
        const auto* fp = pcb.find_footprint(pad->footprint_ref);
        if (!fp) throw std::runtime_error("Missing footprint for the plane port.");
        const auto path = shortest_copper_path(graph, find_pad_nodes(graph, pcb, *fp, *pad), zones);
        if (!path.connected)
            throw std::runtime_error("No path to the supply plane from " + fp->reference + "." + pad->pad_number);
        contacts.push_back({path.contact_um, path.r_ohm, path.l_h});
    }
    return contacts;
}

// ---------------------------------------------------------------------------
// Public enum string converters & spec helpers
// ---------------------------------------------------------------------------

const char* pdn_peak_type_str(PdnPeakType type) {
    switch (type) {
        case PdnPeakType::SeriesResonance: return "series_resonance";
        case PdnPeakType::ParallelAntiResonance: return "parallel_antiresonance";
    }
    return "parallel_antiresonance";
}

const char* pdn_peak_cause_str(PdnPeakCause cause) {
    switch (cause) {
        case PdnPeakCause::CapacitorSeriesResonance: return "capacitor_series_resonance";
        case PdnPeakCause::ParallelCapAntiResonance: return "parallel_cap_antiresonance";
        case PdnPeakCause::VrmBulkResonance: return "vrm_bulk_resonance";
        case PdnPeakCause::CapPlaneAntiResonance: return "cap_plane_antiresonance";
        case PdnPeakCause::CombinedResonance: return "combined_resonance";
    }
    return "combined_resonance";
}

std::optional<double> PdnRailTargetSpec::target_impedance_ohm() const {
    if (!voltage_v || !ripple_fraction || !current_step_a) return std::nullopt;
    if (!std::isfinite(*voltage_v) || !std::isfinite(*ripple_fraction) || !std::isfinite(*current_step_a)) {
        return std::nullopt;
    }
    if (*voltage_v <= 0.0 || *ripple_fraction <= 0.0 || *current_step_a <= 0.0) {
        return std::nullopt;
    }
    return (*voltage_v) * (*ripple_fraction) / (*current_step_a);
}

double PdnCapacitorBranch::srf_hz() const {
    const double l = total_l_h();
    const double c = effective_capacitance_f;
    if (!std::isfinite(l) || !std::isfinite(c) || l <= 0.0 || c <= 0.0) return 0.0;
    return 1.0 / (2.0 * kPi * std::sqrt(l * c));
}

// ---------------------------------------------------------------------------
// Analytical building blocks
// ---------------------------------------------------------------------------

double estimate_capacitor_package_esl_h(std::string_view footprint_name,
                                        std::string_view package_hint,
                                        std::string* source_out) {
    const std::string combined = ascii_lower(footprint_name) + " " + ascii_lower(package_hint);
    auto ret = [&](double esl_nh, const char* src) {
        if (source_out) *source_out = src;
        return esl_nh * 1e-9;
    };

    // Reverse-geometry packages (KYOCERA AVX paper: 0508 / 0612 => ~0.60 nH).
    if (contains_token(combined, "0508") || contains_token(combined, "0612") ||
        combined.find("licc") != std::string::npos || combined.find("reverse") != std::string::npos) {
        return ret(0.60, "avx_package_table");
    }
    // Standard SMD MLCC packages (KYOCERA AVX paper 0.1 uF study: 0603=0.87, 1210=0.98, 0805=1.05, 1206=1.25 nH).
    if (contains_token(combined, "0201")) return ret(0.40, "default_assumption");
    if (contains_token(combined, "0402")) return ret(0.55, "avx_comparative_package_table");
    if (contains_token(combined, "0603")) return ret(0.87, "avx_package_table");
    if (contains_token(combined, "1210")) return ret(0.98, "avx_package_table");
    if (contains_token(combined, "0805")) return ret(1.05, "avx_package_table");
    if (contains_token(combined, "1206")) return ret(1.25, "avx_package_table");
    if (contains_token(combined, "1812")) return ret(1.50, "default_assumption");
    if (contains_token(combined, "2220")) return ret(1.80, "default_assumption");
    if (combined.find("tht") != std::string::npos || combined.find("radial") != std::string::npos ||
        combined.find("axial") != std::string::npos) {
        return ret(3.00, "default_assumption");
    }
    return ret(1.00, "default_assumption");
}

double estimate_capacitor_default_esr_ohm(double capacitance_f,
                                          bool is_electrolytic,
                                          std::string* source_out) {
    if (source_out) *source_out = "default_assumption";
    if (is_electrolytic) return 0.100;
    if (capacitance_f <= 10.0e-9) return 0.080;
    if (capacitance_f <= 100.0e-9) return 0.030;
    if (capacitance_f <= 1.0e-6) return 0.015;
    if (capacitance_f <= 10.0e-6) return 0.010;
    return 0.005;
}

double estimate_pdn_via_pair_inductance_h(double height_mm,
                                          double pitch_mm,
                                          double drill_diameter_mm) {
    if (!std::isfinite(height_mm) || !std::isfinite(pitch_mm) || !std::isfinite(drill_diameter_mm) ||
        height_mm <= 0.0 || pitch_mm <= 0.0 || drill_diameter_mm <= 0.0) {
        return 0.0;
    }
    const double ratio = std::max(2.0 * pitch_mm / drill_diameter_mm, 1.01);
    // Sierra Circuits High-Speed PCB Design Guide via-pair loop equation:
    // L_vp = (mu_0 * h / pi) * (ln(2 * D / d) + 0.25) = 0.4 * h_mm * (ln(2 * D / d) + 0.25) nH.
    const double l_nh = (kMu0NhPerMm * height_mm / kPi) * (std::log(ratio) + 0.25);
    return std::max(0.0, l_nh * 1e-9);
}

double estimate_pdn_track_inductance_h(double length_mm,
                                       double width_mm,
                                       std::optional<double> height_to_plane_mm,
                                       double thickness_mm) {
    if (!std::isfinite(length_mm) || !std::isfinite(width_mm) || length_mm <= 0.0 || width_mm <= 0.0) {
        return 0.0;
    }
    const double t_mm = (std::isfinite(thickness_mm) && thickness_mm > 0.0) ? thickness_mm : 0.035;
    if (height_to_plane_mm.has_value()) {
        const double h_mm = height_to_plane_mm.value();
        if (std::isfinite(h_mm) && h_mm > 0.0) {
            const auto est = estimate_microstrip_image_inductance_nh(length_mm, width_mm, h_mm, t_mm);
            if (est.ok && est.inductance_nh > 0.0) {
                return est.inductance_nh * 1e-9;
            }
            // Fallback parallel-plate microstrip formula if ratio lies outside Hammerstad bounds.
            const double w_eff = std::max(width_mm, 0.05) + 0.5 * h_mm;
            const double l_nh = kMu0NhPerMm * (h_mm / w_eff) * length_mm;
            return std::max(0.0, l_nh * 1e-9);
        }
    }
    // Free-space rectangular strip partial self-inductance (Grover / Paul):
    // L = 0.2 * l_mm * (ln(2 * l_mm / (w_mm + t_mm)) + 0.5) nH (clamped for very short stubs).
    const double arg = std::max(2.0 * length_mm / (width_mm + t_mm), 1.01);
    const double l_nh = 0.2 * length_mm * (std::log(arg) + 0.5);
    return std::max(0.0, l_nh * 1e-9);
}

std::complex<double> evaluate_pdn_network_impedance(const PdnPinNetwork& net, double freq_hz) {
    if (!std::isfinite(freq_hz) || freq_hz <= 0.0) {
        return {std::numeric_limits<double>::quiet_NaN(), 0.0};
    }
    const double w = 2.0 * kPi * freq_hz;
    std::complex<double> y_bus(0.0, 0.0);

    // 1. VRM / regulator branch.
    if (net.vrm.enabled && (net.vrm.r_ohm > 0.0 || net.vrm.l_h > 0.0)) {
        const std::complex<double> z_vrm(net.vrm.r_ohm, w * net.vrm.l_h);
        if (std::abs(z_vrm) > 1e-18) y_bus += 1.0 / z_vrm;
    }

    // 2. Power/ground plane pair capacitance branch.
    if (net.plane_capacitance_f > 0.0) {
        const std::complex<double> z_plane(
            net.plane_esr_ohm,
            w * net.plane_esl_h - 1.0 / (w * net.plane_capacitance_f));
        if (std::abs(z_plane) > 1e-18) y_bus += 1.0 / z_plane;
    }

    // 3. Decoupling capacitor branches in parallel at the rail bus.
    for (const auto& c : net.capacitors) {
        if (c.effective_capacitance_f <= 0.0) continue;
        const std::complex<double> z_cap(
            c.total_r_ohm(),
            w * c.total_l_h() - 1.0 / (w * c.effective_capacitance_f));
        if (std::abs(z_cap) > 1e-18) y_bus += 1.0 / z_cap;
    }

    const std::complex<double> z_pin_series(net.pin_series_r_ohm, w * net.pin_series_l_h);
    if (std::abs(y_bus) <= 1e-18) {
        return {std::numeric_limits<double>::infinity(), 0.0};
    }
    return z_pin_series + (1.0 / y_bus);
}

PdnPinImpedanceResult analyze_pdn_pin_network(
    const PdnPinNetwork& net,
    double min_freq_hz,
    double max_freq_hz,
    int points_per_decade,
    std::optional<double> target_impedance_ohm,
    bool include_sweep_points) {
    if (!std::isfinite(min_freq_hz) || !std::isfinite(max_freq_hz) ||
        min_freq_hz <= 0.0 || max_freq_hz <= min_freq_hz) {
        throw std::invalid_argument("PDN frequency sweep requires 0 < min_freq_hz < max_freq_hz");
    }
    const int ppd = std::clamp(points_per_decade, 10, 500);

    PdnPinImpedanceResult res;
    res.component_ref = net.component_ref;
    res.pad_number = net.pad_number;
    res.network = net;
    res.min_freq_hz = min_freq_hz;
    res.max_freq_hz = max_freq_hz;
    res.target_impedance_ohm = target_impedance_ohm;

    const double log_min = std::log10(min_freq_hz);
    const double log_max = std::log10(max_freq_hz);
    const double decades = log_max - log_min;
    const int n_steps = std::max(2, static_cast<int>(std::ceil(decades * static_cast<double>(ppd))));

    std::vector<PdnSweepPoint> full_sweep;
    full_sweep.reserve(static_cast<std::size_t>(n_steps) + 1);
    res.min_impedance_ohm = std::numeric_limits<double>::infinity();
    res.max_impedance_ohm = 0.0;

    for (int k = 0; k <= n_steps; ++k) {
        const double t = static_cast<double>(k) / static_cast<double>(n_steps);
        const double f = std::pow(10.0, log_min + t * decades);
        const std::complex<double> z = evaluate_pdn_network_impedance(net, f);
        const double mag = std::abs(z);
        const double phase_deg = std::arg(z) * (180.0 / kPi);
        full_sweep.push_back({f, mag, phase_deg});
        if (std::isfinite(mag)) {
            if (mag < res.min_impedance_ohm) {
                res.min_impedance_ohm = mag;
                res.min_impedance_hz = f;
            }
            if (mag > res.max_impedance_ohm) {
                res.max_impedance_ohm = mag;
                res.max_impedance_hz = f;
            }
        }
    }

    auto eval_mag = [&](double f_hz) -> double {
        const double clamped = std::clamp(f_hz, min_freq_hz, max_freq_hz);
        return std::abs(evaluate_pdn_network_impedance(net, clamped));
    };
    res.impedance_at_1khz_ohm = eval_mag(1.0e3);
    res.impedance_at_1mhz_ohm = eval_mag(1.0e6);
    res.impedance_at_10mhz_ohm = eval_mag(1.0e7);
    res.impedance_at_100mhz_ohm = eval_mag(1.0e8);

    // Detect local maxima (parallel anti-resonances) and local minima (series resonances).
    for (std::size_t i = 1; i + 1 < full_sweep.size(); ++i) {
        const double z_prev = full_sweep[i - 1].impedance_ohm;
        const double z_cur = full_sweep[i].impedance_ohm;
        const double z_next = full_sweep[i + 1].impedance_ohm;
        if (!std::isfinite(z_prev) || !std::isfinite(z_cur) || !std::isfinite(z_next)) continue;

        const bool is_max = (z_cur > z_prev) && (z_cur >= z_next);
        const bool is_min = (z_cur < z_prev) && (z_cur <= z_next);
        if (!is_max && !is_min) continue;

        const auto [f_ref, z_ref] = refine_extremum(
            net, full_sweep[i - 1].freq_hz, full_sweep[i + 1].freq_hz, is_max);

        // Compute local prominence against surrounding +/- 0.25 decade neighborhood.
        const std::size_t win = static_cast<std::size_t>(std::max(3, ppd / 4));
        const std::size_t lo = (i > win) ? (i - win) : 0;
        const std::size_t hi = std::min(full_sweep.size() - 1, i + win);
        double ref_base = z_ref;
        for (std::size_t j = lo; j <= hi; ++j) {
            if (is_max) ref_base = std::min(ref_base, full_sweep[j].impedance_ohm);
            else ref_base = std::max(ref_base, full_sweep[j].impedance_ohm);
        }
        const double prom = is_max
                                ? ((ref_base > 1e-18) ? (z_ref / ref_base) : 1.0)
                                : ((z_ref > 1e-18) ? (ref_base / z_ref) : 1.0);
        if (prom < 1.05) continue;  // Require >= 5% peak/dip prominence.

        if (is_max) {
            if (z_ref > res.max_impedance_ohm) {
                res.max_impedance_ohm = z_ref;
                res.max_impedance_hz = f_ref;
            }
            res.peaks.push_back(classify_antiresonance(net, f_ref, z_ref, prom));
        } else {
            if (z_ref < res.min_impedance_ohm) {
                res.min_impedance_ohm = z_ref;
                res.min_impedance_hz = f_ref;
            }
            res.peaks.push_back(classify_series_resonance(net, f_ref, z_ref, prom));
        }
    }

    if (res.target_impedance_ohm && *res.target_impedance_ohm > 0.0 && std::isfinite(res.max_impedance_ohm)) {
        res.max_to_target_ratio = res.max_impedance_ohm / (*res.target_impedance_ohm);
        for (const auto& pk : res.peaks) {
            if (pk.type == PdnPeakType::ParallelAntiResonance &&
                pk.impedance_ohm > *res.target_impedance_ohm) {
                ++res.peaks_above_target;
            }
        }
    }

    if (include_sweep_points) {
        res.sweep = std::move(full_sweep);
    }
    return res;
}

std::string export_pdn_network_spice_netlist(
    const PdnPinNetwork& net,
    double min_freq_hz,
    double max_freq_hz,
    int points_per_decade) {
    std::ostringstream o;
    o.imbue(std::locale::classic());
    o << "* HyperRoute PDN lumped-element network for "
      << (net.rail_net.empty() ? "RAIL" : net.rail_net)
      << " at " << (net.component_ref.empty() ? "PIN" : net.component_ref)
      << "." << (net.pad_number.empty() ? "1" : net.pad_number) << "\n";
    o << "* AC current source I_probe = 1 A into node 'pin': |V(pin)| equals |Z(f)| in Ohms.\n";
    o << "I_probe 0 pin AC 1\n";

    const bool has_pin_series = (net.pin_series_r_ohm > 0.0 || net.pin_series_l_h > 0.0);
    const std::string bus_node = has_pin_series ? "bus" : "pin";
    if (has_pin_series) {
        const double r_pin = std::max(net.pin_series_r_ohm, 1e-12);
        if (net.pin_series_l_h > 0.0) {
            o << "R_pin pin pin_m " << fmt_sci(r_pin) << "\n";
            o << "L_pin pin_m bus " << fmt_sci(net.pin_series_l_h) << "\n";
        } else {
            o << "R_pin pin bus " << fmt_sci(r_pin) << "\n";
        }
    }

    if (net.vrm.enabled && (net.vrm.r_ohm > 0.0 || net.vrm.l_h > 0.0)) {
        const double r_vrm = std::max(net.vrm.r_ohm, 1e-12);
        if (net.vrm.l_h > 0.0) {
            o << "R_vrm " << bus_node << " vrm_m " << fmt_sci(r_vrm) << "\n";
            o << "L_vrm vrm_m 0 " << fmt_sci(net.vrm.l_h) << "\n";
        } else {
            o << "R_vrm " << bus_node << " 0 " << fmt_sci(r_vrm) << "\n";
        }
    }

    if (net.plane_capacitance_f > 0.0) {
        std::string prev = bus_node;
        if (net.plane_esr_ohm > 0.0) {
            o << "R_plane " << prev << " pln_r " << fmt_sci(net.plane_esr_ohm) << "\n";
            prev = "pln_r";
        }
        if (net.plane_esl_h > 0.0) {
            o << "L_plane " << prev << " pln_l " << fmt_sci(net.plane_esl_h) << "\n";
            prev = "pln_l";
        }
        o << "C_plane " << prev << " 0 " << fmt_sci(net.plane_capacitance_f) << "\n";
    }

    for (std::size_t i = 0; i < net.capacitors.size(); ++i) {
        const auto& c = net.capacitors[i];
        if (c.effective_capacitance_f <= 0.0) continue;
        const std::string tag = "c" + std::to_string(i);
        std::string prev = bus_node;
        const double r_tot = c.total_r_ohm();
        const double l_tot = c.total_l_h();
        if (r_tot > 0.0) {
            o << "R_" << tag << " " << prev << " " << tag << "_r " << fmt_sci(r_tot) << "\n";
            prev = tag + "_r";
        }
        if (l_tot > 0.0) {
            o << "L_" << tag << " " << prev << " " << tag << "_l " << fmt_sci(l_tot) << "\n";
            prev = tag + "_l";
        }
        o << "C_" << tag << " " << prev << " 0 " << fmt_sci(c.effective_capacitance_f) << "\n";
    }

    o << ".ac dec " << std::clamp(points_per_decade, 10, 500) << " "
      << fmt_sci(min_freq_hz, 6) << " " << fmt_sci(max_freq_hz, 6) << "\n";
    o << ".end\n";
    return o.str();
}

PdnComparisonReport compare_pdn_impedance_reports(const PdnImpedanceReport& baseline,
                                                  const PdnImpedanceReport& candidate) {
    PdnComparisonReport comp;
    comp.relative_comparison_only = true;
    comp.verdict = "informational";
    comp.note = kKillCriterionNote;

    auto count_antires = [](const PdnPinImpedanceResult& p) {
        int n = 0;
        for (const auto& pk : p.peaks) {
            if (pk.type == PdnPeakType::ParallelAntiResonance) ++n;
        }
        return n;
    };

    std::map<std::tuple<std::string, std::string, std::string>, const PdnPinImpedanceResult*> cand_pins;
    for (const auto& rail : candidate.rails) {
        for (const auto& pin : rail.pins) {
            cand_pins[{rail.rail_net, pin.component_ref, pin.pad_number}] = &pin;
        }
    }

    for (const auto& rail : baseline.rails) {
        for (const auto& bpin : rail.pins) {
            const auto key = std::make_tuple(rail.rail_net, bpin.component_ref, bpin.pad_number);
            const auto it = cand_pins.find(key);
            if (it == cand_pins.end()) continue;
            const PdnPinImpedanceResult& cpin = *it->second;

            PdnPinComparisonEntry e;
            e.rail_net = rail.rail_net;
            e.component_ref = bpin.component_ref;
            e.pad_number = bpin.pad_number;
            e.baseline_max_ohm = bpin.max_impedance_ohm;
            e.candidate_max_ohm = cpin.max_impedance_ohm;
            e.delta_max_ohm = cpin.max_impedance_ohm - bpin.max_impedance_ohm;
            e.ratio_max = (bpin.max_impedance_ohm > 1e-18)
                              ? (cpin.max_impedance_ohm / bpin.max_impedance_ohm)
                              : 1.0;
            e.baseline_max_hz = bpin.max_impedance_hz;
            e.candidate_max_hz = cpin.max_impedance_hz;
            e.baseline_antiresonance_count = count_antires(bpin);
            e.candidate_antiresonance_count = count_antires(cpin);
            e.baseline_1mhz_ohm = bpin.impedance_at_1mhz_ohm;
            e.candidate_1mhz_ohm = cpin.impedance_at_1mhz_ohm;
            e.baseline_10mhz_ohm = bpin.impedance_at_10mhz_ohm;
            e.candidate_10mhz_ohm = cpin.impedance_at_10mhz_ohm;
            e.baseline_100mhz_ohm = bpin.impedance_at_100mhz_ohm;
            e.candidate_100mhz_ohm = cpin.impedance_at_100mhz_ohm;
            comp.entries.push_back(std::move(e));
        }
    }
    return comp;
}

PdnRailTargetSpec parse_pdn_target_spec(std::string_view spec) {
    const auto eq = spec.find('=');
    if (eq == std::string_view::npos || eq == 0 || eq + 1 >= spec.size()) {
        throw std::invalid_argument(
            "expected NET=VOLTAGE:RIPPLE:STEP in --pdn-target (for example +3V3=3.3:0.05:0.5)");
    }
    const std::string_view net = spec.substr(0, eq);
    const std::string_view rest = spec.substr(eq + 1);
    const auto c1 = rest.find(':');
    if (c1 == std::string_view::npos) {
        throw std::invalid_argument(
            "expected NET=VOLTAGE:RIPPLE:STEP in --pdn-target (missing ':')");
    }
    const auto c2 = rest.find(':', c1 + 1);
    if (c2 == std::string_view::npos || rest.find(':', c2 + 1) != std::string_view::npos) {
        throw std::invalid_argument(
            "expected NET=VOLTAGE:RIPPLE:STEP in --pdn-target (need exactly 3 numeric fields)");
    }
    PdnRailTargetSpec out;
    out.net_name = std::string(net);
    out.voltage_v = parse_positive_double_strict(rest.substr(0, c1), "voltage_v");
    out.ripple_fraction = parse_positive_double_strict(rest.substr(c1 + 1, c2 - c1 - 1), "ripple_fraction");
    out.current_step_a = parse_positive_double_strict(rest.substr(c2 + 1), "current_step_a");
    if (*out.ripple_fraction >= 1.0) {
        throw std::invalid_argument("ripple_fraction in --pdn-target must be in (0, 1)");
    }
    return out;
}

// ---------------------------------------------------------------------------
// Read-only board audit
// ---------------------------------------------------------------------------

PdnImpedanceReport audit_pdn_impedance(const KiCadPcb& pcb, const PdnImpedanceOptions& options) {
    if (!std::isfinite(options.min_freq_hz) || !std::isfinite(options.max_freq_hz) ||
        options.min_freq_hz <= 0.0 || options.max_freq_hz <= options.min_freq_hz) {
        throw std::invalid_argument("PdnImpedanceOptions requires 0 < min_freq_hz < max_freq_hz");
    }

    PdnImpedanceReport report;
    report.schema_version = kPdnImpedanceSchemaVersion;
    report.relative_comparison_only = true;
    report.verdict = "informational";
    report.kill_criterion_note = kKillCriterionNote;
    report.model_limits = default_model_limits();

    // 1. Resolve assembly variant map and net voltages (for Item 342 DC bias lookup).
    std::map<std::size_t, const AssemblyPart*> variant_by_index;
    if (options.assembly_variant != nullptr) {
        for (const auto& ap : options.assembly_variant->parts) {
            variant_by_index[ap.top_level_index] = &ap;
        }
    }

    std::map<std::string, PdnRailTargetSpec> targets_by_net;
    for (const auto& t : options.rail_targets) {
        if (!t.net_name.empty()) targets_by_net[t.net_name] = t;
    }

    struct ResolvedVoltage {
        double v = 0.0;
        std::string source;
        bool from_net_name = false;
    };
    std::map<std::string, ResolvedVoltage> voltages;
    for (const auto& [net, t] : targets_by_net) {
        if (t.voltage_v && std::isfinite(*t.voltage_v)) {
            voltages[net] = {*t.voltage_v, "pdn_target", false};
        }
    }
    for (const auto& [net, rv] : options.rail_voltages) {
        if (voltages.count(net) == 0 && std::isfinite(rv.voltage_v)) {
            voltages[net] = {rv.voltage_v, rv.source.empty() ? "plan_file" : rv.source, false};
        }
    }
    {
        const InferCircuitBoard ib = build_infer_circuit_from_kicad_pcb(pcb);
        const CurrentInferReport ir = infer_circuit_currents(ib);
        for (const auto& est : ir.voltages) {
            if (!est.voltage_v || !std::isfinite(*est.voltage_v)) continue;
            if (voltages.count(est.net_name) > 0) continue;
            const bool from_name = (est.source == InferVoltageSource::RailNameConvention);
            voltages[est.net_name] = {*est.voltage_v,
                                      from_name ? "net_name" : infer_voltage_source_name(est.source),
                                      from_name};
        }
    }

    // 2. Sort footprints canonically and find all fitted decoupling capacitors and candidate rails.
    std::vector<const KiCadFootprint*> sorted_fps;
    sorted_fps.reserve(pcb.footprints.size());
    for (const auto& fp : pcb.footprints) sorted_fps.push_back(&fp);
    std::sort(sorted_fps.begin(), sorted_fps.end(),
              [](const KiCadFootprint* a, const KiCadFootprint* b) {
                  return std::tie(a->reference, a->top_level_index) <
                         std::tie(b->reference, b->top_level_index);
              });

    struct PlacedCapInfo {
        const KiCadFootprint* fp = nullptr;
        const KiCadPad* rail_pad = nullptr;
        const KiCadPad* ret_pad = nullptr;
        std::string reference;
        std::string rail_net;
        std::string return_net;
        PartQueryKey query;
        const PartThermalElectricalRecord* cache_rec = nullptr;
    };

    std::map<std::string, std::vector<PlacedCapInfo>> caps_by_rail;
    std::map<std::string, std::map<std::string, int>> ret_votes_by_rail;
    std::set<std::string> candidate_rails;

    for (const auto& [net, t] : targets_by_net) {
        candidate_rails.insert(net);
    }

    for (const KiCadFootprint* fp_ptr : sorted_fps) {
        const KiCadFootprint& fp = *fp_ptr;
        const auto vit = variant_by_index.find(fp.top_level_index);
        const AssemblyPart* vp = (vit != variant_by_index.end()) ? vit->second : nullptr;
        const bool is_dnp = vp ? vp->dnp : footprint_has_dnp_attr(pcb, fp);
        if (is_dnp) continue;

        const std::string ref = vp ? vp->reference : fp.reference;
        PartQueryKey q = extract_footprint_part_query(pcb, fp);
        if (vp != nullptr) {
            if (vp->value != fp.value) q.value = vp->value;
            if (vp->package != fp.library_id) q.footprint_name = vp->package;
            if (!vp->mpn.empty()) q.mpn = vp->mpn;
            if (const auto pv = parse_passive_value(q.value, ref)) {
                q.nominal_capacitance_f = pv->capacitance_f;
                if (q.inferred_role == PartRole::Unknown) q.inferred_role = pv->role;
            }
        }
        const PartThermalElectricalRecord* rec = nullptr;
        if (options.part_cache != nullptr) {
            const PartThermalElectricalRecord* found = options.part_cache->peek(q);
            if (found && !found->not_found) rec = found;
        }
        const PartRole role = (rec && rec->role != PartRole::Unknown) ? rec->role : q.inferred_role;
        const bool capacitor = role == PartRole::Capacitor || is_capacitor_reference(ref);
        const auto declared = options.feedthroughs.find(ref);
        const auto spec = declared == options.feedthroughs.end()
            ? board_feedthrough(pcb, fp) : std::optional{declared->second};
        if (spec || feedthrough_candidate(fp, q, capacitor)) {
            auto& result = report.feedthroughs[ref];
            if (spec && !spec->ground.empty()) {
                result = audit_feedthrough(pcb, fp.reference, spec->ground, spec->part, spec->stack, spec->dc_a);
            } else {
                // The copper can show a bypass without an electrical model.
                const auto ground = std::find_if(fp.pads.begin(), fp.pads.end(), [](const KiCadPad& pad) {
                    return is_canonical_ground_net(pad.net_name);
                });
                if (ground != fp.pads.end())
                    result = audit_feedthrough(pcb, fp.reference, ground->net_name, {}, {}, 0);
                result.refusal = "Supply a complete HR_Feedthrough specification.";
            }
            if (!options.include_sweep_points) result.sweep.clear();
            continue;
        }
        if (!capacitor) continue;

        const auto [p0, p1] = decoupling_terminals(fp);
        if (!p0 || !p1 || p0->net_name.empty() || p1->net_name.empty() || p0->net_name == p1->net_name) {
            continue;
        }
        const bool g0 = is_canonical_ground_net(p0->net_name);
        const bool g1 = is_canonical_ground_net(p1->net_name);
        if (g0 == g1) continue;  // Skip floating or ground-to-ground capacitors.

        const KiCadPad* rail_pad = g0 ? p1 : p0;
        const KiCadPad* ret_pad = g0 ? p0 : p1;
        const bool is_supply = is_canonical_supply_net(rail_pad->net_name) ||
                               targets_by_net.count(rail_pad->net_name) > 0;
        if (!is_supply) continue;

        candidate_rails.insert(rail_pad->net_name);
        ret_votes_by_rail[rail_pad->net_name][ret_pad->net_name] += 1;
        caps_by_rail[rail_pad->net_name].push_back(
            {fp_ptr, rail_pad, ret_pad, ref, rail_pad->net_name, ret_pad->net_name, std::move(q), rec});
    }

    // 3. Evaluate each candidate supply rail in deterministic net-name order.
    for (const std::string& rail_net : candidate_rails) {
        PdnRailImpedanceReport rail_rep;
        rail_rep.rail_net = rail_net;

        // Pick dominant return net for this rail.
        std::string return_net = "GND";
        if (const auto vit = ret_votes_by_rail.find(rail_net); vit != ret_votes_by_rail.end()) {
            int best_votes = -1;
            for (const auto& [gn, count] : vit->second) {
                if (count > best_votes) {
                    best_votes = count;
                    return_net = gn;
                }
            }
        } else {
            for (const auto& net : pcb.nets) {
                if (is_canonical_ground_net(net.name)) {
                    return_net = net.name;
                    break;
                }
            }
        }
        rail_rep.return_net = return_net;

        // Voltage & optional user target.
        if (const auto vit = voltages.find(rail_net); vit != voltages.end()) {
            rail_rep.rail_voltage_v = vit->second.v;
            rail_rep.rail_voltage_source = vit->second.source;
            rail_rep.rail_voltage_from_net_name = vit->second.from_net_name;
            if (vit->second.from_net_name) {
                rail_rep.notes.push_back(
                    "Rail voltage inferred from net name '" + rail_net + "' (not a measured value).");
            }
        }

        const auto tit = targets_by_net.find(rail_net);
        if (tit != targets_by_net.end()) {
            const auto& t = tit->second;
            rail_rep.target_voltage_v = t.voltage_v;
            rail_rep.target_ripple_fraction = t.ripple_fraction;
            rail_rep.target_current_step_a = t.current_step_a;
            rail_rep.target_impedance_ohm = t.target_impedance_ohm();
            if (t.vrm_r_ohm && std::isfinite(*t.vrm_r_ohm) && *t.vrm_r_ohm >= 0.0) {
                rail_rep.vrm.r_ohm = *t.vrm_r_ohm;
                rail_rep.vrm.source = "user_plan";
            }
            if (t.vrm_l_h && std::isfinite(*t.vrm_l_h) && *t.vrm_l_h >= 0.0) {
                rail_rep.vrm.l_h = *t.vrm_l_h;
                rail_rep.vrm.source = "user_plan";
            }
        }

        // Plane pair model and upper frequency validity limit.
        rail_rep.plane_pair = build_plane_pair_model(pcb, rail_net, return_net, options.default_copper_thickness_um);
        rail_rep.min_freq_hz = options.min_freq_hz;
        const double qw_limit = rail_rep.plane_pair.quarter_wave_limit_hz;
        if (qw_limit > options.min_freq_hz * 10.0 && qw_limit < options.max_freq_hz) {
            rail_rep.max_freq_hz = qw_limit;
            rail_rep.max_freq_reason =
                "Capped at quarter-wave plane lumped limit (" + fmt_freq(qw_limit) +
                ", half of first cavity mode " + fmt_freq(rail_rep.plane_pair.first_cavity_mode_hz) +
                " for span " + fmt_num(rail_rep.plane_pair.max_span_mm, 2) + " mm).";
        } else {
            rail_rep.max_freq_hz = options.max_freq_hz;
            rail_rep.max_freq_reason =
                "Sweep stops at " + fmt_freq(options.max_freq_hz) +
                " (below quarter-wave plane limit " + fmt_freq(qw_limit) +
                " and first cavity mode " + fmt_freq(rail_rep.plane_pair.first_cavity_mode_hz) + ").";
        }

        // Build copper graphs for this rail and its ground return.
        const NetCopperGraph rail_graph =
            build_net_copper_graph(pcb, rail_net, rail_rep.plane_pair.return_layer, options.default_copper_thickness_um);
        const NetCopperGraph ret_graph =
            build_net_copper_graph(pcb, return_net, rail_rep.plane_pair.supply_layer, options.default_copper_thickness_um);

        // Build base capacitor branch entries (mounting inductance + Item 342 DC bias).
        std::vector<std::pair<PlacedCapInfo, PdnCapacitorBranch>> rail_caps;
        if (const auto cit = caps_by_rail.find(rail_net); cit != caps_by_rail.end()) {
            for (const auto& info : cit->second) {
                std::optional<double> c_nom;
                std::string c_src = "nominal_value";
                if (info.cache_rec && info.cache_rec->nominal_capacitance_f.has_value() &&
                    *info.cache_rec->nominal_capacitance_f.value > 0.0) {
                    c_nom = *info.cache_rec->nominal_capacitance_f.value;
                    c_src = "part_data_nominal";
                } else if (info.query.nominal_capacitance_f && *info.query.nominal_capacitance_f > 0.0) {
                    c_nom = *info.query.nominal_capacitance_f;
                }
                if (!c_nom) {
                    ++rail_rep.skipped_unknown_capacitor_count;
                    rail_rep.notes.push_back(
                        "Skipped capacitor " + info.reference + " (unknown capacitance value '" +
                        info.query.value + "').");
                    continue;
                }

                PdnCapacitorBranch br;
                br.reference = info.reference;
                br.value = info.query.value;
                br.footprint_name = info.query.footprint_name;
                br.nominal_capacitance_f = *c_nom;
                br.effective_capacitance_f = *c_nom;
                br.capacitance_source = c_src;

                // Apply Item 342 qualified DC-bias effective capacitance when available.
                if (info.cache_rec && rail_rep.rail_voltage_v) {
                    if (const auto c_eff = info.cache_rec->capacitance_at_dc_bias_f(*rail_rep.rail_voltage_v)) {
                        if (*c_eff > 0.0) {
                            br.effective_capacitance_f = *c_eff;
                            br.dc_bias_retention_ratio = (*c_eff) / (*c_nom);
                            br.capacitance_source = "part_data_dc_bias";
                            ++rail_rep.dc_bias_capacitor_count;
                        }
                    }
                }

                const bool is_elec =
                    (classify_capacitor_kind(*info.fp) == CapacitorKind::Electrolytic);
                if (info.cache_rec && info.cache_rec->dc_resistance_ohm.has_value() &&
                    *info.cache_rec->dc_resistance_ohm.value >= 0.0) {
                    br.esr_ohm = *info.cache_rec->dc_resistance_ohm.value;
                    br.esr_source = "part_data";
                } else {
                    br.esr_ohm = estimate_capacitor_default_esr_ohm(
                        br.effective_capacitance_f, is_elec, &br.esr_source);
                }

                if (info.cache_rec && info.cache_rec->esl_h.has_value() &&
                    *info.cache_rec->esl_h.value >= 0.0) {
                    br.esl_h = *info.cache_rec->esl_h.value;
                    br.esl_source = "part_data";
                } else {
                    br.esl_h = estimate_capacitor_package_esl_h(
                        info.query.footprint_name, info.query.package_hint, &br.esl_source);
                }

                const MountEstimate mount = estimate_capacitor_mount(
                    pcb, *info.fp, *info.rail_pad, *info.ret_pad,
                    rail_graph, ret_graph, rail_rep.plane_pair, options.default_copper_thickness_um);
                br.mount_r_ohm = mount.r_ohm;
                br.mount_l_h = mount.l_h;
                br.mount_track_length_mm = mount.track_length_mm;
                br.mount_via_count = mount.via_count;

                rail_rep.capacitors.push_back(br);
                rail_caps.push_back({info, std::move(br)});
                ++rail_rep.fitted_capacitor_count;
            }
        }

        // Collect IC supply pins on this rail (fallback to first non-capacitor pad if no IC exists).
        struct SupplyPinTarget {
            const KiCadFootprint* fp = nullptr;
            const KiCadPad* pad = nullptr;
            std::string ref;
            std::string pad_num;
            std::string layer;
            Vec2 pos_um;
        };
        std::vector<SupplyPinTarget> supply_pins;
        std::vector<SupplyPinTarget> fallback_pins;

        for (const KiCadFootprint* fp_ptr : sorted_fps) {
            const KiCadFootprint& fp = *fp_ptr;
            const auto vit = variant_by_index.find(fp.top_level_index);
            const AssemblyPart* vp = (vit != variant_by_index.end()) ? vit->second : nullptr;
            const bool is_dnp = vp ? vp->dnp : footprint_has_dnp_attr(pcb, fp);
            if (is_dnp) continue;
            const std::string ref = vp ? vp->reference : fp.reference;
            if (is_capacitor_reference(ref) || report.feedthroughs.contains(ref)) continue;

            int copper_pad_count = 0;
            for (const auto& pad : fp.pads) {
                if (is_decoupling_copper_pad(pad)) ++copper_pad_count;
            }
            const bool is_ic = is_decoupling_ic(ref, copper_pad_count);

            for (const auto& pad : fp.pads) {
                if (pad.net_name != rail_net || !is_decoupling_copper_pad(pad)) continue;
                const std::string layer =
                    !pad.copper_layers.empty() ? pad.copper_layers.front() : fp.layer;
                SupplyPinTarget tgt{fp_ptr, &pad, ref, pad.pad_number, layer, pad.position_um};
                if (is_ic) supply_pins.push_back(std::move(tgt));
                else fallback_pins.push_back(std::move(tgt));
            }
        }
        if (supply_pins.empty() && !fallback_pins.empty()) {
            supply_pins.push_back(fallback_pins.front());
        }
        // Skip rails that have neither capacitors nor supply pins (unless explicitly requested).
        if (rail_caps.empty() && supply_pins.empty() && targets_by_net.count(rail_net) == 0) {
            continue;
        }
        if (supply_pins.empty()) {
            // Evaluate at the rail bus node itself.
            PdnPinNetwork bus_net;
            bus_net.rail_net = rail_net;
            bus_net.return_net = return_net;
            bus_net.component_ref = "BUS";
            bus_net.pad_number = "1";
            bus_net.vrm = rail_rep.vrm;
            bus_net.plane_capacitance_f = rail_rep.plane_pair.capacitance_f;
            bus_net.plane_esr_ohm = rail_rep.plane_pair.esr_ohm;
            bus_net.capacitors = rail_rep.capacitors;
            auto pres = analyze_pdn_pin_network(
                bus_net, rail_rep.min_freq_hz, rail_rep.max_freq_hz,
                options.points_per_decade, rail_rep.target_impedance_ohm,
                options.include_sweep_points);
            pres.notes.push_back("No IC supply pin found on rail; evaluated at rail bus node.");
            rail_rep.pins.push_back(std::move(pres));
        } else {
            // Canonical sort by ref, pad_number.
            std::sort(supply_pins.begin(), supply_pins.end(),
                      [](const SupplyPinTarget& a, const SupplyPinTarget& b) {
                          return std::tie(a.ref, a.pad_num) < std::tie(b.ref, b.pad_num);
                      });
            const auto rail_zone_nodes =
                rail_rep.plane_pair.present ? find_zone_nodes(rail_graph, rail_rep.plane_pair.supply_layer)
                                            : std::set<int>{};

            for (const auto& sp : supply_pins) {
                PdnPinNetwork pin_net;
                pin_net.rail_net = rail_net;
                pin_net.return_net = return_net;
                pin_net.component_ref = sp.ref;
                pin_net.pad_number = sp.pad_num;
                pin_net.vrm = rail_rep.vrm;
                pin_net.plane_capacitance_f = rail_rep.plane_pair.capacitance_f;
                pin_net.plane_esr_ohm = rail_rep.plane_pair.esr_ohm;

                const auto sp_nodes = find_pad_nodes(rail_graph, pcb, *sp.fp, *sp.pad);
                const std::set<int> sp_node_set(sp_nodes.begin(), sp_nodes.end());

                // If a power plane exists, include the IC pin's own escape stub to the plane.
                if (rail_rep.plane_pair.present) {
                    const CopperPathMetric pin_to_plane =
                        shortest_copper_path(rail_graph, sp_nodes, rail_zone_nodes);
                    if (pin_to_plane.connected) {
                        pin_net.pin_series_r_ohm = pin_to_plane.r_ohm;
                        pin_net.pin_series_l_h = pin_to_plane.l_h;
                    }
                }

                std::vector<std::string> pin_notes;
                for (const auto& [info, base_cap] : rail_caps) {
                    PdnCapacitorBranch c = base_cap;
                    const double euclid_mm = norm(info.rail_pad->position_um - sp.pos_um) * 1e-3;

                    if (rail_rep.plane_pair.present) {
                        // Power/ground plane pair spreading inductance between capacitor and pin.
                        const double ratio = std::max(1.0, euclid_mm / 0.15);
                        c.path_l_h = rail_rep.plane_pair.spreading_inductance_per_ln_h * std::log(ratio);
                        const double t_m =
                            copper_thickness_mm(pcb, rail_rep.plane_pair.supply_layer,
                                                options.default_copper_thickness_um) * 1e-3;
                        const double r_sheet = kCopperRhoOhmM / std::max(t_m, 1e-6);
                        c.path_r_ohm = (r_sheet / kPi) * std::log(ratio);
                        c.path_length_mm = euclid_mm;
                        c.path_source = "plane_spreading";
                    } else {
                        // Trace-routed supply rail: trace actual copper path from cap pad to supply pin.
                        const auto cap_nodes = find_pad_nodes(rail_graph, pcb, *info.fp, *info.rail_pad);
                        const CopperPathMetric p = shortest_copper_path(rail_graph, cap_nodes, sp_node_set);
                        if (p.connected) {
                            c.path_r_ohm = p.r_ohm;
                            c.path_l_h = p.l_h;
                            c.path_length_mm = p.length_mm;
                            c.path_source = "copper_path";
                        } else {
                            // Unrouted placement fallback: Euclidean estimate over return plane.
                            const double t_mm =
                                copper_thickness_mm(pcb, sp.layer, options.default_copper_thickness_um);
                            if (rail_rep.plane_pair.dielectric_height_mm > 0.0) {
                                c.path_l_h = estimate_pdn_track_inductance_h(
                                    euclid_mm, 0.25, rail_rep.plane_pair.dielectric_height_mm, t_mm);
                            } else {
                                c.path_l_h = estimate_pdn_track_inductance_h(euclid_mm, 0.25, std::nullopt, t_mm);
                            }
                            c.path_r_ohm = track_dc_resistance_ohm(euclid_mm, 0.25, t_mm);
                            c.path_length_mm = euclid_mm;
                            c.path_source = "unrouted_euclidean_estimate";
                            add_unique(pin_notes,
                                       "No routed copper path from " + c.reference + " to " + sp.ref + "." +
                                           sp.pad_num + "; used straight-line estimate.");
                        }
                    }
                    pin_net.capacitors.push_back(std::move(c));
                }

                auto pres = analyze_pdn_pin_network(
                    pin_net, rail_rep.min_freq_hz, rail_rep.max_freq_hz,
                    options.points_per_decade, rail_rep.target_impedance_ohm,
                    options.include_sweep_points);
                pres.layer = sp.layer;
                pres.position_um = sp.pos_um;
                for (const auto& n : pin_notes) pres.notes.push_back(n);
                rail_rep.pins.push_back(std::move(pres));
            }
        }

        report.rails.push_back(std::move(rail_rep));
    }

    return report;
}

// ---------------------------------------------------------------------------
// Deterministic JSON & HTML formatters
// ---------------------------------------------------------------------------

namespace {
const char* wiring_text(FeedthroughWiring wiring) {
    if (wiring == FeedthroughWiring::ThroughCut) return "ThroughCut";
    if (wiring == FeedthroughWiring::NonThroughShunt) return "NonThroughShunt";
    return "Unknown";
}

void write_feedthrough(std::ostream& o, const std::string& ref, const FeedthroughAudit& r) {
    o << "{\"reference\":" << json_escape(ref)
      << ",\"assessed\":" << (r.assessed ? "true" : "false")
      << ",\"refusal\":" << json_opt_str(r.refusal)
      << ",\"wiring\":" << json_escape(wiring_text(r.wiring))
      << ",\"findings\":[";
    for (std::size_t i = 0; i < r.findings.size(); ++i)
        o << (i ? "," : "") << json_escape(r.findings[i]);
    o << "]";
    if (r.assessed) {
        o << ",\"drop_v\":" << fmt_num(r.drop_v, 9)
          << ",\"side_h\":" << fmt_sci(r.side_h) << ",\"sides\":[";
        for (std::size_t i = 0; i < r.stubs_mm.size(); ++i) {
            o << (i ? "," : "") << "{\"via_count\":" << r.stubs_mm[i].size() << ",\"branches\":[";
            for (std::size_t j = 0; j < r.stubs_mm[i].size(); ++j)
                o << (j ? "," : "") << "{\"stub_mm\":" << fmt_num(r.stubs_mm[i][j])
                  << ",\"branch_h\":" << fmt_sci(r.branch_h[i][j]) << "}";
            o << "]}";
        }
        o << "],\"sweep\":[";
        for (std::size_t i = 0; i < r.sweep.size(); ++i) {
            const auto& point = r.sweep[i];
            o << (i ? "," : "") << "{\"hz\":" << fmt_num(point.hz)
              << ",\"loss_db\":" << fmt_num(point.loss_db)
              << ",\"baseline_db\":" << fmt_num(point.baseline_db)
              << ",\"shared_penalty_db\":" << fmt_num(point.shared_penalty_db) << "}";
        }
        o << "]";
    }
    o << "}";
}
} // namespace

std::string format_pdn_impedance_json(const PdnImpedanceReport& report) {
    std::ostringstream o;
    o.imbue(std::locale::classic());
    o << "{";
    o << "\"schema_version\":" << report.schema_version << ",";
    o << "\"relative_comparison_only\":" << (report.relative_comparison_only ? "true" : "false") << ",";
    o << "\"verdict\":" << json_escape(report.verdict) << ",";
    o << "\"kill_criterion_note\":" << json_escape(report.kill_criterion_note) << ",";
    o << "\"model_limits\":[";
    for (std::size_t i = 0; i < report.model_limits.size(); ++i) {
        if (i) o << ",";
        o << json_escape(report.model_limits[i]);
    }
    if (!report.feedthroughs.empty()) {
        o << "],\"feedthroughs\":[";
        bool first = true;
        for (const auto& [ref, audit] : report.feedthroughs) {
            if (!first) o << ",";
            write_feedthrough(o, ref, audit);
            first = false;
        }
    }
    o << "],\"rails\":[";
    for (std::size_t ri = 0; ri < report.rails.size(); ++ri) {
        const auto& r = report.rails[ri];
        if (ri) o << ",";
        o << "{"
          << "\"rail_net\":" << json_escape(r.rail_net) << ","
          << "\"return_net\":" << json_escape(r.return_net) << ","
          << "\"rail_voltage_v\":" << json_opt_num(r.rail_voltage_v, 4) << ","
          << "\"rail_voltage_source\":" << json_opt_str(r.rail_voltage_source) << ","
          << "\"rail_voltage_from_net_name\":" << (r.rail_voltage_from_net_name ? "true" : "false") << ","
          << "\"target_voltage_v\":" << json_opt_num(r.target_voltage_v, 4) << ","
          << "\"target_ripple_fraction\":" << json_opt_num(r.target_ripple_fraction, 6) << ","
          << "\"target_current_step_a\":" << json_opt_num(r.target_current_step_a, 4) << ","
          << "\"target_impedance_ohm\":" << json_opt_num(r.target_impedance_ohm, 6) << ","
          << "\"min_freq_hz\":" << fmt_num(r.min_freq_hz, 2) << ","
          << "\"max_freq_hz\":" << fmt_num(r.max_freq_hz, 2) << ","
          << "\"max_freq_reason\":" << json_escape(r.max_freq_reason) << ","
          << "\"vrm\":{"
          << "\"enabled\":" << (r.vrm.enabled ? "true" : "false") << ","
          << "\"r_ohm\":" << fmt_num(r.vrm.r_ohm, 6) << ","
          << "\"l_nh\":" << fmt_num(r.vrm.l_h * 1e9, 4) << ","
          << "\"source\":" << json_escape(r.vrm.source) << "},"
          << "\"plane_pair\":{"
          << "\"present\":" << (r.plane_pair.present ? "true" : "false") << ","
          << "\"supply_layer\":" << json_opt_str(r.plane_pair.supply_layer) << ","
          << "\"return_layer\":" << json_opt_str(r.plane_pair.return_layer) << ","
          << "\"overlap_area_mm2\":" << fmt_num(r.plane_pair.overlap_area_mm2, 3) << ","
          << "\"max_span_mm\":" << fmt_num(r.plane_pair.max_span_mm, 3) << ","
          << "\"dielectric_height_mm\":" << fmt_num(r.plane_pair.dielectric_height_mm, 4) << ","
          << "\"epsilon_r\":" << fmt_num(r.plane_pair.epsilon_r, 3) << ","
          << "\"dielectric_source\":" << json_escape(r.plane_pair.dielectric_source) << ","
          << "\"capacitance_pf\":" << fmt_num(r.plane_pair.capacitance_f * 1e12, 3) << ","
          << "\"first_cavity_mode_hz\":" << fmt_num(r.plane_pair.first_cavity_mode_hz, 1) << ","
          << "\"quarter_wave_limit_hz\":" << fmt_num(r.plane_pair.quarter_wave_limit_hz, 1) << "},"
          << "\"fitted_capacitor_count\":" << r.fitted_capacitor_count << ","
          << "\"dc_bias_capacitor_count\":" << r.dc_bias_capacitor_count << ","
          << "\"skipped_unknown_capacitor_count\":" << r.skipped_unknown_capacitor_count << ","
          << "\"capacitors\":[";
        for (std::size_t ci = 0; ci < r.capacitors.size(); ++ci) {
            const auto& c = r.capacitors[ci];
            if (ci) o << ",";
            o << "{"
              << "\"reference\":" << json_escape(c.reference) << ","
              << "\"value\":" << json_escape(c.value) << ","
              << "\"footprint\":" << json_escape(c.footprint_name) << ","
              << "\"nominal_capacitance_f\":" << fmt_sci(c.nominal_capacitance_f, 6) << ","
              << "\"effective_capacitance_f\":" << fmt_sci(c.effective_capacitance_f, 6) << ","
              << "\"dc_bias_retention_ratio\":" << json_opt_num(c.dc_bias_retention_ratio, 4) << ","
              << "\"capacitance_source\":" << json_escape(c.capacitance_source) << ","
              << "\"esr_ohm\":" << fmt_num(c.esr_ohm, 6) << ","
              << "\"esr_source\":" << json_escape(c.esr_source) << ","
              << "\"esl_nh\":" << fmt_num(c.esl_h * 1e9, 4) << ","
              << "\"esl_source\":" << json_escape(c.esl_source) << ","
              << "\"mount_r_ohm\":" << fmt_num(c.mount_r_ohm, 6) << ","
              << "\"mount_l_nh\":" << fmt_num(c.mount_l_h * 1e9, 4) << ","
              << "\"mount_track_length_mm\":" << fmt_num(c.mount_track_length_mm, 3) << ","
              << "\"mount_via_count\":" << c.mount_via_count << ","
              << "\"srf_hz\":" << fmt_num(c.srf_hz(), 1)
              << "}";
        }
        o << "],\"pins\":[";
        for (std::size_t pi = 0; pi < r.pins.size(); ++pi) {
            const auto& p = r.pins[pi];
            if (pi) o << ",";
            o << "{"
              << "\"component_ref\":" << json_escape(p.component_ref) << ","
              << "\"pad_number\":" << json_escape(p.pad_number) << ","
              << "\"layer\":" << json_opt_str(p.layer) << ","
              << "\"pos_mm\":[" << fmt_num(p.position_um.x * 1e-3, 3) << ","
              << fmt_num(p.position_um.y * 1e-3, 3) << "],"
              << "\"pin_series_l_nh\":" << fmt_num(p.network.pin_series_l_h * 1e9, 4) << ","
              << "\"min_impedance_ohm\":" << fmt_num(p.min_impedance_ohm, 6) << ","
              << "\"min_impedance_hz\":" << fmt_num(p.min_impedance_hz, 1) << ","
              << "\"max_impedance_ohm\":" << fmt_num(p.max_impedance_ohm, 6) << ","
              << "\"max_impedance_hz\":" << fmt_num(p.max_impedance_hz, 1) << ","
              << "\"impedance_at_1khz_ohm\":" << fmt_num(p.impedance_at_1khz_ohm, 6) << ","
              << "\"impedance_at_1mhz_ohm\":" << fmt_num(p.impedance_at_1mhz_ohm, 6) << ","
              << "\"impedance_at_10mhz_ohm\":" << fmt_num(p.impedance_at_10mhz_ohm, 6) << ","
              << "\"impedance_at_100mhz_ohm\":" << fmt_num(p.impedance_at_100mhz_ohm, 6) << ","
              << "\"target_impedance_ohm\":" << json_opt_num(p.target_impedance_ohm, 6) << ","
              << "\"max_to_target_ratio\":" << json_opt_num(p.max_to_target_ratio, 4) << ","
              << "\"peaks_above_target\":" << p.peaks_above_target << ","
              << "\"peaks\":[";
            for (std::size_t ki = 0; ki < p.peaks.size(); ++ki) {
                const auto& pk = p.peaks[ki];
                if (ki) o << ",";
                o << "{"
                  << "\"type\":" << json_escape(pdn_peak_type_str(pk.type)) << ","
                  << "\"cause\":" << json_escape(pdn_peak_cause_str(pk.cause)) << ","
                  << "\"freq_hz\":" << fmt_num(pk.freq_hz, 1) << ","
                  << "\"impedance_ohm\":" << fmt_num(pk.impedance_ohm, 6) << ","
                  << "\"prominence_ratio\":" << fmt_num(pk.prominence_ratio, 4) << ","
                  << "\"inductive_contributors\":[";
                for (std::size_t ii = 0; ii < pk.inductive_contributors.size(); ++ii) {
                    if (ii) o << ",";
                    o << json_escape(pk.inductive_contributors[ii]);
                }
                o << "],\"capacitive_contributors\":[";
                for (std::size_t ci = 0; ci < pk.capacitive_contributors.size(); ++ci) {
                    if (ci) o << ",";
                    o << json_escape(pk.capacitive_contributors[ci]);
                }
                o << "],\"description\":" << json_escape(pk.description) << "}";
            }
            o << "],\"sweep_point_count\":" << p.sweep.size() << ",";
            o << "\"notes\":[";
            for (std::size_t ni = 0; ni < p.notes.size(); ++ni) {
                if (ni) o << ",";
                o << json_escape(p.notes[ni]);
            }
            o << "]}";
        }
        o << "],\"notes\":[";
        for (std::size_t ni = 0; ni < r.notes.size(); ++ni) {
            if (ni) o << ",";
            o << json_escape(r.notes[ni]);
        }
        o << "]}";
    }
    o << "]}";
    return o.str();
}

std::string render_pdn_impedance_html(const PdnImpedanceReport& report) {
    std::ostringstream o;
    o.imbue(std::locale::classic());
    o << "<h2>Supply Rail PDN Impedance (Relative Comparison Only)</h2>\n";
    o << "<div class=\"panel\">\n";
    o << "<p class=\"meta\">Verdict: <code>" << html_escape(report.verdict)
      << "</code> &middot; " << html_escape(report.kill_criterion_note) << "</p>\n";
    o << "<h3>Model Limits</h3><ul>\n";
    for (const auto& lim : report.model_limits) {
        o << "<li>" << html_escape(lim) << "</li>\n";
    }
    o << "</ul>\n";

    for (const auto& [ref, r] : report.feedthroughs) {
        o << "<h3>Feedthrough " << html_escape(ref) << "</h3><p>" << wiring_text(r.wiring);
        if (!r.assessed) o << ". " << html_escape(r.refusal);
        else {
            o << ". Ground vias per side " << r.stubs_mm[0].size() << " and " << r.stubs_mm[1].size()
              << ". DC drop " << fmt_num(r.drop_v * 1000) << " mV.";
            for (const auto& point : r.sweep)
                if (point.hz == 1e8)
                    o << " Loss at 100 MHz " << fmt_num(point.loss_db, 2) << " dB. Baseline "
                      << fmt_num(point.baseline_db, 2) << " dB. Shared return penalty "
                      << fmt_num(point.shared_penalty_db, 2) << " dB.";
        }
        for (const auto code : r.findings) o << " <code>" << html_escape(code) << "</code>";
        o << "</p>\n";
    }
    if (report.rails.empty()) {
        o << "<p>No supply rails with decoupling capacitors or target entries were found.</p>\n";
        o << "</div>\n";
        return o.str();
    }

    for (const auto& r : report.rails) {
        o << "<h3>Rail <code>" << html_escape(r.rail_net) << "</code> (return <code>"
          << html_escape(r.return_net) << "</code>)</h3>\n";
        o << "<p class=\"meta\">Sweep: " << html_escape(fmt_freq(r.min_freq_hz)) << " to "
          << html_escape(fmt_freq(r.max_freq_hz)) << " &middot; Capacitors: "
          << r.fitted_capacitor_count << " fitted (" << r.dc_bias_capacitor_count
          << " with DC bias) &middot; Plane pair: "
          << (r.plane_pair.present ? (fmt_num(r.plane_pair.capacitance_f * 1e12, 1) + " pF") : "none")
          << " &middot; First cavity mode: " << html_escape(fmt_freq(r.plane_pair.first_cavity_mode_hz));
        if (r.target_impedance_ohm) {
            o << " &middot; Reference target Z = " << fmt_num(*r.target_impedance_ohm, 4)
              << " ohm (no pass/fail verdict)";
        }
        o << "</p>\n";

        if (!r.capacitors.empty()) {
            o << "<table><thead><tr><th>Ref</th><th>Value</th><th>C_eff</th><th>Source</th>"
              << "<th>ESR (ohm)</th><th>ESL (nH)</th><th>Mount L (nH)</th><th>SRF</th></tr></thead><tbody>\n";
            for (const auto& c : r.capacitors) {
                o << "<tr><td><code>" << html_escape(c.reference) << "</code></td><td>"
                  << html_escape(c.value) << "</td><td>" << html_escape(fmt_cap(c.effective_capacitance_f))
                  << "</td><td>" << html_escape(c.capacitance_source) << "</td><td>"
                  << fmt_num(c.esr_ohm, 4) << "</td><td>" << fmt_num(c.esl_h * 1e9, 3) << "</td><td>"
                  << fmt_num(c.mount_l_h * 1e9, 3) << "</td><td>" << html_escape(fmt_freq(c.srf_hz()))
                  << "</td></tr>\n";
            }
            o << "</tbody></table>\n";
        }

        if (!r.pins.empty()) {
            o << "<table><thead><tr><th>Pin</th><th>Min |Z| (ohm)</th><th>Max |Z| (ohm)</th>"
              << "<th>Max Freq</th><th>|Z| @ 1 MHz</th><th>|Z| @ 10 MHz</th><th>|Z| @ 100 MHz</th>"
              << "<th>Peaks</th></tr></thead><tbody>\n";
            for (const auto& p : r.pins) {
                o << "<tr><td><code>" << html_escape(p.component_ref) << "." << html_escape(p.pad_number)
                  << "</code></td><td>" << fmt_num(p.min_impedance_ohm, 4) << "</td><td>"
                  << fmt_num(p.max_impedance_ohm, 4) << "</td><td>" << html_escape(fmt_freq(p.max_impedance_hz))
                  << "</td><td>" << fmt_num(p.impedance_at_1mhz_ohm, 4) << "</td><td>"
                  << fmt_num(p.impedance_at_10mhz_ohm, 4) << "</td><td>"
                  << fmt_num(p.impedance_at_100mhz_ohm, 4) << "</td><td>";
                if (p.peaks.empty()) {
                    o << "none";
                } else {
                    for (std::size_t ki = 0; ki < p.peaks.size(); ++ki) {
                        const auto& pk = p.peaks[ki];
                        if (ki) o << "<br>";
                        o << "<strong>" << html_escape(pdn_peak_type_str(pk.type)) << "</strong> @ "
                          << html_escape(fmt_freq(pk.freq_hz)) << " (" << fmt_num(pk.impedance_ohm, 4)
                          << " ohm): " << html_escape(pk.description);
                    }
                }
                o << "</td></tr>\n";
            }
            o << "</tbody></table>\n";
        }
    }

    o << "</div>\n";
    return o.str();
}

}  // namespace kr
