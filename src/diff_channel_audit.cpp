// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#include "kr/diff_channel_audit.hpp"

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <iomanip>
#include <limits>
#include <locale>
#include <map>
#include <queue>
#include <set>
#include <sstream>
#include <tuple>
#include <utility>

#include "kr/board_audit.hpp"

namespace kr {

const char* channel_finding_kind_name(ChannelFindingKind kind) {
    switch (kind) {
        case ChannelFindingKind::ChannelBarrelSkewExceeded: return "channel_barrel_skew_exceeded";
        case ChannelFindingKind::ChannelDelaySkewExceeded: return "channel_delay_skew_exceeded";
        case ChannelFindingKind::ChannelEsdPadDisconnected: return "channel_esd_pad_disconnected";
        case ChannelFindingKind::ChannelEsdStubExceeded: return "channel_esd_stub_exceeded";
        case ChannelFindingKind::ChannelLengthSkewExceeded: return "channel_length_skew_exceeded";
        case ChannelFindingKind::ChannelOpenLeg: return "channel_open_leg";
        case ChannelFindingKind::ChannelPolarityInversion: return "channel_polarity_inversion";
        case ChannelFindingKind::ChannelReferencePlaneGap: return "channel_reference_plane_gap";
        case ChannelFindingKind::ChannelSplitReferencePlane: return "channel_split_reference_plane";
        case ChannelFindingKind::ChannelViaAsymmetry: return "channel_via_asymmetry";
        case ChannelFindingKind::UncompensatedUncoupledLaunch: return "uncompensated_uncoupled_launch";
        case ChannelFindingKind::UnmodeledPackageDelay: return "unmodeled_package_delay";
    }
    return "channel_barrel_skew_exceeded";
}

namespace {

constexpr double kEpsUm = 1e-6;
constexpr double kConnectTolUm = 2.0;

struct ParsedPin {
    std::string ref;
    std::string pin;
    bool valid = false;

    bool operator==(const ParsedPin& o) const { return ref == o.ref && pin == o.pin; }
};

ParsedPin parse_pin_ref(std::string_view text) {
    ParsedPin out;
    auto trim = [](std::string_view s) {
        while (!s.empty() && (s.front() == ' ' || s.front() == '\t')) s.remove_prefix(1);
        while (!s.empty() && (s.back() == ' ' || s.back() == '\t')) s.remove_suffix(1);
        return s;
    };
    text = trim(text);
    if (text.empty()) return out;
    std::size_t pos = text.find('.');
    if (pos == std::string_view::npos) pos = text.find(':');
    if (pos == std::string_view::npos) pos = text.rfind('-');
    if (pos == std::string_view::npos || pos == 0 || pos + 1 >= text.size()) return out;
    out.ref = std::string(trim(text.substr(0, pos)));
    out.pin = std::string(trim(text.substr(pos + 1)));
    out.valid = !out.ref.empty() && !out.pin.empty();
    return out;
}

std::string canonical_pin_str(const ParsedPin& p) {
    return p.ref + "." + p.pin;
}

const KiCadFootprint* find_footprint(const KiCadPcb& pcb, std::string_view ref) {
    for (const auto& fp : pcb.footprints) {
        if (fp.reference == ref) return &fp;
    }
    return nullptr;
}

const KiCadPad* find_pad(const KiCadPcb& pcb, const ParsedPin& pin) {
    if (!pin.valid) return nullptr;
    const auto* fp = find_footprint(pcb, pin.ref);
    if (!fp) return nullptr;
    for (const auto& pad : fp->pads) {
        if (pad.pad_number == pin.pin) return &pad;
    }
    return nullptr;
}

std::optional<double> footprint_min_pitch_um(const KiCadFootprint& fp) {
    if (fp.pads.size() < 2) return std::nullopt;
    double best = std::numeric_limits<double>::infinity();
    for (std::size_t i = 0; i < fp.pads.size(); ++i) {
        for (std::size_t j = i + 1; j < fp.pads.size(); ++j) {
            if (fp.pads[i].pad_number == fp.pads[j].pad_number) continue;
            const double d = norm(fp.pads[i].position_um - fp.pads[j].position_um);
            if (d > kEpsUm && d < best) best = d;
        }
    }
    if (!std::isfinite(best)) return std::nullopt;
    return best;
}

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
    if (!v || !std::isfinite(*v * scale)) return "null";
    return json_num(*v * scale, decimals);
}

std::string json_opt_str(const std::string& s) {
    return s.empty() ? "null" : json_escape(s);
}

DiffPairEndpoint make_endpoint(const KiCadPad& pad) {
    DiffPairEndpoint ep;
    ep.footprint_ref = pad.footprint_ref;
    ep.pad_number = pad.pad_number;
    ep.position_um = pad.position_um;
    ep.layers = pad.copper_layers;
    ep.package_length_um = pad.package_length_um;
    ep.package_delay_ps = pad.package_delay_ps;
    return ep;
}

// Compute effective per-leg reference-plane coverage against refilled zone copper.
struct LegRefCoverage {
    bool available = false;
    double coverage_pct = 0.0;
    double gap_length_um = 0.0;
    int gap_count = 0;
    bool unfilled_zones = false;
};

LegRefCoverage compute_leg_ref_coverage(const KiCadPcb& pcb, const RoutedPairLeg& leg) {
    LegRefCoverage out;
    double total_req_um = 0.0;
    double total_gap_um = 0.0;
    std::set<std::string> ref_layers_seen;

    for (const auto& sp : leg.spans) {
        if (sp.length_um <= kEpsUm || sp.reference_layers.empty()) continue;
        for (const auto& rl : sp.reference_layers) {
            ref_layers_seen.insert(rl);
            total_req_um += sp.length_um;

            // Merge gap intervals on this span and reference layer to avoid double counting.
            std::vector<std::pair<double, double>> intervals;
            for (const auto& g : sp.reference_gaps) {
                if (g.reference_layer != rl) continue;
                const double lo = std::max(sp.start_dist_um, std::min(g.start_dist_um, g.end_dist_um));
                const double hi = std::min(sp.end_dist_um, std::max(g.start_dist_um, g.end_dist_um));
                if (hi > lo + kEpsUm) {
                    intervals.emplace_back(lo, hi);
                } else if (g.gap_length_um > kEpsUm) {
                    intervals.emplace_back(sp.start_dist_um,
                                           std::min(sp.end_dist_um, sp.start_dist_um + g.gap_length_um));
                }
            }
            if (intervals.empty()) continue;
            std::sort(intervals.begin(), intervals.end());
            double cur_lo = intervals.front().first;
            double cur_hi = intervals.front().second;
            for (std::size_t i = 1; i < intervals.size(); ++i) {
                if (intervals[i].first <= cur_hi + kEpsUm) {
                    cur_hi = std::max(cur_hi, intervals[i].second);
                } else {
                    total_gap_um += (cur_hi - cur_lo);
                    ++out.gap_count;
                    cur_lo = intervals[i].first;
                    cur_hi = intervals[i].second;
                }
            }
            total_gap_um += (cur_hi - cur_lo);
            ++out.gap_count;
        }
    }

    for (const auto& rl : ref_layers_seen) {
        for (const auto& z : pcb.zones) {
            if (z.is_keepout) continue;
            if (std::find(z.layers.begin(), z.layers.end(), rl) != z.layers.end() &&
                !z.outline_um.empty() && z.filled_polygons.empty()) {
                out.unfilled_zones = true;
            }
        }
    }

    if (total_req_um > kEpsUm) {
        out.available = true;
        out.gap_length_um = std::min(total_req_um, total_gap_um);
        out.coverage_pct = 100.0 * std::clamp((total_req_um - out.gap_length_um) / total_req_um, 0.0, 1.0);
    }
    return out;
}

// Measure ESD/test-pad T-stubs and dangling stubs relative to the routed main trunk of a leg.
void measure_leg_stubs(const KiCadPcb& pcb,
                       const std::string& leg_id,
                       const std::string& leg_label,
                       const std::string& net_name,
                       const KiCadPad* src_pad,
                       const KiCadPad* dst_pad,
                       const RoutedPairLeg& routed_leg,
                       const std::vector<std::string>& declared_esd_pads,
                       double max_stub_um,
                       std::vector<ChannelStubMeasurement>& out_stubs,
                       const auto& disconnected) {
    if (!routed_leg.complete || net_name.empty() || !src_pad || !dst_pad) return;

    // Collect all extra copper pads on this net (ESD diodes, test pads, etc.).
    std::vector<const KiCadPad*> extra_pads;
    std::set<std::pair<std::string, std::string>> seen_pads;
    seen_pads.emplace(src_pad->footprint_ref, src_pad->pad_number);
    seen_pads.emplace(dst_pad->footprint_ref, dst_pad->pad_number);

    auto add_pad_if_new = [&](const KiCadPad* pad) {
        if (!pad) return;
        const auto key = std::make_pair(pad->footprint_ref, pad->pad_number);
        if (seen_pads.insert(key).second) extra_pads.push_back(pad);
    };

    for (const auto& ep_str : declared_esd_pads) {
        const ParsedPin pp = parse_pin_ref(ep_str);
        const auto* pad = find_pad(pcb, pp);
        if (pad && pad->net_name == net_name) add_pad_if_new(pad);
        else disconnected(leg_label, ep_str, net_name);
    }
    for (const auto& fp : pcb.footprints) {
        for (const auto& pad : fp.pads) {
            if (pad.net_name == net_name) add_pad_if_new(&pad);
        }
    }

    // Gather all segments (including arc chords) and vias belonging to `net_name`.
    std::vector<KiCadSegment> all_segs;
    for (const auto& s : pcb.segments) {
        if (s.net_name == net_name && s.length_um() > kEpsUm) all_segs.push_back(s);
    }
    for (const auto& chord : extract_routed_copper_arc_segments(pcb)) {
        if (chord.net_name == net_name && chord.length_um() > kEpsUm) all_segs.push_back(chord);
    }
    std::vector<const KiCadVia*> net_vias;
    for (const auto& v : pcb.vias) {
        if (v.net_name == net_name) net_vias.push_back(&v);
    }

    // Split segments at all T-junctions, via centers, and pad centers on the same layer.
    struct SubSeg {
        Vec2 a;
        Vec2 b;
        std::string layer;
        double half_width_um;
    };
    std::vector<SubSeg> subsegs;
    for (std::size_t i = 0; i < all_segs.size(); ++i) {
        const auto& s = all_segs[i];
        const Vec2 d = s.end_um - s.start_um;
        const double len2 = dot(d, d);
        if (len2 <= kEpsUm * kEpsUm) continue;
        std::vector<double> cuts = {0.0, 1.0};
        auto maybe_cut = [&](Vec2 p) {
            const double t = std::clamp(dot(p - s.start_um, d) / len2, 0.0, 1.0);
            if (t <= 1e-6 || t >= 1.0 - 1e-6) return;
            const Vec2 proj = s.start_um + d * t;
            if (norm(p - proj) <= 0.5 * s.width_um + kConnectTolUm) cuts.push_back(t);
        };
        for (std::size_t j = 0; j < all_segs.size(); ++j) {
            if (i == j || all_segs[j].layer != s.layer) continue;
            maybe_cut(all_segs[j].start_um);
            maybe_cut(all_segs[j].end_um);
        }
        for (const auto* v : net_vias) {
            if (v->spans_layer(s.layer)) maybe_cut(v->position_um);
        }
        if (src_pad->on_layer(s.layer)) maybe_cut(src_pad->position_um);
        if (dst_pad->on_layer(s.layer)) maybe_cut(dst_pad->position_um);
        for (const auto* ep : extra_pads) {
            if (ep->on_layer(s.layer)) maybe_cut(ep->position_um);
        }
        std::sort(cuts.begin(), cuts.end());
        std::vector<double> uniq;
        for (double c : cuts) {
            if (uniq.empty() || c - uniq.back() > 1e-6) uniq.push_back(c);
        }
        for (std::size_t k = 1; k < uniq.size(); ++k) {
            const Vec2 pa = s.start_um + d * uniq[k - 1];
            const Vec2 pb = s.start_um + d * uniq[k];
            if (norm(pb - pa) > kEpsUm) subsegs.push_back({pa, pb, s.layer, 0.5 * s.width_um});
        }
    }

    struct Vertex {
        std::string layer;
        Vec2 pos;
        double radius_um;
    };
    std::vector<Vertex> verts;
    auto intern_vertex = [&](const std::string& layer, Vec2 pos, double radius_um) -> int {
        for (std::size_t i = 0; i < verts.size(); ++i) {
            if (verts[i].layer == layer && norm(verts[i].pos - pos) <= kConnectTolUm) {
                verts[i].radius_um = std::max(verts[i].radius_um, radius_um);
                return static_cast<int>(i);
            }
        }
        verts.push_back({layer, pos, radius_um});
        return static_cast<int>(verts.size() - 1);
    };

    std::vector<std::pair<int, int>> seg_edges;
    seg_edges.reserve(subsegs.size());
    for (const auto& ss : subsegs) {
        const int u = intern_vertex(ss.layer, ss.a, ss.half_width_um);
        const int v = intern_vertex(ss.layer, ss.b, ss.half_width_um);
        seg_edges.emplace_back(u, v);
    }

    std::vector<std::vector<int>> via_nodes(net_vias.size());
    for (std::size_t vi = 0; vi < net_vias.size(); ++vi) {
        for (const auto& l : net_vias[vi]->span_layers) {
            via_nodes[vi].push_back(intern_vertex(l, net_vias[vi]->position_um, 0.5 * net_vias[vi]->size_um));
        }
    }

    std::vector<std::vector<std::pair<int, double>>> adj(verts.size());
    auto add_edge = [&](int u, int v, double w) {
        if (u == v) return;
        adj[u].emplace_back(v, w);
        adj[v].emplace_back(u, w);
    };
    for (std::size_t i = 0; i < subsegs.size(); ++i) {
        add_edge(seg_edges[i].first, seg_edges[i].second, norm(subsegs[i].b - subsegs[i].a));
    }
    for (std::size_t vi = 0; vi < net_vias.size(); ++vi) {
        const auto* via = net_vias[vi];
        const double r = std::max(kConnectTolUm, via->size_um * 0.5);
        const auto& lnodes = via_nodes[vi];
        for (std::size_t a = 0; a < lnodes.size(); ++a) {
            for (std::size_t k = 0; k < verts.size(); ++k) {
                if (static_cast<int>(k) != lnodes[a] && verts[k].layer == verts[lnodes[a]].layer &&
                    norm(verts[k].pos - via->position_um) <= r + kEpsUm) {
                    add_edge(lnodes[a], static_cast<int>(k), norm(verts[k].pos - via->position_um));
                }
            }
            for (std::size_t b = a + 1; b < lnodes.size(); ++b) {
                add_edge(lnodes[a], lnodes[b], 0.0);
            }
        }
    }

    // Mark vertices that belong to the routed main trunk path.
    std::vector<bool> on_trunk(verts.size(), false);
    for (std::size_t k = 0; k < verts.size(); ++k) {
        for (const auto& sp : routed_leg.spans) {
            if (sp.layer == verts[k].layer &&
                dist_point_segment(verts[k].pos, sp.start_um, sp.end_um) <= 0.5 * sp.width_um + kConnectTolUm) {
                on_trunk[k] = true;
                break;
            }
        }
        if (on_trunk[k]) continue;
        for (const auto& vt : routed_leg.vias) {
            const double r = std::max(kConnectTolUm, vt.size_um * 0.5);
            const bool layer_ok = (vt.from_layer == verts[k].layer || vt.to_layer == verts[k].layer ||
                                   std::find(vt.span_layers.begin(), vt.span_layers.end(), verts[k].layer) !=
                                       vt.span_layers.end());
            if (layer_ok && norm(verts[k].pos - vt.position_um) <= r + kEpsUm) {
                on_trunk[k] = true;
                break;
            }
        }
    }

    // Multi-source Dijkstra from all trunk vertices to measure exact copper T-stub lengths.
    const std::size_t N = verts.size();
    std::vector<double> dist(N, std::numeric_limits<double>::infinity());
    std::vector<int> tap_root(N, -1);
    using QItem = std::pair<double, int>;
    std::priority_queue<QItem, std::vector<QItem>, std::greater<QItem>> pq;
    for (std::size_t k = 0; k < N; ++k) {
        if (on_trunk[k]) {
            dist[k] = 0.0;
            tap_root[k] = static_cast<int>(k);
            pq.emplace(0.0, static_cast<int>(k));
        }
    }
    while (!pq.empty()) {
        const auto [d, u] = pq.top();
        pq.pop();
        if (d > dist[u] + 1e-9) continue;
        for (const auto& [v, w] : adj[u]) {
            const double nd = d + w;
            if (nd + 1e-9 < dist[v]) {
                dist[v] = nd;
                tap_root[v] = tap_root[u];
                pq.emplace(nd, v);
            }
        }
    }

    // Check every extra ESD / test pad on this net.
    std::set<int> pad_touched_verts;
    for (const auto* ep : extra_pads) {
        const Shape pad_shape = ep->copper_shape_world();
        ChannelStubMeasurement m;
        m.leg_id = leg_id;
        m.leg = leg_label;
        m.net_name = net_name;
        m.pad_ref = ep->footprint_ref + "." + ep->pad_number;
        m.kind = "esd_or_test_pad";
        m.max_stub_um = max_stub_um;
        m.end_pos_um = ep->position_um;
        m.layer = ep->copper_layers.empty() ? "" : ep->copper_layers.front();

        // Check direct flow-through contact: trunk span or trunk via passes directly over the pad.
        bool direct_flow_through = false;
        for (const auto& sp : routed_leg.spans) {
            if (ep->on_layer(sp.layer) &&
                dist_segment_shape(sp.start_um, sp.end_um, pad_shape) <= 0.5 * sp.width_um + kConnectTolUm) {
                direct_flow_through = true;
                m.layer = sp.layer;
                m.tap_pos_um = ep->position_um;
                break;
            }
        }
        if (!direct_flow_through) {
            for (const auto& vt : routed_leg.vias) {
                const bool layer_ok = std::any_of(vt.span_layers.begin(), vt.span_layers.end(),
                                                  [&](const std::string& l) { return ep->on_layer(l); });
                if (layer_ok &&
                    dist_point_shape(vt.position_um, pad_shape) <= std::max(kConnectTolUm, vt.size_um * 0.5)) {
                    direct_flow_through = true;
                    m.tap_pos_um = vt.position_um;
                    break;
                }
            }
        }

        if (direct_flow_through) {
            m.flow_through = true;
            m.stub_length_um = 0.0;
            m.exceeds_limit = false;
            out_stubs.push_back(std::move(m));
            continue;
        }

        double best_d = std::numeric_limits<double>::infinity();
        int best_v = -1;
        for (std::size_t k = 0; k < N; ++k) {
            if (!std::isfinite(dist[k])) continue;
            if (ep->on_layer(verts[k].layer) &&
                dist_point_shape(verts[k].pos, pad_shape) <= verts[k].radius_um + kConnectTolUm) {
                pad_touched_verts.insert(static_cast<int>(k));
                if (dist[k] < best_d) {
                    best_d = dist[k];
                    best_v = static_cast<int>(k);
                }
            }
        }
        if (best_v < 0) {
            disconnected(leg_label, m.pad_ref, net_name);
            continue;
        }
        m.stub_length_um = best_d;
        m.flow_through = (best_d <= kConnectTolUm);
        m.exceeds_limit = !m.flow_through && (best_d > max_stub_um + 1e-3);
        m.layer = verts[static_cast<std::size_t>(best_v)].layer;
        const int tr = tap_root[static_cast<std::size_t>(best_v)];
        m.tap_pos_um = (tr >= 0) ? verts[static_cast<std::size_t>(tr)].pos : ep->position_um;
        m.end_pos_um = verts[static_cast<std::size_t>(best_v)].pos;
        out_stubs.push_back(std::move(m));
    }

    // Also detect open/dangling T-stubs off the trunk that do not terminate on any pad.
    const Shape src_shape = src_pad->copper_shape_world();
    const Shape dst_shape = dst_pad->copper_shape_world();
    for (std::size_t k = 0; k < N; ++k) {
        if (on_trunk[k] || !std::isfinite(dist[k]) || dist[k] <= kConnectTolUm) continue;
        if (adj[k].size() != 1) continue;
        if (pad_touched_verts.count(static_cast<int>(k))) continue;
        if (src_pad->on_layer(verts[k].layer) &&
            dist_point_shape(verts[k].pos, src_shape) <= verts[k].radius_um + kConnectTolUm) continue;
        if (dst_pad->on_layer(verts[k].layer) &&
            dist_point_shape(verts[k].pos, dst_shape) <= verts[k].radius_um + kConnectTolUm) continue;
        bool touches_any_extra = false;
        for (const auto* ep : extra_pads) {
            if (ep->on_layer(verts[k].layer) &&
                dist_point_shape(verts[k].pos, ep->copper_shape_world()) <= verts[k].radius_um + kConnectTolUm) {
                touches_any_extra = true;
                break;
            }
        }
        if (touches_any_extra) continue;

        ChannelStubMeasurement m;
        m.leg_id = leg_id;
        m.leg = leg_label;
        m.net_name = net_name;
        m.pad_ref = "dangling";
        m.kind = "dangling_stub";
        m.flow_through = false;
        m.stub_length_um = dist[k];
        m.max_stub_um = max_stub_um;
        m.exceeds_limit = (dist[k] > max_stub_um + 1e-3);
        m.layer = verts[k].layer;
        const int tr = tap_root[k];
        m.tap_pos_um = (tr >= 0) ? verts[static_cast<std::size_t>(tr)].pos : verts[k].pos;
        m.end_pos_um = verts[k].pos;
        out_stubs.push_back(std::move(m));
    }
}

// Compute length-weighted average track width on a leg across [start_dist_um, end_dist_um].
double average_width_in_interval(const RoutedPairLeg& leg,
                                 const std::string& layer,
                                 double start_dist_um,
                                 double end_dist_um) {
    double sum_wl = 0.0;
    double sum_l = 0.0;
    for (const auto& sp : leg.spans) {
        if (sp.layer != layer) continue;
        const double lo = std::max(sp.start_dist_um, start_dist_um);
        const double hi = std::min(sp.end_dist_um, end_dist_um);
        if (hi > lo + kEpsUm) {
            const double ov = hi - lo;
            sum_wl += sp.width_um * ov;
            sum_l += ov;
        }
    }
    if (sum_l > kEpsUm) return sum_wl / sum_l;
    for (const auto& sp : leg.spans) {
        if (sp.layer == layer && sp.width_um > kEpsUm) return sp.width_um;
    }
    return 0.0;
}

std::optional<double> infer_coupled_width_um(const DiffChannelSpec& spec,
                                             const DiffPairInspectReport& pair_rep,
                                             const RoutedPairLeg& leg_p,
                                             const RoutedPairLeg& leg_n) {
    if (spec.coupled_width_um && *spec.coupled_width_um > 0.0) return *spec.coupled_width_um;
    double sum_w = 0.0;
    int cnt = 0;
    for (const auto& smp : pair_rep.impedance_samples) {
        if (smp.coupled && smp.width_um > kEpsUm) {
            sum_w += smp.width_um;
            ++cnt;
        }
    }
    if (cnt > 0) return sum_w / static_cast<double>(cnt);
    double min_w = std::numeric_limits<double>::infinity();
    for (const auto& sp : leg_p.spans) {
        if (sp.width_um > kEpsUm) min_w = std::min(min_w, sp.width_um);
    }
    for (const auto& sp : leg_n.spans) {
        if (sp.width_um > kEpsUm) min_w = std::min(min_w, sp.width_um);
    }
    if (std::isfinite(min_w)) return min_w;
    return std::nullopt;
}

std::optional<double> infer_coupled_z_diff_ohm(const DiffPairInspectReport& pair_rep) {
    double sum_z = 0.0;
    int cnt = 0;
    for (const auto& smp : pair_rep.impedance_samples) {
        if (smp.coupled && smp.z_diff_ohm && std::isfinite(*smp.z_diff_ohm)) {
            sum_z += *smp.z_diff_ohm;
            ++cnt;
        }
    }
    if (cnt > 0) return sum_z / static_cast<double>(cnt);
    return std::nullopt;
}

void measure_leg_uncoupled_launches(const KiCadPcb& pcb,
                                    const DiffChannelSpec& spec,
                                    const std::string& leg_id,
                                    const KiCadPad* src_p,
                                    const KiCadPad* dst_p,
                                    const KiCadPad* src_n,
                                    const KiCadPad* dst_n,
                                    const RoutedPairView& view,
                                    const DiffPairInspectReport& pair_rep,
                                    std::vector<ChannelUncoupledLaunchMeasurement>& out_launches) {
    const double limit_um = spec.uncoupled_launch_limit_mm * 1000.0;
    const double launch_zone_um = std::max(2000.0, limit_um);
    const auto coupled_w = infer_coupled_width_um(spec, pair_rep, view.leg_p, view.leg_n);

    std::optional<double> target_zdiff = spec.target_impedance_ohm;
    if (!target_zdiff && pair_rep.target_impedance_ohm) target_zdiff = *pair_rep.target_impedance_ohm;
    if (!target_zdiff) target_zdiff = infer_coupled_z_diff_ohm(pair_rep);

    std::optional<double> tol_ohm = spec.impedance_tolerance_ohm;
    if (!tol_ohm && pair_rep.impedance_tolerance_ohm) tol_ohm = *pair_rep.impedance_tolerance_ohm;
    if (!tol_ohm && target_zdiff) tol_ohm = 0.10 * (*target_zdiff);

    for (const auto& ur : pair_rep.uncoupled_runs) {
        if (ur.length_um <= kEpsUm) continue;
        const bool is_p = (ur.leg == "P");
        const RoutedPairLeg& routed_leg = is_p ? view.leg_p : view.leg_n;
        const KiCadPad* sp_pad = is_p ? src_p : src_n;
        const KiCadPad* dp_pad = is_p ? dst_p : dst_n;

        const double dist_to_src = ur.start_dist_um;
        const double dist_to_dst = std::max(0.0, routed_leg.copper_length_um - ur.end_dist_um);
        const KiCadPad* near_pad = (dist_to_src <= dist_to_dst) ? sp_pad : dp_pad;
        const double min_end_dist = std::min(dist_to_src, dist_to_dst);

        ChannelUncoupledLaunchMeasurement m;
        m.leg_id = leg_id;
        m.leg = ur.leg;
        m.layer = ur.layer;
        m.length_um = ur.length_um;
        m.limit_um = limit_um;
        m.start_um = ur.start_um;
        m.end_um = ur.end_um;
        m.coupled_width_um = coupled_w;
        m.launch_width_um = average_width_in_interval(routed_leg, ur.layer, ur.start_dist_um, ur.end_dist_um);
        m.target_z_diff_ohm = target_zdiff;
        m.impedance_tolerance_ohm = tol_ohm;

        if (near_pad) {
            m.adjacent_component = near_pad->footprint_ref;
            if (const auto* fp = find_footprint(pcb, near_pad->footprint_ref)) {
                m.component_min_pitch_um = footprint_min_pitch_um(*fp);
                const bool is_fine_pitch = m.component_min_pitch_um && (*m.component_min_pitch_um <= 800.0);
                const bool is_two_pin_series = (fp->pads.size() == 2);
                m.near_fine_pitch_or_series = (min_end_dist <= launch_zone_um) &&
                                              (is_fine_pitch || is_two_pin_series || fp->pads.size() >= 4);
            }
        }

        // Evaluate single-ended impedance compensation using the stackup model when available.
        ImpedanceLayerGeometry geom;
        std::vector<std::string> missing_fields;
        std::string refusal;
        const bool geom_ok = extract_layer_impedance_geometry(pcb.stackup, ur.layer, geom, missing_fields, refusal);
        if (geom_ok && m.launch_width_um > kEpsUm && target_zdiff && tol_ohm) {
            const ImpedanceSolveResult se_res = solve_impedance(geom, m.launch_width_um, std::nullopt);
            const ImpedanceInverseResult inv_res = solve_width_for_z0(geom, 0.5 * (*target_zdiff));
            if (se_res.ok) {
                m.impedance_evaluated = true;
                m.uncoupled_z_diff_ohm = 2.0 * se_res.z0_ohm;
                if (inv_res.ok) m.recommended_se_width_um = inv_res.solved_width_um;
                m.width_compensated = (std::abs(*m.uncoupled_z_diff_ohm - *target_zdiff) <= *tol_ohm + 1e-3);
            }
        }
        if (!m.impedance_evaluated && coupled_w && *coupled_w > kEpsUm && m.launch_width_um > kEpsUm) {
            // Stackup unavailable or outside equation bounds: fall back to width ratio only.
            m.width_compensated = (m.launch_width_um >= (*coupled_w) * 1.15);
        }

        m.exceeds_limit = m.near_fine_pitch_or_series && (m.length_um > limit_um + 1e-3) && !m.width_compensated;
        if (m.exceeds_limit) {
            std::ostringstream rs;
            rs << "leg " << m.leg << " uncoupled launch of " << format_clean_num(m.length_um / 1000.0, 3)
               << " mm on " << m.layer;
            if (!m.adjacent_component.empty()) rs << " near " << m.adjacent_component;
            rs << " retains " << format_clean_num(m.launch_width_um, 1) << " um width";
            if (m.uncoupled_z_diff_ohm && m.target_z_diff_ohm) {
                rs << " (uncoupled 2*Z0=" << format_clean_num(*m.uncoupled_z_diff_ohm, 1)
                   << " ohm vs target " << format_clean_num(*m.target_z_diff_ohm, 1) << " ohm";
                if (m.recommended_se_width_um) {
                    rs << ", single-ended width ~" << format_clean_num(*m.recommended_se_width_um, 1) << " um";
                }
                rs << ")";
            } else {
                rs << " without single-ended width compensation";
            }
            m.reason = rs.str();
        } else if (m.length_um > limit_um + 1e-3 && m.width_compensated) {
            m.reason = "uncoupled launch width-compensated to single-ended impedance target";
        } else {
            m.reason = "uncoupled launch within length threshold";
        }
        out_launches.push_back(std::move(m));
    }
}

CheckStatus combine_statuses(const std::vector<CheckStatus>& statuses) {
    bool any_pass = false;
    bool any_unavail = false;
    for (CheckStatus st : statuses) {
        if (st == CheckStatus::Fail) return CheckStatus::Fail;
        if (st == CheckStatus::Pass) any_pass = true;
        if (st == CheckStatus::Unavailable) any_unavail = true;
    }
    if (any_pass) return CheckStatus::Pass;
    return any_unavail ? CheckStatus::Unavailable : CheckStatus::Pass;
}

// Resolve endpoint pad package delay from explicit spec overrides or KiCad die_delay / die_length.
bool resolve_endpoint_package_delay(const KiCadPad* pad_p,
                                    const KiCadPad* pad_n,
                                    const std::optional<double>& spec_p_ps,
                                    const std::optional<double>& spec_n_ps,
                                    double& out_p_ps,
                                    double& out_n_ps) {
    if (spec_p_ps && spec_n_ps) {
        out_p_ps = *spec_p_ps;
        out_n_ps = *spec_n_ps;
        return true;
    }
    if (!pad_p || !pad_n) return false;
    auto pad_delay = [](const KiCadPad& pad) -> std::optional<double> {
        if (pad.package_delay_ps) return *pad.package_delay_ps;
        if (pad.package_length_um && *pad.package_length_um > 0.0) {
            // Nominal FR4 package trace estimate (~150 um/ps, i.e. er ~ 4.0) only when die_length is present.
            return (*pad.package_length_um) / 149.896229;
        }
        return std::nullopt;
    };
    const auto dp = pad_delay(*pad_p);
    const auto dn = pad_delay(*pad_n);
    if (dp && dn) {
        out_p_ps = *dp;
        out_n_ps = *dn;
        return true;
    }
    return false;
}

ChannelStateAuditReport evaluate_channel_state(const KiCadPcb& pcb,
                                               const DiffChannelSpec& spec,
                                               const DiffChannelMuxStateSpec& state_spec,
                                               const std::map<std::string, const DiffChannelLegSpec*>& leg_by_id,
                                               const KiCadDesignRules* rules,
                                               const DiffPairInspectOptions& base_opts) {
    ChannelStateAuditReport st;
    st.state = state_spec.state;
    st.complete = !state_spec.leg_ids.empty();

    bool all_barrels_known = true;
    double barrel_p_sum = 0.0;
    double barrel_n_sum = 0.0;

    bool all_delays_available = !state_spec.leg_ids.empty();
    double pcb_delay_p_sum = 0.0;
    double pcb_delay_n_sum = 0.0;
    double modeled_pkg_delay_p_sum = 0.0;
    double modeled_pkg_delay_n_sum = 0.0;
    bool any_modeled_pkg = false;

    double total_ref_weighted_cov = 0.0;
    double total_ref_weight = 0.0;

    ParsedPin current_p_pin;
    ParsedPin current_n_pin;
    bool polarity_currently_inverted = false;
    bool prev_valid = false;
    const KiCadPad* first_src_p = nullptr;
    const KiCadPad* first_src_n = nullptr;
    const KiCadPad* last_dst_p = nullptr;
    const KiCadPad* last_dst_n = nullptr;
    std::string first_comp;
    std::string last_comp;

    auto add_finding = [&](ChannelFinding f) {
        f.state = state_spec.state;
        st.findings.push_back(std::move(f));
    };

    for (std::size_t li = 0; li < state_spec.leg_ids.size(); ++li) {
        const std::string& leg_id = state_spec.leg_ids[li];
        auto it = leg_by_id.find(leg_id);
        ChannelLegAuditReport lr;
        lr.leg_id = leg_id;
        if (it == leg_by_id.end()) {
            lr.complete = false;
            lr.errors.push_back("leg '" + leg_id + "' not defined in channel '" + spec.name + "'");
            st.complete = false;
            all_delays_available = false;
            st.legs.push_back(std::move(lr));
            continue;
        }
        const DiffChannelLegSpec& leg_spec = *it->second;
        lr.net_p = leg_spec.net_p;
        lr.net_n = leg_spec.net_n;
        lr.source_p = leg_spec.source_p;
        lr.load_p = leg_spec.load_p;
        lr.source_n = leg_spec.source_n;
        lr.load_n = leg_spec.load_n;

        const ParsedPin decl_src_p = parse_pin_ref(leg_spec.source_p);
        const ParsedPin decl_load_p = parse_pin_ref(leg_spec.load_p);
        const ParsedPin decl_src_n = parse_pin_ref(leg_spec.source_n);
        const ParsedPin decl_load_n = parse_pin_ref(leg_spec.load_n);

        // Link previous leg's exit pins to this leg's entry pins via mux mapping or series passive.
        ParsedPin actual_src_p = decl_src_p;
        ParsedPin actual_src_n = decl_src_n;
        std::string incoming_transition_name;
        std::string incoming_transition_kind;

        if (prev_valid) {
            bool matched_transition = false;

            // Compare physical pins after all swaps in this component.
            auto apply_transition = [&](const ParsedPin& out_p, const ParsedPin& out_n, const char* kind) {
                actual_src_p = out_p;
                actual_src_n = out_n;
                const bool next_inverted = out_p == decl_src_n && out_n == decl_src_p;
                if (next_inverted != polarity_currently_inverted) {
                    ChannelPolarityEvent ev;
                    ev.location = incoming_transition_name;
                    ev.kind = kind;
                    ev.summary = incoming_transition_name + " routes P to " + canonical_pin_str(out_p) +
                                 " (declared " + (next_inverted ? "N" : "P") + " source of leg '" + leg_id + "')";
                    st.polarity_events.push_back(std::move(ev));
                    ++st.polarity_inversions_count;
                }
                polarity_currently_inverted = next_inverted;
            };

            // 1. Check mux mappings declared for this state.
            for (const auto& mm : state_spec.mux_mappings) {
                const ParsedPin mp_in = parse_pin_ref(mm.p_in);
                const ParsedPin mp_out = parse_pin_ref(mm.p_out);
                const ParsedPin mn_in = parse_pin_ref(mm.n_in);
                const ParsedPin mn_out = parse_pin_ref(mm.n_out);
                const bool direct_in = (current_p_pin == mp_in && current_n_pin == mn_in);
                const bool crossed_in = (current_p_pin == mn_in && current_n_pin == mp_in);
                if (!direct_in && !crossed_in) continue;

                matched_transition = true;
                incoming_transition_name = mm.ref.empty() ? mp_in.ref : mm.ref;
                incoming_transition_kind = "mux";

                ParsedPin out_p = direct_in ? mp_out : mn_out;
                ParsedPin out_n = direct_in ? mn_out : mp_out;
                if (mm.polarity_inverted) std::swap(out_p, out_n);
                apply_transition(out_p, out_n, "mux_swap");

                if (mm.package_delay_p_ps && mm.package_delay_n_ps) {
                    modeled_pkg_delay_p_sum += *mm.package_delay_p_ps;
                    modeled_pkg_delay_n_sum += *mm.package_delay_n_ps;
                    any_modeled_pkg = true;
                } else {
                    ChannelUnmodeledPackageDelay u;
                    u.component = incoming_transition_name;
                    u.role = "mux";
                    u.state = state_spec.state;
                    u.pins_p = {canonical_pin_str(mp_in), canonical_pin_str(mp_out)};
                    u.pins_n = {canonical_pin_str(mn_in), canonical_pin_str(mn_out)};
                    u.reason = "internal mux package delay for " + incoming_transition_name +
                               " state '" + state_spec.state + "' is not modeled";
                    st.unmodeled_package_delays.push_back(std::move(u));
                }
                break;
            }

            // 2. Check declared series components (AC coupling caps, common-mode chokes, inline ESD).
            if (!matched_transition) {
                for (const auto& sc : spec.series_components) {
                    const ParsedPin sp_in = parse_pin_ref(sc.p_in);
                    const ParsedPin sp_out = parse_pin_ref(sc.p_out);
                    const ParsedPin sn_in = parse_pin_ref(sc.n_in);
                    const ParsedPin sn_out = parse_pin_ref(sc.n_out);

                    ParsedPin out_p;
                    ParsedPin out_n;
                    bool hit = false;
                    if (current_p_pin == sp_in && current_n_pin == sn_in) {
                        out_p = sp_out;
                        out_n = sn_out;
                        hit = true;
                    } else if (current_p_pin == sn_in && current_n_pin == sp_in) {
                        out_p = sn_out;
                        out_n = sp_out;
                        hit = true;
                    } else if (current_p_pin == sp_out && current_n_pin == sn_out) {
                        out_p = sp_in;
                        out_n = sn_in;
                        hit = true;
                    } else if (current_p_pin == sn_out && current_n_pin == sp_out) {
                        out_p = sn_in;
                        out_n = sp_in;
                        hit = true;
                    }
                    if (!hit) continue;

                    matched_transition = true;
                    incoming_transition_name = sc.id.empty() ? (sp_in.ref + "/" + sn_in.ref) : sc.id;
                    incoming_transition_kind = sc.kind.empty() ? "series_passive" : sc.kind;

                    apply_transition(out_p, out_n, "series_component_swap");

                    if (sc.package_delay_p_ps && sc.package_delay_n_ps) {
                        modeled_pkg_delay_p_sum += *sc.package_delay_p_ps;
                        modeled_pkg_delay_n_sum += *sc.package_delay_n_ps;
                        any_modeled_pkg = true;
                    } else {
                        ChannelUnmodeledPackageDelay u;
                        u.component = incoming_transition_name;
                        u.role = incoming_transition_kind;
                        u.state = state_spec.state;
                        u.pins_p = {canonical_pin_str(sp_in), canonical_pin_str(sp_out)};
                        u.pins_n = {canonical_pin_str(sn_in), canonical_pin_str(sn_out)};
                        u.reason = "internal delay of series component " + incoming_transition_name + " is not modeled";
                        st.unmodeled_package_delays.push_back(std::move(u));
                    }
                    break;
                }
            }

            // 3. Auto-detect implicit two-pin series passive bridge when footprints match.
            if (!matched_transition && current_p_pin.valid && current_n_pin.valid) {
                const bool same_refs_direct =
                    (current_p_pin.ref == decl_src_p.ref && current_p_pin.pin != decl_src_p.pin &&
                     current_n_pin.ref == decl_src_n.ref && current_n_pin.pin != decl_src_n.pin);
                const bool same_refs_swapped =
                    (current_p_pin.ref == decl_src_n.ref && current_p_pin.pin != decl_src_n.pin &&
                     current_n_pin.ref == decl_src_p.ref && current_n_pin.pin != decl_src_p.pin);
                if (same_refs_direct || same_refs_swapped) {
                    matched_transition = true;
                    incoming_transition_name = current_p_pin.ref + "/" + current_n_pin.ref;
                    incoming_transition_kind = "series_passive";
                    apply_transition(same_refs_swapped ? decl_src_n : decl_src_p,
                                     same_refs_swapped ? decl_src_p : decl_src_n, "series_component_swap");
                    ChannelUnmodeledPackageDelay u;
                    u.component = incoming_transition_name;
                    u.role = "series_passive";
                    u.state = state_spec.state;
                    u.pins_p = {canonical_pin_str(current_p_pin), canonical_pin_str(actual_src_p)};
                    u.pins_n = {canonical_pin_str(current_n_pin), canonical_pin_str(actual_src_n)};
                    u.reason = "internal delay of series passives " + incoming_transition_name + " is not modeled";
                    st.unmodeled_package_delays.push_back(std::move(u));
                }
            }
        }

        const KiCadPad* src_p_pad = find_pad(pcb, actual_src_p);
        const KiCadPad* src_n_pad = find_pad(pcb, actual_src_n);
        const KiCadPad* decl_load_p_pad = find_pad(pcb, decl_load_p);
        const KiCadPad* decl_load_n_pad = find_pad(pcb, decl_load_n);

        if (!src_p_pad || !src_n_pad || !decl_load_p_pad || !decl_load_n_pad) {
            lr.complete = false;
            if (!src_p_pad) lr.errors.push_back("missing pad " + canonical_pin_str(actual_src_p));
            if (!src_n_pad) lr.errors.push_back("missing pad " + canonical_pin_str(actual_src_n));
            if (!decl_load_p_pad) lr.errors.push_back("missing pad " + canonical_pin_str(decl_load_p));
            if (!decl_load_n_pad) lr.errors.push_back("missing pad " + canonical_pin_str(decl_load_n));
            st.complete = false;
            all_delays_available = false;
            prev_valid = false;
            st.legs.push_back(std::move(lr));
            continue;
        }

        if (li == 0) {
            first_src_p = src_p_pad;
            first_src_n = src_n_pad;
            first_comp = src_p_pad->footprint_ref;
        }

        // Determine actual destination pads reached by true-P and true-N on the PCB!
        // This detects swaps wired on the PCB across series passives, mux outputs, or connectors.
        const KiCadPad* actual_dst_p_pad = decl_load_p_pad;
        const KiCadPad* actual_dst_n_pad = decl_load_n_pad;
        ParsedPin actual_dst_p_pin = decl_load_p;
        ParsedPin actual_dst_n_pin = decl_load_n;

        const bool distinct_src_nets = !src_p_pad->net_name.empty() && !src_n_pad->net_name.empty() &&
                                       (src_p_pad->net_name != src_n_pad->net_name);
        const bool direct_net_match = distinct_src_nets &&
                                      (src_p_pad->net_name == decl_load_p_pad->net_name) &&
                                      (src_n_pad->net_name == decl_load_n_pad->net_name);
        const bool crossed_net_match = distinct_src_nets &&
                                       (src_p_pad->net_name == decl_load_n_pad->net_name) &&
                                       (src_n_pad->net_name == decl_load_p_pad->net_name);

        if (crossed_net_match) {
            actual_dst_p_pad = decl_load_n_pad;
            actual_dst_n_pad = decl_load_p_pad;
            actual_dst_p_pin = decl_load_n;
            actual_dst_n_pin = decl_load_p;

            // Determine whether this swap occurred right at this leg (e.g. series passive output
            // crossed into the next leg, or connector pins wired reversed) vs continuing an earlier swap.
            const bool newly_inverted = !polarity_currently_inverted || (actual_src_p == decl_src_p);
            if (newly_inverted) {
                lr.polarity_inverted_on_leg = true;
                polarity_currently_inverted = !polarity_currently_inverted;
                ChannelPolarityEvent ev;
                if (!incoming_transition_name.empty() && incoming_transition_kind != "mux" &&
                    src_p_pad->net_name == leg_spec.net_n && src_n_pad->net_name == leg_spec.net_p) {
                    ev.location = incoming_transition_name;
                    ev.kind = "series_component_swap";
                    ev.summary = "P/N polarity inverted across " + incoming_transition_name + " into leg '" +
                                 leg_id + "' (" + canonical_pin_str(actual_src_p) + " connects to " +
                                 canonical_pin_str(actual_dst_p_pin) + " on net '" + src_p_pad->net_name + "')";
                } else {
                    ev.location = leg_id;
                    ev.kind = "leg_swap";
                    ev.summary = "P/N polarity inverted on leg '" + leg_id + "' (" +
                                 canonical_pin_str(actual_src_p) + " connects to declared N pin " +
                                 canonical_pin_str(actual_dst_p_pin) + " on net '" + src_p_pad->net_name + "')";
                }
                st.polarity_events.push_back(std::move(ev));
                ++st.polarity_inversions_count;
            }
        } else if (direct_net_match && actual_src_p == decl_src_n && actual_src_n == decl_src_p) {
            // A second swap on this leg crossed true-P back to decl_load_p.
            lr.polarity_inverted_on_leg = true;
            polarity_currently_inverted = !polarity_currently_inverted;
            ChannelPolarityEvent ev;
            ev.location = leg_id;
            ev.kind = "leg_swap";
            ev.summary = "P/N polarity inverted on leg '" + leg_id + "' (" +
                         canonical_pin_str(actual_src_p) + " crosses to " +
                         canonical_pin_str(decl_load_p) + " on net '" + src_p_pad->net_name + "')";
            st.polarity_events.push_back(std::move(ev));
            ++st.polarity_inversions_count;
        } else if (direct_net_match && !leg_spec.net_p.empty() && !leg_spec.net_n.empty() &&
                   src_p_pad->net_name == leg_spec.net_n && src_n_pad->net_name == leg_spec.net_p &&
                   !polarity_currently_inverted) {
            lr.polarity_inverted_on_leg = true;
            polarity_currently_inverted = true;
            ChannelPolarityEvent ev;
            ev.location = leg_id;
            ev.kind = "net_label_swap";
            ev.summary = "declared P pins on leg '" + leg_id + "' carry net '" + src_p_pad->net_name +
                         "' (expected '" + leg_spec.net_p + "')";
            st.polarity_events.push_back(std::move(ev));
            ++st.polarity_inversions_count;
        }

        // Build per-leg DiffPairIntent using the true-P and true-N physical pins and nets.
        DiffPairIntent leg_intent;
        leg_intent.name = spec.name + ":" + state_spec.state + ":" + leg_id;
        leg_intent.net_p = src_p_pad->net_name.empty() ? leg_spec.net_p : src_p_pad->net_name;
        leg_intent.net_n = src_n_pad->net_name.empty() ? leg_spec.net_n : src_n_pad->net_name;
        leg_intent.source_p = make_endpoint(*src_p_pad);
        leg_intent.load_p = make_endpoint(*actual_dst_p_pad);
        leg_intent.source_n = make_endpoint(*src_n_pad);
        leg_intent.load_n = make_endpoint(*actual_dst_n_pad);
        if (spec.coupled_width_um) leg_intent.preferred_width_um = *spec.coupled_width_um;
        if (spec.coupled_gap_um) leg_intent.preferred_gap_um = *spec.coupled_gap_um;
        if (spec.target_impedance_ohm) leg_intent.budgets.diff_impedance_ohm = *spec.target_impedance_ohm;
        if (spec.impedance_tolerance_ohm) leg_intent.budgets.diff_impedance_tolerance_ohm = *spec.impedance_tolerance_ohm;

        DiffPairInspectOptions leg_opts = base_opts;
        leg_opts.gap_tolerance_um = spec.gap_tolerance_um;
        if (spec.target_impedance_ohm) leg_opts.target_impedance_ohm = *spec.target_impedance_ohm;
        if (spec.impedance_tolerance_ohm) leg_opts.impedance_tolerance_ohm = *spec.impedance_tolerance_ohm;

        const RoutedPairView view = inspect_routed_diff_pair(pcb, leg_intent, rules);
        const DiffPairInspectReport pair_rep = inspect_diff_pair(pcb, leg_intent, rules, leg_opts);

        lr.net_p = leg_intent.net_p;
        lr.net_n = leg_intent.net_n;
        lr.source_p = canonical_pin_str(actual_src_p);
        lr.load_p = canonical_pin_str(actual_dst_p_pin);
        lr.source_n = canonical_pin_str(actual_src_n);
        lr.load_n = canonical_pin_str(actual_dst_n_pin);
        lr.complete = pair_rep.geometry_complete;
        if (!lr.complete) {
            st.complete = false;
            for (const auto& e : pair_rep.leg_p.errors) lr.errors.push_back(e);
            for (const auto& e : pair_rep.leg_n.errors) lr.errors.push_back(e);
        }

        // Planar and via-barrel-included lengths, via counts.
        lr.planar_length_p_um = pair_rep.leg_p.copper_length_um;
        lr.planar_length_n_um = pair_rep.leg_n.copper_length_um;
        lr.planar_mismatch_um = lr.planar_length_p_um - lr.planar_length_n_um;
        lr.vias_p = pair_rep.leg_p.via_count;
        lr.vias_n = pair_rep.leg_n.via_count;
        lr.via_asymmetry = lr.vias_p - lr.vias_n;

        lr.via_barrel_p_um = pair_rep.leg_p.via_barrel_length_um;
        lr.via_barrel_n_um = pair_rep.leg_n.via_barrel_length_um;
        if (lr.via_barrel_p_um && lr.via_barrel_n_um) {
            lr.barrel_included_p_um = lr.planar_length_p_um + *lr.via_barrel_p_um;
            lr.barrel_included_n_um = lr.planar_length_n_um + *lr.via_barrel_n_um;
            lr.barrel_included_mismatch_um = *lr.barrel_included_p_um - *lr.barrel_included_n_um;
            barrel_p_sum += *lr.via_barrel_p_um;
            barrel_n_sum += *lr.via_barrel_n_um;
        } else {
            all_barrels_known = false;
        }

        st.total_planar_p_um += lr.planar_length_p_um;
        st.total_planar_n_um += lr.planar_length_n_um;
        st.sum_abs_leg_planar_mismatch_um += std::abs(lr.planar_mismatch_um);
        st.vias_p += lr.vias_p;
        st.vias_n += lr.vias_n;

        // Per-leg PCB propagation delay (copper + via delay; package delays handled cleanly at channel level).
        lr.delay_available = pair_rep.delay_available;
        lr.delay_calibration_status = pair_rep.delay_calibration_status;
        if (pair_rep.delay_available) {
            lr.delay_p_ps = pair_rep.delay_p.copper_delay_ps + pair_rep.delay_p.via_delay_ps;
            lr.delay_n_ps = pair_rep.delay_n.copper_delay_ps + pair_rep.delay_n.via_delay_ps;
            lr.signed_delay_skew_ps = *lr.delay_p_ps - *lr.delay_n_ps;
            pcb_delay_p_sum += *lr.delay_p_ps;
            pcb_delay_n_sum += *lr.delay_n_ps;
        } else {
            all_delays_available = false;
            if (st.delay_unavailable_reason.empty()) {
                st.delay_unavailable_reason = pair_rep.delay_unavailable_reason.empty()
                                                  ? "stackup dielectric inputs unavailable on leg '" + leg_id + "'"
                                                  : pair_rep.delay_unavailable_reason;
            }
        }

        // Per-leg ESD / test-pad T-stubs vs flow-through pads.
        const double max_stub_um = spec.max_stub_mm * 1000.0;
        auto disconnected = [&](const std::string& label, const std::string& pad, const std::string& net) {
            ChannelFinding f;
            f.kind = channel_finding_kind_name(ChannelFindingKind::ChannelEsdPadDisconnected);
            f.check = "esd_stubs";
            f.leg_id = leg_id;
            f.leg = label;
            f.component = pad;
            f.summary = "Pad " + pad + " has no connection to the trunk of net " + net + ".";
            lr.errors.push_back(f.summary);
            lr.complete = false;
            st.complete = false;
            ++st.stub_violations_count;
            add_finding(std::move(f));
        };
        // The declarations follow net names even if the physical P and N paths cross.
        const bool reversed = !leg_spec.net_n.empty() && lr.net_p == leg_spec.net_n;
        measure_leg_stubs(pcb, leg_id, "P", lr.net_p, src_p_pad, actual_dst_p_pad, view.leg_p,
                          reversed ? leg_spec.esd_pads_n : leg_spec.esd_pads_p, max_stub_um, lr.stubs, disconnected);
        measure_leg_stubs(pcb, leg_id, "N", lr.net_n, src_n_pad, actual_dst_n_pad, view.leg_n,
                          reversed ? leg_spec.esd_pads_p : leg_spec.esd_pads_n, max_stub_um, lr.stubs, disconnected);

        for (const auto& sm : lr.stubs) {
            if (sm.stub_length_um > st.max_stub_um) st.max_stub_um = sm.stub_length_um;
            if (sm.flow_through) ++st.flow_through_pad_count;
            if (sm.exceeds_limit) {
                ++st.stub_violations_count;
                ChannelFinding f;
                f.kind = channel_finding_kind_name(ChannelFindingKind::ChannelEsdStubExceeded);
                f.check = "esd_stubs";
                f.severity = "error";
                f.leg_id = leg_id;
                f.leg = sm.leg;
                f.layer = sm.layer;
                f.component = sm.pad_ref;
                f.pos_um = sm.end_pos_um;
                f.measured_value = sm.stub_length_um / 1000.0;
                f.limit_value = spec.max_stub_mm;
                f.units = "mm";
                f.summary = "leg " + sm.leg + " (" + leg_id + ") " + sm.kind + " to " + sm.pad_ref + " is " +
                            format_clean_num(sm.stub_length_um / 1000.0, 3) + " mm (limit " +
                            format_clean_num(spec.max_stub_mm, 3) + " mm)";
                add_finding(std::move(f));
            }
        }

        // Per-leg uncoupled launch width-compensation audit.
        measure_leg_uncoupled_launches(pcb, spec, leg_id, src_p_pad, actual_dst_p_pad, src_n_pad, actual_dst_n_pad,
                                       view, pair_rep, lr.uncoupled_launches);
        for (const auto& ul : lr.uncoupled_launches) {
            if (ul.exceeds_limit) {
                ++st.uncompensated_launch_count;
                ChannelFinding f;
                f.kind = channel_finding_kind_name(ChannelFindingKind::UncompensatedUncoupledLaunch);
                f.check = "uncoupled_launch";
                f.severity = "error";
                f.leg_id = leg_id;
                f.leg = ul.leg;
                f.layer = ul.layer;
                f.component = ul.adjacent_component;
                f.pos_um = (ul.start_um + ul.end_um) * 0.5;
                f.measured_value = ul.length_um / 1000.0;
                f.limit_value = spec.uncoupled_launch_limit_mm;
                f.units = "mm";
                f.summary = ul.reason;
                add_finding(std::move(f));
            }
        }

        // Per-leg reference-plane coverage after zone refill.
        const LegRefCoverage cov_p = compute_leg_ref_coverage(pcb, view.leg_p);
        const LegRefCoverage cov_n = compute_leg_ref_coverage(pcb, view.leg_n);
        lr.ref_coverage_available = cov_p.available || cov_n.available;
        lr.ref_coverage_p_pct = cov_p.coverage_pct;
        lr.ref_coverage_n_pct = cov_n.coverage_pct;
        lr.ref_gap_length_p_um = cov_p.gap_length_um;
        lr.ref_gap_length_n_um = cov_n.gap_length_um;
        lr.ref_gap_count = cov_p.gap_count + cov_n.gap_count;
        lr.split_plane_crossings = static_cast<int>(pair_rep.split_reference_findings.size());
        lr.unfilled_zones_present = cov_p.unfilled_zones || cov_n.unfilled_zones;

        const double leg_w = (cov_p.available ? lr.planar_length_p_um : 0.0) +
                             (cov_n.available ? lr.planar_length_n_um : 0.0);
        if (leg_w > kEpsUm) {
            const double num = (cov_p.available ? cov_p.coverage_pct * lr.planar_length_p_um : 0.0) +
                               (cov_n.available ? cov_n.coverage_pct * lr.planar_length_n_um : 0.0);
            lr.ref_coverage_pct = num / leg_w;
            total_ref_weighted_cov += num;
            total_ref_weight += leg_w;
        }
        st.total_ref_gap_count += lr.ref_gap_count + lr.split_plane_crossings;

        for (const auto& g : pair_rep.reference_gaps) {
            ChannelFinding f;
            f.kind = channel_finding_kind_name(ChannelFindingKind::ChannelReferencePlaneGap);
            f.check = "reference_coverage";
            f.severity = "error";
            f.leg_id = leg_id;
            f.leg = g.leg;
            f.layer = g.signal_layer;
            f.component = g.reference_layer;
            f.pos_um = (g.start_um + g.end_um) * 0.5;
            f.measured_value = g.gap_length_um / 1000.0;
            f.units = "mm";
            f.summary = "leg " + g.leg + " (" + leg_id + ") crosses " +
                        format_clean_num(g.gap_length_um / 1000.0, 3) + " mm reference-plane gap on " +
                        g.reference_layer + (lr.unfilled_zones_present ? " (unfilled zone present)" : "");
            add_finding(std::move(f));
        }
        for (const auto& sf : pair_rep.split_reference_findings) {
            ChannelFinding f;
            f.kind = channel_finding_kind_name(ChannelFindingKind::ChannelSplitReferencePlane);
            f.check = "reference_coverage";
            f.severity = "error";
            f.leg_id = leg_id;
            f.leg = sf.leg;
            f.layer = sf.layer;
            f.component = sf.reference_layer;
            f.pos_um = sf.mid_um;
            f.summary = "leg " + sf.leg + " (" + leg_id + "): " + sf.reason;
            add_finding(std::move(f));
        }

        // Advance pin trace state to the end of this leg.
        current_p_pin = actual_dst_p_pin;
        current_n_pin = actual_dst_n_pin;
        prev_valid = true;
        last_dst_p = actual_dst_p_pad;
        last_dst_n = actual_dst_n_pad;
        last_comp = actual_dst_p_pad->footprint_ref;

        // An open pad already has a specific finding. Report a separate open leg only for the trunk.
        if (!pair_rep.geometry_complete) {
            ChannelFinding f;
            f.kind = channel_finding_kind_name(ChannelFindingKind::ChannelOpenLeg);
            f.check = "connectivity";
            f.severity = "error";
            f.leg_id = leg_id;
            f.leg = "pair";
            f.summary = lr.errors.empty() ? ("leg '" + leg_id + "' is incomplete") : lr.errors.front();
            add_finding(std::move(f));
        }

        st.legs.push_back(std::move(lr));
    }

    // Check start and end IC/connector internal package delays.
    if (first_src_p && first_src_n) {
        double sp = 0.0, sn = 0.0;
        if (resolve_endpoint_package_delay(first_src_p, first_src_n,
                                           spec.source_package_delay_p_ps, spec.source_package_delay_n_ps,
                                           sp, sn)) {
            modeled_pkg_delay_p_sum += sp;
            modeled_pkg_delay_n_sum += sn;
            any_modeled_pkg = true;
        } else {
            ChannelUnmodeledPackageDelay u;
            u.component = first_comp;
            u.role = "source_ic";
            u.state = state_spec.state;
            u.pins_p = {first_src_p->footprint_ref + "." + first_src_p->pad_number};
            u.pins_n = {first_src_n->footprint_ref + "." + first_src_n->pad_number};
            u.reason = "internal package delay for source component " + first_comp + " is not modeled";
            st.unmodeled_package_delays.push_back(std::move(u));
        }
    }
    if (last_dst_p && last_dst_n) {
        double lp = 0.0, ln = 0.0;
        if (resolve_endpoint_package_delay(last_dst_p, last_dst_n,
                                           spec.load_package_delay_p_ps, spec.load_package_delay_n_ps,
                                           lp, ln)) {
            modeled_pkg_delay_p_sum += lp;
            modeled_pkg_delay_n_sum += ln;
            any_modeled_pkg = true;
        } else {
            ChannelUnmodeledPackageDelay u;
            u.component = last_comp;
            u.role = "load_connector";
            u.state = state_spec.state;
            u.pins_p = {last_dst_p->footprint_ref + "." + last_dst_p->pad_number};
            u.pins_n = {last_dst_n->footprint_ref + "." + last_dst_n->pad_number};
            u.reason = "internal package delay for load component " + last_comp + " is not modeled";
            st.unmodeled_package_delays.push_back(std::move(u));
        }
    }

    // Aggregate end-to-end planar, via-barrel-included, via-balance, and delay totals.
    st.end_to_end_planar_mismatch_um = st.total_planar_p_um - st.total_planar_n_um;
    st.skew_cancelled = (st.sum_abs_leg_planar_mismatch_um > kEpsUm &&
                         std::abs(st.end_to_end_planar_mismatch_um) + 1.0 < st.sum_abs_leg_planar_mismatch_um);
    st.via_asymmetry = st.vias_p - st.vias_n;

    if (all_barrels_known) {
        st.total_via_barrel_p_um = barrel_p_sum;
        st.total_via_barrel_n_um = barrel_n_sum;
        st.total_barrel_included_p_um = st.total_planar_p_um + barrel_p_sum;
        st.total_barrel_included_n_um = st.total_planar_n_um + barrel_n_sum;
        st.end_to_end_barrel_included_mismatch_um = *st.total_barrel_included_p_um - *st.total_barrel_included_n_um;
    }

    st.has_unmodeled_package_delay = !st.unmodeled_package_delays.empty();
    st.package_delay_status = st.has_unmodeled_package_delay ? "unmodeled_package_delay" : "complete";
    for (const auto& u : st.unmodeled_package_delays) {
        ChannelFinding f;
        f.kind = channel_finding_kind_name(ChannelFindingKind::UnmodeledPackageDelay);
        f.check = "package_delay";
        f.severity = "info";
        f.component = u.component;
        f.summary = u.reason;
        add_finding(std::move(f));
    }

    st.delay_available = all_delays_available;
    if (all_delays_available) {
        st.total_delay_p_ps = pcb_delay_p_sum + modeled_pkg_delay_p_sum;
        st.total_delay_n_ps = pcb_delay_n_sum + modeled_pkg_delay_n_sum;
        st.cumulative_signed_delay_skew_ps = *st.total_delay_p_ps - *st.total_delay_n_ps;
        if (!st.has_unmodeled_package_delay) {
            st.delay_scope = "pcb_plus_full_package";
        } else if (any_modeled_pkg) {
            st.delay_scope = "pcb_plus_partial_package";
        } else {
            st.delay_scope = "pcb_copper_and_vias_only";
        }
    }

    st.end_to_end_polarity_inverted = polarity_currently_inverted;

    if (total_ref_weight > kEpsUm) {
        st.ref_coverage_available = true;
        st.ref_coverage_pct = total_ref_weighted_cov / total_ref_weight;
    }

    // -----------------------------------------------------------------------
    // Independent per-check verdicts for this channel state
    // -----------------------------------------------------------------------

    // 1. Connectivity
    if (st.complete) {
        st.check_connectivity.status = CheckStatus::Pass;
        st.check_connectivity.summary = "all " + std::to_string(st.legs.size()) + " channel legs connected";
    } else {
        st.check_connectivity.status = CheckStatus::Fail;
        int open_cnt = 0;
        for (const auto& l : st.legs) {
            if (!l.complete) ++open_cnt;
        }
        st.check_connectivity.findings_count = open_cnt;
        st.check_connectivity.summary = std::to_string(open_cnt) + " of " + std::to_string(st.legs.size()) +
                                        " channel legs incomplete";
    }

    // 2. End-to-end planar & via-barrel-included length skew
    if (!st.complete) {
        st.check_length_skew.status = CheckStatus::Unavailable;
        st.check_length_skew.unavailable_reason = "channel connectivity incomplete";
        st.check_length_skew.summary = "end-to-end length skew unavailable: channel incomplete";
    } else if (!spec.skew_budget_mm) {
        st.check_length_skew.status = CheckStatus::Unavailable;
        st.check_length_skew.unavailable_reason = "no skew_budget_mm specified";
        st.check_length_skew.summary = "planar mismatch " +
                                       format_clean_num(st.end_to_end_planar_mismatch_um / 1000.0, 4) +
                                       " mm measured, but no skew_budget_mm specified";
    } else {
        const double limit_um = (*spec.skew_budget_mm) * 1000.0;
        const double abs_planar = std::abs(st.end_to_end_planar_mismatch_um);
        const double abs_barrel = st.end_to_end_barrel_included_mismatch_um
                                      ? std::abs(*st.end_to_end_barrel_included_mismatch_um)
                                      : abs_planar;
        const bool planar_fail = (abs_planar > limit_um + 1e-3);
        const bool barrel_fail = st.end_to_end_barrel_included_mismatch_um && (abs_barrel > limit_um + 1e-3);
        if (!planar_fail && !barrel_fail) {
            st.check_length_skew.status = CheckStatus::Pass;
            st.check_length_skew.summary = "end-to-end mismatch " +
                                           format_clean_num(st.end_to_end_planar_mismatch_um / 1000.0, 4) +
                                           " mm planar" +
                                           (st.end_to_end_barrel_included_mismatch_um
                                                ? (" / " +
                                                   format_clean_num(*st.end_to_end_barrel_included_mismatch_um / 1000.0,
                                                                    4) +
                                                   " mm with barrels")
                                                : "") +
                                           " within +/-" + format_clean_num(*spec.skew_budget_mm, 4) + " mm";
        } else {
            st.check_length_skew.status = CheckStatus::Fail;
            if (planar_fail) {
                ++st.check_length_skew.findings_count;
                ChannelFinding f;
                f.kind = channel_finding_kind_name(ChannelFindingKind::ChannelLengthSkewExceeded);
                f.check = "length_skew";
                f.severity = "error";
                f.measured_value = st.end_to_end_planar_mismatch_um / 1000.0;
                f.limit_value = *spec.skew_budget_mm;
                f.units = "mm";
                f.summary = "end-to-end planar mismatch " +
                            format_clean_num(st.end_to_end_planar_mismatch_um / 1000.0, 4) +
                            " mm exceeds +/-" + format_clean_num(*spec.skew_budget_mm, 4) + " mm budget";
                add_finding(std::move(f));
            }
            if (barrel_fail) {
                ++st.check_length_skew.findings_count;
                ChannelFinding f;
                f.kind = channel_finding_kind_name(ChannelFindingKind::ChannelBarrelSkewExceeded);
                f.check = "length_skew";
                f.severity = "error";
                f.measured_value = (*st.end_to_end_barrel_included_mismatch_um) / 1000.0;
                f.limit_value = *spec.skew_budget_mm;
                f.units = "mm";
                f.summary = "end-to-end via-barrel-included mismatch " +
                            format_clean_num((*st.end_to_end_barrel_included_mismatch_um) / 1000.0, 4) +
                            " mm exceeds +/-" + format_clean_num(*spec.skew_budget_mm, 4) + " mm budget";
                add_finding(std::move(f));
            }
            st.check_length_skew.summary = "end-to-end length mismatch exceeds +/-" +
                                           format_clean_num(*spec.skew_budget_mm, 4) + " mm budget";
        }
    }

    // 3. Cumulative signed delay skew
    if (!st.delay_available) {
        st.check_delay_skew.status = CheckStatus::Unavailable;
        st.check_delay_skew.unavailable_reason = st.delay_unavailable_reason;
        st.check_delay_skew.summary = "delay skew unavailable: " + st.delay_unavailable_reason;
    } else if (!spec.skew_budget_ps) {
        st.check_delay_skew.status = CheckStatus::Unavailable;
        st.check_delay_skew.unavailable_reason = "no skew_budget_ps specified";
        st.check_delay_skew.summary = "cumulative signed delay skew " +
                                      format_clean_num(*st.cumulative_signed_delay_skew_ps, 3) + " ps (" +
                                      st.delay_scope + ", " + st.package_delay_status +
                                      "), but no skew_budget_ps specified";
    } else if (std::abs(*st.cumulative_signed_delay_skew_ps) <= *spec.skew_budget_ps + 1e-4) {
        st.check_delay_skew.status = CheckStatus::Pass;
        st.check_delay_skew.summary = "cumulative signed delay skew " +
                                      format_clean_num(*st.cumulative_signed_delay_skew_ps, 3) + " ps (" +
                                      st.delay_scope + ", " + st.package_delay_status + ") within +/-" +
                                      format_clean_num(*spec.skew_budget_ps, 3) + " ps";
    } else {
        st.check_delay_skew.status = CheckStatus::Fail;
        st.check_delay_skew.findings_count = 1;
        st.check_delay_skew.summary = "cumulative signed delay skew " +
                                      format_clean_num(*st.cumulative_signed_delay_skew_ps, 3) + " ps (" +
                                      st.delay_scope + ", " + st.package_delay_status + ") exceeds +/-" +
                                      format_clean_num(*spec.skew_budget_ps, 3) + " ps";
        ChannelFinding f;
        f.kind = channel_finding_kind_name(ChannelFindingKind::ChannelDelaySkewExceeded);
        f.check = "delay_skew";
        f.severity = "error";
        f.measured_value = *st.cumulative_signed_delay_skew_ps;
        f.limit_value = *spec.skew_budget_ps;
        f.units = "ps";
        f.summary = st.check_delay_skew.summary;
        add_finding(std::move(f));
    }

    // 4. Via-count balance
    if (!st.complete) {
        st.check_via_balance.status = CheckStatus::Unavailable;
        st.check_via_balance.unavailable_reason = "channel connectivity incomplete";
        st.check_via_balance.summary = "via balance unavailable: channel incomplete";
    } else if (std::abs(st.via_asymmetry) <= spec.max_via_asymmetry) {
        st.check_via_balance.status = CheckStatus::Pass;
        st.check_via_balance.summary = "via counts balanced (P=" + std::to_string(st.vias_p) +
                                       ", N=" + std::to_string(st.vias_n) +
                                       ", asymmetry=" + std::to_string(st.via_asymmetry) + ")";
    } else {
        st.check_via_balance.status = CheckStatus::Fail;
        st.check_via_balance.findings_count = 1;
        st.check_via_balance.summary = "via count asymmetry " + std::to_string(st.via_asymmetry) +
                                       " (P=" + std::to_string(st.vias_p) + ", N=" + std::to_string(st.vias_n) +
                                       ") exceeds max_via_asymmetry " + std::to_string(spec.max_via_asymmetry);
        ChannelFinding f;
        f.kind = channel_finding_kind_name(ChannelFindingKind::ChannelViaAsymmetry);
        f.check = "via_balance";
        f.severity = "error";
        f.measured_value = static_cast<double>(st.via_asymmetry);
        f.limit_value = static_cast<double>(spec.max_via_asymmetry);
        f.units = "vias";
        f.summary = st.check_via_balance.summary;
        add_finding(std::move(f));
    }

    // 5. P/N polarity preservation
    if (st.polarity_inversions_count == 0 && !st.end_to_end_polarity_inverted) {
        st.check_polarity.status = CheckStatus::Pass;
        st.check_polarity.summary = "P/N polarity preserved end-to-end across all legs and components";
    } else if (spec.allow_polarity_inversion) {
        st.check_polarity.status = CheckStatus::Pass;
        st.check_polarity.summary = std::to_string(st.polarity_inversions_count) +
                                    " P/N polarity inversion(s) observed (permitted by allow_polarity_inversion)";
    } else {
        st.check_polarity.status = CheckStatus::Fail;
        st.check_polarity.findings_count = std::max(1, st.polarity_inversions_count);
        st.check_polarity.summary = std::to_string(st.polarity_inversions_count) +
                                    " P/N polarity inversion(s) detected" +
                                    (st.end_to_end_polarity_inverted ? " (end-to-end polarity inverted)" : "");
        for (const auto& ev : st.polarity_events) {
            ChannelFinding f;
            f.kind = channel_finding_kind_name(ChannelFindingKind::ChannelPolarityInversion);
            f.check = "polarity";
            f.severity = "error";
            f.component = ev.location;
            f.summary = ev.summary;
            add_finding(std::move(f));
        }
    }

    // 6. ESD / test-pad T-stubs
    if (!st.complete && st.stub_violations_count == 0) {
        st.check_esd_stubs.status = CheckStatus::Unavailable;
        st.check_esd_stubs.unavailable_reason = "channel connectivity incomplete";
        st.check_esd_stubs.summary = "ESD stub audit unavailable: channel incomplete";
    } else if (st.stub_violations_count == 0) {
        st.check_esd_stubs.status = CheckStatus::Pass;
        st.check_esd_stubs.summary = "max stub " + format_clean_num(st.max_stub_um / 1000.0, 3) + " mm within " +
                                     format_clean_num(spec.max_stub_mm, 3) + " mm limit (" +
                                     std::to_string(st.flow_through_pad_count) + " flow-through pad(s))";
    } else {
        st.check_esd_stubs.status = CheckStatus::Fail;
        st.check_esd_stubs.findings_count = st.stub_violations_count;
        st.check_esd_stubs.summary = "Pad or stub failures: " + std::to_string(st.stub_violations_count) +
                                     ". The stub limit is " + format_clean_num(spec.max_stub_mm, 3) + " mm.";
    }

    // 7. Uncoupled launch impedance compensation
    if (!st.complete) {
        st.check_uncoupled_launch.status = CheckStatus::Unavailable;
        st.check_uncoupled_launch.unavailable_reason = "channel connectivity incomplete";
        st.check_uncoupled_launch.summary = "uncoupled launch audit unavailable: channel incomplete";
    } else if (st.uncompensated_launch_count == 0) {
        st.check_uncoupled_launch.status = CheckStatus::Pass;
        st.check_uncoupled_launch.summary = "all uncoupled launch spans within " +
                                            format_clean_num(spec.uncoupled_launch_limit_mm, 3) +
                                            " mm limit or width-compensated";
    } else {
        st.check_uncoupled_launch.status = CheckStatus::Fail;
        st.check_uncoupled_launch.findings_count = st.uncompensated_launch_count;
        st.check_uncoupled_launch.summary = std::to_string(st.uncompensated_launch_count) +
                                            " uncompensated uncoupled launch span(s) exceed " +
                                            format_clean_num(spec.uncoupled_launch_limit_mm, 3) + " mm limit";
    }

    // 8. Reference-plane coverage after zone refill
    if (!st.ref_coverage_available) {
        st.check_reference_coverage.status = CheckStatus::Unavailable;
        st.check_reference_coverage.unavailable_reason = "no adjacent reference layer in board stackup";
        st.check_reference_coverage.summary = "reference-plane coverage unavailable";
    } else if (st.total_ref_gap_count == 0 && st.ref_coverage_pct + 1e-4 >= spec.min_ref_coverage_pct) {
        st.check_reference_coverage.status = CheckStatus::Pass;
        st.check_reference_coverage.summary = "reference-plane coverage " +
                                              format_clean_num(st.ref_coverage_pct, 2) + "% across all legs";
    } else {
        st.check_reference_coverage.status = CheckStatus::Fail;
        st.check_reference_coverage.findings_count = std::max(1, st.total_ref_gap_count);
        st.check_reference_coverage.summary = "reference-plane coverage " +
                                              format_clean_num(st.ref_coverage_pct, 2) + "% (" +
                                              std::to_string(st.total_ref_gap_count) + " gap/split finding(s))";
    }

    st.overall_status = combine_statuses({
        st.check_connectivity.status,
        st.check_length_skew.status,
        st.check_delay_skew.status,
        st.check_via_balance.status,
        st.check_polarity.status,
        st.check_esd_stubs.status,
        st.check_uncoupled_launch.status,
        st.check_reference_coverage.status,
    });
    return st;
}

void write_check_result_json(std::ostringstream& o, const CheckResult& c) {
    o << "{\"status\":" << json_escape(check_status_name(c.status))
      << ",\"findings_count\":" << c.findings_count
      << ",\"summary\":" << json_escape(c.summary)
      << ",\"unavailable_reason\":" << json_opt_str(c.unavailable_reason) << "}";
}

void write_finding_json(std::ostringstream& o, const ChannelFinding& f) {
    o << "{\"kind\":" << json_escape(f.kind)
      << ",\"check\":" << json_escape(f.check)
      << ",\"severity\":" << json_escape(f.severity)
      << ",\"state\":" << json_escape(f.state)
      << ",\"leg_id\":" << json_opt_str(f.leg_id)
      << ",\"leg\":" << json_escape(f.leg)
      << ",\"layer\":" << json_opt_str(f.layer)
      << ",\"component\":" << json_opt_str(f.component)
      << ",\"pos_mm\":";
    if (f.pos_um) {
        o << "[" << json_num(f.pos_um->x / 1000.0, 4) << "," << json_num(f.pos_um->y / 1000.0, 4) << "]";
    } else {
        o << "null";
    }
    o << ",\"measured\":" << json_opt_num(f.measured_value, 1.0, 4)
      << ",\"limit\":" << json_opt_num(f.limit_value, 1.0, 4)
      << ",\"units\":" << json_opt_str(f.units)
      << ",\"summary\":" << json_escape(f.summary) << "}";
}

void write_channel_report_body(std::ostringstream& o, const DiffChannelAuditReport& rep, const std::string& indent) {
    const std::string i1 = indent + "  ";
    const std::string i2 = indent + "    ";
    const std::string i3 = indent + "      ";
    o << "{\n";
    o << i1 << "\"schema_version\": " << rep.schema_version << ",\n";
    o << i1 << "\"read_only\": " << (rep.read_only ? "true" : "false") << ",\n";
    o << i1 << "\"sign_convention\": \"P_minus_N\",\n";
    o << i1 << "\"channel\": " << json_escape(rep.channel_name) << ",\n";
    o << i1 << "\"net_class\": " << json_opt_str(rep.net_class) << ",\n";
    o << i1 << "\"overall_status\": " << json_escape(check_status_name(rep.overall_status)) << ",\n";

    o << i1 << "\"states\": [\n";
    for (std::size_t si = 0; si < rep.states.size(); ++si) {
        const auto& st = rep.states[si];
        o << i2 << "{\n";
        o << i3 << "\"state\": " << json_escape(st.state) << ",\n";
        o << i3 << "\"overall_status\": " << json_escape(check_status_name(st.overall_status)) << ",\n";
        o << i3 << "\"complete\": " << (st.complete ? "true" : "false") << ",\n";
        o << i3 << "\"checks\": {\n";
        o << i3 << "  \"connectivity\": "; write_check_result_json(o, st.check_connectivity); o << ",\n";
        o << i3 << "  \"length_skew\": "; write_check_result_json(o, st.check_length_skew); o << ",\n";
        o << i3 << "  \"delay_skew\": "; write_check_result_json(o, st.check_delay_skew); o << ",\n";
        o << i3 << "  \"via_balance\": "; write_check_result_json(o, st.check_via_balance); o << ",\n";
        o << i3 << "  \"polarity\": "; write_check_result_json(o, st.check_polarity); o << ",\n";
        o << i3 << "  \"esd_stubs\": "; write_check_result_json(o, st.check_esd_stubs); o << ",\n";
        o << i3 << "  \"uncoupled_launch\": "; write_check_result_json(o, st.check_uncoupled_launch); o << ",\n";
        o << i3 << "  \"reference_coverage\": "; write_check_result_json(o, st.check_reference_coverage); o << "\n";
        o << i3 << "},\n";

        o << i3 << "\"planar_length_p_mm\": " << json_num(st.total_planar_p_um / 1000.0, 4) << ",\n";
        o << i3 << "\"planar_length_n_mm\": " << json_num(st.total_planar_n_um / 1000.0, 4) << ",\n";
        o << i3 << "\"end_to_end_planar_mismatch_mm\": " << json_num(st.end_to_end_planar_mismatch_um / 1000.0, 4) << ",\n";
        o << i3 << "\"sum_abs_leg_planar_mismatch_mm\": " << json_num(st.sum_abs_leg_planar_mismatch_um / 1000.0, 4) << ",\n";
        o << i3 << "\"skew_cancelled\": " << (st.skew_cancelled ? "true" : "false") << ",\n";
        o << i3 << "\"via_barrel_length_p_mm\": " << json_opt_num(st.total_via_barrel_p_um, 0.001, 4) << ",\n";
        o << i3 << "\"via_barrel_length_n_mm\": " << json_opt_num(st.total_via_barrel_n_um, 0.001, 4) << ",\n";
        o << i3 << "\"barrel_included_length_p_mm\": " << json_opt_num(st.total_barrel_included_p_um, 0.001, 4) << ",\n";
        o << i3 << "\"barrel_included_length_n_mm\": " << json_opt_num(st.total_barrel_included_n_um, 0.001, 4) << ",\n";
        o << i3 << "\"end_to_end_barrel_included_mismatch_mm\": "
          << json_opt_num(st.end_to_end_barrel_included_mismatch_um, 0.001, 4) << ",\n";

        o << i3 << "\"vias_p\": " << st.vias_p << ",\n";
        o << i3 << "\"vias_n\": " << st.vias_n << ",\n";
        o << i3 << "\"via_asymmetry\": " << st.via_asymmetry << ",\n";

        o << i3 << "\"delay_available\": " << (st.delay_available ? "true" : "false") << ",\n";
        o << i3 << "\"delay_scope\": " << json_escape(st.delay_scope) << ",\n";
        o << i3 << "\"package_delay_status\": " << json_escape(st.package_delay_status) << ",\n";
        o << i3 << "\"has_unmodeled_package_delay\": " << (st.has_unmodeled_package_delay ? "true" : "false") << ",\n";
        o << i3 << "\"total_delay_p_ps\": " << json_opt_num(st.total_delay_p_ps, 1.0, 3) << ",\n";
        o << i3 << "\"total_delay_n_ps\": " << json_opt_num(st.total_delay_n_ps, 1.0, 3) << ",\n";
        o << i3 << "\"cumulative_signed_delay_skew_ps\": " << json_opt_num(st.cumulative_signed_delay_skew_ps, 1.0, 3) << ",\n";
        o << i3 << "\"unmodeled_package_delays\": [";
        for (std::size_t ui = 0; ui < st.unmodeled_package_delays.size(); ++ui) {
            const auto& u = st.unmodeled_package_delays[ui];
            if (ui > 0) o << ",";
            o << "{\"code\":" << json_escape(u.code)
              << ",\"component\":" << json_escape(u.component)
              << ",\"role\":" << json_escape(u.role)
              << ",\"state\":" << json_escape(u.state)
              << ",\"reason\":" << json_escape(u.reason) << "}";
        }
        o << "],\n";

        o << i3 << "\"polarity_inversions_count\": " << st.polarity_inversions_count << ",\n";
        o << i3 << "\"end_to_end_polarity_inverted\": " << (st.end_to_end_polarity_inverted ? "true" : "false") << ",\n";
        o << i3 << "\"polarity_events\": [";
        for (std::size_t pi = 0; pi < st.polarity_events.size(); ++pi) {
            const auto& ev = st.polarity_events[pi];
            if (pi > 0) o << ",";
            o << "{\"location\":" << json_escape(ev.location)
              << ",\"kind\":" << json_escape(ev.kind)
              << ",\"summary\":" << json_escape(ev.summary) << "}";
        }
        o << "],\n";

        o << i3 << "\"max_stub_mm\": " << json_num(st.max_stub_um / 1000.0, 4) << ",\n";
        o << i3 << "\"stub_violations_count\": " << st.stub_violations_count << ",\n";
        o << i3 << "\"flow_through_pad_count\": " << st.flow_through_pad_count << ",\n";
        o << i3 << "\"uncompensated_launch_count\": " << st.uncompensated_launch_count << ",\n";
        o << i3 << "\"ref_coverage_available\": " << (st.ref_coverage_available ? "true" : "false") << ",\n";
        o << i3 << "\"ref_coverage_pct\": " << json_num(st.ref_coverage_pct, 2) << ",\n";
        o << i3 << "\"total_ref_gap_count\": " << st.total_ref_gap_count << ",\n";

        o << i3 << "\"legs\": [\n";
        for (std::size_t li = 0; li < st.legs.size(); ++li) {
            const auto& l = st.legs[li];
            o << i3 << "  {"
              << "\"leg_id\":" << json_escape(l.leg_id) << ","
              << "\"net_p\":" << json_escape(l.net_p) << ","
              << "\"net_n\":" << json_escape(l.net_n) << ","
              << "\"source_p\":" << json_escape(l.source_p) << ","
              << "\"load_p\":" << json_escape(l.load_p) << ","
              << "\"source_n\":" << json_escape(l.source_n) << ","
              << "\"load_n\":" << json_escape(l.load_n) << ","
              << "\"complete\":" << (l.complete ? "true" : "false") << ","
              << "\"polarity_inverted_on_leg\":" << (l.polarity_inverted_on_leg ? "true" : "false") << ","
              << "\"planar_length_p_mm\":" << json_num(l.planar_length_p_um / 1000.0, 4) << ","
              << "\"planar_length_n_mm\":" << json_num(l.planar_length_n_um / 1000.0, 4) << ","
              << "\"planar_mismatch_mm\":" << json_num(l.planar_mismatch_um / 1000.0, 4) << ","
              << "\"via_barrel_p_mm\":" << json_opt_num(l.via_barrel_p_um, 0.001, 4) << ","
              << "\"via_barrel_n_mm\":" << json_opt_num(l.via_barrel_n_um, 0.001, 4) << ","
              << "\"barrel_included_mismatch_mm\":" << json_opt_num(l.barrel_included_mismatch_um, 0.001, 4) << ","
              << "\"vias_p\":" << l.vias_p << ","
              << "\"vias_n\":" << l.vias_n << ","
              << "\"via_asymmetry\":" << l.via_asymmetry << ","
              << "\"signed_delay_skew_ps\":" << json_opt_num(l.signed_delay_skew_ps, 1.0, 3) << ","
              << "\"ref_coverage_pct\":" << json_num(l.ref_coverage_pct, 2) << ","
              << "\"ref_gap_count\":" << l.ref_gap_count << ","
              << "\"unfilled_zones_present\":" << (l.unfilled_zones_present ? "true" : "false") << ","
              << "\"stubs\":[";
            for (std::size_t k = 0; k < l.stubs.size(); ++k) {
                const auto& sm = l.stubs[k];
                if (k > 0) o << ",";
                o << "{\"leg\":" << json_escape(sm.leg)
                  << ",\"pad_ref\":" << json_escape(sm.pad_ref)
                  << ",\"kind\":" << json_escape(sm.kind)
                  << ",\"flow_through\":" << (sm.flow_through ? "true" : "false")
                  << ",\"stub_length_mm\":" << json_num(sm.stub_length_um / 1000.0, 4)
                  << ",\"max_stub_mm\":" << json_num(sm.max_stub_um / 1000.0, 4)
                  << ",\"exceeds_limit\":" << (sm.exceeds_limit ? "true" : "false")
                  << ",\"layer\":" << json_escape(sm.layer) << "}";
            }
            o << "],\"uncoupled_launches\":[";
            for (std::size_t k = 0; k < l.uncoupled_launches.size(); ++k) {
                const auto& ul = l.uncoupled_launches[k];
                if (k > 0) o << ",";
                o << "{\"leg\":" << json_escape(ul.leg)
                  << ",\"layer\":" << json_escape(ul.layer)
                  << ",\"adjacent_component\":" << json_opt_str(ul.adjacent_component)
                  << ",\"near_fine_pitch_or_series\":" << (ul.near_fine_pitch_or_series ? "true" : "false")
                  << ",\"component_min_pitch_mm\":" << json_opt_num(ul.component_min_pitch_um, 0.001, 3)
                  << ",\"length_mm\":" << json_num(ul.length_um / 1000.0, 4)
                  << ",\"limit_mm\":" << json_num(ul.limit_um / 1000.0, 4)
                  << ",\"launch_width_um\":" << json_num(ul.launch_width_um, 2)
                  << ",\"coupled_width_um\":" << json_opt_num(ul.coupled_width_um, 1.0, 2)
                  << ",\"recommended_se_width_um\":" << json_opt_num(ul.recommended_se_width_um, 1.0, 2)
                  << ",\"uncoupled_z_diff_ohm\":" << json_opt_num(ul.uncoupled_z_diff_ohm, 1.0, 2)
                  << ",\"target_z_diff_ohm\":" << json_opt_num(ul.target_z_diff_ohm, 1.0, 2)
                  << ",\"width_compensated\":" << (ul.width_compensated ? "true" : "false")
                  << ",\"exceeds_limit\":" << (ul.exceeds_limit ? "true" : "false") << "}";
            }
            o << "]}" << (li + 1 < st.legs.size() ? "," : "") << "\n";
        }
        o << i3 << "],\n";

        o << i3 << "\"findings\": [";
        for (std::size_t fi = 0; fi < st.findings.size(); ++fi) {
            if (fi > 0) o << ",";
            write_finding_json(o, st.findings[fi]);
        }
        o << "]\n";
        o << i2 << "}" << (si + 1 < rep.states.size() ? "," : "") << "\n";
    }
    o << i1 << "],\n";

    o << i1 << "\"findings\": [\n";
    for (std::size_t fi = 0; fi < rep.findings.size(); ++fi) {
        o << i2;
        write_finding_json(o, rep.findings[fi]);
        o << (fi + 1 < rep.findings.size() ? "," : "") << "\n";
    }
    o << i1 << "],\n";

    o << i1 << "\"warnings\": [";
    for (std::size_t wi = 0; wi < rep.warnings.size(); ++wi) {
        if (wi > 0) o << ",";
        o << json_escape(rep.warnings[wi]);
    }
    o << "]";
    if (rep.zone_fill_check.zones_checked > 0) {
        o << ",\n" << i1 << "\"zone_fill_check\": " << rep.zone_fill_check.to_json();
    }
    o << "\n";
    o << indent << "}";
}

}  // namespace

DiffChannelAuditReport inspect_diff_channel(const KiCadPcb& pcb,
                                            const DiffChannelSpec& spec,
                                            const KiCadDesignRules* rules,
                                            const DiffPairInspectOptions& options) {
    DiffChannelAuditReport rep;
    rep.schema_version = kDiffChannelReportSchemaVersion;
    rep.read_only = true;
    rep.channel_name = spec.name;
    rep.net_class = spec.net_class;
    rep.zone_fill_check = check_zone_fills(pcb);
    if (rep.zone_fill_check.has_stale_fills()) {
        rep.warnings.push_back(rep.zone_fill_check.refusal_message());
    }

    if (spec.legs.empty()) {
        rep.overall_status = CheckStatus::Unavailable;
        rep.warnings.push_back("channel '" + spec.name + "' defines no legs");
        return rep;
    }

    std::map<std::string, const DiffChannelLegSpec*> leg_by_id;
    for (const auto& l : spec.legs) {
        leg_by_id.emplace(l.id, &l);
    }

    std::vector<DiffChannelMuxStateSpec> states_to_eval;
    if (!spec.mux_states.empty()) {
        states_to_eval = spec.mux_states;
    } else {
        DiffChannelMuxStateSpec def;
        def.state = "default";
        for (const auto& l : spec.legs) def.leg_ids.push_back(l.id);
        states_to_eval.push_back(std::move(def));
    }

    std::vector<CheckStatus> state_statuses;
    state_statuses.reserve(states_to_eval.size());
    for (const auto& ss : states_to_eval) {
        ChannelStateAuditReport sr = evaluate_channel_state(pcb, spec, ss, leg_by_id, rules, options);
        state_statuses.push_back(sr.overall_status);
        for (const auto& f : sr.findings) rep.findings.push_back(f);
        rep.states.push_back(std::move(sr));
    }
    rep.overall_status = combine_statuses(state_statuses);
    return rep;
}

std::vector<DiffChannelAuditReport> audit_diff_channels(const KiCadPcb& pcb,
                                                        const std::vector<DiffChannelSpec>& specs,
                                                        const KiCadDesignRules* rules,
                                                        const DiffPairInspectOptions& options) {
    std::vector<DiffChannelAuditReport> out;
    out.reserve(specs.size());
    for (const auto& spec : specs) {
        out.push_back(inspect_diff_channel(pcb, spec, rules, options));
    }
    return out;
}

std::string format_diff_channel_report_json(const DiffChannelAuditReport& report) {
    std::ostringstream o;
    o.imbue(std::locale::classic());
    write_channel_report_body(o, report, "");
    o << "\n";
    return o.str();
}

std::string format_diff_channels_array_json(const std::vector<DiffChannelAuditReport>& reports) {
    std::ostringstream o;
    o.imbue(std::locale::classic());
    o << "[";
    for (std::size_t i = 0; i < reports.size(); ++i) {
        if (i > 0) o << ",";
        o << "\n    ";
        write_channel_report_body(o, reports[i], "    ");
    }
    o << (reports.empty() ? "]" : "\n  ]");
    return o.str();
}

std::string format_diff_channels_json(const std::vector<DiffChannelAuditReport>& reports) {
    std::ostringstream o;
    o.imbue(std::locale::classic());
    o << "{\n";
    o << "  \"schema_version\": " << kDiffChannelReportSchemaVersion << ",\n";
    o << "  \"read_only\": true,\n";
    o << "  \"channels\": " << format_diff_channels_array_json(reports) << "\n";
    o << "}\n";
    return o.str();
}

}  // namespace kr
