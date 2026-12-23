// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#include "kr/zone_signature.hpp"

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <iomanip>
#include <locale>
#include <map>
#include <set>
#include <sstream>
#include <tuple>
#include <utility>

#include "kr/geometry.hpp"

namespace kr {
namespace {

constexpr double kPadZoneContactTolUm = 2.0;

std::string json_escape(std::string_view sv) {
    std::string out;
    out.reserve(sv.size() + 2);
    out.push_back('"');
    for (unsigned char c : sv) {
        switch (c) {
            case '"': out += "\\\""; break;
            case '\\': out += "\\\\"; break;
            case '\n': out += "\\n"; break;
            case '\r': out += "\\r"; break;
            case '\t': out += "\\t"; break;
            default:
                if (c < 0x20u) {
                    char buf[8];
                    std::snprintf(buf, sizeof(buf), "\\u%04x", static_cast<unsigned>(c));
                    out += buf;
                } else {
                    out.push_back(static_cast<char>(c));
                }
                break;
        }
    }
    out.push_back('"');
    return out;
}

std::string fmt_num(double v, int prec = 3) {
    std::ostringstream os;
    os.imbue(std::locale::classic());
    if (std::abs(v) < 1e-12) v = 0.0;
    os << std::fixed << std::setprecision(prec) << v;
    return os.str();
}

std::string join_strings(const std::vector<std::string>& items, std::string_view sep) {
    std::string out;
    for (std::size_t i = 0; i < items.size(); ++i) {
        if (i > 0) out += sep;
        out += items[i];
    }
    return out;
}

std::uint64_t fnv1a64_update(std::uint64_t h, std::string_view data) {
    for (unsigned char c : data) {
        h ^= static_cast<std::uint64_t>(c);
        h *= 1099511628211ull;
    }
    return h;
}

std::string fnv1a64_hex(std::uint64_t h) {
    char buf[20];
    std::snprintf(buf, sizeof(buf), "%016llx", static_cast<unsigned long long>(h));
    return std::string(buf);
}

bool glob_match_simple(std::string_view pat, std::string_view str) {
    std::size_t pi = 0;
    std::size_t si = 0;
    std::size_t star = std::string_view::npos;
    std::size_t match = 0;
    while (si < str.size()) {
        if (pi < pat.size() && (pat[pi] == '?' || pat[pi] == str[si])) {
            ++pi;
            ++si;
        } else if (pi < pat.size() && pat[pi] == '*') {
            star = pi++;
            match = si;
        } else if (star != std::string_view::npos) {
            pi = star + 1;
            si = ++match;
        } else {
            return false;
        }
    }
    while (pi < pat.size() && pat[pi] == '*') ++pi;
    return pi == pat.size();
}

std::vector<std::string> expand_and_order_zone_layers(const std::vector<std::string>& raw_layers,
                                                      const std::vector<std::string>& board_copper) {
    std::vector<std::string> out;
    auto add_unique = [&](const std::string& layer_name) {
        if (std::find(out.begin(), out.end(), layer_name) == out.end()) {
            out.push_back(layer_name);
        }
    };
    auto is_board_copper = [&](std::string_view layer_name) {
        return std::find(board_copper.begin(), board_copper.end(), layer_name) != board_copper.end();
    };
    for (const auto& tok : raw_layers) {
        if (tok == "*.Cu") {
            for (const auto& c : board_copper) add_unique(c);
        } else if (tok == "F&B.Cu") {
            if (is_board_copper("F.Cu")) add_unique("F.Cu");
            if (is_board_copper("B.Cu")) add_unique("B.Cu");
        } else if (tok.find('*') != std::string::npos || tok.find('?') != std::string::npos) {
            for (const auto& c : board_copper) {
                if (glob_match_simple(tok, c)) add_unique(c);
            }
        } else if (!tok.empty()) {
            add_unique(tok);
        }
    }
    std::map<std::string, std::size_t> rank;
    for (std::size_t i = 0; i < board_copper.size(); ++i) rank[board_copper[i]] = i;
    std::sort(out.begin(), out.end(), [&](const std::string& a, const std::string& b) {
        const auto ita = rank.find(a);
        const auto itb = rank.find(b);
        const std::size_t ra = ita != rank.end() ? ita->second : board_copper.size();
        const std::size_t rb = itb != rank.end() ? itb->second : board_copper.size();
        if (ra != rb) return ra < rb;
        return a < b;
    });
    return out;
}

double signed_polygon_area_um2(const std::vector<Vec2>& pts) {
    if (pts.size() < 3) return 0.0;
    double sum = 0.0;
    for (std::size_t i = 0; i < pts.size(); ++i) {
        const Vec2& a = pts[i];
        const Vec2& b = pts[(i + 1) % pts.size()];
        sum += a.x * b.y - b.x * a.y;
    }
    return 0.5 * sum;
}

struct OutlineDigestInfo {
    std::string digest;
    std::size_t vertex_count = 0;
    double area_um2 = 0.0;
};

OutlineDigestInfo compute_outline_digest(const std::vector<Vec2>& outline_um) {
    OutlineDigestInfo info;
    std::vector<std::pair<std::int64_t, std::int64_t>> qpts;
    qpts.reserve(outline_um.size());
    for (const auto& p : outline_um) {
        const std::int64_t qx = static_cast<std::int64_t>(std::llround(p.x));
        const std::int64_t qy = static_cast<std::int64_t>(std::llround(p.y));
        if (qpts.empty() || qpts.back().first != qx || qpts.back().second != qy) {
            qpts.emplace_back(qx, qy);
        }
    }
    while (qpts.size() >= 2 && qpts.front() == qpts.back()) {
        qpts.pop_back();
    }
    info.vertex_count = qpts.size();
    info.area_um2 = std::abs(signed_polygon_area_um2(outline_um));
    if (qpts.empty()) {
        info.digest = fnv1a64_hex(14695981039346656037ull);
        return info;
    }
    if (qpts.size() >= 3) {
        double signed_q = 0.0;
        for (std::size_t i = 0; i < qpts.size(); ++i) {
            const auto& a = qpts[i];
            const auto& b = qpts[(i + 1) % qpts.size()];
            signed_q += static_cast<double>(a.first) * static_cast<double>(b.second) -
                        static_cast<double>(b.first) * static_cast<double>(a.second);
        }
        if (signed_q < 0.0) {
            std::reverse(qpts.begin(), qpts.end());
        }
    }
    auto min_it = std::min_element(qpts.begin(), qpts.end());
    std::rotate(qpts.begin(), min_it, qpts.end());

    std::uint64_t h = 14695981039346656037ull;
    for (const auto& [qx, qy] : qpts) {
        const std::string token = std::to_string(qx) + "," + std::to_string(qy) + ";";
        h = fnv1a64_update(h, token);
    }
    info.digest = fnv1a64_hex(h);
    return info;
}

std::string compute_declaration_digest(const ZoneSemanticSignature& z) {
    std::ostringstream os;
    os.imbue(std::locale::classic());
    os << "net=" << z.net_name << "|layers=" << join_strings(z.expanded_layers, ",")
       << "|prio=" << z.priority
       << "|cp=" << z.connect_pads_mode
       << "|clr=" << static_cast<std::int64_t>(std::llround(z.clearance_um))
       << "|mt=" << static_cast<std::int64_t>(std::llround(z.min_thickness_um))
       << "|tg=" << static_cast<std::int64_t>(std::llround(z.thermal_gap_um))
       << "|tb=" << static_cast<std::int64_t>(std::llround(z.thermal_bridge_width_um))
       << "|irm=" << z.island_removal_mode
       << "|poly=" << z.outline_digest;
    return fnv1a64_hex(fnv1a64_update(14695981039346656037ull, os.str()));
}

std::string make_zone_label(const ZoneSemanticSignature& z, std::size_t ordinal) {
    std::string label = z.net_name.empty() ? "<no-net>" : z.net_name;
    if (!z.name.empty()) {
        label += "[" + z.name + "]";
    } else {
        label += "#" + std::to_string(ordinal);
    }
    return label;
}

struct IndexedCopperPad {
    std::string label;
    const KiCadPad* pad = nullptr;
    Shape shape;
    Box bbox;
};

std::map<std::string, std::vector<IndexedCopperPad>> index_copper_pads_by_net(const KiCadPcb& pcb) {
    std::map<std::string, std::vector<IndexedCopperPad>> by_net;
    for (const auto& fp : pcb.footprints) {
        std::map<std::string, std::size_t> pad_num_counts;
        for (const auto& p : fp.pads) {
            if (!p.copper_layers.empty()) ++pad_num_counts[p.pad_number];
        }
        std::map<std::string, std::size_t> seen_slot;
        for (const auto& p : fp.pads) {
            if (p.copper_layers.empty() || p.net_name.empty()) continue;
            const std::size_t slot = seen_slot[p.pad_number]++;
            std::string lbl = fp.reference + "." + p.pad_number;
            if (pad_num_counts[p.pad_number] > 1) lbl += "#" + std::to_string(slot);
            IndexedCopperPad entry;
            entry.label = std::move(lbl);
            entry.pad = &p;
            entry.shape = p.copper_shape_world();
            entry.bbox = entry.shape.bbox();
            by_net[p.net_name].push_back(std::move(entry));
        }
    }
    return by_net;
}

bool boxes_within(const Box& a, const Box& b, double tol) {
    return !(a.x1 + tol < b.x0 || b.x1 + tol < a.x0 || a.y1 + tol < b.y0 || b.y1 + tol < a.y0);
}

std::size_t count_layer_overlap(const std::vector<std::string>& a, const std::vector<std::string>& b) {
    std::size_t count = 0;
    for (const auto& la : a) {
        if (std::find(b.begin(), b.end(), la) != b.end()) ++count;
    }
    return count;
}

void append_string_array_json(std::ostringstream& os, const std::vector<std::string>& items) {
    os << "[";
    for (std::size_t i = 0; i < items.size(); ++i) {
        if (i > 0) os << ", ";
        os << json_escape(items[i]);
    }
    os << "]";
}

void append_zone_sig_json(std::ostringstream& os, const ZoneSemanticSignature& z, std::string_view indent) {
    os << indent << "{"
       << "\"name\": " << json_escape(z.name)
       << ", \"net\": " << json_escape(z.net_name)
       << ", \"expanded_layers\": ";
    append_string_array_json(os, z.expanded_layers);
    os << ", \"priority\": " << z.priority
       << ", \"connect_pads_mode\": " << json_escape(z.connect_pads_mode)
       << ", \"clearance_um\": " << fmt_num(z.clearance_um, 3)
       << ", \"min_thickness_um\": " << fmt_num(z.min_thickness_um, 3)
       << ", \"thermal_gap_um\": " << fmt_num(z.thermal_gap_um, 3)
       << ", \"thermal_bridge_width_um\": " << fmt_num(z.thermal_bridge_width_um, 3)
       << ", \"island_removal_mode\": " << z.island_removal_mode
       << ", \"outline_digest\": " << json_escape(z.outline_digest)
       << ", \"outline_vertex_count\": " << z.outline_vertex_count
       << ", \"outline_area_mm2\": " << fmt_num(z.outline_area_um2 / 1e6, 6)
       << ", \"declaration_digest\": " << json_escape(z.declaration_digest)
       << ", \"layer_fills\": [";
    for (std::size_t fi = 0; fi < z.layer_fills.size(); ++fi) {
        if (fi > 0) os << ", ";
        const auto& lf = z.layer_fills[fi];
        os << "{\"layer\": " << json_escape(lf.layer)
           << ", \"filled_polygon_count\": " << lf.filled_polygon_count
           << ", \"island_polygon_count\": " << lf.island_polygon_count
           << ", \"filled_area_mm2\": " << fmt_num(lf.filled_area_um2 / 1e6, 6)
           << ", \"contacted_pads\": ";
        append_string_array_json(os, lf.contacted_pads);
        os << "}";
    }
    os << "]}";
}

}  // namespace

std::string zone_drift_kind_name(ZoneDriftKind kind) {
    switch (kind) {
        case ZoneDriftKind::ZoneMissing: return "zone_missing";
        case ZoneDriftKind::ZoneExtra: return "zone_extra";
        case ZoneDriftKind::LayersDropped: return "layers_dropped";
        case ZoneDriftKind::LayersChanged: return "layers_changed";
        case ZoneDriftKind::PriorityChanged: return "priority_changed";
        case ZoneDriftKind::ConnectPadsChanged: return "connect_pads_changed";
        case ZoneDriftKind::SettingsChanged: return "settings_changed";
        case ZoneDriftKind::OutlineChanged: return "outline_changed";
        case ZoneDriftKind::FilledAreaDrift: return "filled_area_drift";
        case ZoneDriftKind::PadContactDrift: return "pad_contact_drift";
    }
    return "settings_changed";
}

BoardZoneSignature compute_board_zone_signature(const KiCadPcb& pcb) {
    BoardZoneSignature board_sig;
    board_sig.copper_layers = pcb.copper_layer_names();

    std::map<std::string, std::size_t> layer_rank;
    for (std::size_t i = 0; i < board_sig.copper_layers.size(); ++i) {
        layer_rank[board_sig.copper_layers[i]] = i;
    }

    const auto pads_by_net = index_copper_pads_by_net(pcb);

    for (const auto& z : pcb.zones) {
        if (z.is_keepout) continue;
        ZoneSemanticSignature sig;
        sig.uuid = z.uuid;
        sig.name = z.name;
        sig.net_name = z.net_name;
        sig.expanded_layers = expand_and_order_zone_layers(z.layers, board_sig.copper_layers);
        sig.priority = z.priority;
        sig.connect_pads_mode = z.connect_pads_mode.empty() ? "thermal" : z.connect_pads_mode;
        sig.clearance_um = z.clearance_um;
        sig.min_thickness_um = z.min_thickness_um;
        sig.thermal_gap_um = z.thermal_gap_um;
        sig.thermal_bridge_width_um = z.thermal_bridge_width_um;
        sig.island_removal_mode = z.island_removal_mode;

        OutlineDigestInfo outline_info = compute_outline_digest(z.outline_um);
        if (!z.cutouts_um.empty()) {
            std::vector<std::string> digests;
            for (const auto& ring : z.cutouts_um) {
                const OutlineDigestInfo cutout = compute_outline_digest(ring);
                digests.push_back(cutout.digest);
                outline_info.vertex_count += cutout.vertex_count;
                outline_info.area_um2 -= cutout.area_um2;
            }
            // The order of the cutouts has no effect.
            std::sort(digests.begin(), digests.end());
            std::uint64_t h = fnv1a64_update(14695981039346656037ull, outline_info.digest);
            for (const auto& digest : digests) h = fnv1a64_update(h, digest);
            outline_info.digest = fnv1a64_hex(h);
        }
        sig.outline_digest = outline_info.digest;
        sig.outline_vertex_count = outline_info.vertex_count;
        sig.outline_area_um2 = outline_info.area_um2;
        sig.has_filled_polygons = !z.filled_polygons.empty();

        if (!z.filled_polygons.empty()) {
            std::map<std::string, ZoneLayerFillSummary> fill_by_layer;
            for (const auto& l : sig.expanded_layers) {
                ZoneLayerFillSummary lf;
                lf.layer = l;
                fill_by_layer[l] = std::move(lf);
            }
            const auto pad_it = pads_by_net.find(z.net_name);
            for (const auto& fp : z.filled_polygons) {
                const std::string& flayer = fp.layer;
                auto& entry = fill_by_layer[flayer];
                if (entry.layer.empty()) entry.layer = flayer;
                ++entry.filled_polygon_count;
                if (fp.is_island) ++entry.island_polygon_count;
                entry.filled_area_um2 += std::abs(signed_polygon_area_um2(fp.pts_um));

                if (pad_it != pads_by_net.end() && fp.pts_um.size() >= 3) {
                    const Shape poly_shape = Shape::polygon(fp.pts_um);
                    const Box poly_box = poly_shape.bbox();
                    for (const auto& ip : pad_it->second) {
                        if (!ip.pad->on_layer(flayer)) continue;
                        if (!boxes_within(ip.bbox, poly_box, kPadZoneContactTolUm)) continue;
                        if (dist_shape_shape(ip.shape, poly_shape) <= kPadZoneContactTolUm) {
                            entry.contacted_pads.push_back(ip.label);
                        }
                    }
                }
            }
            for (auto& [lname, lf] : fill_by_layer) {
                std::sort(lf.contacted_pads.begin(), lf.contacted_pads.end());
                lf.contacted_pads.erase(std::unique(lf.contacted_pads.begin(), lf.contacted_pads.end()),
                                        lf.contacted_pads.end());
                sig.layer_fills.push_back(std::move(lf));
            }
            std::sort(sig.layer_fills.begin(), sig.layer_fills.end(),
                      [&](const ZoneLayerFillSummary& a, const ZoneLayerFillSummary& b) {
                          const auto ita = layer_rank.find(a.layer);
                          const auto itb = layer_rank.find(b.layer);
                          const std::size_t ra = ita != layer_rank.end() ? ita->second : board_sig.copper_layers.size();
                          const std::size_t rb = itb != layer_rank.end() ? itb->second : board_sig.copper_layers.size();
                          if (ra != rb) return ra < rb;
                          return a.layer < b.layer;
                      });
        }

        sig.declaration_digest = compute_declaration_digest(sig);
        board_sig.zones.push_back(std::move(sig));
    }

    auto zone_order_key = [](const ZoneSemanticSignature& z) {
        return std::make_tuple(z.net_name, -z.priority, z.expanded_layers, z.connect_pads_mode,
                               z.outline_digest, z.name, z.declaration_digest);
    };
    std::sort(board_sig.zones.begin(), board_sig.zones.end(),
              [&](const ZoneSemanticSignature& a, const ZoneSemanticSignature& b) {
                  return zone_order_key(a) < zone_order_key(b);
              });

    // Group zones into deterministic per-net families.
    std::map<std::string, std::vector<ZoneSemanticSignature>> by_net;
    for (const auto& z : board_sig.zones) {
        by_net[z.net_name].push_back(z);
    }

    std::uint64_t board_hash = 14695981039346656037ull;
    for (auto& [net, fzones] : by_net) {
        ZoneFamilySignature fam;
        fam.net_name = net;
        std::set<int> prios;
        std::vector<std::string> covered;
        std::uint64_t fam_hash = 14695981039346656037ull;
        fam_hash = fnv1a64_update(fam_hash, net + ":");
        for (const auto& fz : fzones) {
            prios.insert(fz.priority);
            for (const auto& l : fz.expanded_layers) {
                if (std::find(covered.begin(), covered.end(), l) == covered.end()) {
                    covered.push_back(l);
                }
            }
            fam_hash = fnv1a64_update(fam_hash, fz.declaration_digest + ";");
        }
        fam.covered_layers = expand_and_order_zone_layers(covered, board_sig.copper_layers);
        fam.priority_levels.assign(prios.begin(), prios.end());
        fam.family_digest = fnv1a64_hex(fam_hash);
        fam.zones = std::move(fzones);
        board_hash = fnv1a64_update(board_hash, fam.family_digest + "|");
        board_sig.families.push_back(std::move(fam));
    }
    board_sig.board_digest = fnv1a64_hex(board_hash);
    return board_sig;
}

ZoneComparisonReport compare_board_zone_signatures(const BoardZoneSignature& reference,
                                                   const BoardZoneSignature& candidate,
                                                   const ZoneComparisonOptions& options) {
    ZoneComparisonReport report;
    report.reference_signature = reference;
    report.candidate_signature = candidate;
    report.zones_checked = reference.zones.size();

    std::map<std::string, const ZoneFamilySignature*> ref_fams;
    std::map<std::string, const ZoneFamilySignature*> cand_fams;
    std::set<std::string> all_nets;
    for (const auto& f : reference.families) {
        ref_fams[f.net_name] = &f;
        all_nets.insert(f.net_name);
    }
    for (const auto& f : candidate.families) {
        cand_fams[f.net_name] = &f;
        all_nets.insert(f.net_name);
    }
    report.families_checked = all_nets.size();

    auto emit = [&](ZoneDriftKind kind, const std::string& net, const std::string& label,
                    std::string detail, std::vector<std::string> exp_layers,
                    std::vector<std::string> act_layers) {
        ZoneSemanticDrift d;
        d.kind = kind;
        d.code = kRefCodeZoneSemanticDrift;
        d.net_name = net;
        d.zone_label = label;
        d.detail = std::move(detail);
        d.expected_layers = std::move(exp_layers);
        d.actual_layers = std::move(act_layers);
        report.drifts.push_back(std::move(d));
        report.passed = false;
    };

    for (const auto& net : all_nets) {
        const std::vector<ZoneSemanticSignature> empty_vec;
        const auto& rzones = ref_fams.contains(net) ? ref_fams.at(net)->zones : empty_vec;
        const auto& czones = cand_fams.contains(net) ? cand_fams.at(net)->zones : empty_vec;

        struct CandidatePair {
            int score = 0;
            std::size_t ri = 0;
            std::size_t ci = 0;
        };
        std::vector<CandidatePair> pairs;
        pairs.reserve(rzones.size() * czones.size());
        for (std::size_t ri = 0; ri < rzones.size(); ++ri) {
            for (std::size_t ci = 0; ci < czones.size(); ++ci) {
                const auto& rz = rzones[ri];
                const auto& cz = czones[ci];
                int score = 0;
                if (rz.declaration_digest == cz.declaration_digest) {
                    score = 1000000;
                    if (!rz.name.empty() && rz.name == cz.name) score += 100;
                    if (!rz.uuid.empty() && rz.uuid == cz.uuid) score += 10;
                } else {
                    const std::size_t overlap = count_layer_overlap(rz.expanded_layers, cz.expanded_layers);
                    if (rz.outline_digest == cz.outline_digest) score += 50000;
                    if (!rz.name.empty() && rz.name == cz.name) score += 20000;
                    score += static_cast<int>(overlap) * 1000;
                    if (rz.priority == cz.priority) score += 500;
                    if (rz.connect_pads_mode == cz.connect_pads_mode) score += 200;
                    score += 10;
                }
                pairs.push_back({score, ri, ci});
            }
        }
        std::sort(pairs.begin(), pairs.end(), [](const CandidatePair& a, const CandidatePair& b) {
            if (a.score != b.score) return a.score > b.score;
            if (a.ri != b.ri) return a.ri < b.ri;
            return a.ci < b.ci;
        });

        std::vector<bool> r_matched(rzones.size(), false);
        std::vector<bool> c_matched(czones.size(), false);
        std::vector<std::pair<std::size_t, std::size_t>> matched;
        for (const auto& p : pairs) {
            if (!r_matched[p.ri] && !c_matched[p.ci]) {
                r_matched[p.ri] = true;
                c_matched[p.ci] = true;
                matched.emplace_back(p.ri, p.ci);
            }
        }
        std::sort(matched.begin(), matched.end());

        for (const auto& [ri, ci] : matched) {
            const auto& rz = rzones[ri];
            const auto& cz = czones[ci];
            const std::string label = make_zone_label(rz, ri);

            std::vector<std::string> dropped;
            std::vector<std::string> added;
            for (const auto& l : rz.expanded_layers) {
                if (std::find(cz.expanded_layers.begin(), cz.expanded_layers.end(), l) == cz.expanded_layers.end()) {
                    dropped.push_back(l);
                }
            }
            for (const auto& l : cz.expanded_layers) {
                if (std::find(rz.expanded_layers.begin(), rz.expanded_layers.end(), l) == rz.expanded_layers.end()) {
                    added.push_back(l);
                }
            }
            if (!dropped.empty()) {
                emit(ZoneDriftKind::LayersDropped, net, label,
                     "Zone dropped copper layer(s) [" + join_strings(dropped, ", ") + "] (expected [" +
                         join_strings(rz.expanded_layers, ", ") + "], got [" +
                         join_strings(cz.expanded_layers, ", ") + "]).",
                     rz.expanded_layers, cz.expanded_layers);
            }
            if (!added.empty()) {
                emit(ZoneDriftKind::LayersChanged, net, label,
                     "Zone added unexpected copper layer(s) [" + join_strings(added, ", ") + "] (expected [" +
                         join_strings(rz.expanded_layers, ", ") + "], got [" +
                         join_strings(cz.expanded_layers, ", ") + "]).",
                     rz.expanded_layers, cz.expanded_layers);
            }
            if (rz.priority != cz.priority) {
                emit(ZoneDriftKind::PriorityChanged, net, label,
                     "Zone priority changed from " + std::to_string(rz.priority) + " to " +
                         std::to_string(cz.priority) + ".",
                     rz.expanded_layers, cz.expanded_layers);
            }
            if (rz.connect_pads_mode != cz.connect_pads_mode ||
                std::abs(rz.clearance_um - cz.clearance_um) > options.setting_tol_um) {
                emit(ZoneDriftKind::ConnectPadsChanged, net, label,
                     "Zone connect_pads changed from mode '" + rz.connect_pads_mode + "' (clearance " +
                         fmt_num(rz.clearance_um, 1) + " um) to mode '" + cz.connect_pads_mode + "' (clearance " +
                         fmt_num(cz.clearance_um, 1) + " um).",
                     rz.expanded_layers, cz.expanded_layers);
            }
            if (std::abs(rz.min_thickness_um - cz.min_thickness_um) > options.setting_tol_um ||
                std::abs(rz.thermal_gap_um - cz.thermal_gap_um) > options.setting_tol_um ||
                std::abs(rz.thermal_bridge_width_um - cz.thermal_bridge_width_um) > options.setting_tol_um ||
                rz.island_removal_mode != cz.island_removal_mode) {
                emit(ZoneDriftKind::SettingsChanged, net, label,
                     "Zone fill settings changed (min_thickness " + fmt_num(rz.min_thickness_um, 1) + "->" +
                         fmt_num(cz.min_thickness_um, 1) + " um, thermal_gap " + fmt_num(rz.thermal_gap_um, 1) +
                         "->" + fmt_num(cz.thermal_gap_um, 1) + " um, thermal_bridge_width " +
                         fmt_num(rz.thermal_bridge_width_um, 1) + "->" + fmt_num(cz.thermal_bridge_width_um, 1) +
                         " um, island_removal_mode " + std::to_string(rz.island_removal_mode) + "->" +
                         std::to_string(cz.island_removal_mode) + ").",
                     rz.expanded_layers, cz.expanded_layers);
            }
            if (rz.outline_digest != cz.outline_digest) {
                emit(ZoneDriftKind::OutlineChanged, net, label,
                     "Zone outline polygon changed (digest " + rz.outline_digest + " -> " +
                         cz.outline_digest + ").",
                     rz.expanded_layers, cz.expanded_layers);
            }
            if (options.check_filled_parity && (rz.has_filled_polygons || cz.has_filled_polygons)) {
                std::map<std::string, const ZoneLayerFillSummary*> rfill;
                std::map<std::string, const ZoneLayerFillSummary*> cfill;
                std::set<std::string> flayers;
                for (const auto& lf : rz.layer_fills) {
                    rfill[lf.layer] = &lf;
                    flayers.insert(lf.layer);
                }
                for (const auto& lf : cz.layer_fills) {
                    cfill[lf.layer] = &lf;
                    flayers.insert(lf.layer);
                }
                for (const auto& fl : flayers) {
                    const double r_area = rfill.contains(fl) ? rfill.at(fl)->filled_area_um2 : 0.0;
                    const double c_area = cfill.contains(fl) ? cfill.at(fl)->filled_area_um2 : 0.0;
                    const double max_area = std::max(r_area, c_area);
                    const double tol = std::max(options.filled_area_abs_tol_um2,
                                                options.filled_area_rel_tol * max_area);
                    if (std::abs(r_area - c_area) > tol) {
                        emit(ZoneDriftKind::FilledAreaDrift, net, label + "@" + fl,
                             "Zone filled copper area on " + fl + " drifted from " +
                                 fmt_num(r_area / 1e6, 4) + " mm^2 to " + fmt_num(c_area / 1e6, 4) + " mm^2.",
                             rz.expanded_layers, cz.expanded_layers);
                    }
                    const std::vector<std::string> empty_pads;
                    const auto& rpads = rfill.contains(fl) ? rfill.at(fl)->contacted_pads : empty_pads;
                    const auto& cpads = cfill.contains(fl) ? cfill.at(fl)->contacted_pads : empty_pads;
                    if (rpads != cpads) {
                        emit(ZoneDriftKind::PadContactDrift, net, label + "@" + fl,
                             "Zone filled copper pad contacts on " + fl + " changed from [" +
                                 join_strings(rpads, ", ") + "] to [" + join_strings(cpads, ", ") + "].",
                             rz.expanded_layers, cz.expanded_layers);
                    }
                }
            }
        }

        for (std::size_t ri = 0; ri < rzones.size(); ++ri) {
            if (r_matched[ri]) continue;
            const auto& rz = rzones[ri];
            emit(ZoneDriftKind::ZoneMissing, net, make_zone_label(rz, ri),
                 "Expected copper zone on net '" + net + "' covering [" +
                     join_strings(rz.expanded_layers, ", ") + "] is missing on the candidate board.",
                 rz.expanded_layers, {});
        }
        if (!options.allow_extra_zones) {
            for (std::size_t ci = 0; ci < czones.size(); ++ci) {
                if (c_matched[ci]) continue;
                const auto& cz = czones[ci];
                emit(ZoneDriftKind::ZoneExtra, net, make_zone_label(cz, ci),
                     "Unexpected extra copper zone on net '" + net + "' covering [" +
                         join_strings(cz.expanded_layers, ", ") + "] appeared on the candidate board.",
                     {}, cz.expanded_layers);
            }
        }
    }

    return report;
}

ZoneComparisonReport compare_pcb_zones(const KiCadPcb& reference_pcb,
                                       const KiCadPcb& candidate_pcb,
                                       const ZoneComparisonOptions& options) {
    return compare_board_zone_signatures(compute_board_zone_signature(reference_pcb),
                                         compute_board_zone_signature(candidate_pcb),
                                         options);
}

bool ZoneComparisonReport::has_kind(ZoneDriftKind kind) const {
    for (const auto& d : drifts) {
        if (d.kind == kind) return true;
    }
    return false;
}

std::string BoardZoneSignature::to_json() const {
    std::ostringstream os;
    os.imbue(std::locale::classic());
    os << "{\n";
    os << "  \"schema_version\": " << schema_version << ",\n";
    os << "  \"board_digest\": " << json_escape(board_digest) << ",\n";
    os << "  \"copper_layers\": ";
    append_string_array_json(os, copper_layers);
    os << ",\n";
    os << "  \"zone_count\": " << zones.size() << ",\n";
    os << "  \"family_count\": " << families.size() << ",\n";
    os << "  \"families\": [";
    if (!families.empty()) os << "\n";
    for (std::size_t i = 0; i < families.size(); ++i) {
        const auto& fam = families[i];
        os << "    {"
           << "\"net\": " << json_escape(fam.net_name)
           << ", \"family_digest\": " << json_escape(fam.family_digest)
           << ", \"covered_layers\": ";
        append_string_array_json(os, fam.covered_layers);
        os << ", \"priority_levels\": [";
        for (std::size_t pi = 0; pi < fam.priority_levels.size(); ++pi) {
            if (pi > 0) os << ", ";
            os << fam.priority_levels[pi];
        }
        os << "], \"zone_count\": " << fam.zones.size() << "}"
           << (i + 1 < families.size() ? "," : "") << "\n";
    }
    os << (families.empty() ? "],\n" : "  ],\n");
    os << "  \"zones\": [";
    if (!zones.empty()) os << "\n";
    for (std::size_t i = 0; i < zones.size(); ++i) {
        append_zone_sig_json(os, zones[i], "    ");
        os << (i + 1 < zones.size() ? "," : "") << "\n";
    }
    os << (zones.empty() ? "]\n" : "  ]\n");
    os << "}\n";
    return os.str();
}

std::string ZoneComparisonReport::to_json() const {
    std::ostringstream os;
    os.imbue(std::locale::classic());
    os << "{\n";
    os << "  \"schema_version\": " << schema_version << ",\n";
    os << "  \"passed\": " << (passed ? "true" : "false") << ",\n";
    os << "  \"zones_checked\": " << zones_checked << ",\n";
    os << "  \"families_checked\": " << families_checked << ",\n";
    os << "  \"reference_board_digest\": " << json_escape(reference_signature.board_digest) << ",\n";
    os << "  \"candidate_board_digest\": " << json_escape(candidate_signature.board_digest) << ",\n";
    os << "  \"drift_count\": " << drifts.size() << ",\n";
    os << "  \"drifts\": [";
    if (!drifts.empty()) os << "\n";
    for (std::size_t i = 0; i < drifts.size(); ++i) {
        const auto& d = drifts[i];
        os << "    {"
           << "\"code\": " << json_escape(d.code)
           << ", \"kind\": " << json_escape(zone_drift_kind_name(d.kind))
           << ", \"net\": " << json_escape(d.net_name)
           << ", \"zone\": " << json_escape(d.zone_label)
           << ", \"expected_layers\": ";
        append_string_array_json(os, d.expected_layers);
        os << ", \"actual_layers\": ";
        append_string_array_json(os, d.actual_layers);
        os << ", \"detail\": " << json_escape(d.detail)
           << "}" << (i + 1 < drifts.size() ? "," : "") << "\n";
    }
    os << (drifts.empty() ? "]\n" : "  ]\n");
    os << "}\n";
    return os.str();
}

}  // namespace kr
