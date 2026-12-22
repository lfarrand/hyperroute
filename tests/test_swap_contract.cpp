// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
// The pin-swap contract, the permutation verifier and its record (plan item 256).
#include <catch2/catch_test_macros.hpp>
#include <catch2/matchers/catch_matchers_string.hpp>

#include <algorithm>
#include <cstdint>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <sstream>
#include <stdexcept>
#include <string>
#include <vector>

#include "kr/cli.hpp"
#include "kr/input_referee.hpp"
#include "kr/swap_contract.hpp"

using Catch::Matchers::ContainsSubstring;
using namespace kr;
namespace fs = std::filesystem;

namespace {

using TextPairs = std::vector<std::pair<std::string, std::string>>;
using Codes = std::vector<std::string>;

std::string footprint(const std::string& ref, int x, const TextPairs& pads) {
    std::string out = " (footprint \"Test:Part\" (layer \"F.Cu\") (at " + std::to_string(x) + " 5)\n" +
                      "  (property \"Reference\" \"" + ref + "\" (at 0 -2) (layer \"F.SilkS\"))\n";
    int y = 0;
    for (const auto& [pad, net] : pads) {
        out += "  (pad \"" + pad + "\" smd rect (at 0 " + std::to_string(y++) +
               ") (size 0.5 0.5) (layers \"F.Cu\")";
        if (!net.empty()) out += " (net \"" + net + "\")";
        out += ")\n";
    }
    return out + " )\n";
}

// U1 has free pins, U2 is a three-channel buffer with a shared enable pin on pad 1,
// and J1 has two pairs. U1 pad 1 has two copper areas. U1 pad 3 has no net.
std::string board_text(const std::string& more = "") {
    return "(kicad_pcb (version 20260206) (generator \"pcbnew\")\n"
           " (layers (0 \"F.Cu\" signal) (2 \"B.Cu\" signal) (25 \"Edge.Cuts\" user))\n" +
           footprint("U1", 5, {{"1", "D0"}, {"1", "D0"}, {"2", "D1"}, {"3", ""}, {"4", "CLK"}, {"5", "S0"}, {"6", "S1"}}) +
           footprint("U2", 15, {{"1", "OE"}, {"2", "A_IN"}, {"18", "A_OUT"}, {"4", "B_IN"}, {"16", "B_OUT"},
                                {"6", "C_IN"}, {"14", "C_OUT"}}) +
           footprint("J1", 25, {{"1", "L0_P"}, {"2", "L0_N"}, {"3", "L1_P"}, {"4", "L1_N"}}) + more + ")\n";
}

const std::string kContract = R"({
  "schema_version": 1,
  "groups": [
    {"name": "data", "type": "pins", "ref": "U1", "pins": ["1", "2", "3"]},
    {"name": "select", "type": "pins", "ref": "U1", "pins": ["5", "6"]},
    {"name": "buffer", "type": "channels", "ref": "U2", "channels": [
      {"name": "A", "terminals": {"in": "2", "out": "18"}},
      {"name": "B", "terminals": {"in": "4", "out": "16"}},
      {"name": "C", "terminals": {"in": "6", "out": "14"}}]},
    {"name": "lanes", "type": "pairs", "ref": "J1", "pairs": [
      {"name": "L0", "p": "1", "n": "2"},
      {"name": "L1", "p": "3", "n": "4"}]}
  ]
})";

std::string moves_json(const TextPairs& moves) {
    std::string out = "{\"schema_version\": 1, \"moves\": [";
    const char* separator = "";
    for (const auto& [from, to] : moves) {
        out += separator;
        out += "{\"from\": \"" + from + "\", \"to\": \"" + to + "\"}";
        separator = ", ";
    }
    return out + "]}";
}

SwapRecord check(const TextPairs& moves, const std::string& contract = kContract,
                 const std::string& board = board_text()) {
    return verify_swap_permutation(read_kicad_pcb(board), parse_swap_contract_json(contract),
                                   parse_swap_permutation_json(moves_json(moves)));
}

// The distinct codes of the refusals, in alphabetical order.
Codes codes(const SwapRecord& record) {
    Codes out;
    for (const auto& r : record.refusals) out.emplace_back(swap_refusal_code_name(r.code));
    std::sort(out.begin(), out.end());
    out.erase(std::unique(out.begin(), out.end()), out.end());
    return out;
}

std::string apply_record(const std::string& board, const SwapRecord& record) {
    PinSwapPlan plan;
    plan.final_assignments = record.final_assignments;
    return apply_pin_swaps_to_pcb_text(board, plan);
}

// Replace the first occurrence.
std::string with(std::string text, const std::string& old, const std::string& replacement) {
    const auto pos = text.find(old);
    REQUIRE(pos != std::string::npos);
    return text.replace(pos, old.size(), replacement);
}

struct TempFolder {
    fs::path path;
    TempFolder() : path(fs::temp_directory_path() /
                        ("kr_item256_" + std::to_string(reinterpret_cast<std::uintptr_t>(this)))) {
        fs::create_directories(path);
    }
    ~TempFolder() {
        std::error_code ec;
        fs::remove_all(path, ec);
    }
    TempFolder(const TempFolder&) = delete;
    TempFolder& operator=(const TempFolder&) = delete;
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

}  // namespace

TEST_CASE("swap contract: only the legal swap of the three plan fixtures passes", "[swap_contract][item256]") {
    const auto legal = check({{"U2:2", "U2:4"}, {"U2:18", "U2:16"}, {"U2:4", "U2:2"}, {"U2:16", "U2:18"}});
    CHECK(legal.accepted);
    CHECK(legal.refusals.empty());
    CHECK(legal.moves.size() == 4);
    CHECK(legal.inverse.size() == 4);
    CHECK(legal.final_assignments.size() == 4);

    const auto half = check({{"U2:2", "U2:4"}, {"U2:4", "U2:2"}});
    CHECK_FALSE(half.accepted);
    CHECK(codes(half) == Codes{"swap.channel_split"});
    REQUIRE(half.refusals.size() == 2);  // Channel A and channel B are both split.
    CHECK(half.refusals[0].group == "buffer");
    CHECK(half.refusals[0].object == "U2 A");
    CHECK_THAT(half.refusals[0].message, ContainsSubstring("Its terminals go to: A, B."));

    const auto across = check({{"U1:1", "U1:5"}, {"U1:5", "U1:1"}});
    CHECK_FALSE(across.accepted);
    CHECK(codes(across) == Codes{"swap.crosses_groups"});

    for (const auto* refused : {&half, &across}) {
        CHECK(refused->moves.empty());
        CHECK(refused->inverse.empty());
        CHECK(refused->final_assignments.empty());
    }
}

TEST_CASE("swap contract: each illegal move has its own code", "[swap_contract][item256]") {
    // A pad outside the contract, also when the other pad is in a group.
    CHECK(codes(check({{"U1:1", "U1:4"}, {"U1:4", "U1:1"}})) == Codes{"swap.outside_contract"});
    CHECK(codes(check({{"U2:1", "U1:4"}, {"U1:4", "U2:1"}})) == Codes{"swap.outside_contract"});
    CHECK(codes(check({{"U9:1", "U9:1"}})) == Codes{"swap.outside_contract"});
    // The shared enable pin of the buffer is not in the contract.
    CHECK(codes(check({{"U2:1", "U2:2"}, {"U2:2", "U2:1"}})) == Codes{"swap.outside_contract"});
    // Two channels exchange, but the input of A goes to the output of B.
    CHECK(codes(check({{"U2:2", "U2:16"}, {"U2:18", "U2:4"}, {"U2:4", "U2:2"}, {"U2:16", "U2:18"}})) ==
          Codes{"swap.role_changed"});
    CHECK(codes(check({{"U2:2", "U2:18"}, {"U2:18", "U2:2"}})) == Codes{"swap.role_changed"});
    // The inputs of three channels turn one way and the outputs turn the other way.
    CHECK(codes(check({{"U2:2", "U2:4"}, {"U2:4", "U2:6"}, {"U2:6", "U2:2"},
                       {"U2:18", "U2:14"}, {"U2:14", "U2:16"}, {"U2:16", "U2:18"}})) == Codes{"swap.channel_split"});
    CHECK(codes(check({{"J1:1", "J1:3"}, {"J1:3", "J1:1"}})) == Codes{"swap.pair_split"});
    CHECK(codes(check({{"J1:1", "J1:2"}, {"J1:2", "J1:1"}})) == Codes{"swap.polarity_reversed"});
    CHECK(codes(check({{"J1:1", "J1:4"}, {"J1:2", "J1:3"}, {"J1:3", "J1:1"}, {"J1:4", "J1:2"}})) ==
          Codes{"swap.polarity_reversed"});
    // A terminal that leaves its group is one fault. It is not a split channel too.
    CHECK(codes(check({{"U2:2", "U1:1"}, {"U1:1", "U2:2"}})) == Codes{"swap.crosses_groups"});
}

TEST_CASE("swap contract: moves that lose or copy a net are not a permutation", "[swap_contract][item256]") {
    const auto open = check({{"U1:1", "U1:2"}});
    CHECK(codes(open) == Codes{"swap.not_permutation"});
    REQUIRE(open.refusals.size() == 2);
    CHECK(open.refusals[0].object == "U1:1");
    CHECK(open.refusals[1].object == "U1:2");
    CHECK(codes(check({{"U1:1", "U1:2"}, {"U1:1", "U1:3"}, {"U1:2", "U1:1"}, {"U1:3", "U1:1"}})) ==
          Codes{"swap.not_permutation"});
    CHECK(codes(check({{"U1:1", "U1:2"}, {"U1:2", "U1:1"}, {"U1:1", "U1:2"}})) == Codes{"swap.not_permutation"});
}

TEST_CASE("swap contract: each contract pad must be on the board with one net", "[swap_contract][item256]") {
    const auto missing = check({}, with(kContract, "\"5\", \"6\"", "\"5\", \"66\""));
    CHECK(codes(missing) == Codes{"swap.pad_missing"});
    REQUIRE(missing.refusals.size() == 1);
    CHECK(missing.refusals[0].object == "U1:66");
    CHECK(missing.refusals[0].group == "select");
    CHECK(codes(check({}, kContract, board_text(footprint("J1", 40, {{"9", "X"}})))) == Codes{"swap.pad_ambiguous"});
    CHECK(codes(check({}, kContract, with(board_text(), "(net \"D0\")", "(net \"D9\")"))) ==
          Codes{"swap.pad_ambiguous"});
    // Two parts with one reference are not a fault if the contract does not use them.
    CHECK(check({}, kContract, board_text(footprint("H1", 40, {{"1", "X"}}) + footprint("H1", 45, {{"1", "Y"}})))
              .accepted);
}

TEST_CASE("swap contract: a complete search accepts only the declared permutations", "[swap_contract][item256]") {
    const auto pcb = read_kicad_pcb(board_text());
    PadNetlist before;
    for (const auto& fp : pcb.footprints)
        for (const auto& pad : fp.pads) before[{fp.reference, pad.pad_number}] = pad.net_name;
    const auto count = [&](const std::string& groups, std::vector<std::string> pads) {
        const auto contract = parse_swap_contract_json("{\"schema_version\": 1, \"groups\": [" + groups + "]}");
        std::sort(pads.begin(), pads.end());
        const auto from = pads;
        int accepted = 0;
        do {
            TextPairs moves;
            for (std::size_t i = 0; i < pads.size(); ++i) moves.emplace_back(from[i], pads[i]);
            const auto record = verify_swap_permutation(pcb, contract, parse_swap_permutation_json(moves_json(moves)));
            REQUIRE(record.accepted == record.refusals.empty());
            if (!record.accepted) continue;
            ++accepted;
            const auto after = apply_swap_moves(before, record.moves);
            REQUIRE(apply_swap_moves(after, record.inverse) == before);
        } while (std::next_permutation(pads.begin(), pads.end()));
        return accepted;
    };
    const std::string channels = R"({"name": "b", "type": "channels", "ref": "U2", "channels": [
        {"name": "A", "terminals": {"in": "2", "out": "18"}}, {"name": "B", "terminals": {"in": "4", "out": "16"}}]})";
    const std::string pins = R"({"name": "s", "type": "pins", "ref": "U1", "pins": ["5", "6"]})";
    const std::string pairs = R"({"name": "l", "type": "pairs", "ref": "J1", "pairs": [
        {"name": "L0", "p": "1", "n": "2"}, {"name": "L1", "p": "3", "n": "4"}]})";
    // 720 permutations: two orders of the channels and two orders of the pins.
    CHECK(count(channels + ", " + pins, {"U2:2", "U2:18", "U2:4", "U2:16", "U1:5", "U1:6"}) == 4);
    // 24 permutations: two orders. With permission, each pair can also reverse.
    CHECK(count(pairs, {"J1:1", "J1:2", "J1:3", "J1:4"}) == 2);
    CHECK(count(with(pairs, "\"ref\"", "\"allow_polarity_reversal\": true, \"ref\""),
                {"J1:1", "J1:2", "J1:3", "J1:4"}) == 8);
}

TEST_CASE("swap contract: a permitted reversal can apply to one pair", "[swap_contract][item256]") {
    const std::string one = R"({"schema_version": 1, "groups": [{"name": "l", "type": "pairs", "ref": "J1",
        "allow_polarity_reversal": true, "pairs": [{"name": "L0", "p": "1", "n": "2"}]}]})";
    CHECK(check({{"J1:1", "J1:2"}, {"J1:2", "J1:1"}}, one).accepted);
    CHECK_THROWS_WITH(parse_swap_contract_json(with(one, "true", "false")), ContainsSubstring("at least 2"));
}

TEST_CASE("swap contract: the record and its inverse restore the netlist of the board file", "[swap_contract][item256]") {
    const std::string original = board_text();
    // A cycle of three pins that includes a pad with no net, two channels and two pairs.
    // The order of the moves and a move to the same pad do not change the record.
    const auto record = check({{"U1:1", "U1:2"}, {"U1:2", "U1:3"}, {"U1:3", "U1:1"}, {"U1:5", "U1:5"},
                               {"U2:2", "U2:6"}, {"U2:6", "U2:2"}, {"U2:18", "U2:14"}, {"U2:14", "U2:18"},
                               {"J1:1", "J1:3"}, {"J1:3", "J1:1"}, {"J1:2", "J1:4"}, {"J1:4", "J1:2"}});
    REQUIRE(record.accepted);
    CHECK(record.moves.size() == 11);
    const auto reordered = check({{"J1:4", "J1:2"}, {"J1:2", "J1:4"}, {"J1:3", "J1:1"}, {"J1:1", "J1:3"},
                                  {"U2:14", "U2:18"}, {"U2:18", "U2:14"}, {"U2:6", "U2:2"}, {"U2:2", "U2:6"},
                                  {"U1:3", "U1:1"}, {"U1:2", "U1:3"}, {"U1:1", "U1:2"}});
    const std::string json = format_swap_record_json(record);
    CHECK(json == format_swap_record_json(reordered));

    const std::string swapped = apply_record(original, record);
    const auto pcb = read_kicad_pcb(swapped);
    CHECK(pcb.find_pad("U1", "1")->net_name.empty());
    CHECK(pcb.find_pad("U1", "2")->net_name == "D0");
    CHECK(pcb.find_pad("U1", "3")->net_name == "D1");
    CHECK(pcb.find_pad("U1", "4")->net_name == "CLK");
    CHECK(pcb.find_pad("U2", "6")->net_name == "A_IN");
    CHECK(pcb.find_pad("J1", "4")->net_name == "L0_N");

    // Read the inverse from the JSON, as a user does.
    const std::string key = "\"inverse\": ";
    const auto start = json.find(key) + key.size();
    const auto inverse =
        parse_swap_permutation_json(json.substr(start, json.find(",\n  \"final_assignments\"") - start));
    CHECK(inverse == record.inverse);
    const auto back = verify_swap_permutation(pcb, parse_swap_contract_json(kContract), inverse);
    REQUIRE(back.accepted);
    CHECK(back.inverse == record.moves);
    const auto restored = read_kicad_pcb(apply_record(swapped, back));
    const auto first = read_kicad_pcb(original);
    REQUIRE(restored.footprints.size() == first.footprints.size());
    for (std::size_t f = 0; f < first.footprints.size(); ++f)
        for (std::size_t i = 0; i < first.footprints[f].pads.size(); ++i) {
            CAPTURE(first.footprints[f].reference, first.footprints[f].pads[i].pad_number);
            CHECK(restored.footprints[f].pads.at(i).net_name == first.footprints[f].pads[i].net_name);
        }

}

TEST_CASE("swap contract: the record is an ECO file for --verify-against-input", "[swap_contract][item256]") {
    // The referee refuses an ECO entry for U1 pad 1, because that pad has two copper areas.
    const std::string original = board_text();
    const auto record = check({{"U2:2", "U2:4"}, {"U2:4", "U2:2"}, {"U2:18", "U2:16"}, {"U2:16", "U2:18"},
                               {"U1:2", "U1:3"}, {"U1:3", "U1:2"}});
    REQUIRE(record.accepted);
    const auto before = read_kicad_pcb(original);
    const auto after = read_kicad_pcb(apply_record(original, record));
    InputRefereeOptions options;
    CHECK_FALSE(verify_board_against_input(before, after, options).passed);
    options.eco = parse_eco_swap_json(format_swap_record_json(record));
    CHECK(options.eco->pin_assignments.size() == 6);
    const auto report = verify_board_against_input(before, after, options);
    INFO(report.to_json());
    CHECK(report.passed);
}

TEST_CASE("swap contract: the JSON record escapes names and marks a refusal", "[swap_contract][item256]") {
    SwapRecord record;
    record.refusals.push_back({SwapRefusalCode::InverseFailed, "a\"b\\c", "x\ty", "m"});
    const auto json = format_swap_record_json(record);
    CHECK_THAT(json, ContainsSubstring("\"accepted\": false"));
    CHECK_THAT(json, ContainsSubstring("\"permutation\": null"));
    CHECK_THAT(json, ContainsSubstring("\"inverse\": null"));
    CHECK_THAT(json, ContainsSubstring("\"final_assignments\": []"));
    CHECK_THAT(json, ContainsSubstring(
        R"({"code": "swap.inverse_failed", "group": "a\"b\\c", "object": "x\u0009y", "message": "m"})"));
    // An empty permutation checks the contract alone.
    const auto empty = check({});
    CHECK(empty.accepted);
    CHECK_THAT(format_swap_record_json(empty), ContainsSubstring("\"moves\": []"));
}

TEST_CASE("swap contract: the reader names each bad field", "[swap_contract][item256]") {
    const auto refuses = [](const std::string& old, const std::string& replacement, const std::string& message) {
        CAPTURE(old, replacement);
        CHECK_THROWS_WITH(parse_swap_contract_json(with(kContract, old, replacement)), ContainsSubstring(message));
    };
    refuses("\"schema_version\": 1", "\"schema_version\": 2", "schema_version: expected 1");
    refuses("\"schema_version\": 1", "\"schema_version\": \"1\"", "schema_version: expected 1");
    refuses("\"schema_version\": 1,", "", "missing key 'schema_version'");
    refuses("\"groups\"", "\"group\"", "Did you mean 'groups'?");
    refuses("\"type\": \"pins\"", "\"type\": \"gates\"", "groups[0].type: expected 'pins', 'channels' or 'pairs'");
    refuses("\"type\": \"pins\", ", "", "groups[0]: missing key 'type'");
    refuses("\"name\": \"data\"", "\"name\": \"\"", "groups[0].name: expected a name");
    refuses("\"name\": \"data\"", "\"name\": \" data\"", "groups[0].name: expected a name");
    refuses("\"name\": \"data\"", "\"name\": \"data \"", "groups[0].name: expected a name");
    refuses("\"name\": \"data\"", "\"name\": \"da\\nta\"", "groups[0].name: expected a name");
    refuses("\"name\": \"data\"", "\"name\": 3", "groups[0].name: expected a string");
    refuses("\"name\": \"select\"", "\"name\": \"data\"", "group 'data' occurs more than once");
    refuses("\"ref\": \"U1\"", "\"ref\": \"U:1\"", "groups[0].ref");
    refuses("[\"1\", \"2\", \"3\"]", "\"1\"", "groups[0].pins: expected an array");
    refuses("[\"1\", \"2\", \"3\"]", "[\"1\"]", "groups[0].pins: expected at least 2 entries");
    refuses("[\"1\", \"2\", \"3\"]", "[\"1\", \"1\"]", "'1' occurs more than once");
    refuses("[\"5\", \"6\"]", "[\"5\", \"1\"]", "pad U1:1 occurs more than once");
    refuses("\"in\": \"4\"", "\"input\": \"4\"", "channels[1].terminals: expected the same roles as channel 'A'");
    refuses("\"in\": \"2\"", "\"\": \"2\"", "channels[0].terminals: expected a name");
    refuses("{\"in\": \"2\", \"out\": \"18\"}", "{}", "channels[0].terminals: expected an object");
    refuses("{\"in\": \"2\", \"out\": \"18\"}", "[]", "channels[0].terminals: expected an object");
    refuses("\"name\": \"B\"", "\"name\": \"A\"", "'A' occurs more than once");
    refuses("\"n\": \"2\"", "\"n\": \"1\"", "pad J1:1 occurs more than once");
    refuses("\"n\": \"2\"", "\"m\": \"2\"", "pairs[0]: unknown key 'm'");
    refuses("\"ref\": \"J1\"", "\"ref\": \"J1\", \"allow_polarity_reversal\": 1", "expected true or false");
    refuses("\"ref\": \"U1\"", "\"ref\": \"U1\", \"allow_polarity_reversal\": true", "unknown key");
    CHECK_THROWS_WITH(parse_swap_contract_json("{"), ContainsSubstring("swap contract: "));
    CHECK_THROWS_WITH(parse_swap_contract_json("[]"), ContainsSubstring("expected an object"));
    CHECK_THROWS_WITH(parse_swap_contract_json(R"({"schema_version": 1, "groups": []})"),
                      ContainsSubstring("at least one group"));
    CHECK_THROWS_WITH(parse_swap_contract_json(R"({"schema_version": 1, "groups": [1]})"),
                      ContainsSubstring("groups[0]: expected an object"));

    for (const std::string pad : {"U1", ":1", "U1:"})
        CHECK_THROWS_WITH(parse_swap_permutation_json(moves_json({{pad, "U1:2"}})),
                          ContainsSubstring("moves[0].from: expected REF:PAD"));
    CHECK_THROWS_WITH(parse_swap_permutation_json(R"({"schema_version": 1, "moves": [{"from": "U1:1"}]})"),
                      ContainsSubstring("moves[0]: missing key 'to'"));
}

TEST_CASE("swap contract: a contract made in memory gets the same pad check", "[swap_contract][item256]") {
    auto contract = parse_swap_contract_json(kContract);
    contract.groups.push_back(contract.groups.front());
    CHECK_THROWS_AS(verify_swap_permutation(read_kicad_pcb(board_text()), contract, {}), std::invalid_argument);
    const std::vector<SwapMove> unknown{{{"U1", "1"}, {"U1", "2"}}};
    CHECK_THROWS_AS(apply_swap_moves({}, unknown), std::out_of_range);
}

TEST_CASE("swap contract: each code has a name", "[swap_contract][item256]") {
    Codes names;
    for (int i = 0; i <= static_cast<int>(SwapRefusalCode::InverseFailed); ++i)
        names.emplace_back(swap_refusal_code_name(static_cast<SwapRefusalCode>(i)));
    CHECK(names == Codes{"swap.pad_missing", "swap.pad_ambiguous", "swap.not_permutation", "swap.outside_contract",
                         "swap.crosses_groups", "swap.channel_split", "swap.pair_split", "swap.role_changed",
                         "swap.polarity_reversed", "swap.inverse_failed"});
}

TEST_CASE("cli: --swap-contract checks a permutation and does not change the board", "[cli][swap_contract][item256]") {
    const TempFolder d;
    const std::string original = board_text();
    const auto board = d.write("board.kicad_pcb", original);
    const auto contract = d.write("contract.json", kContract);
    const auto good = d.write("good.json", moves_json({{"U1:5", "U1:6"}, {"U1:6", "U1:5"}}));
    const auto bad = d.write("bad.json", moves_json({{"U1:1", "U1:5"}, {"U1:5", "U1:1"}}));
    const auto report = (d.path / "report.json").string();
    const auto run = [&](const std::string& moves, const std::vector<std::string>& more = {}) {
        std::vector<std::string> args{"--input", board, "--swap-contract", contract, "--swap-permutation", moves};
        args.insert(args.end(), more.begin(), more.end());
        return cli(args);
    };

    const auto accepted = run(good);
    INFO(accepted.err);
    CHECK(accepted.code == kExitOk);
    CHECK_THAT(accepted.out, ContainsSubstring("\"accepted\": true"));
    CHECK_THAT(accepted.out, ContainsSubstring(R"({"ref": "U1", "pad": "5", "old_net": "S0", "new_net": "S1"})"));
    CHECK(run(good, {"--report", report}).code == kExitOk);
    CHECK(d.read("report.json") == accepted.out);
    CHECK(cli({"--swap-permutation", good, "--swap-contract", contract, "--input", board}).out == accepted.out);

    CHECK(run(bad, {"--report", report}).code == kExitPartial);
    CHECK_THAT(d.read("report.json"), ContainsSubstring("swap.crosses_groups"));

    // A malformed file and a missing file are errors, not refusals.
    const auto malformed = run(contract);
    CHECK(malformed.code == kExitError);
    CHECK_THAT(malformed.err, ContainsSubstring("swap permutation: unknown key 'groups'"));
    CHECK(run((d.path / "none.json").string()).code == kExitError);

    // The two options belong together. The check writes no board.
    CHECK(cli({"--input", board, "--swap-contract", contract}).code == kExitUsage);
    CHECK(cli({"--input", board, "--swap-permutation", good}).code == kExitUsage);
    CHECK(run(good, {"--swap-permutation", good}).code == kExitUsage);
    CHECK(run(good, {"--swap-contract", contract}).code == kExitUsage);
    CHECK(run(good, {"--pin-swap", "U1:1,2"}).code == kExitUsage);
    CHECK(cli({"--input", board, "--pin-swap", "U1:1,2", "--swap-contract", contract}).code == kExitUsage);
    CHECK(run(good, {"--output", (d.path / "out.kicad_pcb").string()}).code == kExitUsage);
    CHECK_FALSE(fs::exists(d.path / "out.kicad_pcb"));
    CHECK(run(good, {"--report", contract}).code == kExitUsage);
    CHECK(run(good, {"--report", good}).code == kExitUsage);
    CHECK(d.read("contract.json") == kContract);
    CHECK(d.read("board.kicad_pcb") == original);
}