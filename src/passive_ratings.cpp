// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#include "kr/passive_ratings.hpp"

#include "kr/current_infer.hpp"
#include "kr/operating_power.hpp"

#include <algorithm>
#include <cmath>
#include <iomanip>
#include <limits>
#include <locale>
#include <map>
#include <set>
#include <sstream>
#include <stdexcept>
#include <tuple>

namespace kr {
namespace {

constexpr double kBoundaryEps = 1e-12;

std::string fmt_num(double v, int prec = 6) {
    if (!std::isfinite(v)) return "0";
    if (std::abs(v) < 1e-15) v = 0.0;
    std::ostringstream o;
    o.imbue(std::locale::classic());
    o << std::fixed << std::setprecision(prec) << v;
    std::string s = o.str();
    if (s.find('.') != std::string::npos) {
        s.erase(s.find_last_not_of('0') + 1);
        if (!s.empty() && s.back() == '.') s.pop_back();
    }
    return (s == "-0" || s.empty()) ? "0" : s;
}

std::string fmt_cap(double f) {
    if (!std::isfinite(f) || f < 0.0) return "0 F";
    if (f >= 1e-3) return fmt_num(f * 1e3, 3) + " mF";
    if (f >= 1e-6) return fmt_num(f * 1e6, 3) + " uF";
    if (f >= 1e-9) return fmt_num(f * 1e9, 3) + " nF";
    return fmt_num(f * 1e12, 3) + " pF";
}

std::string json_escape(std::string_view s) {
    static constexpr char kHex[] = "0123456789abcdef";
    std::string out = "\"";
    for (const char ch : s) {
        const auto byte = static_cast<unsigned char>(ch);
        if (ch == '"' || ch == '\\') {
            out.push_back('\\');
            out.push_back(ch);
        } else if (ch == '\n') {
            out += "\\n";
        } else if (ch == '\r') {
            out += "\\r";
        } else if (ch == '\t') {
            out += "\\t";
        } else if (byte < 0x20) {
            out += "\\u00";
            out.push_back(kHex[byte >> 4]);
            out.push_back(kHex[byte & 0xF]);
        } else {
            out.push_back(ch);
        }
    }
    out.push_back('"');
    return out;
}

std::string html_escape(std::string_view s) {
    std::string out;
    out.reserve(s.size());
    for (const char ch : s) {
        switch (ch) {
            case '&': out += "&amp;"; break;
            case '<': out += "&lt;"; break;
            case '>': out += "&gt;"; break;
            case '"': out += "&quot;"; break;
            case '\'': out += "&#39;"; break;
            default: out.push_back(ch); break;
        }
    }
    return out;
}

std::string json_opt_num(const std::optional<double>& v, int prec = 6) {
    if (!v || !std::isfinite(*v)) return "null";
    return fmt_num(*v, prec);
}

std::string json_opt_str(std::string_view s) {
    return s.empty() ? "null" : json_escape(s);
}

bool footprint_has_dnp_attr(const KiCadPcb& pcb, const KiCadFootprint& fp) {
    if (!pcb.root.is_list || fp.top_level_index >= pcb.root.size()) return false;
    const KiCadSExpr& node = pcb.root.items[fp.top_level_index];
    if (!node.is_list) return false;
    const auto* attr = node.find("attr");
    if (!attr || !attr->is_list) return false;
    for (std::size_t i = 1; i < attr->items.size(); ++i) {
        if (!attr->items[i].is_list && attr->items[i].atom == "dnp") return true;
    }
    return false;
}

std::string record_source_label(const PartThermalElectricalRecord& rec,
                                const PartQualifiedValue& qv) {
    std::string src;
    if (!rec.provenance.datasheet_ref.empty()) {
        src = rec.provenance.datasheet_ref;
    } else if (!rec.provenance.source_url.empty()) {
        src = rec.provenance.source_url;
    } else if (!rec.provenance.provider.empty()) {
        src = rec.provenance.provider;
    }
    if (!qv.conditions.empty()) {
        if (!src.empty()) src += " (";
        src += qv.conditions;
        if (src.size() > qv.conditions.size()) src += ")";
    }
    return src;
}

bool pad_ref_matches_part(std::string_view pad_ref, std::string_view part_ref) {
    if (pad_ref.size() <= part_ref.size() + 1) return false;
    if (pad_ref.substr(0, part_ref.size()) != part_ref) return false;
    const char sep = pad_ref[part_ref.size()];
    return sep == '-' || sep == ':' || sep == '.';
}

struct ResolvedNetVoltage {
    double voltage_v = 0.0;
    std::string source_kind;  // "plan_file", "feedback_divider", "regulator_fixed", "net_name"
    std::string source_detail;
    bool from_net_name = false;
};

void validate_options(const PassiveRatingOptions& options) {
    const auto check_margin = [](double m, const char* name) {
        if (!std::isfinite(m) || m < 1.0) {
            throw std::invalid_argument(std::string(name) + " must be finite and >= 1.0");
        }
    };
    check_margin(options.margins.capacitor_voltage_margin, "capacitor_voltage_margin");
    check_margin(options.margins.resistor_power_margin, "resistor_power_margin");
    check_margin(options.margins.inductor_current_margin, "inductor_current_margin");

    for (const auto& [net, rv] : options.rail_voltages) {
        if (net.empty()) throw std::invalid_argument("rail_voltages net name must not be empty");
        if (!std::isfinite(rv.voltage_v)) {
            throw std::invalid_argument("rail_voltages['" + net + "'] must be finite");
        }
    }
    for (const auto& [ref, pc] : options.part_currents) {
        if (ref.empty()) throw std::invalid_argument("part_currents reference must not be empty");
        if (!std::isfinite(pc.current_a) || pc.current_a < 0.0) {
            throw std::invalid_argument("part_currents['" + ref + "'] must be finite and >= 0");
        }
    }
}

void add_unique(std::vector<std::string>& vec, const std::string& item) {
    if (std::find(vec.begin(), vec.end(), item) == vec.end()) {
        vec.push_back(item);
    }
}

// Enrich an InferCircuitBoard with cached part ratings so feedback dividers and fixed regulators
// can yield rail voltages and branch currents without guessing.
void enrich_infer_circuit_with_cache(const KiCadPcb& pcb,
                                     const PartDataCache* cache,
                                     InferCircuitBoard& board) {
    if (!cache || cache->empty()) return;
    std::map<std::string, const PartThermalElectricalRecord*> rec_by_ref;
    for (const auto& fp : pcb.footprints) {
        if (fp.reference.empty()) continue;
        const PartQueryKey q = extract_footprint_part_query(pcb, fp);
        const PartThermalElectricalRecord* rec = cache->peek(q);
        if (rec && !rec->not_found) {
            rec_by_ref.emplace(fp.reference, rec);
        }
    }
    for (auto& part : board.parts) {
        const auto it = rec_by_ref.find(part.ref);
        if (it == rec_by_ref.end()) continue;
        const PartThermalElectricalRecord& rec = *it->second;
        if (rec.v_ref_v.has_value() && !part.ratings.v_ref_v) part.ratings.v_ref_v = *rec.v_ref_v.value;
        if (rec.v_out_nominal_v.has_value() && !part.ratings.v_out_nominal_v) {
            part.ratings.v_out_nominal_v = *rec.v_out_nominal_v.value;
        }
        if (rec.max_current_a.is_usable_as_max_bound() && !part.ratings.i_max_a) {
            part.ratings.i_max_a = *rec.max_current_a.value;
            if ((part.kind == InferPartKind::LinearRegulator ||
                 part.kind == InferPartKind::SwitchingRegulator) &&
                !part.ratings.i_limit_a) {
                part.ratings.i_limit_a = *rec.max_current_a.value;
            }
        }
        if (rec.saturation_current_a.has_value() && !part.ratings.i_sat_a) {
            part.ratings.i_sat_a = *rec.saturation_current_a.value;
        }
        if (rec.dc_resistance_ohm.has_value() && !part.ratings.dcr_ohm) {
            part.ratings.dcr_ohm = *rec.dc_resistance_ohm.value;
        }
        if (rec.rds_on_max_ohm.is_usable_as_max_bound() && !part.ratings.rds_on_ohm) {
            part.ratings.rds_on_ohm = *rec.rds_on_max_ohm.value;
        }
        if (rec.max_power_w.is_usable_as_max_bound() && !part.ratings.p_max_w &&
            part.kind != InferPartKind::Resistor && part.kind != InferPartKind::Capacitor &&
            part.kind != InferPartKind::Inductor) {
            part.ratings.p_max_w = *rec.max_power_w.value;
        }
        if (rec.efficiency_typical.has_value() && !part.ratings.efficiency) {
            part.ratings.efficiency = *rec.efficiency_typical.value;
        }
        if (rec.dropout_v.has_value() && !part.ratings.dropout_v) {
            part.ratings.dropout_v = *rec.dropout_v.value;
        }
        if (rec.quiescent_current_a.has_value() && !part.ratings.i_quiescent_a) {
            part.ratings.i_quiescent_a = *rec.quiescent_current_a.value;
        }
    }
}

bool is_inductor_limit_qualified(const PartQualifiedValue& qv) {
    return qv.has_value() && std::isfinite(*qv.value) && *qv.value > 0.0 &&
           (qv.qualification == PartValueQualification::ExactMax ||
            qv.qualification == PartValueQualification::MinGuaranteed);
}

}  // namespace

const char* passive_part_type_str(PassivePartKind kind) {
    switch (kind) {
        case PassivePartKind::Capacitor: return "capacitor";
        case PassivePartKind::Resistor: return "resistor";
        case PassivePartKind::Inductor: return "inductor";
    }
    return "capacitor";
}

const char* passive_rating_status_str(PassiveRatingStatus status) {
    switch (status) {
        case PassiveRatingStatus::Pass: return "pass";
        case PassiveRatingStatus::MarginFailed: return "fail";
        case PassiveRatingStatus::RatingExceeded: return "exceeded";
        case PassiveRatingStatus::Unknown: return "unknown";
        case PassiveRatingStatus::NotFitted: return "not_fitted";
    }
    return "unknown";
}

const char* passive_rating_code_name(PassiveRatingFindingCode code) {
    switch (code) {
        case PassiveRatingFindingCode::VoltageExceeded: return "passive_rating.voltage_exceeded";
        case PassiveRatingFindingCode::VoltageMargin: return "passive_rating.voltage_margin";
        case PassiveRatingFindingCode::PowerExceeded: return "passive_rating.power_exceeded";
        case PassiveRatingFindingCode::PowerMargin: return "passive_rating.power_margin";
        case PassiveRatingFindingCode::CurrentExceeded: return "passive_rating.current_exceeded";
        case PassiveRatingFindingCode::CurrentMargin: return "passive_rating.current_margin";
        case PassiveRatingFindingCode::Unknown: return "passive_rating.unknown";
    }
    return "passive_rating.unknown";
}

PassiveRatingReport audit_passive_ratings(const KiCadPcb& pcb,
                                          const PassiveRatingOptions& options) {
    validate_options(options);

    PassiveRatingReport report;
    report.margins = options.margins;
    report.assumptions = kPassiveRatingAssumptions;

    // 1. Run net analysis (enriched with cached part data and plan rail voltages/currents).
    InferCircuitBoard infer_board = build_infer_circuit_from_kicad_pcb(pcb);
    enrich_infer_circuit_with_cache(pcb, options.part_cache, infer_board);

    CurrentInferOptions infer_opt;
    for (const auto& [net, rv] : options.rail_voltages) {
        InferVoltageOverride ov;
        ov.net_name = net;
        ov.voltage_v = rv.voltage_v;
        ov.note = rv.source.empty() ? "plan_file" : rv.source;
        infer_opt.voltage_overrides.push_back(std::move(ov));
    }
    for (const auto& nc : options.net_currents) {
        if (!std::isfinite(nc.current_a) || nc.current_a < 0.0 || nc.net.empty()) continue;
        InferCurrentOverride ov;
        ov.net_name = nc.net;
        ov.current_max_a = nc.current_a;
        ov.note = "net_current";
        auto split_pad = [](const std::string& pad, std::string& ref, std::string& pin) {
            const auto pos = pad.find_first_of("-:");
            if (pos != std::string::npos) {
                ref = pad.substr(0, pos);
                pin = pad.substr(pos + 1);
            }
        };
        if (!nc.from_pin.empty()) split_pad(nc.from_pin, ov.from_ref, ov.from_pin);
        if (!nc.to_pin.empty()) split_pad(nc.to_pin, ov.to_ref, ov.to_pin);
        infer_opt.current_overrides.push_back(std::move(ov));
    }
    const CurrentInferReport infer_report = infer_circuit_currents(infer_board, infer_opt);

    // 2. Build resolved net voltage table (plan file > net analysis > net name with note).
    std::map<std::string, ResolvedNetVoltage> net_voltages;
    for (const auto& [net, rv] : options.rail_voltages) {
        net_voltages[net] = {rv.voltage_v, "plan_file",
                             rv.source.empty() ? "plan_file" : rv.source, false};
    }
    for (const auto& est : infer_report.voltages) {
        if (!est.voltage_v.has_value() || !std::isfinite(*est.voltage_v)) continue;
        if (net_voltages.count(est.net_name) > 0) continue;
        if (est.source == InferVoltageSource::FeedbackDivider ||
            est.source == InferVoltageSource::RegulatorFixed) {
            net_voltages[est.net_name] = {*est.voltage_v, infer_voltage_source_name(est.source),
                                          est.derivation, false};
        } else if (est.source == InferVoltageSource::RailNameConvention) {
            if (options.allow_net_name_voltages) {
                net_voltages[est.net_name] = {*est.voltage_v, "net_name", est.derivation, true};
            }
        }
    }

    // 3. Map optional assembly variant overrides by footprint top_level_index.
    std::map<std::size_t, const AssemblyPart*> variant_by_index;
    if (options.assembly_variant != nullptr) {
        for (const auto& ap : options.assembly_variant->parts) {
            variant_by_index[ap.top_level_index] = &ap;
        }
    }

    // 4. Sort footprints deterministically by reference then top_level_index.
    std::vector<const KiCadFootprint*> sorted_fps;
    sorted_fps.reserve(pcb.footprints.size());
    for (const auto& fp : pcb.footprints) sorted_fps.push_back(&fp);
    std::sort(sorted_fps.begin(), sorted_fps.end(), [](const KiCadFootprint* a, const KiCadFootprint* b) {
        return std::tie(a->reference, a->top_level_index) < std::tie(b->reference, b->top_level_index);
    });

    // 5. Evaluate each passive footprint.
    for (const KiCadFootprint* fp_ptr : sorted_fps) {
        const KiCadFootprint& fp = *fp_ptr;
        const auto var_it = variant_by_index.find(fp.top_level_index);
        const AssemblyPart* var_part = (var_it != variant_by_index.end()) ? var_it->second : nullptr;

        PartQueryKey query = extract_footprint_part_query(pcb, fp);
        const std::string ref = var_part ? var_part->reference : fp.reference;
        const bool is_dnp = var_part ? var_part->dnp : footprint_has_dnp_attr(pcb, fp);

        if (var_part != nullptr) {
            if (var_part->value != fp.value) query.value = var_part->value;
            if (var_part->package != fp.library_id) query.footprint_name = var_part->package;
            if (!var_part->mpn.empty()) query.mpn = var_part->mpn;
            if (const auto pv = parse_passive_value(query.value, ref)) {
                query.nominal_resistance_ohm = pv->resistance_ohm;
                query.nominal_capacitance_f = pv->capacitance_f;
                query.nominal_inductance_h = pv->inductance_h;
                if (query.inferred_role == PartRole::Unknown) query.inferred_role = pv->role;
            }
        }

        const PartThermalElectricalRecord* rec = nullptr;
        if (options.part_cache != nullptr) {
            const PartThermalElectricalRecord* found = options.part_cache->peek(query);
            if (found != nullptr && !found->not_found) rec = found;
        }

        const PartRole role = (rec && rec->role != PartRole::Unknown) ? rec->role : query.inferred_role;
        std::optional<PassivePartKind> kind;
        if (role == PartRole::Capacitor) kind = PassivePartKind::Capacitor;
        else if (role == PartRole::Resistor) kind = PassivePartKind::Resistor;
        else if (role == PartRole::Inductor) kind = PassivePartKind::Inductor;
        if (!kind.has_value()) continue;

        PassivePartRatingEntry entry;
        entry.reference = ref;
        entry.value = query.value;
        entry.footprint_name = query.footprint_name;
        entry.mpn = query.mpn;
        entry.layer = fp.layer;
        entry.position_um = fp.position_um;
        entry.kind = *kind;
        entry.fitted = !is_dnp;

        // Collect unique non-empty pad nets from electrical copper pads in sorted order.
        std::set<std::string> net_set;
        int electrical_pad_count = 0;
        bool has_unconnected_pad = false;
        for (const auto& pad : fp.pads) {
            if (pad.pad_type == "np_thru_hole" || pad.pad_number.empty() ||
                (pad.has_layer_list && pad.copper_layers.empty())) {
                continue;
            }
            ++electrical_pad_count;
            if (pad.net_name.empty()) {
                has_unconnected_pad = true;
            } else {
                net_set.insert(pad.net_name);
            }
        }
        entry.nets.assign(net_set.begin(), net_set.end());

        if (*kind == PassivePartKind::Capacitor) {
            entry.margin_factor = options.margins.capacitor_voltage_margin;
            entry.margin_is_assumption = options.margins.capacitor_margin_is_default;
            entry.units = "V";
        } else if (*kind == PassivePartKind::Resistor) {
            entry.margin_factor = options.margins.resistor_power_margin;
            entry.margin_is_assumption = options.margins.resistor_margin_is_default;
            entry.units = "W";
        } else {
            entry.margin_factor = options.margins.inductor_current_margin;
            entry.margin_is_assumption = options.margins.inductor_margin_is_default;
            entry.units = "A";
        }
        entry.max_allowed_ratio = 1.0 / entry.margin_factor;

        ++report.total_passives;
        if (!entry.fitted) {
            ++report.not_fitted_count;
            entry.status = PassiveRatingStatus::NotFitted;
            entry.reasons.push_back("not_fitted");
            entry.message = "Part " + ref + " is not fitted in the selected assembly.";
            report.parts.push_back(std::move(entry));
            continue;
        }
        ++report.fitted_count;

        // Helper to resolve rail voltages across a part's nets and record explicit net-name notes.
        auto resolve_terminal_voltage_diff = [&](std::string& out_source_kind,
                                                 bool& out_used_net_name) -> std::optional<double> {
            out_used_net_name = false;
            if (electrical_pad_count < 2 || has_unconnected_pad || entry.nets.empty()) {
                return std::nullopt;
            }
            if (entry.nets.size() == 1) {
                out_source_kind = "same_net";
                add_unique(entry.notes,
                           "All pads of " + ref + " connect to net " + entry.nets.front() + " (0 V across part).");
                return 0.0;
            }
            double min_v = std::numeric_limits<double>::infinity();
            double max_v = -std::numeric_limits<double>::infinity();
            bool any_plan = false;
            bool any_analysis = false;
            for (const auto& n : entry.nets) {
                const auto vit = net_voltages.find(n);
                if (vit == net_voltages.end()) {
                    return std::nullopt;
                }
                const auto& rv = vit->second;
                min_v = std::min(min_v, rv.voltage_v);
                max_v = std::max(max_v, rv.voltage_v);
                if (rv.from_net_name) {
                    out_used_net_name = true;
                    add_unique(entry.notes,
                               "Voltage on net " + n + " (" + fmt_num(rv.voltage_v, 3) +
                                   " V) comes from the net name, not from a plan file or regulator circuit.");
                } else if (rv.source_kind == "plan_file") {
                    any_plan = true;
                } else {
                    any_analysis = true;
                }
            }
            if (out_used_net_name) out_source_kind = "net_name";
            else if (any_analysis && any_plan) out_source_kind = "plan_file+net_analysis";
            else if (any_analysis) out_source_kind = "net_analysis";
            else out_source_kind = "plan_file";
            return std::abs(max_v - min_v);
        };

        // -----------------------------------------------------------------
        // Capacitor: voltage ratio + optional DC bias capacitance
        // -----------------------------------------------------------------
        if (*kind == PassivePartKind::Capacitor) {
            if (rec && rec->nominal_capacitance_f.has_value() && *rec->nominal_capacitance_f.value > 0.0) {
                entry.nominal_capacitance_f = *rec->nominal_capacitance_f.value;
            } else if (query.nominal_capacitance_f.has_value() && *query.nominal_capacitance_f > 0.0) {
                entry.nominal_capacitance_f = *query.nominal_capacitance_f;
            }

            std::string v_src;
            bool used_net_name = false;
            if (const auto dv = resolve_terminal_voltage_diff(v_src, used_net_name)) {
                entry.working_value = *dv;
                entry.operating_source = v_src;
                entry.inferred_from_net_name = used_net_name;
            } else {
                add_unique(entry.reasons, "rail_voltage_unknown");
                if (!options.allow_net_name_voltages) {
                    add_unique(entry.notes, "Rail voltages from net names are disabled for this audit.");
                }
            }

            // DC bias capacitance evaluation (Item 342 / Item 343 input).
            if (rec && !rec->dc_bias_capacitance.empty() && entry.working_value.has_value()) {
                const auto& dcb = rec->dc_bias_capacitance;
                const std::string dcb_source = !dcb.source.empty()
                                                   ? dcb.source
                                                   : (!rec->provenance.datasheet_ref.empty()
                                                          ? rec->provenance.datasheet_ref
                                                          : rec->provenance.source_url);
                if (dcb.qualification != PartValueQualification::Unknown && !dcb_source.empty()) {
                    entry.dc_bias_qualification = part_value_qualification_name(dcb.qualification);
                    entry.dc_bias_conditions = dcb.conditions;
                    entry.dc_bias_source = dcb_source;
                    if (const auto ceff = rec->capacitance_at_dc_bias_f(*entry.working_value)) {
                        entry.effective_capacitance_f = *ceff;
                        if (entry.nominal_capacitance_f.has_value() && *entry.nominal_capacitance_f > 0.0) {
                            entry.dc_bias_retention_ratio = (*ceff) / (*entry.nominal_capacitance_f);
                        }
                        ++report.dc_bias_evaluated_count;
                    } else {
                        add_unique(entry.notes,
                                   "Working voltage (" + fmt_num(*entry.working_value, 3) +
                                       " V) is outside the measured DC bias curve range; no extrapolation was made.");
                    }
                } else {
                    add_unique(entry.notes,
                               "DC bias curve was ignored because its qualification or source citation is missing.");
                }
            }

            if (rec && rec->rated_voltage_v.has_value()) {
                if (rec->rated_voltage_v.is_usable_as_max_bound() && *rec->rated_voltage_v.value > 0.0) {
                    entry.rated_value = *rec->rated_voltage_v.value;
                    entry.rated_field = "rated_voltage_v";
                    entry.rated_qualification = part_value_qualification_name(rec->rated_voltage_v.qualification);
                    entry.rated_source = record_source_label(*rec, rec->rated_voltage_v);
                } else {
                    add_unique(entry.reasons, "rating_not_qualified");
                }
            } else {
                add_unique(entry.reasons, "rating_missing");
            }
        }
        // -----------------------------------------------------------------
        // Resistor: power ratio (from known current, footprint power, or known rails)
        // -----------------------------------------------------------------
        else if (*kind == PassivePartKind::Resistor) {
            if (rec && rec->nominal_resistance_ohm.has_value() && *rec->nominal_resistance_ohm.value >= 0.0) {
                entry.resistance_ohm = *rec->nominal_resistance_ohm.value;
            } else if (query.nominal_resistance_ohm.has_value() && *query.nominal_resistance_ohm >= 0.0) {
                entry.resistance_ohm = *query.nominal_resistance_ohm;
            }
            // For 0-ohm jumpers, use cached dc_resistance_ohm when present.
            if (entry.resistance_ohm.has_value() && *entry.resistance_ohm == 0.0 &&
                rec && rec->dc_resistance_ohm.has_value() && *rec->dc_resistance_ohm.value > 0.0) {
                entry.resistance_ohm = *rec->dc_resistance_ohm.value;
            }

            const auto pc_it = options.part_currents.find(ref);
            std::optional<double> explicit_nc;
            for (const auto& nc : options.net_currents) {
                if (!std::isfinite(nc.current_a) || nc.current_a < 0.0) continue;
                if (pad_ref_matches_part(nc.from_pin, ref) || pad_ref_matches_part(nc.to_pin, ref)) {
                    explicit_nc = explicit_nc ? std::max(*explicit_nc, nc.current_a) : nc.current_a;
                }
            }
            const FootprintPower fp_power = read_footprint_power(pcb, fp);
            const PartPowerEstimate* inf_pwr = infer_report.find_part_power(ref);

            auto apply_resistor_current = [&](double current_a, const std::string& source) {
                entry.working_current_a = current_a;
                entry.operating_source = source;
                if (current_a == 0.0) {
                    entry.working_value = 0.0;
                } else if (entry.resistance_ohm.has_value() && *entry.resistance_ohm > 0.0) {
                    entry.working_value = current_a * current_a * (*entry.resistance_ohm);
                } else {
                    add_unique(entry.reasons, "resistance_unknown");
                }
            };

            if (pc_it != options.part_currents.end()) {
                apply_resistor_current(pc_it->second.current_a,
                                       pc_it->second.source.empty() ? "user_supplied" : pc_it->second.source);
            } else if (explicit_nc.has_value()) {
                apply_resistor_current(*explicit_nc, "net_current");
            } else if (!fp_power.fields.empty()) {
                const double p_w = fp_power.fields.front().watts;
                entry.working_value = p_w;
                entry.operating_source = "footprint_power_dissipation";
                if (entry.resistance_ohm.has_value() && *entry.resistance_ohm > 0.0) {
                    entry.working_current_a = std::sqrt(p_w / (*entry.resistance_ohm));
                }
            } else if (inf_pwr != nullptr &&
                       inf_pwr->confidence != InferConfidenceKind::Unknown &&
                       inf_pwr->power_max_w.has_value() &&
                       std::isfinite(*inf_pwr->power_max_w)) {
                bool infer_used_net_name = false;
                bool blocked_net_name = false;
                for (const auto& n : entry.nets) {
                    const auto* est = infer_report.find_voltage(n);
                    if (est && est->source == InferVoltageSource::RailNameConvention &&
                        options.rail_voltages.count(n) == 0) {
                        if (!options.allow_net_name_voltages) {
                            blocked_net_name = true;
                        } else {
                            infer_used_net_name = true;
                            add_unique(entry.notes,
                                       "Voltage on net " + n + " (" + fmt_num(*est->voltage_v, 3) +
                                           " V) comes from the net name, not from a plan file or regulator circuit.");
                        }
                    }
                }
                if (blocked_net_name) {
                    add_unique(entry.reasons, "operating_current_unknown");
                    add_unique(entry.notes, "Rail voltages from net names are disabled for this audit.");
                } else {
                    entry.working_value = *inf_pwr->power_max_w;
                    entry.operating_source = infer_used_net_name ? "current_infer_net_name" : "current_infer";
                    entry.inferred_from_net_name = infer_used_net_name;
                    if (entry.resistance_ohm.has_value() && *entry.resistance_ohm > 0.0) {
                        entry.working_current_a = std::sqrt((*inf_pwr->power_max_w) / (*entry.resistance_ohm));
                    }
                }
            } else if (entry.resistance_ohm.has_value() && *entry.resistance_ohm > 0.0) {
                std::string v_src;
                bool used_net_name = false;
                if (const auto dv = resolve_terminal_voltage_diff(v_src, used_net_name)) {
                    const double i_a = (*dv) / (*entry.resistance_ohm);
                    entry.working_current_a = i_a;
                    entry.working_value = (*dv) * i_a;
                    entry.operating_source = used_net_name ? "net_name_ohms_law" : "rail_voltage_ohms_law";
                    entry.inferred_from_net_name = used_net_name;
                } else {
                    add_unique(entry.reasons, "operating_current_unknown");
                }
            } else {
                add_unique(entry.reasons, "operating_current_unknown");
            }

            if (rec && rec->max_power_w.has_value()) {
                if (rec->max_power_w.is_usable_as_max_bound() && *rec->max_power_w.value > 0.0) {
                    entry.rated_value = *rec->max_power_w.value;
                    entry.rated_field = "max_power_w";
                    entry.rated_qualification = part_value_qualification_name(rec->max_power_w.qualification);
                    entry.rated_source = record_source_label(*rec, rec->max_power_w);
                } else {
                    add_unique(entry.reasons, "rating_not_qualified");
                }
            } else {
                add_unique(entry.reasons, "rating_missing");
            }
        }
        // -----------------------------------------------------------------
        // Inductor: current ratio (against tightest qualified current limit)
        // -----------------------------------------------------------------
        else {
            const auto pc_it = options.part_currents.find(ref);
            if (pc_it != options.part_currents.end()) {
                entry.working_current_a = pc_it->second.current_a;
                entry.working_value = pc_it->second.current_a;
                entry.operating_source = pc_it->second.source.empty() ? "user_supplied" : pc_it->second.source;
            } else {
                std::optional<double> explicit_nc;
                for (const auto& nc : options.net_currents) {
                    if (!std::isfinite(nc.current_a) || nc.current_a < 0.0) continue;
                    if (pad_ref_matches_part(nc.from_pin, ref) || pad_ref_matches_part(nc.to_pin, ref)) {
                        explicit_nc = explicit_nc ? std::max(*explicit_nc, nc.current_a) : nc.current_a;
                    }
                }
                if (explicit_nc.has_value()) {
                    entry.working_current_a = *explicit_nc;
                    entry.working_value = *explicit_nc;
                    entry.operating_source = "net_current";
                } else {
                    std::optional<double> inferred_i;
                    for (const auto& pb : infer_report.pad_bounds) {
                        if (pb.part_ref != ref) continue;
                        if (pb.confidence == InferConfidenceKind::Unknown || !pb.max_a.has_value()) continue;
                        if (!std::isfinite(*pb.max_a) || *pb.max_a < 0.0) continue;
                        inferred_i = inferred_i ? std::max(*inferred_i, *pb.max_a) : *pb.max_a;
                    }
                    if (inferred_i.has_value()) {
                        entry.working_current_a = *inferred_i;
                        entry.working_value = *inferred_i;
                        entry.operating_source = "current_infer";
                    } else {
                        add_unique(entry.reasons, "operating_current_unknown");
                    }
                }
            }

            if (rec != nullptr) {
                struct Cand {
                    const char* name;
                    const PartQualifiedValue* qv;
                    bool qualified;
                };
                const Cand cands[3] = {
                    {"max_current_a", &rec->max_current_a,
                     rec->max_current_a.is_usable_as_max_bound() && *rec->max_current_a.value > 0.0},
                    {"rms_current_a", &rec->rms_current_a, is_inductor_limit_qualified(rec->rms_current_a)},
                    {"saturation_current_a", &rec->saturation_current_a,
                     is_inductor_limit_qualified(rec->saturation_current_a)},
                };
                bool any_present = false;
                for (const auto& c : cands) {
                    if (c.qv->has_value()) any_present = true;
                    if (!c.qualified) continue;
                    const double val = *c.qv->value;
                    if (!entry.rated_value.has_value() || val < *entry.rated_value) {
                        entry.rated_value = val;
                        entry.rated_field = c.name;
                        entry.rated_qualification = part_value_qualification_name(c.qv->qualification);
                        entry.rated_source = record_source_label(*rec, *c.qv);
                    }
                }
                if (!entry.rated_value.has_value()) {
                    add_unique(entry.reasons, any_present ? "rating_not_qualified" : "rating_missing");
                }
            } else {
                add_unique(entry.reasons, "rating_missing");
            }
        }

        if (entry.inferred_from_net_name) ++report.net_name_voltage_count;

        // -----------------------------------------------------------------
        // Classify pass / margin failure / exceeded / unknown
        // -----------------------------------------------------------------
        if (entry.working_value.has_value() && entry.rated_value.has_value() && *entry.rated_value > 0.0) {
            const double r = (*entry.working_value) / (*entry.rated_value);
            entry.ratio = r;
            if (r > 1.0 + kBoundaryEps) {
                entry.status = PassiveRatingStatus::RatingExceeded;
                ++report.rating_exceeded_count;
                if (*kind == PassivePartKind::Capacitor)
                    entry.finding_code = PassiveRatingFindingCode::VoltageExceeded;
                else if (*kind == PassivePartKind::Resistor)
                    entry.finding_code = PassiveRatingFindingCode::PowerExceeded;
                else
                    entry.finding_code = PassiveRatingFindingCode::CurrentExceeded;
                entry.message = "Part " + ref + " (" + passive_part_type_str(*kind) + ") exceeds its rated limit: " +
                                fmt_num(*entry.working_value, 4) + " " + entry.units + " against " +
                                fmt_num(*entry.rated_value, 4) + " " + entry.units + " (ratio " +
                                fmt_num(r, 3) + ", limit " + fmt_num(entry.max_allowed_ratio, 3) + ").";
            } else if (r > entry.max_allowed_ratio + kBoundaryEps) {
                entry.status = PassiveRatingStatus::MarginFailed;
                ++report.margin_failed_count;
                if (*kind == PassivePartKind::Capacitor)
                    entry.finding_code = PassiveRatingFindingCode::VoltageMargin;
                else if (*kind == PassivePartKind::Resistor)
                    entry.finding_code = PassiveRatingFindingCode::PowerMargin;
                else
                    entry.finding_code = PassiveRatingFindingCode::CurrentMargin;
                entry.message = "Part " + ref + " (" + passive_part_type_str(*kind) + ") is above the stated margin: " +
                                fmt_num(*entry.working_value, 4) + " " + entry.units + " against " +
                                fmt_num(*entry.rated_value, 4) + " " + entry.units + " (ratio " +
                                fmt_num(r, 3) + ", limit " + fmt_num(entry.max_allowed_ratio, 3) +
                                (entry.margin_is_assumption ? ", default margin assumption " : ", margin ") +
                                fmt_num(entry.margin_factor, 2) + ").";
            } else {
                entry.status = PassiveRatingStatus::Pass;
                ++report.passed_count;
                entry.message = "Part " + ref + " (" + passive_part_type_str(*kind) + ") is within the margin: " +
                                fmt_num(*entry.working_value, 4) + " " + entry.units + " against " +
                                fmt_num(*entry.rated_value, 4) + " " + entry.units + " (ratio " +
                                fmt_num(r, 3) + ", limit " + fmt_num(entry.max_allowed_ratio, 3) + ").";
            }
        } else {
            entry.status = PassiveRatingStatus::Unknown;
            entry.finding_code = PassiveRatingFindingCode::Unknown;
            ++report.unknown_count;
            std::string reason_text;
            for (std::size_t i = 0; i < entry.reasons.size(); ++i) {
                if (i) reason_text += ", ";
                reason_text += entry.reasons[i];
            }
            entry.message = "Part " + ref + " (" + passive_part_type_str(*kind) + ") has status unknown (" +
                            reason_text + ").";
        }

        report.parts.push_back(std::move(entry));
    }

    return report;
}

std::string format_passive_ratings_json(const PassiveRatingReport& report) {
    std::ostringstream o;
    o.imbue(std::locale::classic());
    o << "{\n"
      << "    \"assumptions\": " << json_escape(report.assumptions) << ",\n"
      << "    \"margins\": {"
      << "\"capacitor_voltage_margin\": " << fmt_num(report.margins.capacitor_voltage_margin, 4)
      << ", \"capacitor_margin_is_default\": " << (report.margins.capacitor_margin_is_default ? "true" : "false")
      << ", \"resistor_power_margin\": " << fmt_num(report.margins.resistor_power_margin, 4)
      << ", \"resistor_margin_is_default\": " << (report.margins.resistor_margin_is_default ? "true" : "false")
      << ", \"inductor_current_margin\": " << fmt_num(report.margins.inductor_current_margin, 4)
      << ", \"inductor_margin_is_default\": " << (report.margins.inductor_margin_is_default ? "true" : "false")
      << "},\n"
      << "    \"total_passives\": " << report.total_passives << ",\n"
      << "    \"fitted_count\": " << report.fitted_count << ",\n"
      << "    \"not_fitted_count\": " << report.not_fitted_count << ",\n"
      << "    \"passed_count\": " << report.passed_count << ",\n"
      << "    \"margin_failed_count\": " << report.margin_failed_count << ",\n"
      << "    \"rating_exceeded_count\": " << report.rating_exceeded_count << ",\n"
      << "    \"unknown_count\": " << report.unknown_count << ",\n"
      << "    \"net_name_voltage_count\": " << report.net_name_voltage_count << ",\n"
      << "    \"dc_bias_evaluated_count\": " << report.dc_bias_evaluated_count << ",\n"
      << "    \"parts\": [";

    for (std::size_t i = 0; i < report.parts.size(); ++i) {
        const auto& p = report.parts[i];
        if (i) o << ",";
        o << "\n      {"
          << "\"reference\": " << json_escape(p.reference)
          << ", \"value\": " << json_escape(p.value)
          << ", \"footprint\": " << json_escape(p.footprint_name)
          << ", \"mpn\": " << json_opt_str(p.mpn)
          << ", \"layer\": " << json_escape(p.layer)
          << ", \"kind\": " << json_escape(passive_part_type_str(p.kind))
          << ", \"fitted\": " << (p.fitted ? "true" : "false")
          << ", \"status\": " << json_escape(passive_rating_status_str(p.status))
          << ", \"code\": " << (p.finding_code ? json_escape(passive_rating_code_name(*p.finding_code)) : "null")
          << ", \"nets\": [";
        for (std::size_t k = 0; k < p.nets.size(); ++k) {
            if (k) o << ", ";
            o << json_escape(p.nets[k]);
        }
        o << "]"
          << ", \"working_value\": " << json_opt_num(p.working_value)
          << ", \"rated_value\": " << json_opt_num(p.rated_value)
          << ", \"ratio\": " << json_opt_num(p.ratio)
          << ", \"margin_factor\": " << fmt_num(p.margin_factor, 4)
          << ", \"max_allowed_ratio\": " << fmt_num(p.max_allowed_ratio, 6)
          << ", \"margin_is_assumption\": " << (p.margin_is_assumption ? "true" : "false")
          << ", \"units\": " << json_escape(p.units)
          << ", \"rated_field\": " << json_opt_str(p.rated_field)
          << ", \"rated_qualification\": " << json_opt_str(p.rated_qualification)
          << ", \"rated_source\": " << json_opt_str(p.rated_source)
          << ", \"operating_source\": " << json_opt_str(p.operating_source)
          << ", \"inferred_from_net_name\": " << (p.inferred_from_net_name ? "true" : "false")
          << ", \"working_current_a\": " << json_opt_num(p.working_current_a)
          << ", \"resistance_ohm\": " << json_opt_num(p.resistance_ohm)
          << ", \"nominal_capacitance_f\": " << json_opt_num(p.nominal_capacitance_f, 12)
          << ", \"effective_capacitance_f\": " << json_opt_num(p.effective_capacitance_f, 12)
          << ", \"dc_bias_retention_ratio\": " << json_opt_num(p.dc_bias_retention_ratio)
          << ", \"dc_bias_qualification\": " << json_opt_str(p.dc_bias_qualification)
          << ", \"dc_bias_source\": " << json_opt_str(p.dc_bias_source)
          << ", \"dc_bias_conditions\": " << json_opt_str(p.dc_bias_conditions)
          << ", \"reasons\": [";
        for (std::size_t k = 0; k < p.reasons.size(); ++k) {
            if (k) o << ", ";
            o << json_escape(p.reasons[k]);
        }
        o << "], \"notes\": [";
        for (std::size_t k = 0; k < p.notes.size(); ++k) {
            if (k) o << ", ";
            o << json_escape(p.notes[k]);
        }
        o << "], \"message\": " << json_escape(p.message) << "}";
    }
    if (!report.parts.empty()) o << "\n    ";
    o << "]\n  }";
    return o.str();
}

std::string render_passive_ratings_html(const PassiveRatingReport& report) {
    std::ostringstream o;
    o.imbue(std::locale::classic());
    o << "<h2>Passive part ratings</h2>\n<div class=\"panel\">\n"
      << "<p class=\"meta\">" << html_escape(report.assumptions) << "</p>\n"
      << "<p>Total: " << report.total_passives
      << " | Fitted: " << report.fitted_count
      << " | Not fitted: " << report.not_fitted_count
      << " | Pass: " << report.passed_count
      << " | Margin fail: " << report.margin_failed_count
      << " | Exceeded: " << report.rating_exceeded_count
      << " | Unknown: " << report.unknown_count
      << " | Net-name voltage: " << report.net_name_voltage_count
      << " | DC bias evaluated: " << report.dc_bias_evaluated_count << "</p>\n"
      << "<p class=\"meta\">Margins: capacitor " << fmt_num(report.margins.capacitor_voltage_margin, 2)
      << (report.margins.capacitor_margin_is_default ? " (assumed)" : "")
      << ", resistor " << fmt_num(report.margins.resistor_power_margin, 2)
      << (report.margins.resistor_margin_is_default ? " (assumed)" : "")
      << ", inductor " << fmt_num(report.margins.inductor_current_margin, 2)
      << (report.margins.inductor_margin_is_default ? " (assumed)" : "") << ".</p>\n";

    if (report.parts.empty()) {
        o << "<p class=\"empty\">No passive parts were found on the board.</p>\n</div>\n";
        return o.str();
    }

    o << "<table><thead><tr><th>Part</th><th>Kind</th><th>Value</th><th>Nets</th>"
      << "<th>Working</th><th>Rated</th><th>Ratio</th><th>Limit</th>"
      << "<th>DC bias C</th><th>Status</th><th>Source &amp; notes</th></tr></thead><tbody>\n";

    for (const auto& p : report.parts) {
        std::string nets_str;
        for (std::size_t k = 0; k < p.nets.size(); ++k) {
            if (k) nets_str += ", ";
            nets_str += p.nets[k];
        }
        const std::string working_str = p.working_value ? (fmt_num(*p.working_value, 4) + " " + p.units) : "-";
        const std::string rated_str = p.rated_value ? (fmt_num(*p.rated_value, 4) + " " + p.units) : "-";
        const std::string ratio_str = p.ratio ? fmt_num(*p.ratio, 3) : "-";
        const std::string limit_str = p.fitted ? fmt_num(p.max_allowed_ratio, 3) : "-";
        std::string dcb_str = "-";
        if (p.effective_capacitance_f) {
            dcb_str = fmt_cap(*p.effective_capacitance_f);
            if (p.dc_bias_retention_ratio) {
                dcb_str += " (" + fmt_num(*p.dc_bias_retention_ratio * 100.0, 1) + "%)";
            }
        }
        std::string detail = p.message;
        if (!p.rated_source.empty()) detail += " Rated source: " + p.rated_source + ".";
        for (const auto& note : p.notes) detail += " Note: " + note;

        o << "<tr><td><code>" << html_escape(p.reference) << "</code></td>"
          << "<td>" << html_escape(passive_part_type_str(p.kind)) << "</td>"
          << "<td>" << html_escape(p.value) << "</td>"
          << "<td>" << html_escape(nets_str.empty() ? "-" : nets_str) << "</td>"
          << "<td class=\"num\">" << html_escape(working_str) << "</td>"
          << "<td class=\"num\">" << html_escape(rated_str) << "</td>"
          << "<td class=\"num\">" << html_escape(ratio_str) << "</td>"
          << "<td class=\"num\">" << html_escape(limit_str) << "</td>"
          << "<td class=\"num\">" << html_escape(dcb_str) << "</td>"
          << "<td>" << html_escape(passive_rating_status_str(p.status)) << "</td>"
          << "<td>" << html_escape(detail) << "</td></tr>\n";
    }
    o << "</tbody></table>\n</div>\n";
    return o.str();
}

}  // namespace kr
