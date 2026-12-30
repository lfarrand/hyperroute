// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#include "kr/test_program_gen.hpp"

#include "kr/kicad_pcb.hpp"
#include "kr/part_data.hpp"
#include "kr/placement_io.hpp"
#include "test_fixture.hpp"

#include <algorithm>
#include <charconv>
#include "kr/portable_from_chars.hpp"
#include <cmath>
#include <iomanip>
#include <limits>
#include <locale>
#include <numbers>
#include <sstream>
#include <stdexcept>
#include <tuple>

namespace kr {

TestProgramProfile TestProgramProfile::flying_probe() {
    TestProgramProfile p;
    p.method = ProbeMethod::FlyingProbe;
    p.diameter_um = 400;
    p.pitch_um = 600;
    p.shaft_radius_um = 300;
    return p;
}

namespace {
using Names = std::vector<std::string>;
using Sites = std::vector<std::size_t>;
using Choices = std::map<std::string, Sites>;
using Contacts = std::vector<TestContact>;
using Graph = std::map<std::string, std::set<std::string>>;

TestNetPair ordered(const std::string& a, const std::string& b) {
    return std::minmax(a, b);
}

void validate(const TestProgramProfile& p, const std::set<std::string>& nets) {
    for (double v : {p.diameter_um, p.pitch_um, p.cone_half_angle_deg, p.tip_radius_um,
                     p.shaft_radius_um, p.continuity_max_ohm, p.isolation_min_ohm})
        if (!std::isfinite(v) || v <= 0) throw std::invalid_argument("Invalid probe or electrical limit");
    if (!std::isfinite(p.edge_um) || p.edge_um < 0 || !std::isfinite(p.adjacency_um) || p.adjacency_um < 0 ||
        p.cone_half_angle_deg >= 90 || p.tip_radius_um > p.shaft_radius_um ||
        p.pitch_um < 2 * p.shaft_radius_um || (p.method == ProbeMethod::FlyingProbe && p.channels > 4))
        throw std::invalid_argument("Invalid fixture geometry or channel count");
    for (const auto& [side, boxes] : p.keepouts_um)
        for (const auto& b : boxes)
            if ((side != "F.Cu" && side != "B.Cu") || !(b.x0 < b.x1 && b.y0 < b.y1))
                throw std::invalid_argument("Invalid probe keepout");
    for (const auto& [ref, pct] : p.tolerance_pct)
        if (!(pct >= 0 && pct < 100)) throw std::invalid_argument("Invalid tolerance on " + ref);
    for (const auto& [ref, drop] : p.diode_drop_v)
        if (!std::isfinite(drop) || drop <= 0) throw std::invalid_argument("Invalid drop on " + ref);
    std::set<std::string> supplies;
    for (const auto& r : p.rails) {
        if (!nets.contains(r.supply) || !nets.contains(r.return_net) || r.supply == r.return_net ||
            !supplies.insert(r.supply).second || !std::isfinite(r.min_ohm) || r.min_ohm <= 0 ||
            r.nominal_v == 0 || !(r.tolerance_pct >= 0 && r.tolerance_pct < 100) ||
            !std::isfinite(r.nominal_v * (1 + r.tolerance_pct / 100)))
            throw std::invalid_argument("Unknown or invalid rail " + r.supply);
    }
    for (const auto& name : p.energized_nodes)
        if (!supplies.contains(name)) throw std::invalid_argument("Unknown energized node " + name);
}

bool dedicated(const KiCadFootprint& fp, const KiCadSExpr& raw) {
    const auto* prop = raw.find("property");
    return (prop && prop->size() > 1 && prop->atom_at(1) == "pad_prop_testpoint") ||
           (fp.pads.size() == 1 && (fp.library_id.starts_with("TestPoint:TestPoint_Pad") ||
            (fp.reference.starts_with("TP") && fp.reference.size() > 2 &&
             fp.reference.find_first_not_of("0123456789", 2) == std::string::npos)));
}

double margin(const KiCadSExpr* node, std::string_view field, double fallback) {
    const auto* m = node ? node->find(field) : nullptr;
    return m ? m->number_at(1) * 1000 : fallback;
}

struct Body {
    std::string side;
    const PlacementCourtyard& shape;
    double radius;
};

void audit(const KiCadPcb& pcb, const TestProgramProfile& p, ElectricalTestProgram& out) {
    const auto board = extract_placement_board(pcb);
    const auto heights = resolve_part_heights(pcb, board, p.heights);
    std::vector<Body> bodies;
    const double slope = std::tan(p.cone_half_angle_deg * std::numbers::pi / 180);
    for (std::size_t i = 0; i < pcb.footprints.size(); ++i) {
        const auto& fp = pcb.footprints[i];
        const auto& part = board.parts.at(i);
        if (!detail::fitted_for_test(pcb, fp)) continue;
        const auto* pad = pcb.root.items.at(fp.top_level_index).find("pad");
        if (pad && fp.pads.size() == 1 && fp.pads[0].pad_type != "thru_hole" && dedicated(fp, *pad)) continue;
        const auto& shape = part.body_world.empty() ? part.active_courtyard() : part.body_world;
        if (shape.empty()) {
            out.warnings.push_back("Missing body outline " + fp.reference);
            continue;
        }
        const auto h = heights.parts.at(i).mm;
        if (!h) out.warnings.push_back("Assumed shaft clearance " + fp.reference);
        const auto radius = h ? std::min(p.shaft_radius_um, p.tip_radius_um + *h * 1000 * slope) : p.shaft_radius_um;
        bodies.push_back({part.side == PlacementSide::Front ? "F.Cu" : "B.Cu", shape, radius});
    }
    const auto check = [&](const TestContact& t, double drill) -> std::string {
        if (p.do_not_probe.contains(t.net) || p.unavailable_sites.contains(t.site)) return "unavailable";
        if (t.kind == ContactKind::Smd && !p.allow_smd) return "smd_disabled";
        if (t.diameter_um < std::max(p.diameter_um, 2 * p.tip_radius_um) || t.diameter_um <= drill)
            return "diameter";
        const auto pos = t.position_um;
        if (!board.inside_outline(pos)) return "outside_or_missing_outline";
        for (const auto& ring : board.outlines)
            if (dist_point_polyline_closed(pos, ring) < p.edge_um) return "edge";
        for (const auto& cut : board.cutouts)
            if (dist_point_shape(pos, cut) < p.edge_um) return "edge";
        if (auto it = p.keepouts_um.find(t.side); it != p.keepouts_um.end())
            for (const auto& b : it->second)
                if (dist_point_shape(pos, Shape::rect(b.x0, b.y0, b.x1, b.y1)) <= p.tip_radius_um)
                    return "keepout";
        for (const auto& b : bodies) {
            if (t.side != b.side || !b.shape.bbox_um.inflated(b.radius).contains(pos)) continue;
            for (const auto& s : b.shape.shapes_world)
                if (dist_point_shape(pos, s) <= b.radius) return "shadow";
        }
        return {};
    };
    const auto add = [&](TestContact t, double drill, double expansion) {
        t.diameter_um = std::max(0.0, t.diameter_um + 2 * std::min(0.0, expansion));
        if (t.rejection.empty()) t.rejection = check(t, drill);
        out.contacts.push_back(std::move(t));
    };
    const auto global = margin(pcb.root.find("setup"), "pad_to_mask_clearance", 0);
    for (const std::string side : {"B.Cu", "F.Cu"}) {
        for (const auto& fp : pcb.footprints) {
            const auto& node = pcb.root.items.at(fp.top_level_index);
            auto pads = node.find_all("pad");
            std::erase_if(pads, [](const auto* pad) { return pad->size() < 4; });
            const auto inherited = margin(&node, "solder_mask_margin", global);
            for (std::size_t i = 0; i < fp.pads.size(); ++i) {
                const auto& pad = fp.pads[i];
                if (pad.net_name.empty() || !pad.on_layer(side) || pad.pad_type == "np_thru_hole") continue;
                const auto& raw = *pads.at(i);
                const auto* layers = raw.find("layers");
                bool opening = false;
                for (std::size_t j = 1; layers && j < layers->size(); ++j) {
                    const auto& l = layers->atom_at(j);
                    if (l == "*.Mask" || l == "F&B.Mask" || l == (side == "B.Cu" ? "B.Mask" : "F.Mask"))
                        opening = true;
                }
                const auto* remove = raw.find("remove_unused_layers");
                const auto* keep = raw.find("keep_end_layers");
                const bool pin = pad.pad_type == "thru_hole";
                const bool uncertain = raw.find("padstack") ||
                    (remove && (remove->size() < 2 || remove->atom_at(1) != "no") &&
                     !(pin && keep && keep->size() > 1 && keep->atom_at(1) == "yes")) ||
                    (pad.pad_shape != "circle" && pad.pad_shape != "rect" &&
                     pad.pad_shape != "oval" && pad.pad_shape != "roundrect");
                const auto kind = dedicated(fp, raw) ? ContactKind::TestPad :
                                  pin ? ContactKind::ThroughHole : ContactKind::Smd;
                add({pad.net_name, fp.reference + "." + pad.pad_number, side,
                     pad.position_um + rotate(pad.drill_offset_um, -pad.rotation_deg),
                     std::min(pad.size_um.x, pad.size_um.y), kind,
                     !opening ? "masked" : uncertain ? "unknown_land" : ""},
                    std::max(pad.drill_size_um.x, pad.drill_size_um.y), margin(&raw, "solder_mask_margin", inherited));
            }
        }
        for (std::size_t i = 0; i < pcb.vias.size(); ++i) {
            const auto& v = pcb.vias[i];
            if (v.net_name.empty() || !v.spans_layer(side)) continue;
            const auto cover = pcb.effective_protection(v);
            const bool open = side == "B.Cu" ?
                cover.tent_back == ViaFeature::No && cover.cover_back == ViaFeature::No :
                cover.tent_front == ViaFeature::No && cover.cover_front == ViaFeature::No;
            const bool unknown = !v.padstack_raw.empty() || (v.remove_unused_layers && !v.keep_end_layers);
            add({v.net_name, v.uuid.empty() ? "via#" + std::to_string(i) : v.uuid, side, v.position_um,
                 v.size_um, ContactKind::Via, !open ? "covered" : unknown ? "unknown_land" : ""},
                v.drill_um, margin(&pcb.root.items.at(v.top_level_index), "solder_mask_margin", global));
        }
    }
    std::map<std::string, std::string> site_nets;
    for (const auto& t : out.contacts)
        if (site_nets.emplace(t.site, t.net).first->second != t.net)
            throw std::invalid_argument("Ambiguous contact " + t.site);
    std::sort(out.contacts.begin(), out.contacts.end(), [](const auto& a, const auto& b) {
        return std::tie(a.net, a.side, a.kind, a.site, a.position_um.x, a.position_um.y) <
               std::tie(b.net, b.side, b.kind, b.site, b.position_um.x, b.position_um.y);
    });
}

bool fits(const Contacts& c, std::size_t index, const Sites& used, double pitch) {
    const auto& t = c[index];
    for (auto other : used)
        if (t.site == c[other].site || (t.side == c[other].side &&
            norm(t.position_um - c[other].position_um) < pitch)) return false;
    return true;
}

// Optimise each independent conflict component separately. One primary pin
// per net maximises nodal coverage. Spare continuity pins come afterwards.
Sites primary(const Contacts& c, double pitch, const std::string& side) {
    Choices choices;
    Graph conflicts;
    for (std::size_t i = 0; i < c.size(); ++i) {
        if (!c[i].rejection.empty() || (!side.empty() && c[i].side != side)) continue;
        choices[c[i].net].push_back(i);
        for (std::size_t j = 0; j < i; ++j)
            if (c[j].rejection.empty() && c[i].net != c[j].net && c[i].side == c[j].side &&
                norm(c[i].position_um - c[j].position_um) < pitch) {
                conflicts[c[i].net].insert(c[j].net);
                conflicts[c[j].net].insert(c[i].net);
            }
    }
    std::set<std::string> seen;
    Sites pins;
    for (const auto& [seed, sites] : choices) {
        if (!conflicts.contains(seed)) {
            pins.push_back(sites.front());
            continue;
        }
        if (!seen.insert(seed).second) continue;
        Names group{seed};
        for (std::size_t i = 0; i < group.size(); ++i)
            for (const auto& adjacent : conflicts[group[i]])
                if (seen.insert(adjacent).second) group.push_back(adjacent);
        std::stable_sort(group.begin(), group.end(), [&](const auto& a, const auto& b) {
            return choices.at(a).size() < choices.at(b).size();
        });
        Sites best, current;
        const auto search = [&](auto&& self, std::size_t i) -> void {
            if (current.size() + group.size() - i <= best.size()) return;
            if (i == group.size()) {
                best = current;
                return;
            }
            for (auto k : choices.at(group[i])) {
                if (!fits(c, k, current, pitch)) continue;
                current.push_back(k);
                self(self, i + 1);
                current.pop_back();
                if (best.size() == group.size()) return;
            }
            self(self, i + 1);
        };
        search(search, 0);
        pins.insert(pins.end(), best.begin(), best.end());
    }
    return pins;
}

Choices assign(ElectricalTestProgram& out, const TestProgramProfile& p) {
    Choices access;
    auto& c = out.contacts;
    if (p.method == ProbeMethod::FlyingProbe) {
        for (std::size_t i = 0; i < c.size(); ++i)
            if (c[i].rejection.empty()) access[c[i].net].push_back(i);
        return access;
    }
    auto pins = primary(c, p.pitch_um, "B.Cu");
    std::string face = "B.Cu";
    for (const std::string other : {"F.Cu", ""}) {
        auto alternative = primary(c, p.pitch_um, other);
        if (alternative.size() > pins.size()) {
            pins = std::move(alternative);
            face = other;
        }
    }
    out.dual_sided = face.empty();
    for (auto i : pins) c[i].pin = ++out.fixture_pins;
    for (std::size_t i = 0; i < c.size(); ++i) {
        if (c[i].pin || !c[i].rejection.empty()) continue;
        if (!face.empty() && face != c[i].side) c[i].rejection = "other_face";
        else if (!fits(c, i, pins, p.pitch_um)) c[i].rejection = "pitch_or_duplicate";
        else {
            pins.push_back(i);
            c[i].pin = ++out.fixture_pins;
        }
    }
    for (auto i : pins) {
        access[c[i].net].push_back(i);
        double nearest = std::numeric_limits<double>::infinity();
        for (auto j : pins)
            if (i != j && c[i].side == c[j].side)
                nearest = std::min(nearest, norm(c[i].position_um - c[j].position_um));
        if (nearest >= 2540) ++out.pins_100_mil;
        else if (nearest >= 1905) ++out.pins_75_mil;
        else ++out.pins_50_mil;
    }
    return access;
}

struct Copper {
    std::string net;
    Shape shape;
    Box box;
};

// Sweep by left edge within each layer. Include routed copper even where the
// two probe sites are far apart. Arc chords enclose the original stroke.
std::set<TestNetPair> neighbors(const KiCadPcb& pcb, const TestProgramProfile& p,
                                std::set<std::string>& nets) {
    std::map<std::string, std::vector<Copper>> layers;
    const auto add = [&](const std::string& net, const std::string& layer, Shape shape) {
        if (net.empty()) return;
        nets.insert(net);
        const auto box = shape.bbox();
        layers[layer].push_back({net, std::move(shape), box});
    };
    for (const auto& n : pcb.nets)
        if (!n.name.empty()) nets.insert(n.name);
    for (const auto& fp : pcb.footprints)
        for (const auto& pad : fp.pads)
            for (const auto& l : pad.copper_layers) add(pad.net_name, l, pad.copper_shape_world());
    for (const auto& v : pcb.vias)
        for (const auto& l : v.span_layers) add(v.net_name, l, Shape::circle(v.position_um, v.size_um / 2));
    const auto track = [&](const KiCadSegment& t) {
        add(t.net_name, t.layer, Shape::capsule(t.start_um, t.end_um, t.width_um / 2));
    };
    for (const auto& t : pcb.segments) track(t);
    for (const auto& arc : pcb.arcs)
        for (const auto& t : arc.chords(true)) track(t);
    for (const auto& zone : pcb.zones)
        for (const auto& fill : zone.filled_polygons)
            add(fill.net_name.empty() ? zone.net_name : fill.net_name, fill.layer, Shape::polygon(fill.pts_um));

    std::set<TestNetPair> pairs;
    for (auto& [layer, objects] : layers) {
        std::sort(objects.begin(), objects.end(), [](const auto& a, const auto& b) { return a.box.x0 < b.box.x0; });
        for (auto a = objects.begin(); a != objects.end(); ++a) {
            const auto box = a->box.inflated(p.adjacency_um);
            for (auto b = a + 1; b != objects.end() && b->box.x0 <= box.x1; ++b) {
                if (a->net == b->net || b->box.y1 < box.y0 || b->box.y0 > box.y1) continue;
                const auto key = ordered(a->net, b->net);
                if (!pairs.contains(key) && dist_shape_shape(a->shape, b->shape) <= p.adjacency_um)
                    pairs.insert(key);
            }
        }
    }
    for (const auto& [a, b] : p.isolation_pairs) {
        if (a == b || !nets.contains(a) || !nets.contains(b)) throw std::invalid_argument("Invalid isolation pair");
        pairs.insert(ordered(a, b));
    }
    for (const auto& n : nets)
        if (n == "VDD" || n == "VCC" || n == "VBAT" || n.starts_with("+"))
            for (const auto* gnd : {"GND", "AGND", "DGND"})
                if (nets.contains(gnd)) pairs.insert(ordered(n, gnd));
    for (const auto& r : p.rails) pairs.insert(ordered(r.supply, r.return_net));
    return pairs;
}

struct Scheduler {
    ElectricalTestProgram& out;
    const TestProgramProfile& profile;
    const Choices& access;

    // Each step is a separate time slot. Try alternate sites before declining
    // a simultaneous measurement. No partial channel assignment survives.
    bool connect(ElectricalTestStep& s) const {
        Names nodes{s.from, s.to};
        nodes.insert(nodes.end(), s.guard_nets.begin(), s.guard_nets.end());
        s.connections.clear();
        if (nodes.size() > profile.channels) {
            s.reason = "insufficient_channels";
            return false;
        }
        Sites used;
        const auto place = [&](auto&& self, std::size_t i) -> bool {
            if (i == nodes.size()) return true;
            const auto it = access.find(nodes[i]);
            if (it == access.end()) return false;
            for (auto k : it->second) {
                const auto& site = out.contacts[k].site;
                if ((i == 0 && !s.from_site.empty() && site != s.from_site) ||
                    (i == 1 && !s.to_site.empty() && site != s.to_site) ||
                    !fits(out.contacts, k, used, profile.pitch_um)) continue;
                used.push_back(k);
                if (self(self, i + 1)) return true;
                used.pop_back();
            }
            return false;
        };
        if (!place(place, 0)) {
            s.reason = "fixture_change";
            return false;
        }
        s.reason.clear();
        for (auto k : used) s.connections.push_back({k, s.connections.size() + 1});
        return true;
    }

    void continuity() const {
        std::map<std::string, std::string> nets;
        std::map<std::string, Names> sites;
        for (const auto& t : out.contacts) {
            nets[t.site] = t.net;
            auto& ids = sites[t.net];
            if (t.rejection.empty() && std::find(ids.begin(), ids.end(), t.site) == ids.end()) ids.push_back(t.site);
        }
        std::set<TestNetPair> pairs;
        for (const auto& [a, b] : profile.continuity_pairs) {
            if (a == b || !nets.contains(a) || !nets.contains(b) || nets.at(a) != nets.at(b))
                throw std::invalid_argument("Invalid continuity pair");
            pairs.insert(ordered(a, b));
        }
        for (const auto& [net, ids] : sites)
            for (std::size_t i = 1; i < ids.size(); ++i) pairs.insert(ordered(ids.front(), ids[i]));
        for (const auto& [a, b] : pairs) {
            auto& s = out.steps.emplace_back();
            s.operation = "continuity";
            s.from = s.to = nets.at(a);
            s.from_site = a;
            s.to_site = b;
            s.unit = "ohm";
            s.maximum = profile.continuity_max_ohm;
            connect(s);
        }
    }
};

// Find a shunt path excluding the component group itself. Any valid guard
// cut must meet this path, so only branch on its internal nodes.
Names shunt(const Graph& graph, const ElectricalTestStep& s) {
    std::map<std::string, std::string> parent{{s.from, {}}};
    Names queue{s.from};
    for (std::size_t i = 0; i < queue.size(); ++i) {
        const auto& adjacent = graph.at(queue[i]);
        for (const auto& n : adjacent) {
            if (parent.contains(n) || (i == 0 && n == s.to) ||
                std::find(s.guard_nets.begin(), s.guard_nets.end(), n) != s.guard_nets.end()) continue;
            if (n == s.to) {
                Names path;
                for (auto v = queue[i]; v != s.from; v = parent.at(v)) path.push_back(v);
                return path;
            }
            parent.emplace(n, queue[i]);
            queue.push_back(n);
        }
    }
    return {};
}

bool guard(const Graph& graph, const Scheduler& scheduler, ElectricalTestStep& s, unsigned budget) {
    auto path = shunt(graph, s);
    if (path.empty()) return scheduler.connect(s);
    if (!budget) return false;
    std::sort(path.begin(), path.end());
    for (const auto& n : path) {
        if (!scheduler.access.contains(n)) continue;
        s.guard_nets.push_back(n);
        if (guard(graph, scheduler, s, budget - 1)) return true;
        s.guard_nets.pop_back();
    }
    return false;
}

double tolerance(const KiCadPcb& pcb, const KiCadFootprint& fp, const TestProgramProfile& p) {
    if (auto it = p.tolerance_pct.find(fp.reference); it != p.tolerance_pct.end()) return it->second;
    std::string text = fp.value;
    for (auto* prop : pcb.root.items.at(fp.top_level_index).find_all("property"))
        if (prop->size() >= 3 && prop->atom_at(1) == "Tolerance") text = prop->atom_at(2);
    const auto end = text.find('%');
    if (end == std::string::npos) return fp.reference.front() == 'R' ? 5 : 10;
    if (!end) throw std::invalid_argument("Missing tolerance on " + fp.reference);
    const auto start = text.find_last_not_of("0123456789.", end - 1) + 1;
    double pct = 0;
    const auto result = kr::from_chars_double(text.data() + start, text.data() + end, pct);
    if (result.ec != std::errc{} || result.ptr != text.data() + end || !(pct >= 0 && pct < 100))
        throw std::invalid_argument("Invalid tolerance on " + fp.reference);
    return pct;
}

std::optional<double> nominal(const KiCadFootprint& fp, const TestProgramProfile& p) {
    if (fp.reference.front() == 'D') {
        const auto it = p.diode_drop_v.find(fp.reference);
        return it == p.diode_drop_v.end() ? 0.7 : it->second;
    }
    const auto value = parse_passive_value(fp.value, fp.reference);
    if (!value) return {};
    if (fp.reference.front() == 'R') return value->resistance_ohm;
    if (fp.reference.front() == 'C') return value->capacitance_f;
    return value->inductance_h;
}

void components(const KiCadPcb& pcb, const Scheduler& scheduler) {
    auto& out = scheduler.out;
    const auto& p = scheduler.profile;
    Graph graph;
    std::map<TestNetPair, std::vector<const KiCadFootprint*>> groups;
    for (const auto& fp : pcb.footprints) {
        const auto& ref = fp.reference;
        if (ref.size() < 2 || std::string_view("RCLD").find(ref[0]) == std::string_view::npos ||
            ref[1] < '0' || ref[1] > '9' || !detail::fitted_for_test(pcb, fp)) continue;
        auto& status = out.component_status[ref];
        status = "untestable_no_access";
        if (fp.pads.size() != 2) continue;
        const auto& a = fp.pads[0].net_name;
        const auto& b = fp.pads[1].net_name;
        if (a.empty() || b.empty() || a == b) continue;
        groups[ordered(a, b)].push_back(&fp);
        graph[a].insert(b);
        graph[b].insert(a);
    }
    for (auto& [pair, group] : groups) {
        std::sort(group.begin(), group.end(), [](auto* a, auto* b) { return a->reference < b->reference; });
        const auto& first = *group.front();
        const char type = first.reference.front();
        auto& s = out.steps.emplace_back();
        s.from = pair.first;
        s.to = pair.second;
        s.operation = type == 'R' ? "resistance" : type == 'C' ? "capacitance" :
                      type == 'L' ? "inductance" : "diode_forward";
        s.unit = type == 'R' ? "ohm" : type == 'C' ? "F" : type == 'L' ? "H" : "V";
        if (type == 'D') {
            const auto& a = first.pads[0];
            const auto& b = first.pads[1];
            bool forward = a.pin_function == "A" || b.pin_function == "K";
            const bool reverse = b.pin_function == "A" || a.pin_function == "K";
            if (!forward && !reverse && a.pin_function.empty() && b.pin_function.empty() &&
                ordered(a.pad_number, b.pad_number) == TestNetPair{"1", "2"}) {
                forward = a.pad_number == "2";
                out.warnings.push_back("Assumed cathode on pin 1 of " + first.reference);
            } else if (forward == reverse) {
                s.reason = "unknown_polarity";
            }
            if (!p.diode_drop_v.contains(first.reference))
                out.warnings.push_back("Assumed 0.7 V forward drop on " + first.reference);
            s.from = forward ? a.net_name : b.net_name;
            s.to = forward ? b.net_name : a.net_name;
        }
        double mid = 0, low = 0, high = 0;
        const bool reciprocal = group.size() > 1 && type != 'C';
        const auto parallel = [reciprocal](double v) { return reciprocal ? 1 / v : v; };
        for (auto* fp : group) {
            s.references.push_back(fp->reference);
            if (fp->reference.front() != type || (type == 'D' && group.size() > 1)) {
                s.reason = "unguardable_parallel";
                continue;
            }
            const auto v = nominal(*fp, p);
            if (!v || (*v <= 0 && (type != 'R' || reciprocal))) {
                s.reason = "unknown_value";
                continue;
            }
            const double delta = *v * (tolerance(pcb, *fp, p) / 100);
            mid += parallel(*v);
            low += parallel(*v - delta);
            high += parallel(*v + delta);
        }
        if (s.reason.empty()) {
            s.nominal = parallel(mid);
            s.minimum = parallel(low);
            s.maximum = parallel(high);
            if (!std::isfinite(*s.nominal) || !std::isfinite(*s.minimum) || !std::isfinite(*s.maximum))
                throw std::invalid_argument("Nonfinite component limits");
            if (scheduler.connect(s) && !shunt(graph, s).empty()) {
                s.connections.clear();
                if (!guard(graph, scheduler, s, 1) && !guard(graph, scheduler, s, 2))
                    s.reason = "unguardable_shunt";
            }
        }
        for (const auto& ref : s.references)
            out.component_status[ref] = s.reason.empty() ? (group.size() == 1 ? "full" : "lumped_parallel") :
                s.reason == "fixture_change" ? "untestable_no_access" : s.reason;
        if (type == 'D' && s.reason.empty()) {
            auto reverse = s;
            reverse.operation = "diode_reverse";
            std::swap(reverse.from, reverse.to);
            std::swap(reverse.connections[0].contact, reverse.connections[1].contact);
            reverse.unit = "ohm";
            reverse.nominal.reset();
            reverse.minimum = p.isolation_min_ohm;
            reverse.maximum.reset();
            out.steps.push_back(std::move(reverse));
        }
    }
    std::size_t full = 0;
    for (const auto& [ref, status] : out.component_status)
        if (status == "full") ++full;
    if (!out.component_status.empty()) out.component_pct = 100.0 * full / out.component_status.size();
}

}  // namespace

ElectricalTestProgram ElectricalTestProgramGenerator::generate(const KiCadPcb& pcb, const TestProgramProfile& p) {
    std::set<std::string> nets;
    const auto pairs = neighbors(pcb, p, nets);
    validate(p, nets);
    ElectricalTestProgram out;
    out.method = p.method;
    audit(pcb, p, out);
    const auto access = assign(out, p);
    out.nets = nets.size();
    for (const auto& n : nets)
        if (!access.contains(n)) out.inaccessible.push_back(n);
    if (out.nets) out.nodal_pct = 100.0 * (out.nets - out.inaccessible.size()) / out.nets;
    Scheduler scheduler{out, p, access};
    scheduler.continuity();
    for (const auto& [a, b] : pairs) {
        auto& s = out.steps.emplace_back();
        s.operation = "isolation";
        s.from = a;
        s.to = b;
        s.unit = "ohm";
        s.minimum = p.isolation_min_ohm;
        scheduler.connect(s);
    }
    components(pcb, scheduler);
    bool blocked = std::any_of(out.steps.begin(), out.steps.end(), [](const auto& s) {
        return (s.operation == "isolation" || s.operation == "continuity") && !s.reason.empty();
    });
    for (const auto& rail : p.rails) {
        auto& s = out.steps.emplace_back();
        s.operation = "pre_power";
        s.from = rail.supply;
        s.to = rail.return_net;
        s.unit = "ohm";
        s.minimum = rail.min_ohm;
        if (!scheduler.connect(s)) blocked = true;
    }
    for (const auto& rail : p.rails) {
        auto& s = out.steps.emplace_back();
        s.operation = "voltage";
        s.from = rail.supply;
        s.to = rail.return_net;
        s.unit = "V";
        s.nominal = rail.nominal_v;
        const auto delta = std::abs(rail.nominal_v) * (rail.tolerance_pct / 100);
        s.minimum = rail.nominal_v - delta;
        s.maximum = rail.nominal_v + delta;
        if (blocked) s.reason = "pre_power_incomplete";
        else scheduler.connect(s);
    }
    return out;
}

TestReplay ElectricalTestProgramGenerator::replay(const ElectricalTestProgram& program, const TestCouponFaults& faults) {
    TestReplay result;
    Graph bridges;
    for (const auto& [a, b] : faults.bridges) {
        bridges[a].insert(b);
        bridges[b].insert(a);
    }
    for (std::size_t i = 0; i < program.steps.size(); ++i) {
        const auto& s = program.steps[i];
        if (!s.reason.empty()) {
            result.unscheduled.push_back(i);
            if (s.operation == "pre_power" || s.operation == "continuity" || s.operation == "isolation")
                result.power_blocked = true;
            continue;
        }
        if (s.operation == "voltage" && result.power_blocked) {
            result.unscheduled.push_back(i);
            continue;
        }
        if (s.operation != "continuity" && s.operation != "isolation" && s.operation != "pre_power") continue;
        const auto& a = program.contacts.at(s.connections.at(0).contact);
        const auto& b = program.contacts.at(s.connections.at(1).contact);
        std::set<std::string> reached{a.net};
        Names queue{a.net};
        for (std::size_t j = 0; j < queue.size(); ++j)
            for (const auto& n : bridges[queue[j]])
                if (reached.insert(n).second) queue.push_back(n);
        const bool lifted = faults.open_sites.contains(a.site) || faults.open_sites.contains(b.site);
        const bool connected = reached.contains(b.net) && !lifted;
        if (s.operation == "pre_power" && lifted) {
            result.power_blocked = true;
            result.unscheduled.push_back(i);
        }
        if (s.operation == "continuity") {
            if (!connected) result.opens.push_back(i);
        } else if (connected) {
            result.shorts.push_back(i);
        }
        if (!result.opens.empty() || !result.shorts.empty()) result.power_blocked = true;
    }
    return result;
}

namespace {

std::string quote(const std::string& text) {
    std::ostringstream stream;
    stream.imbue(std::locale::classic());
    stream << '"';
    for (unsigned char c : text) {
        if (c < 32) stream << "\\u" << std::hex << std::setfill('0') << std::setw(4) << static_cast<int>(c);
        else {
            if (c == '"' || c == '\\') stream << '\\';
            stream << c;
        }
    }
    stream << '"';
    return stream.str();
}

std::string list(const Names& names) {
    std::string text = "[";
    for (const auto& n : names) {
        if (text.size() > 1) text += ',';
        text += quote(n);
    }
    return text + "]";
}

std::string field(const std::string& text) {
    std::string value = "\"";
    for (char c : text) {
        if (c == '"') value += '"';
        value += c;
    }
    return value + '"';
}

void limits(std::ostream& o, const ElectricalTestStep& s, bool json) {
    const auto print = [&](const std::optional<double>& v) {
        if (v) o << *v;
        else if (json) o << "null";
    };
    if (json) o << ",\"nominal\":";
    print(s.nominal);
    o << (json ? ",\"minimum\":" : ",");
    print(s.minimum);
    o << (json ? ",\"maximum\":" : ",");
    print(s.maximum);
}

}  // namespace

std::string ElectricalTestProgram::json() const {
    std::ostringstream o;
    o.imbue(std::locale::classic());
    o << std::setprecision(std::numeric_limits<double>::max_digits10) << std::boolalpha;
    o << "{\"review_only\":true,\"method\":\"" << (method == ProbeMethod::ICT ? "ICT" : "flying_probe")
      << "\",\"nets\":" << nets << ",\"inaccessible\":" << list(inaccessible)
      << ",\"nodal_pct\":" << nodal_pct << ",\"component_pct\":" << component_pct
      << ",\"fixture_pins\":" << fixture_pins << ",\"dual_sided\":" << dual_sided
      << ",\"pins_50_mil\":" << pins_50_mil << ",\"pins_75_mil\":" << pins_75_mil
      << ",\"pins_100_mil\":" << pins_100_mil << ",\"warnings\":" << list(warnings)
      << ",\"component_status\":{";
    bool comma = false;
    for (const auto& [ref, status] : component_status) {
        if (comma) o << ',';
        comma = true;
        o << quote(ref) << ':' << quote(status);
    }
    o << "},\"contacts\":[";
    static constexpr const char* kinds[] = {"test_pad", "through_hole", "via", "smd"};
    for (std::size_t i = 0; i < contacts.size(); ++i) {
        if (i) o << ',';
        const auto& t = contacts[i];
        o << "{\"net\":" << quote(t.net) << ",\"site\":" << quote(t.site) << ",\"side\":" << quote(t.side)
          << ",\"x_um\":" << t.position_um.x << ",\"y_um\":" << t.position_um.y
          << ",\"diameter_um\":" << t.diameter_um << ",\"kind\":\"" << kinds[static_cast<unsigned>(t.kind)]
          << "\",\"pin\":" << t.pin << ",\"rejection\":" << quote(t.rejection) << '}';
    }
    o << "],\"steps\":[";
    for (std::size_t i = 0; i < steps.size(); ++i) {
        if (i) o << ',';
        const auto& s = steps[i];
        o << "{\"operation\":" << quote(s.operation) << ",\"from\":" << quote(s.from) << ",\"to\":" << quote(s.to)
          << ",\"from_site\":" << quote(s.from_site) << ",\"to_site\":" << quote(s.to_site)
          << ",\"unit\":" << quote(s.unit);
        limits(o, s, true);
        o << ",\"references\":" << list(s.references) << ",\"guard_nets\":" << list(s.guard_nets)
          << ",\"reason\":" << quote(s.reason) << ",\"connections\":[";
        for (const auto& link : s.connections) {
            if (link.channel > 1) o << ',';
            o << "{\"contact\":" << link.contact << ",\"channel\":" << link.channel << '}';
        }
        o << "]}";
    }
    return o.str() + "]}\n";
}

std::string ElectricalTestProgram::csv() const {
    std::ostringstream o;
    o.imbue(std::locale::classic());
    o << std::setprecision(std::numeric_limits<double>::max_digits10);
    o << "review_step,operation,from,to,from_site,to_site,unit,nominal,minimum,maximum,references,guard_nets,"
         "reason,channel,pin,site,side,x_um,y_um\n";
    for (std::size_t i = 0; i < steps.size(); ++i) {
        const auto& s = steps[i];
        for (std::size_t j = 0; j == 0 || j < s.connections.size(); ++j) {
            o << i << ',' << s.operation << ',' << field(s.from) << ',' << field(s.to) << ','
              << field(s.from_site) << ',' << field(s.to_site) << ',' << s.unit << ',';
            limits(o, s, false);
            o << ',' << field(list(s.references)) << ',' << field(list(s.guard_nets)) << ',' << s.reason;
            if (s.connections.empty()) o << ",,,,,,";
            else {
                const auto& link = s.connections[j];
                const auto& t = contacts.at(link.contact);
                o << ',' << link.channel << ',' << t.pin << ',' << field(t.site) << ',' << t.side << ','
                  << t.position_um.x << ',' << t.position_um.y;
            }
            o << '\n';
        }
    }
    return o.str();
}

}  // namespace kr
