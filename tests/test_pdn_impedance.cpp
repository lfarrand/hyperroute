// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#include <catch2/catch_approx.hpp>
#include <catch2/catch_test_macros.hpp>

#include "kr/audit_report.hpp"
#include "kr/board_audit.hpp"
#include "kr/cli.hpp"
#include "kr/kicad_pcb.hpp"
#include "kr/part_data.hpp"
#include "kr/pdn_impedance.hpp"
#include "kr/routing_plan.hpp"
#include "strict_json.hpp"

#include <algorithm>
#include <cmath>
#include <complex>
#include <filesystem>
#include <fstream>
#include <limits>
#include <sstream>
#include <string>

using namespace kr;
using Catch::Approx;

namespace {

constexpr double kTwoPi = 2.0 * 3.14159265358979323846;

std::string make_two_layer_track_board(double track_len_mm,
                                       const std::string& cap_value = "100n",
                                       const std::string& cap_fp = "Capacitor_SMD:C_0603_1608Metric",
                                       bool dnp_cap = false) {
    const double cx = 20.0 + track_len_mm;
    std::ostringstream o;
    o << "(kicad_pcb (version 20260206) (generator \"test\")\n"
      << "  (general (thickness 1.6))\n"
      << "  (layers (0 \"F.Cu\" signal) (2 \"B.Cu\" signal) (25 \"Edge.Cuts\" user))\n"
      << "  (setup (stackup\n"
      << "    (layer \"F.Cu\" (type \"copper\") (thickness 0.035))\n"
      << "    (layer \"dielectric 1\" (type \"core\") (thickness 1.53) (epsilon_r 4.4))\n"
      << "    (layer \"B.Cu\" (type \"copper\") (thickness 0.035))\n"
      << "  ))\n"
      << "  (net 0 \"\") (net 1 \"+3V3\") (net 2 \"GND\")\n"
      << "  (gr_rect (start 0 0) (end 50 40) (stroke (width 0.1)) (layer \"Edge.Cuts\"))\n"
      << "  (footprint \"Package_QFP:TQFP-32\" (layer \"F.Cu\") (at 15 20)\n"
      << "    (property \"Reference\" \"U1\") (property \"Value\" \"MCU\")\n"
      << "    (pad \"1\" smd rect (at 5 0) (size 0.8 0.8) (layers \"F.Cu\") (net 1 \"+3V3\"))\n"
      << "    (pad \"2\" smd rect (at 5 2) (size 0.8 0.8) (layers \"F.Cu\") (net 2 \"GND\"))\n"
      << "    (pad \"3\" smd rect (at 0 0) (size 0.8 0.8) (layers \"F.Cu\") (net 2 \"GND\"))\n"
      << "    (pad \"4\" smd rect (at 0 2) (size 0.8 0.8) (layers \"F.Cu\") (net 2 \"GND\"))\n"
      << "  )\n"
      << "  (footprint \"" << cap_fp << "\" (layer \"F.Cu\") (at " << cx << " 20)\n"
      << "    (property \"Reference\" \"C1\") (property \"Value\" \"" << cap_value << "\")\n";
    if (dnp_cap) o << "    (attr smd dnp)\n";
    else o << "    (attr smd)\n";
    o << "    (pad \"1\" smd rect (at 0 0) (size 0.8 0.8) (layers \"F.Cu\") (net 1 \"+3V3\"))\n"
      << "    (pad \"2\" smd rect (at 0 1.6) (size 0.8 0.8) (layers \"F.Cu\") (net 2 \"GND\"))\n"
      << "  )\n"
      << "  (segment (start 20 20) (end " << cx << " 20) (width 0.25) (layer \"F.Cu\") (net 1))\n"
      << "  (segment (start " << cx << " 21.6) (end " << cx << " 23.0) (width 0.25) (layer \"F.Cu\") (net 2))\n"
      << "  (via (at " << cx << " 23.0) (size 0.6) (drill 0.3) (layers \"F.Cu\" \"B.Cu\") (net 2))\n"
      << "  (zone (net 2) (net_name \"GND\") (layer \"B.Cu\")\n"
      << "    (polygon (pts (xy 1 1) (xy 49 1) (xy 49 39) (xy 1 39)))\n"
      << "    (filled_polygon (layer \"B.Cu\") (pts (xy 1 1) (xy 49 1) (xy 49 39) (xy 1 39)))\n"
      << "  )\n"
      << ")\n";
    return o.str();
}

std::string make_four_layer_plane_board() {
    return R"PCB((kicad_pcb (version 20260206) (generator "test")
  (general (thickness 1.6))
  (layers
    (0 "F.Cu" signal)
    (4 "In1.Cu" power)
    (6 "In2.Cu" power)
    (2 "B.Cu" signal)
    (25 "Edge.Cuts" user)
  )
  (setup (stackup
    (layer "F.Cu" (type "copper") (thickness 0.035))
    (layer "dielectric 1" (type "prepreg") (thickness 0.10) (epsilon_r 4.2))
    (layer "In1.Cu" (type "copper") (thickness 0.035))
    (layer "dielectric 2" (type "core") (thickness 0.20) (epsilon_r 4.4))
    (layer "In2.Cu" (type "copper") (thickness 0.035))
    (layer "dielectric 3" (type "prepreg") (thickness 0.10) (epsilon_r 4.2))
    (layer "B.Cu" (type "copper") (thickness 0.035))
  ))
  (net 0 "") (net 1 "+3V3") (net 2 "GND")
  (gr_rect (start 0 0) (end 80 60) (stroke (width 0.1)) (layer "Edge.Cuts"))
  (footprint "Package_QFP:TQFP-32" (layer "F.Cu") (at 20 30)
    (property "Reference" "U1") (property "Value" "FPGA")
    (pad "1" smd rect (at 0 0) (size 0.8 0.8) (layers "F.Cu") (net 1 "+3V3"))
    (pad "2" smd rect (at 2 0) (size 0.8 0.8) (layers "F.Cu") (net 2 "GND"))
    (pad "3" smd rect (at 0 2) (size 0.8 0.8) (layers "F.Cu") (net 2 "GND"))
    (pad "4" smd rect (at 2 2) (size 0.8 0.8) (layers "F.Cu") (net 2 "GND"))
  )
  (footprint "Capacitor_SMD:C_0603_1608Metric" (layer "F.Cu") (at 28 30)
    (property "Reference" "C1") (property "Value" "10u")
    (property "MPN" "GRM188R61A106ME69D")
    (attr smd)
    (pad "1" smd rect (at -0.75 0) (size 0.8 0.8) (layers "F.Cu") (net 1 "+3V3"))
    (pad "2" smd rect (at 0.75 0) (size 0.8 0.8) (layers "F.Cu") (net 2 "GND"))
  )
  (footprint "Capacitor_SMD:C_0402_1005Metric" (layer "F.Cu") (at 24 30)
    (property "Reference" "C2") (property "Value" "100n")
    (attr smd)
    (pad "1" smd rect (at -0.5 0) (size 0.6 0.6) (layers "F.Cu") (net 1 "+3V3"))
    (pad "2" smd rect (at 0.5 0) (size 0.6 0.6) (layers "F.Cu") (net 2 "GND"))
  )
  (footprint "Capacitor_SMD:C_0402_1005Metric" (layer "F.Cu") (at 35 30)
    (property "Reference" "C3") (property "Value" "TBD")
    (attr smd)
    (pad "1" smd rect (at -0.5 0) (size 0.6 0.6) (layers "F.Cu") (net 1 "+3V3"))
    (pad "2" smd rect (at 0.5 0) (size 0.6 0.6) (layers "F.Cu") (net 2 "GND"))
  )
  (segment (start 20 30) (end 20 29) (width 0.3) (layer "F.Cu") (net 1))
  (via (at 20 29) (size 0.6) (drill 0.3) (layers "F.Cu" "B.Cu") (net 1))
  (segment (start 27.25 30) (end 27.25 29) (width 0.3) (layer "F.Cu") (net 1))
  (via (at 27.25 29) (size 0.6) (drill 0.3) (layers "F.Cu" "B.Cu") (net 1))
  (segment (start 28.75 30) (end 28.75 29) (width 0.3) (layer "F.Cu") (net 2))
  (via (at 28.75 29) (size 0.6) (drill 0.3) (layers "F.Cu" "B.Cu") (net 2))
  (segment (start 23.5 30) (end 23.5 29) (width 0.25) (layer "F.Cu") (net 1))
  (via (at 23.5 29) (size 0.6) (drill 0.3) (layers "F.Cu" "B.Cu") (net 1))
  (segment (start 24.5 30) (end 24.5 29) (width 0.25) (layer "F.Cu") (net 2))
  (via (at 24.5 29) (size 0.6) (drill 0.3) (layers "F.Cu" "B.Cu") (net 2))
  (zone (net 2) (net_name "GND") (layer "In1.Cu")
    (polygon (pts (xy 2 2) (xy 78 2) (xy 78 58) (xy 2 58)))
    (filled_polygon (layer "In1.Cu") (pts (xy 2 2) (xy 78 2) (xy 78 58) (xy 2 58)))
  )
  (zone (net 1) (net_name "+3V3") (layer "In2.Cu")
    (polygon (pts (xy 2 2) (xy 78 2) (xy 78 58) (xy 2 58)))
    (filled_polygon (layer "In2.Cu") (pts (xy 2 2) (xy 78 2) (xy 78 58) (xy 2 58)))
  )
)
)PCB";
}

std::filesystem::path find_usbc_fixture() {
    std::filesystem::path p = std::filesystem::path(KR_SOURCE_DIR) / "tests/fixtures/protection_switch/usb_c.kicad_pcb";
    if (std::filesystem::exists(p)) return p;
    p = "tests/fixtures/protection_switch/usb_c.kicad_pcb";
    if (std::filesystem::exists(p)) return p;
    p = "../tests/fixtures/protection_switch/usb_c.kicad_pcb";
    if (std::filesystem::exists(p)) return p;
    return {};
}

std::string replace_all(std::string s, const std::string& from, const std::string& to) {
    std::size_t pos = 0;
    while ((pos = s.find(from, pos)) != std::string::npos) {
        s.replace(pos, from.size(), to);
        pos += to.size();
    }
    return s;
}

}  // namespace

TEST_CASE("PDN impedance: single capacitor matches exact closed form", "[pdn_impedance][item343]") {
    PdnPinNetwork net;
    net.rail_net = "+3V3";
    net.return_net = "GND";
    net.component_ref = "U1";
    net.pad_number = "1";
    net.vrm.enabled = false;

    PdnCapacitorBranch c1;
    c1.reference = "C1";
    c1.value = "100n";
    c1.nominal_capacitance_f = 100.0e-9;
    c1.effective_capacitance_f = 100.0e-9;
    c1.esr_ohm = 0.030;
    c1.esl_h = 0.87e-9;   // KYOCERA AVX 0603 0.1 uF
    c1.mount_l_h = 1.53e-9;  // Sierra Circuits via pair
    net.capacitors.push_back(c1);

    const double R = 0.030;
    const double L = (0.87 + 1.53) * 1e-9;
    const double C = 100.0e-9;
    const double f0 = 1.0 / (kTwoPi * std::sqrt(L * C));

    for (double f : {1e3, 1e4, 1e5, 1e6, 5e6, f0, 20e6, 100e6, 500e6}) {
        const double w = kTwoPi * f;
        const std::complex<double> z_exact(R, w * L - 1.0 / (w * C));
        const std::complex<double> z_model = evaluate_pdn_network_impedance(net, f);
        REQUIRE(std::abs(z_model - z_exact) <= 1e-12 * std::abs(z_exact) + 1e-15);
    }

    const auto res = analyze_pdn_pin_network(net, 1e3, 5e8, 120);
    REQUIRE(res.min_impedance_ohm == Approx(R).margin(1e-5));
    REQUIRE(res.min_impedance_hz == Approx(f0).epsilon(1e-3));
    REQUIRE(res.peaks.size() == 1);
    REQUIRE(res.peaks[0].type == PdnPeakType::SeriesResonance);
    REQUIRE(res.peaks[0].cause == PdnPeakCause::CapacitorSeriesResonance);
    REQUIRE(res.peaks[0].freq_hz == Approx(f0).epsilon(1e-3));
    REQUIRE(res.peaks[0].impedance_ohm == Approx(R).margin(1e-5));
}

TEST_CASE("PDN impedance: two capacitors in parallel match exact closed form and identify anti-resonance",
          "[pdn_impedance][item343]") {
    PdnPinNetwork net;
    net.rail_net = "+3V3";
    net.return_net = "GND";
    net.component_ref = "U1";
    net.pad_number = "1";
    net.vrm.enabled = false;

    PdnCapacitorBranch c1;
    c1.reference = "C1";
    c1.nominal_capacitance_f = 10.0e-6;
    c1.effective_capacitance_f = 10.0e-6;
    c1.esr_ohm = 0.010;
    c1.esl_h = 1.25e-9;

    PdnCapacitorBranch c2;
    c2.reference = "C2";
    c2.nominal_capacitance_f = 0.1e-6;
    c2.effective_capacitance_f = 0.1e-6;
    c2.esr_ohm = 0.030;
    c2.esl_h = 0.60e-9;

    net.capacitors = {c1, c2};

    for (double f : {1e3, 1e5, 1e6, 1.4e6, 5e6, 14e6, 20e6, 50e6, 200e6}) {
        const double w = kTwoPi * f;
        const std::complex<double> z1(c1.esr_ohm, w * c1.esl_h - 1.0 / (w * c1.effective_capacitance_f));
        const std::complex<double> z2(c2.esr_ohm, w * c2.esl_h - 1.0 / (w * c2.effective_capacitance_f));
        const std::complex<double> z_exact = 1.0 / ((1.0 / z1) + (1.0 / z2));
        const std::complex<double> z_model = evaluate_pdn_network_impedance(net, f);
        REQUIRE(std::abs(z_model - z_exact) <= 1e-12 * std::abs(z_exact) + 1e-15);
    }

    const auto res = analyze_pdn_pin_network(net, 1e3, 5e8, 120);
    int series_count = 0;
    int antires_count = 0;
    PdnResonancePeak anti;
    for (const auto& pk : res.peaks) {
        if (pk.type == PdnPeakType::SeriesResonance) ++series_count;
        if (pk.type == PdnPeakType::ParallelAntiResonance) {
            ++antires_count;
            anti = pk;
        }
    }
    REQUIRE(series_count == 2);
    REQUIRE(antires_count == 1);
    REQUIRE(anti.cause == PdnPeakCause::ParallelCapAntiResonance);
    // Exact circulating-loop anti-resonance frequency of two parallel RLC branches:
    // f_anti = (1 / 2*pi) * sqrt((1/C1 + 1/C2) / (L1 + L2)) (~11.759 MHz, slightly damped by ESR).
    const double c_series = (c1.effective_capacitance_f * c2.effective_capacitance_f) /
                            (c1.effective_capacitance_f + c2.effective_capacitance_f);
    const double f_anti_exact = 1.0 / (kTwoPi * std::sqrt((c1.esl_h + c2.esl_h) * c_series));
    REQUIRE(anti.freq_hz == Approx(f_anti_exact).epsilon(0.03));
    REQUIRE(!anti.inductive_contributors.empty());
    REQUIRE(!anti.capacitive_contributors.empty());
    REQUIRE(anti.inductive_contributors[0].find("C1") != std::string::npos);
    REQUIRE(anti.capacitive_contributors[0].find("C2") != std::string::npos);
}

TEST_CASE("PDN impedance: AVX 0.1 uF package ESL table and Sierra Circuits 1.53 nH via pair",
          "[pdn_impedance][item343]") {
    std::string src;
    REQUIRE(estimate_capacitor_package_esl_h("Capacitor_SMD:C_0508_1220Metric", "", &src) == Approx(0.60e-9));
    REQUIRE(src == "avx_package_table");
    REQUIRE(estimate_capacitor_package_esl_h("Capacitor_SMD:C_0612_1632Metric", "", &src) == Approx(0.60e-9));
    REQUIRE(estimate_capacitor_package_esl_h("Capacitor_SMD:C_0603_1608Metric", "", &src) == Approx(0.87e-9));
    REQUIRE(src == "avx_package_table");
    REQUIRE(estimate_capacitor_package_esl_h("Capacitor_SMD:C_1210_3225Metric", "", &src) == Approx(0.98e-9));
    REQUIRE(estimate_capacitor_package_esl_h("Capacitor_SMD:C_0805_2012Metric", "", &src) == Approx(1.05e-9));
    REQUIRE(estimate_capacitor_package_esl_h("Capacitor_SMD:C_1206_3216Metric", "", &src) == Approx(1.25e-9));
    REQUIRE(estimate_capacitor_package_esl_h("Capacitor_SMD:C_0402_1005Metric", "", &src) == Approx(0.55e-9));
    REQUIRE(estimate_capacitor_package_esl_h("Capacitor_SMD:C_0201_0603Metric", "", &src) == Approx(0.40e-9));
    REQUIRE(estimate_capacitor_package_esl_h("Capacitor_SMD:C_1812_4532Metric", "", &src) == Approx(1.50e-9));
    REQUIRE(estimate_capacitor_package_esl_h("Capacitor_SMD:C_2220_5750Metric", "", &src) == Approx(1.80e-9));
    REQUIRE(estimate_capacitor_package_esl_h("Capacitor_THT:CP_Radial_D5.0mm", "", &src) == Approx(3.00e-9));
    REQUIRE(estimate_capacitor_package_esl_h("CustomCap", "", &src) == Approx(1.00e-9));

    // Sierra Circuits High-Speed PCB Design Guide example: h = 1.5 mm (60 mil), D = 40 mil (1.016 mm),
    // d = 8 mil (0.2032 mm) => 0.4 * 1.5 * (ln(10) + 0.25) = 1.53155 nH (~1.53 nH).
    const double l_vp = estimate_pdn_via_pair_inductance_h(1.5, 1.016, 0.2032);
    REQUIRE(l_vp == Approx(1.53155e-9).epsilon(1e-3));
    REQUIRE(estimate_pdn_via_pair_inductance_h(0.0, 1.0, 0.2) == 0.0);

    // Track inductance increases strictly with length both over a plane and in free space.
    const double l_short = estimate_pdn_track_inductance_h(1.0, 0.25, 0.2);
    const double l_long = estimate_pdn_track_inductance_h(10.0, 0.25, 0.2);
    REQUIRE(l_long > 5.0 * l_short);
    const double l_free_short = estimate_pdn_track_inductance_h(1.0, 0.25, std::nullopt);
    const double l_free_long = estimate_pdn_track_inductance_h(10.0, 0.25, std::nullopt);
    REQUIRE(l_free_long > l_free_short);
}

TEST_CASE("PDN impedance: longer mounting track increases impedance above resonance",
          "[pdn_impedance][item343]") {
    const auto pcb_short = read_kicad_pcb(make_two_layer_track_board(1.0));
    const auto pcb_long = read_kicad_pcb(make_two_layer_track_board(12.0));

    const auto rep_short = audit_pdn_impedance(pcb_short);
    const auto rep_long = audit_pdn_impedance(pcb_long);

    REQUIRE(rep_short.rails.size() == 1);
    REQUIRE(rep_long.rails.size() == 1);
    REQUIRE(rep_short.rails[0].pins.size() == 1);
    REQUIRE(rep_long.rails[0].pins.size() == 1);

    const auto& pin_s = rep_short.rails[0].pins[0];
    const auto& pin_l = rep_long.rails[0].pins[0];
    REQUIRE(pin_s.network.capacitors.size() == 1);
    REQUIRE(pin_l.network.capacitors.size() == 1);
    REQUIRE(pin_l.network.capacitors[0].total_l_h() > pin_s.network.capacitors[0].total_l_h());
    REQUIRE(pin_l.network.capacitors[0].srf_hz() < pin_s.network.capacitors[0].srf_hz());
    // Above resonance (100 MHz), longer mounting track gives strictly higher |Z|.
    REQUIRE(pin_l.impedance_at_100mhz_ohm > pin_s.impedance_at_100mhz_ohm);

    const auto comp = compare_pdn_impedance_reports(rep_short, rep_long);
    REQUIRE(comp.relative_comparison_only);
    REQUIRE(comp.verdict == "informational");
    REQUIRE(comp.entries.size() == 1);
    REQUIRE(comp.entries[0].candidate_100mhz_ohm > comp.entries[0].baseline_100mhz_ohm);

    // DNP capacitor is excluded.
    const auto pcb_dnp = read_kicad_pcb(make_two_layer_track_board(1.0, "100n", "Capacitor_SMD:C_0603_1608Metric", true));
    const auto rep_dnp = audit_pdn_impedance(pcb_dnp);
    REQUIRE(rep_dnp.rails.empty());
}

TEST_CASE("PDN impedance: 4-layer plane pair, Item 342 DC bias, target comparison, and kill criterion",
          "[pdn_impedance][item343]") {
    const auto pcb = read_kicad_pcb(make_four_layer_plane_board());

    // Build PartDataCache with qualified Item 342 DC-bias capacitance and ESL for C1.
    PartDataCache cache;
    PartThermalElectricalRecord rec;
    rec.key.mpn = "GRM188R61A106ME69D";
    rec.key.value = "10u";
    rec.key.footprint_name = "Capacitor_SMD:C_0603_1608Metric";
    rec.key.package_hint = "0603";
    rec.role = PartRole::Capacitor;
    rec.provenance.provider = "test";
    rec.provenance.datasheet_ref = "Murata GRM188R61A106ME69D";
    rec.provenance.read_method = "structured_field";
    rec.nominal_capacitance_f = {10.0e-6, PartValueQualification::Nominal, "", "F"};
    rec.dc_resistance_ohm = {0.008, PartValueQualification::TypicalOnly, "1 MHz", "ohm"};
    rec.esl_h = {0.82e-9, PartValueQualification::TypicalOnly, "100 MHz", "H"};
    rec.dc_bias_capacitance.qualification = PartValueQualification::TypicalOnly;
    rec.dc_bias_capacitance.source = "Murata SimSurfing";
    rec.dc_bias_capacitance.points = {{0.0, 10.0e-6}, {3.3, 5.0e-6}, {6.3, 2.5e-6}};
    std::string put_err;
    REQUIRE(cache.put(rec, false, &put_err));

    // Verify PartDataCache round-trip preserves esl_h.
    PartDataCache reloaded;
    std::string load_err;
    REQUIRE(reloaded.load_from_string(cache.serialize_canonical_json(), &load_err));
    const auto* peeked = reloaded.peek(rec.key);
    REQUIRE(peeked != nullptr);
    REQUIRE(peeked->esl_h.has_value());
    REQUIRE(*peeked->esl_h.value == Approx(0.82e-9));

    // 1. Without target inputs, target_impedance_ohm stays nullopt.
    PdnImpedanceOptions opt_no_target;
    opt_no_target.part_cache = &reloaded;
    const auto rep_no_target = audit_pdn_impedance(pcb, opt_no_target);
    REQUIRE(rep_no_target.rails.size() == 1);
    REQUIRE(!rep_no_target.rails[0].target_impedance_ohm.has_value());

    // 2. With explicit voltage, ripple, and current step, target = V * ripple / step.
    PdnImpedanceOptions opt;
    opt.part_cache = &reloaded;
    PdnRailTargetSpec tgt;
    tgt.net_name = "+3V3";
    tgt.voltage_v = 3.3;
    tgt.ripple_fraction = 0.05;
    tgt.current_step_a = 0.5;
    tgt.vrm_r_ohm = 0.004;
    tgt.vrm_l_h = 80.0e-9;
    opt.rail_targets.push_back(tgt);

    const auto rep = audit_pdn_impedance(pcb, opt);
    REQUIRE(rep.relative_comparison_only);
    REQUIRE(rep.verdict == "informational");
    REQUIRE(rep.model_limits.size() >= 4);
    REQUIRE(rep.rails.size() == 1);

    const auto& rail = rep.rails[0];
    REQUIRE(rail.rail_net == "+3V3");
    REQUIRE(rail.return_net == "GND");
    REQUIRE(rail.target_impedance_ohm.has_value());
    REQUIRE(*rail.target_impedance_ohm == Approx(0.33));
    REQUIRE(rail.plane_pair.present);
    REQUIRE(rail.plane_pair.capacitance_f > 500e-12);
    REQUIRE(rail.plane_pair.first_cavity_mode_hz > 5e8);
    REQUIRE(rail.max_freq_hz <= rail.plane_pair.quarter_wave_limit_hz + 1.0);
    REQUIRE(rail.fitted_capacitor_count == 2);
    REQUIRE(rail.skipped_unknown_capacitor_count == 1);  // C3 "TBD"
    REQUIRE(rail.dc_bias_capacitor_count == 1);
    REQUIRE(rail.capacitors[0].reference == "C1");
    REQUIRE(rail.capacitors[0].effective_capacitance_f == Approx(5.0e-6));
    REQUIRE(rail.capacitors[0].capacitance_source == "part_data_dc_bias");
    REQUIRE(rail.capacitors[0].esl_h == Approx(0.82e-9));
    REQUIRE(rail.capacitors[0].esl_source == "part_data");
    REQUIRE(rail.capacitors[0].esr_ohm == Approx(0.008));
    REQUIRE(rail.capacitors[0].esr_source == "part_data");

    REQUIRE(rail.pins.size() == 1);
    const auto& pin = rail.pins[0];
    REQUIRE(pin.target_impedance_ohm.has_value());
    REQUIRE(pin.max_to_target_ratio.has_value());
    bool saw_vrm = false;
    bool saw_cap_plane = false;
    for (const auto& pk : pin.peaks) {
        if (pk.cause == PdnPeakCause::VrmBulkResonance) saw_vrm = true;
        if (pk.cause == PdnPeakCause::CapPlaneAntiResonance) saw_cap_plane = true;
    }
    REQUIRE(saw_vrm);
    REQUIRE(saw_cap_plane);

    // JSON & HTML serialization checks (including unified audit report).
    BoardAuditOptions ba_opt;
    ba_opt.pdn_impedance = opt;
    UnifiedAuditOptions uopt;
    uopt.board_audit = ba_opt;
    const auto ures = run_unified_board_audit(pcb, nullptr, uopt);
    const std::string ujson = format_unified_audit_json(ures);
    const std::string uhtml = render_unified_audit_html(ures);
    REQUIRE(ujson.find("\"pdn_impedance\":") != std::string::npos);
    REQUIRE(ujson.find("\"relative_comparison_only\":true") != std::string::npos);
    REQUIRE(ujson.find("\"part_data_dc_bias\"") != std::string::npos);
    REQUIRE(uhtml.find("Supply Rail PDN Impedance") != std::string::npos);
    REQUIRE(uhtml.find("No IC package model") != std::string::npos);
    REQUIRE(uhtml.find("No on-die capacitance") != std::string::npos);
}

TEST_CASE("PDN impedance: SPICE netlist export and ngspice-47 reference agreement",
          "[pdn_impedance][item343]") {
    // 3-capacitor + VRM + plane-pair + pin-series network verified against ngspice-47 KLU AC analysis.
    PdnPinNetwork net;
    net.rail_net = "+3V3";
    net.return_net = "GND";
    net.component_ref = "U1";
    net.pad_number = "10";
    net.pin_series_r_ohm = 0.002;
    net.pin_series_l_h = 0.35e-9;
    net.vrm = {true, 0.005, 100.0e-9, "test"};
    net.plane_capacitance_f = 1.2e-9;
    net.plane_esr_ohm = 0.001;
    net.plane_esl_h = 0.0;

    PdnCapacitorBranch c1;
    c1.reference = "C1";
    c1.effective_capacitance_f = 10.0e-6;
    c1.esr_ohm = 0.010;
    c1.esl_h = 0.87e-9;
    c1.mount_l_h = 1.53e-9;
    c1.mount_r_ohm = 0.003;

    PdnCapacitorBranch c2;
    c2.reference = "C2";
    c2.effective_capacitance_f = 1.0e-6;
    c2.esr_ohm = 0.015;
    c2.esl_h = 0.55e-9;
    c2.mount_l_h = 1.10e-9;
    c2.mount_r_ohm = 0.002;

    PdnCapacitorBranch c3;
    c3.reference = "C3";
    c3.effective_capacitance_f = 0.1e-6;
    c3.esr_ohm = 0.030;
    c3.esl_h = 0.55e-9;
    c3.mount_l_h = 0.85e-9;
    c3.mount_r_ohm = 0.002;

    net.capacitors = {c1, c2, c3};

    const std::string spice = export_pdn_network_spice_netlist(net, 1e3, 3e8, 50);
    REQUIRE(spice.find("I_probe 0 pin AC 1") != std::string::npos);
    REQUIRE(spice.find("L_vrm vrm_m 0") != std::string::npos);
    REQUIRE(spice.find("C_plane pln_r 0") != std::string::npos);
    REQUIRE(spice.find("C_c0 c0_l 0") != std::string::npos);
    REQUIRE(spice.find("C_c2 c2_l 0") != std::string::npos);
    REQUIRE(spice.find(".ac dec 50") != std::string::npos);

    // Exact ngspice-47 (KLU Direct Linear Solver) AC sweep reference values from
    // bench/sweeps/2026-12-25_item343-pdn-impedance/spice_results.json (max rel err 1.07e-7).
    const std::pair<double, double> spice_refs[] = {
        {1000.0, 0.00702862008},
        {10072.4649, 0.00949163549},
        {101454.548, 0.115876827},
        {1021897.37, 0.0148074929},
        {4915181.96, 0.030407239},
        {9828343.54, 0.114715281},
        {49507997.6, 0.29307827},
        {98995645.0, 0.697392027},
        {300000000.0, 0.0900568969},
    };
    for (const auto& [f, z_spice] : spice_refs) {
        const double z_model = std::abs(evaluate_pdn_network_impedance(net, f));
        const double rel_err = std::abs(z_model - z_spice) / z_spice;
        REQUIRE(rel_err < 1e-6);
    }
    const auto res = analyze_pdn_pin_network(net, 1e3, 3e8, 100);
    REQUIRE(res.peaks.size() >= 4);
}

TEST_CASE("PDN impedance: USB-C test board compares one capacitor value vs three values",
          "[pdn_impedance][item343]") {
    const auto fixture = find_usbc_fixture();
    if (fixture.empty()) {
        SKIP("usb_c.kicad_pcb fixture not found from current working directory");
    }
    std::ifstream ifs(fixture, std::ios::binary);
    REQUIRE(ifs.good());
    std::ostringstream ss;
    ss << ifs.rdbuf();
    const std::string three_val_text = ss.str();

    // Original usb_c.kicad_pcb has 3 values on +3V3: C8 (10u 10V), C2 & C4 (1u 10V), C3 (100n 10V).
    // Create a 1-value variant with all four +3V3 capacitors set to 1u 10V.
    std::string one_val_text = replace_all(three_val_text, "\"10u 10V\"", "\"1u 10V\"");
    one_val_text = replace_all(one_val_text, "\"100n 10V\"", "\"1u 10V\"");

    const auto pcb_three = read_kicad_pcb(three_val_text);
    const auto pcb_one = read_kicad_pcb(one_val_text);

    PdnImpedanceOptions opt;
    PdnRailTargetSpec tgt;
    tgt.net_name = "+3V3";
    tgt.voltage_v = 3.3;
    tgt.ripple_fraction = 0.05;
    tgt.current_step_a = 0.25;
    opt.rail_targets.push_back(tgt);

    const auto rep_three = audit_pdn_impedance(pcb_three, opt);
    const auto rep_one = audit_pdn_impedance(pcb_one, opt);

    const auto find_3v3 = [](const PdnImpedanceReport& r) -> const PdnRailImpedanceReport* {
        for (const auto& rail : r.rails) {
            if (rail.rail_net == "+3V3") return &rail;
        }
        return nullptr;
    };
    const auto* r3 = find_3v3(rep_three);
    const auto* r1 = find_3v3(rep_one);
    REQUIRE(r3 != nullptr);
    REQUIRE(r1 != nullptr);
    REQUIRE(r3->fitted_capacitor_count == 4);
    REQUIRE(r1->fitted_capacitor_count == 4);
    REQUIRE(r3->pins.size() == 5);  // U1.10 and U2.3, U2.4, U2.12, U2.13
    REQUIRE(r1->pins.size() == 5);

    const auto comp = compare_pdn_impedance_reports(rep_one, rep_three);
    REQUIRE(comp.relative_comparison_only);
    REQUIRE(comp.verdict == "informational");
    REQUIRE(comp.entries.size() >= 5);

    const std::string json_three = format_pdn_impedance_json(rep_three);
    const std::string html_three = render_pdn_impedance_html(rep_three);
    REQUIRE(json_three.find("\"+3V3\"") != std::string::npos);
    REQUIRE(html_three.find("+3V3") != std::string::npos);
}

TEST_CASE("PDN impedance: RoutingPlan pdn_rails round-trip, CLI options, and parser validation",
          "[pdn_impedance][item343]") {
    const auto parsed_tgt = parse_pdn_target_spec("+3V3=3.3:0.05:0.5");
    REQUIRE(parsed_tgt.net_name == "+3V3");
    REQUIRE(*parsed_tgt.voltage_v == Approx(3.3));
    REQUIRE(*parsed_tgt.ripple_fraction == Approx(0.05));
    REQUIRE(*parsed_tgt.current_step_a == Approx(0.5));
    REQUIRE(*parsed_tgt.target_impedance_ohm() == Approx(0.33));

    REQUIRE_THROWS_AS(parse_pdn_target_spec("bad"), std::invalid_argument);
    REQUIRE_THROWS_AS(parse_pdn_target_spec("+3V3=3.3:0.05"), std::invalid_argument);
    REQUIRE_THROWS_AS(parse_pdn_target_spec("+3V3=3.3:1.5:0.5"), std::invalid_argument);
    REQUIRE_THROWS_AS(parse_pdn_target_spec("+3V3=-1:0.05:0.5"), std::invalid_argument);

    const std::string plan_json = R"JSON({
  "schema_version": 1,
  "pdn_rails": [
    {"net": "+3V3", "voltage_v": 3.3, "ripple_fraction": 0.05, "current_step_a": 0.5, "vrm_r_ohm": 0.004, "vrm_l_nh": 80}
  ],
  "stages": [
    {"id": "verify", "stage": "verify"}
  ]
})JSON";
    const auto pr = parse_routing_plan_json(plan_json);
    REQUIRE(pr.ok);
    REQUIRE(pr.plan.pdn_rails.size() == 1);
    REQUIRE(pr.plan.pdn_rails[0].net_name == "+3V3");
    REQUIRE(*pr.plan.pdn_rails[0].target_impedance_ohm() == Approx(0.33));
    REQUIRE(*pr.plan.pdn_rails[0].vrm_l_h == Approx(80e-9));

    const std::string serialized = serialize_routing_plan_json(pr.plan);
    const auto pr2 = parse_routing_plan_json(serialized);
    REQUIRE(pr2.ok);
    REQUIRE(pr2.plan == pr.plan);
    REQUIRE_THROWS_AS(serialize_plugin_routing_plan_json(pr.plan), std::invalid_argument);

    // Invalid plan values are rejected.
    const auto bad_pr = parse_routing_plan_json(
        R"({"schema_version":1,"pdn_rails":[{"net":"","voltage_v":-1,"ripple_fraction":2,"current_step_a":0,"vrm_r_ohm":-1,"vrm_l_nh":-5,"extra":1}],"stages":[]})");
    REQUIRE(!bad_pr.ok);

    // CLI integration with temporary board and output files.
    const auto tmp_dir = std::filesystem::temp_directory_path() / "hr_item343_cli_test";
    std::filesystem::create_directories(tmp_dir);
    const auto pcb_path = tmp_dir / "board.kicad_pcb";
    const auto json_path = tmp_dir / "audit.json";
    const auto html_path = tmp_dir / "audit.html";
    {
        std::ofstream ofs(pcb_path, std::ios::binary);
        ofs << make_four_layer_plane_board();
    }
    std::ostringstream out, err;
    const int rc = run_cli({"--pcb-in", pcb_path.string(),
                            "--pdn-impedance", "--pdn-target", "+3V3=3.3:0.05:0.5",
                            "--audit-json", json_path.string(), "--report-html", html_path.string()},
                           out, err);
    INFO("CLI stdout: " << out.str());
    INFO("CLI stderr: " << err.str());
    REQUIRE((rc == 0 || rc == 2 || rc == 3));
    REQUIRE(out.str().find("pdn_rails=1") != std::string::npos);
    {
        std::ifstream jfs(json_path);
        std::ostringstream js;
        js << jfs.rdbuf();
        REQUIRE(js.str().find("\"pdn_impedance\":") != std::string::npos);
        REQUIRE(js.str().find("\"target_impedance_ohm\":0.33") != std::string::npos);
    }
    {
        std::ifstream hfs(html_path);
        std::ostringstream hs;
        hs << hfs.rdbuf();
        REQUIRE(hs.str().find("Supply Rail PDN Impedance") != std::string::npos);
    }
    std::filesystem::remove_all(tmp_dir);
}

namespace {
KiCadPcb feedthrough_board() {
    return read_kicad_pcb_file(std::string(KR_SOURCE_DIR) + "/tests/fixtures/feedthrough.kicad_pcb");
}

FeedthroughSpec feedthrough_spec() {
    return {"GND", {41e-12, .002, 21.4e-12, .0095, 1e-6, 2, .009, 298e-12, .01},
            {"B.Cu", 100e-12, 500e-12, 0, .2}, 1};
}
} // namespace

TEST_CASE("PDN keeps both line pads when the pad numbers repeat", "[pdn_impedance][800]") {
    auto pcb = feedthrough_board();
    const auto report = audit_pdn_impedance(pcb);
    CHECK_FALSE(report.empty());
    CHECK(report.rails.empty());
    REQUIRE(report.feedthroughs.size() == 2);
    const auto& cut = report.feedthroughs.at("C1");
    REQUIRE(cut.assessed);
    CHECK(cut.wiring == FeedthroughWiring::ThroughCut);
    REQUIRE(cut.sweep.size() == 100);
    CHECK(cut.sweep.front().hz == 10e6);
    CHECK(cut.sweep.back().hz == 1000e6);
    CHECK(cut.sweep[9].loss_db == Approx(55).margin(.1));
    CHECK(cut.drop_v == Approx(.012));
    REQUIRE(cut.findings.size() == 2);
    CHECK(cut.findings[0] == "pdn.three_term_dc_current_exceeded");
    CHECK(cut.findings[1] == "pdn.three_term_ir_drop_exceeded");
    const auto& missing = report.feedthroughs.at("C2");
    CHECK_FALSE(missing.assessed);
    CHECK_FALSE(missing.refusal.empty());
    CHECK(missing.wiring == FeedthroughWiring::NonThroughShunt);
    REQUIRE(missing.findings.size() == 1);
    CHECK(missing.findings.front() == "pdn.three_term_non_through_plane");
    CHECK(missing.sweep.empty());
    const auto html = render_pdn_impedance_html(report);
    CHECK(html.find("Loss at 100 MHz") != std::string::npos);
    CHECK(html.find("pdn.three_term_dc_current_exceeded") != std::string::npos);
    CHECK(html.find("HR_Feedthrough") != std::string::npos);

    const auto json = format_pdn_impedance_json(report);
    kr::detail::JsonValue root;
    std::string error;
    REQUIRE(kr::detail::StrictJsonParser(json).parse(root, error));
    const auto& parts = root.obj_val.at("feedthroughs").arr_val;
    REQUIRE(parts.size() == 2);
    const auto& sides = parts[0].obj_val.at("sides").arr_val;
    REQUIRE(sides.size() == 2);
    CHECK(sides[0].obj_val.at("via_count").num_val == 1);
    CHECK(sides[1].obj_val.at("branches").arr_val.at(0).obj_val.at("branch_h").num_val == Approx(100e-12));
    CHECK(parts[0].obj_val.at("sweep").arr_val.size() == 100);
    CHECK_FALSE(parts[1].obj_val.contains("sweep"));
    std::reverse(pcb.vias.begin(), pcb.vias.end());
    std::reverse(pcb.segments.begin(), pcb.segments.end());
    CHECK(format_pdn_impedance_json(audit_pdn_impedance(pcb)) == json);

    PdnImpedanceOptions opts;
    opts.feedthroughs["C2"] = feedthrough_spec();
    opts.feedthroughs["C2"].dc_a = 20;
    const auto plane = audit_pdn_impedance(pcb, opts).feedthroughs.at("C2");
    REQUIRE(plane.assessed);
    CHECK(plane.wiring == FeedthroughWiring::NonThroughShunt);
    CHECK(plane.drop_v == 0);
    REQUIRE(plane.findings.size() == 1);
    CHECK(plane.findings.front() == "pdn.three_term_non_through_plane");
    CHECK(plane.sweep.at(9).loss_db == Approx(52.8).margin(.1));
    opts.include_sweep_points = false;
    CHECK(audit_pdn_impedance(pcb, opts).feedthroughs.at("C2").sweep.empty());
}

TEST_CASE("PDN detects a bypass through two vias and a trace on the other face", "[pdn_impedance][800]") {
    auto pcb = feedthrough_board();
    pcb.zones.clear();
    for (double x : {6000., 14000.}) {
        auto via = pcb.vias.front();
        via.net_name = "+3V3";
        via.position_um = {x, 10000};
        pcb.vias.push_back(via);
    }
    auto bridge = pcb.segments.front();
    bridge.start_um = {6000, 10000};
    bridge.end_um = {14000, 10000};
    bridge.layer = "B.Cu";
    pcb.segments.push_back(bridge);
    const auto audit = [&] { return audit_pdn_impedance(pcb).feedthroughs.at("C1"); };
    REQUIRE(audit().wiring == FeedthroughWiring::NonThroughShunt);
    pcb.vias.pop_back();
    CHECK(audit().wiring == FeedthroughWiring::ThroughCut);
}

TEST_CASE("PDN measures the width of each ground stub section", "[pdn_impedance][800]") {
    auto pcb = feedthrough_board();
    // The via ring overlaps the pad. The via centre is outside the pad.
    pcb.vias[0].position_um.y -= 400;
    const auto contact = audit_pdn_impedance(pcb).feedthroughs.at("C1");
    REQUIRE(contact.assessed);
    CHECK(contact.stubs_mm[0].at(0) == 0);
    auto stub = pcb.segments.front();
    stub.net_name = "GND";
    stub.start_um = {10000, 9000};
    stub.end_um = {10000, 8000};
    pcb.segments.push_back(stub);
    stub.start_um = stub.end_um;
    stub.end_um = {11000, 8000};
    pcb.segments.push_back(stub);
    pcb.vias[0].position_um = stub.end_um;
    pcb.vias[1].position_um.y += 600;
    const auto audit = [&] { return audit_pdn_impedance(pcb).feedthroughs.at("C1"); };
    const auto thin = audit();
    REQUIRE(thin.assessed);
    CHECK(thin.stubs_mm[0].at(0) == 2);
    CHECK(thin.stubs_mm[1].empty());
    CHECK(thin.branch_h[0].at(0) == Approx(1.1e-9));
    CHECK(thin.sweep[9].loss_db == Approx(31).margin(.1));
    CHECK(thin.findings.back() == "pdn.three_term_via_starved");
    pcb.segments.back().width_um = 400;
    const auto wide = audit();
    REQUIRE(wide.assessed);
    CHECK(wide.side_h == Approx(.85e-9));
    CHECK(wide.sweep[9].loss_db > thin.sweep[9].loss_db);
    pcb.segments.back().width_um = 0;
    CHECK_FALSE(audit().assessed);
}

TEST_CASE("PDN rejects incomplete feedthrough data without a shunt fallback", "[pdn_impedance][800]") {
    auto pcb = feedthrough_board();
    pcb.footprints[1].library_id = "Test:Unknown";
    const auto generic = audit_pdn_impedance(pcb);
    REQUIRE(generic.feedthroughs.contains("C2"));
    CHECK(generic.rails.empty());
    PdnImpedanceOptions opts;
    auto& spec = opts.feedthroughs["C1"];
    const auto audit = [&] { return audit_pdn_impedance(pcb, opts).feedthroughs.at("C1"); };
    CHECK_FALSE(audit().assessed);
    spec = feedthrough_spec();
    spec.dc_a = -2;
    spec.part.max_drop_v = .008;
    REQUIRE(audit().assessed);
    CHECK(audit().findings.empty());
    spec.part.max_drop_v = .007;
    const auto drop = audit();
    REQUIRE(drop.findings.size() == 1);
    CHECK(drop.findings.front() == "pdn.three_term_ir_drop_exceeded");
    spec.part.max_drop_v = .02;
    spec.dc_a = -3;
    const auto overload = audit();
    REQUIRE(overload.findings.size() == 1);
    CHECK(overload.findings.front() == "pdn.three_term_dc_current_exceeded");
    spec.dc_a = std::numeric_limits<double>::quiet_NaN();
    CHECK_FALSE(audit().assessed);
    spec.dc_a = 0;
    CHECK(audit().assessed);
    for (double* input : {&spec.part.max_drop_v, &spec.part.rated_a, &spec.stack.reference_width_mm,
                          &spec.stack.via_h, &spec.stack.shared_h, &spec.part.arm_ohm}) {
        const double saved = *input;
        *input = -1;
        CHECK_FALSE(audit().assessed);
        *input = saved;
    }
    spec.stack.shared_h = std::numeric_limits<double>::max();
    CHECK_FALSE(audit().assessed);
    CHECK(audit().sweep.empty());
    spec = feedthrough_spec();
    spec.part.capacitance_f = std::numeric_limits<double>::max();
    CHECK_FALSE(audit().assessed);
    auto no_records = pcb;
    no_records.root.items.clear();
    const auto unknown = audit_pdn_impedance(no_records, opts);
    CHECK_FALSE(unknown.feedthroughs.at("C1").assessed);
    CHECK(unknown.feedthroughs.at("C1").wiring == FeedthroughWiring::Unknown);
    CHECK(format_pdn_impedance_json(unknown).find(R"("wiring":"Unknown")") != std::string::npos);
    opts.feedthroughs.clear();
    auto& record = pcb.root.items.at(pcb.footprints.front().top_level_index);
    const auto field_it = std::find_if(record.items.begin(), record.items.end(), [](const auto& node) {
        return node.head() == "property" && node.atom_at(1) == "HR_Feedthrough";
    });
    REQUIRE(field_it != record.items.end());
    auto& field = *field_it;
    const auto original = field.items.at(2).atom;
    field.items[2].atom = "{";
    CHECK_FALSE(audit().assessed);
    field.items[2].atom = "{}";
    CHECK_FALSE(audit().assessed);
    field.items[2].atom = original;
    field.items[2].atom.replace(original.find("41e-12"), 6, "null");
    CHECK_FALSE(audit().assessed);
    field.items[2].atom = original;
    record.items.push_back(field);
    CHECK_FALSE(audit().assessed);
}
