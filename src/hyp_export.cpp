// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#include "kr/hyp_export.hpp"

#include "board_shapes.hpp"
#include "kr/checkpoint.hpp"
#include "kr/cross_format.hpp"
#include "kr/portable_from_chars.hpp"
#include "kr/via_stubs.hpp"

#include <algorithm>
#include <charconv>
#include <cmath>
#include <map>
#include <numbers>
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

// Read the exchange records without the writer's format functions.
// Check references in their parent section before publication.
struct Reader {
    std::string_view rest;
    HypExportCounts count{};
    std::map<std::string, std::vector<std::string>> spans;
    std::set<std::string> devices, layers;
    std::set<unsigned> pours;
    std::map<std::string, const KiCadPad*> pins;
    struct Route {
        std::vector<const KiCadVia*> vias;
        std::vector<const KiCadSegment*> segments;
        std::vector<const KiCadArc*> arcs;
    };
    std::map<std::string, Route> routes;

    explicit Reader(std::string_view data) : rest(data) {}

    bool take(std::string_view token) {
        if (!rest.starts_with(token)) return false;
        rest.remove_prefix(token.size());
        return true;
    }

    void expect(std::string_view token) { require(take(token), "invalid HYP record"); }

    std::string name() {
        expect("\"");
        std::string value;
        for (;;) {
            const auto end = rest.find('"');
            require(end != rest.npos, "incomplete HYP name");
            value += rest.substr(0, end);
            rest.remove_prefix(end + 1);
            if (!take("\"")) return value;
            value += '"';
        }
    }

    double real() {
        double value = 0;
        const auto result = from_chars_double(rest.data(), rest.data() + rest.size(), value);
        require(result.ec == std::errc{} && std::isfinite(value), "invalid HYP number");
        rest.remove_prefix(result.ptr - rest.data());
        return value;
    }

    Vec2 point(std::string_view x = " X=", std::string_view y = " Y=") {
        expect(x);
        const double first = real();
        expect(y);
        return {first * 10000, -real() * 10000};
    }

    double line(bool arc) {
        const auto a = point(" X1=", " Y1=");
        const auto b = point(" X2=", " Y2=");
        if (!arc) return norm(b - a);
        const auto c = point(" XC=", " YC=");
        expect(" R=");
        const double radius = real() * 10000;
        require(radius > 0 && std::abs(norm(a - c) - radius) < 0.00002 &&
                std::abs(norm(b - c) - radius) < 0.00002, "invalid HYP arc radius");
        // The reader has changed Y back to the native board axis.
        double sweep = std::atan2(cross(a - c, b - c), dot(a - c, b - c));
        if (sweep < 0) sweep += 2 * std::numbers::pi;
        return radius * sweep;
    }

    std::string layer() {
        expect(" L=");
        auto value = name();
        require(layers.contains(value), "unknown HYP layer");
        return value;
    }

    void padstack() {
        const auto key = name();
        expect(",");
        const double drill = real();
        auto& span = spans[key];
        expect("\n");
        while (take("(")) {
            span.push_back(name());
            require(layers.contains(span.back()), "unknown HYP land layer");
            expect(",");
            real();
            expect(",");
            require(real() > drill, "invalid HYP land width");
            expect(",");
            require(real() > drill, "invalid HYP land height");
            expect(",");
            real();
            expect(",M)\n");
            ++count.lands;
        }
        require(!span.empty(), "empty HYP padstack");
        expect("}\n");
        ++count.padstacks;
    }

    unsigned contour(bool hole, unsigned owner) {
        if (!hole) {
            layer();
            expect(" T=POUR W=0");
        }
        expect(" ID=");
        unsigned id = 0;
        const auto result = std::from_chars(rest.data(), rest.data() + rest.size(), id);
        require(result.ec == std::errc{} && id && (hole ? id == owner : pours.insert(id).second),
                "invalid HYP polygon owner");
        rest.remove_prefix(result.ptr - rest.data());
        const auto first = point();
        expect("\n");
        Vec2 last{};
        std::size_t edges = 0;
        while (take("(LINE")) {
            last = point();
            expect(")\n");
            ++edges;
        }
        require(edges >= 3 && norm(last - first) == 0, "open HYP contour");
        expect("}\n");
        if (hole) ++count.voids;
        else ++count.polygons;
        return id;
    }

    void net() {
        const auto net_name = name();
        const auto& route = routes[net_name];
        std::size_t via = 0, segment = 0, curve = 0;
        expect("\n");
        unsigned owner = 0;
        while (!take("}\n")) {
            if (take("{POLYGON")) {
                owner = contour(false, 0);
                continue;
            }
            if (take("{POLYVOID")) {
                contour(true, owner);
                continue;
            }
            owner = 0;
            if (take("(PIN")) {
                const auto position = point();
                expect(" R=");
                const auto ref = name();
                const auto dot = ref.find('.');
                const auto* pad = pins.at(ref);
                expect(" P=");
                require(devices.contains(ref.substr(0, dot)) && pad->net_name == net_name &&
                        norm(position - pad->position_um) < 0.000001 && spans.at(name()) == pad->copper_layers,
                        "invalid HYP pin connection");
                ++count.pins;
            } else if (take("(VIA")) {
                const auto& native = *route.vias.at(via++);
                const auto position = point();
                expect(" L1=");
                const auto start = name();
                expect(" L2=");
                const auto stop = name();
                expect(" P=");
                const auto& span = spans.at(name());
                require(span.front() == start && span.back() == stop && span == native.span_layers &&
                        norm(position - native.position_um) < 0.000001, "invalid HYP via span or position");
                ++count.vias;
            } else {
                const bool arc = take("(ARC");
                if (!arc) expect("(SEG");
                const auto* curved = arc ? route.arcs.at(curve++) : nullptr;
                const KiCadSegment& native = curved ? *curved : *route.segments.at(segment++);
                const double length = curved ? curved->length_um() : native.length_um();
                require(std::abs(line(arc) - length) < 0.0001, "wrong HYP trace length");
                expect(" W=");
                require(std::abs(real() * 10000 - native.width_um) < 0.000001 && layer() == native.layer,
                        "wrong HYP trace width or layer");
                if (arc) ++count.arcs;
                else ++count.segments;
            }
            expect(")\n");
        }
        ++count.nets;
    }

    void audit(const KiCadPcb& pcb, const HypExportCounts& expected) {
        expect("{BOARD_FILE}\n{VERSION=2.10}\n{DATA_MODE=DETAILED}\n{UNITS=METRIC LENGTH}\n{BOARD\n");
        while (!take("}\n")) {
            const bool arc = take("(PERIMETER_ARC");
            if (!arc) expect("(PERIMETER_SEGMENT");
            line(arc);
            expect(")\n");
            if (arc) ++count.outline_arcs;
            else ++count.outline_segments;
        }
        expect("{STACKUP\n");
        while (!take("}\n")) {
            if (take("(SIGNAL T=")) {
                const auto& foil = pcb.stackup.copper_layers.at(count.copper_layers++);
                require(std::abs(real() * 10000 - foil.thickness_um.value()) < 0.000001, "wrong HYP foil thickness");
                expect(" L=");
                require(name() == foil.canonical_name, "wrong HYP stack order");
                layers.insert(foil.canonical_name);
                expect(" M=\"Copper\"");
            } else {
                expect("(DIELECTRIC T=");
                require(real() > 0, "invalid HYP dielectric");
                expect(" L=");
                name();
                if (!take(" PR?=YES")) take(" PR?=NO");
                if (take(" ER=")) real();
                if (take(" LT=")) real();
                if (take(" M=")) name();
                ++count.dielectrics;
            }
            expect(")\n");
        }
        expect("{DEVICES\n");
        while (take("(")) {
            name();
            expect(" REF=");
            devices.insert(name());
            if (take(" VAL=")) name();
            layer();
            expect(")\n");
            ++count.devices;
        }
        expect("}\n");
        while (take("{PADSTACK=")) padstack();
        for (const auto& fp : pcb.footprints)
            for (const auto& pad : fp.pads) pins.emplace(fp.reference + "." + pad.pad_number, &pad);
        for (const auto& via : pcb.vias) routes[via.net_name].vias.push_back(&via);
        for (const auto& seg : pcb.segments) routes[seg.net_name].segments.push_back(&seg);
        for (const auto& arc : pcb.arcs) routes[arc.net_name].arcs.push_back(&arc);
        while (take("{NET=")) net();
        expect("{END}\n");
        require(rest.empty() && count == expected, "incomplete HYP exchange");
    }
};

// The native reader can supply a default value for a missing field.
// Require one complete field for each electrical dimension.
bool field(const KiCadSExpr& node, std::string_view key, std::size_t size) {
    const auto records = node.find_all(key);
    return records.size() == 1 && records.front()->size() >= size;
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

    static bool rounded(double value) {
        return std::abs(value - std::round(value * 1e9) / 1e9) > 1e-12;
    }

    std::string property(double value) {
        if (rounded(value)) report.losses.push_back({id, "property rounded to nine decimal places",
                                                    HypDisposition::Approximated});
        return number(value);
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
        const double radius = norm(c - a);
        if (rounded(c.x / 10000) || rounded(c.y / 10000) || rounded(radius / 10000))
            report.losses.push_back({id, "arc centre or radius rounded to 0.00001 um", HypDisposition::Approximated});
        return xy(a, "1") + xy(b, "2") + " XC=" + number(c.x / 10000) + " YC=" + number(-c.y / 10000) +
               " R=" + number(radius / 10000);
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
            id = "outline/" + std::to_string(++edge_index);
            if (edge.curve) report.losses.push_back({id,
                "spline chord rounded to nm", HypDisposition::Approximated});
            text += edge.mid ? "(PERIMETER_ARC" : "(PERIMETER_SEGMENT";
            text += path(edge.a, edge.b, edge.mid, true) + ")\n";
            ++degree[detail::outline_key(edge.a)];
            ++degree[detail::outline_key(edge.b)];
        }
        id = "board";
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
                if (ply->epsilon_r && *ply->epsilon_r >= 1) text += " ER=" + property(*ply->epsilon_r);
                else omit("missing or invalid Er");
                if (ply->loss_tangent && *ply->loss_tangent >= 0) text += " LT=" + property(*ply->loss_tangent);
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
        const auto rotation = property(angle);
        stacks += "{PADSTACK=" + key + "," + cm(drill) + "\n";
        for (const auto& name : span) {
            stacks += "(" + layer(name) + "," + std::to_string(shape) + "," + cm(size.x) + "," + cm(size.y) +
                      "," + rotation + ",M)\n";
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
            require(field(node, "at", 3) && field(node, "layer", 2), "incomplete device position or layer");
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
                require(field(record, "at", 3) && field(record, "size", 3) && field(record, "layers", 2) &&
                        field(record, "net", 2), "incomplete or ambiguous pad geometry or net");
                require(!record.find("front_post_machining") && !record.find("back_post_machining") &&
                        !record.find("post_machining") && !record.find("padstack") && !record.find("chamfer") && !record.find("backdrill") &&
                        !record.find("tertiary_drill") && (!remove || remove->atom_at(1) == "no") &&
                        !p.drill_is_oval && norm(p.drill_offset_um) == 0, "unsupported pad stack or machining");
                const bool plated = p.pad_type == "thru_hole";
                require(plated ? field(record, "drill", 2) && p.drill_um > 0 && p.drill_size_um.y == p.drill_um &&
                                 p.copper_layers == layers :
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
            const auto& node = pcb.root.items.at(s.top_level_index);
            require(field(node, "start", 3) && field(node, "end", 3) && (!mid || field(node, "mid", 3)) &&
                    field(node, "width", 2) && s.width_um > 0 && field(node, "layer", 2) && field(node, "net", 2),
                    "incomplete or ambiguous trace geometry or net");
            net(s.net_name, s.net_id) += std::string(mid ? "(ARC" : "(SEG") + path(s.start_um, s.end_um, mid, false) +
                                         " W=" + cm(s.width_um) + " L=" + layer(s.layer) + ")\n";
        };
        for (const auto& s : pcb.segments) trace(s, {});
        for (const auto& a : pcb.arcs) trace(a, a.mid_um);
        for (const auto& v : pcb.vias) {
            id = "via/" + std::to_string(++count.vias);
            const auto& node = pcb.root.items.at(v.top_level_index);
            require(field(node, "at", 3) && field(node, "size", 2) && field(node, "drill", 2) &&
                    field(node, "layers", 3) && field(node, "net", 2), "incomplete or ambiguous via geometry or net");
            require(!node.find("front_post_machining") && !node.find("back_post_machining") &&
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
            const auto& zone = pcb.root.items.at(z.top_level_index);
            require(field(zone, "net", 2) && zone.find_all("polygon").size() == z.cutouts_um.size() + 1 &&
                    z.outline_um.size() >= 3, "incomplete zone net, outline or cutout");
            const auto records = zone.find_all("filled_polygon");
            require(!records.empty() && records.size() == z.filled_polygons.size(), "missing or incomplete zone fill");
            for (std::size_t j = 0; j < records.size(); ++j) {
                const auto& f = z.filled_polygons[j];
                const auto* pts = records[j]->find("pts");
                require((z.layers.size() == 1 || field(*records[j], "layer", 2)) &&
                        pts && pts->size() == f.pts_um.size() + 1 && f.net_name == z.net_name &&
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

    void run(std::optional<std::string_view> candidate) {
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
        id = "board";
        Reader(candidate.value_or(text)).audit(pcb, count);
        require(!candidate || *candidate == text, "HYP records differ from the board");
        const auto errors = check_exchange_connectivity(pcb);
        for (const auto& error : errors)
            report.losses.push_back({error, "inconsistent copper connectivity", HypDisposition::Refused});
        if (errors.empty()) {
            report.counts = count;
            report.text = std::move(text);
        }
    }
};

HypExportReport check(const KiCadPcb& pcb, std::optional<std::string_view> candidate) {
    Writer writer(pcb);
    try {
        writer.run(candidate);
    } catch (const std::logic_error& error) {
        writer.report.losses.push_back({writer.id, error.what(), HypDisposition::Refused});
    }
    return std::move(writer.report);
}

}  // namespace

HypExportReport export_hyp(const KiCadPcb& pcb) {
    return check(pcb, std::nullopt);
}

bool verify_hyp_export(const KiCadPcb& pcb, std::string_view text) {
    return !text.empty() && check(pcb, text).ok();
}

HypExportReport write_hyp_checked(const KiCadPcb& pcb, const std::filesystem::path& path) {
    auto report = export_hyp(pcb);
    std::string error;
    if (report.ok() && !write_file_atomic(path, report.text, &error)) throw std::runtime_error(error);
    return report;
}
}  // namespace kr
