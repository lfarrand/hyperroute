// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#include "kr/channel_arrays.hpp"

#include <algorithm>
#include <array>
#include <cctype>
#include <cmath>
#include <cstdint>
#include <iomanip>
#include <limits>
#include <locale>
#include <map>
#include <numeric>
#include <queue>
#include <set>
#include <sstream>
#include <tuple>
#include <utility>

#include "kr/placement_io.hpp"
#include "kr/placer.hpp"
#include "kr/region_infer.hpp"

namespace kr {

namespace {

constexpr double kEps = 1e-6;
constexpr int kMaxSliceParts = 6;

std::string to_upper_ascii(std::string_view sv) {
    std::string out;
    out.reserve(sv.size());
    for (char c : sv) {
        out.push_back(static_cast<char>(std::toupper(static_cast<unsigned char>(c))));
    }
    return out;
}

std::string to_lower_ascii(std::string_view sv) {
    std::string out;
    out.reserve(sv.size());
    for (char c : sv) {
        out.push_back(static_cast<char>(std::tolower(static_cast<unsigned char>(c))));
    }
    return out;
}

std::string strip_net_leaf(std::string_view name) {
    const std::size_t slash = name.rfind('/');
    std::string_view leaf = (slash == std::string_view::npos) ? name : name.substr(slash + 1);
    if (leaf.size() > 3 && leaf.substr(0, 2) == "~{" && leaf.back() == '}') {
        leaf = leaf.substr(2, leaf.size() - 3);
    } else if (leaf.size() > 1 && leaf.front() == '~') {
        leaf = leaf.substr(1);
    }
    return std::string(leaf);
}

std::string refdes_alpha_prefix(std::string_view ref) {
    std::string out;
    for (char c : ref) {
        const unsigned char uc = static_cast<unsigned char>(c);
        if (std::isalpha(uc)) {
            out.push_back(static_cast<char>(std::toupper(uc)));
        } else {
            break;
        }
    }
    return out;
}

struct NaturalChunk {
    bool is_num = false;
    std::int64_t num = 0;
    std::string text;

    bool operator<(const NaturalChunk& o) const {
        if (is_num != o.is_num) return is_num < o.is_num;
        if (is_num) return num < o.num;
        return text < o.text;
    }
    bool operator==(const NaturalChunk& o) const {
        return is_num == o.is_num && num == o.num && text == o.text;
    }
};

using NaturalKey = std::vector<NaturalChunk>;

NaturalKey make_natural_key(std::string_view s) {
    NaturalKey key;
    std::size_t i = 0;
    while (i < s.size()) {
        const unsigned char uc = static_cast<unsigned char>(s[i]);
        if (std::isdigit(uc)) {
            std::int64_t val = 0;
            while (i < s.size() && std::isdigit(static_cast<unsigned char>(s[i]))) {
                const int d = s[i] - '0';
                if (val <= (std::numeric_limits<std::int64_t>::max() - d) / 10) {
                    val = val * 10 + d;
                }
                ++i;
            }
            key.push_back({true, val, {}});
        } else {
            std::string chunk;
            while (i < s.size() && !std::isdigit(static_cast<unsigned char>(s[i]))) {
                chunk.push_back(static_cast<char>(std::toupper(static_cast<unsigned char>(s[i]))));
                ++i;
            }
            key.push_back({false, 0, std::move(chunk)});
        }
    }
    return key;
}

bool natural_less(std::string_view a, std::string_view b) {
    const NaturalKey ka = make_natural_key(a);
    const NaturalKey kb = make_natural_key(b);
    if (ka != kb) return ka < kb;
    return a < b;
}

double normalize_angle_deg(double deg) {
    if (!std::isfinite(deg)) return 0.0;
    double a = std::fmod(deg, 360.0);
    if (a < 0.0) a += 360.0;
    if (std::abs(a) < 1e-9 || std::abs(a - 360.0) < 1e-9) a = 0.0;
    return a;
}

double angular_diff_deg(double a, double b) {
    double d = std::abs(normalize_angle_deg(a) - normalize_angle_deg(b));
    if (d > 180.0) d = 360.0 - d;
    return d;
}

bool is_quarter_turn(double deg) {
    const double a = normalize_angle_deg(deg);
    return std::abs(a - 0.0) < 1e-6 || std::abs(a - 90.0) < 1e-6 ||
           std::abs(a - 180.0) < 1e-6 || std::abs(a - 270.0) < 1e-6;
}

double snap_to_grid(double v, double grid) {
    if (grid > kEps) return std::round(v / grid) * grid;
    return std::round(v);
}

double ceil_to_grid(double v, double grid) {
    if (grid > kEps) return std::ceil((v - 1e-9) / grid) * grid;
    return std::ceil(v - 1e-9);
}

std::string json_escape(std::string_view s) {
    std::string out;
    out.reserve(s.size() + 2);
    out.push_back('"');
    for (unsigned char c : s) {
        switch (c) {
            case '"': out += "\\\""; break;
            case '\\': out += "\\\\"; break;
            case '\b': out += "\\b"; break;
            case '\f': out += "\\f"; break;
            case '\n': out += "\\n"; break;
            case '\r': out += "\\r"; break;
            case '\t': out += "\\t"; break;
            default:
                if (c < 0x20u) {
                    static constexpr char kHex[] = "0123456789abcdef";
                    out += "\\u00";
                    out.push_back(kHex[(c >> 4) & 0xFu]);
                    out.push_back(kHex[c & 0xFu]);
                } else {
                    out.push_back(static_cast<char>(c));
                }
                break;
        }
    }
    out.push_back('"');
    return out;
}

void write_json_double(std::ostringstream& os, double v) {
    if (!std::isfinite(v)) {
        os << "0.000";
        return;
    }
    if (std::abs(v) < 1e-12) v = 0.0;
    os << std::fixed << std::setprecision(3) << v;
}

bool is_named_rail_net(std::string_view net_name) {
    const std::string up = to_upper_ascii(strip_net_leaf(net_name));
    if (up.empty()) return true;
    static constexpr std::string_view kExact[] = {
        "GND",   "AGND",  "DGND",  "PGND",  "SGND",  "GNDA",  "GNDD",  "VSS",
        "AVSS",  "DVSS",  "VCC",   "VDD",   "VLED",  "VBUS",  "VIN",   "VOUT",
        "AVCC",  "DVCC",  "AVDD",  "DVDD",  "VDDIO", "+3V3",  "+5V",   "+12V",
        "+24V",  "3V3",   "5V",    "12V",   "24V",   "3.3V",  "5.0V",  "SCL",
        "SDA",   "RESET", "NRST",  "RST",   "CLK",   "SCLK",  "MISO",  "MOSI",
    };
    for (std::string_view k : kExact) {
        if (up == k) return true;
    }
    if (up.find("GND") != std::string::npos || up.find("VSS") != std::string::npos) return true;
    if (up.size() >= 2 && (up[0] == '+' || up[0] == '-') &&
        std::isdigit(static_cast<unsigned char>(up[1]))) {
        return true;
    }
    return false;
}

// ---------------------------------------------------------------------------
// Canonical graph abstraction for isomorphic channel-slice discovery
// ---------------------------------------------------------------------------

struct DiscoveryPin {
    std::string pin_name;
    std::string net_name;
};

struct DiscoveryPart {
    std::string ref;
    std::string footprint;
    std::string value;
    bool locked = false;
    double cw_w_um = 1000.0;
    double cw_h_um = 1000.0;
    std::vector<DiscoveryPin> pins;
};

struct DiscoveryGraph {
    std::vector<DiscoveryPart> parts;  // Sorted canonically by natural_less(ref)
};

DiscoveryGraph build_discovery_graph(const PlacerBoard& board) {
    DiscoveryGraph g;
    g.parts.reserve(board.parts.size());
    for (const auto& p : board.parts) {
        DiscoveryPart dp;
        dp.ref = p.ref;
        dp.footprint = p.footprint;
        dp.value = p.value;
        dp.locked = p.locked;
        dp.cw_w_um = std::max(100.0, p.local_courtyard_um.x1 - p.local_courtyard_um.x0);
        dp.cw_h_um = std::max(100.0, p.local_courtyard_um.y1 - p.local_courtyard_um.y0);
        for (const auto& pin : p.pins) {
            dp.pins.push_back({pin.name, pin.net_name});
        }
        std::sort(dp.pins.begin(), dp.pins.end(), [](const DiscoveryPin& a, const DiscoveryPin& b) {
            if (a.pin_name != b.pin_name) return natural_less(a.pin_name, b.pin_name);
            return a.net_name < b.net_name;
        });
        g.parts.push_back(std::move(dp));
    }
    std::sort(g.parts.begin(), g.parts.end(), [](const DiscoveryPart& a, const DiscoveryPart& b) {
        return natural_less(a.ref, b.ref);
    });
    return g;
}

DiscoveryGraph build_discovery_graph(const InferBoard& board) {
    DiscoveryGraph g;
    g.parts.reserve(board.parts.size());
    for (std::size_t idx = 0; idx < board.parts.size(); ++idx) {
        const auto& p = board.parts[idx];
        DiscoveryPart dp;
        dp.ref = p.refdes;
        dp.footprint = p.footprint_lib_id;
        dp.value = p.value;
        dp.locked = false;
        const double side_um =
            (p.body_area_mm2 > 0.0) ? std::sqrt(p.body_area_mm2) * 1000.0 : 1600.0;
        dp.cw_w_um = std::max(500.0, side_um);
        dp.cw_h_um = std::max(500.0, side_um);
        for (const auto& pin : p.pins) {
            dp.pins.push_back({pin.pad_number, pin.net_name});
        }
        // Fallback: if pins were omitted on InferPart, synthesize from InferNet::part_indices.
        if (dp.pins.empty()) {
            int synth_pin = 1;
            for (const auto& net : board.nets) {
                if (std::find(net.part_indices.begin(), net.part_indices.end(), idx) !=
                    net.part_indices.end()) {
                    dp.pins.push_back({std::to_string(synth_pin++), net.name});
                }
            }
        }
        std::sort(dp.pins.begin(), dp.pins.end(), [](const DiscoveryPin& a, const DiscoveryPin& b) {
            if (a.pin_name != b.pin_name) return natural_less(a.pin_name, b.pin_name);
            return a.net_name < b.net_name;
        });
        g.parts.push_back(std::move(dp));
    }
    std::sort(g.parts.begin(), g.parts.end(), [](const DiscoveryPart& a, const DiscoveryPart& b) {
        return natural_less(a.ref, b.ref);
    });
    return g;
}

DiscoveryGraph build_discovery_graph(const PlacementBoard& board) {
    DiscoveryGraph g;
    g.parts.reserve(board.parts.size());
    for (const auto& p : board.parts) {
        DiscoveryPart dp;
        dp.ref = p.reference;
        dp.footprint = p.footprint;
        dp.value = p.value;
        dp.locked = p.locked;
        const Box& bb = p.active_courtyard().bbox_um;
        if (!bb.empty() && (bb.x1 - bb.x0) > 50.0 && (bb.y1 - bb.y0) > 50.0) {
            dp.cw_w_um = bb.x1 - bb.x0;
            dp.cw_h_um = bb.y1 - bb.y0;
        } else {
            dp.cw_w_um = 1600.0;
            dp.cw_h_um = 1000.0;
        }
        for (const auto& pad : p.pads) {
            dp.pins.push_back({pad.pad_number, pad.net_name});
        }
        std::sort(dp.pins.begin(), dp.pins.end(), [](const DiscoveryPin& a, const DiscoveryPin& b) {
            if (a.pin_name != b.pin_name) return natural_less(a.pin_name, b.pin_name);
            return a.net_name < b.net_name;
        });
        g.parts.push_back(std::move(dp));
    }
    std::sort(g.parts.begin(), g.parts.end(), [](const DiscoveryPart& a, const DiscoveryPart& b) {
        return natural_less(a.ref, b.ref);
    });
    return g;
}

std::string part_type_descriptor(const DiscoveryPart& p,
                                 const std::set<std::string>& global_rails) {
    std::ostringstream os;
    os.imbue(std::locale::classic());
    const std::string pre = refdes_alpha_prefix(p.ref);
    const std::string fp_key = p.footprint.empty() ? pre : p.footprint;
    const long long rw = static_cast<long long>(std::llround(p.cw_w_um / 100.0));
    const long long rh = static_cast<long long>(std::llround(p.cw_h_um / 100.0));
    os << pre << "|" << fp_key << "|" << p.pins.size() << "|" << std::min(rw, rh) << "x"
       << std::max(rw, rh);
    std::vector<std::string> attached_rails;
    for (const auto& pin : p.pins) {
        if (!pin.net_name.empty() && global_rails.count(pin.net_name) > 0) {
            attached_rails.push_back(pin.net_name);
        }
    }
    std::sort(attached_rails.begin(), attached_rails.end());
    for (const auto& r : attached_rails) {
        os << "|R:" << r;
    }
    return os.str();
}

struct CandidateSlice {
    std::string signature;
    std::string anchor_ref;
    std::string anchor_pin;
    std::vector<int> member_indices;  // Ordered canonically by role (role 0 = leaf / visual row)
    std::vector<std::string> role_names;
};

std::vector<FloorplanChannelArray> discover_from_graph(const DiscoveryGraph& g,
                                                       const ChannelArrayDiscoverOptions& options) {
    const int n = static_cast<int>(g.parts.size());
    const int min_ch = std::max(2, options.min_channels);
    if (n < min_ch) return {};

    // Build canonical net -> distinct part indices and part -> net edges.
    struct NetEndpoint {
        int part_idx = 0;
        std::string pin_name;
    };
    std::map<std::string, std::vector<NetEndpoint>> net_endpoints;
    std::map<std::string, std::set<int>> net_parts;
    for (int i = 0; i < n; ++i) {
        for (const auto& pin : g.parts[static_cast<std::size_t>(i)].pins) {
            if (pin.net_name.empty()) continue;
            net_endpoints[pin.net_name].push_back({i, pin.pin_name});
            net_parts[pin.net_name].insert(i);
        }
    }

    // Identify global rail nets: named power/ground/control rails or high-fanout nets.
    std::set<std::string> global_rails;
    const std::size_t high_fanout_cut = static_cast<std::size_t>(std::max(4, min_ch));
    for (const auto& [nname, pts] : net_parts) {
        if (is_named_rail_net(nname) || pts.size() >= high_fanout_cut) {
            global_rails.insert(nname);
        }
    }

    // Count distinct non-rail signal nets per part to detect anchor hubs (expanders, connectors).
    std::vector<std::vector<std::pair<std::string, std::string>>> part_sig_nets(
        static_cast<std::size_t>(n));  // (pin_name, net_name)
    for (int i = 0; i < n; ++i) {
        std::set<std::string> seen;
        for (const auto& pin : g.parts[static_cast<std::size_t>(i)].pins) {
            if (pin.net_name.empty() || global_rails.count(pin.net_name) > 0) continue;
            if (seen.insert(pin.net_name).second) {
                part_sig_nets[static_cast<std::size_t>(i)].push_back({pin.pin_name, pin.net_name});
            }
        }
    }

    std::vector<std::uint8_t> is_anchor(static_cast<std::size_t>(n), std::uint8_t{0});
    for (int i = 0; i < n; ++i) {
        const auto& p = g.parts[static_cast<std::size_t>(i)];
        if (!options.anchor_ref.empty()) {
            if (p.ref == options.anchor_ref) is_anchor[static_cast<std::size_t>(i)] = 1;
            continue;
        }
        const int sig_deg = static_cast<int>(part_sig_nets[static_cast<std::size_t>(i)].size());
        if (sig_deg >= std::max(3, min_ch)) {
            is_anchor[static_cast<std::size_t>(i)] = 1;
        } else if (p.locked && sig_deg >= min_ch) {
            is_anchor[static_cast<std::size_t>(i)] = 1;
        }
    }

    // Extract anchor-rooted slices.
    std::vector<CandidateSlice> all_candidates;
    std::set<std::vector<int>> seen_member_sets;

    for (int a_idx = 0; a_idx < n; ++a_idx) {
        if (!is_anchor[static_cast<std::size_t>(a_idx)]) continue;
        const auto& anchor = g.parts[static_cast<std::size_t>(a_idx)];

        for (const auto& [a_pin, net_name] : part_sig_nets[static_cast<std::size_t>(a_idx)]) {
            const auto& pts = net_parts[net_name];
            if (pts.size() < 2 || pts.size() > 3) continue;

            // Collect movable non-anchor neighbors on this channel feed net.
            std::vector<int> seeds;
            for (int nb : pts) {
                if (nb == a_idx || is_anchor[static_cast<std::size_t>(nb)]) continue;
                if (g.parts[static_cast<std::size_t>(nb)].locked) continue;
                seeds.push_back(nb);
            }
            if (seeds.size() != 1) continue;

            // BFS across private degree-2 signal nets among movable non-anchor parts.
            std::map<int, int> depth;
            std::queue<int> q;
            depth[seeds[0]] = 0;
            q.push(seeds[0]);
            bool aborted = false;

            while (!q.empty()) {
                const int u = q.front();
                q.pop();
                for (const auto& [upin, unet] : part_sig_nets[static_cast<std::size_t>(u)]) {
                    (void)upin;
                    const auto& upts = net_parts[unet];
                    if (upts.size() > 3) continue;
                    for (int v : upts) {
                        if (v == u || is_anchor[static_cast<std::size_t>(v)]) continue;
                        if (g.parts[static_cast<std::size_t>(v)].locked) continue;
                        if (depth.find(v) == depth.end()) {
                            if (static_cast<int>(depth.size()) >= kMaxSliceParts) {
                                aborted = true;
                                break;
                            }
                            depth[v] = depth[u] + 1;
                            q.push(v);
                        }
                    }
                    if (aborted) break;
                }
                if (aborted) break;
            }
            if (aborted || depth.empty()) continue;

            // Collect canonical sorted set to prevent duplicate slice extraction across anchors.
            std::vector<int> sorted_set;
            sorted_set.reserve(depth.size());
            for (const auto& [v, d] : depth) {
                (void)d;
                sorted_set.push_back(v);
            }
            if (!seen_member_sets.insert(sorted_set).second) continue;

            // Order roles from leaf (largest BFS depth from anchor) toward anchor (depth 0),
            // so e.g. LED D_k is role 0 (front visual row) and series resistor R_k is role 1
            // inline behind D_k toward the expander.
            struct RoleSortItem {
                int part_idx = 0;
                int dist = 0;
                std::string type_desc;
            };
            std::vector<RoleSortItem> ritems;
            ritems.reserve(depth.size());
            for (const auto& [v, d] : depth) {
                ritems.push_back({v, d, part_type_descriptor(g.parts[static_cast<std::size_t>(v)],
                                                             global_rails)});
            }
            std::sort(ritems.begin(), ritems.end(), [&](const RoleSortItem& x,
                                                        const RoleSortItem& y) {
                if (x.dist != y.dist) return x.dist > y.dist;
                if (x.type_desc != y.type_desc) return x.type_desc < y.type_desc;
                return natural_less(g.parts[static_cast<std::size_t>(x.part_idx)].ref,
                                    g.parts[static_cast<std::size_t>(y.part_idx)].ref);
            });

            std::map<int, int> part_to_role;
            CandidateSlice cand;
            cand.anchor_ref = anchor.ref;
            cand.anchor_pin = a_pin;
            for (int r = 0; r < static_cast<int>(ritems.size()); ++r) {
                cand.member_indices.push_back(ritems[static_cast<std::size_t>(r)].part_idx);
                part_to_role[ritems[static_cast<std::size_t>(r)].part_idx] = r;
            }

            // Build structural isomorphism signature independent of refdes numbers and net names.
            std::ostringstream sig;
            sig << "N=" << ritems.size();
            for (int r = 0; r < static_cast<int>(ritems.size()); ++r) {
                sig << ";V" << r << "=" << ritems[static_cast<std::size_t>(r)].type_desc
                    << "@d" << ritems[static_cast<std::size_t>(r)].dist;
            }
            // Internal edges between roles.
            std::vector<std::tuple<int, std::string, int, std::string>> edges;
            for (int r = 0; r < static_cast<int>(ritems.size()); ++r) {
                const int u = cand.member_indices[static_cast<std::size_t>(r)];
                for (const auto& [upin, unet] : part_sig_nets[static_cast<std::size_t>(u)]) {
                    for (const auto& ep : net_endpoints[unet]) {
                        auto it = part_to_role.find(ep.part_idx);
                        if (it != part_to_role.end() && it->second > r) {
                            edges.push_back({r, upin, it->second, ep.pin_name});
                        }
                    }
                }
            }
            std::sort(edges.begin(), edges.end());
            for (const auto& [r1, p1, r2, p2] : edges) {
                sig << ";E:" << r1 << "." << p1 << "-" << r2 << "." << p2;
            }
            // Role names derived canonically from alpha refdes prefix.
            std::map<std::string, int> prefix_counts;
            for (int u : cand.member_indices) {
                std::string base = to_lower_ascii(refdes_alpha_prefix(g.parts[static_cast<std::size_t>(u)].ref));
                if (base.empty()) base = "part";
                ++prefix_counts[base];
            }
            std::map<std::string, int> prefix_seen;
            for (int u : cand.member_indices) {
                std::string base = to_lower_ascii(refdes_alpha_prefix(g.parts[static_cast<std::size_t>(u)].ref));
                if (base.empty()) base = "part";
                if (prefix_counts[base] > 1) {
                    cand.role_names.push_back(base + "_" + std::to_string(prefix_seen[base]++));
                } else {
                    cand.role_names.push_back(base);
                }
            }
            cand.signature = sig.str();
            all_candidates.push_back(std::move(cand));
        }
    }

    // Fallback: if no anchor-rooted candidates formed (e.g., standalone repeated slices with no
    // multi-pin hub), group vertex-disjoint isomorphic components across non-rail nets.
    if (all_candidates.empty() && options.anchor_ref.empty()) {
        std::vector<std::uint8_t> visited(static_cast<std::size_t>(n), std::uint8_t{0});
        for (int i = 0; i < n; ++i) {
            if (visited[static_cast<std::size_t>(i)] || g.parts[static_cast<std::size_t>(i)].locked) {
                continue;
            }
            std::vector<int> comp;
            std::queue<int> q;
            visited[static_cast<std::size_t>(i)] = 1;
            q.push(i);
            bool aborted = false;
            while (!q.empty()) {
                const int u = q.front();
                q.pop();
                comp.push_back(u);
                if (static_cast<int>(comp.size()) > kMaxSliceParts) {
                    aborted = true;
                    break;
                }
                for (const auto& [upin, unet] : part_sig_nets[static_cast<std::size_t>(u)]) {
                    (void)upin;
                    const auto& upts = net_parts[unet];
                    if (upts.size() > 3) continue;
                    for (int v : upts) {
                        if (!visited[static_cast<std::size_t>(v)] &&
                            !g.parts[static_cast<std::size_t>(v)].locked) {
                            visited[static_cast<std::size_t>(v)] = 1;
                            q.push(v);
                        }
                    }
                }
            }
            if (aborted || comp.empty()) continue;
            std::sort(comp.begin(), comp.end(), [&](int a, int b) {
                const std::string da = part_type_descriptor(g.parts[static_cast<std::size_t>(a)],
                                                            global_rails);
                const std::string db = part_type_descriptor(g.parts[static_cast<std::size_t>(b)],
                                                            global_rails);
                if (da != db) return da < db;
                return natural_less(g.parts[static_cast<std::size_t>(a)].ref,
                                    g.parts[static_cast<std::size_t>(b)].ref);
            });
            CandidateSlice cand;
            cand.member_indices = comp;
            std::ostringstream sig;
            sig << "FREE:N=" << comp.size();
            for (std::size_t r = 0; r < comp.size(); ++r) {
                const int u = comp[r];
                sig << ";V" << r << "="
                    << part_type_descriptor(g.parts[static_cast<std::size_t>(u)], global_rails);
                std::string base =
                    to_lower_ascii(refdes_alpha_prefix(g.parts[static_cast<std::size_t>(u)].ref));
                if (base.empty()) base = "part";
                cand.role_names.push_back(base + "_" + std::to_string(r));
            }
            cand.signature = sig.str();
            all_candidates.push_back(std::move(cand));
        }
    }

    // Group candidates by isomorphism signature.
    std::map<std::string, std::vector<CandidateSlice>> by_sig;
    for (auto& c : all_candidates) {
        by_sig[c.signature].push_back(std::move(c));
    }

    std::vector<FloorplanChannelArray> arrays;
    std::set<int> used_parts;
    int array_idx = 0;

    // Sort groups deterministically: larger channel count first, then larger slice size, then signature.
    std::vector<std::string> sig_order;
    sig_order.reserve(by_sig.size());
    for (const auto& [s, vec] : by_sig) {
        (void)vec;
        sig_order.push_back(s);
    }
    std::sort(sig_order.begin(), sig_order.end(), [&](const std::string& a, const std::string& b) {
        const auto& va = by_sig[a];
        const auto& vb = by_sig[b];
        if (va.size() != vb.size()) return va.size() > vb.size();
        const std::size_t sa = va.empty() ? 0u : va.front().member_indices.size();
        const std::size_t sb = vb.empty() ? 0u : vb.front().member_indices.size();
        if (sa != sb) return sa > sb;
        return a < b;
    });

    for (const std::string& sig : sig_order) {
        auto& group = by_sig[sig];
        // Sort slices deterministically by (anchor_ref, anchor_pin, role0_ref).
        std::sort(group.begin(), group.end(), [&](const CandidateSlice& a, const CandidateSlice& b) {
            if (a.anchor_ref != b.anchor_ref) return natural_less(a.anchor_ref, b.anchor_ref);
            if (a.anchor_pin != b.anchor_pin) return natural_less(a.anchor_pin, b.anchor_pin);
            const std::string& ra = g.parts[static_cast<std::size_t>(a.member_indices.front())].ref;
            const std::string& rb = g.parts[static_cast<std::size_t>(b.member_indices.front())].ref;
            return natural_less(ra, rb);
        });

        // Filter to pairwise vertex-disjoint slices not already claimed by an earlier array.
        std::vector<CandidateSlice> disjoint;
        for (const auto& c : group) {
            bool conflict = false;
            for (int u : c.member_indices) {
                if (used_parts.count(u) > 0) {
                    conflict = true;
                    break;
                }
            }
            if (!conflict) {
                disjoint.push_back(c);
                for (int u : c.member_indices) used_parts.insert(u);
            }
        }
        if (static_cast<int>(disjoint.size()) < min_ch) {
            // Release parts if below threshold.
            for (const auto& c : disjoint) {
                for (int u : c.member_indices) used_parts.erase(u);
            }
            continue;
        }

        const int num_roles = static_cast<int>(disjoint.front().member_indices.size());
        const double rot_deg = normalize_angle_deg(options.default_rotation_deg);
        const bool swapped_axes =
            (std::abs(rot_deg - 90.0) < 1e-6 || std::abs(rot_deg - 270.0) < 1e-6);

        // Compute max rotated courtyard dimensions per role across all slices.
        std::vector<double> role_w(static_cast<std::size_t>(num_roles), 0.0);
        std::vector<double> role_h(static_cast<std::size_t>(num_roles), 0.0);
        for (const auto& sl : disjoint) {
            for (int r = 0; r < num_roles; ++r) {
                const auto& p = g.parts[static_cast<std::size_t>(sl.member_indices[static_cast<std::size_t>(r)])];
                const double w = swapped_axes ? p.cw_h_um : p.cw_w_um;
                const double h = swapped_axes ? p.cw_w_um : p.cw_h_um;
                role_w[static_cast<std::size_t>(r)] = std::max(role_w[static_cast<std::size_t>(r)], w);
                role_h[static_cast<std::size_t>(r)] = std::max(role_h[static_cast<std::size_t>(r)], h);
            }
        }

        const double grid = std::max(50.0, options.grid_um);
        const double spacing = std::max(250.0, options.member_spacing_um);
        const double dir_y = options.stack_roles_negative_y ? -1.0 : 1.0;

        FloorplanChannelArray arr;
        arr.name = "channel_array_" + std::to_string(array_idx++);
        arr.mode = options.default_mode;
        arr.layout = options.default_layout;
        arr.columns = options.default_columns;
        arr.anchor_ref = disjoint.front().anchor_ref;
        arr.min_channels = min_ch;

        double cur_y = 0.0;
        double max_slice_w = 0.0;
        double slice_y_min = 0.0;
        double slice_y_max = 0.0;
        for (int r = 0; r < num_roles; ++r) {
            if (r > 0) {
                const double step =
                    ceil_to_grid(0.5 * role_h[static_cast<std::size_t>(r - 1)] +
                                     0.5 * role_h[static_cast<std::size_t>(r)] + spacing,
                                 grid);
                cur_y += dir_y * step;
            }
            ChannelArrayMemberRole role;
            role.role = disjoint.front().role_names[static_cast<std::size_t>(r)];
            role.offset_um = {0.0, cur_y};
            role.rotation_deg = rot_deg;
            role.side = ChannelArraySide::Any;
            arr.roles.push_back(std::move(role));

            max_slice_w = std::max(max_slice_w, role_w[static_cast<std::size_t>(r)]);
            slice_y_min = std::min(slice_y_min, cur_y - 0.5 * role_h[static_cast<std::size_t>(r)]);
            slice_y_max = std::max(slice_y_max, cur_y + 0.5 * role_h[static_cast<std::size_t>(r)]);
        }

        arr.pitch_x_um = (options.default_pitch_x_um > kEps)
                             ? options.default_pitch_x_um
                             : ceil_to_grid(max_slice_w + spacing, grid);
        if (arr.layout == ChannelArrayLayout::Grid) {
            const double slice_h = slice_y_max - slice_y_min;
            arr.pitch_y_um = (options.default_pitch_y_um > kEps)
                                 ? options.default_pitch_y_um
                                 : ceil_to_grid(slice_h + spacing, grid);
        } else {
            arr.pitch_y_um = 0.0;
        }

        for (int k = 0; k < static_cast<int>(disjoint.size()); ++k) {
            ChannelArraySlice sl;
            sl.channel_index = k;
            sl.anchor_ref = disjoint[static_cast<std::size_t>(k)].anchor_ref;
            sl.anchor_pin = disjoint[static_cast<std::size_t>(k)].anchor_pin;
            for (int u : disjoint[static_cast<std::size_t>(k)].member_indices) {
                sl.refs.push_back(g.parts[static_cast<std::size_t>(u)].ref);
            }
            arr.slices.push_back(std::move(sl));
        }

        arrays.push_back(std::move(arr));
    }

    return arrays;
}

// ---------------------------------------------------------------------------
// Geometry helpers for macro legalization (consistent with src/placer.cpp)
// ---------------------------------------------------------------------------

std::vector<Vec2> box_to_polygon(const Box& b) {
    return {{b.x0, b.y0}, {b.x1, b.y0}, {b.x1, b.y1}, {b.x0, b.y1}};
}

std::vector<Vec2> keepout_polygon(const PlacerKeepout& ko) {
    if (ko.polygon_um.size() >= 3) return ko.polygon_um;
    return box_to_polygon(ko.box_um);
}

bool point_inside_or_on_polygon(Vec2 p, const std::vector<Vec2>& poly) {
    return point_in_polygon(p, poly) || dist_point_polyline_closed(p, poly) <= kEps;
}

bool pad_inside_polygon(Vec2 center, double radius, const std::vector<Vec2>& poly) {
    if (!point_in_polygon(center, poly)) return false;
    return dist_point_polyline_closed(center, poly) >= radius - kEps;
}

bool pad_hits_polygon(Vec2 center, double radius, const std::vector<Vec2>& poly) {
    if (point_in_polygon(center, poly)) return true;
    return dist_point_polyline_closed(center, poly) < radius - kEps;
}

bool box_inside_polygon(const Box& b, const std::vector<Vec2>& poly, double margin) {
    if (poly.size() < 3 || b.empty()) return false;
    const double w = b.x1 - b.x0;
    const double h = b.y1 - b.y0;
    const Vec2 center{0.5 * (b.x0 + b.x1), 0.5 * (b.y0 + b.y1)};
    if (!point_in_polygon(center, poly)) return false;

    const Vec2 corners[4] = {{b.x0, b.y0}, {b.x1, b.y0}, {b.x1, b.y1}, {b.x0, b.y1}};
    for (const Vec2& c : corners) {
        if (margin > kEps) {
            if (!point_in_polygon(c, poly)) return false;
            if (dist_point_polyline_closed(c, poly) < margin - kEps) return false;
        } else {
            if (!point_inside_or_on_polygon(c, poly)) return false;
        }
    }

    const double ex = std::min(1e-3, 0.05 * w);
    const double ey = std::min(1e-3, 0.05 * h);
    const Box inner{b.x0 + ex, b.y0 + ey, b.x1 - ex, b.y1 - ey};
    const Vec2 ic[4] = {
        {inner.x0, inner.y0}, {inner.x1, inner.y0}, {inner.x1, inner.y1}, {inner.x0, inner.y1}};
    for (const Vec2& c : ic) {
        if (!point_in_polygon(c, poly)) return false;
    }

    const std::size_t n = poly.size();
    for (std::size_t i = 0; i < n; ++i) {
        const Vec2& p0 = poly[i];
        const Vec2& p1 = poly[(i + 1) % n];
        if (p0.x > inner.x0 && p0.x < inner.x1 && p0.y > inner.y0 && p0.y < inner.y1) return false;
        for (int e = 0; e < 4; ++e) {
            const Vec2& a = ic[e];
            const Vec2& d = ic[(e + 1) % 4];
            if (segments_intersect(a, d, p0, p1)) return false;
            if (margin > kEps) {
                const Vec2& oa = corners[e];
                const Vec2& od = corners[(e + 1) % 4];
                if (dist_segment_segment(oa, od, p0, p1) < margin - kEps) return false;
            }
        }
    }
    return true;
}

bool box_intersects_polygon(const Box& b, const std::vector<Vec2>& poly) {
    if (poly.size() < 3 || b.empty()) return false;
    Box pb;
    for (const Vec2& p : poly) pb.add(p);
    if (b.x1 <= pb.x0 + kEps || b.x0 >= pb.x1 - kEps ||
        b.y1 <= pb.y0 + kEps || b.y0 >= pb.y1 - kEps) {
        return false;
    }
    const double w = b.x1 - b.x0;
    const double h = b.y1 - b.y0;
    const double ex = std::min(1e-3, 0.05 * w);
    const double ey = std::min(1e-3, 0.05 * h);
    const Box inner{b.x0 + ex, b.y0 + ey, b.x1 - ex, b.y1 - ey};
    const Vec2 center{0.5 * (b.x0 + b.x1), 0.5 * (b.y0 + b.y1)};
    if (point_in_polygon(center, poly)) return true;
    const Vec2 ic[4] = {
        {inner.x0, inner.y0}, {inner.x1, inner.y0}, {inner.x1, inner.y1}, {inner.x0, inner.y1}};
    for (const Vec2& c : ic) {
        if (point_in_polygon(c, poly)) return true;
    }
    const std::size_t n = poly.size();
    for (std::size_t i = 0; i < n; ++i) {
        const Vec2& p0 = poly[i];
        const Vec2& p1 = poly[(i + 1) % n];
        if (p0.x > inner.x0 && p0.x < inner.x1 && p0.y > inner.y0 && p0.y < inner.y1) return true;
        for (int e = 0; e < 4; ++e) {
            if (segments_intersect(ic[e], ic[(e + 1) % 4], p0, p1)) return true;
        }
    }
    return false;
}

double box_box_distance(const Box& a, const Box& b) {
    const double dx = std::max(0.0, std::max(a.x0 - b.x1, b.x0 - a.x1));
    const double dy = std::max(0.0, std::max(a.y0 - b.y1, b.y0 - a.y1));
    return std::sqrt(dx * dx + dy * dy);
}

bool boxes_strictly_overlap(const Box& a, const Box& b) {
    const double ox = std::min(a.x1, b.x1) - std::max(a.x0, b.x0);
    const double oy = std::min(a.y1, b.y1) - std::max(a.y0, b.y0);
    return ox > kEps && oy > kEps;
}

bool boxes_violate_margin(const Box& a, const Box& b, double margin) {
    if (margin < 0.0) return false;  // A board rule permits an overlap.
    if (boxes_strictly_overlap(a, b)) return true;
    if (margin > kEps) return box_box_distance(a, b) < margin - kEps;
    return false;
}

bool box_inside_box(const Box& inner, const Box& outer) {
    return inner.x0 >= outer.x0 - kEps && inner.x1 <= outer.x1 + kEps &&
           inner.y0 >= outer.y0 - kEps && inner.y1 <= outer.y1 + kEps;
}

bool part_has_through_hole(const PlacerPart& part) {
    for (const auto& pin : part.pins) {
        if (pin.through_hole) return true;
    }
    return false;
}

bool parts_share_side(const PlacerPart& a, const PlacerPart& b) {
    if (a.side == b.side) return true;
    return part_has_through_hole(a) || part_has_through_hole(b);
}

// A courtyard or a pad in a cutout of the keepout does not hit it.
bool box_hits_keepout(const Box& b, const PlacerKeepout& ko, const std::vector<Vec2>& poly) {
    return box_intersects_polygon(b, poly) &&
           std::none_of(ko.cutouts_um.begin(), ko.cutouts_um.end(),
                        [&](const auto& ring) { return box_inside_polygon(b, ring, 0.0); });
}

bool pad_hits_keepout(Vec2 center, double radius, const PlacerKeepout& ko, const std::vector<Vec2>& poly) {
    return pad_hits_polygon(center, radius, poly) &&
           std::none_of(ko.cutouts_um.begin(), ko.cutouts_um.end(),
                        [&](const auto& ring) { return pad_inside_polygon(center, radius, ring); });
}

bool keepout_applies_to_part(const PlacerKeepout& ko, const PlacerPart& part) {
    if (ko.kind == PlacerKeepoutKind::Cutout) return true;
    if (ko.side == PlacerSidePreference::Any) return true;
    if (part_has_through_hole(part)) return true;
    if (ko.side == PlacerSidePreference::Front) return part.side == PlacerSide::Front;
    return part.side == PlacerSide::Back;
}

PlacerSide resolve_slot_side(ChannelArraySide req, const PlacerPart& part,
                             const PlacerOptions& options) {
    if (!options.allow_side_flip || !part.allow_side_flip) return part.side;
    if (req == ChannelArraySide::Front) return PlacerSide::Front;
    if (req == ChannelArraySide::Back) return PlacerSide::Back;
    return part.side;
}

std::string hard_slot_error(const PlacerPart& part, const ResolvedChannelSlot& slot,
                            const PlacerOptions& options) {
    const auto side = resolve_slot_side(slot.side, part, options);
    if ((slot.side == ChannelArraySide::Front && side != PlacerSide::Front) ||
        (slot.side == ChannelArraySide::Back && side != PlacerSide::Back)) {
        return "part '" + part.ref + "' cannot change side";
    }
    const auto& rotations = part.allowed_rotations_deg;
    if (!rotations.empty() && std::none_of(rotations.begin(), rotations.end(), [&](int angle) {
            return angular_diff_deg(angle, slot.rotation_deg) < kEps;
        })) {
        return "part '" + part.ref + "' does not permit the requested rotation";
    }
    return {};
}

Box compute_macro_relative_bbox(const PlacerBoard& board, const ResolvedChannelArray& arr,
                                const PlacerOptions& options,
                                const PlacerIdentityTable& ids) {
    Box rel;
    for (const auto& slot : arr.slots) {
        const PartMatch m = resolve_part_selector(ids, slot.ref);
        if (m.kind != PartMatchKind::Unique) continue;
        PlacerPart tmp = board.parts[m.index];
        tmp.pos_um = slot.local_slot_offset_um;
        tmp.angle_deg = slot.rotation_deg;
        tmp.side = resolve_slot_side(slot.side, tmp, options);
        rel.add(placer_part_courtyard_world(tmp));
        for (const auto& pin : tmp.pins) {
            const Vec2 wp = placer_part_pin_world(tmp, pin);
            rel.add(Box{wp.x - pin.pad_radius_um, wp.y - pin.pad_radius_um,
                        wp.x + pin.pad_radius_um, wp.y + pin.pad_radius_um});
        }
    }
    return rel;
}

double compute_array_incident_hpwl(const PlacerBoard& board,
                                   const std::set<std::size_t>& array_part_indices) {
    std::map<std::string, double> net_weight;
    for (const auto& net : board.nets) {
        net_weight[net.name] = net.weight;
    }
    std::set<std::string> touched_nets;
    for (std::size_t pi = 0; pi < board.parts.size(); ++pi) {
        if (array_part_indices.count(pi) == 0) continue;
        for (const auto& pin : board.parts[pi].pins) {
            if (!pin.net_name.empty()) touched_nets.insert(pin.net_name);
        }
    }
    std::map<std::string, Box> net_bb;
    for (const auto& part : board.parts) {
        for (const auto& pin : part.pins) {
            if (touched_nets.count(pin.net_name) == 0) continue;
            net_bb[pin.net_name].add(placer_part_pin_world(part, pin));
        }
    }
    double total = 0.0;
    for (const auto& [nname, bb] : net_bb) {
        if (bb.empty()) continue;
        const auto wit = net_weight.find(nname);
        const double w = (wit != net_weight.end()) ? wit->second : 1.0;
        if (w <= 0.0) continue;
        total += w * ((bb.x1 - bb.x0) + (bb.y1 - bb.y0));
    }
    return total;
}

}  // namespace

// ---------------------------------------------------------------------------
// Enum helpers
// ---------------------------------------------------------------------------

const char* channel_array_mode_name(ChannelArrayMode mode) {
    switch (mode) {
        case ChannelArrayMode::Free: return "free";
        case ChannelArrayMode::Soft: return "soft";
        case ChannelArrayMode::Hard: return "hard";
    }
    return "hard";
}

std::optional<ChannelArrayMode> parse_channel_array_mode(std::string_view text) {
    if (text == "free") return ChannelArrayMode::Free;
    if (text == "soft") return ChannelArrayMode::Soft;
    if (text == "hard") return ChannelArrayMode::Hard;
    return std::nullopt;
}

const char* channel_array_layout_name(ChannelArrayLayout layout) {
    switch (layout) {
        case ChannelArrayLayout::Row: return "row";
        case ChannelArrayLayout::Grid: return "grid";
    }
    return "row";
}

std::optional<ChannelArrayLayout> parse_channel_array_layout(std::string_view text) {
    if (text == "row") return ChannelArrayLayout::Row;
    if (text == "grid") return ChannelArrayLayout::Grid;
    return std::nullopt;
}

const char* channel_array_side_name(ChannelArraySide side) {
    switch (side) {
        case ChannelArraySide::Any: return "any";
        case ChannelArraySide::Front: return "front";
        case ChannelArraySide::Back: return "back";
    }
    return "any";
}

std::optional<ChannelArraySide> parse_channel_array_side(std::string_view text) {
    if (text == "any") return ChannelArraySide::Any;
    if (text == "front") return ChannelArraySide::Front;
    if (text == "back") return ChannelArraySide::Back;
    return std::nullopt;
}

// ---------------------------------------------------------------------------
// Public discovery entry points
// ---------------------------------------------------------------------------

std::vector<FloorplanChannelArray> discover_channel_arrays(
    const PlacerBoard& board, const ChannelArrayDiscoverOptions& options) {
    return discover_from_graph(build_discovery_graph(board), options);
}

std::vector<FloorplanChannelArray> discover_channel_arrays(
    const InferBoard& board, const ChannelArrayDiscoverOptions& options) {
    return discover_from_graph(build_discovery_graph(board), options);
}

std::vector<FloorplanChannelArray> discover_channel_arrays(
    const PlacementBoard& board, const ChannelArrayDiscoverOptions& options) {
    return discover_from_graph(build_discovery_graph(board), options);
}

// ---------------------------------------------------------------------------
// Validation and resolution
// ---------------------------------------------------------------------------

bool validate_channel_arrays(const std::vector<FloorplanChannelArray>& arrays,
                             std::string* error) {
    auto fail = [&](const std::string& msg) {
        if (error) *error = msg;
        return false;
    };
    std::set<std::string> names;
    std::set<std::string> global_refs;
    for (const auto& arr : arrays) {
        if (arr.name.empty()) return fail("channel_array has empty name");
        if (!names.insert(arr.name).second) {
            return fail("duplicate channel_array name '" + arr.name + "'");
        }
        if (arr.columns < 0) {
            return fail("channel_array '" + arr.name + "' has negative columns");
        }
        if (!std::isfinite(arr.pitch_x_um) || arr.pitch_x_um < 0.0) {
            return fail("channel_array '" + arr.name + "' has invalid pitch_x_um");
        }
        if (!std::isfinite(arr.pitch_y_um) || arr.pitch_y_um < 0.0) {
            return fail("channel_array '" + arr.name + "' has invalid pitch_y_um");
        }
        if (!std::isfinite(arr.soft_weight) || arr.soft_weight < 0.0) {
            return fail("channel_array '" + arr.name + "' has invalid soft_weight");
        }
        if (arr.origin_um && (!std::isfinite(arr.origin_um->x) || !std::isfinite(arr.origin_um->y))) {
            return fail("channel_array '" + arr.name + "' has non-finite origin_um");
        }
        if (arr.min_channels < 2) {
            return fail("channel_array '" + arr.name + "' requires min_channels >= 2");
        }
        if (!arr.auto_discover && arr.slices.empty()) {
            return fail("channel_array '" + arr.name +
                        "' requires non-empty slices when auto_discover is false");
        }
        if (!arr.slices.empty() && arr.roles.empty()) {
            return fail("channel_array '" + arr.name + "' requires non-empty roles for slices");
        }
        std::set<std::string> role_names;
        for (const auto& role : arr.roles) {
            if (role.role.empty()) {
                return fail("channel_array '" + arr.name + "' has role with empty name");
            }
            if (!role_names.insert(role.role).second) {
                return fail("channel_array '" + arr.name + "' has duplicate role '" + role.role + "'");
            }
            if (!std::isfinite(role.offset_um.x) || !std::isfinite(role.offset_um.y)) {
                return fail("channel_array '" + arr.name + "' role '" + role.role +
                            "' has non-finite offset_um");
            }
            if (!std::isfinite(role.rotation_deg) || !is_quarter_turn(role.rotation_deg)) {
                return fail("channel_array '" + arr.name + "' role '" + role.role +
                            "' rotation_deg must be a quarter turn (0, 90, 180, 270)");
            }
        }
        for (std::size_t si = 0; si < arr.slices.size(); ++si) {
            const auto& sl = arr.slices[si];
            if (sl.refs.size() != arr.roles.size()) {
                return fail("channel_array '" + arr.name + "' slice " + std::to_string(si) +
                            " ref count does not match roles count");
            }
            for (const auto& ref : sl.refs) {
                if (ref.empty()) {
                    return fail("channel_array '" + arr.name + "' contains empty refdes");
                }
                if (!global_refs.insert(ref).second) {
                    return fail("part '" + ref + "' appears more than once across channel_arrays");
                }
            }
        }
    }
    return true;
}

bool resolve_channel_arrays(const PlacerBoard& board, const FloorplanSpec& floorplan,
                            const PlacerOptions& options,
                            std::vector<ResolvedChannelArray>& out,
                            std::string* error) {
    out.clear();
    auto fail = [&](const std::string& msg) {
        if (error) *error = msg;
        return false;
    };
    if (floorplan.channel_arrays.empty()) return true;
    if (!validate_channel_arrays(floorplan.channel_arrays, error)) return false;

    const PlacerIdentityTable ids = resolve_placer_identities(board);

    const double grid = (options.placement_grid_um > kEps) ? options.placement_grid_um : 250.0;
    const double margin = std::max(0.0, options.courtyard_margin_um);
    std::set<std::size_t> claimed_parts;

    // Sort specs canonically by name for deterministic resolution order.
    std::vector<std::size_t> order(floorplan.channel_arrays.size());
    std::iota(order.begin(), order.end(), 0);
    std::sort(order.begin(), order.end(), [&](std::size_t a, std::size_t b) {
        return floorplan.channel_arrays[a].name < floorplan.channel_arrays[b].name;
    });

    for (std::size_t idx : order) {
        const auto& spec = floorplan.channel_arrays[idx];
        ResolvedChannelArray res;
        res.name = spec.name;
        res.mode = options.channel_array_mode_override.value_or(spec.mode);
        res.layout = spec.layout;
        res.soft_weight = spec.soft_weight;
        res.requested_origin_um = spec.origin_um;

        std::vector<ChannelArrayMemberRole> roles = spec.roles;
        std::vector<ChannelArraySlice> slices = spec.slices;

        if (spec.auto_discover && slices.empty()) {
            res.discovered = true;
            ChannelArrayDiscoverOptions dopt;
            dopt.min_channels = spec.min_channels;
            dopt.anchor_ref = spec.anchor_ref;
            dopt.default_mode = res.mode;
            dopt.default_layout = spec.layout;
            dopt.default_columns = spec.columns;
            dopt.default_pitch_x_um = spec.pitch_x_um;
            dopt.default_pitch_y_um = spec.pitch_y_um;
            const double widest = board.rules ? board.rules->widest_gap_um() : 0.0;
            dopt.member_spacing_um = std::max(250.0, std::max(margin, widest) + grid);
            dopt.grid_um = grid;
            if (!spec.roles.empty()) {
                dopt.default_rotation_deg = spec.roles.front().rotation_deg;
            }
            auto discovered = discover_channel_arrays(board, dopt);
            if (discovered.empty()) {
                return fail("channel_array '" + spec.name +
                            "' auto_discover found no repeated channel slices");
            }
            const auto& chosen = discovered.front();
            slices = chosen.slices;
            if (roles.empty()) {
                roles = chosen.roles;
            } else if (roles.size() != chosen.roles.size()) {
                return fail("channel_array '" + spec.name + "' declared " +
                            std::to_string(roles.size()) +
                            " role(s), but auto_discover found slices with " +
                            std::to_string(chosen.roles.size()) + " member(s)");
            }
        }

        // Verify all slice refs exist on the board and are not duplicated across arrays.
        bool skip_ambiguous = false;
        for (const auto& sl : slices) {
            for (const auto& ref : sl.refs) {
                const PartMatch m = resolve_part_selector(ids, ref);
                if (m.kind == PartMatchKind::Ambiguous) {
                    skip_ambiguous = true;
                    break;
                }
                if (m.kind == PartMatchKind::NotFound) {
                    return fail("channel_array '" + spec.name + "' references unknown part '" +
                                ref + "'");
                }
                if (!claimed_parts.insert(m.index).second) {
                    return fail("part '" + ref + "' claimed by multiple channel_arrays");
                }
                if (res.mode == ChannelArrayMode::Hard && board.parts[m.index].locked) {
                    return fail("channel_array '" + spec.name + "' hard mode cannot move locked part '" +
                                ref + "'");
                }
            }
            if (skip_ambiguous) break;
        }
        if (skip_ambiguous) continue;

        // Canonicalize slice order by channel_index (tie-break by primary ref).
        std::stable_sort(slices.begin(), slices.end(),
                         [](const ChannelArraySlice& a, const ChannelArraySlice& b) {
                             if (a.channel_index != b.channel_index) {
                                 return a.channel_index < b.channel_index;
                             }
                             if (!a.refs.empty() && !b.refs.empty()) {
                                 return natural_less(a.refs.front(), b.refs.front());
                             }
                             return false;
                         });

        const int n_ch = static_cast<int>(slices.size());
        const int n_roles = static_cast<int>(roles.size());
        res.channel_count = n_ch;
        res.roles_per_channel = n_roles;
        if (spec.layout == ChannelArrayLayout::Row) {
            res.columns = n_ch;
            res.rows = (n_ch > 0) ? 1 : 0;
        } else {
            res.columns = (spec.columns > 0)
                              ? spec.columns
                              : std::max(1, static_cast<int>(std::ceil(std::sqrt(
                                                static_cast<double>(n_ch)))));
            res.rows = (n_ch + res.columns - 1) / res.columns;
        }

        // Compute slice relative bbox to derive automatic pitch when pitch <= 0.
        Box slice_rel_bb;
        double slice_gap = margin;
        for (int k = 0; k < n_ch; ++k) {
            for (int r = 0; r < n_roles; ++r) {
                const auto& ref = slices[static_cast<std::size_t>(k)].refs[static_cast<std::size_t>(r)];
                const PartMatch m = resolve_part_selector(ids, ref);
                PlacerPart tmp = board.parts[m.index];
                tmp.pos_um = roles[static_cast<std::size_t>(r)].offset_um;
                tmp.angle_deg = normalize_angle_deg(roles[static_cast<std::size_t>(r)].rotation_deg);
                tmp.side = resolve_slot_side(roles[static_cast<std::size_t>(r)].side, tmp, options);
                slice_rel_bb.add(placer_part_courtyard_world(tmp));
                if (board.rules) slice_gap = std::max(slice_gap, board.rules->widest_gap_um(tmp.rule_class));
            }
        }
        const double auto_px =
            ceil_to_grid((slice_rel_bb.x1 - slice_rel_bb.x0) + slice_gap + grid, grid);
        const double auto_py =
            ceil_to_grid((slice_rel_bb.y1 - slice_rel_bb.y0) + slice_gap + grid, grid);

        res.pitch_x_um = (spec.pitch_x_um > kEps) ? spec.pitch_x_um : auto_px;
        res.pitch_y_um = (spec.layout == ChannelArrayLayout::Grid)
                             ? ((spec.pitch_y_um > kEps) ? spec.pitch_y_um : auto_py)
                             : 0.0;

        res.roles = std::move(roles);
        res.slices = std::move(slices);
        res.slots.reserve(static_cast<std::size_t>(n_ch) * static_cast<std::size_t>(n_roles));
        for (int k = 0; k < n_ch; ++k) {
            const int col = (res.columns > 0) ? (k % res.columns) : k;
            const int row = (res.columns > 0) ? (k / res.columns) : 0;
            for (int r = 0; r < n_roles; ++r) {
                ResolvedChannelSlot slot;
                slot.channel_index = k;
                slot.row = row;
                slot.col = col;
                slot.role_index = r;
                slot.ref = res.slices[static_cast<std::size_t>(k)].refs[static_cast<std::size_t>(r)];
                slot.local_slot_offset_um = {
                    static_cast<double>(col) * res.pitch_x_um +
                        res.roles[static_cast<std::size_t>(r)].offset_um.x,
                    static_cast<double>(row) * res.pitch_y_um +
                        res.roles[static_cast<std::size_t>(r)].offset_um.y,
                };
                slot.rotation_deg =
                    normalize_angle_deg(res.roles[static_cast<std::size_t>(r)].rotation_deg);
                slot.side = res.roles[static_cast<std::size_t>(r)].side;
                if (res.mode == ChannelArrayMode::Hard) {
                    const PartMatch m = resolve_part_selector(ids, slot.ref);
                    const auto& part = board.parts[m.index];
                    const auto reason = hard_slot_error(part, slot, options);
                    if (!reason.empty()) return fail("channel_array '" + res.name + "': " + reason);
                }
                res.slots.push_back(std::move(slot));
            }
        }

        res.resolved_origin_um = compute_channel_array_default_origin(board, res, options);
        out.push_back(std::move(res));
    }
    return true;
}

Vec2 compute_channel_array_default_origin(const PlacerBoard& board,
                                          const ResolvedChannelArray& arr,
                                          const PlacerOptions& options) {
    if (arr.requested_origin_um) return *arr.requested_origin_um;
    const Box ob = board.outline_bbox();
    if (ob.empty() || arr.slots.empty()) return {0.0, 0.0};

    const PlacerIdentityTable ids = resolve_placer_identities(board);

    const Box rel_bb = compute_macro_relative_bbox(board, arr, options, ids);
    const double grid = (options.placement_grid_um > kEps) ? options.placement_grid_um : 250.0;
    const double edge = std::max(0.0, options.outline_margin_um);

    const double min_ox = ob.x0 + edge - rel_bb.x0;
    const double max_ox = ob.x1 - edge - rel_bb.x1;
    const double min_oy = ob.y0 + edge - rel_bb.y0;
    const double max_oy = ob.y1 - edge - rel_bb.y1;

    // Default target: center the macro inside the board outline, or use mean implied origin
    // of on-board array members if global placement has already positioned them inside outline.
    Vec2 desired{0.5 * (min_ox + max_ox), 0.5 * (min_oy + max_oy)};
    double sx = 0.0, sy = 0.0;
    int on_board_cnt = 0;
    for (const auto& slot : arr.slots) {
        const PartMatch m = resolve_part_selector(ids, slot.ref);
        if (m.kind != PartMatchKind::Unique) continue;
        const auto& p = board.parts[m.index];
        if (ob.contains(p.pos_um)) {
            sx += p.pos_um.x - slot.local_slot_offset_um.x;
            sy += p.pos_um.y - slot.local_slot_offset_um.y;
            ++on_board_cnt;
        }
    }
    if (on_board_cnt == static_cast<int>(arr.slots.size()) && on_board_cnt > 0) {
        desired = {sx / static_cast<double>(on_board_cnt), sy / static_cast<double>(on_board_cnt)};
    }

    if (min_ox <= max_ox) {
        desired.x = std::clamp(desired.x, min_ox, max_ox);
    } else {
        desired.x = 0.5 * (min_ox + max_ox);
    }
    if (min_oy <= max_oy) {
        desired.y = std::clamp(desired.y, min_oy, max_oy);
    } else {
        desired.y = 0.5 * (min_oy + max_oy);
    }
    desired.x = snap_to_grid(desired.x, grid);
    desired.y = snap_to_grid(desired.y, grid);
    if (min_ox <= max_ox) desired.x = std::clamp(desired.x, min_ox, max_ox);
    if (min_oy <= max_oy) desired.y = std::clamp(desired.y, min_oy, max_oy);
    return desired;
}

// ---------------------------------------------------------------------------
// Hard pitch- and rotation-locked macro legalizer
// ---------------------------------------------------------------------------

bool legalize_hard_channel_array(PlacerBoard& board, const FloorplanSpec& floorplan,
                                 const PlacerOptions& options,
                                 ResolvedChannelArray& arr,
                                 const std::vector<std::string>& already_active_refs,
                                 std::string* error) {
    auto fail = [&](const std::string& msg) {
        if (error) *error = msg;
        return false;
    };
    if (arr.slots.empty()) return true;

    const PlacerIdentityTable ids = resolve_placer_identities(board);

    std::set<std::size_t> array_part_indices;
    std::vector<int> slot_part_indices(arr.slots.size(), -1);
    for (std::size_t i = 0; i < arr.slots.size(); ++i) {
        const PartMatch m = resolve_part_selector(ids, arr.slots[i].ref);
        if (m.kind != PartMatchKind::Unique) {
            return fail("channel_array '" + arr.name + "' missing part '" + arr.slots[i].ref + "'");
        }
        const auto& part = board.parts[m.index];
        const auto reason = hard_slot_error(part, arr.slots[i], options);
        if (!reason.empty()) return fail("channel_array '" + arr.name + "': " + reason);
        slot_part_indices[i] = static_cast<int>(m.index);
        array_part_indices.insert(m.index);
    }

    // Collect already-active obstacle part indices (excluding parts inside this array).
    std::vector<int> active_indices;
    for (const auto& r : already_active_refs) {
        const PartMatch m = resolve_part_selector(ids, r);
        if (m.kind == PartMatchKind::Unique) {
            if (array_part_indices.count(m.index) == 0) {
                active_indices.push_back(static_cast<int>(m.index));
            }
        } else if (m.kind == PartMatchKind::Ambiguous) {
            for (std::size_t idx : m.matches) {
                if (array_part_indices.count(idx) == 0) {
                    active_indices.push_back(static_cast<int>(idx));
                }
            }
        }
    }
    std::sort(active_indices.begin(), active_indices.end());
    active_indices.erase(std::unique(active_indices.begin(), active_indices.end()),
                         active_indices.end());

    // Precompute net clearances.
    std::map<std::string, double> net_clr;
    for (const auto& net : board.nets) {
        if (net.min_clearance_um > 0.0) net_clr[net.name] = net.min_clearance_um;
    }

    // Precompute block membership for hard fences & hard keep_away (indexed by board part index).
    std::vector<std::set<std::size_t>> block_members(floorplan.blocks.size());
    std::map<std::string, std::size_t> block_name_to_idx;
    for (std::size_t bi = 0; bi < floorplan.blocks.size(); ++bi) {
        const auto& blk = floorplan.blocks[bi];
        block_name_to_idx[blk.name] = bi;
        for (const auto& r : blk.refs) {
            const PartMatch m = resolve_part_selector(ids, r);
            if (m.kind == PartMatchKind::Unique) block_members[bi].insert(m.index);
        }
        for (std::size_t pi = 0; pi < board.parts.size(); ++pi) {
            const auto& part = board.parts[pi];
            bool match = block_members[bi].count(pi) > 0;
            if (!match && !part.ref.empty()) {
                for (const auto& g : blk.ref_globs) {
                    if (glob_match(g, part.ref, false)) {
                        match = true;
                        break;
                    }
                }
            }
            if (!match && !part.sheet_name.empty()) {
                for (const auto& sh : blk.sheet_names) {
                    if (glob_match(sh, part.sheet_name, false)) {
                        match = true;
                        break;
                    }
                }
            }
            if (!match) {
                for (const auto& gn : blk.group_names) {
                    for (const auto& pg : part.group_names) {
                        if (glob_match(gn, pg, false)) {
                            match = true;
                            break;
                        }
                    }
                    if (match) break;
                }
            }
            if (match) block_members[bi].insert(pi);
        }
    }

    // Save current poses in case legalization fails.
    struct SavedPose {
        Vec2 pos;
        double ang = 0.0;
        PlacerSide side = PlacerSide::Front;
    };
    std::vector<SavedPose> saved(arr.slots.size());
    for (std::size_t i = 0; i < arr.slots.size(); ++i) {
        const auto& p = board.parts[static_cast<std::size_t>(slot_part_indices[i])];
        saved[i] = {p.pos_um, p.angle_deg, p.side};
    }

    auto apply_origin = [&](Vec2 origin) {
        for (std::size_t i = 0; i < arr.slots.size(); ++i) {
            auto& p = board.parts[static_cast<std::size_t>(slot_part_indices[i])];
            p.pos_um = origin + arr.slots[i].local_slot_offset_um;
            p.angle_deg = arr.slots[i].rotation_deg;
            p.side = resolve_slot_side(arr.slots[i].side, p, options);
        }
    };
    auto restore_saved = [&]() {
        for (std::size_t i = 0; i < arr.slots.size(); ++i) {
            auto& p = board.parts[static_cast<std::size_t>(slot_part_indices[i])];
            p.pos_um = saved[i].pos;
            p.angle_deg = saved[i].ang;
            p.side = saved[i].side;
        }
    };

    auto hits_keepout = [](const PlacerPart& part, const Box& cw, const std::vector<Box>& keepouts) {
        for (const Box& ko : keepouts) {
            if (boxes_strictly_overlap(cw, ko)) return true;
            const auto poly = box_to_polygon(ko);
            for (const auto& pin : part.pins) {
                if (pad_hits_polygon(placer_part_pin_world(part, pin), pin.pad_radius_um, poly)) {
                    return true;
                }
            }
        }
        return false;
    };
    auto pair_conflict = [&](std::size_t part_idx, const PlacerPart& part, const Box& cw,
                             const std::vector<Box>& part_kos, std::size_t other_idx,
                             const PlacerPart& other) -> const char* {
        const Box other_cw = placer_part_courtyard_world(other);
        if (parts_share_side(part, other)) {
            if (boxes_violate_margin(cw, other_cw, placer_pair_gap_um(board, part, other, options))) {
                return "courtyard margin";
            }
            if (hits_keepout(part, cw, placer_part_keepouts_world(other)) ||
                hits_keepout(other, other_cw, part_kos)) {
                return "local keepout";
            }
            if (!net_clr.empty()) {
                for (const auto& p1 : part.pins) {
                    if (p1.net_name.empty()) continue;
                    const auto it1 = net_clr.find(p1.net_name);
                    const double c1 = (it1 != net_clr.end()) ? it1->second : 0.0;
                    const Vec2 w1 = placer_part_pin_world(part, p1);
                    for (const auto& p2 : other.pins) {
                        if (p2.net_name.empty() || p2.net_name == p1.net_name) continue;
                        const auto it2 = net_clr.find(p2.net_name);
                        const double c2 = (it2 != net_clr.end()) ? it2->second : 0.0;
                        const double req = std::max(c1, c2);
                        if (req <= 0.0) continue;
                        const Vec2 w2 = placer_part_pin_world(other, p2);
                        if (norm(w1 - w2) - p1.pad_radius_um - p2.pad_radius_um <
                            req - kEps) {
                            return "pad clearance";
                        }
                    }
                }
            }
        }
        for (const auto& ka : floorplan.keep_away) {
            if (!ka.hard) continue;
            const auto ia = block_name_to_idx.find(ka.block_a);
            const auto ib = block_name_to_idx.find(ka.block_b);
            if (ia == block_name_to_idx.end() || ib == block_name_to_idx.end()) continue;
            const bool hit =
                (block_members[ia->second].count(part_idx) > 0 &&
                 block_members[ib->second].count(other_idx) > 0) ||
                (block_members[ib->second].count(part_idx) > 0 &&
                 block_members[ia->second].count(other_idx) > 0);
            if (hit && box_box_distance(cw, other_cw) < ka.min_distance_um - kEps) {
                return "block separation";
            }
        }
        return nullptr;
    };

    // Translation cannot change the relative positions of two slots.
    apply_origin({0.0, 0.0});
    for (std::size_t i = 0; i < arr.slots.size(); ++i) {
        const auto idx_a = static_cast<std::size_t>(slot_part_indices[i]);
        const auto& pa = board.parts[idx_a];
        const Box cw = placer_part_courtyard_world(pa);
        const auto kos = placer_part_keepouts_world(pa);
        for (std::size_t j = i + 1; j < arr.slots.size(); ++j) {
            const auto idx_b = static_cast<std::size_t>(slot_part_indices[j]);
            const auto& pb = board.parts[idx_b];
            if (const char* reason = pair_conflict(idx_a, pa, cw, kos, idx_b, pb)) {
                restore_saved();
                return fail("channel_array '" + arr.name + "' members '" + pa.ref + "' and '" +
                            pb.ref + "' violate " + reason + " (increase pitch or offset)");
            }
        }
    }

    // Helper: check full legality of every member at `origin` against board & active obstacles.
    auto is_origin_legal = [&](Vec2 origin) -> bool {
        apply_origin(origin);
        for (std::size_t i = 0; i < arr.slots.size(); ++i) {
            const auto& part = board.parts[static_cast<std::size_t>(slot_part_indices[i])];
            const Box cw = placer_part_courtyard_world(part);
            const auto part_kos = placer_part_keepouts_world(part);

            for (const auto& pin : part.pins) {
                const Vec2 wp = placer_part_pin_world(part, pin);
                if (!pad_inside_polygon(wp, pin.pad_radius_um, board.outline_um)) return false;
                for (const auto& cut : board.cutouts_um) {
                    if (pad_hits_polygon(wp, pin.pad_radius_um, cut)) return false;
                }
            }
            const double edge_rule = placer_edge_rule_um(board, part);
            if (edge_rule > 0.0 || (!part.allow_body_overhang &&
                (part.pins.empty() || options.require_courtyard_in_outline))) {
                if (!box_inside_polygon(cw, board.outline_um, std::max(options.outline_margin_um, edge_rule))) {
                    return false;
                }
            }
            for (const auto& cut : board.cutouts_um) {
                if (box_intersects_polygon(cw, cut)) return false;
                if (edge_rule > 0.0 && dist_shape_shape(Shape::polygon(box_to_polygon(cw)), Shape::polygon(cut)) <
                                           edge_rule - kEps) return false;
            }
            for (const auto& ko : board.keepouts) {
                if (!keepout_applies_to_part(ko, part)) continue;
                if (const auto hit = ko.panel_overlap(part)) {
                    if (*hit) return false;
                    continue;
                }
                const auto poly = keepout_polygon(ko);
                if (box_hits_keepout(cw, ko, poly)) return false;
                for (const auto& pin : part.pins) {
                    if (pad_hits_keepout(placer_part_pin_world(part, pin), pin.pad_radius_um, ko, poly)) {
                        return false;
                    }
                }
            }
            for (std::size_t bi = 0; bi < floorplan.blocks.size(); ++bi) {
                const auto& blk = floorplan.blocks[bi];
                if (!blk.hard_fence_um) continue;
                const Box fb = blk.hard_fence_um->to_box();
                const auto part_idx = static_cast<std::size_t>(slot_part_indices[i]);
                const bool is_mem = block_members[bi].count(part_idx) > 0;
                if (is_mem && !box_inside_box(cw, fb)) return false;
                if (!is_mem && blk.hard_fence_exclusive && boxes_strictly_overlap(cw, fb)) {
                    return false;
                }
            }
            for (int act_idx : active_indices) {
                const auto part_idx = static_cast<std::size_t>(slot_part_indices[i]);
                const auto other_idx = static_cast<std::size_t>(act_idx);
                const auto& other = board.parts[other_idx];
                if (pair_conflict(part_idx, part, cw, part_kos, other_idx, other)) return false;
            }
        }
        return true;
    };

    // 2. If explicit origin_um was given and is directly legal, accept it immediately.
    if (arr.requested_origin_um && is_origin_legal(*arr.requested_origin_um)) {
        arr.resolved_origin_um = *arr.requested_origin_um;
        return true;
    }

    // 3. Search legal origin inside feasible origin box (spiral around target + scan fallback).
    const Box ob = board.outline_bbox();
    const Box rel_bb = compute_macro_relative_bbox(board, arr, options, ids);
    const double edge = std::max(0.0, options.outline_margin_um);
    const double min_ox = ob.x0 + edge - rel_bb.x0;
    const double max_ox = ob.x1 - edge - rel_bb.x1;
    const double min_oy = ob.y0 + edge - rel_bb.y0;
    const double max_oy = ob.y1 - edge - rel_bb.y1;

    if (min_ox > max_ox + kEps || min_oy > max_oy + kEps) {
        restore_saved();
        return fail("channel_array '" + arr.name + "' exceeds board outline dimensions");
    }

    // Restore poses before computing default target origin so global-placement centroid is intact.
    restore_saved();
    const Vec2 target_origin = arr.requested_origin_um
                                   ? *arr.requested_origin_um
                                   : compute_channel_array_default_origin(board, arr, options);

    const double grid = (options.placement_grid_um > kEps) ? options.placement_grid_um : 250.0;
    const Vec2 snapped{
        std::clamp(snap_to_grid(target_origin.x, grid), min_ox, max_ox),
        std::clamp(snap_to_grid(target_origin.y, grid), min_oy, max_oy),
    };

    bool found = false;
    Vec2 best_origin{0.0, 0.0};
    double best_cost = std::numeric_limits<double>::infinity();

    auto try_origin = [&](Vec2 cand) {
        if (cand.x < min_ox - kEps || cand.x > max_ox + kEps ||
            cand.y < min_oy - kEps || cand.y > max_oy + kEps) {
            return;
        }
        if (!is_origin_legal(cand)) return;
        const double hpwl = compute_array_incident_hpwl(board, array_part_indices);
        const double disp = norm(cand - target_origin);
        const double cost = disp + 0.25 * hpwl;
        if (!found || cost + 1e-6 < best_cost ||
            (std::abs(cost - best_cost) <= 1e-6 &&
             (cand.y < best_origin.y - 1e-6 ||
              (std::abs(cand.y - best_origin.y) <= 1e-6 && cand.x < best_origin.x)))) {
            found = true;
            best_origin = cand;
            best_cost = cost;
        }
    };

    // Expanding rings around target origin.
    const std::array<double, 2> steps = {grid, std::max(grid * 4.0, 1000.0)};
    for (double step : steps) {
        const int max_ring = (step <= grid * 1.5) ? 10 : 18;
        for (int r = 0; r <= max_ring; ++r) {
            if (r == 0) {
                try_origin(snapped);
            } else {
                for (int dy = -r; dy <= r; ++dy) {
                    for (int dx = -r; dx <= r; ++dx) {
                        if (std::abs(dx) != r && std::abs(dy) != r) continue;
                        try_origin({snapped.x + static_cast<double>(dx) * step,
                                    snapped.y + static_cast<double>(dy) * step});
                    }
                }
            }
            if (found && r >= 2) break;
        }
        if (found) break;
    }

    // Whole-feasible-box grid scan fallback.
    if (!found) {
        const double span = std::max(max_ox - min_ox, max_oy - min_oy);
        const double scan = std::max(grid, snap_to_grid(std::max(grid, span / 28.0), grid));
        for (double y = min_oy; y <= max_oy + kEps; y += scan) {
            for (double x = min_ox; x <= max_ox + kEps; x += scan) {
                try_origin({std::clamp(snap_to_grid(x, grid), min_ox, max_ox),
                            std::clamp(snap_to_grid(y, grid), min_oy, max_oy)});
            }
        }
        // Also test exact boundary corners of feasible origin box.
        try_origin({min_ox, min_oy});
        try_origin({max_ox, min_oy});
        try_origin({min_ox, max_oy});
        try_origin({max_ox, max_oy});
    }

    if (!found) {
        restore_saved();
        return fail("channel_array '" + arr.name +
                    "' has no legal origin clear of obstacles, keepouts, and board edges");
    }

    apply_origin(best_origin);
    arr.resolved_origin_um = best_origin;
    return true;
}

// ---------------------------------------------------------------------------
// Alignment reporting & JSON serialization
// ---------------------------------------------------------------------------

std::vector<ChannelArrayReport> evaluate_channel_array_reports(
    const PlacerBoard& board, const std::vector<ResolvedChannelArray>& arrays) {
    const PlacerIdentityTable ids = resolve_placer_identities(board);
    auto find_part = [&](const std::string& sel) -> const PlacerPart* {
        const PartMatch m = resolve_part_selector(ids, sel);
        return (m.kind == PartMatchKind::Unique) ? &board.parts[m.index] : nullptr;
    };

    std::vector<ChannelArrayReport> reports;
    reports.reserve(arrays.size());

    for (const auto& arr : arrays) {
        ChannelArrayReport rep;
        rep.name = arr.name;
        rep.mode = arr.mode;
        rep.layout = arr.layout;
        rep.discovered = arr.discovered;
        rep.channel_count = arr.channel_count;
        rep.roles_per_channel = arr.roles_per_channel;
        rep.columns = arr.columns;
        rep.rows = arr.rows;
        rep.pitch_x_um = arr.pitch_x_um;
        rep.pitch_y_um = arr.pitch_y_um;
        rep.origin_um = arr.resolved_origin_um;

        for (const auto& sl : arr.slices) {
            if (!sl.refs.empty()) rep.ordered_refs.push_back(sl.refs.front());
        }

        if (arr.slices.empty() || arr.roles.empty()) {
            reports.push_back(std::move(rep));
            continue;
        }

        // Measure collinearity (for Row), uniform rotation per role, fixed intra-channel offset,
        // and exact pitch/slot alignment error.
        bool collinear_ok = (arr.layout == ChannelArrayLayout::Row);
        bool rot_ok = true;
        bool offset_ok = true;
        bool pitch_ok = true;
        double max_err = 0.0;

        for (int r = 0; r < arr.roles_per_channel; ++r) {
            const double target_rot =
                normalize_angle_deg(arr.roles[static_cast<std::size_t>(r)].rotation_deg);
            std::optional<double> row_y_ref;
            for (int k = 0; k < arr.channel_count; ++k) {
                const auto& ref =
                    arr.slices[static_cast<std::size_t>(k)].refs[static_cast<std::size_t>(r)];
                const PlacerPart* pp = find_part(ref);
                if (!pp) continue;
                const PlacerPart& p = *pp;

                if (angular_diff_deg(p.angle_deg, target_rot) > 1e-4) {
                    rot_ok = false;
                }
                if (arr.layout == ChannelArrayLayout::Row) {
                    if (!row_y_ref) {
                        row_y_ref = p.pos_um.y;
                    } else if (std::abs(p.pos_um.y - *row_y_ref) > 1e-3) {
                        collinear_ok = false;
                    }
                }
            }
        }

        // Check fixed intra-channel relative offsets across all slices.
        for (int k = 0; k < arr.channel_count; ++k) {
            const auto& sl = arr.slices[static_cast<std::size_t>(k)];
            const PlacerPart* p0_ptr = find_part(sl.refs.front());
            if (!p0_ptr) continue;
            const Vec2 p0 = p0_ptr->pos_um;
            const Vec2 off0 = arr.roles.front().offset_um;
            for (int r = 1; r < arr.roles_per_channel; ++r) {
                const PlacerPart* pr_ptr = find_part(sl.refs[static_cast<std::size_t>(r)]);
                if (!pr_ptr) continue;
                const Vec2 actual_rel = pr_ptr->pos_um - p0;
                const Vec2 expected_rel = arr.roles[static_cast<std::size_t>(r)].offset_um - off0;
                if (norm(actual_rel - expected_rel) > 1e-3) {
                    offset_ok = false;
                }
            }
        }

        // Check exact slot error against resolved_origin_um.
        for (const auto& slot : arr.slots) {
            const PlacerPart* ps_ptr = find_part(slot.ref);
            if (!ps_ptr) continue;
            const Vec2 expected = arr.resolved_origin_um + slot.local_slot_offset_um;
            const double err = norm(ps_ptr->pos_um - expected);
            max_err = std::max(max_err, err);
            if (err > 1e-3) pitch_ok = false;
        }

        rep.collinear_y_ok = collinear_ok;
        rep.uniform_rotation_ok = rot_ok;
        rep.fixed_offset_ok = offset_ok;
        rep.pitch_exact_ok = pitch_ok;
        rep.max_slot_error_um = max_err;
        reports.push_back(std::move(rep));
    }

    return reports;
}

std::string channel_arrays_to_json(const std::vector<FloorplanChannelArray>& arrays) {
    std::ostringstream os;
    os.imbue(std::locale::classic());
    os << "[";
    for (std::size_t i = 0; i < arrays.size(); ++i) {
        if (i > 0) os << ", ";
        const auto& a = arrays[i];
        os << "{\"name\": " << json_escape(a.name)
           << ", \"mode\": " << json_escape(channel_array_mode_name(a.mode))
           << ", \"layout\": " << json_escape(channel_array_layout_name(a.layout))
           << ", \"columns\": " << a.columns << ", \"pitch_x_um\": ";
        write_json_double(os, a.pitch_x_um);
        os << ", \"pitch_y_um\": ";
        write_json_double(os, a.pitch_y_um);
        os << ", \"roles\": [";
        for (std::size_t r = 0; r < a.roles.size(); ++r) {
            if (r > 0) os << ", ";
            const auto& role = a.roles[r];
            os << "{\"role\": " << json_escape(role.role) << ", \"offset_um\": [";
            write_json_double(os, role.offset_um.x);
            os << ", ";
            write_json_double(os, role.offset_um.y);
            os << "], \"rotation_deg\": ";
            write_json_double(os, role.rotation_deg);
            os << ", \"side\": " << json_escape(channel_array_side_name(role.side)) << "}";
        }
        os << "], \"slices\": [";
        for (std::size_t s = 0; s < a.slices.size(); ++s) {
            if (s > 0) os << ", ";
            const auto& sl = a.slices[s];
            os << "{\"channel\": " << sl.channel_index << ", \"refs\": [";
            for (std::size_t k = 0; k < sl.refs.size(); ++k) {
                if (k > 0) os << ", ";
                os << json_escape(sl.refs[k]);
            }
            os << "]";
            if (!sl.anchor_ref.empty()) {
                os << ", \"anchor_ref\": " << json_escape(sl.anchor_ref);
            }
            if (!sl.anchor_pin.empty()) {
                os << ", \"anchor_pin\": " << json_escape(sl.anchor_pin);
            }
            os << "}";
        }
        os << "]}";
    }
    os << "]";
    return os.str();
}

namespace {

void write_mode_metrics_json(std::ostringstream& os, const ChannelArrayModeMetrics& m) {
    os << "{\"mode\": " << json_escape(channel_array_mode_name(m.mode))
       << ", \"legal\": " << (m.legal ? "true" : "false")
       << ", \"weighted_hpwl_um\": ";
    write_json_double(os, m.weighted_hpwl_um);
    os << ", \"routed_wirelength_um\": ";
    write_json_double(os, m.routed_wirelength_um);
    os << ", \"routed_vias\": " << m.routed_vias
       << ", \"routed_connections\": " << m.routed_connections
       << ", \"total_connections\": " << m.total_connections
       << ", \"new_drc_violations\": " << m.new_drc_violations
       << ", \"hpwl_delta_vs_free_um\": ";
    write_json_double(os, m.hpwl_delta_vs_free_um);
    os << ", \"hpwl_delta_vs_free_pct\": ";
    write_json_double(os, m.hpwl_delta_vs_free_pct);
    os << ", \"routed_wirelength_delta_vs_free_um\": ";
    write_json_double(os, m.routed_wirelength_delta_vs_free_um);
    os << ", \"routed_wirelength_delta_vs_free_pct\": ";
    write_json_double(os, m.routed_wirelength_delta_vs_free_pct);
    os << ", \"routed_vias_delta_vs_free\": " << m.routed_vias_delta_vs_free << "}";
}

}  // namespace

std::string ChannelArrayComparisonReport::to_json() const {
    std::ostringstream os;
    os.imbue(std::locale::classic());
    os << "{\"free\": ";
    write_mode_metrics_json(os, free_mode);
    os << ", \"soft\": ";
    write_mode_metrics_json(os, soft_mode);
    os << ", \"hard\": ";
    write_mode_metrics_json(os, hard_mode);
    os << "}";
    return os.str();
}

// ---------------------------------------------------------------------------
// Three-mode comparison: Free vs Soft vs Hard
// ---------------------------------------------------------------------------

ChannelArrayComparisonResult compare_channel_array_modes(
    const PlacerBoard& board, const FloorplanSpec& floorplan, const PlacerOptions& options,
    const ChannelArrayRouteScorer& scorer) {
    ChannelArrayComparisonResult out;

    auto run_one = [&](ChannelArrayMode mode,
                       std::unique_ptr<PlacerResult>& dst_res,
                       ChannelArrayModeMetrics& dst_m) -> bool {
        PlacerOptions opt = options;
        opt.channel_array_mode_override = mode;
        dst_res = std::make_unique<PlacerResult>(place_board(board, floorplan, opt));
        dst_m.mode = mode;
        dst_m.legal = dst_res->ok && dst_res->report.legality.ok;
        dst_m.weighted_hpwl_um = dst_res->report.final_weighted_hpwl_um;
        if (scorer && dst_m.legal) {
            const PlacerRouteScore sc = scorer(dst_res->board, mode);
            dst_m.routed_wirelength_um = sc.wirelength_um;
            dst_m.routed_vias = sc.vias;
            dst_m.routed_connections = sc.routed_connections;
            dst_m.total_connections = sc.total_connections;
            dst_m.new_drc_violations = sc.new_drc_violations;
        }
        return dst_m.legal;
    };

    const bool ok_free = run_one(ChannelArrayMode::Free, out.free_result, out.comparison.free_mode);
    const bool ok_soft = run_one(ChannelArrayMode::Soft, out.soft_result, out.comparison.soft_mode);
    const bool ok_hard = run_one(ChannelArrayMode::Hard, out.hard_result, out.comparison.hard_mode);

    auto fill_deltas = [&](ChannelArrayModeMetrics& m) {
        const auto& base = out.comparison.free_mode;
        m.hpwl_delta_vs_free_um = m.weighted_hpwl_um - base.weighted_hpwl_um;
        m.hpwl_delta_vs_free_pct =
            (base.weighted_hpwl_um > kEps)
                ? (100.0 * m.hpwl_delta_vs_free_um / base.weighted_hpwl_um)
                : 0.0;
        m.routed_wirelength_delta_vs_free_um =
            m.routed_wirelength_um - base.routed_wirelength_um;
        m.routed_wirelength_delta_vs_free_pct =
            (base.routed_wirelength_um > kEps)
                ? (100.0 * m.routed_wirelength_delta_vs_free_um / base.routed_wirelength_um)
                : 0.0;
        m.routed_vias_delta_vs_free = m.routed_vias - base.routed_vias;
    };

    fill_deltas(out.comparison.free_mode);
    fill_deltas(out.comparison.soft_mode);
    fill_deltas(out.comparison.hard_mode);

    if (out.hard_result) {
        out.hard_result->report.channel_array_comparison = out.comparison;
    }
    if (out.soft_result) {
        out.soft_result->report.channel_array_comparison = out.comparison;
    }
    if (out.free_result) {
        out.free_result->report.channel_array_comparison = out.comparison;
    }

    out.ok = ok_free && ok_soft && ok_hard;
    if (!out.ok) {
        if (!ok_free && out.free_result) out.error = "free: " + out.free_result->report.error;
        else if (!ok_soft && out.soft_result) out.error = "soft: " + out.soft_result->report.error;
        else if (!ok_hard && out.hard_result) out.error = "hard: " + out.hard_result->report.error;
    }
    return out;
}

}  // namespace kr
