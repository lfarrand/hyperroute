// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#include "kr/native_plan.hpp"

#include <catch2/catch_approx.hpp>
#include <catch2/catch_test_macros.hpp>

#include <algorithm>
#include <cstdlib>
#include <fstream>
#include <iterator>

namespace {
using namespace kr;

std::string load(const std::string& file) {
    std::ifstream input(file, std::ios::binary);
    REQUIRE(input.good());
    return {std::istreambuf_iterator<char>(input), {}};
}

const std::string directory = KR_SOURCE_DIR "/tests/fixtures/net-chains/";

NativeChainFiles fixture(const std::string& name) {
    const auto* qa = std::getenv("KR_CHAIN_QA_DIR");
    const auto base = (qa ? std::string(qa) + "/" : directory) + name + ".kicad_";
    return {load(base + "sch"), load(base + "pcb"), {}, load(base + "pro")};
}

bool reports(const NativeChainExchange& exchange, std::string_view field) {
    return std::ranges::any_of(exchange.losses, [&](const auto& loss) { return loss.find(field) != loss.npos; });
}

void replace(std::string& text, std::string_view old, std::string_view value) {
    const auto pos = text.find(old);
    REQUIRE(pos != text.npos);
    text.replace(pos, old.size(), value);
}

void check_stable(const NativeChainExchange& saved) {
    INFO(saved.error);
    REQUIRE(saved.ok());
    auto copy = saved.files;
    copy.sidecar.clear();
    const auto read = read_native_chains(copy);
    REQUIRE(read.ok());
    REQUIRE(read.paths == saved.paths);
    const auto again = write_native_chains(read.files, read.paths);
    REQUIRE(again.ok());
    CHECK(again.files.board == saved.files.board);
    CHECK(again.files.schematic == saved.files.schematic);
    CHECK(again.files.sidecar == saved.files.sidecar);
    CHECK(again.files.project == saved.files.project);
}

TEST_CASE("Native chain direction follows the saved pins in both KiCad fixtures", "[native_chains]") {
    for (bool terminals : {false, true}) {
        CAPTURE(terminals);
        const auto files = fixture(terminals ? "terminals" : "members");
        CHECK_THROWS_AS(read_kicad_pcb(files.board), ParseError);
        const auto input = read_native_chains(files);
        INFO(input.error);
        REQUIRE(input.ok());
        REQUIRE(input.paths.xsignals.size() == 2);
        const auto& first = input.paths.xsignals[0];
        const auto& second = input.paths.xsignals[1];
        CHECK(first.start_pin == (terminals ? "U1-6" : "U2-6"));
        CHECK(first.end_pin == (terminals ? "U2-6" : "U1-6"));
        CHECK(first.class_name == "CHAIN_NC_1");
        CHECK(second.start_pin == (terminals ? "U4-6" : "U3-6"));
        REQUIRE(first.series_components.size() == 2);
        REQUIRE(second.series_components.size() == 2);
        CHECK(first.series_components[0].ref == (terminals ? "R1" : "R2"));
        CHECK(first.series_components[1].in_pin == (terminals ? "1" : "2"));
        CHECK(second.series_components[0].ref == (terminals ? "R4" : "R3"));
        const auto saved = write_native_chains(files, input.paths);
        check_stable(saved);
        CHECK(saved.files.project == files.project);
        CHECK(reports(saved, "net_chain_bridge_prop_delay"));
        CHECK_FALSE(reports(saved, "source only"));
        auto native = saved.files;
        native.sidecar.clear();
        const auto root = parse_kicad_sexpr(native.board);
        const auto* property = root.find("property");
        REQUIRE(property);
        native.board.erase(property->byte_start, property->byte_end - property->byte_start);
        CHECK(read_native_chains(native).paths == input.paths);
        if (terminals) {
            const auto down = write_native_chains(files, input.paths, 10);
            CHECK(reports(down, "CHAIN_1: terminal_pad"));
            CHECK(reports(down, "CHAIN_2: terminal_pad"));
            CHECK(reports(down, "net_chain_bridge_prop_delay"));
            CHECK(down.files.board == files.board);
            CHECK(native.board.find(R"((terminal_pad "5c2795a5-0060-4bb1-98ff-3da6cb6a114a"))") != native.board.npos);
        }
    }
}

TEST_CASE("The adapter refuses inconsistent pin evidence before it writes a chain", "[native_chains]") {
    auto files = fixture("terminals");
    const auto good = read_native_chains(files);
    REQUIRE(good.ok());
    constexpr auto source = "5c2795a5-0060-4bb1-98ff-3da6cb6a114a";
    SECTION("missing terminal") { replace(files.board, source, "missing"); }
    SECTION("duplicate pad ID") { replace(files.board, "cea5a398-d9c3-4459-bd09-916b5f349173", source); }
    SECTION("duplicate terminal") { replace(files.board, "(terminal_pad", "(terminal_pad \"extra\") (terminal_pad"); }
    SECTION("wrong terminal order") {
        replace(files.schematic, R"((from "U1" "6"))", R"((from "U2" "6"))");
        replace(files.schematic, R"((to "U2" "6"))", R"((to "U1" "6"))");
    }
    SECTION("duplicate chain ID") { replace(files.board, "CHAIN_2", "CHAIN_1"); }
    SECTION("missing reference") { replace(files.schematic, R"((from "U1")", R"((from "U8")"); }
    SECTION("ambiguous pin boundary") {
        replace(files.board, R"("Reference" "U1")", R"("Reference" "U1-A")");
        replace(files.schematic, R"("U1" "6")", R"("U1" "A-6")");
    }
    SECTION("branch") {
        replace(files.board, "(net_chains", R"pcb((footprint "T" (property "Reference" "J1")
            (pad "1" (net "Net-(R1-Pad2)"))) (net_chains)pcb");
    }
    SECTION("third pin without a net") {
        replace(files.board, R"((property "Reference" "R1")", R"((pad "3") (property "Reference" "R1")");
    }
    SECTION("unknown version") { replace(files.schematic, "20260722", "20280722"); }
    const auto read = read_native_chains(files);
    CHECK_FALSE(read.ok());
    CHECK(read.paths.empty());
    const auto saved = write_native_chains(files, good.paths);
    CHECK_FALSE(saved.ok());
    CHECK(saved.files.board == files.board);
    CHECK(saved.files.schematic == files.schematic);
}

TEST_CASE("A downgrade keeps unsupported fields and checks the recovery data", "[native_chains]") {
    auto files = fixture("members");
    files.project = R"({"net_settings":{"net_chain_classes":{"CHAIN_1":{"limit":0}}}})";
    replace(files.schematic, "(nets", "(future_limit 42) (nets");
    replace(files.board, "(members", "(future_budget 5) (members");
    auto input = read_native_chains(files);
    REQUIRE(input.ok());
    const auto refused = write_native_chains(files, input.paths);
    CHECK_FALSE(refused.ok());
    CHECK(refused.files.board == files.board);
    CHECK(refused.files.schematic == files.schematic);
    const auto down = write_native_chains(files, input.paths, 10);
    REQUIRE_FALSE(down.ok());
    CHECK(reports(down, "future_limit 42"));
    CHECK(reports(down, "future_budget 5"));
    CHECK(reports(down, "net_chain_classes.CHAIN_1.limit"));
    CHECK(down.files.project == files.project);
    CHECK(down.files.sidecar == serialize_xsignal_config_json(input.paths));
    auto bad = input.paths;
    bad.xsignals[0].budget.min_delay_ps = -1;
    const auto invalid = write_native_chains(down.files, bad, 10);
    CHECK(reports(invalid, "cannot recover"));
    CHECK(invalid.files.sidecar == down.files.sidecar);
    bad = input.paths;
    bad.xsignals.push_back(bad.xsignals[0]);
    const auto duplicate = write_native_chains(down.files, bad, 10);
    CHECK(reports(duplicate, "duplicate chain ID"));
    CHECK(duplicate.files.sidecar == down.files.sidecar);
}

TEST_CASE("A schematic resave cannot bypass the board terminal check", "[native_chains]") {
    auto files = fixture("terminals");
    auto input = read_native_chains(files);
    REQUIRE(input.ok());
    files.schematic = "(kicad_sch (version 20261130))";
    files.sidecar = serialize_xsignal_config_json(input.paths);
    CHECK(read_native_chains(files).paths == input.paths);
    auto& path = input.paths.xsignals.front();
    std::swap(path.start_pin, path.end_pin);
    files.sidecar = serialize_xsignal_config_json(input.paths);
    const auto rejected = read_native_chains(files);
    CHECK_FALSE(rejected.ok());
    CHECK(reports(rejected, "terminal pads disagree"));
}

XSignalConfig channels() {
    XSignalConfig paths;
    auto& group = paths.groups.emplace_back();
    group.name = "Channel";
    group.xsignal_names = {"P", "N"};
    group.tolerance_ps = 10;
    for (const std::string name : {"P", "N", "Clock", "Data"}) {
        auto& path = paths.xsignals.emplace_back();
        path.name = name;
        const auto pin = std::to_string(paths.xsignals.size());
        path.start_pin = "U1-" + pin;
        path.end_pin = "U2-" + pin;
        if (name == "Clock") {
            path.series_components = {{"R1", "resistor", "2", "1", 1.5}};
        } else if (name == "Data") {
            path.series_components = {{"R2", "resistor", "2", "1", 1}, {"C3", "capacitor", "2", "1", 2}};
        } else {
            path.series_components = {{"C" + pin, "capacitor", "2", "1", 0}};
            path.group_name = group.name;
            path.diff_pair_name = "Link";
            path.polarity = name == "P" ? XSignalPolarity::Positive : XSignalPolarity::Negative;
            path.mate_xsignal = name == "P" ? "N" : "P";
        }
        path.budget.max_delay_ps = 300;
    }
    return paths;
}

TEST_CASE("Capacitors, termination and two hops retain connectivity and delay on copies", "[native_chains]") {
    const NativeChainFiles files{"(kicad_sch (version 20260722))", load(directory + "pins.kicad_pcb")};
    auto paths = channels();
    const auto saved = write_native_chains(files, paths);
    check_stable(saved);
    const auto down = write_native_chains(saved.files, saved.paths, 10);
    REQUIRE_FALSE(down.ok());
    CHECK(down.files.board == saved.files.board);
    CHECK(down.files.schematic == saved.files.schematic);
    CHECK(reports(down, "max_delay_ps"));
    CHECK(reports(down, "Channel: group.tolerance_ps"));
    CHECK(reports(down, "polarity"));
    CHECK(reports(down, "R2.propagation_delay_ps"));
    XSignalConfig restored;
    std::vector<std::string> errors;
    REQUIRE(parse_xsignal_config_json(down.files.sidecar, restored, errors));
    REQUIRE(restored == saved.paths);
    CHECK(restored.xsignals.back().ordered_nets == std::vector<std::string>{"DATA", "MID", "OUT"});

    const auto original = load(directory + "routed.kicad_pcb");
    const auto* copy = std::getenv("KR_CHAIN_BOARD_COPY");
    const auto board = read_kicad_pcb(copy ? load(copy) : original);
    const auto before = audit_xsignals(read_kicad_pcb(original), paths.xsignals, paths.groups);
    const auto after = audit_xsignals(board, restored.xsignals, restored.groups);
    CHECK(before.status == "pass");
    CHECK(after.status == "pass");
    REQUIRE(before.xsignals.size() == 4);
    REQUIRE(after.xsignals.size() == 4);
    for (std::size_t i = 0; i < before.xsignals.size(); ++i) {
        const auto& a = before.xsignals[i];
        const auto& b = after.xsignals[i];
        CAPTURE(a.name);
        CHECK(a.connected);
        CHECK(b.connected);
        CHECK(b.name == a.name);
        CHECK(b.start_pin == a.start_pin);
        CHECK(b.end_pin == a.end_pin);
        CHECK(b.net_names == a.net_names);
        CHECK(b.total_delay_ps == Catch::Approx(a.total_delay_ps));
        CHECK(b.copper_delay_ps > 0);
        REQUIRE(b.series_components.size() == (a.name == "Data" ? 2 : 1));
        for (const auto& part : b.series_components) {
            CHECK(part.in_pin == "2");
            CHECK(part.out_pin == "1");
        }
    }
    REQUIRE(after.diff_pairs.size() == 1);
    CHECK_FALSE(after.diff_pairs.front().polarity_swapped);
    std::swap(paths.xsignals[0].polarity, paths.xsignals[1].polarity);
    const auto reversed = write_native_chains(files, paths);
    REQUIRE(reversed.ok());
    const auto audit = audit_xsignals(board, reversed.paths.xsignals, reversed.paths.groups);
    REQUIRE(audit.diff_pairs.size() == 1);
    CHECK(audit.diff_pairs.front().polarity_swapped);
    CHECK(audit.status == "fail");
}
}  // namespace
