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

TEST_CASE("Item 47 sample separates non-switch nets from buck switches", "[placement_intent]") {
    // Freeze one negative control on each of the other four boards. These are
    // a DDR data line, a crystal load, a buffered logic clock and a crystal input.
    const auto root = std::filesystem::path(KR_SOURCE_DIR) / "bench/corpus/krt";
    const std::pair<const char*, const char*> labels[] = {
        {"fb_t2q_human.kicad_pcb", "/DDR3 16x1/SDQ14"},
        {"esp_prog.kicad_pcb", "Net-(C4-Pad1)"},
        {"splitflap_driver.kicad_pcb", "/CLOCK_IN"},
        {"glasgow_revC.kicad_pcb", "/XTALIN"},
    };
    for (const auto& [file, net] : labels) {
        CAPTURE(file, net);
        const auto pcb = read_kicad_pcb_file((root / file).string());
        const auto report = discover_functional_regions(build_infer_board_from_kicad_pcb(pcb));
        REQUIRE(report.find_net(net));
        CHECK(report.find_net(net)->role != RegionNetRole::SwitchingNode);
        CHECK(report.bootstrap.empty());
    }
}

TEST_CASE("Bootstrap needs the same driver on both capacitor nets", "[placement_intent]") {
    InferBoard board;
    InferPart driver, cap, choke;
    driver.refdes = "U2";
    driver.value = "Buck";
    driver.pins = {{"1", "N1", "BST", ""}, {"2", "N2", "", ""}};
    cap.refdes = "C7";
    cap.pins = {{"1", "N2", "", ""}, {"2", "N1", "", ""}};
    choke.refdes = "L1";
    choke.pins = {{"1", "N2", "", ""}};
    board.parts = {cap, driver, choke};
    InferNet net;
    net.name = "N2";
    board.nets.push_back(net);
    const auto report = discover_functional_regions(board);
    CHECK(report.to_json().find(R"("cap_ref":"C7")") != std::string::npos);
    const auto& relations = report.bootstrap;
    REQUIRE(relations.size() == 1);
    CHECK(relations[0].cap_ref == "C7");
    CHECK(relations[0].driver_ref == "U2");
    CHECK(relations[0].supply_net == "N1");
    CHECK(relations[0].switch_net == "N2");
    board.parts[1].pins[1].pin_function = "VBOOT";
    CHECK(discover_functional_regions(board).bootstrap.empty());
    board.parts[1].pins[1].pin_function.clear();
    board.parts[0].is_dnp = true;
    CHECK(discover_functional_regions(board).bootstrap.empty());
    board.parts[0].is_dnp = false;
    board.parts[0].pins[0].net_name = "GND";
    CHECK(discover_functional_regions(board).bootstrap.empty());

    // An SW pin on a different net cannot turn an ADC filter into a switch.
    board.parts[1].value = "ADC";
    board.parts[1].pins[0].pin_function = "SW";
    CHECK(classify_infer_net(board, 0).role != RegionNetRole::SwitchingNode);
}

TEST_CASE("A GPIO on a switch net does not make a processor a bootstrap driver", "[placement_intent]") {
    InferBoard board;
    InferPart cpu, driver, cap, spare;
    cpu.refdes = "U1";
    cpu.value = "Processor";
    cpu.pins = {{"1", "MODE", "BOOT", ""}, {"2", "MOTOR_PHASE", "GPIO", ""}};
    driver.refdes = "U2";
    driver.value = "Buck";
    driver.pins = {{"1", "MODE", "BST", ""}, {"2", "MOTOR_PHASE", "PHASE", ""}};
    cap.refdes = "C1";
    cap.pins = {{"1", "MODE", "", ""}, {"2", "MOTOR_PHASE", "", ""}};
    spare = cap;
    spare.refdes = "C2";
    spare.is_dnp = true;
    InferNet net;
    net.name = "MOTOR_PHASE";
    board.nets.push_back(net);
    board.parts = {cpu, cap};
    const auto strap = discover_functional_regions(board);
    REQUIRE(strap.find_net("MOTOR_PHASE"));
    CHECK(strap.find_net("MOTOR_PHASE")->role == RegionNetRole::SwitchingNode);
    CHECK(strap.bootstrap.empty());

    // The same nets can also connect a fitted driver and parallel capacitors.
    board.parts = {cpu, cap, driver, spare};
    board.parts[0].pins[1].pin_function = "gpio17";
    const auto fitted = discover_functional_regions(board).bootstrap;
    REQUIRE(fitted.size() == 1);
    CHECK(fitted[0].driver_ref == "U2");
    CHECK(fitted[0].cap_ref == "C1");
    CHECK(fitted[0].supply_net == "MODE");
    CHECK(fitted[0].switch_net == "MOTOR_PHASE");

    board.parts[3].is_dnp = false;
    const auto both = discover_functional_regions(board).bootstrap;
    REQUIRE(both.size() == 2);
    CHECK(both[0].cap_ref == "C1");
    CHECK(both[1].cap_ref == "C2");
    CHECK(both[0].driver_ref == "U2");
    CHECK(both[1].driver_ref == "U2");
    board.parts[2].is_dnp = true;
    CHECK(discover_functional_regions(board).bootstrap.empty());
}

TEST_CASE("A BOOT net name cannot turn a GPIO into a bootstrap supply", "[placement_intent]") {
    InferBoard board;
    InferPart chip, cap;
    chip.refdes = "IC1";
    chip.pins = {{"1", "/A/BOOT", "GPIO0", ""}, {"2", "/A/SW", "SW", ""}};
    cap.refdes = "C1";
    cap.pins = {{"1", "/A/SW", "", ""}, {"2", "/A/BOOT", "", ""}};
    InferNet net;
    net.name = "/A/SW";
    board.nets.push_back(net);
    board.parts = {chip, cap};
    CHECK(discover_functional_regions(board).bootstrap.empty());

    // An unlabelled supply can still use the net name. Other GPIOs do not veto it.
    board.parts[0].pins.push_back({"3", "/A/BOOT", "", ""});
    CHECK(discover_functional_regions(board).bootstrap.size() == 1);
}

namespace {
KiCadFootprint part(std::string ref, double x, double y) {
    KiCadFootprint fp;
    fp.reference = ref;
    fp.position_um = {x * 1000, y * 1000};
    return fp;
}

void check_row(const PlacementMeasurement& row, const std::string& check, double measured,
               double permitted, const std::string& status = "fail") {
    CHECK(row.check == check);
    REQUIRE(row.measured);
    CHECK(*row.measured == Catch::Approx(measured));
    CHECK(row.permitted == permitted);
    CHECK(row.status == status);
    CHECK(row.reason.empty());
}

void check_skip(const PlacementMeasurement& row) {
    CHECK(row.status == "skipped");
    CHECK_FALSE(row.measured);
    CHECK_FALSE(row.reason.empty());
}
}  // namespace

TEST_CASE("Loop area uses the minimum simple polygon through the specified pads", "[placement_intent]") {
    KiCadPcb pcb;
    pcb.footprints = {part("U1", 0, 0), part("C1", 0, 0)};
    auto pad = [](const char* net, double x, double y) {
        KiCadPad p;
        p.net_name = net;
        p.position_um = {x * 1000, y * 1000};
        return p;
    };
    pcb.footprints[0].pads = {pad("VIN", 0, 0), pad("GND", 0, 4)};
    pcb.footprints.reserve(3);
    auto& pads = pcb.footprints[1].pads;
    pads = {pad("VIN", 8, 0), pad("VIN", 3, 0), pad("GND", 3, 4), pad("NC", 1, 1)};
    PlacementIntent intent;
    intent.hot_loops.push_back({"input", {{"U1", "VIN"}, {"C1", "VIN"},
                                          {"C1", "GND"}, {"U1", "GND"}}, 10});
    auto measure = [&] { return audit_placement_intent(pcb, intent).at(0); };
    check_row(measure(), "hot_loop_area", 12, 10);
    std::swap(pads[0], pads[1]);
    intent.hot_loops[0].max_area_mm2 = 12;
    check_row(measure(), "hot_loop_area", 12, 12, "pass");
    pcb.footprints.push_back(part("U1", 9, 9));
    check_skip(measure());  // A duplicate reference cannot identify a pad.
    pcb.footprints.pop_back();
    pads = {pad("VIN", 3, 4), pad("GND", 3, 0)};
    check_skip(measure());  // A crossing is not a zero-area loop.
    pads.clear();
    check_skip(measure());
    pads.assign(4096, pad("VIN", 3, 0));
    pads.push_back(pad("GND", 3, 4));
    check_row(measure(), "hot_loop_area", 12, 12, "pass");
    pads.push_back(pad("VIN", 2, 0));
    check_skip(measure());
    intent.hot_loops[0].contacts.resize(2);
    check_skip(measure());
}

TEST_CASE("Backtracking and sideways detours have separate limits", "[placement_intent]") {
    KiCadPcb pcb;
    pcb.footprints = {part("U1", 0, 0), part("L1", 12, 0), part("C1", 10, 0)};
    PlacementIntent intent;
    intent.chains.push_back({"output", {"U1", "L1", "C1"}, 1.5});
    auto rows = audit_placement_intent(pcb, intent);
    REQUIRE(rows.size() == 2);
    check_row(rows[0], "chain_order", 1, 0);
    check_row(rows[1], "chain_detour", 1.4, 1.5, "pass");
    pcb.footprints[1] = part("L1", 5, 12);
    rows = audit_placement_intent(pcb, intent);
    check_row(rows[0], "chain_order", 0, 0, "pass");
    check_row(rows[1], "chain_detour", 2.6, 1.5);
    ChainIntent missing_limit;
    missing_limit.references = intent.chains[0].references;
    intent.chains[0] = missing_limit;
    check_skip(audit_placement_intent(pcb, intent).at(1));
    pcb.footprints[2] = part("C1", 0, 0);
    for (const auto& row : audit_placement_intent(pcb, intent)) check_skip(row);
    pcb.footprints.pop_back();
    for (const auto& row : audit_placement_intent(pcb, intent)) check_skip(row);
}

TEST_CASE("Crystal and radio distances use opposite limits on the outer edge", "[placement_intent]") {
    auto pcb = read_kicad_pcb(R"((kicad_pcb (version 20240108) (generator "test")
        (gr_rect (start 0 0) (end 40 30) (layer "Edge.Cuts"))
        (gr_rect (start 21 14) (end 22 16) (layer "Edge.Cuts"))))");
    pcb.footprints = {part("Y1", 1, 8), part("RF1", 20, 15)};
    PlacementIntent intent;
    intent.crystal_min_edge_mm = {{"Y1", 3}};
    intent.radio_max_edge_mm = {{"RF1", 2}};
    auto rows = audit_placement_intent(pcb, intent);
    REQUIRE(rows.size() == 2);
    check_row(rows[0], "crystal_edge", 1, 3);
    CHECK(rows[0].comparison == ">=");
    check_row(rows[1], "radio_edge", 15, 2);
    CHECK(rows[1].comparison == "<=");
    pcb.footprints[0] = part("Y1", 3, 8);
    pcb.footprints[1] = part("RF1", 2, 15);
    rows = audit_placement_intent(pcb, intent);
    check_row(rows.at(0), "crystal_edge", 3, 3, "pass");
    check_row(rows.at(1), "radio_edge", 2, 2, "pass");
    pcb.footprints[1] = part("RF1", 21.5, 15);
    check_skip(audit_placement_intent(pcb, intent).at(1));
    pcb.root = {};
    for (const auto& row : audit_placement_intent(pcb, intent)) check_skip(row);
}

TEST_CASE("Hull depth uses the triangle and excludes the bounding box corners", "[placement_intent]") {
    KiCadPcb pcb;
    pcb.footprints = {part("A", 0, 0), part("B", 10, 0), part("C", 0, 10),
                      part("X", 2, 3), part("Z", 8, 8)};
    PlacementIntent intent;
    intent.blocks.push_back({"power", {"C", "A", "B"}, {"X", "Z"}});
    auto rows = audit_placement_intent(pcb, intent);
    REQUIRE(rows.size() == 2);
    check_row(rows[0], "foreign_block_intrusion", 2, 0);
    CHECK(rows[0].subject == "power/X");
    check_row(rows[1], "foreign_block_intrusion", 0, 0, "pass");
    pcb.footprints[2] = part("C", 5, 0);
    for (const auto& row : audit_placement_intent(pcb, intent)) check_skip(row);
}

TEST_CASE("Both report formats keep skipped checks separate from measured failures", "[placement_intent]") {
    KiCadPcb pcb;
    pcb.footprints = {part("A", 0, 0), part("B", 5, 12), part("C", 10, 0)};
    UnifiedAuditOptions options;
    auto& intent = options.board_audit.placement_intent;
    CHECK(format_board_audit_json(audit_board(pcb)).find("placement_intent") == std::string::npos);
    intent.chains.push_back({"<output>", {"A", "B", "C"}, 2});
    intent.hot_loops.push_back({"unknown", {}, 5});
    intent.chains.push_back({"invalid", {"A", "B", "C"}, -1});
    const auto result = run_unified_board_audit(pcb, nullptr, options);
    REQUIRE(result.board_audit.placement_intent.size() == 5);
    CHECK(result.read_only);
    CHECK_FALSE(result.pcb_modified);
    check_skip(result.board_audit.placement_intent[0]);
    check_skip(result.board_audit.placement_intent[4]);
    const auto json = format_placement_audit_json(result.board_audit.placement_intent);
    CHECK(json.find(R"("measured":null,"permitted":5,"status":"skipped")") != std::string::npos);
    CHECK(json.find(R"("permitted":2,"status":"fail")") != std::string::npos);
    CHECK(format_board_audit_json(result.board_audit).find(json) != std::string::npos);
    CHECK(format_unified_audit_json(result).find(json) != std::string::npos);
    const auto html = render_unified_audit_html(result);
    CHECK(html.find("&lt;output&gt;") != std::string::npos);
    CHECK(html.find("chain_detour") != std::string::npos);
    CHECK(html.find("skipped") != std::string::npos);
}
