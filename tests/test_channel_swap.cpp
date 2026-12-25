// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
// Complete-channel swapping for multi-channel parts (plan item 259).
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
#include <utility>
#include <vector>

#include "kr/bus_router.hpp"
#include "kr/cli.hpp"
#include "kr/input_referee.hpp"
#include "kr/router.hpp"
#include "kr/swap_contract.hpp"
#include "route_checks.hpp"

using Catch::Matchers::ContainsSubstring;
using namespace kr;
namespace fs = std::filesystem;

namespace {

using TextPairs = std::vector<std::pair<std::string, std::string>>;
using Codes = std::vector<std::string>;

struct PadSpec {
    std::string num;
    std::string net;
    double x_mm = 0.0;
    double y_mm = 0.0;
};

std::string make_footprint(const std::string& ref, double x_mm, double y_mm, const std::vector<PadSpec>& pads) {
    std::ostringstream os;
    os << " (footprint \"Test:Part\" (layer \"F.Cu\") (at " << x_mm << " " << y_mm << ")\n"
       << "  (property \"Reference\" \"" << ref << "\" (at 0 -3) (layer \"F.SilkS\"))\n"
       << "  (fp_rect (start -2 -2) (end 8 22) (stroke (width 0.05) (type solid)) (fill no) (layer \"F.CrtYd\"))\n";
    for (const auto& p : pads) {
        os << "  (pad \"" << p.num << "\" smd rect (at " << p.x_mm << " " << p.y_mm
           << ") (size 0.8 0.8) (layers \"F.Cu\")";
        if (!p.net.empty()) os << " (net \"" << p.net << "\")";
        os << ")\n";
    }
    os << " )\n";
    return os.str();
}

// Four-channel buffer U1 with one shared enable pin (pad 1, OE_N), shared supply/ground
// pins (pad 14 VCC, pad 7 GND), three equal channels (A, B, C) and one channel marked
// as different (D). J1 drives the inputs and J2 receives the outputs.
// Channels A and B are crossed against J1/J2, and channel D is also crossed with C to
// prove the optimizer never touches the unequal channel.
std::string quad_buffer_board(const std::string& extra = "") {
    return "(kicad_pcb (version 20260206) (generator \"pcbnew\")\n"
           " (layers (0 \"F.Cu\" signal) (2 \"B.Cu\" signal) (25 \"Edge.Cuts\" user))\n"
           " (gr_rect (start 0 0) (end 60 40) (stroke (width 0.1) (type solid)) (fill no) (layer \"Edge.Cuts\"))\n" +
           make_footprint("J1", 5, 10, {
               {"1", "OE_N", 0, 0},
               {"2", "IN_B", 0, 4},
               {"3", "IN_A", 0, 8},
               {"4", "IN_D", 0, 12},
               {"5", "IN_C", 0, 16},
           }) +
           make_footprint("U1", 25, 10, {
               {"1", "OE_N", 0, 0},
               {"2", "IN_A", 0, 4},
               {"3", "OUT_A", 6, 4},
               {"5", "IN_B", 0, 8},
               {"6", "OUT_B", 6, 8},
               {"9", "IN_C", 0, 12},
               {"8", "OUT_C", 6, 12},
               {"12", "IN_D", 0, 16},
               {"11", "OUT_D", 6, 16},
               {"7", "GND", 0, 20},
               {"14", "VCC", 6, 20},
           }) +
           make_footprint("J2", 48, 10, {
               {"1", "OUT_B", 0, 4},
               {"2", "OUT_A", 0, 8},
               {"3", "OUT_D", 0, 12},
               {"4", "OUT_C", 0, 16},
           }) +
           extra + ")\n";
}

// Four-channel buffer contract: A, B, C are equal; D is marked as different;
// pad 1 (OE_N), pad 7 (GND) and pad 14 (VCC) are fixed shared pins.
const std::string kQuadBufferContract = R"({
  "schema_version": 1,
  "groups": [
    {
      "name": "quad_buf",
      "type": "channels",
      "ref": "U1",
      "shared_pins": ["1", "7", "14"],
      "channels": [
        {"name": "A", "equal": true, "terminals": {"in": "2", "out": "3"}},
        {"name": "B", "equal": true, "terminals": {"in": "5", "out": "6"}},
        {"name": "C", "terminals": {"in": "9", "out": "8"}},
        {"name": "D", "equal": false, "terminals": {"in": "12", "out": "11"}}
      ]
    }
  ]
})";

// Contract with two distinct channel classes inside one multi-channel part.
const std::string kClassedBufferContract = R"({
  "schema_version": 1,
  "groups": [
    {
      "name": "quad_buf",
      "type": "channels",
      "ref": "U1",
      "shared_pins": ["1"],
      "channels": [
        {"name": "A", "class": "std", "terminals": {"in": "2", "out": "3"}},
        {"name": "B", "class": "std", "terminals": {"in": "5", "out": "6"}},
        {"name": "C", "class": "schmitt", "terminals": {"in": "9", "out": "8"}},
        {"name": "D", "class": "schmitt", "terminals": {"in": "12", "out": "11"}}
      ]
    }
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

Codes refusal_codes(const SwapRecord& record) {
    Codes out;
    for (const auto& r : record.refusals) out.emplace_back(swap_refusal_code_name(r.code));
    std::sort(out.begin(), out.end());
    out.erase(std::unique(out.begin(), out.end()), out.end());
    return out;
}

// Build a synthetic Board matching a KiCadPcb so we can route and check copper_connected() + verify_routes().
Board board_from_kicad_pcb(const KiCadPcb& pcb) {
    Board b;
    b.name = "quad_buffer";
    b.resolution_unit = "um";
    b.resolution_value = 10;
    b.layers = {{"F.Cu", false}, {"B.Cu", false}};
    b.boundaries = {{{0, 0}, {60000, 0}, {60000, 40000}, {0, 40000}}};
    b.default_width = 250.0;
    b.default_clearance = 250.0;
    ViaPadstack vp;
    vp.name = "v";
    vp.diameter = 600.0;
    vp.drill = 300.0;
    vp.top = 0;
    vp.bot = 1;
    vp.layer_from = 0;
    vp.layer_to = 1;
    b.vias.push_back(vp);

    std::map<std::string, int> net_ids;
    for (const auto& fp : pcb.footprints) {
        for (const auto& pad : fp.pads) {
            if (pad.net_name.empty()) continue;
            if (!net_ids.contains(pad.net_name)) {
                const int idx = static_cast<int>(b.nets.size());
                net_ids.emplace(pad.net_name, idx);
                Net n;
                n.name = pad.net_name;
                n.width = b.default_width;
                n.clearance = b.default_clearance;
                n.via = 0;
                b.nets.push_back(std::move(n));
            }
        }
    }
    for (const auto& fp : pcb.footprints) {
        for (const auto& pad : fp.pads) {
            Pad p;
            p.ref = fp.reference;
            p.pin = pad.pad_number;
            // Flip KiCad Y-down into Board Y-up within [0, 40000].
            p.pos = {pad.position_um.x, 40000.0 - pad.position_um.y};
            p.net = pad.net_name.empty() ? -1 : net_ids.at(pad.net_name);
            const Vec2 half = pad.size_um * 0.5;
            std::vector<Vec2> rect = {
                {p.pos.x - half.x, p.pos.y - half.y},
                {p.pos.x + half.x, p.pos.y - half.y},
                {p.pos.x + half.x, p.pos.y + half.y},
                {p.pos.x - half.x, p.pos.y + half.y},
            };
            p.copper.push_back({0, Shape::polygon(rect)});
            const int pid = static_cast<int>(b.pads.size());
            b.pads.push_back(std::move(p));
            if (b.pads.back().net >= 0) b.nets[static_cast<std::size_t>(b.pads.back().net)].pads.push_back(pid);
        }
    }
    return b;
}

struct TempFolder {
    fs::path path;
    TempFolder()
        : path(fs::temp_directory_path() /
               ("kr_item259_" + std::to_string(reinterpret_cast<std::uintptr_t>(this)))) {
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

TEST_CASE("channel swap: four-channel buffer refuses half-channel, shared-pin and unequal-channel moves",
          "[channel_swap][swap_contract][item259]") {
    const auto pcb = read_kicad_pcb(quad_buffer_board());
    const auto contract = parse_swap_contract_json(kQuadBufferContract);

    // 1. Half-channel swap: exchange inputs of A and B while leaving outputs in place.
    const auto half_moves = parse_swap_permutation_json(moves_json({{"U1:2", "U1:5"}, {"U1:5", "U1:2"}}));
    const auto half = apply_verified_swap_to_pcb(pcb, contract, half_moves);
    CHECK_FALSE(half.record.accepted);
    CHECK(refusal_codes(half.record) == Codes{"swap.channel_split"});
    CHECK(half.record.moves.empty());
    CHECK(half.record.inverse.empty());
    CHECK(half.record.final_assignments.empty());
    CHECK(half.swapped_pcb_text.empty());

    // 2. Shared enable pin move: swap shared pin OE_N (pad 1) with channel A input (pad 2).
    const auto enable_moves = parse_swap_permutation_json(moves_json({{"U1:1", "U1:2"}, {"U1:2", "U1:1"}}));
    const auto shared_en = apply_verified_swap_to_pcb(pcb, contract, enable_moves);
    CHECK_FALSE(shared_en.record.accepted);
    CHECK(refusal_codes(shared_en.record) == Codes{"swap.shared_pin_moved"});
    REQUIRE(shared_en.record.refusals.size() == 1);
    CHECK(shared_en.record.refusals[0].group == "quad_buf");
    CHECK(shared_en.record.refusals[0].object == "U1:1");
    CHECK(shared_en.swapped_pcb_text.empty());

    // Shared pin named as an identity move or swapped with a supply pin is also refused.
    CHECK(refusal_codes(verify_swap_permutation(pcb, contract,
                                                parse_swap_permutation_json(moves_json({{"U1:1", "U1:1"}})))) ==
          Codes{"swap.shared_pin_moved"});
    CHECK(refusal_codes(verify_swap_permutation(
              pcb, contract, parse_swap_permutation_json(moves_json({{"U1:14", "U1:2"}, {"U1:2", "U1:14"}})))) ==
          Codes{"swap.shared_pin_moved"});

    // 3. Unequal channel swap: exchange all terminals of equal channel A with unequal channel D.
    const auto unequal_moves = make_channel_swap_moves(contract, "quad_buf", "A", "D");
    const auto unequal = apply_verified_swap_to_pcb(pcb, contract, unequal_moves);
    CHECK_FALSE(unequal.record.accepted);
    CHECK(refusal_codes(unequal.record) == Codes{"swap.channel_unequal"});
    REQUIRE(unequal.record.refusals.size() == 2);
    CHECK(unequal.record.refusals[0].group == "quad_buf");
    CHECK(unequal.record.refusals[0].object == "U1 A");
    CHECK_THAT(unequal.record.refusals[0].message, ContainsSubstring("not equal"));
    CHECK(unequal.record.moves.empty());
    CHECK(unequal.record.inverse.empty());
    CHECK(unequal.record.final_assignments.empty());
    CHECK(unequal.swapped_pcb_text.empty());

    // Unequal channel swap with reversed roles still reports swap.channel_unequal.
    const auto unequal_rev = parse_swap_permutation_json(
        moves_json({{"U1:2", "U1:11"}, {"U1:3", "U1:12"}, {"U1:12", "U1:3"}, {"U1:11", "U1:2"}}));
    CHECK(refusal_codes(verify_swap_permutation(pcb, contract, unequal_rev)) == Codes{"swap.channel_unequal"});

    // 4. Two channels in different classes cannot swap; channels in the same class can.
    const auto classed = parse_swap_contract_json(kClassedBufferContract);
    CHECK(verify_swap_permutation(pcb, classed, make_channel_swap_moves(classed, "quad_buf", "A", "B")).accepted);
    CHECK(verify_swap_permutation(pcb, classed, make_channel_swap_moves(classed, "quad_buf", "C", "D")).accepted);
    CHECK(refusal_codes(
              verify_swap_permutation(pcb, classed, make_channel_swap_moves(classed, "quad_buf", "A", "C"))) ==
          Codes{"swap.channel_unequal"});

    // 5. Two channels both marked equal=false cannot swap with each other.
    auto two_unequal = contract;
    two_unequal.groups[0].units[2].equal = false;
    CHECK_FALSE(channels_are_equal(two_unequal.groups[0].units[2], two_unequal.groups[0].units[3]));
    CHECK(refusal_codes(verify_swap_permutation(
              pcb, two_unequal, make_channel_swap_moves(two_unequal, "quad_buf", "C", "D"))) ==
          Codes{"swap.channel_unequal"});
}

TEST_CASE("channel swap: legal complete-channel swap round-trips losslessly through kicad_pcb and routes cleanly",
          "[channel_swap][swap_contract][item259]") {
    const std::string original = quad_buffer_board();
    const auto pcb = read_kicad_pcb(original);
    const auto contract = parse_swap_contract_json(kQuadBufferContract);

    // Swap equal channels A and B atomically.
    const auto moves = make_channel_swap_moves(contract, "quad_buf", "A", "B");
    REQUIRE(moves.size() == 4);
    const auto applied = apply_verified_swap_to_pcb(pcb, contract, moves);
    REQUIRE(applied.record.accepted);
    CHECK(applied.record.refusals.empty());
    CHECK(applied.record.moves.size() == 4);
    CHECK(applied.record.inverse.size() == 4);
    CHECK(applied.record.final_assignments.size() == 4);
    INFO(applied.referee_report.to_json());
    CHECK(applied.referee_report.passed);

    // Re-parse written board and check every terminal, shared pin, and unequal channel.
    const auto swapped_pcb = read_kicad_pcb(applied.swapped_pcb_text);
    CHECK(swapped_pcb.find_pad("U1", "1")->net_name == "OE_N");
    CHECK(swapped_pcb.find_pad("U1", "7")->net_name == "GND");
    CHECK(swapped_pcb.find_pad("U1", "14")->net_name == "VCC");
    CHECK(swapped_pcb.find_pad("U1", "2")->net_name == "IN_B");
    CHECK(swapped_pcb.find_pad("U1", "3")->net_name == "OUT_B");
    CHECK(swapped_pcb.find_pad("U1", "5")->net_name == "IN_A");
    CHECK(swapped_pcb.find_pad("U1", "6")->net_name == "OUT_A");
    CHECK(swapped_pcb.find_pad("U1", "9")->net_name == "IN_C");
    CHECK(swapped_pcb.find_pad("U1", "8")->net_name == "OUT_C");
    CHECK(swapped_pcb.find_pad("U1", "12")->net_name == "IN_D");
    CHECK(swapped_pcb.find_pad("U1", "11")->net_name == "OUT_D");

    // Round-trip back to the original board via the recorded inverse.
    const auto restored = apply_verified_swap_to_pcb(swapped_pcb, contract, applied.record.inverse);
    REQUIRE(restored.record.accepted);
    CHECK(restored.referee_report.passed);
    CHECK(restored.swapped_pcb_text == original);

    // Route the swapped board and verify both clearance and full copper connectivity.
    Board b = board_from_kicad_pcb(pcb);
    PinSwapPlan plan;
    plan.final_assignments = applied.record.final_assignments;
    apply_pin_swaps_to_board(b, plan);
    RouterOptions ropt;
    ropt.threads = 1;
    const RouteResult routed = route_board(b, ropt);
    const auto violations = verify_routes(b, routed, ropt);
    CHECK(violations.empty());
    for (int ni = 0; ni < static_cast<int>(b.nets.size()); ++ni) {
        if (b.nets[static_cast<std::size_t>(ni)].pads.size() < 2) continue;
        CAPTURE(b.nets[static_cast<std::size_t>(ni)].name);
        CHECK(krtest::copper_connected(b, routed, ni));
    }

    // Three-channel cycle A -> B -> C -> A also round-trips cleanly back to original bytes.
    const auto cycle = make_channel_permutation_moves(
        contract, "quad_buf", {{"A", "B"}, {"B", "C"}, {"C", "A"}});
    const auto cycled = apply_verified_swap_to_pcb(pcb, contract, cycle);
    REQUIRE(cycled.record.accepted);
    CHECK(cycled.referee_report.passed);
    const auto cyc_pcb = read_kicad_pcb(cycled.swapped_pcb_text);
    CHECK(cyc_pcb.find_pad("U1", "5")->net_name == "IN_A");
    CHECK(cyc_pcb.find_pad("U1", "6")->net_name == "OUT_A");
    CHECK(cyc_pcb.find_pad("U1", "9")->net_name == "IN_B");
    CHECK(cyc_pcb.find_pad("U1", "8")->net_name == "OUT_B");
    CHECK(cyc_pcb.find_pad("U1", "2")->net_name == "IN_C");
    CHECK(cyc_pcb.find_pad("U1", "3")->net_name == "OUT_C");
    CHECK(cyc_pcb.find_pad("U1", "12")->net_name == "IN_D");
    const auto uncycled = apply_verified_swap_to_pcb(cyc_pcb, contract, cycled.record.inverse);
    REQUIRE(uncycled.record.accepted);
    CHECK(uncycled.swapped_pcb_text == original);

    // KiCad 9 numeric-net board format also round-trips cleanly.
    const std::string numeric_board =
        "(kicad_pcb (version 20240108) (generator \"pcbnew\")\n"
        " (layers (0 \"F.Cu\" signal) (2 \"B.Cu\" signal) (25 \"Edge.Cuts\" user))\n"
        " (net 0 \"\") (net 1 \"OE_N\") (net 2 \"IN_A\") (net 3 \"OUT_A\") (net 4 \"IN_B\") (net 5 \"OUT_B\")\n"
        " (net 6 \"IN_C\") (net 7 \"OUT_C\") (net 8 \"IN_D\") (net 9 \"OUT_D\") (net 10 \"GND\") (net 11 \"VCC\")\n"
        " (footprint \"Test:Part\" (layer \"F.Cu\") (at 25 10)\n"
        "  (property \"Reference\" \"U1\" (at 0 -3) (layer \"F.SilkS\"))\n"
        "  (pad \"1\" smd rect (at 0 0) (size 0.8 0.8) (layers \"F.Cu\") (net 1 \"OE_N\"))\n"
        "  (pad \"2\" smd rect (at 0 4) (size 0.8 0.8) (layers \"F.Cu\") (net 2 \"IN_A\"))\n"
        "  (pad \"3\" smd rect (at 6 4) (size 0.8 0.8) (layers \"F.Cu\") (net 3 \"OUT_A\"))\n"
        "  (pad \"5\" smd rect (at 0 8) (size 0.8 0.8) (layers \"F.Cu\") (net 4 \"IN_B\"))\n"
        "  (pad \"6\" smd rect (at 6 8) (size 0.8 0.8) (layers \"F.Cu\") (net 5 \"OUT_B\"))\n"
        "  (pad \"9\" smd rect (at 0 12) (size 0.8 0.8) (layers \"F.Cu\") (net 6 \"IN_C\"))\n"
        "  (pad \"8\" smd rect (at 6 12) (size 0.8 0.8) (layers \"F.Cu\") (net 7 \"OUT_C\"))\n"
        "  (pad \"12\" smd rect (at 0 16) (size 0.8 0.8) (layers \"F.Cu\") (net 8 \"IN_D\"))\n"
        "  (pad \"11\" smd rect (at 6 16) (size 0.8 0.8) (layers \"F.Cu\") (net 9 \"OUT_D\"))\n"
        "  (pad \"7\" smd rect (at 0 20) (size 0.8 0.8) (layers \"F.Cu\") (net 10 \"GND\"))\n"
        "  (pad \"14\" smd rect (at 6 20) (size 0.8 0.8) (layers \"F.Cu\") (net 11 \"VCC\"))\n"
        " )\n)\n";
    const auto num_pcb = read_kicad_pcb(numeric_board);
    const auto num_swapped = apply_verified_swap_to_pcb(num_pcb, contract, moves);
    REQUIRE(num_swapped.record.accepted);
    CHECK(num_swapped.referee_report.passed);
    const auto num_after = read_kicad_pcb(num_swapped.swapped_pcb_text);
    CHECK(num_after.find_pad("U1", "2")->net_name == "IN_B");
    CHECK(num_after.find_pad("U1", "3")->net_name == "OUT_B");
    CHECK(num_after.find_pad("U1", "1")->net_name == "OE_N");
    const auto num_back = apply_verified_swap_to_pcb(num_after, contract, num_swapped.record.inverse);
    REQUIRE(num_back.record.accepted);
    CHECK(num_back.swapped_pcb_text == numeric_board);
}

TEST_CASE("channel swap: optimizer selects equal channel swaps while keeping shared pins, unequal channels and routed channels fixed",
          "[channel_swap][swap_contract][item259]") {
    const auto pcb = read_kicad_pcb(quad_buffer_board());
    const auto contract = parse_swap_contract_json(kQuadBufferContract);

    // Crossed channels A and B swap; unequal channel D stays fixed even though C/D are crossed.
    const auto rec = optimize_channel_swaps(pcb, contract);
    REQUIRE(rec.accepted);
    CHECK(rec.moves == make_channel_swap_moves(contract, "quad_buf", "A", "B"));

    const auto applied = apply_verified_swap_to_pcb(pcb, contract, rec.moves);
    REQUIRE(applied.record.accepted);
    CHECK(applied.referee_report.passed);
    const auto after_pcb = read_kicad_pcb(applied.swapped_pcb_text);
    CHECK(after_pcb.find_pad("U1", "1")->net_name == "OE_N");
    CHECK(after_pcb.find_pad("U1", "12")->net_name == "IN_D");
    CHECK(after_pcb.find_pad("U1", "11")->net_name == "OUT_D");

    // Running optimize_channel_swaps again on the uncrossed board produces zero moves.
    const auto second = optimize_channel_swaps(after_pcb, contract);
    REQUIRE(second.accepted);
    CHECK(second.moves.empty());

    // Multi-class contract: both classes optimize independently (A<->B and C<->D).
    const auto classed = parse_swap_contract_json(kClassedBufferContract);
    const auto classed_rec = optimize_channel_swaps(pcb, classed);
    REQUIRE(classed_rec.accepted);
    CHECK(classed_rec.moves.size() == 8);

    // Routed-copper guards: segment, arc, via and zone fill touching channel A keep it fixed unless opted in.
    const std::vector<std::string> copper_cases = {
        " (segment (start 25 14) (end 20 14) (width 0.25) (layer \"F.Cu\") (net \"IN_A\"))\n",
        " (arc (start 25 14) (mid 23 13) (end 20 14) (width 0.25) (layer \"F.Cu\") (net \"IN_A\"))\n",
        " (via (at 25 14) (size 0.6) (drill 0.3) (layers \"F.Cu\" \"B.Cu\") (net \"IN_A\"))\n",
        " (zone (net \"IN_A\") (layer \"F.Cu\") (polygon (pts (xy 24 13) (xy 26 13) (xy 26 15) (xy 24 15)))"
        "  (filled_polygon (layer \"F.Cu\") (pts (xy 24 13) (xy 26 13) (xy 26 15) (xy 24 15))))\n",
    };
    for (const auto& copper : copper_cases) {
        const auto routed_pcb = read_kicad_pcb(quad_buffer_board(copper));
        const auto guarded = optimize_channel_swaps(routed_pcb, contract, false);
        REQUIRE(guarded.accepted);
        // Channel A is fixed by routed copper, so A cannot swap with B.
        for (const auto& m : guarded.moves) {
            CHECK(m.from != SwapPad{"U1", "2"});
            CHECK(m.to != SwapPad{"U1", "2"});
        }
        const auto forced = optimize_channel_swaps(routed_pcb, contract, true);
        REQUIRE(forced.accepted);
        CHECK(forced.moves == make_channel_swap_moves(contract, "quad_buf", "A", "B"));
    }

    // Contract with a pins group alongside a channels group skips the pins group cleanly.
    const std::string mixed = R"({
      "schema_version": 1,
      "groups": [
        {"name": "hdr", "type": "pins", "ref": "J1", "pins": ["2", "3"]},
        {"name": "quad_buf", "type": "channels", "ref": "U1", "shared_pins": ["1", "7", "14"], "channels": [
          {"name": "A", "terminals": {"in": "2", "out": "3"}},
          {"name": "B", "terminals": {"in": "5", "out": "6"}},
          {"name": "C", "terminals": {"in": "9", "out": "8"}},
          {"name": "D", "equal": false, "terminals": {"in": "12", "out": "11"}}
        ]}
      ]
    })";
    const auto mixed_rec = optimize_channel_swaps(pcb, parse_swap_contract_json(mixed));
    REQUIRE(mixed_rec.accepted);
    CHECK(mixed_rec.moves == make_channel_swap_moves(contract, "quad_buf", "A", "B"));

    // Missing shared pin on the board is refused during precheck.
    std::string bad_shared = kQuadBufferContract;
    bad_shared.replace(bad_shared.find("\"14\""), 4, "\"99\"");
    const auto missing = optimize_channel_swaps(pcb, parse_swap_contract_json(bad_shared));
    CHECK_FALSE(missing.accepted);
    CHECK(refusal_codes(missing) == Codes{"swap.pad_missing"});
}

TEST_CASE("channel swap: schema validation, helper errors and code names", "[channel_swap][swap_contract][item259]") {
    const auto with = [](std::string text, const std::string& old, const std::string& repl) {
        const auto pos = text.find(old);
        REQUIRE(pos != std::string::npos);
        return text.replace(pos, old.size(), repl);
    };

    CHECK_THROWS_WITH(parse_swap_contract_json(with(kQuadBufferContract, "\"equal\": true", "\"equal\": 1")),
                      ContainsSubstring(".equal: expected true or false"));
    CHECK_THROWS_WITH(parse_swap_contract_json(with(kClassedBufferContract, "\"class\": \"std\"", "\"class\": \"\"")),
                      ContainsSubstring(".class: expected a name"));
    CHECK_THROWS_WITH(parse_swap_contract_json(with(kQuadBufferContract, "[\"1\", \"7\", \"14\"]", "\"1\"")),
                      ContainsSubstring(".shared_pins: expected an array"));
    CHECK_THROWS_WITH(parse_swap_contract_json(with(kQuadBufferContract, "[\"1\", \"7\", \"14\"]", "[\"1\", \"2\"]")),
                      ContainsSubstring("pad U1:2 occurs more than once"));
    CHECK_THROWS_WITH(parse_swap_contract_json(with(kQuadBufferContract, "[\"1\", \"7\", \"14\"]", "[\"1\", \"1\"]")),
                      ContainsSubstring("pad U1:1 occurs more than once"));
    CHECK_THROWS_WITH(parse_swap_contract_json(
                          R"({"schema_version": 1, "groups": [{"name": "p", "type": "pins", "ref": "U1", "shared_pins": ["1"], "pins": ["2", "3"]}]})"),
                      ContainsSubstring("unknown key 'shared_pins'"));

    const auto contract = parse_swap_contract_json(kQuadBufferContract);
    CHECK_THROWS_WITH(make_channel_swap_moves(contract, "missing", "A", "B"), ContainsSubstring("not found"));
    CHECK_THROWS_WITH(make_channel_swap_moves(contract, "quad_buf", "A", "Z"), ContainsSubstring("not found"));

    const auto pin_only = parse_swap_contract_json(
        R"({"schema_version": 1, "groups": [{"name": "p", "type": "pins", "ref": "U1", "pins": ["2", "5"]}]})");
    CHECK_THROWS_WITH(make_channel_swap_moves(pin_only, "p", "2", "5"), ContainsSubstring("not a channel group"));

    SwapContract mismatched_roles = contract;
    mismatched_roles.groups[0].units[1].terminals.erase("out");
    CHECK_THROWS_WITH(make_channel_swap_moves(mismatched_roles, "quad_buf", "A", "B"),
                      ContainsSubstring("lacks role 'out'"));

    KiCadPcb empty_raw;
    CHECK_THROWS_AS(apply_verified_swap_to_pcb(empty_raw, contract, {}), std::invalid_argument);

    // Every SwapRefusalCode has its stable finding code string.
    Codes names;
    for (int i = 0; i <= static_cast<int>(SwapRefusalCode::ChannelUnequal); ++i)
        names.emplace_back(swap_refusal_code_name(static_cast<SwapRefusalCode>(i)));
    CHECK(names == Codes{"swap.pad_missing", "swap.pad_ambiguous", "swap.not_permutation", "swap.outside_contract",
                         "swap.crosses_groups", "swap.channel_split", "swap.pair_split", "swap.role_changed",
                         "swap.polarity_reversed", "swap.inverse_failed", "swap.shared_pin_moved",
                         "swap.channel_unequal"});
}

TEST_CASE("cli: --swap-channels verifies, optimizes and writes a round-trip board",
          "[cli][channel_swap][swap_contract][item259]") {
    const TempFolder d;
    const std::string original = quad_buffer_board();
    const auto board = d.write("quad.kicad_pcb", original);
    const auto contract = d.write("contract.json", kQuadBufferContract);
    const auto swapped = (d.path / "swapped.kicad_pcb").string();
    const auto restored = (d.path / "restored.kicad_pcb").string();
    const auto report = (d.path / "record.json").string();

    // Automatic equal-channel optimization and lossless board write-back.
    const auto opt_res = cli({"--input", board, "--swap-contract", contract, "--swap-channels",
                              "--output", swapped, "--report", report});
    INFO(opt_res.err);
    CHECK(opt_res.code == kExitOk);
    const std::string rec_json = d.read("record.json");
    CHECK_THAT(rec_json, ContainsSubstring("\"accepted\": true"));
    CHECK_THAT(rec_json, ContainsSubstring(R"({"ref": "U1", "pad": "2", "old_net": "IN_A", "new_net": "IN_B"})"));
    CHECK_THAT(rec_json, ContainsSubstring(R"({"ref": "U1", "pad": "3", "old_net": "OUT_A", "new_net": "OUT_B"})"));
    REQUIRE(fs::exists(swapped));

    // Extract the inverse permutation from the JSON report and apply it through the CLI.
    const std::string key = "\"inverse\": ";
    const auto start = rec_json.find(key) + key.size();
    const auto inv_text = rec_json.substr(start, rec_json.find(",\n  \"final_assignments\"") - start);
    const auto inv_file = d.write("inverse.json", inv_text);
    const auto back_res = cli({"--input", swapped, "--swap-contract", contract, "--swap-channels",
                               "--swap-permutation", inv_file, "--output", restored});
    INFO(back_res.err);
    CHECK(back_res.code == kExitOk);
    CHECK(d.read("restored.kicad_pcb") == original);

    // Refused permutations (half-channel, shared-pin, unequal-channel) return kExitPartial and write no board.
    const auto check_refused = [&](const std::string& name, const TextPairs& moves, const std::string& expected_code) {
        const auto mfile = d.write(name + ".json", moves_json(moves));
        const auto out_path = (d.path / (name + ".kicad_pcb")).string();
        const auto r = cli({"--input", board, "--swap-contract", contract, "--swap-channels",
                            "--swap-permutation", mfile, "--output", out_path});
        CHECK(r.code == kExitPartial);
        CHECK_THAT(r.out, ContainsSubstring("\"accepted\": false"));
        CHECK_THAT(r.out, ContainsSubstring("\"" + expected_code + "\""));
        CHECK_FALSE(fs::exists(out_path));
    };
    check_refused("half", {{"U1:2", "U1:5"}, {"U1:5", "U1:2"}}, "swap.channel_split");
    check_refused("shared", {{"U1:1", "U1:2"}, {"U1:2", "U1:1"}}, "swap.shared_pin_moved");
    check_refused("unequal", {{"U1:2", "U1:12"}, {"U1:12", "U1:2"}, {"U1:3", "U1:11"}, {"U1:11", "U1:3"}},
                  "swap.channel_unequal");

    // Usage checks.
    CHECK(cli({"--input", board, "--swap-channels"}).code == kExitUsage);
    CHECK(cli({"--input", board, "--swap-contract", contract, "--swap-channels", "--swap-channels"}).code ==
          kExitUsage);
    CHECK(cli({"--input", board, "--swap-contract", contract, "--swap-channels", "--pin-swap", "U1:2,5"}).code ==
          kExitUsage);
}
