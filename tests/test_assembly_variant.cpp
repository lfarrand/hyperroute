// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#include <catch2/catch_test_macros.hpp>

#include "kr/assembly_variant.hpp"
#include "kr/audit_report.hpp"
#include "kr/cli.hpp"
#include "strict_json.hpp"

#include <algorithm>
#include <filesystem>
#include <fstream>
#include <sstream>

namespace {

const std::string project = R"({"schematic":{"variants":[{"name":"A"},{"name":"B"}]}})";
const std::string board = R"((kicad_pcb (version 20260101) (generator "test")
  (title_block (rev "C"))
  (layers (0 "F.Cu" signal) (31 "B.Cu" signal) (44 "Edge.Cuts" user))
  (net 1 "N")
  (variants (variant (name "A")) (variant (name "B")))
  (footprint "Lib:R" (layer "F.Cu") (at 10 5) (uuid "a") (path "/first/r")
    (property "Reference" "R1") (property "Value" "10k") (property "MPN" "BASE")
    (attr smd dnp exclude_from_bom exclude_from_pos_files)
    (variant (name "A") (dnp no) (exclude_from_bom no) (exclude_from_pos_files no)
      (field (name "MPN") (value "A, \"one\"")))
    (variant (name "B") (dnp yes) (exclude_from_bom no) (exclude_from_pos_files no)
      (field (name "MPN") (value "B1")))
    (pad "1" smd rect (at 0 0) (size 1 1) (layers "F.Cu") (net 1 "N")))
  (footprint "Lib:R" (layer "F.Cu") (at 20 5) (uuid "b") (path "/second/r")
    (property "Reference" "R2") (property "Value" "10k") (property "MPN" "B1")
    (variant (name "A") (dnp yes)) (variant (name "B") (dnp no))
    (pad "1" smd rect (at 0 0) (size 1 1) (layers "F.Cu") (net 1 "N")))
  (footprint "Lib:R" (layer "B.Cu") (at 30 5) (uuid "c") (path "/third/r")
    (property "Reference" "R3") (property "Value" "10k") (property "Manufacturer Part Number" "B1"))
  (footprint "Lib:J" (layer "F.Cu") (at 40 5) (uuid "d") (path "/j")
    (property "Reference" "J1") (property "Value" "Manual") (property "MPN" "J")
    (attr through_hole exclude_from_pos_files))
  (footprint "Lib:TP" (layer "F.Cu") (at 50 5) (uuid "e") (path "/test")
    (property "Reference" "TP1") (property "Value" "Test")
    (attr exclude_from_pos_files exclude_from_bom))
  (segment (start 10 5) (end 20 5) (width 0.25) (layer "F.Cu") (net 1))
))";

const std::string header = "Refs,Value,Footprint,Qty,DNP,MPN\r\n";
const std::string manual = "J1,Manual,Lib:J,1,,J\n";
const std::string a1 = "R1,10k,Lib:R,1,,\"A, \"\"one\"\"\"\r\n";
const std::string a2 = "R2,10k,Lib:R,1,DNP,B1\n";
const std::string a3 = "R3,10k,Lib:R,1,,B1\n";
const std::string b1 = "R1,10k,Lib:R,1,DNP,B1\n";
const std::string b23 = "R2-R3,10k,Lib:R,2,,B1\n";

kr::AssemblyVariantOptions options(std::string variant, std::string csv) {
    kr::AssemblyVariantOptions opt;
    opt.project_json = project;
    opt.variant = variant;
    opt.bom_variant = variant;
    opt.bom_revision = "C";
    opt.bom_csv = std::move(csv);
    return opt;
}

bool has(const kr::AssemblyVariantReport& report, kr::AssemblyIssue issue) {
    return std::any_of(report.findings.begin(), report.findings.end(),
                       [&](const auto& f) { return f.issue == issue; });
}

}  // namespace

TEST_CASE("Assembly decisions preserve instance overrides, fit and both export sets", "[assembly-variant]") {
    const auto pcb = kr::read_kicad_pcb(board);
    auto opt = options("A", header + a1 + a2 + a3 + manual);
    auto a = kr::audit_assembly_variant(pcb, opt);
    REQUIRE(a.parts.size() == 5);
    REQUIRE(a.findings.empty());
    CHECK(a.parts[0].mpn == "A, \"one\"");
    CHECK(a.parts[0].mpn_source == "variant[A].field.MPN");
    CHECK_FALSE(a.parts[0].dnp);
    CHECK(a.parts[0].dnp_source == "variant[A].dnp");
    CHECK(a.parts[0].in_bom);
    CHECK(a.parts[0].in_position_file);
    CHECK(a.parts[1].dnp);
    CHECK(a.parts[1].in_position_file);
    CHECK(a.parts[2].dnp_source == "default.dnp");
    CHECK(a.parts[0].path == "/first/r");
    CHECK(a.parts[1].path == "/second/r");
    CHECK(a.parts[3].in_bom);
    CHECK_FALSE(a.parts[3].in_position_file);
    CHECK_FALSE(a.parts[4].in_bom);
    CHECK_FALSE(a.parts[4].in_position_file);
    CHECK_FALSE(a.parts[4].dnp);
    CHECK(a.parts[4].position_source == "attr.exclude_from_pos_files");
    CHECK(a.board_sha256.size() == 64);
    CHECK(a.project_sha256.size() == 64);
    CHECK(a.bom_sha256.size() == 64);

    opt = options("B", header + b1 + b23 + manual);
    auto b = kr::audit_assembly_variant(pcb, opt);
    REQUIRE(b.findings.empty());
    CHECK(b.parts[0].object_id == a.parts[0].object_id);
    CHECK(b.parts[0].dnp);
    CHECK_FALSE(b.parts[1].dnp);
    CHECK(b.parts[0].mpn == "B1");
    CHECK(b.parts[0].status == "verified");
    opt.exclude_dnp = true;
    opt.bom_csv = header + b23 + manual;
    b = kr::audit_assembly_variant(pcb, opt);
    REQUIRE(b.findings.empty());
    CHECK_FALSE(b.parts[0].in_bom);
    CHECK_FALSE(b.parts[0].in_position_file);
    CHECK(b.parts[0].bom_reason == "--exclude-dnp");

    opt = {};
    opt.project_json = "{}";
    const auto base = kr::audit_assembly_variant(pcb, opt);
    CHECK(base.parts[0].dnp);
    CHECK(base.parts[0].mpn == "BASE");
    CHECK(base.parts[0].dnp_source == "attr.dnp");
    CHECK(base.parts[0].exclude_from_bom);
    CHECK(pcb.serialize() == board);
    CHECK(pcb.footprints[0].pads.size() == 1);
    CHECK(pcb.segments.size() == 1);
}

TEST_CASE("BOM comparison identifies each fault and links the footprint", "[assembly-variant]") {
    using kr::AssemblyIssue;
    const auto pcb = kr::read_kicad_pcb(board);
    kr::BoardAuditOptions audit;
    audit.assembly_variant = options("B", header + b1 +
        "\"R2,R3\",10k,Lib:R,3,,WRONG\nR2,10k,Lib:R,1,DNP,B1\nTP1,Test,Lib:TP,1,,TP\nX1,x,y,1,,Z\n");
    const auto result = kr::audit_board(pcb, nullptr, audit);
    REQUIRE(result.assembly_variant);
    const auto& report = *result.assembly_variant;
    CHECK(has(report, AssemblyIssue::Quantity));
    CHECK(has(report, AssemblyIssue::Duplicate));
    CHECK(has(report, AssemblyIssue::Missing));
    CHECK(has(report, AssemblyIssue::Extra));
    CHECK(has(report, AssemblyIssue::Alternate));
    CHECK(has(report, AssemblyIssue::Fit));
    CHECK_FALSE(has(report, AssemblyIssue::Unassessed));
    CHECK(report.parts[1].status == "violated");
    const auto& witnesses = result.finding_witnesses.witnesses;
    CHECK(std::any_of(witnesses.begin(), witnesses.end(), [&](const auto& w) {
        return w.rule_id == "assembly.alternate" && w.object_id == report.parts[1].object_id &&
               w.geometry_state == kr::WitnessGeometryState::Linked;
    }));
    CHECK(kr::format_board_audit_json(result).find("assembly.quantity") != std::string::npos);
}

TEST_CASE("Incomplete and ambiguous evidence cannot verify a BOM", "[assembly-variant]") {
    const auto pcb = kr::read_kicad_pcb(board);
    for (const std::string& csv : std::vector<std::string>{
             "", "Qty,Value\n1,10k", "Refs,Reference\nR1,R2", "Refs,Qty\nR1,\n",
             header + "R3-R1,10k,Lib:R,1,,B1", header + "R1,10k,Lib:R,1,maybe,B1",
             header + "R1,10k", header + "R1-C3,10k,Lib:R,3,,B1", header + ",x,y,1,,z",
             header + "R1-R999999999,10k,Lib:R,1,,B1"}) {
        CAPTURE(csv);
        const auto report = kr::audit_assembly_variant(pcb, options("B", csv));
        CHECK(has(report, kr::AssemblyIssue::Unassessed));
    }
    auto duplicate = board;
    duplicate.replace(duplicate.find("\"R2\""), 4, "\"R1\"");
    const auto ambiguous = kr::audit_assembly_variant(kr::read_kicad_pcb(duplicate), options("B", header + b1));
    CHECK(ambiguous.parts[0].status == "unassessed");
    CHECK(ambiguous.parts[1].status == "unassessed");
    auto missing = board;
    missing.replace(missing.find("\"B1\"", missing.find("\"R2\"")), 4, "\"\"");
    auto opt = options("B", header + b1 + b23 + manual);
    const auto report = kr::audit_assembly_variant(kr::read_kicad_pcb(missing), opt);
    CHECK(report.parts[1].status == "unassessed");
    CHECK(kr::format_assembly_variant_json(report).find("assembly.unassessed") != std::string::npos);
    for (const auto* bad : {"\"open", "x\"y", "\"closed\"x"}) {
        opt.bom_csv = header + bad;
        CHECK_THROWS_AS(kr::audit_assembly_variant(pcb, opt), std::invalid_argument);
    }
}

TEST_CASE("Assembly checks the variant declarations and grouped CSV identities", "[assembly-variant]") {
    const auto pcb = kr::read_kicad_pcb(board);
    auto opt = options("B", header + b1 + b23 + manual);
    opt.project_json = R"({"schematic":{"variants":["A"]}})";
    CHECK_THROWS_AS(kr::audit_assembly_variant(pcb, opt), std::invalid_argument);
    opt.project_json = R"({"schematic":{"variants":["B"]}})";
    opt.bom_csv.reset();
    CHECK_THROWS_AS(kr::audit_assembly_variant(pcb, opt), std::invalid_argument);
    opt.bom_csv = "\xef\xbb\xbfReference,Value,Footprint,Quantity,DNP,Manufacturer Part Number,Variant,Revision,ExcludeDNP\n"
                  "R1,10k,Lib:R,1,DNP,B1,B,C,false\n"
                  "R2-3,10k,Lib:R,2,,B1,B,C,false\n"
                  "J1,Manual,Lib:J,1,,J,B,C,false";
    CHECK(kr::audit_assembly_variant(pcb, opt).findings.empty());
    auto override_text = board;
    override_text.insert(override_text.find("(field"), R"((field (name "Value") (value "1k"))
        (field (name "Footprint") (value "Lib:S")) (field (name "Reference") (value "R01")))");
    auto changed = kr::audit_assembly_variant(kr::read_kicad_pcb(override_text),
        options("A", header + "R01-R01,1k,Lib:S,1,,ALT\n" + a2 + a3 + manual));
    CHECK(changed.parts[0].reference == "R01");
    CHECK(changed.parts[0].package == "Lib:S");
    CHECK(changed.parts[0].value == "1k");
    REQUIRE(changed.findings.size() == 1);
    CHECK(changed.findings.front().issue == kr::AssemblyIssue::Alternate);
}

TEST_CASE("Assembly refuses stale exports and invalid variant data", "[assembly-variant]") {
    const auto pcb = kr::read_kicad_pcb(board);
    auto opt = options("B", header);
    opt.variant = "Unknown";
    CHECK_THROWS_AS(kr::audit_assembly_variant(pcb, opt), std::invalid_argument);
    opt.variant = "A";
    CHECK_THROWS_AS(kr::audit_assembly_variant(pcb, opt), std::invalid_argument);
    opt.bom_variant = "A";
    opt.bom_revision = "D";
    CHECK_THROWS_AS(kr::audit_assembly_variant(pcb, opt), std::invalid_argument);
    for (const auto* s : {"Variant\nR1,B", "Revision\nR1,Z", "ExcludeDNP\nR1,true"}) {
        opt = options("A", std::string("Refs,") + s);
        CHECK_THROWS_AS(kr::audit_assembly_variant(pcb, opt), std::invalid_argument);
    }
    for (const auto* invalid : {"{", R"({"schematic":{"variants":4}})", R"({"schematic":{"variants":[{}]}})"}) {
        opt.project_json = invalid;
        CHECK_THROWS_AS(kr::audit_assembly_variant(pcb, opt), std::invalid_argument);
    }
    for (const auto* invalid : {"(dnp maybe)", "(dnp no)) (variant (name \"A\""}) {
        auto bad = board;
        bad.replace(bad.find("(dnp no)"), 8, invalid);
        CHECK_THROWS(kr::audit_assembly_variant(kr::read_kicad_pcb(bad), options("A", header)));
    }
}

TEST_CASE("The BOM must identify fit unless the export excludes DNP", "[assembly-variant][review199]") {
    const auto pcb = kr::read_kicad_pcb(board);
    const std::string no_fit = "Refs,Value,Footprint,Qty,MPN\n";
    const std::string fitted = "R2-R3,10k,Lib:R,2,B1\nJ1,Manual,Lib:J,1,J\n";
    auto opt = options("B", no_fit + "R1,10k,Lib:R,1,B1\n" + fitted);
    const auto report = kr::audit_assembly_variant(pcb, opt);
    CHECK(report.parts[0].dnp);
    CHECK_FALSE(report.parts[1].dnp);
    for (const auto& part : report.parts) {
        if (!part.in_bom) continue;
        CHECK(part.status == "unassessed");
        CHECK(std::any_of(report.findings.begin(), report.findings.end(), [&](const auto& f) {
            return f.issue == kr::AssemblyIssue::Unassessed && f.object_id == part.object_id;
        }));
    }
    opt.exclude_dnp = true;
    opt.bom_csv = no_fit + fitted;
    CHECK(kr::audit_assembly_variant(pcb, opt).findings.empty());

    opt = options("B", header + "R1,10k,Lib:R,1, \tDNP  ,B1\nR2-R3,10k,Lib:R,2, \t ,B1\n" + manual);
    CHECK(kr::audit_assembly_variant(pcb, opt).findings.empty());
}

TEST_CASE("An in-memory footprint without a source node stays unassessed", "[assembly-variant][review199]") {
    kr::KiCadPcb pcb;
    auto& fp = pcb.footprints.emplace_back();
    fp.reference = "R1";
    fp.library_id = "Lib:R";
    fp.value = "10k";
    fp.uuid = "a";
    fp.layer = "F.Cu";
    kr::BoardAuditOptions audit;
    audit.assembly_variant.emplace().project_json = "{}";
    for (int state = 0; state < 4; ++state) {
        CAPTURE(state);
        if (state == 1) pcb.root = kr::parse_kicad_sexpr("(kicad_pcb)");
        if (state == 2) fp.top_level_index = pcb.root.size();
        if (state == 3) {
            pcb.root = kr::parse_kicad_sexpr(R"((kicad_pcb (footprint "Lib:R" (path "/wrong"))))");
            pcb.root.is_list = false;
        }
        const auto report = kr::audit_assembly_variant(pcb, *audit.assembly_variant);
        REQUIRE(report.parts.size() == 1);
        const auto& part = report.parts.front();
        CHECK(part.reference == "R1");
        CHECK(part.path.empty());
        CHECK(part.status == "unassessed");
        const auto full = kr::audit_board(pcb, nullptr, audit);
        REQUIRE(full.assembly_variant);
        CHECK(full.assembly_variant->parts.front().object_id == part.object_id);
        CHECK(full.finding_witnesses.geometry.find_object(part.object_id) != nullptr);
    }
}

TEST_CASE("A malformed duplicate cannot leave a verified part", "[assembly-variant][review199]") {
    const auto pcb = kr::read_kicad_pcb(board);
    for (const std::string bad : {"R1,10k\n", "R1,10k,Lib:R,1,DNP,B1,extra\n"}) {
        CAPTURE(bad);
        const auto opt = options("B", header + b1 + bad + b23 + manual);
        const auto report = kr::audit_assembly_variant(pcb, opt);
        CHECK(report.parts[0].status == "violated");
        CHECK(report.parts[1].status == "verified");
        for (auto issue : {kr::AssemblyIssue::Duplicate, kr::AssemblyIssue::Unassessed}) {
            CHECK(std::any_of(report.findings.begin(), report.findings.end(), [&](const auto& f) {
                return f.issue == issue && f.row == 3 && f.reference == "R1" &&
                       f.object_id == report.parts[0].object_id;
            }));
        }
    }
    const auto opt = options("B", "Refs,Value,Footprint,Qty,DNP,MPN,Variant,Revision,ExcludeDNP\n"
                                  "R1,10k,Lib:R,1,DNP,B1,B,C,false\nR1,10k\n");
    const auto report = kr::audit_assembly_variant(pcb, opt);
    CHECK(report.parts[0].status == "violated");
    CHECK(has(report, kr::AssemblyIssue::Duplicate));
}

TEST_CASE("Named variants need consistent board and project declarations", "[assembly-variant][review199]") {
    auto opt = options("A", header + a1 + a2 + a3 + manual);
    const std::string list = R"((variants (variant (name "A")) (variant (name "B"))))";
    for (auto replacement : {"", "(variants)", R"((variants (variant (name "")) (variant (name "A"))))"}) {
        auto text = board;
        text.replace(text.find(list), list.size(), replacement);
        const auto pcb = kr::read_kicad_pcb(text);
        CHECK_THROWS_AS(kr::audit_assembly_variant(pcb, opt), std::invalid_argument);
    }
    const auto pcb = kr::read_kicad_pcb(board);
    for (auto invalid : {R"({"schematic":{"variants":[]}})", R"({"schematic":4})", R"({"schematic":null})"}) {
        opt.project_json = invalid;
        CHECK_THROWS_AS(kr::audit_assembly_variant(pcb, opt), std::invalid_argument);
    }
    for (auto valid : {"{}", R"({"schematic":{}})"}) {
        opt.project_json = valid;
        CHECK(kr::audit_assembly_variant(pcb, opt).findings.empty());
    }
}

TEST_CASE("Part number aliases have the same priority in either order", "[assembly-variant][review199]") {
    for (bool reverse : {false, true}) {
        for (const std::string short_name : {"", "  ", "Preferred"}) {
            CAPTURE(reverse, short_name);
            const auto pair = [&](const std::string& a, const std::string& b) {
                return reverse ? b + a : a + b;
            };
            const auto props = pair("(property \"MPN\" \"" + short_name + "\")",
                                    R"((property "Manufacturer Part Number" "Base"))");
            const auto fields = pair("(field (name \"MPN\") (value \"" + short_name + "\"))",
                                     R"((field (name "Manufacturer Part Number") (value "Alternate")))");
            const auto pcb = kr::read_kicad_pcb(
                R"((kicad_pcb (variants (variant (name "A"))) (footprint "Lib:R" (layer "F.Cu")
                    (uuid "a") (path "/r") (property "Reference" "R1") (property "Value" "10k"))" +
                props + "(variant (name \"A\")" + fields + ")))");
            kr::AssemblyVariantOptions opt;
            opt.project_json = project;
            const bool preferred = short_name == "Preferred";
            const std::string name = preferred ? "MPN" : "Manufacturer Part Number";
            auto base = kr::audit_assembly_variant(pcb, opt);
            REQUIRE(base.parts.size() == 1);
            CHECK(base.parts[0].mpn == (preferred ? "Preferred" : "Base"));
            CHECK(base.parts[0].mpn_source == "property." + name);
            opt.variant = "A";
            auto variant = kr::audit_assembly_variant(pcb, opt);
            CHECK(variant.parts[0].mpn == (preferred ? "Preferred" : "Alternate"));
            CHECK(variant.parts[0].mpn_source == "variant[A].field." + name);
        }
    }
}

TEST_CASE("The assembly CLI gives identical reports at one and four threads", "[assembly-variant]") {
    namespace fs = std::filesystem;
    const auto dir = fs::temp_directory_path() / "kr_test_assembly_variant_199";
    fs::create_directories(dir);
    const auto path = (dir / "unit.kicad_pcb").string();
    const auto bom = (dir / "unit.csv").string();
    const auto json = (dir / "audit.json").string();
    const auto html = (dir / "audit.html").string();
    std::ofstream(path, std::ios::binary) << board;
    std::ofstream(dir / "unit.kicad_pro") << project;
    auto read = [](const std::string& file) {
        std::ifstream in(file, std::ios::binary);
        std::ostringstream data;
        data << in.rdbuf();
        return data.str();
    };
    std::ostringstream out, err;
    for (const std::string variant : {"A", "B"}) {
        for (const bool filter : {true, false}) {
            const std::string data = header + manual + (variant == "A" ? a1 + a3 + (filter ? "" : a2)
                                                                       : b23 + (filter ? "" : b1));
            std::ofstream(bom, std::ios::binary) << data;
            std::string first_json, first_html;
            for (const auto* threads : {"1", "4"}) {
                std::vector<std::string> args{"--pcb-in", path, "--threads", threads,
                    "--assembly-variant", variant, "--assembly-bom", bom, "--bom-variant", variant,
                    "--bom-revision", "C", "--audit-json", json, "--report-html", html};
                if (filter) args.push_back("--bom-exclude-dnp");
                const int rc = kr::run_cli(args, out, err);
                INFO(out.str());
                INFO(err.str());
                REQUIRE(rc == 0);
                const auto j = read(json), h = read(html);
                kr::detail::JsonValue root;
                std::string error;
                REQUIRE(kr::detail::StrictJsonParser(j).parse(root, error));
                const auto& list = root.obj_val.at("assembly_variant").obj_val;
                REQUIRE(list.at("findings").arr_val.empty());
                REQUIRE(list.at("parts").arr_val.size() == 5);
                CHECK(list.at("variant").str_val == variant);
                for (const auto& part : list.at("parts").arr_val)
                    CHECK(h.find(part.obj_val.at("object_id").str_val) != std::string::npos);
                if (first_json.empty()) { first_json = j; first_html = h; }
                CHECK(j == first_json);
                CHECK(h == first_html);
                CHECK(read(path) == board);
                CHECK(read(bom) == data);
            }
        }
    }
    std::ofstream(bom, std::ios::binary) << header + "J1,Manual,Lib:J,3,,<wrong>\n";
    CHECK(kr::run_cli({"--pcb-in", path, "--assembly-bom", bom, "--report-html", html}, out, err) == 0);
    CHECK(read(html).find("assembly.quantity") != std::string::npos);
    CHECK(kr::run_cli({"--pcb-in", path, "--assembly-list"}, out, err) == 0);
    CHECK(kr::run_cli({"--assembly-variant"}, out, err) != 0);
    CHECK(kr::run_cli({"--assembly-list"}, out, err) != 0);
    CHECK(kr::run_cli({"--assembly-list", "--preflight", "--input", path}, out, err) != 0);
    CHECK(kr::run_cli({"--pcb-in", path, "--assembly-list", "--dc-cases", bom}, out, err) != 0);
    CHECK(kr::run_cli({"--pcb-in", path, "--assembly-variant", "unknown"}, out, err) != 0);
    CHECK(kr::run_cli({"--pcb-in", path, "--assembly-bom", bom, "--audit-json", bom}, out, err) != 0);
    CHECK(kr::run_cli({"--pcb-in", path, "--bom-variant", "A"}, out, err) != 0);
    CHECK(read(path) == board);
    auto base = board;
    base.replace(base.find("(rev \"C\")"), 9, "(rev \"\")");
    std::ofstream(path, std::ios::binary) << base;
    std::ofstream(bom, std::ios::binary) << header + b23 + manual;
    CHECK(kr::run_cli({"--pcb-in", path, "--assembly-bom", bom, "--bom-variant", "",
                       "--bom-revision", "", "--audit-json", json}, out, err) == 0);
    kr::detail::JsonValue base_report;
    std::string parse_error;
    REQUIRE(kr::detail::StrictJsonParser(read(json)).parse(base_report, parse_error));
    const auto& base_list = base_report.obj_val.at("assembly_variant").obj_val;
    CHECK(base_list.at("findings").arr_val.empty());
    CHECK(base_list.at("variant").str_val.empty());
    CHECK(base_list.at("revision").str_val.empty());
    CHECK(kr::run_cli({"--pcb-in", path, "--assembly-bom", bom, "--bom-variant", "",
                       "--bom-variant", ""}, out, err) != 0);
    CHECK(kr::run_cli({"--pcb-in", path, "--assembly-variant", ""}, out, err) != 0);
    CHECK(kr::run_cli({"--pcb-in", path, "--assembly-bom", ""}, out, err) != 0);
    CHECK(kr::run_cli({"--pcb-in", path, "--assembly-bom", bom, "--bom-revision", "--audit-board"},
                      out, err) != 0);
    base.replace(base.find("(rev \"\")"), 8, "(rev \"-A\")");
    std::ofstream(path, std::ios::binary) << base;
    CHECK(kr::run_cli({"--pcb-in", path, "--assembly-bom", bom, "--bom-revision", "-A"}, out, err) == 0);
    fs::remove_all(dir);
}
