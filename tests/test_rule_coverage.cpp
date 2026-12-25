// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#include <catch2/catch_test_macros.hpp>
#include <catch2/matchers/catch_matchers_string.hpp>

#include <cstdint>
#include <filesystem>
#include <fstream>
#include <sstream>
#include <string>
#include <vector>

#include "fixtures.hpp"
#include "kr/audit_report.hpp"
#include "kr/board_audit.hpp"
#include "kr/cli.hpp"
#include "kr/dru_rules.hpp"
#include "kr/dsn_reader.hpp"
#include "kr/kicad_pcb.hpp"
#include "kr/rule_coverage.hpp"
#include "strict_json.hpp"

using namespace kr;
using Catch::Matchers::ContainsSubstring;
namespace fs = std::filesystem;

namespace {

struct CliRun {
    int code = 0;
    std::string out;
    std::string err;
};

CliRun run_cli_args(const std::vector<std::string>& args) {
    std::ostringstream out, err;
    const int code = run_cli(args, out, err);
    return {code, out.str(), err.str()};
}

struct TempDir {
    fs::path path;
    TempDir() {
        static std::uint64_t seq = 0;
        ++seq;
        path = fs::temp_directory_path() /
               ("kr_rule_cov_" + std::to_string(reinterpret_cast<std::uintptr_t>(this)) + "_" +
                std::to_string(seq));
        fs::create_directories(path);
    }
    ~TempDir() {
        std::error_code ec;
        fs::remove_all(path, ec);
    }
    std::string file(const std::string& name, const std::string& content) const {
        const auto p = path / name;
        std::ofstream(p, std::ios::binary) << content;
        return p.string();
    }
    std::string at(const std::string& name) const { return (path / name).string(); }
};

detail::JsonValue parse_json(const std::string& text) {
    detail::JsonValue value;
    std::string error;
    INFO(text);
    REQUIRE(detail::StrictJsonParser(text).parse(value, error));
    return value;
}

KiCadNetClass make_net_class(const std::string& name) {
    KiCadNetClass nc;
    nc.name = name;
    return nc;
}

std::string make_pcb_with_nets(const std::vector<std::string>& net_names) {
    std::ostringstream ss;
    ss << "(kicad_pcb (version 20240108) (generator pcbnew)\n"
       << "  (layers (0 \"F.Cu\" signal) (2 \"B.Cu\" signal) (44 \"Edge.Cuts\" user))\n"
       << "  (net 0 \"\")\n";
    for (std::size_t i = 0; i < net_names.size(); ++i) {
        ss << "  (net " << (i + 1) << " \"" << net_names[i] << "\")\n";
    }
    ss << "  (gr_rect (start 0 0) (end 40 30) (layer \"Edge.Cuts\"))\n";
    for (std::size_t i = 0; i < net_names.size(); ++i) {
        const double x = 4.0 + static_cast<double>(i) * 4.0;
        ss << "  (footprint \"Test:TP\" (layer \"F.Cu\") (at " << x << " 10)\n"
           << "    (property \"Reference\" \"TP" << (i + 1) << "\")\n"
           << "    (fp_rect (start -0.8 -0.8) (end 0.8 0.8) (layer \"F.CrtYd\"))\n"
           << "    (pad \"1\" smd rect (at 0 0) (size 0.8 0.8) (layers \"F.Cu\") (net "
           << (i + 1) << " \"" << net_names[i] << "\")))\n";
    }
    ss << ")\n";
    return ss.str();
}

}  // namespace

TEST_CASE("rule_coverage: NVMe slash mismatch on /USB_D_P and /LXO reports exact candidates",
          "[rule_coverage][item187]") {
    const std::string pcb_text = make_pcb_with_nets({"/USB_D_P", "/USB_D_N", "/LXO", "VBUS"});
    const std::string pro_text = R"({
      "net_settings": {
        "classes": [
          {"name": "Default", "clearance": 0.1, "track_width": 0.15},
          {"name": "USB2", "clearance": 0.1, "track_width": 0.2},
          {"name": "Power", "clearance": 0.2, "track_width": 0.4}
        ],
        "netclass_patterns": [
          {"pattern": "USB_D_P", "netclass": "USB2"},
          {"pattern": "LXO", "netclass": "Power"},
          {"pattern": "VBUS", "netclass": "Power"}
        ]
      }
    })";

    const KiCadPcb pcb = read_kicad_pcb(pcb_text);
    const KiCadDesignRules rules = parse_kicad_project_rules(pro_text);
    const RuleCoverageReport rep = analyze_rule_coverage(pcb, rules);

    CHECK(rep.board_net_count == 4);
    CHECK(rep.unmatched_netclass_pattern_count == 2);
    CHECK(rep.shadowed_pattern_count == 0);
    CHECK(rep.unused_net_classes == std::vector<std::string>{"USB2"});
    REQUIRE(rep.netclass_patterns.size() == 3);

    CHECK(rep.netclass_patterns[0].pattern == "USB_D_P");
    CHECK(rep.netclass_patterns[0].matched_net_count == 0);
    CHECK(rep.netclass_patterns[0].near_match_candidates == std::vector<std::string>{"/USB_D_P"});
    CHECK(rep.netclass_patterns[0].near_match_reason == "missing leading '/'");

    CHECK(rep.netclass_patterns[1].pattern == "LXO");
    CHECK(rep.netclass_patterns[1].matched_net_count == 0);
    CHECK(rep.netclass_patterns[1].near_match_candidates == std::vector<std::string>{"/LXO"});
    CHECK(rep.netclass_patterns[1].near_match_reason == "missing leading '/'");

    CHECK(rep.netclass_patterns[2].pattern == "VBUS");
    CHECK(rep.netclass_patterns[2].matched_net_count == 1);
    CHECK(rep.netclass_patterns[2].matched_nets == std::vector<std::string>{"VBUS"});

    // Project rules must stay unmodified (no silent rewriting).
    CHECK(rules.netclass_patterns[0].pattern == "USB_D_P");
    CHECK(rules.netclass_patterns[1].pattern == "LXO");

    // Verify --preflight CLI emits preflight.unmatched-netclass-pattern and exact candidates.
    TempDir d;
    const std::string pcb_path = d.file("nvme.kicad_pcb", pcb_text);
    const std::string pro_path = d.file("nvme.kicad_pro", pro_text);
    const auto pre = run_cli_args({"--input", pcb_path, "--preflight"});
    REQUIRE(pre.code == kExitError);
    const auto pre_doc = parse_json(pre.out).obj_val;
    CHECK_FALSE(pre_doc.at("ok").bool_val);
    const auto& faults = pre_doc.at("faults").arr_val;
    REQUIRE(faults.size() == 2);
    CHECK(faults[0].obj_val.at("code").str_val == "preflight.unmatched-netclass-pattern");
    CHECK_THAT(faults[0].obj_val.at("message").str_val, ContainsSubstring("/USB_D_P"));
    CHECK(faults[1].obj_val.at("code").str_val == "preflight.unmatched-netclass-pattern");
    CHECK_THAT(faults[1].obj_val.at("message").str_val, ContainsSubstring("/LXO"));
    CHECK(pre_doc.at("rule_coverage").obj_val.at("unmatched_netclass_pattern_count").num_val == 2.0);
    CHECK(read_file(pro_path) == pro_text);

    // Verify --audit-json also includes exact rule_coverage candidates.
    const std::string audit_path = d.at("audit.json");
    const auto aud = run_cli_args({"--pcb-in", pcb_path, "--audit-json", audit_path});
    REQUIRE(aud.code == kExitOk);
    const auto aud_doc = parse_json(read_file(audit_path)).obj_val;
    const auto& rc = aud_doc.at("rule_coverage").obj_val;
    CHECK(rc.at("unmatched_netclass_pattern_count").num_val == 2.0);
    const auto& pats = rc.at("netclass_patterns").arr_val;
    REQUIRE(pats.size() == 3);
    REQUIRE(pats[0].obj_val.at("near_match_candidates").arr_val.size() == 1);
    CHECK(pats[0].obj_val.at("near_match_candidates").arr_val[0].str_val == "/USB_D_P");
    REQUIRE(pats[1].obj_val.at("near_match_candidates").arr_val.size() == 1);
    CHECK(pats[1].obj_val.at("near_match_candidates").arr_val[0].str_val == "/LXO");
}

TEST_CASE("rule_coverage: hierarchy leaf, leading-slash, combined, and unmatched near-matches",
          "[rule_coverage][item187]") {
    const std::vector<std::string> board_nets = {
        "/USB_D_P", "/pcie/TX0_N", "/pcie/TX0_P", "/usb/USB_VBUS", "CLK", "GND",
    };

    std::string reason;
    const auto leaf = find_slash_near_matches("TX0_P", board_nets, &reason);
    CHECK(leaf == std::vector<std::string>{"/pcie/TX0_P"});
    CHECK(reason == "hierarchical leaf match");

    const auto leaf_with_slash = find_slash_near_matches("/TX0_P", board_nets, &reason);
    CHECK(leaf_with_slash == std::vector<std::string>{"/pcie/TX0_P"});
    CHECK(reason == "hierarchical leaf match");

    const auto extra_slash = find_slash_near_matches("/CLK", board_nets, &reason);
    CHECK(extra_slash == std::vector<std::string>{"CLK"});
    CHECK(reason == "extra leading '/'");

    const auto combined = find_slash_near_matches("USB_*", board_nets, &reason);
    CHECK(combined == std::vector<std::string>{"/USB_D_P", "/usb/USB_VBUS"});
    CHECK(reason == "missing leading '/' or hierarchical leaf match");

    const auto none = find_slash_near_matches("NO_SUCH_NET", board_nets, &reason);
    CHECK(none.empty());
    CHECK(reason.empty());

    CHECK(find_slash_near_matches("", board_nets, &reason).empty());
    CHECK(find_slash_near_matches("/", board_nets, &reason).empty());
    CHECK(find_slash_near_matches("CLK", {}, &reason).empty());

    // End-to-end check on multi-level leaf and leading-slash patterns.
    const KiCadPcb pcb = read_kicad_pcb(make_pcb_with_nets({"/pcie/TX0_P", "CLK", "GND"}));
    KiCadDesignRules rules;
    rules.net_classes.push_back(make_net_class("Default"));
    rules.net_classes.push_back(make_net_class("PCIe"));
    rules.net_classes.push_back(make_net_class("Clock"));
    rules.netclass_patterns.push_back({"TX0_P", "PCIe"});
    rules.netclass_patterns.push_back({"/CLK", "Clock"});
    rules.netclass_patterns.push_back({"ABSENT", "Clock"});
    rules.netclass_assignments.push_back({"CLK", {"Clock"}});
    rules.netclass_assignments.push_back({"/GND", {"Default"}});

    const RuleCoverageReport rep = analyze_rule_coverage(pcb, rules);
    CHECK(rep.unmatched_netclass_pattern_count == 3);
    CHECK(rep.unmatched_netclass_assignment_count == 1);
    CHECK(rep.netclass_patterns[0].near_match_candidates == std::vector<std::string>{"/pcie/TX0_P"});
    CHECK(rep.netclass_patterns[1].near_match_candidates == std::vector<std::string>{"CLK"});
    CHECK(rep.netclass_patterns[2].near_match_candidates.empty());
    REQUIRE(rep.netclass_assignments.size() == 2);
    CHECK(rep.netclass_assignments[0].net_name == "/GND");
    CHECK_FALSE(rep.netclass_assignments[0].matched);
    CHECK(rep.netclass_assignments[0].near_match_candidates == std::vector<std::string>{"GND"});
    CHECK(rep.netclass_assignments[1].net_name == "CLK");
    CHECK(rep.netclass_assignments[1].matched);
    CHECK(rep.unused_net_classes == std::vector<std::string>{"PCIe"});
}

TEST_CASE("rule_coverage: shadowed patterns, wildcards, and unused declared net classes",
          "[rule_coverage][item187]") {
    const KiCadPcb pcb =
        read_kicad_pcb(make_pcb_with_nets({"/USB_D_P", "/USB_D_N", "/CLK_0", "/CLK_1", "/PWR_3V3"}));
    KiCadDesignRules rules;
    rules.net_classes.push_back(make_net_class("Default"));
    rules.net_classes.push_back(make_net_class("USB"));
    rules.net_classes.push_back(make_net_class("USB_Sub"));
    rules.net_classes.push_back(make_net_class("Clock"));
    rules.net_classes.push_back(make_net_class("Power"));
    rules.net_classes.push_back(make_net_class("UnusedRF"));
    rules.netclass_patterns = {
        {"/USB_*", "USB"},        // 0: matches /USB_D_N, /USB_D_P
        {"/USB_D_P", "USB_Sub"},  // 1: shadowed by 0
        {"/USB_D_?", "USB"},      // 2: shadowed by 0 and 1
        {"/CLK_0", "Clock"},      // 3: matches /CLK_0
        {"/CLK_*", "Clock"},      // 4: partial overlap (/CLK_1 is new) -> NOT shadowed
        {"/PWR_*", "Power"},      // 5: matches /PWR_3V3
    };

    const RuleCoverageReport rep = analyze_rule_coverage(pcb, rules);
    CHECK(rep.unmatched_netclass_pattern_count == 0);
    CHECK_FALSE(rep.has_unmatched_rules());
    CHECK(rep.shadowed_pattern_count == 2);
    CHECK(rep.shadowed_pattern_indices == std::vector<std::size_t>{1, 2});

    CHECK_FALSE(rep.netclass_patterns[0].shadowed);
    CHECK(rep.netclass_patterns[0].matched_net_count == 2);
    CHECK(rep.netclass_patterns[0].newly_matched_net_count == 2);

    CHECK(rep.netclass_patterns[1].shadowed);
    CHECK(rep.netclass_patterns[1].matched_net_count == 1);
    CHECK(rep.netclass_patterns[1].newly_matched_net_count == 0);
    CHECK(rep.netclass_patterns[1].shadowed_by_indices == std::vector<std::size_t>{0});
    CHECK(rep.netclass_patterns[1].shadowed_by_patterns == std::vector<std::string>{"/USB_*"});

    CHECK(rep.netclass_patterns[2].shadowed);
    CHECK(rep.netclass_patterns[2].shadowed_by_indices == std::vector<std::size_t>{0, 1});

    CHECK_FALSE(rep.netclass_patterns[3].shadowed);
    CHECK_FALSE(rep.netclass_patterns[4].shadowed);
    CHECK(rep.netclass_patterns[4].matched_net_count == 2);
    CHECK(rep.netclass_patterns[4].newly_matched_net_count == 1);

    // Every net is in a custom class; Default must NOT be listed as unused, only UnusedRF.
    CHECK(rep.unused_net_classes == std::vector<std::string>{"UnusedRF"});
    CHECK(rep.unused_net_class_count == 1);

    const std::string json = format_rule_coverage_json(rep);
    const auto parsed = parse_json(json).obj_val;
    CHECK(parsed.at("shadowed_pattern_count").num_val == 2.0);
    CHECK(parsed.at("unused_net_class_count").num_val == 1.0);
}

TEST_CASE("rule_coverage: dead .kicad_dru net, net-class, and diff-pair selectors",
          "[rule_coverage][item187]") {
    const std::string pcb_text = make_pcb_with_nets({"/USB_D_P", "/USB_D_N", "/LXO", "GND"});
    const std::string pro_text = R"({
      "net_settings": {
        "classes": [
          {"name": "Default", "clearance": 0.1, "track_width": 0.15},
          {"name": "USB2", "clearance": 0.1, "track_width": 0.2},
          {"name": "Ground", "clearance": 0.2, "track_width": 0.3}
        ],
        "netclass_patterns": [
          {"pattern": "USB_D_P", "netclass": "USB2"},
          {"pattern": "GND", "netclass": "Ground"}
        ]
      }
    })";
    const std::string dru_text = R"DRU(
      (version 1)
      (rule "ghost_class"
        (condition "A.NetClass == 'Ghost'")
        (constraint clearance (min 0.3mm)))
      (rule "usb_net_missing_slash"
        (condition "A.NetName == 'USB_D_P'")
        (constraint track_width (min 0.2mm)))
      (rule "usb_class_cascading"
        (condition "A.NetClass == 'USB2' && 'GhostB' == B.NetClass")
        (constraint clearance (min 0.2mm)))
      (rule "negated_and_calls"
        (condition "B.NetName != 'LXO' && !A.hasNetClass('NoClass') && A.NetName != '' && A.NetName == B.NetName")
        (constraint clearance (min 0.15mm)))
      (rule "diff_pair_missing_slash"
        (condition "AB.inDiffPair('USB_D')")
        (constraint diff_pair_gap (opt 0.15mm)))
      (rule "diff_pair_ok"
        (condition "A.inDiffPair('/USB_D')")
        (constraint track_width (min 0.15mm)))
      (rule "ground_ok"
        (condition "A.NetClass == 'Ground' && B.hasNetClass('Ground')")
        (constraint clearance (min 0.2mm)))
    )DRU";

    const KiCadPcb pcb = read_kicad_pcb(pcb_text);
    const KiCadDesignRules rules = parse_kicad_project_rules(pro_text);
    const RuleCoverageReport rep = analyze_rule_coverage(pcb, rules, dru_text);

    // Selectors: Ghost (0), USB_D_P (0), USB2 (0), GhostB (0), LXO (0), NoClass (0),
    //            AB.inDiffPair('USB_D') (0), A.inDiffPair('/USB_D') (2), Ground (1), B.hasNetClass('Ground') (1).
    REQUIRE(rep.dru_selectors.size() == 10);
    CHECK(rep.unmatched_dru_selector_count == 7);

    CHECK(rep.dru_selectors[0].rule_name == "ghost_class");
    CHECK(rep.dru_selectors[0].kind == DruSelectorKind::NetClass);
    CHECK(rep.dru_selectors[0].matched_net_count == 0);
    CHECK(rep.dru_selectors[0].near_match_candidates.empty());

    CHECK(rep.dru_selectors[1].rule_name == "usb_net_missing_slash");
    CHECK(rep.dru_selectors[1].kind == DruSelectorKind::NetName);
    CHECK(rep.dru_selectors[1].matched_net_count == 0);
    CHECK(rep.dru_selectors[1].near_match_candidates == std::vector<std::string>{"/USB_D_P"});

    CHECK(rep.dru_selectors[2].rule_name == "usb_class_cascading");
    CHECK(rep.dru_selectors[2].matched_net_count == 0);
    CHECK(rep.dru_selectors[2].near_match_candidates == std::vector<std::string>{"/USB_D_P"});

    CHECK(rep.dru_selectors[4].rule_name == "negated_and_calls");
    CHECK(rep.dru_selectors[4].side == "B");
    CHECK(rep.dru_selectors[4].negated);
    CHECK(rep.dru_selectors[4].near_match_candidates == std::vector<std::string>{"/LXO"});

    CHECK(rep.dru_selectors[5].negated);
    CHECK(rep.dru_selectors[5].pattern == "NoClass");

    CHECK(rep.dru_selectors[6].rule_name == "diff_pair_missing_slash");
    CHECK(rep.dru_selectors[6].kind == DruSelectorKind::DiffPair);
    CHECK(rep.dru_selectors[6].side == "AB");
    CHECK(rep.dru_selectors[6].matched_net_count == 0);
    CHECK(rep.dru_selectors[6].near_match_candidates == std::vector<std::string>{"/USB_D_N", "/USB_D_P"});

    CHECK(rep.dru_selectors[7].rule_name == "diff_pair_ok");
    CHECK(rep.dru_selectors[7].matched_net_count == 2);

    CHECK(rep.dru_selectors[8].matched_net_count == 1);
    CHECK(rep.dru_selectors[9].matched_net_count == 1);

    // Verify rules.custom_rules fallback when raw_dru_text is empty.
    KiCadDesignRules rules_with_custom = rules;
    rules_with_custom.custom_rules = parse_kicad_dru_rules(dru_text);
    const RuleCoverageReport fallback_rep = analyze_rule_coverage(pcb, rules_with_custom);
    CHECK(fallback_rep.unmatched_dru_selector_count == rep.unmatched_dru_selector_count);

    // Verify --preflight CLI emits preflight.unmatched-dru-selector.
    TempDir d;
    const std::string pcb_path = d.file("dru_cov.kicad_pcb", pcb_text);
    d.file("dru_cov.kicad_pro", pro_text);
    d.file("dru_cov.kicad_dru", dru_text);
    const auto pre = run_cli_args({"--input", pcb_path, "--preflight"});
    REQUIRE(pre.code == kExitError);
    CHECK_THAT(pre.out, ContainsSubstring("preflight.unmatched-dru-selector"));
    CHECK_THAT(pre.out, ContainsSubstring("preflight.unmatched-netclass-pattern"));
    CHECK_THAT(pre.err, ContainsSubstring("preflight.unmatched-dru-selector"));

    // Verify --audit-json also includes dru_selectors and diagnostics.
    const std::string audit_path = d.at("dru_audit.json");
    const auto aud = run_cli_args({"--pcb-in", pcb_path, "--audit-json", audit_path});
    REQUIRE(aud.code == kExitOk);
    const auto aud_doc = parse_json(read_file(audit_path)).obj_val;
    CHECK(aud_doc.at("rule_coverage").obj_val.at("unmatched_dru_selector_count").num_val == 7.0);
}

TEST_CASE("rule_coverage: clean project yields zero warnings in preflight and audit-json and leaves routing identical",
          "[rule_coverage][item187]") {
    const std::string pcb_text = R"((kicad_pcb (version 20240108) (generator pcbnew)
  (layers (0 "F.Cu" signal) (2 "B.Cu" signal) (44 "Edge.Cuts" user))
  (net 0 "")
  (net 1 "/USB_D_P")
  (net 2 "/USB_D_N")
  (net 3 "/PWR_3V3")
  (net 4 "GND")
  (gr_rect (start 0 0) (end 30 20) (layer "Edge.Cuts"))
  (footprint "Test:TP" (layer "F.Cu") (at 5 5)
    (property "Reference" "R1")
    (fp_rect (start -1 -1) (end 1 1) (layer "F.CrtYd"))
    (pad "1" thru_hole circle (at 0 0) (size 1.6 1.6) (drill 0.4) (layers "*.Cu") (net 1 "/USB_D_P")))
  (footprint "Test:TP" (layer "F.Cu") (at 15 5)
    (property "Reference" "R2")
    (fp_rect (start -1 -1) (end 1 1) (layer "F.CrtYd"))
    (pad "1" thru_hole circle (at 0 0) (size 1.6 1.6) (drill 0.4) (layers "*.Cu") (net 1 "/USB_D_P")))
  (footprint "Test:TP" (layer "F.Cu") (at 5 12)
    (property "Reference" "TP2")
    (fp_rect (start -1 -1) (end 1 1) (layer "F.CrtYd"))
    (pad "1" smd rect (at 0 0) (size 0.8 0.8) (layers "F.Cu") (net 2 "/USB_D_N")))
  (footprint "Test:TP" (layer "F.Cu") (at 10 12)
    (property "Reference" "TP3")
    (fp_rect (start -1 -1) (end 1 1) (layer "F.CrtYd"))
    (pad "1" smd rect (at 0 0) (size 0.8 0.8) (layers "F.Cu") (net 3 "/PWR_3V3")))
  (footprint "Test:TP" (layer "F.Cu") (at 15 12)
    (property "Reference" "TP4")
    (fp_rect (start -1 -1) (end 1 1) (layer "F.CrtYd"))
    (pad "1" smd rect (at 0 0) (size 0.8 0.8) (layers "F.Cu") (net 4 "GND")))
  (segment (start 5 5) (end 15 5) (width 0.2) (layer "F.Cu") (net 1))
))";
    const std::string pro_text = R"({
      "net_settings": {
        "classes": [
          {"name": "Default", "clearance": 0.1, "track_width": 0.15},
          {"name": "USB2", "clearance": 0.1, "track_width": 0.2},
          {"name": "Power", "clearance": 0.2, "track_width": 0.4}
        ],
        "netclass_patterns": [
          {"pattern": "/USB_D_?", "netclass": "USB2"},
          {"pattern": "/PWR_*", "netclass": "Power"}
        ],
        "netclass_assignments": {
          "GND": ["Power"]
        }
      }
    })";
    const std::string dru_text = R"DRU(
      (version 1)
      (rule "usb_pair"
        (condition "A.NetClass == 'USB2' && AB.inDiffPair('/USB_D')")
        (constraint track_width (min 0.15mm)))
      (rule "pwr_net"
        (condition "A.NetName == '/PWR_3V3'")
        (constraint clearance (min 0.2mm)))
    )DRU";

    TempDir d;
    const std::string pcb_path = d.file("clean.kicad_pcb", pcb_text);
    const std::string pro_path = d.file("clean.kicad_pro", pro_text);
    const std::string dru_path = d.file("clean.kicad_dru", dru_text);

    // Baseline default routing before preflight / audit.
    krtest::BoardSpec spec;
    spec.comps = {{"TP1", "R1", 5000, 5000}, {"TP1", "R2", 15000, 5000}};
    spec.nets = {{"/USB_D_P", {"R1-1", "R2-1"}}};
    const std::string dsn_path = d.file("clean.dsn", krtest::make_dsn(spec));
    const std::string ses_path = d.at("clean.ses");
    const std::vector<std::string> route_args{"--input", dsn_path, "--output", ses_path, "--pcb-in", pcb_path};
    REQUIRE(run_cli_args(route_args).code == kExitOk);
    const std::string baseline_ses = read_file(ses_path);
    REQUIRE_FALSE(baseline_ses.empty());

    // --preflight reports ok=true and zero diagnostics.
    const auto pre = run_cli_args({"--input", pcb_path, "--preflight"});
    INFO(pre.err);
    REQUIRE(pre.code == kExitOk);
    const auto pre_doc = parse_json(pre.out).obj_val;
    CHECK(pre_doc.at("ok").bool_val);
    CHECK(pre_doc.at("faults").arr_val.empty());
    const auto& pre_rc = pre_doc.at("rule_coverage").obj_val;
    CHECK(pre_rc.at("diagnostics").arr_val.empty());
    CHECK(pre_rc.at("unmatched_netclass_pattern_count").num_val == 0.0);
    CHECK(pre_rc.at("unmatched_netclass_assignment_count").num_val == 0.0);
    CHECK(pre_rc.at("shadowed_pattern_count").num_val == 0.0);
    CHECK(pre_rc.at("unused_net_class_count").num_val == 0.0);
    CHECK(pre_rc.at("unmatched_dru_selector_count").num_val == 0.0);

    // --audit-json reports zero diagnostics and is strictly deterministic.
    const std::string a1 = d.at("audit1.json");
    const std::string a2 = d.at("audit2.json");
    REQUIRE(run_cli_args({"--pcb-in", pcb_path, "--audit-json", a1}).code == kExitOk);
    REQUIRE(run_cli_args({"--pcb-in", pcb_path, "--audit-json", a2}).code == kExitOk);
    const std::string j1 = read_file(a1);
    const std::string j2 = read_file(a2);
    CHECK(j1 == j2);
    const auto aud_doc = parse_json(j1).obj_val;
    CHECK(aud_doc.at("rule_coverage").obj_val.at("diagnostics").arr_val.empty());

    // Companion files untouched and default routing byte-identical.
    CHECK(read_file(pro_path) == pro_text);
    CHECK(read_file(dru_path) == dru_text);
    REQUIRE(run_cli_args(route_args).code == kExitOk);
    CHECK(read_file(ses_path) == baseline_ses);
}

TEST_CASE("rule_coverage: board_audit serializer, selector helpers, and JSON escaping",
          "[rule_coverage][item187]") {
    const KiCadPcb pcb = read_kicad_pcb(make_pcb_with_nets({"/SIG"}));
    KiCadDesignRules rules;
    rules.net_classes.push_back(make_net_class("Default"));
    rules.netclass_patterns.push_back({"SIG\t\"\\x\x01", "Default"});

    BoardAuditOptions opt;
    opt.raw_dru_text = "(version 1)\n(rule \"r\\n\\b\\f\\r\" (condition \"A.NetName == 'SIG'\") (constraint clearance (min 0.2mm)))";
    const BoardAuditReport ba = audit_board(pcb, &rules, opt);
    REQUIRE(ba.rule_coverage.has_value());
    CHECK(ba.rule_coverage->has_unmatched_rules());
    CHECK(ba.rule_coverage->has_findings());

    const std::string ba_json = format_board_audit_json(ba);
    const auto parsed = parse_json(ba_json).obj_val;
    CHECK(parsed.at("rule_coverage").obj_val.at("unmatched_dru_selector_count").num_val == 1.0);
    CHECK(std::string(dru_selector_kind_name(DruSelectorKind::NetName)) == "net_name");
    CHECK(std::string(dru_selector_kind_name(DruSelectorKind::NetClass)) == "net_class");
    CHECK(std::string(dru_selector_kind_name(DruSelectorKind::DiffPair)) == "diff_pair");

    // Direct tokenizer edge cases in extract_dru_condition_net_selectors.
    const auto empty_sels = extract_dru_condition_net_selectors("(A.Layer == 'F.Cu') || A.insideArea('Z') || true");
    CHECK(empty_sels.empty());
    const auto call_default = extract_dru_condition_net_selectors("inDiffPair() && hasNetClass('Default') && AB.hasNetClass('Power')");
    REQUIRE(call_default.size() == 3);
    CHECK(call_default[0].pattern == "*");
    CHECK(call_default[1].pattern == "Default");
    CHECK(call_default[2].side == "A");
}

TEST_CASE("rule_coverage: only star and question mark are wildcards in project patterns",
          "[rule_coverage][item187]") {
    const auto pcb = read_kicad_pcb(make_pcb_with_nets(
        {"+3V3", "USB_D+", "NET[0]", "NET0", "A.(B)$^", "Ax(B)$^", "BAD[(", "/BUS1", "/BUS?"}));
    const auto rules = parse_kicad_project_rules(R"PRO({
      "net_settings": {
        "netclass_patterns": [
          {"pattern":"+3V?", "netclass":"Power"},
          {"pattern":"USB_*+", "netclass":"USB"},
          {"pattern":"NET[0]", "netclass":"Data"},
          {"pattern":"A.(B)$^", "netclass":"Data"},
          {"pattern":"BAD[(", "netclass":"Data"},
          {"pattern":"BUS?", "netclass":"Data"}
        ],
        "netclass_assignments":{"BUS?":["Data"], "bus1":["Data"]}
      }
    })PRO");
    const auto rep = analyze_rule_coverage(pcb, rules);
    REQUIRE(rep.netclass_patterns.size() == 6);
    CHECK(rep.netclass_patterns[0].matched_nets == std::vector<std::string>{"+3V3"});
    CHECK(rep.netclass_patterns[1].matched_nets == std::vector<std::string>{"USB_D+"});
    CHECK(rep.netclass_patterns[2].matched_nets == std::vector<std::string>{"NET[0]"});
    CHECK(rep.netclass_patterns[3].matched_nets == std::vector<std::string>{"A.(B)$^"});
    CHECK(rep.netclass_patterns[4].matched_nets == std::vector<std::string>{"BAD[("});
    CHECK(rep.netclass_patterns[5].near_match_candidates == std::vector<std::string>{"/BUS1", "/BUS?"});
    REQUIRE(rep.netclass_assignments.size() == 2);
    CHECK(rep.netclass_assignments[0].near_match_candidates == std::vector<std::string>{"/BUS?"});
    CHECK(rep.netclass_assignments[1].near_match_candidates.empty());
}

TEST_CASE("rule_coverage: negation applies to all selectors in a group and stops at its end",
          "[rule_coverage][item187]") {
    const auto selectors = extract_dru_condition_net_selectors(
        "!(A.NetName == 'X' || (B.hasNetClass('USB') && B.NetClass != 'Power')) && A.NetName == 'Y'");
    REQUIRE(selectors.size() == 4);
    CHECK(selectors[0].negated);
    CHECK(selectors[1].negated);
    CHECK_FALSE(selectors[2].negated);
    CHECK_FALSE(selectors[3].negated);
}

TEST_CASE("rule_coverage: HTML escapes names and omits the table without findings",
          "[rule_coverage][audit_report][item187]") {
    UnifiedAuditResult result;
    const std::string heading = "<h2>Rule coverage</h2>";
    CHECK(render_unified_audit_html(result).find(heading) == std::string::npos);
    result.board_audit.rule_coverage.emplace();
    CHECK(render_unified_audit_html(result).find(heading) == std::string::npos);

    TempDir d;
    const auto pcb = d.file("names.kicad_pcb", make_pcb_with_nets({"/A<&>"}));
    d.file("names.kicad_pro", R"({"net_settings":{"netclass_patterns":[{"pattern":"A<&>","netclass":"X"}]}})");
    const auto html_path = d.at("names.html");
    const auto audit = run_cli_args({"--pcb-in", pcb, "--report-html", html_path});
    INFO(audit.err);
    REQUIRE(audit.code == kExitOk);
    const auto html = read_file(html_path);
    CHECK_THAT(html, ContainsSubstring(heading));
    CHECK_THAT(html, ContainsSubstring("preflight.unmatched-netclass-pattern"));
    CHECK_THAT(html, ContainsSubstring("<code>A&lt;&amp;&gt;</code>"));
    CHECK_THAT(html, ContainsSubstring("/A&lt;&amp;&gt;"));
    CHECK(html.find("A<&>") == std::string::npos);

    d.file("~names.kicad_pcb.lck", "locked");
    const auto report = d.at("preflight.json");
    const auto pre = run_cli_args({"--preflight", "--input", pcb, "--report", report});
    REQUIRE(pre.code == kExitError);
    const auto doc = parse_json(read_file(report)).obj_val;
    CHECK_FALSE(doc.at("ok").bool_val);
    CHECK(doc.at("code").str_val == "preflight.editor-lock");
    const auto& faults = doc.at("faults").arr_val;
    REQUIRE(faults.size() == 2);
    CHECK(faults[1].obj_val.at("code").str_val == "preflight.unmatched-netclass-pattern");
    CHECK(doc.at("rule_coverage").obj_val.at("unmatched_netclass_pattern_count").num_val == 1);
}

TEST_CASE("rule_coverage: keep-away signatures retain distinct rules with the same first byte",
          "[rule_coverage][dru_rules][item187]") {
    const auto pcb = read_kicad_pcb(make_pcb_with_nets({"A", "B", "C", "D"}));
    using Kind = KeepAwaySelector::Kind;
    DruEngineConfig config;
    config.keep_away_rules = {
        {"first", {Kind::Net, "A"}, {Kind::Net, "B"}, 100.0},
        {"second", {Kind::Net, "A"}, {Kind::Net, "C"}, 200.0},
        {"third", {Kind::Net, "A"}, {Kind::Net, "D"}, 300.0},
    };
    const auto engine = DruRuleEngine::compile(pcb, KiCadDesignRules{}, config);
    REQUIRE(engine.ok());
    const int a = engine.net_index("A");
    const int c = engine.net_index("C");
    const int d = engine.net_index("D");
    CHECK(engine.query_keep_away(a, c).hard_clearance_um == 200.0);
    CHECK(engine.query_keep_away(d, a).hard_clearance_um == 300.0);
    CHECK(engine.query_keep_away(c, d).hard_clearance_um == 0.0);
}

TEST_CASE("rule_coverage: warnings alone preserve preflight success and bad companions retain their errors",
          "[rule_coverage][cli][item187]") {
    TempDir d;
    const auto pcb = d.file("project.kicad_pcb", make_pcb_with_nets({"NET[0]"}));
    d.file("project.kicad_pro", R"({
      "net_settings": {
        "classes":[{"name":"Default"},{"name":"Unused"}],
        "netclass_patterns":[{"pattern":"NET*","netclass":"Default"},{"pattern":"NET[0]","netclass":"Default"}]
      }
    })");
    const auto pre = run_cli_args({"--preflight", "--input", pcb});
    REQUIRE(pre.code == kExitOk);
    const auto doc = parse_json(pre.out).obj_val;
    CHECK(doc.at("ok").bool_val);
    CHECK(doc.at("faults").arr_val.empty());
    const auto& warnings = doc.at("rule_coverage").obj_val.at("diagnostics").arr_val;
    REQUIRE(warnings.size() == 2);
    CHECK(warnings[0].obj_val.at("code").str_val == "rule_coverage.shadowed-netclass-pattern");
    CHECK(warnings[1].obj_val.at("code").str_val == "rule_coverage.unused-net-class");

    d.file("project.kicad_pro", "{");
    d.file("project.kicad_dru", "(");
    const auto failed = run_cli_args({"--preflight", "--input", pcb});
    REQUIRE(failed.code == kExitError);
    const auto errors = parse_json(failed.out).obj_val;
    CHECK_FALSE(errors.at("ok").bool_val);
    const auto& faults = errors.at("faults").arr_val;
    REQUIRE(faults.size() >= 2);
    CHECK(faults[0].obj_val.at("code").str_val == "preflight.rules");
    CHECK(faults[1].obj_val.at("code").str_val == "preflight.rules");
    CHECK_THAT(faults[0].obj_val.at("object").str_val, ContainsSubstring(".kicad_pro"));
    CHECK_THAT(faults[1].obj_val.at("object").str_val, ContainsSubstring(".kicad_dru"));
}

TEST_CASE("Item 235: preflight reports footprint and pad clearance overrides that a DSN cannot carry",
          "[rule_coverage][preflight][cli][item235]") {
    TempDir d;
    const std::string pcb_with_overrides = R"KICAD((kicad_pcb (version 20260206) (generator pcbnew)
  (general (thickness 1.6))
  (layers
    (0 "F.Cu" signal)
    (2 "B.Cu" signal)
    (25 "Edge.Cuts" user)
    (39 "F.CrtYd" user)
  )
  (net 0 "")
  (net 1 "A")
  (net 2 "B")
  (gr_rect (start 0 0) (end 40 30) (stroke (width 0.1) (type solid)) (fill none) (layer "Edge.Cuts"))
  (footprint "Test:JP" (layer "F.Cu") (at 10 10)
    (clearance 0.25)
    (property "Reference" "JP1" (at 0 0 0) (layer "F.SilkS"))
    (fp_rect (start -2 -2) (end 2 2) (stroke (width 0.05)) (fill none) (layer "F.CrtYd"))
    (pad "1" thru_hole circle (at 0 0) (size 1.6 1.6) (drill 0.8) (layers "*.Cu") (net 1 "A") (uuid "23500000-0000-4000-8000-000000000201"))
    (pad "2" thru_hole circle (at 2.54 0) (size 1.6 1.6) (drill 0.8) (layers "*.Cu") (net 2 "B") (uuid "23500000-0000-4000-8000-000000000202"))
  )
  (footprint "Test:U" (layer "F.Cu") (at 25 10)
    (property "Reference" "U1" (at 0 0 0) (layer "F.SilkS"))
    (fp_rect (start -2 -2) (end 2 2) (stroke (width 0.05)) (fill none) (layer "F.CrtYd"))
    (pad "1" smd rect (at 0 0) (size 0.8 0.8) (layers "F.Cu") (net 1 "A") (clearance 0.4) (uuid "23500000-0000-4000-8000-000000000203"))
    (pad "2" smd rect (at 2 0) (size 0.8 0.8) (layers "F.Cu") (net 2 "B") (uuid "23500000-0000-4000-8000-000000000204"))
  )
))KICAD";

    const auto pcb_path = d.file("overrides.kicad_pcb", pcb_with_overrides);
    const auto pre = run_cli_args({"--preflight", "--input", pcb_path});
    REQUIRE(pre.code == kExitOk);
    const auto doc = parse_json(pre.out).obj_val;
    CHECK(doc.at("ok").bool_val);
    CHECK(doc.at("faults").arr_val.empty());

    const auto& rc = doc.at("rule_coverage").obj_val;
    REQUIRE(rc.at("dsn_clearance_override_count").num_val == 2);
    const auto& ovs = rc.at("dsn_clearance_overrides").arr_val;
    REQUIRE(ovs.size() == 2);
    CHECK(ovs[0].obj_val.at("scope").str_val == "footprint");
    CHECK(ovs[0].obj_val.at("footprint_ref").str_val == "JP1");
    CHECK(ovs[0].obj_val.at("clearance_um").num_val == 250.0);
    CHECK(ovs[1].obj_val.at("scope").str_val == "pad");
    CHECK(ovs[1].obj_val.at("footprint_ref").str_val == "U1");
    CHECK(ovs[1].obj_val.at("pad_number").str_val == "1");
    CHECK(ovs[1].obj_val.at("clearance_um").num_val == 400.0);

    const auto& diags = rc.at("diagnostics").arr_val;
    REQUIRE(diags.size() == 2);
    CHECK(diags[0].obj_val.at("code").str_val == "preflight.dsn-clearance-override");
    CHECK(diags[0].obj_val.at("severity").str_val == "warning");
    CHECK(diags[0].obj_val.at("object").str_val == "JP1");
    CHECK(diags[1].obj_val.at("code").str_val == "preflight.dsn-clearance-override");
    CHECK(diags[1].obj_val.at("severity").str_val == "warning");
    CHECK(diags[1].obj_val.at("object").str_val == "U1.1");

    CHECK_THAT(pre.err, ContainsSubstring("preflight.dsn-clearance-override: JP1:"));
    CHECK_THAT(pre.err, ContainsSubstring("preflight.dsn-clearance-override: U1.1:"));

    // A board without footprint or pad clearance overrides emits zero override warnings.
    const auto clean_path = d.file("clean.kicad_pcb", make_pcb_with_nets({"A", "B"}));
    const auto clean = run_cli_args({"--preflight", "--input", clean_path});
    REQUIRE(clean.code == kExitOk);
    const auto clean_doc = parse_json(clean.out).obj_val;
    CHECK(clean_doc.at("rule_coverage").obj_val.at("dsn_clearance_override_count").num_val == 0);
    CHECK(clean.err.find("preflight.dsn-clearance-override") == std::string::npos);
}
