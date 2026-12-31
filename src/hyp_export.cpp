// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#include "kr/hyp_export.hpp"

#include "board_shapes.hpp"
#include "kr/cross_format.hpp"
#include "kr/via_stubs.hpp"

#include <algorithm>
#include <charconv>
#include <cmath>
#include <fstream>
#include <map>
#include <set>
#include <stdexcept>

namespace kr {
namespace {
void require(bool ok, const char* reason) {
    if (!ok) throw std::invalid_argument(reason);
}

std::string number(double x, int precision = 9) {
    require(std::isfinite(x) && std::abs(x) <= 1e8, "coordinate or value outside range");
    char buf[48];
    auto end = std::to_chars(buf, buf + sizeof buf, x, std::chars_format::fixed, precision).ptr;
    while (end > buf && end[-1] == '0') --end;
    if (end[-1] == '.') --end;
    const std::string value(buf, end);
    return value == "-0" ? "0" : value;
}

std::string cm(double um) {
    require(std::abs(um) <= 1e8 && std::abs(um * 1000 - std::round(um * 1000)) < 0.0001,
            "invalid dimension or sub-nm coordinate");
    return number(um / 10000, 7);
}

std::string quoted_name(const std::string& value) {
    require(!value.empty(), "missing identifier");
    std::string result = "\"";
    for (unsigned char c : value) {
        require(c >= 32 && c != 127, "control character in identifier");
        if (c == '"') result += '"';
        result += static_cast<char>(c);
    }
    return result + "\"";
}

std::string xy(Vec2 p, std::string suffix = {}) {
    return " X" + suffix + "=" + cm(p.x) + " Y" + suffix + "=" + cm(-p.y);
}

std::string path(Vec2 a, Vec2 b, std::optional<Vec2> mid, bool perimeter) {
    require(norm(b - a) > kZeroGap, "degenerate segment");
    if (!mid) return xy(a, "1") + xy(b, "2");
    const Vec2 u = *mid - a, v = b - a;
    const double d = 2 * cross(u, v);
    require(std::isfinite(d) && std::abs(d) > 1e-12, "degenerate arc");
    const Vec2 c = a + Vec2{u.y * -dot(v, v) + v.y * dot(u, u), u.x * dot(v, v) - v.x * dot(u, u)} * (1 / d);
    // Positive cross in Y-down means clockwise in the output frame.
    if ((d > 0) == perimeter) std::swap(a, b);
    return xy(a, "1") + xy(b, "2") + " XC=" + number(c.x / 10000) + " YC=" + number(-c.y / 10000) +
           " R=" + number(norm(c - a) / 10000);
}

using Ring = std::vector<Vec2>;
using Key = std::pair<double, double>;

// Cancel paired, oppositely traversed bridge edges of a native filled
// polygon. Only one simple exterior and disjoint, strictly interior voids
// can be represented by this subset.
std::vector<Ring> rings(const Ring& points) {
    require(points.size() >= 3, "incomplete fill");
    std::set<std::pair<Key, Key>> edges;
    Vec2 prev = points.back();
    xy(prev);
    for (auto p : points) {
        xy(p);
        const auto a = detail::outline_key(prev), b = detail::outline_key(p);
        if (a != b && !edges.erase({b, a})) require(edges.emplace(a, b).second, "duplicate fill edge");
        prev = p;
    }
    std::map<Key, Key> next;
    for (const auto& [a, b] : edges) require(next.emplace(a, b).second, "ambiguous fill junction");
    std::vector<Ring> result;
    double largest = 0;
    while (!next.empty()) {
        auto start = next.begin()->first, key = start;
        Ring ring;
        double area = 0;
        do {
            const auto it = next.find(key);
            require(it != next.end(), "open fill");
            const Vec2 p{key.first / 1000, key.second / 1000};
            key = it->second;
            next.erase(it);
            ring.push_back(p);
            area += cross(p - ring.front(), Vec2{key.first / 1000, key.second / 1000} - ring.front());
        } while (key != start);
        require(std::abs(area) > 0, "zero area fill");
        result.push_back(std::move(ring));
        if (std::abs(area) > largest) {
            largest = std::abs(area);
            std::swap(result.front(), result.back());
        }
    }
    require(!result.empty(), "empty fill");
    for (std::size_t i = 0; i < result.size(); ++i) {
        const auto& r = result[i];
        for (std::size_t j = 0; j < i; ++j) {
            const auto& outer = result[j];
            require(point_in_polygon(r.front(), outer) == (j == 0) && !point_in_polygon(outer.front(), r),
                    "invalid void containment");
        }
        for (std::size_t a = 0; a < r.size(); ++a) {
            for (std::size_t j = 0; j <= i; ++j) {
                const auto& s = result[j];
                for (std::size_t b = 0; b < (i == j ? a : s.size()); ++b) {
                    if (i == j && (b + 1 == a || (a + 1 == r.size() && !b))) continue;
                    require(!segments_intersect(r[a], r[(a + 1) % r.size()], s[b], s[(b + 1) % s.size()]),
                            "intersecting fill edges");
                }
            }
        }
    }
    return result;
}

bool balanced(std::string_view text) {
    std::string stack;
    bool quoted = false;
    for (char c : text) {
        if (c == '"') quoted = !quoted;
        if (quoted) continue;
        if (c == '{' || c == '(') stack += c;
        if (c == '}' || c == ')') {
            if (stack.empty() || stack.back() != (c == '}' ? '{' : '(')) return false;
            stack.pop_back();
        }
    }
    return !quoted && stack.empty();
}

struct Writer {
    const KiCadPcb& pcb;
    HypExportReport report;
    HypExportCounts count;
    std::vector<std::string> layers;
    std::map<std::string, std::string> nets;
    std::string id = "board", text, stacks;
    explicit Writer(const KiCadPcb& board) : pcb(board), layers(board.copper_layer_names()) {}

    void omit(const std::string& reason) { report.losses.push_back({id, reason, HypDisposition::Omitted}); }

    std::string layer(const std::string& name) const {
        require(std::find(layers.begin(), layers.end(), name) != layers.end(), "unknown copper layer");
        return quoted_name(name);
    }

    std::string& net(const std::string& name, int index) {
        const auto* n = pcb.find_net(name);
        require(n && !name.empty() && (index < 0 || n->id == index), "unknown or conflicting net");
        return nets[name];
    }

    void outline() {
        std::vector<Box> skipped;
        const auto edges = detail::board_edges(pcb, skipped, 0.5);
        require(!edges.empty() && skipped.empty(), "missing or unsupported outline");
        std::map<Key, int> degree;
        text = "{BOARD_FILE}\n{VERSION=2.10}\n{DATA_MODE=DETAILED}\n{UNITS=METRIC LENGTH}\n{BOARD\n";
        std::size_t edge_index = 0;
        for (auto edge : edges) {
            if (edge.curve) {
                auto snap = [](Vec2 p) { return Vec2{std::round(p.x * 1000) / 1000, std::round(p.y * 1000) / 1000}; };
                edge.a = snap(edge.a);
                edge.b = snap(edge.b);
            }
            if (edge.mid) ++count.outline_arcs;
            else ++count.outline_segments;
            ++edge_index;
            if (edge.curve) report.losses.push_back({"outline/" + std::to_string(edge_index),
                "spline chord rounded to nm", HypDisposition::Approximated});
            text += edge.mid ? "(PERIMETER_ARC" : "(PERIMETER_SEGMENT";
            text += path(edge.a, edge.b, edge.mid, true) + ")\n";
            ++degree[detail::outline_key(edge.a)];
            ++degree[detail::outline_key(edge.b)];
        }
        for (const auto& entry : degree) require(entry.second == 2, "open or branching outline");
        text += "}\n";
    }

    void stackup() {
        const auto& stack = pcb.stackup;
        require(!copper_centres_um(pcb).empty() && std::set<std::string>(layers.begin(), layers.end()).size() == layers.size(),
                "incomplete or unordered stackup");
        text += "{STACKUP\n";
        for (std::size_t i = 0; i < layers.size(); ++i) {
            id = layers[i];
            text += "(SIGNAL T=" + cm(*stack.copper_layers[i].thickness_um) + " L=" + layer(id) + " M=\"Copper\")\n";
            ++count.copper_layers;
            if (i + 1 == layers.size()) break;
            for (const auto* ply : stack.dielectrics_between(layers[i], layers[i + 1])) {
                id = "dielectric/" + std::to_string(++count.dielectrics);
                text += "(DIELECTRIC T=" + cm(*ply->thickness_um) + " L=" + quoted_name(id);
                if (ply->type == "prepreg") text += " PR?=YES";
                else if (ply->type == "core") text += " PR?=NO";
                else omit("unknown dielectric construction");
                if (ply->epsilon_r && *ply->epsilon_r >= 1) text += " ER=" + number(*ply->epsilon_r);
                else omit("missing or invalid Er");
                if (ply->loss_tangent && *ply->loss_tangent >= 0) text += " LT=" + number(*ply->loss_tangent);
                else omit("missing or invalid tan_delta");
                if (!ply->material.empty()) text += " M=" + quoted_name(ply->material);
                else omit("missing dielectric material");
                text += ")\n";
            }
        }
        require(count.dielectrics == stack.dielectrics.size(), "unassigned dielectric");
        if (!stack.copper_finish.empty()) {
            id = "stackup";
            omit("surface finish");
        }
        for (const auto& mask : stack.solder_masks) {
            id = mask.name;
            omit("solder mask");
        }
        text += "}\n";
    }

    std::string padstack(const std::vector<std::string>& span, double drill, Vec2 size, int shape, double angle) {
        require(!span.empty() && drill >= 0 && drill < std::min(size.x, size.y), "invalid pad geometry");
        const auto key = quoted_name("PS" + std::to_string(++count.padstacks));
        stacks += "{PADSTACK=" + key + "," + cm(drill) + "\n";
        for (const auto& name : span) {
            stacks += "(" + layer(name) + "," + std::to_string(shape) + "," + cm(size.x) + "," + cm(size.y) +
                      "," + number(angle) + ",M)\n";
            ++count.lands;
        }
        stacks += "}\n";
        return key;
    }

    void devices() {
        text += "{DEVICES\n";
        std::set<std::string> refs, pins;
        for (const auto& fp : pcb.footprints) {
            id = "device/" + fp.reference;
            require(refs.insert(fp.reference).second && fp.reference.find('.') == std::string::npos,
                    "ambiguous device reference");
            text += "(" + quoted_name(fp.library_id) + " REF=" + quoted_name(fp.reference);
            if (!fp.value.empty()) text += " VAL=" + quoted_name(fp.value);
            text += " L=" + layer(fp.layer) + ")\n";
            ++count.devices;
            if (fp.dnp) omit("device population status");
            const auto& node = pcb.root.items.at(fp.top_level_index);
            for (const auto& field : node.items)
                if (field.head() != "pad") require(field.head() != "zone" && !detail::on_copper_layer(field),
                                                   "footprint copper drawing or zone");
            const auto records = node.find_all("pad");
            require(records.size() == fp.pads.size(), "incomplete pad records");
            for (std::size_t i = 0; i < fp.pads.size(); ++i) {
                const auto& p = fp.pads[i];
                id = fp.reference + "." + p.pad_number;
                require(!p.pad_number.empty() && pins.insert(id).second, "missing or duplicate pin");
                const auto& record = *records[i];
                const auto* remove = record.find("remove_unused_layers");
                require(record.find("at") && !record.find("front_post_machining") && !record.find("back_post_machining") &&
                        !record.find("post_machining") && !record.find("padstack") && !record.find("chamfer") && !record.find("backdrill") &&
                        !record.find("tertiary_drill") && (!remove || remove->atom_at(1) == "no") &&
                        !p.drill_is_oval && norm(p.drill_offset_um) == 0, "unsupported pad stack or machining");
                const bool plated = p.pad_type == "thru_hole";
                require(plated ? p.drill_um > 0 && p.copper_layers == layers :
                        (p.pad_type == "smd" || p.pad_type == "connect") && p.drill_um == 0 && p.copper_layers.size() == 1,
                        "ambiguous pin span or machining");
                const int shape = p.pad_shape == "circle" ? 0 : p.pad_shape == "rect" ? 1 : 2;
                require((shape != 2 || p.pad_shape == "oval") && (shape || p.size_um.x == p.size_um.y),
                        "unsupported pad shape");
                const auto key = padstack(p.copper_layers, p.drill_um, p.size_um, shape, p.rotation_deg);
                net(p.net_name, p.net_id) += "(PIN" + xy(p.position_um) + " R=" + quoted_name(id) + " P=" + key + ")\n";
                if (p.package_length_um || p.package_delay_ps) omit("pin package length or delay");
                ++count.pins;
            }
        }
        text += "}\n";
    }

    void routes() {
        auto trace = [&](const KiCadSegment& s, std::optional<Vec2> mid) {
            id = mid ? "arc/" + std::to_string(++count.arcs) : "segment/" + std::to_string(++count.segments);
            require(s.width_um > 0, "non-positive trace width");
            net(s.net_name, s.net_id) += std::string(mid ? "(ARC" : "(SEG") + path(s.start_um, s.end_um, mid, false) +
                                         " W=" + cm(s.width_um) + " L=" + layer(s.layer) + ")\n";
        };
        for (const auto& s : pcb.segments) trace(s, {});
        for (const auto& a : pcb.arcs) trace(a, a.mid_um);
        for (const auto& v : pcb.vias) {
            id = "via/" + std::to_string(++count.vias);
            const auto& node = pcb.root.items.at(v.top_level_index);
            require(node.find("at") && !node.find("front_post_machining") && !node.find("back_post_machining") &&
                    !node.find("backdrill") && !node.find("tertiary_drill") && !node.find("post_machining") &&
                    v.backdrill_start_layer.empty() && v.backdrill_end_layer.empty() && !v.remove_unused_layers &&
                    v.padstack_raw.empty(), "unsupported backdrill, machining or conditional via lands");
            const auto begin = std::find(layers.begin(), layers.end(), v.start_layer);
            const auto end = std::find(layers.begin(), layers.end(), v.end_layer);
            require((v.via_type != "through" || v.span_layers == layers) &&
                    begin < end && end != layers.end() && std::equal(begin, end + 1, v.span_layers.begin(), v.span_layers.end())
                    && v.drill_um > 0, "invalid via stop or drill");
            const auto key = padstack(v.span_layers, v.drill_um, {v.size_um, v.size_um}, 0, 0);
            net(v.net_name, v.net_id) += "(VIA" + xy(v.position_um) + " L1=" + layer(v.start_layer) +
                                        " L2=" + layer(v.end_layer) + " P=" + key + ")\n";
            if (!v.protection_raw.empty()) omit("via protection");
        }
    }

    void pours() {
        for (std::size_t i = 0; i < pcb.zones.size(); ++i) {
            const auto& z = pcb.zones[i];
            id = "zone/" + std::to_string(i + 1);
            if (z.is_keepout) {
                omit("routing keepout");
                continue;
            }
            auto& out = net(z.net_name, z.net_id);
            std::set<std::string> missing(z.layers.begin(), z.layers.end());
            const auto records = pcb.root.items.at(z.top_level_index).find_all("filled_polygon");
            require(!records.empty() && records.size() == z.filled_polygons.size(), "missing or incomplete zone fill");
            for (std::size_t j = 0; j < records.size(); ++j) {
                const auto& f = z.filled_polygons[j];
                const auto* pts = records[j]->find("pts");
                require(pts && pts->size() == f.pts_um.size() + 1 && f.net_name == z.net_name &&
                        std::find(z.layers.begin(), z.layers.end(), f.layer) != z.layers.end(),
                        "inconsistent or curved fill");
                missing.erase(f.layer);
                const auto contours = rings(f.pts_um);
                for (const auto& hole : z.cutouts_um) {
                    require(hole.size() >= 3, "invalid zone cutout");
                    for (auto p : hole)
                        require(!point_in_polygon(p, f.pts_um) || dist_point_polyline_closed(p, f.pts_um) <= kZeroGap,
                                "fill covers a zone cutout");
                }
                const auto key = " ID=" + std::to_string(++count.polygons);
                for (std::size_t k = 0; k < contours.size(); ++k) {
                    const auto& r = contours[k];
                    if (k) ++count.voids;
                    out += (k ? "{POLYVOID" : "{POLYGON L=" + layer(f.layer) + " T=POUR W=0") + key + xy(r.front()) + "\n";
                    for (std::size_t a = 1; a <= r.size(); ++a) out += "(LINE" + xy(r[a % r.size()]) + ")\n";
                    out += "}\n";
                }
            }
            require(missing.empty(), "missing layer fill");
        }
    }

    void run() {
        for (const auto& item : pcb.root.items) {
            const auto& h = item.head();
            id = "board/" + std::to_string(item.byte_start);
            if (h == "segment" || h == "arc" || h == "via" || h == "zone" || h == "footprint" || h == "module") continue;
            require(!detail::on_copper_layer(item), "unsupported copper drawing");
        }
        id = "board";
        for (const auto& warning : pcb.warnings) omit(warning);
        outline();
        stackup();
        devices();
        routes();
        pours();
        text += stacks;
        std::set<std::string> names;
        std::set<int> ids;
        for (const auto& n : pcb.nets) {
            if (n.name.empty()) continue;
            id = "net/" + n.name;
            require(names.insert(n.name).second && ids.insert(n.id).second, "ambiguous net identity");
            if (!nets.contains(n.name)) omit("net without copper");
        }
        require(!nets.empty(), "no routed nets");
        for (const auto& [name, body] : nets) {
            text += "{NET=" + quoted_name(name) + "\n" + body + "}\n";
            ++count.nets;
        }
        text += "{END}\n";
        require(balanced(text), "unbalanced output");
        const auto errors = check_exchange_connectivity(pcb);
        for (const auto& error : errors)
            report.losses.push_back({error, "inconsistent copper connectivity", HypDisposition::Refused});
        if (errors.empty()) {
            report.counts = count;
            report.text = std::move(text);
        }
    }
};
}  // namespace

HypExportReport export_hyp(const KiCadPcb& pcb) {
    Writer writer(pcb);
    try {
        writer.run();
    } catch (const std::logic_error& error) {
        writer.report.losses.push_back({writer.id, error.what(), HypDisposition::Refused});
    }
    return std::move(writer.report);
}

bool verify_hyp_export(const KiCadPcb& pcb, std::string_view text) {
    return !text.empty() && balanced(text) && text == export_hyp(pcb).text;
}

HypExportReport write_hyp_checked(const KiCadPcb& pcb, const std::filesystem::path& path) {
    auto report = export_hyp(pcb);
    if (report.ok()) {
        std::ofstream out;
        out.exceptions(std::ios::failbit | std::ios::badbit);
        out.open(path, std::ios::binary);
        out << report.text;
        out.close();
    }
    return report;
}
}  // namespace kr
