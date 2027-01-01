// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
//
// Collect, join and order the findings of the board audit (plan item 382).
#include "kr/finding_order.hpp"

#include "kr/audit_report.hpp"

#include <algorithm>
#include <charconv>
#include <cmath>
#include <cstdint>
#include <iomanip>
#include <limits>
#include <locale>
#include <map>
#include <sstream>
#include <tuple>

namespace kr {
namespace {

using Text = std::string_view;

int severity_rank(Text severity) {
    static const std::map<Text, int> ranks = {{"critical", 0}, {"error", 0}, {"major", 1}, {"warning", 2},
                                              {"advisory", 3}, {"info", 4}, {"note", 4}};
    const auto it = ranks.find(severity);
    return it == ranks.end() ? 2 : it->second;  // A finding without a severity is between the two ends.
}

// How far the value is outside its limit. A larger number is worse.
double excess(const FindingRecord& f) {
    if (!f.measured || !f.limit || !std::isfinite(*f.measured) || !std::isfinite(*f.limit)) return 0.0;
    const double m = std::abs(*f.measured), l = std::abs(*f.limit);
    if (f.limit_kind == "target") return l > 0.0 ? std::abs(*f.measured - *f.limit) / l : m;
    const double small = std::min(m, l);
    return small > 0.0 ? std::max(m, l) / small : std::numeric_limits<double>::infinity();
}

std::tuple<bool, double, double> place(const std::optional<Vec2>& p) {
    if (!p || !std::isfinite(p->x) || !std::isfinite(p->y)) return std::tuple(false, 0.0, 0.0);
    return std::tuple(true, p->x, p->y);
}

auto facts(const FindingRecord& f) {
    const auto value = [](std::optional<double> v) { return v && std::isfinite(*v) ? v : std::nullopt; };
    return std::tuple(Text(f.object), Text(f.layer), place(f.position_um), place(f.end_um), Text(f.message),
                      Text(f.check), Text(f.net), Text(f.other), value(f.measured), value(f.limit), Text(f.units),
                      Text(f.reference), Text(f.pad), Text(f.limit_kind), Text(f.severity));
}

struct Ranked {
    std::size_t rank;
    int severity;
    double excess;
    FindingRecord finding;
};

bool before(const Ranked& a, const Ranked& b) {
    if (a.rank != b.rank) return a.rank < b.rank;
    if (a.severity != b.severity) return a.severity < b.severity;
    // A zero gap has infinite excess. Keep it before all finite ratios.
    const bool finite_a = std::isfinite(a.excess), finite_b = std::isfinite(b.excess);
    if (finite_a != finite_b) return !finite_a;
    if (finite_a && a.excess != b.excess) return a.excess > b.excess;
    return facts(a.finding) < facts(b.finding);
}

std::string number(double value, int digits) {
    std::ostringstream o;
    o.imbue(std::locale::classic());
    o << std::fixed << std::setprecision(digits) << value;
    std::string s = o.str();
    if (s.find('.') != std::string::npos) {
        s.erase(s.find_last_not_of('0') + 1);
        if (s.back() == '.') s.pop_back();
    }
    return s == "-0" ? "0" : s;
}

std::string point_text(Vec2 p) { return number(p.x / 1000.0, 3) + ", " + number(p.y / 1000.0, 3) + " mm"; }

// Find the pad or the part that a check names in a text.
class BoardNames {
public:
    explicit BoardNames(const KiCadPcb& pcb) {
        for (const auto& fp : pcb.footprints) {
            add(parts_, fp.reference, &fp);
            for (const auto& pad : fp.pads)
                for (char mark : {'-', '.', ':'}) add(pads_, fp.reference + mark + pad.pad_number, &pad);
        }
    }

    const KiCadFootprint* part(Text name) const { return find(parts_, name); }
    const KiCadPad* pad(Text ref, Text pin) const { return find(pads_, std::string(ref) + "-" + std::string(pin)); }

    // Complete the object of a finding from a name such as "RN402-1", "H1.", "J302.MP vs via#65" or
    // "U301:reference under R301". Keep an unknown name as it is.
    void name(FindingRecord& f, Text text) const {
        std::vector<Text> names = {text};
        for (Text word : {" vs ", " under "})
            if (const auto at = text.find(word); at != Text::npos)
                names = {text.substr(0, at), text.substr(at + word.size())};
        for (Text n : names)
            if (const auto it = pads_.find(n); it != pads_.end()) {
                // Two pads can have one number. The name is correct for both, and the position is not known.
                return set(f, it->second.first->footprint_ref, it->second.first->pad_number, it->second.second);
            }
        for (Text n : names) {
            n = n.substr(0, n.find(':'));
            if (!n.empty() && n.back() == '.') n.remove_suffix(1);
            if (!n.empty() && parts_.contains(n)) return set(f, n, {}, true);
        }
        f.object = text;
    }

    void set(FindingRecord& f, Text ref, Text pin) const { set(f, ref, pin, pad(ref, pin) != nullptr); }

private:
    // The second value is false if two items have the name.
    template <typename T>
    using Names = std::map<std::string, std::pair<const T*, bool>, std::less<>>;

    template <typename T>
    static void add(Names<T>& names, std::string name, const T* item) {
        const auto [it, is_new] = names.try_emplace(std::move(name), item, true);
        if (!is_new) it->second.second = false;
    }
    template <typename T>
    static const T* find(const Names<T>& names, Text name) {
        const auto it = names.find(name);
        return it != names.end() && it->second.second ? it->second.first : nullptr;
    }

    void set(FindingRecord& f, Text ref, Text pin, bool one) const {
        f.reference = ref;
        f.pad = pin;
        f.object = ref.empty() ? "a part without a reference" : std::string(ref);
        if (!pin.empty()) f.object += " pin " + std::string(pin);
        const KiCadPad* p = one ? pad(ref, pin) : nullptr;
        if (p && f.net.empty()) f.net = p->net_name;
        if (p && f.layer.empty() && p->copper_layers.size() == 1) f.layer = p->copper_layers.front();
    }

    Names<KiCadPad> pads_;
    Names<KiCadFootprint> parts_;
};

// Use a limit only if the value is outside it. Some checks write a value that did not cause the finding.
void judge(FindingRecord& f, double measured, double limit, Text units) {
    if (!std::isfinite(measured) || !std::isfinite(limit) || measured == limit) return;
    f.measured = measured;
    f.limit = limit;
    f.units = units;
    f.limit_kind = measured < limit ? "minimum" : "maximum";
}

void measure(FindingRecord& f, std::optional<double> value, Text units) {
    if (!value || !std::isfinite(*value)) return;
    f.measured = value;
    f.units = units;
}

void at(FindingRecord& f, std::optional<Vec2> p, std::optional<Vec2> end = {}) {
    const auto valid = [](const std::optional<Vec2>& v) { return v && std::isfinite(v->x) && std::isfinite(v->y); };
    if (valid(p)) f.position_um = p;
    if (valid(p) && valid(end) && norm(*end - *p) > 0.5) f.end_um = end;
}

void net_object(FindingRecord& f) {
    f.object = (f.net.empty() ? "copper without a net" : "net " + f.net) + (f.layer.empty() ? "" : " on " + f.layer);
}

class Collector {
public:
    Collector(const UnifiedAuditResult& audit, const KiCadPcb& pcb) : res_(audit), board_(audit.board_audit), names_(pcb) {}

    std::vector<FindingRecord> run() {
        pins();
        signals();
        hygiene();
        fabrication();
        power();
        assembly();
        placement();
        contracts();
        return std::move(out_);
    }

private:
    FindingRecord& add(Text code, Text check, Text severity, Text message) {
        FindingRecord& f = out_.emplace_back();
        f.code = code;
        f.check = check;
        f.severity = severity;
        f.message = message;
        return f;
    }

    void pins() {
        for (const auto* list : {&board_.open_pins.findings, &board_.open_pins.notes}) {
            for (const auto& p : *list) {
                const bool input = p.issue == OpenPinIssue::Input;
                auto& f = add(open_pin_code_name(p.issue), "open_pins", input ? "" : "note",
                              "Pin " + p.pad_number + (p.pin_function.empty() ? "" : " (" + p.pin_function + ")") +
                                  " of " + p.reference + (p.value.empty() ? "" : " (" + p.value + ")") + " has the type " +
                                  p.pin_type + " and has no connection to a different pin.");
                f.net = p.net_name;
                f.layer = p.layer;
                names_.set(f, p.reference, p.pad_number);
                at(f, p.position_um);
            }
        }
        for (const auto& s : board_.semantic_silkscreen.findings) {
            auto& f = add(semantic_silkscreen_kind_name(s.kind), "semantic_silkscreen", s.severity, s.reason);
            f.net = s.net_name;
            f.layer = s.layer;
            names_.set(f, s.component_ref, s.pin_number);
            f.other = s.glyph_text;
            if (s.pin_position_um) at(f, s.pin_position_um, s.position_um);
            else at(f, s.position_um);
            measure(f, s.distance_to_target_um, "um");
        }
    }

    void signals() {
        const auto& si = board_.si;
        if (si.routed) {
            for (const auto& marker : si.routed->findings) {
                auto& f = add(marker.code, "signal_integrity", "advisory", marker.evidence);
                f.net = marker.net;
                f.layer = marker.layer;
                f.other = marker.subject;
                net_object(f);
                at(f, Vec2{marker.position_nm.x / 1000., marker.position_nm.y / 1000.});
                if (marker.code == "unassessed") continue;
                measure(f, marker.measured, marker.units);
                f.limit = marker.limit;
                f.limit_kind = marker.code == "impedance" ? "target" :
                               marker.code == "via_stub" ? "minimum" : "maximum";
            }
        }
        for (const auto& d : si.impedance_deviations) {
            auto& f = add("si.impedance-deviation", "signal_integrity", "", d.reason);
            f.net = d.net_name;
            f.layer = d.layer;
            f.other = d.mate_net;
            net_object(f);
            at(f, d.start_um, d.end_um);
            measure(f, d.measured_ohm, "ohm");
            f.limit = d.target_ohm;
            f.limit_kind = "target";
        }
        for (const auto& s : si.reference_splits) {
            auto& f = add(reference_split_kind_name(s.kind), "signal_integrity", "", s.reason);
            f.net = s.net_name;
            f.layer = s.signal_layer;
            f.other = "reference layer " + s.reference_layer;
            net_object(f);
            at(f, s.start_um, s.end_um);
            measure(f, s.gap_length_um, "um");
        }
        for (const auto& v : si.return_via_findings) {
            auto& f = add("si.return-via-proximity", "signal_integrity", "", v.reason);
            f.net = v.net_name;
            f.layer = v.from_layer;
            f.other = v.to_layer;
            f.object = "via at " + point_text(v.via_pos_um);
            at(f, v.via_pos_um);
            if (v.nearest_return_via_um) judge(f, *v.nearest_return_via_um, v.max_allowed_um, "um");
        }
        for (const auto& e : board_.signal_boundaries.edge_findings) {
            auto& f = add(signal_edge_code_name(e.kind), "signal_boundaries", "warning", e.reason);
            f.net = e.net_name;
            f.layer = e.signal_layer;
            f.other = e.kind == SignalEdgeKind::PlaneEdge ? ("reference layer " + e.reference_layer) : "Edge.Cuts";
            net_object(f);
            at(f, e.worst_pos_um, e.worst_edge_pos_um);
            judge(f, e.min_distance_h, e.limit_h, "H");
        }
        for (const auto& r : board_.signal_boundaries.foreign_region_findings) {
            auto& f = add(foreign_region_code_name(), "signal_boundaries", "advisory", r.reason);
            f.net = r.net_name;
            f.layer = r.layers.empty() ? "" : r.layers.front();
            f.other = r.region_kind + " region " + r.region_name;
            net_object(f);
            at(f, r.sample_pos_um, r.sample_end_um);
            measure(f, r.length_inside_um / 1000.0, "mm");
        }
        for (const auto& g : si.gate_loop_hazards) {
            auto& f = add(g.finding_code, "signal_integrity", "", g.reason);
            f.net = g.gate_net;
            f.object = "gate loop " + g.loop_name;
            at(f, g.pos_um);
            if (g.max_allowed_separation_mm > 0.0 && g.max_separation_mm > g.max_allowed_separation_mm)
                judge(f, g.max_separation_mm, g.max_allowed_separation_mm, "mm");
            else if (g.max_allowed_loop_area_mm2 > 0.0 && g.loop_area_mm2 > g.max_allowed_loop_area_mm2)
                judge(f, g.loop_area_mm2, g.max_allowed_loop_area_mm2, "mm2");
        }
        for (const auto& s : board_.antipad_sliver.merged_plane_antipad_slots) {
            auto& f = add(s.code, "antipad_sliver_audit", s.severity, s.reason);
            f.net = s.reference_net;
            f.layer = s.reference_layer;
            f.object = "slot in " + s.reference_layer + " at " + point_text(s.centroid_um);
            at(f, s.start_um, s.end_um);
            if (s.slot_length_um > s.max_slot_length_um) judge(f, s.slot_length_um, s.max_slot_length_um, "um");
            else if (s.min_web_um < s.required_web_um) judge(f, s.min_web_um, s.required_web_um, "um");
        }
        for (const auto& s : board_.antipad_sliver.same_net_etch_slivers) {
            auto& f = add(s.code, "antipad_sliver_audit", s.severity, s.reason);
            f.net = s.net_name;
            f.layer = s.layer;
            f.object = s.reference_a + " and " + s.reference_b;
            at(f, s.point_a_um, s.point_b_um);
            judge(f, s.gap_um, s.min_etch_gap_um, "um");
        }
        for (const auto& p : board_.parallel_runs.findings) {
            auto& f = add(parallel_run_finding_kind_name(p.kind), "parallel_runs", p.severity, p.message);
            f.net = p.net_a;
            f.other = p.net_b;
            f.layer = p.same_layer ? p.layer_a : (p.layer_a + " / " + p.layer_b);
            f.object = "nets " + p.net_a + " and " + p.net_b + (f.layer.empty() ? "" : " on " + f.layer);
            at(f, p.pos_um, p.end_um);
            if (p.kind != ParallelRunFindingKind::Unassessed) judge(f, p.measured_value, p.limit_value, p.units);
        }
        for (const auto& e : board_.emc.findings) {
            const Text sev = (e.severity == EmcSeverity::Critical || e.severity == EmcSeverity::High)
                                 ? "warning"
                                 : "advisory";
            auto& f = add(emc_rule_code_name(e.kind), "emc_audit", sev, e.message);
            f.net = e.net_name;
            f.layer = e.layer;
            f.other = e.emission_risk_band;
            if (!e.net_name.empty()) net_object(f);
            else if (!e.reference.empty()) names_.name(f, e.reference);
            else f.object = "EMC screening";
            at(f, e.pos_um, e.end_um);
            if (e.measured_value && e.threshold_value && e.kind != EmcRuleKind::Unassessed &&
                e.kind != EmcRuleKind::HarmonicBandExposure) {
                judge(f, *e.measured_value, *e.threshold_value, e.units);
            } else if (e.measured_value) {
                measure(f, e.measured_value, e.units);
            }
        }
        for (const auto& channel : board_.diff_channels) {
            for (const auto& c : channel.findings) {
                auto& f = add(c.kind, "diff_channels", c.severity, c.summary);
                f.layer = c.layer;
                if (c.component.empty()) f.object = "channel " + channel.channel_name + (c.leg == "pair" ? "" : " leg " + c.leg);
                else names_.name(f, c.component);
                at(f, c.pos_um);
                if (c.measured_value && c.limit_value) judge(f, *c.measured_value, *c.limit_value, c.units);
                else measure(f, c.measured_value, c.units);
            }
        }
        for (const auto& xs : board_.xsignals.findings) {
            auto& f = add(xsignal_finding_kind_name(xs.kind), "xsignals", xs.severity, xs.message);
            f.layer = xs.layer;
            if (!xs.component.empty()) names_.name(f, xs.component);
            else f.object = xs.xsignal_name.empty() ? "xSignal group " + xs.group_name : "xSignal " + xs.xsignal_name;
            at(f, xs.pos_um);
            if (xs.measured_value && xs.limit_value) judge(f, *xs.measured_value, *xs.limit_value, xs.units);
            else measure(f, xs.measured_value, xs.units);
        }
    }

    void hygiene() {
        for (const auto& h : board_.hygiene.findings) {
            auto& f = add(hygiene_kind_name(h.kind), "hygiene", h.severity, h.reason);
            f.net = h.net_name;
            f.layer = h.layer;
            if (!h.reference.empty()) names_.name(f, h.reference);
            else if (h.kind == HygieneKind::DanglingVia) f.object = "via at " + point_text(h.pos_um);
            else net_object(f);
            at(f, h.pos_um);
            const bool angle = h.kind == HygieneKind::AcuteAcidTrap || h.kind == HygieneKind::AwkwardPadEntry ||
                               (h.kind == HygieneKind::LongOffGridSegment &&
                                h.reason.find("non-octilinear") != std::string::npos);
            const bool directions = h.kind == HygieneKind::SilkscreenHazard &&
                                    h.reason.find("reading direction") != std::string::npos;
            const Text units = angle ? "deg"
                                     : (directions ? "directions"
                                                   : (h.kind == HygieneKind::DanglingVia ? "layers" : "um"));
            if (!h.measured_value) continue;
            if (!h.threshold_value) measure(f, h.measured_value, units);
            // An entry near a corner of a pad has a permitted angle. The angle is not its cause.
            else if (h.kind != HygieneKind::AwkwardPadEntry || *h.measured_value > *h.threshold_value)
                judge(f, *h.measured_value, *h.threshold_value, units);
        }
    }

    void fabrication() {
        const auto& fab = board_.fab_profile;
        for (const auto& l : fab.hard_limit_findings) {
            auto& f = fab_finding(l.code, l.layer, l.subject, l.other, l.message, {l.x_um, l.y_um});
            judge(f, l.measured_um, l.limit_um, "um");
        }
        for (const auto& s : fab.surcharge_findings) {
            auto& f = fab_finding(s.code, s.layer, s.subject, s.overlap_target, s.message, {s.x_um, s.y_um});
            measure(f, s.drill_um, "um");
        }
        for (const auto& v : fab.via_protection_findings)
            fab_finding(v.code, "", v.subject, v.overlap_target, v.message, {v.x_um, v.y_um});
        for (const auto& d : res_.fab_drills.violations) {
            auto& f = add(d.rule_id, "fab_drills", d.severity, d.message);
            drill(f, d.footprint_ref, d.pad_number, d.net_name, d.position_um);
            judge(f, d.drill_um, d.limit_um, "um");
        }
        for (const auto& d : res_.fab_drills.aspect_findings) {
            auto& f = add("fab-rules.max-drill-aspect", "drill_aspect", "advisory",
                          "The hole is too deep for its diameter: depth " + finding_value(d.depth_um, "um") +
                              ", diameter " + finding_value(d.diameter_um, "um") + ".");
            drill(f, d.footprint_ref, d.pad_number, d.net_name, d.position_um);
            judge(f, d.ratio, res_.fab_drills.options.max_aspect_ratio, "ratio");
        }
        for (const auto& c : board_.inside_corners.findings) {
            auto& f = add("fab-rules.min-inside-radius", "inside_corners", "advisory",
                          "The inside corner of the board edge or of a cutout is too sharp.");
            f.layer = c.layer;
            if (c.reference.empty()) f.object = "corner at " + point_text(c.position_um);
            else names_.name(f, c.reference);
            at(f, c.position_um);
            judge(f, c.radius_um, board_.inside_corners.min_radius_um, "um");
        }
    }

    FindingRecord& fab_finding(Text code, Text layer, Text subject, Text other, Text message, Vec2 position) {
        auto& f = add(code, "fab_profile", "", message);
        f.layer = layer;
        f.other = other;
        names_.name(f, subject);
        // The subject of copper is its type and its net, such as "zone:GND".
        for (Text type : {"track:", "arc:", "via:", "zone:"})
            if (f.reference.empty() && subject.starts_with(type)) {
                f.net = subject.substr(type.size());
                f.object = std::string(type.substr(0, type.size() - 1)) +
                           (f.net.empty() ? " without a net" : " of net " + f.net) +
                           (f.layer.empty() ? "" : " on " + f.layer);
            }
        at(f, position);
        return f;
    }

    void drill(FindingRecord& f, Text ref, Text pin, Text net, Vec2 position) {
        f.net = net;
        if (ref.empty() && pin.empty()) f.object = "via at " + point_text(position);
        else names_.set(f, ref, pin);
        at(f, position);
    }

    void power() {
        for (const auto& d : res_.decoupling.findings) {
            auto& f = add(d.rule_id, "decoupling_review", d.severity, d.message);
            f.net = d.net_name;
            f.other = d.nearest_cap_ref;
            names_.set(f, d.ic_ref, d.pin_number);
            at(f, d.pin_pos_um);
            const auto distance = d.distance_basis == "routed_copper" ? d.routed_distance_um : d.euclidean_distance_um;
            if (distance) judge(f, *distance, d.threshold_um, "um");
        }
        for (const auto& loop : board_.commutation_loops.loops) {
            const auto& c = loop.input_capacitor;
            if (c.state != InputCapacitorState::Warning) continue;
            auto& f = add(c.code, "commutation_loop_audit", "warning", c.message);
            f.layer = c.input_pad_layer;
            names_.set(f, c.converter_ref, c.input_pad);
            at(f, c.input_pad_pos_um);
            if (c.capacitor) {
                f.other = c.capacitor->reference;
                judge(f, c.capacitor->distance_mm(), c.limit_mm, "mm");
            }
        }
        for (const auto& p : board_.power_stage_pours.findings) {
            auto& f = add(power_stage_audit_code_name(p.code), "power_stage_pours", "", p.detail);
            f.net = p.net_name;
            f.layer = p.layer;
            if (p.terminal.empty()) f.object = "zone " + p.zone_name;
            else names_.name(f, p.terminal);
            // This check writes 0, 0 if it has no position.
            if (p.position_um.x != 0.0 || p.position_um.y != 0.0) at(f, p.position_um);
            if (p.code == PowerStageAuditCode::NeckTooNarrow) judge(f, p.measured_value, p.required_value, "um");
        }
        for (const auto& v : board_.vmin_signoff) {
            for (const auto& s : v.findings) {
                auto& f = add(s.code, "vmin_signoff", s.severity, s.message);
                names_.name(f, s.element);
                if (const auto* pad = names_.pad(f.reference, f.pad)) at(f, pad->position_um);
            }
            for (const auto& r : v.via_currents)
                for (const auto& c : r.findings) {
                    auto& f = add(c.code, "via_currents", c.severity, c.message);
                    f.net = c.net;
                    f.object = "via at " + point_text(c.pos_um);
                    at(f, c.pos_um);
                    judge(f, c.current_a, c.limit_a, "A");
                }
        }
        for (const auto& s : board_.sense_tap_audit.sense_taps) {
            for (const auto& t : s.tap_violations) {
                auto& f = add("SenseTapViolation", "sense_tap_audit", "", t.reason);
                f.net = t.net;
                f.layer = t.junction_layer;
                f.other = t.attached_pad;
                names_.name(f, t.sense_pin);
                at(f, t.junction_um);
                if (t.dist_to_allowed_um > t.tap_radius_um) judge(f, t.dist_to_allowed_um, t.tap_radius_um, "um");
            }
            for (const auto& q : s.quiet_violations) {
                auto& f = add("QuietZoneViolation", "sense_tap_audit", "", q.reason);
                f.net = q.sense_net;
                f.layer = q.sense_layer;
                f.other = q.quiet_net;
                net_object(f);
                at(f, q.where_um);
                judge(f, q.measured_clearance_um, q.min_clearance_um, "um");
            }
        }
        if (board_.passive_ratings) {
            for (const auto& p : board_.passive_ratings->parts) {
                if (!p.finding_code) continue;
                const char* sev = p.status == PassiveRatingStatus::RatingExceeded ? "error" : "warning";
                auto& f = add(passive_rating_code_name(*p.finding_code), "passive_ratings", sev, p.message);
                f.layer = p.layer;
                if (!p.nets.empty()) f.net = p.nets.front();
                names_.set(f, p.reference, {});
                at(f, p.position_um);
                if (p.ratio) {
                    const double lim = p.status == PassiveRatingStatus::RatingExceeded ? 1.0 : p.max_allowed_ratio;
                    judge(f, *p.ratio, lim, "ratio");
                }
            }
        }
    }

    void assembly() {
        for (const auto& a : board_.assembly_placement.findings) {
            auto& f = add(assembly_audit_class_name(a.audit_class), "assembly_placement",
                          assembly_audit_severity_name(a.severity), a.reason);
            f.net = a.net_name;
            f.layer = a.layer;
            if (names_.part(a.primary_ref)) names_.set(f, a.primary_ref, a.primary_pad);
            else names_.name(f, a.primary_ref);
            f.other = a.secondary_ref + (a.secondary_pad.empty() ? "" : "-" + a.secondary_pad);
            at(f, a.primary_pos_um, a.secondary_pos_um);
            judge(f, a.measured_mm, a.threshold_mm, "mm");
        }
        const auto part = [&](FindingRecord& f, Text ref, Text id) {
            if (ref.empty()) f.object = id;
            else names_.set(f, ref, {});
            if (const auto* fp = names_.part(ref)) {
                f.layer = fp->layer;
                at(f, fp->position_um);
            }
        };
        if (board_.assembly_variant)
            for (const auto& a : board_.assembly_variant->findings)
                part(add(assembly_issue_code_name(a.issue), "assembly_variant", "", a.message), a.reference, a.object_id);
        if (board_.pick_and_place)
            for (const auto& p : board_.pick_and_place->findings) {
                auto& f = add(position_issue_code_name(p.issue), "pick_and_place", "", p.message);
                part(f, p.reference, p.object_id);
                if (p.error && p.limit) judge(f, *p.error, *p.limit, p.units);
            }
        if (board_.regulator_feedback)
            for (const auto& r : *board_.regulator_feedback) {
                const auto code = r.status == "fail" ? "feedback.fail" : "feedback.unknown";
                for (const auto& message : r.findings)
                    part(add(code, "regulator_feedback",
                             r.status == "fail" ? "error" : "warning", message), r.ref, {});
            }
        if (board_.tool_access)
            for (const auto& t : board_.tool_access->findings) {
                auto& f = add(tool_access_code_name(t.issue), "tool_access", "",
                              t.blocker.empty() ? "The check gives no more text."
                                                : "The tool for " + t.target + " and the body of " + t.blocker +
                                                      " are too close.");
                part(f, t.target, "the order of assembly");
                f.other = t.blocker;
                if (t.gap_um) judge(f, *t.gap_um, t.required_um, "um");
            }
    }

    void placement() {
        for (const auto& p : board_.placement_rules.findings) {
            auto& f = add(placement_violation_kind_to_string(p.kind), "placement_rules", p.severity, p.detail);
            f.other = p.other_ref;
            if (p.part_ref.empty()) f.object = p.rule.empty() ? "board" : "rule " + p.rule;
            else names_.set(f, p.part_ref, {});
            if (const auto* fp = names_.part(p.part_ref)) {
                f.layer = fp->layer;
                at(f, fp->position_um);
            }
        }
        if (board_.rule_coverage)
            for (const auto& d : board_.rule_coverage->diagnostics) add(d.code, "rule_coverage", d.severity, d.message).object = d.object;
        for (const auto& c : board_.connector_mating.findings) {
            auto& f = add(connector_mating_code_name(c.issue), "connector_mating", "warning", c.reason);
            f.layer = c.layer;
            names_.set(f, c.reference, {});
            at(f, c.position_um, c.blocker_um);
            judge(f, c.available_opening_um, c.required_opening_um, "um");
        }
    }

    // The checks that compare the board with a declaration of the user.
    void contracts() {
        for (const auto& pair : board_.insulation.pairs)
            for (const auto& c : pair.checks) {
                if (!c.finding) continue;
                std::string text;
                for (const auto& r : c.reasons) text += (text.empty() ? "" : " ") + r;
                auto& f = add(insulation_finding_kind_name(*c.finding), "insulation",
                              c.result == InsulationResult::Fail ? "error" : "warning", c.requirement + ": " + text);
                f.object = pair.a + " to " + pair.b;
                if ((*c.finding == InsulationFindingKind::ClearanceLow ||
                     *c.finding == InsulationFindingKind::CreepageLow) &&
                    c.measured_mm && c.required_mm) {
                    judge(f, *c.measured_mm, *c.required_mm, "mm");
                }
                if (*c.finding == InsulationFindingKind::InnerClearanceLow && pair.inner_layer_distance_mm &&
                    c.required_mm) {
                    judge(f, *pair.inner_layer_distance_mm, *c.required_mm, "mm");
                    f.layer = pair.inner_layer_name;
                }
                if (!c.witness_path.empty()) {
                    f.layer = c.witness_path.front().layer;
                    if (c.witness_path.size() >= 2)
                        at(f, c.witness_path.front().pos_um, c.witness_path.back().pos_um);
                    else
                        at(f, c.witness_path.front().pos_um);
                }
            }
        for (const auto& pair : board_.copper_overlap.pairs) {
            if (!pair.finding) continue;
            std::string text;
            for (const auto& r : pair.reasons) text += (text.empty() ? "" : " ") + r;
            auto& f = add(copper_overlap_finding_kind_name(*pair.finding), "copper_overlap",
                          pair.result == CopperOverlapStatus::Fail ? "error" : "warning", text);
            f.net = pair.net_a;
            f.other = pair.net_b;
            f.object = pair.net_a + " to " + pair.net_b;
            at(f, pair.overlap_center_um);
            if (*pair.finding == CopperOverlapFindingKind::CapacitanceExceeded && pair.estimated_capacitance_pf)
                judge(f, *pair.estimated_capacitance_pf, pair.max_capacitance_pf, "pF");
        }
        for (const auto& check : board_.protection_checks)
            for (const auto& state : check.states)
                for (const auto* list : {&state.connections, &state.isolation})
                    for (const auto& r : *list) {
                        if (!r.finding) continue;
                        auto& f = add(protection_finding_kind_name(*r.finding), "protection_checks",
                                      r.status == ProtectionStatus::Fail ? "error" : "warning",
                                      "State " + state.state + ": " + r.reason);
                        names_.name(f, r.from);
                        f.other = r.to;
                        if (const auto* pad = names_.pad(f.reference, f.pad)) at(f, pad->position_um);
                    }
        for (const auto& v : board_.ground_joins.variants) {
            const std::string vname = v.variant.empty() ? "base" : v.variant;
            for (const auto& gj : v.findings) {
                auto& f = add(ground_join_finding_kind_name(gj.kind), "ground_joins",
                              gj.kind == GroundJoinFindingKind::Unassessed ? "warning" : "error",
                              "Variant " + vname + ": " + gj.reason);
                f.net = gj.net_a;
                f.other = gj.net_b;
                f.layer = gj.layer;
                if (!gj.ref.empty()) {
                    names_.name(f, gj.ref);
                } else {
                    f.object = gj.net_b.empty() ? "ground net " + gj.net_a : gj.net_a + " to " + gj.net_b;
                }
                if (gj.position_um) at(f, gj.position_um);
            }
        }
        for (const auto& o : res_.finding_witnesses.obligations) {
            if (o.status != ObligationStatus::Violated) continue;
            auto& f = add(o.rule_id, "finding_witnesses", "", o.message);
            f.net = o.net_name;
            f.object = o.reference.empty() ? electrical_intent_domain_str(o.domain) : o.reference;
            if (!o.net_name.empty()) f.object += " of net " + o.net_name;
            if (o.layer != "board") {
                f.layer = o.layer;
                at(f, o.location_um, o.end_um);
            }
            if (o.measured_value && o.limit_value) judge(f, *o.measured_value, *o.limit_value, o.units);
        }
    }

    const UnifiedAuditResult& res_;
    const BoardAuditReport& board_;
    BoardNames names_;
    std::vector<FindingRecord> out_;
};

std::string json(Text s) {
    static constexpr char kHex[] = "0123456789abcdef";
    std::string out = "\"";
    for (const char c : s) {
        const auto u = static_cast<unsigned char>(c);
        if (c == '"' || c == '\\') (out += '\\') += c;
        else if (u < 0x20) ((out += "\\u00") += kHex[u >> 4]) += kHex[u & 15];
        else out += c;
    }
    return out + '"';
}

std::string json(const std::optional<double>& v) { return v && std::isfinite(*v) ? number(*v, 6) : "null"; }

std::string json(const std::optional<Vec2>& p) {
    return p ? "[" + number(p->x / 1000.0, 6) + "," + number(p->y / 1000.0, 6) + "]" : "null";
}

std::string limit_text(const FindingRecord& f) {
    return f.limit ? f.limit_kind + " " + finding_value(*f.limit, f.units) : std::string();
}

}  // namespace

const char* finding_group_id(FindingGroup group) {
    switch (group) {
        case FindingGroup::CannotWork: return "circuit_cannot_work";
        case FindingGroup::Unreliable: return "circuit_can_be_unreliable";
        case FindingGroup::QualityOrCost: return "quality_or_cost";
    }
    return "circuit_cannot_work";
}

const char* finding_group_title(FindingGroup group) {
    switch (group) {
        case FindingGroup::CannotWork: return "The circuit cannot work";
        case FindingGroup::Unreliable: return "The circuit can be unreliable";
        case FindingGroup::QualityOrCost: return "Quality or cost";
    }
    return "The circuit cannot work";
}

int FindingOrder::rows_in(FindingGroup group) const {
    return static_cast<int>(std::count_if(rows.begin(), rows.end(), [&](const JoinedFinding& r) {
        return finding_group(r.findings.front().code) == group;
    }));
}

int FindingOrder::findings_in(FindingGroup group) const {
    std::size_t n = 0;
    for (const auto& r : rows)
        if (finding_group(r.findings.front().code) == group) n += r.findings.size();
    return static_cast<int>(n);
}

std::vector<JoinedFinding> order_findings(std::vector<FindingRecord> records) {
    std::vector<Ranked> sorted;
    sorted.reserve(records.size());
    for (auto& f : records) {
        const auto rank = finding_code_rank(f.code);
        const int severity = severity_rank(f.severity);
        const double worst = excess(f);
        sorted.push_back({rank, severity, worst, std::move(f)});
    }
    std::sort(sorted.begin(), sorted.end(), before);

    std::vector<JoinedFinding> rows;
    std::map<std::pair<std::size_t, std::string>, std::size_t> row_of;
    for (auto& r : sorted) {
        const auto [it, is_new] = row_of.try_emplace({r.rank, r.finding.object}, rows.size());
        if (is_new) rows.push_back({static_cast<int>(rows.size()) + 1, {}});
        rows[it->second].findings.push_back(std::move(r.finding));
    }
    return rows;
}

FindingOrder build_finding_order(const UnifiedAuditResult& audit, const KiCadPcb& pcb, int open_connections,
                                 int drc_violations) {
    auto records = Collector(audit, pcb).run();
    // The verdict has only a count of these faults, so the finding has no position.
    const auto count = [&](Text code, int n, Text message) {
        if (n <= 0) return;
        FindingRecord f;
        f.code = code;
        f.check = "verdict";
        f.severity = "error";
        f.object = "board";
        f.message = message;
        f.measured = n;
        f.units = "faults";
        records.push_back(std::move(f));
    };
    count("unrouted_connection", open_connections,
          "The verdict counts connections that have no copper. It gives no position for them.");
    count("drc_violation", drc_violations,
          "The verdict counts violations of the clearance rules. It gives no position for them.");

    FindingOrder order;
    order.rows = order_findings(std::move(records));
    const auto& b = audit.board_audit;
    const auto failed = [&](const char* check, auto n) {
        if (n > 0) order.without_code.emplace_back(check, static_cast<int>(n));
    };
    failed("net_bounds", std::count_if(b.net_bounds.begin(), b.net_bounds.end(), [](const auto& n) { return !n.passed; }));
    failed("placement_intent", std::count_if(b.placement_intent.begin(), b.placement_intent.end(),
                                             [](const auto& p) { return p.status == "fail"; }));
    failed("sense_tap_audit", b.sense_tap_audit.total_decoupling_failures());
    return order;
}

std::string finding_value(double value, std::string_view units) {
    if (!std::isfinite(value)) return {};
    if (units == "um" && std::abs(value) >= 1000.0) return number(value / 1000.0, 3) + " mm";
    if (units == "um") return number(value, 1) + " um";
    if (units == "ratio" || units.empty()) return number(value, 3);
    return number(value, 3) + " " + std::string(units);
}

std::string finding_text(std::string_view text) {
    static constexpr const char* kReplacement = "\xEF\xBF\xBD";
    std::string out;
    for (std::size_t i = 0; i < text.size();) {
        const auto byte = [&](std::size_t k) { return static_cast<unsigned char>(text[k]); };
        const unsigned char c = byte(i);
        const std::size_t length = c < 0x80 ? 1 : c >= 0xC2 && c < 0xE0 ? 2 : c >= 0xE0 && c < 0xF0 ? 3 : c >= 0xF0 && c < 0xF5 ? 4 : 0;
        std::uint32_t code = length == 1 ? c : length == 2 ? c & 0x1F : length == 3 ? c & 0x0F : c & 0x07;
        bool good = length > 0 && i + length <= text.size();
        for (std::size_t k = 1; good && k < length; ++k) {
            good = (byte(i + k) & 0xC0) == 0x80;
            code = code << 6 | (byte(i + k) & 0x3F);
        }
        good = good && !(length == 3 && code < 0x800) && !(length == 4 && (code < 0x10000 || code > 0x10FFFF)) &&
               !(code >= 0xD800 && code < 0xE000);
        if (!good) {
            out += kReplacement;
            ++i;
            continue;
        }
        // Controls, marks that change the direction of the text, and values that XML does not permit.
        const bool hidden = (code < 0x20 && code != '\n' && code != '\t') || (code >= 0x7F && code < 0xA0) ||
                            code == 0x061C || code == 0x200E || code == 0x200F || (code >= 0x2028 && code <= 0x202E) ||
                            (code >= 0x2066 && code <= 0x2069) || code == 0xFFFE || code == 0xFFFF;
        if (hidden) out += kReplacement;
        else if (code == '\n' || code == '\t') out += ' ';
        else if (code == '&') out += "&amp;";
        else if (code == '<') out += "&lt;";
        else if (code == '>') out += "&gt;";
        else if (code == '"') out += "&quot;";
        else if (code == '\'') out += "&#39;";
        else out += text.substr(i, length);
        i += length;
    }
    return out;
}

std::string format_finding_order_json(const FindingOrder& order) {
    std::string o = "{\n    \"groups\": [";
    for (const auto g : kFindingGroups) {
        if (g != kFindingGroups[0]) o += ',';
        o += "\n      {\"group\":" + json(Text(finding_group_id(g))) + ",\"title\":" + json(Text(finding_group_title(g))) +
             ",\"rows\":" + std::to_string(order.rows_in(g)) + ",\"findings\":" + std::to_string(order.findings_in(g)) + "}";
    }
    o += "\n    ],\n    \"rows\": [";
    for (const auto& row : order.rows) {
        const auto& first = row.findings.front();
        if (row.number > 1) o += ',';
        o += "\n      {\"number\":" + std::to_string(row.number) + ",\"group\":" +
             json(Text(finding_group_id(finding_group(first.code)))) + ",\"code\":" + json(Text(first.code)) +
             ",\"object\":" + json(Text(first.object)) + ",\"count\":" + std::to_string(row.findings.size()) +
             ",\"findings\":[";
        bool next = false;
        for (const auto& f : row.findings) {
            if (next) o += ',';
            next = true;
            o += "{\"check\":" + json(Text(f.check)) + ",\"severity\":" + json(Text(f.severity)) + ",\"reference\":" +
                 json(Text(f.reference)) + ",\"pad\":" + json(Text(f.pad)) + ",\"net\":" + json(Text(f.net)) +
                 ",\"layer\":" + json(Text(f.layer)) + ",\"other\":" + json(Text(f.other)) + ",\"position_mm\":" +
                 json(f.position_um) + ",\"end_mm\":" + json(f.end_um) + ",\"measured\":" + json(f.measured) +
                 ",\"limit\":" + json(f.limit) + ",\"limit_kind\":" + json(Text(f.limit_kind)) + ",\"units\":" +
                 json(Text(f.units)) + ",\"message\":" + json(Text(f.message)) + "}";
        }
        o += "]}";
    }
    o += order.rows.empty() ? "],\n" : "\n    ],\n";
    o += "    \"without_code\": [";
    for (std::size_t i = 0; i < order.without_code.size(); ++i)
        o += (i ? "," : "") + ("{\"check\":" + json(Text(order.without_code[i].first))) + ",\"failed\":" +
             std::to_string(order.without_code[i].second) + "}";
    return o + "]\n  }";
}

// The checked pages contain headings and plain paragraphs. Escape all text, including examples.
static std::string troubleshooting_html() {
    static constexpr std::pair<Text, Text> pages[] = {
#include "kr/troubleshooting.inc"
    };
    std::string html;
    for (const auto& [slug, page] : pages) {
        std::istringstream lines{std::string(page)};
        std::string line;
        std::getline(lines, line);
        html += "<details><summary>" + finding_text(line.substr(2)) + "</summary><div id=\"troubleshooting-" +
                finding_text(slug) + "\">\n";
        while (std::getline(lines, line)) {
            if (line.starts_with("## ")) html += "<h4>" + finding_text(line.substr(3)) + "</h4>\n";
            else if (!line.empty()) html += finding_text(line) + " ";
        }
        html += "</div></details>\n";
    }
    return html;
}

std::string render_finding_order_html(const FindingOrder& order) {
    const auto place_text = [](const FindingRecord& f) { return f.position_um ? point_text(*f.position_um) : std::string("-"); };
    const auto or_dash = [](const std::string& s) { return s.empty() ? std::string("-") : finding_text(s); };
    const auto measured = [](const FindingRecord& f) { return f.measured ? finding_value(*f.measured, f.units) : std::string(); };

    std::string o = "<section id=\"finding-order\"><h2>Findings in the order of their effect</h2>\n<div class=\"cards\">\n";
    for (const auto g : kFindingGroups)
        o += "<div class=\"card\"><div class=\"k\">" + std::string(finding_group_title(g)) + "</div><div class=\"v\">" +
             std::to_string(order.findings_in(g)) + "</div><div class=\"s\">findings, joined into " +
             std::to_string(order.rows_in(g)) + " rows</div></div>\n";
    o += "</div>\n<p class=\"meta\">The user guide gives the reason for the group of each code. The group does not change "
         "the severity, the verdict or the exit code. A row joins the findings that have one code and one object. "
         "To get a page with a picture of finding 1, use <code>--finding-page 1=page.svg</code>. "
         "Use <code>1.2</code> for the second finding of row 1. A check that did not run gives no finding.</p>\n";
    for (const auto& [check, n] : order.without_code)
        o += "<p class=\"meta\">" + std::to_string(n) + " failed results of <code>" + check +
             "</code> have no finding code and are not in this list. See the section of that check.</p>\n";
    for (const auto g : kFindingGroups) {
        const std::string title = std::string(finding_group_title(g)) + ": " + std::to_string(order.findings_in(g)) + (order.findings_in(g) == 1 ? " finding" : " findings");
        if (!order.rows_in(g)) {
            o += "<h3>" + title + "</h3><p class=\"empty\">There is no finding in this group.</p>\n";
            continue;
        }
        o += std::string("<details") + (g == FindingGroup::CannotWork ? " open" : "") + "><summary><strong>" + title +
             "</strong></summary><div class=\"panel\"><table><thead><tr><th>No.</th><th>Object</th><th>Finding</th>"
             "<th>Net</th><th>Layer</th><th>Position</th><th>Measured</th><th>Limit</th><th>Code</th><th>Check</th>"
             "</tr></thead><tbody>\n";
        for (const auto& row : order.rows) {
            const auto& f = row.findings.front();
            if (finding_group(f.code) != g) continue;
            o += "<tr><td class=\"num\">" + std::to_string(row.number) + "</td><td>" + finding_text(f.object) + "</td><td>" +
                 finding_text(f.message);
            if (row.findings.size() > 1) {
                o += "<details><summary>" + std::to_string(row.findings.size()) + " findings</summary><ol>";
                for (const auto& m : row.findings)
                    o += "<li>" + place_text(m) + (m.layer.empty() ? "" : ", " + finding_text(m.layer)) +
                         (m.measured ? ", " + finding_text(measured(m)) : "") + ": " + finding_text(m.message) + "</li>";
                o += "</ol></details>";
            }
            o += "</td><td>" + or_dash(f.net) + "</td><td>" + or_dash(f.layer) + "</td><td class=\"num\">" + place_text(f) +
                 "</td><td class=\"num\">" + or_dash(measured(f)) + "</td><td class=\"num\">" + or_dash(limit_text(f)) +
                 "</td><td><a href=\"#troubleshooting-" + finding_text(finding_symptom(f.code)) + "\"><code>" +
                 finding_text(f.code) + "</code></a></td><td>" + finding_text(f.check) + "</td></tr>\n";
        }
        o += "</tbody></table></div></details>\n";
    }
    if (!order.rows.empty()) o += "<h3>Troubleshooting</h3>\n" + troubleshooting_html();
    return o + "</section>\n";
}

std::optional<FindingNumber> parse_finding_number(std::string_view text) {
    const auto dot = text.find('.');
    const auto read = [](Text s, int& value) {
        const auto [end, error] = std::from_chars(s.data(), s.data() + s.size(), value);
        return error == std::errc() && end == s.data() + s.size() && value > 0;
    };
    FindingNumber n;
    if (!read(text.substr(0, dot), n.number)) return std::nullopt;
    if (dot != Text::npos && !read(text.substr(dot + 1), n.member)) return std::nullopt;
    return n;
}

const FindingRecord* find_finding(const FindingOrder& order, FindingNumber n) {
    if (n.number < 1 || static_cast<std::size_t>(n.number) > order.rows.size()) return nullptr;
    const auto& row = order.rows[static_cast<std::size_t>(n.number) - 1].findings;
    return n.member < 1 || static_cast<std::size_t>(n.member) > row.size() ? nullptr : &row[static_cast<std::size_t>(n.member) - 1];
}

}  // namespace kr
