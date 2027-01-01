// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2027 Lee Farrand
#include "ci_card.hpp"
#include "kr/cli.hpp"
#include "kr/gui_options.hpp"
#include "kr/input_sha256.hpp"
#include "rule_json.hpp"

#include <catch2/catch_test_macros.hpp>

#include <array>
#include <cstdlib>
#include <fstream>
#include <random>
#include <sstream>
#ifdef _WIN32
#include <windows.h>
#endif

namespace {
namespace fs = std::filesystem;
using std::string;
using std::to_string;

string read_file(const fs::path& path) {
    std::ifstream file(path, std::ios::binary);
    REQUIRE(file.good());
    return string(std::istreambuf_iterator<char>(file), {});
}

void save(const fs::path& path, const string& bytes) {
    std::ofstream file(path, std::ios::binary);
    file << bytes;
    REQUIRE(file.good());
}

void replace(string& data, const string& a, const string& b) {
    REQUIRE(data.find(a) != string::npos);
    for (auto i = data.find(a); i != string::npos; i = data.find(a, i + b.size())) data.replace(i, a.size(), b);
}

struct Project {
    string pcb, sch;
    string plan = R"({
 "schema_version":1,"project":"unit","variant":"","allow_svg":true,
 "connectors":[["J1.2","D1.2"]],
 "devices":[{"ref":"D1","type":"diode","forward_mv":600,"leads":[["1","A","U1.1",0],["2","K","J1.2",100]]}],
 "firmware":[["U1.1","D1.1","input"]],
 "i2c":[{"pin":"U2.1","strap":"R2","ground":"J1.2","low":80,"high":81,"expected":80}],
 "tariff":{"shop":"RESTRICTED","issued":"2026-11-01T00:00:00Z","as_of":"2026-11-02T00:00:00Z",
 "quantity":10,"finish":"ENIG","area_um2":100,"limits":[50,1000,1000,50,16],
 "fees":[[1,"area",100,220]],"quote":[]}})";

    Project() {
        const string uid = "12345678-0123-4567-89ab-00000000000";
        const std::array<string, 5> refs{"J1", "U1", "U2", "D1", "R2"};
        const std::array<string, 6> nets{"RESTRICTED", "GND", "DATA", "SCL", "BOOT", "VCC"};
        const std::array<int, 10> ids{1, 2, 3, 4, 5, 6, 3, 2, 5, 2};
        const std::array<string, 10> roles{"p", "p", "input", "p", "p", "p", "A", "K", "p", "p"};
        pcb = R"((kicad_pcb (version 20241229) (generator "pcbnew")
          (layers (0 "F.Cu" signal) (2 "B.Cu" signal) (5 "F.SilkS" user) (25 "Edge.Cuts" user))
          (variants (variant (name "B"))))";
        for (std::size_t i = 0; i < nets.size(); ++i)
            pcb += "(net " + to_string(i + 1) + " \"/" + nets[i] + "\")";
        sch = "(kicad_sch (version 20250114) (generator \"eeschema\") (uuid \"" + uid + "0\") (lib_symbols ";
        string symbols;
        for (std::size_t i = 0; i < refs.size(); ++i) {
            const auto& ref = refs[i];
            const string x = to_string(20 * (i + 1)), id = uid + to_string(i + 1);
            const string props = "(property \"Reference\" \"" + ref + "\") (property \"Value\" \"RESTRICTED\")";
            const string variant = ref == "R2" ? "(variant (name \"B\") (dnp yes))" : "";
            pcb += "(footprint \"Test:FP\" (layer \"F.Cu\") (uuid \"" + id + "\")(at " + x + " 30)" +
                   props + "(path \"/" + id + "\") (attr smd)" + variant;
            sch += "(symbol \"Test:" + ref + "\" (in_bom yes) (on_board yes) (property \"Reference\" \"" +
                   ref.substr(0, 1) + "\") (symbol \"" + ref + "_1_1\"";
            for (int p = 1; p <= 2; ++p) {
                const auto index = i * 2 + p - 1;
                const auto net = ids[index];
                const string n = to_string(p), y = to_string(5 * p);
                sch += "(pin passive line (at 0 " + y + " 0) (length 2.54)(name \"IO\" (effects (font (size 1 1))))"
                       "(number \"" + n + "\" (effects (font (size 1 1)))))";
                symbols += "(label \"" + nets[net - 1] + "\" (at " + x + " " + to_string(30 - p * 5) +
                           " 0)(effects (font (size 1 1))))";
                pcb += "(pad \"" + n + "\" smd rect (at 0 " + y + ") (size 1 1) (layers \"F.Cu\") (net " +
                       to_string(net) + " \"/" + nets[net - 1] + "\") (pinfunction \"" + roles[index] + "\"))";
            }
            sch += "))";
            pcb += ")";
            symbols += "(symbol (lib_id \"Test:" + ref + "\")(at " + x + " 30 0)(unit 1)(in_bom yes)(on_board yes)"
                       "(dnp no)(uuid \"" + id + "\")" + props + "(property \"Footprint\" \"Test:FP\")"
                       "(instances (project \"unit\" (path \"/" + uid + "0\" (reference \"" + ref + "\")(unit 1)" +
                       variant + "))))";
        }
        pcb += ")";
        sch += ")" + symbols + "(sheet_instances (path \"/\" (page \"1\"))))";
    }
    void write(const fs::path& root) const {
        fs::create_directory(root);
        save(root / "unit.kicad_pcb", pcb);
        save(root / "unit.kicad_sch", sch);
        save(root / "unit.kicad_pro", R"({"schematic":{"variants":["B"]}})");
        save(root / "ci-card.json", plan);
    }
};

struct Case {
    fs::path root = fs::temp_directory_path() / ("card-test-" + to_string(std::random_device{}()));
    fs::path a = root / "a", b = root / "b";
    int run = 0;
    Case() { REQUIRE(fs::create_directory(root)); }
    ~Case() {
        std::error_code ec;
        fs::remove_all(root, ec);
    }
    string check(int code, bool image = false, bool reverse = false, bool git = false, int threads = 1) {
        const auto dir = root / to_string(++run);
        std::vector<string> args{"ci-card", "--card-base", git ? "HEAD~1" : a.string(),
                                 "--card-head", git ? "HEAD" : b.string(), "--card-out", dir.string(),
                                 "--threads", to_string(threads)};
        if (reverse) std::swap(args[2], args[4]);
        if (git) args.insert(args.end(), {"--card-repo", a.string()});
        std::ostringstream out, err;
        const auto result = kr::run_cli(args, out, err);
        INFO(out.str() << err.str() << " run " << run);
        REQUIRE(result == code);
        const string expected = code == 2 ? "incomplete" : code ? "regressed" : "clean";
        REQUIRE(out.str() == expected + "\n");
        REQUIRE(err.str().empty());
        const auto json = read_file(dir / "findings.json");
        const auto md = read_file(dir / "card.md");
        REQUIRE(md.find(expected) != string::npos);
        kr::rule_json::Value report;
        string error;
        REQUIRE(kr::detail::StrictJsonParser(json).parse(report, error));
        REQUIRE(kr::rule_json::text(report, "status") == expected);
        if (code != 2) REQUIRE(report.obj_val.at("findings").arr_val.size() >= 6);
        REQUIRE(fs::exists(dir / "change.svg") == image);
        REQUIRE(std::distance(fs::directory_iterator(dir), fs::directory_iterator{}) == (image ? 3 : 2));
        const auto data = json + md + (image ? read_file(dir / "change.svg") : "");
        for (const auto* token : {"RESTRICTED", "12345678-", "J1", "U1", "BOOT", "unit.kicad", "Test:FP", "DATA"})
            CHECK(data.find(token) == string::npos);
        CHECK(data.size() < 8192);
        return data;
    }
    void live() const {
        string version;
        try {
            version = kr::card::invoke(root, {"kicad-cli", "version"});
        } catch (const std::exception&) {}
        if (!version.starts_with("10.0.9")) {
#ifdef _WIN32
            if (GetEnvironmentVariableA("KR_REQUIRE_LIVE", nullptr, 0)) FAIL("Install KiCad 10.0.9.");
#else
            if (std::getenv("KR_REQUIRE_LIVE")) FAIL("Install KiCad 10.0.9.");
#endif
            SKIP("Install KiCad 10.0.9 to run the live comparison.");
        }
    }
};

TEST_CASE("The card needs two inputs and a separate output", "[ci_card]") {
    Case t;
    Project p;
    p.write(t.a);
    t.check(2, false, true);
    fs::remove(t.a / "unit.kicad_sch");
    t.check(2);
    p.write(t.a);
    save(t.a / "physics.json", "");
    CHECK(t.check(2).find("\"failed_stage\":\"base\"") != string::npos);
    fs::remove(t.a / "physics.json");
#ifndef _WIN32
    fs::remove(t.a / "unit.kicad_pcb");
    fs::create_symlink(t.a / "unit.kicad_sch", t.a / "unit.kicad_pcb");
    t.check(2);
    fs::remove(t.a / "unit.kicad_pcb");
#endif
    replace(p.plan, "\"firmware\"", "\"unknown\"");
    p.write(t.a);
    t.check(2);
    std::ostringstream out, err;
    for (const auto& args : std::vector<std::vector<string>>{
             {"ci-card"}, {"ci-card", "--threads", "0"}, {"ci-card", "--card-repo"},
             {"ci-card", "--card-base", "A", "--card-base", "B"}, {"ci-card", "--input", "abc"},
             {"ci-card", "--card-base", t.a.string(), "--card-out", (t.a / "bad").string()}})
        REQUIRE(kr::run_cli(args, out, err) == 2);
    CHECK_FALSE(fs::exists(t.a / "bad"));
    kr::GuiOptionState state, parsed;
    state.set_string("card_base", "A");
    CHECK(kr::gui_has_validation_errors(kr::gui_validate_state(state)));
    state.set_string("card_head", "B");
    state.set_string("card_out", "output");
    state.set_string("card_repo", "repo");
    CHECK_FALSE(kr::gui_has_validation_errors(kr::gui_validate_state(state)));
    const auto args = kr::gui_build_cli_args(state);
    REQUIRE(args.front() == "ci-card");
    std::vector<string> errors;
    REQUIRE(kr::gui_parse_cli_args(args, parsed, errors));
    CHECK(kr::gui_build_cli_args(parsed) == args);
    state.set_string("input", "file");
    CHECK(kr::gui_has_validation_errors(kr::gui_validate_state(state)));
}

TEST_CASE("KiCad 10.0.9 checks parity, physical changes and all card contracts", "[ci_card][live]") {
    Case t;
    t.live();
    Project base;
    base.write(t.a);
    auto p = base;
    SECTION("New UUIDs and a cosmetic rename preserve the endpoints") {
        p.write(t.b);
        const auto clean = t.check(0);
        CHECK(t.check(0, false, false, false, 4) == clean);
        replace(p.pcb, "12345678-", "23456789-");
        replace(p.sch, "12345678-", "23456789-");
        p.write(t.b);
        CHECK(t.check(0).find("metadata") != string::npos);
        replace(p.pcb, "DATA", "LABEL");
        replace(p.sch, "DATA", "LABEL");
        p.write(t.b);
        CHECK(t.check(0).find("renamed") != string::npos);
    }
    SECTION("The selected variant removes a low strap") {
        replace(p.plan, "\"variant\":\"\"", "\"variant\":\"B\"");
        p.write(t.b);
        CHECK(t.check(1).find("\"address_changes\":1") != string::npos);
        t.check(0, false, true);
    }
    SECTION("The firmware mode and a diode lead change") {
        replace(p.pcb, "pinfunction \"input\"", "pinfunction \"output\"");
        replace(p.pcb, "pinfunction \"A\"", "pinfunction \"K\"");
        p.write(t.b);
        const auto data = t.check(1);
        CHECK(data.find("| firmware | 1 |") != string::npos);
        CHECK(data.find("| pins | 1 |") != string::npos);
    }
    SECTION("A pin on another net breaks parity and the firmware connection") {
        replace(p.pcb, "(net 3 \"/DATA\") (pinfunction \"input\")", "(net 4 \"/SCL\") (pinfunction \"input\")");
        p.write(t.b);
        const auto data = t.check(1);
        CHECK(data.find("| firmware | 1 |") != string::npos);
        CHECK(data.find("| parity | 0 |") == string::npos);
        CHECK(data.find("\"connectivity\":\"changed\"") != string::npos);
    }
    SECTION("The fee starts above the inclusive limit") {
        replace(p.plan, "area_um2\":100", "area_um2\":101");
        p.write(t.b);
        t.check(2);
        replace(p.plan, "quote\":[]", "quote\":[[\"area\",220]]");
        p.write(t.b);
        CHECK(t.check(1).find("\"surcharge_delta_cents\":220") != string::npos);
        CHECK(t.check(0, false, true).find("\"surcharge_delta_cents\":-220") != string::npos);
    }
    SECTION("New copper creates live DRC findings and a cropped image") {
        p.pcb.pop_back();
        p.pcb += R"((segment (start 2 3) (end 4 7) (width 0.01) (layer "F.Cu") (net 1))
                     (via (at 5 6) (size 0.6) (drill 0.3) (layers "F.Cu" "B.Cu") (net 1))
                     (gr_line (start 4 4) (end 10 10) (layer "Edge.Cuts") (width 0.1))))";
        p.write(t.b);
        const auto data = t.check(1, true);
        CHECK(data.find("| drc | 0 |") == string::npos);
        CHECK(data.find("<path") != string::npos);
        replace(p.plan, "allow_svg\":true", "allow_svg\":false");
        p.write(t.b);
        t.check(1);
    }
    SECTION("The revision audit must identify each board") {
        p.write(t.b);
        auto report = [&](string severity) {
            return "{\"schema_version\":1,\"board_sha256\":\"" + kr::input_sha256(p.pcb) +
                   "\",\"findings\":[{\"id\":\"RESTRICTED\",\"severity\":\"" + severity + "\"}]}";
        };
        save(t.a / "physics.json", report("pass"));
        save(t.b / "physics.json", report("error"));
        CHECK(t.check(1).find("| physics | 1 |") != string::npos);
    }
    CHECK(read_file(t.a / "unit.kicad_pcb") == base.pcb);
    CHECK(read_file(t.a / "unit.kicad_sch") == base.sch);
}

TEST_CASE("Local revisions preserve the index, HEAD and private edits", "[ci_card][live]") {
    Case t;
    t.live();
    Project p;
    p.write(t.a);
    auto git = [&](std::vector<fs::path> args) {
        std::vector<fs::path> cmd{"git", "-C", t.a, "-c", "user.name=Test", "-c", "user.email=test@example.invalid",
                                  "-c", "commit.gpgSign=false", "-c", "core.autocrlf=false"};
        cmd.insert(cmd.end(), args.begin(), args.end());
        return kr::card::invoke(t.root, std::move(cmd));
    };
    git({"init", "-q"});
    git({"config", "core.hooksPath", (t.root / "no-hooks").string()});
    git({"add", "."});
    git({"commit", "-qm", "base"});
    replace(p.pcb, "pinfunction \"input\"", "pinfunction \"output\"");
    p.write(t.a);
    git({"commit", "-qam", "candidate"});
    save(t.a / "unit.kicad_pcb", "RESTRICTED");
    const auto status = git({"status", "--porcelain"});
    const auto head = git({"rev-parse", "HEAD"});
    const auto index = read_file(t.a / ".git/index");
    t.check(1, false, false, true);
    t.check(0, false, true, true);
    CHECK(read_file(t.a / ".git/index") == index);
    CHECK(git({"status", "--porcelain"}) == status);
    CHECK(git({"rev-parse", "HEAD"}) == head);
    CHECK(read_file(t.a / "unit.kicad_pcb") == "RESTRICTED");
}
}  // namespace
