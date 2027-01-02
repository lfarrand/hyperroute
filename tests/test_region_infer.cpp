// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#include <catch2/catch_approx.hpp>
#include <catch2/catch_test_macros.hpp>

#include <algorithm>
#include <cmath>
#include <filesystem>
#include <numeric>
#include <set>
#include <string>
#include <utility>
#include <vector>

#include "kr/kicad_pcb.hpp"
#include "kr/region_infer.hpp"
#include "kr/place_route_loop.hpp"
#include "motor_trial.hpp"

using namespace kr;

namespace {

InferPart make_part(std::string ref, std::string value, std::string footprint, int pads, double pitch_um = 0.0) {
    InferPart part;
    part.refdes = std::move(ref);
    part.value = std::move(value);
    part.footprint_lib_id = std::move(footprint);
    part.pad_count = pads;
    part.min_pad_pitch_um = pitch_um;
    return part;
}

InferNet make_net(std::string name, std::vector<std::size_t> parts, int pads, bool diff_pair = false) {
    InferNet net;
    net.name = std::move(name);
    net.part_indices = std::move(parts);
    net.pad_count = pads;
    net.is_diff_pair = diff_pair;
    return net;
}

InferBoard permute_board(const InferBoard& src) {
    InferBoard dst = src;
    const std::size_t np = src.parts.size();
    std::vector<std::size_t> new_pos(np);
    dst.parts.clear();
    dst.parts.reserve(np);
    // Reverse part order.
    for (std::size_t i = 0; i < np; ++i) {
        const std::size_t orig = np - 1 - i;
        dst.parts.push_back(src.parts[orig]);
        new_pos[orig] = i;
    }
    // Reverse net order and remap part_indices.
    dst.nets.clear();
    dst.nets.reserve(src.nets.size());
    for (std::size_t i = 0; i < src.nets.size(); ++i) {
        InferNet n = src.nets[src.nets.size() - 1 - i];
        for (std::size_t& pi : n.part_indices) {
            if (pi < np) pi = new_pos[pi];
        }
        std::reverse(n.part_indices.begin(), n.part_indices.end());
        dst.nets.push_back(std::move(n));
    }
    std::reverse(dst.floorplan.blocks.begin(), dst.floorplan.blocks.end());
    for (auto& blk : dst.floorplan.blocks) {
        std::reverse(blk.member_refs.begin(), blk.member_refs.end());
    }
    return dst;
}

InferBoard make_three_stage_synthetic_board() {
    InferBoard b;
    b.board_name = "synth_three_stage";

    auto add_part = [&](std::string ref, std::string val, std::string lib, int pads,
                        double pitch_um = 0.0) -> std::size_t {
        InferPart p;
        p.refdes = std::move(ref);
        p.value = std::move(val);
        p.footprint_lib_id = std::move(lib);
        p.pad_count = pads;
        p.min_pad_pitch_um = pitch_um;
        b.parts.push_back(std::move(p));
        return b.parts.size() - 1;
    };

    // Power stage (buck converter)
    const std::size_t u1 = add_part("U1", "TPS5430", "Package_SO:SOIC-8_EP", 9, 1270.0);
    const std::size_t l1 = add_part("L1", "10uH", "Inductor_SMD:L_6.3x6.3", 2);
    const std::size_t c_in = add_part("C_in", "22uF", "Capacitor_SMD:C_1206", 2);
    const std::size_t c_out = add_part("C_out", "47uF", "Capacitor_SMD:C_1206", 2);

    // Digital MCU stage
    const std::size_t u2 = add_part("U2", "STM32F405", "Package_QFP:LQFP-64", 64, 500.0);
    const std::size_t y1 = add_part("Y1", "8MHz", "Crystal:Crystal_SMD_3225", 4);
    const std::size_t c_dec = add_part("C_dec", "100nF", "Capacitor_SMD:C_0402", 2);
    const std::size_t u4 = add_part("U4", "W25Q128", "Package_SO:SOIC-8", 8);
    const std::size_t r_pu = add_part("R_pu", "10k", "Resistor_SMD:R_0402", 2);

    // Analog front-end stage
    const std::size_t u3 = add_part("U3", "OPA2376", "Package_SO:SOIC-8", 8);
    const std::size_t r_a1 = add_part("R_a1", "10k", "Resistor_SMD:R_0603", 2);
    const std::size_t c_a1 = add_part("C_a1", "0.1uF", "Capacitor_SMD:C_0603", 2);
    const std::size_t j_a1 = add_part("J_a1", "SMA_Jack", "Connector_Coaxial:SMA", 2);

    // Mechanical / other parts (Decision 36)
    add_part("H1", "MountingHole", "MountingHole:MountingHole_3.2mm", 1);
    add_part("FID1", "Fiducial", "Fiducial:Fiducial_1mm", 1);
    add_part("LOGO1", "OSHW_Logo", "Symbol:OSHW-Logo", 0);

    auto add_net = [&](std::string name, std::vector<std::size_t> pts, bool diff = false) {
        InferNet n;
        n.name = std::move(name);
        n.part_indices = std::move(pts);
        n.pad_count = static_cast<int>(n.part_indices.size());
        n.is_diff_pair = diff;
        b.nets.push_back(std::move(n));
    };

    // Global rails
    add_net("GND", {u1, c_in, c_out, u2, y1, c_dec, u4, u3, c_a1, j_a1});
    add_net("VIN", {u1, c_in});
    add_net("+3V3", {l1, c_out, u2, c_dec, u4, r_pu});
    add_net("AVDD", {u3});
    add_net("AGND", {u3, c_a1, j_a1});

    // Power switching node
    add_net("SW", {u1, l1});

    // Digital crystal & SPI bus
    add_net("XIN", {u2, y1});
    add_net("XOUT", {u2, y1});
    add_net("SPI_CLK", {u2, u4});
    add_net("SPI_MOSI", {u2, u4});
    add_net("SPI_MISO", {u2, u4});
    add_net("SPI_CS", {u2, u4, r_pu});

    // Analog chain
    add_net("AIN", {j_a1, r_a1, u3});
    add_net("VREF", {u3, c_a1});

    return b;
}

void verify_complete_partition(const RegionInferReport& r) {
    std::set<std::size_t> seen_indices;
    std::size_t total = 0;
    for (const DiscoveredRegion& reg : r.regions) {
        CHECK(!reg.name.empty());
        CHECK(!reg.member_refs.empty());
        CHECK(reg.member_refs.size() == reg.member_indices.size());
        total += reg.member_indices.size();
        for (std::size_t idx : reg.member_indices) {
            CHECK(idx < r.total_parts);
            seen_indices.insert(idx);
        }
    }
    CHECK(total == r.total_parts);
    CHECK(seen_indices.size() == r.total_parts);
}

}  // namespace

TEST_CASE("region_infer enum and parsing helpers", "[region_infer]") {
    CHECK(std::string(region_net_role_name(RegionNetRole::PowerRail)) == "power_rail");
    CHECK(std::string(region_net_role_name(RegionNetRole::GroundRail)) == "ground_rail");
    CHECK(std::string(region_net_role_name(RegionNetRole::SwitchingNode)) == "switching_node");
    CHECK(std::string(region_net_role_name(RegionNetRole::ClockOrHighSpeed)) == "clock_or_high_speed");
    CHECK(std::string(region_net_role_name(RegionNetRole::AnalogOrRf)) == "analog_or_rf");
    CHECK(std::string(region_net_role_name(RegionNetRole::ControlOrEnable)) == "control_or_enable");
    CHECK(std::string(region_net_role_name(RegionNetRole::DigitalSignal)) == "digital_signal");

    CHECK(region_net_role_is_global_rail(RegionNetRole::PowerRail));
    CHECK(region_net_role_is_global_rail(RegionNetRole::GroundRail));
    CHECK_FALSE(region_net_role_is_global_rail(RegionNetRole::SwitchingNode));
    CHECK_FALSE(region_net_role_is_global_rail(RegionNetRole::DigitalSignal));

    CHECK(std::string(region_kind_name(RegionKind::Power)) == "power");
    CHECK(std::string(region_kind_name(RegionKind::Digital)) == "digital");
    CHECK(std::string(region_kind_name(RegionKind::AnalogRf)) == "analog_rf");
    CHECK(std::string(region_kind_name(RegionKind::Mixed)) == "mixed");
    CHECK(std::string(region_kind_name(RegionKind::Other)) == "other");

    CHECK(parse_region_kind("power") == RegionKind::Power);
    CHECK(parse_region_kind("LDO_Stage") == RegionKind::Power);
    CHECK(parse_region_kind("digital") == RegionKind::Digital);
    CHECK(parse_region_kind("clock") == RegionKind::Digital);
    CHECK(parse_region_kind("analog") == RegionKind::AnalogRf);
    CHECK(parse_region_kind("RF_RX") == RegionKind::AnalogRf);
    CHECK(parse_region_kind("mixed") == RegionKind::Mixed);
    CHECK(parse_region_kind("other") == RegionKind::Other);
    CHECK_FALSE(parse_region_kind("").has_value());
    CHECK_FALSE(parse_region_kind("unrecognized_label").has_value());

    CHECK(std::string(region_source_name(RegionSource::Floorplan)) == "floorplan");
    CHECK(std::string(region_source_name(RegionSource::KiCadGroup)) == "kicad_group");
    CHECK(std::string(region_source_name(RegionSource::Sheet)) == "sheet");
    CHECK(std::string(region_source_name(RegionSource::NetlistCluster)) == "netlist_cluster");

    CHECK(std::string(region_force_mode_name(RegionForceMode::Auto)) == "auto");
    CHECK(std::string(region_force_mode_name(RegionForceMode::ForcePower)) == "power");
    CHECK(std::string(region_force_mode_name(RegionForceMode::ForceDigital)) == "digital");
    CHECK(std::string(region_force_mode_name(RegionForceMode::ForceAnalogRf)) == "analog_rf");
}

TEST_CASE("region_infer net role classification and power_planes rail alignment", "[region_infer]") {
    InferBoard b;
    // Parts for topological switching-node & pin-incidence tests
    auto p_ind = make_part("L1", "4.7uH", "Inductor_SMD:L_6.3x6.3", 2);
    auto p_fet = make_part("Q1", "AO3400", "Package_TO_SOT_SMD:SOT-23", 3);
    auto p_dio = make_part("D1", "SS34", "Diode_SMD:D_SMA", 2);
    auto p_rf_ind = make_part("L2", "12nH", "Inductor_SMD:L_0402", 2);
    auto p_res = make_part("R1", "50", "Resistor_SMD:R_0402", 2);
    auto p_reg = make_part("U1", "LM2596", "Package_TO_SOT_SMD:TO-263-5", 5);
    p_reg.pins.push_back({"2", "Net-(U1-Pad2)", "SW", "output"});
    p_ind.pins.push_back({"1", "Net-(U1-Pad2)", "", "passive"});
    b.parts = {p_ind, p_fet, p_dio, p_rf_ind, p_res, p_reg};

    auto classify_name = [&](const std::string& name, std::vector<std::size_t> pts = {0, 1},
                             bool is_dp = false, bool is_pwr = false, bool is_gnd = false,
                             bool is_lm = false, std::string nclass = {}, double width = 0.0,
                             int pads = 0) {
        InferNet n;
        n.name = name;
        n.part_indices = std::move(pts);
        n.is_diff_pair = is_dp;
        n.is_power_rail = is_pwr;
        n.is_ground_rail = is_gnd;
        n.is_length_matched = is_lm;
        n.net_class = std::move(nclass);
        n.track_width_um = width;
        n.pad_count = pads;
        b.nets.push_back(std::move(n));
        return classify_infer_net(b, b.nets.size() - 1);
    };

    // Out-of-range safety
    CHECK(classify_infer_net(b, 999).role == RegionNetRole::DigitalSignal);

    // Ground rails (aligned with src/power_planes.cpp)
    for (const char* name : {"GND", "GNDA", "AGND", "PGND", "0V", "VSS", "/Power/GND"}) {
        const auto c = classify_name(name);
        CHECK(c.role == RegionNetRole::GroundRail);
        CHECK(c.is_global_rail);
    }
    CHECK(classify_name("CUSTOM_RET", {0, 1}, false, false, true).role == RegionNetRole::GroundRail);

    // Power rails (aligned with src/power_planes.cpp)
    for (const char* name : {"3V3", "+3V3", "3.3V", "+5V", "12V", "V3P3", "VIN", "VBUS", "VCC",
                             "VDD", "+VCC", "VDDA", "VBAT", "/Power/+5V"}) {
        const auto c = classify_name(name);
        CHECK(c.role == RegionNetRole::PowerRail);
        CHECK(c.is_global_rail);
    }
    CHECK(classify_name("CUSTOM_RAIL", {0, 1}, false, true, false).role == RegionNetRole::PowerRail);
    CHECK(classify_name("MAIN_BUS", {0, 1}, false, false, false, false, "Power", 0.0, 6).role ==
          RegionNetRole::PowerRail);
    CHECK(classify_name("FAT_RAIL", {0, 1}, false, false, false, false, "", 400.0, 5).role ==
          RegionNetRole::PowerRail);

    // Control/Enable lines MUST NOT be misclassified as PowerRail!
    for (const char* name : {"3V3_EN", "VIN_PGOOD", "VCC_SENSE", "5V_FAULT", "VDD_PG", "EN",
                             "PGOOD", "RESET", "~{NRST}", "CS", "SCL", "SDA", "BOOT0"}) {
        const auto c = classify_name(name);
        CHECK(c.role == RegionNetRole::ControlOrEnable);
        CHECK_FALSE(c.is_global_rail);
    }

    // Switching nodes (named + topological inductor-to-FET/diode/regulator bridge)
    for (const char* name : {"SW", "BUCK_SW", "LX", "PH", "BOOT", "BST", "VSW", "PHASE1"}) {
        CHECK(classify_name(name).role == RegionNetRole::SwitchingNode);
    }
    CHECK(classify_name("Net-(L1-Pad1)", {0, 1, 2}).role == RegionNetRole::SwitchingNode);
    // Pin-incidence fallback (empty part_indices, resolved via InferPart::pins)
    CHECK(classify_name("Net-(U1-Pad2)", {}).role == RegionNetRole::SwitchingNode);
    // Tiny RF nH inductor + resistor must NOT trigger topological switching node
    CHECK(classify_name("Net-(L2-Pad1)", {3, 4}).role == RegionNetRole::DigitalSignal);

    // Clock / High-Speed
    for (const char* name : {"CLK", "SYS_CLK", "XIN", "XOUT", "XTAL", "OSC", "DQS0", "DDR_DQ0",
                             "DIFF_P", "USB_D+", "USB_D-", "HDMI_TX0_P", "ETH_TXD0", "PCIE_RX0",
                             "LVDS_DATA0"}) {
        CHECK(classify_name(name).role == RegionNetRole::ClockOrHighSpeed);
    }
    CHECK(classify_name("PAIR_A", {0, 1}, true).role == RegionNetRole::ClockOrHighSpeed);
    CHECK(classify_name("BUS_D0", {0, 1}, false, false, false, true).role ==
          RegionNetRole::ClockOrHighSpeed);

    // Analog / RF
    for (const char* name : {"ADC", "ADC_IN0", "DAC", "AIN", "AOUT", "VREF", "RF", "RF_IN",
                             "ANT", "SMA", "LNA", "PA_OUT", "MIX", "MIC", "AUDIO_L",
                             "/analog/sig_raw"}) {
        CHECK(classify_name(name).role == RegionNetRole::AnalogOrRf);
    }

    // Digital signals
    for (const char* name : {"GPIO0", "SPI_MOSI", "SPI_MISO", "DATA7"}) {
        CHECK(classify_name(name).role == RegionNetRole::DigitalSignal);
    }
}

TEST_CASE("region_infer three-stage synthetic board discovery, weights, keep_away, and permutation invariance",
          "[region_infer]") {
    const InferBoard board = make_three_stage_synthetic_board();
    const RegionInferReport rep = discover_functional_regions(board);

    verify_complete_partition(rep);
    CHECK(rep.schema_version == kRegionInferSchemaVersion);
    CHECK(rep.total_parts == board.parts.size());
    CHECK(rep.total_nets == board.nets.size());
    CHECK(rep.other_parts == 3);  // H1, FID1, LOGO1
    REQUIRE(rep.regions.size() == 4);  // Power, Digital, AnalogRf, Other

    const DiscoveredRegion* r_u1 = rep.find_region_of_part("U1");
    const DiscoveredRegion* r_l1 = rep.find_region_of_part("L1");
    const DiscoveredRegion* r_cin = rep.find_region_of_part("C_in");
    const DiscoveredRegion* r_cout = rep.find_region_of_part("C_out");
    REQUIRE(r_u1 != nullptr);
    CHECK(r_u1->kind == RegionKind::Power);
    CHECK(r_u1->source == RegionSource::NetlistCluster);
    CHECK(r_u1->evidence.has_switching_node);
    CHECK(r_l1 == r_u1);
    CHECK(r_cin == r_u1);
    CHECK(r_cout == r_u1);

    const DiscoveredRegion* r_u2 = rep.find_region_of_part("U2");
    const DiscoveredRegion* r_y1 = rep.find_region_of_part("Y1");
    const DiscoveredRegion* r_u4 = rep.find_region_of_part("U4");
    const DiscoveredRegion* r_cdec = rep.find_region_of_part("C_dec");
    const DiscoveredRegion* r_rpu = rep.find_region_of_part("R_pu");
    REQUIRE(r_u2 != nullptr);
    CHECK(r_u2->kind == RegionKind::Digital);
    CHECK(r_y1 == r_u2);
    CHECK(r_u4 == r_u2);
    CHECK(r_cdec == r_u2);
    CHECK(r_rpu == r_u2);

    const DiscoveredRegion* r_u3 = rep.find_region_of_part("U3");
    const DiscoveredRegion* r_ra1 = rep.find_region_of_part("R_a1");
    const DiscoveredRegion* r_ca1 = rep.find_region_of_part("C_a1");
    const DiscoveredRegion* r_ja1 = rep.find_region_of_part("J_a1");
    REQUIRE(r_u3 != nullptr);
    CHECK(r_u3->kind == RegionKind::AnalogRf);
    CHECK(r_ra1 == r_u3);
    CHECK(r_ca1 == r_u3);
    CHECK(r_ja1 == r_u3);

    const DiscoveredRegion* r_h1 = rep.find_region_of_part("H1");
    REQUIRE(r_h1 != nullptr);
    CHECK(r_h1->kind == RegionKind::Other);
    CHECK(r_h1->other_part_count == 3);
    CHECK(rep.find_region(r_h1->name) == r_h1);
    CHECK(rep.find_region("does_not_exist") == nullptr);
    CHECK(rep.find_region_of_part("ZZ99") == nullptr);
    CHECK(rep.find_net("NO_SUCH_NET") == nullptr);
    CHECK(rep.find_net_weight("NO_SUCH_NET") == nullptr);

    // Synthesized net weights
    const RegionNetWeight* w_sw = rep.find_net_weight("SW");
    const RegionNetWeight* w_clk = rep.find_net_weight("SPI_CLK");
    const RegionNetWeight* w_ain = rep.find_net_weight("AIN");
    const RegionNetWeight* w_mosi = rep.find_net_weight("SPI_MOSI");
    const RegionNetWeight* w_gnd = rep.find_net_weight("GND");
    REQUIRE(w_sw != nullptr);
    REQUIRE(w_clk != nullptr);
    REQUIRE(w_ain != nullptr);
    REQUIRE(w_mosi != nullptr);
    REQUIRE(w_gnd != nullptr);
    CHECK(w_sw->weight > 5.0);
    CHECK(w_sw->keep_short_and_tight);
    CHECK(w_clk->weight > 2.5);
    CHECK(w_ain->weight > 2.5);
    CHECK(w_mosi->weight == Catch::Approx(1.0));
    CHECK(w_gnd->weight < 0.5);

    // Decoupling attraction rule synthesized for C_dec -> U2
    bool found_cdec_rule = false;
    for (const RegionDecouplingRule& dr : rep.placement_rules.decoupling_rules) {
        if (dr.cap_ref == "C_dec") {
            found_cdec_rule = true;
            CHECK(dr.target_ic_ref == "U2");
            CHECK(dr.rail_name == "+3V3");
            CHECK(dr.attraction_weight >= 4.0);
            CHECK(dr.max_distance_mm <= 3.5);
        }
    }
    CHECK(found_cdec_rule);

    // Keep-away generated between Power <-> AnalogRf, Power <-> Digital(clock), and Digital <-> AnalogRf
    auto has_keep_away = [&](const std::string& a, const std::string& b) -> const RegionKeepAwayRule* {
        const std::string lo = std::min(a, b);
        const std::string hi = std::max(a, b);
        for (const RegionKeepAwayRule& kr_rule : rep.placement_rules.keep_away) {
            if (kr_rule.region_a == lo && kr_rule.region_b == hi) return &kr_rule;
        }
        return nullptr;
    };
    const RegionKeepAwayRule* pwr_ana = has_keep_away(r_u1->name, r_u3->name);
    REQUIRE(pwr_ana != nullptr);
    CHECK(pwr_ana->min_separation_mm >= 8.0);
    CHECK(has_keep_away(r_u1->name, r_u2->name) != nullptr);
    CHECK(has_keep_away(r_u2->name, r_u3->name) != nullptr);

    // Each number belongs to one pair. A disabled rule must not reach the placer.
    RegionInferOptions gaps;
    gaps.switching_to_analog_keep_away_mm = 7.25;
    gaps.switching_to_clock_keep_away_mm = 0;
    gaps.high_speed_digital_to_analog_keep_away_mm = 2.5;
    const auto changed = discover_functional_regions(board, gaps);
    REQUIRE(changed.placement_rules.keep_away.size() == 2);
    for (const auto& rule : changed.placement_rules.keep_away) {
        REQUIRE(rule.gap);
        if (*rule.gap == RegionGap::SwitchingAnalog) CHECK(rule.min_separation_mm == 7.25);
        else {
            CHECK(*rule.gap == RegionGap::DigitalAnalog);
            CHECK(rule.min_separation_mm == 2.5);
        }
    }
    REQUIRE(changed.placement_rules.disabled_keep_away.size() == 1);
    CHECK(changed.placement_rules.disabled_keep_away.front().gap == RegionGap::SwitchingClock);

    // A zero setting must also stop the rule from suppressing signal flow.
    auto connected = board;
    connected.floorplan.blocks = {{"input", "power", r_u1->member_refs},
                                  {"logic", "digital", r_u2->member_refs},
                                  {"sense", "analog", r_u3->member_refs}};
    InferNet signal;
    signal.name = "ENABLE";
    signal.part_indices = {0, 4};  // U1 and U2
    signal.pad_count = 2;
    connected.nets.push_back(signal);
    const auto enabled = discover_functional_regions(connected);
    CHECK(enabled.placement_rules.adjacency.empty());
    const auto disabled = discover_functional_regions(connected, gaps);
    REQUIRE(disabled.placement_rules.adjacency.size() == 1);
    CHECK(disabled.placement_rules.adjacency.front().region_a == "input");
    CHECK(disabled.placement_rules.adjacency.front().region_b == "logic");

    // Decision 36: Other region uses digital default cohesion/thermal weights
    for (const RegionCohesionRule& cr : rep.placement_rules.region_cohesion) {
        if (cr.region_name == r_h1->name) {
            CHECK(cr.cohesion_weight == Catch::Approx(1.5));
            CHECK(cr.thermal_weight == Catch::Approx(1.0));
            CHECK(cr.switching_loop_weight == Catch::Approx(0.0));
        } else if (cr.region_name == r_u1->name) {
            CHECK(cr.switching_loop_weight > 5.0);
            CHECK(cr.thermal_weight > 3.0);
        }
    }

    // Determinism & permutation invariance: reversing parts and nets gives byte-identical JSON
    const std::string json_orig = rep.to_json();
    const RegionInferReport rep_perm = discover_functional_regions(permute_board(board));
    CHECK(rep_perm.to_json() == json_orig);
}

TEST_CASE("region_infer Louvain modularity separates weakly-coupled blocks and synthesizes adjacency",
          "[region_infer]") {
    InferBoard b;
    b.board_name = "louvain_coupled";

    auto add = [&](std::string ref, std::string val, std::string lib, int pads) {
        b.parts.push_back(make_part(std::move(ref), std::move(val), std::move(lib), pads));
        return b.parts.size() - 1;
    };

    // Tight power stage (4 parts)
    const std::size_t u1 = add("U1", "TPS5430", "SOIC-8", 8);
    const std::size_t l1 = add("L1", "10uH", "Inductor_SMD:L_6.3", 2);
    const std::size_t q1 = add("Q1", "AO3400", "SOT-23", 3);
    const std::size_t d1 = add("D1", "SS34", "D_SMA", 2);

    // Tight digital block A (4 parts)
    const std::size_t u2 = add("U2", "STM32F405", "LQFP-64", 64);
    const std::size_t u3 = add("U3", "W25Q128", "SOIC-8", 8);
    const std::size_t r1 = add("R1", "33", "R_0402", 2);
    const std::size_t r2 = add("R2", "33", "R_0402", 2);

    // Tight digital block B (4 parts, e.g. Ethernet PHY)
    const std::size_t u4 = add("U4", "LAN8720", "QFN-24", 24);
    const std::size_t u5 = add("U5", "74LVC1G", "SOT-23-5", 5);
    const std::size_t r3 = add("R3", "49.9", "R_0402", 2);
    const std::size_t r4 = add("R4", "49.9", "R_0402", 2);

    auto net = [&](std::string name, std::vector<std::size_t> pts) {
        InferNet n;
        n.name = std::move(name);
        n.part_indices = std::move(pts);
        n.pad_count = static_cast<int>(n.part_indices.size());
        b.nets.push_back(std::move(n));
    };

    net("GND", {u1, q1, d1, u2, u3, u4, u5});
    net("+3V3", {l1, u2, u3, u4, u5});

    // Dense power internal nets
    net("SW", {u1, l1, q1, d1});
    net("BOOT", {u1, q1});
    net("LX", {l1, d1});

    // Dense digital A internal nets
    net("SPI_MOSI", {u2, r1});
    net("SPI_MOSI_R", {r1, u3});
    net("SPI_MISO", {u2, r2});
    net("SPI_MISO_R", {r2, u3});
    net("FLASH_D2", {u2, u3});
    net("FLASH_D3", {u2, u3});

    // Dense digital B internal nets
    net("PHY_TX0", {u4, r3});
    net("PHY_TX1", {u4, r4});
    net("PHY_RX0", {u4, u5});
    net("PHY_RX1", {r3, u5});
    net("PHY_CRS", {r4, u5});

    // Weak inter-block control / sense / data bridge nets
    net("BUCK_EN", {u2, u1});
    net("BUCK_SENSE", {u2, u1});
    net("MDIO_DATA", {u2, u4});

    const RegionInferReport rep = discover_functional_regions(b);
    verify_complete_partition(rep);

    const DiscoveredRegion* r_pwr = rep.find_region_of_part("U1");
    const DiscoveredRegion* r_diga = rep.find_region_of_part("U2");
    const DiscoveredRegion* r_digb = rep.find_region_of_part("U4");
    REQUIRE(r_pwr != nullptr);
    REQUIRE(r_diga != nullptr);
    REQUIRE(r_digb != nullptr);

    CHECK(r_pwr->name != r_diga->name);
    CHECK(r_diga->name != r_digb->name);
    CHECK(r_pwr->kind == RegionKind::Power);
    CHECK(r_diga->kind == RegionKind::Digital);
    CHECK(r_digb->kind == RegionKind::Digital);

    // Cross-region sense net gets elevated short/tight weight
    const RegionNetWeight* w_sense = rep.find_net_weight("BUCK_SENSE");
    REQUIRE(w_sense != nullptr);
    CHECK(w_sense->is_cross_region);
    CHECK(w_sense->keep_short_and_tight);
    CHECK(w_sense->weight >= 2.5);

    // Non-conflicting digital blocks A and B synthesize automatic signal-flow adjacency
    bool found_dig_adj = false;
    const std::string lo = std::min(r_diga->name, r_digb->name);
    const std::string hi = std::max(r_diga->name, r_digb->name);
    for (const RegionAdjacencyRule& ar : rep.placement_rules.adjacency) {
        if (ar.region_a == lo && ar.region_b == hi) {
            found_dig_adj = true;
            CHECK_FALSE(ar.from_floorplan);
            CHECK(ar.shared_signal_nets >= 1);
            CHECK(ar.weight > 0.5);
        }
    }
    CHECK(found_dig_adj);
}

TEST_CASE("region_infer 4-tier priority cascade: floorplan > kicad_group > sheet > netlist_cluster",
          "[region_infer]") {
    InferBoard b;
    b.board_name = "cascade_precedence";

    // P1 & P2 carry ALL three hints -> Floorplan must win!
    auto p1 = make_part("U1", "TPS5430", "SOIC-8", 8);
    p1.kicad_groups = {"GrpPower"};
    p1.sheet_name = "SheetPower";
    auto p2 = make_part("L1", "10uH", "Inductor_SMD", 2);
    p2.kicad_groups = {"GrpPower"};
    p2.sheet_name = "SheetPower";

    // P3 & P4 carry KiCad group AND sheet -> KiCadGroup must win!
    auto p3 = make_part("U2", "OPA2376", "SOIC-8", 8);
    p3.kicad_groups = {"GrpRF", "GrpZ"};
    p3.sheet_name = "SheetAnalog";
    auto p4 = make_part("R1", "10k", "R_0603", 2);
    p4.kicad_groups = {"GrpRF"};
    p4.sheet_name = "SheetAnalog";

    // P5, P6 (SheetA via sheet_name) and P7, P8 (SheetB via named sheet_path) -> Tier 3 Sheet!
    auto p5 = make_part("U3", "STM32F405", "LQFP-64", 64);
    p5.sheet_name = "SheetMCU";
    auto p6 = make_part("Y1", "8MHz", "Crystal", 4);
    p6.sheet_name = "SheetMCU";
    auto p7 = make_part("U4", "W25Q128", "SOIC-8", 8);
    p7.sheet_path = "/storage/flash";
    auto p8 = make_part("R2", "10k", "R_0402", 2);
    p8.sheet_path = "/storage/flash";

    // P9 & P10 have only UUID path (no named sheet) -> Tier 4 NetlistCluster!
    auto p9 = make_part("U5", "74HC595", "SOIC-16", 16);
    p9.sheet_path = "/00000000-0000-0000-0000-000058d82bd0";
    auto p10 = make_part("R3", "1k", "R_0402", 2);
    p10.sheet_path = "/00000000-0000-0000-0000-000058d82bd0";

    b.parts = {p1, p2, p3, p4, p5, p6, p7, p8, p9, p10};
    b.nets.push_back(make_net("SW", {0, 1}, 2));
    b.nets.push_back(make_net("AIN", {2, 3}, 2));
    b.nets.push_back(make_net("XIN", {4, 5}, 2));
    b.nets.push_back(make_net("FLASH_IO", {6, 7}, 2));
    b.nets.push_back(make_net("SHIFT_DATA", {8, 9}, 2));

    // Explicit floorplan hint with keep_away and adjacency
    b.floorplan.blocks.push_back({"FP_Buck", "power", {"U1", "L1"}});
    b.floorplan.keep_away.push_back({"FP_Buck", "GrpRF", 12.0, "explicit EMI keepout"});
    b.floorplan.adjacency.push_back({"SheetMCU", "storage/flash", 4.0, "fast SPI proximity"});

    const RegionInferReport rep = discover_functional_regions(b);
    verify_complete_partition(rep);

    const DiscoveredRegion* r_fp = rep.find_region("FP_Buck");
    const DiscoveredRegion* r_grp = rep.find_region("GrpRF");
    const DiscoveredRegion* r_sh1 = rep.find_region("SheetMCU");
    const DiscoveredRegion* r_sh2 = rep.find_region("storage/flash");
    const DiscoveredRegion* r_cl = rep.find_region_of_part("U5");

    REQUIRE(r_fp != nullptr);
    REQUIRE(r_grp != nullptr);
    REQUIRE(r_sh1 != nullptr);
    REQUIRE(r_sh2 != nullptr);
    REQUIRE(r_cl != nullptr);

    CHECK(r_fp->source == RegionSource::Floorplan);
    CHECK(r_fp->kind == RegionKind::Power);
    CHECK(r_grp->source == RegionSource::KiCadGroup);
    CHECK(r_grp->kind == RegionKind::AnalogRf);
    CHECK(r_sh1->source == RegionSource::Sheet);
    CHECK(r_sh2->source == RegionSource::Sheet);
    CHECK(r_cl->source == RegionSource::NetlistCluster);

    // Explicit floorplan keep_away & adjacency honored
    bool found_fp_ka = false;
    for (const RegionKeepAwayRule& ka : rep.placement_rules.keep_away) {
        if (ka.region_a == "FP_Buck" && ka.region_b == "GrpRF") {
            found_fp_ka = true;
            CHECK(ka.from_floorplan);
            CHECK(ka.min_separation_mm == Catch::Approx(12.0));
        }
    }
    CHECK(found_fp_ka);

    bool found_fp_adj = false;
    for (const RegionAdjacencyRule& adj : rep.placement_rules.adjacency) {
        if (adj.region_a == "SheetMCU" && adj.region_b == "storage/flash") {
            found_fp_adj = true;
            CHECK(adj.from_floorplan);
            CHECK(adj.weight == Catch::Approx(4.0));
        }
    }
    CHECK(found_fp_adj);
}

TEST_CASE("region_infer no-evidence defaults, ForceMode, smoothness (no cliff), high-voltage, and JSON escaping",
          "[region_infer]") {
    // 1. Empty board
    {
        InferBoard empty;
        empty.board_name = "empty\"\\\t\n\x01";
        const RegionInferReport rep = discover_functional_regions(empty);
        CHECK(rep.total_parts == 0);
        CHECK(rep.regions.empty());
        const std::string js = rep.to_json();
        CHECK(js.find("\\\"\\\\\\t\\n\\u0001") != std::string::npos);
    }

    // 2. Board with zero discriminating evidence -> digital defaults + explicit note
    InferBoard plain;
    plain.board_name = "no_evidence";
    plain.parts.push_back(make_part("Z1", "GenericA", "Custom:PkgA", 4));
    plain.parts.push_back(make_part("Z2", "GenericB", "Custom:PkgB", 4));
    plain.nets.push_back(make_net("N1", {0, 1}, 2));
    // Wait: N1 is an internal DigitalSignal; test a 1-part isolated active part with no nets for zero evidence.
    InferBoard zero_ev;
    zero_ev.board_name = "zero_ev";
    zero_ev.parts.push_back(make_part("Z1", "Unknown", "Custom:Pkg", 4));
    {
        const RegionInferReport rep = discover_functional_regions(zero_ev);
        REQUIRE(rep.regions.size() == 1);
        CHECK_FALSE(rep.regions[0].evidence.has_evidence);
        CHECK(rep.regions[0].kind == RegionKind::Digital);
    }

    // 3. ForceMode overrides
    {
        RegionInferOptions opt_p;
        opt_p.force_mode = RegionForceMode::ForcePower;
        const RegionInferReport rp = discover_functional_regions(plain, opt_p);
        REQUIRE(rp.regions.size() == 1);
        CHECK(rp.regions[0].kind == RegionKind::Power);

        RegionInferOptions opt_d;
        opt_d.force_mode = RegionForceMode::ForceDigital;
        const RegionInferReport rd = discover_functional_regions(plain, opt_d);
        CHECK(rd.regions[0].kind == RegionKind::Digital);

        RegionInferOptions opt_a;
        opt_a.force_mode = RegionForceMode::ForceAnalogRf;
        const RegionInferReport ra = discover_functional_regions(plain, opt_a);
        CHECK(ra.regions[0].kind == RegionKind::AnalogRf);
    }

    // 4. Smoothness ("no cliff") and high-voltage creepage + item 44 current/power evidence
    InferBoard base = plain;
    base.parts[0].power_diss_w = 0.5;
    base.parts[0].max_current_a = 1.0;
    base.nets[0].is_high_voltage = true;
    base.nets[0].current_a = 1.5;

    InferBoard nudged = base;
    nudged.parts[0].power_diss_w = 0.6;
    nudged.parts[0].max_current_a = 1.1;

    const RegionInferReport r_base = discover_functional_regions(base);
    const RegionInferReport r_nudged = discover_functional_regions(nudged);
    REQUIRE(r_base.placement_rules.region_cohesion.size() == 1);
    REQUIRE(r_nudged.placement_rules.region_cohesion.size() == 1);
    const auto& c0 = r_base.placement_rules.region_cohesion[0];
    const auto& c1 = r_nudged.placement_rules.region_cohesion[0];
    CHECK(c0.creepage_margin_mm > 0.0);
    CHECK(c1.thermal_weight > c0.thermal_weight);
    CHECK((c1.thermal_weight - c0.thermal_weight) < 0.25);  // smooth small delta, no cliff
}

TEST_CASE("region_infer KiCadPcb adapter extracts groups, sheets, DNP, diff pairs, and design rules",
          "[region_infer]") {
    const std::string pcb_text = R"KICAD(
(kicad_pcb (version 20240108) (generator pcbnew)
  (layers
    (0 "F.Cu" signal)
    (31 "B.Cu" signal)
  )
  (net 0 "")
  (net 1 "GND")
  (net 2 "+5V")
  (net 3 "USB_D+")
  (net 4 "USB_D-")
  (net 5 "AIN_1")
  (net 6 "HV_BUS")
  (footprint "Package_SO:SOIC-8"
    (layer "F.Cu")
    (uuid "fp-u1")
    (at 10 10)
    (property "Reference" "U1")
    (property "Value" "OPA2376")
    (path "/sheet-ana/sym-u1")
    (sheetname "Analog_Stage")
    (pad "1" smd rect (at -1 0) (size 0.5 0.5) (layers "F.Cu") (net 5 "AIN_1"))
    (pad "2" smd rect (at 1 0) (size 0.5 0.5) (layers "F.Cu") (net 1 "GND"))
  )
  (footprint "Resistor_SMD:R_0603"
    (layer "F.Cu")
    (uuid "fp-r1")
    (at 15 10)
    (property "Reference" "R1")
    (property "Value" "10k")
    (property "Sheetname" "Analog_Stage")
    (pad "1" smd rect (at -0.8 0) (size 0.5 0.5) (layers "F.Cu") (net 5 "AIN_1"))
    (pad "2" smd rect (at 0.8 0) (size 0.5 0.5) (layers "F.Cu") (net 1 "GND"))
  )
  (footprint "Package_QFN:QFN-16"
    (layer "F.Cu")
    (uuid "fp-u2")
    (at 30 10)
    (property "Reference" "U2")
    (property "Value" "FT232H")
    (path "/sheet-usb/sym-u2")
    (sheetname "USB_Stage")
    (pad "1" smd rect (at 0 0) (size 0.3 0.3) (layers "F.Cu") (net 3 "USB_D+"))
    (pad "2" smd rect (at 0.5 0) (size 0.3 0.3) (layers "F.Cu") (net 4 "USB_D-"))
    (pad "3" smd rect (at 1.0 0) (size 0.3 0.3) (layers "F.Cu") (net 2 "+5V"))
    (pad "4" smd rect (at 1.5 0) (size 0.3 0.3) (layers "F.Cu") (net 6 "HV_BUS"))
  )
  (footprint "Capacitor_SMD:C_0603"
    (layer "F.Cu")
    (uuid "fp-c1")
    (at 35 10)
    (attr smd dnp)
    (property "Reference" "C_DNP")
    (property "Value" "4u7")
    (property "DNP" "yes")
  )
  (group "RF_Front"
    (uuid "grp-1")
    (members "fp-u1" "fp-r1")
  )
)
)KICAD";

    const KiCadPcb pcb = read_kicad_pcb(pcb_text);
    KiCadDesignRules drules;
    drules.board_rules.min_track_width_um = 150.0;
    drules.board_rules.min_clearance_um = 150.0;
    KiCadNetClass hv_cls;
    hv_cls.name = "HighVoltage";
    hv_cls.track_width_um = 500.0;
    hv_cls.clearance_um = 1000.0;
    drules.net_classes.push_back(hv_cls);
    drules.netclass_assignments.push_back({"HV_BUS", {"HighVoltage"}});

    const InferBoard ib = build_infer_board_from_kicad_pcb(pcb, &drules, "synth_kicad");
    REQUIRE(ib.parts.size() == 4);
    CHECK(ib.default_track_width_um == Catch::Approx(150.0));

    const RegionInferReport rep = discover_functional_regions(ib);
    verify_complete_partition(rep);

    const DiscoveredRegion* r_grp = rep.find_region("RF_Front");
    REQUIRE(r_grp != nullptr);
    CHECK(r_grp->source == RegionSource::KiCadGroup);
    CHECK(r_grp->kind == RegionKind::AnalogRf);
    CHECK(r_grp->member_refs == std::vector<std::string>{"R1", "U1"});

    const DiscoveredRegion* r_dnp = rep.find_region_of_part("C_DNP");
    REQUIRE(r_dnp != nullptr);
    CHECK(r_dnp->kind == RegionKind::Other);

    const InferNetClassification* n_dp = rep.find_net("USB_D+");
    REQUIRE(n_dp != nullptr);
    CHECK(n_dp->role == RegionNetRole::ClockOrHighSpeed);
}

TEST_CASE("floorplan SVG preserves mixed assignments, weights and placement", "[region_infer][floorplan_svg]") {
    const auto pcb = read_kicad_pcb_file(
        (std::filesystem::path(KR_SOURCE_DIR) / "bench/region_labels/mixed.kicad_pcb").string());
    auto board = build_infer_board_from_kicad_pcb(pcb);
    board.floorplan.blocks = {{"motor", "power", {"U1"}}, {"z_conflict", "digital", {"U1"}}};
    auto regions = discover_functional_regions(board);
    REQUIRE(regions.find_region("motor"));
    REQUIRE(regions.find_region("logic"));
    CHECK(regions.find_region("motor")->member_refs == std::vector<std::string>{"U1"});
    CHECK(regions.find_region("motor")->kind == RegionKind::Power);
    CHECK(regions.find_region("logic")->member_refs == std::vector<std::string>{"U2"});
    CHECK_FALSE(regions.find_region("z_conflict"));
    auto placement = extract_placement_board(pcb);
    auto place = [&] {
        auto input = build_placer_board_from_placement(placement, pcb, nullptr, &regions);
        PlacerOptions options;
        options.mode = PlacerMode::All;
        return place_board(input, {}, options);
    };
    const auto before = place();
    REQUIRE(before.ok);
    const auto original = regions.to_json();
    const auto drawing = format_floorplan_svg(placement, board, regions, {});
    CHECK(drawing == format_floorplan_svg(placement, board, regions, {}));
    CHECK(drawing.find("class=\"back dnp\"") != std::string::npos);
    CHECK(drawing.find("fill=\"url(#back)\"") != std::string::npos);
    CHECK(drawing.find("cx=\"4000\" cy=\"4000\" r=\"1000\"") != std::string::npos);
    CHECK(drawing.find("class=\"envelope\"") != std::string::npos);
    CHECK(drawing.find(". motor</text>") != std::string::npos);
    CHECK(drawing.find(". logic</text>") != std::string::npos);
    CHECK(regions.to_json() == original);
    const auto after = place();
    REQUIRE(after.ok);
    CHECK(before.report.to_json() == after.report.to_json());
    REQUIRE(before.board.parts.size() == after.board.parts.size());
    for (std::size_t i = 0; i < before.board.parts.size(); ++i) {
        const auto& a = before.board.parts[i];
        const auto& b = after.board.parts[i];
        CHECK(a.ref == b.ref);
        CHECK(a.pos_um.x == b.pos_um.x);
        CHECK(a.pos_um.y == b.pos_um.y);
        CHECK(a.angle_deg == b.angle_deg);
        CHECK(a.side == b.side);
    }
}

TEST_CASE("floorplan signals use electrical copper pads only", "[region_infer][floorplan_signals]") {
    const std::string clean = R"pcb((kicad_pcb (version 20260101) (generator "pcbnew")
      (layers (0 "F.Cu" signal) (31 "B.Cu" signal) (44 "Edge.Cuts" user))
      (gr_rect (start 0 0) (end 40 20) (stroke (width 0.1) (type default)) (layer "Edge.Cuts"))
      (footprint "Test:IC" (layer "F.Cu") (at 10 10 0)
        (property "Reference" "U1" (at 0 0) (layer "F.SilkS"))
        (pad "1" smd rect (at 2 -1) (size 0.4 0.4) (layers "F.Cu") (net "D0"))
        (pad "2" smd rect (at 2 1) (size 0.4 0.4) (layers "F.Cu") (net "D1"))
        (pad "3" smd rect (at -2 0) (size 0.4 0.4) (layers "F.Cu") (net "GND")))
      (footprint "Test:IC" (layer "F.Cu") (at 28 10 0)
        (property "Reference" "J1" (at 0 0) (layer "F.SilkS"))
        (pad "1" smd rect (at -2 1) (size 0.4 0.4) (layers "F.Cu") (net "D0"))
        (pad "2" smd rect (at -2 -1) (size 0.4 0.4) (net "D1"))
        (pad "3" smd rect (at 2 0) (size 0.4 0.4) (layers "F.Cu") (net "GND"))
        (pad "4" smd rect (at 0 0) (size 0.4 0.4) (layers "F.Cu") (net "PASTE_ONLY")))))pcb";
    std::string with_apertures = clean;
    const auto pos = with_apertures.find("(net \"GND\")))");
    REQUIRE(pos != std::string::npos);
    with_apertures.insert(pos + std::string("(net \"GND\"))").size(), R"pcb(
        (pad "" smd rect (at 6 0) (size 1 1) (layers "F.Paste"))
        (pad "" smd rect (at 6 1) (size 1 1) (layers "F.Mask"))
        (pad "" np_thru_hole circle (at 6 -1) (size 1 1) (drill 1) (layers "*.Cu" "*.Mask"))
        (pad "1" smd rect (at -2 1) (size 0.4 0.4) (layers "F.Paste") (net "D0") (pintype "power_in"))
        (pad "4" smd rect (at 0 2) (size 0.4 0.4) (layers "F.Paste") (net "PASTE_ONLY")))pcb");

    const auto pcb_clean = read_kicad_pcb(clean);
    const auto placement_clean = extract_placement_board(pcb_clean);
    const auto board_clean = build_infer_board_from_kicad_pcb(pcb_clean);
    const auto regions_clean = discover_functional_regions(board_clean);

    const auto pcb = read_kicad_pcb(with_apertures);
    const auto placement = extract_placement_board(pcb);
    const auto board = build_infer_board_from_kicad_pcb(pcb);
    const auto regions = discover_functional_regions(board);

    for (bool use_regions : {true, false}) {
        const auto expected = floorplan_signals(placement_clean, board_clean, use_regions ? &regions_clean : nullptr);
        const auto sig = floorplan_signals(placement, board, use_regions ? &regions : nullptr);
        CHECK(sig.to_json() == expected.to_json());
        REQUIRE(sig.buses.size() == 1);
        const auto& bus = sig.buses.front();
        CHECK(bus.nets == std::vector<std::string>{"D0", "D1"});
        CHECK(bus.crossings == 1);
        CHECK(bus.ends[0].part == "U1");
        CHECK(bus.ends[0].pins == std::vector<std::string>{"1", "2"});
        CHECK(bus.ends[0].package_side == "right");
        REQUIRE(bus.ends[0].angle_deg.has_value());
        CHECK(*bus.ends[0].angle_deg == Catch::Approx(0.0).margin(1e-6));
        CHECK(bus.ends[1].part == "J1");
        CHECK(bus.ends[1].pins == std::vector<std::string>{"1", "2"});
        CHECK(bus.ends[1].package_side == "left");
        REQUIRE(bus.ends[1].angle_deg.has_value());
        CHECK(*bus.ends[1].angle_deg == Catch::Approx(0.0).margin(1e-6));
    }
}

TEST_CASE("region_infer real-board KRT corpus sanity, determinism, and permutation invariance",
          "[region_infer]") {
    const std::filesystem::path krt_dir = std::filesystem::path(KR_SOURCE_DIR) / "bench" / "corpus" / "krt";
    REQUIRE(std::filesystem::exists(krt_dir));

    struct BoardExpect {
        const char* filename;
        bool expect_sheet_regions;
        bool check_permutation;
    };
    const std::vector<BoardExpect> boards = {
        {"fb_t2q_human.kicad_pcb", false, true},
        {"esp_prog.kicad_pcb", false, true},
        {"splitflap_driver.kicad_pcb", false, true},
        {"glasgow_revC.kicad_pcb", true, false},
        {"ulx3s.kicad_pcb", false, false},
    };

    for (const BoardExpect& spec : boards) {
        const std::filesystem::path p = krt_dir / spec.filename;
        INFO("KRT board: " << p.string());
        REQUIRE(std::filesystem::exists(p));

        const KiCadPcb pcb = read_kicad_pcb_file(p.string());
        const InferBoard ib = build_infer_board_from_kicad_pcb(pcb, nullptr, spec.filename);
        REQUIRE(ib.parts.size() > 0);
        REQUIRE(ib.nets.size() > 0);

        const RegionInferReport r1 = discover_functional_regions(ib);
        const RegionInferReport r2 = discover_functional_regions(ib);
        verify_complete_partition(r1);
        CHECK(r1.regions.size() >= 1);

        const std::string j1 = r1.to_json();
        const std::string j2 = r2.to_json();
        CHECK(j1 == j2);
        CHECK(j1.find("\"schema_version\": 1") != std::string::npos);

        // Verify sheet-source expectation matches real KRT hierarchy metadata.
        bool has_sheet_region = false;
        int digital_or_power = 0;
        for (const DiscoveredRegion& reg : r1.regions) {
            if (reg.source == RegionSource::Sheet) has_sheet_region = true;
            if (reg.kind == RegionKind::Digital || reg.kind == RegionKind::Power ||
                reg.kind == RegionKind::Mixed) {
                ++digital_or_power;
            }
        }
        CHECK(has_sheet_region == spec.expect_sheet_regions);
        CHECK(digital_or_power >= 1);

        // Verify permutation invariance on selected KRT boards.
        if (spec.check_permutation) {
            const RegionInferReport rp = discover_functional_regions(permute_board(ib));
            CHECK(rp.to_json() == j1);
        }
    }
}

TEST_CASE("region_infer item 301 cause 1: non-power dissipation, ThermalVias, connectors, and ESD arrays",
          "[region_infer]") {
    // 1. Digital CPU with thermal dissipation and global rail current stays digital,
    //    while thermal_weight still increases with total_power_w.
    {
        InferBoard b;
        b.board_name = "digital_dissipation";
        auto cpu = make_part("U1", "MCF5213", "Package_QFP:LQFP-100_ThermalPad", 100, 500.0);
        cpu.power_diss_w = 2.5;
        cpu.max_current_a = 1.2;
        auto r1 = make_part("R1", "10k", "Resistor_SMD:R_0603", 2);
        r1.power_diss_w = 0.25;
        auto r2 = make_part("R2", "10k", "Resistor_SMD:R_0603", 2);
        r2.power_diss_w = 0.25;
        b.parts = {cpu, r1, r2};

        auto vcc = make_net("+3.3V", {0, 1, 2}, 3);
        vcc.current_a = 3.0;
        auto gnd = make_net("GND", {0, 1, 2}, 3);
        auto clk = make_net("SYS_CLK", {0, 1}, 2);
        auto sig = make_net("DATA0", {0, 2}, 2);
        b.nets = {vcc, gnd, clk, sig};

        const RegionInferReport rep = discover_functional_regions(b);
        verify_complete_partition(rep);
        const DiscoveredRegion* reg = rep.find_region_of_part("U1");
        REQUIRE(reg != nullptr);
        CHECK(reg->kind == RegionKind::Digital);
        CHECK(reg->evidence.power_score == Catch::Approx(0.0));
        CHECK(reg->evidence.total_power_w == Catch::Approx(3.0));
        CHECK(reg->evidence.max_current_a == Catch::Approx(3.0));
        CHECK(discover_functional_regions(permute_board(b)).to_json() == rep.to_json());
    }

    // 2. QFN MCU with ThermalVias in footprint and 8-pin SPI memory stay digital;
    //    real thermistor value still classifies as analog_rf.
    {
        InferBoard b;
        b.board_name = "thermal_vias_vs_thermistor";
        auto mcu = make_part("U6", "RP2354A", "Package_DFN_QFN:QFN-60_ThermalVias", 60, 400.0);
        mcu.pins = {{"1", "+3V3", "IOVDD", "power_in"},
                    {"2", "GND", "GND", "power_in"},
                    {"3", "SPI_SCLK", "GPIO2", "bidirectional"}};
        auto psram = make_part("U1", "MEM8", "Package_SO:SOIC-8", 8, 1270.0);
        psram.pins = {{"1", "+3V3", "VDD", "power_in"},
                      {"2", "GND", "VSS", "power_in"},
                      {"6", "SPI_SCLK", "SCLK_6", "input"},
                      {"5", "SPI_IO0", "SI/SIO0_5", "bidirectional"}};
        auto therm = make_part("TH1", "THERM_10K", "Resistor_SMD:R_0603", 2);
        auto r_div = make_part("R10", "10k", "Resistor_SMD:R_0603", 2);
        b.parts = {mcu, psram, therm, r_div};

        b.nets = {
            make_net("+3V3", {0, 1, 3}, 3),
            make_net("GND", {0, 1, 2}, 3),
            make_net("SPI_SCLK", {0, 1}, 2),
            make_net("SPI_IO0", {0, 1}, 2),
            make_net("TEMP_NODE", {2, 3}, 2),
        };

        const RegionInferReport rep = discover_functional_regions(b);
        verify_complete_partition(rep);
        const DiscoveredRegion* r_mcu = rep.find_region_of_part("U6");
        const DiscoveredRegion* r_mem = rep.find_region_of_part("U1");
        const DiscoveredRegion* r_th = rep.find_region_of_part("TH1");
        REQUIRE(r_mcu != nullptr);
        REQUIRE(r_mem != nullptr);
        REQUIRE(r_th != nullptr);
        CHECK(r_mcu->kind == RegionKind::Digital);
        CHECK(r_mem == r_mcu);
        CHECK(r_mcu->evidence.analog_rf_score == Catch::Approx(0.0));
        CHECK(r_mcu->evidence.digital_part_count >= 2);
        CHECK(r_th->kind == RegionKind::AnalogRf);
    }

    // 3. USB connector and ESD array on a power sheet do not flip the power stage to mixed.
    {
        InferBoard b;
        b.board_name = "usb_power_sheet";
        auto j1 = make_part("J1", "USB_C_Receptacle", "Connector_USB:USB_C", 16, 500.0);
        j1.sheet_name = "PowerUSB";
        auto u3 = make_part("U3", "USBLC6-2P6", "Package_TO_SOT_SMD:SOT-666", 6, 500.0);
        u3.sheet_name = "PowerUSB";
        auto u5 = make_part("U5", "LM73100RPWR", "Package_DFN_QFN:VQFN-10", 10, 475.0);
        u5.sheet_name = "PowerUSB";
        u5.power_diss_w = 0.4;
        u5.max_current_a = 2.0;
        auto u7 = make_part("U7", "TPS62162", "Package_SON:WSON-8", 8, 500.0);
        u7.sheet_name = "PowerUSB";
        auto l2 = make_part("L2", "2.2uH", "Inductor_SMD:L_2010", 2);
        l2.sheet_name = "PowerUSB";
        auto u_dig = make_part("U9", "STM32F405", "Package_QFP:LQFP-64", 64, 500.0);
        u_dig.sheet_name = "Logic";
        auto r_dig = make_part("R9", "10k", "Resistor_SMD:R_0402", 2);
        r_dig.sheet_name = "Logic";
        b.parts = {j1, u3, u5, u7, l2, u_dig, r_dig};

        auto sw = make_net("SW_BUCK", {3, 4}, 2);
        sw.current_a = 2.0;
        b.nets = {
            make_net("VBUS", {0, 2}, 2),
            make_net("+5V", {2, 3}, 2),
            make_net("+3V3", {4, 5, 6}, 3),
            make_net("GND", {0, 1, 2, 3, 5}, 5),
            sw,
            make_net("USB_D+", {0, 1, 5}, 3, true),
            make_net("USB_D-", {0, 1, 5}, 3, true),
            make_net("LOGIC_SIG", {5, 6}, 2),
        };

        const RegionInferReport rep = discover_functional_regions(b);
        verify_complete_partition(rep);
        const DiscoveredRegion* reg_pwr = rep.find_region("PowerUSB");
        const DiscoveredRegion* reg_dig = rep.find_region("Logic");
        REQUIRE(reg_pwr != nullptr);
        REQUIRE(reg_dig != nullptr);
        CHECK(reg_pwr->kind == RegionKind::Power);
        CHECK(reg_pwr->evidence.digital_part_count == 0);
        CHECK(reg_pwr->evidence.fine_pitch_part_count == 0);
        CHECK(reg_dig->kind == RegionKind::Digital);
    }
}

TEST_CASE("region_infer item 301 cause 2: regulators, topological power ICs, delay lines, and analog cues",
          "[region_infer]") {
    // 1. Linear regulators by value (78L05, AP7365, TP4054) and unknown part by rail topology.
    {
        InferBoard b;
        b.board_name = "regulators_and_topology";
        auto u1 = make_part("U1", "78L05", "Package_TO_SOT_THT:TO-92", 3);
        auto u2 = make_part("U2", "AP7365-33", "SOT-23-5", 5);
        auto u3 = make_part("U3", "TP4054", "SOT-23-5", 5);
        // Unknown part number with rail-only topology (two power rails + ground, zero signal nets).
        auto u4 = make_part("U4", "UNKNOWN_REG_A", "SOT-23-5", 5);
        // Unknown part number with two power rails + ground + power-control pins (EN, PROG).
        auto u5 = make_part("U5", "UNKNOWN_CHG_B", "SOT-23-5", 5);
        u5.pins = {{"1", "+5V", "IN", "power_in"},
                   {"2", "GND", "GND", "power_in"},
                   {"3", "+BATT", "BAT", "power_out"},
                   {"4", "CHG_PROG", "PROG", "passive"},
                   {"5", "CHG_EN", "EN", "input"}};
        auto r_prog = make_part("R5", "2k", "R_0603", 2);
        // Level shifter with two power rails + ground + data signal pin must stay digital, not power.
        auto u6 = make_part("U6", "CUSTOM_XCVR", "SOT-23-6", 6);
        u6.pins = {{"1", "+3V3", "VCCA", "power_in"},
                   {"2", "GND", "GND", "power_in"},
                   {"3", "BUS_A", "A", "bidirectional"},
                   {"4", "BUS_B", "B", "bidirectional"},
                   {"5", "+5V", "VCCB", "power_in"}};
        auto r_bus = make_part("R6", "10k", "R_0603", 2);
        b.parts = {u1, u2, u3, u4, u5, r_prog, u6, r_bus};

        b.nets = {
            make_net("+12V", {0}, 1),
            make_net("+5V", {0, 1, 2, 3, 4, 6}, 6),
            make_net("+3V3", {1, 3, 6}, 3),
            make_net("+BATT", {2, 4}, 2),
            make_net("GND", {0, 1, 2, 3, 4, 5, 6}, 7),
            make_net("CHG_PROG", {4, 5}, 2),
            make_net("CHG_EN", {4}, 1),
            make_net("BUS_A", {6, 7}, 2),
            make_net("BUS_B", {6}, 1),
        };

        const RegionInferReport rep = discover_functional_regions(b);
        verify_complete_partition(rep);
        for (const char* ref : {"U1", "U2", "U3", "U4", "U5"}) {
            const DiscoveredRegion* reg = rep.find_region_of_part(ref);
            REQUIRE(reg != nullptr);
            CHECK(reg->evidence.has_evidence);
            CHECK(reg->kind == RegionKind::Power);
        }
        const DiscoveredRegion* r_xcvr = rep.find_region_of_part("U6");
        REQUIRE(r_xcvr != nullptr);
        CHECK(r_xcvr->kind == RegionKind::Digital);
    }

    // 2. Vacuum tube amplifier, analog video modulator with delay line (470ns) and signal filter
    //    inductor (no power/switch nets), vs digital IC with NS package suffix (SN74HC00NS).
    {
        InferBoard b;
        b.board_name = "analog_cues_and_delay_line";
        auto tube = make_part("U1", "ECC83", "Footprints:Valve_ECC-83-1", 9);
        auto r_grid = make_part("R1", "1.5k", "R_Axial", 2);
        auto mod = make_part("U20", "TDA8501", "Package_SO:SOIC-24W", 24);
        auto l_sig = make_part("L1", "2.2uH", "Resistor_SMD:R_1812", 2);
        auto l_dl = make_part("L6", "470ns", "footprints:LRTDK", 3);
        auto dig_ns = make_part("U30", "SN74HC00NS", "Package_SO:SOIC-14", 14);
        auto r_dig = make_part("R30", "10k", "R_0603", 2);
        b.parts = {tube, r_grid, mod, l_sig, l_dl, dig_ns, r_dig};

        b.nets = {
            make_net("GND", {0, 1, 2, 4, 5}, 5),
            make_net("+5V", {2, 5}, 2),
            make_net("TUBE_GRID", {0, 1}, 2),
            make_net("NOTCH_SIG", {2, 3}, 2),
            make_net("NOTCH_RET", {3, 2}, 2),
            make_net("LUMA_IN", {2, 4}, 2),
            make_net("GATE_OUT", {5, 6}, 2),
        };

        const RegionInferReport rep = discover_functional_regions(b);
        verify_complete_partition(rep);
        const DiscoveredRegion* reg_tube = rep.find_region_of_part("U1");
        const DiscoveredRegion* reg_mod = rep.find_region_of_part("U20");
        const DiscoveredRegion* reg_dig = rep.find_region_of_part("U30");
        REQUIRE(reg_tube != nullptr);
        REQUIRE(reg_mod != nullptr);
        REQUIRE(reg_dig != nullptr);
        CHECK(reg_tube->kind == RegionKind::AnalogRf);
        CHECK(rep.find_region_of_part("R1") == reg_tube);
        CHECK(reg_mod->kind == RegionKind::AnalogRf);
        CHECK(rep.find_region_of_part("L1") == reg_mod);
        CHECK(rep.find_region_of_part("L6") == reg_mod);
        CHECK(reg_mod->evidence.power_score == Catch::Approx(0.0));
        // SN74HC00NS ends in "NS" but is a U* logic gate, never a delay line.
        CHECK(reg_dig->kind == RegionKind::Digital);
        CHECK(discover_functional_regions(permute_board(b)).to_json() == rep.to_json());
    }
}

TEST_CASE("Motor trial separates shared loads from shift controls without a domain hint",
          "[region_infer][motor_trial][item96]") {
    const auto file = std::filesystem::path(KR_SOURCE_DIR) / "bench/corpus/krt/splitflap_driver.kicad_pcb";
    const auto rules = load_kicad_design_rules(file.string());
    auto board = build_infer_board_from_kicad_pcb(read_kicad_pcb_file(file.string()), &rules);
    const auto paths = motor_trial::trace(board);
    REQUIRE(paths.size() == 24);

    SECTION("trace every phase through the actual driver pin") {
        const auto report = motor_trial::with_controls(board, paths);
        verify_complete_partition(report);
        const auto reversed = permute_board(board);
        CHECK(motor_trial::with_controls(reversed, motor_trial::trace(reversed)).to_json() == report.to_json());

        // Frozen calibration anchors from item 175. Each row gives the plug and drivers in pin order.
        const std::vector<std::vector<std::string>> channels = {
            {"J3", "U2", "U2", "U2", "U2"}, {"J5", "U2", "U2", "U6", "U6"},
            {"J6", "U6", "U6", "U6", "U6"}, {"J7", "U8", "U8", "U8", "U8"},
            {"J12", "U8", "U8", "U10", "U10"}, {"J13", "U10", "U10", "U10", "U10"},
        };
        for (std::size_t i = 0; i < channels.size(); ++i) {
            for (int phase = 1; phase <= 4; ++phase) {
                const auto& row = channels[i];
                const auto it = std::find_if(paths.begin(), paths.end(), [&](const auto& path) {
                    return path.connector == row[0] && path.phase == phase;
                });
                REQUIRE(it != paths.end());
                CHECK(it->driver == row[phase]);
                const auto suffix = std::string(1, "ABCDEF"[i]) + "_PHASE_" + "ABCD"[phase - 1];
                CHECK(it->control == "/MOTOR_" + suffix);
                CHECK(it->output == "/OUT_" + suffix);
                REQUIRE(report.find_net(it->control));
                REQUIRE(report.find_net(it->output));
                CHECK(report.find_net(it->control)->role == RegionNetRole::ControlOrEnable);
                CHECK(report.find_net(it->output)->role == RegionNetRole::SwitchingNode);
            }
        }

        auto check_group = [](const RegionInferReport& result, RegionKind kind,
                              const std::vector<std::string>& refs) {
            const auto* group = result.find_region_of_part(refs.front());
            REQUIRE(group);
            CHECK(group->kind == kind);
            for (const auto& ref : refs) CHECK(result.find_region_of_part(ref) == group);
        };
        // Control inputs separate the logic. Shared drivers still split each load group.
        check_group(report, RegionKind::Power, {"J3", "U2"});
        check_group(report, RegionKind::Power, {"J5", "J6", "U6"});
        check_group(report, RegionKind::Power, {"J7", "U8"});
        check_group(report, RegionKind::Power, {"J12", "J13", "U10"});
        check_group(report, RegionKind::Digital, {"U1", "U5", "U7", "U9"});

        motor_trial::group_loads(board, paths);
        const auto grouped = motor_trial::with_controls(board, paths);
        check_group(grouped, RegionKind::Power, {"J3", "J5", "J6", "U2", "U6"});
        check_group(grouped, RegionKind::Power, {"J7", "J12", "J13", "U8", "U10"});
        CHECK(grouped.find_region_of_part("J3") != grouped.find_region_of_part("J7"));
        REQUIRE(board.floorplan.blocks.size() == 2);
        for (const auto& block : board.floorplan.blocks) {
            CHECK(block.domain_label.empty());
            CHECK(block.member_refs.size() == 5);
        }
    }

    SECTION("reject ambiguous pins and incomplete paths even with the same net names") {
        auto part = [&](const std::string& ref) -> InferPart& {
            auto it = std::find_if(board.parts.begin(), board.parts.end(),
                                   [&](const auto& p) { return p.refdes == ref; });
            REQUIRE(it != board.parts.end());
            return *it;
        };
        SECTION("driver absent") { part("U6").is_dnp = true; }
        SECTION("shared output has another endpoint") {
            part("U3").pins.push_back({"99", "/OUT_B_PHASE_C", "", ""});
        }
        SECTION("clock pin cannot supply a phase") {
            for (auto& pin : part("U1").pins) {
                if (pin.net_name == "/MOTOR_A_PHASE_A") pin.pad_number = "11";
            }
        }
        SECTION("wrong supply") {
            for (auto& pin : part("J3").pins) {
                if (pin.pad_number == "5") pin.net_name = "+3V3";
            }
        }
        SECTION("missing driver output") {
            for (auto& pin : part("U2").pins) {
                if (pin.net_name == "/OUT_A_PHASE_A") pin.pad_number = "9";
            }
        }
        SECTION("duplicate source pin") { part("U1").pins.push_back({"15", "other", "", ""}); }
        SECTION("duplicate pin with no net") {
            auto& pins = part("J3").pins;
            pins.insert(pins.begin(), {"5", "", "", ""});
        }
        SECTION("duplicate reference") { part("U3").refdes = "U1"; }
        SECTION("explicit floorplan") { board.floorplan.blocks.push_back({"manual", "", {"U6"}}); }
        CHECK(motor_trial::trace(board).empty());
        CHECK(motor_trial::with_controls(board, {}).to_json() == discover_functional_regions(board).to_json());
    }
}

TEST_CASE("The motor trial preserves both independent power stages and the controller",
          "[region_infer][motor_trial][item96]") {
    const auto file = std::filesystem::path(KR_SOURCE_DIR) / "bench/region_labels/motor_hbridge.kicad_pcb";
    const auto board = build_infer_board_from_kicad_pcb(read_kicad_pcb_file(file.string()));
    const auto paths = motor_trial::trace(board);
    REQUIRE(paths.empty());
    const auto baseline = discover_functional_regions(board);
    CHECK(motor_trial::with_controls(board, paths).to_json() == baseline.to_json());

    const auto inputs = motor_trial::fixture_inputs(board);
    const std::set<std::string> expected{"/CH0/PWM", "/CH0/DIR", "/CH1/EN", "/CH1/PWM_U"};
    REQUIRE(inputs == expected);
    const auto trial = motor_trial::with_inputs(board, inputs);
    verify_complete_partition(trial);
    for (const auto& name : inputs) {
        REQUIRE(trial.find_net(name));
        CHECK(trial.find_net(name)->role == RegionNetRole::ControlOrEnable);
    }
    for (const auto* report : {&baseline, &trial}) {
        const auto* bridge = report->find_region_of_part("U2");
        const auto* bldc = report->find_region_of_part("U3");
        const auto* logic = report->find_region_of_part("U1");
        REQUIRE(bridge);
        REQUIRE(bldc);
        REQUIRE(logic);
        CHECK(bridge != bldc);
        CHECK(bridge->kind == RegionKind::Power);
        CHECK(bldc->kind == RegionKind::Power);
        CHECK(logic->kind == RegionKind::Digital);
        for (auto ref : {"Q1", "Q2", "R1", "J1"}) CHECK(report->find_region_of_part(ref) == bridge);
        for (auto ref : {"Q3", "Q4", "Q5", "J2"}) CHECK(report->find_region_of_part(ref) == bldc);
        for (auto ref : {"U4", "R2"}) CHECK(report->find_region_of_part(ref) == logic);
    }
}

TEST_CASE("region_infer item 1118: splitflap_driver production regions, digital hall sensors, and permutation invariance",
          "[region_infer][region][item1118]") {
    const auto file = std::filesystem::path(KR_SOURCE_DIR) / "bench/corpus/krt/splitflap_driver.kicad_pcb";
    const auto rules = load_kicad_design_rules(file.string());
    const InferBoard board = build_infer_board_from_kicad_pcb(read_kicad_pcb_file(file.string()), &rules);

    const RegionInferReport rep = discover_functional_regions(board);
    verify_complete_partition(rep);

    // Input-order permutation invariance (reversed parts and nets).
    CHECK(discover_functional_regions(permute_board(board)).to_json() == rep.to_json());

    auto check_region = [&](RegionKind kind, const std::vector<std::string>& refs) -> const DiscoveredRegion* {
        const DiscoveredRegion* reg = rep.find_region_of_part(refs.front());
        REQUIRE(reg != nullptr);
        CHECK(reg->evidence.has_evidence);
        CHECK(reg->kind == kind);
        for (const std::string& r : refs) {
            CHECK(rep.find_region_of_part(r) == reg);
        }
        return reg;
    };

    const DiscoveredRegion* motor_abc = check_region(RegionKind::Power, {"U2", "U6", "J3", "J5", "J6"});
    const DiscoveredRegion* motor_def = check_region(RegionKind::Power, {"U8", "U10", "J7", "J12", "J13"});
    const DiscoveredRegion* shift = check_region(RegionKind::Digital, {"U1", "U5", "U7", "U9"});
    const DiscoveredRegion* sensors = check_region(RegionKind::Digital, {"U4"});
    const DiscoveredRegion* buffer = check_region(RegionKind::Digital, {"U3"});

    // All 5 functional blocks must be distinct regions (5/5 regions, 16/16 parts).
    const std::set<const DiscoveredRegion*> distinct{motor_abc, motor_def, shift, sensors, buffer};
    CHECK(distinct.size() == 5);
    CHECK(sensors->evidence.analog_rf_score == Catch::Approx(0.0));
    CHECK(buffer->evidence.analog_rf_score == Catch::Approx(0.0));

    // Digital hall-switch sensor nets buffered by 74HC165 stay digital, not analog_rf.
    for (const char* net_name : {"/SENSOR_A", "/SENSOR_B", "/SENSOR_C", "/SENSOR_D",
                                 "/SENSOR_E", "/SENSOR_F", "/SENSOR_IN", "/SENSOR_OUT"}) {
        const InferNetClassification* nc = rep.find_net(net_name);
        REQUIRE(nc != nullptr);
        CHECK(nc->role == RegionNetRole::DigitalSignal);
    }
    // All 24 motor phase outputs stay switching_node and all 24 inputs stay control_or_enable.
    for (char ch : std::string("ABCDEF")) {
        for (char ph : std::string("ABCD")) {
            const std::string suf = std::string(1, ch) + "_PHASE_" + ph;
            const auto* out_net = rep.find_net("/OUT_" + suf);
            const auto* ctl_net = rep.find_net("/MOTOR_" + suf);
            REQUIRE(out_net != nullptr);
            REQUIRE(ctl_net != nullptr);
            CHECK(out_net->role == RegionNetRole::SwitchingNode);
            CHECK(ctl_net->role == RegionNetRole::ControlOrEnable);
        }
    }
}

TEST_CASE("region_infer item 1118: motor_hbridge production net roles and permutation invariance",
          "[region_infer][region][item1118]") {
    const auto file = std::filesystem::path(KR_SOURCE_DIR) / "bench/region_labels/motor_hbridge.kicad_pcb";
    const InferBoard board = build_infer_board_from_kicad_pcb(read_kicad_pcb_file(file.string()));
    const RegionInferReport rep = discover_functional_regions(board);
    verify_complete_partition(rep);
    CHECK(discover_functional_regions(permute_board(board)).to_json() == rep.to_json());

    // All 14/14 labelled nets must classify accurately in production without trial hints.
    auto check_net = [&](const char* name, RegionNetRole want) {
        const InferNetClassification* nc = rep.find_net(name);
        INFO("net: " << name);
        REQUIRE(nc != nullptr);
        CHECK(nc->role == want);
    };
    check_net("+24V", RegionNetRole::PowerRail);
    check_net("+3V3", RegionNetRole::PowerRail);
    check_net("GND", RegionNetRole::GroundRail);
    check_net("SPI_CLK", RegionNetRole::ClockOrHighSpeed);
    check_net("/CH0/PWM", RegionNetRole::ControlOrEnable);
    check_net("/CH0/DIR", RegionNetRole::ControlOrEnable);
    check_net("/CH0/OUT_A", RegionNetRole::SwitchingNode);
    check_net("/CH0/OUT_B", RegionNetRole::SwitchingNode);
    check_net("/CH1/EN", RegionNetRole::ControlOrEnable);
    check_net("/CH1/PWM_U", RegionNetRole::ControlOrEnable);
    check_net("/CH1/PHASE_U", RegionNetRole::SwitchingNode);
    check_net("/CH1/PHASE_V", RegionNetRole::SwitchingNode);
    check_net("/CH1/PHASE_W", RegionNetRole::SwitchingNode);
    check_net("UART_TX", RegionNetRole::DigitalSignal);
}

TEST_CASE("region_infer item 1118: Buildbotics-topology dual-MOSFET motor stage, nested sub-sheets, and duplicate REF** controls",
          "[region_infer][region][item1118]") {
    InferBoard b;
    b.board_name = "buildbotics_topology_synth";

    auto add_part = [&](InferPart p) -> std::size_t {
        b.parts.push_back(std::move(p));
        return b.parts.size() - 1;
    };

    // MCU on parent sheet Microprocessor (/mcu)
    InferPart u3 = make_part("U3", "ATxmega256A3U-AU", "Package_QFP:TQFP-64_14x14mm_P0.8mm", 64, 800.0);
    u3.sheet_name = "Microprocessor";
    u3.sheet_path = "/mcu";
    u3.pins = {
        {"1", "+3V3", "VCC", "power_in"},
        {"2", "GND", "GND", "power_in"},
        {"26", "/Microprocessor/3to5_3/in", "PA0", "bidirectional"},
        {"38", "/Microprocessor/3to5_7/in", "PA1", "bidirectional"},
        {"27", "/Microprocessor/cs_0", "PA2", "output"},
        {"10", "/Microprocessor/sck", "SCLK", "output"},
        {"11", "/Microprocessor/mosi", "MOSI", "output"},
    };
    const std::size_t idx_u3 = add_part(std::move(u3));

    // Tiny nested child buffer sub-sheets (3to5_3, 3to5_7) under /mcu -> must fold into Microprocessor.
    InferPart u17 = make_part("U17", "SN74AHC1G125DBVR", "SOT-23-5", 5, 950.0);
    u17.sheet_name = "3to5_3";
    u17.sheet_path = "/mcu/s3";
    u17.pins = {
        {"1", "GND", "OE", "input"},
        {"2", "/Microprocessor/3to5_3/in", "A", "input"},
        {"3", "GND", "GND", "power_in"},
        {"4", "/Microprocessor/step_0", "Y", "output"},
        {"5", "+5V", "VCC", "power_in"},
    };
    const std::size_t idx_u17 = add_part(std::move(u17));
    InferPart c_b1 = make_part("C_B1", "100nF", "C_0603", 2);
    c_b1.sheet_name = "3to5_3";
    c_b1.sheet_path = "/mcu/s3";
    c_b1.pins = {{"1", "+5V", "", "passive"}, {"2", "GND", "", "passive"}};
    const std::size_t idx_cb1 = add_part(std::move(c_b1));

    InferPart u21 = make_part("U21", "SN74AHC1G125DBVR", "SOT-23-5", 5, 950.0);
    u21.sheet_name = "3to5_7";
    u21.sheet_path = "/mcu/s7";
    u21.pins = {
        {"1", "GND", "OE", "input"},
        {"2", "/Microprocessor/3to5_7/in", "A", "input"},
        {"3", "GND", "GND", "power_in"},
        {"4", "/Microprocessor/dir_0", "Y", "output"},
        {"5", "+5V", "VCC", "power_in"},
    };
    const std::size_t idx_u21 = add_part(std::move(u21));
    InferPart c_b2 = make_part("C_B2", "100nF", "C_0603", 2);
    c_b2.sheet_name = "3to5_7";
    c_b2.sheet_path = "/mcu/s7";
    c_b2.pins = {{"1", "+5V", "", "passive"}, {"2", "GND", "", "passive"}};
    const std::size_t idx_cb2 = add_part(std::move(c_b2));

    // Negative control: nested child sub-sheet containing a power regulator must NOT fold into /mcu.
    InferPart u_sub_pwr = make_part("U_SUB_PWR", "TPS62162", "WSON-8", 8, 500.0);
    u_sub_pwr.sheet_name = "SubBuck";
    u_sub_pwr.sheet_path = "/mcu/subbuck";
    u_sub_pwr.pins = {{"1", "+5V", "VIN", "power_in"}, {"2", "GND", "GND", "power_in"}, {"3", "SUB_SW", "SW", "output"}};
    const std::size_t idx_sub_pwr = add_part(std::move(u_sub_pwr));
    InferPart l_sub = make_part("L_SUB", "2.2uH", "L_2010", 2);
    l_sub.sheet_name = "SubBuck";
    l_sub.sheet_path = "/mcu/subbuck";
    l_sub.pins = {{"1", "SUB_SW", "", "passive"}, {"2", "+3V3", "", "passive"}};
    const std::size_t idx_l_sub = add_part(std::move(l_sub));

    // Motor driver stage on sheet MotorDriver0 (/md0): DRV8711DCP + dual MOSFETs + 43045-0402 connector.
    InferPart u1 = make_part("U1", "DRV8711DCP", "HTSSOP-38", 38, 500.0);
    u1.sheet_name = "MotorDriver0";
    u1.sheet_path = "/md0";
    u1.pins = {
        {"4", "Vs", "VM", "passive"},
        {"5", "GND", "GND", "passive"},
        {"10", "/Microprocessor/step_0", "STEP_AIN1", "input"},
        {"11", "/Microprocessor/dir_0", "DIR_AIN2", "input"},
        {"14", "/Microprocessor/sck", "SCLK", "input"},
        {"15", "/Microprocessor/mosi", "SDATI", "input"},
        {"16", "/Microprocessor/cs_0", "SCS", "input"},
        {"18", "DRV_DIAG_PIN", "FAULT_N", "open_collector"},
        {"37", "Net-(Q1A-S1)", "AOUT1", "input"},
        {"36", "Net-(Q1A-G1)", "A1HS", "output"},
        {"35", "Net-(U1-A1LS)", "A1LS", "output"},
        {"30", "Net-(Q2A-D1)", "AOUT2", "input"},
        {"31", "Net-(Q2B-G2)", "A2HS", "output"},
        {"32", "Net-(U1-A2LS)", "A2LS", "output"},
    };
    const std::size_t idx_u1 = add_part(std::move(u1));

    // Q1: named DMTH6010LPD-13 dual MOSFET; Q2: unknown value to exercise pin-function dual-FET detection.
    InferPart q1 = make_part("Q1", "DMTH6010LPD-13", "ON_Semiconductor-506BT-02", 6);
    q1.sheet_name = "MotorDriver0";
    q1.sheet_path = "/md0";
    q1.pins = {
        {"1", "Net-(Q1A-S1)", "S1", "passive"},
        {"2", "Net-(Q1A-G1)", "G1", "passive"},
        {"3", "Net-(Q1B-S2)", "S2", "passive"},
        {"4", "Net-(Q1B-G2)", "G2", "passive"},
        {"5", "Net-(Q1A-S1)", "D2", "passive"},
        {"7", "Vs", "D1", "passive"},
    };
    const std::size_t idx_q1 = add_part(std::move(q1));

    InferPart q2 = make_part("Q2", "UNKNOWN_DUAL_999", "Custom_Dual_Pkg", 6);
    q2.sheet_name = "MotorDriver0";
    q2.sheet_path = "/md0";
    q2.pins = {
        {"1", "Net-(Q1B-S2)", "S1", "passive"},
        {"2", "Net-(Q2A-G1)", "G1", "passive"},
        {"3", "Net-(Q2A-D1)", "S2", "passive"},
        {"4", "Net-(Q2B-G2)", "G2", "passive"},
        {"5", "Vs", "D2", "passive"},
        {"7", "Net-(Q2A-D1)", "D1", "passive"},
    };
    const std::size_t idx_q2 = add_part(std::move(q2));

    InferPart r_shunt = make_part("R_SH", "0.05R", "R_2512", 2);
    r_shunt.sheet_name = "MotorDriver0";
    r_shunt.sheet_path = "/md0";
    r_shunt.pins = {{"1", "Net-(Q1B-S2)", "", "passive"}, {"2", "GND", "", "passive"}};
    const std::size_t idx_rsh = add_part(std::move(r_shunt));

    InferPart r_g1 = make_part("R2", "75", "R_0805", 2);
    r_g1.sheet_name = "MotorDriver0";
    r_g1.sheet_path = "/md0";
    r_g1.pins = {{"1", "Net-(U1-A1LS)", "", "passive"}, {"2", "Net-(Q1B-G2)", "", "passive"}};
    const std::size_t idx_rg1 = add_part(std::move(r_g1));

    InferPart j1 = make_part("J1", "43045-0402", "CON_430450402_MOL", 5);
    j1.sheet_name = "MotorDriver0";
    j1.sheet_path = "/md0";
    j1.pins = {{"1", "Net-(Q1A-S1)", "1", "passive"}, {"2", "Net-(Q2A-D1)", "2", "passive"}};
    const std::size_t idx_j1 = add_part(std::move(j1));

    // Discrete 2-MOSFET half-bridge (no inductor) + integrated DRV8833 motor driver stage on sheet MotorDiscrete (/md1).
    InferPart q_hi = make_part("Q_HI", "IRF540N", "TO-220", 3);
    q_hi.sheet_name = "MotorDiscrete";
    q_hi.sheet_path = "/md1";
    q_hi.pins = {{"1", "GATE_HI", "G", "passive"}, {"2", "+24V", "D", "passive"}, {"3", "HB_MID", "S", "passive"}};
    const std::size_t idx_qhi = add_part(std::move(q_hi));

    InferPart q_lo = make_part("Q_LO", "IRF540N", "TO-220", 3);
    q_lo.sheet_name = "MotorDiscrete";
    q_lo.sheet_path = "/md1";
    q_lo.pins = {{"1", "GATE_LO", "G", "passive"}, {"2", "HB_MID", "D", "passive"}, {"3", "Net-(Q1B-S2)", "S", "passive"}};
    const std::size_t idx_qlo = add_part(std::move(q_lo));

    InferPart j_hb = make_part("J_HB", "Terminal", "Conn_01x02", 2);
    j_hb.sheet_name = "MotorDiscrete";
    j_hb.sheet_path = "/md1";
    j_hb.pins = {{"1", "HB_MID", "1", "passive"}, {"2", "DRV_DIRECT_OUT", "2", "passive"}};
    const std::size_t idx_jhb = add_part(std::move(j_hb));

    InferPart u_drv = make_part("U_DRV", "DRV8833", "HTSSOP-16", 16, 650.0);
    u_drv.sheet_name = "MotorDiscrete";
    u_drv.sheet_path = "/md1";
    u_drv.pins = {
        {"1", "+24V", "VM", "power_in"},
        {"2", "GND", "GND", "power_in"},
        {"3", "PWM0", "AIN1", "input"},
        {"4", "STEP1", "AIN2", "input"},
        {"5", "DIR2", "BIN1", "input"},
        {"6", "DRV_DIRECT_OUT", "AOUT1", "output"},
        {"7", "GATE_HI", "GH", "output"},
        {"8", "GATE_LO", "GL", "output"},
    };
    const std::size_t idx_udrv = add_part(std::move(u_drv));

    // Duplicate-refdes negative control: four mounting holes all named "REF**".
    for (int i = 0; i < 4; ++i) {
        InferPart mh = make_part("REF**", "MountingHole_3.2mm_M3", "MountingHole:MountingHole_3.2mm_M3", 1);
        mh.uuid = "00000000-0000-0000-0000-00000000090" + std::to_string(i);
        add_part(std::move(mh));
    }

    auto add_net_pts = [&](std::string name, std::vector<std::size_t> pts) {
        b.nets.push_back(make_net(std::move(name), std::move(pts), static_cast<int>(pts.size())));
    };
    add_net_pts("+3V3", {idx_u3, idx_l_sub});
    add_net_pts("+5V", {idx_u17, idx_cb1, idx_u21, idx_cb2, idx_sub_pwr});
    add_net_pts("+24V", {idx_qhi, idx_udrv});
    add_net_pts("Vs", {idx_u1, idx_q1, idx_q2});
    add_net_pts("GND", {idx_u3, idx_u17, idx_cb1, idx_u21, idx_cb2, idx_sub_pwr, idx_u1, idx_rsh, idx_udrv});
    add_net_pts("SUB_SW", {idx_sub_pwr, idx_l_sub});
    add_net_pts("/Microprocessor/3to5_3/in", {idx_u3, idx_u17});
    add_net_pts("/Microprocessor/3to5_7/in", {idx_u3, idx_u21});
    add_net_pts("/Microprocessor/step_0", {idx_u17, idx_u1});
    add_net_pts("/Microprocessor/dir_0", {idx_u21, idx_u1});
    add_net_pts("/Microprocessor/cs_0", {idx_u3, idx_u1});
    add_net_pts("/Microprocessor/sck", {idx_u3, idx_u1});
    add_net_pts("/Microprocessor/mosi", {idx_u3, idx_u1});
    add_net_pts("DRV_DIAG_PIN", {idx_u1, idx_j1});
    add_net_pts("Net-(Q1A-S1)", {idx_u1, idx_q1, idx_j1});
    add_net_pts("Net-(Q2A-D1)", {idx_u1, idx_q2, idx_j1});
    add_net_pts("Net-(Q1A-G1)", {idx_u1, idx_q1});
    add_net_pts("Net-(U1-A1LS)", {idx_u1, idx_rg1});
    add_net_pts("Net-(Q1B-G2)", {idx_rg1, idx_q1});
    add_net_pts("Net-(Q1B-S2)", {idx_q1, idx_q2, idx_rsh, idx_qlo});
    add_net_pts("HB_MID", {idx_qhi, idx_qlo, idx_jhb});
    add_net_pts("DRV_DIRECT_OUT", {idx_udrv, idx_jhb});
    add_net_pts("GATE_HI", {idx_udrv, idx_qhi});
    add_net_pts("GATE_LO", {idx_udrv, idx_qlo});
    add_net_pts("PWM0", {idx_u3, idx_udrv});
    add_net_pts("STEP1", {idx_u3, idx_udrv});
    add_net_pts("DIR2", {idx_u3, idx_udrv});

    const RegionInferReport rep = discover_functional_regions(b);
    verify_complete_partition(rep);
    CHECK(discover_functional_regions(permute_board(b)).to_json() == rep.to_json());

    // Regions: nested buffer sub-sheets fold into Microprocessor; power sub-sheet stays separate;
    // motor stages classify as Power; duplicate REF** mounting holes classify as Other.
    const DiscoveredRegion* reg_mcu = rep.find_region("Microprocessor");
    const DiscoveredRegion* reg_subbuck = rep.find_region("SubBuck");
    const DiscoveredRegion* reg_md0 = rep.find_region("MotorDriver0");
    const DiscoveredRegion* reg_md1 = rep.find_region("MotorDiscrete");
    REQUIRE(reg_mcu != nullptr);
    REQUIRE(reg_subbuck != nullptr);
    REQUIRE(reg_md0 != nullptr);
    REQUIRE(reg_md1 != nullptr);
    CHECK(reg_mcu->kind == RegionKind::Digital);
    CHECK(rep.find_region_of_part("U3") == reg_mcu);
    CHECK(rep.find_region_of_part("U17") == reg_mcu);
    CHECK(rep.find_region_of_part("U21") == reg_mcu);
    CHECK(reg_subbuck->kind == RegionKind::Power);
    CHECK(reg_md0->kind == RegionKind::Power);
    CHECK(reg_md1->kind == RegionKind::Power);
    CHECK(rep.other_parts == 4);

    // Inductor-free dual-MOSFET, discrete 2-FET half-bridge, and integrated motor outputs -> SwitchingNode.
    CHECK(rep.find_net("Net-(Q1A-S1)")->role == RegionNetRole::SwitchingNode);
    CHECK(rep.find_net("Net-(Q2A-D1)")->role == RegionNetRole::SwitchingNode);
    CHECK(rep.find_net("HB_MID")->role == RegionNetRole::SwitchingNode);
    CHECK(rep.find_net("DRV_DIRECT_OUT")->role == RegionNetRole::SwitchingNode);

    // Motor control & gate-drive nets -> ControlOrEnable; SPI data & fault-to-connector stay non-switching.
    CHECK(rep.find_net("/Microprocessor/step_0")->role == RegionNetRole::ControlOrEnable);
    CHECK(rep.find_net("/Microprocessor/dir_0")->role == RegionNetRole::ControlOrEnable);
    CHECK(rep.find_net("/Microprocessor/cs_0")->role == RegionNetRole::ControlOrEnable);
    CHECK(rep.find_net("Net-(Q1A-G1)")->role == RegionNetRole::ControlOrEnable);
    CHECK(rep.find_net("Net-(U1-A1LS)")->role == RegionNetRole::ControlOrEnable);
    CHECK(rep.find_net("GATE_HI")->role == RegionNetRole::ControlOrEnable);
    CHECK(rep.find_net("GATE_LO")->role == RegionNetRole::ControlOrEnable);
    CHECK(rep.find_net("PWM0")->role == RegionNetRole::ControlOrEnable);
    CHECK(rep.find_net("STEP1")->role == RegionNetRole::ControlOrEnable);
    CHECK(rep.find_net("DIR2")->role == RegionNetRole::ControlOrEnable);
    CHECK(rep.find_net("/Microprocessor/mosi")->role == RegionNetRole::DigitalSignal);
    CHECK(rep.find_net("DRV_DIAG_PIN")->role == RegionNetRole::DigitalSignal);
}

TEST_CASE("region_infer item 1118: non-motor digital (UART/SPI/I2C) and genuine analog sensor front-end negative controls",
          "[region_infer][region][item1118]") {
    InferBoard b;
    b.board_name = "motor_negative_controls";

    // Digital MCU + flash + UART/SPI/I2C header
    auto u_mcu = make_part("U1", "STM32F405", "LQFP-64", 64, 500.0);
    auto u_flash = make_part("U2", "W25Q128", "SOIC-8", 8);
    auto j_comm = make_part("J1", "CommHeader", "PinHeader_1x06", 6);
    // Digital Schmitt-trigger buffer on hall-switch sensor line
    auto u_hall = make_part("U3", "SN74HC14", "SOIC-14", 14);
    auto j_hall = make_part("J2", "Sensor", "PinHeader_1x03", 3);
    auto r_hall = make_part("R1", "47k", "R_0603", 2);
    // Genuine analog sensor front-ends: op-amp, ADC, and passive divider
    auto u_opamp = make_part("U4", "OPA2376", "SOIC-8", 8);
    auto u_adc = make_part("U5", "ADS1115", "VSSOP-10", 10);
    auto r_ana = make_part("R2", "10k", "R_0603", 2);
    auto c_ana = make_part("C1", "100nF", "C_0603", 2);
    // Non-motor BJT amplifier stage (E/B/C pins -> must NOT be SwitchingNode)
    auto q_bjt = make_part("Q1", "MPSA92", "TO-92", 3);
    q_bjt.pins = {{"1", "BJT_OUT", "E", "passive"}, {"2", "BJT_IN", "B", "passive"}, {"3", "GND", "C", "passive"}};
    // Pure logic IC with explicit analog pin function -> sensor net stays AnalogOrRf
    auto u_mixed_pin = make_part("U6", "SN74HC125", "SOIC-14", 14);
    u_mixed_pin.pins = {{"1", "/SENSOR_PIN_SIG", "AIN0_1", "input"}};
    // Bulk cap on a motor-driver output net blocks switching-node classification (negative control)
    auto u_drv_cap = make_part("U7", "DRV8833", "HTSSOP-16", 16);
    auto c_bulk = make_part("C_BULK", "47uF", "CP_Elec_8x10", 2);
    c_bulk.pins = {{"1", "CAPPED_OUT", "", "passive"}, {"2", "GND", "", "passive"}};
    auto j_cap = make_part("J3", "Motor", "Conn_01x02", 2);

    b.parts = {u_mcu, u_flash, j_comm, u_hall, j_hall, r_hall, u_opamp, u_adc, r_ana, c_ana,
               q_bjt, u_mixed_pin, u_drv_cap, c_bulk, j_cap};

    auto add_n = [&](std::string name, std::vector<std::size_t> pts) {
        b.nets.push_back(make_net(std::move(name), std::move(pts), static_cast<int>(pts.size())));
    };
    add_n("+3V3", {0, 1, 3, 4, 5, 6, 7});
    add_n("GND", {0, 1, 2, 3, 4, 6, 7, 9, 10, 12, 13});
    // Non-motor digital UART / SPI / I2C
    add_n("UART_TX", {0, 2});
    add_n("UART_RX", {0, 2});
    add_n("5V_TX", {0, 2});
    add_n("SPI_MOSI", {0, 1});
    add_n("SPI_MISO", {0, 1});
    add_n("SPI_CLK", {0, 1});
    add_n("SPI_CS", {0, 1});
    add_n("I2C_SDA", {0, 2});
    add_n("I2C_SCL", {0, 2});
    // Digital hall-switch sensor buffered by SN74HC14
    add_n("/SENSOR_HALL", {3, 4, 5});
    // Genuine analog sensor front-ends
    add_n("/SENSOR_OPAMP", {6, 8});
    add_n("/SENSOR_ADC", {7, 8});
    add_n("/SENSOR/PASSIVE", {8, 9});
    add_n("/SENSOR_MCU", {0, 8});
    add_n("/SENSOR_PIN_SIG", {11, 8});
    add_n("NTC_SENSOR", {11, 8});
    // BJT output & bulk-capped motor output negative controls
    add_n("BJT_OUT", {10, 2});
    add_n("CAPPED_OUT", {12, 13, 14});

    const RegionInferReport rep = discover_functional_regions(b);
    verify_complete_partition(rep);
    CHECK(discover_functional_regions(permute_board(b)).to_json() == rep.to_json());

    // Non-motor digital signals
    CHECK(rep.find_net("UART_TX")->role == RegionNetRole::DigitalSignal);
    CHECK(rep.find_net("UART_RX")->role == RegionNetRole::DigitalSignal);
    CHECK(rep.find_net("5V_TX")->role == RegionNetRole::DigitalSignal);
    CHECK(rep.find_net("SPI_MOSI")->role == RegionNetRole::DigitalSignal);
    CHECK(rep.find_net("SPI_MISO")->role == RegionNetRole::DigitalSignal);
    CHECK(rep.find_net("SPI_CLK")->role == RegionNetRole::ClockOrHighSpeed);
    CHECK(rep.find_net("SPI_CS")->role == RegionNetRole::ControlOrEnable);
    CHECK(rep.find_net("I2C_SDA")->role == RegionNetRole::ControlOrEnable);
    CHECK(rep.find_net("I2C_SCL")->role == RegionNetRole::ControlOrEnable);

    // Digital hall-switch line vs genuine analog sensor front-ends
    CHECK(rep.find_net("/SENSOR_HALL")->role == RegionNetRole::DigitalSignal);
    CHECK(rep.find_net("/SENSOR_OPAMP")->role == RegionNetRole::AnalogOrRf);
    CHECK(rep.find_net("/SENSOR_ADC")->role == RegionNetRole::AnalogOrRf);
    CHECK(rep.find_net("/SENSOR/PASSIVE")->role == RegionNetRole::AnalogOrRf);
    CHECK(rep.find_net("/SENSOR_MCU")->role == RegionNetRole::AnalogOrRf);
    CHECK(rep.find_net("/SENSOR_PIN_SIG")->role == RegionNetRole::AnalogOrRf);
    CHECK(rep.find_net("NTC_SENSOR")->role == RegionNetRole::AnalogOrRf);
    CHECK(rep.find_region_of_part("U3")->kind == RegionKind::Digital);
    CHECK(rep.find_region_of_part("U4")->kind == RegionKind::AnalogRf);

    // Non-motor BJT and bulk-capped output stay non-switching
    CHECK(rep.find_net("BJT_OUT")->role == RegionNetRole::DigitalSignal);
    CHECK(rep.find_net("CAPPED_OUT")->role == RegionNetRole::DigitalSignal);
}
