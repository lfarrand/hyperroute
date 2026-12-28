// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#include "kr/receiver_noise_inspect.hpp"

#include "kr/current_sizing.hpp"
#include "kr/pex_extract.hpp"
#include "kr/spice_sim.hpp"
#include "strict_json.hpp"

#include <algorithm>
#include <cmath>
#include <iomanip>
#include <limits>
#include <locale>
#include <map>
#include <set>
#include <sstream>
#include <stdexcept>
#include <utility>

namespace kr {

void ReceiverNoiseRequest::swap_roles() { std::swap(aggressor, victim); }

namespace {

using Report = ReceiverNoiseReport;
using Lines = std::vector<KiCadSegment>;

bool positive(double x) { return std::isfinite(x) && x > 0; }

// Walk the complete chain before coalescing collinear subdivisions. In
// particular a cut 20 um from an end must not lose that part at PEX's
// 50 um coupling threshold. Keep the original lines on a topology error.
Lines chain(const Lines& lines, Report& out) {
    using Key = std::pair<double, double>;
    auto key = [](Vec2 p) { return Key{p.x, p.y}; };
    std::map<Key, std::vector<std::size_t>> ends;
    for (std::size_t i = 0; i < lines.size(); ++i) {
        ends[key(lines[i].start_um)].push_back(i);
        ends[key(lines[i].end_um)].push_back(i);
    }
    Lines result;
    const auto first = std::find_if(ends.begin(), ends.end(), [](const auto& e) {
        return e.second.size() == 1;
    });
    if (first != ends.end()) {
        auto pos = first->first;
        std::set<std::size_t> used;
        while (used.size() < lines.size()) {
            const auto& next = ends.at(pos);
            if (next.size() > 2) break;
            const auto i = used.contains(next.front()) ? next.back() : next.front();
            if (!used.insert(i).second) break;
            auto line = lines[i];
            if (key(line.start_um) != pos) std::swap(line.start_um, line.end_um);
            pos = key(line.end_um);
            if (!result.empty() && result.back().width_um == line.width_um &&
                result.back().layer == line.layer &&
                dist_point_segment(line.start_um, result.back().start_um, line.end_um) < kZeroGap)
                result.back().end_um = line.end_um;
            else
                result.push_back(line);
        }
        if (used.size() == lines.size()) return result;
    }
    out.issues.push_back("The selected copper does not form one open trace.");
    return lines;
}

struct Interval {
    double lo, hi;
    std::size_t pair;
};

std::size_t spans(const Lines& lines, std::size_t split, double max_gap, Report& out) {
    std::vector<std::vector<Interval>> cuts(lines.size());
    std::size_t pairs = 0;
    for (std::size_t i = 0; i < split; ++i) {
        const auto& a = lines[i];
        const Vec2 u = (a.end_um - a.start_um) * (1 / a.length_um());
        for (std::size_t j = split; j < lines.size(); ++j) {
            const auto& b = lines[j];
            const Vec2 v = (b.end_um - b.start_um) * (1 / b.length_um());
            // Same angular, length and edge-gap limits as extract_pex.
            if (a.layer != b.layer) continue;
            if (dist_segment_segment(a.start_um, a.end_um, b.start_um, b.end_um) <=
                (a.width_um + b.width_um) / 2)
                out.issues.push_back("The two signal traces touch.");
            if (std::abs(dot(u, v)) < 0.9961946980917455) continue;
            const double p = dot(b.start_um - a.start_um, u);
            const double q = dot(b.end_um - a.start_um, u);
            const double lo = std::max(0.0, std::min(p, q));
            const double hi = std::min(a.length_um(), std::max(p, q));
            if (hi - lo < 50) continue;
            auto along = [&](double x) {
                return std::clamp(dot(a.start_um + u * x - b.start_um, v), 0.0, b.length_um());
            };
            const double gap = std::abs(cross(b.start_um + v * along((hi + lo) / 2) - a.start_um, u))
                               - (a.width_um + b.width_um) / 2;
            if (gap <= 1e-3 || gap > max_gap) continue;
            const auto x = along(lo), y = along(hi);
            cuts[i].push_back({lo, hi, ++pairs});
            cuts[j].push_back({std::min(x, y), std::max(x, y), pairs});
        }
    }
    if (!pairs) out.issues.push_back("No common span meets the PEX limits.");
    for (std::size_t i = 0; i < lines.size(); ++i) {
        const auto& line = lines[i];
        const Vec2 u = (line.end_um - line.start_um) * (1 / line.length_um());
        auto emit = [&](double lo, double hi, std::size_t pair) {
            if (hi > lo)
                out.spans.push_back({line.net_name, line.layer, line.start_um + u * lo,
                                     line.start_um + u * hi, hi - lo, pair,
                                     pair ? "" : "Outside a common PEX span"});
        };
        std::sort(cuts[i].begin(), cuts[i].end(), [](auto a, auto b) { return a.lo < b.lo; });
        double last = 0;
        for (const auto& cut : cuts[i]) {
            if (cut.lo < last - kZeroGap)
                out.issues.push_back("Multiple partners overlap on " + line.net_name);
            emit(last, cut.lo, 0);
            const double start = std::max(last, cut.lo);
            emit(start, cut.hi, cut.pair);
            if (i < split && cut.hi > start) out.coupled_um += cut.hi - start;
            last = std::max(last, cut.hi);
        }
        emit(last, line.length_um(), 0);
    }
    return pairs;
}

// Require one connected fill under both traces. A boundary closer than
// half the width also catches a narrow slot between any two sample points.
bool clear_boundary(const std::vector<Vec2>& ring, const Lines& lines, bool inside) {
    if (ring.size() < 3) return false;
    for (const auto& s : lines) {
        if (point_in_polygon(s.start_um, ring) != inside) return false;
        Vec2 prev = ring.back();
        for (Vec2 p : ring) {
            if (dist_segment_segment(s.start_um, s.end_um, prev, p) <= s.width_um / 2)
                return false;
            prev = p;
        }
    }
    return true;
}

void planes(const KiCadPcb& pcb, Report& out) {
    const auto layers = pcb.copper_layer_names();
    const auto signal = std::find(layers.begin(), layers.end(), pcb.segments.front().layer);
    if (signal != layers.end()) {
        // PEX uses the nearest filled reference on each side (both for stripline).
        for (int direction : {-1, 1}) {
            auto it = signal;
            while (direction > 0 ? it + 1 != layers.end() : it != layers.begin()) {
                it += direction;
                bool found = false, continuous = false;
                for (const auto& zone : pcb.zones) {
                    if (zone.is_keepout || zone.net_name != out.request.reference_net) continue;
                    for (const auto& fill : zone.filled_polygons) {
                        if (fill.layer != *it || fill.pts_um.size() < 3) continue;
                        found = true;
                        if (fill.is_island || !clear_boundary(fill.pts_um, pcb.segments, true)) continue;
                        // A stale fill can still cover an explicit zone cutout.
                        continuous |= std::all_of(zone.cutouts_um.begin(), zone.cutouts_um.end(),
                            [&](const auto& ring) { return clear_boundary(ring, pcb.segments, false); });
                    }
                }
                if (!found) continue;
                out.reference_layers.push_back(*it);
                if (!continuous) out.issues.push_back("Reference plane gap on " + *it);
                break;
            }
        }
    }
    if (out.reference_layers.empty()) out.issues.push_back("No filled reference plane.");
}

std::ostringstream stream() {
    std::ostringstream s;
    s.imbue(std::locale::classic());
    s << std::setprecision(std::numeric_limits<double>::max_digits10);
    return s;
}

// Keep the PEX port array in subcircuit order. The role names refer to
// those exact ports, including any suffix PEX added for a name collision.
std::string port_map(const PexResult& pex, const ReceiverNoiseRequest& r) {
    auto s = stream();
    auto trace = [&](const NoiseTrace& t) {
        s << "{\"net\":" << std::quoted(t.net) << ",\"source\":" << std::quoted(t.source)
          << ",\"receiver\":" << std::quoted(t.receiver) << ",\"source_ohm\":" << t.source_ohm
          << ",\"input_pf\":" << t.input_pf << '}';
    };
    s << "{\"schema_version\":1,\"aggressor\":";
    trace(r.aggressor);
    s << ",\"victim\":";
    trace(r.victim);
    s << ",\"reference_net\":" << std::quoted(r.reference_net) << ",\"step_v\":" << r.step_v
      << ",\"edge_ps\":" << r.edge_ps << ",\"stop_ps\":" << r.stop_ps
      << ",\"sample_ps\":" << r.sample_ps << ",\"pex\":" << format_pex_manifest_json(pex) << "}\n";
    return s.str();
}

void transient(Report& out, const PexResult& pex) {
    const auto& r = out.request;
    const auto& a = r.aggressor;
    const auto& b = r.victim;
    auto deck = stream();
    deck << "Vstep drive 0 pulse(0 " << r.step_v << " 0 " << r.edge_ps << "p " << r.edge_ps
         << "p " << r.stop_ps << "p " << 4 * r.stop_ps << "p)\n"
         << "Ra drive " << a.source << ' ' << a.source_ohm << "\n"
         << "Rb 0 " << b.source << ' ' << b.source_ohm << "\n"
         << "Ca " << a.receiver << " 0 " << a.input_pf << "p\n"
         << "Cb " << b.receiver << " 0 " << b.input_pf << "p\n"
         << ".tran " << r.sample_ps << "p " << r.stop_ps << "p\n.probe " << b.receiver << '\n';
    SpiceOptions options;
    options.pex = format_pex_spice_subckt(pex);
    const auto sim = simulate_spice(deck.str(), options);
    const auto& samples = sim.probes.at(0).samples;
    for (std::size_t i = 0; i < sim.axis.size(); ++i) {
        const NoiseSample sample{sim.axis[i], samples.at(i).real()};
        out.waveform.push_back(sample);
        if (!out.peak || std::abs(sample.voltage_v) > std::abs(out.peak->voltage_v))
            out.peak = sample;
    }
    out.model = {std::move(options.pex), port_map(pex, r)};
    out.status = Report::Status::Complete;
}

bool endpoints(const Lines& lines, const NoiseTrace& trace, const PexResult& pex) {
    auto matches = [&](const std::string& name, Vec2 point) {
        return std::any_of(pex.ports.begin(), pex.ports.end(), [&](const PexPort& p) {
            return p.net_name == trace.net && p.port_name == name &&
                   p.layer == lines.front().layer && norm(p.position_um - point) < kZeroGap;
        });
    };
    const auto start = lines.front().start_um, end = lines.back().end_um;
    return (matches(trace.source, start) && matches(trace.receiver, end)) ||
           (matches(trace.source, end) && matches(trace.receiver, start));
}

}  // namespace

ReceiverNoiseReport inspect_receiver_noise(const KiCadPcb& board, const ReceiverNoiseRequest& r) {
    Report out;
    out.request = r;
    out.assumptions = {"Only the two selected nets contribute. The quiet source stays at zero volts.",
                       "A linear step drives the source resistance. Each receiver has a shunt capacitance.",
                       "PEX couples parallel spans of at least 50 um within 5 degrees and a 1500 um edge gap.",
                       "The peak is the largest absolute sample in the requested time interval."};
    const auto& a = r.aggressor;
    const auto& b = r.victim;
    auto selected = [&](const auto& obj) { return obj.net_name == a.net || obj.net_name == b.net; };
    auto valid_name = [](const std::string& name) {
        return !name.empty() && std::none_of(name.begin(), name.end(), [](unsigned char c) { return c < 32; });
    };
    if (!valid_name(a.net) || !valid_name(b.net) || !valid_name(r.reference_net) ||
        a.net == b.net || a.net == r.reference_net || b.net == r.reference_net)
        out.issues.push_back("Select two different traces and a separate reference net.");
    if (!std::isfinite(r.step_v) || r.step_v == 0 || !positive(r.edge_ps) || !positive(r.stop_ps) ||
        !positive(r.sample_ps) || r.stop_ps <= r.edge_ps || r.sample_ps > r.edge_ps / 20 ||
        !positive(a.source_ohm) || !positive(b.source_ohm) || !positive(a.input_pf) || !positive(b.input_pf))
        out.issues.push_back("Invalid stimulus, termination or sample interval.");

    Lines left, right;
    for (const auto& s : board.segments) {
        if (!selected(s)) continue;
        if (!positive(s.length_um()) || !positive(s.width_um)) {
            out.spans.push_back({s.net_name, s.layer, s.start_um, s.end_um, s.length_um(), 0, "Invalid segment"});
            out.issues.push_back("Invalid segment on " + s.net_name);
        } else {
            (s.net_name == a.net ? left : right).push_back(s);
        }
    }
    for (const auto& arc : board.arcs) {
        if (!selected(arc)) continue;
        out.spans.push_back({arc.net_name, arc.layer, arc.start_um, arc.end_um, arc.length_um(), 0, "Arc"});
        out.issues.push_back("Excluded arc on " + arc.net_name);
    }
    for (const auto& via : board.vias) {
        if (!selected(via)) continue;
        out.excluded_vias.push_back({via.net_name, via.start_layer, via.end_layer, via.position_um,
                                    resolve_via_barrel_span_um(board.stackup, via.start_layer, via.end_layer)});
        out.issues.push_back("Excluded via on " + via.net_name + " from " + via.start_layer + " to " + via.end_layer);
    }
    for (const auto& z : board.zones)
        if (!z.is_keepout && selected(z)) out.issues.push_back("Excluded zone on " + z.net_name);

    // A small board view avoids glob interpretation of net names in include_nets.
    KiCadPcb pcb;
    pcb.layers = board.layers;
    pcb.stackup = board.stackup;
    for (const auto& z : board.zones)
        if (z.net_name == r.reference_net) pcb.zones.push_back(z);
    left = chain(left, out);
    right = chain(right, out);
    // Keep projection and extraction order independent of the drive direction.
    const auto& first = a.net < b.net ? left : right;
    const auto& second = a.net < b.net ? right : left;
    pcb.segments = first;
    pcb.segments.insert(pcb.segments.end(), second.begin(), second.end());
    PexOptions opts;
    opts.reference_nets = {r.reference_net};
    const auto pairs = spans(pcb.segments, first.size(), opts.coupling_max_gap_um, out);
    if (pcb.segments.empty()) return out;
    for (const auto& s : pcb.segments)
        if (s.layer != pcb.segments.front().layer)
            out.issues.push_back("Trace outside the selected layer on " + s.layer);
    planes(pcb, out);
    if (!out.issues.empty()) return out;

    std::size_t pads = 0;
    for (const auto& fp : board.footprints) {
        if (std::none_of(fp.pads.begin(), fp.pads.end(), selected)) continue;
        pcb.footprints.push_back(fp);
        std::erase_if(pcb.footprints.back().pads, [&](const auto& p) { return !selected(p); });
        pads += pcb.footprints.back().pads.size();
    }
    const auto pex = extract_pex(pcb, opts);
    out.assumptions.insert(out.assumptions.end(), pex.model_assumptions.begin(), pex.model_assumptions.end());
    out.assumptions.insert(out.assumptions.end(), pex.warnings.begin(), pex.warnings.end());
    if (!pex.ok) out.issues.push_back(pex.error);
    if (pads != 4 || pex.ports.size() != 4 || !endpoints(left, a, pex) || !endpoints(right, b, pex))
        out.issues.push_back("The selected ports must match the two ends of each trace.");
    if (pex.mutual_inductances.size() < pairs ||
        std::none_of(pex.capacitors.begin(), pex.capacitors.end(), [](const auto& c) { return c.is_coupling; }))
        out.issues.push_back("PEX did not extract both mutual inductance and coupling capacitance.");
    // SPICE folds case and PEX replaces punctuation with underscores. A
    // shared internal node (e.g. DATA+ and DATA-) would short the traces.
    std::map<std::string, std::string> owners;
    auto check_node = [&](std::string node, const std::string& net) {
        for (char& c : node)
            if (c >= 'A' && c <= 'Z') c = static_cast<char>(c - 'A' + 'a');
        if (owners.emplace(node, net).first->second != net)
            out.issues.push_back("Ambiguous internal PEX node " + node);
    };
    for (const auto& resistor : pex.resistors) check_node(resistor.node_a, resistor.net_name);
    for (const auto& inductor : pex.inductors) check_node(inductor.node_b, inductor.net_name);
    for (const auto& net : pex.nets) {
        double length = 0;
        for (const auto& s : pcb.segments)
            if (s.net_name == net.net_name) length += s.length_um();
        if (net.pruned_isolated_segments || std::abs(length - net.total_length_mm * 1000) > kZeroGap)
            out.issues.push_back("PEX omitted copper on " + net.net_name);
    }
    if (out.issues.empty()) {
        try {
            transient(out, pex);
        } catch (const std::runtime_error& e) {
            out.issues.push_back(e.what());
        }
    }
    return out;
}

ReceiverNoiseReport reload_receiver_noise(const KiCadPcb& board, const ReceiverNoiseModel& model) {
    using Json = detail::JsonValue;
    Json root;
    std::string error;
    if (!detail::StrictJsonParser(model.port_map_json).parse(root, error))
        throw std::invalid_argument(error);
    auto field = [](const Json& obj, const char* name) -> const Json& {
        const auto it = obj.obj_val.find(name);
        if (it == obj.obj_val.end()) throw std::invalid_argument("Missing receiver noise field " + std::string(name));
        return it->second;
    };
    auto trace = [&](const Json& obj) {
        return NoiseTrace{field(obj, "net").str_val, field(obj, "source").str_val,
                          field(obj, "receiver").str_val, field(obj, "source_ohm").num_val,
                          field(obj, "input_pf").num_val};
    };
    ReceiverNoiseRequest r{trace(field(root, "aggressor")), trace(field(root, "victim")),
                           field(root, "reference_net").str_val, field(root, "step_v").num_val,
                           field(root, "edge_ps").num_val, field(root, "stop_ps").num_val,
                           field(root, "sample_ps").num_val};
    auto result = inspect_receiver_noise(board, r);
    if (result.status != Report::Status::Complete || result.model != model)
        throw std::invalid_argument("Receiver noise model or port map differs from the board.");
    return result;
}

}  // namespace kr
