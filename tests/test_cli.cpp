// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#include <catch2/catch_test_macros.hpp>
#include <catch2/matchers/catch_matchers_string.hpp>

#include <cstdint>
#include <filesystem>
#include <fstream>
#include <regex>
#include <sstream>

#include "fixtures.hpp"
#include "kr/cli.hpp"
#include "kr/dsn_reader.hpp"
#include "kr/sexpr.hpp"
#include "kr/version.hpp"

using namespace kr;
using Catch::Matchers::ContainsSubstring;
using Catch::Matchers::StartsWith;
namespace fs = std::filesystem;

namespace {
struct Run {
    int code;
    std::string out, err;
};
Run cli(std::vector<std::string> args) {
    std::ostringstream o, e;
    int c = run_cli(args, o, e);
    return {c, o.str(), e.str()};
}
struct TempDir {
    fs::path path;
    TempDir() {
        path = fs::temp_directory_path() / ("kr_cli_" + std::to_string(reinterpret_cast<std::uintptr_t>(this)));
        fs::create_directories(path);
    }
    ~TempDir() {
        std::error_code ec;
        fs::remove_all(path, ec);
    }
    std::string file(const std::string& name, const std::string& content) const {
        auto p = path / name;
        std::ofstream(p, std::ios::binary) << content;  // binary: no CRLF translation on Windows
        return p.string();
    }
    std::string at(const std::string& name) const { return (path / name).string(); }
};
std::string good_dsn() {
    krtest::BoardSpec s;
    s.comps = {{"THT2", "R1", 5000, 5000}, {"THT2", "R2", 15000, 5000}};
    s.nets = {{"A", {"R1-2", "R2-1"}}};
    return krtest::make_dsn(s);
}
}  // namespace

TEST_CASE("cli: help, version and usage errors", "[cli]") {
    CHECK(cli({"--help"}).code == kExitOk);
    CHECK_THAT(cli({"-h"}).out, ContainsSubstring("Usage"));
    CHECK(cli({"--version"}).out == "hyperroute " KR_VERSION "\n");
    CHECK_THAT(cli({"--help"}).out, StartsWith("hyperroute " KR_VERSION " - "));
    CHECK(cli({}).code == kExitUsage);
    CHECK(cli({"--input"}).code == kExitUsage);
    CHECK(cli({"--bogus"}).code == kExitUsage);
    CHECK(cli({"--grid-um", "abc"}).code == kExitUsage);
    CHECK(cli({"--grid-um"}).code == kExitUsage);
    for (const char* opt : {"--grid-um", "--edge-clearance-um", "--min-clearance-um", "--hole-clearance-um", "--hole-to-hole-um",
                            "--via-cost", "--time-limit-s", "--stall-iterations"})
        CHECK(cli({opt, "-1"}).code == kExitUsage);
    CHECK(cli({"--max-iterations", "0"}).code == kExitUsage);
    CHECK(cli({"--threads", "0"}).code == kExitUsage);
    CHECK(cli({"--skip-net"}).code == kExitUsage);
    for (const char* bad : {"nan", "inf", "-inf", "1e20"}) {
        CHECK(cli({"--max-iterations", bad}).code == kExitUsage);
        CHECK(cli({"--grid-um", bad}).code == kExitUsage);
        CHECK(cli({"--time-limit-s", bad}).code == kExitUsage);
    }
    CHECK_THAT(cli({"--grid-um", "2e6"}).err, ContainsSubstring("must be between"));
    CHECK_THAT(cli({"--input", "a.dsn", "--output", "b.kicad_pcb"}).err, ContainsSubstring("must end in .ses"));
    CHECK_THAT(cli({"--input", "missing.dsn", "--output", "B.SES"}).err, ContainsSubstring("cannot open"));  // case-insensitive
    CHECK_THAT(cli({"--input", "a.kicad_pcb", "--output", "b.ses"}).err, ContainsSubstring("not the .kicad_pcb"));
}

TEST_CASE("cli: never overwrites its input", "[cli]") {
    TempDir d;
    std::string ses = d.file("board.ses", "(session x)");
    Run r = cli({"--input", ses, "--output", ses});
    CHECK(r.code == kExitUsage);
    CHECK_THAT(r.err, ContainsSubstring("overwrite the input"));
    std::ifstream in(ses);
    std::string content((std::istreambuf_iterator<char>(in)), {});
    CHECK(content == "(session x)");
}

TEST_CASE("cli: the report may not alias the input or the output", "[cli]") {
    TempDir d;
    std::string dsn = d.file("board.dsn", good_dsn());
    std::string out = d.file("board.ses", "previous session");
    Run r = cli({"--input", dsn, "--output", out, "--report", dsn});
    CHECK(r.code == kExitUsage);
    CHECK_THAT(r.err, ContainsSubstring("--report must not be"));
    CHECK(read_file(dsn) == good_dsn());
    r = cli({"--input", dsn, "--output", out, "--report", (d.path / "." / "board.ses").string()});
    CHECK(r.code == kExitUsage);
    CHECK(read_file(out) == "previous session");
}

TEST_CASE("cli: temporary files never clobber anything", "[cli]") {
    TempDir d;
    std::string dsn = d.file("board.dsn", good_dsn());
    // A file with the old fixed temp name must survive untouched.
    std::string decoy = d.file("board.ses.tmp", "do not touch");
    Run r = cli({"--input", dsn, "--output", d.at("board.ses")});
    CHECK(r.code == kExitOk);
    CHECK(read_file(decoy) == "do not touch");
    for (const auto& e : fs::directory_iterator(d.path))
        CHECK(e.path().filename().string().find(".kr-tmp-") == std::string::npos);
}

TEST_CASE("cli: a failed replace leaves the existing output alone", "[cli]") {
    TempDir d;
    std::string dsn = d.file("board.dsn", good_dsn());
    fs::create_directories(d.path / "taken.ses" / "keep");  // a directory cannot be replaced by a file
    Run r = cli({"--input", dsn, "--output", d.at("taken.ses")});
    CHECK(r.code == kExitError);
    CHECK_THAT(r.err, ContainsSubstring("existing output left unchanged"));
    CHECK(fs::is_directory(d.path / "taken.ses" / "keep"));
    for (const auto& e : fs::directory_iterator(d.path))
        CHECK(e.path().filename().string().find(".kr-tmp-") == std::string::npos);
}

TEST_CASE("cli: names a session cannot represent are an error, not a rename", "[cli]") {
    TempDir d;
    std::string dsn = d.file("q.dsn",
                             "(pcb q (parser (string_quote ')) (structure (layer F.Cu) (layer B.Cu)"
                             " (boundary (rect pcb 0 0 20000 10000)) (rule (width 250) (clearance 200)))"
                             " (placement (component I (place A 5000 5000) (place B 15000 5000)))"
                             " (library (image I (pin P 1 0 0)) (padstack P (shape (circle signal 1600))))"
                             " (network (net 'odd \"name' (pins A-1 B-1))))");
    Run r = cli({"--input", dsn, "--output", d.at("q.ses"), "--edge-clearance-um", "300"});
    CHECK(r.code == kExitError);
    CHECK_THAT(r.err, ContainsSubstring("double quote"));
    CHECK_FALSE(fs::exists(d.at("q.ses")));
}

TEST_CASE("cli: missing or malformed input fails without writing", "[cli]") {
    TempDir d;
    Run r = cli({"--input", d.at("nope.dsn"), "--output", d.at("o.ses")});
    CHECK(r.code == kExitError);
    CHECK_FALSE(fs::exists(d.at("o.ses")));
    std::string bad = d.file("bad.dsn", "(pcb x (structure");
    r = cli({"--input", bad, "--output", d.at("o.ses")});
    CHECK(r.code == kExitError);
    CHECK_THAT(r.err, ContainsSubstring("line"));
    CHECK_FALSE(fs::exists(d.at("o.ses")));
}

TEST_CASE("cli: routes a board, writes the session and a report", "[cli]") {
    TempDir d;
    std::string dsn = d.file("board.dsn", good_dsn());
    std::string out = d.at("board.ses"), rep = d.at("report.json");
    d.file("board.ses", "old content");  // existing output is replaced
    Run r = cli({"--input", dsn, "--output", out, "--report", rep, "-v", "--grid-um", "100", "--edge-clearance-um", "300",
                 "--min-clearance-um", "150", "--clearance-margin-um", "5", "--hole-clearance-um", "200", "--hole-to-hole-um",
                 "200", "--max-iterations", "10", "--stall-iterations", "3", "--via-cost", "8", "--time-limit-s", "60",
                 "--threads", "2", "--no-cleanup", "--partial-negotiation"});
    INFO(r.err);
    CHECK(r.code == kExitOk);
    CHECK_THAT(r.out, ContainsSubstring("routed 1/1"));
    CHECK_THAT(r.err, ContainsSubstring("board: 2 layers"));
    CHECK_FALSE(fs::exists(out + ".tmp"));
    SNode ses = parse_sexpr(read_file(out));
    CHECK(ses.head() == "session");
    std::string report = read_file(rep);
    CHECK_THAT(report, ContainsSubstring("\"connections_routed\": 1"));
    CHECK_THAT(report, ContainsSubstring("\"unrouted_details\": []"));
    CHECK_THAT(report, ContainsSubstring("\"expansions\": "));
    CHECK_THAT(report, ContainsSubstring("\"searches\": "));
    CHECK_THAT(report, !ContainsSubstring("  \"expansions\": 0,"));  // the total (indented); a phase may do none
    CHECK_THAT(report, ContainsSubstring("\"stopped_early\": false"));
    CHECK_THAT(report, ContainsSubstring("\"unrouted_nets\": []"));
    // skipping the only net leaves nothing to route
    Run sk = cli({"--input", dsn, "--output", out, "--skip-net", "A", "--report", rep});
    CHECK(sk.code == kExitOk);
    CHECK_THAT(read_file(rep), ContainsSubstring("\"nets_skipped\": 1"));
}

TEST_CASE("cli: pads off the board are not counted, and the summary and the report say so", "[cli][off_board]") {
    TempDir d;
    krtest::BoardSpec s;
    s.comps = {{"TP1", "A", 3000, 5000}, {"TP1", "B", 17000, 5000}, {"TP1", "X", 30000, 5000}, {"TP1", "E", 10000, 500},
               {"TP1", "Y", 30000, 8000}};
    s.nets = {{"N", {"A-1", "B-1", "X-1"}}, {"M", {"E-1", "Y-1"}}};
    std::string dsn = d.file("o.dsn", krtest::make_dsn(s));
    std::string rep = d.at("o.json");
    Run r = cli({"--input", dsn, "--output", d.at("o.ses"), "--report", rep, "--edge-clearance-um", "300"});
    INFO(r.err);
    // Every pad on the board is joined: complete, and exit 0, with what was left out beside it.
    CHECK(r.code == kExitOk);
    CHECK_THAT(r.out, ContainsSubstring("routed 1/1 connections (2 off the board, not counted: 3 pads not wholly inside "
                                        "the outline), 1/1 nets complete"));
    CHECK_THAT(r.err, ContainsSubstring("note: pad X-1 (net N) is outside the board outline; not routed, not counted"));
    CHECK_THAT(r.err, !ContainsSubstring("unrouted nets:"));
    std::string report = read_file(rep);
    CHECK_THAT(report, ContainsSubstring("\"connections\": 1,"));
    CHECK_THAT(report, ContainsSubstring("\"connections_routed\": 1,"));
    CHECK_THAT(report, ContainsSubstring("\"connections_off_board\": 2,"));
    CHECK_THAT(report, ContainsSubstring("{\"pad\": \"E-1\", \"net\": \"M\", \"why\": \"across the board outline\""));
    CHECK_THAT(report, ContainsSubstring("{\"pad\": \"X-1\", \"net\": \"N\", \"why\": \"outside the board outline\", "
                                         "\"x_mm\": 30.000, \"y_mm\": 5.000}"));
    CHECK_THAT(report, ContainsSubstring("\"unrouted_nets\": []"));
    CHECK_THAT(report, ContainsSubstring("\"nets_to_route\": 1,"));

    // One pad left, across the outline: the summary says "1 pad".
    s.comps = {{"TP1", "A", 3000, 5000}, {"TP1", "B", 17000, 5000}, {"TP1", "E", 10000, 500}};
    s.nets = {{"N", {"A-1", "B-1", "E-1"}}};
    dsn = d.file("e.dsn", krtest::make_dsn(s));
    r = cli({"--input", dsn, "--output", d.at("e.ses"), "--report", rep, "--edge-clearance-um", "300"});
    CHECK(r.code == kExitOk);
    CHECK_THAT(r.out, ContainsSubstring("(1 off the board, not counted: 1 pad not wholly inside the outline)"));
    CHECK_THAT(read_file(rep), ContainsSubstring("\"why\": \"across the board outline\""));

    // A pad off the board on a net that is not routed (one pad): named, with nothing left out.
    s.nets = {{"N", {"A-1", "B-1"}}, {"LONE", {"E-1"}}};
    dsn = d.file("l.dsn", krtest::make_dsn(s));
    r = cli({"--input", dsn, "--output", d.at("l.ses"), "--report", rep, "--edge-clearance-um", "300"});
    CHECK(r.code == kExitOk);
    CHECK_THAT(r.out, ContainsSubstring("routed 1/1 connections (0 off the board, not counted: 1 pad not wholly inside"));

    // No pad off the board: the line and the report are as they were, with empty fields.
    s.comps = {{"TP1", "A", 3000, 5000}, {"TP1", "B", 17000, 5000}};
    s.nets = {{"N", {"A-1", "B-1"}}};
    dsn = d.file("n.dsn", krtest::make_dsn(s));
    r = cli({"--input", dsn, "--output", d.at("n.ses"), "--report", rep, "--edge-clearance-um", "300"});
    CHECK(r.code == kExitOk);
    CHECK_THAT(r.out, ContainsSubstring("routed 1/1 connections, 1/1 nets complete"));
    CHECK_THAT(r.out, !ContainsSubstring("off the board"));
    // (no newline in the expected text: the report is a text file, CRLF on Windows)
    CHECK_THAT(read_file(rep), ContainsSubstring("\"connections_off_board\": 0,"));
    CHECK_THAT(read_file(rep), ContainsSubstring("\"off_board_pads\": [],"));
    CHECK_THAT(cli({"--help"}).out, ContainsSubstring("not wholly inside the board outline is off the board"));
}

TEST_CASE("cli: partial results exit with code 2 and list unrouted nets", "[cli]") {
    TempDir d;
    krtest::BoardSpec s;
    s.comps = {{"TP1", "A", 3000, 5000}, {"TP1", "B", 17000, 5000}, {"TP1", "C", 10000, 5000}};
    s.nets = {{"N\\x", {"A-1", "B-1"}}, {"M", {"C-1", "A-1"}}};
    // A keepout on each layer by name: on the word "signal" it would be a cut-out of the board,
    // and the pad in it off the board and not counted (plan item 36).
    s.extra_structure = "    (keepout \"\" (circle F.Cu 2400 17000 5000))\n    (keepout \"\" (circle B.Cu 2400 17000 5000))\n";
    std::string dsn = d.file("p.dsn", krtest::make_dsn(s));
    std::string rep = d.at("p.json");
    Run r = cli({"--input", dsn, "--output", d.at("p.ses"), "--report", rep, "--edge-clearance-um", "300", "-v"});
    CHECK(r.code == kExitPartial);
    CHECK_THAT(r.err, ContainsSubstring("unrouted nets:"));
    CHECK_THAT(r.err, ContainsSubstring("  N\\x: no legal grid terminal"));  // -v lists the reasons
    std::string report = read_file(rep);
    CHECK_THAT(report, ContainsSubstring("\"N\\\\x\""));
    // (no newlines in the expected text: the report is a text file, CRLF on Windows)
    CHECK_THAT(report, ContainsSubstring("\"unrouted_details\": ["));
    CHECK_THAT(report, ContainsSubstring("{\"net\": \"N\\\\x\", \"missing\": 1, \"reasons\": [\"no legal grid terminal"));
    CHECK(fs::exists(d.at("p.ses")));
}

TEST_CASE("cli: a pin the DSN names and no part has is reported and exits with code 2", "[cli][pinref]") {
    TempDir d;
    krtest::BoardSpec s;
    s.comps = {{"THT2", "R1", 5000, 5000}, {"THT2", "R2", 15000, 5000}};
    s.nets = {{"A", {"R1-2", "R2-1"}}, {"Lost (1)", {"R1-1", "\"TA-999\"-1", "U9-\"A 1\""}}};
    std::string dsn = d.file("m.dsn", krtest::make_dsn(s));
    std::string rep = d.at("m.json");
    // Without -v: the condition is not a warning that only a verbose run shows.
    Run r = cli({"--input", dsn, "--output", d.at("m.ses"), "--report", rep});
    INFO(r.err);
    CHECK(r.code == kExitPartial);  // everything the router saw is routed; the board is not
    CHECK_THAT(r.out, ContainsSubstring("routed 1/1 connections"));
    CHECK_THAT(r.out, ContainsSubstring("2 more connections not attempted: 2 pins in the DSN not found"));
    CHECK_THAT(r.err, ContainsSubstring("pin not found: net Lost (1): pin TA-999-1"));
    CHECK_THAT(r.err, ContainsSubstring("pin not found: net Lost (1): pin U9-A 1"));
    CHECK_THAT(r.err, !ContainsSubstring("unrouted nets:"));
    CHECK(fs::exists(d.at("m.ses")));
    std::string report = read_file(rep);
    CHECK_THAT(report, ContainsSubstring("\"connections\": 1,"));
    CHECK_THAT(report, ContainsSubstring("\"connections_not_attempted\": 2,"));
    CHECK_THAT(report, ContainsSubstring("\"pins_not_found\": [{\"net\": \"Lost (1)\", \"pin\": \"TA-999-1\"}, "
                                         "{\"net\": \"Lost (1)\", \"pin\": \"U9-A 1\"}],"));
    CHECK_THAT(report, ContainsSubstring("\"unrouted_nets\": []"));

    // One pin missing from a net with nothing else: no connection is lost, and it is still said.
    s.nets = {{"A", {"R1-2", "R2-1"}}, {"Solo", {"NOPE-1"}}};
    std::string solo = d.file("s.dsn", krtest::make_dsn(s));
    Run one = cli({"--input", solo, "--output", d.at("s.ses"), "--report", rep, "-v"});
    CHECK(one.code == kExitPartial);
    CHECK_THAT(one.out, ContainsSubstring("0 more connections not attempted: 1 pin in the DSN not found"));
    CHECK_THAT(one.err, ContainsSubstring("warning: net Solo: pin NOPE-1 not found"));  // -v: the reader's warning too
    CHECK_THAT(one.err, ContainsSubstring("pin not found: net Solo: pin NOPE-1"));
    CHECK_THAT(read_file(rep), ContainsSubstring("\"connections_not_attempted\": 0,"));

    // One connection lost: the singular.
    s.nets = {{"A", {"R1-2", "R2-1", "NOPE-1"}}};
    Run sing = cli({"--input", d.file("g.dsn", krtest::make_dsn(s)), "--output", d.at("g.ses")});
    CHECK(sing.code == kExitPartial);
    CHECK_THAT(sing.out, ContainsSubstring("1 more connection not attempted: 1 pin in the DSN not found"));
}

TEST_CASE("cli: a board whose pins are all found says nothing of missing pins", "[cli][pinref]") {
    TempDir d;
    krtest::BoardSpec s;
    // The quoted forms of plan item 37, all present: routed in full, exit 0.
    s.extra_library = "    (image ODD2 (pin Round[A]Pad_1600_um \"A-1\" -2540 0) (pin Round[A]Pad_1600_um \"B 2\" 2540 0))\n";
    s.comps = {{"THT2", "\"TA-101\"", 5000, 5000}, {"ODD2", "\"R 7\"", 15000, 5000}};
    s.nets = {{"Net-(P1)", {"\"TA-101\"-2", "\"R 7\"-\"A-1\""}}};
    std::string rep = d.at("q.json");
    Run r = cli({"--input", d.file("q.dsn", krtest::make_dsn(s)), "--output", d.at("q.ses"), "--report", rep});
    INFO(r.err);
    CHECK(r.code == kExitOk);
    CHECK_THAT(r.out, ContainsSubstring("routed 1/1 connections"));
    CHECK_THAT(r.out, !ContainsSubstring("not attempted"));
    CHECK_THAT(r.err, !ContainsSubstring("not found"));
    std::string report = read_file(rep);
    CHECK_THAT(report, ContainsSubstring("\"connections_not_attempted\": 0,"));
    CHECK_THAT(report, ContainsSubstring("\"pins_not_found\": [],"));
    // The session names the net, quoted as KiCad wrote it, and no part or pin: a session has none.
    std::string ses = read_file(d.at("q.ses"));
    CHECK_THAT(ses, ContainsSubstring("(net \"Net-(P1)\""));
    CHECK_THAT(ses, !ContainsSubstring("TA-101"));
    CHECK_THAT(ses, !ContainsSubstring("R 7"));
}

TEST_CASE("cli: unwritable destinations are errors", "[cli]") {
    TempDir d;
    std::string dsn = d.file("board.dsn", good_dsn());
    CHECK(cli({"--input", dsn, "--output", d.at("missing_dir/x.ses")}).code == kExitError);
    CHECK(cli({"--input", dsn, "--output", d.at("ok.ses"), "--report", d.at("missing_dir/r.json")}).code == kExitError);
}

TEST_CASE("cli: batch size option", "[cli]") {
    TempDir d;
    std::string dsn = d.file("board.dsn", good_dsn());
    CHECK(cli({"--input", dsn, "--output", d.at("b.ses"), "--batch-size", "1"}).code == kExitOk);
    CHECK(cli({"--input", dsn, "--output", d.at("c.ses"), "--batch-size", "0"}).code == kExitUsage);
}

TEST_CASE("cli: progress lines and a cancel file", "[cli]") {
    TempDir d;
    std::string dsn = d.file("board.dsn", good_dsn());
    Run p = cli({"--input", dsn, "--output", d.at("p.ses"), "--progress"});
    CHECK(p.code == kExitOk);
    CHECK_THAT(p.err, ContainsSubstring("{\"progress\": \"negotiate\", \"pass\": 1"));
    CHECK_THAT(p.err, ContainsSubstring("{\"progress\": \"done\""));

    std::string stop = d.file("stop", "");
    Run c = cli({"--input", dsn, "--output", d.at("c.ses"), "--cancel-file", stop});
    CHECK(c.code == kExitPartial);
    CHECK_THAT(c.err, ContainsSubstring("cancelled"));
    CHECK(fs::exists(d.at("c.ses")));
    CHECK(cli({"--input", dsn, "--output", d.at("x.ses"), "--cancel-file", d.at("absent")}).code == kExitOk);
    CHECK(cli({"--cancel-file"}).code == kExitUsage);
}

TEST_CASE("cli: --explain-unrouted reports blockers on stderr and in the report", "[cli][explain]") {
    TempDir d;
    // One layer, no vias: two crossing nets; one routes, the other is blocked by it.
    krtest::BoardSpec s;
    s.layers = 1;
    s.with_via = false;
    s.comps = {{"TP1", "A1", 3000, 3000}, {"TP1", "A2", 17000, 7000}, {"TP1", "B1", 3000, 7000}, {"TP1", "B2", 17000, 3000},
               {"TP1", "OFF", 10000, 9100}, {"TP1", "C1", 1000, 5000}};  // OFF is under the upper keepout
    s.nets = {{"A", {"A1-1", "A2-1"}}, {"B", {"B1-1", "B2-1"}}, {"C", {"C1-1", "OFF-1"}}};
    s.extra_structure =
        "    (keepout \"\" (polygon F.Cu 0  -10 -10 20010 -10 20010 2000 -10 2000))\n"
        "    (keepout \"\" (polygon F.Cu 0  -10 8000 20010 8000 20010 10010 -10 10010))\n";
    std::string dsn = d.file("x.dsn", krtest::make_dsn(s));
    std::string rep = d.at("x.json");
    Run r = cli({"--input", dsn, "--output", d.at("x.ses"), "--report", rep, "--edge-clearance-um", "300", "--explain-unrouted",
                 "--max-iterations", "4"});
    INFO(r.err);
    CHECK(r.code == kExitPartial);
    CHECK_THAT(r.err, ContainsSubstring("unrouted connections, explained:"));
    CHECK_THAT(r.err, ContainsSubstring("blocked by other nets ("));
    CHECK_THAT(r.err, ContainsSubstring("; blockers: "));
    CHECK_THAT(r.err, ContainsSubstring("; lost: "));
    CHECK_THAT(r.err, ContainsSubstring("C OFF-1 at (10.000, 9.100) mm: no terminal; lost: no legal grid terminal"));
    std::string report = read_file(rep);
    CHECK_THAT(report, ContainsSubstring("\"explain\": [{\"pad\": "));
    CHECK_THAT(report, ContainsSubstring("\"kind\": \"blocked by other nets\""));
    CHECK_THAT(report, ContainsSubstring("\"blockers\": [{\"net\": "));
    CHECK_THAT(report, ContainsSubstring("{\"pad\": \"OFF-1\", \"kind\": \"no terminal\""));
    // Without the flag neither the listing nor the report field appears.
    Run q = cli({"--input", dsn, "--output", d.at("y.ses"), "--report", rep, "--edge-clearance-um", "300", "--max-iterations", "4"});
    CHECK(q.code == kExitPartial);
    CHECK_THAT(q.err, !ContainsSubstring("explained"));
    CHECK_THAT(read_file(rep), !ContainsSubstring("\"explain\""));
}

TEST_CASE("cli: a path beside a wider net is no longer refused by the reverse check alone", "[cli][explain][reverse]") {
    // Plan item 40. T's path beside W (see reverse_conflict_board) is clear of W's copper by
    // the exact rule but lay in the 2m rim of W's padded conflict disk, so before item 40 T was
    // left open and --explain-unrouted named W by its reverse cells only. The rim is now
    // confirmed against W's exact copper: both nets route, and nothing is left to explain.
    TempDir d;
    std::string dsn = d.file("rev.dsn", krtest::make_dsn(krtest::reverse_conflict_board(6000)));
    std::string rep = d.at("rev.json");
    Run r = cli({"--input", dsn, "--output", d.at("rev.ses"), "--report", rep, "--edge-clearance-um", "300", "--grid-um", "50",
                 "--max-iterations", "3", "--repair-rounds", "0", "--explain-unrouted"});
    INFO(r.err);
    CHECK(r.code == 0);
    CHECK_THAT(r.err, !ContainsSubstring("explained"));
    const std::string report = read_file(rep);
    CHECK_THAT(report, ContainsSubstring("\"connections_routed\": 3"));
    CHECK_THAT(report, !ContainsSubstring("\"reverse_cells\""));
}

TEST_CASE("cli: repair rounds option", "[cli][repair]") {
    TempDir d;
    std::string dsn = d.file("board.dsn", good_dsn());
    CHECK(cli({"--input", dsn, "--output", d.at("a.ses"), "--repair-rounds", "0"}).code == kExitOk);
    CHECK(cli({"--input", dsn, "--output", d.at("b.ses"), "--repair-rounds", "5"}).code == kExitOk);
    CHECK(cli({"--input", dsn, "--output", d.at("c.ses"), "--repair-rounds", "-1"}).code == kExitUsage);
    CHECK(cli({"--input", dsn, "--output", d.at("d.ses"), "--repair-rounds"}).code == kExitUsage);
    Run h = cli({"--help"});
    CHECK_THAT(h.out, ContainsSubstring("--repair-rounds N"));
    CHECK_THAT(h.out, ContainsSubstring("--explain-unrouted"));
    CHECK_THAT(h.out, ContainsSubstring("--routed-margin-um N"));
    CHECK(cli({"--input", dsn, "--output", d.at("e.ses"), "--routed-margin-um", "5"}).code == kExitOk);
    CHECK(cli({"--input", dsn, "--output", d.at("f.ses"), "--routed-margin-um", "-1"}).code == kExitUsage);
}

TEST_CASE("cli: rule floors", "[cli][floors]") {
    TempDir d;
    std::string dsn = d.file("board.dsn", good_dsn());
    std::string out = d.at("board.ses");
    for (const std::string bad : {"A", "=5", "A=", "A=x", "A=0", "A=-1", "A=2e6"}) {
        Run r = cli({"--input", dsn, "--output", out, "--net-width-um", bad});
        CHECK(r.code == 64);
        CHECK_THAT(r.err, ContainsSubstring("--net-width-um needs NAME=N"));
    }
    CHECK(cli({"--input", dsn, "--output", out, "--class-clearance-um"}).code == 64);
    // A floor that matches nothing is a warning, not an error; one that matches applies.
    Run r = cli({"--input", dsn, "--output", out, "--class-width-um", "nope=500", "--class-clearance-um", "kicad*=300",
                 "--net-clearance-um", "A=250", "--net-width-um", "A=300"});
    CHECK(r.code == 0);
    CHECK_THAT(r.err, ContainsSubstring("warning: net class 'nope' matches no net"));
    CHECK_THAT(r.err, ContainsSubstring("warning: net class 'kicad*' matches no net"));  // the fixture has no classes
    // Net A's wires come out at the 300 um floor (resolution um 10: 3000 units), not the DSN's 250.
    const std::string ses = read_file(out);
    CHECK_THAT(ses, ContainsSubstring(".Cu 3000 "));
    CHECK_THAT(ses, !ContainsSubstring(".Cu 2500 "));
}

TEST_CASE("cli: escape planner switch", "[cli][escape]") {
    TempDir d;
    std::string dsn = d.file("board.dsn", good_dsn());
    std::string out = d.at("board.ses");
    CHECK(cli({"--input", dsn, "--output", out, "--escape-planner"}).code == 0);
    CHECK(cli({"--input", dsn, "--output", out, "--escape-planner", "--no-escape-planner"}).code == 0);
    CHECK_THAT(cli({"--help"}).out, ContainsSubstring("--escape-planner"));
}

TEST_CASE("cli: negotiation tuning options", "[cli]") {
    TempDir d;
    std::string dsn = d.file("board.dsn", good_dsn());
    std::string out = d.at("board.ses");
    CHECK(cli({"--input", dsn, "--output", out, "--pres-growth", "1.3", "--hist-increment", "0.25", "--astar-weight", "1.2"}).code == 0);
    for (const auto& bad : std::vector<std::vector<std::string>>{
             {"--pres-growth", "0.9"}, {"--pres-growth", "x"}, {"--hist-increment", "-1"}, {"--astar-weight", "0.4"},
             {"--astar-weight", "11"}}) {
        std::vector<std::string> args{"--input", dsn, "--output", out};
        args.insert(args.end(), bad.begin(), bad.end());
        CHECK(cli(args).code == 64);
    }
    const std::string help = cli({"--help"}).out;
    CHECK_THAT(help, ContainsSubstring("--pres-growth"));
    CHECK_THAT(help, ContainsSubstring("--hist-increment"));
    CHECK_THAT(help, ContainsSubstring("--astar-weight"));
}

TEST_CASE("cli: the report carries the profile; --profile-searches lists searches", "[cli][profile]") {
    TempDir d;
    std::string dsn = d.file("board.dsn", good_dsn());
    std::string rep = d.at("p.json");
    Run r = cli({"--input", dsn, "--output", d.at("p.ses"), "--report", rep, "--edge-clearance-um", "300", "-v",
                 "--profile-searches", "2"});
    INFO(r.err);
    REQUIRE(r.code == kExitOk);
    const std::string report = read_file(rep);
    // One object per phase, in run order, each with every field.
    CHECK_THAT(report, ContainsSubstring("\"phases\": ["));
    CHECK_THAT(report, ContainsSubstring("{\"phase\": \"setup\", \"seconds\": "));
    CHECK_THAT(report, ContainsSubstring("{\"phase\": \"negotiate 1\", \"seconds\": "));
    CHECK_THAT(report, ContainsSubstring("{\"phase\": \"verify\", \"seconds\": "));
    CHECK(report.find("\"phase\": \"setup\"") < report.find("\"phase\": \"negotiate 1\""));
    CHECK(report.find("\"phase\": \"negotiate 1\"") < report.find("\"phase\": \"verify\""));
    for (const char* key : {"\"expansions\": ", "\"searches\": ", "\"coarse_expansions\": ", "\"batches\": ",
                            "\"batched_nets\": 1", "\"solo_reroutes\": ", "\"parallel_expansions\": "})
        CHECK_THAT(report, ContainsSubstring(key));
    CHECK_THAT(report, ContainsSubstring("\"work\": {\"stamps\": "));
    CHECK_THAT(report, ContainsSubstring("\"grid_nx\": "));
    CHECK_THAT(report, ContainsSubstring("\"grid_ny\": "));
    CHECK_THAT(report, !ContainsSubstring("\"grid_nx\": 0,"));
    for (const char* key : {"\"stamp_seconds\": ", "\"conflict_checks\": ", "\"conflict_seconds\": ",
                            "\"exact_edge_checks\": ", "\"edge_cache_lookups\": ",
                            "\"edge_cache_misses\": ", "\"via_checks\": ", "\"class_edge_misses\": 0, ",
                            "\"class_disk_lookups\": 0, ", "\"class_disk_misses\": 0, ",
                            "\"class_occupancy_lookups\": 0, ", "\"class_occupancy_misses\": 0, "})
        CHECK_THAT(report, ContainsSubstring(key));
    // The searches: the only net, with every field.
    CHECK_THAT(report, ContainsSubstring("\"top_searches\": ["));
    CHECK_THAT(report, ContainsSubstring("{\"net\": \"A\", \"phase\": \"negotiate 1\", \"expansions\": "));
    for (const char* key : {"\"window_cells\": ", "\"path_cells\": ", "\"found\": true", "\"corridor\": false"})
        CHECK_THAT(report, ContainsSubstring(key));
    // stderr: the phase table (-v) and the search list.
    CHECK_THAT(r.err, ContainsSubstring("profile:\n  setup"));
    CHECK_THAT(r.err, ContainsSubstring("% in parallel batches"));
    CHECK_THAT(r.err, ContainsSubstring("outside A*: "));
    CHECK_THAT(r.err, ContainsSubstring("most expensive searches:\n  "));
    CHECK_THAT(r.err, ContainsSubstring("expansions: net A (negotiate 1), window "));
    CHECK_THAT(r.err, ContainsSubstring(", path "));

    // Off by default: the report keeps the (empty) field, stderr has neither listing.
    Run q = cli({"--input", dsn, "--output", d.at("q.ses"), "--report", rep, "--edge-clearance-um", "300"});
    REQUIRE(q.code == kExitOk);
    CHECK_THAT(read_file(rep), ContainsSubstring("\"top_searches\": [],"));
    // (no newlines in the expected text: the report is a text file, CRLF on Windows)
    CHECK_THAT(read_file(rep), ContainsSubstring("{\"phase\": \"setup\", "));
    CHECK_THAT(q.err, !ContainsSubstring("profile:"));
    CHECK_THAT(q.err, !ContainsSubstring("most expensive searches"));

    // Bad values are usage errors; the option is in the help.
    CHECK(cli({"--input", dsn, "--output", d.at("r.ses"), "--profile-searches", "-1"}).code == kExitUsage);
    CHECK(cli({"--input", dsn, "--output", d.at("r.ses"), "--profile-searches", "1e9"}).code == kExitUsage);
    CHECK(cli({"--input", dsn, "--output", d.at("r.ses"), "--profile-searches"}).code == kExitUsage);
    CHECK(cli({"--input", dsn, "--output", d.at("r.ses"), "--profile-searches", "0"}).code == kExitOk);
    CHECK_THAT(cli({"--help"}).out, ContainsSubstring("--profile-searches N"));
}

TEST_CASE("cli: --converge takes a list of plan item 28's experiments", "[cli][convergence]") {
    TempDir d;
    std::string dsn = d.file("board.dsn", good_dsn());
    const auto run = [&](const std::string& list) {
        return cli({"--input", dsn, "--output", d.at("c.ses"), "--edge-clearance-um", "300", "--converge", list});
    };
    // Every name alone, and all of them together.
    for (const char* list : {"order", "handoff=4", "tail-partial=8", "big-partial=8", "two-phase", "spread", "decay",
                             "soft-margin", "order,handoff=2,tail-partial=3,big-partial=4,two-phase,spread,decay,soft-margin",
                             "handoff=999999"}) {
        INFO(list);
        CHECK(run(list).code == kExitOk);
    }
    // What is wrong with a list is said, and nothing is routed.
    const auto bad = [&](const std::string& list, const std::string& why) {
        Run r = run(list);
        INFO(list);
        CHECK(r.code == kExitUsage);
        CHECK_THAT(r.err, ContainsSubstring("error: --converge: " + why));
    };
    bad("faster", "unknown experiment 'faster' (order, handoff=N, ");
    bad("", "unknown experiment ''");
    bad("order,", "unknown experiment ''");
    bad("order,,decay", "unknown experiment ''");
    // A review finding: an unknown name with a value is unknown, not "takes no value".
    bad("foo=1", "unknown experiment 'foo=1'");
    bad("=3", "unknown experiment '=3'");
    bad("order=1", "'order' takes no value");
    bad("soft-margin=", "'soft-margin' takes no value");
    bad("two-phase=2", "'two-phase' takes no value");
    bad("spread=x", "'spread' takes no value");
    bad("decay=0.5", "'decay' takes no value");
    bad("handoff", "'handoff' needs a count, as in handoff=4");
    bad("handoff=", "'handoff' needs a count");
    bad("tail-partial=x", "'tail-partial' needs a count, as in tail-partial=4");
    bad("big-partial=-2", "'big-partial' needs a count");
    bad("handoff=1.5", "'handoff' needs a count");
    bad("handoff=1000000", "'handoff' needs a count");
    bad("handoff=0", "'handoff' needs a count of at least 1");
    bad("order,tail-partial=0", "'tail-partial' needs a count of at least 1");
    Run none = cli({"--input", dsn, "--output", d.at("c.ses"), "--converge"});
    CHECK(none.code == kExitUsage);
    CHECK_THAT(none.err, ContainsSubstring("--converge needs a list of experiments"));
    CHECK_THAT(cli({"--help"}).out + cli({"--help"}).err, ContainsSubstring("--converge LIST"));
    // handoff=N at a count the first pass is under: one pass, and a note says so.
    Run h = cli({"--input", dsn, "--output", d.at("h.ses"), "--report", d.at("h.json"), "--edge-clearance-um", "300",
                 "--converge", "handoff=999999"});
    CHECK(h.code == kExitOk);
    CHECK_THAT(read_file(d.at("h.json")), !ContainsSubstring("\"phase\": \"negotiate 2\""));
}

TEST_CASE("cli: the optional endgame trace distinguishes no choices from profiling off", "[cli][profile]") {
    TempDir d;
    const std::string input = d.file("simple.dsn", good_dsn());
    auto run = [&](bool profile) {
        std::vector<std::string> args{"--input", input, "--output", d.at("out.ses"), "--report", d.at("out.json")};
        if (profile) args.push_back("--profile-endgame");
        REQUIRE(cli(args).code == kExitOk);
        return read_file(d.at("out.json"));
    };
    const auto plain = run(false);
    CHECK_THAT(plain, !ContainsSubstring("endgame_attempts"));
    CHECK_THAT(plain, !ContainsSubstring("cleanup_choices"));
    CHECK_THAT(plain, !ContainsSubstring("crew_profile"));
    REQUIRE(cli({"--input", input, "--output", d.at("out.ses"), "--report", d.at("out.json"), "--profile-residual"}).code == kExitOk);
    const auto residual = read_file(d.at("out.json"));
    CHECK_THAT(residual, ContainsSubstring("\"endgame_attempts\": []"));
    CHECK_THAT(residual, ContainsSubstring("\"cleanup_choices\": ["));
    CHECK_THAT(residual, ContainsSubstring("\"outcome\": \"no_vias\""));
    CHECK_THAT(residual, ContainsSubstring("\"crew_profile\": {\"final_wait_ns\": 0"));
    CHECK_THAT(residual, ContainsSubstring("\"replicas\": []"));
    CHECK_THAT(residual, ContainsSubstring("\"phase\": \"via pair removal\""));
    CHECK_THAT(residual, ContainsSubstring("\"phase\": \"layer-change reroute\""));
    CHECK_THAT(run(true), ContainsSubstring("\"endgame_attempts\": []"));
}

TEST_CASE("cli: via-reduction phases emit via_attempts in the JSON report", "[cli][profile][item16]") {
    TempDir d;
    krtest::BoardSpec s;
    s.w = 60000;
    s.h = 40000;
    s.comps = {{"SMD1", "A1", 8000, 20000}, {"SMD1", "A2", 52000, 20000}};
    s.nets = {{"A", {"A1-1", "A2-1"}}};
    s.extra_structure = "    (keepout \"\" (polygon F.Cu 0  28000 2500 32000 2500 32000 37500 28000 37500))\n";
    const std::string input = d.file("detour.dsn", krtest::make_dsn(s));
    REQUIRE(cli({"--input", input, "--output", d.at("out.ses"), "--report", d.at("out.json"), "--edge-clearance-um", "300"}).code ==
            kExitOk);
    const auto report = read_file(d.at("out.json"));
    CHECK_THAT(report, ContainsSubstring("\"phase\": \"via pair removal\""));
    CHECK_THAT(report, ContainsSubstring("\"via_attempts\": ["));
    CHECK_THAT(report, ContainsSubstring("\"mode\": \"return_pair\""));
    CHECK_THAT(report, ContainsSubstring("\"outcome\": \"accepted\""));
}

// Plan item 40 made the search and the conflict check agree, so the endgame no longer refuses a
// seed the search found legal, and the report no longer shows both calls with a launch interval
// on this fixture (the report code for it stays). The two router tests "a legal seed is kept"
// and "with no clean seed, the whole net is routed" use the same two boards. Evidence:
// bench/sweeps/2026-11-24_item40-check-agreement/merge-main-tests.md
TEST_CASE("cli: --profile-endgame reports a kept seed and a whole-net route", "[cli][profile]") {
    const std::string base = read_file(KR_REJECTED_SEED_DSN);
    const std::string old_rule = "(rule (width 250) (clearance 720)))";
    REQUIRE(base.find(old_rule) != std::string::npos);
    struct Case {
        int clearance_um;
        const char* choice;
    };
    const Case cases[] = {
        // 740 um: T's first connection is 750 um from W, legal; the seed is kept.
        {740, R"("net": 0, "has_seed": true, "seeded": \{"route_ns": [0-9]+, "expansions": [1-9][0-9]*\}, )"
              R"("whole": null, "kept": "seeded", "seed_to_fallback_ns": null\})"},
        // 760 um: the same connection breaks the rule; no clean seed, the whole net is routed.
        {760, R"("net": 0, "has_seed": false, "seeded": null, )"
              R"("whole": \{"route_ns": [0-9]+, "expansions": [1-9][0-9]*\}, "kept": "whole", "seed_to_fallback_ns": null\})"},
    };
    for (const Case& c : cases) {
        INFO("W clearance " << c.clearance_um << " um");
        TempDir d;
        std::string dsn = base;
        dsn.replace(dsn.find(old_rule), old_rule.size(), "(rule (width 250) (clearance " + std::to_string(c.clearance_um) + ")))");
        std::vector<std::string> args{"--input", d.file("seed.dsn", dsn), "--output", d.at("out.ses"), "--report", d.at("out.json"),
                                      "--edge-clearance-um", "300", "--grid-um", "50", "--max-iterations", "1",
                                      "--repair-rounds", "0", "--threads", "1"};
        REQUIRE(cli(args).code == kExitOk);
        const auto session = read_file(d.at("out.ses"));
        CHECK_THAT(read_file(d.at("out.json")), !ContainsSubstring("endgame_attempts"));
        args.push_back("--profile-endgame");
        REQUIRE(cli(args).code == kExitOk);
        CHECK(read_file(d.at("out.ses")) == session);
        const auto report = read_file(d.at("out.json"));
        CHECK(std::regex_search(report, std::regex(c.choice)));
        CHECK_THAT(report, ContainsSubstring("\"connections\": 5"));
        CHECK_THAT(report, ContainsSubstring("\"connections_routed\": 5"));
        CHECK_THAT(report, ContainsSubstring("\"nets_dropped_by_verifier\": 0"));
    }
}

TEST_CASE("cli: --profile-nets adds the nets each pass left in conflict", "[cli][profile][convergence]") {
    TempDir d;
    // Two nets that must cross on one layer: the first pass leaves both in conflict.
    krtest::BoardSpec s;
    s.layers = 1;
    s.comps = {{"SMD1", "A", 2000, 5000}, {"SMD1", "B", 8000, 5000}, {"SMD1", "C", 5000, 2000}, {"SMD1", "D", 5000, 8000}};
    s.nets = {{"EW", {"A-1", "B-1"}}, {"NS", {"C-1", "D-1"}}};
    std::string dsn = d.file("cross.dsn", krtest::make_dsn(s));
    Run plain = cli({"--input", dsn, "--output", d.at("p.ses"), "--report", d.at("p.json"), "--edge-clearance-um", "300"});
    Run prof = cli({"--input", dsn, "--output", d.at("q.ses"), "--report", d.at("q.json"), "--edge-clearance-um", "300",
                    "--profile-nets"});
    const std::string off = read_file(d.at("p.json")), on = read_file(d.at("q.json"));
    CHECK_THAT(off, !ContainsSubstring("conflict_columns"));
    CHECK_THAT(off, !ContainsSubstring("\"conflicts\""));
    CHECK_THAT(off, ContainsSubstring("\"conflict_nets\": 2"));
    CHECK_THAT(on, ContainsSubstring("\"conflict_columns\": [\"net\", \"name\", \"vertices\", \"x0\", \"y0\", \"x1\", \"y1\", "
                                     "\"cells_hash\"], \"conflicts\": [["));
    // Both nets, by name, each with a hash written as a string.
    CHECK_THAT(on, ContainsSubstring(", \"EW\", "));
    CHECK_THAT(on, ContainsSubstring(", \"NS\", "));
    CHECK_THAT(on, ContainsSubstring("\"], ["));
    CHECK(plain.code == prof.code);
    Run trace = cli({"--input", dsn, "--output", d.at("e.ses"), "--report", d.at("e.json"), "--edge-clearance-um", "300",
                     "--max-iterations", "1", "--profile-endgame"});
    REQUIRE((trace.code == kExitOk || trace.code == kExitPartial));
    const auto endgame = read_file(d.at("e.json"));
    CHECK_THAT(endgame, ContainsSubstring("\"endgame_attempts\": [{\"net\": "));
    CHECK_THAT(endgame, ContainsSubstring("\"has_seed\": false, \"seeded\": null, \"whole\": {\"route_ns\": "));
    CHECK_THAT(endgame, ContainsSubstring("\"seed_to_fallback_ns\": null"));
}

TEST_CASE("cli: the report has the pool's figures, and --profile-nets adds every net of every pass", "[cli][profile][pool]") {
    TempDir d;
    std::string dsn = d.file("board.dsn", good_dsn());
    std::string plain = d.at("plain.json"), nets = d.at("nets.json");
    Run r0 = cli({"--input", dsn, "--output", d.at("plain.ses"), "--report", plain, "--edge-clearance-um", "300"});
    REQUIRE(r0.code == kExitOk);
    const std::string report0 = read_file(plain);
    // Plan item 27: tasks, steals and each worker's busy time, per phase, always.
    for (const char* key : {"\"pool_tasks\": 1", "\"pool_stolen\": 0", "\"worker_busy_seconds\": [", "\"pool_tasks\": 0"})
        CHECK_THAT(report0, ContainsSubstring(key));
    CHECK_THAT(report0, ContainsSubstring("\"worker_busy_seconds\": []"));  // a phase that routed no batch
    CHECK_THAT(report0, !ContainsSubstring("\"nets\": ["));
    CHECK_THAT(report0, !ContainsSubstring("net_columns"));
    CHECK_THAT(report0, !ContainsSubstring("\"budget\":"));
    const auto budget = d.at("budget.json");
    CHECK(cli({"--input", dsn, "--output", d.at("budget.ses"), "--report", budget, "--edge-clearance-um", "300",
               "--profile-budget"}).code == kExitOk);
    CHECK_THAT(read_file(budget), ContainsSubstring("\"budget\": {\"limit\": 65000000, \"used_before\": 0, \"used_after\": 0, \"units\": []}"));
    Run r = cli({"--input", dsn, "--output", d.at("nets.ses"), "--report", nets, "--edge-clearance-um", "300",
                 "--profile-nets"});
    REQUIRE(r.code == kExitOk);
    const std::string report = read_file(nets);
    CHECK_THAT(report, ContainsSubstring("\"net_columns\": [\"order\", \"net\", \"batch\", \"x0\", \"y0\", \"x1\", \"y1\", "
                                         "\"expansions\", \"solo_expansions\", \"solo\", \"inside\", \"complete\", \"read\", \"route_old\", "
                                         "\"route_new\"]"));
    CHECK_THAT(report, ContainsSubstring("\"nets\": [[0, "));
    // The option changes no route: the two sessions are the same but for their own names.
    std::string a = read_file(d.at("plain.ses")), b = read_file(d.at("nets.ses"));
    const auto strip = [](std::string s) {
        for (std::string::size_type at; (at = s.find("plain")) != std::string::npos;) s.replace(at, 5, "nets");
        return s;
    };
    CHECK(strip(a) == b);
    CHECK_THAT(cli({"--help"}).out + cli({"--help"}).err, ContainsSubstring("--profile-nets"));
    // Plan item 12's experiment: the options are taken, checked and in the help, and every
    // negotiation pass says how many nets it left in conflict.
    CHECK_THAT(report0, ContainsSubstring("\"conflict_nets\": -1"));  // a phase that is not a pass
    CHECK_THAT(report0, ContainsSubstring("{\"phase\": \"negotiate 1\""));
    Run s = cli({"--input", dsn, "--output", d.at("snap.ses"), "--report", d.at("snap.json"), "--edge-clearance-um", "300",
                 "--snapshot-batch", "4", "--snapshot-halve-every", "2"});
    CHECK(s.code == kExitOk);
    CHECK_THAT(read_file(d.at("snap.json")), ContainsSubstring("\"conflict_nets\": 0"));
    CHECK(cli({"--input", dsn, "--output", d.at("x.ses"), "--snapshot-batch", "4", "--snapshot-apart", "2"}).code == kExitOk);
    CHECK(cli({"--input", dsn, "--output", d.at("x.ses"), "--snapshot-apart", "-2"}).code == kExitUsage);
    CHECK(cli({"--input", dsn, "--output", d.at("x.ses"), "--snapshot-apart"}).code == kExitUsage);
    CHECK_THAT(cli({"--help"}).out + cli({"--help"}).err, ContainsSubstring("--snapshot-apart"));
    // Plan item 12: --first-pass-at-once changes no route, and the first pass says how many
    // nets it routed in one run of the pool.
    CHECK_THAT(report0, ContainsSubstring("\"at_once_nets\": 0"));
    CHECK_THAT(report0, !ContainsSubstring("\"at_once_nets\": 1"));
    {
        Run once = cli({"--input", dsn, "--output", d.at("once.ses"), "--report", d.at("once.json"), "--edge-clearance-um", "300",
                        "--first-pass-at-once"});
        CHECK(once.code == kExitOk);
        CHECK_THAT(read_file(d.at("once.json")), ContainsSubstring("\"at_once_nets\": 1"));
        std::string ses = read_file(d.at("once.ses"));
        for (std::string::size_type at; (at = ses.find("once")) != std::string::npos;) ses.replace(at, 4, "plain");
        CHECK(ses == a);
        CHECK_THAT(cli({"--help"}).out + cli({"--help"}).err, ContainsSubstring("--first-pass-at-once"));
    }
    // Plan item 12: the report says how many workers the run had, and --max-scratch-mb sets
    // the memory budget that caps them (one worker always fits).
    CHECK_THAT(report0, ContainsSubstring("\"workers\": 1,"));  // one net: one worker
    {
        Run m = cli({"--input", dsn, "--output", d.at("mem.ses"), "--report", d.at("mem.json"), "--edge-clearance-um", "300",
                     "--max-scratch-mb", "1", "--threads", "8"});
        CHECK(m.code == kExitOk);
        CHECK_THAT(read_file(d.at("mem.json")), ContainsSubstring("\"workers\": 1,"));
        CHECK(cli({"--input", dsn, "--output", d.at("x.ses"), "--max-scratch-mb", "0"}).code == kExitUsage);
        CHECK(cli({"--input", dsn, "--output", d.at("x.ses"), "--max-scratch-mb"}).code == kExitUsage);
        CHECK_THAT(cli({"--help"}).out + cli({"--help"}).err, ContainsSubstring("--max-scratch-mb"));
    }
    // Plan item 34: --large-pages changes no route, and both the report and a note say what
    // the system gave (which is the machine's business: only the shape is checked here).
    CHECK_THAT(report0, ContainsSubstring("\"large_pages\": {\"requested\": false, \"status\": \"off\", \"page_bytes\": 0, "
                                          "\"bytes\": 0, \"large_bytes\": 0, \"arrays\": []}"));
    Run lp = cli({"--input", dsn, "--output", d.at("large.ses"), "--report", d.at("lp.json"), "--edge-clearance-um", "300",
                  "--large-pages"});
    CHECK(lp.code == kExitOk);
    CHECK_THAT(lp.err, ContainsSubstring("note: large pages: "));
    CHECK_THAT(lp.err, ContainsSubstring(" MiB of the grid's arrays ("));
    CHECK_THAT(read_file(d.at("lp.json")), ContainsSubstring("\"large_pages\": {\"requested\": true, \"status\": \""));
    CHECK_THAT(read_file(d.at("lp.json")), ContainsSubstring("{\"name\": \"nodes\", \"blocks\": "));
    {
        std::string large = read_file(d.at("large.ses"));
        for (std::string::size_type at; (at = large.find("large")) != std::string::npos;) large.replace(at, 5, "plain");
        CHECK(large == a);
    }
    CHECK_THAT(cli({"--help"}).out + cli({"--help"}).err, ContainsSubstring("--large-pages"));
    // Plan item 13: --speculate changes no route; the report says what was started ahead, per
    // phase, and how many replicas were made (none here: the phases are too short to pay for one).
    CHECK_THAT(report0, ContainsSubstring("\"speculation\": {\"units\": 0, \"used\": 0, \"used_expansions\": 0, "
                                          "\"wasted_expansions\": 0, \"mismatches\": 0}"));
    CHECK_THAT(report0, ContainsSubstring("\"spec_replicas\": 0, \"spec_replica_seconds\": 0"));
    {
        Run sp = cli({"--input", dsn, "--output", d.at("large.ses"), "--edge-clearance-um", "300", "--speculate", "3"});
        CHECK(sp.code == kExitOk);
        std::string same = read_file(d.at("large.ses"));
        for (std::string::size_type at; (at = same.find("large")) != std::string::npos;) same.replace(at, 5, "plain");
        CHECK(same == a);
    }
    // 0 asks for the automatic width (the thread count, within the memory set aside); it is
    // accepted and changes no route. The run-ahead is off unless asked for.
    {
        Run automatic = cli({"--input", dsn, "--output", d.at("auto.ses"), "--edge-clearance-um", "300", "--speculate", "0"});
        CHECK(automatic.code == kExitOk);
        std::string same = read_file(d.at("auto.ses"));
        for (std::string::size_type at; (at = same.find("auto")) != std::string::npos;) same.replace(at, 4, "plain");
        CHECK(same == a);
    }
    CHECK(cli({"--input", dsn, "--output", d.at("x.ses"), "--speculate", "-1"}).code == kExitUsage);
    CHECK(cli({"--input", dsn, "--output", d.at("x.ses"), "--speculate", "257"}).code == kExitUsage);
    CHECK(cli({"--input", dsn, "--output", d.at("x.ses"), "--speculate"}).code == kExitUsage);
    CHECK_THAT(cli({"--help"}).out + cli({"--help"}).err, ContainsSubstring("--speculate"));
    for (const char* opt : {"--snapshot-batch", "--snapshot-halve-every"}) {
        CHECK(cli({"--input", dsn, "--output", d.at("x.ses"), opt, "-1"}).code == kExitUsage);
        CHECK(cli({"--input", dsn, "--output", d.at("x.ses"), opt}).code == kExitUsage);
        CHECK_THAT(cli({"--help"}).out + cli({"--help"}).err, ContainsSubstring(opt));
    }
}

TEST_CASE("cli: --count-cost-first puts the legality counts in -v and the report", "[cli][profile][legality]") {
    TempDir d;
    std::string dsn = d.file("board.dsn", good_dsn());
    // Without the option the report has the object, all zero, and -v has no such line.
    std::string rep0 = d.at("c0.json");
    Run r0 = cli({"--input", dsn, "--output", d.at("c0.ses"), "--report", rep0, "--edge-clearance-um", "300", "-v"});
    INFO(r0.err);
    REQUIRE(r0.code == kExitOk);
    CHECK_THAT(read_file(rep0), ContainsSubstring("\"legality\": {\"cell\": 0, \"cell_skippable\": 0, \"disk\": 0, "
                                                  "\"disk_skippable\": 0, \"exact\": 0, \"exact_skippable\": 0, "
                                                  "\"edge\": 0, \"edge_skippable\": 0, \"skippable_relaxed\": 0}, "
                                                  "\"target_failures\": {\"failed_searches\": 0, \"failed_expansions\": 0, "
                                                  "\"under_1k\": 0, \"under_1k_expansions\": 0, \"under_10k\": 0, "
                                                  "\"under_10k_expansions\": 0, \"under_100k\": 0, \"under_100k_expansions\": 0, "
                                                  "\"over_100k\": 0, \"over_100k_expansions\": 0}, "
                                                  "\"global_nodes\": 0, \"global_expansions\": 0, \"global_seconds\": 0}"));
    CHECK_THAT(r0.err, !ContainsSubstring("--count-cost-first"));
    // With it: counts in both places, and the same session.
    std::string rep = d.at("c1.json");
    Run r = cli({"--input", dsn, "--output", d.at("c1.ses"), "--report", rep, "--edge-clearance-um", "300", "-v",
                 "--count-cost-first"});
    INFO(r.err);
    REQUIRE(r.code == kExitOk);
    const std::string report = read_file(rep);
    CHECK_THAT(report, ContainsSubstring("\"legality\": {\"cell\": "));
    CHECK_THAT(report, !ContainsSubstring("\"legality\": {\"cell\": 0,"));
    CHECK_THAT(report, ContainsSubstring("\"skippable_relaxed\": 0}, \"target_failures\": "));
    CHECK_THAT(r.err, ContainsSubstring("legality tests a cost test first would skip (--count-cost-first): cell "));
    CHECK_THAT(r.err, ContainsSubstring("wrongly skippable 0\n"));
    // Asked for on a run that tests nothing (no net of the board is selected): the line is still
    // printed, all zero, so that it cannot be mistaken for a run that did not count.
    Run z = cli({"--input", dsn, "--output", d.at("c2.ses"), "--edge-clearance-um", "300", "-v", "--count-cost-first",
                 "--only-nets", "NO_SUCH_NET"});
    INFO(z.err);
    CHECK(z.code == kExitOk);
    CHECK_THAT(z.err, ContainsSubstring("(--count-cost-first): cell 0 of 0, disk 0 of 0, exact 0 of 0, edge 0 of 0; "
                                        "wrongly skippable 0\n"));
    // The same session, after its first line, which holds the file's own name.
    const std::string s0 = read_file(d.at("c0.ses")), s1 = read_file(d.at("c1.ses"));
    REQUIRE(s0.find('\n') != std::string::npos);
    REQUIRE(s1.find('\n') != std::string::npos);
    CHECK(s1.substr(s1.find('\n')) == s0.substr(s0.find('\n')));
}

TEST_CASE("cli: the search list says when a search found no path", "[cli][profile]") {
    // A pad with no route: its searches fail, and the list says so.
    TempDir d;
    krtest::BoardSpec s;
    s.comps = {{"TP1", "A", 3000, 5000}, {"TP1", "B", 17000, 5000}};
    s.nets = {{"AB", {"A-1", "B-1"}}};
    s.layers = 1;
    s.with_via = false;
    s.extra_structure = "    (keepout \"\" (polygon signal 0  9500 -100 10500 -100 10500 10100 9500 10100))\n";
    std::string dsn = d.file("wall.dsn", krtest::make_dsn(s));
    Run r = cli({"--input", dsn, "--output", d.at("w.ses"), "--edge-clearance-um", "300", "--profile-searches", "3",
                 "--profile-budget", "--report", d.at("w.json")});
    INFO(r.err);
    CHECK(r.code == kExitPartial);
    CHECK_THAT(r.err, ContainsSubstring("no path"));
    const std::string report = read_file(d.at("w.json"));
    CHECK_THAT(report, ContainsSubstring("\"path_cells\": 0, \"found\": false"));
    CHECK_THAT(report, ContainsSubstring("\"net\": \"AB\", \"pass\": 3, \"state\": \"admitted\""));
}

TEST_CASE("cli: --count-target-failures and --pin-order", "[cli][profile]") {
    TempDir d;
    krtest::BoardSpec s;
    s.comps = {{"TP1", "A", 3000, 5000}, {"TP1", "B", 17000, 5000}};
    s.nets = {{"AB", {"A-1", "B-1"}}};
    s.layers = 1;
    s.with_via = false;
    s.extra_structure = "    (keepout \"\" (polygon signal 0  9500 -100 10500 -100 10500 10100 9500 10100))\n";
    std::string dsn = d.file("wall.dsn", krtest::make_dsn(s));

    Run r0 = cli({"--input", dsn, "--output", d.at("w0.ses"), "--report", d.at("w0.json"), "--edge-clearance-um", "300", "-v"});
    INFO(r0.err);
    CHECK(r0.code == kExitPartial);
    CHECK_THAT(r0.err, !ContainsSubstring("--count-target-failures"));
    CHECK_THAT(read_file(d.at("w0.json")), ContainsSubstring("\"target_failures\": {\"failed_searches\": 0,"));

    Run r1 = cli({"--input", dsn, "--output", d.at("w1.ses"), "--report", d.at("w1.json"), "--edge-clearance-um", "300", "-v",
                  "--count-target-failures"});
    INFO(r1.err);
    CHECK(r1.code == kExitPartial);
    CHECK_THAT(r1.err, ContainsSubstring("failed searches from the target's end (--count-target-failures): "));
    const std::string rep1 = read_file(d.at("w1.json"));
    CHECK_THAT(rep1, ContainsSubstring("\"target_failures\": {\"failed_searches\": "));
    CHECK_THAT(rep1, !ContainsSubstring("\"target_failures\": {\"failed_searches\": 0,"));
    const std::string s0 = read_file(d.at("w0.ses")), s1 = read_file(d.at("w1.ses"));
    REQUIRE(s0.find('\n') != std::string::npos);
    REQUIRE(s1.find('\n') != std::string::npos);
    CHECK(s1.substr(s1.find('\n')) == s0.substr(s0.find('\n')));

    // Even when no net is routed, -v still prints the --count-target-failures line (all zero).
    Run rz = cli({"--input", dsn, "--output", d.at("wz.ses"), "--edge-clearance-um", "300", "-v", "--count-target-failures",
                  "--only-nets", "NO_SUCH_NET"});
    INFO(rz.err);
    CHECK(rz.code == kExitOk);
    CHECK_THAT(rz.err, ContainsSubstring("(--count-target-failures): 0 failed (0.0% of all expansions)"));

    // --pin-order accepts prim, farthest and dsn, and rejects missing or unknown values.
    std::string good = d.file("good.dsn", good_dsn());
    for (const char* ord : {"prim", "farthest", "dsn"}) {
        Run ro = cli({"--input", good, "--output", d.at(std::string("p_") + ord + ".ses"), "--edge-clearance-um", "300",
                      "--pin-order", ord});
        INFO(ord);
        INFO(ro.err);
        CHECK(ro.code == kExitOk);
    }
    CHECK(cli({"--input", good, "--output", d.at("bad.ses"), "--pin-order"}).code == kExitUsage);
    CHECK(cli({"--input", good, "--output", d.at("bad.ses"), "--pin-order", "random"}).code == kExitUsage);
    Run gr = cli({"--input", good, "--output", d.at("gr.ses"), "--report", d.at("gr.json"), "--edge-clearance-um", "300",
                  "--global-route"});
    CHECK(gr.code == kExitOk);
    const std::string gr_rep = read_file(d.at("gr.json"));
    CHECK_THAT(gr_rep, ContainsSubstring("\"global_nodes\": "));
    CHECK_THAT(gr_rep, ContainsSubstring("\"global_expansions\": "));
    CHECK_THAT(gr_rep, ContainsSubstring("\"global_seconds\": "));
    CHECK(cli({"--input", good, "--output", d.at("ngr.ses"), "--edge-clearance-um", "300", "--global-route",
               "--no-global-route"})
              .code == kExitOk);
    CHECK_THAT(gr_rep, !ContainsSubstring("\"corridors\": "));  // off by default: default report unchanged
    Run cp = cli({"--input", good, "--output", d.at("cp.ses"), "--report", d.at("cp.json"), "--edge-clearance-um", "300",
                  "--profile-corridors"});
    CHECK(cp.code == kExitOk);
    const std::string scp = read_file(d.at("cp.ses")), sgr = read_file(d.at("gr.ses"));
    REQUIRE(scp.find('\n') != std::string::npos);
    REQUIRE(sgr.find('\n') != std::string::npos);
    CHECK(scp.substr(scp.find('\n')) == sgr.substr(sgr.find('\n')));
    const std::string cp_rep = read_file(d.at("cp.json"));
    CHECK_THAT(cp_rep, ContainsSubstring("\"corridors\": {\"searches\": "));
    CHECK_THAT(cp_rep, ContainsSubstring("\"strict_corridor\": "));
    CHECK_THAT(cp_rep, ContainsSubstring("\"confined_domain\": "));
    CHECK_THAT(cp_rep, ContainsSubstring("\"expanded_footprint\": "));
    CHECK_THAT(cp_rep, ContainsSubstring("\"path_footprint\": "));
}

TEST_CASE("cli: incremental options, name lists and the report's existing copper", "[cli][incremental]") {
    TempDir d;
    krtest::BoardSpec s;
    s.comps = {{"TP1", "T1", 3000, 3000}, {"TP1", "T2", 9000, 3000}, {"TP1", "T3", 15000, 3000},
               {"TP1", "T4", 3000, 7000}, {"TP1", "T5", 15000, 7000}};
    s.nets = {{"A", {"T1-1", "T2-1", "T3-1"}}, {"B,C", {"T4-1", "T5-1"}}};
    // A: T1-T2 already joined, plus a stub off T2 that leads nowhere.
    s.wiring = "    (wire (path F.Cu 250 3000 3000 9000 3000) (net A))\n"
               "    (wire (path F.Cu 250 9000 3000 9000 1500) (net A))\n";
    std::string dsn = d.file("i.dsn", krtest::make_dsn(s));
    std::string out = d.at("i.ses"), rep = d.at("i.json");

    Run r = cli({"--input", dsn, "--output", out, "--report", rep, "--edge-clearance-um", "300", "--drop-dangling"});
    INFO(r.err);
    CHECK(r.code == kExitOk);
    CHECK_THAT(r.out, ContainsSubstring("(1 connections were already made by existing copper)"));
    std::string report = read_file(rep);
    CHECK_THAT(report, ContainsSubstring("\"connections_existing\": 1"));
    CHECK_THAT(report, ContainsSubstring("\"nets_not_selected\": 0"));
    CHECK_THAT(report, ContainsSubstring("{\"net\": \"A\", \"why\": \"dangling\", \"segments\": 1, \"vias\": 0, \"length_mm\": 1.5"));
    CHECK_THAT(report, ContainsSubstring("\"existing_violations\": []"));
    CHECK(read_file(out).find("90000 30000  90000 15000") == std::string::npos);  // the stub is gone
    CHECK(read_file(out).find("30000 30000  90000 30000") != std::string::npos);  // the rest stays

    // --no-incremental: the existing track is only an obstacle; --incremental is the default here.
    Run off = cli({"--input", dsn, "--output", out, "--report", rep, "--edge-clearance-um", "300", "--no-incremental"});
    CHECK(off.code == kExitOk);
    CHECK_THAT(read_file(rep), ContainsSubstring("\"connections_existing\": 0"));
    Run on = cli({"--input", dsn, "--output", out, "--report", rep, "--edge-clearance-um", "300", "--incremental"});
    CHECK_THAT(read_file(rep), ContainsSubstring("\"connections_existing\": 1"));

    // A list file keeps a name with a comma whole; comma lists and repeats add up.
    std::string names = d.file("nets.txt", "\n  B,C  \r\n\n");
    Run only = cli({"--input", dsn, "--output", out, "--report", rep, "--edge-clearance-um", "300", "--only-nets", "@" + names});
    CHECK(only.code == kExitOk);
    report = read_file(rep);
    CHECK_THAT(report, ContainsSubstring("\"nets_not_selected\": 1"));
    CHECK_THAT(report, ContainsSubstring("\"connections\": 1,"));
    Run parts = cli({"--input", dsn, "--output", out, "--report", rep, "--edge-clearance-um", "300", "--only-parts", "T9, T3",
                     "--only-parts", "T4"});
    CHECK(parts.code == kExitOk);
    CHECK_THAT(read_file(rep), ContainsSubstring("\"nets_not_selected\": 0"));
    CHECK_THAT(parts.err, ContainsSubstring("--only-parts: no part 'T9'"));
    Run rr = cli({"--input", dsn, "--output", out, "--report", rep, "--edge-clearance-um", "300", "--reroute-nets", "A"});
    CHECK(rr.code == kExitOk);
    CHECK_THAT(read_file(rep), ContainsSubstring("\"why\": \"rerouted\", \"segments\": 2"));

    // Usage errors: no list, an empty list, an unreadable file.
    for (const char* opt : {"--only-nets", "--only-parts", "--reroute-nets"}) {
        CHECK(cli({opt}).code == kExitUsage);
        CHECK_THAT(cli({opt, " , ,"}).err, ContainsSubstring("needs at least one name"));
        CHECK_THAT(cli({opt, "@" + d.at("missing.txt")}).err, ContainsSubstring("cannot read"));
    }
    CHECK_THAT(cli({"--only-nets", "@" + d.file("blank.txt", "\n \n")}).err, ContainsSubstring("needs at least one name"));
}

TEST_CASE("cli: existing copper breaking a clearance rule is in the report", "[cli][incremental]") {
    TempDir d;
    krtest::BoardSpec s;
    s.comps = {{"TP1", "T1", 3000, 5000}, {"TP1", "T2", 15000, 5000}, {"TP1", "T3", 9000, 5000}, {"TP1", "T4", 9000, 9000}};
    s.nets = {{"A", {"T1-1", "T2-1"}}, {"B", {"T3-1", "T4-1"}}};
    s.wiring = "    (wire (path F.Cu 250 3000 5000 15000 5000) (net A))\n";  // straight through B's pad T3
    std::string dsn = d.file("v.dsn", krtest::make_dsn(s));
    std::string rep = d.at("v.json");
    Run r = cli({"--input", dsn, "--output", d.at("v.ses"), "--report", rep, "--edge-clearance-um", "300"});
    INFO(r.err);
    CHECK_THAT(r.err, ContainsSubstring("existing copper: 1 pieces break a clearance rule"));
    CHECK_THAT(read_file(rep), ContainsSubstring("{\"what\": \"clearance "));  // (no newline: CRLF on Windows)
    CHECK_THAT(read_file(rep), ContainsSubstring("\"net\": \"A\", \"other\": \"B\""));
}

TEST_CASE("cli: --wide-batch routes cleanly and is byte-identical across thread counts", "[cli][wide_batch]") {
    TempDir d;
    krtest::BoardSpec s;
    s.w = 20000;
    s.h = 14000;
    s.layers = 2;
    for (int i = 0; i < 6; ++i) {
        const double y = 2500 + i * 1800;
        s.comps.push_back({"TP1", "L" + std::to_string(i), 3000, y});
        s.comps.push_back({"TP1", "R" + std::to_string(i), 17000, y});
        s.nets.push_back({"N" + std::to_string(i), {"L" + std::to_string(i) + "-1", "R" + std::to_string(5 - i) + "-1"}});
    }
    const std::string dsn = d.file("wb.dsn", krtest::make_dsn(s));
    const std::string out = d.at("wb.ses");
    const std::string rep = d.at("wb.json");
    Run r1 = cli({"--input", dsn, "--output", out, "--report", rep, "--wide-batch", "--threads", "1", "--edge-clearance-um", "300"});
    INFO(r1.err);
    CHECK(r1.code == kExitOk);
    const std::string ses1 = read_file(out);
    Run r4 = cli({"--input", dsn, "--output", out, "--report", rep, "--wide-batch", "--threads", "4", "--edge-clearance-um", "300"});
    CHECK(r4.code == kExitOk);
    CHECK(read_file(out) == ses1);
}

TEST_CASE("cli: --parallel-astar parses cleanly standalone and with --wide-batch", "[cli][parallel_astar]") {
    TempDir d;
    krtest::BoardSpec s;
    s.w = 20000;
    s.h = 14000;
    s.layers = 2;
    for (int i = 0; i < 4; ++i) {
        const double y = 3000 + i * 2400;
        s.comps.push_back({"TP1", "L" + std::to_string(i), 3000, y});
        s.comps.push_back({"TP1", "R" + std::to_string(i), 17000, y});
        s.nets.push_back({"N" + std::to_string(i), {"L" + std::to_string(i) + "-1", "R" + std::to_string(3 - i) + "-1"}});
    }
    const std::string dsn = d.file("pa.dsn", krtest::make_dsn(s));
    const std::string out = d.at("pa.ses");
    const std::string rep = d.at("pa.json");

    for (bool wb : {false, true}) {
        std::vector<std::string> base = {"--input", dsn, "--output", out, "--report", rep, "--parallel-astar",
                                         "--edge-clearance-um", "300"};
        if (wb) base.push_back("--wide-batch");
        auto args1 = base;
        args1.insert(args1.end(), {"--threads", "1"});
        auto args4 = base;
        args4.insert(args4.end(), {"--threads", "4"});
        Run r1 = cli(args1);
        INFO(r1.err);
        CHECK(r1.code == kExitOk);
        const std::string ses1 = read_file(out);
        Run r4 = cli(args4);
        INFO(r4.err);
        CHECK(r4.code == kExitOk);
        CHECK(read_file(out) == ses1);
    }
}
