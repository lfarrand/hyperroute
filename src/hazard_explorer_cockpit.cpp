// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2027 Lee Farrand
#include "kr/hazard_explorer_cockpit.hpp"

#include "kr/audit_report.hpp"
#include "kr/canvas_3d_collision.hpp"
#include "kr/electrical_drc_pack.hpp"
#include "kr/gui_document.hpp"
#include "kr/input_sha256.hpp"
#include "kr/ipc4761_dfsc_altfit.hpp"
#include "kr/live_dfx_engine.hpp"
#include "kr/regional_stack_si.hpp"
#include "kr/si_canvas_heatmaps.hpp"
#include "kr/z_axis_clearance.hpp"
#include "strict_json.hpp"

#include <algorithm>
#include <array>
#include <charconv>
#include <cmath>
#include <stdexcept>

namespace kr::hazard {
namespace {
using S = std::string;

S number(double value) {
    if (!std::isfinite(value)) throw std::invalid_argument("Non-finite hazard value");
    char buf[64];
    return {buf, std::to_chars(buf, buf + sizeof buf, value == 0 ? 0. : value).ptr};
}

S key(std::initializer_list<std::string_view> fields) {
    S out;
    for (auto field : fields) {
        out += std::to_string(field.size()) + ":";
        out += field;
    }
    return input_sha256(out);
}

Domain category(const S& check) {
    static const std::map<S, Domain> checks{
        {"emc_audit", Domain::EMC}, {"insulation", Domain::Insulation}, {"signal_integrity", Domain::SI},
        {"signal_boundaries", Domain::SI}, {"parallel_runs", Domain::SI}, {"diff_channels", Domain::SI},
        {"xsignals", Domain::SI}, {"decoupling_review", Domain::PI}, {"commutation_loop_audit", Domain::PI},
        {"power_stage_pours", Domain::PI}, {"vmin_signoff", Domain::PI}, {"via_currents", Domain::PI},
        {"pdn_impedance", Domain::PI}, {"assembly_placement", Domain::DFA}, {"assembly_variant", Domain::DFA},
        {"pick_and_place", Domain::DFA}, {"tool_access", Domain::DFA}, {"test_access", Domain::DFT},
        {"dft_coverage", Domain::DFT}, {"fab_profile", Domain::DFM}, {"fab_drills", Domain::DFM},
        {"drill_aspect", Domain::DFM}, {"inside_corners", Domain::DFM}, {"antipad_sliver_audit", Domain::DFM},
        {"semantic_silkscreen", Domain::DFM}, {"open_pins", Domain::Electrical}, {"passive_ratings", Domain::Electrical}};
    const auto it = checks.find(check);
    return it == checks.end() ? Domain::DRC : it->second;
}

Severity severity(const S& text) {
    if (text == "critical") return Severity::Critical;
    if (text == "error" || text == "fail" || text == "major") return Severity::Error;
    if (text == "info" || text == "note" || text == "advisory") return Severity::Info;
    return Severity::Warning;
}

FindingRecord record(S code, S object, S other, Vec2 from, Vec2 to, double measured, double limit, S unit) {
    FindingRecord f;
    f.code = std::move(code);
    f.object = std::move(object);
    f.other = std::move(other);
    f.position_um = from;
    f.end_um = to;
    f.measured = measured;
    f.limit = limit;
    f.units = std::move(unit);
    return f;
}
} // namespace

void Reports::add(const dfx::Finding& hit, S net) {
    constexpr std::array names{"Acid trap", "Copper sliver", "Mask dam", "Silk overlap", "Thermal spokes", "Probe gap"};
    const Vec2 p{hit.x_um, hit.y_um};
    auto f = record(names.at(static_cast<size_t>(hit.defect)), hit.first, hit.second, p, p, hit.measured,
                    hit.required, hit.defect == dfx::Defect::AcidTrap ? "deg" :
                    hit.defect == dfx::Defect::StarvedThermal ? "spokes" : "um");
    f.layer = hit.layer;
    f.net = std::move(net);
    records_.emplace_back(Domain::LiveDFx, std::move(f));
}

void Reports::add(const dfsc::Assessment& result, Domain domain, const FindingRecord& witness) {
    if (domain != Domain::IPC4761 && domain != Domain::DFSC) throw std::invalid_argument("Invalid DFSC domain");
    if (result.status == dfsc::AssessmentStatus::Pass) return;
    auto f = witness;
    f.object = result.subject;
    f.severity = result.status == dfsc::AssessmentStatus::Fail ? "error" : "warning";
    for (const auto& reason : result.reasons) {
        f.code = reason;
        records_.emplace_back(domain, f);
    }
    if (result.reasons.empty()) records_.emplace_back(domain, f);
}

void Reports::add(const edrc::Finding& hit, FindingRecord witness) {
    witness.code = hit.rule;
    witness.object = hit.subject;
    witness.other = hit.related;
    witness.message = hit.reason;
    witness.measured = hit.measured;
    witness.limit = hit.limit;
    records_.emplace_back(Domain::Electrical, std::move(witness));
}

void Reports::add(const ZFinding& hit) {
    auto xy = [](ZWitness p) { return Vec2{p.x / 1000., p.y / 1000.}; };
    auto emit = [&](S rule, double actual, double limit, S unit) {
        auto f = record(rule, hit.id_a, hit.id_b, xy(hit.witness_a_xyz_nm), xy(hit.witness_b_xyz_nm),
                        actual, limit, unit);
        f.net = hit.net_a;
        f.layer = hit.layer_a;
        f.message = hit.net_b + " on " + hit.layer_b + ", dz " + number(hit.dz_um) + " um";
        records_.emplace_back(Domain::Clearance3D, std::move(f));
    };
    if (hit.clearance_failed) emit("Z clearance", hit.dist_3d_um, hit.required_clearance_um, "um");
    if (hit.dielectric_failed) emit("Dielectric", hit.applied_field_kv_per_mm, hit.required_dielectric_kv_per_mm, "kV/mm");
}

void Reports::add(const CanvasContact& hit, double limit_mm) {
    auto xy = [](MechPoint p) { return Vec2{p.x * 1000, p.y * 1000}; };
    auto f = record("Assembly gap", hit.first, hit.second, xy(hit.p_a), xy(hit.p_b), hit.gap_mm, limit_mm, "mm");
    f.reference = hit.first;
    f.message = "Z (mm) " + number(hit.p_a.z) + " / " + number(hit.p_b.z);
    records_.emplace_back(Domain::Clearance3D, std::move(f));
}

void Reports::add(const SiFinding& hit) {
    const Vec2 p{hit.position_nm.x / 1000., hit.position_nm.y / 1000.};
    auto f = record(hit.code, hit.subject, hit.id, p, p, hit.measured, hit.limit, hit.units);
    f.net = hit.net;
    f.layer = hit.layer;
    f.message = hit.evidence;
    records_.emplace_back(Domain::SI, std::move(f));
}

void Reports::add(const si_canvas::Segment& span, si_canvas::Field field, S net, double limit, S unit) {
    constexpr std::array names{"Z0", "Zdiff", "NEXT mV", "FEXT mV", "NEXT dB", "FEXT dB", "Voltage drop", "Return path"};
    auto xy = [](si_canvas::Point p) { return Vec2{p.x_nm / 1000., p.y_nm / 1000.}; };
    auto f = record(names.at(static_cast<size_t>(field)), net, {}, xy(span.begin.cursor.board),
                    xy(span.end.cursor.board), span.begin.values.get(field), limit, unit);
    f.net = std::move(net);
    f.layer = std::to_string(span.begin.cursor.board.layer);
    f.message = "End value " + number(span.end.values.get(field)) + " " + unit;
    records_.emplace_back(field == si_canvas::Field::DropMv ? Domain::PI : Domain::SI, std::move(f));
}

void Reports::append_to(Revision& revision) const {
    // Keep every member of each joined row. Number identical witnesses only
    // after sorting their full payloads, never in worker completion order.
    std::map<S, std::multimap<S, Finding>> by_id;
    auto collect = [&](Domain domain, const FindingRecord& f) {
        const auto a = f.position_um.value_or(Vec2{}), b = f.end_um.value_or(a);
        Box bounds;
        bounds.add(a);
        bounds.add(b);
        const double radius = f.units == "mm" ? 1000 : f.units == "um" ? 1 : 0;
        bounds = bounds.inflated(std::max(100., radius * std::abs(f.limit.value_or(0))));
        const auto& code = f.code.empty() ? f.check : f.code;
        const auto rule = code.empty() ? label(domain) : label(domain) + "/" + code;
        revision.rules.try_emplace(rule, Rule{rule, {}});
        const auto id = key({rule, f.check, f.object, f.other, f.reference, f.pad, f.net, f.layer,
                             f.position_um ? number(a.x) : "", number(a.y), number(b.x), number(b.y)});
        const auto detail = f.object + " " + f.other + " " + f.message + " " + f.limit_kind;
        const auto payload = key({detail, f.severity, f.units, f.measured ? number(*f.measured) : "",
                                  f.limit ? number(*f.limit) : ""});
        by_id[id].emplace(payload, Finding{id, domain, severity(f.severity), f.net, f.reference, f.layer, rule,
            bounds, a, b, f.measured.value_or(0), f.limit.value_or(0), f.units.empty() ? "-" : f.units,
            detail, f.position_um.has_value(), f.measured.has_value(), f.limit.has_value()});
    };
    for (const auto& row : audit.rows)
        for (const auto& f : row.findings) collect(category(f.check), f);
    for (const auto& [check, count] : audit.without_code) {
        FindingRecord f;
        f.check = check;
        f.object = check;
        for (int i = 0; i < count; ++i) collect(category(check), f);
    }
    for (const auto& [domain, f] : records_) collect(domain, f);
    for (auto& [id, matches] : by_id) {
        size_t index = 0;
        for (auto& [payload, finding] : matches) {
            finding.id = id + "/" + std::to_string(index++);
            revision.findings.push_back(std::move(finding));
        }
    }
}

void Cockpit::load(Revision revision) {
    std::map<S, Finding> previous;
    for (const auto& [id, change] : changes_)
        if (change != Change::Fixed) previous.emplace(id, explorer_.at(id).finding);
    changes_ = explorer_.refresh(revision);
    std::erase_if(previous, [&](const auto& entry) { return changes_.at(entry.first) != Change::Fixed; });
    fixed_ = std::move(previous);
    copper_ = std::move(revision.copper);
}

Witness Cockpit::witness(const S& id) const {
    const auto& row = explorer_.at(id);
    const auto& f = row.finding;
    Witness w{row.diagram(), f.footprint, f.layer, {}, f.located, f.located && norm(f.to - f.from) > 0};
    if (w.located) for (const auto& [name, c] : copper_) {
        const auto b = c.shape.bbox();
        if (b.x0 <= w.footprint.x1 && b.x1 >= w.footprint.x0 &&
            b.y0 <= w.footprint.y1 && b.y1 >= w.footprint.y0) w.copper.push_back(name);
    }
    return w;
}

Revision inspect(const GuiDesign& design, S revision, unsigned workers) {
    auto pcb = read_kicad_pcb(design.board, UnknownBoardToken::Preserve);
    KiCadDesignRules rules;
    if (design.project) rules = parse_kicad_project_rules(*design.project);
    UnifiedAuditOptions options;
    if (design.rules) {
        options.raw_dru_text = *design.rules;
        rules.custom_rules = parse_kicad_dru_rules(*design.rules);
    }
    Reports reports;
    reports.audit = run_unified_board_audit(pcb, &rules, options).finding_order;
    Revision out;
    out.name = std::move(revision);
    std::vector<dfx::Feature> features;
    std::map<S, size_t> copies;
    auto add = [&](S name, const S& net, const S& layer, Shape shape, dfx::Kind kind) {
        name += "/" + std::to_string(copies[name]++);
        out.copper.emplace(name, Copper{net, layer, shape});
        if (!layer.empty() && shape.holes.empty())
            features.push_back({name, layer, net, kind, std::move(shape)});
    };

    // Only straight tracks have fully local, exact bounds here. Hash all
    // other source records globally, including unsupported copper graphics,
    // stackup, local overrides, padstacks and the original (unchorded) arcs.
    std::set<size_t> local;
    for (const auto& s : pcb.segments) {
        const auto id = input_sha256(std::string_view(design.board).substr(s.byte_start, s.byte_end - s.byte_start));
        local.insert(s.top_level_index);
        const auto shape = Shape::capsule(s.start_um, s.end_um, s.width_um / 2);
        add(s.uuid.empty() ? id : s.uuid, s.net_name, s.layer, shape, dfx::Kind::Trace);
        out.rules.emplace("track/" + id, Rule{id, shape.bbox()});
        if (rules.board_rules.min_track_width_um && s.width_um < *rules.board_rules.min_track_width_um) {
            auto f = record("Track width", s.uuid, {}, s.start_um, s.end_um, s.width_um,
                            *rules.board_rules.min_track_width_um, "um");
            f.check = "drc";
            f.net = s.net_name;
            f.layer = s.layer;
            f.severity = "error";
            reports.audit.rows.push_back({0, {std::move(f)}});
        }
    }
    S global;
    for (size_t i = 0; i < pcb.root.items.size(); ++i) {
        const auto& node = pcb.root.items[i];
        if (!local.contains(i)) global += input_sha256(std::string_view(design.board).substr(
            node.byte_start, node.byte_end - node.byte_start));
    }
    out.common_evidence = key({global, design.project.value_or(""), design.rules.value_or("")});
    for (const auto& arc : pcb.arcs)
        for (const auto& chord : arc.chords(false))
            add("arc/" + arc.uuid, arc.net_name, arc.layer,
                Shape::capsule(chord.start_um, chord.end_um, arc.width_um / 2), dfx::Kind::Trace);
    for (const auto& via : pcb.vias)
        for (const auto& layer : via.span_layers)
            add("via/" + via.uuid, via.net_name, layer, Shape::circle(via.position_um, via.size_um / 2), dfx::Kind::Via);
    for (const auto& fp : pcb.footprints)
        for (const auto& pad : fp.pads)
            for (const auto& layer : pad.copper_layers)
                if (pad.pad_type != "np_thru_hole")
                    add("pad/" + fp.reference + "/" + pad.pad_number, pad.net_name, layer,
                        pad.copper_shape_world(), dfx::Kind::Pad);
    for (const auto& zone : pcb.zones)
        for (const auto& fill : zone.filled_polygons)
            if (fill.pts_um.size() >= 3)
                add("zone/" + zone.uuid, fill.net_name, fill.layer, Shape::polygon(fill.pts_um), dfx::Kind::Copper);
    for (const auto& hit : dfx::full_dfx(features, {}, workers)) reports.add(hit, out.copper.at(hit.first).net);
    reports.append_to(out);
    return out;
}

void attach(Revision& revision, std::string_view json, std::string_view board_sha256) {
    using Value = detail::JsonValue;
    Value root;
    S error;
    if (!detail::StrictJsonParser(json).parse(root, error)) throw std::invalid_argument(error);
    auto text = [](const Value& value, const S& field) {
        const auto& item = value.obj_val.at(field);
        if (item.kind != Value::Kind::String) throw std::invalid_argument("Expected text for " + field);
        return item.str_val;
    };
    auto number_at = [](const Value& value) {
        if (value.kind != Value::Kind::Number) throw std::invalid_argument("Expected a hazard measurement");
        return value.num_val;
    };
    if (board_sha256.size() != 64 || text(root, "board_sha256") != board_sha256)
        throw std::invalid_argument("Report does not match the board");
    const auto& rows = root.obj_val.at("findings");
    if (rows.kind != Value::Kind::Array) throw std::invalid_argument("Expected findings array");
    std::map<S, Rule> rules;
    std::map<S, Finding> findings;
    for (const auto& row : rows.arr_val) {
        const auto domain = text(row, "domain");
        int d = 0;
        while (d <= static_cast<int>(Domain::DFT) && label(static_cast<Domain>(d)) != domain) ++d;
        const auto id = text(row, "id"), code = text(row, "rule"), definition = text(row, "definition");
        const auto level = text(row, "severity");
        const auto& xy = row.obj_val.at("witness_um").arr_val;
        if (d > static_cast<int>(Domain::DFT) || id.empty() || code.empty() || definition.empty() ||
            xy.size() != 8 || (level != "critical" && level != "error" && level != "warning" && level != "info"))
            throw std::invalid_argument("Invalid hazard report row");
        const S rule = "external/" + domain + "/" + code;
        const auto name = "external/" + domain + "/" + id;
        Finding f{name, static_cast<Domain>(d), severity(level), text(row, "net"), text(row, "component"),
                  text(row, "layer"), rule, {number_at(xy[0]), number_at(xy[1]), number_at(xy[2]), number_at(xy[3])},
                  {number_at(xy[4]), number_at(xy[5])}, {number_at(xy[6]), number_at(xy[7])},
                  number_at(row.obj_val.at("measured")), number_at(row.obj_val.at("required")), text(row, "unit")};
        if (rules.try_emplace(rule, Rule{definition, {}}).first->second.definition != definition ||
            revision.rules.contains(rule) || !findings.emplace(name, std::move(f)).second)
            throw std::invalid_argument("Duplicate hazard or conflicting rule");
    }
    revision.rules.merge(rules);
    for (auto& [id, f] : findings) revision.findings.push_back(std::move(f));
}
} // namespace kr::hazard
