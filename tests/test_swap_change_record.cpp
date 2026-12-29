// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
// KiCad 10.0.9 swap change record, inverse record, Specctra (was_is ...),
// and post-apply schematic-netlist vs board comparator (plan item 260).
#include <catch2/catch_test_macros.hpp>
#include <catch2/matchers/catch_matchers_string.hpp>

#include <cstdint>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <sstream>
#include <stdexcept>
#include <string>
#include <vector>

#include "fixtures.hpp"
#include "kr/board_input.hpp"
#include "kr/cli.hpp"
#include "kr/dsn_reader.hpp"
#include "kr/input_referee.hpp"
#include "kr/place_route_loop.hpp"
#include "kr/router.hpp"
#include "kr/ses_reader.hpp"
#include "kr/ses_writer.hpp"
#include "kr/swap_change_record.hpp"
#include "route_checks.hpp"

using Catch::Matchers::ContainsSubstring;
using namespace kr;
namespace fs = std::filesystem;

namespace {

using TextPairs = std::vector<std::pair<std::string, std::string>>;

std::string footprint_kicad10(const std::string& ref, int x, const TextPairs& pads) {
    std::string out = "  (footprint \"Test:Part\" (layer \"F.Cu\") (at " + std::to_string(x) + " 5)\n" +
                      "    (property \"Reference\" \"" + ref + "\" (at 0 -2) (layer \"F.SilkS\"))\n";
    int y = 0;
    for (const auto& [pad, net] : pads) {
        out += "    (pad \"" + pad + "\" smd rect (at 0 " + std::to_string(y++) +
               ") (size 0.5 0.5) (layers \"F.Cu\")";
        if (!net.empty()) out += " (net \"" + net + "\")";
        out += ")\n";
    }
    return out + "  )\n";
}

std::string board_kicad10(const std::string& more = "") {
    return "(kicad_pcb (version 20260206) (generator \"pcbnew\")\n"
           "  (layers (0 \"F.Cu\" signal) (2 \"B.Cu\" signal) (25 \"Edge.Cuts\" user))\n" +
           footprint_kicad10("U1", 5, {{"1", "D0"}, {"2", "D1"}, {"3", ""}, {"4", "CLK"}, {"5", "S0"}, {"6", "S1"}}) +
           footprint_kicad10("U2", 15, {{"1", "OE"}, {"2", "A_IN"}, {"18", "A_OUT"}, {"4", "B_IN"}, {"16", "B_OUT"}}) +
           footprint_kicad10("J1", 25, {{"1", "L0_P"}, {"2", "L0_N"}, {"3", "L1_P"}, {"4", "L1_N"}, {"SH", ""}}) +
           more + ")\n";
}

std::string board_numeric_nets() {
    return "(kicad_pcb (version 20240108) (generator \"pcbnew\")\n"
           "  (layers (0 \"F.Cu\" signal) (2 \"B.Cu\" signal) (25 \"Edge.Cuts\" user))\n"
           "  (net 0 \"\")\n"
           "  (net 1 \"D0\")\n"
           "  (net 2 \"D1\")\n"
           "  (footprint \"Test:Part\" (layer \"F.Cu\") (at 5 5)\n"
           "    (property \"Reference\" \"U1\" (at 0 -2) (layer \"F.SilkS\"))\n"
           "    (pad \"1\" smd rect (at 0 0) (size 0.5 0.5) (layers \"F.Cu\") (net 1 \"D0\"))\n"
           "    (pad \"2\" smd rect (at 0 1) (size 0.5 0.5) (layers \"F.Cu\") (net 2 \"D1\"))\n"
           "  )\n"
           ")\n";
}

const std::string kContract = R"({
  "schema_version": 1,
  "groups": [
    {"name": "data", "type": "pins", "ref": "U1", "pins": ["1", "2", "3"]},
    {"name": "select", "type": "pins", "ref": "U1", "pins": ["5", "6"]},
    {"name": "buffer", "type": "channels", "ref": "U2", "channels": [
      {"name": "A", "terminals": {"in": "2", "out": "18"}},
      {"name": "B", "terminals": {"in": "4", "out": "16"}}]},
    {"name": "lanes", "type": "pairs", "ref": "J1", "pairs": [
      {"name": "L0", "p": "1", "n": "2"},
      {"name": "L1", "p": "3", "n": "4"}]}
  ]
})";

std::string moves_json(const TextPairs& moves) {
    std::string out = "{\"schema_version\": 1, \"moves\": [";
    const char* sep = "";
    for (const auto& [from, to] : moves) {
        out += sep;
        out += "{\"from\": \"" + from + "\", \"to\": \"" + to + "\"}";
        sep = ", ";
    }
    return out + "]}";
}

std::string make_netlist(const std::vector<std::pair<std::string, TextPairs>>& nets) {
    std::string out =
        "(export (version \"E\")\n"
        "  (design (source \"fixture.kicad_sch\") (tool \"Eeschema 10.0.9\"))\n"
        "  (nets\n";
    int code = 1;
    for (const auto& [name, nodes] : nets) {
        out += "    (net (code \"" + std::to_string(code++) + "\") (name \"" + name + "\")\n";
        for (const auto& [ref, pin] : nodes) {
            out += "      (node (ref \"" + ref + "\") (pin \"" + pin +
                   "\") (pinfunction \"P\") (pintype \"bidirectional\"))\n";
        }
        out += "    )\n";
    }
    out += "  )\n)\n";
    return out;
}

struct TempDir {
    fs::path path;
    TempDir()
        : path(fs::temp_directory_path() /
               ("kr_item260_" + std::to_string(reinterpret_cast<std::uintptr_t>(this)))) {
        fs::create_directories(path);
    }
    ~TempDir() {
        std::error_code ec;
        fs::remove_all(path, ec);
    }
    TempDir(const TempDir&) = delete;
    TempDir& operator=(const TempDir&) = delete;
    std::string write(const std::string& name, const std::string& text) const {
        std::ofstream(path / name, std::ios::binary) << text;
        return (path / name).string();
    }
    std::string read(const std::string& name) const {
        std::ifstream in(path / name, std::ios::binary);
        return {std::istreambuf_iterator<char>(in), {}};
    }
};

struct CliResult {
    int code;
    std::string out, err;
};

CliResult cli(const std::vector<std::string>& args) {
    std::ostringstream out, err;
    const int code = run_cli(args, out, err);
    return {code, out.str(), err.str()};
}

const std::string pair_contract = R"({
  "schema_version": 1,
  "groups": [
    {"name":"lanes","ref":"J1","type":"pairs","pairs":[
      {"name":"A","p":"1","n":"2"},{"name":"B","p":"3","n":"4"}]},
    {"name":"source","ref":"U1","type":"pairs","allow_polarity_reversal":true,"pairs":[
      {"name":"A","p":"1","n":"2"},{"name":"B","p":"3","n":"4"}]}
  ]
})";

// A keepout separates the two channels on both copper layers. In the skew
// trial both source pairs face the upper channel and B_N has a 0.3 mm offset.
std::string pair_board(bool crossed, const std::string& extra = "", bool skew_trial = false) {
    const std::string text = R"((kicad_pcb (version 20260206) (generator "pcbnew")
      (layers (0 "F.Cu" signal) (2 "B.Cu" signal) (25 "Edge.Cuts" user))
      (gr_rect (start 0 0) (end 9 7) (stroke (width 0.1) (type default)) (layer "Edge.Cuts"))
      (zone (net "") (layers "F.Cu" "B.Cu") (keepout (tracks not_allowed) (vias not_allowed))
        (polygon (pts (xy 0 3.9) (xy 9 3.9) (xy 9 4) (xy 0 4))))
    )";
    const auto part = [](const std::string& ref, int x, std::string top, std::string bottom, bool offset = false) {
        const std::string bp = offset ? "0 2.8" : "0 5";
        const std::string bn = offset ? "0.3 3.3" : "0 5.5";
        return " (footprint \"Test:Pair\" (layer \"F.Cu\") (at " + std::to_string(x) + " 0)\n"
               "  (property \"Reference\" \"" + ref + "\" (at 0 0) (layer \"F.SilkS\"))\n"
               "  (pad \"1\" smd rect (at 0 1.5) (size 0.5 0.25) (layers \"F.Cu\") (net \"" + top + "_P\"))\n"
               "  (pad \"2\" smd rect (at 0 2) (size 0.5 0.25) (layers \"F.Cu\") (net \"" + top + "_N\"))\n"
               "  (pad \"3\" smd rect (at " + bp + ") (size 0.5 0.25) (layers \"F.Cu\") (net \"" + bottom + "_P\"))\n"
               "  (pad \"4\" smd rect (at " + bn + ") (size 0.5 0.25) (layers \"F.Cu\") (net \"" + bottom + "_N\")))\n";
    };
    const auto source = part("U1", 2, "A", "B", skew_trial);
    return text + source + part("J1", 7, crossed ? "B" : "A", crossed ? "A" : "B") + extra + ")\n";
}

}  // namespace

TEST_CASE("pair swap: route both assignments and verify the winning copper", "[swap_contract][item261]") {
    const auto contract = parse_swap_contract_json(pair_contract);
    DiffPairRouteOptions options;
    options.max_expansions = 500;
    options.allow_vias = false;
    for (bool crossed : {true, false}) {
        CAPTURE(crossed);
        const auto pcb = read_kicad_pcb(pair_board(crossed));
        const auto result = select_pair_swap(pcb, contract, "lanes", std::nullopt, {}, options);
        REQUIRE(result.selected.accepted);
        CHECK(result.original.opens == (crossed ? 4 : 0));
        CHECK(result.proposed.opens == (crossed ? 0 : 4));
        CHECK(result.selected.moves.size() == (crossed ? 4 : 0));
        const auto trial = read_kicad_pcb(result.routed_pcb_text);
        REQUIRE(trial.vias.empty());
        const auto board = build_verifier_board_from_kicad_pcb(trial, extract_placement_board(trial), nullptr);
        RouteResult copper;
        copper.nets.resize(board.nets.size());
        for (const auto& s : trial.segments) {
            copper.nets.at(board.net_index(s.net_name)).wires.push_back(
                {board.layer_index(s.layer), s.width_um, {{s.start_um.x, -s.start_um.y}, {s.end_um.x, -s.end_um.y}}});
        }
        const auto violations = verify_routes(board, copper, {});
        for (const auto& violation : violations) UNSCOPED_INFO(violation.what);
        CHECK(violations.empty());
        REQUIRE(board.nets.size() == 4);
        for (int i = 0; i < 4; ++i) CHECK(krtest::copper_connected(board, copper, i));
    }

    // Both routes fail at the same expansion limit. Keep the original even on the crossed board.
    options.max_expansions = 1;
    const auto tie = select_pair_swap(read_kicad_pcb(pair_board(true)), contract, "lanes", std::nullopt, {}, options);
    REQUIRE(tie.selected.accepted);
    CHECK(tie.original == tie.proposed);
    CHECK(tie.selected.moves.empty());
    CHECK(PairSwapScore{0, 1000} < PairSwapScore{2, 0});
}

TEST_CASE("pair swap: less measured skew breaks a tie in opens", "[swap_contract][item261]") {
    const auto pcb = read_kicad_pcb(pair_board(true, "", true));
    DiffPairRouteOptions options;
    options.max_expansions = 3000;
    options.allow_vias = false;
    const auto trial = select_pair_swap(pcb, parse_swap_contract_json(pair_contract), "lanes", std::nullopt, {}, options);
    REQUIRE(trial.selected.accepted);
    CHECK(trial.original.opens == 2);
    CHECK(trial.proposed.opens == 2);
    CHECK(trial.original.total_abs_skew_nm > trial.proposed.total_abs_skew_nm);
    CHECK(trial.selected.moves.size() == 4);
}

TEST_CASE("pair swap: permission applies to one device and one complete group", "[swap_contract][item261]") {
    const auto contract = parse_swap_contract_json(pair_contract);
    const auto pcb = read_kicad_pcb(pair_board(false));
    auto check = [&](const TextPairs& moves, SwapRefusalCode code) {
        const auto result = select_pair_swap(pcb, contract, "lanes", parse_swap_permutation_json(moves_json(moves)), {});
        CHECK_FALSE(result.selected.accepted);
        REQUIRE_FALSE(result.selected.refusals.empty());
        CHECK(result.selected.refusals.front().code == code);
        CHECK(result.selected.moves.empty());
        CHECK(result.selected.inverse.empty());
        CHECK(result.routed_pcb_text.empty());
    };
    check({{"J1:1", "J1:3"}, {"J1:3", "J1:1"}}, SwapRefusalCode::PairSplit);
    check({{"J1:1", "J1:2"}, {"J1:2", "J1:1"}}, SwapRefusalCode::PolarityReversed);
    check({{"J1:1", "J1:4"}, {"J1:2", "J1:3"}, {"J1:3", "J1:1"}, {"J1:4", "J1:2"}},
          SwapRefusalCode::PolarityReversed);
    check({{"U1:1", "U1:2"}, {"U1:2", "U1:1"}}, SwapRefusalCode::OutsideContract);
    const auto reversal = parse_swap_permutation_json(moves_json({{"U1:1", "U1:2"}, {"U1:2", "U1:1"}}));
    DiffPairRouteOptions options;
    options.max_expansions = 500;
    options.allow_vias = false;
    const auto allowed = select_pair_swap(pcb, contract, "source", reversal, {}, options);
    REQUIRE(allowed.selected.accepted);
    CHECK(allowed.original.opens == 0);
    CHECK(allowed.selected.moves.empty());
    const auto reversed = read_kicad_pcb(apply_verified_swap_to_pcb(pcb, contract, reversal).swapped_pcb_text);
    const auto corrected = select_pair_swap(reversed, contract, "source", reversal, {}, options);
    REQUIRE(corrected.selected.accepted);
    CHECK(corrected.proposed.opens == 0);
    CHECK(corrected.selected.moves == reversal);
    const auto change = build_swap_change_record(reversed, corrected.selected);
    REQUIRE(change.accepted);
    CHECK(apply_swap_direction_to_pcb_text(pcb.raw_text, change.inverse) == reversed.raw_text);
    CHECK_THROWS_AS(select_pair_swap(pcb, contract, "unknown", std::nullopt, {}), std::invalid_argument);
    const auto routed = read_kicad_pcb(allowed.routed_pcb_text);
    CHECK_THROWS_WITH(select_pair_swap(routed, contract, "lanes", std::nullopt, {}), ContainsSubstring("copper"));
    const auto stub = read_kicad_pcb(pair_board(false, footprint_kicad10("U3", 4, {{"1", "A_P"}})));
    CHECK_THROWS_WITH(select_pair_swap(stub, contract, "lanes", std::nullopt, {}), ContainsSubstring("point-to-point"));

    auto pair = discover_diff_pairs_by_name(pcb).at(0);
    KiCadEditSet edits;
    edits.upsert_properties = {encode_pair_intent_property(pair)};
    const auto fixed = read_kicad_pcb(pcb.write_with_edits(edits));
    CHECK_THROWS_WITH(select_pair_swap(fixed, contract, "lanes", std::nullopt, {}), ContainsSubstring("endpoints"));
    std::swap(pair.net_p, pair.net_n);
    edits.upsert_properties = {encode_pair_intent_property(pair)};
    const auto conflict = read_kicad_pcb(pcb.write_with_edits(edits));
    CHECK_THROWS_WITH(select_pair_swap(conflict, contract, "lanes", std::nullopt, {}), ContainsSubstring("conflicts"));
}

TEST_CASE("pair swap: each leg must cover both pads before a trial can count", "[item261][swap_contract]") {
    const auto pcb = read_kicad_pcb(pair_board(true));
    const auto contract = parse_swap_contract_json(pair_contract);
    auto pair = discover_diff_pairs_by_name(pcb).at(0);
    REQUIRE(pair.net_p == "A_P");
    const auto with_pair = [&] {
        KiCadEditSet edits;
        edits.upsert_properties = {encode_pair_intent_property(pair)};
        return read_kicad_pcb(pcb.write_with_edits(edits));
    };
    DiffPairRouteOptions options;
    options.max_expansions = 500;
    options.allow_vias = false;
    SECTION("explicit endpoints cover the original but conflict with the proposed assignment") {
        const auto fixed = with_pair();
        const auto same = select_pair_swap(fixed, contract, "lanes", std::vector<SwapMove>{}, {}, options);
        REQUIRE(same.selected.accepted);
        CHECK(same.selected.moves.empty());
        CHECK_THROWS_WITH(select_pair_swap(fixed, contract, "lanes", std::nullopt, {}, options),
                          ContainsSubstring("endpoints"));
    }
    SECTION("the explicit pads belong to the proposal only") {
        pair.load_p->pad_number = "1";
        pair.load_n->pad_number = "2";
        CHECK_THROWS_WITH(select_pair_swap(with_pair(), contract, "lanes", std::nullopt, {}, options),
                          ContainsSubstring("endpoints"));
    }
    SECTION("the router can infer the other pad at either end") {
        pair.load_p.reset();
        pair.load_n.reset();
        for (bool reverse_direction : {false, true}) {
            if (reverse_direction) {
                std::swap(pair.source_p, pair.load_p);
                std::swap(pair.source_n, pair.load_n);
            }
            const auto result = select_pair_swap(with_pair(), contract, "lanes", std::nullopt, {}, options);
            REQUIRE(result.selected.accepted);
            CHECK(result.original.opens == 4);
            CHECK(result.proposed.opens == 0);
            CHECK(result.selected.moves.size() == 4);
        }
    }
}

TEST_CASE("pair swap: a trial needs one attempted result per logical pair", "[item261][swap_contract]") {
    const auto pcb = read_kicad_pcb(pair_board(false));
    const auto intents = discover_diff_pairs_by_name(pcb);
    auto trial = route_diff_pairs(pcb, intents, {});
    REQUIRE(trial.pairs.size() == 2);
    REQUIRE(trial.all_routed);
    REQUIRE_NOTHROW(kr::detail::validate_pair_swap_trial(trial, intents));
    SECTION("one result is missing") { trial.pairs.pop_back(); }
    SECTION("one result occurs twice") { trial.pairs.back() = trial.pairs.front(); }
    SECTION("a pair has no search attempt") { trial.pairs.back().attempts = 0; }
    SECTION("the result has no endpoint path") { trial.pairs.back().metrics.endpoints_connected = false; }
    SECTION("the result count does not match the request") { --trial.pairs_requested; }
    CHECK_THROWS_AS(kr::detail::validate_pair_swap_trial(trial, intents), std::runtime_error);
}

TEST_CASE("cli: invalid pair trials write no board or change record", "[cli][item261][swap_change_record]") {
    const TempDir d;
    const auto pcb = read_kicad_pcb(pair_board(true));
    auto pair = discover_diff_pairs_by_name(pcb).at(0);
    pair.load_p.reset();
    pair.load_n.reset();
    std::string expected = "endpoints";
    SECTION("the positive leg uses one pad twice") { pair.load_p = pair.source_p; }
    SECTION("the negative leg uses one pad twice") { pair.load_n = pair.source_n; }
    SECTION("both legs use one pad twice") {
        pair.load_p = pair.source_p;
        pair.load_n = pair.source_n;
    }
    SECTION("the router refuses the layer before search") {
        pair.source_p.reset();
        pair.source_n.reset();
        pair.allowed_layers = {"NO_SUCH_LAYER"};
        expected = "no valid copper layers";
    }
    SECTION("the router refuses the gap before search") {
        pair.source_p.reset();
        pair.source_n.reset();
        pair.preferred_gap_um = 0;
        expected = "impossible differential pair gap";
    }
    KiCadEditSet edits;
    edits.upsert_properties = {encode_pair_intent_property(pair)};
    const auto board = d.write("in.kicad_pcb", pcb.write_with_edits(edits));
    const auto contract = d.write("contract.json", pair_contract);
    const auto change = (d.path / "change.json").string();
    const auto output = (d.path / "out.kicad_pcb").string();
    const auto result = cli({"--input", board, "--swap-contract", contract, "--swap-pairs", "lanes",
                             "--swap-change-record", change, "--output", output});
    CHECK(result.code == kExitError);
    CHECK_THAT(result.err, ContainsSubstring(expected));
    CHECK(result.out.empty());
    CHECK_FALSE(fs::exists(change));
    CHECK_FALSE(fs::exists(output));
}

TEST_CASE("cli: bus selection writes a reversible pad change and leaves the declared board alone on a tie",
          "[cli][pin_assignment][swap_change_record]") {
    TempDir files;
    const auto board = files.write("bus.kicad_pcb", pair_board(true));
    const auto contract = files.write("contract.json", R"({"schema_version":1,"groups":[
        {"name":"data","ref":"J1","type":"pins","pins":["1","2","3","4"]}]})");
    const auto output = (files.path / "out.kicad_pcb").string();
    const auto back = (files.path / "original.kicad_pcb").string();
    const auto change = (files.path / "change.json").string();
    const auto run = cli({"--input", board, "--swap-bus-pins", "data", "--swap-contract", contract,
                          "--threads", "4", "--output", output, "--swap-change-record", change});
    INFO(run.err);
    REQUIRE(run.code == kExitOk);
    CHECK_THAT(run.out, ContainsSubstring("\"original_opens\": 4"));
    CHECK_THAT(run.out, ContainsSubstring("\"selected_opens\": 0"));
    CHECK_THAT(run.out, ContainsSubstring("\"connections_tried\": 28"));
    CHECK(files.read("out.kicad_pcb") == pair_board(false));
    CHECK(files.read("bus.kicad_pcb") == pair_board(true));
    CHECK(cli({"--input", output, "--revert-swap-record", change, "--output", back}).code == kExitOk);
    CHECK(files.read("original.kicad_pcb") == pair_board(true));
    const auto unchanged = cli({"--input", output, "--swap-contract", contract, "--swap-bus-pins", "data",
                                "--output", back});
    REQUIRE(unchanged.code == kExitOk);
    CHECK_THAT(unchanged.out, ContainsSubstring("\"trials\": 0"));
    CHECK(files.read("original.kicad_pcb") == pair_board(false));
    CHECK(cli({"--input", board, "--swap-bus-pins", "data"}).code == kExitUsage);
    for (const auto* flag : {"--swap-pairs", "--swap-permutation", "--swap-bus-pins"})
        CHECK(cli({"--input", board, "--swap-contract", contract, "--swap-bus-pins", "data", flag, "x"}).code ==
              kExitUsage);
    CHECK(cli({"--input", board, "--swap-contract", contract, "--swap-channels", "--swap-bus-pins", "data"}).code ==
          kExitUsage);
    CHECK(cli({"--input", board, "--swap-contract", contract, "--swap-bus-pins", "missing"}).code == kExitError);
    CHECK(cli({"--input", board, "--preflight", "--threads", "4"}).code == kExitUsage);
}

TEST_CASE("cli: --swap-pairs writes only the selected pad ECO and its inverse", "[cli][swap_change_record][item261]") {
    const TempDir d;
    const auto board = d.write("in.kicad_pcb", pair_board(true));
    const auto contract = d.write("contract.json", pair_contract);
    const auto change = (d.path / "change.json").string();
    const auto output = (d.path / "out.kicad_pcb").string();
    const auto back = (d.path / "back.kicad_pcb").string();
    const auto result = cli({"--input", board, "--swap-pairs", "lanes", "--swap-contract", contract,
                             "--swap-change-record", change, "--output", output});
    INFO(result.err);
    REQUIRE(result.code == kExitOk);
    CHECK_THAT(result.out, ContainsSubstring(R"("selected": "proposed")"));
    CHECK(d.read("out.kicad_pcb") == pair_board(false));
    const auto record = parse_swap_change_record_json(d.read("change.json"));
    REQUIRE(record.accepted);
    CHECK(record.forward.final_assignments.size() == 4);
    CHECK(parse_ses_was_is(record.forward.was_is_ses) == record.forward.moves);
    CHECK(parse_ses_was_is(record.inverse.was_is_ses) == record.inverse.moves);
    CHECK(cli({"--input", output, "--revert-swap-record", change, "--output", back}).code == kExitOk);
    CHECK(d.read("back.kicad_pcb") == pair_board(true));

    const auto moves = d.write("bad.json", moves_json({{"J1:1", "J1:2"}, {"J1:2", "J1:1"}}));
    const auto refused = cli({"--input", board, "--swap-contract", contract, "--swap-pairs", "lanes",
                              "--swap-permutation", moves, "--swap-change-record", change, "--output", back});
    CHECK(refused.code == kExitPartial);
    CHECK_THAT(refused.out, ContainsSubstring("swap.polarity_reversed"));
    CHECK_FALSE(parse_swap_change_record_json(d.read("change.json")).accepted);
    CHECK(d.read("back.kicad_pcb") == pair_board(true));
    CHECK(cli({"--input", board, "--swap-pairs", "lanes"}).code == kExitUsage);
    CHECK(cli({"--input", board, "--swap-pairs", "lanes", "--swap-contract", contract, "--swap-channels"}).code ==
          kExitUsage);
}

TEST_CASE("swap change record: Specctra pin reference formatting and (was_is ...) round-trip",
          "[swap_change_record][ses][item260]") {
    CHECK(format_ses_pin_ref({"U1", "1"}) == "U1-1");
    CHECK(format_ses_pin_ref({"TA-1", "2"}) == "\"TA-1\"-2");
    CHECK(format_ses_pin_ref({"U1", "A-1"}) == "U1-\"A-1\"");
    CHECK(format_ses_pin_ref({"R 7", "B 2"}) == "\"R 7\"-\"B 2\"");
    CHECK_THROWS_AS(format_ses_pin_ref({"", "1"}), std::invalid_argument);
    CHECK_THROWS_AS(format_ses_pin_ref({"U1", ""}), std::invalid_argument);
    CHECK_THROWS_AS(format_ses_pin_ref({"U\"1", "1"}), std::invalid_argument);
    CHECK_THROWS_AS(format_ses_pin_ref({"U1", "1\n"}), std::invalid_argument);

    // Empty and identity-only moves produce no (was_is ...) block.
    CHECK(format_ses_was_is({}).empty());
    CHECK(format_ses_was_is({{{"U1", "1"}, {"U1", "1"}}}).empty());

    const std::vector<SwapMove> moves = {
        {{"TA-1", "2"}, {"TA-1", "1"}},
        {{"TA-1", "1"}, {"TA-1", "2"}},
        {{"U1", "A-1"}, {"U1", "A-2"}},
        {{"U1", "A-2"}, {"U1", "A-1"}},
        {{"U1", "A-2"}, {"U1", "A-1"}},  // duplicate collapsed
    };
    const std::string block = format_ses_was_is(moves);
    CHECK_THAT(block, ContainsSubstring("(was_is\n"));
    CHECK_THAT(block, ContainsSubstring("(pins \"TA-1\"-1 \"TA-1\"-2)"));
    CHECK_THAT(block, ContainsSubstring("(pins U1-\"A-1\" U1-\"A-2\")"));
    const auto parsed = parse_ses_was_is(block);
    REQUIRE(parsed.size() == 4);
    CHECK(parsed[0] == SwapMove{{"TA-1", "1"}, {"TA-1", "2"}});
    CHECK(parsed[1] == SwapMove{{"TA-1", "2"}, {"TA-1", "1"}});
    CHECK(parsed[2] == SwapMove{{"U1", "A-1"}, {"U1", "A-2"}});
    CHECK(parsed[3] == SwapMove{{"U1", "A-2"}, {"U1", "A-1"}});

    // Malformed (was_is ...) inputs are rejected cleanly.
    CHECK_THROWS_AS(parse_ses_was_is("(pcb x)"), std::invalid_argument);
    CHECK_THROWS_AS(parse_ses_was_is("(was_is atom)"), std::invalid_argument);
    CHECK_THROWS_AS(parse_ses_was_is("(was_is (other U1-1 U1-2))"), std::invalid_argument);
    CHECK_THROWS_AS(parse_ses_was_is("(was_is (pins U1-1))"), std::invalid_argument);
    CHECK_THROWS_AS(parse_ses_was_is("(was_is (pins (nested) U1-2))"), std::invalid_argument);
    CHECK_THROWS_AS(parse_ses_was_is("(was_is (pins nodash U1-2))"), std::invalid_argument);
    CHECK(parse_ses_was_is("(session s (base_design d) (routes))").empty());
}

TEST_CASE("swap change record: write_ses omits (was_is) when empty and emits it when swaps exist",
          "[swap_change_record][ses][item260]") {
    krtest::BoardSpec s;
    s.comps = {{"SMD1", "U1", 4000, 5000}, {"SMD1", "U2", 16000, 5000}};
    s.nets = {{"D0", {"U1-1", "U2-1"}}};
    const Board b = read_dsn(krtest::make_dsn(s));
    RouterOptions o;
    o.edge_clearance_um = 300;
    const RouteResult r = route_board(b, o);
    REQUIRE(r.nets[0].complete());

    std::ostringstream ses_default, ses_empty, ses_identity, ses_swapped;
    write_ses(ses_default, b, r, "b.ses", "b.dsn");
    write_ses(ses_empty, b, r, "b.ses", "b.dsn", {});
    write_ses(ses_identity, b, r, "b.ses", "b.dsn", {{{"U1", "1"}, {"U1", "1"}}});
    CHECK(ses_default.str() == ses_empty.str());
    CHECK(ses_default.str() == ses_identity.str());
    CHECK(ses_default.str().find("was_is") == std::string::npos);

    const std::vector<SwapMove> swap = {{{"U1", "1"}, {"U1", "2"}}, {{"U1", "2"}, {"U1", "1"}}};
    write_ses(ses_swapped, b, r, "b.ses", "b.dsn", swap);
    const std::string swapped_text = ses_swapped.str();
    CHECK_THAT(swapped_text, ContainsSubstring("  (was_is\n    (pins U1-1 U1-2)\n    (pins U1-2 U1-1)\n  )\n"));
    CHECK(parse_ses_was_is(swapped_text) == swap);
    // ses_reader still parses the session cleanly with (was_is ...) present.
    const SesData loaded = read_ses(swapped_text);
    CHECK(loaded.wires.size() == r.nets[0].wires.size());
}

TEST_CASE("swap change record: forward + inverse restores board byte-for-byte including netless pad and pairs",
          "[swap_change_record][item260]") {
    const std::string original = board_kicad10();
    const KiCadPcb pcb = read_kicad_pcb(original);
    const SwapContract contract = parse_swap_contract_json(kContract);
    // 3-pin cycle including netless pad U1:3, channel swap on U2, and differential pair swap on J1.
    const auto moves = parse_swap_permutation_json(moves_json({
        {"U1:1", "U1:2"}, {"U1:2", "U1:3"}, {"U1:3", "U1:1"},
        {"U2:2", "U2:4"}, {"U2:4", "U2:2"}, {"U2:18", "U2:16"}, {"U2:16", "U2:18"},
        {"J1:1", "J1:3"}, {"J1:3", "J1:1"}, {"J1:2", "J1:4"}, {"J1:4", "J1:2"},
    }));
    const SwapRecord verified = verify_swap_permutation(pcb, contract, moves);
    REQUIRE(verified.accepted);

    std::string swapped_text;
    const SwapChangeRecord rec = build_swap_change_record(pcb, verified, &swapped_text);
    REQUIRE(rec.accepted);
    CHECK(rec.kicad_version == "10.0.9");
    CHECK(rec.back_annotation_method == "kicad_pcb_update_schematic_from_pcb");
    CHECK(rec.board_sha256_before == input_sha256(original));
    CHECK(rec.board_sha256_after == input_sha256(swapped_text));
    CHECK(rec.board_sha256_before != rec.board_sha256_after);
    CHECK(rec.forward.moves.size() == 11);
    CHECK(rec.inverse.moves.size() == 11);
    CHECK(rec.forward.final_assignments.size() == 11);
    CHECK(rec.inverse.final_assignments.size() == 11);
    CHECK_FALSE(rec.forward.was_is_ses.empty());
    CHECK_FALSE(rec.inverse.was_is_ses.empty());
    CHECK(parse_ses_was_is(rec.forward.was_is_ses) == rec.forward.moves);
    CHECK(parse_ses_was_is(rec.inverse.was_is_ses) == rec.inverse.moves);
    CHECK_FALSE(rec.forward.procedure.empty());
    CHECK_FALSE(rec.inverse.procedure.empty());

    // JSON round-trip preserves exact fields and is directly readable by --eco-in (parse_eco_swap_json).
    const std::string json = format_swap_change_record_json(rec);
    const SwapChangeRecord parsed = parse_swap_change_record_json(json);
    CHECK(parsed.accepted);
    CHECK(parsed.board_sha256_before == rec.board_sha256_before);
    CHECK(parsed.board_sha256_after == rec.board_sha256_after);
    CHECK(parsed.forward.moves == rec.forward.moves);
    CHECK(parsed.inverse.moves == rec.inverse.moves);
    CHECK(parsed.inverse.omit_net_clause_pads == rec.inverse.omit_net_clause_pads);
    CHECK(parse_swap_was_is_json(json) == rec.forward.moves);

    // Input referee accepts the swapped board when given the change record as ECO.
    InputRefereeOptions ref_opt;
    ref_opt.eco = parse_eco_swap_json(json);
    CHECK(verify_board_against_input(pcb, read_kicad_pcb(swapped_text), ref_opt).passed);

    // Applying forward and then inverse from the parsed JSON restores the board byte-for-byte!
    const std::string fwd_applied = apply_swap_direction_to_pcb_text(original, parsed.forward);
    CHECK(fwd_applied == swapped_text);
    const std::string reverted = apply_swap_direction_to_pcb_text(fwd_applied, parsed.inverse);
    CHECK(reverted == original);
    CHECK(input_sha256(reverted) == rec.board_sha256_before);

    // KiCad 6-9 numeric net format also restores byte-for-byte.
    const std::string num_orig = board_numeric_nets();
    const KiCadPcb num_pcb = read_kicad_pcb(num_orig);
    const SwapContract num_contract =
        parse_swap_contract_json(R"({"schema_version": 1, "groups": [{"name": "d", "type": "pins", "ref": "U1", "pins": ["1", "2"]}]})");
    const SwapRecord num_ver =
        verify_swap_permutation(num_pcb, num_contract, parse_swap_permutation_json(moves_json({{"U1:1", "U1:2"}, {"U1:2", "U1:1"}})));
    REQUIRE(num_ver.accepted);
    std::string num_swapped;
    const SwapChangeRecord num_rec = build_swap_change_record(num_pcb, num_ver, &num_swapped);
    REQUIRE(num_rec.accepted);
    CHECK(apply_swap_direction_to_pcb_text(num_swapped, num_rec.inverse) == num_orig);
}

TEST_CASE("swap change record: refused record stays empty and JSON parser rejects malformed inputs",
          "[swap_change_record][item260]") {
    const KiCadPcb pcb = read_kicad_pcb(board_kicad10());
    const SwapContract contract = parse_swap_contract_json(kContract);
    const auto bad_moves = parse_swap_permutation_json(moves_json({{"U2:2", "U2:4"}, {"U2:4", "U2:2"}}));
    const SwapRecord refused = verify_swap_permutation(pcb, contract, bad_moves);
    REQUIRE_FALSE(refused.accepted);

    const SwapChangeRecord rec = build_swap_change_record(pcb, refused);
    CHECK_FALSE(rec.accepted);
    CHECK(rec.forward.moves.empty());
    CHECK(rec.inverse.moves.empty());
    CHECK(rec.board_sha256_after.empty());
    REQUIRE(rec.refusals.size() == 2);

    const std::string json = format_swap_change_record_json(rec);
    CHECK_THAT(json, ContainsSubstring("\"accepted\": false"));
    CHECK_THAT(json, ContainsSubstring("\"forward\": null"));
    CHECK_THAT(json, ContainsSubstring("\"inverse\": null"));
    const SwapChangeRecord roundtripped = parse_swap_change_record_json(json);
    CHECK_FALSE(roundtripped.accepted);
    CHECK(roundtripped.refusals.size() == 2);

    // parse_swap_was_is_json rejects refused change records and refused Item 256 swap records,
    // and accepts accepted Item 256 swap records and plain permutations.
    CHECK_THROWS_WITH(parse_swap_was_is_json(json), ContainsSubstring("refused"));
    CHECK_THROWS_WITH(parse_swap_was_is_json(format_swap_record_json(refused)), ContainsSubstring("refused"));
    const auto good_moves = parse_swap_permutation_json(moves_json({{"U1:5", "U1:6"}, {"U1:6", "U1:5"}}));
    const SwapRecord ok_rec = verify_swap_permutation(pcb, contract, good_moves);
    CHECK(parse_swap_was_is_json(format_swap_record_json(ok_rec)) == ok_rec.moves);
    CHECK(parse_swap_was_is_json(moves_json({{"U1:5", "U1:6"}, {"U1:6", "U1:5"}})) == ok_rec.moves);

    // Malformed change record JSON cases.
    CHECK_THROWS_AS(parse_swap_change_record_json("{"), std::invalid_argument);
    CHECK_THROWS_AS(parse_swap_change_record_json(R"({"schema_version": 2})"), std::invalid_argument);
    CHECK_THROWS_WITH(
        parse_swap_change_record_json(
            R"({"schema_version": 1, "kicad_version": "10.0.9", "back_annotation_method": "m", "accepted": false, "forward": {}, "inverse": null})"),
        ContainsSubstring("expected null"));
    CHECK_THROWS_WITH(
        parse_swap_change_record_json(
            R"({"schema_version": 1, "kicad_version": "10.0.9", "back_annotation_method": "m", "accepted": false, "forward": null, "inverse": null, "refusals": [{"code": "swap.nope", "group": "", "object": "", "message": ""}]})"),
        ContainsSubstring("unknown swap refusal code"));
}

TEST_CASE("swap change record: schematic netlist vs board comparator reports exact differences",
          "[swap_change_record][item260]") {
    const std::string original = board_kicad10();
    const KiCadPcb pcb = read_kicad_pcb(original);
    const std::string initial_netlist_text = make_netlist({
        {"D0", {{"U1", "1"}}},
        {"D1", {{"U1", "2"}}},
        {"unconnected-(U1-Pad3)", {{"U1", "3"}}},
        {"CLK", {{"U1", "4"}}},
        {"S0", {{"U1", "5"}}},
        {"S1", {{"U1", "6"}}},
        {"OE", {{"U2", "1"}}},
        {"A_IN", {{"U2", "2"}}},
        {"A_OUT", {{"U2", "18"}}},
        {"B_IN", {{"U2", "4"}}},
        {"B_OUT", {{"U2", "16"}}},
        {"L0_P", {{"J1", "1"}}},
        {"L0_N", {{"J1", "2"}}},
        {"L1_P", {{"J1", "3"}}},
        {"L1_N", {{"J1", "4"}}},
    });
    const SchematicNetlist netlist = parse_kicad_schematic_netlist(initial_netlist_text);
    CHECK(netlist.version == "E");
    CHECK(netlist.source == "fixture.kicad_sch");
    CHECK(netlist.tool == "Eeschema 10.0.9");

    // 1. Clean initial match (unconnected-(U1-Pad3) matches "" and mechanical shield J1:SH is ignored).
    const auto clean = compare_schematic_netlist_with_board(netlist, pcb);
    CHECK(clean.matched);
    CHECK(clean.differences.empty());
    CHECK(clean.matched_pins == 15);
    CHECK_THAT(format_schematic_board_comparison_json(clean), ContainsSubstring("\"matched\": true"));

    // 2. Apply forward swap S0 <-> S1 on board without updating schematic: reports exact 2 mismatches.
    const SwapContract contract = parse_swap_contract_json(kContract);
    const auto moves = parse_swap_permutation_json(moves_json({{"U1:5", "U1:6"}, {"U1:6", "U1:5"}}));
    std::string swapped_text;
    const auto rec = build_swap_change_record(pcb, verify_swap_permutation(pcb, contract, moves), &swapped_text);
    REQUIRE(rec.accepted);
    const KiCadPcb swapped_pcb = read_kicad_pcb(swapped_text);

    const auto mismatch = compare_schematic_netlist_with_board(netlist, swapped_pcb);
    CHECK_FALSE(mismatch.matched);
    REQUIRE(mismatch.differences.size() == 2);
    CHECK(mismatch.differences[0].kind == SchematicBoardDiffKind::NetMismatch);
    CHECK(mismatch.differences[0].ref == "U1");
    CHECK(mismatch.differences[0].pin == "5");
    CHECK(mismatch.differences[0].schematic_net == "S0");
    CHECK(mismatch.differences[0].board_net == "S1");
    CHECK(mismatch.differences[1].pin == "6");
    CHECK(mismatch.differences[1].schematic_net == "S1");
    CHECK(mismatch.differences[1].board_net == "S0");
    CHECK_THAT(format_schematic_board_comparison_json(mismatch), ContainsSubstring("\"kind\": \"net_mismatch\""));

    // 3. Extra cases: only_in_schematic, only_in_board (connected pad), and board_pad_ambiguous.
    const std::string extra_netlist_text = make_netlist({
        {"D0", {{"U1", "1"}, {"U9", "1"}}},
        {"D1", {{"U1", "2"}}},
    });
    const std::string ambig_board =
        "(kicad_pcb (version 20260206) (generator \"pcbnew\")\n"
        "  (layers (0 \"F.Cu\" signal) (2 \"B.Cu\" signal) (25 \"Edge.Cuts\" user))\n"
        "  (footprint \"Test:Part\" (layer \"F.Cu\") (at 5 5)\n"
        "    (property \"Reference\" \"U1\" (at 0 -2) (layer \"F.SilkS\"))\n"
        "    (pad \"1\" smd rect (at 0 0) (size 0.5 0.5) (layers \"F.Cu\") (net \"D0\"))\n"
        "    (pad \"1\" smd rect (at 1 0) (size 0.5 0.5) (layers \"F.Cu\") (net \"D9\"))\n"
        "    (pad \"2\" smd rect (at 0 1) (size 0.5 0.5) (layers \"F.Cu\") (net \"D1\"))\n"
        "    (pad \"7\" smd rect (at 0 2) (size 0.5 0.5) (layers \"F.Cu\") (net \"EXTRA\"))\n"
        "  )\n"
        ")\n";
    const auto extra_cmp =
        compare_schematic_netlist_with_board(parse_kicad_schematic_netlist(extra_netlist_text), read_kicad_pcb(ambig_board));
    CHECK_FALSE(extra_cmp.matched);
    REQUIRE(extra_cmp.differences.size() == 3);
    CHECK(schematic_board_diff_label(extra_cmp.differences[0].kind) == std::string("board_pad_ambiguous"));
    CHECK(schematic_board_diff_label(extra_cmp.differences[1].kind) == std::string("only_in_board"));
    CHECK(schematic_board_diff_label(extra_cmp.differences[2].kind) == std::string("only_in_schematic"));

    // 4. Malformed netlist inputs throw std::invalid_argument.
    CHECK_THROWS_AS(parse_kicad_schematic_netlist("(kicad_pcb)"), std::invalid_argument);
    CHECK_THROWS_AS(parse_kicad_schematic_netlist("(export (version \"E\"))"), std::invalid_argument);
    CHECK_THROWS_AS(parse_kicad_schematic_netlist("(export (nets (net (code \"1\"))))"), std::invalid_argument);
    CHECK_THROWS_AS(parse_kicad_schematic_netlist("(export (nets (net (name \"A\") (node (ref \"U1\")))))"),
                    std::invalid_argument);
    CHECK_THROWS_AS(parse_kicad_schematic_netlist(make_netlist({{"A", {{"U1", "1"}}}, {"B", {{"U1", "1"}}}})),
                    std::invalid_argument);
}

TEST_CASE("cli: --swap-change-record, --apply/revert-swap-record, --compare-schematic-netlist and --swap-was-is",
          "[cli][swap_change_record][item260]") {
    const TempDir d;
    const std::string original = board_kicad10();
    const auto board = d.write("board.kicad_pcb", original);
    const auto contract = d.write("contract.json", kContract);
    const auto good = d.write("good.json", moves_json({{"U1:5", "U1:6"}, {"U1:6", "U1:5"}}));
    const auto bad = d.write("bad.json", moves_json({{"U1:1", "U1:5"}, {"U1:5", "U1:1"}}));
    const auto change_path = (d.path / "change.json").string();
    const auto swapped_board = (d.path / "swapped.kicad_pcb").string();
    const auto applied_board = (d.path / "applied.kicad_pcb").string();
    const auto reverted_board = (d.path / "reverted.kicad_pcb").string();
    const auto netlist_before = d.write(
        "before.net", make_netlist({{"D0", {{"U1", "1"}}},
                                    {"D1", {{"U1", "2"}}},
                                    {"unconnected-(U1-Pad3)", {{"U1", "3"}}},
                                    {"CLK", {{"U1", "4"}}},
                                    {"S0", {{"U1", "5"}}},
                                    {"S1", {{"U1", "6"}}},
                                    {"OE", {{"U2", "1"}}},
                                    {"A_IN", {{"U2", "2"}}},
                                    {"A_OUT", {{"U2", "18"}}},
                                    {"B_IN", {{"U2", "4"}}},
                                    {"B_OUT", {{"U2", "16"}}},
                                    {"L0_P", {{"J1", "1"}}},
                                    {"L0_N", {{"J1", "2"}}},
                                    {"L1_P", {{"J1", "3"}}},
                                    {"L1_N", {{"J1", "4"}}}}));
    const auto netlist_after = d.write(
        "after.net", make_netlist({{"D0", {{"U1", "1"}}},
                                   {"D1", {{"U1", "2"}}},
                                   {"unconnected-(U1-Pad3)", {{"U1", "3"}}},
                                   {"CLK", {{"U1", "4"}}},
                                   {"S0", {{"U1", "6"}}},
                                   {"S1", {{"U1", "5"}}},
                                   {"OE", {{"U2", "1"}}},
                                   {"A_IN", {{"U2", "2"}}},
                                   {"A_OUT", {{"U2", "18"}}},
                                   {"B_IN", {{"U2", "4"}}},
                                   {"B_OUT", {{"U2", "16"}}},
                                   {"L0_P", {{"J1", "1"}}},
                                   {"L0_N", {{"J1", "2"}}},
                                   {"L1_P", {{"J1", "3"}}},
                                   {"L1_N", {{"J1", "4"}}}}));

    // 1. Generate change record + swapped board.
    const auto gen = cli({"--input", board, "--swap-contract", contract, "--swap-permutation", good,
                          "--swap-change-record", change_path, "--output", swapped_board});
    INFO(gen.err);
    REQUIRE(gen.code == kExitOk);
    CHECK(d.read("change.json") == gen.out);
    CHECK_THAT(gen.out, ContainsSubstring("\"accepted\": true"));
    CHECK_THAT(gen.out, ContainsSubstring("(was_is"));

    // 2. Apply and revert via dedicated CLI flags: board returns byte-for-byte to original!
    const auto app = cli({"--input", board, "--apply-swap-record", change_path, "--output", applied_board});
    INFO(app.err);
    REQUIRE(app.code == kExitOk);
    CHECK_THAT(app.out, ContainsSubstring("\"matches_expected_sha256\": true"));
    CHECK(d.read("applied.kicad_pcb") == d.read("swapped.kicad_pcb"));

    const auto rev = cli({"--input", applied_board, "--revert-swap-record", change_path, "--output", reverted_board});
    INFO(rev.err);
    REQUIRE(rev.code == kExitOk);
    CHECK_THAT(rev.out, ContainsSubstring("\"matches_expected_sha256\": true"));
    CHECK(d.read("reverted.kicad_pcb") == original);

    // 3. Compare schematic netlist before and after simulated back-annotation.
    CHECK(cli({"--input", board, "--compare-schematic-netlist", netlist_before}).code == kExitOk);
    const auto mismatch = cli({"--input", swapped_board, "--compare-schematic-netlist", netlist_before});
    CHECK(mismatch.code == kExitPartial);
    CHECK_THAT(mismatch.out, ContainsSubstring("\"difference_count\": 2"));
    CHECK(cli({"--input", swapped_board, "--compare-schematic-netlist", netlist_after}).code == kExitOk);
    CHECK(cli({"--input", reverted_board, "--compare-schematic-netlist", netlist_before}).code == kExitOk);

    // 4. Emit (was_is ...) in routed .ses via --swap-was-is.
    krtest::BoardSpec spec;
    spec.comps = {{"SMD1", "U1", 4000, 5000}, {"SMD1", "U2", 16000, 5000}};
    spec.nets = {{"S0", {"U1-1", "U2-1"}}};
    const auto dsn_path = d.write("route.dsn", krtest::make_dsn(spec));
    const auto ses_path = (d.path / "route.ses").string();
    const auto routed = cli({"--input", dsn_path, "--output", ses_path, "--swap-was-is", change_path});
    INFO(routed.err);
    REQUIRE(routed.code == kExitOk);
    CHECK_THAT(d.read("route.ses"), ContainsSubstring("(was_is\n    (pins U1-5 U1-6)\n    (pins U1-6 U1-5)\n  )"));

    // 5. Refused swap writes refused record and does not write --output; --apply-swap-record rejects it.
    const auto bad_change = (d.path / "bad_change.json").string();
    const auto bad_out = (d.path / "bad_out.kicad_pcb").string();
    const auto refused = cli({"--input", board, "--swap-contract", contract, "--swap-permutation", bad,
                              "--swap-change-record", bad_change, "--output", bad_out});
    CHECK(refused.code == kExitPartial);
    CHECK_FALSE(fs::exists(bad_out));
    CHECK(cli({"--input", board, "--apply-swap-record", bad_change, "--output", bad_out}).code == kExitError);
    CHECK(cli({"--input", dsn_path, "--output", (d.path / "bad.ses").string(), "--swap-was-is", bad_change}).code ==
          kExitError);
    CHECK(cli({"--input", dsn_path, "--output", (d.path / "missing.ses").string(), "--swap-was-is",
               (d.path / "none.json").string()})
              .code == kExitError);

    // 6. Usage guards.
    CHECK(cli({"--input", board, "--apply-swap-record", change_path}).code == kExitUsage);
    CHECK(cli({"--input", board, "--compare-schematic-netlist", netlist_before, "--output", bad_out}).code ==
          kExitUsage);
    CHECK(cli({"--input", board, "--swap-change-record", change_path}).code == kExitUsage);
    CHECK(cli({"--input", board, "--swap-contract", contract, "--swap-permutation", good,
               "--swap-change-record", swapped_board, "--output", swapped_board})
              .code == kExitUsage);
    CHECK(cli({"--input", board, "--swap-contract", contract, "--swap-permutation", good,
               "--swap-change-record", change_path, "--report", change_path})
              .code == kExitUsage);
}
