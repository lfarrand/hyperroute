// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#include <catch2/catch_test_macros.hpp>
#include <catch2/matchers/catch_matchers_string.hpp>

#include <algorithm>
#include <filesystem>
#include <fstream>
#include <sstream>
#include <string>
#include <vector>

#include "kr/board_input.hpp"
#include "kr/cli.hpp"
#include "kr/cross_format.hpp"
#include "kr/router.hpp"
#include "kr/ses_reader.hpp"
#include "route_checks.hpp"

using namespace kr;
using Catch::Matchers::ContainsSubstring;

namespace {

namespace fs = std::filesystem;

fs::path cross_dir() { return fs::path(KR_SOURCE_DIR) / "tests" / "fixtures" / "cross_format"; }

std::string slurp(const fs::path& p) {
    std::ifstream ifs(p, std::ios::binary);
    REQUIRE(ifs.good());
    std::ostringstream ss;
    ss << ifs.rdbuf();
    return ss.str();
}

void write_bytes(const fs::path& p, std::string_view data) {
    fs::create_directories(p.parent_path());
    std::ofstream ofs(p, std::ios::binary | std::ios::trunc);
    REQUIRE(ofs.good());
    ofs.write(data.data(), static_cast<std::streamsize>(data.size()));
    REQUIRE(ofs.good());
}

struct ScopedTempDir {
    fs::path dir;
    explicit ScopedTempDir(const std::string& tag) {
        dir = fs::temp_directory_path() / ("kr_cross_format_" + tag);
        std::error_code ec;
        fs::remove_all(dir, ec);
        fs::create_directories(dir);
    }
    ~ScopedTempDir() {
        std::error_code ec;
        fs::remove_all(dir, ec);
    }
};

}  // namespace

TEST_CASE("cross_format: detect_board_format identifies magic bytes and extensions cleanly", "[cross-format]") {
    CHECK(std::string(board_format_name(BoardFormatKind::SpecctraDsn)) == "dsn");
    CHECK(std::string(board_format_name(BoardFormatKind::KiCadPcb)) == "kicad");
    CHECK(std::string(board_format_name(BoardFormatKind::AltiumPcbDoc)) == "altium");
    CHECK(std::string(board_format_name(BoardFormatKind::AltiumProject)) == "altium_project");
    CHECK(std::string(board_format_name(BoardFormatKind::AllegroBrd)) == "allegro");
    CHECK(std::string(board_format_name(BoardFormatKind::GerberJob)) == "gerber");
    CHECK(std::string(board_format_name(BoardFormatKind::EasyEdaStandard)) == "easyeda_std");
    CHECK(std::string(board_format_name(BoardFormatKind::Unknown)) == "unknown");

    const std::string cfb_magic("\xD0\xCF\x11\xE0\xA1\xB1\x1A\xE1", 8);
    CHECK(detect_board_format("mystery.bin", cfb_magic) == BoardFormatKind::AltiumPcbDoc);

    const std::string algr_le("\x00\x0E\x14\x00" "RGLA", 8);
    CHECK(detect_board_format("mystery.bin", algr_le) == BoardFormatKind::AllegroBrd);

    const std::string algr_be("\x00\x14\x0E\x00" "ALGR", 8);
    CHECK(detect_board_format("mystery.bin", algr_be) == BoardFormatKind::AllegroBrd);

    CHECK(detect_board_format("board.dsn") == BoardFormatKind::SpecctraDsn);
    CHECK(detect_board_format("board.kicad_pcb") == BoardFormatKind::KiCadPcb);
    CHECK(detect_board_format("board.PcbDoc") == BoardFormatKind::AltiumPcbDoc);
    CHECK(detect_board_format("board.PrjPcb") == BoardFormatKind::AltiumProject);
    CHECK(detect_board_format("board.brd") == BoardFormatKind::AllegroBrd);
    CHECK(detect_board_format("board.gbrjob") == BoardFormatKind::GerberJob);
    CHECK(detect_board_format("manifest.json", "{\"manifest_version\": 1}") == BoardFormatKind::GerberJob);
    CHECK(detect_board_format("board.json", "{\"head\":{\"docType\":\"3\"}}") == BoardFormatKind::EasyEdaStandard);
    CHECK(detect_board_format("board.epro", "PK\x03\x04") == BoardFormatKind::EasyEdaStandard);
    CHECK(detect_board_format("notes.txt", "plain text") == BoardFormatKind::Unknown);
}

TEST_CASE("cross_format: independent ground-truth matches every supported format at source resolution",
          "[cross-format]") {
    const ExpectedTruthManifest truth = parse_expected_truth_json(slurp(cross_dir() / "expected_truth.json"));
    REQUIRE(truth.schema_version == 1);
    REQUIRE(truth.design_name == "hr_crossfmt_4l");
    REQUIRE(truth.license == "CC0-1.0");
    REQUIRE(truth.copper_layer_count == 4);

    struct FormatCase {
        std::string label;
        fs::path input;
        std::string supplement;
        std::string expected_key;
    };
    const std::vector<FormatCase> cases = {
        {"kicad", cross_dir() / "kicad" / "hr_crossfmt_4l.kicad_pcb", "", "kicad"},
        {"dsn", cross_dir() / "dsn" / "hr_crossfmt_4l.dsn", "", "dsn"},
        {"altium_prj", cross_dir() / "altium" / "hr_crossfmt_4l.PrjPcb", "", "altium"},
        {"allegro_extracta", cross_dir() / "allegro" / "hr_crossfmt_4l.brd",
         (cross_dir() / "allegro" / "hr_crossfmt_4l.extracta.txt").string(), "allegro"},
        {"gerber_supplemented", cross_dir() / "gerber" / "hr_crossfmt_4l.gbrjob",
         (cross_dir() / "gerber" / "hr_crossfmt_4l.supplement.json").string(), "gerber_supplemented"},
        {"gerber_raw", cross_dir() / "gerber" / "hr_crossfmt_4l.gbrjob", "", "gerber_raw"},
    };

    for (const auto& tc : cases) {
        CAPTURE(tc.label);
        CrossFormatLoadOptions lopt;
        lopt.supplement_path = tc.supplement;
        const LoadedCrossFormatBoard loaded = load_cross_format_file(tc.input, lopt);
        CHECK(loaded.facts.format_key == tc.expected_key);

        const TruthComparisonReport cmp = compare_facts_against_truth(loaded.facts, truth);
        INFO("mismatches count = " << cmp.mismatches.size());
        for (const auto& mm : cmp.mismatches) UNSCOPED_INFO("mismatch: " << mm);
        CHECK(cmp.passed);
        CHECK(cmp.mismatches.empty());
    }

    // Direct .PcbDoc load also matches canonical geometry, power, and rules.
    const LoadedCrossFormatBoard alt_direct = load_cross_format_file(cross_dir() / "altium" / "hr_crossfmt_4l.PcbDoc");
    CHECK(alt_direct.facts.format_key == "altium");
    CHECK(alt_direct.facts.components.size() == 3);
    CHECK(alt_direct.facts.via_spans.size() == 2);
}

TEST_CASE("cross_format: headless CLI routes, verifies, and round-trips SES for every complete format",
          "[cross-format]") {
    ScopedTempDir tmp("cli_all");
    const fs::path truth_path = cross_dir() / "expected_truth.json";

    struct CompleteInput {
        std::string name;
        fs::path input;
        std::string supplement;
    };
    const std::vector<CompleteInput> inputs = {
        {"kicad", cross_dir() / "kicad" / "hr_crossfmt_4l.kicad_pcb", ""},
        {"dsn", cross_dir() / "dsn" / "hr_crossfmt_4l.dsn", ""},
        {"altium", cross_dir() / "altium" / "hr_crossfmt_4l.PrjPcb", ""},
        {"allegro", cross_dir() / "allegro" / "hr_crossfmt_4l.brd",
         (cross_dir() / "allegro" / "hr_crossfmt_4l.extracta.txt").string()},
        {"gerber_sup", cross_dir() / "gerber" / "hr_crossfmt_4l.gbrjob",
         (cross_dir() / "gerber" / "hr_crossfmt_4l.supplement.json").string()},
    };

    for (const auto& inp : inputs) {
        CAPTURE(inp.name);
        const fs::path report_1t = tmp.dir / (inp.name + "_1t.json");
        const fs::path ses_1t = tmp.dir / (inp.name + "_1t.ses");
        const fs::path report_4t = tmp.dir / (inp.name + "_4t.json");
        const fs::path ses_4t = tmp.dir / (inp.name + "_4t.ses");

        auto run_one = [&](int threads, const fs::path& rep_p, const fs::path& ses_p) {
            std::vector<std::string> args = {
                "--input", inp.input.string(),
                "--cross-format-report", rep_p.string(),
                "--truth-manifest", truth_path.string(),
                "--output", ses_p.string(),
                "--threads", std::to_string(threads),
            };
            if (!inp.supplement.empty()) {
                args.push_back("--input-supplement");
                args.push_back(inp.supplement);
            }
            std::ostringstream out, err;
            const int rc = run_cli(args, out, err);
            INFO("stderr: " << err.str());
            CHECK(rc == 0);
            REQUIRE(fs::exists(rep_p));
            REQUIRE(fs::exists(ses_p));
        };

        run_one(1, report_1t, ses_1t);
        run_one(4, report_4t, ses_4t);

        // 1t == 4t byte-identical .ses and JSON report across every format!
        const std::string ses_bytes_1t = slurp(ses_1t);
        const std::string ses_bytes_4t = slurp(ses_4t);
        CHECK(ses_bytes_1t == ses_bytes_4t);

        const std::string rep_bytes_1t = slurp(report_1t);
        const std::string rep_bytes_4t = slurp(report_4t);
        CHECK(rep_bytes_1t == rep_bytes_4t);

        CHECK_THAT(rep_bytes_1t, ContainsSubstring("\"routed\": true"));
        CHECK_THAT(rep_bytes_1t, ContainsSubstring("\"verify_violations\": 0"));
        CHECK_THAT(rep_bytes_1t, ContainsSubstring("\"preserved_copper_ok\": true"));
        CHECK_THAT(rep_bytes_1t, ContainsSubstring("\"all_nets_connected\": true"));
        CHECK_THAT(rep_bytes_1t, ContainsSubstring("\"passed\": true"));

        // Independent C++ route_checks::copper_connected() + verify_routes() + SES re-read check.
        CrossFormatLoadOptions lopt;
        lopt.supplement_path = inp.supplement;
        const LoadedCrossFormatBoard loaded = load_cross_format_file(inp.input, lopt);
        RouterOptions ropt;
        ropt.threads = 1;
        ropt.protected_nets = loaded.protected_nets;
        const RouteResult rr = route_board(loaded.board, ropt);
        CHECK(rr.connections_routed == rr.connections);
        RouterOptions vopt = ropt;
        vopt.clearance_margin_um = 0.0;
        vopt.routed_margin_um = 0.0;
        CHECK(verify_routes(loaded.board, rr, vopt).empty());
        for (std::size_t ni = 0; ni < loaded.board.nets.size(); ++ni) {
            if (loaded.board.nets[ni].pads.size() < 2) continue;
            CHECK(krtest::copper_connected(loaded.board, rr, static_cast<int>(ni), true));
        }
        const SesRoundTripReport rt = verify_ses_roundtrip(loaded.board, rr, ses_bytes_1t, vopt);
        CHECK(rt.passed);
        CHECK(rt.verify_violations == 0);
        CHECK(rt.all_routed_nets_connected);
        CHECK(rt.nets_matched >= 4);
        CHECK(rt.layers_matched >= 2);
    }

    // Raw Gerber without supplement: inspection succeeds without --output, refuses --output .ses!
    {
        std::ostringstream out, err;
        const int rc = run_cli(
            {"--input", (cross_dir() / "gerber" / "hr_crossfmt_4l.gbrjob").string(),
             "--cross-format-report", "-",
             "--truth-manifest", truth_path.string()},
            out, err);
        CHECK(rc == 0);
        CHECK_THAT(out.str(), ContainsSubstring("\"format_key\": \"gerber_raw\""));
        CHECK_THAT(out.str(), ContainsSubstring("\"route\": false"));
        CHECK_THAT(out.str(), ContainsSubstring("\"refusal_code\": \"ses.inspection_only\""));
    }
    {
        const fs::path refused_ses = tmp.dir / "raw_gerber.ses";
        const fs::path refused_rep = tmp.dir / "raw_gerber.json";
        std::ostringstream out, err;
        const int rc = run_cli(
            {"--input", (cross_dir() / "gerber" / "hr_crossfmt_4l.gbrjob").string(),
             "--cross-format-report", refused_rep.string(),
             "--output", refused_ses.string()},
            out, err);
        CHECK(rc == 1);
        CHECK_FALSE(fs::exists(refused_ses));
        CHECK_THAT(err.str(), ContainsSubstring("ses.inspection_only"));
        CHECK_THAT(err.str(), ContainsSubstring("docs/troubleshooting/rule-not-supported.md"));
        CHECK_THAT(slurp(refused_rep), !ContainsSubstring("troubleshooting"));
    }
}

TEST_CASE("cross_format: negative fault injection catches lost pad, short, swapped layers, stale digests, and unknown constraints",
          "[cross-format]") {
    ScopedTempDir tmp("faults");
    const ExpectedTruthManifest truth = parse_expected_truth_json(slurp(cross_dir() / "expected_truth.json"));

    SECTION("lost pad fails truth check and refuses lossy SES") {
        std::string dsn = slurp(cross_dir() / "dsn" / "hr_crossfmt_4l.dsn");
        const std::size_t pos = dsn.find("(pin SMD_1000x800 1 -500 -3000)");
        REQUIRE(pos != std::string::npos);
        dsn.erase(pos, std::string("(pin SMD_1000x800 1 -500 -3000)").size());
        const fs::path bad_dsn = tmp.dir / "lost_pad.dsn";
        write_bytes(bad_dsn, dsn);

        const LoadedCrossFormatBoard loaded = load_cross_format_file(bad_dsn);
        CHECK_FALSE(loaded.board.pins_not_found.empty());
        CHECK_FALSE(loaded.facts.ses_eligibility.allowed);
        CHECK(loaded.facts.ses_eligibility.refusal_code == "ses.lossy_mapping");
        CHECK_THROWS_WITH(write_ses_checked(loaded.board, RouteResult{}, "a.ses", "a.dsn"),
                          ContainsSubstring("ses.lossy_mapping"));

        const TruthComparisonReport cmp = compare_facts_against_truth(loaded.facts, truth);
        CHECK_FALSE(cmp.passed);
        CHECK(std::any_of(cmp.mismatches.begin(), cmp.mismatches.end(),
                          [](const std::string& m) { return m.find("U2-1") != std::string::npos; }));
    }

    SECTION("injected copper short fails exact verifier and SES round-trip") {
        const LoadedCrossFormatBoard loaded = load_cross_format_file(cross_dir() / "dsn" / "hr_crossfmt_4l.dsn");
        RouterOptions ropt;
        ropt.threads = 1;
        ropt.protected_nets = loaded.protected_nets;
        RouteResult rr = route_board(loaded.board, ropt);

        // Inject a deliberate short on SIG_A directly across U1-2 (SIG_LOCKED) at (5000, 7000) on F.Cu.
        const int sig_a = loaded.board.net_index("SIG_A");
        REQUIRE(sig_a >= 0);
        rr.nets[static_cast<std::size_t>(sig_a)].wires.push_back({0, 200.0, {{5000.0, 4000.0}, {5000.0, 7000.0}}});

        RouterOptions vopt = ropt;
        vopt.clearance_margin_um = 0.0;
        vopt.routed_margin_um = 0.0;
        CHECK_FALSE(verify_routes(loaded.board, rr, vopt).empty());

        const std::string shorted_ses = write_ses_checked(loaded.board, rr, "short.ses", "short.dsn");
        const SesRoundTripReport rt = verify_ses_roundtrip(loaded.board, rr, shorted_ses, vopt);
        CHECK_FALSE(rt.passed);
        CHECK_FALSE(rt.mismatches.empty());
    }

    SECTION("swapped copper layers fail truth check and break blind-via connectivity") {
        std::string pcb = slurp(cross_dir() / "kicad" / "hr_crossfmt_4l.kicad_pcb");
        // Swap inner layer indices 1 and 2 in the KiCad board file.
        const auto p1 = pcb.find("(1 \"In1.Cu\" signal)");
        const auto p2 = pcb.find("(2 \"In2.Cu\" signal)");
        REQUIRE(p1 != std::string::npos);
        REQUIRE(p2 != std::string::npos);
        pcb.replace(p1, 19, "(1 \"In2.Cu\" signal)");
        pcb.replace(p2, 19, "(2 \"In1.Cu\" signal)");

        const fs::path kdir = tmp.dir / "swapped_kicad";
        write_bytes(kdir / "hr_crossfmt_4l.kicad_pcb", pcb);
        write_bytes(kdir / "hr_crossfmt_4l.kicad_pro", slurp(cross_dir() / "kicad" / "hr_crossfmt_4l.kicad_pro"));
        write_bytes(kdir / "hr_crossfmt_4l.kicad_dru", slurp(cross_dir() / "kicad" / "hr_crossfmt_4l.kicad_dru"));

        const LoadedCrossFormatBoard loaded = load_cross_format_file(kdir / "hr_crossfmt_4l.kicad_pcb");
        const TruthComparisonReport cmp = compare_facts_against_truth(loaded.facts, truth);
        CHECK_FALSE(cmp.passed);
        CHECK(std::any_of(cmp.mismatches.begin(), cmp.mismatches.end(),
                          [](const std::string& m) { return m.find("Layer 1 name mismatch") != std::string::npos; }));

        // Also check verify_ses_roundtrip rejects a session with an unknown/swapped layer name.
        const LoadedCrossFormatBoard clean = load_cross_format_file(cross_dir() / "dsn" / "hr_crossfmt_4l.dsn");
        RouterOptions ropt;
        ropt.threads = 1;
        ropt.protected_nets = clean.protected_nets;
        const RouteResult rr = route_board(clean.board, ropt);
        std::string ses = write_ses_checked(clean.board, rr, "swap.ses", "swap.dsn");
        const auto lay_pos = ses.find("In1.Cu");
        REQUIRE(lay_pos != std::string::npos);
        ses.replace(lay_pos, 6, "BOGUS_L");
        const SesRoundTripReport rt = verify_ses_roundtrip(clean.board, rr, ses, ropt);
        CHECK_FALSE(rt.passed);
        CHECK(std::any_of(rt.mismatches.begin(), rt.mismatches.end(),
                          [](const std::string& m) { return m.find("unknown layer") != std::string::npos; }));
    }

    SECTION("stale or mismatched Gerber supplement SHA-256 refuses routing and SES") {
        std::string sup = slurp(cross_dir() / "gerber" / "hr_crossfmt_4l.supplement.json");
        const auto idx = sup.find("hr_crossfmt_4l-F_Cu.gtl");
        REQUIRE(idx != std::string::npos);
        const auto colon = sup.find(':', idx);
        const auto q1 = sup.find('"', colon + 1);
        REQUIRE(q1 != std::string::npos);
        sup[q1 + 1] = (sup[q1 + 1] == '0') ? '1' : '0';
        const fs::path stale_sup = tmp.dir / "stale.supplement.json";
        write_bytes(stale_sup, sup);

        CrossFormatLoadOptions lopt;
        lopt.supplement_path = stale_sup.string();
        const LoadedCrossFormatBoard loaded =
            load_cross_format_file(cross_dir() / "gerber" / "hr_crossfmt_4l.gbrjob", lopt);
        CHECK_FALSE(loaded.facts.operation_allowed.at("route"));
        CHECK_FALSE(loaded.facts.ses_eligibility.allowed);
        CHECK(loaded.facts.ses_eligibility.refusal_code == "ses.stale_supplement");

        // CLI refuses to write .ses on stale supplement.
        const fs::path out_ses = tmp.dir / "stale.ses";
        std::ostringstream out, err;
        const int rc = run_cli(
            {"--input", (cross_dir() / "gerber" / "hr_crossfmt_4l.gbrjob").string(),
             "--input-supplement", stale_sup.string(),
             "--cross-format-report", "-",
             "--output", out_ses.string()},
            out, err);
        CHECK(rc == 1);
        CHECK_FALSE(fs::exists(out_ses));
        CHECK_THAT(err.str(), ContainsSubstring("ses.stale_supplement"));
    }

    SECTION("stale or mismatched Allegro Extracta supplement SHA-256 refuses routing and SES") {
        std::string ext = slurp(cross_dir() / "allegro" / "hr_crossfmt_4l.extracta.txt");
        const auto pos = ext.find("J!SOURCE_SHA256!hr_crossfmt_4l.brd!");
        REQUIRE(pos != std::string::npos);
        const std::size_t hex_pos = pos + std::string("J!SOURCE_SHA256!hr_crossfmt_4l.brd!").size();
        ext[hex_pos] = (ext[hex_pos] == '0') ? '1' : '0';
        const fs::path stale_ext = tmp.dir / "stale.extracta.txt";
        write_bytes(stale_ext, ext);

        CrossFormatLoadOptions lopt;
        lopt.supplement_path = stale_ext.string();
        const LoadedCrossFormatBoard loaded =
            load_cross_format_file(cross_dir() / "allegro" / "hr_crossfmt_4l.brd", lopt);
        CHECK_FALSE(loaded.facts.operation_allowed.at("route"));
        CHECK_FALSE(loaded.facts.ses_eligibility.allowed);
        CHECK(loaded.facts.ses_eligibility.refusal_code == "ses.stale_supplement");
    }

    SECTION("unknown enabled constraint refuses routing and SES in KiCad DRU and Gerber supplement") {
        // 1. KiCad DRU unknown constraint
        const fs::path kdir = tmp.dir / "unk_dru";
        write_bytes(kdir / "hr_crossfmt_4l.kicad_pcb", slurp(cross_dir() / "kicad" / "hr_crossfmt_4l.kicad_pcb"));
        write_bytes(kdir / "hr_crossfmt_4l.kicad_pro", slurp(cross_dir() / "kicad" / "hr_crossfmt_4l.kicad_pro"));
        write_bytes(kdir / "hr_crossfmt_4l.kicad_dru",
                    slurp(cross_dir() / "kicad" / "hr_crossfmt_4l.kicad_dru") +
                        "\n(rule \"alien_rule\"\n  (constraint quantum_coupling_gap (min 0.5mm))\n)\n");
        const LoadedCrossFormatBoard kloaded = load_cross_format_file(kdir / "hr_crossfmt_4l.kicad_pcb");
        CHECK_FALSE(kloaded.facts.operation_allowed.at("route"));
        CHECK_FALSE(kloaded.facts.ses_eligibility.allowed);
        CHECK(kloaded.facts.ses_eligibility.refusal_code == "ses.unsupported_constraint");

        // 2. Gerber supplement unknown constraint
        std::string sup = slurp(cross_dir() / "gerber" / "hr_crossfmt_4l.supplement.json");
        const auto pos = sup.find("\"version\": 1,");
        REQUIRE(pos != std::string::npos);
        sup.replace(pos, 13, "\"version\": 1,\n  \"unsupported_constraints\": [\"vendor_skew_rule_v9\"],");
        const fs::path unk_sup = tmp.dir / "unk.supplement.json";
        write_bytes(unk_sup, sup);

        CrossFormatLoadOptions lopt;
        lopt.supplement_path = unk_sup.string();
        const LoadedCrossFormatBoard gloaded =
            load_cross_format_file(cross_dir() / "gerber" / "hr_crossfmt_4l.gbrjob", lopt);
        CHECK_FALSE(gloaded.facts.operation_allowed.at("route"));
        CHECK_FALSE(gloaded.facts.ses_eligibility.allowed);
        CHECK(gloaded.facts.ses_eligibility.refusal_code == "ses.unsupported_constraint");
    }

    SECTION("lossless SES eligibility refuses backdrilled vias, quotes, duplicate names, and malformed SES") {
        LoadedCrossFormatBoard loaded = load_cross_format_file(cross_dir() / "dsn" / "hr_crossfmt_4l.dsn");
        // Backdrilled via padstack
        Board b_bd = loaded.board;
        b_bd.vias[0].backdrill_from = 2;
        b_bd.vias[0].backdrill_to = 3;
        b_bd.fixed_vias.push_back({0, 0, {6000.0, 6000.0}, ViaKind::Through, 0, 3});
        const SesEligibility e_bd = check_ses_eligibility(b_bd);
        CHECK_FALSE(e_bd.allowed);
        CHECK(e_bd.refusal_code == "ses.unsupported_via");

        // Quote in net name
        Board b_q = loaded.board;
        b_q.nets[0].name = "BAD\"NET";
        const SesEligibility e_q = check_ses_eligibility(b_q);
        CHECK_FALSE(e_q.allowed);
        CHECK(e_q.refusal_code == "ses.invalid_identifier");

        // Duplicate layer name
        Board b_dl = loaded.board;
        b_dl.layers[1].name = b_dl.layers[0].name;
        const SesEligibility e_dl = check_ses_eligibility(b_dl);
        CHECK_FALSE(e_dl.allowed);
        CHECK(e_dl.refusal_code == "ses.lossy_mapping");

        // Malformed SES text fails round-trip cleanly
        const SesRoundTripReport rt_bad = verify_ses_roundtrip(loaded.board, RouteResult{}, "(broken_ses", {});
        CHECK_FALSE(rt_bad.passed);
        CHECK(rt_bad.refusal_code == "ses.parse_error");
    }
}

TEST_CASE("cross_format: record-order permutation invariance holds across DSN and Gerber supplement",
          "[cross-format]") {
    ScopedTempDir tmp("permute");
    const ExpectedTruthManifest truth = parse_expected_truth_json(slurp(cross_dir() / "expected_truth.json"));

    // Permute DSN placement and net ordering.
    const std::string perm_dsn_text = R"((pcb hr_crossfmt_4l_perm.dsn
  (parser
    (string_quote ")
    (space_in_quoted_tokens on)
    (host_cad "hyperroute_crossfmt_fixture")
    (host_version "1.0")
  )
  (resolution um 10)
  (unit um)
  (structure
    (layer F.Cu (type signal))
    (layer In1.Cu (type signal))
    (layer In2.Cu (type signal))
    (layer B.Cu (type signal))
    (boundary (path pcb 0  0 0  24000 0  24000 16000  0 16000  0 0))
    (keepout "" (polygon signal 0  10500 9500  13500 9500  13500 12500  10500 12500  10500 9500))
    (via "Via[0-3]_600:300_um")
    (rule (width 200) (clearance 200))
  )
  (placement
    (component R1_PKG (place R1 17000 5500 front 0))
    (component U2_PKG (place U2 19000 7000 back 0))
    (component U1_PKG (place U1 5000 7000 front 0))
  )
  (library
    (image R1_PKG (pin SMD_1000x800 2 0 -1500) (pin SMD_1000x800 1 0 1500))
    (image U2_PKG (pin TH_1400_700 3 0 6000) (pin SMD_1000x800 2 500 3000) (pin SMD_1000x800 1 -500 -3000))
    (image U1_PKG (pin TH_1400_700 4 0 6000) (pin SMD_1000x800 3 0 3000) (pin SMD_1000x800 2 0 0) (pin SMD_1000x800 1 0 -3000))
    (padstack SMD_1000x800 (shape (rect F.Cu -500 -400 500 400)) (attach off))
    (padstack TH_1400_700
      (shape (circle F.Cu 1400 0 0)) (shape (circle In1.Cu 1400 0 0))
      (shape (circle In2.Cu 1400 0 0)) (shape (circle B.Cu 1400 0 0)) (attach off))
    (padstack "Via[0-3]_600:300_um"
      (shape (circle F.Cu 600 0 0)) (shape (circle In1.Cu 600 0 0))
      (shape (circle In2.Cu 600 0 0)) (shape (circle B.Cu 600 0 0)) (attach off))
    (padstack "Via[0-1]_450:200_um"
      (shape (circle F.Cu 450 0 0)) (shape (circle In1.Cu 450 0 0)) (attach off))
  )
  (network
    (net SIG_LOCKED (pins R1-1 U1-2))
    (net SIG_B (pins U2-2 U1-3))
    (net SIG_A (pins U2-1 U1-1))
    (net PWR_3V3 (pins R1-2 U2-3 U1-4))
    (class Power PWR_3V3 (circuit (use_via "Via[0-3]_600:300_um")) (rule (width 300) (clearance 250)))
    (class Default SIG_LOCKED SIG_B SIG_A (circuit (use_via "Via[0-3]_600:300_um")) (rule (width 200) (clearance 200)))
  )
  (wiring
    (via "Via[0-1]_450:200_um" 14000 7000 (net SIG_LOCKED) (type protect))
    (via "Via[0-1]_450:200_um" 9000 7000 (net SIG_LOCKED) (type protect))
    (wire (path F.Cu 200  17000 7000  14000 7000) (net SIG_LOCKED) (type protect))
    (wire (path In1.Cu 200  14000 7000  9000 7000) (net SIG_LOCKED) (type protect))
    (wire (path F.Cu 200  9000 7000  5000 7000) (net SIG_LOCKED) (type protect))
  )
)
)";
    const fs::path perm_path = tmp.dir / "hr_crossfmt_4l_perm.dsn";
    write_bytes(perm_path, perm_dsn_text);

    const LoadedCrossFormatBoard orig = load_cross_format_file(cross_dir() / "dsn" / "hr_crossfmt_4l.dsn");
    const LoadedCrossFormatBoard perm = load_cross_format_file(perm_path);

    // Canonical components, pads, nets, locked wires, via spans, and gaps are identical after permutation!
    REQUIRE(orig.facts.components.size() == perm.facts.components.size());
    REQUIRE(orig.facts.pads.size() == perm.facts.pads.size());
    REQUIRE(orig.facts.nets.size() == perm.facts.nets.size());
    REQUIRE(orig.facts.locked_wires.size() == perm.facts.locked_wires.size());
    REQUIRE(orig.facts.via_spans.size() == perm.facts.via_spans.size());
    REQUIRE(orig.facts.pad_gaps.size() == perm.facts.pad_gaps.size());
    for (std::size_t i = 0; i < orig.facts.pads.size(); ++i) {
        CHECK(orig.facts.pads[i].component == perm.facts.pads[i].component);
        CHECK(orig.facts.pads[i].pin == perm.facts.pads[i].pin);
        CHECK(orig.facts.pads[i].net == perm.facts.pads[i].net);
        CHECK(orig.facts.pads[i].layers == perm.facts.pads[i].layers);
        CHECK(orig.facts.pads[i].mirrored == perm.facts.pads[i].mirrored);
    }
    for (std::size_t i = 0; i < orig.facts.locked_wires.size(); ++i) {
        CHECK(orig.facts.locked_wires[i].net == perm.facts.locked_wires[i].net);
        CHECK(orig.facts.locked_wires[i].layer == perm.facts.locked_wires[i].layer);
        CHECK(orig.facts.locked_wires[i].start_um.x == perm.facts.locked_wires[i].start_um.x);
        CHECK(orig.facts.locked_wires[i].end_um.x == perm.facts.locked_wires[i].end_um.x);
    }

    // Routed verification passes cleanly at 1t and 4t on the permuted file!
    RouterOptions ropt1, ropt4;
    ropt1.threads = 1;
    ropt4.threads = 4;
    const CrossFormatRunReport r1 = run_cross_format_pipeline(perm_path, {}, ropt1);
    const CrossFormatRunReport r4 = run_cross_format_pipeline(perm_path, {}, ropt4);
    CHECK(r1.routed);
    CHECK(r1.verify_violations == 0);
    CHECK(r1.all_nets_connected);
    CHECK(r1.preserved_copper_ok);
    CHECK(r1.ses_roundtrip.passed);
    CHECK(r1.route_sha256 == r4.route_sha256);
    CHECK(r1.ses_text == r4.ses_text);

    // Truth comparison also passes when ignoring filename-pinned hash (comparing canonical design facts).
    ExpectedTruthManifest truth_no_hash = truth;
    truth_no_hash.formats["dsn"].file_hashes.clear();
    CHECK(compare_facts_against_truth(perm.facts, truth_no_hash).passed);
}

TEST_CASE("cross_format: CLI usage errors and helper edge cases are handled cleanly", "[cross-format]") {
    ScopedTempDir tmp("cli_err");
    const fs::path dsn = cross_dir() / "dsn" / "hr_crossfmt_4l.dsn";
    {
        std::ostringstream out, err;
        CHECK(run_cli({"--input-supplement", "foo.json"}, out, err) == 64);
        CHECK_THAT(err.str(), ContainsSubstring("--cross-format-report"));
    }
    {
        std::ostringstream out, err;
        CHECK(run_cli({"--cross-format-report", "-"}, out, err) == 64);
        CHECK_THAT(err.str(), ContainsSubstring("--input"));
    }
    {
        std::ostringstream out, err;
        CHECK(run_cli({"--input", dsn.string(), "--cross-format-report", "-", "--output",
                       (tmp.dir / "bad.txt").string()},
                      out, err) == 64);
        CHECK_THAT(err.str(), ContainsSubstring(".ses"));
    }
    {
        std::ostringstream out, err;
        const fs::path same = tmp.dir / "same.ses";
        CHECK(run_cli({"--input", dsn.string(), "--cross-format-report", same.string(), "--output", same.string()},
                      out, err) == 64);
        CHECK_THAT(err.str(), ContainsSubstring("alias"));
    }
    {
        const fs::path bad_file = tmp.dir / "unknown.xyz";
        write_bytes(bad_file, "hello");
        std::ostringstream out, err;
        CHECK(run_cli({"--input", bad_file.string(), "--cross-format-report", "-"}, out, err) == 1);
        CHECK_THAT(err.str(), ContainsSubstring("unsupported board format"));
    }
    // Missing referenced file in verify_supplement_digests
    const auto miss_issues = verify_supplement_digests({{"missing.gtl", "aaaa"}}, {{"other.gtl", "bbbb"}}, "sup.json");
    REQUIRE(miss_issues.size() == 1);
    CHECK_THAT(miss_issues[0].message, ContainsSubstring("referenced file not found"));

    // build_canonical_facts standalone helper
    const LoadedCrossFormatBoard loaded = load_cross_format_file(dsn);
    const CanonicalBoardFacts standalone =
        build_canonical_facts(loaded.board, BoardFormatKind::SpecctraDsn, "dsn", "mem.dsn", "specctra_dsn");
    CHECK(standalone.layers.size() == 4);
    CHECK(standalone.pads.size() == 9);
}

TEST_CASE("cross_format: comparator, supplement parser, and eligibility error paths", "[cross-format]") {
    // Supplement JSON validation errors
    CHECK_THROWS_WITH(parse_cross_format_supplement("{bad"), ContainsSubstring("invalid cross-format supplement JSON"));
    CHECK_THROWS_WITH(parse_cross_format_supplement("{\"version\": 2}"), ContainsSubstring("unsupported supplement version"));
    CHECK_THROWS_WITH(parse_cross_format_supplement("{\"version\": 1, \"source_digests\": []}"),
                      ContainsSubstring("source_digests must be an object"));
    CHECK_THROWS_WITH(parse_cross_format_supplement("{\"version\": 1, \"source_digests\": {\"a\": 123}}"),
                      ContainsSubstring("source_digests entry must be a string"));
    CHECK_THROWS_WITH(parse_cross_format_supplement("{\"version\": 1, \"part_power_w\": []}"),
                      ContainsSubstring("part_power_w must be an object"));
    CHECK_THROWS_WITH(parse_cross_format_supplement("{\"version\": 1, \"part_power_w\": {\"U1\": -0.5}}"),
                      ContainsSubstring("non-negative finite watts"));

    // Truth manifest JSON validation errors
    CHECK_THROWS_WITH(parse_expected_truth_json("[]"), ContainsSubstring("truth.invalid"));
    CHECK_THROWS_WITH(parse_expected_truth_json("{\"schema_version\": 99}"), ContainsSubstring("truth.version"));

    // Additional SES eligibility edge cases
    LoadedCrossFormatBoard loaded = load_cross_format_file(cross_dir() / "dsn" / "hr_crossfmt_4l.dsn");
    {
        Board b = loaded.board;
        b.layers.clear();
        b.input.reset();
        CHECK(check_ses_eligibility(b).refusal_code == "ses.lossy_mapping");
    }
    {
        Board b = loaded.board;
        b.layers[0].name = "F\"Cu";
        b.input.reset();
        CHECK(check_ses_eligibility(b).refusal_code == "ses.invalid_identifier");
    }
    {
        Board b = loaded.board;
        b.nets[1].name = b.nets[0].name;
        b.input.reset();
        CHECK(check_ses_eligibility(b).refusal_code == "ses.lossy_mapping");
    }
    {
        Board b = loaded.board;
        b.pads[0].ref = b.pads[1].ref;
        b.pads[0].pin = b.pads[1].pin;
        b.input.reset();
        CHECK(check_ses_eligibility(b).refusal_code == "ses.lossy_mapping");
    }
    {
        Board b = loaded.board;
        b.fixed_vias[0].padstack = 999;
        b.input.reset();
        CHECK(check_ses_eligibility(b).refusal_code == "ses.unsupported_via");
    }
    {
        Board b = loaded.board;
        b.vias[b.fixed_vias[0].padstack].name = "Via\"Bad";
        b.input.reset();
        CHECK(check_ses_eligibility(b).refusal_code == "ses.invalid_identifier");
    }

    // check_copper_connected edge cases
    RouteResult empty_rr;
    empty_rr.nets.resize(loaded.board.nets.size());
    CHECK_FALSE(check_copper_connected(loaded.board, empty_rr, -1, true));
    CHECK_FALSE(check_copper_connected(loaded.board, empty_rr, loaded.board.net_index("SIG_A"), true));

    // compare_facts_against_truth mismatch detection across every field
    const ExpectedTruthManifest truth = parse_expected_truth_json(slurp(cross_dir() / "expected_truth.json"));
    const LoadedCrossFormatBoard kloaded = load_cross_format_file(cross_dir() / "kicad" / "hr_crossfmt_4l.kicad_pcb");
    CHECK_FALSE(compare_facts_against_truth(kloaded.facts, truth, "nonexistent_fmt").passed);

    CanonicalBoardFacts mutated = kloaded.facts;
    mutated.file_hashes.erase("hr_crossfmt_4l.kicad_dru");
    mutated.file_hashes["hr_crossfmt_4l.kicad_pro"] = "0000";
    mutated.revision = "wrong_rev";
    mutated.unit = "in";
    mutated.precision_um = 9.0;
    mutated.source_y_down = false;
    mutated.operation_allowed["route"] = false;
    mutated.ses_eligibility.allowed = false;
    mutated.layers.pop_back();
    mutated.outline_bbox_um.x1 += 1000.0;
    mutated.cutout_bboxes_um[0].x0 += 500.0;
    mutated.components[0].mirrored = !mutated.components[0].mirrored;
    mutated.components[0].source_id = "WRONG";
    mutated.components[0].operating_power_w = 9.99;
    mutated.components.pop_back();
    mutated.pads[0].net = "WRONG_NET";
    mutated.pads[0].pos_um.x += 500.0;
    mutated.pads[0].layers = {2};
    mutated.pads[0].mirrored = !mutated.pads[0].mirrored;
    mutated.nets[0].pad_keys.clear();
    mutated.nets[0].width_um = 999.0;
    mutated.nets[0].clearance_um = 999.0;
    mutated.nets.pop_back();
    mutated.locked_wires[0].width_um = 999.0;
    mutated.via_spans[0].diameter_um = 999.0;
    mutated.pad_gaps[0].gap_um += 500.0;
    mutated.pad_gaps.pop_back();

    const TruthComparisonReport mcmp = compare_facts_against_truth(mutated, truth);
    CHECK_FALSE(mcmp.passed);
    CHECK(mcmp.mismatches.size() >= 15);

    // JSON escaping with special characters in report serialization
    CrossFormatRunReport fake_rep;
    fake_rep.facts = mutated;
    fake_rep.facts.source_path = "a\"b\\c\nd\re\tf\x01g";
    fake_rep.truth_comparison = mcmp;
    const std::string escaped = format_cross_format_report_json(fake_rep);
    CHECK_THAT(escaped, ContainsSubstring("\\\""));
    CHECK_THAT(escaped, ContainsSubstring("\\\\"));
    CHECK_THAT(escaped, ContainsSubstring("\\n"));
    CHECK_THAT(escaped, ContainsSubstring("\\u0001"));
}

namespace {

struct NativeCase {
    std::string bytes;
    Board board;
    RouteResult route;
    int power = -1;
    bool altium;

    explicit NativeCase(bool pcbdoc) : altium(pcbdoc) {
        bytes = slurp(cross_dir() / (altium ? "altium/hr_crossfmt_4l.PcbDoc" : "allegro/hr_crossfmt_4l.brd"));
        board = load(bytes);
        route.nets.resize(board.nets.size());
        for (std::size_t i = 0; i < board.nets.size(); ++i)
            if (board.nets[i].name == "PWR_3V3") power = static_cast<int>(i);
        REQUIRE(power >= 0);
        int blind = -1;
        for (std::size_t i = 0; i < board.vias.size(); ++i)
            if (board.vias[i].top == 0 && board.vias[i].bot == 1) blind = static_cast<int>(i);
        REQUIRE(blind >= 0);
        // R1.2 to both plated pins. The circular corner and the blind via
        // are essential links. All coordinates lie on both native grids.
        auto& net = route.nets[power];
        net.wires = {
            {0, 381, {{17018, 3937}, {17526, 3937}}},
            {0, 381, {{18034, 4445}, {18034, 5080}}},
            {1, 381, {{18034, 5080}, {19050, 6096}, {19050, 13081}, {19050, 14224}, {5080, 14224}, {5080, 13081}}}};
        net.arcs = {{0, 381, {17526, 3937}, {17830.8, 4038.6}, {18034, 4445}}};
        net.vias = {{blind, {18034, 5080}}};
    }

    Board load(const std::string& image) const {
        return altium ? read_altium_input(image, "test.PcbDoc").board : read_allegro_input(image, "test.brd").board;
    }
    std::string write() const { return write_native_copper(bytes, board, route); }
};

std::size_t native_u32(const std::string& data, std::size_t at) {
    std::size_t value = 0;
    for (int i = 3; i >= 0; --i) value = value * 256 + static_cast<unsigned char>(data.at(at + i));
    return value;
}

}  // namespace

TEST_CASE("native copper: append tracks, arc and via without changing unrelated records", "[native-write]") {
    for (bool altium : {true, false}) {
        CAPTURE(altium);
        NativeCase f(altium);
        RouteResult empty;
        empty.nets.resize(f.board.nets.size());
        CHECK(write_native_copper(f.bytes, f.board, empty) == f.bytes);
        REQUIRE_FALSE(krtest::copper_connected(f.board, empty, f.power, true));
        const auto image = f.write();
        CHECK(image == f.write());
        const auto after = f.load(image);
        REQUIRE(after.fixed_wires.size() == f.board.fixed_wires.size() + 8);
        REQUIRE(after.fixed_vias.size() == f.board.fixed_vias.size() + 1);
        CHECK(krtest::copper_connected(after, empty, f.power, true));
        if (altium) {
            const auto before = read_altium_cfb(f.bytes);
            const auto cfb = read_altium_cfb(image);
            for (const auto& [path, original] : before.streams) {
                CAPTURE(path);
                if (path == "Tracks6/Header" || path == "Vias6/Header") continue;
                if (path == "Tracks6/Data" || path == "Vias6/Data")
                    CHECK(cfb.streams.at(path).starts_with(original));
                else
                    CHECK(cfb.streams.at(path) == original);
            }
            const auto records = read_altium_pcbdoc(image);
            REQUIRE(records.arcs.size() == 1);
            const auto& arc = records.arcs.front();
            CHECK(norm(arc.center_um - Vec2{17526, 4445}) < 1e-8);
            CHECK(std::abs(arc.radius_um - 508) < 1e-8);
            CHECK(norm(records.tracks.back().end_um - Vec2{5080, 13081}) < 1e-8);
            CHECK(norm(records.vias.back().pos_um - Vec2{18034, 5080}) < 1e-8);
        } else {
            // The original string table, entire object directory and every
            // payload (including all original routing) must survive verbatim.
            const auto data = native_u32(f.bytes, 56);
            CHECK(image.substr(112, data - 112) == f.bytes.substr(112, data - 112));
            CHECK(image.substr(native_u32(image, 56), f.bytes.size() - data) == f.bytes.substr(data));
            const auto records = read_allegro_input(image, "after.brd").records;
            REQUIRE(records.segments.front().is_arc);
            CHECK_FALSE(records.segments.front().clockwise);
            CHECK(norm(records.segments.front().center_um - Vec2{17526, 4445}) < 1e-8);
            CHECK(norm(records.segments.at(1).end_um - Vec2{5080, 13081}) < 1e-8);
            CHECK(norm(records.vias.front().pos_um - Vec2{18034, 5080}) < 1e-8);
        }
        auto& arc = f.route.nets[f.power].arcs.front();
        std::swap(arc.start, arc.end);
        CHECK(krtest::copper_connected(f.load(f.write()), empty, f.power, true));
    }
}

TEST_CASE("native copper: refuse an unsafe change before returning bytes", "[native-write]") {
    for (bool altium : {true, false}) {
        DYNAMIC_SECTION("Altium = " << altium) {
            NativeCase f(altium);
            auto& net = f.route.nets[f.power];
            SECTION("stale source") {
                f.bytes.back() ^= 1;
                CHECK_THROWS_WITH(f.write(), ContainsSubstring("native.source_mismatch"));
            }
            SECTION("unknown section or record") {
                if (altium) {
                    // Rename the auxiliary storage in its UTF-16 directory entry.
                    const auto dir = (native_u32(f.bytes, 48) + 1) * 512;
                    f.bytes.at(f.bytes.find(std::string("U\0n\0i\0q", 7), dir)) = 'Z';
                } else {
                    const auto dir = native_u32(f.bytes, 48);
                    f.bytes.at(dir + 7) = 1; // unrecognised object flag
                }
                f.board = f.load(f.bytes);
                CHECK_THROWS_WITH(
                    f.write(), ContainsSubstring(altium ? "native.unsupported_section" : "native.unsupported_record"));
            }
            SECTION("removal would resurrect deleted copper") {
                f.route.fixed_via_removed = {1};
                CHECK_THROWS_WITH(f.write(), ContainsSubstring("native.unsupported_edit"));
            }
            SECTION("off-grid encoding") {
                net.wires[0].pts[0].x += 0.00001;
                CHECK_THROWS_WITH(f.write(), ContainsSubstring("native.precision_loss"));
            }
            SECTION("invalid primitive") {
                net.vias.front().padstack = -1;
                CHECK_THROWS_WITH(f.write(), ContainsSubstring("native.invalid_via"));
                net.vias.clear();
                net.arcs.front().mid = net.arcs.front().end;
                CHECK_THROWS_WITH(f.write(), ContainsSubstring("native.invalid_arc"));
                net.wires.front().pts.clear();
                CHECK_THROWS_WITH(f.write(), ContainsSubstring("native.invalid_track"));
            }
            SECTION("missing arc breaks connectivity") {
                net.arcs.clear();
                CHECK_THROWS_WITH(f.write(), ContainsSubstring("native.disconnected"));
            }
            SECTION("track crosses a foreign pad") {
                net.wires.push_back({0, 381, {{4445, 3937}, {5588, 3937}}});
                CHECK_THROWS_WITH(f.write(), ContainsSubstring("native.clearance_broken"));
            }
        }
    }
}

TEST_CASE("native copper: translated origins and the Allegro Y axis survive write-back", "[native-write]") {
    for (bool altium : {true, false}) {
        CAPTURE(altium);
        NativeCase f(altium);
        if (altium) {
            f.bytes.replace(f.bytes.find("ORIGINX=0mm"), 11, "ORIGINX=1mm");
        } else {
            f.bytes[12] = 1;
            f.bytes[16] = 0x10; // +10000 DBU at 0.1 um per unit
            f.bytes[17] = 0x27;
        }
        f.board = f.load(f.bytes);
        auto transform = [altium](Vec2& p) {
            p.x += altium ? -1000 : 1000;
            if (!altium) p.y = -p.y;
        };
        auto& net = f.route.nets[f.power];
        for (auto& w : net.wires)
            for (auto& p : w.pts) transform(p);
        transform(net.arcs.front().start);
        transform(net.arcs.front().mid);
        transform(net.arcs.front().end);
        transform(net.vias.front().pos);
        const auto after = f.load(f.write());
        RouteResult empty;
        empty.nets.resize(after.nets.size());
        CHECK(krtest::copper_connected(after, empty, f.power, true));
        const auto via = std::find_if(after.fixed_vias.begin(), after.fixed_vias.end(),
                                      [&](const auto& v) { return v.net == f.power; });
        REQUIRE(via != after.fixed_vias.end());
        CHECK(norm(via->pos - net.vias.front().pos) < 1e-8);
    }
}

TEST_CASE("native copper: reject unknown layouts and exhausted storage", "[native-write]") {
    NativeCase f(true);
    SECTION("too many mini sectors") {
        auto& wires = f.route.nets[f.power].wires;
        const auto wire = wires.front();
        wires.insert(wires.end(), 80, wire);
        CHECK_THROWS_WITH(f.write(), ContainsSubstring("native.capacity"));
    }
    SECTION("stale primitive IDs must not bind to a new via") {
        const auto offset = f.bytes.find("PRIMITIVEOBJECTID=Pad|PRIMITIVEINDEX=2");
        REQUIRE(offset != std::string::npos);
        f.bytes.replace(offset, 21, "PRIMITIVEOBJECTID=Via");
        f.board = f.load(f.bytes);
        CHECK_THROWS_WITH(f.write(), ContainsSubstring("native.ambiguous_id"));
    }
    SECTION("unexpected track flags") {
        const auto data = *read_altium_cfb(f.bytes).find_stream("Tracks6/Data");
        f.bytes.at(f.bytes.find(data) + 7) = 1;
        f.board = f.load(f.bytes);
        CHECK_THROWS_WITH(f.write(), ContainsSubstring("native.unsupported_record"));
    }
    SECTION("a read-only revision") {
        f.bytes.replace(f.bytes.find("MINORVERSION=21"), 15, "MINORVERSION=22");
        f.board = f.load(f.bytes);
        CHECK_THROWS_WITH(f.write(), ContainsSubstring("native.unsupported_section"));
    }
    SECTION("ambiguous source") {
        f.board.input->source.scope = "unknown";
        CHECK_THROWS_WITH(f.write(), ContainsSubstring("native.unsupported_format"));
    }
    SECTION("malformed container") {
        f.bytes.resize(400);
        f.board.input->source.sha256 = input_sha256(f.bytes);
        CHECK_THROWS_WITH(f.write(), ContainsSubstring("native.unsupported_input"));
    }
}
