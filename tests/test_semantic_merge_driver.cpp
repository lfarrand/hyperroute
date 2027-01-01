// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2027 Lee Farrand
#include "kr/semantic_merge_driver.hpp"

#include "kicad_drc.hpp"
#include "kr/cli.hpp"
#include "kr/gui_options.hpp"
#include "kr/kicad_pcb.hpp"
#include "kr/schematic_writer.hpp"
#include "rule_json.hpp"

#include <catch2/catch_test_macros.hpp>
#include <algorithm>
#include <random>
#include <sstream>

namespace {
using namespace kr::merge;
using std::string;
using std::to_string;
namespace fs = std::filesystem;

void live() {
    if (krtest::find_kicad_cli().empty()) {
        REQUIRE_FALSE(krtest::require_live_kicad());
        SKIP("Install KiCad 10.0.9 for the merge check.");
    }
}

string uid(const string& key) { return kr::deterministic_schematic_uuid("964", key); }
string id(const string& key) { return "(uuid \"" + uid(key) + "\")"; }
string board(const string& objects = "") {
    return R"((kicad_pcb (version 20241229)(generator "pcbnew")
(layers (0 "F.Cu" signal)(2 "B.Cu" signal)(5 "F.SilkS" user)(25 "Edge.Cuts" user))
(gr_rect (start 10 10)(end 80 80)(stroke (width 0.05)(type default))(fill no)(layer "Edge.Cuts"))" +
        id("outline") + ")" + objects + ")";
}
string sheet(const string& items = "") {
    return "(kicad_sch (version 20250114)(generator \"eeschema\")" + id("root") + R"(
(lib_symbols (symbol "TP" (in_bom yes)(on_board yes)(property "Reference" "J")
(symbol "TP_1_1" (pin passive line (at 0 0 0)(length 2.54)(name "IO")(number "1"))))))" +
        items + "(sheet_instances (path \"/\" (page \"1\"))))";
}
string text_item(const string& key, const string& label, int x) {
    return "(gr_text \"" + label + "\" (at " + to_string(x) +
           " 15)(layer \"F.SilkS\")(effects (font (size 1 1)(thickness 0.15)))" + id(key) + ")";
}
Design component(const string& x) {
    const string net = "unconnected-(J1-IO-Pad1)";
    auto path = "(path \"/" + uid("part") + "\")";
    string props = "(property \"Reference\" \"J1\")(property \"Value\" \"TP\")";
    auto label = "(no_connect (at " + x + " 25.4)" + id("no-connect") + ")";
    auto symbol = "(symbol (lib_id \"TP\")(at " + x + " 25.4 0)(unit 1)(in_bom yes)(on_board yes)(dnp no)" +
        id("part") + props + "(property \"Footprint\" \"TP\")(instances (project \"unit\" (path \"/" +
        uid("root") + "\"(reference \"J1\")(unit 1)))))";
    auto pcb = "(net 1 \"" + net + "\")(footprint \"TP\" (layer \"F.Cu\")" + id("part") +
        "(at " + x + " 25)" + props + path + "(attr smd)(pad \"1\" smd rect (at 0 0)(size 1 1)"
        "(net 1 \"" + net + "\")(layers \"F.Cu\")" + id("pad") + "))";
    return {board(pcb), sheet(symbol + label)};
}

struct Files {
    fs::path root = fs::temp_directory_path() / ("hr964-" + to_string(std::random_device{}()));
    Files() { REQUIRE(fs::create_directory(root)); }
    ~Files() {
        std::error_code ec;
        fs::remove_all(root, ec);
    }
    string name(const string& leaf) const { return (root / leaf).string(); }
    void save(const string& leaf, const string& bytes) const {
        std::ofstream f(root / leaf, std::ios::binary);
        f << bytes;
        REQUIRE(f.good());
    }
    string read(const string& leaf) const {
        std::ifstream f(root / leaf, std::ios::binary);
        REQUIRE(f.good());
        return {std::istreambuf_iterator<char>(f), {}};
    }
    string cli(int code, const std::vector<string>& args) const {
        std::ostringstream out, err;
        auto status = kr::run_cli(args, out, err);
        INFO(out.str() << err.str());
        REQUIRE(status == code);
        if (code == 2) REQUIRE_FALSE(err.str().empty());
        else {
            kr::rule_json::Value report;
            string error;
            REQUIRE(kr::detail::StrictJsonParser(out.str()).parse(report, error));
        }
        return out.str();
    }
};

TEST_CASE("The merge driver rejects ambiguous identities and incompatible edits", "[merge964]") {
    Design base{board(), {}};
    auto conflict = [&](Design a, Design b) {
        auto result = three_way(base, a, b);
        CHECK(result.output == Design{});
        REQUIRE_FALSE(result.conflict.empty());
        return result.conflict;
    };
    conflict({sheet(), {}}, base);
    conflict({board(), sheet()}, base);
    conflict({board(), board()}, base);
    conflict({"(unknown)", {}}, base);
    conflict({sheet("(sheet)"), {}}, base);
    conflict({board(text_item("A", "one", 20) + text_item("A", "two", 30)), {}}, base);
    conflict({board("(net 1 \"a\")(net 1 \"b\")"), {}}, base);
    conflict({board("(footprint \"TP\")(footprint \"TP\")"), {}}, base);
    conflict({board("(net 1 \"A\")(segment (net 1)" + id("wire") + ")"), {}}, base);
    Options limits;
    limits.threads = 0;
    CHECK_THROWS_AS(three_way(base, base, base, limits), std::invalid_argument);
    auto a = component("25.4"), b = component("50.8");
    a.companion.clear();
    b.companion.clear();
    CHECK(conflict(a, b).find("companion") != string::npos);
    base = {board(), sheet()};
    auto bad = component("25.4");
    bad.companion.replace(bad.companion.find("reference \"J1") + 11, 2, "J2");
    CHECK(conflict(bad, base).find("Instance mismatch") != string::npos);
    conflict({a.primary, sheet()}, base);
    conflict({board(), component("25.4").companion}, base);
    base = {board(text_item("A", "zero", 20)), {}};
    CHECK(conflict({board(text_item("A", "one", 20)), {}}, {board(), {}}).ends_with("delete/modify"));
    auto error = conflict({board(text_item("A", "one", 20)), {}}, {board(text_item("A", "two", 20)), {}});
    CHECK(error.find(uid("A")) != string::npos);
    CHECK(error.ends_with("edit/edit"));
}

TEST_CASE("GUI and Git reject incomplete or aliased merge paths", "[merge964][gui_model]") {
    Files f;
    kr::GuiOptionState state, parsed;
    state.set_string("merge_base", "base");
    CHECK(kr::gui_has_validation_errors(kr::gui_validate_state(state)));
    state.set_string("merge_ours", "A");
    state.set_string("merge_theirs", "B");
    state.set_string("merge_out", "A");
    state.set_string("merge_other_base", "base2");
    CHECK(kr::gui_has_validation_errors(kr::gui_validate_state(state)));
    state.set_string("merge_other_ours", "A2");
    state.set_string("merge_other_theirs", "B2");
    state.set_string("merge_other_out", "A2");
    state.set_string("merge_project", "unit.kicad_pro");
    state.set_string("report", "result.json");
    CHECK_FALSE(kr::gui_has_validation_errors(kr::gui_validate_state(state)));
    auto args = kr::gui_build_cli_args(state);
    REQUIRE(args.front() == "merge-driver");
    std::vector<string> errors;
    REQUIRE(kr::gui_parse_cli_args(args, parsed, errors));
    CHECK(kr::gui_build_cli_args(parsed) == args);
    state.set_string("input", "wrong");
    CHECK(kr::gui_has_validation_errors(kr::gui_validate_state(state)));
    for (const auto& flags : std::vector<std::vector<string>>{{"merge-driver"}, {"merge-driver", "--out"},
            {"merge-driver", "--threads", "0"}, {"merge-driver", "--unknown", "X"},
            {"merge-driver", "--base", "X", "--base", "Y"}}) f.cli(2, flags);
    args = {"merge-driver", "--base", f.name("base"), "--ours", f.name("A"), "--theirs", f.name("B"),
            "--out", f.name("base")};
    f.cli(2, args);
    args.back() = f.name("A");
    f.cli(2, args);
    f.save("base.kicad_pro", "{}");
    f.cli(2, args);
    args.insert(args.end(), {"--merge-project", f.name("base.kicad_pro")});
    args.insert(args.end(), {"--report", f.name("A")});
    f.cli(2, args);
}

TEST_CASE("Disjoint fields and paired files commute under Git and across thread counts", "[merge964][live]") {
    live();
    Files f;
    f.save("base", board(text_item("A", "zero", 20)));
    f.save("A", board(text_item("A", "one", 20)));
    f.save("B", board(text_item("A", "zero", 30)));
    f.save("root", sheet());
    f.save("left", sheet());
    f.save("right", sheet("(text \"Rev B\" (at 25.4 25.4 0)(effects (font (size 1 1)))" + id("B") + ")"));
    f.save("unit.kicad_pro", "{}");
    std::vector<string> args{"merge-driver", "--base", f.name("base"), "--ours", f.name("A"),
        "--theirs", f.name("B"), "--out", f.name("result"), "--companion-base", f.name("root"),
        "--companion-ours", f.name("left"), "--companion-theirs", f.name("right"),
        "--companion-out", f.name("sheet"), "--report", f.name("json"), "--merge-project", f.name("unit.kicad_pro"),
        "--threads", "1"};
    string expected;
    for (int i = 0; i < 6; ++i) {
        args.back() = i < 3 ? "1" : "4";
        const auto report = f.cli(0, args);
        CHECK(report == f.read("json"));
        auto output = f.read("result") + f.read("sheet") + f.read("json");
        CHECK(output.find("\"one\" (at 30 15)") != string::npos);
        CHECK(output.find("Rev B") != string::npos);
        if (!i) expected = output;
        CHECK(output == expected);
        std::swap(args[4], args[6]);
        std::swap(args[12], args[14]);
    }
    f.save("B", board(text_item("A", "two", 20)));
    args[8] = f.name("A");
    auto before = f.read("A");
    CHECK(f.cli(1, args).find("edit/edit") != string::npos);
    CHECK(f.read("A") == before);
}

TEST_CASE("Two identical allocations retain different nets, pads and instance paths", "[merge964][live]") {
    live();
    Design base{board(), sheet()};
    const auto a = component("25.4"), b = component("50.8");
    const auto result = three_way(base, a, b);
    INFO(result.json());
    REQUIRE(result.conflict.empty());
    CHECK(result.output == three_way(base, b, a).output);
    CHECK(result.reconciled.size() == 5);
    auto pcb = kr::parse_kicad_sexpr(result.output.primary);
    auto sch = kr::parse_kicad_sexpr(result.output.companion);
    REQUIRE(pcb.find_all("footprint").size() == 2);
    REQUIRE(sch.find_all("symbol").size() == 2);
    for (auto ref : {"J1", "J2"}) {
        CHECK(result.output.primary.find(string("\"Reference\" \"") + ref + "\"") != string::npos);
        CHECK(result.output.companion.find(string("(reference \"") + ref + "\")") != string::npos);
    }
    CHECK(result.output.primary.find("(net 2 \"unconnected-(J2-IO-Pad1)\")") != string::npos);
}

string segment(int net, const string& a, const string& b, const string& key, bool locked = false) {
    return "(segment (start " + a + ")(end " + b + ")(width 0.25)(layer \"F.Cu\")(net " +
        to_string(net) + ")" + (locked ? "(locked yes)" : "") + id(key) + ")";
}

TEST_CASE("SQP separates two added copper corridors and preserves their fixed joints", "[merge964][live]") {
    live();
    auto anchor = [](const string& net, const string& y) {
        return "(footprint \"TP\" (layer \"F.Cu\")" + id(net) + "(at 20 " + y +
               ")(property \"Reference\" \"J" + net + "\" (hide yes))(property \"Value\" \"TP\" (hide yes))"
               "(attr smd)(pad \"1\" smd rect (at 0 0)(size 1 1)(layers \"F.Cu\")(net " +
               net + (net == "1" ? " \"A\"" : " \"B\"") + ")))";
    };
    const string nets = "(net 1 \"A\")(net 2 \"B\")" + anchor("1", "20") + anchor("2", "40");
    SECTION("Adjacent vias retain the tracks on both copper layers") {
        auto route = [&](int net, const string& outer, const string& inner) {
            const auto k = to_string(net);
            auto via = [&](const string& pos) {
                return "(via (at " + pos + ")(size 0.6)(drill 0.3)(layers \"F.Cu\" \"B.Cu\")(net " +
                       k + ")" + id(k + pos) + ")";
            };
            auto back = segment(net, "30 " + inner, "40 " + inner, k + "b") +
                        segment(net, "40 " + inner, "50 " + outer, k + "c");
            for (auto i = back.find("F.Cu"); i != string::npos; i = back.find("F.Cu")) back[i] = 'B';
            return board(nets + segment(net, "20 " + outer, "30 " + inner, k + "a") +
                         via("30 " + inner) + back + via("50 " + outer) +
                         segment(net, "50 " + outer, "20 " + outer, k + "d"));
        };
        auto result = three_way({board(nets), {}}, {route(1, "20", "30"), {}}, {route(2, "40", "30.7"), {}});
        INFO(result.json());
        REQUIRE(result.conflict.empty());
        REQUIRE(result.repaired.size() == 6);
        for (auto key : {"130 30", "230 30.7"})
            CHECK(std::count(result.repaired.begin(), result.repaired.end(), uid(key)) == 1);
        CHECK(kr::parse_kicad_sexpr(result.output.primary).find_all("via").size() == 4);
    }
    SECTION("Parallel tracks retain their outer joints") {
        auto loop = [&](int net, const string& outer, const string& inner) {
            auto k = to_string(net);
            return board(nets + segment(net, "20 " + outer, "30 " + inner, k + "a") +
                segment(net, "30 " + inner, "40 " + inner, k + "b") +
                segment(net, "40 " + inner, "50 " + outer, k + "c") +
                segment(net, "50 " + outer, "20 " + outer, k + "d"));
        };
        Design base{board(nets), {}}, a{loop(1, "20", "30"), {}}, b{loop(2, "40", "30.1"), {}};
        Options opt;
        opt.project = R"({"net_settings":{"classes":[{"name":"Default","clearance":0.2}]}})";
        auto result = three_way(base, a, b, opt);
        INFO(result.json());
        REQUIRE(result.conflict.empty());
        REQUIRE_FALSE(result.repaired.empty());
        REQUIRE(result.copper_box_nm.has_value());
        CHECK(result.library_warnings.empty());
        opt.threads = 4;
        CHECK(result.output == three_way(base, b, a, opt).output);
        auto pcb = kr::parse_kicad_sexpr(result.output.primary);
        REQUIRE(pcb.find_all("segment").size() == 8);
        CHECK(result.output.primary.find("(start 50 20) (end 20 20)") != string::npos);
        CHECK(result.output.primary.find("(start 50 40) (end 20 40)") != string::npos);
    }
}

TEST_CASE("A fixed clearance violation has an exact two-edit witness and no Git output", "[merge964][live]") {
    live();
    string common = "(net 1 \"A\")(net 2 \"B\")";
    auto pad = [](const string& ref, const string& pos, const string& net) {
        return "(footprint \"TP\" (layer \"F.Cu\")" + id("fp" + ref) + "(at " + pos +
            ")(property \"Reference\" \"" + ref + "\" (hide yes))(property \"Value\" \"TP\" (hide yes))(attr through_hole)"
            "(pad \"1\" thru_hole circle (at 0 0)(size 1 1)(drill 0.5)(layers \"*.Cu\" \"*.Mask\")(net " +
            net + ")" + id(ref) + "))";
    };
    common += pad("J1", "20 25", "1 \"A\"") + pad("J2", "50 35", "1 \"A\"") +
              pad("J3", "25 35", "2 \"B\"") + pad("J4", "45 25", "2 \"B\"");
    auto path = [](int net, const string& a, const string& b, const string& c, const string& d) {
        auto k = to_string(net);
        auto s = segment(net, a, b, k + "a") + segment(net, b, c, k + "b") + segment(net, c, d, k + "c");
        for (auto i = s.find("F.Cu"); i != string::npos; i = s.find("F.Cu")) s[i] = 'B';
        return s;
    };
    common += path(1, "20 25", "20 15", "50 15", "50 35") +
              path(2, "25 35", "25 45", "45 45", "45 25");
    Files f;
    f.save("base", board(common));
    auto a = segment(1, "20 25", "50 35", "first", true);
    auto b = segment(2, "25 35", "45 25", "second", true);
    f.save("A", board(common + a + text_item("noise", "review", 60)));
    f.save("B", board(common + b));
    auto original = f.read("A");
    auto json = f.cli(1, {"merge-driver", "--base", f.name("base"), "--ours", f.name("A"),
        "--theirs", f.name("B"), "--out", f.name("A"), "--report", f.name("result")});
    INFO(json);
    CHECK(json.find("ours/kicad_pcb/segment/" + uid("first")) != string::npos);
    CHECK(json.find("theirs/kicad_pcb/segment/" + uid("second")) != string::npos);
    CHECK(json.find(uid("noise")) == string::npos);
    CHECK(json.find("\"copper_box_nm\":[") != string::npos);
    CHECK(f.read("result") == json);
    CHECK(f.read("A") == original);
}

TEST_CASE("The contract bisector excludes unrelated edits and replays the crate resource", "[merge964][live]") {
    live();
    const Design base{board(), {}};
    const Design a{board(text_item("left", "TX", 20) + text_item("noise1", "test", 40)), {}};
    const Design b{board(text_item("right", "RX", 30) + text_item("noise2", "test", 50)), {}};
    Options options;
    options.guarantees = [](const Design& d) {
        kr::crate::Module module;
        module.name = "radio";
        module.version = "1.0.0";
        module.thermal = {310000, 320000, 500, 10000, 350000, 5000};
        module.em = {20, 10, 60, 30, 1000, 20};
        module.fab = {1500, 1700, 4, 100, 100, 200, 5000, 4000, 3000};
        module.files = {{"design.kicad_pcb", d.primary}};
        const kr::EcoSeed seed{9, 6, 4};
        const kr::crate::Catalog catalog{{{"radio", kr::eco_public_key(seed)}}, {kr::crate::pack(module, seed)},
                                         {{"radio", "1.0.0"}}};
        kr::crate::Board site;
        site.sites["radio"] = {5000, 4000, 3000, 1000, 20};
        site.ambient_mk = 300000;
        site.edge_mk = 310000;
        site.thickness_um = 1600;
        site.layers = 4;
        site.trace_um = site.space_um = 100;
        site.drill_um = 200;
        for (auto key : {"left", "right"})
            if (d.primary.find(uid(key)) != string::npos) site.ambient_mk += 6000;
        return failures(kr::crate::prove(catalog, kr::crate::resolve(catalog), site));
    };
    auto result = three_way(base, a, b, options);
    INFO(result.json());
    CHECK(result.conflict.starts_with("contract/"));
    REQUIRE(result.witness.size() == 2);
    CHECK(result.json().find(uid("left")) != string::npos);
    CHECK(result.json().find(uid("right")) != string::npos);
    CHECK(result.json().find(uid("noise1")) == string::npos);
    CHECK(result.json().find(uid("noise2")) == string::npos);
}
} // namespace
