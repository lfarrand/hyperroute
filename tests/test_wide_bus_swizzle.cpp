// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2027 Lee Farrand
#include <catch2/catch_test_macros.hpp>

#include "kicad_drc.hpp"
#include "kr/input_sha256.hpp"
#include "kr/schematic_writer.hpp"
#include "kr/swap_schematic_apply.hpp"
#include "kr/wide_bus_swizzle.hpp"
#include "strict_json.hpp"

#include <algorithm>
#include <array>
#include <chrono>
#include <cmath>
#include <filesystem>
#include <fstream>
#include <stdexcept>

namespace {
using namespace kr;
namespace fs = std::filesystem;

std::string number(int index) { return std::to_string(index + 1); }

std::string net(int index) {
    const int role = index % 11;
    if (role < 8) return "DQ" + std::to_string(index / 11 * 8 + role);
    return std::string(role == 8 ? "DQS_P" : role == 9 ? "DQS_N" : "DM") + std::to_string(index / 11);
}

std::string terminal(int i) {
    return "[\"" + number(i) + "\",\"" + net(i) + "\"]";
}

std::string replaced(std::string text, const std::string& old, const std::string& next) {
    text.replace(text.find(old), old.size(), next);
    return text;
}

std::string symbol_uuid(const std::string& ref) { return deterministic_schematic_uuid("899", ref); }

// The far device has the opposite byte order. Each data byte also has the
// opposite bit order. The ECC byte and the four control pins stay straight.
struct Breakout {
    int bytes;
    std::string pcb, json;

    int target(int i) const {
        if (i >= 11 * bytes) return i;
        const int b = i % 11;
        return (bytes - 1 - i / 11) * 11 + (b < 8 ? 7 - b : b);
    }

    explicit Breakout(int count) : bytes(count) {
        json = R"({"schema_version":1,"interface":"DDR5","ref":"U1","locked_pins":["A","CMD","CK","RST"],"lanes":[)";
        for (int lane = 0; lane <= bytes; ++lane) {
            const int start = lane * 11;
            if (lane) json += ',';
            json += lane == bytes ? R"({"group":"check","ecc":true,)" : R"({"group":"data","ecc":false,)";
            json += R"("offset_um":0,"tolerance_um":200000,"max_skew_um":200000,"bit_groups":"00000000","dq":[)";
            for (int b = 0; b < 8; ++b) {
                if (b) json += ',';
                json += terminal(start + b);
            }
            json += "],\"dqs_p\":" + terminal(start + 8) + ",\"dqs_n\":" + terminal(start + 9) +
                    ",\"dm\":" + terminal(start + 10) + "}";
        }
        json += "]}";
        pcb = R"pcb((kicad_pcb (version 20260206) (generator "pcbnew")
          (general (thickness 1.6)) (paper "A4")
          (layers (0 "F.Cu" signal) (2 "B.Cu" signal) (37 "F.SilkS" user "F.Silkscreen")
            (39 "F.Mask" user) (44 "Edge.Cuts" user) (49 "F.Fab" user))
          (setup (pad_to_mask_clearance 0))
          (gr_rect (start 10 10) (end 40 132) (stroke (width 0.05) (type solid)) (fill no)
            (layer "Edge.Cuts") (uuid "10000000-0000-4000-8000-000000000899"))
)pcb";
        for (int side : {0, 1}) {
            const auto ref = "U" + number(side);
            pcb += "(footprint \"Bus\" (layer \"F.Cu\") (uuid \"" + deterministic_schematic_uuid("fp", ref) +
                   "\") (at " + std::to_string(20 + 10 * side) + " 20)\n"
                   "(property \"Reference\" \"" + ref + "\" (at 0 -2) (layer \"F.SilkS\") (hide yes))"
                   "(property \"Value\" \"Bus\" (at 0 -4) (layer \"F.Fab\") (hide yes))"
                   "(path \"/" + symbol_uuid(ref) + "\") (attr smd)\n";
            auto pad = [&](const std::string& pin, const std::string& name, int y) {
                pcb += "(pad \"" + pin + "\" smd rect (at 0 " + std::to_string(y) +
                       ") (size 0.5 0.5) (layers \"F.Cu\" \"F.Mask\") (net \"" + name +
                       "\") (pinfunction \"" + name + "\") (pintype \"passive\") (uuid \"" +
                       deterministic_schematic_uuid(ref, pin) + "\"))\n";
            };
            int n = 11 * (bytes + 1);
            for (int i = 0; i < n; ++i) pad(number(i), net(i), side ? target(i) : i);
            for (const auto* name : {"A", "CMD", "CK", "RST"}) pad(name, name, n++);
            pcb += ")\n";
        }
        pcb += ")\n";
    }
};

TEST_CASE("Wide buses keep a complete byte and reduce crossings and length", "[wide_bus]") {
    for (int bytes : {4, 8}) {
        const Breakout board(bytes);
        const auto best = optimize_wide_bus_swizzle(board.pcb, board.json);
        REQUIRE(best.change.accepted);
        CHECK(best.before.crossings > 0);
        CHECK(best.after.crossings == 0);
        CHECK(best.after.length_um == 110000 * (bytes + 1));
        CHECK(best.after.length_um < best.before.length_um);
        CHECK(best.after.twice_error_um == 0);
        CHECK_FALSE(best.limit_reached);
        const auto after = read_kicad_pcb(best.board_text);
        for (int i = 0; i < 11 * (bytes + 1); ++i)
            CHECK(after.find_pad("U1", number(board.target(i)))->net_name == net(i));
        const auto json = format_swap_change_record_json(best.change);
        const auto record = parse_swap_change_record_json(json);
        CHECK(parse_ses_was_is(record.forward.was_is_ses) == record.forward.moves);
        CHECK(parse_ses_was_is(record.inverse.was_is_ses) == record.inverse.moves);
        CHECK(record.board_sha256_before == input_sha256(board.pcb));
        CHECK(record.board_sha256_after == input_sha256(best.board_text));
        CHECK(apply_swap_direction_to_pcb_text(board.pcb, record.forward) == best.board_text);
        const auto restored = apply_swap_direction_to_pcb_text(best.board_text, record.inverse);
        CHECK(restored == board.pcb);
        CHECK(input_sha256(restored) == record.board_sha256_before);
        const auto replay = verify_wide_bus_swizzle(board.pcb, board.json, record.forward.moves);
        CHECK(format_swap_change_record_json(replay.change) == json);
        for (unsigned threads : {1u, 4u}) {
            for (int run = 0; run < 3; ++run) {
                const auto other = optimize_wide_bus_swizzle(board.pcb, board.json, {100000, threads});
                CHECK(other.nodes == best.nodes);
                CHECK(other.after == best.after);
                CHECK(other.schematic_contract_json == best.schematic_contract_json);
                CHECK(format_swap_change_record_json(other.change) == json);
            }
        }
        // Compare the complete record with the same bytes on each compiler.
        const auto expected = bytes == 4 ? "1b4a7b4b7eb138a79e8d63553339cfd8bd943d144f67eff7710eef32bc235316"
                                         : "b1acbde33b4266dae8ecc8c19811a4000c33e15abd1127ff4b48f4ba03f91827";
        CHECK(input_sha256(json) == expected);
    }
}

std::vector<SwapMove> exchange(std::string a, std::string b) {
    return {{{"U1", a}, {"U1", b}}, {{"U1", b}, {"U1", a}}};
}

TEST_CASE("Wide bus refuses unsafe complete and partial permutations", "[wide_bus]") {
    const Breakout b(2);
    auto moves = exchange("1", "12");
    SECTION("one cross-byte bit") {}
    SECTION("one strobe leg") { moves = exchange("9", "20"); }
    SECTION("mask") { moves = exchange("11", "22"); }
    SECTION("strobe polarity") { moves = exchange("9", "10"); }
    SECTION("DQ to DM") { moves = exchange("1", "11"); }
    SECTION("control") { moves = exchange("1", "CK"); }
    SECTION("ECC bit") { moves = exchange("23", "24"); }
    SECTION("ECC byte") {
        moves.clear();
        for (int i = 0; i < 11; ++i) {
            const auto pair = exchange(number(i), number(i + 22));
            moves.insert(moves.end(), pair.begin(), pair.end());
        }
    }
    SECTION("missing inverse") { moves.pop_back(); }
    SECTION("duplicate source") { moves.push_back(moves.front()); }
    SECTION("strobe and mask stay behind") {
        moves.clear();
        for (int i = 0; i < 8; ++i) {
            const auto pair = exchange(number(i), number(i + 11));
            moves.insert(moves.end(), pair.begin(), pair.end());
        }
    }
    CHECK_THROWS_AS(verify_wide_bus_swizzle(b.pcb, b.json, moves), std::invalid_argument);
}

TEST_CASE("Wide bus requires explicit permissions and valid timing", "[wide_bus]") {
    Breakout b(1);
    auto check = [&](const std::vector<SwapMove>& m) { return verify_wide_bus_swizzle(b.pcb, b.json, m); };
    SECTION("explicit polarity and ECC permissions") {
        b.json.insert(1, R"("allow_dqs_reversal":true,"allow_ecc_swap":true,)");
        CHECK(check(exchange("9", "10")).change.accepted);
        CHECK(check(exchange("12", "13")).change.accepted);
        CHECK_THROWS_AS(check(exchange("1", "12")), std::invalid_argument);
    }
    SECTION("bit groups") {
        b.json = replaced(b.json, "00000000", "00112233");
        CHECK(check(exchange("1", "2")).change.accepted);
        CHECK_THROWS_AS(check(exchange("2", "3")), std::invalid_argument);
    }
    SECTION("strict window and node cap") {
        b.json = replaced(b.json, "200000", "0");
        CHECK_THROWS_AS(check({}), std::invalid_argument);
        CHECK_THROWS_AS(optimize_wide_bus_swizzle(b.pcb, b.json, {1}), std::invalid_argument);
        const auto fit = optimize_wide_bus_swizzle(b.pcb, b.json);
        CHECK_FALSE(fit.before.within_limits);
        CHECK(fit.after.within_limits);
        b.json = replaced(b.json, "offset_um\":0", "offset_um\":-1");
        CHECK_THROWS_AS(optimize_wide_bus_swizzle(b.pcb, b.json), std::invalid_argument);
    }
    SECTION("unequal strobe legs") {
        b.json = replaced(b.json, R"("max_skew_um":200000)", R"("max_skew_um":0)");
        b.pcb = replaced(b.pcb, R"((pad "9" smd rect (at 0 8))", R"((pad "9" smd rect (at 0.1 8))");
        CHECK_THROWS_AS(check({}), std::invalid_argument);
    }
    SECTION("feasible original at the cap") {
        const auto result = optimize_wide_bus_swizzle(b.pcb, b.json, {2});
        CHECK(result.limit_reached);
        CHECK(result.nodes == 2);
        CHECK(result.board_text == b.pcb);
    }
    SECTION("alternate protocols and Euclidean length") {
        for (const auto* protocol : {"DDR4", "LPDDR5", "HBM"}) {
            const auto contract = replaced(replaced(b.json, "DDR5", protocol), "\"dm\"", "\"dbi\"");
            const auto best = optimize_wide_bus_swizzle(b.pcb, contract, {10000, 4, true});
            CHECK(best.after.crossings == 0);
            CHECK(best.before.length_um > best.after.length_um);
        }
    }
}

TEST_CASE("Wide bus rejects invalid contracts before search", "[wide_bus]") {
    Breakout b(2);
    SECTION("ambiguous remote pad") {
        b.pcb.replace(b.pcb.rfind("(pad \"2\""), 8, "(pad \"1\"");
    }
    SECTION("bad JSON") { b.json += "]"; }
    SECTION("duplicate field") { b.json.insert(1, R"("ref":"U1",)"); }
    SECTION("unknown field") { b.json.insert(1, R"("allow":true,)"); }
    SECTION("bad flag") { b.json.insert(1, R"("allow_ecc_swap":1,)"); }
    SECTION("locked pad") { b.json = replaced(b.json, "\"A\"", "\"1\""); }
    SECTION("missing pad") { b.json = replaced(b.json, "\"A\"", "\"X\""); }
    SECTION("bad pin") { b.json = replaced(b.json, "\"A\"", "\" A\""); }
    SECTION("duplicate pad") { b.json = replaced(b.json, terminal(1), terminal(0)); }
    SECTION("stale binding") { b.json = replaced(b.json, "DQ0", "DQ1"); }
    SECTION("duplicate footprint") { b.pcb = replaced(b.pcb, "U2", "U1"); }
    SECTION("duplicate board pad") { b.pcb = replaced(b.pcb, "(pad \"2\"", "(pad \"1\""); }
    SECTION("wrong width") { b.json = replaced(b.json, terminal(0) + ",", ""); }
    SECTION("bad pair") { b.json = replaced(b.json, terminal(0), "[]"); }
    SECTION("unknown protocol") { b.json = replaced(b.json, "DDR5", "DDR2"); }
    SECTION("mixed ECC and data") { b.json = replaced(b.json, "check", "data"); }
    SECTION("inconsistent groups") { b.json = replaced(b.json, "00000000", "00112233"); }
    SECTION("invalid digit") { b.json = replaced(b.json, "00000000", "00000008"); }
    SECTION("ambiguous mask") { b.json = replaced(b.json, "\"dm\":", "\"dbi\":[],\"dm\":"); }
    SECTION("fractional limit") { b.json = replaced(b.json, "200000", "2.5"); }
    CHECK_THROWS_AS(optimize_wide_bus_swizzle(b.pcb, b.json), std::invalid_argument);
}

TEST_CASE("Wide bus matches all six legal orders of three bits", "[wide_bus]") {
    Breakout b(1);
    b.json = replaced(b.json, "00000000", "00012345");
    const auto best = optimize_wide_bus_swizzle(b.pcb, b.json);
    CHECK_FALSE(best.limit_reached);
    std::array<int, 3> order{0, 1, 2};
    auto minimum = best.before.cost();
    do {
        std::vector<SwapMove> moves;
        for (int bit : {0, 1, 2})
            moves.push_back({{"U1", number(bit)}, {"U1", number(order[bit])}});
        const auto result = verify_wide_bus_swizzle(b.pcb, b.json, moves);
        minimum = std::min(minimum, result.after.cost());
        if (!result.change.forward.moves.empty()) {
            auto contract = parse_swap_contract_json(result.schematic_contract_json);
            CHECK(verify_swap_permutation(read_kicad_pcb(b.pcb), contract, result.change.forward.moves).accepted);
        }
    } while (std::next_permutation(order.begin(), order.end()));
    CHECK(best.after.cost() == minimum);
    CHECK(minimum < best.before.cost());
}

std::string contents(const fs::path& path) {
    std::ifstream file(path, std::ios::binary);
    REQUIRE(file.good());
    return {std::istreambuf_iterator<char>(file), {}};
}

struct Project {
    fs::path dir = "kr899-" + std::to_string(std::chrono::steady_clock::now().time_since_epoch().count());
    Project() { REQUIRE(fs::create_directory(dir)); }
    ~Project() { std::error_code ec; fs::remove_all(dir, ec); }
};

SwapSchematicApproval make_project(const fs::path& dir, const Breakout& fixture, const WideBusResult& result) {
    SwapSchematicApproval approval;
    approval.contract_sha256 = input_sha256(result.schematic_contract_json);
    approval.change_json = format_swap_change_record_json(result.change);
    SchematicProjectSpec spec;
    spec.project_name = "bus";
    auto& sheet = spec.root_sheet;
    sheet.file_name = "bus.kicad_sch";
    sheet.uuid = symbol_uuid("root");
    for (const auto& move : result.change.forward.moves)
        approval.gates[move.from] = {"/" + sheet.uuid, "U1", 1};
    auto& lib = sheet.lib_symbols.emplace_back();
    lib.lib_id = "Test:Bus";
    lib.default_value = "Bus";
    lib.default_footprint = "Bus";
    const auto pcb = read_kicad_pcb(fixture.pcb);
    for (const auto& fp : pcb.footprints) {
        auto& symbol = sheet.symbols.emplace_back();
        symbol.reference = fp.reference;
        symbol.lib_id = lib.lib_id;
        symbol.value = lib.default_value;
        symbol.footprint = lib.default_footprint;
        symbol.uuid = symbol_uuid(fp.reference);
        symbol.x_mm = fp.reference == "U1" ? 50.8 : 152.4;
        symbol.y_mm = 25.4;
        for (std::size_t i = 0; i < fp.pads.size(); ++i) {
            const auto& pad = fp.pads[i];
            if (fp.reference == "U1") {
                auto& pin = lib.pins.emplace_back();
                pin.number = pad.pad_number;
                pin.name = pad.net_name;
                pin.at_x_mm = -5.08;
                pin.at_y_mm = -1.27 * static_cast<double>(i);
            }
            auto& label = sheet.global_labels.emplace_back();
            label.text = pad.net_name;
            label.x_mm = symbol.x_mm + lib.pins[i].at_x_mm;
            label.y_mm = symbol.y_mm - lib.pins[i].at_y_mm;
        }
    }
    std::ofstream(dir / "bus.kicad_pcb", std::ios::binary) << fixture.pcb;
    for (const auto& file : generate_schematic_project(spec)) {
        std::ofstream(dir / file.relative_path, std::ios::binary) << file.content;
        approval.sheet_sha256[file.relative_path] = input_sha256(file.content);
    }
    return approval;
}

TEST_CASE("KiCad checks the wide bus after schematic back-annotation", "[wide_bus][live899]") {
    const auto cli = krtest::find_kicad_cli();
    if (cli.empty()) {
        if (krtest::require_live_kicad()) FAIL("Install KiCad 10.0.9.");
        SKIP("KiCad is unavailable.");
    }
    for (int bytes : {4, 8}) {
        CAPTURE(bytes);
        Project project;
        const Breakout b(bytes);
        const auto result = optimize_wide_bus_swizzle(b.pcb, b.json);
        const auto approval = make_project(project.dir, b, result);
        const auto dest = project.dir / "accepted";
        const auto undo = apply_swap_to_schematic(project.dir / "bus.kicad_pcb", dest,
            result.schematic_contract_json, approval, [&](const fs::path& staged) {
                REQUIRE(contents(staged) == result.board_text);
                // Add straight tracks to a copy. Keep the original ECO reversible.
                auto routed = result.board_text;
                routed.erase(routed.rfind(')'));
                const auto board = read_kicad_pcb(result.board_text);
                for (const auto& pad : board.find_footprint("U1")->pads) {
                    const auto y = std::to_string(std::llround(pad.position_um.y / 1000));
                    routed += "(segment (start 20 " + y + ") (end 30 " + y +
                              ") (width 0.25) (layer \"F.Cu\") (net \"" + pad.net_name +
                              "\") (uuid \"" + deterministic_schematic_uuid("track", pad.pad_number) + "\"))\n";
                }
                std::ofstream(project.dir / "live.kicad_pcb", std::ios::binary) << routed << ")\n";
                fs::copy_file(staged.parent_path() / "bus.kicad_sch", project.dir / "live.kicad_sch");
                auto run = [&](const std::string& command, const std::string& ext, const std::string& output) {
                    const auto prefix = (project.dir / "live").string();
                    const auto cmd = "\"" + cli + "\" " + command + " -o \"" + prefix + output +
                                     "\" \"" + prefix + ext + "\"";
                    REQUIRE(krtest::run_cmd_quiet(cmd) == 0);
                    return contents(prefix + output);
                };
                const auto exported = run("sch export netlist --format kicadsexpr", ".kicad_sch", ".net");
                run("sch erc --severity-error --exit-code-violations", ".kicad_sch", ".erc");
                const auto drc = run("pcb drc --all-track-errors --severity-all --schematic-parity --format json",
                                     ".kicad_pcb", ".json");
                INFO(drc);
                detail::JsonValue report;
                std::string error;
                REQUIRE(detail::StrictJsonParser(drc).parse(report, error));
                REQUIRE(report.obj_val.at("kicad_version").str_val.starts_with("10.0.9"));
                for (const auto* key : {"violations", "unconnected_items", "schematic_parity"}) {
                    REQUIRE(report.obj_val.at(key).kind == detail::JsonValue::Kind::Array);
                    REQUIRE(report.obj_val.at(key).arr_val.empty());
                }
                return SwapSchematicChecks{exported, true, true, true, true};
            });
        CHECK(contents(dest / "bus.kicad_sch") != contents(project.dir / "bus.kicad_sch"));
        CHECK(parse_swap_change_record_json(undo.change_json).forward.moves == result.change.inverse.moves);
    }
}
}  // namespace
