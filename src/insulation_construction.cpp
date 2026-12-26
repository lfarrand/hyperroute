// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#include "kr/insulation_construction.hpp"

#include <algorithm>
#include <initializer_list>
#include <locale>
#include <sstream>
#include <stdexcept>

#include "kr/insulation.hpp"
#include "kr/net_bounds.hpp"
#include "strict_json.hpp"

namespace kr {
namespace {

using Kind = detail::JsonValue::Kind;

[[noreturn]] void reject_construction(const std::string& message) {
    throw std::invalid_argument(message);
}

std::string json_quote(std::string_view text) {
    static constexpr char kHex[] = "0123456789abcdef";
    std::string out = "\"";
    for (const char c : text) {
        const auto u = static_cast<unsigned char>(c);
        if (c == '"' || c == '\\') {
            out += '\\';
            out += c;
        } else if (u < 0x20) {
            out += "\\u00";
            out += kHex[u >> 4];
            out += kHex[u & 15];
        } else {
            out += c;
        }
    }
    return out + '"';
}

bool is_coated_surface(std::string_view surface) {
    return surface == "coated" || surface == "potted" || surface == "moulded";
}

std::vector<std::string> qualification_issues(const InsulationConstruction& c) {
    std::vector<std::string> issues;
    if (c.empty()) {
        issues.push_back("No construction record is present.");
        return issues;
    }
    if (!c.outer_surface) {
        issues.push_back("The construction record does not specify outer_surface.");
    } else if (*c.outer_surface == "solder_mask") {
        issues.push_back("Ordinary solder mask on the outer surface is not a qualified coating.");
    } else if (*c.outer_surface == "uncoated") {
        issues.push_back("An uncoated outer surface cannot use a reduced distance.");
    } else if (!is_coated_surface(*c.outer_surface)) {
        issues.push_back("The outer surface is not a qualified coating construction.");
    }

    if (!c.inner_layer) {
        issues.push_back("The construction record does not specify inner_layer.");
    }

    if (!c.coating_type) {
        issues.push_back("The construction record does not specify coating_type.");
    } else if (*c.coating_type == "ordinary_solder_mask") {
        issues.push_back("Ordinary solder mask is not a qualified coating.");
    } else if (*c.coating_type == "none") {
        issues.push_back("The construction record specifies no coating.");
    } else if (*c.coating_type == "unqualified_coating") {
        issues.push_back("An unqualified coating cannot use a reduced distance.");
    } else if (!is_qualified_coating_type(*c.coating_type)) {
        issues.push_back("The coating type is not qualified for a reduced distance.");
    }

    if (!c.qualifying_document || c.qualifying_document->empty()) {
        issues.push_back("The construction record does not specify qualifying_document.");
    }
    return issues;
}

}  // namespace

std::vector<InsulationConstructionField> construction_fields(const InsulationConstruction& construction) {
    return {{"outer_surface", construction.outer_surface},
            {"inner_layer", construction.inner_layer},
            {"coating_type", construction.coating_type},
            {"qualifying_document", construction.qualifying_document}};
}

bool is_qualified_coating_type(std::string_view coating_type) {
    return coating_type == "qualified_type1" || coating_type == "qualified_type2" ||
           coating_type == "qualified_coating";
}

bool is_qualified_construction(const InsulationConstruction& construction) {
    return qualification_issues(construction).empty();
}

CoatingCreditDecision evaluate_coating_credit(const InsulationConstruction& construction,
                                              bool requested_clearance,
                                              bool requested_creepage) {
    CoatingCreditDecision decision;
    decision.requested = requested_clearance || requested_creepage;
    auto issues = qualification_issues(construction);
    decision.qualified = issues.empty();
    if (!decision.requested) return decision;
    if (decision.qualified) {
        decision.applied_clearance = requested_clearance;
        decision.applied_creepage = requested_creepage;
        decision.qualifying_document = construction.qualifying_document;
        return decision;
    }
    decision.refused = true;
    decision.refusal_reasons.push_back(
        "The audit refuses credit for a reduced distance and uses the unreduced value.");
    for (auto& issue : issues) decision.refusal_reasons.push_back(std::move(issue));
    return decision;
}

namespace detail {

InsulationConstruction read_insulation_construction(const JsonValue& value, const std::string& where) {
    InsulationConstruction out;
    if (value.kind == Kind::Null) return out;
    if (value.kind != Kind::Object) reject_construction("Specify a JSON object for " + where + ".");

    auto read_opt = [&](std::optional<std::string>& dst, const JsonValue& v, const std::string& field_where,
                        std::initializer_list<std::string_view> permitted) {
        if (v.kind == Kind::Null) return;
        if (v.kind != Kind::String || !valid_name(v.str_val))
            reject_construction("Specify non-empty text for " + field_where + ".");
        if (permitted.size() > 0 && std::find(permitted.begin(), permitted.end(), v.str_val) == permitted.end())
            reject_construction("Unknown value '" + v.str_val + "' for " + field_where + ".");
        dst = v.str_val;
    };

    for (const auto& [key, field] : value.obj_val) {
        const std::string field_where = where + " / " + key;
        if (key == "outer_surface") {
            read_opt(out.outer_surface, field, field_where,
                     {"uncoated", "solder_mask", "coated", "potted", "moulded"});
        } else if (key == "inner_layer") {
            read_opt(out.inner_layer, field, field_where, {"none", "laminate", "cemented", "potted"});
        } else if (key == "coating_type") {
            read_opt(out.coating_type, field, field_where,
                     {"none", "ordinary_solder_mask", "unqualified_coating", "qualified_type1", "qualified_type2",
                      "qualified_coating"});
        } else if (key == "qualifying_document") {
            read_opt(out.qualifying_document, field, field_where, {});
        } else {
            reject_construction("Unknown key " + field_where + ".");
        }
    }

    if (out.outer_surface && *out.outer_surface == "uncoated" && out.coating_type && *out.coating_type != "none") {
        reject_construction("An uncoated outer surface cannot specify coating_type '" + *out.coating_type + "' in " +
                            where + ".");
    }
    if (out.outer_surface && *out.outer_surface == "solder_mask" && out.coating_type &&
        is_qualified_coating_type(*out.coating_type)) {
        reject_construction("Ordinary solder mask cannot use qualified coating_type '" + *out.coating_type + "' in " +
                            where + ".");
    }
    if (out.coating_type && *out.coating_type == "ordinary_solder_mask" && out.outer_surface &&
        *out.outer_surface != "solder_mask") {
        reject_construction("Coating type 'ordinary_solder_mask' does not match outer_surface '" + *out.outer_surface +
                            "' in " + where + ".");
    }
    if (out.qualifying_document) {
        if (out.outer_surface && (*out.outer_surface == "uncoated" || *out.outer_surface == "solder_mask")) {
            reject_construction("A qualifying document is not valid for outer_surface '" + *out.outer_surface +
                                "' in " + where + ".");
        }
        if (out.coating_type && !is_qualified_coating_type(*out.coating_type)) {
            reject_construction("A qualifying document is not valid for coating_type '" + *out.coating_type + "' in " +
                                where + ".");
        }
    }
    return out;
}

}  // namespace detail

InsulationConstruction parse_insulation_construction_json(std::string_view text) {
    detail::JsonValue root;
    std::string error;
    if (!detail::StrictJsonParser(text).parse(root, error)) reject_construction(error);
    return detail::read_insulation_construction(root, "construction");
}

std::string format_insulation_construction_json(const InsulationConstruction& construction) {
    if (construction.empty()) return "null";
    std::ostringstream o;
    o.imbue(std::locale::classic());
    o << "{";
    bool first = true;
    for (const auto& field : construction_fields(construction)) {
        o << (first ? "" : ",") << json_quote(field.name) << ":"
          << (field.value ? json_quote(*field.value) : "null");
        first = false;
    }
    o << ",\"qualified\":" << (is_qualified_construction(construction) ? "true" : "false") << "}";
    return o.str();
}

std::string format_insulation_layer_distances_json(const std::vector<InsulationLayerDistance>& distances) {
    std::ostringstream o;
    o.imbue(std::locale::classic());
    o << "[";
    for (std::size_t i = 0; i < distances.size(); ++i) {
        const auto& d = distances[i];
        o << (i ? "," : "") << "{\"between\":[";
        for (std::size_t k = 0; k < d.between.size(); ++k) o << (k ? "," : "") << json_quote(d.between[k]);
        o << "],\"distance_mm\":" << net_bound_number(d.distance_mm) << ",\"layer\":" << json_quote(d.layer) << "}";
    }
    o << "]";
    return o.str();
}

std::string InsulationEnvelope::description() const {
    const auto& h = hardware;
    return h.name + " (" + h.reference + (h.hole ? " hole " + std::to_string(h.hole) : " body") + ") on " +
           h.layer + ", " + h.outline + " " + net_bound_number(h.size_mm.x) + " x " + net_bound_number(h.size_mm.y) +
           " mm at (" + net_bound_number(center_um.x / 1000) + ", " + net_bound_number(center_um.y / 1000) +
           ") mm, " + net_bound_number(rotation_deg) + " deg, position tolerance " +
           net_bound_number(h.position_tolerance_mm) + " mm, potential " + (h.potential.empty() ? "unknown" : h.potential);
}

std::string format_insulation_text(const InsulationReport& report) {
    std::ostringstream o;
    o.imbue(std::locale::classic());
    o << "Insulation audit: passed=" << report.count(InsulationResult::Pass)
      << ", failed=" << report.count(InsulationResult::Fail)
      << ", unknown=" << report.count(InsulationResult::Unknown) << "\n";
    if (!report.construction.empty()) {
        o << "Board construction: outer_surface=" << report.construction.outer_surface.value_or("not supplied")
          << ", inner_layer=" << report.construction.inner_layer.value_or("not supplied")
          << ", coating_type=" << report.construction.coating_type.value_or("not supplied")
          << ", qualifying_document=" << report.construction.qualifying_document.value_or("none")
          << ", qualified=" << (is_qualified_construction(report.construction) ? "yes" : "no") << "\n";
    }
    for (const auto& envelope : report.envelopes) o << envelope.description() << "\n";
    for (const auto& reason : report.hardware_unknown) o << "Hardware unknown. " << reason << "\n";
    for (const auto& pair : report.pairs) {
        o << "Pair " << pair.a << " / " << pair.b << ": " << insulation_result_name(pair.result) << "\n";
        o << "  Outer surface distance: ";
        if (pair.air_distance_mm) {
            o << net_bound_number(pair.air_distance_mm) << " mm";
            if (pair.air_between.size() == 2) o << " (" << pair.air_between[0] << " to " << pair.air_between[1] << ")";
        } else {
            o << "none on same outer face";
        }
        o << "\n";
        o << "  Inner layer distance: ";
        if (pair.inner_layer_distance_mm) {
            o << net_bound_number(pair.inner_layer_distance_mm) << " mm on " << pair.inner_layer_name;
            if (pair.inner_layer_between.size() == 2)
                o << " (" << pair.inner_layer_between[0] << " to " << pair.inner_layer_between[1] << ")";
        } else {
            o << "none on same inner layer";
        }
        o << "\n";
        if (!pair.construction.empty()) {
            o << "  Construction: outer_surface=" << pair.construction.outer_surface.value_or("not supplied")
              << ", inner_layer=" << pair.construction.inner_layer.value_or("not supplied")
              << ", coating_type=" << pair.construction.coating_type.value_or("not supplied")
              << ", qualifying_document=" << pair.construction.qualifying_document.value_or("none")
              << ", qualified=" << (is_qualified_construction(pair.construction) ? "yes" : "no") << "\n";
        }
        for (const auto& check : pair.checks) {
            o << "  Check " << check.requirement << ": " << insulation_result_name(check.result);
            if (check.required_mm) {
                o << ", required=" << net_bound_number(check.required_mm) << " mm";
                if (check.reduced_applied) {
                    o << " (reduced from " << net_bound_number(check.base_required_mm)
                      << " mm, qualifying_document=" << check.qualifying_document.value_or("") << ")";
                }
            }
            if (check.finding) o << ", code=" << insulation_finding_kind_name(*check.finding);
            for (const auto& reason : check.reasons) o << " | " << reason;
            o << "\n";
        }
    }
    return o.str();
}

}  // namespace kr
