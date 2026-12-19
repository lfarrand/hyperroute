// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#include <catch2/catch_approx.hpp>
#include <catch2/catch_test_macros.hpp>

#include <filesystem>
#include <string>

#include "kr/audit_report.hpp"
#include "kr/region_infer.hpp"

using namespace kr;

TEST_CASE("An unnamed buck switch has no pin labels", "[placement_intent]") {
    InferBoard board;
    InferPart ic, choke;
    ic.refdes = "U1";
    ic.value = "Buck converter";
    choke.refdes = "L1";
    choke.value = "2.2uH";
    InferNet net;
    net.name = "Net-(U1-Pad3)";
    ic.pins.push_back({"3", net.name, "", ""});
    choke.pins.push_back({"1", net.name, "", ""});
    board.parts = {ic, choke};
    board.nets.push_back(net);
    CHECK(classify_infer_net(board, 0).role == RegionNetRole::SwitchingNode);
    board.parts[1].value = "10nH";
    CHECK(classify_infer_net(board, 0).role != RegionNetRole::SwitchingNode);
}

TEST_CASE("Item 47 sample has three buck switches and two ADC filters", "[placement_intent]") {
    // Labels from the board connections, independent of the classifier. Each TLV62569
    // (U3, U4, U5) drives one 2.2 uH choke. L4 and L5 feed the MAX11125 bypass caps.
    const auto path = std::filesystem::path(KR_SOURCE_DIR) / "bench/corpus/krt/ulx3s.kicad_pcb";
    const auto board = build_infer_board_from_kicad_pcb(read_kicad_pcb_file(path.string()));
    const auto report = discover_functional_regions(board);
    for (const auto* net : {"/power/L1", "/power/L2", "/power/L3"}) {
        CAPTURE(net);
        REQUIRE(report.find_net(net));
        CHECK(report.find_net(net)->role == RegionNetRole::SwitchingNode);
    }
    for (const auto* net : {"/analog/ADC3V3", "/analog/ADCD3V3"}) {
        CAPTURE(net);
        REQUIRE(report.find_net(net));
        CHECK(report.find_net(net)->role != RegionNetRole::SwitchingNode);
    }
}
