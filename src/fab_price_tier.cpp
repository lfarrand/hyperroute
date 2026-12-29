// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#include "kr/fab_price_tier.hpp"
#include "board_shapes.hpp"
#include "obstacles.hpp"

#include <algorithm>
#include <cmath>
#include <iomanip>
#include <locale>
#include <map>
#include <sstream>
#include <stdexcept>
#include <tuple>

namespace kr {
namespace {

struct Profile {
    std::string source, conditions;
    static constexpr auto read_on = "2026-12-27";
    static constexpr auto version = "2026-12-27.1";
    double plated, unplated, layers, trace, gap;
    bool pool;
};

Profile lookup(std::string_view name) {
    // Standard vs Advanced, conductors and spacing, drilling and stackup.
    if (name == "precision_standard")
        return {"https://precisionpcbs.com/pcb-capabilities",
                "Standard rigid boards, finished dimensions, nominal 35 um per oz", 200, 200, 14, 100, 100, false};
    // STANDARD pool service parameters. Finished PTH and NPTH sizes differ.
    if (name == "eurocircuits_pool")
        return {"https://www.eurocircuits.com/services/standard-pool",
                "Pooling, finished holes, base foil on 1-2 layers or inner layers", 100, 200, 8, 100, 100, true};
    throw std::invalid_argument("Missing or unknown fabrication tier profile");
}

struct Boundary {
    FabTierCrossing crossing;

    Boundary(const Profile& p, std::string name, double value, std::string unit = "um", bool minimum = true)
        : crossing{{std::move(name), value, std::move(unit), minimum, p.source, p.read_on}, {}} {}

    void check(double value, const FabTierSubject& subject, const FabTierSubject* other = nullptr) {
        const auto& limit = crossing.limit;
        if (!std::isfinite(value)) throw std::invalid_argument("Non-finite fabrication measurement");
        const double excess = limit.minimum ? limit.value - value : value - limit.value;
        if (excess > kZeroGap)
            crossing.features.push_back({subject, value, other ? std::optional(*other) : std::nullopt});
    }

    void finish(FabPriceTierReport& report) {
        report.limits.push_back(crossing.limit);
        if (crossing.features.empty()) return;
        crossing.count = crossing.features.size();
        crossing.features_to_change_count = crossing.count;
        report.crossings.push_back(std::move(crossing));
    }
};

std::string identity(const std::string& uuid, std::size_t index) {
    return uuid.empty() ? "#" + std::to_string(index) : uuid;
}

struct Trace {
    const KiCadSegment& track;
    const KiCadArc* arc;
    FabTierSubject subject;
    Box box;
};

double trace_gap(const Trace& a, const Trace& b) {
    const auto& x = a.track;
    const auto& y = b.track;
    double distance;
    if (a.arc && b.arc) distance = a.arc->arc_distance_um(*b.arc);
    else if (a.arc) distance = a.arc->distance_to_shape_um(Shape::capsule(y.start_um, y.end_um, 0));
    else if (b.arc) return trace_gap(b, a);
    else distance = dist_segment_segment(x.start_um, x.end_um, y.start_um, y.end_um);
    return std::max(0.0, distance - (x.width_um + y.width_um) * 0.5);
}

bool same_net(const KiCadSegment& track, const auto& other) {
    return !track.net_name.empty() ? track.net_name == other.net_name
                                   : track.net_id > 0 && track.net_id == other.net_id;
}

// A bend is often split into many short primitives. Two non-adjacent
// pieces can be close even when the copper between them is solid. Test
// the gap itself, independently of connectivity elsewhere on the net.
struct GapCover {
    const KiCadPcb& board;
    const std::vector<Trace>& traces;
    std::map<const KiCadPad*, detail::ExactPadGeom> pads;
    detail::SpatialIndex index;

    GapCover(const KiCadPcb& pcb, const std::vector<Trace>& tracks)
        : board(pcb), traces(tracks), pads(detail::exact_pad_geometry(pcb)) {
        std::vector<Box> boxes;
        boxes.reserve(traces.size());
        for (const auto& t : traces) boxes.push_back(t.box);
        index.build(boxes, 1000);
    }

    bool covered(const Trace& a, const Trace& b) const {
        for (Vec2 at : detail::trace_gap_probes(a.track, a.arc, b.track, b.arc))
            if (!covered_at(a, b, at)) return false;
        return true;
    }

    bool covered_at(const Trace& a, const Trace& b, Vec2 at) const {
        const auto& layer = a.track.layer;
        bool found = false;
        index.query({at.x, at.y, at.x, at.y}, [&](int i) {
            const auto& t = traces[static_cast<std::size_t>(i)];
            if (&t == &a || &t == &b || t.track.layer != layer || !same_net(a.track, t.track)) return true;
            const double d = t.arc ? t.arc->distance_um(at) : dist_point_segment(at, t.track.start_um, t.track.end_um);
            found = d <= t.track.width_um * 0.5;
            return !found;
        });
        if (found) return true;
        for (const auto& v : board.vias) {
            if (same_net(a.track, v) && norm(at - v.position_um) <= v.size_um * 0.5 &&
                std::find(v.span_layers.begin(), v.span_layers.end(), layer) != v.span_layers.end()) return true;
        }
        for (const auto& [pad, geom] : pads) {
            if (!geom.bbox.contains(at) || !same_net(a.track, *pad) || !pad->on_layer(layer)) continue;
            for (const auto& shape : geom.shapes)
                if (point_in_shape(at, shape)) return true;
        }
        for (const auto& zone : board.zones) {
            if (!same_net(a.track, zone)) continue;
            for (const auto& fill : zone.filled_polygons)
                if (fill.layer == layer && fill.bbox_um.contains(at) && point_in_polygon(at, fill.pts_um)) return true;
        }
        return false;
    }
};

void check_traces(const KiCadPcb& board, const Profile& p, FabPriceTierReport& report) {
    Boundary width(p, "trace_width", p.trace), gap(p, "trace_spacing", p.gap);
    std::vector<Trace> traces;
    auto add = [&](const KiCadSegment& t, const KiCadArc* arc, std::size_t index) {
        FabTierSubject subject{arc ? "arc" : "segment", identity(t.uuid, index), t.net_name, t.layer, t.start_um};
        width.check(t.width_um, subject);
        Box box;
        box.add(t.start_um);
        box.add(t.end_um);
        // Arc extrema need not be at the endpoints. A full length from
        // the start encloses the entire curve, including major arcs.
        if (arc) box = box.inflated(arc->length_um());
        traces.push_back({t, arc, std::move(subject), box.inflated(t.width_um * 0.5)});
    };
    for (std::size_t i = 0; i < board.segments.size(); ++i) add(board.segments[i], nullptr, i);
    for (std::size_t i = 0; i < board.arcs.size(); ++i) add(board.arcs[i], &board.arcs[i], i);

    std::optional<GapCover> cover;
    // Sweep indices, so equal left edges keep native board order.
    std::vector<std::size_t> order;
    for (std::size_t i = 0; i < traces.size(); ++i) order.push_back(i);
    std::stable_sort(order.begin(), order.end(), [&](auto i, auto j) {
        return std::tie(traces[i].track.layer, traces[i].box.x0) <
               std::tie(traces[j].track.layer, traces[j].box.x0);
    });
    for (std::size_t i = 0; i < order.size(); ++i) {
        const auto& a = traces[order[i]];
        const Box reach = a.box.inflated(p.gap);
        for (std::size_t j = i + 1; j < order.size(); ++j) {
            const auto& b = traces[order[j]];
            if (a.track.layer != b.track.layer || b.box.x0 >= reach.x1) break;
            if (b.box.y0 >= reach.y1 || b.box.y1 <= reach.y0) continue;
            const double d = trace_gap(a, b);
            // Joined copper has no space to etch. Separate parallel arms
            // of the same net still have a real gap.
            if (d >= p.gap) continue;
            if (same_net(a.track, b.track)) {
                if (d <= kZeroGap) continue;
                if (!cover) cover.emplace(board, traces);
                if (cover->covered(a, b)) continue;
            }
            gap.check(d, a.subject, &b.subject);
        }
    }
    width.finish(report);
    gap.finish(report);
}

void check_holes(const KiCadPcb& board, const Profile& p, FabPriceTierReport& report) {
    Boundary drill(p, "plated_drill", p.plated), npth(p, "unplated_drill", p.unplated);
    Boundary blind(p, "blind_via", 0, "presence", false);
    for (std::size_t i = 0; i < board.vias.size(); ++i) {
        const auto& v = board.vias[i];
        FabTierSubject subject{v.via_type + "_via", identity(v.uuid, i), v.net_name,
                               v.start_layer + "-" + v.end_layer, v.position_um};
        if (v.drill_um > 0) drill.check(v.drill_um, subject);
        else report.unchecked.push_back("via drill " + subject.id);
        // KiCad also writes buried spans with the blind token.
        if (!p.pool && (v.via_type == "blind" || v.via_type == "micro") &&
            (board.is_outer_copper_layer(v.start_layer) != board.is_outer_copper_layer(v.end_layer)))
            blind.check(1, subject);
    }
    std::size_t index = 0;
    for (const auto& fp : board.footprints) {
        for (const auto& pad : fp.pads) {
            ++index;
            if (pad.pad_type != "thru_hole" && pad.pad_type != "np_thru_hole") continue;
            const std::string id = fp.reference + "." + pad.pad_number + "/" + identity(pad.uuid, index);
            if (pad.drill_is_oval || pad.drill_um <= 0) {
                report.unchecked.push_back("slot or missing drill " + id);
                continue;
            }
            auto& limit = pad.pad_type == "thru_hole" ? drill : npth;
            limit.check(pad.drill_um, {pad.pad_type, id, pad.net_name, "*.Cu", pad.position_um});
        }
    }
    drill.finish(report);
    npth.finish(report);
    if (!p.pool) blind.finish(report);
}

void check_stack(const KiCadPcb& board, const Profile& p, FabPriceTierReport& report) {
    const auto layers = board.copper_layer_names();
    Boundary count(p, "layer_count", p.layers, "layers", false);
    if (layers.empty()) report.unchecked.push_back("copper layer count");
    else count.check(static_cast<double>(layers.size()), {"stackup", "board", "", "", {}});
    count.finish(report);

    // Precision lists finished copper in oz/ft^2. Use nominal 35 um/oz,
    // never infer copper from the layer count. Eurocircuits specifies base
    // foil directly and does not give a multilayer outer foil boundary.
    Boundary heavy(p, "copper_weight", 4, "oz/ft^2", false);
    Boundary light(p, "minimum_copper_weight", 0.5, "oz/ft^2");
    Boundary outer(p, "outer_foil", 70, "um", false);
    Boundary inner(p, "inner_foil", 35, "um", false);
    for (const auto& layer : layers) {
        const auto* cu = board.stackup.find_copper(layer);
        if (!cu || !cu->thickness_um || *cu->thickness_um <= 0) {
            report.unchecked.push_back("copper thickness " + layer);
            continue;
        }
        FabTierSubject subject{"copper_layer", layer, "", layer, {}};
        if (!p.pool) {
            heavy.check(*cu->thickness_um / 35, subject);
            light.check(*cu->thickness_um / 35, subject);
        } else if (board.is_inner_copper_layer(layer)) {
            inner.check(*cu->thickness_um, subject);
        } else if (layers.size() <= 2) {
            outer.check(*cu->thickness_um, subject);
        } else {
            report.unchecked.push_back("multilayer outer foil " + layer);
        }
    }
    if (!p.pool) {
        heavy.finish(report);
        light.finish(report);
    } else if (!layers.empty()) {
        if (layers.size() <= 2) outer.finish(report);
        else inner.finish(report);
    }
}

// Use the same escaping in both formats so a net name cannot add lines.
std::string quote(std::string_view s) {
    std::string result = "\"";
    constexpr char hex[] = "0123456789abcdef";
    for (unsigned char c : s) {
        if (c < 32) {
            result += "\\u00";
            result += hex[c >> 4];
            result += hex[c & 15];
        } else {
            if (c == '"' || c == '\\') result += '\\';
            result += static_cast<char>(c);
        }
    }
    return result + '"';
}

void subject_json(std::ostream& out, const FabTierSubject& s) {
    out << "{\"type\":" << quote(s.type) << ",\"id\":" << quote(s.id)
        << ",\"net\":" << quote(s.net) << ",\"layer\":" << quote(s.layer);
    if (s.position_um) out << ",\"x_um\":" << s.position_um->x << ",\"y_um\":" << s.position_um->y;
    out << '}';
}

void subject_text(std::ostream& out, const FabTierSubject& s) {
    out << s.type << ' ' << quote(s.id) << " net " << quote(s.net) << " layer " << quote(s.layer);
    if (s.position_um) out << " at (" << s.position_um->x << ", " << s.position_um->y << ") um";
}

}  // namespace

FabPriceTierReport audit_fab_price_tier(const KiCadPcb& board, std::string_view profile) {
    auto p = lookup(profile);
    FabPriceTierReport report{std::string(profile), {}, {}, p.version, p.conditions, {}};
    check_holes(board, p, report);
    check_traces(board, p, report);
    check_stack(board, p, report);
    return report;
}

std::string fab_price_tier_json(const FabPriceTierReport& report) {
    std::ostringstream out;
    out.imbue(std::locale::classic());
    out << std::setprecision(15) << "{\"profile\":" << quote(report.profile)
        << ",\"version\":" << quote(report.version) << ",\"limits\":{";
    for (const auto& l : report.limits) {
        if (&l != &report.limits.front()) out << ',';
        out << quote(l.name) << ":{\"value\":" << l.value << ",\"unit\":" << quote(l.unit)
            << ",\"direction\":" << quote(l.minimum ? "below" : "above")
            << ",\"page\":" << quote(l.source) << ",\"read_on\":" << quote(l.date)
            << ",\"conditions\":" << quote(report.conditions) << '}';
    }
    out << "},\"crossings\":[";
    for (const auto& c : report.crossings) {
        if (&c != &report.crossings.front()) out << ',';
        const auto& l = c.limit;
        out << "{\"name\":" << quote(l.name) << ",\"limit\":" << l.value
            << ",\"direction\":" << quote(l.minimum ? "below" : "above") << ",\"unit\":" << quote(l.unit)
            << ",\"source\":" << quote(l.source) << ",\"date\":" << quote(l.date)
            << ",\"count\":" << c.count << ",\"features_to_change_count\":" << c.features_to_change_count
            << ",\"features\":[";
        for (const auto& f : c.features) {
            if (&f != &c.features.front()) out << ',';
            out << "{\"measured\":" << f.measured << ",\"subject\":";
            subject_json(out, f.subject);
            if (f.other) {
                out << ",\"other\":";
                subject_json(out, *f.other);
            }
            out << '}';
        }
        out << "]}";
    }
    out << "],\"unchecked\":[";
    for (const auto& u : report.unchecked) {
        if (&u != &report.unchecked.front()) out << ',';
        out << quote(u);
    }
    out << "]}\n";
    return out.str();
}

std::string fab_price_tier_text(const FabPriceTierReport& report) {
    std::ostringstream out;
    out.imbue(std::locale::classic());
    out << std::setprecision(15) << report.profile << '@' << report.version << " crossings "
        << report.crossings.size() << " (" << report.conditions << ")" << '\n';
    for (const auto& c : report.crossings) {
        const auto& l = c.limit;
        out << l.name << (l.minimum ? " below " : " above ") << l.value << ' ' << l.unit
            << " count " << c.count << " features_to_change_count " << c.features_to_change_count
            << ' ' << l.source << " read " << l.date << '\n';
        for (const auto& f : c.features) {
            out << "  ";
            subject_text(out, f.subject);
            if (f.other) {
                out << " and ";
                subject_text(out, *f.other);
            }
            out << " measured " << f.measured << ' ' << l.unit << '\n';
        }
    }
    for (const auto& u : report.unchecked) out << "unchecked " << quote(u) << '\n';
    return out.str();
}

}  // namespace kr
