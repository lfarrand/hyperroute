// SPDX-License-Identifier: AGPL-3.0-or-later
#include "kr/backdrill.hpp"

#include "board_shapes.hpp"
#include "kr/audit_report.hpp"
#include "kr/via_stubs.hpp"

#include <algorithm>
#include <cmath>
#include <iomanip>
#include <locale>
#include <sstream>
#include <stdexcept>
#include <tuple>

namespace kr {
namespace {
[[noreturn]] void risk(const std::string& reason) {
    throw std::invalid_argument("backdrill.must_not_cut_risk: " + reason);
}

// The point and diameter must be representable without rounding the drill file.
long long nm(double um) {
    if (!std::isfinite(um) || std::abs(um) > 1e8) risk("dimension out of range");
    const auto n = std::llround(um * 1000);
    if (std::abs(um * 1000 - static_cast<double>(n)) > 0.0001) risk("sub-nm dimension");
    return n;
}

struct Contact {
    bool connected = false;
    bool zone = false;
    bool other = false;  // A pad, via or drawing. Do not rely on a conditional flash.
};

// Check each candidate against the actual copper on each layer. A hole in a
// plane comes from its filled polygon, never from the zone boundary.
class Copper {
    struct Fill {
        std::string net;
        Shape shape;
        Box bounds;
    };
    const KiCadPcb& pcb;
    std::map<const KiCadPad*, detail::ExactPadGeom> pads;
    std::map<std::string, std::vector<Shape>> graphics;
    std::map<std::string, std::vector<Fill>> fills;

    void drawings(const KiCadSExpr& parent, const KiCadFootprint* fp) {
        for (const auto& item : parent.items) {
            const auto& h = item.head();
            if (fp && h == "zone") risk("footprint zone");
            if (h == "segment" || h == "arc" || h == "via" || h == "zone" || h == "pad" ||
                h == "footprint" || h == "module") continue;
            if (!detail::on_copper_layer(item)) continue;
            const auto* layer = item.find("layer");
            if (!layer || !pcb.find_layer(layer->atom_at(1)) ||
                !detail::copper_graphic_shapes(item, fp, graphics[layer->atom_at(1)]))
                risk("unsupported copper drawing");
        }
    }

public:
    explicit Copper(const KiCadPcb& board) : pcb(board), pads(detail::exact_pad_geometry(board)) {
        drawings(pcb.root, nullptr);
        for (const auto& fp : pcb.footprints) {
            const auto& node = pcb.root.items.at(fp.top_level_index);
            drawings(node, &fp);
            for (const auto* p : node.find_all("pad"))
                if (p->find("padstack")) risk("custom pad stack");
            for (const auto& p : fp.pads) {
                if (p.pad_type == "np_thru_hole" || p.copper_layers.empty()) continue;
                const auto it = pads.find(&p);
                if (it == pads.end() || it->second.unverified || it->second.shapes.empty())
                    risk("unknown pad copper");
            }
        }
        for (const auto& v : pcb.vias)
            if (!v.padstack_raw.empty() || !(v.size_um > v.drill_um && v.drill_um > 0) || v.span_layers.empty() ||
                !pcb.root.items.at(v.top_level_index).find("at"))
                risk("unknown via geometry");
        for (const auto& z : pcb.zones) {
            if (z.is_keepout) continue;
            for (const auto& layer : z.layers)
                if (pcb.find_layer(layer) && pcb.find_layer(layer)->is_copper &&
                    std::none_of(z.filled_polygons.begin(), z.filled_polygons.end(),
                                 [&](const auto& fill) { return fill.layer == layer; }))
                    risk("refill the zone on " + layer);
            for (const auto& f : z.filled_polygons) {
                if (f.pts_um.size() < 3 || !pcb.find_layer(f.layer)) risk("unknown fill geometry");
                auto shape = Shape::polygon(f.pts_um);
                const auto bounds = shape.bbox();
                fills[f.layer].push_back({z.net_name, std::move(shape), bounds});
            }
        }
    }

    Contact check(const Shape& ring, const std::string& layer, std::size_t owner, const std::string& net) const {
        Contact result;
        auto touch = [&](const std::string& name) {
            if (!net.empty() && name == net) result.connected = true;
            else result.other = true;
        };
        constexpr double epsilon = 1e-6;
        for (const auto& s : pcb.segments)
            if (s.layer == layer && dist_segment_shape(s.start_um, s.end_um, ring) <= s.width_um / 2 + epsilon)
                touch(s.net_name);
        for (const auto& a : pcb.arcs)
            if (a.layer == layer && a.distance_to_shape_um(ring) <= a.width_um / 2 + epsilon) touch(a.net_name);
        if (auto it = fills.find(layer); it != fills.end()) {
            const auto box = ring.bbox().inflated(epsilon);
            for (const auto& f : it->second) {
                if (box.x1 < f.bounds.x0 || box.x0 > f.bounds.x1 ||
                    box.y1 < f.bounds.y0 || box.y0 > f.bounds.y1) continue;
                if (dist_shape_shape(ring, f.shape) <= epsilon) {
                    touch(f.net);
                    result.zone = true;
                }
            }
        }
        for (const auto& v : pcb.vias)
            if (v.byte_start != owner && v.spans_layer(layer) &&
                dist_point_shape(v.position_um, ring) <= v.size_um / 2 + epsilon) result.other = true;
        for (const auto& [p, geom] : pads) {
            if (p->byte_start == owner || !p->on_layer(layer)) continue;
            for (const auto& shape : geom.shapes)
                if (dist_shape_shape(ring, shape) <= epsilon) result.other = true;
        }
        if (auto it = graphics.find(layer); it != graphics.end())
            for (const auto& shape : it->second)
                if (dist_shape_shape(ring, shape) <= epsilon) result.other = true;
        return result;
    }

    const std::vector<Shape>& shapes(const KiCadPad& pad) const { return pads.at(&pad).shapes; }
};

bool anchor(const KiCadSExpr& node) {
    return node.find("property") || node.find("backdrill") || node.find("tertiary_drill") ||
           node.find("post_machining") || node.find("teardrops");
}

std::string mm(long long value) {
    const auto magnitude = std::abs(value);
    return (value < 0 ? "-" : "") + std::to_string(magnitude / 1000000) + "." +
           std::to_string(1000000 + magnitude % 1000000).substr(1);
}

std::string drill_header(const BackdrillGroup& group) {
    return "M48\n; BACKDRILL FACE=" + group.face + "\n; POINT_DEPTH_UM=" + std::to_string(group.depth_um) +
           "\nFMAT,2\nMETRIC\nT01C" + mm(group.diameter_nm) + "\n%\nG90\nG05\nT01\n";
}

std::string coordinates(const BackdrillHit& h) {
    return "X" + mm(h.x_nm) + "Y" + mm(h.y_nm);
}

std::string filename(const BackdrillGroup& group, std::size_t i) {
    return "backdrill-" + group.face + "-" + std::to_string(i + 1) + ".drl";
}

void render(BackdrillPlan& plan, const BackdrillProcess& process) {
    std::ostringstream table;
    table.imbue(std::locale::classic());
    table << "file,face,diameter_nm,x_nm,y_nm,contact_layer,contact_um,min_um,max_um,depth_um,worst_stub_um\n"
          << std::fixed << std::setprecision(6);
    for (std::size_t i = 0; i < plan.groups.size(); ++i) {
        const auto& group = plan.groups[i];
        const auto name = filename(group, i);
        auto& file = plan.files[name];
        file = drill_header(group);
        for (const auto& hit : group.hits) {
            const double worst = hit.worst_stub_um.value_or(
                hit.contact_um - group.depth_um + process.point_height_um + process.depth_tol_um);
            table << name << ',' << group.face << ',' << group.diameter_nm << ',' << hit.x_nm << ',' << hit.y_nm
                  << ',' << hit.contact_layer << ',' << hit.contact_um << ',' << group.min_um << ',' << group.max_um
                  << ',' << group.depth_um << ',' << worst << '\n';
            file += coordinates(hit) + "\n";
        }
        file += "M30\n";
    }
    plan.schedule = table.str();
}
}  // namespace

std::string suppress_unused_pads(const KiCadPcb& pcb, const PadRetention& keep) {
    const auto names = pcb.copper_layer_names();
    auto unknown = keep.anchors;
    for (const auto& v : pcb.vias) unknown.erase(v.uuid);
    for (const auto& fp : pcb.footprints) {
        unknown.erase(fp.uuid);
        for (const auto& pad : fp.pads) unknown.erase(pad.uuid);
    }
    if (keep.anchors.contains("") || !unknown.empty()) throw std::invalid_argument("Unknown anchor UUID");
    for (const auto& layer : keep.layers)
        if (std::find(names.begin(), names.end(), layer) == names.end())
            throw std::invalid_argument("Unknown retained copper layer: " + layer);
    if (names.size() < 3) return pcb.raw_text;
    const Copper copper(pcb);
    struct Edit { std::size_t end; std::string text; };
    std::map<std::size_t, Edit, std::greater<>> edits;
    auto suppress = [&](const KiCadSExpr& node, const std::string& net, const std::vector<Shape>& shapes) {
        if (net.empty() || anchor(node)) return;
        const auto* mode = node.find("remove_unused_layers");
        if ((mode && mode->atom_at(1) != "no") || node.find("zone_layer_connections")) return;
        std::string zones = "(zone_layer_connections";
        bool unused = false;
        for (std::size_t i = 1; i + 1 < names.size(); ++i) {
            const auto& layer = names[i];
            bool contact = false, plane = false;
            for (const auto& shape : shapes) {
                const auto c = copper.check(shape, layer, node.byte_start, net);
                if (c.other) return;
                contact |= c.connected;
                plane |= c.zone;
            }
            // A zone override without a real contact disappears on refill.
            if (!contact && keep.layers.contains(layer)) return;
            if (plane) zones += " \"" + layer + "\"";
            unused |= !contact;
        }
        if (!unused) return;
        if (mode) edits.emplace(mode->byte_start, Edit{mode->byte_end, ""});
        if (const auto* ends = node.find("keep_end_layers")) edits.emplace(ends->byte_start, Edit{ends->byte_end, ""});
        const auto pos = node.byte_end - 1;
        edits.emplace(pos, Edit{pos, " (remove_unused_layers yes) (keep_end_layers yes) " + zones + ")"});
    };
    for (const auto& v : pcb.vias) {
        if (v.locked || v.free || keep.anchors.contains(v.uuid) || v.via_type != "through" ||
            v.span_layers.size() != names.size()) continue;
        suppress(pcb.root.items.at(v.top_level_index), v.net_name, {Shape::circle(v.position_um, v.size_um / 2)});
    }
    for (const auto& fp : pcb.footprints) {
        if (fp.locked || keep.anchors.contains(fp.uuid) || fp.reference.starts_with("TP") ||
            fp.reference.starts_with("MH") || fp.library_id.find("MountingHole") != std::string::npos ||
            fp.library_id.find("TestPoint") != std::string::npos) continue;
        const auto nodes = pcb.root.items.at(fp.top_level_index).find_all("pad");
        for (const auto& p : fp.pads) {
            if (p.pad_type != "thru_hole" || p.locked || p.pad_number.empty() || keep.anchors.contains(p.uuid) ||
                p.copper_layers.size() != names.size()) continue;
            for (const auto* node : nodes)
                if (node->byte_start == p.byte_start) suppress(*node, p.net_name, copper.shapes(p));
        }
    }
    std::string output = pcb.raw_text;
    for (const auto& [start, edit] : edits) output.replace(start, edit.end - start, edit.text);
    if (!edits.empty()) {
        const auto after = read_kicad_pcb(output);
        const auto before_partition = extract_connectivity_partition(pcb);
        const auto after_partition = extract_connectivity_partition(after);
        if (find_broken_connectivity_pair(before_partition, after_partition) ||
            find_broken_connectivity_pair(after_partition, before_partition))
            throw std::runtime_error("Suppression changed pad connectivity");
    }
    return output;
}

CheckedBackdrills check_native_backdrills(KiCadPcb pcb, const CutLimits& limits) {
    for (double n : {limits.top_tolerance_um, limits.bottom_tolerance_um, limits.registration_um, limits.clearance_um})
        if (!std::isfinite(n) || n < 0) risk("invalid tolerance");
    const auto layers = pcb.copper_layer_names();
    const int count = static_cast<int>(layers.size());
    auto layer = [&](const std::string& name) {
        return static_cast<int>(std::find(layers.begin(), layers.end(), name) - layers.begin());
    };
    std::vector<CheckedBarrel> barrels(pcb.vias.size());
    bool drilled = false;
    for (std::size_t i = 0; i < barrels.size(); ++i) {
        auto& v = pcb.vias[i];
        auto& b = barrels[i];
        b.cuts = read_via_cuts(pcb, i);
        b.conductive = surviving_via_span(normalize_span(layer(v.start_layer), layer(v.end_layer)), count, b.cuts);
        v.span_layers.assign(layers.begin() + b.conductive.from, layers.begin() + b.conductive.to + 1);
        drilled |= b.cuts.any();
    }
    BackdrillPlan plan;
    const auto centres = copper_centres_um(pcb);
    if (centres.empty()) risk("incomplete stack");
    const double thickness = centres.back() + *pcb.stackup.copper_layers.back().thickness_um / 2;
    ViaStubOptions options;
    options.top_tolerance_um = limits.top_tolerance_um;
    options.bottom_tolerance_um = limits.bottom_tolerance_um;
    options.retain_all = true;
    const auto report = audit_via_stubs(pcb, nullptr, options);
    for (const auto& u : report.unknown)
        if (barrels[u.via_index].cuts.any()) risk(u.reason);
    for (const auto& stub : report.longest) {
        auto& b = barrels[stub.via_index];
        const bool bottom = stub.side == "bottom";
        (bottom ? b.bottom : b.top) = stub;
        (bottom ? b.bottom_residual_stub_mm : b.top_residual_stub_mm) = stub.length_um / 1000;
    }
    if (!drilled) return {std::move(pcb), std::move(barrels), {}};
    const Copper copper(pcb);
    for (std::size_t i = 0; i < barrels.size(); ++i) {
        const auto& b = barrels[i];
        const auto& v = pcb.vias[i];
        for (bool bottom : {false, true}) {
            const int stop = bottom ? b.cuts.bottom_cut_end_layer : b.cuts.top_cut_end_layer;
            if (stop < 0) continue;
            const auto& stub = bottom ? b.bottom : b.top;
            const double tool = (bottom ? b.cuts.bottom_drill_mm : b.cuts.top_drill_mm) * 1000;
            const double tolerance = bottom ? limits.bottom_tolerance_um : limits.top_tolerance_um;
            const int next = bottom ? stop - 1 : stop + 1;
            const double depth = bottom ? thickness - centres[stop] : centres[stop];
            if (!stub || !stub->backdrilled || !stub->max_um || stub->contact_at_risk ||
                tool <= v.drill_um + 2 * limits.registration_um || depth <= tolerance ||
                tolerance + *pcb.stackup.copper_layers[next].thickness_um / 2 >= std::abs(centres[next] - centres[stop]))
                risk("unsafe tool or depth window");
            const auto depth_nm = nm(depth);
            if (depth_nm % 1000) risk("sub-micron depth in integer drill schedule");
            const int command = static_cast<int>(depth_nm / 1000);
            const double radius = tool / 2 + limits.registration_um + limits.clearance_um;
            const auto swept = Shape::circle(v.position_um, radius);
            for (int j = bottom ? count - 1 : 0; bottom ? j >= stop : j <= stop; j += bottom ? -1 : 1) {
                if (copper.check(swept, layers[j], v.byte_start, {}).other) risk("cut clearance on " + layers[j]);
                // A second hole remains a keepout even where its ring has been removed.
                for (std::size_t k = 0; k < barrels.size(); ++k) {
                    if (k == i || barrels[k].conductive.contains(j)) continue;
                    const auto& other = barrels[k].cuts;
                    const double d = j <= other.top_cut_end_layer ? other.top_drill_mm : other.bottom_drill_mm;
                    if (d > 0 && norm(v.position_um - pcb.vias[k].position_um) <= radius + d * 500 + limits.registration_um)
                        risk("overlapping tools");
                }
            }
            const double contact = centres[layer(stub->contact_layer)];
            plan.groups.push_back({bottom ? "bottom" : "top", nm(tool), command, command, command,
                                   {{nm(v.position_um.x), -nm(v.position_um.y), stub->contact_layer,
                                     bottom ? thickness - contact : contact, command, command, stub->max_um}}});
        }
    }
    render(plan, {0, 0, 0, 0, 0});
    verify_backdrills(plan, plan.files);
    return {std::move(pcb), std::move(barrels), std::move(plan)};
}

CheckedBackdrills edit_native_backdrill(const KiCadPcb& pcb, std::size_t index, Vec2 pos, double size,
                                       double drill, const ViaCuts& cuts, const CutLimits& limits) {
    const auto& v = pcb.vias.at(index);
    const auto& node = pcb.root.items.at(v.top_level_index);
    const auto old = read_via_cuts(pcb, index);
    if (v.locked || v.via_type != "through" || !(size > drill && drill > 0) ||
        (old.top_cut_end_layer >= 0 && cuts.top_cut_end_layer < 0) ||
        (old.bottom_cut_end_layer >= 0 && cuts.bottom_cut_end_layer < 0)) risk("invalid edit or missing face");
    const auto layers = pcb.copper_layer_names();
    const int n = static_cast<int>(layers.size());
    surviving_via_span({0, n - 1}, n, cuts);
    std::string text = pcb.raw_text;
    std::map<std::size_t, std::pair<std::size_t, std::string>, std::greater<>> edits;
    auto replace = [&](const char* key, const std::string& value) {
        const auto nodes = node.find_all(key);
        if (nodes.size() != 1) risk("missing or ambiguous via field");
        const auto& field = *nodes.front();
        edits[field.byte_start] = {field.byte_end - field.byte_start, "(" + std::string(key) + " " + value + ")"};
    };
    replace("at", mm(nm(pos.x)) + " " + mm(nm(pos.y)));
    replace("size", mm(nm(size)));
    replace("drill", mm(nm(drill)));
    std::string added;
    for (bool bottom : {false, true}) {
        const int stop = bottom ? cuts.bottom_cut_end_layer : cuts.top_cut_end_layer;
        if (stop < 0) continue;
        const auto& face = bottom ? layers.back() : layers.front();
        const auto* primary = node.find("backdrill");
        const auto* pair = primary ? primary->find("layers") : nullptr;
        const bool existing = (bottom ? old.bottom_cut_end_layer : old.top_cut_end_layer) >= 0;
        const bool first = existing ? pair && (pair->atom_at(1) == face || pair->atom_at(2) == face)
                                    : !primary && added.empty();
        const char* key = first ? "backdrill" : "tertiary_drill";
        const auto tool = bottom ? cuts.bottom_drill_mm : cuts.top_drill_mm;
        const auto value = "(size " + mm(nm(tool * 1000)) + ") (layers " + quote_kicad_string(face) +
                           " " + quote_kicad_string(layers[stop]) + ")";
        if (existing) replace(key, value);
        else added += " (" + std::string(key) + " " + value + ")";
    }
    edits[node.byte_end - 1] = {0, added};
    for (const auto& [offset, replacement] : edits) text.replace(offset, replacement.first, replacement.second);
    auto result = check_native_backdrills(read_kicad_pcb(text), limits);
    if (result.barrels.at(index).cuts != cuts) risk("cut changed on reload");
    // A move can detach a contact even when the new tool sweep is clear.
    if (find_broken_connectivity_pair(extract_connectivity_partition(pcb),
                                      extract_connectivity_partition(result.pcb)))
        risk("edit disconnects pins");
    return result;
}

BackdrillPlan plan_backdrills(const KiCadPcb& pcb, const BackdrillProcess& process) {
    const auto& [stub, oversize, registration, tolerance, point] = process;
    if (stub < 0 || registration < 0 || tolerance < 0 || point < 0 || oversize <= 2LL * registration)
        risk("invalid process or insufficient tool overlap");
    const auto layers = pcb.copper_layer_names();
    const auto centres = copper_centres_um(pcb);
    if (centres.empty()) risk("incomplete stack");
    // Count half-nanometres. Odd foil thicknesses put centres between two
    // nanometres. An exact touch of the near foil is unsafe.
    constexpr long long units = 2000;
    std::vector<long long> centre, half;
    for (std::size_t i = 0; i < centres.size(); ++i) {
        centre.push_back(nm(centres[i] * 2));
        half.push_back(nm(*pcb.stackup.copper_layers[i].thickness_um));
    }
    const auto thickness = centre.back() + half.back();
    const Copper copper(pcb);
    std::vector<BackdrillGroup> cuts;
    for (const auto& v : pcb.vias) {
        if (v.via_type != "through") continue;
        if (v.span_layers.size() != layers.size() || v.net_name.empty() ||
            anchor(pcb.root.items.at(v.top_level_index))) risk("unknown or modified through barrel");
        const auto ring = Shape::circle(v.position_um, v.size_um / 2);
        const auto diameter = nm(v.drill_um + oversize);
        const auto swept = Shape::circle(v.position_um, (v.drill_um + oversize) / 2 + registration);
        std::vector<bool> connected, blocked;
        for (const auto& layer : layers) {
            const auto c = copper.check(ring, layer, v.byte_start, v.net_name);
            if (c.other) risk("ambiguous contact on " + layer);
            connected.push_back(c.connected);
            // An empty net makes all surrounding copper an obstruction, including the same net.
            blocked.push_back(copper.check(swept, layer, v.byte_start, {}).other);
        }
        if (std::none_of(connected.begin(), connected.end(), [](bool c) { return c; }))
            risk("no barrel contact on " + v.net_name);
        for (bool bottom : {false, true}) {
            auto stop = thickness;
            for (std::size_t j = 0; j < layers.size(); ++j) {
                const auto i = bottom ? layers.size() - 1 - j : j;
                const auto depth = bottom ? thickness - centre[i] : centre[i];
                if (blocked[i] || connected[i]) stop = std::min(stop, depth - half[i]);
                if (!connected[i]) continue;
                if (!j || depth <= stub * units) break;
                // The shallowest full-width cut must remove enough barrel.
                // At maximum depth even the tool point must miss the near foil surface.
                const auto lower = (depth + units - 1) / units - stub + tolerance + point;
                const auto upper = (stop - 1) / units - tolerance;
                if (stop <= 0 || lower > upper) risk("no safe depth for " + v.net_name + " at " + layers[i]);
                const int lo = static_cast<int>(lower), hi = static_cast<int>(upper);
                cuts.push_back({bottom ? "bottom" : "top", diameter, lo, hi, 0,
                                {{nm(v.position_um.x), -nm(v.position_um.y), layers[i],
                                  static_cast<double>(depth) / units, lo, hi}}});
                break;
            }
        }
    }

    // The earliest upper bound is common to all later intervals that include it.
    std::sort(cuts.begin(), cuts.end(), [](const auto& a, const auto& b) {
        const auto key = [](const auto& g) {
            return std::tie(g.face, g.diameter_nm, g.max_um, g.min_um, g.hits[0].x_nm, g.hits[0].y_nm);
        };
        return key(a) < key(b);
    });
    BackdrillPlan plan;
    for (auto& cut : cuts) {
        if (!plan.groups.empty()) {
            auto& last = plan.groups.back();
            if (last.face == cut.face && last.diameter_nm == cut.diameter_nm && cut.min_um <= last.max_um) {
                last.min_um = std::max(last.min_um, cut.min_um);
                last.hits.push_back(std::move(cut.hits.front()));
                continue;
            }
        }
        plan.groups.push_back(std::move(cut));
    }
    for (auto& g : plan.groups) g.depth_um = g.min_um + (g.max_um - g.min_um) / 2;
    render(plan, process);
    return plan;
}

void verify_backdrills(const BackdrillPlan& plan, const std::map<std::string, std::string>& returned) {
    if (returned.size() != plan.groups.size()) risk("wrong drill file count");
    for (std::size_t i = 0; i < plan.groups.size(); ++i) {
        const auto& group = plan.groups[i];
        const auto name = filename(group, i);
        const auto file = returned.find(name);
        if (file == returned.end()) risk("missing " + name);
        if (group.depth_um < group.min_um || group.depth_um > group.max_um) risk("unsafe group depth");
        std::multiset<std::string> pending;
        for (const auto& hit : group.hits) {
            if (group.depth_um < hit.min_um || group.depth_um > hit.max_um) risk("unsafe hit depth");
            pending.insert(coordinates(hit));
        }
        // Accept only this absolute, metric, one-tool dialect. Ignore line
        // endings and hit order. No unparsed modal command can alter a hit.
        std::istringstream input(file->second), header(drill_header(group));
        std::string line, expected;
        auto next = [&]() {
            if (!std::getline(input, line)) return false;
            if (line.ends_with('\r')) line.pop_back();
            return true;
        };
        while (std::getline(header, expected))
            if (!next() || line != expected) risk("face, depth, tool or mode mismatch in " + name);
        while (next() && line != "M30") {
            const auto it = pending.find(line);
            if (it == pending.end()) risk("unexpected drill hit or command in " + name);
            pending.erase(it);
        }
        if (!input || next() || !pending.empty()) risk("incomplete or extra drill data in " + name);
    }
}
}  // namespace kr
