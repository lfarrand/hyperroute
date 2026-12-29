// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#include "kr/hdi_lamination.hpp"

#include "aperture_check.hpp"
#include "kr/input_sha256.hpp"
#include "rule_json.hpp"

#include <algorithm>
#include <array>
#include <bit>
#include <cmath>
#include <cstdint>
#include <limits>
#include <stdexcept>

namespace kr {

HdiLaminationGraph HdiLaminationGraph::build(int n, HdiBuild build) {
    HdiLaminationGraph graph;
    if (n < 4 || n > 32 || n % 2 != 0) return graph;
    const bool elic = build == HdiBuild::AnyLayer;
    const int layers = elic ? n / 2 - 1 : 1 + static_cast<int>(build);
    if (layers < 1 || layers >= n / 2) return graph;
    graph.sequential_presses = layers;
    using Op = HdiOperation;
    auto add = [&](Op op, int cycle, LayerSpan span, std::vector<std::size_t> deps) {
        graph.steps.push_back({op, cycle, span, std::move(deps)});
        return graph.steps.size() - 1;
    };
    auto laser = [&](int cycle, LayerSpan span, std::size_t press) {
        auto drill = add(Op::Laser, cycle, span, {press});
        return add(Op::CopperFill, cycle, span, {drill});
    };
    const LayerSpan core{layers, n - layers - 1};
    auto first = add(Op::CorePress, 0, core, {});
    auto last = elic ? laser(0, core, first) : add(Op::Mechanical, 0, core, {first});
    for (int cycle = 1; cycle <= layers; ++cycle) {
        const int top = layers - cycle, bottom = n - top - 1;
        auto press = add(Op::Press, cycle, {top, bottom}, {last});
        auto front = laser(cycle, {top, top + 1}, press);
        auto back = laser(cycle, {bottom - 1, bottom}, press);
        // The exposed pair can be mechanically drilled only before the next press.
        last = add(Op::Mechanical, cycle, {top, bottom}, {front, back});
    }
    return graph;
}

std::optional<std::size_t> HdiLaminationGraph::drill_step(LayerSpan span, std::string_view type) const {
    for (std::size_t i = 0; i < steps.size(); ++i) {
        const auto& step = steps[i];
        if (span != step.span) continue;
        if (step.operation == HdiOperation::Laser && type == "micro") return i;
        if (step.operation != HdiOperation::Mechanical) continue;
        const bool final_press = step.cycle == sequential_presses;
        if (final_press && type == "through") return i;
        if (!final_press && (type == "blind" || type == "buried")) return i;
    }
    return std::nullopt;
}

namespace {
using detail::plot_json_string;
namespace json = rule_json;
constexpr std::array tests_by_id{"IST", "HATS", "OM-D", "microsection", "reflow"};
constexpr std::array statuses{"missing", "pass", "fail", "expired"};
constexpr std::array revisions{"IPC-2226A", "IPC-6012E", "IPC-6012F"};

int integer(const json::Value& object, const char* key) {
    const auto& v = json::get(object, key, json::Kind::Number);
    if (!v.is_int || v.int_val < 0 || v.int_val > std::numeric_limits<int>::max())
        throw std::invalid_argument("expected a nonnegative HDI ledger integer");
    return static_cast<int>(v.int_val);
}

template <typename Enum, std::size_t N>
Enum lookup(const std::array<const char*, N>& names, const std::string& text) {
    auto it = std::find(names.begin(), names.end(), text);
    if (it == names.end()) throw std::invalid_argument("unknown HDI ledger value");
    return static_cast<Enum>(it - names.begin());
}

bool blank(const std::string& text) {
    return text.find_first_not_of(" \t\r\n") == std::string::npos;
}

HdiStatus evaluate(const HdiQualification& q, const HdiBinding& binding, const HdiProfile& p) {
    if (!q.ledger || q.ledger->binding != binding || !q.verify || q.as_of_day <= 0)
        return HdiStatus::Missing;
    const auto& ledger = *q.ledger;
    if (blank(ledger.signer) || blank(ledger.coupon) || blank(ledger.signature) ||
        !q.verify(ledger.signer, ledger.signing_payload(), ledger.signature))
        return HdiStatus::Missing;

    bool stress = false, section = false, reflow = false, expired = false;
    for (const auto& [id, test] : ledger.tests) {
        if (test.status == HdiStatus::Fail) return HdiStatus::Fail;
        if (test.status == HdiStatus::Missing) continue;
        if (test.status == HdiStatus::Expired || test.expires_day < q.as_of_day) {
            expired = true;
            continue;
        }
        if (blank(test.report)) continue;
        if (id == HdiTest::Microsection) section = true;
        else if (id == HdiTest::Reflow) reflow = p.min_reflows > 0 && test.cycles >= p.min_reflows;
        else stress |= p.min_thermal_cycles > 0 && test.cycles >= p.min_thermal_cycles;
    }
    if (expired) return HdiStatus::Expired;
    return stress && section && reflow ? HdiStatus::Pass : HdiStatus::Missing;
}
}  // namespace

std::string HdiCouponLedger::signing_payload() const {
    const auto& b = binding;
    std::string s = R"({"schema_version":1,"stackup_sha256":)" + plot_json_string(b.stackup_sha256) +
        R"(,"geometry_sha256":)" + plot_json_string(b.geometry_sha256) +
        R"(,"profile_sha256":)" + plot_json_string(b.profile_sha256) +
        R"(,"fabricator":)" + plot_json_string(b.fabricator) +
        R"(,"revision":)" + plot_json_string(b.revision) +
        R"(,"class":)" + std::to_string(b.product_class) +
        R"(,"coupon":)" + plot_json_string(coupon) +
        R"(,"signer":)" + plot_json_string(signer) + R"(,"tests":{)";
    for (const auto& [id, test] : tests) {
        if (s.back() != '{') s += ',';
        s += plot_json_string(tests_by_id.at(static_cast<std::size_t>(id))) +
            R"(:{"status":)" + plot_json_string(statuses.at(static_cast<std::size_t>(test.status))) +
            R"(,"report":)" + plot_json_string(test.report) +
            R"(,"cycles":)" + std::to_string(test.cycles) +
            R"(,"expires_day":)" + std::to_string(test.expires_day) + '}';
    }
    return s + "}}";
}

std::string HdiCouponLedger::json() const {
    auto s = signing_payload();
    s.pop_back();
    return s + R"(,"signature":)" + plot_json_string(signature) + '}';
}

HdiCouponLedger HdiCouponLedger::from_json(std::string_view text) {
    auto root = json::parse(text, {"schema_version", "stackup_sha256", "geometry_sha256", "profile_sha256",
                                   "fabricator", "revision", "class", "coupon", "signer", "tests", "signature"});
    HdiCouponLedger ledger;
    ledger.binding = {json::text(root, "stackup_sha256"), json::text(root, "geometry_sha256"),
                      json::text(root, "profile_sha256"), json::text(root, "fabricator"),
                      json::text(root, "revision"), integer(root, "class")};
    const auto& b = ledger.binding;
    for (const auto* digest : {&b.stackup_sha256, &b.geometry_sha256, &b.profile_sha256})
        if (digest->size() != 64 || digest->find_first_not_of("0123456789abcdef") != std::string::npos)
            throw std::invalid_argument("invalid HDI binding digest");
    lookup<HdiRevision>(revisions, b.revision);
    if (b.product_class != 2 && b.product_class != 3) throw std::invalid_argument("invalid HDI class");
    ledger.coupon = json::text(root, "coupon");
    ledger.signer = json::text(root, "signer");
    ledger.signature = json::text(root, "signature");
    for (const auto& [name, obj] : json::get(root, "tests", json::Kind::Object).obj_val) {
        json::fields(obj, {"status", "report", "cycles", "expires_day"});
        ledger.tests[lookup<HdiTest>(tests_by_id, name)] = {
            lookup<HdiStatus>(statuses, json::text(obj, "status")),
            json::get(obj, "report", json::Kind::String).str_val,
            integer(obj, "cycles"), integer(obj, "expires_day")};
    }
    return ledger;
}

namespace {
// Length-delimited strings and IEEE bit patterns keep signing independent of
// locale, float formatting and host byte order. Preserve physical file order.
struct Digest {
    std::string bytes;
    void append(const std::string& v) { bytes += std::to_string(v.size()) + ':' + v; }
    void append(double v) { bytes += std::to_string(std::bit_cast<std::uint64_t>(v)) + ';'; }
    template <class T> void append(const std::optional<T>& v) {
        if (v) append(*v);
        else bytes += "-;";
    }
    template <class T> void append(T v) { bytes += std::to_string(static_cast<int>(v)) + ';'; }
    template <class... T> void add(const T&... values) { (append(values), ...); }
    std::string finish() const { return input_sha256(bytes); }
};

bool positive(double v) { return std::isfinite(v) && v > 0; }

double aspect_limit(const HdiProfile& p) {
    return p.max_aspect.value_or(p.product_class == HdiClass::Class3 ? 0.75 : 0.85);
}

HdiBinding bind_profile(const HdiProfile& p) {
    Digest key;
    key.add(p.fabricator, p.revision, p.product_class, p.diameter, aspect_limit(p),
            p.max_unqualified_stack, p.min_target_ring_um, p.min_capture_ring_um,
            p.min_wrap_um, p.min_cap_um, p.max_dimple_um, p.min_stagger_um,
            p.min_resin_percent, p.min_thermal_cycles, p.min_reflows);
    return {{}, {}, key.finish(), p.fabricator, revisions.at(static_cast<std::size_t>(p.revision)),
            p.product_class == HdiClass::Class3 ? 3 : 2};
}

struct Gap {
    double depth_um = 0;
    bool resin_risk = false, weave_risk = false;
};

std::vector<Gap> inspect_stack(HdiAudit& out, const KiCadStackup& stack,
                               const std::vector<std::string>& names, const HdiProcess& process,
                               const HdiProfile& profile) {
    const auto& copper = stack.copper_layers;
    const auto& plies = stack.dielectrics;
    const auto n = names.size();
    if (!stack.has_stackup || copper.size() != n || plies.size() != process.plies.size()) {
        out.findings.push_back({"incomplete_stackup", {}});
        return {};
    }
    Digest key;
    key.add(process.build, stack.copper_finish, stack.board_thickness_um, n);
    bool incomplete = false, asymmetric = false;
    for (std::size_t i = 0; i < n; ++i) {
        const auto& c = copper[i];
        key.add(c.canonical_name, c.thickness_um);
        incomplete |= c.canonical_name != names[i] || !positive(c.thickness_um.value_or(0));
        asymmetric |= c.thickness_um != copper[n - 1 - i].thickness_um;
    }
    std::vector<Gap> gaps(n - 1);
    key.add(plies.size());
    std::size_t gap = 0;
    for (std::size_t i = 0; i < plies.size(); ++i) {
        const auto& d = plies[i];
        const auto& info = process.plies[i];
        const auto j = plies.size() - 1 - i;
        const auto& mirror = plies[j];
        while (gap + 1 < gaps.size() && names[gap] != d.upper_copper_layer) ++gap;
        incomplete |= d.upper_copper_layer != names[gap] || d.lower_copper_layer != names[gap + 1] ||
                      !positive(d.thickness_um.value_or(0)) || blank(info.glass_style);
        asymmetric |= d.thickness_um != mirror.thickness_um || d.type != mirror.type ||
                      d.material != mirror.material || info.glass_style != process.plies[j].glass_style ||
                      mirror.upper_copper_layer != names[n - gap - 2];
        key.add(d.upper_copper_layer, d.lower_copper_layer, d.type, d.material, d.thickness_um,
                d.epsilon_r, d.loss_tangent, info.glass_style, info.resin_percent, info.laser_compatible);
        auto& g = gaps[gap];
        g.depth_um += d.thickness_um.value_or(0);
        g.resin_risk |= !positive(info.resin_percent) || info.resin_percent > 100 ||
                        info.resin_percent < profile.min_resin_percent;
        g.weave_risk |= !info.laser_compatible.value_or(false);
    }
    for (const auto& g : gaps) incomplete |= !positive(g.depth_um);
    for (const auto& mask : stack.solder_masks)
        key.add(mask.name, mask.material, mask.thickness_um, mask.epsilon_r, mask.loss_tangent);
    out.binding.stackup_sha256 = key.finish();
    if (incomplete) out.findings.push_back({"incomplete_stackup", {}});
    if (asymmetric) out.findings.push_back({"asymmetric_stackup", {}});
    return gaps;
}

bool in_pad(const KiCadPcb& pcb, const KiCadVia& via) {
    for (const auto& footprint : pcb.footprints)
        for (const auto& pad : footprint.pads)
            if (pad.pad_type == "smd" && (pad.on_layer(via.start_layer) || pad.on_layer(via.end_layer)) &&
                dist_point_shape(via.position_um, pad.copper_shape_world()) < via.drill_um / 2)
                return true;
    return false;
}

void inspect_laser(HdiAudit& out, std::size_t index, const KiCadVia& via, const HdiViaProcess& spec,
                   const HdiProfile& p, const Gap& gap, bool filled) {
    auto flag = [&](const char* code) { out.findings.push_back({code, index}); };
    const double diameter = p.diameter == HdiDiameter::Drilled ? via.drill_um : spec.finished_um.value_or(0);
    if (!positive(diameter) || diameter > via.drill_um) flag("invalid_laser_diameter");
    else if (gap.depth_um > diameter * aspect_limit(p)) flag("laser_aspect_ratio");
    // A custom padstack needs both endpoint lands. Never silently use the nominal pad.
    const double pad = via.padstack_raw.empty() ? via.size_um : 0;
    auto ring = [&](double land, double minimum) {
        return positive(land) && (land - via.drill_um) / 2 >= minimum;
    };
    if (!ring(spec.target_pad_um.value_or(pad), p.min_target_ring_um)) flag("target_ring");
    if (!ring(spec.capture_pad_um.value_or(pad), p.min_capture_ring_um)) flag("capture_ring");
    if (!positive(p.min_wrap_um)) flag("missing_wrap_spec");
    else if (!positive(spec.wrap_um.value_or(0)) || *spec.wrap_um < p.min_wrap_um) flag("wrap_plating");
    if (!spec.copper_filled || !filled) flag("copper_fill");
    if (!spec.dimple_um || !std::isfinite(*spec.dimple_um) || *spec.dimple_um < 0 ||
        *spec.dimple_um > p.max_dimple_um) flag("dimple");
    if (gap.resin_risk) flag("resin_starvation");
    if (gap.weave_risk) flag("glass_weave");
}

struct Drill {
    std::size_t index;
    LayerSpan span;
    bool laser;
    int levels;
};

std::vector<Drill> inspect_vias(HdiAudit& out, const KiCadPcb& pcb, const HdiProcess& process,
                                const HdiProfile& profile, const std::vector<std::string>& names,
                                const std::vector<Gap>& gaps) {
    std::vector<Drill> drills;
    // One bit per dielectric gap. Sharing an endpoint is legal, drilling the
    // same gap twice at the same centre (including a later through drill) is not.
    std::map<std::pair<double, double>, std::uint32_t> occupied;
    Digest key;
    auto layer = [&](const std::string& name) {
        return static_cast<int>(std::find(names.begin(), names.end(), name) - names.begin());
    };
    for (std::size_t i = 0; i < pcb.vias.size(); ++i) {
        const auto& v = pcb.vias[i];
        const auto span = normalize_span(layer(v.start_layer), layer(v.end_layer));
        out.drill_steps[i] = out.graph.drill_step(span, v.via_type);
        if (!out.drill_steps[i]) {
            out.findings.push_back({"impossible_drill_span", i});
            continue;
        }
        if (!positive(v.drill_um) || !positive(v.size_um) || v.size_um < v.drill_um ||
            !std::isfinite(v.position_um.x) || !std::isfinite(v.position_um.y)) {
            out.findings.push_back({"invalid_via_geometry", i});
            continue;
        }
        auto& used = occupied[{v.position_um.x, v.position_um.y}];
        const auto mask = ((std::uint32_t{1} << span.layer_step()) - 1) << span.from;
        if (used & mask) out.findings.push_back({"overlapping_drills", i});
        used |= mask;
        const auto it = process.overrides.find(i);
        const auto& spec = it == process.overrides.end() ? process.standard : it->second;
        const auto protection = pcb.effective_protection(v);
        const bool filled = protection.filled == ViaFeature::Yes;
        const bool vippo = span.touches_outer(static_cast<int>(names.size())) && in_pad(pcb, v);
        key.add(v.start_layer, v.end_layer, v.via_type, v.net_name, v.position_um.x, v.position_um.y,
                v.drill_um, v.size_um, v.padstack_raw, v.backdrill_start_layer, v.backdrill_end_layer,
                v.backdrill_size_um, v.remove_unused_layers, v.keep_end_layers, protection.filled,
                protection.capped, vippo, spec.finished_um, spec.capture_pad_um, spec.target_pad_um,
                spec.wrap_um, spec.cap_um, spec.dimple_um, spec.copper_filled);
        if (vippo && (!filled || protection.capped != ViaFeature::Yes || !positive(profile.min_cap_um) ||
                      !positive(spec.cap_um.value_or(0)) || *spec.cap_um < profile.min_cap_um))
            out.findings.push_back({"vippo_cap", i});
        const bool laser = v.via_type == "micro";
        if (laser) inspect_laser(out, i, v, spec, profile, gaps[span.from], filled);
        if (v.via_type != "through") drills.push_back({i, span, laser, laser ? 1 : 0});
    }
    out.binding.geometry_sha256 = key.finish();
    return drills;
}

// Walk shared interfaces from top to bottom, independent of via file order.
// A direct interface always counts. For offsets use the nearest same-net
// continuation, so an array does not generate every pair of remote vias.
void inspect_interfaces(HdiAudit& out, const KiCadPcb& pcb, const HdiProfile& p,
                        std::vector<Drill>& drills) {
    std::stable_sort(drills.begin(), drills.end(), [](const Drill& a, const Drill& b) {
        return a.span.from < b.span.from;
    });
    std::map<int, std::vector<const Drill*>> ending;
    for (auto& lower : drills) {
        const auto& b = pcb.vias[lower.index];
        bool direct = false;
        const Drill* nearest = nullptr;
        double pitch = std::numeric_limits<double>::infinity();
        for (const auto* upper : ending[lower.span.from]) {
            if (!upper->laser && !lower.laser) continue;
            const auto& a = pcb.vias[upper->index];
            const double distance = norm(a.position_um - b.position_um);
            if (distance == 0) {
                direct = true;
                if (a.net_name != b.net_name) out.findings.push_back({"interface_net_mismatch", lower.index});
                const bool stack = upper->laser && lower.laser;
                if (stack) lower.levels = std::max(lower.levels, upper->levels + 1);
                out.interfaces.push_back({stack ? HdiInterfaceKind::Stacked : HdiInterfaceKind::OnBuried,
                                          upper->index, lower.index, 0, std::max(upper->levels, lower.levels)});
                if (out.evidence != HdiStatus::Pass && (!stack || lower.levels > p.max_unqualified_stack))
                    out.findings.push_back({stack ? "stack_coupon_required" : "buried_coupon_required",
                                            lower.index});
            } else if (a.net_name == b.net_name && distance < pitch) {
                pitch = distance;
                nearest = upper;
            }
        }
        if (!direct && nearest) {
            out.interfaces.push_back({HdiInterfaceKind::Staggered, nearest->index, lower.index, pitch, 1});
            if (pitch < p.min_stagger_um) out.findings.push_back({"stagger_pitch", lower.index});
        }
        ending[lower.span.to].push_back(&lower);
    }
}
}  // namespace

HdiAudit HdiReliabilityAuditor::audit(const KiCadPcb& pcb, const HdiProfile& p,
                                      const HdiProcess& process, const HdiQualification& q) {
    HdiAudit out;
    out.drill_steps.resize(pcb.vias.size());
    const auto names = pcb.copper_layer_names();
    out.graph = HdiLaminationGraph::build(static_cast<int>(names.size()), process.build);
    if (out.graph.steps.empty()) {
        out.findings.push_back({"invalid_buildup", {}});
        return out;
    }
    if (blank(p.fabricator) || !positive(aspect_limit(p)) || p.max_unqualified_stack < 1 ||
        !positive(p.min_target_ring_um) || !positive(p.min_capture_ring_um) ||
        !positive(p.max_dimple_um) || !positive(p.min_stagger_um) ||
        !positive(p.min_resin_percent) || p.min_resin_percent > 100 ||
        p.min_reflows <= 0 || p.min_thermal_cycles <= 0)
        out.findings.push_back({"incomplete_profile", {}});
    if (!process.overrides.empty() && process.overrides.rbegin()->first >= pcb.vias.size())
        out.findings.push_back({"unknown_via_override", {}});
    out.binding = bind_profile(p);
    const auto gaps = inspect_stack(out, pcb.stackup, names, process, p);
    if (gaps.empty()) return out;
    auto drills = inspect_vias(out, pcb, process, p, names, gaps);
    if (std::none_of(drills.begin(), drills.end(), [](const Drill& d) { return d.laser; }))
        out.findings.push_back({"no_microvias", {}});
    if (out.findings.empty()) out.evidence = evaluate(q, out.binding, p);
    inspect_interfaces(out, pcb, p, drills);
    return out;
}

HdiAudit audit_pcb_hdi(const KiCadPcb& pcb, const HdiProfile& profile,
                       const HdiProcess& process, const HdiQualification& qualification) {
    return HdiReliabilityAuditor::audit(pcb, profile, process, qualification);
}

}  // namespace kr
