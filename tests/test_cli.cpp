// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#include <catch2/catch_test_macros.hpp>
#include <catch2/generators/catch_generators.hpp>
#include <catch2/matchers/catch_matchers_string.hpp>

#include <algorithm>
#include <atomic>
#include <cmath>
#include <cstdint>
#include <filesystem>
#include <fstream>
#include <random>
#include <regex>
#include <sstream>

#include "complete_route.hpp"
#include "doctor.hpp"
#include "file_set.hpp"
#include "exact_copper_simd.hpp"
#include "name_hint.hpp"
#include "obstacles.hpp"
#include "page_alloc.hpp"
#include "strict_json.hpp"
#include "fixtures.hpp"
#include "kr/audit_report.hpp"
#include "kr/cli.hpp"
#include "kr/routing_plan.hpp"
#include "kr/current_infer.hpp"
#include "kr/part_data.hpp"
#include "kr/dsn_reader.hpp"
#include "kr/kicad_pcb.hpp"
#include "kr/router.hpp"
#include "kr/routing_plan.hpp"
#include "kr/sexpr.hpp"
#include "kr/ses_reader.hpp"
#include "kr/ses_writer.hpp"
#include "route_checks.hpp"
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
        static std::atomic<std::uint64_t> seq{0};
        static const std::uint64_t nonce = [] {
            std::random_device rd;
            return (static_cast<std::uint64_t>(rd()) << 32) ^ static_cast<std::uint64_t>(rd());
        }();
        path = fs::temp_directory_path() /
               ("kr_cli_" + std::to_string(nonce) + "_" +
                std::to_string(seq.fetch_add(1, std::memory_order_relaxed)));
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
// An arc on Edge.Cuts without a middle point. No tool can read it.
const std::string kOpenArc = "(gr_arc (start 2 2) (end 3 3) (layer \"Edge.Cuts\"))";
const std::string kOutlineMessage = "HyperRoute cannot read 1 shape on Edge.Cuts. The board edge is not complete";
long outline_warnings(const Run& run) {
    long count = 0;
    for (std::size_t at = 0; (at = run.err.find("warning: " + kOutlineMessage, at)) != std::string::npos; ++at) ++count;
    return count;
}
std::string good_dsn() {
    krtest::BoardSpec s;
    s.comps = {{"THT2", "R1", 5000, 5000}, {"THT2", "R2", 15000, 5000}};
    s.nets = {{"A", {"R1-2", "R2-1"}}};
    return krtest::make_dsn(s);
}
}  // namespace

namespace {
detail::JsonValue query_json(const Run& run) {
    INFO(run.err);
    REQUIRE(run.code == kExitOk);
    detail::JsonValue result;
    std::string error;
    REQUIRE(detail::StrictJsonParser(run.out).parse(result, error));
    return result;
}
}  // namespace

TEST_CASE("An outer power layer needs an explicit protection request", "[cli][power_guard]") {
    TempDir t;
    auto dsn = good_dsn();
    dsn.replace(dsn.find("type signal"), 11, "type power");
    const auto input = t.file("outer.dsn", dsn);
    const auto session = t.at("outer.ses");
    const auto report = t.at("outer.json");
    const auto saved = t.at("saved.json");
    const auto route = [&](std::vector<std::string> args, bool protect, bool front) {
        args.insert(args.end(), {"--input", input, "--output", session, "--report", report, "--save-plan", saved});
        const auto run = cli(args);
        INFO(run.err);
        REQUIRE(run.code == kExitOk);
        const auto plan = parse_routing_plan_json(read_file(saved));
        REQUIRE(plan.ok);
        CHECK(plan.plan.protect_outer_power_layers == protect);
        const auto bytes = read_file(session);
        CHECK((bytes.find("(path F.Cu ") != std::string::npos) == front);
        CHECK((bytes.find("(path B.Cu ") != std::string::npos) != front);
        const auto notes = read_file(report);
        CHECK((notes.find("outer power layer F.Cu") != std::string::npos) != protect);
        CHECK((notes.find("--protect-outer-power-layers") != std::string::npos) != protect);
        return bytes;
    };
    const auto one = route({"--threads", "1"}, false, true);
    CHECK(route({"--threads", "4"}, false, true) == one);
    route({"--protect-outer-power-layers"}, true, false);
    const auto plan = t.file("guard.json", R"({"schema_version":1,"protect_outer_power_layers":true,
        "stages":[{"stage":"route"},{"stage":"verify"}]})");
    route({"--plan", plan}, true, false);
    const auto grant = t.file("grant.json", R"({"schema_version":1,"protect_outer_power_layers":false,
        "power_layer_allowlist":["A:F.Cu"],"stages":[{"stage":"route"},{"stage":"verify"}]})");
    route({"--plan", grant, "--protect-outer-power-layers"}, true, true);
}

TEST_CASE("cli: a point query measures the track gap on the selected layer", "[cli][coordinate-query]") {
    TempDir t;
    krtest::BoardSpec s;
    s.comps = {{"SMD1", "U1", 5000, 5000}, {"SMD1", "U2", 9000, 5000}};
    s.nets = {{"B", {"U1-1"}}, {"A@2", {"U2-1"}}};
    const auto input = t.file("query.dsn", krtest::make_dsn(s));
    auto point = [&](std::string spec) { return cli({"--input", input, "--query-point", spec}); };
    // The pad ends at 5400. The near edge of the 250 um track is at 5575.
    const auto hit = point("A@2@5700,5000,F.Cu");
    const auto report = query_json(hit).obj_val;
    CHECK(report.at("status").str_val == "blocked");
    const auto& blockers = report.at("blockers").arr_val;
    REQUIRE(blockers.size() == 1);
    const auto& b = blockers.front().obj_val;
    CHECK(b.at("kind").str_val == "pad");
    CHECK(b.at("net").str_val == "B");
    CHECK(b.at("pad").str_val == "U1-1");
    CHECK(b.at("distance_um").num_val == 175);
    CHECK(b.at("required_um").num_val == 210);
    CHECK(b.at("shortfall_um").num_val == 35);
    CHECK(point("A@2@5700,5000,F.Cu").out == hit.out);
    const auto floor = query_json(cli({"--input", input, "--net-clearance-um", "B=300",
                                       "--query-point", "A@2@5735,5000,F.Cu"}));
    CHECK(floor.obj_val.at("blockers").arr_val.at(0).obj_val.at("shortfall_um").num_val == 100);
    for (auto spec : {"A@2@5700,5000,B.Cu", "A@2@5735,5000,F.Cu", "A@2@9000,5000,F.Cu"}) {
        const auto clear = query_json(point(spec)).obj_val;
        CHECK(clear.at("status").str_val == "legal");
        CHECK(clear.at("blockers").arr_val.empty());
    }
    CHECK(std::distance(fs::directory_iterator(t.path), fs::directory_iterator{}) == 1);
}

TEST_CASE("cli: the via disk matches direct geometry and every site passes the verifier", "[cli][coordinate-query]") {
    TempDir t;
    krtest::BoardSpec s;
    s.comps = {{"SMD1", "U1", 2100, 5000}, {"TP1", "J1", 3200, 5600}};
    s.nets = {{"A", {"J1-1"}}, {"B", {"U1-1"}}};
    s.wiring = " (via \"Via[0-1]_600:300_um\" 850 4200 (net A))\n"
               " (wire (path B.Cu 200 500 6200 5000 6200) (net B))\n";
    s.extra_structure = " (via_keepout \"Test area\" (rect B.Cu 2100 3400 2300 3550))\n"
                        " (wire_keepout \"Tracks only\" (rect F.Cu 750 4800 1200 5300))\n";
    const auto dsn = krtest::make_dsn(s);
    const auto input = t.file("sites.dsn", dsn);
    const auto board = read_dsn(dsn);
    const int net = board.net_index("A");
    REQUIRE(net >= 0);
    RouterOptions opt;
    opt.hole_to_hole_um = 420;
    opt.hole_clearance_um = 450;
    const std::vector<std::string> args{"--query-via-sites", "A@1700,5000,1550", "--input", input,
                                        "--grid-um", "100", "--hole-to-hole-um", "420", "--hole-clearance-um", "450"};
    const auto run = cli(args);
    const auto report = query_json(run).obj_val;
    CHECK(cli(args).out == run.out);
    CHECK(report.at("status").str_val == "blocked");
    CHECK(report.at("drill_um").num_val == 300);
    const auto& sites = report.at("sites").arr_val;
    REQUIRE_FALSE(sites.empty());

    // This oracle uses only the dimensions above. The drill-to-copper rule sets
    // the 610 um reach (150 + 450 + 10). The via keepout checks copper only.
    std::size_t next = 0;
    for (int y = 3400; y <= 6600; y += 100) {
        for (int x = 100; x <= 3300; x += 100) {
            if (std::hypot(x - 1700, y - 5000) > 1550) continue;
            const double pad = std::hypot(std::max(0, std::abs(x - 2100) - 400), std::max(0, std::abs(y - 5000) - 500));
            const double zone = std::hypot(std::max(0, std::abs(x - 2200) - 100), std::max(0, y - 3550));
            if (x < 810 || pad < 610 || zone < 510 || std::abs(y - 6200) < 710 ||
                std::hypot(x - 850, y - 4200) < 730 || std::hypot(x - 3200, y - 5600) <= 1100)
                continue;
            CAPTURE(x, y);
            REQUIRE(next < sites.size());
            const auto& site = sites[next++].obj_val;
            Vec2 pos{site.at("x_um").num_val, site.at("y_um").num_val};
            REQUIRE(pos.x == x);
            REQUIRE(pos.y == y);
            RouteResult result;
            result.nets.resize(board.nets.size());
            result.nets[net].vias.push_back({board.nets[net].via, pos});
            CHECK(verify_routes(board, result, opt).empty());
        }
    }
    CHECK(next == sites.size());
    CHECK(std::distance(fs::directory_iterator(t.path), fs::directory_iterator{}) == 1);
}

TEST_CASE("cli: coordinate queries distinguish holes, keepouts and mask owners", "[cli][coordinate-query]") {
    TempDir t;
    krtest::BoardSpec s;
    s.nets = {{"N", {}}, {"P", {}}};
    s.extra_structure = " (via_keepout \"Test area\" (rect B.Cu 7000 4000 7200 4400))\n"
                        " (keepout \"kr_graphic|mask|U1|F.Mask|claim\" (rect F.Cu 11000 2000 16000 4000))\n";
    s.wiring = " (via \"Via[0-1]_600:300_um\" 5000 5000 (net N))\n"
               " (wire (path F.Cu 100 11000 2100 11200 2100) (net P))\n";
    const auto input = t.file("query.dsn", krtest::make_dsn(s));
    auto via = [&](std::string value) {
        return query_json(cli({"--input", input, "--query-via-sites", value})).obj_val;
    };
    const auto at_hole = via("N@5100,5000,0");
    CHECK(at_hole.at("sites").arr_val.empty());
    const auto& hits = at_hole.at("blockers").arr_val;
    REQUIRE(hits.size() == 2);
    CHECK(std::any_of(hits.begin(), hits.end(), [](const auto& h) {
        return h.obj_val.at("reason").str_val == "hole_to_hole" && h.obj_val.at("required_um").num_val == 260;
    }));
    const auto zone = via("N@7100,4200,0");
    CHECK(zone.at("blockers").arr_val.at(0).obj_val.at("name").str_val == "Test area");
    CHECK(query_json(cli({"--input", input, "--query-point", "N@7100,4200,B.Cu"})).obj_val.at("status").str_val == "legal");
    CHECK(via("N@14000,3000,0").at("sites").arr_val.empty());
    CHECK(via("P@14000,3000,0").at("sites").arr_val.size() == 1);
    CHECK(via("P@-2000,3000,0").at("blockers").arr_val.at(0).obj_val.at("reason").str_val == "outside_outline");
    CHECK(via("N@9000,5000,100").at("sites").arr_val.size() == 5);
    // All four axial sites at seven pitches belong to the disk.
    auto disk = [&](std::string radius) {
        const auto run = cli({"--input", input, "--grid-um", "0.1", "--query-via-sites", "N@9000,5000," + radius});
        return query_json(run).obj_val.at("sites").arr_val.size();
    };
    CHECK(disk("0.7") == 149);
    CHECK(disk("0.69999") == 145);
}

TEST_CASE("cli: coordinate queries report every static obstacle kind and hole rule", "[cli][coordinate-query]") {
    TempDir t;
    krtest::BoardSpec s;
    s.nets = {{"N", {}}, {"P", {}}};
    s.wiring = " (wire (path F.Cu 200 2000 5000 3000 5000) (net P))\n";
    s.extra_structure = " (keepout \"Copper keepout\" (rect F.Cu 4000 4000 4500 4500))\n"
                        " (wire_keepout \"Track keepout\" (rect F.Cu 6000 4000 6500 4500))\n"
                        " (keepout \"\" (rect signal 8000 4000 8500 4500))\n";
    std::string dsn = krtest::make_dsn(s);
    const auto parser_pos = dsn.find("(parser");
    REQUIRE(parser_pos != std::string::npos);
    const auto parser_end = dsn.find(")", dsn.find("(string_quote", parser_pos));
    REQUIRE(parser_end != std::string::npos);
    dsn.insert(parser_end + 1, " (constant HR_PAD_V1_slot \"(400 - (path hole 200 11000 5000 11400 5000))\")");
    const auto input = t.file("kinds.dsn", dsn);
    auto point = [&](std::string spec) {
        return query_json(cli({"--input", input, "--query-point", spec})).obj_val;
    };
    auto via = [&](std::string spec, std::vector<std::string> extra = {}) {
        std::vector<std::string> args{"--input", input, "--query-via-sites", spec};
        args.insert(args.end(), extra.begin(), extra.end());
        return query_json(cli(args)).obj_val;
    };
    auto has_kind = [](const auto& rep, const std::string& kind, const std::string& reason = "") {
        const auto& arr = rep.at("blockers").arr_val;
        return std::any_of(arr.begin(), arr.end(), [&](const auto& h) {
            return h.obj_val.at("kind").str_val == kind &&
                   (reason.empty() || h.obj_val.at("reason").str_val == reason);
        });
    };
    CHECK(has_kind(point("N@2500,5000,F.Cu"), "fixed_copper", "contact"));
    CHECK(has_kind(point("N@4250,4250,F.Cu"), "keepout", "contact"));
    CHECK(has_kind(point("N@6250,4250,F.Cu"), "wire_keepout", "contact"));
    CHECK(has_kind(point("N@200,5000,F.Cu"), "edge", "clearance"));
    CHECK(has_kind(point("N@8250,4250,F.Cu"), "cutout", "contact"));
    CHECK(has_kind(via("N@11200,5000,0"), "pad_hole", "hole_to_hole"));
    CHECK(has_kind(via("N@2500,5650,0", {"--hole-clearance-um", "450"}), "fixed_copper", "hole_to_copper"));
}

TEST_CASE("cli: reject invalid coordinate queries before any writes", "[cli][coordinate-query]") {
    TempDir t;
    const auto input = t.file("board.dsn", good_dsn());
    const auto out = t.at("forbidden.ses");
    for (auto bad : {"", "A", "A@1,F.Cu", "@0,0,F.Cu", "A@nan,0,F.Cu", "A@1,2,X", "X@1,2,F.Cu"})
        CHECK(cli({"--input", input, "--query-point", bad}).code == kExitUsage);
    for (auto bad : {"A@1,2,-1", "A@1,2,inf", "A@1,2,3,4", "A@1,2,50001"})
        CHECK(cli({"--query-via-sites", bad, "--input", input}).code == kExitUsage);
    CHECK(cli({"--query-point", "A@0,0,F.Cu"}).code == kExitUsage);
    CHECK(cli({"--input", input, "--query-via-sites", "A@1,2,0", "--grid-um", "1e-8"}).code == kExitUsage);
    CHECK(cli({"--input", input, "--query-point", "A@0,0,F.Cu", "--query-via-sites", "A@0,0,0"}).code == kExitUsage);
    for (auto flag : {"--output", "--report", "--save-plan", "--pcb-out"}) {
        const auto rejected = cli({"--input", input, flag, out, "--query-point", "A@0,0,F.Cu"});
        CHECK(rejected.code == kExitUsage);
        CHECK(rejected.out.empty());
        CHECK_FALSE(fs::exists(out));
    }
    krtest::BoardSpec s;
    s.nets = {{"N", {}}};
    s.with_via = false;
    CHECK(cli({"--input", t.file("none.dsn", krtest::make_dsn(s)), "--query-via-sites", "N@1,1,1"}).code == kExitUsage);
    CHECK(cli({"--input", t.at("missing.dsn"), "--query-point", "A@0,0,F.Cu"}).code == kExitError);
}

TEST_CASE("cli: the suggestion catalog matches every parsed option", "[cli][name_hint]") {
    // Use the same pattern as parsed_options in tools/check_options.py.
    const auto source = read_file(KR_SOURCE_DIR "/src/cli.cpp");
    const std::regex comparison(R"opt(\ba\s*==\s*"(--?[a-z][a-z0-9-]*)")opt");
    std::set<std::string> parsed;
    for (std::sregex_iterator i(source.begin(), source.end(), comparison), end; i != end; ++i)
        parsed.insert((*i)[1].str());
    const auto help = cli({"--help"}).out;
    const auto names = detail::option_names(help);
    REQUIRE_FALSE(parsed.empty());
    CHECK(std::set<std::string>(names.begin(), names.end()) == parsed);
}

TEST_CASE("cli: unknown options give one line and only an unambiguous suggestion", "[cli]") {
    for (const auto& [option, hint] : std::vector<std::pair<std::string, std::string>>{
             {"--audit", " Did you mean '--audit-board'?"},
             {"--prefligth", " Did you mean '--preflight'?"},
             {"--dc-caess", " Did you mean '--dc-cases'?"},
             {"--threds", " Did you mean '--threads'?"},
             {"--inptu", " Did you mean '--input'?"},
             {"--helpp", " Did you mean '--help'?"},
             {"--verbxse", " Did you mean '--verbose'?"},
             {"--plae", ""},  // --plane, --place or --plan
             {"-x", ""},      // -h or -v
             {"--unrelated", ""}}) {
        CAPTURE(option);
        const Run r = cli({option});
        CHECK(r.code == 64);
        CHECK(r.out.empty());
        CHECK(r.err == "error: unknown option '" + option + "'." + hint + " See --help.\n");
    }
    CHECK(cli({"--bad\nname"}).err == "error: unknown option '--bad\\nname'. See --help.\n");
    CHECK_THAT(cli({}).err, ContainsSubstring("Try hyperroute --input"));
    CHECK(cli({"--inspect-diff-pair", "USB"}).err ==
          "error: --inspect-diff-pair requires --input <board.kicad_pcb>. See --help.\n");
    CHECK(cli({"-h"}).out == cli({"--help"}).out);
    CHECK(cli({"--help"}).err.empty());
}

TEST_CASE("cli: missing values name the offending option", "[cli]") {
    CHECK_THAT(cli({"--pcb-in"}).err, ContainsSubstring(".kicad_pcb or .hr"));
    for (const std::string flag : {"--input", "--output", "--report"}) {
        const auto result = cli({flag, "--output", "board.ses"});
        CHECK(result.code == kExitUsage);
        CHECK(result.err == "error: " + flag + " needs a path\n");
    }
    for (const std::string flag : {"--pcb-in", "--pcb-out", "--report-html", "--audit-json"}) {
        const auto result = cli({flag, "--verbose"});
        CHECK(result.code == kExitUsage);
        CHECK_THAT(result.err, ContainsSubstring(flag + " needs"));
    }
    for (const auto text : {"", "   "})
        CHECK_THAT(cli({"--prompt", text, "--prompt-out", "dir"}).err, ContainsSubstring("non-empty"));
    CHECK_THAT(cli({"--help"}).out, ContainsSubstring("prompt refused for safety"));
}

TEST_CASE("cli: preflight cannot supply a missing path", "[cli][name_hint]") {
    for (const std::string flag : {"--input", "--output", "--report"}) {
        const auto r = cli({flag, "--preflight"});
        CHECK(r.code == kExitUsage);
        CHECK(r.err == "error: " + flag + " needs a path\n");
    }
}

TEST_CASE("cli: plan and floorplan key errors occupy one line", "[cli][name_hint]") {
    TempDir d;
    const auto plan = d.file("plan.json", R"({"schema_versoin":1,"stages":[]})");
    const auto saved = d.at("saved.json");
    const auto board = d.at("board.kicad_pcb");
    const auto session = d.at("board.ses");
    const auto normal = cli({"--input", board, "--output", session, "--plan", plan});
    const auto save = cli({"--plan", plan, "--save-plan", saved});
    CHECK(normal.code == 64);
    CHECK(save.code == 64);
    CHECK(normal.err == save.err);
    CHECK_THAT(normal.err, ContainsSubstring("schema_versoin: unknown top-level key 'schema_versoin'"));
    CHECK_THAT(normal.err, ContainsSubstring("Did you mean 'schema_version'? See --help. (line 1, col "));
    CHECK(normal.err.find('\n') == normal.err.size() - 1);
    CHECK_FALSE(fs::exists(saved));
    CHECK_FALSE(fs::exists(session));

    const auto floorplan = d.file("floorplan.json", R"({"schema_version":1,"blocks":[{"ref_glob":true}]})");
    const auto fp = cli({"--pcb-in", board, "--floorplan", floorplan});
    CHECK(fp.code == 64);
    CHECK(fp.err == "error: --floorplan '" + floorplan +
                    "': unknown key 'ref_glob' in blocks[0]. Did you mean 'ref_globs'? See --help.\n");
}

TEST_CASE("cli: doctor reports each capability once and writes no files", "[cli][doctor]") {
    TempDir d;
    struct RestoreDirectory {
        fs::path saved = fs::current_path();
        ~RestoreDirectory() { fs::current_path(saved); }
    } restore;
    fs::current_path(d.path);
    detail::clear_last_page_stats();
    const Run r = cli({"--doctor"});
    CHECK_FALSE(detail::last_page_stats().has_value());
    REQUIRE(r.code == kExitOk);
    CHECK(r.err.empty());
    CHECK(cli({"--doctor"}).out == r.out);
    std::istringstream report(r.out);
    std::string line;
    for (const char* name : {"ordinary-pages", "large-pages", "build", "cpu", "simd", "gpu",
                             "kicad-cli", "harness", "swig", "swig-free", "kipy", "kicad-ipc"}) {
        REQUIRE(std::getline(report, line));
        CHECK(std::regex_match(line, std::regex(std::string("(ok|info) ") + name + " [^ ]+.*")));
    }
    CHECK_FALSE(std::getline(report, line));
    CHECK(cli({"--doctor", "--report", "report.json"}).code == kExitUsage);
    CHECK(cli({"--output", "board.ses", "--doctor"}).code == kExitUsage);
    CHECK(cli({"--help", "--doctor"}).code == kExitUsage);
    for (const char* option : {"--version", "--doctor", "--preflight", "--audit-board", "--live",
                               "--dc-cases", "--inspect-gerber", "--fab-profile", "--large-pages"}) {
        CAPTURE(option);
        const auto conflict = cli({option, "--doctor=json"});
        CHECK(conflict.code == kExitUsage);
        CHECK(conflict.out.empty());
        CHECK_THAT(conflict.err, ContainsSubstring("use --doctor alone"));
        CHECK(cli({"--doctor", option}).code == kExitUsage);
    }
    CHECK(cli({"--doctor=json"}).code == kExitOk);
    CHECK(fs::is_empty(d.path));

    std::ostringstream broken, err;
    broken.setstate(std::ios::badbit);
    CHECK(run_cli({"--doctor"}, broken, err) == kExitError);
}

TEST_CASE("cli: only a required doctor failure changes the exit code", "[cli][doctor]") {
    using detail::LargePages;
    detail::DoctorChecks checks{true, LargePages::Unknown, false, false, false};
    std::ostringstream out;
    REQUIRE(detail::report_doctor(checks, out) == kExitOk);
    CHECK_THAT(out.str(), StartsWith("ok ordinary-pages "));
    CHECK_THAT(out.str(), ContainsSubstring("info large-pages The system did not confirm"));
    CHECK_THAT(out.str(), ContainsSubstring("info kicad-cli No executable"));
    CHECK_THAT(out.str(), ContainsSubstring("info kicad-ipc KICAD_API_SOCKET is missing"));
    CHECK_THAT(out.str(), ContainsSubstring("info gpu "));
    CHECK(out.str().find("fail ") == std::string::npos);

    CHECK_THAT(out.str(), ContainsSubstring("Hardware threads unknown, NUMA nodes unknown, L3 groups unknown"));
    CHECK_THAT(out.str(), ContainsSubstring("Automatic selection"));
    CHECK_THAT(out.str(), ContainsSubstring("No pcbnew.py"));
    CHECK_THAT(out.str(), ContainsSubstring("No kipy package"));
    CHECK_THAT(out.str(), ContainsSubstring("needs kicad-cli for DRC"));

    checks = {false, LargePages::Supported, true, true, true, true, true, 32, 1, 2, detail::Harness::SwigFree};
    out.str("");
    REQUIRE(detail::report_doctor(checks, out) == kExitError);
    CHECK_THAT(out.str(), StartsWith("fail ordinary-pages "));
    CHECK_THAT(out.str(), ContainsSubstring("ok large-pages "));
    CHECK_THAT(out.str(), ContainsSubstring("info kicad-cli Found"));
    CHECK_THAT(out.str(), ContainsSubstring("The server was not contacted."));
    CHECK_THAT(out.str(), ContainsSubstring("Hardware threads 32, NUMA nodes 1, L3 groups 2"));
    CHECK_THAT(out.str(), ContainsSubstring("selects the SWIG-free harness"));
    CHECK_THAT(out.str(), ContainsSubstring("Found pcbnew.py"));
    CHECK_THAT(out.str(), ContainsSubstring("Found the kipy package"));
    CHECK_THAT(out.str(), ContainsSubstring("KR_NO_SWIG=1"));
    out.str("");
    REQUIRE(detail::report_doctor(checks, out, true) == kExitError);
    CHECK_THAT(out.str(), ContainsSubstring(R"("status":"fail","capability":"ordinary-pages")"));

    checks = {true, LargePages::NoPrivilege, false, true, false};
    out.str("");
    CHECK(detail::report_doctor(checks, out) == kExitOk);
    CHECK_THAT(out.str(), ContainsSubstring("Lock pages in memory"));
    CHECK_THAT(out.str(), ContainsSubstring("KICAD_API_TOKEN is missing"));

    checks.harness = detail::Harness::Swig;
    checks.large_pages = LargePages::Disabled;
    out.str("");
    CHECK(detail::report_doctor(checks, out) == kExitOk);
    CHECK_THAT(out.str(), ContainsSubstring("selects the SWIG harness"));
    CHECK_THAT(out.str(), ContainsSubstring("disabled transparent huge pages"));
}

TEST_CASE("cli: doctor uses the active copper dispatch and keeps it unchanged", "[cli][doctor]") {
    using namespace grid_router::exact_simd;
    const auto level = exact_copper_ops().level;
    CHECK_THAT(cli({"--doctor"}).out, ContainsSubstring(std::string("uses ") + simd_level_name(level) + "."));
    {
        ScopedSimdOverride scalar(SimdLevel::Scalar);
        REQUIRE(scalar.active());
        const auto r = cli({"--doctor"});
        CHECK(r.code == kExitOk);
        CHECK_THAT(r.out, ContainsSubstring("info simd The copper check uses scalar."));
        CHECK(exact_copper_ops().level == SimdLevel::Scalar);
    }
    CHECK(exact_copper_ops().level == level);
}

TEST_CASE("cli: each option consumes its arguments and leaves the next option for the parser", "[cli]") {
    // Stop at a known numeric error before any mode can read a board or start a server.
    // A missing continue reports the preceding option as unknown instead.
    for (auto args : std::vector<std::vector<std::string>>{
             {"--plane-fanout-um", "500", "--power-stage-pours", "--plane", "GND:In1.Cu",
              "--plane-share", "100", "--plane-solid-nets", "GND,VCC", "--temp-rise-c", "10",
              "--stitch-spacing-mm", "2", "--auto-stitch", "--power-width-fallback", "--obstacle-zones"},
             {"--return-via-mm", "1", "--return-cap-mhz", "10", "--return-cap-max-ohm", "10",
              "--solder-heat-near-mm", "0.5", "--hole-head-clear-mm", "1",
              "--converter-input-cap-mm", "3", "--max-drill-aspect", "10", "--min-inside-radius-mm", "0.1", "--max-drill-mm", "6",
              "--fab-profile", "2026-standard-2layer", "--strict-sizes"},
             {"--fab-profile", "jlcpcb_2l_standard", "--fab-tier", "standard", "--layer-cost", "F.Cu:2",
              "--net-layers", "GND:F.Cu,B.Cu", "--keep-away", "GND:VCC:1", "--no-neckdown-classes", "Power"},
             {"--live", "--live=0", "--live-port", "1234", "--checkpoint", "--watchdog-s", "60"},
             {"--layer-direction-cost", "2", "--repair-bar-locked", "--gpu-escape-macros", "--escape-lanes", "--no-escape-lanes",
              "--prune-unroutable", "--pass-rollback", "--no-pass-rollback", "--rnd-decompose",
              "--parallel-endgame", "--portfolio", "2"},
             {"--inspect-gerber", "top.gbr", "--cross-format-report", "-", "--input-supplement", "extra.json",
              "--truth-manifest", "truth.json"},
             {"--time-matching", "--length-group", "bus:D*", "--length-report", "lengths.json"}}) {
        CAPTURE(args);
        args.push_back("--threads");
        const auto result = cli(args);
        CHECK(result.code == kExitUsage);
        CHECK(result.out.empty());
        CHECK(result.err == "error: --threads needs a numeric value\n");
    }
}

TEST_CASE("cli: help, version and usage errors", "[cli]") {
    CHECK(cli({"--help"}).code == kExitOk);
    CHECK_THAT(cli({"-h"}).out, ContainsSubstring("Usage"));
    CHECK(cli({"--version"}).out == "hyperroute " KR_VERSION "\ncommit: " KR_BUILD_COMMIT "\n");
    CHECK_THAT(cli({"--help"}).out, StartsWith("hyperroute " KR_VERSION " - "));
    CHECK(cli({}).code == kExitUsage);
    CHECK(cli({"--input"}).code == kExitUsage);
    CHECK(cli({"--bogus"}).code == kExitUsage);
    CHECK(cli({"--detour-vias", "1.5"}).code == kExitUsage);
    CHECK(cli({"--detour-vias", "-1"}).code == kExitUsage);
    CHECK(cli({"--detour-ratio", "nan"}).code == kExitUsage);
    CHECK(cli({"--detour-ratio", "-1"}).code == kExitUsage);
    const auto unknown = cli({"--threads", "4", "--route-tidy", "--via-cost", "8", "--obstacle-zones",
                              "--post-smooth-recovery", "--gnd-conegotiate", "--fab-tier", "hdi", "--bogus"});
    CHECK(unknown.code == kExitUsage);
    CHECK_THAT(unknown.err, StartsWith("error: unknown option '--bogus'"));
    const auto mixed = cli({"--stall-iterations", "2", "--layer-direction-cost", "1", "--autoroute",
                            "--wide-batch", "--detour-retry", "--unknown-after-groups"});
    CHECK(mixed.code == kExitUsage);
    CHECK_THAT(mixed.err, ContainsSubstring("unknown option '--unknown-after-groups'"));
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

TEST_CASE("cli: BGA macro advice requires the escape planner", "[cli][gpu_macro]") {
    TempDir d;
    const auto input = d.file("board.dsn", good_dsn());
    const auto session = d.at("board.ses");
    const auto report = d.at("board.json");
    std::vector<std::string> args{"--input", input, "--output", session, "--report", report};
    REQUIRE(cli(args).code == kExitOk);
    const auto base = read_file(session);
    CHECK(read_file(report).find("gpu_escape_macros") == std::string::npos);
    args.insert(args.end(), {"--no-escape-planner", "--gpu-escape-macros"});
    REQUIRE(cli(args).code == kExitOk);
    CHECK(read_file(report).find("gpu_escape_macros") == std::string::npos);
    args.push_back("--escape-planner");
    REQUIRE(cli(args).code == kExitOk);
    CHECK_THAT(read_file(report), ContainsSubstring(
        "\"gpu_escape_macros\": {\"adapters_probed\": 0, \"selected_device\": null"));
    CHECK(read_file(session) == base);
}

TEST_CASE("cli: recovery options enable independent reports", "[cli][clear_path]") {
    TempDir d;
    const auto input = d.file("board.dsn", good_dsn());
    const auto session = d.at("board.ses");
    const auto report = d.at("board.json");
    const std::vector<std::string> args{"--input", input, "--output", session, "--report", report};
    REQUIRE(cli(args).code == kExitOk);
    const auto baseline = read_file(session);
    CHECK(read_file(report).find("\"clear_path_recovery\"") == std::string::npos);
    CHECK(read_file(report).find("\"gnd_conegotiate\"") == std::string::npos);
    for (const bool direct : {true, false}) {
        auto trial = args;
        trial.push_back(direct ? "--post-smooth-recovery" : "--gnd-conegotiate");
        REQUIRE(cli(trial).code == kExitOk);
        const auto text = read_file(report);
        CHECK((text.find("\"clear_path_recovery\"") != std::string::npos) == direct);
        CHECK((text.find("\"gnd_conegotiate\"") != std::string::npos) == !direct);
        CHECK(read_file(session) == baseline);
    }
}

TEST_CASE("cli: only --conflict-repair adds the joint repair report", "[cli][conflict_repair]") {
    TempDir d;
    const auto dsn = d.file("board.dsn", good_dsn());
    const auto ses = d.at("board.ses");
    const auto report = d.at("board.json");
    std::vector<std::string> args{"--input", dsn, "--output", ses, "--report", report};
    REQUIRE(cli(args).code == kExitOk);
    const auto base = read_file(ses);
    CHECK(read_file(report).find("\"conflict_repair\"") == std::string::npos);
    args.push_back("--conflict-repair");
    REQUIRE(cli(args).code == kExitOk);
    CHECK_THAT(read_file(report), ContainsSubstring("\"conflict_repair\": {\"probes\": 0, \"zones\": 0"));
    // The phase counts attempts and made none. That is not the null of a phase that does not count.
    const std::string text = read_file(report);
    const auto at = text.find("{\"phase\": \"conflict repair\"");
    REQUIRE(at != std::string::npos);
    CHECK_THAT(text.substr(at, text.find('\n', at) - at), ContainsSubstring("\"connection_attempts\": {}"));
    CHECK(read_file(ses) == base);
}

TEST_CASE("cli: self-check and the default yield limit keep the same session", "[cli][item91]") {
    TempDir d;
    const auto input = d.file("board.dsn", good_dsn());
    const auto session = d.at("board.ses");
    const auto report = d.at("board.json");
    REQUIRE(cli({"--input", input, "--output", session}).code == kExitOk);
    const auto original = read_file(session);
    const Run r = cli({"--input", input, "--output", session, "--report", report,
                       "--self-check", "--yield-stop-exp", "40000000"});
    INFO(r.err);
    REQUIRE(r.code == kExitOk);
    CHECK(read_file(session) == original);
    CHECK_THAT(read_file(report), ContainsSubstring("\"self_check\""));
    CHECK_THAT(read_file(report), !ContainsSubstring("\"self_check\": {\"runs\": 0,"));
    CHECK_THAT(read_file(report), ContainsSubstring("\"failures\": 0"));
    for (const char* bad : {"-1", "1.5", "10abc", "9223372036854775808", ""})
        CHECK(cli({"--input", input, "--output", session, "--yield-stop-exp", bad}).code == kExitUsage);
    CHECK(read_file(session) == original);
}

// Synthetic board with a balanced pair, two crossed signals and a supply pin.
static const std::string native_board = R"pcb((kicad_pcb (version 20260206) (generator "pcbnew")
 (general (thickness 1.6))
 (layers (0 "F.Cu" signal) (2 "B.Cu" signal) (25 "Edge.Cuts" user))
 (net 0 "") (net 1 "DP_P") (net 2 "DP_N") (net 3 "D0") (net 4 "D1") (net 5 "+3V3")
 (gr_rect (start 0 0) (end 30 20) (stroke (width 0.1) (type solid)) (layer "Edge.Cuts"))
 (footprint "Test:Bank" (layer "F.Cu") (at 5 5)
  (property "Reference" "U1" (at 0 -2) (layer "F.SilkS"))
  (property "Value" "DRV" (at 0 -4) (layer "F.Fab"))
  (pad "1" smd rect (at 0 0) (size 0.6 0.6) (layers "F.Cu") (net "DP_P"))
  (pad "2" smd rect (at 0 1) (size 0.6 0.6) (layers "F.Cu") (net "DP_N"))
  (pad "3" smd rect (at 0 4) (size 0.6 0.6) (layers "F.Cu") (net "D1"))
  (pad "4" smd rect (at 0 8) (size 0.6 0.6) (layers "F.Cu") (net "D0"))
  (pad "5" smd rect (at 0 10) (size 0.6 0.6) (layers "F.Cu") (net "+3V3")))
 (footprint "Test:Bank" (layer "F.Cu") (at 25 5)
  (property "Reference" "U2" (at 0 -2) (layer "F.SilkS"))
  (property "Value" "RX" (at 0 -4) (layer "F.Fab"))
  (pad "1" smd rect (at 0 0) (size 0.6 0.6) (layers "F.Cu") (net "DP_P"))
  (pad "2" smd rect (at 0 1) (size 0.6 0.6) (layers "F.Cu") (net "DP_N"))
  (pad "3" smd rect (at 0 4) (size 0.6 0.6) (layers "F.Cu") (net "D0"))
  (pad "4" smd rect (at 0 8) (size 0.6 0.6) (layers "F.Cu") (net "D1")))
 (segment (start 5 5) (end 25 5) (width 0.2) (layer "F.Cu") (net "DP_P"))
 (segment (start 5 6) (end 25 6) (width 0.2) (layer "F.Cu") (net "DP_N"))
)
)pcb";

TEST_CASE("cli: native operations reject net bounds before opening outputs", "[cli][net_bounds][item91]") {
    TempDir d;
    const auto input = d.file("bank.kicad_pcb", native_board);
    const std::string limits = R"({"schema_version":1,"nets":{"DP_N":{"max_length_mm":20}}})";
    const std::string parts = R"({"schema_version":1,"entries":{}})";
    const auto cache = d.file("parts.json", parts);
    const auto bounds = d.file("bounds.json", limits);
    const auto report = d.at("report.json");
    const std::vector<std::vector<std::string>> operations = {
        {"--infer-currents"}, {"--part-data", cache}, {"--pin-swap", "U1:3,4"}, {"--tune-diff-pair", "DP"}};
    for (const auto& op : operations) {
        CAPTURE(op);
        std::vector<std::string> native{"--input", input};
        native.insert(native.end(), op.begin(), op.end());
        REQUIRE(cli(native).code == kExitOk);
        for (bool first : {false, true}) {
            for (bool alias : {false, true}) {
                CAPTURE(first, alias);
                d.file("bounds.json", limits);
                d.file("report.json", "old report");
                auto args = native;
                args.insert(first ? args.begin() : args.end(), {"--net-bounds", bounds});
                args.insert(args.end(), {"--report", alias ? bounds : report});
                CHECK(cli(args).code == kExitUsage);
                CHECK(read_file(bounds) == limits);
                CHECK(read_file(report) == "old report");
                CHECK(read_file(input) == native_board);
                CHECK(read_file(cache) == parts);
            }
        }
    }
    d.file("bounds.json", limits);
    // The fixture leaves D0 and D1 open. The bounds report must keep the audit verdict.
    REQUIRE(cli({"--pcb-in", input, "--audit-board"}).code == kExitPartial);
    REQUIRE(cli({"--pcb-in", input, "--net-bounds", bounds, "--audit-json", report}).code == kExitPartial);
    CHECK_THAT(read_file(report), ContainsSubstring("\"net_bounds\""));
    CHECK(read_file(bounds) == limits);
    CHECK(read_file(input) == native_board);
}

TEST_CASE("cli: named DC simulations give identical JSON and HTML across thread counts", "[dc-cases][cli]") {
    TempDir d;
    const auto pcb = d.file("bank.kicad_pcb", native_board);
    const auto cases = d.file("cases.json", R"({"schema_version":1,"cases":[
        {"name":"A<&>","net":"DP_P","reference":{"ref":"U1","pin":"1"},"power_w":{"U1":0.001},
         "terminals":[{"ref":"U2","pin":"1","current_a":-0.1}]}]})");
    auto run = [&](const std::string& threads, const std::string& html) {
        return cli({"--pcb-in", pcb, "--dc-cases", cases, "--threads", threads, "--report-html", html});
    };
    const auto one = run("1", d.at("one.html"));
    INFO(one.err);
    REQUIRE(one.code == kExitOk);
    const auto many = run("8", d.at("many.html"));
    REQUIRE(many.code == kExitOk);
    CHECK(one.out == many.out);
    const auto html = read_file(d.at("one.html"));
    CHECK(html == read_file(d.at("many.html")));
    CHECK_THAT(html, ContainsSubstring("A&lt;&amp;&gt;"));
    CHECK_THAT(html, ContainsSubstring("F.Cu current"));
    CHECK_THAT(html, ContainsSubstring("B.Cu temperature"));
    CHECK_THAT(html, ContainsSubstring("<path fill="));
    CHECK_THAT(html, ContainsSubstring("simulation, not validated against a measurement"));
    CHECK_THAT(one.out, ContainsSubstring("\"copper_source\":\"default_fallback\""));
    CHECK_THAT(one.out, ContainsSubstring("\"a_mm\":3.7"));
    CHECK_THAT(one.out, ContainsSubstring("\"a_mm\":7"));
    CHECK(cli({"--dc-cases", cases, "--pcb-in", pcb, "--report", d.at("out.json")}).code == kExitOk);
    CHECK(read_file(d.at("out.json")) == one.out);
    CHECK(run("1", cases).code == kExitUsage);
    CHECK(run("1", pcb).code == kExitUsage);
    CHECK(cli({"--dc-cases", cases, "--pcb-in", pcb, "--pcb-out", d.at("new.kicad_pcb")}).code == kExitUsage);
    CHECK(cli({"--dc-cases", cases, "--pcb-in", pcb, "--report", d.at("a"), "--report-html", d.at("a")}).code == kExitUsage);
    CHECK(cli({"--dc-cases", cases, "--dc-cases", cases, "--pcb-in", pcb}).code == kExitUsage);
    CHECK(cli({"--dc-cases", cases}).code == kExitUsage);
    CHECK(cli({"--dc-cases"}).code == kExitUsage);

    const auto disconnected = d.file("open.json", R"({"schema_version":1,"cases":[
        {"name":"open","net":"D1","reference":{"ref":"U1","pin":"3"},
         "terminals":[{"ref":"U2","pin":"4","current_a":0}]}]})");
    const auto prior = d.file("prior.json", "previous");
    const auto fail = cli({"--dc-cases", disconnected, "--pcb-in", pcb, "--report", prior});
    CHECK(fail.code == kExitSimulationFailed);
    CHECK_THAT(fail.err, ContainsSubstring("case open"));
    CHECK_THAT(fail.err, ContainsSubstring("U2-4"));
    CHECK_THAT(fail.err, ContainsSubstring("U1-3"));
    CHECK(read_file(prior) == "previous");
}

TEST_CASE("DC cases compare the full load with each guaranteed limit", "[dc_cases][dc-cases][cli][item462]") {
    TempDir d;
    auto board = native_board;
    board.insert(board.find(" (segment"), R"pcb(
 (footprint "Test:Load" (layer "F.Cu") (at 15 5)
  (property "Reference" "U3" (at 0 -2) (layer "F.SilkS"))
  (pad "1" smd rect (at 0 0) (size 0.6 0.6) (layers "F.Cu") (net "DP_P"))
  (pad "2" smd rect (at 5 0) (size 0.6 0.6) (layers "F.Cu") (net "DP_P")))
)pcb");
    const auto pcb = d.file("load.kicad_pcb", board);
    const auto cases = d.file("cases.json", R"({"schema_version":1,"ambient_c":60,"cases":[
      {"name":"both","net":"DP_P","reference":{"ref":"U1","pin":"1"},"duration_s":30,
       "terminals":[{"ref":"U2","pin":"1","current_a":-0.1},{"ref":"U3","pin":"1","current_a":-0.2},
                    {"ref":"U3","pin":"2","current_a":0.05}],
       "current_limits":[
        {"ref":"U1","kind":"regulator","qualification":"min_guaranteed","limit_a":0.25,
         "min_temp_c":0,"max_temp_c":60,"continuous":true},
        {"ref":"F1","kind":"fuse_hold","qualification":"min_guaranteed","limit_a":0.5,
         "min_temp_c":60,"max_temp_c":70,"max_duration_s":30,"derating_permille":750},
        {"ref":"U4","kind":"regulator","qualification":"min_guaranteed","limit_a":0.3,
         "min_temp_c":0,"max_temp_c":60,"continuous":true}]},
      {"name":"either","net":"DP_P","reference":{"ref":"U1","pin":"1"},
       "terminals":[{"ref":"U2","pin":"1","current_a":-0.1,"exclusive_group":"mode"},
                    {"ref":"U3","pin":"1","current_a":-0.2,"exclusive_group":"mode"},
                    {"ref":"U3","pin":"2","current_a":-0.01}],
       "current_limits":[{"ref":"U1","kind":"regulator","qualification":"min_guaranteed","limit_a":0.25,
                          "min_temp_c":0,"max_temp_c":60,"continuous":true}]}]})");
    auto run = [&](const std::string& threads) {
        return cli({"--pcb-in", pcb, "--dc-cases", cases, "--threads", threads,
                    "--report-html", d.at(threads + ".html")});
    };
    const auto one = run("1");
    const auto four = run("4");
    const auto results = query_json(one).obj_val.at("cases").arr_val;
    REQUIRE(four.code == kExitOk);
    CHECK(one.out == four.out);
    const auto html = read_file(d.at("1.html"));
    CHECK(html == read_file(d.at("4.html")));
    CHECK_THAT(html, ContainsSubstring("margin -0.05 A"));
    CHECK(read_file(pcb) == board);
    const auto& both = results.at(0).obj_val.at("current_limits").arr_val;
    REQUIRE(both.size() == 3);
    const auto& regulator = both.at(0).obj_val;
    CHECK(regulator.at("status").str_val == "fail");
    CHECK(regulator.at("demand_a").num_val == 0.3);
    CHECK(regulator.at("limit_a").num_val == 0.25);
    CHECK(regulator.at("margin_a").num_val == -0.05);
    const auto& fuse = both.at(1).obj_val;
    CHECK(fuse.at("ref").str_val == "F1");
    CHECK(fuse.at("ambient_c").num_val == 60);
    CHECK(fuse.at("duration_s").num_val == 30);
    CHECK(fuse.at("status").str_val == "pass");
    CHECK(fuse.at("limit_a").num_val == 0.375);
    CHECK(fuse.at("margin_a").num_val == 0.075);
    CHECK(both.at(2).obj_val.at("status").str_val == "pass");
    CHECK(both.at(2).obj_val.at("margin_a").num_val == 0);
    const auto& either = results.at(1).obj_val;
    const auto& check = either.at("current_limits").arr_val.at(0).obj_val;
    CHECK(check.at("demand_a").num_val == 0.21);
    CHECK(check.at("margin_a").num_val == 0.04);
    CHECK(either.at("terminals").arr_val.at(0).obj_val.at("current_a").num_val == 0);
}

TEST_CASE("DC cases give no margin without a valid guarantee", "[dc_cases][dc-cases][cli][item462]") {
    TempDir d;
    const auto pcb = d.file("bank.kicad_pcb", native_board);
    auto run = [&](const std::string& condition, const std::string& rating) {
        const auto cases = d.file("cases.json", R"({"schema_version":1,"cases":[{"name":"load","net":"DP_P",
          "reference":{"ref":"U1","pin":"1"},"terminals":[{"ref":"U2","pin":"1","current_a":-0.1}],)"
          + condition + R"("current_limits":[{"ref":"U1",)" + rating + "}]}]}");
        return cli({"--pcb-in", pcb, "--dc-cases", cases, "--report-html", d.at("load.html")});
    };
    const std::string ambient = R"("ambient_c":25,)";
    const std::string pulse = ambient + R"("duration_s":31,)";
    const std::string regulator = R"("kind":"regulator","continuous":true,)";
    const std::string guaranteed = R"("qualification":"min_guaranteed",)";
    const std::string range = R"("min_temp_c":0,"max_temp_c":60)";
    const std::string rated = R"("limit_a":0.2,)" + range;
    const std::string fuse = R"("kind":"fuse_hold","max_duration_s":30,)" + guaranteed + rated;
    auto unknown = [&](const std::string& condition, const std::string& rating) {
        CAPTURE(condition, rating);
        const auto result = query_json(run(condition, rating));
        const auto& row = result.obj_val.at("cases").arr_val.at(0).obj_val.at("current_limits").arr_val.at(0).obj_val;
        CHECK(row.at("status").str_val == "unknown");
        CHECK_FALSE(row.at("reason").str_val.empty());
        CHECK(row.at("limit_a").kind == detail::JsonValue::Kind::Null);
        CHECK(row.at("margin_a").kind == detail::JsonValue::Kind::Null);
        CHECK_THAT(read_file(d.at("load.html")), ContainsSubstring("unknown"));
    };
    unknown(ambient, regulator + R"("qualification":"typical_only",)" + rated);
    unknown(ambient, regulator + R"("qualification":"exact_max",)" + rated);
    unknown(ambient, regulator + rated);
    unknown(ambient, regulator + guaranteed + range);
    unknown(ambient, regulator + guaranteed + R"("limit_a":null,)" + range);
    unknown(ambient, regulator + guaranteed + R"("derating_permille":null,)" + rated);
    unknown(ambient, regulator + guaranteed + R"("limit_a":0.2,"max_temp_c":60)");
    unknown("", regulator + guaranteed + rated);
    unknown(R"("ambient_c":61,)", regulator + guaranteed + rated);
    unknown(ambient, fuse + R"(,"derating_permille":900)");
    unknown(pulse, fuse + R"(,"derating_permille":900)");
    unknown(ambient + R"("duration_s":20,)", fuse);
    unknown(pulse, R"("kind":"fuse_hold","continuous":true,"derating_permille":1000,"qualification":"nominal",)" + rated);
    CHECK(run(ambient, fuse + R"(,"derating_permille":1001)").code == kExitSimulationFailed);
    CHECK(run(ambient, fuse + R"(,"continuous":true)").code == kExitSimulationFailed);
    CHECK(run(ambient, regulator + guaranteed + R"("limit_a":0.0000001,)" + range).code == kExitSimulationFailed);
}

TEST_CASE("cli: native commands reject ambiguous paths before writing", "[cli][item91]") {
    TempDir d;
    struct ScopedDirectory {
        fs::path original = fs::current_path();
        explicit ScopedDirectory(const fs::path& dir) { fs::current_path(dir); }
        ~ScopedDirectory() { fs::current_path(original); }
    } cwd(d.path);
    const auto input = d.file("bank.kicad_pcb", native_board);
    const auto cache = d.file("parts.json", R"({"schema_version":1,"entries":{}})");
    const std::vector<std::vector<std::string>> commands = {
        {"--infer-currents"}, {"--tune-diff-pair", "DP"}, {"--pin-swap", "U1:3,4"}, {"--part-data", cache}};
    for (const auto& command : commands) {
        for (bool first : {false, true}) {
            CAPTURE(command, first);
            const auto prior = d.file("prior.kicad_pcb", native_board);
            std::vector<std::string> args{"--input", prior, "--input", input, "--report", prior};
            args.insert(first ? args.begin() : args.end(), command.begin(), command.end());
            CHECK(cli(args).code == kExitUsage);
            CHECK(read_file(prior) == native_board);
        }
    }
    const auto report = d.file("old.json", "old report");
    const auto board = d.file("old.kicad_pcb", "old board");
    CHECK(cli({"--input", input, "--report", "first.json", "--report", report, "--infer-currents"}).code == kExitUsage);
    CHECK(cli({"--input", input, "--pin-swap", "U1:3,4", "--output", "first.kicad_pcb",
               "--output", board}).code == kExitUsage);
    CHECK(read_file(report) == "old report");
    CHECK(read_file(board) == "old board");
    CHECK(cli({"--input", input, "--infer-currents", "--report", "--self-check"}).code == kExitUsage);
    CHECK_FALSE(fs::exists("--self-check"));
    CHECK(cli({"--input", input, "--report", "", "--infer-currents"}).code == kExitUsage);

    int id = 0;
    for (bool relative_board : {false, true}) {
        for (bool first : {false, true}) {
            auto check = [&](const std::string& suffix, bool distinct) {
                CAPTURE(relative_board, first, suffix);
                const auto name = "new-" + std::to_string(++id) + ".kicad_pcb";
                const auto output = relative_board ? name : d.at(name);
                const auto json = (relative_board ? d.at(name) : name) + suffix;
                std::vector<std::string> args{"--input", input, "--tune-diff-pair", "DP", "--output", output};
                args.insert(first ? args.begin() : args.end(), {"--report", json});
                const auto r = cli(args);
                if (distinct) {
                    REQUIRE(r.code == kExitOk);
                    CHECK_THAT(read_file(output), ContainsSubstring("(kicad_pcb"));
                    CHECK_THAT(read_file(json), ContainsSubstring("\"in_budget_untouched\": true"));
                } else {
                    CHECK(r.code == kExitUsage);
                    CHECK_FALSE(fs::exists(output));
                    CHECK_FALSE(fs::exists(json));
                }
            };
            check("", false);
#ifdef _WIN32
            check(".", false);
            check(" ", false);
#endif
            check(".json", true);
        }
    }
    CHECK(read_file(input) == native_board);
}

TEST_CASE("cli: native operations use separate inputs and atomic outputs", "[cli][item91]") {
    TempDir d;
    const auto input = d.file("bank.kicad_pcb", native_board);
    const auto output = d.file("out.kicad_pcb", "old board");
    const auto report = d.file("out.json", "old report");
    const auto cache = d.file("parts.json", R"({"schema_version":1,"entries":{}})");

    SECTION("The skew limit keeps a balanced pair intact") {
        const auto r = cli({"--input", input, "--tune-diff-pair", "DP", "--output", output, "--report", report});
        INFO(r.err);
        REQUIRE(r.code == kExitOk);
        CHECK(read_file(output) == native_board);
        CHECK_THAT(read_file(report), ContainsSubstring("\"in_budget_untouched\": true"));
    }
    SECTION("Only the two specified pins change") {
        const auto r = cli({"--input", input, "--pin-swap", "U1:3,4", "--output", output});
        INFO(r.err);
        INFO(r.out);
        REQUIRE(r.code == kExitOk);
        CHECK_THAT(r.out, ContainsSubstring("final_assignments"));
        const auto pcb = read_kicad_pcb_file(output);
        const auto& pads = pcb.footprints.at(0).pads;
        CHECK(pads.at(0).net_name == "DP_P");
        CHECK(pads.at(2).net_name == "D0");
        CHECK(pads.at(3).net_name == "D1");
        CHECK(pads.at(4).net_name == "+3V3");
    }
    SECTION("A refusal preserves the old board and writes the reason") {
        const auto r = cli({"--input", input, "--pin-swap", "U1:1,2", "--output", output});
        CHECK(r.code == kExitPartial);
        CHECK_THAT(r.out, ContainsSubstring("refusals"));
        const auto missing = cli({"--input", input, "--tune-diff-pair", "absent", "--output", output});
        CHECK(missing.code == kExitPartial);
        CHECK_THAT(missing.out, ContainsSubstring("absent"));
        CHECK(read_file(output) == "old board");
    }
    SECTION("The current report agrees with the circuit model") {
        const auto r = cli({"--input", input, "--infer-currents", "--report", report});
        REQUIRE(r.code == kExitOk);
        const auto model = build_infer_circuit_from_kicad_pcb(read_kicad_pcb_file(input));
        CHECK(read_file(report) == infer_circuit_currents(model).to_json());
        CHECK_THAT(read_file(report), ContainsSubstring("\"part_powers\""));
    }
    SECTION("The cache lookup identifies missing parts and keeps the cache intact") {
        const auto original = read_file(cache);
        const auto r = cli({"--input", input, "--part-data", cache});
        INFO(r.err);
        REQUIRE(r.code == kExitOk);
        CHECK_THAT(r.out, ContainsSubstring("\"status\": \"missing\""));
        CHECK_THAT(r.out, ContainsSubstring("U1"));
        CHECK(read_file(cache) == original);
        PartThermalElectricalRecord record;
        const auto keys = extract_board_part_queries(read_kicad_pcb_file(input));
        REQUIRE(keys.size() >= 2);
        record.key = keys[0];
        record.not_found = true;
        record.provenance.provider = "fixture";
        record.provenance.fetched_utc = "2026-12-17T00:00:00Z";
        record.provenance.read_method = "structured_field";
        PartDataCache parts;
        REQUIRE(parts.put(record));
        REQUIRE(parts.save_to_file(cache));
        const auto replay = cli({"--input", input, "--part-data", cache});
        REQUIRE(replay.code == kExitOk);
        CHECK_THAT(replay.out, ContainsSubstring("\"status\": \"not_found\""));
        CHECK_THAT(replay.out, ContainsSubstring(canonical_part_key(keys[0])));
        CHECK(cli({"--input", input, "--part-data", cache, "--report", cache}).code == kExitUsage);
        CHECK(cli({"--input", input, "--part-data", output, "--report", report}).code == kExitError);
        CHECK_THAT(read_file(report), ContainsSubstring("\"code\": \"operation.failed\""));
        CHECK_THAT(read_file(report), ContainsSubstring("\"completed_outputs\": []"));
    }
    SECTION("Reject aliases and incompatible options before any write") {
        for (const auto* option : {"--pin-swap", "--tune-diff-pair", "--part-data"})
            CHECK(cli({"--input", input, option}).code == kExitUsage);
        for (const auto* bad : {"U1", "U1:1", "U1:3,3", ":3,4", "U1:3,", "U1:3,,4", "U1:3, 4"})
            CHECK(cli({"--input", input, "--pin-swap", bad}).code == kExitUsage);
        CHECK(cli({"--input", input, "--pin-swap", "U1:1,2", "--pin-swap", "U1:2,3"}).code == kExitUsage);
        CHECK(cli({"--input", input, "--pin-swap", "U1:3,4", "--pin-swap", "U2:3,4"}).code == kExitOk);
        CHECK(cli({"--input", input, "--infer-currents", "--part-data", cache}).code == kExitUsage);
        CHECK(cli({"--input", input, "--infer-currents", "--audit-board"}).code == kExitUsage);
        CHECK(cli({"--input", input, "--infer-currents", "--output", output}).code == kExitUsage);
        CHECK(cli({"--input", input, "--pin-swap", "U1:3,4", "--output", input}).code == kExitUsage);
        CHECK(cli({"--input", input, "--pin-swap", "U1:3,4", "--output", output, "--report", output}).code == kExitUsage);
        CHECK(cli({"--input", input, "--tune-diff-pair", "DP", "--report", input}).code == kExitUsage);
        CHECK(cli({"--input", input, "--infer-currents", "--report", d.at("bank.kicad_pro")}).code == kExitUsage);
        CHECK(cli({"--input", input, "--part-data", cache, "--report", d.at("bank.kicad_dru")}).code == kExitUsage);
        CHECK(cli({"--input", input, "--infer-currents", "--report", d.at("missing/report")}).code == kExitError);
        fs::create_directory(d.at("taken.kicad_pcb"));
        CHECK(cli({"--input", input, "--pin-swap", "U1:3,4", "--output", d.at("taken.kicad_pcb")}).code == kExitError);
        CHECK(read_file(output) == "old board");
        CHECK(read_file(report) == "old report");
        for (const auto& entry : fs::directory_iterator(d.path))
            CHECK(entry.path().string().find(".kr-tmp-") == std::string::npos);
    }
    CHECK(read_file(input) == native_board);
}

TEST_CASE("cli: the plan supplies the distance limit to the KiCad audit", "[cli][item91]") {
    TempDir d;
    const auto pcb = d.file("bank.kicad_pcb", native_board);
    d.file("bank.kicad_pro", R"({"net_settings":{"netclass_assignments":{"+3V3":["Core"]}}})");
    const auto audit = d.at("audit.json");
    const auto saved = d.at("saved.json");
    auto plan = [&](const std::string& value) {
        return d.file("plan.json", R"({"schema_version":1,"stages":[{"id":"check","stage":"verify",
            "params":{"decoupling_mm_by_class":)" + value + "}}]}");
    };
    for (const char* bad : {"[]", R"({"Core":0})", R"({"Core":-1})", R"({" ":1})", R"({"Core":"x"})"})
        CHECK(cli({"--plan", plan(bad), "--save-plan", saved}).code == kExitUsage);
    const auto file = plan(R"({"Core":1.25,"Bulk":25})");
    REQUIRE(cli({"--plan", file, "--save-plan", saved}).code == kExitOk);
    CHECK_THAT(read_file(saved), ContainsSubstring("\"Core\": 1.25"));
    CHECK(cli({"--pcb-in", pcb, "--plan", saved, "--audit-json", saved}).code == kExitUsage);
    const auto r = cli({"--pcb-in", pcb, "--plan", saved, "--audit-json", audit});
    INFO(r.err);
    REQUIRE(fs::exists(audit));
    CHECK_THAT(read_file(audit), ContainsSubstring("\"threshold_mm\":1.25"));
    const auto dsn = d.file("test.dsn", good_dsn());
    const auto ses = d.at("board.ses");
    CHECK(cli({"--input", dsn, "--output", ses, "--plan", saved}).code == kExitUsage);
    const auto routed = cli({"--input", dsn, "--output", ses, "--pcb-in", pcb,
                             "--plan", saved, "--audit-json", d.at("after.json")});
    INFO(routed.err);
    REQUIRE(fs::exists(ses));
    CHECK_THAT(read_file(d.at("after.json")), ContainsSubstring("\"threshold_mm\":1.25"));
}

TEST_CASE("cli: routing options validate layer pairs, copper and scope", "[cli][item91]") {
    TempDir d;
    krtest::BoardSpec spec;
    spec.layers = 4;
    spec.comps = {{"TP1", "T1", 3000, 3000}, {"TP1", "T2", 15000, 3000},
                  {"TP1", "T3", 3000, 7000}, {"TP1", "T4", 15000, 7000}};
    spec.nets = {{"LOCK", {"T1-1", "T2-1"}}, {"SIG", {"T3-1", "T4-1"}}};
    spec.wiring = "    (wire (path F.Cu 250 3000 3000 15000 3000) (net LOCK))\n"
                  "    (wire (path F.Cu 250 9000 3000 9000 1500) (net LOCK))\n";
    const auto dsn = d.file("route.dsn", krtest::make_dsn(spec));
    const auto out = d.file("route.ses", "keep");
    const auto report = d.at("route.json");
    const auto pcb = d.file("route.kicad_pcb", native_board);
    const auto list = d.file("list.txt", "LOC*\n");

    SECTION("An invalid option leaves the session intact") {
        for (const auto* option : {"--protect-nets", "--via-span", "--normalize-existing"})
            CHECK(cli({"--input", dsn, "--output", out, option}).code == kExitUsage);
        for (const auto* span : {"F.Cu:B.Cu:blind", "X:B.Cu:micro", "F.Cu:In1.Cu:micro:200:200",
                                 "F.Cu:In1.Cu:micro:NaN:100", "F.Cu:In1.Cu:micro:250:0"})
            CHECK(cli({"--input", dsn, "--output", out, "--via-span", span}).code == kExitUsage);
        CHECK(cli({"--input", dsn, "--output", out, "--via-span", "F.Cu:In1.Cu:micro",
                   "--via-span", "In1.Cu:F.Cu:micro"}).code == kExitUsage);
        for (const auto* bad : {"absent", "re:[", "@", ",,"})
            CHECK(cli({"--input", dsn, "--output", out, "--protect-nets", bad}).code == kExitUsage);
        CHECK(cli({"--input", dsn, "--output", out, "--protect-nets", "@" + list, "--report", list}).code == kExitUsage);
        CHECK(cli({"--input", dsn, "--output", out, "--protect-nets", "LOCK",
                   "--initial-session", d.at("seed.ses")}).code == kExitUsage);
        CHECK(cli({"--input", dsn, "--output", out, "--protect-nets", "LOCK",
                   "--net-current", "LOCK:1.0A"}).code == kExitUsage);
        CHECK(cli({"--input", dsn, "--output", out, "--via-span", "F.Cu:B.Cu:through:800:400"}).code == kExitUsage);
        CHECK(cli({"--input", dsn, "--self-check"}).code == kExitUsage);
        CHECK(cli({"--input", dsn, "--edge-pad-windows"}).code == kExitUsage);
        CHECK(read_file(out) == "keep");
    }
    SECTION("A protected branch keeps its vertices during pruning and rerouting") {
        const auto r = cli({"--input", dsn, "--output", out, "--pcb-in", pcb, "--protect-nets", "@" + list,
                            "--reroute-nets", "LOCK", "--drop-dangling", "--edge-pad-windows", "--report", report});
        INFO(r.err);
        REQUIRE(r.code == kExitOk);
        CHECK_THAT(read_file(out), ContainsSubstring("30000 30000  150000 30000"));
        CHECK_THAT(read_file(out), ContainsSubstring("90000 30000  90000 15000"));
        CHECK_THAT(read_file(report), ContainsSubstring("\"nets_not_selected\": 1"));
        CHECK_THAT(read_file(out), ContainsSubstring("(net SIG"));
    }
    SECTION("A saved plan keeps the protected net") {
        const auto saved = d.at("plan.json");
        const auto r = cli({"--input", dsn, "--output", out, "--protect-nets", "LOC*",
                            "--autoroute", "--drop-dangling", "--save-plan", saved, "--report", report});
        INFO(r.err);
        REQUIRE(r.code == kExitOk);
        CHECK_THAT(read_file(out), ContainsSubstring("90000 30000  90000 15000"));
        CHECK_THAT(read_file(saved), ContainsSubstring("\"protect_nets\": [\"LOCK\"]"));
        const auto session = read_file(out);
        REQUIRE(cli({"--input", dsn, "--output", out, "--plan", saved}).code == kExitOk);
        CHECK(read_file(out) == session);
        const auto empty = d.file("empty.ses", "(session x (routes (resolution um 10) (network_out)))");
        CHECK(cli({"--input", dsn, "--output", out, "--plan", saved, "--initial-session", empty}).code == kExitUsage);
        CHECK(read_file(out) == session);
        const auto board_out = d.file("new.kicad_pcb", "keep");
        for (const auto* action : {"--repair-hygiene", "--add-teardrops"}) {
            CHECK(cli({"--input", dsn, "--output", out, "--plan", saved, "--pcb-in", pcb,
                       "--pcb-out", board_out, action}).code == kExitUsage);
            CHECK(read_file(board_out) == "keep");
            CHECK(read_file(out) == session);
        }
        REQUIRE(cli({"--input", dsn, "--output", out, "--plan", saved, "--pcb-in", pcb,
                     "--normalize-existing"}).code == kExitOk);
        CHECK_THAT(read_file(out), ContainsSubstring("30000 30000  150000 30000"));
        CHECK_THAT(read_file(out), !ContainsSubstring("30000 30000  90000 30000  150000 30000"));
    }
    SECTION("The normalizer splits a T junction and the router accepts repeated via rules") {
        const auto r = cli({"--input", dsn, "--output", out, "--pcb-in", pcb, "--normalize-existing",
                            "--via-span", "F.Cu:In1.Cu:micro:250:100", "--via-span", "In1.Cu:In2.Cu:buried",
                            "--via-span", "F.Cu:B.Cu:through", "--report", report});
        INFO(r.err);
        REQUIRE(r.code == kExitOk);
        CHECK_THAT(read_file(report), ContainsSubstring("\"via_spans\": 3"));
        CHECK_THAT(read_file(out), ContainsSubstring("30000 30000  90000 30000  150000 30000"));
    }
}

TEST_CASE("Protected copper survives rerouting and session import", "[item91][incremental]") {
    TempDir d;
    krtest::BoardSpec spec;
    spec.comps = {{"TP1", "T1", 3000, 3000}, {"TP1", "T2", 15000, 3000}};
    spec.nets = {{"LOCK", {"T1-1", "T2-1"}}};
    spec.wiring = "    (wire (path F.Cu 250 3000 3000 15000 3000) (net LOCK))\n"
                  "    (via \"Via[0-1]_600:300_um\" 9000 3000 (net LOCK))\n";
    auto board = read_dsn(krtest::make_dsn(spec));
    RouterOptions opt;
    opt.protected_nets = {"LOCK"};
    opt.reroute_nets = {"LOCK"};
    opt.drop_dangling = true;
    const auto check = [&](const RouteResult& result) {
        CHECK(result.removed_copper.empty());
        CHECK(krtest::copper_connected(board, result, 0, true));
        CHECK(verify_routes(board, result, opt).empty());
        REQUIRE(board.fixed_wires.size() == 1);
        REQUIRE(board.fixed_vias.size() == 1);
        CHECK(board.fixed_vias[0].pos.y == 3000);
        CHECK(board.fixed_wires[0].pts.front().y == 3000);
    };
    check(route_board(board, opt));
    opt.initial_session = d.file("empty.ses", "(session x (routes (resolution um 10) (network_out)))");
    InitialSessionStats stats;
    check(route_board_with_session(board, opt, &stats));
    CHECK(stats.wires_replaced == 0);
    CHECK(stats.vias_replaced == 0);
    SesData proposed;
    proposed.wires.push_back({"LOCK", "F.Cu", 250, {{3000, 7000}, {15000, 7000}}});
    proposed.vias.push_back({"LOCK", "Via[0-1]_600:300_um", {9000, 7000}});
    stats = apply_initial_session(board, proposed, opt);
    CHECK(stats.wires_skipped == 1);
    CHECK(stats.vias_skipped == 1);
    opt.initial_session.clear();
    check(route_board(board, opt));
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

TEST_CASE("cli: the report includes both clearance metrics for an isolated net", "[cli][clearance_metrics]") {
    TempDir d;
    krtest::BoardSpec spec;
    spec.comps = {{"SMD1", "U1", 5000, 5000}, {"SMD1", "U2", 15000, 5000}};
    spec.nets = {{"A", {"U1-1", "U2-1"}}};
    const auto input = d.file("single.dsn", krtest::make_dsn(spec));
    const auto report = d.at("single.json");
    REQUIRE(cli({"--input", input, "--output", d.at("single.ses"), "--report", report}).code == kExitOk);
    const auto json = read_file(report);
    CHECK_THAT(json, ContainsSubstring("\"clearance_min_ratio\": null"));
    CHECK_THAT(json, ContainsSubstring("\"tight_segment_share\": null"));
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

TEST_CASE("cli: C10 and plane options leave the next argument for the parser", "[cli][c10]") {
    Run r = cli({"--c10-pad-recovery", "--plane-fanout-um", "100", "--plane", "GND:In1.Cu",
                 "--threads", "4", "--unknown-after-plane"});
    CHECK(r.code == kExitUsage);
    CHECK_THAT(r.err, ContainsSubstring("unknown option '--unknown-after-plane'"));
}

TEST_CASE("cli: routes a board, writes the session and a report", "[cli]") {
    TempDir d;
    std::string dsn = d.file("board.dsn", good_dsn());
    std::string out = d.at("board.ses"), rep = d.at("report.json");
    d.file("board.ses", "old content");  // existing output is replaced
    Run r = cli({"--input", dsn, "--output", out, "--report", rep, "-v", "--grid-um", "100", "--edge-clearance-um", "300",
                 "--min-clearance-um", "150", "--clearance-margin-um", "5", "--hole-clearance-um", "200", "--hole-to-hole-um",
                 "200", "--max-iterations", "10", "--stall-iterations", "3", "--via-cost", "8", "--time-limit-s", "60",
                 "--threads", "2", "--no-cleanup", "--partial-negotiation", "--detour-ratio", "0", "--detour-vias", "0"});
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
    CHECK_THAT(report, ContainsSubstring("\"detours\": {\"ratio_limit\": 0, \"via_limit\": 0"));
    CHECK_THAT(report, ContainsSubstring("\"airline_mm\": 4.9"));
    CHECK_THAT(report, ContainsSubstring("\"vias\": 0, \"flagged\": true"));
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

namespace {
// The selection changes the net counters. It does not remove kept copper or open pads from the audit.
void check_skip_selection(const TempDir& d, const std::string& dsn, const std::string& board,
                          const std::string& plain, const std::string& native, const std::string& net, int existing, bool pour, int solid = 0) {
    const auto report = d.at("selection.json");
    const auto audit_file = d.at("selection.audit.json");
    for (const bool by_part : {false, true}) {
        for (const bool inside : {false, true}) {
            const auto selected = by_part ? (inside ? "S1," + net + "1" : "S1") : (inside ? "S," + net : "S");
            CAPTURE(net, existing, pour, by_part, selected);
            const std::vector<std::string> base = {"--input", dsn, "--output", d.at("selection.ses"), "--report", report,
                "--skip-net", net, by_part ? "--only-parts" : "--only-nets", selected};
            auto rejected = base;
            rejected.insert(rejected.end(), {"--plan", native, "--pcb-in", board, "--pcb-out", d.at("native.kicad_pcb")});
            const auto invalid = cli(rejected);
            CHECK(invalid.code == kExitUsage);
            CHECK_THAT(invalid.err, ContainsSubstring("Native stages cannot use a CLI net selection"));

            for (const bool planned : {false, true}) {
                for (const bool audit : {false, true}) {
                    CAPTURE(planned, audit);
                    auto args = base;
                    if (planned) args.insert(args.end(), {"--plan", plain});
                    if (audit) args.insert(args.end(), {"--pcb-in", board, "--pcb-out", d.at("sel.kicad_pcb"), "--audit-json", audit_file});
                    const auto run = cli(args);
                    INFO(run.err);
                    const auto text = read_file(report);
                    const bool checked = text.find("\"refill_checked\": true") != std::string::npos;
                    const int kept = pour && !checked ? solid : existing;
                    CHECK(run.code == ((pour || audit) && kept < 2 ? kExitPartial : kExitOk));
                    CHECK_THAT(text, ContainsSubstring(inside ? "\"nets_skipped\": 1," : "\"nets_skipped\": 0,"));
                    CHECK_THAT(text, ContainsSubstring(inside ? "\"nets_not_selected\": 0," : "\"nets_not_selected\": 1,"));
                    CHECK_THAT(text, ContainsSubstring("\"connections_existing\": " + std::to_string(kept) + ","));
                    CHECK_THAT(text, ContainsSubstring("\"connections_routed\": " + std::to_string(kept + 1) + ","));
                    CHECK_THAT(text, ContainsSubstring("\"connections\": " + std::to_string(pour ? 3 : kept + 1) + ","));
                    CHECK((text.find("1 nets not selected") != std::string::npos) == !inside);
                    CHECK((text.find("1 nets skipped as requested") != std::string::npos) == inside);
                    const auto note = "Skipped net " + net + " has " + std::to_string(2 - kept) + " open connection";
                    CHECK((text.find(note) != std::string::npos) == (!pour && kept < 2));
                    if (!audit) continue;
                    const auto verdict = read_file(audit_file);
                    CHECK_THAT(verdict, ContainsSubstring(kept < 2 ? "\"verdict\": \"incomplete\"" : "\"verdict\": \"complete-clean\""));
                    if (kept < 2) CHECK_THAT(verdict, ContainsSubstring("\"unrouted_connections=" + std::to_string(2 - kept) + "\""));
                    else CHECK_THAT(verdict, !ContainsSubstring("unrouted_connections="));
                }
            }
        }
    }
}
}  // namespace

TEST_CASE("cli: only a complete route replaces both files", "[cli][item491]") {
    TempDir d;
    krtest::BoardSpec spec;
    spec.comps = {{"TP1", "A1", 2000, 3000}, {"TP1", "A2", 18000, 3000}};
    spec.nets = {{"A", {"A1-1", "A2-1"}}};
    const auto board = d.file("test.kicad_pcb", R"pcb((kicad_pcb (version 20260206) (generator "pcbnew")
      (general (thickness 1.6)) (layers (0 "F.Cu" signal) (2 "B.Cu" signal) (25 "Edge.Cuts" user))
      (gr_rect (start 0 -10) (end 20 0) (stroke (width 0.1) (type solid)) (layer "Edge.Cuts"))
      (footprint "T:TP" (layer "F.Cu") (at 2 -3) (property "Reference" "A1" (at 0 0) (layer "F.SilkS"))
        (pad "1" thru_hole circle (at 0 0) (size 1.6 1.6) (drill 0.8) (layers "*.Cu") (net "A")))
      (footprint "T:TP" (layer "F.Cu") (at 18 -3) (property "Reference" "A2" (at 0 0) (layer "F.SilkS"))
        (pad "1" thru_hole circle (at 0 0) (size 1.6 1.6) (drill 0.8) (layers "*.Cu") (net "A")))))pcb");
    const auto dsn = d.file("test.dsn", krtest::make_dsn(spec));
    const auto ses = d.file("out.ses", "old session");
    const auto pcb = d.file("out.kicad_pcb", "old board");
    const auto report = d.at("details.json");
    std::vector<std::string> args{"--input", dsn, "--output", ses, "--pcb-in", board, "--pcb-out", pcb,
                                  "--report", report};
    bool saved = false;
    SECTION("complete files have the default bytes") {
        REQUIRE(cli(args).code == kExitOk);
        const auto expected_ses = read_file(ses);
        const auto expected_pcb = read_file(pcb);
        d.file("out.ses", "old session");
        d.file("out.kicad_pcb", "old board");
        args.push_back("--require-complete");
        const auto run = cli(args);
        INFO(run.err);
        REQUIRE(run.code == kExitOk);
        CHECK(read_file(ses) == expected_ses);
        CHECK(read_file(pcb) == expected_pcb);
        CHECK_THAT(read_file(report), ContainsSubstring("\"complete_route_verified\": true"));
        CHECK_THAT(run.err, ContainsSubstring("Required native group A"));
        saved = true;
    }
    SECTION("the session connects but a native group stays open") {
        auto shifted = read_file(board);
        shifted.replace(shifted.find("(at 18 -3)"), 10, "(at 18 -6)");
        d.file("test.kicad_pcb", shifted);
        args.push_back("--require-complete");
        const auto run = cli(args);
        INFO(run.err);
        CHECK(run.code == kExitPartial);
        CHECK_THAT(run.err, ContainsSubstring("Open native group A"));
    }
    SECTION("same net name and count with a different native pad") {
        auto other = read_file(board);
        other.replace(other.find("\"A2\""), 4, "\"A3\"");
        d.file("test.kicad_pcb", other);
        args.push_back("--require-complete");
        const auto run = cli(args);
        CHECK(run.code == kExitPartial);
        CHECK_THAT(run.err, ContainsSubstring("Missing native pad A2.1"));
    }
    SECTION("a literal suffix must match the native pad number exactly") {
        const std::string number = GENERATE("1@SENSE", "1@", "1@2", "1@1", "1@01");
        CAPTURE(number);
        spec.comps[1].image = "LITERAL";
        spec.extra_library = "(image LITERAL (pin Round[A]Pad_1600_um " + number + " 0 0))\n";
        spec.nets[0].pins[1] = "A2-" + number;
        d.file("test.dsn", krtest::make_dsn(spec));
        args.push_back("--require-complete");
        const auto refused = cli(args);
        INFO(refused.err);
        CHECK(refused.code == kExitPartial);
        CHECK_THAT(refused.err, ContainsSubstring("Missing native pad A2." + number));
        CHECK(read_file(ses) == "old session");
        CHECK(read_file(pcb) == "old board");
        CHECK_THAT(read_file(report), ContainsSubstring("\"complete_route_verified\": false"));

        auto matching = read_file(board);
        matching.replace(matching.rfind("(pad \"1\""), 8, "(pad \"" + number + "\"");
        d.file("test.kicad_pcb", matching);
        const auto accepted = cli(args);
        INFO(accepted.err);
        REQUIRE(accepted.code == kExitOk);
        CHECK(read_file(ses) != "old session");
        CHECK(read_file(pcb) != "old board");
        saved = true;
    }
    SECTION("a new native violation prevents both writes") {
        auto blocked = read_file(board);
        blocked.insert(blocked.size() - 1, R"pcb((segment (start 10 -1) (end 10 -6) (width 0.25) (layer "F.Cu") (net "B"))
            (segment (start 10 -1) (end 10 -6) (width 0.25) (layer "B.Cu") (net "B")))pcb");
        d.file("test.kicad_pcb", blocked);
        args.push_back("--require-complete");
        const auto run = cli(args);
        INFO(run.err);
        CHECK(run.code == kExitDrcFailed);
        CHECK_THAT(run.err, ContainsSubstring("new violation"));
    }
    SECTION("an open group still writes a partial route by default") {
        spec.extra_structure = "(keepout \"\" (circle F.Cu 2400 18000 3000))\n"
                               "(keepout \"\" (circle B.Cu 2400 18000 3000))\n";
        d.file("test.dsn", krtest::make_dsn(spec));
        REQUIRE(cli(args).code == kExitPartial);
        REQUIRE(read_file(ses) != "old session");
        d.file("out.ses", "old session");
        d.file("out.kicad_pcb", "old board");
        args.push_back("--require-complete");
        const auto run = cli(args);
        INFO(run.err);
        CHECK(run.code == kExitPartial);
        CHECK_THAT(read_file(report), ContainsSubstring("SES reload broke connectivity"));
    }
    SECTION("a missing pin gives an unknown result") {
        spec.nets[0].pins.push_back("MISSING-1");
        d.file("test.dsn", krtest::make_dsn(spec));
        args.push_back("--require-complete");
        CHECK(cli(args).code == kExitPartial);
        CHECK_THAT(read_file(report), ContainsSubstring("missing pins"));
    }
    SECTION("a cancellation with all pads connected prevents publication") {
        args.insert(args.end(), {"--require-complete", "--cancel-file", d.file("cancel", "")});
        CHECK(cli(args).code == kExitPartial);
    }
    SECTION("the board write fails after the session write") {
        fs::permissions(pcb, fs::perms::owner_read);
        args.push_back("--require-complete");
        const auto run = cli(args);
        fs::permissions(pcb, fs::perms::owner_write, fs::perm_options::add);
        CHECK(run.code == kExitError);
        CHECK_THAT(run.err, ContainsSubstring("read-only"));
    }
    SECTION("a diagnostic cannot alias an output even on a read error") {
        args.push_back("--require-complete");
        for (const auto& flag : {"--checkpoint", "--report-html", "--audit-json", "--plan-report", "--record-wave"}) {
            auto invalid = args;
            invalid.push_back(flag);
            if (std::string(flag) != "--checkpoint") invalid.push_back(pcb);
            CHECK(cli(invalid).code == kExitUsage);
        }
        args[1] = d.at("missing.dsn");
        args[9] = d.at("./out.ses");
        CHECK(cli(args).code == kExitUsage);
    }
    SECTION("a failed diagnostic prevents both writes") {
        args[9] = d.at("absent/report.json");
        args.push_back("--require-complete");
        CHECK(cli(args).code == kExitError);
    }
    SECTION("a directory cannot serve as a session") {
        fs::create_directory(d.at("directory.ses"));
        args[3] = d.at("directory.ses");
        args.push_back("--require-complete");
        CHECK(cli(args).code == kExitError);
        CHECK(fs::is_directory(args[3]));
    }
    if (!saved) {
        CHECK(read_file(ses) == "old session");
        CHECK(read_file(pcb) == "old board");
    }
    CHECK_FALSE(fs::exists(ses + ".save"));
}

TEST_CASE("complete route matches KiCad duplicate pin IDs without guessing at literal suffixes", "[item491]") {
    struct Example {
        std::vector<std::string> numbers, ids;
        bool ambiguous = false;
    };
    for (const auto& example : std::vector<Example>{
             {{"1", "1"}, {"1", "1@1"}},
             {{"1", "1", "1"}, {"1", "1@1", "1@2"}},
             {{"1", "1", "1@1"}, {"1", "1@1", "1@1"}, true},
             {{"1@1", "1", "1"}, {"1@1", "1", "1@1"}, true},
             {{"1@SENSE", "1@SENSE"}, {"1@SENSE", "1@SENSE@1"}},
             {{"1", "2", "2", "1"}, {"1", "2", "2@1", "1@1"}},
             {{"1", "1@2", "1"}, {"1", "1@2", "1@1"}}}) {
        CAPTURE(example.numbers);
        krtest::BoardSpec spec;
        spec.comps = {{"PINS", "A2", 18000, 3000}};
        spec.nets = {{"A", {}}};
        spec.extra_library = "(image PINS";
        std::string native = R"pcb((kicad_pcb (version 20260206) (generator "pcbnew")
          (layers (0 "F.Cu" signal) (2 "B.Cu" signal))
          (footprint "T:TP" (layer "F.Cu") (at 18 -3) (property "Reference" "A2" (at 0 0) (layer "F.SilkS")))pcb";
        for (std::size_t i = 0; i < example.numbers.size(); ++i) {
            const auto x = std::to_string(-2 * static_cast<int>(i));
            native += "(pad \"" + example.numbers[i] + "\" thru_hole circle (at " + x +
                      " 0) (size 1.6 1.6) (drill 0.8) (layers \"*.Cu\") (net \"A\"))";
            spec.extra_library += " (pin Round[A]Pad_1600_um " + example.ids[i] + " " + x + "000 0)";
            spec.nets[0].pins.push_back("A2-" + example.ids[i]);
        }
        spec.extra_library += ")\n";
        const auto pcb = read_kicad_pcb(native + "))");
        auto board = read_dsn(krtest::make_dsn(spec));
        REQUIRE(board.nets.at(0).pads.size() == example.numbers.size());
        for (int order = 0; order < 2; ++order) {
            const detail::CompleteRoute scope(board, {}, &pcb);
            CHECK(scope.unknown == example.ambiguous);
            if (example.ambiguous) {
                CHECK(std::count(scope.notes.begin(), scope.notes.end(), "Ambiguous native pad A2.1@1.") == 1);
                CHECK(detail::CompleteRoute(board, {}, nullptr).unknown);
            }
            std::reverse(board.nets[0].pads.begin(), board.nets[0].pads.end());
        }
    }
}

TEST_CASE("cli: a skipped net is explicit in the session scope", "[cli][item491]") {
    TempDir d;
    const auto dsn = d.file("test.dsn", good_dsn());
    const auto ses = d.at("route.ses");
    const auto run = cli({"--input", dsn, "--output", ses, "--require-complete", "--skip-net", "A"});
    INFO(run.err);
    CHECK(run.code == kExitOk);
    CHECK_THAT(run.err, ContainsSubstring("Excluded net A (--skip-net)"));
    CHECK_THAT(run.err, ContainsSubstring("Excluded R1.1 (no net)"));
    CHECK(fs::exists(ses));
    const auto plan = d.file("plan.json", R"({"schema_version":1,"stages":[{"stage":"route"},{"stage":"verify"}]})");
    const auto planned = cli({"--input", dsn, "--output", ses, "--require-complete", "--plan", plan});
    INFO(planned.err);
    CHECK(planned.code == kExitOk);
    CHECK_THAT(planned.err, ContainsSubstring("Required DSN group A"));
}

TEST_CASE("complete route keeps skipped nets with a pour when fanout is off", "[item396][item491]") {
    krtest::BoardSpec spec;
    spec.comps = {{"TP1", "G1", 2000, 7000}, {"TP1", "G2", 18000, 7000}};
    spec.nets = {{"G", {"G1-1", "G2-1"}}};
    RouterOptions opt;
    opt.skip_nets = {"G"};
    opt.plane_fanout_um = 0;
    const auto bare = read_dsn(krtest::make_dsn(spec));
    const auto net = bare.net_index("G");
    REQUIRE(net >= 0);
    const detail::CompleteRoute skipped(bare, opt, nullptr);
    CHECK(skipped.session.nets.at(net).pads.empty());

    spec.extra_structure = "    (plane G (polygon B.Cu 0  500 5000 19000 5000 19000 9500 500 9500))\n";
    const auto poured = read_dsn(krtest::make_dsn(spec));
    REQUIRE(poured.net_index("G") == net);
    const detail::CompleteRoute required(poured, opt, nullptr);
    CHECK(required.session.nets.at(net).pads.size() == 2);
}

TEST_CASE("complete route checks the serialized pad groups even when totals match", "[item491]") {
    krtest::BoardSpec spec;
    spec.comps = {{"TP1", "A1", 2000, 3000}, {"TP1", "A2", 18000, 3000},
                  {"TP1", "B1", 2000, 7000}, {"TP1", "B2", 18000, 7000}};
    spec.nets = {{"A", {"A1-1", "A2-1"}}, {"B", {"B1-1", "B2-1"}}};
    const auto board = read_dsn(krtest::make_dsn(spec));
    RouterOptions opt;
    opt.skip_nets = {"B"};
    detail::CompleteRoute scope(board, opt, nullptr);
    RouteResult route;
    route.nets.resize(2);
    route.connections = route.connections_routed = 1;
    route.nets[0].wires.push_back({0, 250, {{2000, 3000}, {18000, 3000}}});
    REQUIRE(krtest::copper_connected(board, route, 0));
    REQUIRE(verify_routes(board, route, opt).empty());
    const auto check = [&](const RouteResult& written) {
        std::ostringstream bytes;
        write_ses(bytes, board, written, "test.ses", "test.dsn");
        return scope.check(route, opt, bytes.str(), nullptr, {});
    };
    REQUIRE(check(route) == kExitOk);
    auto split = route;
    split.nets[0].wires.clear();
    split.nets[1].wires.push_back({0, 250, {{2000, 7000}, {18000, 7000}}});
    REQUIRE_FALSE(krtest::copper_connected(board, split, 0));
    REQUIRE(krtest::copper_connected(board, split, 1));
    CHECK(check(split) == kExitPartial);
    // The two horizontal runs cross the vertical run, but neither puts an
    // endpoint on it. KiCad leaves the pads open.
    auto crossing = route;
    crossing.nets[0].wires = {{0, 250, {{2000, 3000}, {11000, 3000}}},
                              {0, 250, {{10000, 2000}, {10000, 6000}}},
                              {0, 250, {{9000, 5000}, {18000, 5000}, {18000, 3000}}}};
    REQUIRE(krtest::copper_connected(board, crossing, 0));
    std::ostringstream crossed;
    write_ses(crossed, board, crossing, "test.ses", "test.dsn");
    CHECK(scope.check(crossing, opt, crossed.str(), nullptr, {}) == kExitPartial);
    CHECK(scope.check(route, opt, "(broken", nullptr, {}) == kExitPartial);
    route.nets[1].wires.push_back({0, 250, {{10000, 2000}, {10000, 8000}}});
    CHECK(check(route) == kExitDrcFailed);

    auto off = board;
    off.pads[0].pos = {-1000, 3000};
    off.pads[0].copper.clear();
    const auto native = read_kicad_pcb(native_board);
    const detail::CompleteRoute uncertain(off, {}, &native);
    CHECK(uncertain.unknown);
    CHECK(uncertain.session.nets[0].pads.size() == 1);
}

TEST_CASE("interrupted route publication unwinds only its own changes", "[item491]") {
    TempDir d;
    const bool existing = GENERATE(true, false);
    const auto ses = existing ? d.file("out.ses", "original") : d.at("out.ses");
    fs::create_directory(d.at("other"));
    const auto pcb = d.file("other/out.kicad_pcb", "board");
    std::vector<detail::FileUpdate> updates{detail::FileUpdate(ses), detail::FileUpdate(pcb)};
    const std::string session = "candidate session", board = "candidate board";
    updates[0].candidate = &session;
    updates[1].candidate = &board;
    bool interrupted = false;
    const bool external = GENERATE(true, false);
    CHECK_THROWS(detail::publish_files(updates, [&] {
        if (fs::exists(ses) && read_file(ses) == session) {
            interrupted = true;
            if (external) d.file("other/out.kicad_pcb", "external");
            return !external;
        }
        return false;
    }));
    CHECK(interrupted);
    if (existing) CHECK(read_file(ses) == "original");
    else CHECK_FALSE(fs::exists(ses));
    CHECK(read_file(pcb) == (external ? "external" : "board"));
    CHECK_FALSE(fs::exists(ses + ".save"));
    CHECK_FALSE(fs::exists(pcb + ".save"));
}

TEST_CASE("cli: a skipped net has the same counts in a route and in each type of plan", "[cli][item387]") {
    TempDir d;
    krtest::BoardSpec spec;
    spec.comps = {{"TP1", "S1", 2000, 3000}, {"TP1", "S2", 18000, 3000}, {"TP1", "X1", 2000, 7000},
                  {"TP1", "X2", 10000, 7000}, {"TP1", "X3", 18000, 7000}};
    spec.nets = {{"S", {"S1-1", "S2-1"}}, {"X", {"X1-1", "X2-1", "X3-1"}}};
    std::string pcb = "(kicad_pcb (version 20260206) (generator \"pcbnew\") (general (thickness 1.6))\n"
                      "(layers (0 \"F.Cu\" signal) (2 \"B.Cu\" signal) (25 \"Edge.Cuts\" user))\n"
                      "(gr_rect (start 0 -10) (end 20 0) (stroke (width 0.1) (type solid)) (layer \"Edge.Cuts\"))\n";
    for (const auto& c : spec.comps)
        pcb += "(footprint \"T:TP\" (layer \"F.Cu\") (at " + std::to_string(c.x / 1000) + " " + std::to_string(-c.y / 1000) +
               ") (property \"Reference\" \"" + c.ref + "\" (at 0 0) (layer \"F.SilkS\")) (pad \"1\" thru_hole circle (at 0 0) (size 1.6 1.6) " +
               "(drill 0.8) (layers \"*.Cu\") (net \"" + c.ref.substr(0, 1) + "\")))\n";
    const int kept = GENERATE(0, 1, 2);
    CAPTURE(kept);
    if (kept > 0) {
        const auto end = kept == 1 ? "10" : "18";
        spec.wiring = std::string("    (wire (path F.Cu 250 2000 7000 ") + end + "000 7000) (net X))\n";
        pcb += std::string("(segment (start 2 -7) (end ") + end + " -7) (width 0.25) (layer \"F.Cu\") (net \"X\"))\n";
    }
    const auto board = d.file("test.kicad_pcb", pcb + ")\n");
    const auto dsn = d.file("test.dsn", krtest::make_dsn(spec));
    const auto plain = d.file("plain.json", R"({"schema_version":1,"stages":[{"stage":"route"},{"stage":"verify"}]})");
    const auto native = d.file("native.json", R"({"schema_version":1,"stages":[{"stage":"route"},{"stage":"cleanup_hygiene","params":{"teardrops":true}}]})");
    const auto report = d.at("report.json");
    const auto job = [&](std::vector<std::string> args, const std::string& skip) {
        args.insert(args.end(), {"--input", dsn, "--output", d.at("out.ses"), "--report", report});
        if (!skip.empty()) args.insert(args.end(), {"--skip-net", skip});
        return cli(args);
    };
    const std::vector<std::vector<std::string>> modes = {{}, {"--plan", plain}, {"--plan", native, "--pcb-in", board, "--pcb-out", d.at("new.kicad_pcb")}};
    const std::string note = kept == 0 ? "Skipped net X has 2 open connections. The connection counts do not include them."
                                       : "Skipped net X has 1 open connection. The connection counts do not include it.";
    const std::string count = kept == 0 ? "1/1" : kept == 1 ? "2/2" : "3/3";
    const std::string nets = kept == 0 ? "1/1" : "2/2";
    for (const auto& mode : modes) {
        CAPTURE(mode);
        const auto run = job(mode, "X");
        INFO(run.err);
        CHECK(run.code == kExitOk);
        CHECK_THAT(run.out, ContainsSubstring("routed " + count + " connections, " + nets + " nets complete"));
        CHECK_THAT(run.err, !ContainsSubstring("unrouted nets:"));
        const auto text = read_file(report);
        CHECK_THAT(text, ContainsSubstring("\"nets_skipped\": 1") && ContainsSubstring("\"unrouted_nets\": []"));
        if (kept == 2) {
            CHECK_THAT(run.err, !ContainsSubstring("Skipped net"));
            CHECK_THAT(text, !ContainsSubstring("Skipped net"));
        } else {
            CHECK_THAT(run.err, ContainsSubstring("note: " + note));
            CHECK(text.find(note) != std::string::npos);
            CHECK(text.find(note) == text.rfind(note));
        }
        CHECK_THAT(text, ContainsSubstring("\"connections_existing\": " + std::to_string(kept) + ","));
        const auto all = job(mode, "");
        CHECK_THAT(all.out, ContainsSubstring("routed 3/3 connections, 2/2 nets complete"));
        CHECK_THAT(all.err, !ContainsSubstring("Skipped net"));
        CHECK_THAT(read_file(report), ContainsSubstring("\"connections_existing\": " + std::to_string(kept) + ","));

        // The audit counts each open connection of the board, also of the skipped net.
        auto audited = mode;
        if (std::find(mode.begin(), mode.end(), "--pcb-in") == mode.end())
            audited.insert(audited.end(), {"--pcb-in", board, "--pcb-out", d.at("new.kicad_pcb")});
        audited.insert(audited.end(), {"--audit-json", d.at("audit.json")});
        const auto check_audit = [&](const Run& result, int open) {
            INFO(result.err);
            CHECK(result.code == (open > 0 ? kExitPartial : kExitOk));
            const auto audit = read_file(d.at("audit.json"));
            CHECK_THAT(audit, ContainsSubstring(open > 0 ? "\"verdict\": \"incomplete\"" : "\"verdict\": \"complete-clean\""));
            if (open > 0) CHECK_THAT(audit, ContainsSubstring("\"unrouted_connections=" + std::to_string(open) + "\""));
            else CHECK_THAT(audit, !ContainsSubstring("unrouted_connections="));
        };
        const auto checked = job(audited, "X");
        check_audit(checked, 2 - kept);
        CHECK_THAT(checked.out, ContainsSubstring("routed " + count + " connections, " + nets + " nets complete"));
        check_audit(job(audited, ""), 0);
    }
    check_skip_selection(d, dsn, board, plain, native, "X", kept, false);
    if (kept == 2) {
        // A plan keeps copper from each accepted route stage, in either order.
        const std::string s = R"({"id":"signal","stage":"route","params":{"net_patterns":["S"]}})";
        const std::string x = R"({"id":"other","stage":"route","params":{"net_patterns":["X"]}})";
        const std::string all = R"({"id":"all","stage":"route"})";
        const std::string none = R"({"id":"none","stage":"route","params":{"net_patterns":["Z*"]}})";
        const std::string protect = R"({"id":"guard","stage":"route","params":{"protect_nets":["X"]}})";
        const std::string disabled = R"({"id":"off","stage":"route","enabled":false})";
        const auto session = d.at("out.ses");
        REQUIRE(job({}, "X").code == kExitOk);
        const auto baseline = read_file(session);
        const auto check = [&](const std::string& stages, int skipped, int unselected, std::vector<std::string> flags = {}) {
            CAPTURE(stages, skipped, unselected, flags);
            const auto plan = d.file("stages.json", R"({"schema_version":1,"stages":[)" + stages + R"(,{"stage":"verify"}]})");
            flags.insert(flags.end(), {"--plan", plan, "--pcb-in", board, "--pcb-out", d.at("sel.kicad_pcb"),
                                       "--audit-json", d.at("sel.audit.json"), "--skip-net", "X"});
            const auto run = job(flags, "X");  // repeated flag
            INFO(run.err);
            const bool empty = unselected == 2;
            REQUIRE(run.code == (empty ? kExitPartial : kExitOk));
            const auto text = read_file(report);
            CHECK_THAT(text, ContainsSubstring("\"nets_skipped\": " + std::to_string(skipped) + ","));
            CHECK_THAT(text, ContainsSubstring("\"nets_not_selected\": " + std::to_string(unselected) + ","));
            CHECK_THAT(text, ContainsSubstring("\"connections_existing\": 2,"));
            CHECK_THAT(text, ContainsSubstring(empty ? "\"connections_routed\": 2," : "\"connections_routed\": 3,"));
            CHECK((text.find("nets skipped as requested") != std::string::npos) == (skipped > 0));
            CHECK((text.find("nets not selected") != std::string::npos) == (unselected > 0));
            if (unselected) CHECK_THAT(text, ContainsSubstring(std::to_string(unselected) + " nets not selected"));
            const auto audit = read_file(d.at("sel.audit.json"));
            CHECK_THAT(audit, ContainsSubstring(empty ? "\"verdict\": \"incomplete\"" : "\"verdict\": \"complete-clean\""));
            if (empty) CHECK_THAT(audit, ContainsSubstring("unrouted_connections=1"));
            else CHECK(read_file(session) == baseline);
        };
        for (const auto& pair : {s + "," + all, all + "," + s, s + "," + x, x + "," + s, all + "," + protect})
            check(pair, 1, 0);
        for (const auto& pair : {s + "," + none, s + "," + disabled, protect + "," + all}) check(pair, 0, 1);
        check(none, 0, 2);
        check(all, 1, 0, {"--only-nets", "S", "--only-parts", "X2"});
        check(all, 1, 0, {"--only-parts", "X1", "--reroute-nets", "S"});
    }
    const auto parsed = read_dsn(krtest::make_dsn(spec));
    RouterOptions options;
    options.skip_nets = {"X"};
    RouteResult result;
    result.nets.resize(parsed.nets.size());
    const auto skipped = detail::skipped_net_counts(parsed, options, result);
    REQUIRE(skipped.size() == 1);
    CHECK(skipped[0].routed == kept);
    CHECK(skipped[0].open == 2 - kept);
    CHECK(skipped[0].note.empty() == (kept == 2));
    // The counts replace the counts that the net already has.
    for (int pass = 0; pass < 2; ++pass) {
        detail::count_skipped_nets(parsed, options, result);
        CHECK(result.connections == kept);
        CHECK(result.connections_routed == kept);
        CHECK(result.connections_existing == kept);
        CHECK(result.nets_to_route == (kept > 0 ? 1 : 0));
        CHECK(result.nets_complete == (kept > 0 ? 1 : 0));
    }
}

TEST_CASE("cli: a skipped net with a pour has the same counts in a route and in each type of plan", "[cli][item387]") {
    struct Case {
        const char* name;
        const char* image;
        int pour_end_mm;     // The pour on B.Cu goes from the left edge to this position.
        bool track;          // A kept track connects the first two pads.
        int routed, existing;  // of the two connections of net G
    };
    // A through-hole pad at the pour has a connection without a via. An SMD pad gets a via.
    const auto c = GENERATE(Case{"the pour is at all pads", "TP1", 19, false, 2, 2}, Case{"the pour is at two pads", "TP1", 13, false, 1, 1},
                            Case{"the pour is at one pad", "TP1", 5, false, 0, 0}, Case{"a track and a pour", "TP1", 5, true, 1, 1},
                            Case{"vias to the pour", "SMD1", 19, false, 2, 0}, Case{"vias for two pads", "SMD1", 13, false, 1, 0});
    CAPTURE(c.name);
    const bool smd = std::string_view(c.image) == "SMD1";
    TempDir d;
    krtest::BoardSpec spec;
    spec.comps = {{"TP1", "S1", 2000, 3000}, {"TP1", "S2", 18000, 3000}, {c.image, "G1", 2000, 7000}, {c.image, "G2", 10000, 7000}, {c.image, "G3", 18000, 7000}};
    spec.nets = {{"S", {"S1-1", "S2-1"}}, {"G", {"G1-1", "G2-1", "G3-1"}}};
    const auto end = std::to_string(c.pour_end_mm);
    spec.extra_structure = "    (plane G (polygon B.Cu 0  500 5000 " + end + "000 5000 " + end + "000 9500 500 9500))\n";
    std::string pcb = "(kicad_pcb (version 20260206) (generator \"pcbnew\") (general (thickness 1.6))\n"
                      "(layers (0 \"F.Cu\" signal) (2 \"B.Cu\" signal) (25 \"Edge.Cuts\" user))\n"
                      "(gr_rect (start 0 -10) (end 20 0) (stroke (width 0.1) (type solid)) (layer \"Edge.Cuts\"))\n";
    for (const auto& part : spec.comps)
        pcb += "(footprint \"T:P\" (layer \"F.Cu\") (at " + std::to_string(part.x / 1000) + " " + std::to_string(-part.y / 1000) +
               ") (property \"Reference\" \"" + part.ref + "\" (at 0 0) (layer \"F.SilkS\")) (pad \"1\" " +
               (part.image == "SMD1" ? "smd rect (at 0 0) (size 0.8 1) (layers \"F.Cu\")" : "thru_hole circle (at 0 0) (size 1.6 1.6) (drill 0.8) (layers \"*.Cu\")") +
               " (net \"" + part.ref.substr(0, 1) + "\")))\n";
    // The audit uses the fill that KiCad saved. The fill is equal to the outline, because no other net is near it.
    const auto pts = "(pts (xy 0.5 -5) (xy " + end + " -5) (xy " + end + " -9.5) (xy 0.5 -9.5))";
    pcb += "(zone (net \"G\") (layer \"B.Cu\") (hatch edge 0.5) (connect_pads (clearance 0.2)) (min_thickness 0.25)\n"
           "(fill yes (thermal_gap 0.3) (thermal_bridge_width 0.4))\n"
           "(polygon " + pts + ") (filled_polygon (layer \"B.Cu\") " + pts + "))\n";
    if (c.track) {
        spec.wiring = "    (wire (path F.Cu 250 2000 7000 10000 7000) (net G))\n";
        pcb += "(segment (start 2 -7) (end 10 -7) (width 0.25) (layer \"F.Cu\") (net \"G\"))\n";
    }
    const auto board = d.file("test.kicad_pcb", pcb + ")\n");
    const auto dsn = d.file("test.dsn", krtest::make_dsn(spec));
    const auto plain = d.file("plain.json", R"({"schema_version":1,"stages":[{"stage":"route"},{"stage":"verify"}]})");
    const auto native = d.file("native.json", R"({"schema_version":1,"stages":[{"stage":"route"},{"stage":"cleanup_hygiene","params":{"teardrops":true}}]})");
    if (!smd) check_skip_selection(d, dsn, board, plain, native, "G", c.existing, true, c.track ? 1 : 0);
    for (const auto& mode : std::vector<std::vector<std::string>>{{}, {"--plan", plain}, {"--plan", native}}) {
        for (const bool audit : {false, true}) {
            CAPTURE(mode, audit);
            std::vector<std::string> args = {"--input", dsn, "--output", d.at("out.ses"), "--report", d.at("report.json"), "--skip-net", "G", "--skip-net", "G"};
            args.insert(args.end(), mode.begin(), mode.end());
            if (audit || (!mode.empty() && mode[1] == native)) args.insert(args.end(), {"--pcb-in", board, "--pcb-out", d.at("new.kicad_pcb")});
            if (audit) args.insert(args.end(), {"--audit-json", d.at("audit.json")});
            const auto run = cli(args);
            INFO(run.err);
            const auto report = read_file(d.at("report.json"));
            const bool checked = report.find("\"refill_checked\": true") != std::string::npos;
            if (!audit && (mode.empty() || mode[1] == plain)) CHECK_FALSE(checked);
            const int solid = c.track ? 1 : 0;
            const int routed = checked ? c.routed : solid;
            const int open = 2 - routed;
            const std::string count = std::to_string(1 + routed) + "/3";
            CHECK_THAT(report, ContainsSubstring("\"estimated\": " + std::to_string(c.routed - solid)));
            CHECK_THAT(report, ContainsSubstring("\"verified\": " + std::to_string(routed - solid)));
            CHECK(run.code == (open > 0 ? kExitPartial : kExitOk));
            CHECK_THAT(run.out, ContainsSubstring("routed " + count + " connections, " + (open > 0 ? "1/2" : "2/2") + " nets complete"));
            // The open connections count, so no note says that the counts do not include them.
            CHECK_THAT(run.err, !ContainsSubstring("Skipped net"));
            CHECK((run.err.find("unrouted nets: G\n") != std::string::npos) == (open > 0));
            CHECK_THAT(report, ContainsSubstring("\"nets_skipped\": 1,"));
            CHECK_THAT(report, ContainsSubstring("\"connections_existing\": " + std::to_string(checked ? c.existing : solid) + ","));
            CHECK_THAT(report, ContainsSubstring(open > 0 ? "\"unrouted_nets\": [\"G\"]" : "\"unrouted_nets\": []"));
            if (open > 0) CHECK_THAT(report, ContainsSubstring("{\"net\": \"G\", \"missing\": " + std::to_string(open)));
            if (!audit) continue;
            const auto text = read_file(d.at("audit.json"));
            CHECK_THAT(text, ContainsSubstring(open > 0 ? "\"verdict\": \"incomplete\"" : "\"verdict\": \"complete-clean\""));
            if (open > 0) CHECK_THAT(text, ContainsSubstring("\"unrouted_connections=" + std::to_string(open) + "\""));
            else CHECK_THAT(text, !ContainsSubstring("unrouted_connections="));
        }
    }
    // The fanout switch controls vias. It cannot verify a connection through an outline.
    const auto off = cli({"--input", dsn, "--output", d.at("out.ses"), "--skip-net", "G", "--plane-fanout-um", "0"});
    INFO(off.err);
    CHECK(off.code == kExitPartial);
    CHECK_THAT(off.out, ContainsSubstring(c.track ? "routed 2/3 connections" : "routed 1/3 connections"));
    CHECK_THAT(off.out, ContainsSubstring("no verified fill"));
}

TEST_CASE("cli: each job with the board file uses the true shape of a track arc", "[cli][item384]") {
    TempDir d;
    krtest::BoardSpec spec;
    spec.h = 20000;
    // The DSN has the straight line of the arc, as KiCad writes it. The straight path of net S crosses the true arc.
    spec.comps = {{"SMD1", "S1", 10000, 7000}, {"SMD1", "S2", 10000, 13000}, {"SMD1", "K1", 5000, 5000}, {"SMD1", "K2", 15000, 5000}};
    spec.nets = {{"S", {"S1-1", "S2-1"}}, {"K", {"K1-1", "K2-1"}}};
    spec.wiring = "    (wire (path F.Cu 250 5000 5000 15000 5000) (net K))\n";
    const auto dsn = d.file("arc.dsn", krtest::make_dsn(spec));
    const auto board = [&](const std::string& middle) {
        return d.file("arc.kicad_pcb", "(kicad_pcb (version 20260206) (generator \"pcbnew\") (general (thickness 1.6))\n"
                                       "(layers (0 \"F.Cu\" signal) (2 \"B.Cu\" signal) (25 \"Edge.Cuts\" user))\n"
                                       "(gr_rect (start 0 -20) (end 20 0) (stroke (width 0.1) (type solid)) (layer \"Edge.Cuts\"))\n"
                                       "(arc (start 5 -5) (mid " + middle + ") (end 15 -5) (width 0.25) (layer \"F.Cu\") (net \"K\"))\n)\n");
    };
    const auto ses = d.at("arc.ses");
    const auto straight = [&] {  // Net S has one straight track on F.Cu from pad to pad.
        return std::regex_search(read_file(ses), std::regex(R"(\(net S\s+\(wire \(path F\.Cu \d+  \d+ \d+  \d+ \d+\)\)\s+\))"));
    };
    REQUIRE(cli({"--input", dsn, "--output", ses, "--threads", "1"}).code == kExitOk);
    CHECK(straight());
    const auto run = cli({"--input", dsn, "--output", ses, "--threads", "1", "--pcb-in", board("10 -10")});
    INFO(run.err);
    CHECK(run.code == kExitOk);
    CHECK_FALSE(straight());
    const auto damaged = cli({"--input", dsn, "--output", ses, "--threads", "1", "--pcb-in", board("20 -5.000001")});
    CHECK(damaged.code == kExitOk);
    CHECK_THAT(damaged.err, ContainsSubstring("note: The arc of net K on F.Cu exceeds the board limit"));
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
    CHECK_THAT(read_file(rep), ContainsSubstring("\"verifier_violations\": [],"));
    CHECK_THAT(cli({"--help"}).out, ContainsSubstring("not wholly inside the board outline is off the board"));
}

TEST_CASE("cli: a marked draft appears only in its JSON preview", "[cli][conflict_preview]") {
    TempDir d;
    krtest::BoardSpec spec;
    spec.comps = {{"TP1", "A1", 2000, 3000}, {"TP1", "A2", 18000, 3000}};
    spec.nets = {{"A", {"A1-1", "A2-1"}}};
    spec.extra_structure = "(keepout stop (circle F.Cu 2400 18000 3000))\n"
                           "(keepout stop (circle B.Cu 2400 18000 3000))\n";
    const auto dsn = d.file("test.dsn", krtest::make_dsn(spec));
    const auto board = d.file("test.kicad_pcb", R"pcb((kicad_pcb (version 20260206) (generator "pcbnew")
      (layers (0 "F.Cu" signal) (2 "B.Cu" signal) (25 "Edge.Cuts" user))
      (gr_rect (start 0 -10) (end 20 0) (stroke (width 0.1) (type solid)) (layer "Edge.Cuts"))
      (footprint "T:TP" (layer "F.Cu") (at 2 -3) (property "Reference" "A1" (at 0 0) (layer "F.SilkS"))
        (pad "1" thru_hole circle (at 0 0) (size 1.6 1.6) (drill 0.8) (layers "*.Cu") (net "A")))
      (footprint "T:TP" (layer "F.Cu") (at 18 -3) (property "Reference" "A2" (at 0 0) (layer "F.SilkS"))
        (pad "1" thru_hole circle (at 0 0) (size 1.6 1.6) (drill 0.8) (layers "*.Cu") (net "A")))))pcb");
    const auto original = read_file(board);
    const auto ses = d.at("out.ses"), pcb = d.at("out.kicad_pcb"), report = d.at("out.json");
    std::vector<std::string> args{"--input", dsn, "--output", ses, "--pcb-in", board, "--pcb-out", pcb,
                                  "--report", report, "--threads", "1"};
    REQUIRE(cli(args).code == kExitPartial);
    const auto session = read_file(ses), native = read_file(pcb);
    const auto saved_session = read_ses(session);
    const auto saved_board = read_kicad_pcb(native);
    CHECK(saved_session.wires.empty());
    CHECK(saved_session.vias.empty());
    CHECK(saved_board.segments.empty());
    CHECK(saved_board.vias.empty());
    CHECK(read_file(report).find("conflict_preview") == std::string::npos);
    args.insert(args.end(), {"--preview-conflicts", "A"});
    std::string expected;
    for (const auto* threads : {"1", "4", "8", "1"}) {
        args[11] = threads;
        const auto run = cli(args);
        INFO(run.err);
        REQUIRE(run.code == kExitPartial);
        CHECK(read_file(board) == original);
        CHECK(read_file(ses) == session);
        CHECK(read_file(pcb) == native);
        const auto text = read_file(report);
        detail::JsonValue doc;
        std::string error;
        REQUIRE(detail::StrictJsonParser(text).parse(doc, error));
        const auto& draft = doc.obj_val.at("conflict_preview").obj_val;
        REQUIRE(draft.at("apply_allowed").kind == detail::JsonValue::Kind::Bool);
        CHECK_FALSE(draft.at("apply_allowed").bool_val);
        CHECK(draft.at("source").str_val == "A1-1");
        CHECK(draft.at("target").str_val == "A2-1");
        REQUIRE(draft.at("path").arr_val.size() == 2);
        CHECK(draft.at("path").arr_val.front().obj_val.at("x_um").num_val == 2000);
        CHECK(draft.at("path").arr_val.back().obj_val.at("x_um").num_val == 18000);
        CHECK(draft.at("conflict_count").int_val == 1);
        // Run the exact checker on the serialized coordinates, independently of the search.
        const auto model = read_dsn(read_file(dsn));
        RouteResult trial;
        trial.nets.resize(model.nets.size());
        RoutedWire wire{0, spec.width, {}};
        for (const auto& vertex : draft.at("path").arr_val) {
            REQUIRE(vertex.obj_val.at("layer").str_val == "F.Cu");
            wire.pts.push_back({vertex.obj_val.at("x_um").num_val, vertex.obj_val.at("y_um").num_val});
        }
        trial.nets.at(model.net_index("A")).wires.push_back(wire);
        const auto findings = verify_routes(model, trial, {});
        CHECK(findings.size() == draft.at("markers").arr_val.size());
        REQUIRE(draft.at("markers").arr_val.size() == 1);
        const auto& mark = draft.at("markers").arr_val.front().obj_val;
        CHECK(mark.at("kind").str_val == "keepout");
        CHECK(mark.at("object").str_val == "stop");
        CHECK(mark.at("id").str_val == "keepout/0");
        CHECK(mark.at("x_um").num_val == 18000);
        CHECK(mark.at("y_um").num_val == 3000);
        CHECK(mark.at("layer").str_val == "F.Cu");
        const auto pos = text.find("\"conflict_preview\"");
        const auto payload = text.substr(pos, text.find('\n', pos) - pos);
        if (expected.empty()) expected = payload;
        CHECK(payload == expected);
    }
    args.back() = "unknown";
    REQUIRE(cli(args).code == kExitPartial);
    CHECK_THAT(read_file(report), ContainsSubstring("Unknown net"));
    args.back() = "A";
    spec.extra_structure += "(keepout \"kr_graphic|mask|board|F.Cu|claim\" (circle F.Cu 300 6000 8000))\n";
    d.file("test.dsn", krtest::make_dsn(spec));
    REQUIRE(cli({"--input", dsn, "--output", ses, "--report", report, "--preview-conflicts", "A"}).code == kExitPartial);
    CHECK_THAT(read_file(report), ContainsSubstring("Conflict preview requires independent"));
    d.file("test.dsn", good_dsn());
    const auto fresh_ses = d.at("never_written.ses");
    const auto fresh_pcb = d.at("never_written.kicad_pcb");
    REQUIRE(cli({"--input", dsn, "--output", fresh_ses, "--pcb-in", board, "--pcb-out", fresh_pcb,
                 "--report", report, "--preview-conflicts", "A"}).code == kExitOk);
    CHECK_THAT(read_file(report), ContainsSubstring("No open connection"));
    CHECK_FALSE(fs::exists(fresh_ses));
    CHECK_FALSE(fs::exists(fresh_pcb));
    // Even with an existing session file or --require-complete, --preview-conflicts never writes copper.
    const auto kept_ses = d.file("kept.ses", "untouched");
    REQUIRE(cli({"--input", dsn, "--output", kept_ses, "--require-complete", "--report", report,
                 "--preview-conflicts", "A"}).code == kExitOk);
    CHECK(read_file(kept_ses) == "untouched");
    // --preview-conflicts also runs without --output when --report FILE.json is supplied.
    REQUIRE(cli({"--input", dsn, "--report", report, "--preview-conflicts", "A"}).code == kExitOk);
    CHECK_THAT(read_file(report), ContainsSubstring("No open connection"));
    for (const auto* name : {"oops.ses", "oops.kicad_pcb", "oops.SES"}) {
        args[9] = d.file(name, "untouched");
        CHECK(cli(args).code == kExitUsage);
        CHECK(read_file(args[9]) == "untouched");
    }
    CHECK(cli({"--preview-conflicts"}).code == kExitUsage);
    CHECK(cli({"--input", dsn, "--output", ses, "--preview-conflicts", "A"}).code == kExitUsage);
}

TEST_CASE("cli: partial results exit with code 2 and list unrouted nets", "[cli]") {
    TempDir d;
    krtest::BoardSpec s;
    s.comps = {{"TP1", "A", 3000, 5000}, {"TP1", "B", 17000, 5000}, {"TP1", "C", 10000, 5000},
               {"TP1", "D", 10000, 8000}};
    s.nets = {{"N\\x", {"A-1", "B-1"}}, {"M", {"C-1", "D-1"}}};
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
    CHECK_THAT(read_file(rep), !ContainsSubstring("\"diagnose_opens\""));
    const auto original = read_file(d.at("y.ses"));
    for (bool json : {true, false}) {
        std::vector<std::string> args{"--input", dsn, "--output", d.at("y.ses"), "--edge-clearance-um", "300",
                                      "--max-iterations", "4", "--diagnose-opens"};
        if (json) args.insert(args.end(), {"--report", rep});
        const Run trial = cli(args);
        CHECK(trial.code == kExitPartial);
        CHECK(read_file(d.at("y.ses")) == original);
        const auto diagnostic = json ? read_file(rep) : trial.err;
        CHECK_THAT(diagnostic, ContainsSubstring(json ? "\"diagnose_opens\": [" : "diagnose_opens: ["));
        CHECK_THAT(diagnostic, ContainsSubstring("\"kind\":\"bare_fixed\""));
        if (json) CHECK_THAT(trial.err, !ContainsSubstring("diagnose_opens:"));
    }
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
    CHECK(std::regex_search(report, std::regex(R"("clearance_min_ratio": [0-9])")));
    CHECK(std::regex_search(report, std::regex(R"("tight_segment_share": [0-9])")));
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
    CHECK(RouterOptions{}.escape_planner);
    CHECK(cli({"--input", dsn, "--output", out}).code == 0);
    const std::string ses_def = read_file(out);
    CHECK(cli({"--input", dsn, "--output", out, "--escape-planner"}).code == 0);
    CHECK(read_file(out) == ses_def);
    CHECK(cli({"--input", dsn, "--output", out, "--no-escape-planner", "--escape-planner"}).code == 0);
    CHECK(read_file(out) == ses_def);
    CHECK(cli({"--input", dsn, "--output", out, "--escape-planner", "--no-escape-planner"}).code == 0);
    CHECK_THAT(cli({"--help"}).out, ContainsSubstring("--escape-planner"));
    CHECK_THAT(cli({"--help"}).out, ContainsSubstring("default on; --no-escape-planner turns it off"));

    // Step C9: default CLI enables escape_planner, --no-escape-planner disables it, and
    // --no-escape-planner followed by --escape-planner re-enables it (verified via --save-plan).
    const std::string plan_def = d.at("ep_def.json");
    const std::string plan_off = d.at("ep_off.json");
    const std::string plan_ovr = d.at("ep_ovr.json");
    CHECK(cli({"--save-plan", plan_def}).code == kExitOk);
    CHECK_THAT(read_file(plan_def), ContainsSubstring("\"escape_planner\": true"));
    CHECK(cli({"--save-plan", plan_off, "--no-escape-planner"}).code == kExitOk);
    CHECK_THAT(read_file(plan_off), ContainsSubstring("\"escape_planner\": false"));
    CHECK(cli({"--save-plan", plan_ovr, "--no-escape-planner", "--escape-planner"}).code == kExitOk);
    CHECK_THAT(read_file(plan_ovr), ContainsSubstring("\"escape_planner\": true"));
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
    REQUIRE(cli({"--input", input, "--output", d.at("out.ses"), "--report", d.at("out.json"), "--no-wide-batch",
                 "--profile-residual"})
                .code == kExitOk);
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
    Run r0 = cli({"--input", dsn, "--output", d.at("plain.ses"), "--report", plain, "--edge-clearance-um", "300",
                  "--no-wide-batch"});
    REQUIRE(r0.code == kExitOk);
    const std::string report0 = read_file(plain);
    for (const char* key : {"\"memory\": {\"peak_working_set_bytes\": ", "\"grid_bytes\": ", "\"heuristic_bytes\": ",
                            "\"scratch_bytes\": ", "\"overlay_bytes\": ", "\"connection_attempts\": null",
                            "\"connection_attempts\": {}"})
        CHECK_THAT(report0, ContainsSubstring(key));
    CHECK_THAT(report0, !ContainsSubstring("\"peak_working_set_bytes\": 0,"));
    {
        // A failed memory query gives null. It does not give 0, and it does not change the route.
        const kr::detail::ScopedPeakQueryFailure fail;
        const std::string blind = d.at("blind.json"), session = d.at("plain.ses"), before = read_file(session);
        REQUIRE(cli({"--input", dsn, "--output", session, "--report", blind, "--edge-clearance-um", "300",
                     "--no-wide-batch"}).code == kExitOk);
        CHECK(read_file(session) == before);
        const std::string text = read_file(blind);
        CHECK_THAT(text, ContainsSubstring("\"peak_working_set_bytes\": null, \"grid_bytes\": "));
        for (char digit = '0'; digit <= '9'; ++digit)
            CHECK_THAT(text, !ContainsSubstring(std::string("\"peak_working_set_bytes\": ") + digit));
    }
    // Plan item 27: tasks, steals and each worker's busy time, per phase, always.
    for (const char* key : {"\"pool_tasks\": 1", "\"pool_stolen\": 0", "\"worker_busy_seconds\": [", "\"pool_tasks\": 0"})
        CHECK_THAT(report0, ContainsSubstring(key));
    CHECK_THAT(report0, ContainsSubstring("\"worker_busy_seconds\": []"));  // a phase that routed no batch
    CHECK_THAT(report0, !ContainsSubstring("\"nets\": ["));
    CHECK_THAT(report0, !ContainsSubstring("net_columns"));
    CHECK_THAT(report0, !ContainsSubstring("wave_columns"));
    CHECK_THAT(report0, !ContainsSubstring("\"waves\": ["));
    CHECK_THAT(report0, !ContainsSubstring("\"budget\":"));
    const auto budget = d.at("budget.json");
    CHECK(cli({"--input", dsn, "--output", d.at("budget.ses"), "--report", budget, "--edge-clearance-um", "300",
               "--no-wide-batch", "--profile-budget"}).code == kExitOk);
    CHECK_THAT(read_file(budget), ContainsSubstring("\"budget\": {\"limit\": 65000000, \"used_before\": 0, \"used_after\": 0, \"units\": []}"));
    Run r = cli({"--input", dsn, "--output", d.at("nets.ses"), "--report", nets, "--edge-clearance-um", "300",
                 "--no-wide-batch", "--profile-nets"});
    REQUIRE(r.code == kExitOk);
    const std::string report = read_file(nets);
    CHECK_THAT(report, ContainsSubstring("\"net_columns\": [\"order\", \"net\", \"batch\", \"x0\", \"y0\", \"x1\", \"y1\", "
                                         "\"expansions\", \"solo_expansions\", \"solo\", \"inside\", \"complete\", \"read\", \"route_old\", "
                                         "\"route_new\"]"));
    CHECK_THAT(report, ContainsSubstring("\"nets\": [[0, "));
    CHECK_THAT(report, ContainsSubstring("\"wave_columns\": [\"net\", \"searches\", \"expansions\", "
                                         "\"solo_searches\", \"solo_expansions\"]"));
    CHECK_THAT(report, ContainsSubstring("\"waves\": [[[0, "));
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
                        "--no-wide-batch", "--first-pass-at-once"});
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
#ifndef KR_NATIVE_GPU
    CHECK_THAT(report0, ContainsSubstring("\"gpu\": {\"schema_version\": 1, \"status\": \"not_built\", \"reason\": null, "
                                          "\"engine\": \"cpu\", \"device\": null, \"workloads\": []}"));
#endif
    Run lp = cli({"--input", dsn, "--output", d.at("large.ses"), "--report", d.at("lp.json"), "--edge-clearance-um", "300",
                  "--no-wide-batch", "--large-pages"});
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
        Run sp = cli({"--input", dsn, "--output", d.at("large.ses"), "--edge-clearance-um", "300", "--no-wide-batch", "--speculate", "3"});
        CHECK(sp.code == kExitOk);
        std::string same = read_file(d.at("large.ses"));
        for (std::string::size_type at; (at = same.find("large")) != std::string::npos;) same.replace(at, 5, "plain");
        CHECK(same == a);
    }
    // 0 asks for the automatic width (the thread count, within the memory set aside); it is
    // accepted and changes no route. The run-ahead is off unless asked for.
    {
        Run automatic = cli({"--input", dsn, "--output", d.at("auto.ses"), "--edge-clearance-um", "300", "--no-wide-batch", "--speculate", "0"});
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
    Run r = cli({"--input", dsn, "--output", d.at("w.ses"), "--edge-clearance-um", "300", "--no-wide-batch",
                 "--profile-searches", "3", "--profile-budget", "--report", d.at("w.json")});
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

TEST_CASE("cli: direct PCB output applies only actual incremental removals", "[cli][incremental]") {
    TempDir d;
    krtest::BoardSpec s;
    s.comps = {{"TP1", "T1", 3000, 3000}, {"TP1", "T2", 9000, 3000}};
    s.nets = {{"SIG", {"T1-1", "T2-1"}}};
    s.wiring = R"(    (wire (path F.Cu 250 3000 3000 9000 3000 9000 1500) (net SIG))
    (via "Via[0-1]_600:300_um" 9000 1500 (net SIG))
)";
    const std::string main = R"((segment (start 9 -3) (end 3.0001 -3) (width 0.25) (layer "F.Cu") (net "SIG") (uuid "main")))";
    const std::string stub = R"((segment (start 9 -3) (end 9 -1.5) (width 0.25) (layer "F.Cu") (net "SIG") (uuid "stub")))";
    const std::string via = R"((via (at 9 -1.5) (size 0.6) (drill 0.3) (layers "F.Cu" "B.Cu") (net "SIG") (uuid "old-via")))";
    // Native-only copper, including a via at the same position on another net.
    const std::string other = R"((segment (start 3 -7) (end 9 -7) (width 0.2) (layer "B.Cu") (net "KEEP"))
 (via (at 9 -1.5) (size 0.6) (drill 0.3) (layers "F.Cu" "B.Cu") (net "KEEP") (uuid "keep-via")))";
    std::string pcb = R"((kicad_pcb (version 20260206) (generator "pcbnew")
 (layers (0 "F.Cu" signal) (2 "B.Cu" signal) (25 "Edge.Cuts" user))
 (gr_rect (start 0 -10) (end 20 0) (stroke (width 0.1) (type solid)) (layer "Edge.Cuts"))
 )" + main + "\n " + stub + "\n " + via + "\n " + other + "\n)\n";
    std::string action = "--reroute-nets";
    int expected = kExitOk;
    SECTION("reroute") {}
    SECTION("partial output cannot hide the open behind the old track") {
        s.extra_structure = "    (keepout block (rect F.Cu 2000 2000 4000 4000))\n"
                            "    (keepout block (rect B.Cu 2000 2000 4000 4000))\n";
        expected = kExitPartial;
    }
    SECTION("prune one part of a polyline") { action = "--drop-dangling"; }
    SECTION("refuse an inconsistent sidecar") {
        pcb.replace(pcb.find("3.0001"), 6, "3.1");
        expected = kExitError;
    }
    SECTION("refuse a locked segment") {
        pcb.insert(pcb.find("(start 9 -3)"), "(locked yes) ");
        expected = kExitError;
    }
    SECTION("refuse a different drill") {
        pcb.replace(pcb.find("(drill 0.3)"), 11, "(drill 0.2)");
        expected = kExitError;
    }
    SECTION("refuse a locked via") {
        pcb.insert(pcb.find("(at 9 -1.5)"), "(locked yes) ");
        expected = kExitError;
    }
    const auto output = d.file("out.kicad_pcb", "unchanged");
    std::vector<std::string> args{"--input", d.file("in.dsn", krtest::make_dsn(s)), "--output", d.at("out.ses"),
                                  "--pcb-in", d.file("in.kicad_pcb", pcb), "--pcb-out", output, action};
    if (action == "--reroute-nets") args.push_back("SIG");
    const Run r = cli(args);
    INFO(r.err);
    REQUIRE(r.code == expected);
    const auto out = read_file(output);
    if (expected == kExitError) {
        CHECK(out == "unchanged");
        CHECK_THAT(r.err, ContainsSubstring("on SIG"));
        return;
    }
    CHECK_THAT(out, ContainsSubstring(other));
    CHECK(out.find("old-via") == std::string::npos);
    CHECK(out.find("stub") == std::string::npos);
    CHECK((out.find(main) != std::string::npos) == (action == "--drop-dangling"));
    const auto written = read_kicad_pcb(out);
    CHECK(written.vias.size() == 1);
    CHECK((written.segments.size() > 1) == (expected == kExitOk));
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
    CHECK_THAT(read_file(rep), ContainsSubstring("\"actual_um\": 0, \"other_x_mm\": 9, \"other_y_mm\": 5, \"layer\": \"F.Cu\""));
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

    // Step S8: --wide-batch is the default, --no-wide-batch disables it, and --no-wide-batch
    // followed by --wide-batch re-enables it byte-identically.
    Run r_def = cli({"--input", dsn, "--output", out, "--report", rep, "--threads", "2", "--edge-clearance-um", "300"});
    CHECK(r_def.code == kExitOk);
    CHECK(read_file(out) == ses1);
    Run r_ovr = cli({"--input", dsn, "--output", out, "--report", rep, "--no-wide-batch", "--wide-batch",
                     "--threads", "2", "--edge-clearance-um", "300"});
    CHECK(r_ovr.code == kExitOk);
    CHECK(read_file(out) == ses1);
    Run r_seq = cli({"--input", dsn, "--output", out, "--report", rep, "--no-wide-batch",
                     "--threads", "1", "--edge-clearance-um", "300"});
    CHECK(r_seq.code == kExitOk);
    const std::string ses_seq = read_file(out);
    Run r_seq4 = cli({"--input", dsn, "--output", out, "--report", rep, "--no-wide-batch",
                      "--threads", "4", "--edge-clearance-um", "300"});
    CHECK(r_seq4.code == kExitOk);
    CHECK(read_file(out) == ses_seq);

    // Default max_iterations is 20 under wide-batch and 40 under --no-wide-batch (verified via
    // --save-plan serialization of the route stage).
    const std::string plan_def = d.at("plan_def.json");
    const std::string plan_seq = d.at("plan_seq.json");
    const std::string plan_ovr = d.at("plan_ovr.json");
    CHECK(cli({"--save-plan", plan_def}).code == kExitOk);
    CHECK_THAT(read_file(plan_def), ContainsSubstring("\"wide_batch\": true"));
    CHECK_THAT(read_file(plan_def), ContainsSubstring("\"max_iterations\": 20"));
    CHECK(cli({"--save-plan", plan_seq, "--no-wide-batch"}).code == kExitOk);
    CHECK_THAT(read_file(plan_seq), ContainsSubstring("\"wide_batch\": false"));
    CHECK_THAT(read_file(plan_seq), ContainsSubstring("\"max_iterations\": 40"));
    CHECK(cli({"--save-plan", plan_ovr, "--no-wide-batch", "--wide-batch"}).code == kExitOk);
    CHECK_THAT(read_file(plan_ovr), ContainsSubstring("\"wide_batch\": true"));
    CHECK_THAT(read_file(plan_ovr), ContainsSubstring("\"max_iterations\": 20"));
}

TEST_CASE("cli: negotiation table reports are opt-in", "[cli][table_bounds]") {
    TempDir d;
    krtest::BoardSpec s;
    s.comps = {{"TP1", "A", 3000, 3000}, {"TP1", "B", 17000, 7000}};
    s.nets = {{"N", {"A-1", "B-1"}}};
    const auto dsn = d.file("bounds.dsn", krtest::make_dsn(s));
    const auto out = d.at("bounds.ses"), rep = d.at("bounds.json");
    REQUIRE(cli({"--input", dsn, "--output", out, "--report", rep}).code == kExitOk);
    CHECK_THAT(read_file(rep), !ContainsSubstring("table_bounds"));
    REQUIRE(cli({"--input", dsn, "--output", out, "--report", rep, "--wave-occupancy-bound",
                 "--static-distance-bound"}).code == kExitOk);
    CHECK_THAT(read_file(rep), ContainsSubstring("seconds_excluding_wave_build"));
    CHECK_THAT(read_file(rep), ContainsSubstring("distance_worker_seconds"));
    CHECK(cli({"--input", dsn, "--output", out, "--static-distance-bound", "--search-contract", "index"}).code == kExitUsage);
}

TEST_CASE("cli: --search-contract takes a rule and reports the cells it expanded", "[cli][search_contract]") {
    TempDir d;
    krtest::BoardSpec s;
    s.comps = {{"TP1", "A", 3000, 3000}, {"TP1", "B", 17000, 7000}};
    s.nets = {{"N", {"A-1", "B-1"}}};
    const std::string dsn = d.file("sc.dsn", krtest::make_dsn(s));
    const std::string out = d.at("sc.ses");
    const std::string rep = d.at("sc.json");
    for (const std::string rule : {"off", "index", "straight"}) {
        CAPTURE(rule);
        const Run r = cli({"--input", dsn, "--output", out, "--report", rep, "--search-contract", rule});
        INFO(r.err);
        CHECK(r.code == kExitOk);
        CHECK((read_file(rep).find("\"contract_nodes\"") != std::string::npos) == (rule != "off"));
    }
    CHECK(cli({"--input", dsn, "--output", out, "--learned-potential"}).code == kExitUsage);
    const auto baseline = read_file(out);
    REQUIRE(cli({"--input", dsn, "--output", out, "--report", rep, "--search-contract", "straight",
                 "--learned-potential"}).code == kExitOk);
    CHECK(read_file(out) == baseline);
    CHECK_THAT(read_file(rep), ContainsSubstring("\"learned_potential\"") && ContainsSubstring("\"fallback_negative\": 0"));
    const Run bad = cli({"--input", dsn, "--output", out, "--search-contract", "fast"});
    CHECK(bad.code != kExitOk);
    CHECK_THAT(bad.err, ContainsSubstring("--search-contract"));
    CHECK(cli({"--input", dsn, "--output", out, "--search-contract"}).code != kExitOk);
    // The usage text must warn about the cost of the option, with the result of the 29 boards.
    const std::string help = cli({"--help"}).out;
    const std::size_t at = help.find("  --search-contract RULE ");
    REQUIRE(at != std::string::npos);
    const std::string entry = help.substr(at, help.find("\n  --", at) - at);
    CHECK_THAT(entry, ContainsSubstring("for tests only") && ContainsSubstring("some boards lose connections"));
    CHECK_THAT(entry, ContainsSubstring("6750 (index)") && ContainsSubstring("6788 (straight)") &&
                          ContainsSubstring("7523") && ContainsSubstring("6745"));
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
        base.push_back(wb ? "--wide-batch" : "--no-wide-batch");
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

namespace {

std::string make_cli_place_pcb(bool with_outline = true, bool unplaceable_huge = false) {
    std::string s =
        "(kicad_pcb\n"
        "  (version 20241229)\n"
        "  (generator \"pcbnew\")\n"
        "  (generator_version \"10.0\")\n"
        "  (general (thickness 1.6) (legacy_teardrops no))\n"
        "  (paper \"A4\")\n"
        "  (layers\n"
        "    (0 \"F.Cu\" signal)\n"
        "    (31 \"B.Cu\" signal)\n"
        "    (36 \"B.SilkS\" user \"B.Silkscreen\")\n"
        "    (37 \"F.SilkS\" user \"F.Silkscreen\")\n"
        "    (38 \"B.Mask\" user)\n"
        "    (39 \"F.Mask\" user)\n"
        "    (40 \"Dwgs.User\" user \"User.Drawings\")\n"
        "    (44 \"Edge.Cuts\" user)\n"
        "    (46 \"B.CrtYd\" user \"B.Courtyard\")\n"
        "    (47 \"F.CrtYd\" user \"F.Courtyard\")\n"
        "    (48 \"B.Fab\" user)\n"
        "    (49 \"F.Fab\" user)\n"
        "  )\n"
        "  (setup\n"
        "    (stackup\n"
        "      (layer \"F.Cu\" (type \"copper\") (thickness 0.035))\n"
        "      (layer \"dielectric 1\" (type \"core\") (thickness 1.51) (material \"FR4\") (epsilon_r 4.5))\n"
        "      (layer \"B.Cu\" (type \"copper\") (thickness 0.035))\n"
        "    )\n"
        "    (pad_to_mask_clearance 0)\n"
        "  )\n"
        "  (net 0 \"\")\n"
        "  (net 1 \"N1\")\n"
        "  (net 2 \"GND\")\n";
    if (with_outline) {
        s +=
            "  (gr_rect (start 0 0) (end 40 30)\n"
            "    (stroke (width 0.1) (type solid)) (fill none) (layer \"Edge.Cuts\")\n"
            "    (uuid \"10000000-0000-4000-8000-000000000001\"))\n";
    }
    // Locked on-board anchor R1 at (10, 15).
    s +=
        "  (footprint \"Resistor_SMD:R_1206_3216Metric\"\n"
        "    (locked yes)\n"
        "    (layer \"F.Cu\")\n"
        "    (uuid \"10000000-0000-4000-8000-000000000010\")\n"
        "    (at 10 15 0)\n"
        "    (property \"Reference\" \"R1\" (at 0 -2 0) (layer \"F.Fab\") (uuid \"10000000-0000-4000-8000-000000000011\") (effects (font (size 1 1) (thickness 0.15))))\n"
        "    (property \"Value\" \"1k\" (at 0 2 0) (layer \"F.Fab\") (uuid \"10000000-0000-4000-8000-000000000012\") (effects (font (size 1 1) (thickness 0.15))))\n"
        "    (fp_rect (start -2.6 -1.4) (end 2.6 1.4) (stroke (width 0.05) (type solid)) (fill none) (layer \"F.CrtYd\") (uuid \"10000000-0000-4000-8000-000000000013\"))\n"
        "    (pad \"1\" smd rect (at -1.6 0 0) (size 1.2 1.6) (layers \"F.Cu\" \"F.Paste\" \"F.Mask\") (net 1 \"N1\") (uuid \"10000000-0000-4000-8000-000000000014\"))\n"
        "    (pad \"2\" smd rect (at 1.6 0 0) (size 1.2 1.6) (layers \"F.Cu\" \"F.Paste\" \"F.Mask\") (net 2 \"GND\") (uuid \"10000000-0000-4000-8000-000000000015\"))\n"
        "  )\n";
    // Off-board part R2 at (60, 15): either normal 1206 or impossibly huge (60x50 mm) for Uncorrectable test.
    const char* crtyd = unplaceable_huge ? "(start -30 -25) (end 30 25)" : "(start -2.6 -1.4) (end 2.6 1.4)";
    s +=
        "  (footprint \"Resistor_SMD:R_1206_3216Metric\"\n"
        "    (layer \"F.Cu\")\n"
        "    (uuid \"10000000-0000-4000-8000-000000000020\")\n"
        "    (at 60 15 0)\n"
        "    (property \"Reference\" \"R2\" (at 0 -2 0) (layer \"F.Fab\") (uuid \"10000000-0000-4000-8000-000000000021\") (effects (font (size 1 1) (thickness 0.15))))\n"
        "    (property \"Value\" \"1k\" (at 0 2 0) (layer \"F.Fab\") (uuid \"10000000-0000-4000-8000-000000000022\") (effects (font (size 1 1) (thickness 0.15))))\n"
        "    (fp_rect " +
        std::string(crtyd) +
        " (stroke (width 0.05) (type solid)) (fill none) (layer \"F.CrtYd\") (uuid \"10000000-0000-4000-8000-000000000023\"))\n"
        "    (pad \"1\" smd rect (at -1.6 0 0) (size 1.2 1.6) (layers \"F.Cu\" \"F.Paste\" \"F.Mask\") (net 1 \"N1\") (uuid \"10000000-0000-4000-8000-000000000024\"))\n"
        "    (pad \"2\" smd rect (at 1.6 0 0) (size 1.2 1.6) (layers \"F.Cu\" \"F.Paste\" \"F.Mask\") (net 2 \"GND\") (uuid \"10000000-0000-4000-8000-000000000025\"))\n"
        "  )\n"
        ")\n";
    return s;
}

std::string make_cli_bus_guide_pcb() {
    // 4-net bus D0..D3 from x=3mm to x=17mm at y=-2.5..-7.0 (KiCad Y-down matches DSN Y-up via flip_y).
    std::string s =
        "(kicad_pcb\n"
        "  (version 20241229)\n"
        "  (generator \"pcbnew\")\n"
        "  (layers\n"
        "    (0 \"F.Cu\" signal)\n"
        "    (31 \"B.Cu\" signal)\n"
        "    (40 \"Dwgs.User\" user \"User.Drawings\")\n"
        "    (44 \"Edge.Cuts\" user)\n"
        "  )\n"
        "  (net 0 \"\")\n"
        "  (net 1 \"D0\")\n"
        "  (net 2 \"D1\")\n"
        "  (net 3 \"D2\")\n"
        "  (net 4 \"D3\")\n"
        "  (gr_rect (start 0 -14) (end 20 0) (stroke (width 0.1) (type solid)) (fill none) (layer \"Edge.Cuts\"))\n"
        "  (gr_line (start 3 -3) (end 10 -3) (stroke (width 0.15) (type solid)) (layer \"User.Drawings\"))\n"
        "  (gr_line (start 10 -3) (end 17 -3) (stroke (width 0.15) (type solid)) (layer \"User.Drawings\"))\n"
        "  (gr_text \"D0\" (at 10 -3 0) (layer \"User.Drawings\") (effects (font (size 1 1) (thickness 0.15))))\n";
    for (int i = 0; i < 4; ++i) {
        const double y_kicad = -(3.0 + i * 2.4);
        const std::string net = "D" + std::to_string(i);
        const std::string nid = std::to_string(i + 1);
        s += "  (footprint \"TP\" (layer \"F.Cu\") (at 3 " + std::to_string(y_kicad) + ")\n"
             "    (property \"Reference\" \"L" + std::to_string(i) + "\" (at 0 0) (layer \"F.Fab\"))\n"
             "    (pad \"1\" thru_hole circle (at 0 0) (size 1.0 1.0) (drill 0.5) (layers \"*.Cu\") (net " + nid +
             " \"" + net + "\")))\n";
        s += "  (footprint \"TP\" (layer \"F.Cu\") (at 17 " + std::to_string(y_kicad) + ")\n"
             "    (property \"Reference\" \"R" + std::to_string(i) + "\" (at 0 0) (layer \"F.Fab\"))\n"
             "    (pad \"1\" thru_hole circle (at 0 0) (size 1.0 1.0) (drill 0.5) (layers \"*.Cu\") (net " + nid +
             " \"" + net + "\")))\n";
    }
    s += ")\n";
    return s;
}

struct ScopedReuseDirectory {
    fs::path original = fs::current_path();
    explicit ScopedReuseDirectory(const fs::path& dir) { fs::current_path(dir); }
    ~ScopedReuseDirectory() { fs::current_path(original); }
};
}  // namespace

TEST_CASE("cli: layout reuse protects the first input and rejects a switch as a path", "[cli][reuse]") {
    TempDir d;
    const auto old = d.file("old.kicad_pcb", read_file(KR_SOURCE_DIR "/tests/fixtures/reuse-reference.kicad_pcb"));
    const auto board = read_file(KR_SOURCE_DIR "/tests/fixtures/reuse-target.kicad_pcb");
    const auto target = d.file("new.kicad_pcb", board);
    const auto fp = d.file("empty.json", R"({"schema_version":1,"blocks":[]})");
    const std::string invalid = R"({"schema_version":1,"blocks":[{"name":"bad","refs":["absent"]}]})";

    ScopedReuseDirectory cwd(d.path);
    for (bool first : {false, true}) {
        CAPTURE(first);
        const auto output = d.at(first ? "first.kicad_pcb" : "last.kicad_pcb");
        auto reject = [&](std::vector<std::string> args) {
            const std::vector<std::string> reuse{"--reuse-layout", old};
            args.insert(first ? args.begin() : args.end(), reuse.begin(), reuse.end());
            CAPTURE(args);
            const auto result = cli(args);
            INFO(result.err);
            CHECK(result.code == kExitUsage);
            CHECK_FALSE(fs::exists(output));
        };
        const auto original = d.file("original.kicad_pcb", board);
        reject({"--pcb-in", original, "--pcb-in", target, "--place-report", original});
        reject({"--place-report", original, "--pcb-in", original, "--pcb-in", target});
        CHECK(read_file(original) == board);
        const auto bad = d.file("bad.json", invalid);
        reject({"--pcb-in", target, "--floorplan", bad, "--floorplan", fp, "--place-report", bad});
        reject({"--place-report", bad, "--floorplan", bad, "--pcb-in", target, "--floorplan", fp});
        CHECK(read_file(bad) == invalid);
        reject({"--pcb-in", original, "--pcb-in", target, "--pcb-out", output});
        reject({"--pcb-in", target, "--floorplan", bad, "--floorplan", fp, "--pcb-out", output});
        reject({"--pcb-in", target, "--pcb-out", original, "--pcb-out", output});
        reject({"--pcb-in", target, "--place-report", bad, "--place-report", output});
        CHECK(read_file(original) == board);
        CHECK(read_file(bad) == invalid);

        for (const auto* option : {"--self-check", "--normalize-existing", "--strict-sizes", "--audit-board"}) {
            CAPTURE(option);
            reject({"--pcb-in", target, "--place-report", option});
            CHECK_FALSE(fs::exists(option));
        }
        reject({"--pcb-in", target, "--floorplan", "--strict-sizes"});
        reject({"--pcb-in", "--self-check"});
        reject({"--pcb-in", target, "--pcb-out", "--audit-board"});
        CHECK(read_file(target) == board);
        CHECK(read_file(old) == read_file(KR_SOURCE_DIR "/tests/fixtures/reuse-reference.kicad_pcb"));
    }
}

TEST_CASE("cli: layout reuse rejects output aliases before either write", "[cli][reuse]") {
    TempDir d;
    const auto old = d.file("old.kicad_pcb", read_file(KR_SOURCE_DIR "/tests/fixtures/reuse-reference.kicad_pcb"));
    const auto target = d.file("new.kicad_pcb", read_file(KR_SOURCE_DIR "/tests/fixtures/reuse-target.kicad_pcb"));
    ScopedReuseDirectory cwd(d.path);
    const auto linked = d.at("existing.kicad_pcb");
    fs::create_hard_link(target, linked);
    const auto saved = read_file(target);
    CHECK(cli({"--pcb-in", target, "--reuse-layout", old, "--place-report", linked}).code == kExitUsage);
    CHECK(read_file(linked) == saved);
    CHECK(read_file(target) == saved);
#ifdef _WIN32
    CHECK(cli({"--pcb-in", target, "--reuse-layout", old, "--pcb-out", "case.kicad_pcb",
               "--place-report", "CASE.KICAD_PCB"}).code == kExitUsage);
    CHECK_FALSE(fs::exists("case.kicad_pcb"));
    CHECK_FALSE(fs::exists("CASE.KICAD_PCB"));
#endif
    int id = 0;
    for (bool relative_board : {false, true}) {
        for (bool first : {false, true}) {
            auto check = [&](const std::string& suffix, bool different) {
                CAPTURE(relative_board, first, suffix, different);
                const auto name = "absent" + std::to_string(++id) + ".kicad_pcb";
                const auto board = relative_board ? name : d.at(name);
                const auto other = suffix == "case" ? "ABSENT" + std::to_string(id) + ".KICAD_PCB" : name + suffix;
                const auto report = relative_board ? d.at(other) : other;
                REQUIRE_FALSE(fs::exists(board));
                REQUIRE_FALSE(fs::exists(report));
                const auto r = first ? cli({"--place-report", report, "--reuse-layout", old,
                                            "--pcb-in", target, "--pcb-out", board})
                                     : cli({"--pcb-out", board, "--pcb-in", target,
                                            "--reuse-layout", old, "--place-report", report});
                if (different) {
                    REQUIRE(r.code == kExitOk);
                    CHECK_THAT(read_file(board), ContainsSubstring("(kicad_pcb"));
                    CHECK_THAT(read_file(report), ContainsSubstring(R"("ok":true)"));
                } else {
                    CHECK(r.code == kExitUsage);
                    CHECK_FALSE(fs::exists(board));
                    CHECK_FALSE(fs::exists(report));
                }
            };
            check("", false);
#ifdef _WIN32
            check(".", false);
            check(" ", false);
            check("case", false);
#endif
            check(".json", true);
        }
    }
}

TEST_CASE("cli: layout reuse is a separate deterministic placement command", "[cli][reuse]") {
    TempDir d;
    const auto old = d.file("old.kicad_pcb", read_file(KR_SOURCE_DIR "/tests/fixtures/reuse-reference.kicad_pcb"));
    const auto target = d.file("new.kicad_pcb", read_file(KR_SOURCE_DIR "/tests/fixtures/reuse-target.kicad_pcb"));
    const auto placed = d.at("placed.kicad_pcb");
    const auto report = d.at("delta.json");
    const auto fp = d.file("floorplan.json", R"({"schema_version":1,"blocks":[]})");
    for (const std::string variant : {"keep", "pull", "ignore"}) {
        const auto one = cli({"--pcb-in", target, "--reuse-layout", old, "--reuse-variant", variant,
                              "--floorplan", fp, "--threads", "1", "--pcb-out", placed});
        INFO(one.err);
        REQUIRE(one.code == kExitOk);
        CHECK_THAT(one.out, ContainsSubstring("\"variant\":\"" + variant + "\""));
        const auto many = cli({"--reuse-layout", old, "--pcb-in", target, "--threads", "4",
                               "--reuse-variant", variant, "--pcb-out", d.at("many.kicad_pcb"),
                               "--place-report", report});
        INFO(many.err);
        REQUIRE(many.code == kExitOk);
        CHECK(read_file(report) == one.out);
        CHECK(read_file(d.at("many.kicad_pcb")) == read_file(placed));
    }

    CHECK(cli({"--reuse-layout"}).code == kExitUsage);
    CHECK(cli({"--reuse-layout", old}).code == kExitUsage);
    CHECK(cli({"--reuse-layout", fp, "--pcb-in", target}).code == kExitUsage);
    CHECK(cli({"--reuse-variant", "pull"}).code == kExitUsage);
    CHECK(cli({"--reuse-variant", "unknown", "--reuse-layout", old}).code == kExitUsage);
    CHECK(cli({"--pcb-in", target, "--reuse-layout", old, "--place", "all"}).code == kExitUsage);
    CHECK(cli({"--input", old, "--reuse-layout", old, "--pcb-in", target}).code == kExitUsage);
    CHECK(cli({"--pcb-in", target, "--reuse-layout", old, "--place-report", old}).code == kExitUsage);
    CHECK(cli({"--pcb-in", target, "--reuse-layout", old, "--pcb-out", old}).code == kExitUsage);
    CHECK(cli({"--pcb-in", target, "--reuse-layout", old, "--place-report", d.at("old.kicad_pro")}).code == kExitUsage);
    CHECK(cli({"--pcb-in", target, "--reuse-layout", d.at("absent.kicad_pcb")}).code == kExitError);
    CHECK(cli({"--pcb-in", target, "--reuse-layout", old, "--pcb-out", d.at("absent/out.kicad_pcb")}).code == kExitError);
    CHECK(cli({"--pcb-in", target, "--reuse-layout", old, "--place-report", d.at("absent/out.json")}).code == kExitError);

    const auto previous = read_file(placed);
    auto text = read_file(target);
    text.insert(text.find("(at 90 35)"), "(locked yes) ");
    const auto bad = d.file("locked.kicad_pcb", text);
    const auto failure = cli({"--pcb-in", bad, "--reuse-layout", old, "--pcb-out", placed, "--place-report", report});
    CHECK(failure.code == kExitError);
    CHECK_THAT(failure.err, ContainsSubstring("TP1"));
    CHECK_THAT(read_file(report), ContainsSubstring(R"("ok":false)"));
    CHECK(read_file(placed) == previous);
}

TEST_CASE("cli: floorplan SVG is a read-only operation and protects other paths", "[cli][floorplan_svg]") {
    TempDir d;
    const auto text = make_cli_place_pcb(true, false);
    const auto pcb = d.file("input.kicad_pcb", text);
    const auto svg = d.at("preview.svg");
    const auto report = d.at("regions.json");
    const auto fp = d.file("blocks.json",
        R"({"schema_version":1,"blocks":[{"name":"A&B<1>","domain":"power","refs":["R2"],
           "hard_fence_um":{"x0":16000,"y0":-24000,"x1":34000,"y1":-6000}}]})");
    const std::vector<std::string> args{"--pcb-in", pcb, "--floorplan-svg", svg, "--report", report,
                                        "--floorplan", fp};
    CHECK(cli({"--pcb-in", pcb, "--no-floorplan-signals"}).code == kExitUsage);
    CHECK(cli({"--floorplan-svg", svg, "--pcb-in", pcb, "--report", svg}).code == kExitUsage);
    CHECK_FALSE(fs::exists(svg));
#ifdef _WIN32
    CHECK(cli({"--pcb-in", pcb, "--floorplan-svg", svg, "--report", svg + "."}).code == kExitUsage);
#endif
    CHECK(cli({"--pcb-in", pcb, "--floorplan-svg", svg, "--floorplan", svg}).code == kExitUsage);
    CHECK(cli({"--pcb-in", pcb, "--floorplan-svg", svg, "--place", "off", "--place", "all"}).code == kExitUsage);
    CHECK(cli({"--pcb-in", pcb, "--floorplan-svg", svg, "--currents-file", svg,
               "--currents-file", fp}).code == kExitUsage);
    for (const auto& extra : std::vector<std::vector<std::string>>{
             {"--floorplan-svg", svg}, {"--pcb-out", pcb}, {"--place", "off"}, {"--pcb-in", pcb},
             {"--report", report}, {"--audit-board"}, {"--place-rounds", "2"}}) {
        auto bad = args;
        bad.insert(bad.end(), extra.begin(), extra.end());
        CHECK(cli(bad).code == kExitUsage);
    }
    CHECK(cli({"--pcb-in", pcb, "--floorplan-svg", pcb}).code == kExitUsage);
    CHECK(cli({"--pcb-in", pcb, "--floorplan-svg", "--report"}).code == kExitUsage);
    CHECK(cli({"--pcb-in", pcb, "--floorplan-svg", d.at("absent/test.svg")}).code == kExitError);
    auto first = cli(args);
    INFO(first.err);
    REQUIRE(first.code == kExitOk);
    const auto drawing = read_file(svg);
    const auto json = read_file(report);
    CHECK_THAT(drawing, ContainsSubstring("A&amp;B&lt;1&gt;"));
    CHECK_THAT(drawing, ContainsSubstring("class=\"fence\""));
    CHECK_THAT(drawing, ContainsSubstring("x=\"16000\" y=\"6000\" width=\"18000\" height=\"18000\""));
    CHECK_THAT(json, ContainsSubstring("\"placement_rules\""));
    CHECK_THAT(json, ContainsSubstring("\"name\": \"A&B<1>\""));
    REQUIRE(cli(args).code == kExitOk);
    CHECK(read_file(svg) == drawing);
    CHECK(read_file(report) == json);
    CHECK(read_file(pcb) == text);
}

TEST_CASE("cli: --floorplan-svg with --place matches preview-off placement, board text and report",
          "[cli][place][floorplan_svg]") {
    TempDir d;
    const auto text = make_cli_place_pcb(true, false);
    const auto pcb = d.file("board.kicad_pcb", text);
    const auto fp = d.file(
        "fp.json",
        R"({"schema_version":1,"blocks":[{"name":"passives","domain":"digital","refs":["R2"],
           "hard_fence_um":{"x0":16000,"y0":-24000,"x1":34000,"y1":-6000}}]})");

    const auto out_off = d.at("out_off.kicad_pcb");
    const auto rep_off = d.at("rep_off.json");
    const auto out_on = d.at("out_on.kicad_pcb");
    const auto rep_on = d.at("rep_on.json");
    const auto svg_on = d.at("preview_on.svg");
    const auto out_on2 = d.at("out_on2.kicad_pcb");
    const auto rep_on2 = d.at("rep_on2.json");
    const auto svg_on2 = d.at("preview_on2.svg");
    const auto svg_standalone = d.at("standalone.svg");
    const auto regions_standalone = d.at("regions.json");
    const auto svg_standalone2 = d.at("standalone2.svg");
    const auto regions_standalone2 = d.at("regions2.json");

    auto run_off = cli({"--pcb-in", pcb, "--place", "missing", "--floorplan", fp, "--place-rounds", "2",
                        "--pcb-out", out_off, "--place-report", rep_off, "--threads", "1"});
    INFO(run_off.out);
    INFO(run_off.err);
    REQUIRE(run_off.code == kExitOk);

    auto run_on = cli({"--pcb-in", pcb, "--place", "missing", "--floorplan", fp, "--place-rounds", "2",
                       "--pcb-out", out_on, "--place-report", rep_on, "--floorplan-svg", svg_on, "--threads", "1"});
    INFO(run_on.out);
    INFO(run_on.err);
    REQUIRE(run_on.code == kExitOk);

    auto run_on2 = cli({"--pcb-in", pcb, "--place", "missing", "--floorplan", fp, "--place-rounds", "2",
                        "--pcb-out", out_on2, "--place-report", rep_on2, "--floorplan-svg", svg_on2, "--threads", "1"});
    INFO(run_on2.out);
    INFO(run_on2.err);
    REQUIRE(run_on2.code == kExitOk);

    auto run_standalone = cli({"--pcb-in", pcb, "--floorplan", fp, "--floorplan-svg", svg_standalone,
                               "--report", regions_standalone});
    INFO(run_standalone.err);
    REQUIRE(run_standalone.code == kExitOk);

    auto run_standalone2 = cli({"--pcb-in", pcb, "--floorplan", fp, "--floorplan-svg", svg_standalone2,
                                "--report", regions_standalone2});
    INFO(run_standalone2.err);
    REQUIRE(run_standalone2.code == kExitOk);

    CHECK(read_file(out_off) == read_file(out_on));
    CHECK(read_file(out_on) == read_file(out_on2));
    CHECK(read_file(rep_off) == read_file(rep_on));
    CHECK(read_file(rep_on) == read_file(rep_on2));
    CHECK(read_file(svg_on) == read_file(svg_on2));
    CHECK(read_file(svg_on) == read_file(svg_standalone));
    CHECK(read_file(svg_standalone) == read_file(svg_standalone2));
    CHECK(read_file(regions_standalone) == read_file(regions_standalone2));
    CHECK_THAT(read_file(svg_on), ContainsSubstring("class=\"fence\""));
    CHECK(read_file(pcb) == text);

    CHECK_THAT(read_file(rep_on), ContainsSubstring("\"input_pin_groups\":[{\"bus_id\":1"));
    CHECK_THAT(read_file(svg_on), ContainsSubstring("class=\"pin-group\""));
    const auto hidden = cli({"--pcb-in", pcb, "--place", "missing", "--floorplan", fp, "--place-rounds", "2",
                             "--pcb-out", out_on2, "--place-report", rep_on2, "--floorplan-svg", svg_on2,
                             "--no-floorplan-signals", "--threads", "1"});
    REQUIRE(hidden.code == kExitOk);
    CHECK(read_file(out_on2) == read_file(out_on));
    CHECK(read_file(rep_on2) == read_file(rep_on));
    CHECK(read_file(svg_on2).find("class=\"signals\"") == std::string::npos);

    // Repeat preview OFF vs ON check for --place all.
    const auto all_off = d.at("all_off.kicad_pcb");
    const auto all_rep_off = d.at("all_rep_off.json");
    const auto all_on = d.at("all_on.kicad_pcb");
    const auto all_rep_on = d.at("all_rep_on.json");
    const auto all_svg = d.at("all_preview.svg");
    REQUIRE(cli({"--pcb-in", pcb, "--place", "all", "--floorplan", fp, "--place-rounds", "2",
                 "--pcb-out", all_off, "--place-report", all_rep_off, "--threads", "1"}).code == kExitOk);
    REQUIRE(cli({"--pcb-in", pcb, "--place", "all", "--floorplan", fp, "--place-rounds", "2",
                 "--pcb-out", all_on, "--place-report", all_rep_on, "--floorplan-svg", all_svg,
                 "--threads", "1"}).code == kExitOk);
    CHECK(read_file(all_off) == read_file(all_on));
    CHECK(read_file(all_rep_off) == read_file(all_rep_on));
    CHECK(read_file(all_svg) == read_file(svg_standalone));

    // Path alias protection stays active when --floorplan-svg runs with --place.
    CHECK(cli({"--pcb-in", pcb, "--place", "missing", "--pcb-out", all_svg, "--floorplan-svg", all_svg}).code ==
          kExitUsage);
    CHECK(cli({"--pcb-in", pcb, "--place", "missing", "--place-report", all_svg, "--floorplan-svg", all_svg}).code ==
          kExitUsage);
    CHECK(read_file(all_svg) == read_file(svg_standalone));
}

TEST_CASE("cli: item 49 --place, --floorplan, --place-rounds, --place-report", "[cli][place]") {
    TempDir d;
    const std::string pcb = d.file("board.kicad_pcb", make_cli_place_pcb(true, false));
    const std::string pcb_out = d.at("placed.kicad_pcb");
    const std::string rep = d.at("place_report.json");
    const std::string rep2 = d.at("report2.json");
    const std::string fp = d.file(
        "fp.json",
        R"({"schema_version": 1, "blocks": [{"name": "passives", "domain": "digital", "refs": ["R2"], "target_box_um": {"x0": 16000, "y0": -24000, "x1": 34000, "y1": -6000}}]})");
    const std::string cur = d.file("currents.json", R"({"nets": {"N1": 0.5}})");

    // 1. Converging --place missing run.
    Run r = cli({"--pcb-in", pcb, "--place", "missing", "--place-rounds", "2", "--pcb-out", pcb_out, "--place-report",
                 rep, "--threads", "1"});
    INFO(r.out);
    INFO(r.err);
    CHECK(r.code == kExitOk);
    CHECK_THAT(r.out, ContainsSubstring("verdict=converged"));
    CHECK_THAT(r.out, ContainsSubstring("simulated"));
    REQUIRE(fs::exists(pcb_out));
    REQUIRE(fs::exists(rep));
    CHECK_THAT(read_file(pcb_out), ContainsSubstring("(segment"));
    const std::string rep_text = read_file(rep);
    CHECK_THAT(rep_text, ContainsSubstring("\"verdict\":\"converged\""));
    CHECK_THAT(rep_text, ContainsSubstring("\"temperatures_are_simulated\":true"));

    // 2. --floorplan implies --place missing, with --currents-file, --net-current, --auto-planes, and --report.
    const std::string pcb_out2 = d.at("placed_fp.kicad_pcb");
    Run r_fp = cli({"--pcb-in", pcb, "--floorplan", fp, "--currents-file", cur, "--net-current", "GND:0.5A",
                    "--auto-planes", "--pcb-out", pcb_out2, "--place-report", rep, "--report", rep2, "--threads", "1"});
    INFO(r_fp.out);
    INFO(r_fp.err);
    CHECK(r_fp.code == kExitOk);
    CHECK(fs::exists(pcb_out2));
    CHECK(fs::exists(rep2));
    CHECK_THAT(read_file(rep2), ContainsSubstring("\"verdict\":\"converged\""));

    // 3. --place all succeeds on the same board.
    const std::string pcb_out_all = d.at("placed_all.kicad_pcb");
    Run r_all = cli({"--pcb-in", pcb, "--place", "all", "--pcb-out", pcb_out_all, "--threads", "1"});
    INFO(r_all.err);
    CHECK(r_all.code == kExitOk);

    // 4. Uncorrectable huge off-board part exits kExitDrcFailed (3) and writes report.
    const std::string huge_pcb = d.file("huge.kicad_pcb", make_cli_place_pcb(true, true));
    const std::string huge_out = d.at("huge_out.kicad_pcb");
    const std::string huge_rep = d.at("huge_rep.json");
    Run r_unc = cli({"--pcb-in", huge_pcb, "--place", "missing", "--place-rounds", "1", "--pcb-out", huge_out,
                     "--place-report", huge_rep, "--threads", "1"});
    INFO(r_unc.out);
    INFO(r_unc.err);
    CHECK(r_unc.code == kExitDrcFailed);
    CHECK_THAT(r_unc.out, ContainsSubstring("verdict=uncorrectable"));
    REQUIRE(fs::exists(huge_rep));
    CHECK_THAT(read_file(huge_rep), ContainsSubstring("\"verdict\":\"uncorrectable\""));

    // 5. InvalidInput (missing outline) exits kExitError (1) without writing --pcb-out.
    const std::string no_ol_pcb = d.file("no_outline.kicad_pcb", make_cli_place_pcb(false, false));
    const std::string no_ol_out = d.at("no_outline_out.kicad_pcb");
    Run r_inv = cli({"--pcb-in", no_ol_pcb, "--place", "missing", "--pcb-out", no_ol_out});
    CHECK(r_inv.code == kExitError);
    CHECK_FALSE(fs::exists(no_ol_out));

    // 6. Usage errors and input/output alias guards.
    CHECK(cli({"--place"}).code == kExitUsage);
    CHECK(cli({"--place", "bogus"}).code == kExitUsage);
    CHECK(cli({"--floorplan"}).code == kExitUsage);
    CHECK(cli({"--place-rounds", "0"}).code == kExitUsage);
    CHECK(cli({"--place-rounds", "21"}).code == kExitUsage);
    CHECK(cli({"--place-rounds", "2.5"}).code == kExitUsage);
    CHECK(cli({"--place-report"}).code == kExitUsage);
    CHECK(cli({"--place", "off", "--floorplan", fp}).code == kExitUsage);
    CHECK(cli({"--place-rounds", "2"}).code == kExitUsage);
    CHECK(cli({"--place-report", rep}).code == kExitUsage);
    CHECK(cli({"--place", "missing"}).code == kExitUsage);
    CHECK(cli({"--pcb-in", pcb, "--place", "missing", "--output", d.at("x.ses")}).code == kExitUsage);
    CHECK(cli({"--pcb-in", d.at("not_pcb.dsn"), "--place", "missing"}).code == kExitUsage);
    CHECK(cli({"--pcb-in", pcb, "--place", "missing", "--pcb-out", d.at("bad.ses")}).code == kExitUsage);
    CHECK(cli({"--pcb-in", pcb, "--place", "missing", "--pcb-out", pcb}).code == kExitUsage);
    CHECK(cli({"--pcb-in", pcb, "--place", "missing", "--place-report", pcb}).code == kExitUsage);
    CHECK(cli({"--pcb-in", pcb, "--place", "missing", "--pcb-out", pcb_out, "--place-report", pcb_out}).code ==
          kExitUsage);
    CHECK(cli({"--pcb-in", pcb, "--place", "missing", "--pcb-out", pcb_out, "--report", pcb_out}).code == kExitUsage);
    CHECK(cli({"--pcb-in", pcb, "--place", "missing", "--place-report", rep, "--report", rep}).code == kExitUsage);
    CHECK(cli({"--pcb-in", pcb, "--floorplan", fp, "--place-report", fp}).code == kExitUsage);
    CHECK(cli({"--pcb-in", pcb, "--place", "missing", "--currents-file", cur, "--place-report", cur}).code ==
          kExitUsage);
    const std::string cpro = d.file("board.kicad_pro", "{}");
    CHECK(cli({"--pcb-in", pcb, "--place", "missing", "--place-report", cpro}).code == kExitUsage);
    const std::string bad_fp = d.file("bad_fp.json", R"({"schema_version": 1, "unknown_key": true})");
    CHECK(cli({"--pcb-in", pcb, "--floorplan", bad_fp}).code == kExitUsage);
    CHECK(cli({"--pcb-in", pcb, "--floorplan", d.at("missing_fp.json")}).code == kExitError);
    CHECK(cli({"--pcb-in", d.at("missing.kicad_pcb"), "--place", "missing"}).code == kExitError);
}

TEST_CASE("cli: a saved native plan cannot fall through to a different operation", "[cli][plan_contract]") {
    TempDir d;
    const auto plan = d.file("plan.json", R"({"schema_version":1,"stages":[{"stage":"length_match"}]})");
    const auto copy = d.file("copy.json", "original");
    const auto missing = d.at("missing.json");
    CHECK(cli({"--plan", missing, "--save-plan", copy}).code == kExitError);
    CHECK(cli({"--plan", d.file("bad.json", "{"), "--save-plan", copy}).code == kExitUsage);
    CHECK(cli({"--plan", plan}).code == kExitUsage);
    CHECK(cli({"--plan", missing, "--plan", plan, "--save-plan", copy}).code == kExitUsage);
    CHECK(read_file(copy) == "original");
    for (const auto& args : std::vector<std::vector<std::string>>{
             {"--plan", plan, "--match-lengths", d.at("absent.kicad_pcb")},
             {"--inspect-diff-pair", "DATA", "--input", d.at("absent.kicad_pcb"), "--plan", plan},
             {"--place", "missing", "--plan", plan},
             {"--plan", plan, "--floorplan", d.at("absent.json")}}) {
        const auto result = cli(args);
        CHECK(result.code == kExitUsage);
        CHECK_THAT(result.err, ContainsSubstring("--plan"));
    }
    REQUIRE(cli({"--plan", plan, "--save-plan", copy}).code == kExitOk);
    CHECK_THAT(read_file(copy), ContainsSubstring("length_match"));
}

TEST_CASE("cli: a saved native plan checks both inputs before any stage", "[cli][plan_contract]") {
    TempDir d;
    const auto plan = d.file("plan.json", R"({
        "schema_version":1, "fail_fast":true, "stages":[
            {"stage":"verify","id":"start"},
            {"stage":"length_match","id":"match","rollback_on_regression":false,
             "params":{"groups":[{"name":"bus","net_patterns":["MISSING"]}]}},
            {"stage":"verify","id":"finish"}]})");
    const std::string prefix = R"((kicad_pcb (version 20260101) (generator "test")
        (layers (0 "F.Cu" signal) (31 "B.Cu" signal)) (net 1 "DATA"))";
    krtest::BoardSpec spec;
    spec.nets = {{"DATA", {}}};
    std::string copper;
    bool bare = false;
    SECTION("Unsupported DSN arc") { spec.wiring = "(arc (layer F.Cu))"; }
    SECTION("PCB track") {
        copper = R"((segment (start 1 1) (end 2 1) (width 0.25) (layer "F.Cu") (net 1)))";
    }
    SECTION("PCB via") {
        copper = R"((via (at 1 1) (size 0.6) (drill 0.3) (layers "F.Cu" "B.Cu") (net 1)))";
    }
    SECTION("PCB arc") {
        copper = R"((arc (start 1 1) (mid 2 2) (end 3 1) (width 0.25) (layer "F.Cu") (net 1)))";
    }
    SECTION("DSN track") { spec.wiring = "(wire (path F.Cu 250 1000 1000 2000 1000) (net DATA))"; }
    SECTION("DSN via") { spec.wiring = R"((via "Via[0-1]_600:300_um" 1000 1000 (net DATA)))"; }
    SECTION("The middle stage fails on a bare board") { bare = true; }
    const auto pcb = d.file("in.kicad_pcb", prefix + copper + ")");
    const auto dsn = d.file("in.dsn", krtest::make_dsn(spec));
    const auto ses = d.file("out.ses", "old session");
    const auto board = d.file("out.kicad_pcb", "old board");
    const auto report = d.file("report.json", "old report");
    const auto copy = d.file("copy.json", "old plan");
    const auto result = cli({"--input", dsn, "--output", ses, "--pcb-in", pcb, "--pcb-out", board,
                             "--plan", plan, "--plan-report", report, "--save-plan", copy});
    INFO(result.err);
    CHECK(read_file(pcb) == prefix + copper + ")");
    CHECK(read_file(dsn) == krtest::make_dsn(spec));
    if (!bare) {
        if (spec.wiring.starts_with("(arc")) {
            CHECK(result.code == kExitError);
            CHECK_THAT(result.err, ContainsSubstring("input.geometry: arc: Unsupported wiring record"));
            CHECK(result.err.find("No members") == std::string::npos);
        } else {
            CHECK(result.code == kExitUsage);
            CHECK_THAT(result.err, ContainsSubstring("The PCB and the DSN must have the same tracks and vias."));
        }
        CHECK(read_file(ses) == "old session");
        CHECK(read_file(board) == "old board");
        CHECK(read_file(report) == "old report");
        CHECK(read_file(copy) == "old plan");
    } else {
        CHECK(result.code == kExitPartial);
        CHECK_THAT(result.err, ContainsSubstring("No members in group bus"));
        CHECK(read_file(board) == read_file(pcb));
        CHECK_THAT(read_file(ses), StartsWith("(session "));
        CHECK(read_file(ses).find("(wire ") == std::string::npos);
        CHECK(read_file(ses).find("(via ") == std::string::npos);
        const auto json = read_file(report);
        CHECK_THAT(json, ContainsSubstring(R"("verdict": "incomplete")"));
        CHECK_THAT(json, ContainsSubstring(R"("stages_rolled_back": 1)"));
        CHECK_THAT(json, ContainsSubstring(R"("stages_skipped": 1)"));
        CHECK_THAT(json, ContainsSubstring("No members in group bus"));
    }
}

TEST_CASE("cli: item 174 runs native stages from a saved plan with deterministic replay and rollback",
          "[cli][plan][plan_contract]") {
    TempDir d;
    const std::string pcb_text = R"pcb((kicad_pcb
	(version 20260206)
	(generator "pcbnew")
	(generator_version "10.0")
	(general (thickness 1.6) (legacy_teardrops no))
	(paper "A4")
	(layers
		(0 "F.Cu" signal)
		(4 "In1.Cu" power "GND")
		(6 "In2.Cu" power "GND2")
		(2 "B.Cu" signal)
		(25 "Edge.Cuts" user)
		(11 "F.SilkS" user "F.Silkscreen")
		(9 "F.Mask" user)
		(10 "B.Mask" user)
	)
	(setup
		(stackup
			(layer "F.Cu" (type "copper") (thickness 0.035))
			(layer "dielectric 1" (type "prepreg") (material "FR4") (thickness 0.2) (epsilon_r 4.3))
			(layer "In1.Cu" (type "copper") (thickness 0.035))
			(layer "dielectric 2" (type "core") (material "FR4") (thickness 1.06) (epsilon_r 4.3))
			(layer "In2.Cu" (type "copper") (thickness 0.035))
			(layer "dielectric 3" (type "prepreg") (material "FR4") (thickness 0.2) (epsilon_r 4.3))
			(layer "B.Cu" (type "copper") (thickness 0.035))
		)
		(pad_to_mask_clearance 0)
	)
	(net 0 "")
	(net 1 "USB_P")
	(net 2 "USB_N")
	(net 3 "BUS0")
	(net 4 "BUS1")
	(net 5 "SIG")
	(net 6 "GND")
	(gr_rect (start 0 0) (end 44 30) (stroke (width 0.1) (type solid)) (fill none) (layer "Edge.Cuts") (uuid "00000000-0000-4000-8000-000000000001"))
	(zone (net 6) (net_name "GND") (layer "In1.Cu") (uuid "00000000-0000-4000-8000-000000000901")
		(hatch edge 0.5)
		(connect_pads (clearance 0.2))
		(min_thickness 0.2)
		(fill yes (thermal_gap 0.2) (thermal_bridge_width 0.2))
		(polygon (pts (xy 0.5 0.5) (xy 43.5 0.5) (xy 43.5 21.0) (xy 0.5 21.0)))
		(filled_polygon (layer "In1.Cu") (pts (xy 0.5 0.5) (xy 43.5 0.5) (xy 43.5 21.0) (xy 0.5 21.0)))
	)
	(footprint "Test:USB_SRC"
		(layer "F.Cu") (at 5 0)
		(property "Reference" "U1" (at 0 0 0) (layer "F.SilkS") (uuid "00000000-0000-4000-8000-000000000101"))
		(pad "1" smd rect (at 0 6.0) (size 0.4 0.25) (layers "F.Cu" "F.Mask") (net 1 "USB_P") (uuid "00000000-0000-4000-8000-000000000102"))
		(pad "2" smd rect (at 0.7 6.5) (size 0.4 0.25) (layers "F.Cu" "F.Mask") (net 2 "USB_N") (uuid "00000000-0000-4000-8000-000000000103"))
	)
	(footprint "Test:USB_DST"
		(layer "F.Cu") (at 39 0)
		(property "Reference" "J1" (at 0 0 0) (layer "F.SilkS") (uuid "00000000-0000-4000-8000-000000000201"))
		(pad "1" smd rect (at 0 6.0) (size 0.4 0.25) (layers "F.Cu" "F.Mask") (net 1 "USB_P") (uuid "00000000-0000-4000-8000-000000000202"))
		(pad "2" smd rect (at 0 6.5) (size 0.4 0.25) (layers "F.Cu" "F.Mask") (net 2 "USB_N") (uuid "00000000-0000-4000-8000-000000000203"))
	)
	(footprint "Test:BUS_SRC"
		(layer "F.Cu") (at 5 0)
		(property "Reference" "U2" (at 0 0 0) (layer "F.SilkS") (uuid "00000000-0000-4000-8000-000000000301"))
		(pad "1" smd rect (at 0 14.0) (size 0.6 0.4) (layers "F.Cu" "F.Mask") (net 3 "BUS0") (uuid "00000000-0000-4000-8000-000000000302"))
		(pad "2" smd rect (at 3.0 18.5) (size 0.6 0.4) (layers "F.Cu" "F.Mask") (net 4 "BUS1") (uuid "00000000-0000-4000-8000-000000000303"))
	)
	(footprint "Test:BUS_DST"
		(layer "F.Cu") (at 39 0)
		(property "Reference" "J2" (at 0 0 0) (layer "F.SilkS") (uuid "00000000-0000-4000-8000-000000000401"))
		(pad "1" smd rect (at 0 14.0) (size 0.6 0.4) (layers "F.Cu" "F.Mask") (net 3 "BUS0") (uuid "00000000-0000-4000-8000-000000000402"))
		(pad "2" smd rect (at -3.0 18.5) (size 0.6 0.4) (layers "F.Cu" "F.Mask") (net 4 "BUS1") (uuid "00000000-0000-4000-8000-000000000403"))
	)
	(footprint "Test:SIG_SRC"
		(layer "F.Cu") (at 5 24)
		(property "Reference" "U3" (at 0 0 0) (layer "F.SilkS") (uuid "00000000-0000-4000-8000-000000000501"))
		(pad "1" thru_hole circle (at 0 0) (size 1.4 1.4) (drill 0.8) (layers "*.Cu" "*.Mask") (net 5 "SIG") (uuid "00000000-0000-4000-8000-000000000502"))
	)
	(footprint "Test:SIG_DST"
		(layer "F.Cu") (at 39 24)
		(property "Reference" "J3" (at 0 0 0) (layer "F.SilkS") (uuid "00000000-0000-4000-8000-000000000601"))
		(pad "1" thru_hole circle (at 0 0) (size 1.4 1.4) (drill 0.8) (layers "*.Cu" "*.Mask") (net 5 "SIG") (uuid "00000000-0000-4000-8000-000000000602"))
	)
)
)pcb";

    const std::string pro_text = R"json({
  "board": {"design_settings": {"rules": {
    "min_clearance": 0.2, "min_track_width": 0.15, "min_via_diameter": 0.5,
    "min_via_annular_width": 0.1, "min_through_hole_diameter": 0.25,
    "min_copper_edge_clearance": 0.3, "min_hole_clearance": 0.25, "min_hole_to_hole": 0.25
  }}},
  "net_settings": {"classes": [{
    "name": "Default", "clearance": 0.2, "track_width": 0.2,
    "via_diameter": 0.6, "via_drill": 0.3, "diff_pair_width": 0.25, "diff_pair_gap": 0.25
  }]}
})json";

    const std::string dsn_text = R"dsn((pcb "board.dsn"
  (parser (string_quote ") (space_in_quoted_tokens on))
  (resolution um 10)
  (unit um)
  (structure
    (layer F.Cu (type signal) (property (index 0)))
    (layer GND (type power) (property (index 1)))
    (layer GND2 (type power) (property (index 2)))
    (layer B.Cu (type signal) (property (index 3)))
    (boundary (path pcb 0 44000 -30000 0 -30000 0 0 44000 0 44000 -30000))
    (plane GND (polygon GND 0 500 -500 43500 -500 43500 -21000 500 -21000 500 -500))
    (via "Via[0-3]_600:300_um")
    (rule (width 200) (clearance 200) (clearance 50 (type smd_smd)))
  )
  (placement
    (component Test:USB_SRC (place U1 5000 0 front 0))
    (component Test:USB_DST (place J1 39000 0 front 0))
    (component Test:BUS_SRC (place U2 5000 0 front 0))
    (component Test:BUS_DST (place J2 39000 0 front 0))
    (component Test:SIG_SRC (place U3 5000 -24000 front 0) (place J3 39000 -24000 front 0))
  )
  (library
    (image Test:USB_SRC
      (pin Rect[T]Pad_400x250_um 1 0 -6000)
      (pin Rect[T]Pad_400x250_um 2 700 -6500))
    (image Test:USB_DST
      (pin Rect[T]Pad_400x250_um 1 0 -6000)
      (pin Rect[T]Pad_400x250_um 2 0 -6500))
    (image Test:BUS_SRC
      (pin Rect[T]Pad_600x400_um 1 0 -14000)
      (pin Rect[T]Pad_600x400_um 2 3000 -18500))
    (image Test:BUS_DST
      (pin Rect[T]Pad_600x400_um 1 0 -14000)
      (pin Rect[T]Pad_600x400_um 2 -3000 -18500))
    (image Test:SIG_SRC (pin Round[A]Pad_1400_um 1 0 0))
    (padstack Round[A]Pad_1400_um
      (shape (circle F.Cu 1400)) (shape (circle GND 1400))
      (shape (circle GND2 1400)) (shape (circle B.Cu 1400)) (attach off))
    (padstack Rect[T]Pad_400x250_um (shape (rect F.Cu -200 -125 200 125)) (attach off))
    (padstack Rect[T]Pad_600x400_um (shape (rect F.Cu -300 -200 300 200)) (attach off))
    (padstack "Via[0-3]_600:300_um"
      (shape (circle F.Cu 600)) (shape (circle GND 600))
      (shape (circle GND2 600)) (shape (circle B.Cu 600)) (attach off))
  )
  (network
    (net USB_P (pins U1-1 J1-1))
    (net USB_N (pins U1-2 J1-2))
    (net BUS0 (pins U2-1 J2-1))
    (net BUS1 (pins U2-2 J2-2))
    (net SIG (pins U3-1 J3-1))
    (net GND)
    (class kicad_default BUS0 BUS1 GND SIG USB_N USB_P
      (circuit (use_via "Via[0-3]_600:300_um"))
      (rule (width 200) (clearance 200)))
  )
  (wiring)
)
)dsn";

    const std::string pcb_in = d.file("board.kicad_pcb", pcb_text);
    d.file("board.kicad_pro", pro_text);
    const std::string dsn_in = d.file("board.dsn", dsn_text);

    const std::string full_plan = d.file("full.plan.json", R"json({
  "schema_version": 1,
  "fail_fast": true,
  "stages": [
    {"id": "esc", "stage": "escape", "enabled": true, "params": {"escape_lanes": true}},
    {"id": "dp", "stage": "diff_pairs", "enabled": true, "params": {"mode": "joint", "skew_budget_mm": 0.15}},
    {"id": "rt", "stage": "route", "enabled": true},
    {"id": "lm", "stage": "length_match", "enabled": true,
     "params": {"groups": [{"name": "bus", "net_patterns": ["BUS*"], "tolerance_mm": 0.2}]}},
    {"id": "cl", "stage": "cleanup_hygiene", "enabled": true,
     "params": {"cleanup": true, "via_reduce": true, "teardrops": true}},
    {"id": "vf", "stage": "verify", "enabled": true}
  ]
})json");

    fs::create_directories(d.path / "t1");
    fs::create_directories(d.path / "t4");
    const std::string ses1 = (d.path / "t1" / "routed.ses").string();
    const std::string pcb1 = (d.path / "t1" / "routed.kicad_pcb").string();
    const std::string rep1 = (d.path / "t1" / "report.json").string();
    const std::string ses4 = (d.path / "t4" / "routed.ses").string();
    const std::string pcb4 = (d.path / "t4" / "routed.kicad_pcb").string();
    const std::string rep4 = (d.path / "t4" / "report.json").string();

    const Run r1 = cli({"--input", dsn_in, "--output", ses1, "--pcb-in", pcb_in, "--pcb-out", pcb1,
                        "--plan", full_plan, "--plan-report", rep1, "--threads", "1"});
    INFO(r1.out);
    INFO(r1.err);
    REQUIRE(r1.code == kExitOk);
    const Run r4 = cli({"--input", dsn_in, "--output", ses4, "--pcb-in", pcb_in, "--pcb-out", pcb4,
                        "--plan", full_plan, "--plan-report", rep4, "--threads", "4"});
    INFO(r4.out);
    INFO(r4.err);
    REQUIRE(r4.code == kExitOk);

    // Replay across thread counts produces identical session and PCB copper.
    const std::string ses1_bytes = read_file(ses1);
    const std::string pcb1_bytes = read_file(pcb1);
    CHECK(ses1_bytes == read_file(ses4));
    CHECK(pcb1_bytes == read_file(pcb4));

    // Report records every native stage cleanly.
    const std::string rep1_json = read_file(rep1);
    CHECK_THAT(rep1_json, ContainsSubstring(R"("verdict": "complete-clean")"));
    CHECK_THAT(rep1_json, ContainsSubstring(R"("stages_rolled_back": 0)"));
    CHECK_THAT(rep1_json, ContainsSubstring("escape_lanes=on"));
    CHECK_THAT(rep1_json, ContainsSubstring("USB tuned"));
    CHECK_THAT(rep1_json, ContainsSubstring("bus meanders=1"));
    CHECK_THAT(rep1_json, ContainsSubstring("via reduction ran in the route stage"));
    CHECK_THAT(rep1_json, ContainsSubstring("teardrops=2"));

    // Native PCB holds tuned pair metadata, length-match metadata, and teardrops.
    CHECK_THAT(pcb1_bytes, ContainsSubstring("hyperroute.tuned_skew_spans"));
    CHECK_THAT(pcb1_bytes, ContainsSubstring("hyperroute.length_matched_nets"));
    CHECK_THAT(pcb1_bytes, ContainsSubstring("(type padvia)"));
    const auto routed = read_kicad_pcb(pcb1_bytes);
    for (const auto& z : routed.zones)
        if (z.name == "$teardrop_padvia$") CHECK(z.net_name == "SIG");

    // A shape that the outline reader cannot use gives one warning and a note for each stage. It does not
    // change the return code or the copper.
    {
        CHECK(r1.err.find("Edge.Cuts") == std::string::npos);
        CHECK(rep1_json.find("Edge.Cuts") == std::string::npos);
        std::string text = pcb_text;
        text.insert(text.find("\t(gr_rect "), kOpenArc);
        fs::create_directories(d.path / "bad");
        const std::string broken = d.file("broken.kicad_pcb", text);
        d.file("broken.kicad_pro", pro_text);
        const Run r = cli({"--input", dsn_in, "--output", d.at("bad/routed.ses"), "--pcb-in", broken, "--pcb-out",
                           d.at("broken-out.kicad_pcb"), "--plan", full_plan, "--plan-report", d.at("broken.json"),
                           "--threads", "1"});
        INFO(r.err);
        CHECK(r.code == kExitOk);
        CHECK(outline_warnings(r) == 1);
        CHECK(read_file(d.at("bad/routed.ses")) == ses1_bytes);
        const std::string notes = read_file(d.at("broken.json"));
        for (const auto* stage : {"USB tuned; ", "bus meanders=1 ; ", "junctions=10; "})
            CHECK_THAT(notes, ContainsSubstring(stage + kOutlineMessage));
        // The same for teardrops after a route without a plan.
        const Run drops = cli({"--input", dsn_in, "--output", d.at("bad/drops.ses"), "--pcb-in", broken, "--pcb-out",
                               d.at("drops-out.kicad_pcb"), "--add-teardrops", "--threads", "1"});
        INFO(drops.err);
        CHECK(outline_warnings(drops) == 1);
    }

    // Session copper connects every net with zero verifier violations.
    {
        Board check_board = read_dsn(dsn_text);
        const InitialSessionStats stats = apply_initial_session(check_board, read_ses(ses1_bytes));
        CHECK(stats.wires_invalid == 0);
        CHECK(stats.vias_invalid == 0);
        RouteResult empty_res;
        empty_res.nets.resize(check_board.nets.size());
        for (int ni = 0; ni < static_cast<int>(check_board.nets.size()); ++ni) {
            if (check_board.nets[ni].pads.size() < 2) continue;
            CHECK(krtest::copper_connected(check_board, empty_res, ni, /*existing=*/true));
        }
        CHECK(verify_routes(check_board, empty_res, RouterOptions{}).empty());
    }

    // A failed middle stage rolls back atomically, preserves earlier accepted copper, and skips later stages.
    const std::string fail_mid_plan = d.file("fail_mid.plan.json", R"json({
  "schema_version": 1,
  "fail_fast": true,
  "stages": [
    {"id": "dp", "stage": "diff_pairs", "enabled": true,
     "params": {"mode": "lead_and_follow", "skew_budget_mm": 0.15}},
    {"id": "rt", "stage": "route", "enabled": true},
    {"id": "lm", "stage": "length_match", "enabled": true,
     "params": {"groups": [{"name": "missing", "net_patterns": ["NO_SUCH_NET"], "tolerance_mm": 0.2}]}},
    {"id": "cl", "stage": "cleanup_hygiene", "enabled": true, "params": {"cleanup": true, "teardrops": true}},
    {"id": "vf", "stage": "verify", "enabled": true}
  ]
})json");
    const std::string fses = d.at("fail.ses");
    const std::string fpcb = d.at("fail.kicad_pcb");
    const std::string frep = d.at("fail.report.json");
    const Run rfail = cli({"--input", dsn_in, "--output", fses, "--pcb-in", pcb_in, "--pcb-out", fpcb,
                           "--plan", fail_mid_plan, "--plan-report", frep, "--threads", "1"});
    INFO(rfail.err);
    CHECK(rfail.code == kExitPartial);
    const std::string frep_json = read_file(frep);
    CHECK_THAT(frep_json, ContainsSubstring(R"("verdict": "incomplete")"));
    CHECK_THAT(frep_json, ContainsSubstring(R"("stages_rolled_back": 1)"));
    CHECK_THAT(frep_json, ContainsSubstring(R"("stages_skipped": 2)"));
    CHECK_THAT(frep_json, ContainsSubstring("lead_and_follow, pairs=1/1, USB tuned"));
    const std::string fpcb_bytes = read_file(fpcb);
    CHECK_THAT(fpcb_bytes, ContainsSubstring("hyperroute.tuned_skew_spans"));
    CHECK(fpcb_bytes.find("hyperroute.length_matched_nets") == std::string::npos);
    CHECK(fpcb_bytes.find("(teardrops ") == std::string::npos);
    {
        Board check_board = read_dsn(dsn_text);
        const InitialSessionStats stats = apply_initial_session(check_board, read_ses_file(fses));
        CHECK(stats.wires_invalid == 0);
        RouteResult empty_res;
        empty_res.nets.resize(check_board.nets.size());
        for (int ni = 0; ni < static_cast<int>(check_board.nets.size()); ++ni) {
            if (check_board.nets[ni].pads.size() < 2) continue;
            CHECK(krtest::copper_connected(check_board, empty_res, ni, /*existing=*/true));
        }
        CHECK(verify_routes(check_board, empty_res, RouterOptions{}).empty());
    }

    // Incompatible CLI switches with a native plan fail before touching outputs.
    const std::string guarded_ses = d.file("guarded.ses", "keep ses");
    const std::string guarded_pcb = d.file("guarded.kicad_pcb", "keep pcb");
    const Run rbad = cli({"--input", dsn_in, "--output", guarded_ses, "--pcb-in", pcb_in, "--pcb-out", guarded_pcb,
                          "--plan", full_plan, "--auto-planes"});
    CHECK(rbad.code == kExitUsage);
    CHECK_THAT(rbad.err, ContainsSubstring("Native stages cannot use"));
    CHECK(read_file(guarded_ses) == "keep ses");
    CHECK(read_file(guarded_pcb) == "keep pcb");

    // Item 369: --checkpoint is accepted for a native plan and writes a verifiable checkpoint.
    const std::string ck_ses = d.at("ckpt/routed.ses");
    const std::string ck_pcb = d.at("ckpt/routed.kicad_pcb");
    fs::create_directories(d.path / "ckpt");
    const Run rck = cli({"--input", dsn_in, "--output", ck_ses, "--pcb-in", pcb_in, "--pcb-out", ck_pcb, "--plan",
                         full_plan, "--checkpoint", "--threads", "1"});
    INFO(rck.err);
    CHECK(rck.code == kExitOk);
    CHECK(read_file(ck_pcb) == pcb1_bytes);
    CHECK(read_file(ck_ses) == ses1_bytes);
    CHECK(fs::exists(ck_pcb + ".checkpoint.json"));
}

TEST_CASE("cli: item 72 --autoroute, --plan, --save-plan, --plan-report", "[cli][plan]") {
    TempDir d;
    const std::string dsn = d.file("board.dsn", good_dsn());
    const std::string ses = d.at("board.ses");
    const std::string tpl = d.at("template.plan.json");
    const std::string tpl_copy = d.at("copy.plan.json");
    const std::string prep = d.at("plan_report.json");

    // 1. Standalone --save-plan without --input exports a schema_version=1 template plan.
    Run r_save = cli({"--save-plan", tpl, "--auto-planes", "--escape-planner", "--wide-batch", "--no-incremental",
                      "--drop-dangling", "--threads", "2", "--max-iterations", "15"});
    INFO(r_save.err);
    CHECK(r_save.code == kExitOk);
    CHECK_THAT(r_save.out, ContainsSubstring("saved routing plan"));
    REQUIRE(fs::exists(tpl));
    const std::string tpl_text = read_file(tpl);
    CHECK_THAT(tpl_text, ContainsSubstring("\"schema_version\": 1"));
    CHECK_THAT(tpl_text, ContainsSubstring("\"stage\": \"auto_planes\""));
    CHECK_THAT(tpl_text, ContainsSubstring("\"stage\": \"route\""));
    CHECK_THAT(tpl_text, ContainsSubstring("\"stage\": \"verify\""));

    // 2. Standalone --plan IN --save-plan OUT validates and re-serializes atomically.
    Run r_resave = cli({"--plan", tpl, "--save-plan", tpl_copy});
    INFO(r_resave.err);
    CHECK(r_resave.code == kExitOk);
    CHECK(read_file(tpl_copy) == tpl_text);

    // 3. --autoroute + --plan-report + --save-plan during routing.
    const std::string active_saved = d.at("active.plan.json");
    Run r_auto = cli({"--input", dsn, "--output", ses, "--autoroute", "--plan-report", prep, "--save-plan",
                      active_saved, "--threads", "1"});
    INFO(r_auto.out);
    INFO(r_auto.err);
    CHECK(r_auto.code == kExitOk);
    CHECK_THAT(r_auto.out, ContainsSubstring("verdict=complete-clean"));
    REQUIRE(fs::exists(ses));
    REQUIRE(fs::exists(prep));
    REQUIRE(fs::exists(active_saved));
    CHECK_THAT(read_file(prep), ContainsSubstring("\"verdict\": \"complete-clean\""));

    // 4. Replay saved plan via --plan FILE.
    const std::string ses_first = read_file(ses);
    const std::string prep2 = d.at("plan_report2.json");
    Run r_replay = cli({"--input", dsn, "--output", ses, "--plan", active_saved, "--plan-report", prep2, "--threads",
                        "2"});
    INFO(r_replay.err);
    CHECK(r_replay.code == kExitOk);
    CHECK_THAT(read_file(prep2), ContainsSubstring("\"verdict\": \"complete-clean\""));
    CHECK(read_file(ses) == ses_first);

    // 5. Incomplete board under --autoroute exits kExitPartial (2).
    krtest::BoardSpec inc;
    inc.comps = {{"TP1", "A", 3000, 5000}, {"TP1", "B", 17000, 5000}};
    inc.nets = {{"N", {"A-1", "B-1"}}};
    inc.extra_structure =
        "    (keepout \"\" (circle F.Cu 2400 17000 5000))\n    (keepout \"\" (circle B.Cu 2400 17000 5000))\n";
    const std::string inc_dsn = d.file("inc.dsn", krtest::make_dsn(inc));
    const std::string inc_prep = d.at("inc_prep.json");
    Run r_inc = cli({"--input", inc_dsn, "--output", d.at("inc.ses"), "--autoroute", "--plan-report", inc_prep,
                     "--edge-clearance-um", "300"});
    CHECK(r_inc.code == kExitPartial);
    CHECK_THAT(read_file(inc_prep), ContainsSubstring("\"verdict\": \"incomplete\""));

    // 6. Strict unknown-key rejection reports exact JSON path and fails non-zero without writing.
    const std::string bad_plan = d.file(
        "bad.plan.json",
        R"({"schema_version": 1, "stages": [{"id": "route", "stage": "route", "params": {"unknown_opt": 1}}]})");
    const std::string never_ses = d.at("never.ses");
    Run r_bad = cli({"--input", dsn, "--output", never_ses, "--plan", bad_plan});
    CHECK(r_bad.code == kExitUsage);
    CHECK_THAT(r_bad.err, ContainsSubstring("stages[0].params.unknown_opt"));
    CHECK_FALSE(fs::exists(never_ses));
    Run r_bad_save = cli({"--plan", bad_plan, "--save-plan", d.at("never.json")});
    CHECK(r_bad_save.code == kExitUsage);
    CHECK_THAT(r_bad_save.err, ContainsSubstring("stages[0].params.unknown_opt"));

    // Native stage without --pcb-in and --pcb-out fails cleanly before writing.
    const std::string native_req_plan = d.file(
        "native_req.plan.json",
        R"({"schema_version": 1, "stages": [{"id": "dp", "stage": "diff_pairs", "enabled": true}]})");
    Run r_native_req = cli({"--input", dsn, "--output", never_ses, "--plan", native_req_plan});
    CHECK(r_native_req.code == kExitUsage);
    CHECK_THAT(r_native_req.err, ContainsSubstring("--pcb-in"));
    CHECK_THAT(r_native_req.err, ContainsSubstring("--pcb-out"));
    CHECK_FALSE(fs::exists(never_ses));

    // Unsupported enabled stage (zone refill without a backend) fails plan validation before writing.
    const std::string uncap_plan = d.file(
        "uncap.plan.json",
        R"({"schema_version": 1, "stages": [{"id": "vf", "stage": "verify", "enabled": true, "params": {"refill_zones": true}}]})");
    Run r_uncap = cli({"--input", dsn, "--output", never_ses, "--plan", uncap_plan});
    CHECK(r_uncap.code == kExitUsage);
    CHECK_THAT(r_uncap.err, ContainsSubstring("plan validation"));
    CHECK_THAT(r_uncap.err, ContainsSubstring("refill_zones"));
    CHECK_FALSE(fs::exists(never_ses));

    // 7. Usage errors and alias guards.
    CHECK(cli({"--plan"}).code == kExitUsage);
    CHECK(cli({"--save-plan"}).code == kExitUsage);
    CHECK(cli({"--plan-report"}).code == kExitUsage);
    CHECK(cli({"--save-plan", tpl, "--plan-report", prep}).code == kExitUsage);
    CHECK(cli({"--plan", tpl, "--save-plan", tpl}).code == kExitUsage);
    CHECK(cli({"--plan", d.at("missing.plan.json"), "--save-plan", d.at("o.json")}).code == kExitError);
    CHECK(cli({"--input", dsn, "--output", ses, "--plan", d.at("missing.plan.json")}).code == kExitError);
    CHECK(cli({"--input", dsn, "--output", ses, "--plan-report", prep}).code == kExitUsage);
    CHECK(cli({"--input", dsn, "--output", ses, "--autoroute", "--plan-report", dsn}).code == kExitUsage);
    CHECK(cli({"--input", dsn, "--output", ses, "--autoroute", "--plan-report", ses}).code == kExitUsage);
    CHECK(cli({"--input", dsn, "--output", ses, "--autoroute", "--save-plan", dsn}).code == kExitUsage);
    CHECK(cli({"--input", dsn, "--output", ses, "--autoroute", "--save-plan", prep, "--plan-report", prep}).code ==
          kExitUsage);
    CHECK(cli({"--input", dsn, "--output", active_saved, "--plan", active_saved}).code == kExitUsage);
    const std::string ses_plan = d.file("alias.ses", tpl_text);
    CHECK(cli({"--input", dsn, "--output", ses_plan, "--plan", ses_plan}).code == kExitUsage);
}

TEST_CASE("cli: item 70 --bus-corridors, --guide-layer, --guide-mode, --qfn-escape and --allow-partial-vias",
          "[cli][bus]") {
    TempDir d;
    krtest::BoardSpec s;
    s.w = 20000;
    s.h = 14000;
    s.layers = 2;
    for (int i = 0; i < 4; ++i) {
        const double y = 3000 + i * 2400;
        s.comps.push_back({"TP1", "L" + std::to_string(i), 3000, y});
        s.comps.push_back({"TP1", "R" + std::to_string(i), 17000, y});
        s.nets.push_back({"D" + std::to_string(i), {"L" + std::to_string(i) + "-1", "R" + std::to_string(i) + "-1"}});
    }
    const std::string dsn = d.file("bus.dsn", krtest::make_dsn(s));
    const std::string pcb = d.file("bus.kicad_pcb", make_cli_bus_guide_pcb());
    const std::string ses = d.at("bus.ses");
    const std::string rep = d.at("bus_report.json");

    // 1. --bus-corridors + --guide-layer + --guide-mode soft + --qfn-escape + --allow-partial-vias.
    Run r_soft = cli({"--input", dsn, "--output", ses, "--pcb-in", pcb, "--bus-corridors", "--guide-layer",
                      "User.Drawings", "--guide-mode", "soft", "--qfn-escape", "--allow-partial-vias", "--report", rep,
                      "--edge-clearance-um", "300"});
    INFO(r_soft.err);
    CHECK(r_soft.code == kExitOk);
    const std::string report_text = read_file(rep);
    CHECK_THAT(report_text, ContainsSubstring("\"bus_clusters_planned\": 1"));
    CHECK_THAT(report_text, ContainsSubstring("\"bus_nets_guided\": 4"));
    CHECK_THAT(report_text, ContainsSubstring("\"guide_polylines_applied\": 1"));
    CHECK_THAT(report_text, ContainsSubstring("\"bus_stub_layer_swaps\": "));

    // 2. --guide-mode hard works cleanly.
    Run r_hard = cli({"--input", dsn, "--output", d.at("bus_hard.ses"), "--pcb-in", pcb, "--bus-corridors",
                      "--guide-layer", "Dwgs.User", "--guide-mode", "hard", "--edge-clearance-um", "300"});
    INFO(r_hard.err);
    CHECK(r_hard.code == kExitOk);

    // 3. Usage errors.
    CHECK(cli({"--guide-layer"}).code == kExitUsage);
    CHECK(cli({"--guide-layer", "F.Cu"}).code == kExitUsage);
    CHECK(cli({"--guide-mode"}).code == kExitUsage);
    CHECK(cli({"--guide-mode", "strict"}).code == kExitUsage);
    Run r_no_pcb = cli({"--input", dsn, "--output", ses, "--guide-layer", "User.Drawings"});
    CHECK(r_no_pcb.code == kExitUsage);
    CHECK_THAT(r_no_pcb.err, ContainsSubstring("--guide-layer requires --pcb-in"));
}

TEST_CASE("cli: item 120 live detour retry improves a flagged route deterministically", "[cli][item120]") {
    TempDir d;
    krtest::BoardSpec s;
    s.w = 20000;
    s.h = 16000;
    s.layers = 2;
    s.width = 200;
    s.clearance = 200;
    // Four anchor pads align the 100 um grid to integer millimetres; SIG pads sit 50 um off the grid.
    s.comps = {{"SMD1", "R1", 2000, 1000}, {"SMD1", "R2", 4000, 1000},
               {"SMD1", "R3", 14000, 1000}, {"SMD1", "R4", 16000, 1000},
               {"SMD1", "J1", 4000, 3050}, {"SMD1", "J2", 10000, 3050}};
    s.nets = {{"SIG", {"J1-1", "J2-1"}}, {"REF1", {"R1-1", "R2-1"}}, {"REF2", {"R3-1", "R4-1"}}};
    // F.Cu keepouts leave a 660 um exact slot centred on y = 3050 um (330 um > 305 um clearance),
    // while grid lines at 3000 and 3100 um sit 280 um from the keepouts. B.Cu keepout forces a long detour.
    s.extra_structure =
        "    (keepout \"\" (polygon F.Cu 0  6200 200  7800 200  7800 2720  6200 2720))\n"
        "    (keepout \"\" (polygon F.Cu 0  6200 3380  7800 3380  7800 15800  6200 15800))\n"
        "    (keepout \"\" (polygon B.Cu 0  6200 200  7800 200  7800 13500  6200 13500))\n";
    const std::string dsn_text = krtest::make_dsn(s);
    const std::string dsn = d.file("detour_live.dsn", dsn_text);

    auto run_arm = [&](const std::string& sub, const std::string& threads, bool retry) {
        const fs::path dir = d.path / sub;
        fs::create_directories(dir);
        const std::string ses = (dir / "out.ses").string();
        const std::string rep = (dir / "out.json").string();
        std::vector<std::string> args{"--input", dsn, "--output", ses, "--report", rep, "--threads", threads};
        if (retry) args.push_back("--detour-retry");
        Run r = cli(args);
        INFO(r.err);
        REQUIRE(r.code == kExitOk);
        return std::tuple{r, read_file(ses), read_file(rep)};
    };

    const auto [def1_run, def1_ses, def1_rep] = run_arm("def1", "1", false);
    const auto [def4_run, def4_ses, def4_rep] = run_arm("def4", "4", false);
    CHECK(def1_ses == def4_ses);
    CHECK_THAT(def1_rep, ContainsSubstring("\"net\": \"SIG\""));
    CHECK_THAT(def1_rep, ContainsSubstring("\"vias\": 2, \"flagged\": true"));

    const auto [ret1_run, ret1_ses, ret1_rep] = run_arm("ret1", "1", true);
    const auto [ret4_run, ret4_ses, ret4_rep] = run_arm("ret4", "4", true);
    CHECK(ret1_ses == ret4_ses);
    CHECK(ret1_ses != def1_ses);
    CHECK_THAT(ret1_run.err, ContainsSubstring("detour retry improved SIG"));
    CHECK_THAT(ret1_rep, ContainsSubstring("\"net\": \"SIG\", \"from\": \"J1-1\", \"to\": \"J2-1\", "
                                           "\"from_index\": 0, \"to_index\": 1, \"airline_mm\": 6, "
                                           "\"routed_mm\": 6, \"ratio\": 1, \"vias\": 0, \"flagged\": false"));
    const auto extract_detours = [](const std::string& report) {
        const std::size_t pos = report.find("\"detours\":");
        REQUIRE(pos != std::string::npos);
        const std::size_t end = report.find("\n  \"removed_copper\":", pos);
        REQUIRE(end != std::string::npos);
        return report.substr(pos, end - pos);
    };
    CHECK(extract_detours(def1_rep) == extract_detours(def4_rep));
    CHECK(extract_detours(ret1_rep) == extract_detours(ret4_rep));

    // Verify exact copper connectivity and zero violations on both arms via route_board and read_ses.
    for (bool retry : {false, true}) {
        const Board board = read_dsn(dsn_text);
        RouterOptions opt;
        opt.threads = 1;
        opt.detour_retry = retry;
        const RouteResult res = route_board(board, opt);
        REQUIRE(verify_routes(board, res, opt).empty());
        for (int ni = 0; ni < static_cast<int>(board.nets.size()); ++ni)
            CHECK(krtest::copper_connected(board, res, ni));
        const auto sig_rows = connection_detours(board, res, 0, opt);
        REQUIRE(sig_rows.size() == 1);
        if (!retry) {
            CHECK(sig_rows[0].flagged);
            CHECK(sig_rows[0].vias == 2);
            CHECK(sig_rows[0].ratio.value() > 3.0);
        } else {
            CHECK_FALSE(sig_rows[0].flagged);
            CHECK(sig_rows[0].vias == 0);
            CHECK(sig_rows[0].routed_mm == 6.0);
            CHECK(sig_rows[0].ratio == 1.0);
        }
        Board check_board = read_dsn(dsn_text);
        const auto ses_data = read_ses(retry ? ret1_ses : def1_ses);
        const auto stats = apply_initial_session(check_board, ses_data, opt);
        CHECK(stats.wires_invalid == 0);
        CHECK(stats.vias_invalid == 0);
        CHECK(stats.wires_loaded > 0);
    }
}

namespace {
const std::string check_board = R"((kicad_pcb (version 20260101)
  (layers (0 "F.Cu" signal) (2 "B.Cu" signal))
  (net 1 "GND")
  (gr_rect (start 0 0) (end 20 20) (layer "Edge.Cuts"))
  (footprint "Test:R" (layer "F.Cu") (at 5 5) (property "Reference" "R1")
    (fp_rect (start -1 -1) (end 1 1) (layer "F.CrtYd"))
    (pad "1" thru_hole circle (at 0 0) (size 1 1) (drill 0.4) (layers "*.Cu") (net 1 "GND")))))";

std::string change(std::string board, const std::string& from, const std::string& to) {
    return board.replace(board.find(from), from.size(), to);
}

detail::JsonValue check_json(const std::string& text) {
    detail::JsonValue result;
    std::string error;
    INFO(text);
    REQUIRE(detail::StrictJsonParser(text).parse(result, error));
    return result;
}
}  // namespace

TEST_CASE("cli: unknown names also give a structured input error", "[cli][item104][name_hint]") {
    TempDir d;
    const auto report = d.at("error.json");
    const auto plan = d.file("plan.json", R"({"zone_familie":[]})");
    const auto fp = d.file("floor.json", R"({"schema_version":1,"part_rule":[]})");
    const auto board = d.file("board.kicad_pcb", native_board);
    const auto dc = d.file("dc.json", R"({"schema_version":1,"cases":[{"name":"case1","net":"DP_P",
        "reference":{"ref":"U1","pin":"1"},"terminals":[{"ref":"U2","pin":"1","current_a":-0.1,"v_mni":1}]}]})");
    auto check = [&](std::vector<std::string> args, const std::string& object, const std::string& hint,
                     int code = kExitUsage) {
        CAPTURE(args);
        d.file("error.json", "previous");
        const auto r = cli(args);
        INFO(r.err);
        REQUIRE(r.code == code);
        CHECK(r.out.empty());
        CHECK(r.err.find('\n') == r.err.size() - 1);
        const auto doc = check_json(read_file(report)).obj_val;
        CHECK_FALSE(doc.at("ok").bool_val);
        CHECK(doc.at("code").str_val == "input.invalid");
        CHECK(doc.at("object").str_val == object);
        CHECK_THAT(doc.at("message").str_val, ContainsSubstring("Did you mean '" + hint + "'?"));
        CHECK_THAT(r.err, ContainsSubstring(doc.at("message").str_val));
        CHECK(doc.at("completed_outputs").arr_val.empty());
    };
    check({"--neckdown-um", "100", "--plane-fanout-um", "250", "--auto-stitch", "--power-width-fallback",
           "--layer-direction-cost", "1", "--repair-bar-locked", "--verbose", "--threds", "2", "--report", report},
          "--threds", "--threads");
    check({"--report", report, "--prefligth"}, "--prefligth", "--preflight");
    check({"--plan", plan, "--report", report}, plan, "zone_families");
    check({"--plan", plan, "--save-plan", d.at("copy.json"), "--report", report}, plan, "zone_families");
    check({"--pcb-in", board, "--floorplan", fp, "--report", report}, fp, "part_rules");
    check({"--pcb-in", board, "--dc-cases", dc, "--report", report}, dc, "v_min", kExitSimulationFailed);

    const auto companion = d.file("board.kicad_pro", "project");
    for (const auto& path : {plan, board, companion}) {
        const auto before = read_file(path);
        CHECK(cli({"--threds", "--report", path, "--input", board, "--plan", plan}).code == kExitUsage);
        CHECK(read_file(path) == before);
    }
    CHECK(cli({"--threds", "--report", board, "--report", report}).code == kExitUsage);
    CHECK(cli({"--skip-net", "--report", board}).code == kExitUsage);
    CHECK(read_file(board) == native_board);
}

TEST_CASE("cli: doctor JSON and text give the same facts in the same order", "[cli][doctor]") {
    const auto json = cli({"--doctor=json"});
    REQUIRE(json.code == kExitOk);
    CHECK(json.err.empty());
    CHECK(cli({"--doctor=json"}).out == json.out);
    const auto root = check_json(json.out);
    CHECK(root.obj_val.at("schema_version").num_val == 1);
    std::ostringstream text;
    for (const auto& entry : root.obj_val.at("checks").arr_val) {
        const auto& fields = entry.obj_val;
        CHECK(fields.size() == 3);
        text << fields.at("status").str_val << ' ' << fields.at("capability").str_val
             << ' ' << fields.at("reason").str_val << '\n';
    }
    CHECK(text.str() == cli({"--doctor"}).out);
    CHECK_THAT(text.str(), ContainsSubstring("HyperRoute " KR_VERSION " (" KR_BUILD_COMMIT ")"));
    CHECK_THAT(text.str(), ContainsSubstring("10.0.9"));
}

TEST_CASE("cli: each input fault has one stable code", "[cli][item104]") {
    const std::string pad = R"((pad "1" thru_hole circle (at 0 0) (size 1 1) (drill 0.4) (layers "*.Cu") (net 1 "GND")))";
    struct Case { std::string code, from, to; };
    for (const auto& c : std::vector<Case>{
             {"courtyard", "F.CrtYd", "F.SilkS"},
             {"annular", "drill 0.4", "drill 1"},
             {"pad-count", pad, ""},
             {"unconnected-pin", pad, change(pad, "(net 1 \"GND\")", "")},
             {"outline", "Edge.Cuts", "Dwgs.User"},
             {"parity", pad, change(pad, "GND", "VCC")},
             {"stack", "(2 \"B.Cu\" signal)", ""},
             {"utilisation", "(end 20 20)", "(end 1 1)"},
             {"rules", "Test:R", "Test:R"}}) {
        CAPTURE(c.code);
        TempDir d;
        const auto board = change(check_board, c.from, c.to);
        const auto input = d.file("a.kicad_pcb", board);
        if (c.code == "rules") d.file("a.kicad_dru", "(rule \"bad\" (constraint clearance (min BAD)))");
        const auto r = cli({"--preflight", "--input", input});
        INFO(r.err);
        REQUIRE(r.code == kExitError);
        const auto doc = check_json(r.out).obj_val;
        REQUIRE_FALSE(doc.at("ok").bool_val);
        REQUIRE(doc.at("completed_outputs").arr_val.empty());
        REQUIRE_FALSE(doc.at("input_revision").str_val.empty());
        const auto& faults = doc.at("faults").arr_val;
        REQUIRE(faults.size() == 1);
        CHECK(faults.front().obj_val.at("code").str_val == "preflight." + c.code);
        CHECK_FALSE(faults.front().obj_val.at("object").str_val.empty());
        CHECK_FALSE(faults.front().obj_val.at("message").str_val.empty());
        CHECK(read_file(input) == board);
    }
}

TEST_CASE("cli: preflight reports all faults and protects its inputs", "[cli][item104]") {
    TempDir d;
    auto board = change(change(check_board, "drill 0.4", "drill 2"), "F.CrtYd", "F.SilkS");
    const auto input = d.file("a.kicad_pcb", board);
    const auto report = d.at("report.json");
    const auto r = cli({"--input", input, "--preflight", "--report", report});
    REQUIRE(r.code == kExitError);
    CHECK(r.out.empty());
    const auto doc = check_json(read_file(report)).obj_val;
    REQUIRE(doc.at("faults").arr_val.size() == 2);
    CHECK_THAT(read_file(report), ContainsSubstring("preflight.courtyard"));
    CHECK_THAT(read_file(report), ContainsSubstring("preflight.annular"));
    CHECK(cli({"--input", input, "--preflight"}).out == read_file(report));
    for (const auto& path : {input, d.at("a.kicad_pro"), d.at("a.kicad_dru")})
        CHECK(cli({"--preflight", "--input", input, "--report", path}).code == kExitUsage);
    CHECK(cli({"--input", input, "--preflight", "--output", d.at("out.kicad_pcb")}).code == kExitUsage);
    CHECK_FALSE(fs::exists(d.at("out.kicad_pcb")));
    CHECK(read_file(input) == board);
}

TEST_CASE("cli: a clean preflight leaves normal routing unchanged", "[cli][item104]") {
    TempDir d;
    const auto pad = change(check_board, "(size 1 1)", "(size 1.6 1.6)");
    const auto part = pad.substr(pad.find("(footprint"), pad.size() - pad.find("(footprint") - 1);
    const auto pair = change(change(pad, "(end 20 20)", "(end 20 10)"), part,
                             part + "\n  " + change(change(part, "R1", "R2"), "(at 5 5)", "(at 15 5)"));
    const auto input = d.file("a.kicad_pcb", pair);
    krtest::BoardSpec spec;
    spec.comps = {{"TP1", "R1", 5000, 5000}, {"TP1", "R2", 15000, 5000}};
    spec.nets = {{"GND", {"R1-1", "R2-1"}}};
    const auto output = d.at("a.ses");
    const std::vector<std::string> route_args{"--input", d.file("a.dsn", krtest::make_dsn(spec)),
                                               "--output", output, "--pcb-in", input};
    REQUIRE(cli(route_args).code == kExitOk);
    const auto before = read_file(output);
    REQUIRE_FALSE(before.empty());
    const auto r = cli({"--input", input, "--preflight"});
    INFO(r.out);
    REQUIRE(r.code == kExitOk);
    const auto doc = check_json(r.out).obj_val;
    CHECK(doc.at("ok").bool_val);
    CHECK(doc.at("faults").arr_val.empty());
    CHECK(read_file(input) == pair);
    REQUIRE(cli(route_args).code == kExitOk);
    CHECK(read_file(output) == before);
}

TEST_CASE("cli: input errors identify the revision and leave no session", "[cli][item104]") {
    TempDir d;
    const auto report = d.file("error.json", "old report");
    const auto session = d.at("new.ses");
    const auto input = d.at("bad.dsn");
    const std::vector<std::string> args{"--input", input, "--output", session, "--report", report};
    const auto refusal = cli(args);
    REQUIRE(refusal.code == kExitError);
    CHECK_THAT(refusal.err, ContainsSubstring("input.read: https://github.com/lfarrand/hyperroute/blob/main/docs/troubleshooting/no-route.md"));
    CHECK(read_file(report).find("troubleshooting") == std::string::npos);
    const auto missing = check_json(read_file(report)).obj_val;
    CHECK(missing.at("code").str_val == "input.read");
    CHECK(missing.at("input_revision").kind == detail::JsonValue::Kind::Null);
    d.file("bad.dsn", "(");
    REQUIRE(cli(args).code == kExitError);
    const auto bad = check_json(read_file(report)).obj_val;
    CHECK(bad.at("code").str_val == "input.invalid");
    CHECK(bad.at("object").str_val == input);
    CHECK_FALSE(bad.at("input_revision").str_val.empty());
    CHECK(bad.at("completed_outputs").arr_val.empty());
    CHECK_FALSE(fs::exists(session));
    d.file("bad.dsn", "(broken");
    REQUIRE(cli(args).code == kExitError);
    CHECK(check_json(read_file(report)).obj_val.at("input_revision").str_val != bad.at("input_revision").str_val);

    const auto broken = d.file("broken.kicad_pcb", "(");
    REQUIRE(cli({"--preflight", "--input", broken, "--report", report}).code == kExitError);
    CHECK(check_json(read_file(report)).obj_val.at("code").str_val == "input.invalid");
    CHECK(cli({"--preflight", "--input", broken, "--self-check"}).code == kExitUsage);
    CHECK(cli({"--preflight", "--preflight", "--input", broken}).code == kExitUsage);
}

TEST_CASE("cli: preserve DSN eligibility faults before direct and planned routing", "[cli][item104][board_input]") {
    TempDir d;
    const auto input = d.file("rule.dsn", "(pcb demo (unit um) (structure (layer F.Cu (type signal)) "
                               "(boundary (rect pcb 0 0 20000 10000)) (rule (clearance 800 (type wire_via)))) "
                               "(network (net SIG)) (wiring ))");
    const auto report = d.at("error.json");
    const auto session = d.at("output.ses");
    for (bool plan : {false, true}) {
        CAPTURE(plan);
        d.file("error.json", "old");
        std::vector<std::string> args{"--input", input, "--output", session, "--report", report};
        if (plan) args.push_back("--autoroute");
        const auto result = cli(args);
        REQUIRE(result.code == kExitError);
        CHECK_THAT(result.err, ContainsSubstring("preflight.rules"));
        const auto fields = check_json(read_file(report)).obj_val;
        CHECK(fields.at("code").str_val == "preflight.rules");
        CHECK(fields.at("object").str_val == "wire_via");
        CHECK(fields.at("input_revision").str_val == "fnv1a64:202dd4e10fb3ceb6");
        CHECK(fields.at("completed_outputs").arr_val.empty());
        CHECK_FALSE(fs::exists(session));
    }
}

TEST_CASE("cli: board errors distinguish missing files from invalid bytes", "[cli][item104]") {
    TempDir d;
    const auto report = d.at("error.json");
    const auto missing = d.at("missing.kicad_pcb");
    const auto bad = d.file("bad.kicad_pcb", "(");
    const auto dsn = d.file("a.dsn", good_dsn());
    const auto session = d.at("a.ses");
    const auto output = d.at("output.kicad_pcb");
    auto check = [&](const std::string& path, bool missing_file) {
        const std::vector<std::vector<std::string>> cases = {
            {"--match-lengths", path},
            {"--input", path, "--inspect-diff-pair", "DATA"},
            {"--pcb-in", path, "--audit-board"},
            {"--pcb-in", path, "--place", "missing", "--pcb-out", output},
            {"--input", dsn, "--output", session, "--pcb-in", path},
        };
        for (auto args : cases) {
            CAPTURE(path, args);
            d.file("error.json", "old report");
            args.insert(args.end(), {"--report", report});
            const auto result = cli(args);
            INFO(result.err);
            REQUIRE(result.code == kExitError);
            const auto fields = check_json(read_file(report)).obj_val;
            CHECK(fields.at("code").str_val == (missing_file ? "input.read" : "input.invalid"));
            CHECK(fields.at("object").str_val == path);
            CHECK(fields.at("completed_outputs").arr_val.empty());
            if (missing_file || (args.front() == "--input" && args[1] == dsn)) {
                CHECK(fields.at("input_revision").kind == detail::JsonValue::Kind::Null);
            } else {
                CHECK(fields.at("input_revision").str_val == "fnv1a64:af63a54c86018f17");
            }
            CHECK_FALSE(fs::exists(output));
            CHECK_FALSE(fs::exists(session));
        }
    };
    check(missing, true);
    check(bad, false);
}

TEST_CASE("cli: report only the files that finished before a write failed", "[cli][item104]") {
    TempDir d;
    const auto input = d.file("a.dsn", good_dsn());
    const auto board = d.file("a.kicad_pcb", check_board);
    const auto report = d.at("error.json");
    const auto output = d.at("a.ses");
    const auto blocked = d.at("absent/out.kicad_pcb");
    const auto r = cli({"--input", input, "--output", output, "--pcb-in", board,
                        "--pcb-out", blocked, "--report", report});
    INFO(r.err);
    REQUIRE(r.code == kExitError);
    const auto doc = check_json(read_file(report)).obj_val;
    CHECK_FALSE(doc.at("ok").bool_val);
    CHECK(doc.at("code").str_val == "output.write");
    CHECK(doc.at("object").str_val == blocked);
    REQUIRE(doc.at("completed_outputs").arr_val.size() == 1);
    CHECK(doc.at("completed_outputs").arr_val.front().str_val == output);
    CHECK_FALSE(read_file(output).empty());
    CHECK_FALSE(fs::exists(blocked));
    CHECK(read_file(board) == check_board);
}

TEST_CASE("cli: resolve the via ring and collect independent companion faults", "[cli][item104]") {
    TempDir d;
    const auto board = d.file("a.kicad_pcb", check_board.substr(0, check_board.size() - 1) +
        R"((via (at 4 4) (size 0.6) (drill 0.4) (layers "F.Cu" "B.Cu") (net 1))))");
    const std::vector<std::string> args{"--input", board, "--preflight"};
    d.file("a.kicad_pro", R"({"board":{"design_settings":{"rules":{"min_via_annular_width":0.1}}}})");
    REQUIRE(cli(args).code == kExitOk);
    d.file("a.kicad_pro", R"({"board":{"design_settings":{"rules":{"min_via_annular_width":0.11}}}})");
    const auto small = cli(args);
    REQUIRE(small.code == kExitError);
    CHECK(check_json(small.out).obj_val.at("code").str_val == "preflight.annular");
    d.file("a.kicad_pro", "{");
    d.file("a.kicad_dru", "(rule");
    const auto bad = cli(args);
    REQUIRE(bad.code == kExitError);
    CHECK(check_json(bad.out).obj_val.at("faults").arr_val.size() == 2);
}

TEST_CASE("cli: an early failure report cannot replace an input or another output", "[cli][item104]") {
    TempDir d;
    const auto dsn = d.file("a.dsn", good_dsn());
    const auto board = d.file("a.kicad_pcb", check_board);
    const auto project = d.file("a.kicad_pro", "{}");
    const auto session = d.file("a.ses", "existing");
    for (const auto& path : {dsn, board, project, session}) {
        const auto before = read_file(path);
        CHECK(cli({"--input", dsn, "--output", session, "--pcb-in", board,
                   "--plan", d.at("missing.json"), "--report", path}).code == kExitUsage);
        CHECK(read_file(path) == before);
    }
}

TEST_CASE("cli: preflight accepts named nets and checks explicit stack order", "[cli][item104]") {
    TempDir d;
    const auto named = change(change(check_board, "(net 1 \"GND\")", ""), "(net 1 \"GND\")", "(net \"GND\")");
    const auto pcb = d.file("a.kicad_pcb", named);
    const std::vector<std::string> args{"--input", pcb, "--preflight"};
    REQUIRE(cli(args).code == kExitOk);
    const std::string setup = R"((setup (stackup (layer "B.Cu" (type "copper") (thickness 0.035))
                                                 (layer "F.Cu" (type "copper") (thickness 0.035)))))";
    d.file("a.kicad_pcb", change(named, "(gr_rect", setup + " (gr_rect"));
    const auto bad = cli(args);
    REQUIRE(bad.code == kExitError);
    CHECK(check_json(bad.out).obj_val.at("code").str_val == "preflight.stack");
    CHECK_THAT(bad.err, ContainsSubstring("docs/troubleshooting/rule-not-supported.md"));
    CHECK(bad.out.find("troubleshooting") == std::string::npos);
}

TEST_CASE("cli: report operating watts and refuse a conflicting alias", "[operating_power]") {
    TempDir d;
    const std::string pcb = R"((kicad_pcb (version 20241229) (generator "pcbnew")
        (layers (0 "F.Cu" signal) (2 "B.Cu" signal))
        (footprint "Resistor" (layer "F.Cu") (at 1 1) (property "Reference" "R1")
          (property "MPN" "A") (property "PowerDissipation" "500 mW") (property "FYTA_POWER" "0.5"))
        (footprint "Resistor" (layer "F.Cu") (at 2 2) (property "Reference" "R2")
          (property "MPN" "A") (property "PowerDissipation" "0 W"))))";
    const auto input = d.file("power.kicad_pcb", pcb);
    const auto r = cli({"--input", input, "--infer-currents"});
    INFO(r.err);
    REQUIRE(r.code == kExitOk);
    CHECK_THAT(r.out, ContainsSubstring("Power counts describe estimates"));
    CHECK_THAT(r.out, ContainsSubstring(R"("ref":"R1","source":"footprint","watts":0.5)"));
    CHECK_THAT(r.out, ContainsSubstring(R"("ref":"R2","source":"footprint","watts":0,)"));
    CHECK_THAT(r.out, ContainsSubstring(R"("text":"0.5","unit":"W","implicit_watts":true)"));
    std::string bad = pcb;
    bad.replace(bad.find("0.5"), 3, "0.4");
    const auto failed = cli({"--input", d.file("bad.kicad_pcb", bad), "--infer-currents"});
    CHECK(failed.code == kExitError);
    CHECK_THAT(failed.err, ContainsSubstring("R1: conflicting PowerDissipation '500 mW' and FYTA_POWER '0.4'"));
}

TEST_CASE("cli: --place-decoupling places a capacitor at its supply pin only when it is on", "[cli][item328]") {
    TempDir d;
    const std::string pcb = R"((kicad_pcb (version 20241229) (generator "pcbnew")
        (layers (0 "F.Cu" signal) (31 "B.Cu" signal) (39 "F.CrtYd" user) (44 "Edge.Cuts" user))
        (net 0 "") (net 1 "+3V3") (net 2 "GND") (net 3 "A") (net 4 "B")
        (gr_rect (start 0 0) (end 40 30) (stroke (width 0.1)) (layer "Edge.Cuts"))
        (footprint "SO4" (locked yes) (layer "F.Cu") (at 20 15)
          (property "Reference" "U1") (property "Value" "MCU")
          (fp_rect (start -3 -3) (end 3 3) (layer "F.CrtYd"))
          (pad "1" smd rect (at -2.2 -1.5) (size 1 0.6) (layers "F.Cu") (net 1 "+3V3"))
          (pad "2" smd rect (at -2.2 1.5) (size 1 0.6) (layers "F.Cu") (net 2 "GND"))
          (pad "3" smd rect (at 2.2 1.5) (size 1 0.6) (layers "F.Cu") (net 3 "A"))
          (pad "4" smd rect (at 2.2 -1.5) (size 1 0.6) (layers "F.Cu") (net 4 "B")))
        (footprint "Cap" (layer "F.Cu") (at 60 15)
          (property "Reference" "C1") (property "Value" "100nF")
          (fp_rect (start -1 -0.6) (end 1 0.6) (layer "F.CrtYd"))
          (pad "1" smd rect (at -0.5 0) (size 0.6 0.6) (layers "F.Cu") (net 1 "+3V3"))
          (pad "2" smd rect (at 0.5 0) (size 0.6 0.6) (layers "F.Cu") (net 2 "GND")))))";
    const auto input = d.file("decoupling.kicad_pcb", pcb);

    CHECK(cli({"--pcb-in", input, "--place-decoupling", "on"}).code == kExitUsage);
    CHECK(cli({"--pcb-in", input, "--place", "missing", "--place-decoupling"}).code == kExitUsage);
    const auto bad = cli({"--pcb-in", input, "--place", "missing", "--place-decoupling", "yes"});
    CHECK(bad.code == kExitUsage);
    CHECK_THAT(bad.err, ContainsSubstring("--place-decoupling must be on or off (got 'yes')"));

    const auto place = [&](const std::string& name, std::vector<std::string> extra) {
        std::vector<std::string> args{"--pcb-in", input, "--place", "missing", "--place-only", "--pcb-out",
                                      d.at(name + ".kicad_pcb"), "--place-report", d.at(name + ".json")};
        args.insert(args.end(), extra.begin(), extra.end());
        const auto r = cli(args);
        INFO(r.err);
        REQUIRE(r.code == kExitOk);
        return std::pair{read_file(d.at(name + ".kicad_pcb")), read_file(d.at(name + ".json"))};
    };
    const auto absent = place("absent", {});
    CHECK(place("fast", {"--placer-fast-legalize"}) == absent);
    CHECK(cli({"--pcb-in", input, "--placer-fast-legalize"}).code == kExitUsage);
    const auto off = place("off", {"--place-decoupling", "off"});
    const auto on = place("on", {"--place-decoupling", "on"});
    CHECK(absent == off);
    CHECK_THAT(off.second, !ContainsSubstring("\"decoupling\""));
    CHECK_THAT(on.second, ContainsSubstring("\"decoupling\""));
    CHECK_THAT(on.second, ContainsSubstring("\"met\":true"));

    // The options for the capacitors, the gap and the grid work together.
    const auto both = place("both", {"--place-decoupling", "on", "--place-gap-um", "600", "--place-grid-um", "25"});
    CHECK_THAT(both.second, ContainsSubstring("\"met\":true") && ContainsSubstring("\"gap_um\": 600") &&
                                ContainsSubstring("\"grid_um\": 25"));
    const auto alone = cli({"--pcb-in", input, "--place-gap-um", "600"});
    CHECK(alone.code == kExitUsage);
    for (const char* name : {"--place-decoupling", "--place-seed", "--place-gap-um", "--place-grid-um"}) {
        CHECK_THAT(alone.err, ContainsSubstring(name));
    }
}

TEST_CASE("cli: report the region gaps on the placed board", "[cli][item335]") {
    TempDir d;
    std::string pcb = R"((kicad_pcb (version 20241229) (generator "pcbnew")
        (layers (0 "F.Cu" signal) (31 "B.Cu" signal) (39 "F.CrtYd" user) (44 "Edge.Cuts" user))
        (gr_rect (start 0 0) (end 50 30) (stroke (width 0.1)) (layer "Edge.Cuts")))";
    for (int i = 0; i < 4; ++i) {
        pcb += "(footprint \"SO\" (layer \"F.Cu\") (at " + std::to_string(5 + i * 6) +
               " 10) (property \"Reference\" \"U" + std::to_string(i + 1) +
               "\") (fp_rect (start -1 -1) (end 1 1) (layer \"F.CrtYd\"))"
               " (pad \"1\" smd rect (at 0 0) (size 1 1) (layers \"F.Cu\")))";
    }
    const auto input = d.file("gap.kicad_pcb", pcb + ")");
    const std::string blocks = R"({"schema_version":1,"blocks":[{"name":"supply","domain":"power","refs":["U1","U2"]},
        {"name":"sense","domain":"analog","refs":["U3","U4"]}])";
    const auto fp = d.file("blocks.json", blocks + "}");
    const auto forced = d.file("forced.json", blocks +
        R"(,"keep_away":[{"block_a":"supply","block_b":"sense","min_distance_um":2500,"hard":false}]})");
    const auto place = [&](const std::string& plan, std::vector<std::string> extra) {
        std::vector<std::string> args{"--pcb-in", input, "--place", "missing", "--place-only", "--floorplan",
                                      plan, "--pcb-out", d.at("out.kicad_pcb"), "--place-report", d.at("out.json")};
        args.insert(args.end(), extra.begin(), extra.end());
        const auto res = cli(args);
        INFO(res.err);
        REQUIRE(res.code == kExitOk);
        return std::pair{read_file(d.at("out.kicad_pcb")), read_file(d.at("out.json"))};
    };
    const auto original = place(fp, {});
    CHECK_THAT(original.second, ContainsSubstring("\"source\":\"engineering_assumption\""));
    CHECK_THAT(original.second, ContainsSubstring("\"actual_mm\":4"));
    CHECK_THAT(original.second, ContainsSubstring("\"min_distance_um\": 5000"));
    const auto same = place(fp, {"--region-linear-analog-mm", "5"});
    CHECK(same.first == original.first);
    CHECK_THAT(same.second, ContainsSubstring("\"linear_analog\":{\"mm\":5,\"source\":\"option\"}"));
    const auto off = place(fp, {"--region-linear-analog-mm", "0", "--region-switching-clock-mm", "1.5",
                                "--region-switching-analog-mm", "7", "--region-digital-analog-mm", "2"});
    CHECK_THAT(off.second, ContainsSubstring("\"keep_away\": []"));
    CHECK_THAT(off.second, ContainsSubstring("\"actual_mm\":4"));
    CHECK_THAT(off.second, ContainsSubstring("\"switching_clock\":{\"mm\":1.5"));
    CHECK_THAT(off.second, ContainsSubstring("\"switching_analog\":{\"mm\":7"));
    CHECK_THAT(off.second, ContainsSubstring("\"digital_analog\":{\"mm\":2"));
    const auto stronger = place(forced, {"--region-linear-analog-mm", "10"});
    CHECK_THAT(stronger.second, ContainsSubstring("\"source\":\"floorplan\",\"minimum_mm\":2.5"));
    const auto manual = place(forced, {"--region-linear-analog-mm", "0"});
    CHECK_THAT(manual.second, ContainsSubstring("\"source\":\"floorplan\",\"minimum_mm\":2.5,\"actual_mm\":4"));
    CHECK_THAT(manual.second, ContainsSubstring("\"min_distance_um\": 2500"));
    for (const char* value : {"-1", "nan", "inf", "1001", "bad"}) {
        CHECK(cli({"--pcb-in", input, "--place", "all", "--region-linear-analog-mm", value}).code == kExitUsage);
    }
    CHECK(cli({"--pcb-in", input, "--region-linear-analog-mm", "4"}).code == kExitUsage);
    CHECK(cli({"--pcb-in", input, "--place", "all", "--place-weights", "uniform",
               "--region-switching-clock-mm", "4"}).code == kExitUsage);
}

TEST_CASE("cli: --place-only supports uniform and inferred weights and deterministic seeds", "[cli][item178][item300]") {
    TempDir d;
    const std::string pcb = R"((kicad_pcb (version 20241229) (generator "pcbnew")
        (layers (0 "F.Cu" signal) (2 "B.Cu" signal) (44 "Edge.Cuts" user) (39 "F.CrtYd" user))
        (net 0 "")
        (net 1 "SW")
        (net 2 "GND")
        (gr_rect (start 0 0) (end 40 30) (stroke (width 0.1)) (layer "Edge.Cuts"))
        (footprint "Inductor" (locked yes) (layer "F.Cu") (at 10 15)
          (property "Reference" "L1") (property "Value" "4.7uH")
          (fp_rect (start -2 -2) (end 2 2) (layer "F.CrtYd"))
          (pad "1" smd rect (at -1 0) (size 1 1) (layers "F.Cu") (net 1 "SW"))
          (pad "2" smd rect (at 1 0) (size 1 1) (layers "F.Cu") (net 2 "GND")))
        (footprint "Cap" (layer "F.Cu") (at 60 15)
          (property "Reference" "C1") (property "Value" "10uF")
          (fp_rect (start -1.5 -1.0) (end 1.5 1.0) (layer "F.CrtYd"))
          (pad "1" smd rect (at -0.8 0) (size 0.8 0.8) (layers "F.Cu") (net 1 "SW"))
          (pad "2" smd rect (at 0.8 0) (size 0.8 0.8) (layers "F.Cu") (net 2 "GND")))))";
    const auto input = d.file("place.kicad_pcb", pcb);
    const auto out_u1 = d.at("u1.kicad_pcb");
    const auto rep_u1 = d.at("u1.json");
    const auto out_u2 = d.at("u2.kicad_pcb");
    const auto rep_u2 = d.at("u2.json");
    const auto out_inf = d.at("inf.kicad_pcb");
    const auto rep_inf = d.at("inf.json");

    // Validation errors.
    CHECK(cli({"--pcb-in", input, "--place-only"}).code == kExitUsage);
    CHECK(cli({"--pcb-in", input, "--place", "missing", "--place-weights"}).code == kExitUsage);
    CHECK(cli({"--pcb-in", input, "--place", "missing", "--place-weights", "bogus"}).code == kExitUsage);
    CHECK(cli({"--pcb-in", input, "--place", "missing", "--place-seed", "0"}).code == kExitUsage);
    CHECK(cli({"--pcb-in", input, "--place", "missing", "--place-seed", "1.5"}).code == kExitUsage);
    CHECK(cli({"--pcb-in", input, "--place", "missing", "--place-only", "--place-weights", "uniform",
               "--floorplan-svg", d.at("bad.svg")}).code == kExitUsage);

    // Uniform weights, seed 2: repeatable byte-for-byte.
    const auto r_u1 = cli({"--pcb-in", input, "--place", "missing", "--place-only",
                           "--place-weights", "uniform", "--place-seed", "2",
                           "--pcb-out", out_u1, "--place-report", rep_u1});
    INFO(r_u1.err);
    REQUIRE(r_u1.code == kExitOk);
    CHECK_THAT(r_u1.out, ContainsSubstring("weights=uniform"));
    CHECK_THAT(r_u1.out, ContainsSubstring("seed=2"));

    const auto r_u2 = cli({"--pcb-in", input, "--place", "missing", "--place-only",
                           "--place-weights", "uniform", "--place-seed", "2",
                           "--pcb-out", out_u2, "--report", rep_u2});
    REQUIRE(r_u2.code == kExitOk);
    CHECK(read_file(out_u1) == read_file(out_u2));
    CHECK(read_file(rep_u1) == read_file(rep_u2));
    CHECK_THAT(read_file(rep_u1), ContainsSubstring("\"seed\": 2"));
    CHECK_THAT(read_file(rep_u1), ContainsSubstring("\"final_objective\":"));
    CHECK_THAT(read_file(rep_u1), ContainsSubstring("\"nets\":[\"SW\"]"));

    // Inferred weights, full placement, with floorplan SVG.
    const auto svg_inf = d.at("inf.svg");
    const auto r_inf = cli({"--pcb-in", input, "--place", "all", "--place-only",
                            "--place-weights", "inferred", "--place-seed", "1",
                            "--floorplan-svg", svg_inf, "--pcb-out", out_inf, "--place-report", rep_inf});
    INFO(r_inf.err);
    REQUIRE(r_inf.code == kExitOk);
    CHECK_THAT(r_inf.out, ContainsSubstring("weights=inferred"));
    CHECK_FALSE(read_file(svg_inf).empty());
    CHECK_THAT(read_file(rep_inf), ContainsSubstring("\"nets\":[\"SW\"]"));

    // Both nets have two pins. The GND span is 49,800 um and its inferred weight is 0.15.
    auto trial = [&](const std::string& mode) {
        const auto run = cli({"--pcb-in", input, "--place", "all", "--place-only", "--place-weights", mode,
                              "--pcb-out", out_inf, "--place-report", rep_inf});
        INFO(run.err);
        REQUIRE(run.code == kExitOk);
        CHECK_THAT(run.out, ContainsSubstring("weights=" + mode));
        return check_json(read_file(rep_inf)).obj_val.at("initial_weighted_hpwl_um").num_val;
    };
    const auto present = trial("inferred");
    CHECK(trial("equal") == 100000);
    CHECK(trial("half:ground_rail") == present - 3735);
    const auto replay = read_file(out_inf);
    CHECK(trial("half:ground_rail") == present - 3735);
    CHECK(read_file(out_inf) == replay);
    CHECK(trial("double:ground_rail") == present + 7470);
    CHECK(trial("half:clock_or_high_speed") == present);
    for (const auto* mode : {"half:", "double:unknown", "half:ground_rail:2", "zero:power_rail"}) {
        CHECK(cli({"--pcb-in", input, "--place", "all", "--place-only", "--place-weights", mode}).code == kExitUsage);
    }
    CHECK(cli({"--pcb-in", input, "--place", "all", "--place-weights", "equal"}).code == kExitUsage);

    // Infeasible floorplan returns input.invalid error.
    const auto bad_fp = d.file("bad_fp.json", R"({
        "schema_version": 1,
        "blocks": [{"name": "b1", "refs": ["L1"], "hard_fence_um": {"x0": 25000, "y0": -10000, "x1": 35000, "y1": -2000}}]
    })");
    const auto r_bad = cli({"--pcb-in", input, "--place", "missing", "--place-only", "--floorplan", bad_fp});
    CHECK(r_bad.code == kExitError);
    CHECK_THAT(r_bad.err, ContainsSubstring("placement:"));

    // Board without Edge.Cuts fails classification cleanly.
    const std::string no_edge = R"((kicad_pcb (version 20241229) (generator "pcbnew")
        (layers (0 "F.Cu" signal))
        (footprint "Cap" (layer "F.Cu") (at 60 15) (property "Reference" "C1")
          (pad "1" smd rect (at 0 0) (size 1 1) (layers "F.Cu")))))";
    CHECK(cli({"--pcb-in", d.file("no_edge.kicad_pcb", no_edge), "--place", "missing", "--place-only"}).code == kExitError);

    // Overfull board leaves part unplaced and returns kExitDrcFailed.
    const std::string tiny = R"((kicad_pcb (version 20241229) (generator "pcbnew")
        (layers (0 "F.Cu" signal) (39 "F.CrtYd" user) (44 "Edge.Cuts" user))
        (gr_rect (start 0 0) (end 4 4) (stroke (width 0.1)) (layer "Edge.Cuts"))
        (footprint "Huge" (layer "F.Cu") (at 30 10) (property "Reference" "U1")
          (fp_rect (start -10 -10) (end 10 10) (layer "F.CrtYd"))
          (pad "1" smd rect (at 0 0) (size 1 1) (layers "F.Cu")))))";
    const auto r_tiny = cli({"--pcb-in", d.file("tiny.kicad_pcb", tiny), "--place", "missing", "--place-only"});
    CHECK(r_tiny.code == kExitDrcFailed);
    CHECK_THAT(r_tiny.err, ContainsSubstring("place-only: U1: no legal position on the board with only the fixed parts"));

    // Unwritable output paths report output.write cleanly.
    CHECK(cli({"--pcb-in", input, "--place", "missing", "--place-only",
               "--pcb-out", d.at("absent/out.kicad_pcb")}).code == kExitError);
    CHECK(cli({"--pcb-in", input, "--place", "missing", "--place-only",
               "--place-report", d.at("absent/rep.json")}).code == kExitError);
    CHECK(cli({"--pcb-in", input, "--place", "missing", "--place-only",
               "--report", d.at("absent/rep2.json")}).code == kExitError);
}

TEST_CASE("what-if: keep excluded pads as obstacles and count only newly skipped nets", "[cli][item121][without_parts]") {
    krtest::BoardSpec s;
    s.comps = {{"SMD1", "A", 2000, 2000}, {"SMD1", "B", 18000, 2000}, {"OPTION", "C", 10000, 2000},
               {"SMD2", "D", 5000, 6000}, {"SMD2", "E", 15000, 6000}, {"SMD1", "F", 10000, 8000}};
    s.nets = {{"keep", {"A-1", "B-1", "C-1"}}, {"none", {"D-1", "E-1"}},
              {"one", {"D-2", "F-1"}}, {"single", {"E-2"}}};
    s.extra_library = R"((image OPTION (pin Rect[T]Pad_800x1000_um 1 0 0)
                              (keepout "" (rect F.Cu -500 2000 500 3000))))";
    auto board = read_dsn(krtest::make_dsn(s));
    REQUIRE(board.keepouts.size() == 1);
    REQUIRE(exclude_part_terminals(board, {"C", "D", "E"}) == 2);
    REQUIRE(board.keepouts.size() == 1);
    REQUIRE(board.pads.size() == 8);
    for (const auto& pad : board.pads)
        if (pad.ref == "C" || pad.ref == "D" || pad.ref == "E") CHECK(pad.net == -1);
    const int keep = board.net_index("keep");
    REQUIRE(board.nets.at(keep).pads.size() == 2);
    CHECK(board.nets.at(board.net_index("none")).pads.empty());
    CHECK(board.nets.at(board.net_index("one")).pads.size() == 1);
    RouterOptions options;
    options.threads = 1;
    const auto result = route_board(board, options);
    CHECK(result.connections == 1);
    CHECK(result.connections_routed == 1);
    CHECK(krtest::copper_connected(board, result, keep));
    CHECK(verify_routes(board, result, options).empty());

    options.threads = 4;
    const auto parallel = route_board(board, options);
    REQUIRE(verify_routes(board, parallel, options).empty());
    REQUIRE(krtest::copper_connected(board, parallel, keep));
    std::ostringstream serial_ses, parallel_ses;
    write_ses(serial_ses, board, result, "compare", "compare.dsn");
    write_ses(parallel_ses, board, parallel, "compare", "compare.dsn");
    CHECK(serial_ses.str() == parallel_ses.str());

    // This direct line would cross the excluded pad C on its former net.
    auto invalid = result;
    invalid.nets.at(keep).wires.push_back({0, 250, {{2000, 2000}, {18000, 2000}}});
    CHECK_FALSE(verify_routes(board, invalid, options).empty());
    invalid = result;
    invalid.nets.at(keep).wires.push_back({0, 250, {{8000, 4500}, {12000, 4500}}});
    CHECK_FALSE(verify_routes(board, invalid, options).empty());
}

TEST_CASE("what-if: compare a blocked optional net and a layer change", "[cli][item121][without_parts]") {
    TempDir d;
    krtest::BoardSpec s;
    s.comps = {{"SMD1", "A", 2000, 2000}, {"SMD1", "B", 7000, 2000},
               {"SMD1", "C", 2000, 5000}, {"SMD1", "D", 15000, 5000},
               {"SMD1", "E", 2000, 8000}, {"SMD1", "F", 7000, 8000, "back"}};
    s.nets = {{"keep", {"A-1", "B-1"}}, {"blocked", {"C-1", "D-1"}}, {"change", {"E-1", "F-1"}}};
    for (const auto* layer : {"F.Cu", "B.Cu"})
        s.extra_structure += std::string("    (keepout \"\" (polygon ") + layer +
                             " 0 9000 -100 11000 -100 11000 10100 9000 10100))\n";
    const auto original = krtest::make_dsn(s);
    const auto input = d.file("test.dsn", original);
    const std::string native = R"pcb((kicad_pcb (version 20260206) (generator "pcbnew")
      (layers (0 "F.Cu" signal) (2 "B.Cu" signal))
      (footprint "Test:A" (layer "F.Cu") (at 2 2) (property "Reference" "A") (property "DNP" "no"))
      (footprint "Test:D" (layer "F.Cu") (at 15 5) (property "Reference" "D") (attr smd dnp))
      (footprint "Test:F" (layer "B.Cu") (at 7 8) (property "Reference" "F") (property "dnp" "yes"))))pcb";
    const auto pcb = d.file("test.kicad_pcb", native);
    const auto report = d.at("compare.json");
    std::string text;
    SECTION("explicit references to stdout") {
        auto run = cli({"--input", input, "--without-parts", "F,D,D"});
        INFO(run.err);
        REQUIRE(run.code == kExitOk);
        text = run.out;
        CHECK_FALSE(fs::exists(report));
    }
    SECTION("DNP attribute and property to a file") {
        auto run = cli({"--without-dnp", "--pcb-in", pcb, "--input", input, "--report", report});
        INFO(run.err);
        REQUIRE(run.code == kExitOk);
        CHECK(run.out.empty());
        text = read_file(report);
    }
    SECTION("the union counts each part once") {
        auto run = cli({"--input", input, "--without-parts", "D", "--pcb-in", pcb, "--without-dnp"});
        INFO(run.err);
        REQUIRE(run.code == kExitOk);
        text = run.out;
    }
    detail::JsonValue doc;
    std::string why;
    INFO(text);
    REQUIRE(detail::StrictJsonParser(text).parse(doc, why));
    const auto& obj = doc.obj_val;
    CHECK(obj.at("mode").str_val == "what-if");
    const auto& refs = obj.at("excluded_parts").arr_val;
    REQUIRE(refs.size() == 2);
    CHECK(refs[0].str_val == "D");
    CHECK(refs[1].str_val == "F");
    CHECK(obj.at("nets_skipped_single_pad").num_val == 2);
    const auto number = [&](const char* run, const char* key) {
        const auto& value = obj.at(run).obj_val.at(key);
        REQUIRE(value.kind == detail::JsonValue::Kind::Number);
        return value.num_val;
    };
    CHECK(number("before", "connections") == 3);
    CHECK(number("before", "opens") == 1);
    CHECK(number("after", "connections") == 1);
    CHECK(number("after", "opens") == 0);
    CHECK(number("delta", "vias") == -1);
    CHECK(number("delta", "length_mm") < 0);
    for (const auto* key : {"connections", "connections_routed", "opens", "vias", "length_mm", "seconds"})
        CHECK(number("delta", key) == number("after", key) - number("before", key));

    CHECK(read_file(input) == original);
    CHECK(read_file(pcb) == native);
    for (const auto& entry : fs::directory_iterator(d.path)) {
        const auto path = entry.path().string();
        CHECK((path == input || path == pcb || path == report));
    }
}

TEST_CASE("what-if: refuse board writes, other actions and invalid exclusions", "[cli][item121][without_parts]") {
    TempDir d;
    const auto input = d.file("a.dsn", good_dsn());
    const auto pcb = d.file("a.kicad_pcb", native_board);
    const auto list = d.file("parts.json", "R1\n");
    const auto session = d.at("a.ses");
    const auto report = d.at("out.json");
    krtest::BoardSpec missing;
    missing.comps = {{"SMD1", "R1", 2000, 2000}};
    missing.nets = {{"incomplete", {"R1-1", "R2-1"}}};
    const auto incomplete = d.file("missing.dsn", krtest::make_dsn(missing));
    auto bad = cli({"--input", incomplete, "--without-parts", "R1"});
    CHECK(bad.code == kExitError);
    CHECK_THAT(bad.err, ContainsSubstring("missing pins"));
    CHECK(cli({"--input", input, "--pcb-in", pcb, "--without-parts", "R1"}).code == kExitUsage);
    CHECK(cli({"--input", input, "--without-dnp"}).code == kExitUsage);
    CHECK(cli({"--input", input, "--without-parts"}).code == kExitUsage);
    CHECK(cli({"--input", input, "--without-parts", "R1,unknown"}).code == kExitError);
    CHECK(cli({"--input", input, "--without-parts", "R1", "--report", pcb}).code == kExitUsage);
    CHECK(cli({"--input", input, "--without-parts", "@" + list, "--report", list}).code == kExitUsage);
    CHECK(cli({"--output", session, "--input", input, "--without-parts", "R1"}).code == kExitUsage);
    CHECK(cli({"--input", input, "--without-parts", "R1", "--pcb-out", pcb}).code == kExitUsage);
    CHECK(cli({"--pcb-in", pcb, "--audit-board", "--without-dnp", "--report", report}).code == kExitUsage);
    CHECK(cli({"--input", input, "--input", input, "--without-parts", "R1"}).code == kExitUsage);
    const auto project = d.file("a.kicad_pro", "{}");
    const auto alias = d.at("alias.json");
    fs::create_hard_link(project, alias);
    CHECK(cli({"--input", input, "--without-dnp", "--pcb-in", pcb, "--report", alias}).code == kExitUsage);
    CHECK(read_file(alias) == "{}");
    CHECK_FALSE(fs::exists(session));
    CHECK_FALSE(fs::exists(report));
    CHECK(read_file(pcb) == native_board);
    CHECK(read_file(list) == "R1\n");
    CHECK(read_file(input) == good_dsn());
}

TEST_CASE("what-if: reject other routing options in either order", "[cli][item121][without_parts]") {
    TempDir d;
    const auto input = d.file("a.dsn", good_dsn());
    const auto report = d.at("compare.json");
    const std::vector<std::string> compare = {"--input", input, "--without-parts", "R1", "--report", report};
    for (const auto& option : std::vector<std::vector<std::string>>{
             {"--plane-fanout-um", "1000"}, {"--auto-stitch"}, {"--power-width-fallback"},
             {"--layer-direction-cost", "1"}, {"--repair-bar-locked"}, {"--parallel-astar"},
             {"--profile-corridors"}, {"--verbose"}}) {
        for (bool first : {true, false}) {
            auto args = compare;
            args.insert(first ? args.begin() : args.end(), option.begin(), option.end());
            const auto run = cli(args);
            INFO(run.err);
            CHECK(run.code == kExitUsage);
            CHECK_THAT(run.err, ContainsSubstring("what-if report does not permit " + option.front()));
            CHECK_FALSE(fs::exists(report));
        }
    }
}

TEST_CASE("what-if: an excluded pair leaves no route and an off-board pin does not count", "[cli][item121][without_parts]") {
    TempDir d;
    krtest::BoardSpec s;
    s.comps = {{"SMD1", "A", 2000, 2000}, {"SMD1", "B", 7000, 2000},
               {"SMD1", "C", 2000, 5000}, {"SMD1", "D", 25000, 5000}};
    s.nets = {{"pair", {"A-1", "B-1"}}, {"edge", {"C-1", "D-1"}}};
    const auto input = d.file("edge.dsn", krtest::make_dsn(s));
    const auto list = d.file("refs.txt", "A\nB\nC\n");
    auto run = cli({"--without-parts", "@" + list, "--input", input, "--threads", "1"});
    INFO(run.err);
    REQUIRE(run.code == kExitOk);
    CHECK_THAT(run.out, ContainsSubstring(R"("nets_skipped_single_pad": 1)"));
    CHECK_THAT(run.out, ContainsSubstring(R"("after": {"connections": 0, "connections_routed": 0, "opens": 0)"));
}

TEST_CASE("what-if: thread determinism and DNP edge cases", "[cli][item121][without_parts]") {
    TempDir d;
    krtest::BoardSpec s;
    s.comps = {{"SMD1", "A", 2000, 2000}, {"SMD1", "B", 7000, 2000},
               {"SMD1", "C", 2000, 5000}, {"SMD1", "D", 15000, 5000},
               {"SMD1", "E", 2000, 8000}, {"SMD1", "F", 7000, 8000, "back"}};
    s.nets = {{"keep", {"A-1", "B-1"}}, {"blocked", {"C-1", "D-1"}}, {"change", {"E-1", "F-1"}}};
    for (const auto* layer : {"F.Cu", "B.Cu"})
        s.extra_structure += std::string("    (keepout \"\" (polygon ") + layer +
                             " 0 9000 -100 11000 -100 11000 10100 9000 10100))\n";
    const auto original = krtest::make_dsn(s);
    const auto input = d.file("det.dsn", original);
    const std::string dnp_pcb = R"pcb((kicad_pcb (version 20260206) (generator "pcbnew")
      (layers (0 "F.Cu" signal) (2 "B.Cu" signal))
      (footprint "Test:A" (layer "F.Cu") (at 2 2) (property "Reference" "A") (property "DNP" "no"))
      (footprint "Test:D" (layer "F.Cu") (at 15 5) (property "Reference" "D") (attr smd dnp))
      (footprint "Test:F" (layer "B.Cu") (at 7 8) (property "Reference" "F") (property "DNP" "yes"))))pcb";
    const auto pcb = d.file("det.kicad_pcb", dnp_pcb);
    const std::string no_dnp_pcb = R"pcb((kicad_pcb (version 20260206) (generator "pcbnew")
      (layers (0 "F.Cu" signal) (2 "B.Cu" signal))
      (footprint "Test:A" (layer "F.Cu") (at 2 2) (property "Reference" "A") (property "DNP" "0"))
      (footprint "Test:B" (layer "F.Cu") (at 7 2) (property "Reference" "B") (property "dnp" "FALSE"))
      (footprint "Test:C" (layer "F.Cu") (at 2 5) (property "Reference" "C") (property "DNP" ""))))pcb";
    const auto clean_pcb = d.file("clean.kicad_pcb", no_dnp_pcb);
    const std::string empty_ref_pcb = R"pcb((kicad_pcb (version 20260206) (generator "pcbnew")
      (layers (0 "F.Cu" signal) (2 "B.Cu" signal))
      (footprint "Test:X" (layer "F.Cu") (at 2 2) (property "Reference" "") (attr smd dnp))))pcb";
    const auto bad_pcb = d.file("empty_ref.kicad_pcb", empty_ref_pcb);

    auto parse_counts = [](const std::string& text) {
        detail::JsonValue doc;
        std::string why;
        INFO(text);
        REQUIRE(detail::StrictJsonParser(text).parse(doc, why));
        return doc;
    };
    auto check_same_excluding_seconds = [&](const detail::JsonValue& a, const detail::JsonValue& b) {
        CHECK(a.obj_val.at("mode").str_val == b.obj_val.at("mode").str_val);
        CHECK(a.obj_val.at("nets_skipped_single_pad").num_val == b.obj_val.at("nets_skipped_single_pad").num_val);
        const auto& ra = a.obj_val.at("excluded_parts").arr_val;
        const auto& rb = b.obj_val.at("excluded_parts").arr_val;
        REQUIRE(ra.size() == rb.size());
        for (std::size_t i = 0; i < ra.size(); ++i) CHECK(ra[i].str_val == rb[i].str_val);
        for (const auto* sec : {"before", "after", "delta"}) {
            for (const auto* key : {"connections", "connections_routed", "opens",
                                    "connections_off_board", "vias", "length_mm"})
                CHECK(a.obj_val.at(sec).obj_val.at(key).num_val == b.obj_val.at(sec).obj_val.at(key).num_val);
        }
    };

    const auto wp1 = cli({"--input", input, "--without-parts", "D,F", "--threads", "1"});
    const auto wp4 = cli({"--input", input, "--without-parts", "D,F", "--threads", "4"});
    const auto dnp1 = cli({"--input", input, "--without-dnp", "--pcb-in", pcb, "--threads", "1"});
    const auto dnp4 = cli({"--input", input, "--without-dnp", "--pcb-in", pcb, "--threads", "4"});
    REQUIRE(wp1.code == kExitOk);
    REQUIRE(wp4.code == kExitOk);
    REQUIRE(dnp1.code == kExitOk);
    REQUIRE(dnp4.code == kExitOk);
    const auto j_wp1 = parse_counts(wp1.out);
    const auto j_wp4 = parse_counts(wp4.out);
    const auto j_dnp1 = parse_counts(dnp1.out);
    const auto j_dnp4 = parse_counts(dnp4.out);
    check_same_excluding_seconds(j_wp1, j_wp4);
    check_same_excluding_seconds(j_dnp1, j_dnp4);
    check_same_excluding_seconds(j_wp1, j_dnp1);

    const auto none = cli({"--input", input, "--without-dnp", "--pcb-in", clean_pcb, "--threads", "1"});
    REQUIRE(none.code == kExitOk);
    const auto j_none = parse_counts(none.out);
    CHECK(j_none.obj_val.at("excluded_parts").arr_val.empty());
    CHECK(j_none.obj_val.at("nets_skipped_single_pad").num_val == 0);
    for (const auto* key : {"connections", "connections_routed", "opens",
                            "connections_off_board", "vias", "length_mm"})
        CHECK(j_none.obj_val.at("delta").obj_val.at(key).num_val == 0);

    const auto bad = cli({"--input", input, "--without-dnp", "--pcb-in", bad_pcb});
    CHECK(bad.code == kExitError);
    CHECK_THAT(bad.err, ContainsSubstring("no reference"));

    CHECK(read_file(input) == original);
    CHECK(read_file(pcb) == dnp_pcb);
    CHECK(read_file(clean_pcb) == no_dnp_pcb);
    CHECK(read_file(bad_pcb) == empty_ref_pcb);
    for (const auto& entry : fs::directory_iterator(d.path)) {
        const auto path = entry.path().string();
        CHECK((path == input || path == pcb || path == clean_pcb || path == bad_pcb));
    }
}

TEST_CASE("what-if: report the rejected input before either route", "[cli][item121][without_parts]") {
    TempDir d;
    const auto report = d.at("failure.json");
    std::string input = d.file("board.dsn", good_dsn());
    std::string code = "input.invalid", object = "R9";
    std::vector<std::string> args;
    SECTION("unknown reference after a valid reference") {
        args = {"--without-parts", "R1", "--without-parts", "R9"};
    }
    SECTION("DNP reference only in the companion") {
        const auto pcb = d.file("board.kicad_pcb", R"pcb((kicad_pcb (version 20260206)
          (layers (0 "F.Cu" signal) (2 "B.Cu" signal))
          (footprint "Test:R" (layer "F.Cu") (at 5 5) (property "Reference" "R9") (attr smd dnp))))pcb");
        args = {"--without-dnp", "--pcb-in", pcb};
    }
    SECTION("companion read failed") {
        code = "input.read";
        object = d.at("missing.kicad_pcb");
        args = {"--without-dnp", "--pcb-in", object};
    }
    SECTION("reader rejected a keepout on an unknown layer") {
        krtest::BoardSpec s;
        s.comps = {{"SMD1", "R1", 5000, 5000}};
        s.extra_structure = "    (keepout \"\" (rect Missing 100 100 200 200))\n";
        input = d.file("unknown.dsn", krtest::make_dsn(s));
        code = "preflight.stack";
        object = "Missing";
        args = {"--without-parts", "R1"};
    }
    args.insert(args.end(), {"--input", input, "--report", report});
    const auto run = cli(args);
    INFO(run.err);
    REQUIRE(run.code == kExitError);
    CHECK(run.out.empty());
    detail::JsonValue doc;
    std::string why;
    const auto bytes = read_file(report);
    REQUIRE(detail::StrictJsonParser(bytes).parse(doc, why));
    const auto& fields = doc.obj_val;
    REQUIRE(fields.at("ok").kind == detail::JsonValue::Kind::Bool);
    CHECK_FALSE(fields.at("ok").bool_val);
    CHECK(fields.at("input").str_val == input);
    CHECK_THAT(fields.at("input_revision").str_val, StartsWith("fnv1a64:"));
    CHECK(fields.at("code").str_val == code);
    CHECK(fields.at("object").str_val == object);
    CHECK_FALSE(fields.at("message").str_val.empty());
    CHECK(fields.at("completed_outputs").arr_val.empty());
    CHECK_FALSE(fields.contains("after"));
}

TEST_CASE("cli: the option loop consumes each value once and stops at an unknown flag", "[cli]") {
    std::vector<std::string> args{
        "--threads", "1", "--via-cost", "1", "--stall-iterations", "4", "--time-limit-s", "0",
        "--layer-direction-cost", "1", "--pres-growth", "1", "--hist-increment", "1", "--astar-weight", "1",
        "--batch-size", "8", "--max-scratch-mb", "64", "--partial-negotiation", "--watchdog-s", "0",
        "--routed-margin-um", "1", "--repair-rounds", "1", "--repair-bar-locked", "--allow-partial-vias",
        "--no-escape-planner", "--no-escape-lanes", "--no-global-route", "--no-cleanup",
        "--prune-unroutable", "--pass-rollback", "--no-pass-rollback", "--incremental", "--count-cost-first", "--count-target-failures",
        "--pin-order", "dsn", "--snapshot-batch", "2", "--snapshot-apart", "1", "--snapshot-halve-every", "2",
        "--first-pass-at-once", "--no-wide-batch", "--parallel-astar", "--rnd-decompose", "--parallel-endgame",
        "--large-pages", "--speculate", "1", "--portfolio", "1", "--profile-budget", "--profile-residual",
        "--profile-endgame", "--profile-nets", "--profile-corridors", "--profile-searches", "3",
        "--reroute-box", "A@1000,1000,9000,9000", "--unknown-after-options", "--help"};
    const auto r = cli(args);
    CHECK(r.code == kExitUsage);
    CHECK_THAT(r.err, StartsWith("error: unknown option '--unknown-after-options'"));
    args.erase(args.end() - 2);
    CHECK(cli(args).code == kExitOk);
}

TEST_CASE("cli: reject invalid local copper edits before routing or writing", "[cli][manual][preroute][reroute_box]") {
    TempDir dir;
    const auto input = dir.file("test.dsn", good_dsn());
    const auto output = dir.file("test.ses", "unchanged");
    const auto json = dir.file("manual.json", R"({"schema_version":1,"paths":[{}],"vias":[]})");
    auto check = [&](std::vector<std::string> extra, int code, const std::string& message) {
        std::vector<std::string> args{"--input", input, "--output", output};
        args.insert(args.end(), extra.begin(), extra.end());
        const auto r = cli(args);
        INFO(r.err);
        CHECK(r.code == code);
        CHECK_THAT(r.err, ContainsSubstring(message));
        CHECK(read_file(output) == "unchanged");
    };
    for (const auto* bad : {"A", "@1,2,3,4", "A@1,2,3", "A@1,2,3,4,5", "A@1,2,3,4x", "A@nan,2,3,4",
                            "A@1,2,inf,4", "A@3,2,1,4", "A@1,2,1,4", "A@1,4,3,4", "A@1,,3,4"})
        check({"--reroute-box", bad}, kExitUsage, "--reroute-box");
    const std::string box = "A@-1,-2,3,4";
    check({"--reroute-box", "missing@-1,-2,3,4"}, kExitError, "unknown net");
    check({"--reroute-box", box, "--reroute-box", box}, kExitUsage, "--reroute-box");
    check({"--reroute-box", box, "--only-nets", "A"}, kExitUsage, "--reroute-box");
    check({"--reroute-box", box, "--protect-nets", "A"}, kExitUsage, "--reroute-box");
    check({"--reroute-box", box, "--drop-dangling"}, kExitUsage, "--reroute-box");
    check({"--reroute-box", box, "--reroute-nets", "A"}, kExitUsage, "--reroute-box");
    check({"--reroute-box", box, "--power-stage-pours"}, kExitUsage, "--reroute-box");
    check({"--reroute-box", box, "--auto-stitch"}, kExitUsage, "--reroute-box");
    check({"--reroute-box", box, "--stitch-spacing-mm", "2"}, kExitUsage, "--reroute-box");
    check({"--reroute-box", box, "--plane-solid-nets", "A"}, kExitUsage, "--reroute-box");
    check({"--reroute-box", box, "--plane-share", "100"}, kExitUsage, "--reroute-box");
    check({"--reroute-box", box, "--plan", json}, kExitUsage, "--reroute-box");
    check({"--preroute", json, "--cross-format-report", json}, kExitUsage, "--preroute");
    check({"--preroute", json, "--save-plan", json}, kExitUsage, "--preroute");
    check({"--preroute"}, kExitUsage, "--preroute");
    check({"--preroute", json, "--preroute", json}, kExitUsage, "--preroute");
    check({"--preroute", json, "--no-incremental"}, kExitUsage, "--preroute");
    check({"--preroute", json, "--report", json}, kExitUsage, "--report");
    const auto report = dir.at("faults.json");
    auto refusal = [&](const std::string& flag, const std::string& value, const std::string& object,
                       const std::string& code, const std::string& message) {
        check({flag, value, "--report", report}, kExitError, message);
        const auto fields = check_json(read_file(report)).obj_val;
        CHECK_FALSE(fields.at("ok").bool_val);
        CHECK(fields.at("code").str_val == code);
        CHECK(fields.at("object").str_val == object);
        CHECK_THAT(fields.at("message").str_val, ContainsSubstring(message));
        CHECK(fields.at("completed_outputs").arr_val.empty());
    };
    refusal("--preroute", json, json, "input.invalid", "$.paths[0].locked");
    const auto missing = dir.at("absent.json");
    refusal("--preroute", missing, missing, "input.read", "cannot open");
    refusal("--reroute-box", "missing@-1,-2,3,4", "missing", "input.invalid", "unknown net");
    CHECK(read_file(json) == R"({"schema_version":1,"paths":[{}],"vias":[]})");
}

TEST_CASE("cli: local rip-up preserves a manual connection and the other net", "[cli][router][item122][preroute][reroute_box]") {
    TempDir dir;
    krtest::BoardSpec spec;
    spec.comps = {{"SMD1", "S1", 2000, 4000}, {"TP1", "T1", 12000, 4000},
                  {"TP1", "T2", 2000, 8000}, {"TP1", "T3", 12000, 8000}};
    spec.nets = {{"A", {"S1-1", "T1-1"}}, {"B", {"T2-1", "T3-1"}}};
    spec.wiring = R"(
        (wire (path F.Cu 250 3000 6000 5000 6000) (net A))
        (via "Via[0-1]_600:300_um" 5000 6000 (net A))
        (wire (path F.Cu 250 2000 8000 12000 8000) (net B))
    )";
    const auto input = dir.file("test.dsn", krtest::make_dsn(spec));
    const auto output = dir.at("test.ses");
    const auto report = dir.at("report.json");
    const auto json = dir.file("manual.json", R"({"schema_version":1,"paths":[
        {"net":"A","layer":"F.Cu","width_um":250,"points":[[2000,4000],[4000,4000]],"locked":true},
        {"net":"A","layer":"F.Cu","width_um":250,"points":[[4000,4000],[7000,4000]],"locked":true},
        {"net":"A","layer":"B.Cu","width_um":250,"points":[[7000,4000],[12000,4000]],"locked":true}],
        "vias":[{"net":"A","padstack":"Via[0-1]_600:300_um","at":[7000,4000],"locked":true}]})");
    auto run = [&](const std::string& threads) {
        const auto result = cli({"--input", input, "--output", output, "--report", report, "--threads", threads,
                                 "--preroute", json, "--reroute-box", "A@1000,1000,15000,9000"});
        INFO(result.err);
        REQUIRE(result.code == kExitOk);
        return read_file(output);
    };
    const auto serial = run("1");
    CHECK(run("4") == serial);
    const auto stats = read_file(report);
    CHECK_THAT(stats, ContainsSubstring("\"connections_existing\": 1"));
    CHECK_THAT(stats, ContainsSubstring("\"nets_not_selected\": 1"));
    CHECK_THAT(stats, ContainsSubstring("\"net\": \"A\", \"why\": \"rerouted\", \"segments\": 1, \"vias\": 1"));
    const auto session = read_ses_file(output);
    REQUIRE(session.wires.size() == 4);
    REQUIRE(session.vias.size() == 1);
    CHECK(session.vias.front().pos.x == 7000);
    CHECK(session.vias.front().pos.y == 4000);
    CHECK_THAT(read_file(output), ContainsSubstring("(path F.Cu 2500  20000 80000  120000 80000)"));
    spec.wiring.clear();
    const auto board = read_dsn(krtest::make_dsn(spec));
    RouteResult result;
    result.nets.resize(board.nets.size());
    for (const auto& wire : session.wires) {
        const int net = board.net_index(wire.net);
        REQUIRE(net >= 0);
        result.nets[net].wires.push_back({board.layer_index(wire.layer), wire.width_um, wire.pts});
    }
    REQUIRE(board.vias.size() == 1);
    CHECK(session.vias.front().padstack == board.vias.front().name);
    CHECK(session.vias.front().net == "A");
    result.nets[board.net_index("A")].vias.push_back({0, session.vias.front().pos});
    CHECK(krtest::copper_connected(board, result, board.net_index("A")));
    CHECK(krtest::copper_connected(board, result, board.net_index("B")));
    CHECK(verify_routes(board, result, RouterOptions{}).empty());
}

TEST_CASE("cli: board facts ignore item order and isolate copper changes", "[cli][board-facts]") {
    TempDir dir;
    const auto path = dir.at("git-blob");
    const std::string header = R"((kicad_pcb
        (layers (0 "F.Cu" signal) (2 "B.Cu" signal) (25 "Edge.Cuts" user))
        (net 1 "A") (net 2 "B"))";
    const std::string first = R"(
        (gr_line (start 0 0) (end 10 0) (layer "Edge.Cuts"))
        (footprint "Lib:X" (property "Reference" "U2") (layer "F.Cu") (at 4 5 90))
        (segment (start 1 1) (end 2 2) (width 0.2) (layer "F.Cu") (net 1))
        (zone (net 2) (layer "B.Cu") (name "Plane")
            (polygon (pts (xy 0 0) (xy 2 2) (xy 0 2)))))";
    const std::string second = R"(
        (gr_line (start 10 0) (end 10 10) (layer "Edge.Cuts"))
        (footprint "Lib:Y" (property "Reference" "U1") (layer "B.Cu") (at 8 9))
        (arc (start 1 2) (mid 2 3) (end 3 2) (width 0.1) (layer "B.Cu") (net 2))
        (zone (net 1) (layer "F.Cu") (name "Fill")))";
    const std::string via = R"((via (at 2 2) (size 0.6) (drill 0.3) (layers "F.Cu" "B.Cu") (net 1)))";
    auto facts = [&](const std::string& body) {
        const auto board = header + body + ")";
        dir.file("git-blob", board);
        auto r = cli({"--board-facts", path});
        INFO(r.err);
        REQUIRE(r.code == kExitOk);
        CHECK(r.err.empty());
        CHECK(read_kicad_pcb_file(path).serialize() == board);
        std::istringstream input(r.out);
        std::vector<std::string> rows;
        for (std::string line; std::getline(input, line);) rows.push_back(line);
        return rows;
    };
    const auto original = facts(first + via + second);
    REQUIRE(original.size() == 8);
    auto literal = cli({"--board-facts", "--", path});
    REQUIRE(literal.code == kExitOk);
    CHECK(literal.out == cli({"--board-facts", path}).out);
    CHECK_THAT(original[0], StartsWith("outline "));
    CHECK_THAT(original[1], StartsWith("copper-layers "));
    CHECK_THAT(original[2], StartsWith("footprint \"U1\" "));
    CHECK_THAT(original[3], StartsWith("footprint \"U2\" "));
    CHECK_THAT(original[4], StartsWith("net \"A\" "));
    CHECK_THAT(original[5], StartsWith("net \"B\" "));
    CHECK_THAT(original[6], StartsWith("zone "));
    CHECK_THAT(original[7], StartsWith("zone "));
    CHECK(facts(second + via + first) == original);
    const std::string reordered = R"((via (net "A") (layers "F.Cu" "B.Cu") (drill 0.3)
        (uuid "22222222-2222-4222-8222-222222222222") (size 0.6) (at 2 2)))";
    CHECK(facts(second + reordered + first) == original);

    const std::string pad1 = R"((pad "1" smd rect (at 1 0) (size 1 1) (layers "F.Cu") (net 1 "A")))";
    const std::string pad2 = R"((pad "2" smd rect (at 2 0) (size 1 1) (layers "F.Cu") (net "B")))";
    const auto with_pads = [&](const std::string& pads) {
        auto body = first;
        body.insert(body.find("(at 4 5 90)") + 11, pads);
        return facts(body + via + second);
    };
    const auto connected = with_pads(pad2 + pad1);
    REQUIRE(connected.size() == original.size());
    CHECK(connected[3] == original[3] + R"( pads="1":"A","2":"B")");
    CHECK(with_pads(pad1 + pad2) == connected);
    auto reassigned = pad1;
    reassigned.replace(reassigned.find("1 \"A\""), 5, "\"B\"");
    auto expected = connected;
    expected[3] = original[3] + R"( pads="1":"B","2":"B")";
    CHECK(with_pads(reassigned + pad2) == expected);

    auto footprint = first;
    footprint.replace(footprint.find("4 5 90"), 6, "5 5 90");
    auto placed = facts(footprint + via + second);
    REQUIRE(placed.size() == original.size());
    CHECK_THAT(placed[3], ContainsSubstring("at_mm=5,5 deg=90"));
    CHECK(placed[3] != original[3]);
    placed[3] = original[3];
    CHECK(placed == original);

    auto polygon = first;
    const std::string path_order = "(xy 2 2) (xy 0 2)";
    polygon.replace(polygon.find(path_order), path_order.size(), "(xy 0 2) (xy 2 2)");
    auto reshaped = facts(polygon + via + second);
    REQUIRE(reshaped.size() == original.size());
    CHECK_THAT(reshaped[7], StartsWith("zone \"Plane\" "));
    CHECK(reshaped[7] != original[7]);
    reshaped[7] = original[7];
    CHECK(reshaped == original);

    auto moved = via;
    moved.replace(moved.find("2 2"), 3, "2 2.000001");
    auto changed = facts(first + moved + second);
    REQUIRE(changed.size() == original.size());
    CHECK_THAT(changed[4], StartsWith("net \"A\" "));
    CHECK(changed[4] != original[4]);
    changed[4] = original[4];
    CHECK(changed == original);
}

TEST_CASE("cli: board facts reject other operations and invalid input", "[cli][board-facts]") {
    TempDir dir;
    auto input = dir.file("bad", "(other)");
    auto output = dir.at("unused");
    CHECK(cli({"--board-facts"}).code == kExitUsage);
    CHECK(cli({"--board-facts", "--help"}).code == kExitUsage);
    CHECK(cli({"--board-facts", "--"}).code == kExitUsage);
    CHECK(cli({"--board-facts", "--", "-missing-board.kicad_pcb"}).code == kExitError);
    CHECK(cli({"--board-facts", "--", ""}).code == kExitUsage);
    CHECK(cli({"--board-facts", "--", input, "--output", output}).code == kExitUsage);
    CHECK(cli({"--board-facts", input, "--output", output}).code == kExitUsage);
    CHECK(cli({"--report", output, "--board-facts", input}).code == kExitUsage);
    CHECK_FALSE(fs::exists(output));
    for (const auto& file : {input, output}) {
        auto r = cli({"--board-facts", file});
        CHECK(r.code == kExitError);
        CHECK(r.out.empty());
        CHECK_FALSE(r.err.empty());
    }
}

TEST_CASE("board facts include keepouts in footprints", "[cli][board-facts]") {
    auto facts = [](const std::string& rules) {
        const std::string board = R"((kicad_pcb
            (footprint "Connector:Header" (layer "B.Cu") (at 4 5)
                (property "Reference" "J2")
                (zone (layer "B.Cu") (keepout )" + rules + R"()
                    (polygon (pts (xy 3 4) (xy 5 4) (xy 4 6)))))
            (zone (name "Plane") (layer "F.Cu"))))";
        std::istringstream input(board_facts(read_kicad_pcb(board)));
        std::vector<std::string> rows;
        for (std::string line; std::getline(input, line);) rows.push_back(line);
        return rows;
    };
    const auto before = facts("(tracks allowed) (vias not_allowed)");
    REQUIRE(before.size() == 5);
    CHECK_THAT(before[3], StartsWith("zone \"\" footprint=\"J2\" keepout sha1="));
    CHECK_THAT(before[4], StartsWith("zone \"Plane\" net="));
    CHECK(facts("(vias not_allowed) (tracks allowed)") == before);

    auto after = facts("(tracks allowed) (vias allowed)");
    REQUIRE(after.size() == before.size());
    CHECK(after[3] != before[3]);
    after[3] = before[3];
    CHECK(after == before);
}

TEST_CASE("cli: each command that uses the board edge says which shapes it cannot read", "[cli][outline_shapes]") {
    TempDir d;
    const auto with_arc = [&](const std::string& name, std::string text, const std::string& arc = kOpenArc) {
        text.insert(text.rfind(')'), arc);
        return d.file(name, text);
    };
    const std::string fixtures = KR_SOURCE_DIR "/tests/fixtures/";
    const std::string reference = read_file(fixtures + "reuse-reference.kicad_pcb");
    const std::string target = read_file(fixtures + "reuse-target.kicad_pcb");
    const std::string tracks = R"((kicad_pcb (version 20241229) (generator "pcbnew") (general (thickness 1.6))
        (layers (0 "F.Cu" signal) (2 "B.Cu" signal) (44 "Edge.Cuts" user))
        (net 0 "") (net 1 "M0") (net 2 "M1")
        (gr_rect (start 0 0) (end 40 30) (stroke (width 0.1)) (layer "Edge.Cuts"))
        (footprint "P" (layer "F.Cu") (at 5 10) (property "Reference" "J1")
          (pad "1" thru_hole circle (at 0 0) (size 1.6 1.6) (drill 0.8) (layers "*.Cu") (net 1 "M0"))
          (pad "2" thru_hole circle (at 0 8) (size 1.6 1.6) (drill 0.8) (layers "*.Cu") (net 2 "M1")))
        (footprint "P" (layer "F.Cu") (at 30 10) (property "Reference" "J2")
          (pad "1" thru_hole circle (at 0 0) (size 1.6 1.6) (drill 0.8) (layers "*.Cu") (net 1 "M0"))
          (pad "2" thru_hole circle (at 0 8) (size 1.6 1.6) (drill 0.8) (layers "*.Cu") (net 2 "M1")))
        (segment (start 5 10) (end 30 10) (width 0.25) (layer "F.Cu") (net 1))
        (segment (start 5 18) (end 30 18) (width 0.25) (layer "F.Cu") (net 2))))";
    const auto old = d.file("old.kicad_pcb", reference);
    struct Command {
        std::string name, text;
        std::vector<std::string> args;  // the board goes after the first one
    };
    const std::vector<Command> commands{
        {"place-only", target, {"--pcb-in", "--place", "all", "--place-only", "--threads", "1"}},
        {"place", target, {"--pcb-in", "--place", "all", "--place-rounds", "1", "--threads", "1"}},
        {"reuse", target, {"--pcb-in", "--reuse-layout", old, "--threads", "1"}},
        {"match", tracks, {"--match-lengths", "--length-group", "g:M*;tol=1mm"}},
        {"teardrops", tracks, {"--pcb-in", "--audit-board", "--add-teardrops", "--pcb-out", d.at("drops.kicad_pcb")}},
    };
    for (const auto& c : commands) {
        CAPTURE(c.name);
        auto run = [&](const std::string& path) {
            auto args = c.args;
            args.insert(args.begin() + 1, path);
            return cli(args);
        };
        const Run good = run(d.file(c.name + "-good.kicad_pcb", c.text));
        const Run bad = run(with_arc(c.name + "-bad.kicad_pcb", c.text));
        INFO(good.err);
        INFO(bad.err);
        CHECK(good.err.find("Edge.Cuts") == std::string::npos);
        CHECK(outline_warnings(bad) == 1);
        CHECK(bad.code == good.code);
        // A full circle that is one arc is not refused.
        const Run round = run(with_arc(c.name + "-round.kicad_pcb", c.text,
                                       "(gr_arc (start 3 3) (mid 2.5 3) (end 3 3) (layer \"Edge.Cuts\"))"));
        CHECK(round.err.find("Edge.Cuts") == std::string::npos);
    }
    // The placer can read an arc of an old file, so it does not refuse it.
    const std::string old_arc = "(gr_arc (start 3 3) (end 4 3) (angle 180) (layer \"Edge.Cuts\"))"
                                "(gr_line (start 4 3) (end 2 3) (layer \"Edge.Cuts\"))";
    CHECK(outline_warnings(cli({"--pcb-in", with_arc("a.kicad_pcb", target, old_arc), "--place", "all", "--place-only"})) == 0);
    CHECK(outline_warnings(cli({"--match-lengths", with_arc("b.kicad_pcb", tracks, old_arc), "--length-group", "g:M*;tol=1mm"})) == 1);

    // Preflight gives the same text in its fault.
    const Run fault = cli({"--preflight", "--input", with_arc("c.kicad_pcb", tracks)});
    CHECK_THAT(fault.out + fault.err, ContainsSubstring("preflight.outline"));
    CHECK_THAT(fault.out + fault.err, ContainsSubstring(kOutlineMessage));
}


TEST_CASE("cli: --version and JSON reports give the build commit", "[cli][item362]") {
    const std::string commit = KR_BUILD_COMMIT;
    REQUIRE_FALSE(commit.empty());

    // --version keeps the first line unchanged and puts the commit on line two.
    const auto ver = cli({"--version"});
    REQUIRE(ver.code == kExitOk);
    REQUIRE(ver.err.empty());
    CHECK(ver.out == "hyperroute " KR_VERSION "\ncommit: " + commit + "\n");

    // Route report (--report), plan report (--plan-report), preflight/failure report, and audit report (--audit-json).
    TempDir d;
    const auto dsn = d.file("tiny.dsn", good_dsn());
    const auto ses = d.at("tiny.ses");
    const auto rep = d.at("tiny.route.json");
    const auto plan_rep = d.at("tiny.plan.json");
    const auto routed = cli({"--input", dsn, "--output", ses, "--report", rep, "--autoroute",
                             "--plan-report", plan_rep, "--threads", "1"});
    INFO(routed.err);
    REQUIRE(routed.code == kExitOk);

    const auto route_doc = check_json(read_file(rep)).obj_val;
    CHECK(route_doc.at("version").str_val == KR_VERSION);
    CHECK(route_doc.at("commit").str_val == commit);

    const auto plan_doc = check_json(read_file(plan_rep)).obj_val;
    const auto& prov = plan_doc.at("provenance").obj_val;
    CHECK(prov.at("commit").str_val == commit);
    CHECK(prov.at("checker_versions").obj_val.at("hyperroute").str_val == KR_VERSION);

    // Preflight and failure reports carry version and commit.
    const auto pcb = d.file("tiny.kicad_pcb", check_board);
    const auto pre_rep = d.at("preflight.json");
    const auto pre = cli({"--preflight", "--input", pcb, "--report", pre_rep});
    INFO(pre.err);
    REQUIRE(pre.code == kExitOk);
    const auto pre_doc = check_json(read_file(pre_rep)).obj_val;
    CHECK(pre_doc.at("version").str_val == KR_VERSION);
    CHECK(pre_doc.at("commit").str_val == commit);

    // Unified audit JSON report carries commit in report_meta.
    const auto audit_rep = d.at("audit.json");
    const auto aud = cli({"--pcb-in", pcb, "--audit-board", "--audit-json", audit_rep});
    INFO(aud.err);
    REQUIRE((aud.code == kExitOk || aud.code == kExitPartial || aud.code == kExitDrcFailed));
    const auto audit_doc = check_json(read_file(audit_rep)).obj_val;
    const auto& meta = audit_doc.at("report_meta").obj_val;
    CHECK(meta.at("commit").str_val == commit);
    CHECK(meta.at("checker_versions").obj_val.at("hyperroute").str_val == KR_VERSION);

    // Direct formatters fall back to KR_BUILD_COMMIT when build_commit is left empty.
    UnifiedAuditResult bare_audit;
    CHECK_THAT(format_unified_audit_json(bare_audit), ContainsSubstring("\"commit\": \"" + commit + "\""));
    PlanExecutionReport bare_plan;
    CHECK_THAT(format_plan_report_json(bare_plan, false), ContainsSubstring("\"commit\": \"" + commit + "\""));

    // Explicit build_commit values on structs are preserved when set.
    bare_audit.build_commit = "deadbeef";
    CHECK_THAT(format_unified_audit_json(bare_audit), ContainsSubstring("\"commit\": \"deadbeef\""));
    bare_plan.build_commit = "cafebabe";
    CHECK_THAT(format_plan_report_json(bare_plan, false), ContainsSubstring("\"commit\": \"cafebabe\""));
}

TEST_CASE("cli: --pcb-in enforces footprint clearance override and unplated hole on a plain DSN",
          "[cli][item235]") {
    TempDir d;
    krtest::BoardSpec spec;
    spec.w = 24000;
    spec.h = 14000;
    spec.width = 200;
    spec.clearance = 150;
    spec.comps = {
        {"SMD1", "R1", 4000, 7000},
        {"SMD1", "R2", 20000, 7000},
        {"SMD1", "JP1", 10000, 7000},
        {"SMD1", "R3", 10000, 11000},
    };
    spec.nets = {
        {"A", {"JP1-1", "R3-1"}},
        {"B", {"R1-1", "R2-1"}},
    };
    const auto dsn_path = d.file("plain.dsn", krtest::make_dsn(spec));
    const auto pcb_path = d.file("plain.kicad_pcb", R"KICAD((kicad_pcb (version 20260206) (generator pcbnew)
  (general (thickness 1.6))
  (layers
    (0 "F.Cu" signal)
    (2 "B.Cu" signal)
    (25 "Edge.Cuts" user)
  )
  (net 0 "")
  (net 1 "A")
  (net 2 "B")
  (gr_rect (start 0 -14) (end 24 0) (stroke (width 0.1) (type solid)) (fill none) (layer "Edge.Cuts"))
  (footprint "Test:JP" (layer "F.Cu") (at 10 -7)
    (clearance 0.5)
    (property "Reference" "JP1" (at 0 0 0) (layer "F.SilkS"))
    (pad "1" smd rect (at 0 0) (size 0.8 0.8) (layers "F.Cu") (net 1 "A") (uuid "23500000-0000-4000-8000-000000000301"))
  )
  (footprint "Test:Hole" (layer "F.Cu") (at 15 -7)
    (property "Reference" "H1" (at 0 0 0) (layer "F.SilkS"))
    (pad "" np_thru_hole circle (at 0 0) (size 1.0 1.0) (drill 1.0) (layers "*.Cu" "*.Mask") (uuid "23500000-0000-4000-8000-000000000302"))
  )
  (footprint "Test:R" (layer "F.Cu") (at 4 -7)
    (property "Reference" "R1" (at 0 0 0) (layer "F.SilkS"))
    (pad "1" smd rect (at 0 0) (size 0.8 0.8) (layers "F.Cu") (net 2 "B") (uuid "23500000-0000-4000-8000-000000000303"))
  )
  (footprint "Test:R" (layer "F.Cu") (at 20 -7)
    (property "Reference" "R2" (at 0 0 0) (layer "F.SilkS"))
    (pad "1" smd rect (at 0 0) (size 0.8 0.8) (layers "F.Cu") (net 2 "B") (uuid "23500000-0000-4000-8000-000000000304"))
  )
  (footprint "Test:R" (layer "F.Cu") (at 10 -11)
    (property "Reference" "R3" (at 0 0 0) (layer "F.SilkS"))
    (pad "1" smd rect (at 0 0) (size 0.8 0.8) (layers "F.Cu") (net 1 "A") (uuid "23500000-0000-4000-8000-000000000305"))
  )
))KICAD");
    d.file("plain.kicad_pro", R"({
      "board": {"design_settings": {"rules": {"min_clearance": 0.15, "min_hole_clearance": 0.4}}},
      "net_settings": {"classes": [{"name": "Default", "clearance": 0.15, "track_width": 0.2, "via_diameter": 0.6, "via_drill": 0.3}]}
    })");

    const auto ses_path = d.at("out.ses");
    const auto rep_path = d.at("report.json");
    const Run r = cli({"--input", dsn_path, "--pcb-in", pcb_path, "--output", ses_path, "--report", rep_path, "--threads", "1"});
    INFO(r.err);
    REQUIRE(r.code == kExitOk);
    detail::JsonValue rep_val;
    std::string rep_err;
    REQUIRE(detail::StrictJsonParser(read_file(rep_path)).parse(rep_val, rep_err));
    const auto& rep = rep_val.obj_val;
    CHECK(rep.at("connections_routed").num_val == 2);
    CHECK(rep.at("verifier_violations").arr_val.empty());

    // Verify the routed copper in out.ses obeys both JP1's 500 um footprint clearance and H1's 400 um hole clearance.
    Board b = read_dsn(read_file(dsn_path));
    detail::apply_native_pad_clearances(b, read_kicad_pcb_file(pcb_path), 400.0, 0.0);
    const SesData ses = read_ses_file(ses_path);
    RouteResult res;
    res.nets.resize(b.nets.size());
    for (const auto& sw : ses.wires) {
        const int ni = b.net_index(sw.net);
        const int li = b.layer_index(sw.layer);
        REQUIRE(ni >= 0);
        REQUIRE(li >= 0);
        res.nets[static_cast<std::size_t>(ni)].wires.push_back({li, sw.width_um, sw.pts});
    }
    for (const auto& sv : ses.vias) {
        const int ni = b.net_index(sv.net);
        REQUIRE(ni >= 0);
        int vi = -1;
        for (std::size_t i = 0; i < b.vias.size(); ++i)
            if (b.vias[i].name == sv.padstack) vi = static_cast<int>(i);
        REQUIRE(vi >= 0);
        res.nets[static_cast<std::size_t>(ni)].vias.push_back({vi, sv.pos});
    }
    RouterOptions vopt;
    vopt.hole_clearance_um = 400.0;
    vopt.clearance_margin_um = 0.0;
    CHECK(verify_routes(b, res, vopt).empty());
    CHECK(krtest::copper_connected(b, res, b.net_index("A")));
    CHECK(krtest::copper_connected(b, res, b.net_index("B")));
}

TEST_CASE("cli: --place-only prints the exact stop reason on the summary line and places shared refs",
          "[cli][item352]") {
    TempDir d;
    // 1. Overfull board: ok=false must include reason= directly on the summary line.
    const std::string tiny = R"((kicad_pcb (version 20241229) (generator "pcbnew")
        (layers (0 "F.Cu" signal) (39 "F.CrtYd" user) (44 "Edge.Cuts" user))
        (net 0 "") (net 1 "N1")
        (gr_rect (start 0 0) (end 4 4) (stroke (width 0.1)) (layer "Edge.Cuts"))
        (footprint "Big" (layer "F.Cu") (uuid "u-big") (at 20 20) (property "Reference" "U1")
          (fp_rect (start -10 -10) (end 10 10) (layer "F.CrtYd"))
          (pad "1" smd rect (at 0 0) (size 1 1) (layers "F.Cu") (net 1 "N1")))))";
    const auto r_stop = cli({"--pcb-in", d.file("tiny352.kicad_pcb", tiny), "--place", "missing", "--place-only"});
    CHECK(r_stop.code == kExitDrcFailed);
    CHECK_THAT(r_stop.out, ContainsSubstring("ok=false"));
    CHECK_THAT(r_stop.out, ContainsSubstring("reason=unable to legally place"));

    // 2. Board with shared refs, padless graphics, and ambiguous floorplan rule succeeds and reports UUIDs.
    const std::string shared = R"((kicad_pcb (version 20241229) (generator "pcbnew")
        (layers (0 "F.Cu" signal) (39 "F.CrtYd" user) (44 "Edge.Cuts" user))
        (net 0 "") (net 1 "N1") (net 2 "N2")
        (gr_rect (start 0 0) (end 30 20) (stroke (width 0.1)) (layer "Edge.Cuts"))
        (footprint "TP" (layer "F.Cu") (uuid "u-tp-1") (at 40 5) (property "Reference" "TP4")
          (fp_rect (start -1 -1) (end 1 1) (layer "F.CrtYd"))
          (pad "1" smd rect (at 0 0) (size 0.6 0.6) (layers "F.Cu") (net 1 "N1")))
        (footprint "TP" (layer "F.Cu") (uuid "u-tp-2") (at 40 10) (property "Reference" "TP4")
          (fp_rect (start -1 -1) (end 1 1) (layer "F.CrtYd"))
          (pad "1" smd rect (at 0 0) (size 0.6 0.6) (layers "F.Cu") (net 2 "N2")))
        (footprint "Logo" (layer "F.Cu") (uuid "u-logo-1") (at 15 10) (property "Reference" "G***")
          (fp_rect (start -1 -1) (end 1 1) (layer "F.CrtYd")))
        (footprint "Logo" (layer "F.Cu") (uuid "u-logo-2") (at 20 10) (property "Reference" "G***")
          (fp_rect (start -1 -1) (end 1 1) (layer "F.CrtYd")))))";
    const std::string fp_file = d.file("amb.json", R"({
        "schema_version": 1,
        "blocks": [{"name": "b", "refs": ["TP4"]}]
    })");
    const auto out_pcb = d.at("shared_out.kicad_pcb");
    const auto rep_json = d.at("shared_rep.json");
    const auto r_ok = cli({"--pcb-in", d.file("shared.kicad_pcb", shared), "--place", "all", "--place-only",
                           "--floorplan", fp_file, "--pcb-out", out_pcb, "--place-report", rep_json});
    INFO(r_ok.out);
    INFO(r_ok.err);
    REQUIRE(r_ok.code == kExitOk);
    CHECK_THAT(r_ok.out, ContainsSubstring("ok=true, placed=2/2"));
    CHECK_THAT(r_ok.err, ContainsSubstring("u-tp-1"));
    CHECK_THAT(r_ok.err, ContainsSubstring("u-tp-2"));
}

TEST_CASE("cli: removed --shove option returns usage error", "[cli][item233]") {
    const auto r = cli({"--shove"});
    CHECK(r.code == kExitUsage);
    CHECK_THAT(r.err, ContainsSubstring("--shove"));
}

TEST_CASE("cli: project router profiles persist with the last direction for each layer", "[cli][item909]") {
    TempDir t;
    const auto dsn = t.file("board.dsn", good_dsn());
    const auto profile = t.file("board.router.json", R"({"via_weight":2,"off_axis_penalty":3,
        "avoidance":{"F.Cu":4},"directions":{"B.Cu":"V","F.Cu":"H"}})");
    const auto plan = t.at("plan.json");
    const auto out = t.at("out.ses");
    const auto save = cli({"--layer-dir", "B.Cu=135", "--router-profile", profile,
                           "--layer-dir", "B.Cu=H", "--save-plan", plan});
    INFO(save.err);
    REQUIRE(save.code == kExitOk);
    const auto parsed = parse_routing_plan_json(read_file(plan));
    REQUIRE(parsed.ok);
    REQUIRE(parsed.plan.router_profile);
    CHECK(parsed.plan.router_profile->json() ==
          R"({"via_weight":2,"off_axis_penalty":3,"avoidance":{"F.Cu":4},"directions":{"B.Cu":"H","F.Cu":"H"}})");
    const auto updated = t.at("updated.json");
    const auto plain = t.file("plain.json", serialize_routing_plan_json(make_default_autoroute_plan()));
    REQUIRE(cli({"--plan", plain, "--router-profile", profile, "--save-plan", updated}).code == kExitOk);
    const auto imported = parse_routing_plan_json(read_file(updated));
    REQUIRE(imported.ok);
    REQUIRE(imported.plan.router_profile);
    CHECK(imported.plan.router_profile->json() == LayerDirectionProfile::project(read_file(profile)).json());
    const auto route = cli({"--plan", plan, "--input", dsn, "--output", out,
                            "--layer-dir", "F.Cu=V", "--save-plan", updated});
    INFO(route.err);
    REQUIRE(route.code == kExitOk);
    CHECK_THAT(read_file(out), ContainsSubstring("(path B.Cu"));
    CHECK_THAT(read_file(updated), ContainsSubstring(R"("F.Cu":"V")"));
    CHECK(cli({"--plan", plan, "--router-profile", profile, "--save-plan", updated}).code == kExitUsage);
    CHECK(cli({"--router-profile", profile, "--save-plan", profile}).code == kExitUsage);
    CHECK(cli({"--router-profile", profile, "--router-profile", profile}).code == kExitUsage);
    CHECK(cli({"--router-profile"}).code == kExitUsage);
    CHECK(cli({"--layer-dir"}).code == kExitUsage);
    CHECK(cli({"--router-profile", t.file("bad.json", R"({"bogus":1})"), "--save-plan", updated}).code == kExitUsage);
    for (const auto* bad : {"=ANY", "F.Cu=H=V", "inner=H", "B.Cu=v", "F.Cu", "In1.Cu=45", "B.Cu=90"}) {
        const auto failed = cli({"--input", dsn, "--output", t.at("bad.ses"), "--layer-dir", bad});
        CHECK(failed.code == kExitUsage);
        CHECK_FALSE(failed.err.empty());
        CHECK_FALSE(fs::exists(t.at("bad.ses")));
    }
}

TEST_CASE("Teardrop CLI options share the guarded board editor", "[862][cli]") {
    TempDir d;
    const auto input = d.file("in.kicad_pcb", R"((kicad_pcb (version 20260206) (generator "pcbnew")
        (general (thickness 1.6)) (layers (0 "F.Cu" signal) (2 "B.Cu" signal) (25 "Edge.Cuts" user))
        (net 1 "SIG")
        (gr_rect (start 0 0) (end 30 30) (stroke (width 0.05) (type default)) (fill no) (layer "Edge.Cuts"))
        (via (at 5 5) (size 1.2) (drill 0.4) (layers "F.Cu" "B.Cu") (net "SIG"))
        (segment (start 5 5) (end 15 5) (width 0.2) (layer "F.Cu") (net "SIG"))
        (via (at 15 5) (size 1.2) (drill 0.4) (layers "F.Cu" "B.Cu") (net "SIG"))
        (segment (start 5 5) (end 15 5) (width 0.2) (layer "B.Cu") (net "SIG"))))");
    const auto output = d.at("out.kicad_pcb");
    for (const auto* style : {"arc", "track", "zone"}) {
        auto r = cli({"--pcb-in", input, "--pcb-out", output, "--add-teardrops", "--teardrop-style", style,
                      "--teardrop-options", "sizing=AbsoluteDimension,width_mm=30mil,adjust_to_fit=yes"});
        INFO(r.err);
        REQUIRE(r.code == kExitOk);
        CHECK_THAT(r.out, ContainsSubstring("teardrops=4"));
        auto pcb = read_kicad_pcb(read_file(output));
        if (std::string(style) == "arc") CHECK(pcb.arcs.size() == 8);
        if (std::string(style) == "track") CHECK(pcb.segments.size() == 10);
        if (std::string(style) == "zone") CHECK(pcb.zones.size() == 4);
    }
    for (const auto& spec : teardrop_parity_option_specs()) {
        CAPTURE(spec.cli_flag);
        const auto r = cli({"--add-teardrops", spec.cli_flag});
        CHECK(r.code == kExitUsage);
        CHECK_THAT(r.err, ContainsSubstring("needs key=value"));
    }
    CHECK(cli({"--teardrop-options", "bad=1"}).code == kExitUsage);
    CHECK(cli({"--teardrop-style", "arc,allow_on_high_speed=yes"}).code == kExitUsage);
    CHECK(cli({"--pcb-in", input, "--teardrop-style", "arc"}).code == kExitUsage);
}
