// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#include "kr/antenna_tee_audit.hpp"

#include <algorithm>
#include <cmath>
#include <compare>
#include <limits>
#include <map>
#include <set>
#include <stdexcept>
#include <utility>

namespace kr {
namespace {

// Use the KiCad grid to give each intersection one key.
struct Node {
    std::string layer;
    long long x, y;
    auto operator<=>(const Node&) const = default;
    Vec2 point() const { return {x / 1000., y / 1000.}; }
};

Node node(const std::string& layer, Vec2 p) {
    return {layer, std::llround(p.x * 1000), std::llround(p.y * 1000)};
}

using Graph = std::map<Node, std::set<Node>>;

struct FeedGraph {
    Graph edges;
    std::map<Node, Node> vias;

    Node contact(Node n) const {
        for (;;) {
            auto it = vias.find(n);
            if (it == vias.end() || it->second == n) return n;
            n = it->second;
        }
    }

    Node terminal(const KiCadPad& pad) const {
        for (const auto& layer : pad.copper_layers) {
            auto n = contact(node(layer, pad.position_um));
            if (edges.contains(n)) return n;
        }
        throw std::invalid_argument("RF pad is off the feed");
    }
};

FeedGraph topology(const KiCadPcb& pcb, const std::string& net) {
    FeedGraph g;
    std::vector<KiCadSegment> lines;
    for (const auto& s : pcb.segments)
        if (s.net_name == net) lines.push_back(s);
    for (const auto& arc : pcb.arcs) {
        if (arc.net_name != net) continue;
        auto chords = arc.chords();
        lines.insert(lines.end(), chords.begin(), chords.end());
    }
    for (const auto& via : pcb.vias) {
        if (via.net_name != net) continue;
        // Merge stacked vias only where their spans share a layer.
        // Use the least key so the result does not depend on via order.
        const Node start = node(via.start_layer, via.position_um);
        for (const auto& layer : via.span_layers) {
            const Node pad = node(layer, via.position_um);
            g.vias.try_emplace(pad, pad);
            const Node a = g.contact(start), b = g.contact(pad);
            g.vias[std::max(a, b)] = std::min(a, b);
        }
    }

    // Split both tracks at a crossing. Also split a continuous track at
    // each branch end. A repeated track must not increase the degree.
    for (const auto& s : lines) {
        Vec2 a = s.start_um, b = s.end_um;
        std::set<Node> cuts{node(s.layer, a), node(s.layer, b)};
        auto tap = [&](Vec2 p) {
            if (dist_point_segment(p, a, b) <= kZeroGap) cuts.insert(node(s.layer, p));
        };
        for (const auto& [v, common] : g.vias)
            if (v.layer == s.layer) tap(v.point());
        for (const auto& t : lines) {
            if (t.layer != s.layer) continue;
            Vec2 c = t.start_um, d = t.end_um;
            tap(c);
            tap(d);
            const double den = cross(b - a, d - c);
            if (den != 0 && segments_intersect(a, b, c, d))
                cuts.insert(node(s.layer, a + (b - a) * (cross(c - a, d - c) / den)));
        }
        // On a straight line, coordinate order also gives path order.
        Node prev = g.contact(*cuts.begin());
        for (const auto& cut : cuts) {
            Node next = g.contact(cut);
            if (prev == next) continue;
            g.edges[prev].insert(next);
            g.edges[next].insert(prev);
            prev = next;
        }
    }
    return g;
}

bool isolates(const KiCadFootprint& part, RfSelector kind) {
    if (kind == RfSelector::Switch || kind == RfSelector::Diplexer) return !part.dnp;
    if (kind != RfSelector::DnpLink || !part.dnp) return false;
    const auto& value = part.value;
    return value == "0" || value == "0.0" || value == "0R" || value == "0R0" || value == "0Ω" ||
           value == "0 Ohm" || value == "0 ohm";
}

const KiCadPad& pad_on(const KiCadPcb& pcb, const std::string& net, const std::string& uuid) {
    const auto* pad = pcb.find_pad_by_uuid(uuid);
    if (uuid.empty() || !pad || pad->net_name != net) throw std::invalid_argument("Invalid RF pad");
    return *pad;
}

}  // namespace

std::vector<AntennaTee> audit_antenna_tees(const KiCadPcb& pcb, const std::string& net,
                                            const std::vector<AntennaLoad>& loads,
                                            const std::vector<AntennaSelector>& selectors) {
    if (net.empty()) throw std::invalid_argument("Specify an RF net");
    const auto g = topology(pcb, net);
    std::set<Node> selected;
    for (const auto& selector : selectors) {
        const auto& pad = pad_on(pcb, net, selector.pad_uuid);
        const auto* part = pcb.find_footprint(pad.footprint_ref);
        if (part && isolates(*part, selector.kind)) selected.insert(g.terminal(pad));
    }
    constexpr auto kTeeCode = "rf.unswitched_antenna_tee";
    std::map<Node, AntennaTee> tees;
    for (const auto& [n, neighbours] : g.edges) {
        if (neighbours.size() < 3 || selected.contains(n)) continue;
        AntennaTee tee{n.layer, n.point(), static_cast<unsigned>(neighbours.size()), 0, {}};
        tee.feed.issues.emplace_back(kTeeCode);
        tees.emplace(n, tee);
    }
    for (const auto& load : loads) {
        Node n = g.terminal(pad_on(pcb, net, load.external_pad_uuid));
        if (g.edges.at(n).size() != 1) throw std::invalid_argument("The RF connector must end a branch");
        // Follow the unique branch from its end to the first junction.
        Node prev = n;
        double length = 0;
        do {
            const auto& links = g.edges.at(n);
            Node next = *links.begin() == prev ? *links.rbegin() : *links.begin();
            length += norm(next.point() - n.point());
            prev = n;
            n = next;
        } while (g.edges.at(n).size() == 2);
        auto it = tees.find(n);
        if (it == tees.end()) continue;
        auto& tee = it->second;
        if (tee.stub_um != 0) throw std::invalid_argument("Specify one external load per tee");
        tee.stub_um = length;
        if (!(load.pad_extension_um >= 0)) continue;
        auto result = audit_feed({tee.degree, RfSelector::None, load.reference_ohm, load.antenna_ohm,
                                  load.connected_ohm, load.connected_efficiency,
                                  (length + load.pad_extension_um) / 1000, load.effective_er,
                                  load.stub_loss_db, load.low_ghz, load.high_ghz, {}, {}});
        if (result.status != "unassessed") tee.feed = std::move(result);
    }
    std::vector<AntennaTee> result;
    for (auto& [n, tee] : tees) result.push_back(std::move(tee));
    return result;
}

FeedResult audit_coax_switch(const KiCadPcb& pcb, const CoaxSwitch& s) {
    const auto* common = pcb.find_pad(s.reference, s.common_pin);
    const auto* nc = pcb.find_pad(s.reference, s.normally_closed_pin);
    if (!common || !nc || s.radio_net.empty() || s.antenna_net.empty() || s.radio_net == s.antenna_net)
        return {};
    RfFeed feed{};
    feed.selector = RfSelector::Switch;
    feed.probe_common_pin = s.common_pin;
    if (common->net_name == s.radio_net && nc->net_name == s.antenna_net)
        feed.radio_pin = s.common_pin;
    if (nc->net_name == s.radio_net && common->net_name == s.antenna_net)
        feed.radio_pin = s.normally_closed_pin;
    return audit_feed(feed);
}

JumperResult audit_rf_feedline(const KiCadPcb& pcb, const std::vector<std::string>& tracks,
                               const ImpedanceSynthesizer& solver, StackupTrace section,
                               const CoaxJumper& cable, const std::vector<RfNoiseArea>& noise) {
    if (tracks.empty() || section.differential) throw std::invalid_argument("Specify one RF feed");
    std::map<std::string, const KiCadSegment*> by_id;
    for (const auto& s : pcb.segments) by_id.emplace(s.uuid, &s);
    JumperComparison model{};
    model.ghz = section.frequency_hz / 1e9;
    model.connector_db_sqrt_ghz = cable.connector_db_sqrt_ghz;
    model.cable_db_cm_sqrt_ghz = cable.cable_db_cm_sqrt_ghz;
    // The comparison needs a positive lower limit, even for a DC rating.
    model.min_ghz = cable.min_ghz == 0 ? std::numeric_limits<double>::min() : cable.min_ghz;
    model.max_ghz = cable.max_ghz;
    // Check the cable limits before the stackup solver checks its own band.
    const bool in_band = model.ghz >= model.min_ghz && model.ghz <= model.max_ghz;
    double loss_db = 0;
    std::string net;
    std::set<Node> ends;
    for (const auto& id : tracks) {
        auto entry = by_id.extract(id);
        if (entry.empty() || id.empty()) throw std::invalid_argument("Invalid or repeated RF track");
        const auto& s = *entry.mapped();
        Node a = node(s.layer, s.start_um), b = node(s.layer, s.end_um);
        if (s.layer != section.layer || s.net_name.empty() || a == b)
            throw std::invalid_argument("Invalid RF section");
        if (ends.empty()) {
            ends = {a, b};
            net = s.net_name;
        } else {
            if (s.net_name != net || (!ends.contains(a) && !ends.contains(b)))
                throw std::invalid_argument("RF tracks do not form a path");
            ends = {ends.contains(a) ? b : a};
        }
        const double cm = s.length_um() / 10000;
        model.length_cm += cm;
        if (in_band) {
            section.width_um = s.width_um;
            const auto estimate = solver.solve(section);
            loss_db += cm * (estimate.conductor_db_per_m + estimate.dielectric_db_per_m) / 100;
        }
        for (const auto& area : noise) {
            const auto& box = area.area_um;
            if (box.empty()) throw std::invalid_argument("Invalid RF noise area");
            const auto shape = Shape::rect(box.x0, box.y0, box.x1, box.y1);
            if (dist_segment_shape(s.start_um, s.end_um, shape) > s.width_um / 2) continue;
            if (area.source == RfNoiseSource::Ddr) model.near_ddr = true;
            if (area.source == RfNoiseSource::Usb3) model.near_usb3 = true;
            if (area.source == RfNoiseSource::Inductor) model.near_inductor = true;
        }
    }
    model.trace_db_cm = loss_db / model.length_cm;
    auto result = compare_jumper(model);
    // Keep location warnings when the cable data do not cover the band.
    if (result.status == "unassessed") {
        if (model.near_ddr) result.issues.emplace_back("rf.near_ddr");
        if (model.near_usb3) result.issues.emplace_back("rf.near_usb3");
        if (model.near_inductor) result.issues.emplace_back("rf.near_inductor");
    }
    return result;
}

}  // namespace kr
