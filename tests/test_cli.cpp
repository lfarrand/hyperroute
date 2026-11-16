#include <catch2/catch_test_macros.hpp>
#include <catch2/matchers/catch_matchers_string.hpp>

#include <cstdint>
#include <filesystem>
#include <fstream>
#include <sstream>

#include "fixtures.hpp"
#include "kr/cli.hpp"
#include "kr/dsn_reader.hpp"
#include "kr/sexpr.hpp"

using namespace kr;
using Catch::Matchers::ContainsSubstring;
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
        std::ofstream(p) << content;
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
    CHECK_THAT(cli({"--version"}).out, ContainsSubstring("0.1.0"));
    CHECK(cli({}).code == kExitUsage);
    CHECK(cli({"--input"}).code == kExitUsage);
    CHECK(cli({"--bogus"}).code == kExitUsage);
    CHECK(cli({"--grid-um", "abc"}).code == kExitUsage);
    CHECK(cli({"--grid-um"}).code == kExitUsage);
    for (const char* opt : {"--grid-um", "--edge-clearance-um", "--min-clearance-um", "--hole-clearance-um", "--hole-to-hole-um",
                            "--via-cost", "--time-limit-s", "--stall-iterations"})
        CHECK(cli({opt, "-1"}).code == kExitUsage);
    CHECK(cli({"--max-iterations", "0"}).code == kExitUsage);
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
                 "--min-clearance-um", "150", "--hole-clearance-um", "200", "--hole-to-hole-um", "200", "--max-iterations",
                 "10", "--stall-iterations", "3", "--via-cost", "8", "--time-limit-s", "60"});
    INFO(r.err);
    CHECK(r.code == kExitOk);
    CHECK_THAT(r.out, ContainsSubstring("routed 1/1"));
    CHECK_THAT(r.err, ContainsSubstring("board: 2 layers"));
    CHECK_FALSE(fs::exists(out + ".tmp"));
    SNode ses = parse_sexpr(read_file(out));
    CHECK(ses.head() == "session");
    std::string report = read_file(rep);
    CHECK_THAT(report, ContainsSubstring("\"connections_routed\": 1"));
    CHECK_THAT(report, ContainsSubstring("\"unrouted_nets\": []"));
}

TEST_CASE("cli: partial results exit with code 2 and list unrouted nets", "[cli]") {
    TempDir d;
    krtest::BoardSpec s;
    s.comps = {{"TP1", "A", 3000, 5000}, {"TP1", "B", 17000, 5000}, {"TP1", "C", 10000, 5000}};
    s.nets = {{"N\\x", {"A-1", "B-1"}}, {"M", {"C-1", "A-1"}}};
    s.extra_structure = "    (keepout \"\" (circle signal 2400 17000 5000))\n";
    std::string dsn = d.file("p.dsn", krtest::make_dsn(s));
    std::string rep = d.at("p.json");
    Run r = cli({"--input", dsn, "--output", d.at("p.ses"), "--report", rep, "--edge-clearance-um", "300"});
    CHECK(r.code == kExitPartial);
    CHECK_THAT(r.err, ContainsSubstring("unrouted nets:"));
    CHECK_THAT(read_file(rep), ContainsSubstring("\"N\\\\x\""));
    CHECK(fs::exists(d.at("p.ses")));
}

TEST_CASE("cli: unwritable destinations are errors", "[cli]") {
    TempDir d;
    std::string dsn = d.file("board.dsn", good_dsn());
    CHECK(cli({"--input", dsn, "--output", d.at("missing_dir/x.ses")}).code == kExitError);
    CHECK(cli({"--input", dsn, "--output", d.at("ok.ses"), "--report", d.at("missing_dir/r.json")}).code == kExitError);
}
