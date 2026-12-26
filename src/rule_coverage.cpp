// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#include "kr/rule_coverage.hpp"

#include <algorithm>
#include <cstdio>
#include <iomanip>
#include <locale>
#include <map>
#include <set>
#include <sstream>
#include <stdexcept>
#include <string>
#include <utility>
#include <vector>

#include "kr/board.hpp"
#include "kr/dru_rules.hpp"
#include "kr/kicad_rule_support.hpp"
#include "name_hint.hpp"

namespace kr {

namespace {

std::string json_escape(std::string_view s) {
    std::string out;
    out.reserve(s.size() + 2);
    out.push_back('"');
    for (unsigned char c : s) {
        switch (c) {
            case '"': out += "\\\""; break;
            case '\\': out += "\\\\"; break;
            case '\b': out += "\\b"; break;
            case '\f': out += "\\f"; break;
            case '\n': out += "\\n"; break;
            case '\r': out += "\\r"; break;
            case '\t': out += "\\t"; break;
            default:
                if (c < 0x20) {
                    char buf[8];
                    std::snprintf(buf, sizeof(buf), "\\u%04x", static_cast<unsigned>(c));
                    out += buf;
                } else {
                    out.push_back(static_cast<char>(c));
                }
                break;
        }
    }
    out.push_back('"');
    return out;
}

void write_string_array_json(std::ostringstream& o, const std::vector<std::string>& items) {
    o << "[";
    for (std::size_t i = 0; i < items.size(); ++i) {
        if (i) o << ",";
        o << json_escape(items[i]);
    }
    o << "]";
}

void write_size_array_json(std::ostringstream& o, const std::vector<std::size_t>& items) {
    o << "[";
    for (std::size_t i = 0; i < items.size(); ++i) {
        if (i) o << ",";
        o << items[i];
    }
    o << "]";
}

std::string join_strings(const std::vector<std::string>& items, std::string_view sep) {
    std::string out;
    for (std::size_t i = 0; i < items.size(); ++i) {
        if (i) out += sep;
        out += items[i];
    }
    return out;
}

std::vector<std::string> collect_board_nets(const KiCadPcb& pcb) {
    std::set<std::string> unique_nets;
    for (const auto& n : pcb.nets) {
        if (!n.name.empty()) unique_nets.insert(n.name);
    }
    for (const auto& fp : pcb.footprints) {
        for (const auto& pad : fp.pads) {
            if (!pad.net_name.empty()) unique_nets.insert(pad.net_name);
        }
    }
    for (const auto& seg : pcb.segments) {
        if (!seg.net_name.empty()) unique_nets.insert(seg.net_name);
    }
    for (const auto& arc : pcb.arcs) {
        if (!arc.net_name.empty()) unique_nets.insert(arc.net_name);
    }
    for (const auto& via : pcb.vias) {
        if (!via.net_name.empty()) unique_nets.insert(via.net_name);
    }
    for (const auto& zone : pcb.zones) {
        if (!zone.net_name.empty()) unique_nets.insert(zone.net_name);
    }
    return std::vector<std::string>(unique_nets.begin(), unique_nets.end());
}

std::string build_near_match_suffix(const std::vector<std::string>& candidates,
                                    const std::string& reason) {
    if (candidates.empty()) return ".";
    const std::string label = reason.empty() ? std::string("slash near-match") : reason;
    return " (" + label + ": " + join_strings(candidates, ", ") + ").";
}

}  // namespace

const char* dru_selector_kind_name(DruSelectorKind kind) {
    switch (kind) {
        case DruSelectorKind::NetName: return "net_name";
        case DruSelectorKind::NetClass: return "net_class";
        case DruSelectorKind::DiffPair: return "diff_pair";
    }
    return "net_name";
}

namespace {

// Project assignments use exact net names. Only patterns and selectors accept wildcards.
std::vector<std::string> slash_candidates(std::string_view pattern,
                                          const std::vector<std::string>& board_nets,
                                          std::string* out_reason, bool literal) {
    const auto matches = [literal](const std::string& name, const std::string& net) {
        return literal ? name == net : glob_match(name, net);
    };
    if (out_reason) out_reason->clear();
    if (pattern.empty() || board_nets.empty()) return {};

    const bool starts_with_slash = (pattern.front() == '/');
    const std::string prepended = starts_with_slash ? std::string{} : ("/" + std::string(pattern));
    const std::string stripped = starts_with_slash ? std::string(pattern.substr(1)) : std::string{};
    const std::string leaf_pattern =
        (starts_with_slash && stripped.find('/') == std::string::npos) ? stripped : std::string(pattern);
    const bool check_leaf = !leaf_pattern.empty() && leaf_pattern.find('/') == std::string::npos;

    std::set<std::string> candidates;
    bool hit_prepend = false;
    bool hit_strip = false;
    bool hit_leaf_only = false;

    for (const auto& net : board_nets) {
        if (net.empty()) continue;
        bool matched_direct_slash = false;
        if (!prepended.empty() && matches(prepended, net)) {
            candidates.insert(net);
            hit_prepend = true;
            matched_direct_slash = true;
        }
        if (!stripped.empty() && matches(stripped, net)) {
            candidates.insert(net);
            hit_strip = true;
            matched_direct_slash = true;
        }
        if (check_leaf) {
            const std::size_t slash = net.rfind('/');
            if (slash != std::string::npos && slash + 1 < net.size()) {
                const std::string leaf = net.substr(slash + 1);
                if (matches(leaf_pattern, leaf)) {
                    candidates.insert(net);
                    if (!matched_direct_slash) hit_leaf_only = true;
                }
            }
        }
    }

    if (out_reason && !candidates.empty()) {
        std::vector<std::string> parts;
        if (hit_prepend) parts.push_back("missing leading '/'");
        if (hit_strip) parts.push_back("extra leading '/'");
        if (hit_leaf_only) parts.push_back("hierarchical leaf match");
        *out_reason = join_strings(parts, " or ");
    }
    return std::vector<std::string>(candidates.begin(), candidates.end());
}

}  // namespace

std::vector<std::string> find_slash_near_matches(std::string_view pattern,
                                                 const std::vector<std::string>& board_nets,
                                                 std::string* out_reason) {
    return slash_candidates(pattern, board_nets, out_reason, false);
}

RuleCoverageReport analyze_rule_coverage(const KiCadPcb& pcb,
                                         const KiCadDesignRules& rules,
                                         std::string_view raw_dru_text) {
    RuleCoverageReport report;
    const std::vector<std::string> board_nets = collect_board_nets(pcb);
    report.board_net_count = board_nets.size();

    // 1. Resolve net classes per board net using KiCadDesignRules semantics.
    std::map<std::string, std::vector<std::string>> resolved_classes_by_net;
    std::map<std::string, std::set<std::string>> nets_by_class;
    for (const auto& net : board_nets) {
        auto classes = rules.net_classes_for_net(net);
        if (classes.empty()) classes.push_back("Default");
        for (const auto& cls : classes) {
            nets_by_class[cls].insert(net);
        }
        resolved_classes_by_net[net] = std::move(classes);
    }

    // 2. Analyze .kicad_pro netclass_patterns in declaration order.
    std::map<std::string, std::vector<std::size_t>> prior_pattern_matches;
    std::map<std::string, std::set<std::string>> pattern_near_matches_by_class;

    report.netclass_patterns.reserve(rules.netclass_patterns.size());
    for (std::size_t i = 0; i < rules.netclass_patterns.size(); ++i) {
        const auto& pat = rules.netclass_patterns[i];
        NetClassPatternCoverage entry;
        entry.index = i;
        entry.pattern = pat.pattern;
        entry.netclass = pat.netclass;
        entry.class_declared = (pat.netclass == "Default") || (rules.find_net_class(pat.netclass) != nullptr);

        for (const auto& net : board_nets) {
            if (glob_match(pat.pattern, net)) {
                entry.matched_nets.push_back(net);
            }
        }
        entry.matched_net_count = entry.matched_nets.size();

        if (entry.matched_nets.empty()) {
            entry.near_match_candidates =
                find_slash_near_matches(pat.pattern, board_nets, &entry.near_match_reason);
            for (const auto& cand : entry.near_match_candidates) {
                pattern_near_matches_by_class[pat.netclass].insert(cand);
            }
            ++report.unmatched_netclass_pattern_count;
            RuleCoverageDiagnostic diag;
            diag.code = "preflight.unmatched-netclass-pattern";
            diag.severity = "error";
            diag.object = pat.pattern;
            diag.message = "Net-class pattern '" + pat.pattern + "' for class '" + pat.netclass +
                           "' matches 0 board nets" +
                           build_near_match_suffix(entry.near_match_candidates, entry.near_match_reason);
            diag.candidate_nets = entry.near_match_candidates;
            report.diagnostics.push_back(std::move(diag));
        } else {
            std::set<std::size_t> shadow_sources;
            for (const auto& net : entry.matched_nets) {
                auto it = prior_pattern_matches.find(net);
                if (it == prior_pattern_matches.end()) {
                    ++entry.newly_matched_net_count;
                } else {
                    for (std::size_t prev_idx : it->second) shadow_sources.insert(prev_idx);
                }
            }
            if (entry.newly_matched_net_count == 0) {
                entry.shadowed = true;
                entry.shadowed_by_indices.assign(shadow_sources.begin(), shadow_sources.end());
                for (std::size_t prev_idx : entry.shadowed_by_indices) {
                    entry.shadowed_by_patterns.push_back(rules.netclass_patterns[prev_idx].pattern);
                }
                report.shadowed_pattern_indices.push_back(i);
                ++report.shadowed_pattern_count;

                std::vector<std::string> quoted_sources;
                quoted_sources.reserve(entry.shadowed_by_patterns.size());
                for (const auto& sp : entry.shadowed_by_patterns) {
                    quoted_sources.push_back("'" + sp + "'");
                }
                RuleCoverageDiagnostic diag;
                diag.code = "rule_coverage.shadowed-netclass-pattern";
                diag.severity = "warning";
                diag.object = pat.pattern;
                diag.message = "Net-class pattern '" + pat.pattern + "' for class '" + pat.netclass +
                               "' is shadowed by earlier pattern(s): " + join_strings(quoted_sources, ", ") + ".";
                report.diagnostics.push_back(std::move(diag));
            }
            for (const auto& net : entry.matched_nets) {
                prior_pattern_matches[net].push_back(i);
            }
        }
        report.netclass_patterns.push_back(std::move(entry));
    }

    // 3. Analyze explicit .kicad_pro netclass_assignments (sorted deterministically by net name).
    std::vector<std::pair<std::string, std::vector<std::string>>> sorted_assignments = rules.netclass_assignments;
    std::sort(sorted_assignments.begin(), sorted_assignments.end(),
              [](const auto& a, const auto& b) { return a.first < b.first; });
    for (const auto& [net_name, classes] : sorted_assignments) {
        NetClassAssignmentCoverage entry;
        entry.net_name = net_name;
        entry.netclasses = classes;
        std::sort(entry.netclasses.begin(), entry.netclasses.end());
        entry.netclasses.erase(std::unique(entry.netclasses.begin(), entry.netclasses.end()),
                               entry.netclasses.end());
        entry.matched = std::binary_search(board_nets.begin(), board_nets.end(), net_name);
        if (!entry.matched) {
            entry.near_match_candidates =
                slash_candidates(net_name, board_nets, &entry.near_match_reason, true);
            for (const auto& cls : entry.netclasses) {
                for (const auto& cand : entry.near_match_candidates) {
                    pattern_near_matches_by_class[cls].insert(cand);
                }
            }
            ++report.unmatched_netclass_assignment_count;
            RuleCoverageDiagnostic diag;
            diag.code = "preflight.unmatched-netclass-pattern";
            diag.severity = "error";
            diag.object = net_name;
            diag.message = "Net-class assignment for net '" + net_name + "' matches 0 board nets" +
                           build_near_match_suffix(entry.near_match_candidates, entry.near_match_reason);
            diag.candidate_nets = entry.near_match_candidates;
            report.diagnostics.push_back(std::move(diag));
        }
        report.netclass_assignments.push_back(std::move(entry));
    }

    // 4. Summarize declared net classes and identify unused non-Default classes.
    std::set<std::string> seen_classes;
    std::vector<std::string> declared_names;
    for (const auto& nc : rules.net_classes) {
        if (!nc.name.empty() && seen_classes.insert(nc.name).second) {
            declared_names.push_back(nc.name);
        }
    }
    std::sort(declared_names.begin(), declared_names.end());
    for (const auto& cls_name : declared_names) {
        NetClassUsageSummary summary;
        summary.name = cls_name;
        summary.is_default = (cls_name == "Default");
        auto it = nets_by_class.find(cls_name);
        if (it != nets_by_class.end()) {
            summary.matched_nets.assign(it->second.begin(), it->second.end());
            summary.matched_net_count = summary.matched_nets.size();
        }
        if (!summary.is_default && summary.matched_net_count == 0) {
            report.unused_net_classes.push_back(cls_name);
            ++report.unused_net_class_count;
            RuleCoverageDiagnostic diag;
            diag.code = "rule_coverage.unused-net-class";
            diag.severity = "warning";
            diag.object = cls_name;
            diag.message = "Declared net class '" + cls_name + "' matches 0 board nets.";
            report.diagnostics.push_back(std::move(diag));
        }
        report.net_classes.push_back(std::move(summary));
    }

    // 5. Analyze .kicad_dru custom-rule net, net-class, and diff-pair selectors.
    std::vector<DruRule> dru_rules;
    if (!raw_dru_text.empty()) {
        std::vector<std::string> parse_warnings;
        std::vector<std::string> parse_errors;
        dru_rules = parse_dru_rules(raw_dru_text, &parse_warnings, &parse_errors);
    } else if (!rules.custom_rules.empty()) {
        dru_rules = convert_kicad_dru_rules(rules.custom_rules);
    }

    std::map<std::string, std::string> diff_pair_name_by_net;
    if (!dru_rules.empty()) {
        auto register_pair = [&](const DiffPairIntent& dp) {
            if (!dp.net_p.empty()) diff_pair_name_by_net[dp.net_p] = dp.name;
            if (!dp.net_n.empty()) diff_pair_name_by_net[dp.net_n] = dp.name;
        };
        for (const auto& dp : discover_diff_pairs_by_name(pcb)) register_pair(dp);
        for (const auto& dp : read_pair_intents_from_pcb(pcb, nullptr)) register_pair(dp);
    }

    for (const auto& dru_rule : dru_rules) {
        const auto selectors = extract_dru_condition_net_selectors(dru_rule.condition);
        for (const auto& sel : selectors) {
            DruSelectorCoverage cov;
            // The parser may skip a rule with an invalid layer. Keep the index in the source file.
            cov.rule_index = static_cast<std::size_t>(dru_rule.source_order);
            cov.rule_name = dru_rule.name;
            cov.side = sel.side;
            cov.negated = sel.negated;
            cov.pattern = sel.pattern;
            cov.expression = sel.expression;

            if (sel.kind == DruConditionNetSelector::Kind::NetName) {
                cov.kind = DruSelectorKind::NetName;
                for (const auto& net : board_nets) {
                    if (glob_match(sel.pattern, net)) cov.matched_nets.push_back(net);
                }
                cov.matched_net_count = cov.matched_nets.size();
                if (cov.matched_nets.empty()) {
                    cov.near_match_candidates =
                        find_slash_near_matches(sel.pattern, board_nets, &cov.near_match_reason);
                }
            } else if (sel.kind == DruConditionNetSelector::Kind::NetClass) {
                cov.kind = DruSelectorKind::NetClass;
                for (const auto& net : board_nets) {
                    const auto& classes = resolved_classes_by_net[net];
                    bool hit = false;
                    for (const auto& cls : classes) {
                        if (class_matches(sel.pattern, cls)) {
                            hit = true;
                            break;
                        }
                    }
                    if (hit) cov.matched_nets.push_back(net);
                }
                cov.matched_net_count = cov.matched_nets.size();
                if (cov.matched_nets.empty()) {
                    std::set<std::string> class_cands;
                    for (const auto& [cls_name, cands] : pattern_near_matches_by_class) {
                        if (class_matches(sel.pattern, cls_name)) {
                            class_cands.insert(cands.begin(), cands.end());
                        }
                    }
                    if (!class_cands.empty()) {
                        cov.near_match_candidates.assign(class_cands.begin(), class_cands.end());
                        cov.near_match_reason = "class pattern slash near-match";
                    }
                }
            } else {
                cov.kind = DruSelectorKind::DiffPair;
                std::vector<std::string> dp_nets;
                std::vector<std::string> dp_pair_names;
                for (const auto& net : board_nets) {
                    auto it = diff_pair_name_by_net.find(net);
                    if (it == diff_pair_name_by_net.end()) continue;
                    dp_nets.push_back(net);
                    if (!it->second.empty()) dp_pair_names.push_back(it->second);
                    const bool m = (sel.pattern.empty() || sel.pattern == "*") ||
                                   (!it->second.empty() && glob_match(sel.pattern, it->second)) ||
                                   glob_match(sel.pattern, net);
                    if (m) cov.matched_nets.push_back(net);
                }
                cov.matched_net_count = cov.matched_nets.size();
                if (cov.matched_nets.empty() && !dp_nets.empty()) {
                    std::set<std::string> cands;
                    std::string r_net;
                    for (const auto& n : find_slash_near_matches(sel.pattern, dp_nets, &r_net)) {
                        cands.insert(n);
                    }
                    std::sort(dp_pair_names.begin(), dp_pair_names.end());
                    dp_pair_names.erase(std::unique(dp_pair_names.begin(), dp_pair_names.end()),
                                        dp_pair_names.end());
                    std::string r_pair;
                    for (const auto& pname : find_slash_near_matches(sel.pattern, dp_pair_names, &r_pair)) {
                        for (const auto& net : dp_nets) {
                            if (diff_pair_name_by_net[net] == pname) cands.insert(net);
                        }
                    }
                    cov.near_match_candidates.assign(cands.begin(), cands.end());
                    cov.near_match_reason = !r_pair.empty() ? r_pair : r_net;
                }
            }

            if (cov.matched_net_count == 0) {
                ++report.unmatched_dru_selector_count;
                RuleCoverageDiagnostic diag;
                diag.code = "preflight.unmatched-dru-selector";
                diag.severity = "error";
                diag.object = dru_rule.name.empty() ? cov.expression : (dru_rule.name + ": " + cov.expression);
                diag.message = "DRU rule '" + dru_rule.name + "' selector '" + cov.expression +
                               "' matches 0 board nets" +
                               build_near_match_suffix(cov.near_match_candidates, cov.near_match_reason);
                diag.candidate_nets = cov.near_match_candidates;
                report.diagnostics.push_back(std::move(diag));
            }
            report.dru_selectors.push_back(std::move(cov));
        }
    }

    // 6. Report footprint-level and pad-level clearance overrides that a standard Specctra DSN cannot carry (item 235).
    auto format_mm = [](double um) {
        char buf[64];
        std::snprintf(buf, sizeof(buf), "%.6f", um / 1000.0);
        std::string s(buf);
        if (s.find('.') != std::string::npos) {
            while (!s.empty() && s.back() == '0') s.pop_back();
            if (!s.empty() && s.back() == '.') s.pop_back();
        }
        return s;
    };
    for (const auto& fp : pcb.footprints) {
        const std::string ref =
            fp.reference.empty() ? ("footprint " + std::to_string(fp.top_level_index)) : fp.reference;
        if (fp.clearance_um && *fp.clearance_um > 0.0) {
            report.dsn_clearance_overrides.push_back({"footprint", ref, {}, {}, *fp.clearance_um});
            ++report.dsn_clearance_override_count;
            RuleCoverageDiagnostic diag;
            diag.code = "preflight.dsn-clearance-override";
            diag.severity = "warning";
            diag.object = ref;
            diag.message = "Footprint '" + ref + "' has a clearance override (" + format_mm(*fp.clearance_um) +
                           " mm) that a standard Specctra DSN cannot carry. Supply --pcb-in or export HR_PAD_V1 records.";
            report.diagnostics.push_back(std::move(diag));
        }
        for (const auto& pad : fp.pads) {
            if (pad.clearance_um && *pad.clearance_um > 0.0) {
                const std::string pin = pad.pad_number.empty() ? ref : (ref + "." + pad.pad_number);
                report.dsn_clearance_overrides.push_back({"pad", ref, pad.pad_number, pad.uuid, *pad.clearance_um});
                ++report.dsn_clearance_override_count;
                RuleCoverageDiagnostic diag;
                diag.code = "preflight.dsn-clearance-override";
                diag.severity = "warning";
                diag.object = pin;
                diag.message = "Pad '" + pin + "' has a clearance override (" + format_mm(*pad.clearance_um) +
                               " mm) that a standard Specctra DSN cannot carry. Supply --pcb-in or export HR_PAD_V1 records.";
                report.diagnostics.push_back(std::move(diag));
            }
        }
    }

    return report;
}

std::string format_rule_coverage_json(const RuleCoverageReport& report) {
    std::ostringstream o;
    o.imbue(std::locale::classic());
    o << "{";
    o << "\"board_net_count\":" << report.board_net_count << ",";

    o << "\"diagnostics\":[";
    for (std::size_t i = 0; i < report.diagnostics.size(); ++i) {
        const auto& d = report.diagnostics[i];
        if (i) o << ",";
        o << "{\"candidate_nets\":";
        write_string_array_json(o, d.candidate_nets);
        o << ",\"code\":" << json_escape(d.code)
          << ",\"message\":" << json_escape(d.message)
          << ",\"object\":" << json_escape(d.object)
          << ",\"severity\":" << json_escape(d.severity)
          << "}";
    }
    o << "],";

    o << "\"dru_selectors\":[";
    for (std::size_t i = 0; i < report.dru_selectors.size(); ++i) {
        const auto& s = report.dru_selectors[i];
        if (i) o << ",";
        o << "{\"expression\":" << json_escape(s.expression)
          << ",\"kind\":" << json_escape(dru_selector_kind_name(s.kind))
          << ",\"matched_net_count\":" << s.matched_net_count
          << ",\"matched_nets\":";
        write_string_array_json(o, s.matched_nets);
        o << ",\"near_match_candidates\":";
        write_string_array_json(o, s.near_match_candidates);
        o << ",\"near_match_reason\":"
          << (s.near_match_reason.empty() ? "null" : json_escape(s.near_match_reason))
          << ",\"negated\":" << (s.negated ? "true" : "false")
          << ",\"pattern\":" << json_escape(s.pattern)
          << ",\"rule_index\":" << s.rule_index
          << ",\"rule_name\":" << json_escape(s.rule_name)
          << ",\"side\":" << json_escape(s.side)
          << "}";
    }
    o << "],";

    o << "\"dsn_clearance_override_count\":" << report.dsn_clearance_override_count << ",";
    o << "\"dsn_clearance_overrides\":[";
    for (std::size_t i = 0; i < report.dsn_clearance_overrides.size(); ++i) {
        const auto& ov = report.dsn_clearance_overrides[i];
        if (i) o << ",";
        o << "{\"clearance_um\":" << ov.clearance_um
          << ",\"footprint_ref\":" << json_escape(ov.footprint_ref)
          << ",\"pad_number\":" << json_escape(ov.pad_number)
          << ",\"pad_uuid\":" << json_escape(ov.pad_uuid)
          << ",\"scope\":" << json_escape(ov.scope)
          << "}";
    }
    o << "],";

    o << "\"net_classes\":[";
    for (std::size_t i = 0; i < report.net_classes.size(); ++i) {
        const auto& c = report.net_classes[i];
        if (i) o << ",";
        o << "{\"is_default\":" << (c.is_default ? "true" : "false")
          << ",\"matched_net_count\":" << c.matched_net_count
          << ",\"matched_nets\":";
        write_string_array_json(o, c.matched_nets);
        o << ",\"name\":" << json_escape(c.name)
          << "}";
    }
    o << "],";

    o << "\"netclass_assignments\":[";
    for (std::size_t i = 0; i < report.netclass_assignments.size(); ++i) {
        const auto& a = report.netclass_assignments[i];
        if (i) o << ",";
        o << "{\"matched\":" << (a.matched ? "true" : "false")
          << ",\"near_match_candidates\":";
        write_string_array_json(o, a.near_match_candidates);
        o << ",\"near_match_reason\":"
          << (a.near_match_reason.empty() ? "null" : json_escape(a.near_match_reason))
          << ",\"net_name\":" << json_escape(a.net_name)
          << ",\"netclasses\":";
        write_string_array_json(o, a.netclasses);
        o << "}";
    }
    o << "],";

    o << "\"netclass_patterns\":[";
    for (std::size_t i = 0; i < report.netclass_patterns.size(); ++i) {
        const auto& p = report.netclass_patterns[i];
        if (i) o << ",";
        o << "{\"class_declared\":" << (p.class_declared ? "true" : "false")
          << ",\"index\":" << p.index
          << ",\"matched_net_count\":" << p.matched_net_count
          << ",\"matched_nets\":";
        write_string_array_json(o, p.matched_nets);
        o << ",\"near_match_candidates\":";
        write_string_array_json(o, p.near_match_candidates);
        o << ",\"near_match_reason\":"
          << (p.near_match_reason.empty() ? "null" : json_escape(p.near_match_reason))
          << ",\"netclass\":" << json_escape(p.netclass)
          << ",\"newly_matched_net_count\":" << p.newly_matched_net_count
          << ",\"pattern\":" << json_escape(p.pattern)
          << ",\"shadowed\":" << (p.shadowed ? "true" : "false")
          << ",\"shadowed_by_indices\":";
        write_size_array_json(o, p.shadowed_by_indices);
        o << ",\"shadowed_by_patterns\":";
        write_string_array_json(o, p.shadowed_by_patterns);
        o << "}";
    }
    o << "],";

    o << "\"schema_version\":" << report.schema_version << ",";
    o << "\"shadowed_pattern_count\":" << report.shadowed_pattern_count << ",";
    o << "\"shadowed_pattern_indices\":";
    write_size_array_json(o, report.shadowed_pattern_indices);
    o << ",";
    o << "\"unmatched_dru_selector_count\":" << report.unmatched_dru_selector_count << ",";
    o << "\"unmatched_netclass_assignment_count\":" << report.unmatched_netclass_assignment_count << ",";
    o << "\"unmatched_netclass_pattern_count\":" << report.unmatched_netclass_pattern_count << ",";
    o << "\"unused_net_class_count\":" << report.unused_net_class_count << ",";
    o << "\"unused_net_classes\":";
    write_string_array_json(o, report.unused_net_classes);
    o << "}";
    return o.str();
}

namespace {

std::string format_mm_value(double um) {
    std::ostringstream ss;
    ss.imbue(std::locale::classic());
    ss << (um / 1000.0);
    return ss.str();
}

std::string normalize_class_label(const std::string& raw) {
    return (raw.empty() || raw == "kicad_default") ? std::string("Default") : raw;
}

std::string trim_ws(std::string_view s) {
    const std::size_t first = s.find_first_not_of(" \t\r\n");
    if (first == std::string_view::npos) return {};
    const std::size_t last = s.find_last_not_of(" \t\r\n");
    return std::string(s.substr(first, last - first + 1));
}

bool single_simple_selector(std::string_view condition, DruConditionNetSelector& out) {
    const std::string trimmed = trim_ws(condition);
    if (trimmed.empty()) return false;
    if (trimmed.find("&&") != std::string::npos || trimmed.find("||") != std::string::npos ||
        trimmed.find('!') != std::string::npos)
        return false;
    const auto selectors = extract_dru_condition_net_selectors(trimmed);
    if (selectors.size() != 1) return false;
    const auto& sel = selectors.front();
    if (sel.negated) return false;
    if (sel.kind != DruConditionNetSelector::Kind::NetName &&
        sel.kind != DruConditionNetSelector::Kind::NetClass)
        return false;
    if (sel.side != "A") return false;
    // Require the whole condition (outside optional outer parentheses) to be just this selector.
    std::string inner = trimmed;
    while (inner.size() >= 2 && inner.front() == '(' && inner.back() == ')') {
        inner = trim_ws(std::string_view(inner).substr(1, inner.size() - 2));
    }
    if (inner != trim_ws(sel.expression)) return false;
    out = sel;
    return true;
}

std::string format_min_conflict_message(const NetClassMinimumConflict& c) {
    std::string msg = "net class '" + c.net_class + "': the " + c.parameter + " of " +
                      format_mm_value(c.class_value_um) + " mm is smaller than the ";
    if (c.board_rule_key == "min_through_hole_diameter") {
        msg += "minimum hole of the project, ";
    } else {
        msg += "board minimum of the project, ";
    }
    msg += format_mm_value(c.board_min_um) + " mm (" + c.board_rule_key + "); router uses " +
           format_mm_value(c.in_use_um) + " mm";
    if (c.board_rule_key == "min_through_hole_diameter" && c.in_use_um + 1e-3 < c.board_min_um) {
        msg += "; KiCad reports each such via";
    }
    return msg;
}

}  // namespace

std::vector<NetClassMinimumConflict> find_net_class_below_minimum(const Board& board,
                                                                  const KiCadDesignRules& rules,
                                                                  const RouterOptions& opt) {
    constexpr double kEpsUm = 1e-3;  // 1 nm: avoids false hits from IEEE-754 decimal rounding
    const double min_w = rules.board_rules.min_track_width_um.value_or(0.0);
    const double min_c = rules.board_rules.min_clearance_um.value_or(0.0);
    const double min_vd = rules.board_rules.min_via_diameter_um.value_or(0.0);
    const double min_vdr = rules.board_rules.min_via_drill_um.value_or(0.0);

    // Track the smallest active value on the board per normalized class name.
    struct BoardClassVals {
        double width = 0.0;
        double clearance = 0.0;
        double via_dia = 0.0;
        double via_drill = 0.0;
        bool has_width = false;
        bool has_clearance = false;
        bool has_via_dia = false;
        bool has_via_drill = false;
    };
    std::map<std::string, BoardClassVals> board_vals;
    auto update_min = [](double& dst, bool& has, double val) {
        if (!(val > 0.0)) return;
        if (!has || val < dst) {
            dst = val;
            has = true;
        }
    };
    for (const Net& net : board.nets) {
        const std::string cname = normalize_class_label(net.class_name);
        BoardClassVals& bv = board_vals[cname];
        const double w_use = net.width > 0.0 ? net.width : board.default_width;
        const double c_raw = net.clearance > 0.0 ? net.clearance : board.default_clearance;
        const double c_use = std::max(c_raw, opt.min_clearance_um);
        update_min(bv.width, bv.has_width, w_use);
        update_min(bv.clearance, bv.has_clearance, c_use);
        if (net.via >= 0 && static_cast<std::size_t>(net.via) < board.vias.size()) {
            const ViaPadstack& vp = board.vias[static_cast<std::size_t>(net.via)];
            update_min(bv.via_dia, bv.has_via_dia, vp.diameter);
            update_min(bv.via_drill, bv.has_via_drill, vp.drill);
        }
    }

    // Order deterministically by (class_name, parameter_rank).
    std::map<std::pair<std::string, int>, NetClassMinimumConflict> found;
    auto record = [&](const std::string& cname, int rank, const char* param, const char* key,
                      double class_um, double board_min_um, double in_use_um) {
        if (!(board_min_um > 0.0) || !(class_um > 0.0) || !(class_um + kEpsUm < board_min_um)) return;
        const std::pair<std::string, int> id{cname, rank};
        if (found.count(id)) return;
        NetClassMinimumConflict c;
        c.net_class = cname;
        c.parameter = param;
        c.board_rule_key = key;
        c.class_value_um = class_um;
        c.board_min_um = board_min_um;
        c.in_use_um = in_use_um > 0.0 ? in_use_um : class_um;
        c.message = format_min_conflict_message(c);
        found.emplace(id, std::move(c));
    };

    // 1. Check declared project net classes first, reporting the router's actual value in use.
    for (const KiCadNetClass& nc : rules.net_classes) {
        const std::string cname = normalize_class_label(nc.name);
        const auto it = board_vals.find(cname);
        const BoardClassVals* bv = (it != board_vals.end()) ? &it->second : nullptr;
        if (nc.track_width_um) {
            const double in_use = (bv && bv->has_width) ? bv->width : *nc.track_width_um;
            record(cname, 0, "track width", "min_track_width", *nc.track_width_um, min_w, in_use);
        }
        if (nc.clearance_um) {
            const double in_use =
                (bv && bv->has_clearance) ? bv->clearance : std::max(*nc.clearance_um, opt.min_clearance_um);
            record(cname, 1, "clearance", "min_clearance", *nc.clearance_um, min_c, in_use);
        }
        if (nc.via_diameter_um) {
            const double in_use = (bv && bv->has_via_dia) ? bv->via_dia : *nc.via_diameter_um;
            record(cname, 2, "via size", "min_via_diameter", *nc.via_diameter_um, min_vd, in_use);
        }
        if (nc.via_drill_um) {
            const double in_use = (bv && bv->has_via_drill) ? bv->via_drill : *nc.via_drill_um;
            record(cname, 3, "via drill", "min_through_hole_diameter", *nc.via_drill_um, min_vdr, in_use);
        }
    }

    // 2. Also check active board net classes (covers DSNs whose project omits net_settings.classes).
    for (const auto& [cname, bv] : board_vals) {
        if (bv.has_width) record(cname, 0, "track width", "min_track_width", bv.width, min_w, bv.width);
        if (bv.has_clearance) {
            // Check raw DSN clearance against the board minimum, reporting opt-adjusted clearance in use.
            double raw_c = bv.clearance;
            bool has_raw = false;
            for (const Net& net : board.nets) {
                if (normalize_class_label(net.class_name) != cname) continue;
                const double c_raw = net.clearance > 0.0 ? net.clearance : board.default_clearance;
                update_min(raw_c, has_raw, c_raw);
            }
            if (has_raw) record(cname, 1, "clearance", "min_clearance", raw_c, min_c, bv.clearance);
        }
        if (bv.has_via_dia) record(cname, 2, "via size", "min_via_diameter", bv.via_dia, min_vd, bv.via_dia);
        if (bv.has_via_drill) record(cname, 3, "via drill", "min_through_hole_diameter", bv.via_drill, min_vdr, bv.via_drill);
    }

    std::vector<NetClassMinimumConflict> out;
    out.reserve(found.size());
    for (auto& [id, c] : found) {
        (void)id;
        out.push_back(std::move(c));
    }
    return out;
}

std::vector<NetClassMinimumConflict> find_net_class_below_minimum(const KiCadDesignRules& rules) {
    Board empty_board;
    RouterOptions default_opt;
    return find_net_class_below_minimum(empty_board, rules, default_opt);
}

std::vector<std::string> clamp_net_class_minimums(Board& board, KiCadDesignRules& rules) {
    const auto& limits = rules.board_rules;
    const double width = limits.min_track_width_um.value_or(0);
    const double clearance = limits.min_clearance_um.value_or(0);
    const double diameter = limits.min_via_diameter_um.value_or(0);
    const double drill = limits.min_via_drill_um.value_or(0);
    if (width <= 0 && clearance <= 0 && diameter <= 0 && drill <= 0) return {};
    std::set<std::string> notes;
    auto raise = [&](const std::string& cls, const char* field, double& value, double floor) {
        if (floor <= 0 || value >= floor) return;
        if (!valid_length_um(floor)) throw std::invalid_argument(std::string(field) + " exceeds the size limit");
        notes.insert("net class '" + detail::single_line(normalize_class_label(cls)) + "': clamped " +
                     field + " from " + format_mm_value(value) + " mm to " + format_mm_value(floor) + " mm");
        value = floor;
    };
    auto raise_via = [&](const std::string& cls, double& dia, double& hole) {
        const double old_hole = hole;
        raise(cls, "via drill", hole, drill);
        double required = diameter;
        if (hole > old_hole) {
            // Keep copper around the larger hole, even if the project gives no ring width.
            const double ring = limits.min_via_annular_width_um.value_or(0);
            if (ring > 0) required = std::max(required, hole + 2 * ring);
            if (std::max(dia, required) <= hole) {
                if (dia <= old_hole) throw std::invalid_argument("The via drill leaves no copper ring.");
                required = hole + (dia - old_hole);
            }
        }
        raise(cls, "via diameter", dia, required);
    };

    // Native stages use the project classes. The DSN can give different values.
    for (auto& nc : rules.net_classes) {
        if (nc.track_width_um) raise(nc.name, "track width", *nc.track_width_um, width);
        if (nc.clearance_um) raise(nc.name, "clearance", *nc.clearance_um, clearance);
        if (nc.via_diameter_um && nc.via_drill_um) {
            raise_via(nc.name, *nc.via_diameter_um, *nc.via_drill_um);
        } else {
            if (nc.via_diameter_um) raise(nc.name, "via diameter", *nc.via_diameter_um, diameter);
            if (nc.via_drill_um) raise(nc.name, "via drill", *nc.via_drill_um, drill);
        }
    }
    for (auto& net : board.nets) {
        if (width > 0 && net.width <= 0) net.width = board.default_width;
        if (clearance > 0 && net.clearance <= 0) net.clearance = board.default_clearance;
        raise(net.class_name, "track width", net.width, width);
        raise(net.class_name, "clearance", net.clearance, clearance);
        net.min_width = std::max(net.min_width, width);
        if (net.via < 0 || (diameter <= 0 && drill <= 0)) continue;
        // Fixed vias can share this padstack. Give only new vias the new dimensions.
        ViaPadstack via = board.vias.at(net.via);
        raise_via(net.class_name, via.diameter, via.drill);
        if (via.diameter == board.vias[net.via].diameter && via.drill == board.vias[net.via].drill) continue;
        std::ostringstream name;
        name.imbue(std::locale::classic());
        name << "Via[" << via.top << "-" << via.bot << "]_" << std::setprecision(15)
             << via.diameter << ":" << via.drill << "_um";
        via.name = name.str();
        const auto it = std::find_if(board.vias.begin(), board.vias.end(),
                                     [&](const auto& v) { return v.name == via.name; });
        if (it != board.vias.end() && (it->diameter != via.diameter || it->drill != via.drill))
            throw std::invalid_argument("The dimensions of padstack " + via.name + " do not agree with its name.");
        net.via = static_cast<int>(it - board.vias.begin());
        if (it == board.vias.end()) board.vias.push_back(std::move(via));
    }
    board.default_width = std::max(board.default_width, width);
    board.default_clearance = std::max(board.default_clearance, clearance);
    return {notes.begin(), notes.end()};
}

DsnCustomRuleReport analyze_dsn_custom_rules(std::string_view dru_text, const Board& board,
                                             const RouterOptions& opt,
                                             const std::vector<RuleFloor>& floors) {
    DsnCustomRuleReport report;
    if (trim_ws(dru_text).empty()) return report;

    std::vector<std::string> parse_warnings;
    std::vector<std::string> parse_errors;
    std::vector<DruRule> parsed;
    try {
        parsed = parse_dru_rules(dru_text, &parse_warnings, &parse_errors);
    } catch (const std::exception& e) {
        report.file_error = e.what();
        report.messages.push_back("custom rules (.kicad_dru) did not reach the router on the DSN path: " +
                                  report.file_error);
        return report;
    }

    auto push_unreached_name = [&](const std::string& rname) {
        if (rname.empty()) return;
        if (std::find(report.unreached_rule_names.begin(), report.unreached_rule_names.end(), rname) ==
            report.unreached_rule_names.end()) {
            report.unreached_rule_names.push_back(rname);
        }
    };

    // Forward reader diagnostics from Item 374's parser (e.g. assertion, zone_connection, unknown types).
    auto extract_rule_name = [](const std::string& diag) -> std::string {
        const std::string prefix = "rule '";
        if (!diag.starts_with(prefix)) return {};
        const std::size_t end = diag.find('\'', prefix.size());
        return end == std::string::npos ? std::string{} : diag.substr(prefix.size(), end - prefix.size());
    };
    for (const std::string& pe : parse_errors) {
        const std::string rname = extract_rule_name(pe);
        if (!rname.empty()) {
            push_unreached_name(rname);
            ++report.rules_total;
        }
        report.messages.push_back("custom rule did not reach the router on the DSN path (" + pe +
                                  "); pass --pcb-in to apply KiCad custom rules");
    }
    for (const std::string& pw : parse_warnings) {
        if (pw.find("unknown constraint") == std::string::npos) continue;
        const std::string rname = extract_rule_name(pw);
        if (!rname.empty()) {
            push_unreached_name(rname);
            ++report.rules_total;
        }
        report.messages.push_back("custom rule did not reach the router on the DSN path (" + pw + ")");
    }

    constexpr double kEpsUm = 1e-3;
    auto all_board_nets_meet_clearance = [&](double need_um) {
        if (opt.min_clearance_um + kEpsUm >= need_um) return true;
        if (board.nets.empty()) return board.default_clearance + kEpsUm >= need_um;
        for (const Net& net : board.nets) {
            const double c_raw = net.clearance > 0.0 ? net.clearance : board.default_clearance;
            if (std::max(c_raw, opt.min_clearance_um) + kEpsUm < need_um) return false;
        }
        return true;
    };
    auto all_board_nets_meet_width = [&](double need_um) {
        if (board.nets.empty()) return board.default_width + kEpsUm >= need_um;
        for (const Net& net : board.nets) {
            const double w_use = net.width > 0.0 ? net.width : board.default_width;
            if (w_use + kEpsUm < need_um) return false;
        }
        return true;
    };
    auto selector_meets_floor = [&](const DruConditionNetSelector& sel, bool is_width, double need_um) {
        const bool is_cls = (sel.kind == DruConditionNetSelector::Kind::NetClass);
        for (const RuleFloor& f : floors) {
            const bool f_cls = (f.target == RuleFloor::Target::Class);
            if (f_cls != is_cls || f.pattern != sel.pattern) continue;
            const double val = is_width ? f.width : f.clearance;
            if (val + kEpsUm >= need_um) return true;
        }
        bool matched_any = false;
        for (const Net& net : board.nets) {
            const bool hit = is_cls ? class_matches(sel.pattern, net.class_name) : glob_match(sel.pattern, net.name);
            if (!hit) continue;
            matched_any = true;
            if (is_width) {
                const double w_use = net.width > 0.0 ? net.width : board.default_width;
                if (w_use + kEpsUm < need_um) return false;
            } else {
                const double c_raw = net.clearance > 0.0 ? net.clearance : board.default_clearance;
                if (std::max(c_raw, opt.min_clearance_um) + kEpsUm < need_um) return false;
            }
        }
        return matched_any;
    };

    for (const DruRule& rule : parsed) {
        if (rule.severity == "ignore") continue;
        if (rule.constraints.empty()) continue;
        ++report.rules_total;
        const std::string cond = trim_ws(rule.condition);
        DruConditionNetSelector simple_sel;
        const bool has_simple_sel = single_simple_selector(cond, simple_sel);
        const bool has_layer = !rule.layer_filter.empty();

        for (const DruConstraint& c : rule.constraints) {
            DsnCustomRuleStatus st;
            st.rule_name = rule.name;
            st.constraint_type = c.kind;

            const bool has_min = c.min_um.has_value() && *c.min_um > 0.0;
            const bool has_max = c.max_um.has_value();

            if (has_layer) {
                st.dsn_can_carry = false;
                st.reached_router = false;
                st.reason = "layer clause '" + rule.layer_filter + "' cannot be carried on the DSN path";
            } else if (cond.empty() && has_min && !has_max) {
                if (c.kind == "clearance") {
                    st.dsn_can_carry = true;
                    st.reached_router = all_board_nets_meet_clearance(*c.min_um);
                    if (!st.reached_router)
                        st.reason = "the DSN and --min-clearance-um do not meet the " + format_mm_value(*c.min_um) +
                                    " mm minimum";
                } else if (c.kind == "edge_clearance") {
                    st.dsn_can_carry = true;
                    st.reached_router = opt.edge_clearance_um + kEpsUm >= *c.min_um;
                    if (!st.reached_router)
                        st.reason = "--edge-clearance-um does not meet the " + format_mm_value(*c.min_um) +
                                    " mm minimum";
                } else if (c.kind == "hole_clearance") {
                    st.dsn_can_carry = true;
                    st.reached_router = opt.hole_clearance_um + kEpsUm >= *c.min_um;
                    if (!st.reached_router)
                        st.reason = "--hole-clearance-um does not meet the " + format_mm_value(*c.min_um) +
                                    " mm minimum";
                } else if (c.kind == "hole_to_hole") {
                    st.dsn_can_carry = true;
                    st.reached_router = opt.hole_to_hole_um + kEpsUm >= *c.min_um;
                    if (!st.reached_router)
                        st.reason = "--hole-to-hole-um does not meet the " + format_mm_value(*c.min_um) +
                                    " mm minimum";
                } else if (c.kind == "track_width") {
                    st.dsn_can_carry = true;
                    st.reached_router = all_board_nets_meet_width(*c.min_um);
                    if (!st.reached_router)
                        st.reason = "the DSN widths do not meet the " + format_mm_value(*c.min_um) + " mm minimum";
                } else {
                    st.dsn_can_carry = false;
                    st.reached_router = false;
                    st.reason = "the DSN path cannot carry " + c.kind;
                }
            } else if (has_simple_sel && has_min && !has_max &&
                       (c.kind == "clearance" || c.kind == "track_width")) {
                st.dsn_can_carry = true;
                st.reached_router = selector_meets_floor(simple_sel, c.kind == "track_width", *c.min_um);
                if (!st.reached_router) {
                    st.reason = "the DSN and CLI floor options do not meet the " + format_mm_value(*c.min_um) +
                                " mm minimum for '" + simple_sel.pattern + "'";
                }
            } else {
                st.dsn_can_carry = false;
                st.reached_router = false;
                if (!cond.empty()) {
                    st.reason = "the DSN path cannot carry " + c.kind + " with condition '" + cond + "'";
                } else if (has_max) {
                    st.reason = "the DSN path cannot carry a max bound on " + c.kind;
                } else {
                    st.reason = "the DSN path cannot carry " + c.kind;
                }
            }

            if (!st.reached_router) {
                push_unreached_name(rule.name);
                const std::string hint = st.dsn_can_carry
                                             ? "; pass the matching floor option or --pcb-in"
                                             : "; pass --pcb-in to apply KiCad custom rules";
                report.messages.push_back("custom rule '" + rule.name + "' (" + c.kind +
                                          ") did not reach the router on the DSN path: " + st.reason + hint);
            }
            report.rules.push_back(std::move(st));
        }
    }

    return report;
}

}  // namespace kr
