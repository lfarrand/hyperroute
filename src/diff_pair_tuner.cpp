// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#include "kr/diff_pair_tuner.hpp"

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <iomanip>
#include <limits>
#include <map>
#include <set>
#include <sstream>
#include <string>
#include <utility>
#include <vector>

namespace kr {

const char* meander_candidate_kind_name(MeanderCandidateKind kind) {
    switch (kind) {
        case MeanderCandidateKind::NoChange: return "no_change";
        case MeanderCandidateKind::LocalSparse: return "local_sparse";
        case MeanderCandidateKind::BroadTrombone: return "broad_trombone";
        case MeanderCandidateKind::DenseMeander: return "dense_meander";
        case MeanderCandidateKind::RemoteMeander: return "remote_meander";
    }
    return "no_change";
}

bool meander_candidate_is_control(MeanderCandidateKind kind) {
    return kind == MeanderCandidateKind::DenseMeander || kind == MeanderCandidateKind::RemoteMeander;
}

namespace {

constexpr double kPi = 3.14159265358979323846;
constexpr double kSqrt2 = 1.41421356237309504880;
constexpr double kEpsUm = 1e-6;
constexpr const char* kTunedSpansPropertyKey = "hyperroute.tuned_skew_spans";

// KiCad 10 built-in board defaults when .kicad_pro omits them.
constexpr double kKiCadDefaultClearanceUm = 200.0;
constexpr double kKiCadDefaultMinHoleClearanceUm = 250.0;
constexpr double kKiCadDefaultMinEdgeClearanceUm = 500.0;

constexpr const char* kModelDisclaimer =
    "All effective-skew efficiencies, mode-conversion (|S_cd21|) proxies, return-loss (|S_dd11|) "
    "proxies, and impedance estimates are analytical or grounded in Step D4's simulated openEMS "
    "Copperhead ranking (hardware_calibrated = false; hardware accuracy claims withheld until "
    "de-embedded VNA coupon measurement).";

std::string format_clean_num(double v, int decimals = 4) {
    if (!std::isfinite(v)) return "0";
    if (std::abs(v) < 0.5e-9) v = 0.0;
    char buf[64];
    std::snprintf(buf, sizeof(buf), "%.*f", decimals, v);
    std::string s(buf);
    if (s.find('.') != std::string::npos) {
        while (!s.empty() && s.back() == '0') s.pop_back();
        if (!s.empty() && s.back() == '.') s.pop_back();
    }
    if (s == "-0") s = "0";
    return s;
}

std::string json_escape(std::string_view s) {
    std::ostringstream o;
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
        } else if (c < 0x20) {
            o << "\\u" << std::hex << std::setw(4) << std::setfill('0') << static_cast<int>(c) << std::dec;
        } else {
            o << static_cast<char>(c);
        }
    }
    o << '"';
    return o.str();
}

std::string json_num(double v, int decimals = 4) {
    if (!std::isfinite(v)) return "null";
    return format_clean_num(v, decimals);
}

std::string json_opt_num(const std::optional<double>& v, double scale = 1.0, int decimals = 4) {
    if (!v || !std::isfinite(*v)) return "null";
    return json_num(*v * scale, decimals);
}

std::string json_bool(bool b) { return b ? "true" : "false"; }

// Deterministic UUID (FNV-1a 128-bit split, matching kicad_pcb.cpp convention).
std::string deterministic_uuid(std::string_view seed) {
    std::uint64_t h1 = 14695981039346656037ULL;
    std::uint64_t h2 = 1099511628211ULL ^ 0x9e3779b97f4a7c15ULL;
    for (unsigned char c : seed) {
        h1 ^= c;
        h1 *= 1099511628211ULL;
        h2 ^= static_cast<std::uint64_t>(c) + 0x517cc1b727220a95ULL;
        h2 *= 1099511628211ULL;
    }
    h1 ^= h1 >> 33;
    h1 *= 0xff51afd7ed558ccdULL;
    h1 ^= h1 >> 33;
    h2 ^= h2 >> 33;
    h2 *= 0xc4ceb9fe1a85ec53ULL;
    h2 ^= h2 >> 33;

    // Version 4 + RFC 4122 variant bits for KiCad UUID compatibility.
    h1 = (h1 & 0xffffffffffff0fffULL) | 0x0000000000004000ULL;
    h2 = (h2 & 0x3fffffffffffffffULL) | 0x8000000000000000ULL;

    char buf[40];
    std::snprintf(buf, sizeof(buf), "%08x-%04x-%04x-%04x-%012llx",
                  static_cast<unsigned>((h1 >> 32) & 0xffffffffu),
                  static_cast<unsigned>((h1 >> 16) & 0xffffu),
                  static_cast<unsigned>(h1 & 0xffffu),
                  static_cast<unsigned>((h2 >> 48) & 0xffffu),
                  static_cast<unsigned long long>(h2 & 0xffffffffffffULL));
    return std::string(buf);
}

std::optional<MeanderCandidateKind> parse_candidate_kind(std::string_view name) {
    if (name == "no_change") return MeanderCandidateKind::NoChange;
    if (name == "local_sparse") return MeanderCandidateKind::LocalSparse;
    if (name == "broad_trombone") return MeanderCandidateKind::BroadTrombone;
    if (name == "dense_meander") return MeanderCandidateKind::DenseMeander;
    if (name == "remote_meander") return MeanderCandidateKind::RemoteMeander;
    return std::nullopt;
}

double snap_tenth_um(double um) { return std::round(um * 10.0) / 10.0; }

Vec2 snap_pt(Vec2 p) { return {snap_tenth_um(p.x), snap_tenth_um(p.y)}; }

bool pts_near(Vec2 a, Vec2 b, double tol = 2.0) { return norm(a - b) <= tol; }

// ---------------------------------------------------------------------------
// Native KiCad obstacle & exact clearance context (Edge.Cuts, pads, segs, vias, keepouts)
// ---------------------------------------------------------------------------

struct EdgeSegment {
    Vec2 a;
    Vec2 b;
    double half_stroke_um = 0.0;
    Box bbox;
};

struct PadObstacle {
    Shape shape;
    Box bbox;
    std::string net_name;
    std::vector<int> layers;
    double drill_um = 0.0;
    Vec2 pos;
};

struct SegObstacle {
    Vec2 a;
    Vec2 b;
    double half_w = 0.0;
    Box bbox;
    int layer = -1;
    std::string net_name;
    std::size_t top_level_index = 0;
};

struct ViaObstacle {
    Vec2 pos;
    double copper_r = 0.0;
    double drill_r = 0.0;
    std::vector<int> span_layers;
    std::string net_name;
};

struct DrillObstacle {
    Vec2 pos;
    double drill_r = 0.0;
    std::string net_name;
};

struct KeepoutObstacle {
    Shape shape;
    Box bbox;
    std::vector<int> layers;
    bool block_tracks = true;
};

struct ZoneObstacle {
    Shape shape;
    Box bbox;
    int layer = -1;
    std::string net_name;
};

bool layer_list_contains(const std::vector<int>& layers, int l) {
    return std::find(layers.begin(), layers.end(), l) != layers.end();
}

void append_arc_edges(Vec2 s, Vec2 m, Vec2 e, double half_stroke, std::vector<EdgeSegment>& out) {
    const double ax = s.x, ay = s.y;
    const double bx = m.x, by = m.y;
    const double cx = e.x, cy = e.y;
    const double d = 2.0 * (ax * (by - cy) + bx * (cy - ay) + cx * (ay - by));
    if (std::abs(d) < 1e-6) {
        out.push_back({s, e, half_stroke, Shape::capsule(s, e, half_stroke).bbox()});
        return;
    }
    const double a2 = ax * ax + ay * ay;
    const double b2 = bx * bx + by * by;
    const double c2 = cx * cx + cy * cy;
    const Vec2 center{(a2 * (by - cy) + b2 * (cy - ay) + c2 * (ay - by)) / d,
                      (a2 * (cx - bx) + b2 * (ax - cx) + c2 * (bx - ax)) / d};
    const double r = norm(s - center);
    auto norm_ccw = [](double ang) {
        while (ang < 0.0) ang += 2.0 * kPi;
        while (ang >= 2.0 * kPi) ang -= 2.0 * kPi;
        return ang;
    };
    const double a0 = std::atan2(s.y - center.y, s.x - center.x);
    const double am = std::atan2(m.y - center.y, m.x - center.x);
    const double a1 = std::atan2(e.y - center.y, e.x - center.x);
    const double dm = norm_ccw(am - a0);
    const double d1 = norm_ccw(a1 - a0);
    const double sweep = (dm <= d1) ? d1 : (d1 - 2.0 * kPi);
    constexpr int kSteps = 16;
    Vec2 prev = s;
    for (int i = 1; i <= kSteps; ++i) {
        const double ang = a0 + sweep * (static_cast<double>(i) / kSteps);
        const Vec2 cur = (i == kSteps) ? e : Vec2{center.x + r * std::cos(ang), center.y + r * std::sin(ang)};
        out.push_back({prev, cur, half_stroke, Shape::capsule(prev, cur, half_stroke).bbox()});
        prev = cur;
    }
}

void extract_edge_cuts(const KiCadPcb& pcb, std::vector<EdgeSegment>& edges,
                       std::vector<Vec2>& outline_poly) {
    edges.clear();
    outline_poly.clear();

    auto get_half_stroke = [](const KiCadSExpr& node) -> double {
        if (const auto* st = node.find("stroke")) {
            if (const auto* w = st->find("width"); w && w->size() >= 2) {
                return std::max(0.0, w->number_at(1) * 500.0);
            }
        }
        if (const auto* w = node.find("width"); w && w->size() >= 2) {
            return std::max(0.0, w->number_at(1) * 500.0);
        }
        return 0.0;
    };

    auto add_seg = [&](Vec2 a, Vec2 b, double hs) {
        if (norm(b - a) < 1e-6) return;
        edges.push_back({a, b, hs, Shape::capsule(a, b, hs).bbox()});
    };

    for (std::size_t idx = 1; idx < pcb.root.size(); ++idx) {
        const auto& item = pcb.root.items[idx];
        if (!item.is_list) continue;
        const auto* ln = item.find("layer");
        if (!ln || ln->size() < 2 || ln->items[1].is_list || ln->items[1].atom != "Edge.Cuts") continue;

        const std::string& h = item.head();
        const double hs = get_half_stroke(item);
        if (h == "gr_line") {
            const auto* st = item.find("start");
            const auto* en = item.find("end");
            if (st && en && st->size() >= 3 && en->size() >= 3) {
                add_seg({st->number_at(1) * 1000.0, st->number_at(2) * 1000.0},
                        {en->number_at(1) * 1000.0, en->number_at(2) * 1000.0}, hs);
            }
        } else if (h == "gr_rect") {
            const auto* st = item.find("start");
            const auto* en = item.find("end");
            if (st && en && st->size() >= 3 && en->size() >= 3) {
                const double x0 = st->number_at(1) * 1000.0;
                const double y0 = st->number_at(2) * 1000.0;
                const double x1 = en->number_at(1) * 1000.0;
                const double y1 = en->number_at(2) * 1000.0;
                add_seg({x0, y0}, {x1, y0}, hs);
                add_seg({x1, y0}, {x1, y1}, hs);
                add_seg({x1, y1}, {x0, y1}, hs);
                add_seg({x0, y1}, {x0, y0}, hs);
            }
        } else if (h == "gr_poly") {
            if (const auto* pts = item.find("pts")) {
                std::vector<Vec2> poly;
                for (std::size_t k = 1; k < pts->size(); ++k) {
                    const auto& pt = pts->items[k];
                    if (pt.is_list && pt.head() == "xy" && pt.size() >= 3) {
                        poly.push_back({pt.number_at(1) * 1000.0, pt.number_at(2) * 1000.0});
                    }
                }
                for (std::size_t k = 0; k < poly.size(); ++k) {
                    add_seg(poly[k], poly[(k + 1) % poly.size()], hs);
                }
            }
        } else if (h == "gr_arc") {
            const auto* st = item.find("start");
            const auto* md = item.find("mid");
            const auto* en = item.find("end");
            if (st && md && en && st->size() >= 3 && md->size() >= 3 && en->size() >= 3) {
                append_arc_edges({st->number_at(1) * 1000.0, st->number_at(2) * 1000.0},
                                 {md->number_at(1) * 1000.0, md->number_at(2) * 1000.0},
                                 {en->number_at(1) * 1000.0, en->number_at(2) * 1000.0}, hs, edges);
            }
        } else if (h == "gr_circle") {
            const auto* ct = item.find("center");
            const auto* en = item.find("end");
            if (ct && en && ct->size() >= 3 && en->size() >= 3) {
                const Vec2 c{ct->number_at(1) * 1000.0, ct->number_at(2) * 1000.0};
                const Vec2 e{en->number_at(1) * 1000.0, en->number_at(2) * 1000.0};
                const double r = norm(e - c);
                constexpr int kSteps = 32;
                for (int i = 0; i < kSteps; ++i) {
                    const double a0 = (2.0 * kPi * i) / kSteps;
                    const double a1 = (2.0 * kPi * ((i + 1) % kSteps)) / kSteps;
                    add_seg({c.x + r * std::cos(a0), c.y + r * std::sin(a0)},
                            {c.x + r * std::cos(a1), c.y + r * std::sin(a1)}, hs);
                }
            }
        }
    }

    if (edges.size() >= 3) {
        std::vector<bool> used(edges.size(), false);
        double best_area = -1.0;
        for (std::size_t start_i = 0; start_i < edges.size(); ++start_i) {
            if (used[start_i]) continue;
            std::vector<Vec2> chain;
            used[start_i] = true;
            chain.push_back(edges[start_i].a);
            Vec2 cur = edges[start_i].b;
            bool closed = false;
            for (std::size_t step = 0; step < edges.size(); ++step) {
                if (chain.size() >= 3 && norm(cur - chain.front()) <= 50.0) {
                    closed = true;
                    break;
                }
                std::size_t best_j = edges.size();
                bool flip = false;
                double best_d = 50.0;
                for (std::size_t j = 0; j < edges.size(); ++j) {
                    if (used[j]) continue;
                    const double da = norm(edges[j].a - cur);
                    if (da < best_d) {
                        best_d = da;
                        best_j = j;
                        flip = false;
                    }
                    const double db = norm(edges[j].b - cur);
                    if (db < best_d) {
                        best_d = db;
                        best_j = j;
                        flip = true;
                    }
                }
                if (best_j == edges.size()) break;
                used[best_j] = true;
                chain.push_back(cur);
                cur = flip ? edges[best_j].a : edges[best_j].b;
            }
            if (closed && chain.size() >= 3) {
                double area2 = 0.0;
                for (std::size_t k = 0; k < chain.size(); ++k) {
                    const Vec2 p = chain[k];
                    const Vec2 q = chain[(k + 1) % chain.size()];
                    area2 += p.x * q.y - q.x * p.y;
                }
                const double abs_area = std::abs(area2) * 0.5;
                if (abs_area > best_area) {
                    best_area = abs_area;
                    outline_poly = std::move(chain);
                }
            }
        }
    }
}

struct ClearanceRules {
    double clearance_um = kKiCadDefaultClearanceUm;
    double pair_gap_um = kKiCadDefaultClearanceUm;
    double hole_clearance_um = kKiCadDefaultMinHoleClearanceUm;
    double edge_clearance_um = kKiCadDefaultMinEdgeClearanceUm;
    double static_margin_um = 10.0;
    double routed_margin_um = 1.0;
};

struct TunerBoardContext {
    std::vector<std::string> copper_layers;
    std::map<std::string, int> layer_to_idx;
    std::vector<EdgeSegment> edge_segments;
    std::vector<Vec2> board_outline;
    bool has_outline = false;

    std::vector<PadObstacle> pads;
    std::vector<SegObstacle> static_segs;
    std::vector<ViaObstacle> static_vias;
    std::vector<DrillObstacle> static_drills;
    std::vector<KeepoutObstacle> keepouts;
    std::vector<ZoneObstacle> filled_zones;

    void add_obstacle(const KiCadSegment& seg) {
        const int li = layer_index(seg.layer);
        if (li < 0) return;
        const double hw = seg.width_um * 0.5;
        const Box bb = Shape::capsule(seg.start_um, seg.end_um, hw).bbox();
        static_segs.push_back({seg.start_um, seg.end_um, hw, bb, li, seg.net_name, seg.top_level_index});
    }

    explicit TunerBoardContext(const KiCadPcb& p) {
        copper_layers = p.copper_layer_names();
        for (int i = 0; i < static_cast<int>(copper_layers.size()); ++i) {
            layer_to_idx[copper_layers[static_cast<std::size_t>(i)]] = i;
        }
        extract_edge_cuts(p, edge_segments, board_outline);
        has_outline = !board_outline.empty();

        for (const auto& fp : p.footprints) {
            for (const auto& pad : fp.pads) {
                std::vector<int> lidxs;
                for (const auto& lname : pad.copper_layers) {
                    auto it = layer_to_idx.find(lname);
                    if (it != layer_to_idx.end()) lidxs.push_back(it->second);
                }
                if (!lidxs.empty()) {
                    Shape sh = pad.copper_shape_world();
                    Box bb = sh.bbox();
                    pads.push_back({std::move(sh), bb, pad.net_name, std::move(lidxs), pad.drill_um, pad.position_um});
                }
                if (pad.drill_um > kEpsUm) {
                    static_drills.push_back({pad.position_um, pad.drill_um * 0.5, pad.net_name});
                }
            }
        }

        for (const auto& seg : p.segments) add_obstacle(seg);
        for (const auto& arc : p.arcs) {
            for (const auto& chord : arc.chords(true)) add_obstacle(chord);
        }

        for (const auto& via : p.vias) {
            std::vector<int> span;
            for (const auto& l : via.span_layers) {
                auto it = layer_to_idx.find(l);
                if (it != layer_to_idx.end()) span.push_back(it->second);
            }
            if (span.empty()) {
                for (int i = 0; i < static_cast<int>(copper_layers.size()); ++i) span.push_back(i);
            }
            static_vias.push_back({via.position_um, via.size_um * 0.5, via.drill_um * 0.5, span, via.net_name});
            if (via.drill_um > kEpsUm) {
                static_drills.push_back({via.position_um, via.drill_um * 0.5, via.net_name});
            }
        }

        for (const auto& z : p.zones) {
            if (z.is_keepout && z.outline_um.size() >= 3) {
                KeepoutObstacle ko;
                ko.shape = Shape::polygon(z.outline_um);
                ko.bbox = ko.shape.bbox();
                for (const auto& l : z.layers) {
                    auto it = layer_to_idx.find(l);
                    if (it != layer_to_idx.end()) ko.layers.push_back(it->second);
                }
                if (z.top_level_index < p.root.items.size()) {
                    if (const auto* kn = p.root.items[z.top_level_index].find("keepout")) {
                        if (const auto* tr = kn->find("tracks"); tr && tr->size() >= 2) {
                            ko.block_tracks = (tr->atom_at(1) == "not_allowed");
                        }
                    }
                }
                if (!ko.layers.empty() && ko.block_tracks) keepouts.push_back(std::move(ko));
            } else if (!z.is_keepout) {
                for (const auto& fp : z.filled_polygons) {
                    auto it = layer_to_idx.find(fp.layer);
                    if (it == layer_to_idx.end() || fp.pts_um.size() < 3) continue;
                    Shape sh = Shape::polygon(fp.pts_um);
                    filled_zones.push_back({std::move(sh), fp.bbox_um, it->second, fp.net_name});
                }
            }
        }
    }

    int layer_index(std::string_view name) const {
        auto it = layer_to_idx.find(std::string(name));
        return it == layer_to_idx.end() ? -1 : it->second;
    }

    bool segment_inside_edges(Vec2 a, Vec2 b, double half_w, const ClearanceRules& r) const {
        if (has_outline) {
            if (!point_in_polygon(a, board_outline) || !point_in_polygon(b, board_outline)) return false;
        }
        const double req_base = half_w + r.edge_clearance_um + r.static_margin_um;
        const Box sbb = Shape::capsule(a, b, 0.0).bbox();
        for (const auto& es : edge_segments) {
            const double req = req_base + es.half_stroke_um;
            if (sbb.x1 + req < es.bbox.x0 || sbb.x0 - req > es.bbox.x1 ||
                sbb.y1 + req < es.bbox.y0 || sbb.y0 - req > es.bbox.y1) {
                continue;
            }
            if (dist_segment_segment(a, b, es.a, es.b) + kEpsUm < req) return false;
        }
        return true;
    }

    bool segment_clear(int layer, Vec2 a, Vec2 b, double half_w, std::string_view net,
                       std::string_view mate_net, const std::set<std::size_t>& skip_top_indices,
                       const ClearanceRules& r, const std::vector<Box>& extra_keepouts,
                       std::string* blocker_out = nullptr) const {
        if (!segment_inside_edges(a, b, half_w, r)) {
            if (blocker_out) *blocker_out = "board edge clearance violation";
            return false;
        }

        const Box sbb = Shape::capsule(a, b, 0.0).bbox();
        const double static_clr = half_w + r.clearance_um + r.static_margin_um;
        const double mate_clr = half_w + std::min(r.clearance_um, r.pair_gap_um) + r.routed_margin_um;
        const double static_hole_clr = half_w + r.hole_clearance_um + r.static_margin_um;

        for (const auto& pad : pads) {
            if (pad.net_name == net) continue;
            if (!layer_list_contains(pad.layers, layer)) continue;
            if (sbb.x1 + static_clr < pad.bbox.x0 || sbb.x0 - static_clr > pad.bbox.x1 ||
                sbb.y1 + static_clr < pad.bbox.y0 || sbb.y0 - static_clr > pad.bbox.y1) {
                continue;
            }
            if (segment_closer_than(a, b, pad.shape, static_clr)) {
                if (blocker_out) *blocker_out = "pad clearance violation against net '" + pad.net_name + "'";
                return false;
            }
        }

        for (const auto& dr : static_drills) {
            if (dr.net_name == net) continue;
            const double req = dr.drill_r + static_hole_clr;
            if (sbb.x1 + req < dr.pos.x || sbb.x0 - req > dr.pos.x ||
                sbb.y1 + req < dr.pos.y || sbb.y0 - req > dr.pos.y) {
                continue;
            }
            if (dist_point_segment(dr.pos, a, b) + kEpsUm < req) {
                if (blocker_out) *blocker_out = "drill hole clearance violation against net '" + dr.net_name + "'";
                return false;
            }
        }

        for (const auto& s : static_segs) {
            if (s.layer != layer) continue;
            if (skip_top_indices.count(s.top_level_index)) continue;
            if (s.net_name == net) continue;
            const double clr = (s.net_name == mate_net) ? mate_clr : static_clr;
            const double req = s.half_w + clr;
            if (sbb.x1 + req < s.bbox.x0 || sbb.x0 - req > s.bbox.x1 ||
                sbb.y1 + req < s.bbox.y0 || sbb.y0 - req > s.bbox.y1) {
                continue;
            }
            if (dist_segment_segment(a, b, s.a, s.b) + kEpsUm < req) {
                if (blocker_out) *blocker_out = "track clearance violation against net '" + s.net_name + "'";
                return false;
            }
        }

        for (const auto& v : static_vias) {
            if (v.net_name == net) continue;
            if (layer_list_contains(v.span_layers, layer)) {
                const double req = v.copper_r + static_clr;
                if (dist_point_segment(v.pos, a, b) + kEpsUm < req) {
                    if (blocker_out) *blocker_out = "via copper clearance violation against net '" + v.net_name + "'";
                    return false;
                }
            }
        }

        for (const auto& ko : keepouts) {
            if (!ko.block_tracks || !layer_list_contains(ko.layers, layer)) continue;
            const double req = half_w + r.static_margin_um;
            if (sbb.x1 + req < ko.bbox.x0 || sbb.x0 - req > ko.bbox.x1 ||
                sbb.y1 + req < ko.bbox.y0 || sbb.y0 - req > ko.bbox.y1) {
                continue;
            }
            if (segment_closer_than(a, b, ko.shape, req)) {
                if (blocker_out) *blocker_out = "keepout zone obstruction";
                return false;
            }
        }

        for (const auto& kb : extra_keepouts) {
            const std::vector<Vec2> rect = {{kb.x0, kb.y0}, {kb.x1, kb.y0}, {kb.x1, kb.y1}, {kb.x0, kb.y1}};
            const Shape sh = Shape::polygon(rect);
            const double req = half_w + r.static_margin_um;
            if (sbb.x1 + req < kb.x0 || sbb.x0 - req > kb.x1 ||
                sbb.y1 + req < kb.y0 || sbb.y0 - req > kb.y1) {
                continue;
            }
            if (segment_closer_than(a, b, sh, req)) {
                if (blocker_out) *blocker_out = "extra keepout box obstruction";
                return false;
            }
        }

        for (const auto& z : filled_zones) {
            if (z.layer != layer || z.net_name == net) continue;
            if (sbb.x1 + static_clr < z.bbox.x0 || sbb.x0 - static_clr > z.bbox.x1 ||
                sbb.y1 + static_clr < z.bbox.y0 || sbb.y0 - static_clr > z.bbox.y1) {
                continue;
            }
            if (segment_closer_than(a, b, z.shape, static_clr)) {
                if (blocker_out) *blocker_out = "filled zone clearance violation against net '" + z.net_name + "'";
                return false;
            }
        }

        return true;
    }

    // Check that candidate meander polyline has no self-overlap against other segments of the same net
    // (ignoring segments adjacent to the replaced span's endpoints) and maintains `min_self_gap_um`
    // between anti-parallel meander fingers while forbidding any self-intersection.
    bool polyline_self_clear(int layer, const std::vector<Vec2>& pts, double width_um,
                             std::string_view net, std::size_t skip_top_idx,
                             Vec2 orig_start, Vec2 orig_end, double min_self_gap_um,
                             double clearance_um, std::string* blocker_out = nullptr) const {
        const std::size_t n_segs = (pts.size() >= 2) ? (pts.size() - 1) : 0;
        const double req_finger_center = width_um + min_self_gap_um;

        for (std::size_t i = 0; i < n_segs; ++i) {
            const Vec2 di = pts[i + 1] - pts[i];
            const double li = norm(di);
            if (li <= kEpsUm) continue;
            const Vec2 ui = di * (1.0 / li);
            for (std::size_t j = i + 2; j < n_segs; ++j) {
                const Vec2 dj = pts[j + 1] - pts[j];
                const double lj = norm(dj);
                if (lj <= kEpsUm) continue;
                const Vec2 uj = dj * (1.0 / lj);
                const double d = dist_segment_segment(pts[i], pts[i + 1], pts[j], pts[j + 1]);
                if (d <= 1.0) {
                    if (blocker_out) *blocker_out = "meander self-intersection between non-adjacent segments";
                    return false;
                }
                // Anti-parallel meander fingers (opposing risers/returns) must respect min_self_gap_um.
                if (dot(ui, uj) < -0.5 && d + 1e-3 < req_finger_center) {
                    if (blocker_out) *blocker_out = "meander self-spacing violation between opposing fingers";
                    return false;
                }
            }
        }

        for (const auto& s : static_segs) {
            if (s.layer != layer || s.net_name != net || s.top_level_index == skip_top_idx) continue;
            const bool touches_start = pts_near(s.a, orig_start) || pts_near(s.b, orig_start);
            const bool touches_end = pts_near(s.a, orig_end) || pts_near(s.b, orig_end);
            for (std::size_t i = 0; i < n_segs; ++i) {
                if (i == 0 && touches_start) continue;
                if (i + 1 == n_segs && touches_end) continue;
                const double gap = (touches_start || touches_end) ? 1.0 : clearance_um;
                const double req = width_um * 0.5 + s.half_w + gap;
                if (dist_segment_segment(pts[i], pts[i + 1], s.a, s.b) + 1e-3 < req) {
                    if (blocker_out) *blocker_out = "meander encroaches on existing copper of same leg";
                    return false;
                }
            }
        }
        return true;
    }
};

ClearanceRules resolve_clearance_rules(const KiCadPcb& pcb, const DiffPairIntent& intent,
                                       const KiCadDesignRules* rules, std::string_view layer,
                                       double static_margin_um, double routed_margin_um,
                                       bool use_kicad_defaults) {
    ClearanceRules out;
    out.static_margin_um = static_margin_um;
    out.routed_margin_um = routed_margin_um;
    if (rules) {
        const ResolvedPairRules resolved = resolve_diff_pair_rules(pcb, intent, *rules, layer);
        if (resolved.effective_clearance_um > kEpsUm) out.clearance_um = resolved.effective_clearance_um;
        if (resolved.effective_gap_um > kEpsUm) out.pair_gap_um = resolved.effective_gap_um;
        else out.pair_gap_um = out.clearance_um;

        if (rules->board_rules.min_hole_clearance_um) {
            out.hole_clearance_um = *rules->board_rules.min_hole_clearance_um;
        } else if (!use_kicad_defaults) {
            out.hole_clearance_um = out.clearance_um;
        }
        if (rules->board_rules.min_copper_edge_clearance_um) {
            out.edge_clearance_um = *rules->board_rules.min_copper_edge_clearance_um;
        } else if (!use_kicad_defaults) {
            out.edge_clearance_um = out.clearance_um;
        }
    } else if (intent.preferred_gap_um && *intent.preferred_gap_um > kEpsUm) {
        out.pair_gap_um = *intent.preferred_gap_um;
    }
    return out;
}

// ---------------------------------------------------------------------------
// Eligible tuning span discovery and skew-onset localization
// ---------------------------------------------------------------------------

struct CandidateSpan {
    const RoutedSpan* routed_span = nullptr;
    const KiCadSegment* pcb_seg = nullptr;
    bool reversed_vs_pcb = false;  // true if routed_span goes pcb_seg.end -> pcb_seg.start
    Vec2 start_um;
    Vec2 end_um;
    Vec2 tangent;
    Vec2 outward_normal;
    double length_um = 0.0;
    double width_um = 0.0;
    double start_dist_um = 0.0;
    double end_dist_um = 0.0;
    double distance_from_onset_um = 0.0;
    double target_deficit_um = 0.0;
    double ps_per_um = 0.0;
    int layer_idx = -1;
};

double locate_skew_onset_distance_um(const DiffPairInspectReport& baseline, const std::string& earlier_leg) {
    if (baseline.skew_profile.empty()) return 0.0;
    const bool use_delay = baseline.delay_available && baseline.end_to_end_delay_skew_ps.has_value();
    const double final_val =
        use_delay ? *baseline.end_to_end_delay_skew_ps : baseline.end_to_end_length_mismatch_um;
    const double target_sign = (final_val < 0.0) ? -1.0 : 1.0;
    const double peak_abs = use_delay ? (baseline.peak_local_delay_skew.valid ? baseline.peak_local_delay_skew.abs_value
                                                                               : std::abs(final_val))
                                      : (baseline.peak_local_length_mismatch.valid
                                             ? baseline.peak_local_length_mismatch.abs_value
                                             : std::abs(final_val));
    const double ref_mag = std::max(std::abs(final_val), peak_abs);
    if (ref_mag <= kEpsUm) return 0.0;

    // Earliest station where skew reaches >= 50% of its magnitude with matching polarity.
    const double thresh = 0.5 * ref_mag;
    for (const auto& st : baseline.skew_profile) {
        const double v = (use_delay && st.signed_delay_skew_ps) ? *st.signed_delay_skew_ps
                                                                : st.signed_length_mismatch_um;
        if (v * target_sign >= thresh - 1e-6) {
            return (earlier_leg == "P") ? st.leg_p_dist_um : st.leg_n_dist_um;
        }
    }
    if (use_delay && baseline.peak_local_delay_skew.valid) {
        return (earlier_leg == "P") ? baseline.peak_local_delay_skew.leg_p_distance_from_source_um
                                    : baseline.peak_local_delay_skew.leg_n_distance_from_source_um;
    }
    if (baseline.peak_local_length_mismatch.valid) {
        return (earlier_leg == "P") ? baseline.peak_local_length_mismatch.leg_p_distance_from_source_um
                                    : baseline.peak_local_length_mismatch.leg_n_distance_from_source_um;
    }
    return 0.0;
}

const KiCadSegment* match_pcb_segment(const KiCadPcb& pcb, const RoutedSpan& sp, std::string_view net_name,
                                      bool& reversed_out) {
    reversed_out = false;
    if (sp.arc_chord) return nullptr;
    if (!sp.segment_uuid.empty()) {
        for (const auto& s : pcb.segments) {
            if (s.uuid == sp.segment_uuid && s.layer == sp.layer && s.net_name == net_name) {
                reversed_out = pts_near(s.end_um, sp.start_um) && pts_near(s.start_um, sp.end_um);
                return &s;
            }
        }
    }
    for (const auto& s : pcb.segments) {
        if (s.layer != sp.layer || s.net_name != net_name) continue;
        if (pts_near(s.start_um, sp.start_um) && pts_near(s.end_um, sp.end_um)) {
            reversed_out = false;
            return &s;
        }
        if (pts_near(s.end_um, sp.start_um) && pts_near(s.start_um, sp.end_um)) {
            reversed_out = true;
            return &s;
        }
    }
    return nullptr;
}

Vec2 compute_outward_normal(const RoutedSpan& sp, const RoutedPairLeg& mate_leg) {
    const Vec2 t = (sp.end_um - sp.start_um) * (1.0 / std::max(kEpsUm, sp.length_um));
    const Vec2 n_left{-t.y, t.x};
    const Vec2 mid = (sp.start_um + sp.end_um) * 0.5;

    double best_d = std::numeric_limits<double>::infinity();
    Vec2 best_proj = mid;
    bool found = false;
    for (const auto& m : mate_leg.spans) {
        if (m.layer != sp.layer || m.length_um <= kEpsUm) continue;
        const Vec2 md = m.end_um - m.start_um;
        const double u = std::clamp(dot(mid - m.start_um, md) / (m.length_um * m.length_um), 0.0, 1.0);
        const Vec2 proj = m.start_um + md * u;
        const double d = norm(mid - proj);
        if (d < best_d) {
            best_d = d;
            best_proj = proj;
            found = true;
        }
    }
    if (!found || best_d <= kEpsUm) return n_left;
    const Vec2 away = mid - best_proj;
    return (dot(away, n_left) >= 0.0) ? n_left : Vec2{t.y, -t.x};
}

double layer_ps_per_um(const DiffPairInspectReport& report, std::string_view layer) {
    for (const auto& lp : report.layer_propagation) {
        if (lp.layer == layer && lp.ps_per_mm > 0.0) return lp.ps_per_mm / 1000.0;
    }
    if (!report.layer_propagation.empty() && report.layer_propagation.front().ps_per_mm > 0.0) {
        return report.layer_propagation.front().ps_per_mm / 1000.0;
    }
    return 0.0;
}

std::vector<CandidateSpan> collect_candidate_spans(const KiCadPcb& pcb, const RoutedPairView& view,
                                                   const DiffPairInspectReport& baseline,
                                                   const TunerBoardContext& ctx,
                                                   const std::string& earlier_leg,
                                                   double onset_dist_um,
                                                   bool target_delay_matching,
                                                   const DiffPairTuneOptions& options) {
    const RoutedPairLeg& target_leg = (earlier_leg == "P") ? view.leg_p : view.leg_n;
    const RoutedPairLeg& mate_leg = (earlier_leg == "P") ? view.leg_n : view.leg_p;

    std::vector<CandidateSpan> out;
    for (const auto& sp : target_leg.spans) {
        if (sp.length_um < 2.0 * options.lead_margin_um + 3.0 * sp.width_um) continue;
        bool rev = false;
        const KiCadSegment* seg = match_pcb_segment(pcb, sp, target_leg.net_name, rev);
        // Never replace a locked track or only part of a track at a branch.
        if (!seg || seg->locked || std::abs(seg->length_um() - sp.length_um) > kEpsUm) continue;
        const int lidx = ctx.layer_index(sp.layer);
        if (lidx < 0) continue;

        CandidateSpan cs;
        cs.routed_span = &sp;
        cs.pcb_seg = seg;
        cs.reversed_vs_pcb = rev;
        cs.start_um = sp.start_um;
        cs.end_um = sp.end_um;
        cs.length_um = sp.length_um;
        cs.width_um = sp.width_um;
        cs.tangent = (sp.end_um - sp.start_um) * (1.0 / sp.length_um);
        cs.outward_normal = compute_outward_normal(sp, mate_leg);
        cs.start_dist_um = sp.start_dist_um;
        cs.end_dist_um = sp.end_dist_um;
        cs.layer_idx = lidx;
        cs.ps_per_um = layer_ps_per_um(baseline, sp.layer);

        if (target_delay_matching && baseline.delay_available && baseline.end_to_end_delay_skew_ps &&
            cs.ps_per_um > 0.0) {
            cs.target_deficit_um = std::abs(*baseline.end_to_end_delay_skew_ps) / cs.ps_per_um;
        } else {
            cs.target_deficit_um = std::abs(baseline.end_to_end_length_mismatch_um);
        }

        const double lo = sp.start_dist_um + options.lead_margin_um;
        const double hi = std::max(lo, sp.end_dist_um - options.lead_margin_um);
        if (onset_dist_um < lo) cs.distance_from_onset_um = lo - onset_dist_um;
        else if (onset_dist_um > hi) cs.distance_from_onset_um = onset_dist_um - hi;
        else cs.distance_from_onset_um = 0.0;

        out.push_back(cs);
    }
    return out;
}

// ---------------------------------------------------------------------------
// Exact 45°-mitred meander polyline generator
// ---------------------------------------------------------------------------

struct MeanderBuildSpec {
    int bumps = 1;
    double amplitude_um = 0.0;
    double miter_um = 0.0;
    double flat_top_um = 0.0;
    double spacer_um = 0.0;
    double inter_finger_gap_um = 0.0;
    double min_self_gap_um = 0.0;
    double longitudinal_span_um = 0.0;
    double expected_delta_l_um = 0.0;
};

double bump_delta_l(double h, double miter) {
    if (h <= 2.0 * miter) return 2.0 * (kSqrt2 - 1.0) * h;
    return 2.0 * h - 4.0 * (2.0 - kSqrt2) * miter;
}

double bump_base_span(double h, double miter, double flat_top) {
    if (h <= 2.0 * miter) return 2.0 * h + flat_top;
    return 4.0 * miter + flat_top;
}

double solve_amplitude_for_delta_l(double delta_l_one, double miter) {
    const double pure45_max = 4.0 * (kSqrt2 - 1.0) * miter;
    if (delta_l_one <= pure45_max) {
        return delta_l_one / (2.0 * (kSqrt2 - 1.0));
    }
    return 0.5 * (delta_l_one + 4.0 * (2.0 - kSqrt2) * miter);
}

struct GeneratedPolyline {
    std::vector<Vec2> full_pts;        // start_um -> [meander pts] -> end_um
    std::size_t meander_first_seg = 0; // inclusive segment index in full_pts
    std::size_t meander_last_seg = 0;  // exclusive segment index in full_pts
    double added_length_um = 0.0;
    Vec2 excursion_start_um;
    Vec2 excursion_end_um;
    Box copper_bbox_um;
};

GeneratedPolyline construct_meander_polyline(const CandidateSpan& span, double s_start_um,
                                             const MeanderBuildSpec& spec) {
    GeneratedPolyline gp;
    const Vec2 t = span.tangent;
    const Vec2 n = span.outward_normal;
    auto pt = [&](double s, double off) -> Vec2 { return snap_pt(span.start_um + t * s + n * off); };

    gp.full_pts.push_back(span.start_um);
    if (s_start_um > 1.0) {
        gp.full_pts.push_back(pt(s_start_um, 0.0));
    }
    gp.meander_first_seg = gp.full_pts.size() - 1;
    gp.excursion_start_um = gp.full_pts.back();

    double s = s_start_um;
    const double h = spec.amplitude_um;
    const double m = spec.miter_um;
    const double f = spec.flat_top_um;

    auto push_if_moved = [&](Vec2 p) {
        if (norm(p - gp.full_pts.back()) > 0.5) gp.full_pts.push_back(p);
    };

    for (int b = 0; b < spec.bumps; ++b) {
        if (b > 0 && spec.spacer_um > 1.0) {
            s += spec.spacer_um;
            push_if_moved(pt(s, 0.0));
        }
        if (h <= 2.0 * m + 1e-3) {
            // Pure 45-degree mitred trapezoid excursion.
            s += h;
            push_if_moved(pt(s, h));
            if (f > 1.0) {
                s += f;
                push_if_moved(pt(s, h));
            }
            s += h;
            push_if_moved(pt(s, 0.0));
        } else {
            // 45-degree chamfered vertical-riser trombone excursion.
            s += m;
            push_if_moved(pt(s, m));
            push_if_moved(pt(s, h - m));
            s += m;
            push_if_moved(pt(s, h));
            if (f > 1.0) {
                s += f;
                push_if_moved(pt(s, h));
            }
            s += m;
            push_if_moved(pt(s, h - m));
            push_if_moved(pt(s, m));
            s += m;
            push_if_moved(pt(s, 0.0));
        }
    }

    gp.excursion_end_um = gp.full_pts.back();
    gp.meander_last_seg = gp.full_pts.size() - 1;

    if (norm(span.end_um - gp.full_pts.back()) > 1.0) {
        gp.full_pts.push_back(span.end_um);
    } else {
        gp.full_pts.back() = span.end_um;
    }

    double total_len = 0.0;
    for (std::size_t i = 0; i + 1 < gp.full_pts.size(); ++i) {
        total_len += norm(gp.full_pts[i + 1] - gp.full_pts[i]);
    }
    gp.added_length_um = std::max(0.0, total_len - span.length_um);

    const double hw = span.width_um * 0.5;
    for (std::size_t i = gp.meander_first_seg; i < gp.meander_last_seg; ++i) {
        gp.copper_bbox_um.add(Shape::capsule(gp.full_pts[i], gp.full_pts[i + 1], hw).bbox());
    }
    return gp;
}

// Build candidate geometry specs for each meander topology on `span`.
std::vector<MeanderBuildSpec> propose_specs_for_kind(MeanderCandidateKind kind, const CandidateSpan& span,
                                                     const ClearanceRules& clr,
                                                     const DiffPairTuneOptions& options) {
    std::vector<MeanderBuildSpec> specs;
    const double w = span.width_um;
    const double avail_len = span.length_um - 2.0 * options.lead_margin_um;
    const double target_dl = span.target_deficit_um;
    if (avail_len <= 2.0 * w || target_dl <= 1.0) return specs;

    if (kind == MeanderCandidateKind::LocalSparse || kind == MeanderCandidateKind::RemoteMeander) {
        const double min_gap = std::max(options.sparse_min_gap_factor * w, clr.clearance_um + clr.static_margin_um);
        const double miter = std::max(w, 0.5 * min_gap);
        const double flat_top = std::max(min_gap + w, 2.5 * w);
        const double spacer = min_gap + w;
        const double h_cap = std::min(options.max_amplitude_um, options.sparse_max_amplitude_um);
        const double max_dl_one = bump_delta_l(h_cap, miter);
        if (max_dl_one <= 1.0) return specs;

        const int min_bumps = std::max(1, static_cast<int>(std::ceil(target_dl / max_dl_one)));
        const int max_bumps = std::min(16, std::max(min_bumps + 3, 6));
        for (int n = min_bumps; n <= max_bumps; ++n) {
            const double dl_one = target_dl / static_cast<double>(n);
            double m_use = miter;
            double h = solve_amplitude_for_delta_l(dl_one, m_use);
            if (h > 2.0 * m_use && (h - 2.0 * m_use) < 12.0) {
                m_use = std::max(0.5 * w, m_use - 15.0);
                h = solve_amplitude_for_delta_l(dl_one, m_use);
            }
            const double min_h = (n == 1) ? (0.25 * w) : (0.75 * w);
            if (h > h_cap + 1e-3 || h < min_h) continue;
            const double base_one = bump_base_span(h, m_use, flat_top);
            const double total_span = n * base_one + (n - 1) * spacer;
            if (total_span > avail_len + 1e-3) continue;
            MeanderBuildSpec sp;
            sp.bumps = n;
            sp.amplitude_um = h;
            sp.miter_um = m_use;
            sp.flat_top_um = flat_top;
            sp.spacer_um = spacer;
            sp.inter_finger_gap_um = (h <= 2.0 * m_use) ? (flat_top - w) : (2.0 * m_use + flat_top - w);
            sp.min_self_gap_um = min_gap;
            sp.longitudinal_span_um = total_span;
            sp.expected_delta_l_um = n * bump_delta_l(h, m_use);
            specs.push_back(sp);
        }
        // Sort sparse candidates by smallest copper envelope area first (prefers compact excursions).
        std::sort(specs.begin(), specs.end(), [w](const MeanderBuildSpec& a, const MeanderBuildSpec& b) {
            const double env_a = a.longitudinal_span_um * (a.amplitude_um + w);
            const double env_b = b.longitudinal_span_um * (b.amplitude_um + w);
            if (std::abs(env_a - env_b) > 1.0) return env_a < env_b;
            return a.bumps < b.bumps;
        });
        return specs;
    }

    if (kind == MeanderCandidateKind::BroadTrombone) {
        // Single gentle broad trombone (N=1) with wide flat top & large 45-degree miters.
        // Wide flat top keeps opposing risers far apart (highest D4 efficiency eta ~0.75)
        // at the trade-off of larger area and longer uncoupled span.
        const double min_gap = std::max(4.0 * w, clr.clearance_um + clr.static_margin_um);
        const double flat_factors[] = {std::max(options.broad_min_flat_factor, 8.0),
                                       std::max(options.broad_min_flat_factor, 6.0),
                                       options.broad_min_flat_factor};
        for (double ff : flat_factors) {
            const double flat_top = std::max(ff * w, min_gap + 2.0 * w);
            // Choose a generous miter that fits cleanly.
            double miter = std::max(2.0 * w, 0.35 * std::min(target_dl, 1500.0));
            double h = solve_amplitude_for_delta_l(target_dl, miter);
            if (h > options.max_amplitude_um + 1e-3) {
                // Retry with smaller miter so vertical risers supply more delta_L within max_amplitude.
                miter = std::max(1.25 * w, 0.5 * min_gap);
                h = solve_amplitude_for_delta_l(target_dl, miter);
            }
            if (h > options.max_amplitude_um + 1e-3 || h < 0.25 * w) continue;
            const double base_one = bump_base_span(h, miter, flat_top);
            if (base_one > avail_len + 1e-3) continue;
            MeanderBuildSpec sp;
            sp.bumps = 1;
            sp.amplitude_um = h;
            sp.miter_um = miter;
            sp.flat_top_um = flat_top;
            sp.spacer_um = 0.0;
            sp.inter_finger_gap_um = (h <= 2.0 * miter) ? (flat_top - w) : (2.0 * miter + flat_top - w);
            sp.min_self_gap_um = min_gap;
            sp.longitudinal_span_um = base_one;
            sp.expected_delta_l_um = bump_delta_l(h, miter);
            specs.push_back(sp);
        }
        return specs;
    }

    if (kind == MeanderCandidateKind::DenseMeander) {
        // Control: tightly packed multi-finger serpentine (inter-finger gap ~1.25*w).
        const double min_gap = std::max(options.dense_gap_factor * w, 0.5 * clr.clearance_um);
        const double miter = std::max(0.6 * w, 0.45 * min_gap);
        const double flat_top = min_gap + w;
        const double spacer = min_gap + w;
        const double h_cap = std::min(options.max_amplitude_um, options.sparse_max_amplitude_um);
        const double max_dl_one = bump_delta_l(h_cap, miter);
        if (max_dl_one <= 1.0) return specs;

        // Dense control deliberately uses >= 2 tightly packed fingers whenever feasible.
        const int min_bumps = std::max(2, static_cast<int>(std::ceil(target_dl / max_dl_one)));
        const int max_bumps = std::min(24, min_bumps + 6);
        for (int n = min_bumps; n <= max_bumps; ++n) {
            const double dl_one = target_dl / static_cast<double>(n);
            double m_use = miter;
            double h = solve_amplitude_for_delta_l(dl_one, m_use);
            if (h > 2.0 * m_use && (h - 2.0 * m_use) < 12.0) {
                m_use = std::max(0.4 * w, m_use - 15.0);
                h = solve_amplitude_for_delta_l(dl_one, m_use);
            }
            if (h > h_cap + 1e-3 || h < 0.35 * w) continue;
            const double base_one = bump_base_span(h, m_use, flat_top);
            const double total_span = n * base_one + (n - 1) * spacer;
            if (total_span > avail_len + 1e-3) continue;
            MeanderBuildSpec sp;
            sp.bumps = n;
            sp.amplitude_um = h;
            sp.miter_um = m_use;
            sp.flat_top_um = flat_top;
            sp.spacer_um = spacer;
            sp.inter_finger_gap_um = min_gap;
            sp.min_self_gap_um = min_gap;
            sp.longitudinal_span_um = total_span;
            sp.expected_delta_l_um = n * bump_delta_l(h, m_use);
            specs.push_back(sp);
            break;  // First compact dense serpentine fitting the deficit
        }
        return specs;
    }

    return specs;
}

// ---------------------------------------------------------------------------
// D4-calibrated offline EM-effective skew, mode-conversion, return-loss & uncertainty model
// ---------------------------------------------------------------------------

struct EffectiveBudgets {
    std::optional<double> skew_limit_ps;
    std::optional<double> skew_limit_um;
    std::optional<double> peak_local_skew_limit_ps;
    std::optional<double> peak_local_skew_limit_um;
    std::optional<double> uncoupled_limit_um;
    std::optional<double> target_z_ohm;
    std::optional<double> z_tol_ohm;
    std::optional<double> max_mode_conversion_db;
    std::optional<double> max_return_loss_db;
    std::optional<double> max_excursion_area_mm2;
    double edge_rate_ps = 50.0;
};

EffectiveBudgets resolve_budgets(const DiffPairInspectReport& baseline, const DiffPairTuneOptions& options,
                                 std::vector<std::string>& notes) {
    EffectiveBudgets b;
    b.skew_limit_ps = options.skew_limit_ps ? options.skew_limit_ps : baseline.skew_budget_ps;
    b.skew_limit_um = options.skew_limit_um ? options.skew_limit_um : baseline.skew_budget_um;
    b.peak_local_skew_limit_ps = options.peak_local_skew_limit_ps;
    b.peak_local_skew_limit_um = options.peak_local_skew_limit_um;
    b.uncoupled_limit_um =
        options.uncoupled_length_limit_um ? options.uncoupled_length_limit_um : baseline.uncoupled_length_limit_um;
    b.target_z_ohm = options.target_impedance_ohm ? options.target_impedance_ohm : baseline.target_impedance_ohm;
    b.z_tol_ohm =
        options.impedance_tolerance_ohm ? options.impedance_tolerance_ohm : baseline.impedance_tolerance_ohm;
    b.max_mode_conversion_db = options.max_mode_conversion_db;
    b.max_return_loss_db = options.max_return_loss_db;
    b.max_excursion_area_mm2 = options.max_excursion_area_mm2;
    b.edge_rate_ps = baseline.edge_rate_ps.value_or(50.0);

    if (!b.skew_limit_ps && !b.skew_limit_um) {
        b.skew_limit_um = 50.0;
        notes.push_back("no explicit skew budget in options, intent, or rules; defaulted skew_limit_um to 50 um");
    }
    return b;
}

void evaluate_candidate_metrics_and_checks(MeanderCandidateReport& cand,
                                           const DiffPairInspectReport& baseline,
                                           const EffectiveBudgets& budgets,
                                           const DiffPairTuneOptions& options) {
    const double pair_len_um = std::max(1000.0, 0.5 * (baseline.leg_p.copper_length_um + baseline.leg_n.copper_length_um));
    const double width_um = std::max(50.0, baseline.target_width_um.value_or(200.0));
    const double gap_ratio = cand.geometry.modified ? (cand.geometry.inter_finger_gap_um / width_um) : 0.0;

    // 1. D4-calibrated compensation efficiency eta (Copperhead ranking: F > C > C_far > D > B).
    if (!cand.geometry.modified) {
        cand.compensation_efficiency_eta = 0.0;
    } else if (cand.kind == MeanderCandidateKind::BroadTrombone) {
        cand.compensation_efficiency_eta = std::clamp(0.73 + 0.005 * std::min(gap_ratio, 8.0), 0.72, 0.77);
    } else if (cand.kind == MeanderCandidateKind::LocalSparse) {
        cand.compensation_efficiency_eta = std::clamp(0.59 + 0.010 * std::min(gap_ratio, 6.0), 0.58, 0.65);
    } else if (cand.kind == MeanderCandidateKind::RemoteMeander) {
        const double local_eta = std::clamp(0.59 + 0.010 * std::min(gap_ratio, 6.0), 0.58, 0.65);
        const double remote_frac = std::clamp(cand.geometry.distance_from_onset_um / pair_len_um, 0.0, 1.0);
        cand.compensation_efficiency_eta = local_eta * (1.0 - 0.16 * std::max(0.5, remote_frac));
    } else {  // DenseMeander
        cand.compensation_efficiency_eta = std::clamp(0.42 + 0.020 * std::min(gap_ratio, 2.5), 0.42, 0.49);
    }

    // 2. D4-calibrated EM-effective skew, combined uncertainty, mode conversion (|S_cd21|), return loss (|S_dd11|).
    const double edge_ps = std::max(20.0, budgets.edge_rate_ps);
    if (cand.inspect.delay_available && cand.inspect.end_to_end_delay_skew_ps && baseline.end_to_end_delay_skew_ps) {
        const double s0_ps = std::abs(*baseline.end_to_end_delay_skew_ps);
        const double s_geom_ps = std::abs(*cand.inspect.end_to_end_delay_skew_ps);
        const double dt_added_ps = cand.geometry.modified ? std::max(0.0, s0_ps - s_geom_ps) : 0.0;
        const double em_skew = cand.geometry.modified
                                   ? (s_geom_ps + dt_added_ps * (1.0 - cand.compensation_efficiency_eta))
                                   : s0_ps;
        cand.em_effective_skew_ps = em_skew;

        // Combine D3 analytical/calibrated delay uncertainty with D4 Roache GCI mesh uncertainty.
        const double d3_pct = cand.inspect.delay_uncertainty_percent.value_or(5.0);
        const double d3_unc_ps = (d3_pct / 100.0) * std::max(s0_ps, s_geom_ps);
        double d4_gci_base_ps = 0.05;
        if (cand.kind == MeanderCandidateKind::DenseMeander) d4_gci_base_ps = 0.43;
        else if (cand.geometry.modified) d4_gci_base_ps = 0.31;
        const double d4_scale = std::clamp(s0_ps / 9.28, 0.25, 1.5);
        const double d4_unc_ps = d4_gci_base_ps * d4_scale;
        cand.em_skew_uncertainty_ps = std::sqrt(d3_unc_ps * d3_unc_ps + d4_unc_ps * d4_unc_ps);

        // Mode-conversion proxy |S_cd21| RMS (dB), calibrated to D4's 0.1-20 GHz 50 ps Copperhead table.
        const double f_rms_per_ps = 0.53 / edge_ps;
        const double peak_local_ps =
            cand.inspect.peak_local_delay_skew.valid ? cand.inspect.peak_local_delay_skew.abs_value : em_skew;
        const double remote_excess_ps =
            (cand.kind == MeanderCandidateKind::RemoteMeander) ? std::max(0.0, peak_local_ps - em_skew) : 0.0;
        const double tau_mc_ps = em_skew + 0.04 * remote_excess_ps;
        const double theta = std::min(0.5 * kPi, kPi * f_rms_per_ps * tau_mc_ps);
        cand.mode_conversion_scd21_rms_db = (theta < 1e-6) ? -120.0 : (20.0 * std::log10(std::sin(theta)));
    }

    // Differential return-loss proxy |S_dd11| max (dB) from D3's uncoupled impedance excursion.
    if (cand.inspect.impedance_available && cand.inspect.max_z_diff_ohm && cand.inspect.min_z_diff_ohm) {
        const double z_nom = budgets.target_z_ohm.value_or(
            baseline.mean_z_diff_ohm.value_or(100.0));
        const double dev_hi = std::abs(*cand.inspect.max_z_diff_ohm - z_nom);
        const double dev_lo = std::abs(*cand.inspect.min_z_diff_ohm - z_nom);
        const double z_worst = (dev_hi >= dev_lo) ? *cand.inspect.max_z_diff_ohm : *cand.inspect.min_z_diff_ohm;
        const double gamma = std::abs(z_worst - z_nom) / std::max(1.0, z_worst + z_nom);
        const double ps_per_um = layer_ps_per_um(cand.inspect, cand.geometry.tuned_layer);
        const double l_unc_um = cand.geometry.modified
                                    ? std::max(cand.geometry.longitudinal_span_um, cand.inspect.max_uncoupled_length_um)
                                    : cand.inspect.max_uncoupled_length_um;
        const double f_rl_per_ps = 0.35 / edge_ps;
        const double phase =
            (ps_per_um > 0.0) ? std::min(0.5 * kPi, 2.0 * kPi * f_rl_per_ps * l_unc_um * ps_per_um) : 0.0;
        const double s11_lin = std::clamp(2.0 * gamma * std::sin(phase) + 0.045, 1e-4, 0.99);
        cand.return_loss_sdd11_max_db = 20.0 * std::log10(s11_lin);
    }

    // 3. Budget checks.
    // Area check:
    cand.area_ok = true;
    if (cand.geometry.modified) {
        if (cand.geometry.amplitude_um > options.max_amplitude_um + 1.0) {
            cand.area_ok = false;
            cand.failure_reasons.push_back("amplitude " + format_clean_num(cand.geometry.amplitude_um / 1000.0, 3) +
                                           " mm exceeds max_amplitude " +
                                           format_clean_num(options.max_amplitude_um / 1000.0, 3) + " mm");
        }
        if (budgets.max_excursion_area_mm2 &&
            cand.geometry.excursion_area_mm2 > *budgets.max_excursion_area_mm2 + 1e-6) {
            cand.area_ok = false;
            cand.failure_reasons.push_back(
                "excursion area " + format_clean_num(cand.geometry.excursion_area_mm2, 3) +
                " mm^2 exceeds area budget " + format_clean_num(*budgets.max_excursion_area_mm2, 3) + " mm^2");
        }
    }

    // Skew check (geometric length + transmission-line delay + optional D4 EM-effective skew):
    cand.skew_ok = true;
    if (!cand.inspect.geometry_complete) {
        cand.skew_ok = false;
        cand.failure_reasons.push_back("candidate pair geometry is incomplete after re-inspection");
    } else {
        if (budgets.skew_limit_um) {
            const double abs_len_um = std::abs(cand.inspect.end_to_end_length_mismatch_um);
            if (abs_len_um > *budgets.skew_limit_um + 1e-3) {
                cand.skew_ok = false;
                cand.failure_reasons.push_back("residual length skew " + format_clean_num(abs_len_um / 1000.0, 4) +
                                               " mm exceeds limit " +
                                               format_clean_num(*budgets.skew_limit_um / 1000.0, 4) + " mm");
            }
        }
        if (budgets.skew_limit_ps) {
            if (cand.inspect.delay_available && cand.inspect.end_to_end_abs_delay_skew_ps) {
                if (*cand.inspect.end_to_end_abs_delay_skew_ps > *budgets.skew_limit_ps + 1e-4) {
                    cand.skew_ok = false;
                    cand.failure_reasons.push_back(
                        "residual delay skew " + format_clean_num(*cand.inspect.end_to_end_abs_delay_skew_ps, 3) +
                        " ps exceeds limit " + format_clean_num(*budgets.skew_limit_ps, 3) + " ps");
                }
                if (options.check_em_effective_skew && cand.em_effective_skew_ps &&
                    *cand.em_effective_skew_ps > *budgets.skew_limit_ps + 1e-4) {
                    cand.skew_ok = false;
                    cand.failure_reasons.push_back(
                        "D4-calibrated EM-effective skew " + format_clean_num(*cand.em_effective_skew_ps, 3) +
                        " ps (eta=" + format_clean_num(cand.compensation_efficiency_eta, 2) + ") exceeds limit " +
                        format_clean_num(*budgets.skew_limit_ps, 3) + " ps");
                }
            } else if (!budgets.skew_limit_um) {
                cand.skew_ok = false;
                cand.failure_reasons.push_back("delay skew budget specified but stackup/calibration delay is unavailable");
            }
        }
    }

    // Peak local intra-pair skew check (catches RemoteMeander when a local-skew limit is specified):
    cand.peak_local_skew_ok = true;
    if (budgets.peak_local_skew_limit_um && cand.inspect.peak_local_length_mismatch.valid &&
        cand.inspect.peak_local_length_mismatch.abs_value > *budgets.peak_local_skew_limit_um + 1e-3) {
        cand.peak_local_skew_ok = false;
        cand.failure_reasons.push_back(
            "peak local length skew " +
            format_clean_num(cand.inspect.peak_local_length_mismatch.abs_value / 1000.0, 4) +
            " mm exceeds limit " + format_clean_num(*budgets.peak_local_skew_limit_um / 1000.0, 4) + " mm");
    }
    if (budgets.peak_local_skew_limit_ps && cand.inspect.peak_local_delay_skew.valid &&
        cand.inspect.peak_local_delay_skew.abs_value > *budgets.peak_local_skew_limit_ps + 1e-4) {
        cand.peak_local_skew_ok = false;
        cand.failure_reasons.push_back(
            "peak local delay skew " + format_clean_num(cand.inspect.peak_local_delay_skew.abs_value, 3) +
            " ps exceeds limit " + format_clean_num(*budgets.peak_local_skew_limit_ps, 3) + " ps");
    }

    // Impedance & uncoupled-length check:
    cand.impedance_ok = true;
    if (cand.inspect.check_impedance_band.status == CheckStatus::Fail) {
        cand.impedance_ok = false;
        cand.failure_reasons.push_back("impedance band check failed: " + cand.inspect.check_impedance_band.summary);
    }
    if (cand.inspect.check_uncoupled_length.status == CheckStatus::Fail) {
        cand.impedance_ok = false;
        cand.failure_reasons.push_back("uncoupled length check failed: " + cand.inspect.check_uncoupled_length.summary);
    }
    if (!cand.inspect.impedance_available) {
        cand.notes.push_back("stackup unavailable; impedance check not applicable");
    }

    // Mode-conversion & return-loss check:
    cand.mode_conversion_ok = true;
    if (budgets.max_mode_conversion_db && cand.mode_conversion_scd21_rms_db &&
        *cand.mode_conversion_scd21_rms_db > *budgets.max_mode_conversion_db + 1e-4) {
        cand.mode_conversion_ok = false;
        cand.failure_reasons.push_back(
            "mode conversion |S_cd21| proxy " + format_clean_num(*cand.mode_conversion_scd21_rms_db, 2) +
            " dB exceeds limit " + format_clean_num(*budgets.max_mode_conversion_db, 2) + " dB");
    }
    if (budgets.max_return_loss_db && cand.return_loss_sdd11_max_db &&
        *cand.return_loss_sdd11_max_db > *budgets.max_return_loss_db + 1e-4) {
        cand.mode_conversion_ok = false;
        cand.failure_reasons.push_back(
            "return loss |S_dd11| proxy " + format_clean_num(*cand.return_loss_sdd11_max_db, 2) +
            " dB exceeds limit " + format_clean_num(*budgets.max_return_loss_db, 2) + " dB");
    }

    // Overall legality:
    cand.legal = cand.generated && cand.clearance_ok && cand.area_ok && cand.skew_ok &&
                 cand.peak_local_skew_ok && cand.impedance_ok && cand.mode_conversion_ok;

    // Deterministic tie-break score (lower is better; primary area + residual skew + distance from onset).
    const double skew_term = cand.em_effective_skew_ps.value_or(std::abs(cand.inspect.end_to_end_length_mismatch_um) / 150.0);
    cand.selection_score = cand.geometry.excursion_area_mm2 + 0.1 * skew_term +
                           0.01 * (cand.geometry.distance_from_onset_um / 1000.0);
}

void record_tuned_span(KiCadEditSet& edits, const KiCadPcb& pcb, const DiffPairIntent& intent,
                       const MeanderCandidateReport& trial, const std::string& net,
                       const std::vector<std::string>& uuids) {
    auto entries = read_tuned_spans_from_pcb(pcb);
    entries.push_back({intent.name, trial.geometry.tuned_leg, net, trial.geometry.tuned_layer, trial.kind, uuids});
    edits.upsert_properties.push_back(encode_tuned_spans_property(entries));
}

// Evaluate one concrete meander candidate kind across eligible spans and shifts.
MeanderCandidateReport build_and_evaluate_candidate(MeanderCandidateKind kind, const KiCadPcb& pcb,
                                                    const DiffPairIntent& intent, const KiCadDesignRules* rules,
                                                    const DiffPairInspectReport& baseline,
                                                    const DiffPairInspectOptions& inspect_opts,
                                                    const TunerBoardContext& ctx,
                                                    const std::vector<CandidateSpan>& spans,
                                                    const std::string& earlier_leg,
                                                    const std::string& tuned_net,
                                                    const std::string& mate_net,
                                                    double onset_dist_um,
                                                    const EffectiveBudgets& budgets,
                                                    const DiffPairTuneOptions& options,
                                                    std::vector<std::string>* partial_uuids = nullptr) {
    MeanderCandidateReport cand;
    cand.kind = kind;
    cand.is_control = meander_candidate_is_control(kind);
    cand.geometry.tuned_leg = earlier_leg;
    cand.geometry.onset_distance_from_source_um = onset_dist_um;

    // Sort span indices deterministically: local kinds nearest onset; RemoteMeander farthest from onset!
    std::vector<std::size_t> order(spans.size());
    for (std::size_t i = 0; i < spans.size(); ++i) order[i] = i;
    std::stable_sort(order.begin(), order.end(), [&](std::size_t a, std::size_t b) {
        if (kind == MeanderCandidateKind::RemoteMeander) {
            if (std::abs(spans[a].distance_from_onset_um - spans[b].distance_from_onset_um) > 1.0) {
                return spans[a].distance_from_onset_um > spans[b].distance_from_onset_um;
            }
            return spans[a].end_dist_um > spans[b].end_dist_um;
        }
        if (std::abs(spans[a].distance_from_onset_um - spans[b].distance_from_onset_um) > 1.0) {
            return spans[a].distance_from_onset_um < spans[b].distance_from_onset_um;
        }
        return spans[a].start_dist_um < spans[b].start_dist_um;
    });

    std::string last_failure = "no eligible straight segment had sufficient longitudinal span for " +
                               std::string(meander_candidate_kind_name(kind));

    // Keep track of best clearance-passing attempt (even if a budget fails) for transparent reporting.
    std::optional<MeanderCandidateReport> best_evaluated;

    for (std::size_t si : order) {
        if (kind == MeanderCandidateKind::RemoteMeander && best_evaluated.has_value()) {
            // Remote control stays on its farthest eligible span rather than migrating back to onset.
            break;
        }
        const CandidateSpan& sp = spans[si];
        const ClearanceRules clr = resolve_clearance_rules(pcb, intent, rules, sp.routed_span->layer,
                                                           options.static_margin_um, options.routed_margin_um,
                                                           options.use_kicad_default_floors);
        const auto specs = propose_specs_for_kind(kind, sp, clr, options);
        if (specs.empty()) {
            last_failure = std::string(meander_candidate_kind_name(kind)) +
                           " cannot fit deficit " + format_clean_num(sp.target_deficit_um / 1000.0, 3) +
                           " mm inside segment length " + format_clean_num(sp.length_um / 1000.0, 3) +
                           " mm within its amplitude/spacing limits";
            continue;
        }

        const std::set<std::size_t> skip_set = {sp.pcb_seg->top_level_index};
        const double half_w = sp.width_um * 0.5;

        for (const auto& spec : specs) {
            const double min_s = options.lead_margin_um;
            const double max_s = std::max(min_s, sp.length_um - options.lead_margin_um - spec.longitudinal_span_um);

            // Preferred starting offset along this segment: closest to onset (local) or farthest (remote).
            double pref_s = min_s;
            if (kind == MeanderCandidateKind::RemoteMeander) {
                const double dist_to_start = std::abs((sp.start_dist_um + min_s) - onset_dist_um);
                const double dist_to_end = std::abs((sp.start_dist_um + max_s + spec.longitudinal_span_um) - onset_dist_um);
                pref_s = (dist_to_end >= dist_to_start) ? max_s : min_s;
            } else {
                const double rel_onset = onset_dist_um - sp.start_dist_um;
                pref_s = std::clamp(rel_onset, min_s, max_s);
            }

            // Deterministic shift offsets to dodge localized obstacles along the span.
            std::vector<double> candidate_starts;
            candidate_starts.push_back(pref_s);
            const double shift_step = std::max(500.0, 2.0 * sp.width_um);
            for (int k = 1; k <= 8; ++k) {
                const double s_plus = pref_s + k * shift_step;
                const double s_minus = pref_s - k * shift_step;
                if (s_plus <= max_s + 1e-3) candidate_starts.push_back(std::min(s_plus, max_s));
                if (s_minus >= min_s - 1e-3) candidate_starts.push_back(std::max(s_minus, min_s));
            }
            if (std::abs(max_s - pref_s) > 1.0) candidate_starts.push_back(max_s);
            if (std::abs(min_s - pref_s) > 1.0) candidate_starts.push_back(min_s);

            for (double s_start : candidate_starts) {
                const GeneratedPolyline gp = construct_meander_polyline(sp, s_start, spec);
                if (gp.full_pts.size() < 3) continue;

                // Exact clearance verification for every emitted segment.
                bool all_clear = true;
                std::string blocker;
                for (std::size_t i = 0; i + 1 < gp.full_pts.size(); ++i) {
                    if (!ctx.segment_clear(sp.layer_idx, gp.full_pts[i], gp.full_pts[i + 1], half_w,
                                           tuned_net, mate_net, skip_set, clr, options.extra_keepout_boxes_um,
                                           &blocker)) {
                        all_clear = false;
                        break;
                    }
                }
                if (all_clear) {
                    if (!ctx.polyline_self_clear(sp.layer_idx, gp.full_pts, sp.width_um, tuned_net,
                                                 sp.pcb_seg->top_level_index, sp.start_um, sp.end_um,
                                                 spec.min_self_gap_um, clr.clearance_um, &blocker)) {
                        all_clear = false;
                    }
                }
                if (!all_clear) {
                    last_failure = blocker;
                    continue;
                }

                // Construct lossless KiCadEditSet replacing only `sp.pcb_seg->top_level_index`.
                KiCadEditSet edits;
                edits.remove_top_level_indices.push_back(sp.pcb_seg->top_level_index);
                std::vector<std::string> locked_uuids;

                for (std::size_t i = 0; i + 1 < gp.full_pts.size(); ++i) {
                    KiCadSegment seg;
                    seg.start_um = gp.full_pts[i];
                    seg.end_um = gp.full_pts[i + 1];
                    seg.width_um = sp.width_um;
                    seg.layer = sp.routed_span->layer;
                    seg.net_name = tuned_net;
                    seg.net_id = sp.pcb_seg->net_id;
                    const bool is_meander_seg = (i >= gp.meander_first_seg && i < gp.meander_last_seg);
                    seg.locked = is_meander_seg && options.lock_tuned_segments;

                    std::ostringstream seed;
                    seed << "d5|" << intent.name << "|" << meander_candidate_kind_name(kind) << "|"
                         << tuned_net << "|" << seg.layer << "|" << i << "|"
                         << format_clean_num(seg.start_um.x, 2) << "," << format_clean_num(seg.start_um.y, 2) << "|"
                         << format_clean_num(seg.end_um.x, 2) << "," << format_clean_num(seg.end_um.y, 2);
                    seg.uuid = deterministic_uuid(seed.str());
                    if (is_meander_seg) locked_uuids.push_back(seg.uuid);
                    edits.add_segments.push_back(std::move(seg));
                }

                MeanderCandidateReport trial;
                trial.kind = kind;
                trial.is_control = meander_candidate_is_control(kind);
                trial.generated = true;
                trial.clearance_ok = true;
                trial.edits = std::move(edits);

                trial.geometry.modified = true;
                trial.geometry.tuned_leg = earlier_leg;
                trial.geometry.tuned_layer = sp.routed_span->layer;
                trial.geometry.replaced_segment_top_level_index = sp.pcb_seg->top_level_index;
                trial.geometry.excursion_start_um = gp.excursion_start_um;
                trial.geometry.excursion_end_um = gp.excursion_end_um;
                trial.geometry.onset_distance_from_source_um = onset_dist_um;
                trial.geometry.placement_distance_from_source_um = sp.start_dist_um + s_start;
                trial.geometry.distance_from_onset_um =
                    std::abs(trial.geometry.placement_distance_from_source_um - onset_dist_um);
                trial.geometry.bump_count = spec.bumps;
                trial.geometry.amplitude_um = spec.amplitude_um;
                trial.geometry.longitudinal_span_um = spec.longitudinal_span_um;
                trial.geometry.inter_finger_gap_um = spec.inter_finger_gap_um;
                trial.geometry.added_length_um = gp.added_length_um;
                trial.geometry.target_deficit_um = sp.target_deficit_um;
                trial.geometry.excursion_area_mm2 = (spec.longitudinal_span_um * spec.amplitude_um) / 1e6;
                trial.geometry.copper_bbox_um = gp.copper_bbox_um;
                if (!gp.copper_bbox_um.empty()) {
                    trial.geometry.copper_bbox_area_mm2 =
                        ((gp.copper_bbox_um.x1 - gp.copper_bbox_um.x0) *
                         (gp.copper_bbox_um.y1 - gp.copper_bbox_um.y0)) /
                        1e6;
                }
                trial.geometry.emitted_segment_count = static_cast<int>(trial.edits.add_segments.size());
                trial.geometry.locked_segment_count = static_cast<int>(locked_uuids.size());

                if (partial_uuids) {
                    partial_uuids->insert(partial_uuids->end(), locked_uuids.begin(), locked_uuids.end());
                    return trial;
                }
                if (options.record_preserved_metadata) {
                    record_tuned_span(trial.edits, pcb, intent, trial, tuned_net, locked_uuids);
                }
                const auto cand_pcb = read_kicad_pcb(pcb.write_with_edits(trial.edits));
                trial.inspect = inspect_diff_pair(cand_pcb, intent, rules, inspect_opts);
                evaluate_candidate_metrics_and_checks(trial, baseline, budgets, options);

                if (trial.legal) {
                    return trial;
                }
                if (!best_evaluated || trial.failure_reasons.size() < best_evaluated->failure_reasons.size()) {
                    best_evaluated = std::move(trial);
                }
                break;  // This spec succeeded clearance at this shift; try next spec if budgets failed
            }
        }
    }

    if (best_evaluated) return *best_evaluated;

    cand.generated = false;
    cand.clearance_ok = false;
    cand.area_ok = false;
    cand.skew_ok = false;
    cand.peak_local_skew_ok = false;
    cand.impedance_ok = false;
    cand.mode_conversion_ok = false;
    cand.legal = false;
    cand.failure_reasons.push_back(last_failure);
    return cand;
}

}  // namespace

// ---------------------------------------------------------------------------
// Preserved tuned-span metadata property encoding / decoding
// ---------------------------------------------------------------------------

KiCadBoardProperty encode_tuned_spans_property(const std::vector<TunedSpanMetadata>& spans) {
    std::ostringstream os;
    os << "(hr_tuned_skew_spans (version 1)";
    for (const auto& s : spans) {
        os << " (span (pair " << quote_kicad_string(s.pair_name) << ") (leg " << quote_kicad_string(s.tuned_leg)
           << ") (net " << quote_kicad_string(s.tuned_net) << ") (layer " << quote_kicad_string(s.layer)
           << ") (kind " << quote_kicad_string(meander_candidate_kind_name(s.kind)) << ") (uuids";
        for (const auto& u : s.locked_segment_uuids) {
            os << " " << quote_kicad_string(u);
        }
        os << "))";
    }
    os << ")";

    KiCadBoardProperty prop;
    prop.key = kTunedSpansPropertyKey;
    prop.value = os.str();
    return prop;
}

std::vector<TunedSpanMetadata> decode_tuned_spans_property(const KiCadBoardProperty& prop, std::string* error) {
    std::vector<TunedSpanMetadata> out;
    if (prop.key != kTunedSpansPropertyKey) return out;
    try {
        const KiCadSExpr root = parse_kicad_sexpr(prop.value);
        if (root.head() != "hr_tuned_skew_spans") {
            if (error) *error = "property '" + prop.key + "' does not start with (hr_tuned_skew_spans ...)";
            return out;
        }
        for (const auto* sn : root.find_all("span")) {
            TunedSpanMetadata m;
            if (const auto* p = sn->find("pair"); p && p->size() >= 2) m.pair_name = p->atom_at(1);
            if (const auto* l = sn->find("leg"); l && l->size() >= 2) m.tuned_leg = l->atom_at(1);
            if (const auto* n = sn->find("net"); n && n->size() >= 2) m.tuned_net = n->atom_at(1);
            if (const auto* ly = sn->find("layer"); ly && ly->size() >= 2) m.layer = ly->atom_at(1);
            if (const auto* k = sn->find("kind"); k && k->size() >= 2) {
                if (auto parsed = parse_candidate_kind(k->atom_at(1))) m.kind = *parsed;
            }
            if (const auto* uu = sn->find("uuids")) {
                for (std::size_t i = 1; i < uu->size(); ++i) {
                    if (!uu->items[i].is_list && !uu->items[i].atom.empty()) {
                        m.locked_segment_uuids.push_back(uu->items[i].atom);
                    }
                }
            }
            if (!m.pair_name.empty()) out.push_back(std::move(m));
        }
    } catch (const std::exception& e) {
        if (error) *error = e.what();
    }
    return out;
}

std::vector<TunedSpanMetadata> read_tuned_spans_from_pcb(const KiCadPcb& pcb, std::vector<std::string>* warnings) {
    std::vector<TunedSpanMetadata> out;
    for (const auto& prop : pcb.properties) {
        if (prop.key != kTunedSpansPropertyKey) continue;
        std::string err;
        auto spans = decode_tuned_spans_property(prop, &err);
        if (!err.empty() && warnings) {
            warnings->push_back("failed to decode tuned spans property: " + err);
        }
        for (auto& s : spans) out.push_back(std::move(s));
    }
    return out;
}

// ---------------------------------------------------------------------------
// Main local skew tuning entry points
// ---------------------------------------------------------------------------

DiffPairTuneResult tune_diff_pair_skew(const KiCadPcb& pcb, const DiffPairIntent& intent,
                                       const KiCadDesignRules* rules,
                                       const DiffPairTuneOptions& options) {
    DiffPairTuneResult res;
    res.model_disclaimer = kModelDisclaimer;
    res.pair_name = intent.name;
    res.net_p = intent.net_p;
    res.net_n = intent.net_n;
    res.tuned_pcb_text = pcb.serialize();

    // Forward budget overrides into D3 inspection options so D3 evaluates the exact same limits.
    DiffPairInspectOptions inspect_opts = options.inspect_options;
    if (options.skew_limit_ps) inspect_opts.skew_limit_ps = options.skew_limit_ps;
    if (options.skew_limit_um) inspect_opts.skew_limit_um = options.skew_limit_um;
    if (options.uncoupled_length_limit_um) inspect_opts.uncoupled_length_limit_um = options.uncoupled_length_limit_um;
    if (options.target_impedance_ohm) inspect_opts.target_impedance_ohm = options.target_impedance_ohm;
    if (options.impedance_tolerance_ohm) inspect_opts.impedance_tolerance_ohm = options.impedance_tolerance_ohm;

    // 1. Always inspect input pair first (read-only D3).
    res.baseline_inspect = inspect_diff_pair(pcb, intent, rules, inspect_opts);
    res.final_inspect = res.baseline_inspect;
    res.pair_name = res.baseline_inspect.intent.name;
    res.net_p = res.baseline_inspect.intent.net_p;
    res.net_n = res.baseline_inspect.intent.net_n;
    res.initial_length_mismatch_um = res.baseline_inspect.end_to_end_length_mismatch_um;
    res.initial_delay_skew_ps = res.baseline_inspect.end_to_end_delay_skew_ps;

    if (!res.baseline_inspect.geometry_complete) {
        res.ok = false;
        res.refusal_reasons.push_back("differential pair '" + res.pair_name +
                                      "' geometry is incomplete; cannot tune skew");
        return res;
    }

    const EffectiveBudgets budgets = resolve_budgets(res.baseline_inspect, options, res.notes);

    // Determine earlier-arriving leg (P if P - N < 0, N if P - N > 0).
    if (res.baseline_inspect.delay_available && res.baseline_inspect.end_to_end_delay_skew_ps &&
        std::abs(*res.baseline_inspect.end_to_end_delay_skew_ps) > 1e-6) {
        res.earlier_leg = (*res.baseline_inspect.end_to_end_delay_skew_ps < 0.0) ? "P" : "N";
    } else if (std::abs(res.baseline_inspect.end_to_end_length_mismatch_um) > 1e-3) {
        res.earlier_leg = (res.baseline_inspect.end_to_end_length_mismatch_um < 0.0) ? "P" : "N";
    } else {
        res.earlier_leg.clear();
    }
    res.skew_onset_distance_um =
        res.earlier_leg.empty() ? 0.0 : locate_skew_onset_distance_um(res.baseline_inspect, res.earlier_leg);

    // 2. Evaluate NoChange baseline first (in-budget guard!).
    MeanderCandidateReport no_change;
    no_change.kind = MeanderCandidateKind::NoChange;
    no_change.is_control = false;
    no_change.generated = true;
    no_change.clearance_ok = true;
    no_change.geometry.modified = false;
    no_change.geometry.tuned_leg = res.earlier_leg;
    no_change.geometry.onset_distance_from_source_um = res.skew_onset_distance_um;
    no_change.inspect = res.baseline_inspect;
    evaluate_candidate_metrics_and_checks(no_change, res.baseline_inspect, budgets, options);

    if (no_change.legal) {
        no_change.selected = true;
        res.candidates.push_back(std::move(no_change));
        res.ok = true;
        res.in_budget_untouched = true;
        res.modified = false;
        res.selected_kind = MeanderCandidateKind::NoChange;
        res.edits = KiCadEditSet{};
        res.tuned_pcb_text = pcb.serialize();  // 100% byte-identical!
        res.notes.push_back("pair already meets all skew, impedance, and mode-conversion budgets; left untouched");
        return res;
    }

    res.candidates.push_back(std::move(no_change));

    if (res.earlier_leg.empty()) {
        res.ok = false;
        res.refusal_reasons.push_back("pair has zero net skew deficit but failed non-skew budgets");
        return res;
    }

    // 3. Collect eligible straight spans on the earlier-arriving leg and obstacle context.
    const RoutedPairView view = inspect_routed_diff_pair(pcb, res.baseline_inspect.intent, rules);
    const TunerBoardContext ctx(pcb);
    const std::string tuned_net = (res.earlier_leg == "P") ? res.net_p : res.net_n;
    const std::string mate_net = (res.earlier_leg == "P") ? res.net_n : res.net_p;
    const bool target_delay_matching = budgets.skew_limit_ps.has_value();
    const auto spans = collect_candidate_spans(pcb, view, res.baseline_inspect, ctx, res.earlier_leg,
                                               res.skew_onset_distance_um, target_delay_matching, options);

    // 4. Evaluate primary candidates (LocalSparse, BroadTrombone) and optional controls (DenseMeander, RemoteMeander).
    std::vector<MeanderCandidateKind> kinds = {
        MeanderCandidateKind::LocalSparse,
        MeanderCandidateKind::BroadTrombone,
    };
    if (options.evaluate_controls) {
        kinds.push_back(MeanderCandidateKind::DenseMeander);
        kinds.push_back(MeanderCandidateKind::RemoteMeander);
    }

    for (MeanderCandidateKind k : kinds) {
        auto propose = [&](const TunerBoardContext& board, const std::vector<CandidateSpan>& runs,
                           std::vector<std::string>* uuids = nullptr) {
            return build_and_evaluate_candidate(
                k, pcb, res.baseline_inspect.intent, rules, res.baseline_inspect, inspect_opts, board, runs,
                res.earlier_leg, tuned_net, mate_net, res.skew_onset_distance_um, budgets, options, uuids);
        };
        auto& candidate = res.candidates.emplace_back(propose(ctx, spans));
        if (candidate.legal || candidate.is_control || spans.size() < 2) continue;

        // Try the shortest consecutive run first. Never cross an arc, a via or a locked track.
        for (std::size_t count = 2; count <= spans.size() && !candidate.legal; ++count) {
            for (std::size_t first = 0; first + count <= spans.size(); ++first) {
                const auto& start = spans[first];
                const auto& end = spans[first + count - 1];
                if (end.routed_span->span_index - start.routed_span->span_index != static_cast<int>(count - 1)) continue;
                TunerBoardContext board = ctx;
                MeanderCandidateReport trial;
                std::vector<std::string> uuids;
                double remaining = start.target_deficit_um;
                for (std::size_t j = 0; j < count; ++j) {
                    auto run = spans[first + j];
                    if (run.layer_idx != start.layer_idx) break;
                    run.target_deficit_um = remaining / (count - j);
                    auto part = propose(board, {run}, &uuids);
                    if (!part.generated) break;
                    for (const auto& s : part.edits.add_segments) board.add_obstacle(s);
                    remaining -= part.geometry.added_length_um;
                    if (j == 0) {
                        trial = std::move(part);
                        trial.geometry.target_deficit_um = start.target_deficit_um;
                        continue;
                    }
                    auto& g = trial.geometry;
                    const auto& next = part.geometry;
                    g.excursion_end_um = next.excursion_end_um;
                    g.bump_count += next.bump_count;
                    g.amplitude_um = std::max(g.amplitude_um, next.amplitude_um);
                    g.longitudinal_span_um += next.longitudinal_span_um;
                    g.inter_finger_gap_um = std::min(g.inter_finger_gap_um, next.inter_finger_gap_um);
                    g.added_length_um += next.added_length_um;
                    g.excursion_area_mm2 += next.excursion_area_mm2;
                    g.copper_bbox_um.add(next.copper_bbox_um);
                    const auto& box = g.copper_bbox_um;
                    g.copper_bbox_area_mm2 = (box.x1 - box.x0) * (box.y1 - box.y0) / 1e6;
                    g.emitted_segment_count += next.emitted_segment_count;
                    g.locked_segment_count += next.locked_segment_count;
                    trial.edits.remove_top_level_indices.push_back(run.pcb_seg->top_level_index);
                    auto& segs = trial.edits.add_segments;
                    segs.insert(segs.end(), part.edits.add_segments.begin(), part.edits.add_segments.end());
                }
                if (trial.edits.remove_top_level_indices.size() != count) continue;
                if (options.record_preserved_metadata) {
                    record_tuned_span(trial.edits, pcb, intent, trial, tuned_net, uuids);
                }
                const auto tuned = read_kicad_pcb(pcb.write_with_edits(trial.edits));
                trial.inspect = inspect_diff_pair(tuned, res.baseline_inspect.intent, rules, inspect_opts);
                trial.notes.push_back("The tuner used " + std::to_string(count) + " consecutive spans.");
                evaluate_candidate_metrics_and_checks(trial, res.baseline_inspect, budgets, options);
                if (trial.legal || !candidate.generated) candidate = std::move(trial);
                if (candidate.legal) break;
            }
        }
    }

    // 5. Select deterministic best legal candidate (primary shapes first: smallest area, then LocalSparse tie-break).
    int best_idx = -1;
    auto is_better = [&](int a, int b) -> bool {
        const auto& ca = res.candidates[static_cast<std::size_t>(a)];
        const auto& cb = res.candidates[static_cast<std::size_t>(b)];
        if (ca.is_control != cb.is_control) return !ca.is_control;
        if (std::abs(ca.geometry.excursion_area_mm2 - cb.geometry.excursion_area_mm2) > 0.05) {
            return ca.geometry.excursion_area_mm2 < cb.geometry.excursion_area_mm2;
        }
        if (ca.kind != cb.kind) {
            if (ca.kind == MeanderCandidateKind::LocalSparse) return true;
            if (cb.kind == MeanderCandidateKind::LocalSparse) return false;
        }
        if (ca.em_effective_skew_ps && cb.em_effective_skew_ps &&
            std::abs(*ca.em_effective_skew_ps - *cb.em_effective_skew_ps) > 1e-4) {
            return *ca.em_effective_skew_ps < *cb.em_effective_skew_ps;
        }
        return ca.selection_score < cb.selection_score;
    };

    for (int i = 0; i < static_cast<int>(res.candidates.size()); ++i) {
        const auto& c = res.candidates[static_cast<std::size_t>(i)];
        if (!c.legal) continue;
        if (c.is_control && !options.allow_control_selection) continue;
        if (best_idx < 0 || is_better(i, best_idx)) best_idx = i;
    }

    if (best_idx < 0) {
        res.ok = false;
        res.modified = false;
        res.tuned_pcb_text = pcb.serialize();
        for (const auto& c : res.candidates) {
            if (c.is_control && !options.allow_control_selection) continue;
            std::string reason = std::string(meander_candidate_kind_name(c.kind)) + ": ";
            if (c.failure_reasons.empty()) reason += "rejected";
            else {
                for (std::size_t j = 0; j < c.failure_reasons.size(); ++j) {
                    if (j > 0) reason += "; ";
                    reason += c.failure_reasons[j];
                }
            }
            res.refusal_reasons.push_back(std::move(reason));
        }
        return res;
    }

    auto& chosen = res.candidates[static_cast<std::size_t>(best_idx)];
    chosen.selected = true;
    res.ok = true;
    res.selected_kind = chosen.kind;
    res.modified = chosen.geometry.modified;
    res.edits = chosen.edits;
    res.final_inspect = chosen.inspect;
    res.tuned_pcb_text = res.modified ? pcb.write_with_edits(res.edits) : pcb.serialize();
    return res;
}

DiffPairTuneResult tune_diff_pair_skew_by_name(const KiCadPcb& pcb, std::string_view pair_name,
                                               const KiCadDesignRules* rules,
                                               const DiffPairTuneOptions& options) {
    DiffPairIntent intent;
    std::string err;
    if (!resolve_declared_diff_pair(pcb, pair_name, intent, &err)) {
        DiffPairTuneResult res;
        res.model_disclaimer = kModelDisclaimer;
        res.pair_name = std::string(pair_name);
        res.ok = false;
        res.tuned_pcb_text = pcb.serialize();
        res.refusal_reasons.push_back(err);
        return res;
    }
    return tune_diff_pair_skew(pcb, intent, rules, options);
}

// ---------------------------------------------------------------------------
// Deterministic versioned JSON report serializer (schema_version = 1)
// ---------------------------------------------------------------------------

std::string format_diff_pair_tune_report_json(const DiffPairTuneResult& r) {
    std::ostringstream o;
    o << "{\n";
    o << "  \"schema_version\": " << r.schema_version << ",\n";
    o << "  \"hardware_calibrated\": " << json_bool(r.hardware_calibrated) << ",\n";
    o << "  \"hardware_accuracy_claim_withheld\": " << json_bool(r.hardware_accuracy_claim_withheld) << ",\n";
    o << "  \"model_disclaimer\": " << json_escape(r.model_disclaimer) << ",\n";
    o << "  \"pair\": {\n";
    o << "    \"name\": " << json_escape(r.pair_name) << ",\n";
    o << "    \"net_p\": " << json_escape(r.net_p) << ",\n";
    o << "    \"net_n\": " << json_escape(r.net_n) << "\n";
    o << "  },\n";
    o << "  \"ok\": " << json_bool(r.ok) << ",\n";
    o << "  \"in_budget_untouched\": " << json_bool(r.in_budget_untouched) << ",\n";
    o << "  \"modified\": " << json_bool(r.modified) << ",\n";
    o << "  \"selected_kind\": " << json_escape(meander_candidate_kind_name(r.selected_kind)) << ",\n";
    o << "  \"earlier_leg\": " << json_escape(r.earlier_leg) << ",\n";
    o << "  \"initial_length_mismatch_mm\": " << json_num(r.initial_length_mismatch_um / 1000.0, 4) << ",\n";
    o << "  \"initial_delay_skew_ps\": " << json_opt_num(r.initial_delay_skew_ps, 1.0, 4) << ",\n";
    o << "  \"skew_onset_distance_mm\": " << json_num(r.skew_onset_distance_um / 1000.0, 4) << ",\n";
    o << "  \"candidates\": [\n";
    for (std::size_t i = 0; i < r.candidates.size(); ++i) {
        const auto& c = r.candidates[i];
        o << "    {\n";
        o << "      \"kind\": " << json_escape(meander_candidate_kind_name(c.kind)) << ",\n";
        o << "      \"is_control\": " << json_bool(c.is_control) << ",\n";
        o << "      \"generated\": " << json_bool(c.generated) << ",\n";
        o << "      \"clearance_ok\": " << json_bool(c.clearance_ok) << ",\n";
        o << "      \"area_ok\": " << json_bool(c.area_ok) << ",\n";
        o << "      \"skew_ok\": " << json_bool(c.skew_ok) << ",\n";
        o << "      \"peak_local_skew_ok\": " << json_bool(c.peak_local_skew_ok) << ",\n";
        o << "      \"impedance_ok\": " << json_bool(c.impedance_ok) << ",\n";
        o << "      \"mode_conversion_ok\": " << json_bool(c.mode_conversion_ok) << ",\n";
        o << "      \"legal\": " << json_bool(c.legal) << ",\n";
        o << "      \"selected\": " << json_bool(c.selected) << ",\n";
        o << "      \"geometry\": {\n";
        o << "        \"modified\": " << json_bool(c.geometry.modified) << ",\n";
        o << "        \"tuned_leg\": " << json_escape(c.geometry.tuned_leg) << ",\n";
        o << "        \"tuned_layer\": " << json_escape(c.geometry.tuned_layer) << ",\n";
        o << "        \"bump_count\": " << c.geometry.bump_count << ",\n";
        o << "        \"amplitude_mm\": " << json_num(c.geometry.amplitude_um / 1000.0, 4) << ",\n";
        o << "        \"longitudinal_span_mm\": " << json_num(c.geometry.longitudinal_span_um / 1000.0, 4) << ",\n";
        o << "        \"inter_finger_gap_mm\": " << json_num(c.geometry.inter_finger_gap_um / 1000.0, 4) << ",\n";
        o << "        \"added_length_mm\": " << json_num(c.geometry.added_length_um / 1000.0, 4) << ",\n";
        o << "        \"excursion_area_mm2\": " << json_num(c.geometry.excursion_area_mm2, 4) << ",\n";
        o << "        \"copper_bbox_area_mm2\": " << json_num(c.geometry.copper_bbox_area_mm2, 4) << ",\n";
        o << "        \"distance_from_onset_mm\": " << json_num(c.geometry.distance_from_onset_um / 1000.0, 4) << ",\n";
        o << "        \"locked_segment_count\": " << c.geometry.locked_segment_count << "\n";
        o << "      },\n";
        o << "      \"metrics\": {\n";
        o << "        \"end_to_end_length_mismatch_mm\": "
          << json_num(c.inspect.end_to_end_length_mismatch_um / 1000.0, 4) << ",\n";
        o << "        \"end_to_end_delay_skew_ps\": " << json_opt_num(c.inspect.end_to_end_delay_skew_ps, 1.0, 4)
          << ",\n";
        o << "        \"peak_local_length_mismatch_mm\": "
          << (c.inspect.peak_local_length_mismatch.valid
                  ? json_num(c.inspect.peak_local_length_mismatch.abs_value / 1000.0, 4)
                  : "null")
          << ",\n";
        o << "        \"peak_local_delay_skew_ps\": "
          << (c.inspect.peak_local_delay_skew.valid ? json_num(c.inspect.peak_local_delay_skew.abs_value, 4) : "null")
          << ",\n";
        o << "        \"compensation_efficiency_eta\": " << json_num(c.compensation_efficiency_eta, 4) << ",\n";
        o << "        \"em_effective_skew_ps\": " << json_opt_num(c.em_effective_skew_ps, 1.0, 4) << ",\n";
        o << "        \"em_skew_uncertainty_ps\": " << json_opt_num(c.em_skew_uncertainty_ps, 1.0, 4) << ",\n";
        o << "        \"mode_conversion_scd21_rms_db\": " << json_opt_num(c.mode_conversion_scd21_rms_db, 1.0, 3)
          << ",\n";
        o << "        \"return_loss_sdd11_max_db\": " << json_opt_num(c.return_loss_sdd11_max_db, 1.0, 3) << ",\n";
        o << "        \"min_z_diff_ohm\": " << json_opt_num(c.inspect.min_z_diff_ohm, 1.0, 3) << ",\n";
        o << "        \"max_z_diff_ohm\": " << json_opt_num(c.inspect.max_z_diff_ohm, 1.0, 3) << ",\n";
        o << "        \"max_uncoupled_length_mm\": " << json_num(c.inspect.max_uncoupled_length_um / 1000.0, 4)
          << ",\n";
        o << "        \"delay_uncertainty_percent\": " << json_opt_num(c.inspect.delay_uncertainty_percent, 1.0, 2)
          << ",\n";
        o << "        \"impedance_uncertainty_percent\": "
          << json_opt_num(c.inspect.impedance_uncertainty_percent, 1.0, 2) << "\n";
        o << "      },\n";
        o << "      \"failure_reasons\": [";
        for (std::size_t j = 0; j < c.failure_reasons.size(); ++j) {
            if (j > 0) o << ", ";
            o << json_escape(c.failure_reasons[j]);
        }
        o << "]\n";
        o << "    }" << (i + 1 < r.candidates.size() ? "," : "") << "\n";
    }
    o << "  ],\n";
    o << "  \"refusal_reasons\": [";
    for (std::size_t i = 0; i < r.refusal_reasons.size(); ++i) {
        if (i > 0) o << ", ";
        o << json_escape(r.refusal_reasons[i]);
    }
    o << "],\n";
    o << "  \"notes\": [";
    for (std::size_t i = 0; i < r.notes.size(); ++i) {
        if (i > 0) o << ", ";
        o << json_escape(r.notes[i]);
    }
    o << "]\n";
    o << "}\n";
    return o.str();
}

// ---------------------------------------------------------------------------
// Native post-route cleanup / pull-tight with tuned-meander preservation
// ---------------------------------------------------------------------------

NativeCleanupResult cleanup_native_diff_pair(const KiCadPcb& pcb, const DiffPairIntent& intent,
                                             const KiCadDesignRules* rules,
                                             const NativeCleanupOptions& options) {
    NativeCleanupResult res;
    res.cleaned_pcb_text = pcb.serialize();

    const RoutedPairView view = inspect_routed_diff_pair(pcb, intent, rules);
    if (!view.geometry_complete) {
        res.notes.push_back("pair geometry incomplete; cleanup skipped");
        return res;
    }

    std::set<std::string> protected_uuids;
    if (options.respect_locked_tuned_spans) {
        for (const auto& m : read_tuned_spans_from_pcb(pcb)) {
            for (const auto& u : m.locked_segment_uuids) protected_uuids.insert(u);
        }
    }

    const TunerBoardContext ctx(pcb);
    std::set<std::size_t> removed_indices;
    std::vector<KiCadSegment> added_segments;
    int emit_seq = 0;

    auto process_leg = [&](const RoutedPairLeg& leg, const std::string& mate_net) {
        struct LegSeg {
            const RoutedSpan* span = nullptr;
            const KiCadSegment* seg = nullptr;
            bool is_protected = false;
        };
        std::vector<LegSeg> chain;
        for (const auto& sp : leg.spans) {
            bool rev = false;
            const KiCadSegment* seg = match_pcb_segment(pcb, sp, leg.net_name, rev);
            if (!seg) continue;
            const bool prot = options.respect_locked_tuned_spans &&
                              (seg->locked || (!seg->uuid.empty() && protected_uuids.count(seg->uuid) > 0));
            if (prot) ++res.preserved_tuned_segments;
            chain.push_back({&sp, seg, prot});
        }

        // Partition chain into maximal contiguous runs of unlocked same-layer same-width segments.
        std::size_t i = 0;
        while (i < chain.size()) {
            if (chain[i].is_protected) {
                ++i;
                continue;
            }
            std::size_t j = i + 1;
            while (j < chain.size() && !chain[j].is_protected &&
                   chain[j].span->layer == chain[i].span->layer &&
                   std::abs(chain[j].span->width_um - chain[i].span->width_um) <= 1.0 &&
                   pts_near(chain[j - 1].span->end_um, chain[j].span->start_um)) {
                ++j;
            }
            const std::size_t run_len = j - i;
            if (run_len >= 2) {
                const Vec2 a = chain[i].span->start_um;
                const Vec2 b = chain[j - 1].span->end_um;
                double orig_len = 0.0;
                std::set<std::size_t> skip;
                for (std::size_t k = i; k < j; ++k) {
                    orig_len += chain[k].span->length_um;
                    skip.insert(chain[k].seg->top_level_index);
                }
                const double direct_len = norm(b - a);
                const int lidx = ctx.layer_index(chain[i].span->layer);
                if (direct_len + 1.0 < orig_len && direct_len > 1.0 && lidx >= 0) {
                    const ClearanceRules clr = resolve_clearance_rules(
                        pcb, view.intent, rules, chain[i].span->layer, options.static_margin_um,
                        options.routed_margin_um, options.use_kicad_default_floors);
                    if (ctx.segment_clear(lidx, a, b, chain[i].span->width_um * 0.5, leg.net_name, mate_net, skip,
                                          clr, {})) {
                        for (std::size_t k = i; k < j; ++k) {
                            removed_indices.insert(chain[k].seg->top_level_index);
                        }
                        KiCadSegment rep;
                        rep.start_um = a;
                        rep.end_um = b;
                        rep.width_um = chain[i].span->width_um;
                        rep.layer = chain[i].span->layer;
                        rep.net_name = leg.net_name;
                        rep.net_id = chain[i].seg->net_id;
                        rep.locked = false;
                        std::ostringstream seed;
                        seed << "d5_cleanup|" << leg.net_name << "|" << rep.layer << "|" << (emit_seq++) << "|"
                             << format_clean_num(a.x, 2) << "," << format_clean_num(a.y, 2) << "|"
                             << format_clean_num(b.x, 2) << "," << format_clean_num(b.y, 2);
                        rep.uuid = deterministic_uuid(seed.str());
                        added_segments.push_back(std::move(rep));
                        res.simplified_segments += static_cast<int>(run_len);
                        res.length_removed_um += (orig_len - direct_len);
                    }
                }
            }
            i = j;
        }
    };

    process_leg(view.leg_p, view.leg_n.net_name);
    process_leg(view.leg_n, view.leg_p.net_name);

    if (!removed_indices.empty()) {
        res.modified = true;
        res.edits.remove_top_level_indices.assign(removed_indices.begin(), removed_indices.end());
        res.edits.add_segments = std::move(added_segments);
        res.cleaned_pcb_text = pcb.write_with_edits(res.edits);
    } else {
        res.modified = false;
        res.cleaned_pcb_text = pcb.serialize();
    }
    return res;
}

}  // namespace kr
