// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#include "kr/copperhead_parity.hpp"

#include <algorithm>
#include <cctype>
#include <cmath>
#include <iomanip>
#include <limits>
#include <map>
#include <numeric>
#include <queue>
#include <regex>
#include <set>
#include <sstream>
#include <utility>

#include "kr/board_input.hpp"

namespace kr {

namespace {

std::string to_lower_ascii(std::string_view sv) {
    std::string out;
    out.reserve(sv.size());
    for (unsigned char c : sv) {
        out.push_back(static_cast<char>(std::tolower(c)));
    }
    return out;
}

std::string to_upper_ascii(std::string_view sv) {
    std::string out;
    out.reserve(sv.size());
    for (unsigned char c : sv) {
        out.push_back(static_cast<char>(std::toupper(c)));
    }
    return out;
}

std::string trim_ascii(std::string_view sv) {
    std::size_t a = 0;
    while (a < sv.size() && std::isspace(static_cast<unsigned char>(sv[a]))) ++a;
    std::size_t b = sv.size();
    while (b > a && std::isspace(static_cast<unsigned char>(sv[b - 1]))) --b;
    return std::string(sv.substr(a, b - a));
}

double polygon_area_abs(const std::vector<Vec2>& poly) {
    if (poly.size() < 3) return 0.0;
    double acc = 0.0;
    for (std::size_t i = 0; i < poly.size(); ++i) {
        const Vec2& p0 = poly[i];
        const Vec2& p1 = poly[(i + 1) % poly.size()];
        acc += p0.x * p1.y - p1.x * p0.y;
    }
    return 0.5 * std::abs(acc);
}

std::string format_fixed(double v, int digits = 3) {
    std::ostringstream oss;
    oss.imbue(std::locale::classic());
    oss << std::fixed << std::setprecision(digits) << v;
    return oss.str();
}

int extract_page_citation(std::string_view text) {
    const std::string s(text);
    static const std::regex kPageRe(
        R"((?:\bpage|\bpp?\.?)\s*([0-9]+))",
        std::regex::ECMAScript | std::regex::icase);
    std::smatch m;
    if (std::regex_search(s, m, kPageRe)) {
        try {
            const int pg = std::stoi(m[1].str());
            if (pg > 0) return pg;
        } catch (...) {
            return 0;
        }
    }
    return 0;
}

std::optional<double> extract_distance_mm(std::string_view text) {
    const std::string s(text);
    static const std::regex kDistRe(
        R"(([0-9]+(?:\.[0-9]+)?)\s*(mm|mil|mils|um|cm)\b)",
        std::regex::ECMAScript | std::regex::icase);
    std::smatch m;
    if (!std::regex_search(s, m, kDistRe)) return std::nullopt;
    try {
        const double val = std::stod(m[1].str());
        if (!std::isfinite(val) || val < 0.0) return std::nullopt;
        const std::string unit = to_lower_ascii(m[2].str());
        if (unit == "mm") return val;
        if (unit == "cm") return val * 10.0;
        if (unit == "um") return val * 0.001;
        if (unit == "mil" || unit == "mils") return val * 0.0254;
    } catch (...) {
        return std::nullopt;
    }
    return std::nullopt;
}

bool has_word_ascii(std::string_view text, std::string_view word) {
    std::size_t pos = 0;
    while ((pos = text.find(word, pos)) != std::string_view::npos) {
        const bool left_ok = (pos == 0) || !std::isalnum(static_cast<unsigned char>(text[pos - 1]));
        const std::size_t end = pos + word.size();
        const bool right_ok = (end >= text.size()) || !std::isalnum(static_cast<unsigned char>(text[end]));
        if (left_ok && right_ok) return true;
        pos += 1;
    }
    return false;
}

std::string detect_board_edge_token(std::string_view lower_text) {
    if (has_word_ascii(lower_text, "north") ||
        lower_text.find("top edge") != std::string_view::npos) {
        return "north";
    }
    if (has_word_ascii(lower_text, "south") ||
        lower_text.find("bottom edge") != std::string_view::npos) {
        return "south";
    }
    if (has_word_ascii(lower_text, "east") ||
        lower_text.find("right edge") != std::string_view::npos) {
        return "east";
    }
    if (has_word_ascii(lower_text, "west") ||
        lower_text.find("left edge") != std::string_view::npos) {
        return "west";
    }
    if (lower_text.find("board edge") != std::string_view::npos ||
        lower_text.find("pcb edge") != std::string_view::npos ||
        lower_text.find("edge of board") != std::string_view::npos) {
        return "any";
    }
    return {};
}

bool is_ground_net_name(std::string_view net_name) {
    const std::string u = to_upper_ascii(net_name);
    if (u.empty()) return false;
    return u == "GND" || u == "AGND" || u == "DGND" || u == "PGND" ||
           u == "GNDA" || u == "GNDD" || u == "VSS" || u == "AVSS" ||
           u == "DVSS" || u.find("GND") != std::string::npos;
}

bool is_power_rail_name(std::string_view net_name) {
    if (is_ground_net_name(net_name)) return true;
    const std::string u = to_upper_ascii(net_name);
    if (u.empty()) return false;
    if (u.rfind("VCC", 0) == 0 || u.rfind("VDD", 0) == 0 || u.rfind("VBUS", 0) == 0 ||
        u.rfind("VBAT", 0) == 0 || u.rfind("VIN", 0) == 0 || u.rfind("VOUT", 0) == 0 ||
        u.rfind("VSYS", 0) == 0 || u.rfind("+3V", 0) == 0 || u.rfind("+5V", 0) == 0 ||
        u.rfind("+12V", 0) == 0 || u.rfind("+24V", 0) == 0 || u.rfind("3V3", 0) == 0 ||
        u.rfind("5V", 0) == 0 || u.rfind("12V", 0) == 0) {
        return true;
    }
    return false;
}

bool is_connector_footprint(const KiCadFootprint& fp) {
    const std::string ref_u = to_upper_ascii(fp.reference);
    auto prefix_digit = [&](std::string_view pfx) -> bool {
        if (ref_u.size() <= pfx.size()) return false;
        if (ref_u.compare(0, pfx.size(), pfx) != 0) return false;
        return std::isdigit(static_cast<unsigned char>(ref_u[pfx.size()])) != 0;
    };
    if (prefix_digit("J") || prefix_digit("P") || prefix_digit("CON") ||
        prefix_digit("CN") || prefix_digit("USB") || prefix_digit("HDR") ||
        prefix_digit("TB")) {
        return true;
    }
    const std::string lib_l = to_lower_ascii(fp.library_id);
    if (lib_l.find("connector") != std::string::npos ||
        lib_l.find("pinheader") != std::string::npos ||
        lib_l.find("pinsocket") != std::string::npos ||
        lib_l.find("terminalblock") != std::string::npos ||
        lib_l.find("usb") != std::string::npos) {
        return true;
    }
    return false;
}

std::string infer_part_domain_tag(const InferPart& part) {
    const std::string ref_u = to_upper_ascii(part.refdes);
    const std::string val_l = to_lower_ascii(part.value);
    const std::string fp_l = to_lower_ascii(part.footprint_lib_id);
    if (part.power_diss_w.value_or(0.0) >= 0.5 || part.max_current_a.value_or(0.0) >= 1.5 ||
        val_l.find("buck") != std::string::npos || val_l.find("boost") != std::string::npos ||
        val_l.find("ldo") != std::string::npos || val_l.find("reg") != std::string::npos ||
        val_l.find("pmic") != std::string::npos || val_l.find("lm2596") != std::string::npos ||
        val_l.find("tps54") != std::string::npos || val_l.find("ams1117") != std::string::npos ||
        (!ref_u.empty() && ref_u[0] == 'L' && ref_u.size() > 1 && std::isdigit(static_cast<unsigned char>(ref_u[1])))) {
        return "power";
    }
    if (val_l.find("opamp") != std::string::npos || val_l.find("adc") != std::string::npos ||
        val_l.find("dac") != std::string::npos || val_l.find("rf") != std::string::npos ||
        val_l.find("ant") != std::string::npos || val_l.find("balun") != std::string::npos ||
        val_l.find("ina") != std::string::npos || val_l.find("amp") != std::string::npos ||
        fp_l.find("rf") != std::string::npos || fp_l.find("sma") != std::string::npos) {
        return "analog_rf";
    }
    if (!ref_u.empty() && (ref_u[0] == 'H' || ref_u.rfind("MH", 0) == 0 || ref_u.rfind("FID", 0) == 0)) {
        return "other";
    }
    return "digital";
}

RegionKind region_kind_from_domain_tag(std::string_view tag) {
    if (tag == "power") return RegionKind::Power;
    if (tag == "analog_rf" || tag == "analog" || tag == "rf") return RegionKind::AnalogRf;
    if (tag == "other") return RegionKind::Other;
    if (tag == "mixed") return RegionKind::Mixed;
    return RegionKind::Digital;
}

bool is_anchor_candidate(const InferPart& part, double signal_degree) {
    const std::string ref_u = to_upper_ascii(part.refdes);
    if (part.pad_count >= 6 || signal_degree >= 3.0) return true;
    if (ref_u.size() >= 2 && std::isdigit(static_cast<unsigned char>(ref_u[1]))) {
        if (ref_u[0] == 'U' || ref_u[0] == 'J' || ref_u[0] == 'Y' || ref_u[0] == 'X') return true;
    }
    return false;
}

}  // namespace

// ---------------------------------------------------------------------------
// 1. Datasheet layout rules with page citations -> structured constraints
// ---------------------------------------------------------------------------

const char* datasheet_constraint_label(DatasheetConstraintType type) {
    switch (type) {
        case DatasheetConstraintType::AttachToPin: return "attach_to_pin";
        case DatasheetConstraintType::KeepAway: return "keep_away";
        case DatasheetConstraintType::BoardEdge: return "board_edge";
        case DatasheetConstraintType::MaxDistance: return "max_distance";
        case DatasheetConstraintType::SameSide: return "same_side";
    }
    return "max_distance";
}

DatasheetRuleParseReport parse_datasheet_layout_rules(
    const std::vector<DatasheetLayoutRuleInput>& rules,
    bool require_page_citation) {
    DatasheetRuleParseReport report;
    static const std::regex kPinAttachRe(
        R"(\b([A-Za-z]+[0-9]+)\s*(?:pin\s+|[\.:])([A-Za-z0-9_+-]+)\b)",
        std::regex::ECMAScript | std::regex::icase);
    static const std::regex kRefRe(
        R"(\b([A-Z]{1,4}[0-9]+)\b)",
        std::regex::ECMAScript);

    for (const auto& rule : rules) {
        const std::string text = trim_ascii(rule.rule_text);
        if (text.empty()) continue;

        int page = rule.page_number;
        if (page <= 0) {
            page = extract_page_citation(text);
        }
        const bool cited = page > 0;
        if (require_page_citation && !cited) {
            report.uncited_rules.push_back(rule.part_ref + ": " + text);
            continue;
        }

        const std::string lower = to_lower_ascii(text);
        const std::optional<double> dist_mm = extract_distance_mm(text);

        std::vector<std::string> refs;
        {
            std::sregex_iterator it(text.begin(), text.end(), kRefRe);
            std::sregex_iterator end;
            for (; it != end; ++it) {
                const std::string tok = (*it)[1].str();
                if (std::find(refs.begin(), refs.end(), tok) == refs.end()) {
                    refs.push_back(tok);
                }
            }
        }

        StructuredPlacementConstraint c;
        c.target_ref = rule.part_ref;
        c.page_number = page;
        c.cited = cited;
        c.datasheet_ref = rule.datasheet_ref;
        c.section_ref = rule.section_ref;
        c.source_text = text;

        const std::string edge_tok = detect_board_edge_token(lower);
        const bool mentions_keep_away =
            lower.find("keep away") != std::string::npos ||
            lower.find("away from") != std::string::npos ||
            lower.find("separate") != std::string::npos ||
            lower.find("isolate") != std::string::npos;
        const bool mentions_same_side =
            lower.find("same side") != std::string::npos;
        const bool mentions_proximity =
            lower.find("within") != std::string::npos ||
            lower.find("close to") != std::string::npos ||
            lower.find("adjacent to") != std::string::npos ||
            lower.find("near ") != std::string::npos ||
            lower.find("next to") != std::string::npos;

        std::smatch pin_m;
        const bool has_pin_ref = std::regex_search(text, pin_m, kPinAttachRe);

        if (!edge_tok.empty()) {
            c.type = DatasheetConstraintType::BoardEdge;
            c.board_edge = edge_tok;
            c.distance_mm = dist_mm.value_or(2.0);
            if (c.target_ref.empty() && !refs.empty()) c.target_ref = refs.front();
            report.constraints.push_back(std::move(c));
        } else if (mentions_keep_away) {
            c.type = DatasheetConstraintType::KeepAway;
            c.distance_mm = dist_mm.value_or(5.0);
            if (c.target_ref.empty() && !refs.empty()) c.target_ref = refs.front();
            for (const auto& r : refs) {
                if (r != c.target_ref) {
                    c.anchor_ref = r;
                    break;
                }
            }
            if (c.anchor_ref.empty()) {
                if (lower.find("sw") != std::string::npos || lower.find("switch") != std::string::npos) {
                    c.anchor_ref = "SW";
                } else if (lower.find("inductor") != std::string::npos) {
                    c.anchor_ref = "INDUCTOR";
                }
            }
            report.constraints.push_back(std::move(c));
        } else if (has_pin_ref && (mentions_proximity || dist_mm.has_value())) {
            c.type = DatasheetConstraintType::AttachToPin;
            c.anchor_ref = pin_m[1].str();
            c.anchor_pin = pin_m[2].str();
            c.distance_mm = dist_mm.value_or(3.0);
            if (c.target_ref.empty()) {
                for (const auto& r : refs) {
                    if (r != c.anchor_ref) {
                        c.target_ref = r;
                        break;
                    }
                }
            }
            report.constraints.push_back(std::move(c));
        } else if (mentions_same_side) {
            c.type = DatasheetConstraintType::SameSide;
            if (c.target_ref.empty() && !refs.empty()) c.target_ref = refs.front();
            for (const auto& r : refs) {
                if (r != c.target_ref) {
                    c.anchor_ref = r;
                    break;
                }
            }
            report.constraints.push_back(std::move(c));
        } else if (mentions_proximity || dist_mm.has_value()) {
            c.type = DatasheetConstraintType::MaxDistance;
            c.distance_mm = dist_mm.value_or(5.0);
            if (c.target_ref.empty() && !refs.empty()) c.target_ref = refs.front();
            for (const auto& r : refs) {
                if (r != c.target_ref) {
                    c.anchor_ref = r;
                    break;
                }
            }
            report.constraints.push_back(std::move(c));
        } else {
            report.unrecognized_rules.push_back(rule.part_ref + ": " + text);
        }
    }

    return report;
}

DatasheetRuleParseReport parse_part_record_layout_rules(
    std::string_view part_ref,
    const PartThermalElectricalRecord& record,
    bool require_page_citation) {
    std::vector<DatasheetLayoutRuleInput> inputs;
    inputs.reserve(record.layout_rules.size());
    for (const auto& note : record.layout_rules) {
        DatasheetLayoutRuleInput in;
        in.part_ref = std::string(part_ref);
        in.rule_text = note.text;
        in.datasheet_ref = record.provenance.datasheet_ref;
        in.page_number = note.page_number;
        in.section_ref = note.section_ref;
        inputs.push_back(std::move(in));
    }
    return parse_datasheet_layout_rules(inputs, require_page_citation);
}

void apply_datasheet_constraints_to_floorplan(
    const std::vector<StructuredPlacementConstraint>& constraints,
    FloorplanSpec& spec) {
    for (const auto& c : constraints) {
        if (c.type == DatasheetConstraintType::BoardEdge && !c.target_ref.empty()) {
            FloorplanPartRule rule;
            rule.ref = c.target_ref;
            rule.board_edge = c.board_edge.empty() ? "any" : c.board_edge;
            rule.edge_margin_mm = c.distance_mm > 0.0 ? c.distance_mm : 2.0;
            rule.source_page = c.page_number;
            spec.part_rules.push_back(std::move(rule));
        } else if ((c.type == DatasheetConstraintType::AttachToPin ||
                    c.type == DatasheetConstraintType::MaxDistance) &&
                   !c.target_ref.empty() && !c.anchor_ref.empty()) {
            FloorplanPartRule rule;
            rule.ref = c.target_ref;
            rule.attach_to_part = c.anchor_ref;
            rule.attach_to_pin = c.anchor_pin;
            rule.max_distance_mm = c.distance_mm > 0.0 ? c.distance_mm : 5.0;
            rule.source_page = c.page_number;
            spec.part_rules.push_back(std::move(rule));
        } else if (c.type == DatasheetConstraintType::KeepAway &&
                   !c.target_ref.empty() && !c.anchor_ref.empty()) {
            FloorplanKeepAway ka;
            ka.block_a = c.target_ref;
            ka.block_b = c.anchor_ref;
            ka.min_distance_um = (c.distance_mm > 0.0 ? c.distance_mm : 5.0) * 1000.0;
            ka.weight = 4.0;
            ka.hard = false;
            spec.keep_away.push_back(std::move(ka));
        }
    }
}

// ---------------------------------------------------------------------------
// 2. Per-side board utilization gate, per-part floorplan rules, tiered ranking
// ---------------------------------------------------------------------------

const char* board_utilization_status_label(BoardUtilizationStatus status) {
    switch (status) {
        case BoardUtilizationStatus::Ok: return "ok";
        case BoardUtilizationStatus::Warn: return "warn";
        case BoardUtilizationStatus::Refuse: return "refuse";
    }
    return "ok";
}

BoardUtilizationGateReport evaluate_board_utilization_gate(
    const PlacerBoard& board,
    const BoardUtilizationThresholds& thresholds) {
    BoardUtilizationGateReport report;
    report.front.side = PlacerSide::Front;
    report.back.side = PlacerSide::Back;

    double net_area_um2 = polygon_area_abs(board.outline_um);
    for (const auto& cut : board.cutouts_um) {
        net_area_um2 -= polygon_area_abs(cut);
    }
    const double board_area_mm2 = std::max(0.0, net_area_um2 / 1e6);
    report.front.board_area_mm2 = board_area_mm2;
    report.back.board_area_mm2 = board_area_mm2;

    for (const auto& part : board.parts) {
        const Box cy = part.local_courtyard_um;
        const double w = std::max(0.0, cy.x1 - cy.x0);
        const double h = std::max(0.0, cy.y1 - cy.y0);
        const double area_mm2 = (w * h) / 1e6;
        SideUtilizationReport& side_rep =
            (part.side == PlacerSide::Back) ? report.back : report.front;
        side_rep.courtyard_area_mm2 += area_mm2;
        ++side_rep.part_count;
    }

    auto classify_side = [&](SideUtilizationReport& srep, const char* side_name) {
        if (!(board_area_mm2 > 0.0)) {
            srep.utilization_ratio = srep.part_count > 0 ? 1.0 : 0.0;
            srep.status = BoardUtilizationStatus::Refuse;
            srep.finding_code = "placement.utilization_refuse";
            srep.reason = std::string(side_name) + " side refused: board outline area is zero or invalid";
            report.reasons.push_back(srep.reason);
            return;
        }
        srep.utilization_ratio = srep.courtyard_area_mm2 / board_area_mm2;
        if (srep.utilization_ratio >= thresholds.refuse_ratio) {
            srep.status = BoardUtilizationStatus::Refuse;
            srep.finding_code = "placement.utilization_refuse";
            srep.reason = std::string(side_name) + " side courtyard utilization " +
                          format_fixed(srep.utilization_ratio * 100.0, 1) + "% reached refuse limit " +
                          format_fixed(thresholds.refuse_ratio * 100.0, 1) + "%";
            report.reasons.push_back(srep.reason);
        } else if (srep.utilization_ratio >= thresholds.warn_ratio) {
            srep.status = BoardUtilizationStatus::Warn;
            srep.finding_code = "placement.utilization_warn";
            srep.reason = std::string(side_name) + " side courtyard utilization " +
                          format_fixed(srep.utilization_ratio * 100.0, 1) + "% reached warning limit " +
                          format_fixed(thresholds.warn_ratio * 100.0, 1) + "%";
            report.reasons.push_back(srep.reason);
        } else {
            srep.status = BoardUtilizationStatus::Ok;
        }
    };

    classify_side(report.front, "front");
    classify_side(report.back, "back");

    if (report.front.status == BoardUtilizationStatus::Refuse ||
        report.back.status == BoardUtilizationStatus::Refuse) {
        report.overall_status = BoardUtilizationStatus::Refuse;
        report.refused = true;
    } else if (report.front.status == BoardUtilizationStatus::Warn ||
               report.back.status == BoardUtilizationStatus::Warn) {
        report.overall_status = BoardUtilizationStatus::Warn;
    } else {
        report.overall_status = BoardUtilizationStatus::Ok;
    }

    return report;
}

PartFloorplanCheckReport evaluate_part_floorplan_rules(
    const PlacerBoard& board,
    const FloorplanSpec& spec,
    double fixed_point_tolerance_mm) {
    PartFloorplanCheckReport report;
    const PlacerIdentityTable ids = resolve_placer_identities(board);
    const Box obb = board.outline_bbox();

    for (const auto& rule : spec.part_rules) {
        const auto rule_index = static_cast<std::size_t>(report.rules_checked++);
        const PartMatch pm = resolve_part_selector(ids, rule.ref);
        if (pm.kind == PartMatchKind::Ambiguous) {
            // Ambiguous shared reference: apply to no part.
            continue;
        }
        if (pm.kind == PartMatchKind::NotFound) {
            PartFloorplanCheckFinding f;
            f.code = "placement.part_rule_violation";
            f.ref = rule.ref;
            f.detail = "referenced part '" + rule.ref + "' not found on board";
            report.findings.push_back(std::move(f));
            report.ok = false;
            continue;
        }
        const PlacerPart& part = board.parts[pm.index];

        if (rule.fixed_point_um.has_value()) {
            const double dist_mm = norm(part.pos_um - *rule.fixed_point_um) / 1000.0;
            report.measurements.push_back({rule_index, "fixed_point", dist_mm, fixed_point_tolerance_mm});
            if (dist_mm > fixed_point_tolerance_mm + 1e-9) {
                PartFloorplanCheckFinding f;
                f.code = "placement.part_rule_violation";
                f.ref = rule.ref;
                f.measured_mm = dist_mm;
                f.limit_mm = fixed_point_tolerance_mm;
                f.detail = "fixed_point mismatch for '" + rule.ref + "': offset " +
                           format_fixed(dist_mm, 3) + " mm exceeds tolerance " +
                           format_fixed(fixed_point_tolerance_mm, 3) + " mm";
                report.findings.push_back(std::move(f));
                report.ok = false;
            }
        }

        if (!rule.board_edge.empty() && !obb.empty()) {
            const Box cy = placer_part_courtyard_world(part);
            const std::string edge = to_lower_ascii(rule.board_edge);
            const double d_west = std::max(0.0, (cy.x0 - obb.x0) / 1000.0);
            const double d_east = std::max(0.0, (obb.x1 - cy.x1) / 1000.0);
            const double d_south = std::max(0.0, (cy.y0 - obb.y0) / 1000.0);
            const double d_north = std::max(0.0, (obb.y1 - cy.y1) / 1000.0);
            double edge_dist_mm = std::min({d_west, d_east, d_south, d_north});
            if (edge == "west") edge_dist_mm = d_west;
            else if (edge == "east") edge_dist_mm = d_east;
            else if (edge == "south") edge_dist_mm = d_south;
            else if (edge == "north") edge_dist_mm = d_north;
            report.measurements.push_back({rule_index, "board_edge", edge_dist_mm, rule.edge_margin_mm});

            if (edge_dist_mm > rule.edge_margin_mm + 1e-9) {
                PartFloorplanCheckFinding f;
                f.code = "placement.part_rule_violation";
                f.ref = rule.ref;
                f.measured_mm = edge_dist_mm;
                f.limit_mm = rule.edge_margin_mm;
                f.detail = "board_edge ('" + edge + "') violation for '" + rule.ref + "': distance " +
                           format_fixed(edge_dist_mm, 3) + " mm exceeds margin " +
                           format_fixed(rule.edge_margin_mm, 3) + " mm";
                report.findings.push_back(std::move(f));
                report.ok = false;
            }
        }

        if (!rule.attach_to_part.empty() && rule.max_distance_mm > 0.0) {
            const PartMatch am = resolve_part_selector(ids, rule.attach_to_part);
            if (am.kind == PartMatchKind::Ambiguous) {
                // Ambiguous shared reference: apply to no part.
                continue;
            }
            if (am.kind == PartMatchKind::NotFound) {
                PartFloorplanCheckFinding f;
                f.code = "placement.part_rule_violation";
                f.ref = rule.ref;
                f.limit_mm = rule.max_distance_mm;
                f.detail = "attach_to_pin anchor part '" + rule.attach_to_part + "' not found";
                report.findings.push_back(std::move(f));
                report.ok = false;
            } else {
                const PlacerPart& anchor = board.parts[am.index];
                const auto distance_mm = [&](Vec2 point) {
                    double best = norm(part.pos_um - point) / 1000.0;
                    for (const auto& pp : part.pins) {
                        best = std::min(best, norm(placer_part_pin_world(part, pp) - point) / 1000.0);
                    }
                    return best;
                };
                Vec2 anchor_pt = anchor.pos_um;
                bool found_pin = rule.attach_to_pin.empty();
                double nearest_mm = std::numeric_limits<double>::infinity();
                if (found_pin) nearest_mm = distance_mm(anchor_pt);
                if (!rule.attach_to_pin.empty()) {
                    const std::string want_pin = to_upper_ascii(rule.attach_to_pin);
                    for (const auto& pin : anchor.pins) {
                        if (to_upper_ascii(pin.name) == want_pin ||
                            to_upper_ascii(pin.net_name) == want_pin) {
                            // The placer search uses the first pad. The measurement uses the
                            // nearest one, because a net or a pad number can have several pads.
                            const Vec2 pad = placer_part_pin_world(anchor, pin);
                            if (!found_pin) anchor_pt = pad;
                            found_pin = true;
                            nearest_mm = std::min(nearest_mm, distance_mm(pad));
                        }
                    }
                }
                if (!found_pin) {
                    PartFloorplanCheckFinding f;
                    f.code = "placement.part_rule_violation";
                    f.ref = rule.ref;
                    f.limit_mm = rule.max_distance_mm;
                    f.detail = "attach_to_pin '" + rule.attach_to_part + "." + rule.attach_to_pin +
                               "' not found on anchor part";
                    report.findings.push_back(std::move(f));
                    report.ok = false;
                } else {
                    report.measurements.push_back({rule_index, "max_distance", nearest_mm, rule.max_distance_mm});
                    const double best_dist_mm = distance_mm(anchor_pt);
                    if (best_dist_mm > rule.max_distance_mm + 1e-9) {
                        PartFloorplanCheckFinding f;
                        f.code = "placement.part_rule_violation";
                        f.ref = rule.ref;
                        f.measured_mm = best_dist_mm;
                        f.limit_mm = rule.max_distance_mm;
                        f.detail = "attach_to_pin distance from '" + rule.ref + "' to '" +
                                   rule.attach_to_part +
                                   (rule.attach_to_pin.empty() ? "" : "." + rule.attach_to_pin) +
                                   "' is " + format_fixed(best_dist_mm, 3) + " mm > max " +
                                   format_fixed(rule.max_distance_mm, 3) + " mm";
                        report.findings.push_back(std::move(f));
                        report.ok = false;
                    }
                }
            }
        }
    }

    return report;
}

std::vector<RankedPlacementCandidate> rank_placement_candidates_tiered(
    const std::vector<PlacementCandidateMetrics>& candidates,
    const CandidateRankBandOptions& opt) {
    std::vector<RankedPlacementCandidate> out;
    if (candidates.empty()) return out;

    double best_loop = std::numeric_limits<double>::infinity();
    bool has_feasible = false;
    for (const auto& c : candidates) {
        if (c.hard_violations == 0) {
            has_feasible = true;
            best_loop = std::min(best_loop, c.critical_loop_area_mm2);
        }
    }
    const double loop_limit =
        has_feasible ? best_loop * (1.0 + std::max(0.0, opt.loop_area_tolerance_ratio)) : 0.0;

    double best_wl_in_loop_band = std::numeric_limits<double>::infinity();
    for (const auto& c : candidates) {
        if (c.hard_violations == 0 && c.critical_loop_area_mm2 <= loop_limit + 1e-9) {
            best_wl_in_loop_band = std::min(best_wl_in_loop_band, c.total_wirelength_mm);
        }
    }
    const double wl_limit =
        std::isfinite(best_wl_in_loop_band)
            ? best_wl_in_loop_band * (1.0 + std::max(0.0, opt.wirelength_tolerance_ratio))
            : 0.0;

    out.reserve(candidates.size());
    for (const auto& c : candidates) {
        RankedPlacementCandidate rc;
        rc.candidate_id = c.candidate_id;
        rc.metrics = c;
        if (c.hard_violations > 0) {
            rc.tier = 3;
            rc.reasons.push_back("infeasible: " + std::to_string(c.hard_violations) +
                                 " hard violation(s)");
        } else {
            rc.reasons.push_back("feasible: 0 hard violations");
            rc.within_loop_area_band = (c.critical_loop_area_mm2 <= loop_limit + 1e-9);
            if (rc.within_loop_area_band) {
                rc.reasons.push_back("within " + format_fixed(opt.loop_area_tolerance_ratio * 100.0, 0) +
                                     "% loop-area band (" + format_fixed(c.critical_loop_area_mm2, 2) +
                                     " <= " + format_fixed(loop_limit, 2) + " mm^2)");
                rc.within_wirelength_band = (c.total_wirelength_mm <= wl_limit + 1e-9);
                if (rc.within_wirelength_band) {
                    rc.tier = 0;
                    rc.reasons.push_back("within " +
                                         format_fixed(opt.wirelength_tolerance_ratio * 100.0, 0) +
                                         "% wirelength band (" + format_fixed(c.total_wirelength_mm, 2) +
                                         " <= " + format_fixed(wl_limit, 2) + " mm); tie-break secondary=" +
                                         format_fixed(c.secondary_cost, 3));
                } else {
                    rc.tier = 1;
                    rc.reasons.push_back("exceeded " +
                                         format_fixed(opt.wirelength_tolerance_ratio * 100.0, 0) +
                                         "% wirelength band (" + format_fixed(c.total_wirelength_mm, 2) +
                                         " > " + format_fixed(wl_limit, 2) + " mm)");
                }
            } else {
                rc.tier = 2;
                rc.reasons.push_back("exceeded " + format_fixed(opt.loop_area_tolerance_ratio * 100.0, 0) +
                                     "% loop-area band (" + format_fixed(c.critical_loop_area_mm2, 2) +
                                     " > " + format_fixed(loop_limit, 2) + " mm^2)");
            }
        }
        out.push_back(std::move(rc));
    }

    std::sort(out.begin(), out.end(),
              [](const RankedPlacementCandidate& a, const RankedPlacementCandidate& b) {
                  if (a.tier != b.tier) return a.tier < b.tier;
                  if (a.metrics.hard_violations != b.metrics.hard_violations) {
                      return a.metrics.hard_violations < b.metrics.hard_violations;
                  }
                  if (a.tier == 0) {
                      if (std::abs(a.metrics.secondary_cost - b.metrics.secondary_cost) > 1e-9) {
                          return a.metrics.secondary_cost < b.metrics.secondary_cost;
                      }
                      const double ca = a.metrics.compactness_score.value_or(0.0);
                      const double cb = b.metrics.compactness_score.value_or(0.0);
                      if (a.metrics.compactness_score.has_value() &&
                          b.metrics.compactness_score.has_value() &&
                          std::abs(ca - cb) > 1e-9) {
                          return ca < cb;
                      }
                  }
                  if (a.tier == 1) {
                      if (std::abs(a.metrics.total_wirelength_mm - b.metrics.total_wirelength_mm) > 1e-9) {
                          return a.metrics.total_wirelength_mm < b.metrics.total_wirelength_mm;
                      }
                  }
                  if (a.tier >= 2) {
                      if (std::abs(a.metrics.critical_loop_area_mm2 - b.metrics.critical_loop_area_mm2) > 1e-9) {
                          return a.metrics.critical_loop_area_mm2 < b.metrics.critical_loop_area_mm2;
                      }
                  }
                  if (std::abs(a.metrics.total_wirelength_mm - b.metrics.total_wirelength_mm) > 1e-9) {
                      return a.metrics.total_wirelength_mm < b.metrics.total_wirelength_mm;
                  }
                  if (std::abs(a.metrics.critical_loop_area_mm2 - b.metrics.critical_loop_area_mm2) > 1e-9) {
                      return a.metrics.critical_loop_area_mm2 < b.metrics.critical_loop_area_mm2;
                  }
                  return a.candidate_id < b.candidate_id;
              });

    for (std::size_t i = 0; i < out.size(); ++i) {
        out[i].rank = static_cast<int>(i + 1);
    }
    return out;
}

// ---------------------------------------------------------------------------
// 3. Compete partition sources (intent, sheet, nearest_anchor, louvain)
// ---------------------------------------------------------------------------

const char* partition_source_label(PartitionSourceKind source) {
    switch (source) {
        case PartitionSourceKind::Intent: return "intent";
        case PartitionSourceKind::Sheet: return "sheet";
        case PartitionSourceKind::NearestAnchor: return "nearest_anchor";
        case PartitionSourceKind::Louvain: return "louvain";
    }
    return "louvain";
}

PartitionCompetitionReport compete_region_partitions(
    const InferBoard& board,
    const RegionInferOptions& options) {
    PartitionCompetitionReport report;
    const std::size_t n = board.parts.size();
    if (n == 0) return report;

    std::vector<std::string> part_domains(n);
    std::map<std::string, std::size_t> ref_to_idx;
    for (std::size_t i = 0; i < n; ++i) {
        part_domains[i] = infer_part_domain_tag(board.parts[i]);
        ref_to_idx[board.parts[i].refdes] = i;
    }

    std::vector<std::map<std::size_t, double>> adj(n);
    std::vector<double> deg(n, 0.0);
    double total_edge_w = 0.0;
    struct SignalHyperEdge {
        std::vector<std::size_t> parts;
        double weight = 1.0;
    };
    std::vector<SignalHyperEdge> signal_edges;

    for (std::size_t ni = 0; ni < board.nets.size(); ++ni) {
        const InferNet& net = board.nets[ni];
        if (net.is_power_rail || net.is_ground_rail || is_power_rail_name(net.name)) continue;
        std::vector<std::size_t> uniq;
        for (std::size_t pi : net.part_indices) {
            if (pi < n) uniq.push_back(pi);
        }
        std::sort(uniq.begin(), uniq.end());
        uniq.erase(std::unique(uniq.begin(), uniq.end()), uniq.end());
        if (uniq.size() < 2) continue;

        double w = 1.0;
        if (net.is_diff_pair || net.is_length_matched) w = 2.0;
        if (uniq.size() > options.high_fanout_threshold) {
            w /= static_cast<double>(uniq.size());
        }
        signal_edges.push_back({uniq, w});

        const double pair_w = w / static_cast<double>(uniq.size() - 1);
        for (std::size_t a = 0; a < uniq.size(); ++a) {
            for (std::size_t b = a + 1; b < uniq.size(); ++b) {
                adj[uniq[a]][uniq[b]] += pair_w;
                adj[uniq[b]][uniq[a]] += pair_w;
                deg[uniq[a]] += pair_w;
                deg[uniq[b]] += pair_w;
                total_edge_w += pair_w;
            }
        }
    }

    auto score_partition = [&](PartitionSourceKind src,
                               const std::vector<std::string>& labels,
                               const std::map<std::string, std::string>& explicit_domain,
                               RegionSource region_src,
                               const std::string& avail_reason) -> PartitionVariantResult {
        PartitionVariantResult res;
        res.source = src;
        res.available = true;
        res.reason = avail_reason;

        std::map<std::string, std::vector<std::size_t>> groups;
        for (std::size_t i = 0; i < n; ++i) {
            const std::string lbl = labels[i].empty() ? "unassigned" : labels[i];
            groups[lbl].push_back(i);
        }

        std::vector<int> part_group_id(n, -1);
        int gid = 0;
        double pure_parts = 0.0;
        for (const auto& [gname, members] : groups) {
            DiscoveredRegion dr;
            dr.name = gname;
            dr.source = region_src;
            std::map<std::string, int> dom_counts;
            for (std::size_t idx : members) {
                part_group_id[idx] = gid;
                dr.member_indices.push_back(idx);
                dr.member_refs.push_back(board.parts[idx].refdes);
                ++dom_counts[part_domains[idx]];
            }
            std::sort(dr.member_refs.begin(), dr.member_refs.end());
            std::string dom = "digital";
            int best_cnt = -1;
            for (const auto& [dtag, cnt] : dom_counts) {
                if (cnt > best_cnt) {
                    best_cnt = cnt;
                    dom = dtag;
                }
            }
            const auto eit = explicit_domain.find(gname);
            if (eit != explicit_domain.end() && !eit->second.empty()) {
                dom = eit->second;
            }
            pure_parts += static_cast<double>(std::max(0, best_cnt));
            dr.domain_label = dom;
            dr.kind = region_kind_from_domain_tag(dom);
            res.regions.push_back(std::move(dr));
            ++gid;
        }
        res.region_count = static_cast<int>(res.regions.size());
        res.domain_purity = pure_parts / static_cast<double>(n);

        double total_sig_w = 0.0;
        double internal_sig_w = 0.0;
        for (const auto& he : signal_edges) {
            total_sig_w += he.weight;
            const int g0 = part_group_id[he.parts.front()];
            bool same = true;
            for (std::size_t pi : he.parts) {
                if (part_group_id[pi] != g0) {
                    same = false;
                    break;
                }
            }
            if (same) internal_sig_w += he.weight;
        }
        res.net_cohesion = (total_sig_w > 0.0) ? (internal_sig_w / total_sig_w) : 1.0;

        double q_norm = 0.5;
        if (total_edge_w > 0.0) {
            const double two_m = 2.0 * total_edge_w;
            std::vector<double> sum_in(static_cast<std::size_t>(gid), 0.0);
            std::vector<double> sum_tot(static_cast<std::size_t>(gid), 0.0);
            for (std::size_t u = 0; u < n; ++u) {
                const std::size_t cu = static_cast<std::size_t>(part_group_id[u]);
                sum_tot[cu] += deg[u];
                for (const auto& [v, w] : adj[u]) {
                    if (part_group_id[v] == part_group_id[u]) {
                        sum_in[cu] += w;
                    }
                }
            }
            double q = 0.0;
            for (std::size_t c = 0; c < static_cast<std::size_t>(gid); ++c) {
                const double a = sum_tot[c] / two_m;
                q += (sum_in[c] / two_m) - options.modularity_resolution * a * a;
            }
            q_norm = std::clamp(q, 0.0, 1.0);
        }
        res.modularity = q_norm;

        double degenerate_penalty = 0.0;
        if (res.region_count <= 1 && n >= 4) {
            std::set<std::string> uniq_doms(part_domains.begin(), part_domains.end());
            if (uniq_doms.size() >= 2) degenerate_penalty = 0.20;
        }
        res.composite_purity_score = std::clamp(
            0.50 * res.domain_purity + 0.30 * res.net_cohesion + 0.20 * res.modularity - degenerate_penalty,
            0.0, 1.0);
        return res;
    };

    // Candidate 1: Intent
    if (board.floorplan.blocks.empty()) {
        PartitionVariantResult v;
        v.source = PartitionSourceKind::Intent;
        v.available = false;
        v.reason = "no explicit floorplan intent blocks supplied";
        report.candidates.push_back(std::move(v));
    } else {
        std::vector<std::string> labels(n, "");
        std::map<std::string, std::string> dom_map;
        for (const auto& blk : board.floorplan.blocks) {
            dom_map[blk.block_name] = blk.domain_label;
            for (const auto& r : blk.member_refs) {
                const auto it = ref_to_idx.find(r);
                if (it != ref_to_idx.end() && labels[it->second].empty()) {
                    labels[it->second] = blk.block_name;
                }
            }
        }
        report.candidates.push_back(score_partition(
            PartitionSourceKind::Intent, labels, dom_map, RegionSource::Floorplan,
            "explicit intent floorplan blocks"));
    }

    // Candidate 2: Sheet
    {
        std::set<std::string> named_sheets;
        for (const auto& p : board.parts) {
            if (!p.sheet_name.empty()) named_sheets.insert(p.sheet_name);
        }
        if (named_sheets.size() < options.min_named_sheets) {
            PartitionVariantResult v;
            v.source = PartitionSourceKind::Sheet;
            v.available = false;
            v.reason = "fewer than min_named_sheets distinct schematic sheets";
            report.candidates.push_back(std::move(v));
        } else {
            std::vector<std::string> labels(n);
            for (std::size_t i = 0; i < n; ++i) {
                labels[i] = board.parts[i].sheet_name.empty() ? "sheet_root" : board.parts[i].sheet_name;
            }
            report.candidates.push_back(score_partition(
                PartitionSourceKind::Sheet, labels, {}, RegionSource::Sheet,
                "schematic sub-sheet hierarchy"));
        }
    }

    // Candidate 3: NearestAnchor
    {
        std::vector<std::size_t> anchors;
        for (std::size_t i = 0; i < n; ++i) {
            if (is_anchor_candidate(board.parts[i], deg[i])) {
                anchors.push_back(i);
            }
        }
        if (anchors.empty()) {
            PartitionVariantResult v;
            v.source = PartitionSourceKind::NearestAnchor;
            v.available = false;
            v.reason = "no anchor IC/connector/crystal parts found";
            report.candidates.push_back(std::move(v));
        } else {
            std::vector<double> dist(n, std::numeric_limits<double>::infinity());
            std::vector<std::size_t> owner(n, n);
            using QItem = std::pair<double, std::size_t>;
            std::priority_queue<QItem, std::vector<QItem>, std::greater<QItem>> pq;
            for (std::size_t a : anchors) {
                dist[a] = 0.0;
                owner[a] = a;
                pq.push({0.0, a});
            }
            while (!pq.empty()) {
                const auto [d, u] = pq.top();
                pq.pop();
                if (d > dist[u] + 1e-12) continue;
                for (const auto& [v, w] : adj[u]) {
                    const double step = 1.0 / std::max(1e-6, w);
                    const double nd = d + step;
                    const bool better =
                        (nd + 1e-12 < dist[v]) ||
                        (std::abs(nd - dist[v]) <= 1e-12 && owner[u] < owner[v]);
                    if (better) {
                        dist[v] = nd;
                        owner[v] = owner[u];
                        pq.push({nd, v});
                    }
                }
            }
            std::vector<std::string> labels(n);
            for (std::size_t i = 0; i < n; ++i) {
                if (owner[i] < n) {
                    labels[i] = "anchor_" + board.parts[owner[i]].refdes;
                } else {
                    labels[i] = "anchor_" + part_domains[i];
                }
            }
            report.candidates.push_back(score_partition(
                PartitionSourceKind::NearestAnchor, labels, {}, RegionSource::NetlistCluster,
                "nearest anchor part over weighted signal netlist"));
        }
    }

    // Candidate 4: Deterministic Louvain
    {
        std::vector<std::size_t> comm(n);
        std::iota(comm.begin(), comm.end(), 0);
        if (total_edge_w > 0.0) {
            const double two_m = 2.0 * total_edge_w;
            std::vector<double> comm_tot(n, 0.0);
            for (std::size_t i = 0; i < n; ++i) comm_tot[i] = deg[i];

            const int max_passes = std::max(1, options.max_louvain_passes);
            for (int pass = 0; pass < max_passes; ++pass) {
                bool moved = false;
                for (std::size_t u = 0; u < n; ++u) {
                    if (adj[u].empty()) continue;
                    const std::size_t old_c = comm[u];
                    std::map<std::size_t, double> c_weights;
                    for (const auto& [v, w] : adj[u]) {
                        c_weights[comm[v]] += w;
                    }
                    comm_tot[old_c] -= deg[u];
                    const double k_u_old = c_weights[old_c];
                    double best_gain = 0.0;
                    std::size_t best_c = old_c;
                    for (const auto& [cand_c, k_u_in] : c_weights) {
                        const double gain =
                            (k_u_in - k_u_old) / two_m -
                            options.modularity_resolution * deg[u] *
                                (comm_tot[cand_c] - comm_tot[old_c]) / (two_m * two_m);
                        if (gain > best_gain + 1e-12 ||
                            (std::abs(gain - best_gain) <= 1e-12 && gain > 1e-12 && cand_c < best_c)) {
                            best_gain = gain;
                            best_c = cand_c;
                        }
                    }
                    comm[u] = best_c;
                    comm_tot[best_c] += deg[u];
                    if (best_c != old_c) moved = true;
                }
                if (!moved) break;
            }
        }
        std::map<std::size_t, int> remap;
        std::vector<std::string> labels(n);
        int next_id = 0;
        for (std::size_t i = 0; i < n; ++i) {
            auto it = remap.find(comm[i]);
            if (it == remap.end()) {
                it = remap.emplace(comm[i], next_id++).first;
            }
            labels[i] = "louvain_" + std::to_string(it->second);
        }
        report.candidates.push_back(score_partition(
            PartitionSourceKind::Louvain, labels, {}, RegionSource::NetlistCluster,
            "deterministic Louvain modularity clustering"));
    }

    const PartitionVariantResult* winner = nullptr;
    for (const auto& cand : report.candidates) {
        if (!cand.available) continue;
        if (winner == nullptr ||
            cand.composite_purity_score > winner->composite_purity_score + 1e-9) {
            winner = &cand;
        }
    }
    if (winner != nullptr) {
        report.winning_source = winner->source;
        report.winning_score = winner->composite_purity_score;
        report.winning_regions = winner->regions;
    }

    return report;
}

// ---------------------------------------------------------------------------
// 4. PCBWorld routability formula, two DRC count modes, four provenance labels
// ---------------------------------------------------------------------------

PcbWorldScoreResult compute_pcbworld_routability(const PcbWorldScoreInput& input) {
    PcbWorldScoreResult out;
    out.completion_ratio =
        (input.total_connections > 0)
            ? std::clamp(static_cast<double>(input.routed_connections) /
                             static_cast<double>(input.total_connections),
                         0.0, 1.0)
            : 1.0;
    const int drc = std::max(0, input.drc_violations);
    out.drc_cleanliness = 1.0 / (1.0 + static_cast<double>(drc));

    if (input.baseline_hpwl_mm > 0.0 && input.wirelength_mm > 0.0) {
        out.length_efficiency = std::clamp(input.baseline_hpwl_mm / input.wirelength_mm, 0.0, 1.0);
    } else {
        out.length_efficiency = 1.0;
    }

    const int excess_vias = std::max(0, input.via_count - std::max(0, input.routed_connections));
    out.via_efficiency = 1.0 / (1.0 + 0.01 * static_cast<double>(excess_vias));

    out.routability_score = 100.0 * out.completion_ratio * out.drc_cleanliness *
                            (0.85 + 0.10 * out.length_efficiency + 0.05 * out.via_efficiency);
    out.routability_score = std::clamp(out.routability_score, 0.0, 100.0);
    return out;
}

const char* drc_count_mode_label(DrcCountMode mode) {
    switch (mode) {
        case DrcCountMode::RawViolations: return "raw_violations";
        case DrcCountMode::UniqueAffectedObjects: return "unique_affected_objects";
    }
    return "raw_violations";
}

bool has_complete_provenance(const ReportProvenance& prov) {
    return !prov.benchmark_version.empty() && !prov.fab_profile.empty() &&
           !prov.checker_versions.empty() && !prov.budget.empty();
}

// ---------------------------------------------------------------------------
// 5. Fast critical-nets-only routing probe and compactness score
// ---------------------------------------------------------------------------

CompactnessScoreResult compute_compactness_score(const CompactnessScoreInput& input) {
    CompactnessScoreResult res;
    const double w = std::max(0.0, input.board_width_mm);
    const double h = std::max(0.0, input.board_height_mm);
    const double t = std::max(0.0, input.board_thickness_mm);
    res.bounding_volume_mm3 = w * h * t;
    res.via_term = 50.0 * static_cast<double>(std::max(0, input.via_count));
    res.layer_term = 5000.0 * static_cast<double>(std::max(0, input.copper_layers));
    res.total_score = res.bounding_volume_mm3 + res.via_term + res.layer_term;
    return res;
}

CompactnessScoreResult compute_compactness_score_for_board(
    const Board& board,
    const RouteResult& route_result,
    double board_thickness_mm) {
    const Box bb = board.outline_bbox();
    CompactnessScoreInput in;
    if (!bb.empty()) {
        in.board_width_mm = (bb.x1 - bb.x0) / 1000.0;
        in.board_height_mm = (bb.y1 - bb.y0) / 1000.0;
    }
    in.board_thickness_mm = board_thickness_mm;
    in.copper_layers = static_cast<int>(board.layers.size());
    int vias = 0;
    for (const auto& nr : route_result.nets) {
        vias += static_cast<int>(nr.vias.size());
    }
    in.via_count = vias;
    return compute_compactness_score(in);
}

std::vector<std::string> select_critical_probe_nets(
    const Board& board,
    std::size_t max_nets) {
    struct ScoredNet {
        int priority = 0;
        std::size_t pad_count = 0;
        std::string name;
    };
    std::vector<ScoredNet> scored;
    for (std::size_t i = 0; i < board.nets.size(); ++i) {
        const Net& net = board.nets[i];
        if (net.pads.size() < 2) continue;
        const std::string u = to_upper_ascii(net.name);
        int prio = 1;
        if (u.find("CLK") != std::string::npos || u.find("XTAL") != std::string::npos ||
            u.find("OSC") != std::string::npos || u.find("SW") != std::string::npos ||
            u.find("FB") != std::string::npos || u.find("DIFF") != std::string::npos ||
            u.find("USB") != std::string::npos || u.find("DP") != std::string::npos ||
            u.find("DM") != std::string::npos || u.find("_P") != std::string::npos ||
            u.find("_N") != std::string::npos) {
            prio = 3;
        } else if (classify_power_rail(board, static_cast<int>(i)) != PowerRailKind::None) {
            prio = 2;
        }
        scored.push_back({prio, net.pads.size(), net.name});
    }
    std::sort(scored.begin(), scored.end(), [](const ScoredNet& a, const ScoredNet& b) {
        if (a.priority != b.priority) return a.priority > b.priority;
        if (a.pad_count != b.pad_count) return a.pad_count > b.pad_count;
        return a.name < b.name;
    });
    std::vector<std::string> out;
    const std::size_t limit = std::min(max_nets, scored.size());
    out.reserve(limit);
    for (std::size_t i = 0; i < limit; ++i) {
        out.push_back(scored[i].name);
    }
    return out;
}

CriticalNetProbeResult run_critical_net_probe(
    const Board& board,
    const CriticalNetProbeOptions& opt,
    std::string candidate_id) {
    CriticalNetProbeResult out;
    out.candidate_id = std::move(candidate_id);
    out.probed_nets = opt.critical_net_names.empty()
                          ? select_critical_probe_nets(board, opt.max_auto_critical_nets)
                          : opt.critical_net_names;

    RouterOptions ropt;
    ropt.only_nets = out.probed_nets;
    ropt.max_iterations = std::max(1, opt.max_iterations);
    ropt.threads = (opt.max_expansions > 0) ? 1 : std::max(1, opt.threads);
    ropt.max_expansions = std::max<long long>(0, opt.max_expansions);

    const RouteResult res = route_board(board, ropt);
    const std::vector<Violation> viols = verify_routes(board, res, ropt);

    std::set<std::string> probed_set(out.probed_nets.begin(), out.probed_nets.end());
    double wire_um = 0.0;
    for (std::size_t i = 0; i < res.nets.size() && i < board.nets.size(); ++i) {
        if (probed_set.find(board.nets[i].name) == probed_set.end()) continue;
        out.critical_connections += res.nets[i].connections;
        out.critical_routed += res.nets[i].connections_routed;
        out.vias += static_cast<int>(res.nets[i].vias.size());
        for (const auto& w : res.nets[i].wires) {
            for (std::size_t k = 1; k < w.pts.size(); ++k) {
                wire_um += norm(w.pts[k] - w.pts[k - 1]);
            }
        }
    }
    out.wirelength_mm = wire_um / 1000.0;
    out.drc_violations = static_cast<int>(viols.size());
    out.expansions = res.expansions;
    out.stopped_early = res.stopped_early;
    out.passed_screen = (out.drc_violations == 0 && out.critical_routed == out.critical_connections);

    PcbWorldScoreInput pwin;
    pwin.total_connections = out.critical_connections;
    pwin.routed_connections = out.critical_routed;
    pwin.drc_violations = out.drc_violations;
    pwin.via_count = out.vias;
    pwin.wirelength_mm = out.wirelength_mm;
    out.pcbworld = compute_pcbworld_routability(pwin);
    out.compactness = compute_compactness_score_for_board(board, res, opt.board_thickness_mm);
    return out;
}

std::vector<CriticalNetProbeResult> screen_placement_candidates_with_probe(
    const std::vector<std::pair<std::string, Board>>& candidates,
    const CriticalNetProbeOptions& opt) {
    std::vector<CriticalNetProbeResult> results;
    results.reserve(candidates.size());
    for (const auto& [cid, brd] : candidates) {
        results.push_back(run_critical_net_probe(brd, opt, cid));
    }
    std::sort(results.begin(), results.end(),
              [](const CriticalNetProbeResult& a, const CriticalNetProbeResult& b) {
                  if (a.drc_violations != b.drc_violations) return a.drc_violations < b.drc_violations;
                  if (a.critical_routed != b.critical_routed) return a.critical_routed > b.critical_routed;
                  if (std::abs(a.pcbworld.routability_score - b.pcbworld.routability_score) > 1e-9) {
                      return a.pcbworld.routability_score > b.pcbworld.routability_score;
                  }
                  if (std::abs(a.compactness.total_score - b.compactness.total_score) > 1e-9) {
                      return a.compactness.total_score < b.compactness.total_score;
                  }
                  return a.candidate_id < b.candidate_id;
              });
    return results;
}

// ---------------------------------------------------------------------------
// 6. Explicit critical vs advisory DRC lists per fab profile + layer check
// ---------------------------------------------------------------------------

namespace {

std::vector<std::string> standard_critical_drc_types() {
    return {
        "annular_width",
        "clearance",
        "copper_edge_clearance",
        "copper_sliver",
        "drill_out_of_range",
        "hole_clearance",
        "hole_near_hole",
        "invalid_outline",
        "malformed_courtyard",
        "microvia_drill_out_of_range",
        "shorting_items",
        "solder_mask_bridge",
        "track_dangling",
        "track_width",
        "tracks_crossing",
        "unconnected_items",
        "via_dangling",
        "via_diameter",
        "via_hole_larger_than_pad",
    };
}

std::vector<std::string> standard_advisory_drc_types() {
    return {
        "courtyards_overlap",
        "duplicate_footprints",
        "extra_footprint",
        "lib_footprint_issues",
        "lib_footprint_mismatch",
        "missing_courtyard",
        "missing_footprint",
        "silk_edge_clearance",
        "silk_over_copper",
        "silk_overlap",
        "text_height",
        "text_thickness",
    };
}

}  // namespace

std::vector<FabProfileSpec> builtin_fab_profiles() {
    const auto crit = standard_critical_drc_types();
    const auto adv = standard_advisory_drc_types();
    std::vector<FabProfileSpec> profiles;

    FabProfileSpec jlcpcb2;
    jlcpcb2.name = "jlcpcb_2l_standard";
    jlcpcb2.expected_copper_layers = 2;
    jlcpcb2.tier = FabTier::Standard;
    jlcpcb2.critical_drc_types = crit;
    jlcpcb2.advisory_drc_types = adv;
    profiles.push_back(jlcpcb2);
    jlcpcb2.name = "jlcpcb_2l_2oz";
    profiles.push_back(std::move(jlcpcb2));

    FabProfileSpec jlcpcb4;
    jlcpcb4.name = "jlcpcb_4l_standard";
    jlcpcb4.expected_copper_layers = 4;
    jlcpcb4.tier = FabTier::Advanced;
    jlcpcb4.critical_drc_types = crit;
    jlcpcb4.advisory_drc_types = adv;
    profiles.push_back(std::move(jlcpcb4));

    FabProfileSpec jlcpcb6;
    jlcpcb6.name = "jlcpcb_6l_standard";
    jlcpcb6.expected_copper_layers = 6;
    jlcpcb6.tier = FabTier::Advanced;
    jlcpcb6.critical_drc_types = crit;
    jlcpcb6.advisory_drc_types = adv;
    profiles.push_back(std::move(jlcpcb6));

    FabProfileSpec jlcpcb8;
    jlcpcb8.name = "jlcpcb_8l_hdi";
    jlcpcb8.expected_copper_layers = 8;
    jlcpcb8.tier = FabTier::Hdi;
    jlcpcb8.critical_drc_types = crit;
    jlcpcb8.advisory_drc_types = adv;
    profiles.push_back(std::move(jlcpcb8));

    FabProfileSpec osh2;
    osh2.name = "oshpark_2l";
    osh2.expected_copper_layers = 2;
    osh2.tier = FabTier::Standard;
    osh2.critical_drc_types = crit;
    osh2.advisory_drc_types = adv;
    profiles.push_back(std::move(osh2));

    FabProfileSpec osh4;
    osh4.name = "oshpark_4l";
    osh4.expected_copper_layers = 4;
    osh4.tier = FabTier::Advanced;
    osh4.critical_drc_types = crit;
    osh4.advisory_drc_types = adv;
    profiles.push_back(std::move(osh4));

    std::sort(profiles.begin(), profiles.end(),
              [](const FabProfileSpec& a, const FabProfileSpec& b) { return a.name < b.name; });
    return profiles;
}

FabProfileSelectionResult select_fab_profile_for_layers(
    int board_copper_layers,
    std::string_view requested_profile) {
    FabProfileSelectionResult out;
    out.board_copper_layers = board_copper_layers;
    // The JLCPCB page gives one track limit for 1 and 2 layers. A board without a layer list also counts as 2 layers.
    const int layers = std::max(board_copper_layers, 2);
    const auto profiles = builtin_fab_profiles();

    if (requested_profile.empty()) {
        std::string auto_name;
        if (layers == 2) auto_name = "jlcpcb_2l_standard";
        else if (layers == 4) auto_name = "jlcpcb_4l_standard";
        else if (layers == 6) auto_name = "jlcpcb_6l_standard";
        else {
            out.ok = false;
            out.code = "dru.fab_profile_unsupported_layers";
            out.reason = "no default fabrication profile for " +
                         std::to_string(board_copper_layers) + " copper layers";
            return out;
        }
        for (const auto& p : profiles) {
            if (p.name == auto_name) {
                out.ok = true;
                out.profile = p;
                return out;
            }
        }
    }

    const std::string want = to_lower_ascii(trim_ascii(requested_profile));
    if (want == "2026-standard-2layer") {
        if (layers != 2) {
            out.ok = false;
            out.code = "dru.fab_profile_layer_mismatch";
            out.reason = "fabrication profile '2026-standard-2layer' requires 2 copper layers, but board has " +
                         std::to_string(board_copper_layers);
            return out;
        }
        out.ok = true;
        out.profile.name = "2026-standard-2layer";
        out.profile.expected_copper_layers = 2;
        out.profile.tier = FabTier::Standard;
        out.profile.critical_drc_types = standard_critical_drc_types();
        out.profile.advisory_drc_types = standard_advisory_drc_types();
        return out;
    }
    if (want == "2026-standard-multilayer") {
        if (layers < 3) {
            out.ok = false;
            out.code = "dru.fab_profile_layer_mismatch";
            out.reason = "fabrication profile '2026-standard-multilayer' requires at least 3 copper layers, but board has " +
                         std::to_string(board_copper_layers);
            return out;
        }
        out.ok = true;
        out.profile.name = "2026-standard-multilayer";
        out.profile.expected_copper_layers = board_copper_layers;
        out.profile.tier = FabTier::Advanced;
        out.profile.critical_drc_types = standard_critical_drc_types();
        out.profile.advisory_drc_types = standard_advisory_drc_types();
        return out;
    }
    for (const auto& p : profiles) {
        if (to_lower_ascii(p.name) == want) {
            // Only the standard JLCPCB row also gives widths for single-sided boards.
            if (p.expected_copper_layers != layers || (board_copper_layers == 1 && want != "jlcpcb_2l_standard")) {
                out.ok = false;
                out.code = "dru.fab_profile_layer_mismatch";
                out.reason = "fabrication profile '" + p.name + "' requires " +
                             std::to_string(p.expected_copper_layers) +
                             " copper layers, but board has " +
                             std::to_string(board_copper_layers);
                return out;
            }
            out.ok = true;
            out.profile = p;
            return out;
        }
    }

    out.ok = false;
    out.code = "dru.fab_profile_unknown";
    out.reason = "unknown fabrication profile '" + std::string(requested_profile) + "'";
    return out;
}

FabCapabilityProfile default_fab_capability_profile(int board_copper_layers) {
    const FabProfileSelectionResult sel = select_fab_profile_for_layers(board_copper_layers);
    return *lookup_fab_capability_profile(sel.ok ? sel.profile.name : "2026-standard-multilayer");
}

DrcCountSummary classify_drc_findings_by_profile(
    const FabProfileSpec& profile,
    const std::vector<DrcFindingRecord>& findings,
    DrcCountMode active_mode) {
    DrcCountSummary sum;
    sum.active_mode = active_mode;

    std::set<std::string> advisory_set;
    for (const auto& t : profile.advisory_drc_types) {
        advisory_set.insert(to_lower_ascii(t));
    }

    auto make_unique_key = [](const DrcFindingRecord& f) -> std::string {
        std::string a = f.object_a.empty() ? f.net_a : f.object_a;
        std::string b = f.object_b.empty() ? f.net_b : f.object_b;
        if (b < a) std::swap(a, b);
        return to_lower_ascii(f.rule_type) + "|" + a + "|" + b;
    };

    std::set<std::string> uniq_all;
    std::set<std::string> uniq_crit;
    std::set<std::string> uniq_adv;

    for (const auto& f : findings) {
        ++sum.raw_total;
        const std::string ukey = make_unique_key(f);
        uniq_all.insert(ukey);

        const std::string rt = to_lower_ascii(f.rule_type);
        const bool is_advisory = (advisory_set.find(rt) != advisory_set.end());
        if (is_advisory) {
            ++sum.advisory_raw;
            uniq_adv.insert(ukey);
            sum.advisory_findings.push_back(f);
        } else {
            ++sum.critical_raw;
            uniq_crit.insert(ukey);
            sum.critical_findings.push_back(f);
        }
    }

    sum.unique_total = static_cast<int>(uniq_all.size());
    sum.critical_unique = static_cast<int>(uniq_crit.size());
    sum.advisory_unique = static_cast<int>(uniq_adv.size());
    return sum;
}

// ---------------------------------------------------------------------------
// 7. Automatic ground stitching pitch (2-5 mm) avoiding foreign pours
// ---------------------------------------------------------------------------

double compute_auto_stitch_pitch_mm(double board_width_mm, double board_height_mm) {
    const double w = std::isfinite(board_width_mm) ? std::max(0.0, board_width_mm) : 0.0;
    const double h = std::isfinite(board_height_mm) ? std::max(0.0, board_height_mm) : 0.0;
    const double max_dim = std::max(w, h);
    if (max_dim <= 40.0) return 2.0;
    if (max_dim >= 160.0) return 5.0;
    const double raw = 2.0 + 3.0 * ((max_dim - 40.0) / 120.0);
    const double snapped = std::round(raw * 4.0) * 0.25;
    return std::clamp(snapped, 2.0, 5.0);
}

bool point_inside_foreign_pour(
    const Board& board,
    int net_idx,
    Vec2 pt,
    double clearance_um,
    const PowerPlanePlanReport* plane_report) {
    const double clr = std::max(0.0, clearance_um);
    auto hits_poly = [&](const std::vector<Vec2>& outline,
                         const std::vector<std::vector<Vec2>>& windows) -> bool {
        if (outline.size() < 3) return false;
        const bool in_outer =
            point_in_polygon(pt, outline) || dist_point_polyline_closed(pt, outline) < clr;
        if (!in_outer) return false;
        for (const auto& win : windows) {
            if (win.size() >= 3 && point_in_polygon(pt, win) &&
                dist_point_polyline_closed(pt, win) >= clr) {
                return false;
            }
        }
        return true;
    };

    for (const Plane& pl : board.planes) {
        if (pl.net < 0 || pl.net == net_idx) continue;
        if (hits_poly(pl.outline, pl.windows)) return true;
    }

    if (plane_report != nullptr) {
        for (const PlannedPlaneZone& pz : plane_report->zones) {
            if (pz.net < 0 || pz.net == net_idx) continue;
            if (hits_poly(pz.outline_dsn, {})) return true;
        }
    }
    return false;
}

AutoStitchPlanReport plan_auto_ground_stitch_vias(
    const Board& board,
    int gnd_net_idx,
    const PowerPlanePlanReport* plane_report,
    double clearance_um,
    double via_radius_um,
    double explicit_pitch_mm) {
    AutoStitchPlanReport report;
    if (gnd_net_idx < 0 || static_cast<std::size_t>(gnd_net_idx) >= board.nets.size()) {
        return report;
    }
    report.net_name = board.nets[static_cast<std::size_t>(gnd_net_idx)].name;

    Box obb = board.outline_bbox();
    if (obb.empty()) {
        for (const auto& pl : board.planes) {
            if (pl.net == gnd_net_idx) {
                for (const auto& pt : pl.outline) obb.add(pt);
            }
        }
    }
    if (obb.empty()) return report;

    report.board_width_mm = (obb.x1 - obb.x0) / 1000.0;
    report.board_height_mm = (obb.y1 - obb.y0) / 1000.0;
    report.pitch_mm = (explicit_pitch_mm > 0.0 && std::isfinite(explicit_pitch_mm))
                          ? explicit_pitch_mm
                          : compute_auto_stitch_pitch_mm(report.board_width_mm, report.board_height_mm);

    const double pitch_um = std::max(500.0, report.pitch_mm * 1000.0);
    const double margin_um = std::max(0.0, via_radius_um) + std::max(0.0, clearance_um) + 10.0;

    std::vector<const Plane*> gnd_planes;
    for (const auto& pl : board.planes) {
        if (pl.net == gnd_net_idx && pl.outline.size() >= 3) {
            gnd_planes.push_back(&pl);
        }
    }

    auto inside_gnd_pour = [&](Vec2 pt) -> bool {
        if (gnd_planes.empty()) {
            return !board.boundaries.empty() && board.inside_outline(pt) &&
                   board.dist_to_outline(pt) >= margin_um;
        }
        for (const Plane* pl : gnd_planes) {
            if (!point_in_polygon(pt, pl->outline) ||
                dist_point_polyline_closed(pt, pl->outline) < margin_um) {
                continue;
            }
            bool in_win = false;
            for (const auto& win : pl->windows) {
                if (win.size() >= 3 &&
                    (point_in_polygon(pt, win) || dist_point_polyline_closed(pt, win) < margin_um)) {
                    in_win = true;
                    break;
                }
            }
            if (!in_win) return true;
        }
        return false;
    };

    const long long nx = std::max<long long>(1, static_cast<long long>(std::floor((obb.x1 - obb.x0) / pitch_um)));
    const long long ny = std::max<long long>(1, static_cast<long long>(std::floor((obb.y1 - obb.y0) / pitch_um)));

    for (long long iy = 0; iy < ny; ++iy) {
        const double y = obb.y0 + (static_cast<double>(iy) + 0.5) * pitch_um;
        for (long long ix = 0; ix < nx; ++ix) {
            const double x = obb.x0 + (static_cast<double>(ix) + 0.5) * pitch_um;
            const Vec2 cand{x, y};
            ++report.candidates_checked;
            if (!inside_gnd_pour(cand)) {
                ++report.skipped_outside_plane;
                continue;
            }
            if (point_inside_foreign_pour(board, gnd_net_idx, cand, margin_um, plane_report)) {
                ++report.skipped_foreign_pour;
                continue;
            }
            report.via_positions_um.push_back(cand);
        }
    }

    return report;
}

// ---------------------------------------------------------------------------
// 8. Two-layer return-path metrics (bottom signal length & connector stitching)
// ---------------------------------------------------------------------------

TwoLayerReturnPathMetrics audit_two_layer_return_path(
    const KiCadPcb& pcb,
    const std::vector<std::string>& ground_nets,
    double connector_radius_mm,
    int min_vias_per_connector) {
    TwoLayerReturnPathMetrics metrics;
    metrics.connector_radius_mm = connector_radius_mm;

    int copper_layers = 0;
    for (const auto& layer : pcb.layers) {
        if (layer.is_copper) ++copper_layers;
    }
    if (copper_layers == 0) {
        std::set<std::string> seen;
        for (const auto& seg : pcb.segments) {
            if (!seg.layer.empty()) seen.insert(seg.layer);
        }
        copper_layers = static_cast<int>(seen.size());
    }
    metrics.applicable = (copper_layers == 2);
    if (!metrics.applicable) return metrics;

    std::set<std::string> gnd_set;
    for (const auto& g : ground_nets) gnd_set.insert(to_upper_ascii(g));

    auto is_gnd = [&](std::string_view net_name) -> bool {
        if (!gnd_set.empty()) {
            return gnd_set.find(to_upper_ascii(net_name)) != gnd_set.end();
        }
        return is_ground_net_name(net_name);
    };

    auto accumulate_seg = [&](const KiCadSegment& seg) {
        if (seg.net_name.empty() || is_gnd(seg.net_name) || is_power_rail_name(seg.net_name)) {
            return;
        }
        const double len_mm = seg.length_um() / 1000.0;
        metrics.total_signal_length_mm += len_mm;
        if (seg.layer == "B.Cu") {
            metrics.bottom_layer_signal_length_mm += len_mm;
            ++metrics.bottom_signal_segment_count;
        }
    };

    for (const auto& seg : pcb.segments) accumulate_seg(seg);
    const auto arc_chords = extract_routed_copper_arc_segments(pcb);
    for (const auto& seg : arc_chords) accumulate_seg(seg);

    if (metrics.total_signal_length_mm > 0.0) {
        metrics.bottom_signal_ratio =
            metrics.bottom_layer_signal_length_mm / metrics.total_signal_length_mm;
    }

    std::vector<Vec2> gnd_vias;
    for (const auto& via : pcb.vias) {
        if (is_gnd(via.net_name)) {
            gnd_vias.push_back(via.position_um);
        }
    }

    std::vector<const KiCadFootprint*> connectors;
    for (const auto& fp : pcb.footprints) {
        if (is_connector_footprint(fp)) connectors.push_back(&fp);
    }
    std::sort(connectors.begin(), connectors.end(),
              [](const KiCadFootprint* a, const KiCadFootprint* b) {
                  return a->reference < b->reference;
              });

    const double radius_um = std::max(0.0, connector_radius_mm) * 1000.0;
    for (const KiCadFootprint* fp : connectors) {
        ConnectorStitchMetric cm;
        cm.ref = fp->reference;
        cm.center_um = fp->position_um;

        double best_dist_um = std::numeric_limits<double>::infinity();
        for (const Vec2& vp : gnd_vias) {
            double d = norm(vp - fp->position_um);
            for (const auto& pad : fp->pads) {
                d = std::min(d, norm(vp - pad.position_um));
            }
            best_dist_um = std::min(best_dist_um, d);
            if (d <= radius_um + 1e-6) {
                ++cm.stitching_vias_within_radius;
            }
        }
        if (std::isfinite(best_dist_um)) {
            cm.nearest_stitch_via_mm = best_dist_um / 1000.0;
        }
        cm.meets_minimum = (cm.stitching_vias_within_radius >= std::max(1, min_vias_per_connector));
        if (cm.meets_minimum) ++metrics.connectors_with_stitching;
        else ++metrics.connectors_missing_stitching;
        ++metrics.total_connectors;
        metrics.connectors.push_back(std::move(cm));
    }

    return metrics;
}

// ---------------------------------------------------------------------------
// 9. Input/output board SHA-256 integrity checks for verdict reports
// ---------------------------------------------------------------------------

std::string compute_board_digest_sha256(std::string_view board_bytes) {
    return input_sha256(board_bytes);
}

BoardIntegrityCheckResult verify_board_digest_match(
    std::string_view expected_sha256,
    std::string_view current_board_bytes) {
    BoardIntegrityCheckResult res;
    res.expected_sha256 = to_lower_ascii(trim_ascii(expected_sha256));
    res.actual_sha256 = compute_board_digest_sha256(current_board_bytes);
    res.matches = (!res.expected_sha256.empty() && res.expected_sha256 == res.actual_sha256);
    if (!res.matches) {
        res.code = "verdict.board_digest_mismatch";
        res.detail = "board SHA-256 digest mismatch: expected '" + res.expected_sha256 +
                     "', got '" + res.actual_sha256 + "'";
    }
    return res;
}

// ---------------------------------------------------------------------------
// 10. Wide power-net fallback retry (keep better result, report narrow nets)
// ---------------------------------------------------------------------------

RouteResult route_with_power_width_fallback(
    const Board& board,
    const RouterOptions& opt) {
    RouterOptions wide_opt = opt;
    wide_opt.power_width_fallback = false;

    RouteResult wide_res = route_board(board, wide_opt);
    wide_res.power_width_fallback.enabled = true;

    const double default_width = board.default_width > 0.0 ? board.default_width : 200.0;

    struct CandidateNet {
        int net_idx = -1;
        std::string name;
        double wide_width_um = 0.0;
        double fallback_width_um = 0.0;
        int conns_before = 0;
        int total_conns = 0;
    };
    std::vector<CandidateNet> candidates;

    std::set<std::string> current_sized_nets;
    for (const auto& nc : opt.net_currents) {
        current_sized_nets.insert(nc.net);
    }

    for (std::size_t i = 0; i < board.nets.size() && i < wide_res.nets.size(); ++i) {
        const auto& nr = wide_res.nets[i];
        if (nr.connections_routed >= nr.connections) continue;
        const int ni = static_cast<int>(i);
        const Net& net = board.nets[i];
        const bool is_power =
            (classify_power_rail(board, ni) != PowerRailKind::None) ||
            (current_sized_nets.find(net.name) != current_sized_nets.end());
        if (!is_power) continue;

        const double class_w = net.width > 0.0 ? net.width : default_width;
        double effective_w = class_w;
        for (const auto& cs_entry : wide_res.current_sizing.entries) {
            if (cs_entry.net == net.name && cs_entry.required_width_um > effective_w) {
                effective_w = cs_entry.required_width_um;
            }
        }

        double fallback_w = (effective_w > class_w + 1e-3) ? class_w : default_width;
        if (net.min_width > 0.0) {
            fallback_w = std::max(fallback_w, net.min_width);
        }
        if (effective_w > fallback_w + 1e-3 && fallback_w > 0.0) {
            candidates.push_back({ni, net.name, effective_w, fallback_w, nr.connections_routed, nr.connections});
        }
    }

    if (candidates.empty() || wide_res.stopped_early || detail::router_time_expired(opt)) {
        if (!candidates.empty() && !wide_res.stopped_early && detail::router_time_expired(opt)) {
            wide_res.stopped_early = true;
            if (wide_res.time_limit_phase.empty()) wide_res.time_limit_phase = "power width fallback";
        }
        return wide_res;
    }

    Board fallback_board = board;
    RouterOptions fallback_opt = wide_opt;
    std::set<std::string> retry_names;
    for (const auto& c : candidates) {
        retry_names.insert(c.name);
        Net& fn = fallback_board.nets[static_cast<std::size_t>(c.net_idx)];
        fn.width = c.fallback_width_um;
    }
    fallback_opt.net_currents.erase(
        std::remove_if(fallback_opt.net_currents.begin(), fallback_opt.net_currents.end(),
                       [&](const NetCurrentSpec& s) {
                           return retry_names.find(s.net) != retry_names.end();
                       }),
        fallback_opt.net_currents.end());

    RouteResult narrow_res = route_board(fallback_board, fallback_opt);

    const std::size_t wide_drc = verify_routes(board, wide_res, wide_opt).size();
    const std::size_t narrow_drc = verify_routes(fallback_board, narrow_res, fallback_opt).size();

    auto total_routed = [](const RouteResult& r) {
        int sum = 0;
        for (const auto& nr : r.nets) sum += nr.connections_routed;
        return sum;
    };
    const int wide_routed = total_routed(wide_res);
    const int narrow_routed = total_routed(narrow_res);

    const bool keep_narrow =
        (narrow_drc <= wide_drc) &&
        ((narrow_routed > wide_routed) || (narrow_routed == wide_routed && narrow_drc < wide_drc));

    RouteResult::PowerWidthFallbackReport fb;
    fb.enabled = true;
    fb.nets_tried = static_cast<int>(candidates.size());

    for (const auto& c : candidates) {
        RouteResult::PowerWidthFallbackEntry entry;
        entry.net_name = c.name;
        entry.wide_width_um = c.wide_width_um;
        entry.fallback_width_um = c.fallback_width_um;
        entry.connections_before = c.conns_before;
        entry.total_connections = c.total_conns;
        entry.connections_after =
            (static_cast<std::size_t>(c.net_idx) < narrow_res.nets.size())
                ? narrow_res.nets[static_cast<std::size_t>(c.net_idx)].connections_routed
                : c.conns_before;
        entry.kept_narrow = keep_narrow;
        if (keep_narrow) {
            ++fb.nets_left_narrow;
            fb.connections_recovered += std::max(0, entry.connections_after - entry.connections_before);
            fb.narrow_nets.push_back(c.name);
            entry.reason = "kept netclass fallback width after recovering connections with no DRC regression";
        } else if (narrow_drc > wide_drc) {
            entry.reason = "reverted to wide width: fallback pass increased DRC violations";
        } else {
            entry.reason = "reverted to wide width: fallback pass did not improve routed connections";
        }
        fb.entries.push_back(std::move(entry));
    }
    std::sort(fb.narrow_nets.begin(), fb.narrow_nets.end());

    if (keep_narrow) {
        narrow_res.power_width_fallback = std::move(fb);
        return narrow_res;
    }
    wide_res.power_width_fallback = std::move(fb);
    return wide_res;
}

}  // namespace kr
