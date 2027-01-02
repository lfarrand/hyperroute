// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
//
// Plan item 380: a switching converter whose input capacitor is far or has the wrong type.
#include <catch2/catch_approx.hpp>
#include <catch2/catch_test_macros.hpp>
#include <catch2/matchers/catch_matchers_string.hpp>

#include <algorithm>
#include <filesystem>
#include <fstream>
#include <random>
#include <sstream>
#include <string>
#include <vector>

#include "fixtures.hpp"
#include "kr/cli.hpp"
#include "kr/commutation_loop.hpp"
#include "kr/kicad_pcb.hpp"
#include "kr/region_infer.hpp"
#include "kr/teardrops.hpp"

using Catch::Approx;
using Catch::Matchers::ContainsSubstring;
using kr::CapacitorKind;
using kr::InputCapacitorState;

namespace {

struct Pad {
    std::string num;
    double x, y;
    std::string net;
    std::string fn;
};

// All coordinates are board coordinates in mm, thus each loop length follows from the numbers below.
std::string part(const std::string& lib, const std::string& ref, const std::string& value,
                 const std::vector<Pad>& pads, const std::string& layer = "F.Cu") {
    std::ostringstream o;
    o << "  (footprint \"" << lib << "\" (layer \"" << layer << "\") (at 0 0)\n    (property \"Reference\" \"" << ref
      << "\") (property \"Value\" \"" << value << "\")\n";
    for (const Pad& p : pads) {
        o << "    (pad \"" << p.num << "\" smd rect (at " << p.x << " " << p.y << ") (size 0.4 0.4) (layers \"" << layer
          << "\") (net \"" << p.net << "\")";
        if (!p.fn.empty()) o << " (pinfunction \"" << p.fn << "\")";
        o << ")\n";
    }
    o << "  )\n";
    return o.str();
}

std::string track(double x0, double y0, double x1, double y1, const std::string& net, const std::string& layer = "F.Cu") {
    std::ostringstream o;
    o << "  (segment (start " << x0 << " " << y0 << ") (end " << x1 << " " << y1 << ") (width 0.3) (layer \"" << layer
      << "\") (net \"" << net << "\"))\n";
    return o.str();
}

std::string via(double x, double y, const std::string& net) {
    std::ostringstream o;
    o << "  (via (at " << x << " " << y << ") (size 0.6) (drill 0.3) (layers \"F.Cu\" \"B.Cu\") (net \"" << net << "\"))\n";
    return o.str();
}

std::string board_text(const std::vector<std::string>& items) {
    std::string t =
        "(kicad_pcb (version 20260206) (generator \"test\")\n  (general (thickness 1.6))\n"
        "  (layers (0 \"F.Cu\" signal) (2 \"B.Cu\" signal) (25 \"Edge.Cuts\" user))\n"
        "  (gr_rect (start 0 0) (end 50 40) (stroke (width 0.1)) (layer \"Edge.Cuts\"))\n";
    for (const auto& i : items) t += i;
    return t + ")\n";
}

// The converter U1: input at (20,9), switching pin at (20,10), return at (20,11).
std::string converter(const std::string& vin_fn = "VIN", const std::string& sw_fn = "SW", const std::string& vin = "Spare1",
                      const std::string& value = "CONV") {
    return part("Package_TO_SOT_SMD:SOT-23-6", "U1", value,
                {{"3", 20, 9, vin, vin_fn}, {"1", 20, 10, "Net-(U1-SW)", sw_fn}, {"2", 20, 11, "GND", sw_fn.empty() ? "" : "GND"}});
}
std::string inductor(const std::string& other = "+5V") {
    return part("Inductor_SMD:L_6.3x6.3", "L1", "10uH", {{"1", 26, 10, "Net-(U1-SW)", ""}, {"2", 30, 10, other, ""}}) +
           track(20, 10, 26, 10, "Net-(U1-SW)");
}
// A capacitor at a distance of `d` mm. The loop of a converter with a low switch inside has 2*d mm of copper.
std::string near_cap(const std::string& ref, double d, const std::string& value, const std::string& lib = "Capacitor_SMD:C_0805") {
    return part(lib, ref, value, {{"1", 20 - d, 9, "Spare1", ""}, {"2", 20 - d, 11, "GND", ""}}) +
           track(20 - d, 9, 20, 9, "Spare1") + track(20 - d, 11, 20, 11, "GND");
}
// D1 is 4 mm from the switching pin, and its anode is on the return track at y = 14.
std::string catch_diode(const std::string& k = "K", const std::string& a = "A") {
    return part("Diode_SMD:D_SMA", "D1", "SS510", {{"1", 24, 10, "Net-(U1-SW)", k}, {"2", 24, 14, "GND", a}}) +
           track(20, 11, 20, 14, "GND");
}
// With D1, the loop has d + 4 (switching net) + 4 + d (return net) = 2*d + 8 mm of copper.
std::string diode_cap(const std::string& ref, double d, const std::string& value, const std::string& lib,
                      const std::string& plus = "", const std::string& minus = "") {
    return part(lib, ref, value, {{"1", 20 - d, 9, "Spare1", plus}, {"2", 20 - d, 14, "GND", minus}}) +
           track(20 - d, 9, 20, 9, "Spare1") + track(24, 14, 20 - d, 14, "GND");
}
const std::string kElectrolytic = "Capacitor_THT:CP_Radial_D6.3mm_P2.50mm";
const std::string kOutputCap =
    part("Capacitor_SMD:C_0805", "C9", "22uF X5R", {{"1", 30, 12, "+5V", ""}, {"2", 30, 14, "GND", ""}});

kr::CommutationLoopAuditReport audit(const std::vector<std::string>& items, kr::CommutationLoopAuditOptions opt = {}) {
    return kr::audit_commutation_loops(kr::read_kicad_pcb(board_text(items)), nullptr, opt);
}
kr::CommutationLoopResult only_loop(const std::vector<std::string>& items, kr::CommutationLoopAuditOptions opt = {}) {
    const auto rep = audit(items, opt);
    REQUIRE(rep.loops.size() == 1);
    return rep.loops[0];
}

std::string read_all(const std::filesystem::path& p) {
    std::ifstream f(p, std::ios::binary);
    std::ostringstream s;
    s << f.rdbuf();
    return s.str();
}

}  // namespace

TEST_CASE("input capacitor: a near and a far ceramic capacitor at a converter with a low switch inside", "[converter_input_cap]") {
    const auto near = only_loop({converter(), inductor(), kOutputCap, near_cap("C1", 3, "10uF X7R")});
    CHECK(near.topology == "buck_monolithic");
    CHECK(near.switch_bridge_internal);
    CHECK(near.supply_net == "Spare1");
    CHECK(near.input_capacitor.state == InputCapacitorState::Pass);
    CHECK(near.input_capacitor.code.empty());
    CHECK(near.input_capacitor.message.empty());
    CHECK(near.input_capacitor.external_diode_ref.empty());
    REQUIRE(near.input_capacitor.capacitor);
    CHECK(near.input_capacitor.capacitor->reference == "C1");
    CHECK(near.input_capacitor.capacitor->path_mm.value() == Approx(3.0));
    CHECK(near.input_capacitor.loop_length_mm.value() == Approx(6.0));

    const auto far = only_loop({converter(), inductor(), kOutputCap, near_cap("C1", 12, "10uF X7R")});
    const auto& ic = far.input_capacitor;
    CHECK(ic.state == InputCapacitorState::Warning);
    CHECK(ic.code == "converter-review.input-capacitor-too-far");
    CHECK(ic.capacitor->path_mm.value() == Approx(12.0));
    CHECK(ic.loop_length_mm.value() == Approx(24.0));
    CHECK(ic.input_pad == "3");
    CHECK(ic.limit_mm == Approx(5.0));
    CHECK(ic.limit_source == "default");
    CHECK_THAT(ic.message, ContainsSubstring("The nearest ceramic capacitor is C1, 12.0 mm along the copper."));
    CHECK_THAT(ic.message, ContainsSubstring("The loop of C1, U1 has 24.0 mm of copper."));
    CHECK_THAT(ic.message, ContainsSubstring("Rule: Put a ceramic capacitor"));
    CHECK_THAT(ic.message, ContainsSubstring("The limit is the default of HyperRoute"));

    // C1 is 3 mm from the pin in a straight line, but the supply track has a detour: 4 + 3 + 4 mm.
    const std::string detour =
        part("Capacitor_SMD:C_0805", "C1", "10uF X7R", {{"1", 17, 9, "Spare1", ""}, {"2", 17, 11, "GND", ""}}) +
        track(17, 9, 17, 5, "Spare1") + track(17, 5, 20, 5, "Spare1") + track(20, 5, 20, 9, "Spare1") +
        track(17, 11, 20, 11, "GND");
    const auto bent = only_loop({converter(), inductor(), detour}).input_capacitor;
    CHECK(bent.state == InputCapacitorState::Warning);
    CHECK(bent.capacitor->straight_mm == Approx(3.0));
    CHECK(bent.capacitor->path_mm.value() == Approx(11.0));
    CHECK(bent.loop_length_mm.value() == Approx(14.0));
    // C2 is farther in a straight line, but its copper path is shorter.
    const std::string right =
        part("Capacitor_SMD:C_0805", "C2", "10uF X7R", {{"1", 24, 9, "Spare1", ""}, {"2", 24, 11, "GND", ""}}) +
        track(24, 9, 20, 9, "Spare1") + track(24, 11, 20, 11, "GND");
    const auto shorter = only_loop({converter(), inductor(), detour, right}).input_capacitor;
    CHECK(shorter.state == InputCapacitorState::Pass);
    CHECK(shorter.capacitor->reference == "C2");

    // At the limit is a pass.
    CHECK(only_loop({converter(), inductor(), near_cap("C1", 5, "10uF X7R")}).input_capacitor.state == InputCapacitorState::Pass);
}

TEST_CASE("input capacitor: the external diode is in the loop, and an electrolytic capacitor is not sufficient", "[converter_input_cap]") {
    const auto r = only_loop({converter("Vin_3", "SW_1"), inductor(), kOutputCap, catch_diode("K_1", "A_2"),
                              diode_cap("C27", 10, "15uF/100V", kElectrolytic, "+_1", "-_2")});
    CHECK(r.topology == "buck_external_diode");
    CHECK(r.low_switch_ref == "D1");
    CHECK_FALSE(r.switch_bridge_internal);
    CHECK_THAT(r.low_switch_evidence, ContainsSubstring("D1 has its cathode on Net-(U1-SW) and its anode on GND"));
    CHECK(r.forward_path_length_mm == Approx(14.0));
    CHECK(r.total_copper_path_length_mm == Approx(28.0));
    const auto& ic = r.input_capacitor;
    CHECK(ic.state == InputCapacitorState::Warning);
    CHECK(ic.code == "converter-review.no-ceramic-input-capacitor");
    CHECK(ic.converter_ref == "U1");
    CHECK(ic.external_diode_ref == "D1");
    CHECK(ic.capacitor->reference == "C27");
    CHECK(ic.capacitor->kind == CapacitorKind::Electrolytic);
    CHECK(ic.capacitor->path_mm.value() == Approx(10.0));
    CHECK(ic.loop_length_mm.value() == Approx(28.0));
    CHECK_THAT(ic.message, ContainsSubstring("U1 has no ceramic capacitor between Spare1 and GND within 5.0 mm"));
    CHECK_THAT(ic.message, ContainsSubstring("C27 (electrolytic), 10.0 mm along the copper"));
    CHECK_THAT(ic.message, ContainsSubstring("The loop of C27, U1 and D1 has 28.0 mm of copper."));

    // A near electrolytic capacitor does not hide a far ceramic one. The loop goes through the ceramic one.
    const auto both = only_loop({converter(), inductor(), catch_diode(), diode_cap("C1", 4, "47uF", kElectrolytic),
                                 diode_cap("C2", 9, "1uF X7R", "Capacitor_SMD:C_0805")});
    CHECK(both.input_cap_ref == "C1");
    CHECK(both.input_capacitor.state == InputCapacitorState::Warning);
    CHECK(both.input_capacitor.code == "converter-review.input-capacitor-too-far");
    CHECK(both.input_capacitor.capacitor->reference == "C2");
    CHECK(both.input_capacitor.capacitors_found == 2);
    CHECK(both.input_capacitor.loop_length_mm.value() == Approx(26.0));
    CHECK_FALSE(both.input_capacitor.loop_segments.empty());
    CHECK_THAT(both.input_capacitor.message, ContainsSubstring("The electrolytic capacitor C1 is nearer, 4.0 mm along the copper."));

    // With a near ceramic capacitor, the same converter passes.
    CHECK(only_loop({converter(), inductor(), catch_diode(), diode_cap("C1", 9, "47uF", kElectrolytic),
                     diode_cap("C2", 4, "1uF X7R", "Capacitor_SMD:C_0805")})
              .input_capacitor.state == InputCapacitorState::Pass);
}

TEST_CASE("input capacitor: a capacitor on the other side of the board", "[converter_input_cap]") {
    // 1 mm on F.Cu, a via, and 3 mm on B.Cu for the supply. The return is the same.
    const std::string cap =
        part("Capacitor_SMD:C_0805", "C1", "10uF X5R", {{"1", 16, 9, "Spare1", ""}, {"2", 16, 11, "GND", ""}}, "B.Cu") +
        track(20, 9, 19, 9, "Spare1") + via(19, 9, "Spare1") + track(19, 9, 16, 9, "Spare1", "B.Cu") +
        track(20, 11, 19, 11, "GND") + via(19, 11, "GND") + track(19, 11, 16, 11, "GND", "B.Cu");
    const auto pass = only_loop({converter(), inductor(), cap}).input_capacitor;
    CHECK(pass.state == InputCapacitorState::Pass);
    CHECK(pass.capacitor->other_side);
    CHECK(pass.capacitor->path_via_count == 1);
    CHECK(pass.capacitor->path_mm.value() == Approx(4.0));

    kr::CommutationLoopAuditOptions opt;
    opt.input_cap_max_mm = 2.0;
    const auto far = only_loop({converter(), inductor(), cap}, opt).input_capacitor;
    CHECK(far.state == InputCapacitorState::Warning);
    CHECK(far.limit_source == "option");
    CHECK(far.loop_length_mm.value() == Approx(8.0));
    CHECK_THAT(far.message, ContainsSubstring("4.0 mm along the copper with 1 layer change, on the other side of the board."));
    CHECK_THAT(far.message, ContainsSubstring("The limit comes from --converter-input-cap-mm."));
}

TEST_CASE("input capacitor: evidence that is not sufficient gives not known", "[converter_input_cap]") {
    // The kind of C1 is not known.
    const auto kind = only_loop({converter(), inductor(), near_cap("C1", 3, "10uF")}).input_capacitor;
    CHECK(kind.state == InputCapacitorState::NotKnown);
    CHECK(kind.code.empty());
    CHECK_THAT(kind.reason, ContainsSubstring("the kind of C1 is not known"));
    // A capacitor of any kind is far, thus the kind makes no difference.
    const auto far = only_loop({converter(), inductor(), near_cap("C1", 12, "10uF")}).input_capacitor;
    CHECK(far.state == InputCapacitorState::Warning);
    CHECK_THAT(far.message, ContainsSubstring("The nearest capacitor is C1 (kind not known), 12.0 mm"));

    // C1 is near, but the board has no copper between C1 and U1.
    const std::string open_cap = part("Capacitor_SMD:C_0805", "C1", "10uF X7R", {{"1", 17, 9, "Spare1", ""}, {"2", 17, 11, "GND", ""}});
    const auto open = only_loop({converter(), inductor(), open_cap}).input_capacitor;
    CHECK(open.state == InputCapacitorState::NotKnown);
    CHECK_THAT(open.reason, ContainsSubstring("no copper path goes from C1 to U1"));
    CHECK_FALSE(open.capacitor->path_mm);
    // A straight line longer than the limit is sufficient without copper.
    const std::string open_far = part("Capacitor_SMD:C_0805", "C1", "10uF X7R", {{"1", 8, 9, "Spare1", ""}, {"2", 8, 11, "GND", ""}});
    const auto line = only_loop({converter(), inductor(), open_far}).input_capacitor;
    CHECK(line.state == InputCapacitorState::Warning);
    CHECK_FALSE(line.loop_length_mm);
    CHECK_THAT(line.message, ContainsSubstring("12.0 mm in a straight line, without a copper path"));

    // A near ceramic capacitor returns to a different ground net.
    const std::string pgnd = part("Capacitor_SMD:C_0805", "C2", "10uF X7R", {{"1", 18, 9, "Spare1", ""}, {"2", 18, 7, "PGND", ""}});
    const auto other = only_loop({converter(), inductor(), near_cap("C1", 12, "10uF X7R"), pgnd}).input_capacitor;
    CHECK(other.state == InputCapacitorState::NotKnown);
    CHECK_THAT(other.reason, ContainsSubstring("C2 is near, but it returns to a different ground net"));
    // A ceramic capacitor to a net that is not a return does not count.
    const std::string boost_cap = part("Capacitor_SMD:C_0603", "C24", "100nF X7R", {{"1", 19, 9, "Spare1", ""}, {"2", 19, 8, "Spare2", ""}});
    CHECK(only_loop({converter(), inductor(), near_cap("C1", 12, "10uF X7R"), boost_cap}).input_capacitor.state ==
          InputCapacitorState::Warning);
}

TEST_CASE("input capacitor: no capacitor on the input", "[converter_input_cap]") {
    const auto r = only_loop({converter(), inductor(), kOutputCap, catch_diode()});
    CHECK(r.input_cap_ref.empty());
    CHECK(r.topology == "buck_external_diode");
    CHECK_FALSE(r.geometry_ok);
    CHECK_THAT(r.geometry_refusal_reason, ContainsSubstring("input capacitor(Spare1)"));
    CHECK(r.input_capacitor.state == InputCapacitorState::Warning);
    CHECK(r.input_capacitor.code == "converter-review.no-ceramic-input-capacitor");
    CHECK_FALSE(r.input_capacitor.capacitor);
    CHECK_THAT(r.input_capacitor.message, ContainsSubstring("These nets have no capacitor between them."));

    // A near ceramic capacitor that is not fitted does not count.
    std::string not_fitted = near_cap("C1", 3, "10uF X7R");
    not_fitted.replace(not_fitted.find("(at 0 0)"), 8, "(at 0 0) (attr smd dnp)");
    const auto dnp = only_loop({converter(), inductor(), not_fitted}).input_capacitor;
    CHECK(dnp.state == InputCapacitorState::Warning);
    CHECK(dnp.capacitors_found == 0);
}

TEST_CASE("input capacitor: a step-up stage and other stages are not a step-down input", "[converter_input_cap]") {
    // The anode of D1 is on the switching net and the inductor connects to the input (as with the LT1373).
    const std::string up_diode = part("Diode_SMD:D_SMA", "D1", "SS34", {{"2", 24, 10, "Net-(U1-SW)", "A"}, {"1", 24, 14, "VOUT", "K"}});
    const auto up = only_loop({converter("VIN", "SW", "VCC"), inductor("VCC"), up_diode,
                               part("Capacitor_SMD:C_0805", "C1", "10uF X7R", {{"1", 5, 9, "VCC", ""}, {"2", 5, 11, "GND", ""}})});
    // Assert topology, loop terminals, and input-capacitor state separately (plan item 1087).
    CHECK(up.topology == "boost_external_diode");
    CHECK(up.high_switch_ref == "D1");
    CHECK(up.low_switch_ref == "U1");
    CHECK(up.supply_net == "VOUT");
    CHECK(up.return_net == "GND");
    CHECK(up.input_capacitor.converter_ref == "U1");
    CHECK(up.input_capacitor.external_diode_ref == "D1");
    CHECK(up.input_capacitor.state == InputCapacitorState::NotChecked);
    CHECK_THAT(up.input_capacitor.reason, ContainsSubstring("step-up"));
    // The diode alone is sufficient evidence.
    const auto diode_only = only_loop({converter("VIN", "SW", "VCC"), inductor("X1"), up_diode,
                                       part("Capacitor_SMD:C_0805", "C1", "10uF X7R", {{"1", 5, 9, "VCC", ""}, {"2", 5, 11, "GND", ""}})});
    CHECK(diode_only.topology == "boost_external_diode");
    CHECK(diode_only.high_switch_ref == "D1");
    CHECK(diode_only.low_switch_ref == "U1");
    CHECK(diode_only.supply_net == "VOUT");
    CHECK(diode_only.input_capacitor.state == InputCapacitorState::NotChecked);
    CHECK_THAT(diode_only.input_capacitor.reason, ContainsSubstring("the anode of D1 is on the switching net"));
}

TEST_CASE("input capacitor: the input pin and not the name of a net selects the supply", "[converter_input_cap]") {
    // EN is on the rail +1V1, which has a capacitor. The input is an unnamed net (as with the TPS62162).
    const std::string u = part("Package_SO:SOIC-8", "U1", "CONV",
                               {{"2", 20, 9, "Net-(D2-K)", "VIN_2"}, {"7", 20, 10, "Net-(U1-SW)", "SW_7"},
                                {"1", 20, 11, "GND", "PGND_1"}, {"3", 22, 9, "+1V1", "EN_3"}});
    const std::string en_cap = part("Capacitor_SMD:C_0402", "C5", "1uF X5R", {{"1", 22, 8, "+1V1", ""}, {"2", 22, 7, "GND", ""}});
    const std::string in_cap = part("Capacitor_SMD:C_0805", "C1", "10uF X5R", {{"1", 8, 9, "Net-(D2-K)", ""}, {"2", 8, 11, "GND", ""}}) +
                               track(8, 9, 20, 9, "Net-(D2-K)") + track(8, 11, 20, 11, "GND");
    const auto r = only_loop({u, inductor("+3V3"), en_cap, in_cap});
    CHECK(r.supply_net == "Net-(D2-K)");
    CHECK(r.input_cap_ref == "C1");
    CHECK(r.input_capacitor.state == InputCapacitorState::Warning);
    CHECK(r.input_capacitor.input_pad == "2");
    CHECK(r.input_capacitor.capacitor->path_mm.value() == Approx(12.0));

    // An enable pin on the input net is nearer to the capacitor, but it is not the input.
    const std::string u2 = part("Package_SO:SOIC-8", "U1", "CONV",
                                {{"4", 13, 9, "Spare1", "AVIN"}, {"2", 20, 9, "Spare1", "PVIN"}, {"7", 20, 10, "Net-(U1-SW)", "SW"},
                                 {"1", 20, 11, "GND", "GND"}, {"3", 14, 9, "Spare1", "EN"}});
    const auto en = only_loop({u2, inductor(), near_cap("C1", 8, "10uF X7R")}).input_capacitor;
    CHECK(en.input_pad == "2");
    CHECK(en.capacitor->path_mm.value() == Approx(8.0));

    CHECK(kr::converter_input_pin_rank("PVIN2", "4") == 3);
    CHECK(kr::converter_input_pin_rank("Vin_3", "3") == 2);
    CHECK(kr::converter_input_pin_rank("VCC", "1") == 1);
    CHECK(kr::converter_input_pin_rank("IN+", "1") == 0);
    CHECK(kr::converter_input_pin_rank("+IN", "1") == 0);
    CHECK(kr::converter_input_pin_rank("EN/VIN", "1") == 0);
    CHECK(kr::converter_input_pin_rank("SW", "1") == 0);
}

TEST_CASE("input capacitor: a diode without a known polarity is not in the loop", "[converter_input_cap]") {
    const auto r = only_loop({converter(), inductor(), catch_diode("", ""), near_cap("C1", 3, "10uF X7R")});
    CHECK(r.topology == "buck_monolithic");
    CHECK(r.low_switch_ref == "U1");
    CHECK_THAT(r.low_switch_evidence, ContainsSubstring("the polarity of D1 is not known"));
    // The two pins do not agree.
    CHECK(only_loop({converter(), inductor(), catch_diode("K", "K"), near_cap("C1", 3, "10uF X7R")}).topology == "buck_monolithic");
    // The diode returns to a net on which the input has no capacitor.
    const std::string d = part("Diode_SMD:D_SMA", "D1", "SS34", {{"K", 24, 10, "Net-(U1-SW)", ""}, {"A", 24, 14, "PGND", ""}});
    const auto other = only_loop({converter(), inductor(), d, near_cap("C1", 3, "10uF X7R")});
    CHECK(other.low_switch_ref == "U1");
    CHECK_THAT(other.low_switch_evidence, ContainsSubstring("D1 returns to PGND"));
}

TEST_CASE("input capacitor: boards without pin functions", "[converter_input_cap]") {
    const auto cap = [](const std::string& net) {
        return part("Capacitor_SMD:C_0805", "C1", "10uF X7R", {{"1", 8, 9, net, ""}, {"2", 8, 11, "GND", ""}});
    };
    // +5V is the only supply that the part can have.
    const auto one = only_loop({converter("", "", "+5V", "TLV62569DBV"), inductor("+3V3"), cap("+5V")});
    CHECK(one.input_capacitor.state == InputCapacitorState::Warning);
    // Without a pin function and without a known type, U1 is not a converter.
    CHECK(audit({converter("", "", "+5V"), inductor("+3V3"), cap("+5V")}).loops.empty());
    // The part also touches its output net, thus the input is not known.
    const std::string u = part("Package_SO:SOIC-8", "U1", "TLV62569DBV",
                               {{"1", 20, 9, "+5V", ""}, {"2", 20, 10, "Net-(U1-SW)", ""}, {"3", 20, 11, "GND", ""}, {"4", 22, 9, "+3V3", ""}});
    const auto two = only_loop({u, inductor("+3V3"), cap("+5V")});
    CHECK(two.input_capacitor.state == InputCapacitorState::NotKnown);
    CHECK_THAT(two.input_capacitor.reason, ContainsSubstring("+3V3 can also be the input"));
    // Pin functions are present, but no function names an input.
    const auto odd = only_loop({converter("X1", "SW", "+5V"), inductor("+3V3"), cap("+5V")});
    CHECK(odd.input_capacitor.state == InputCapacitorState::NotKnown);
    CHECK_THAT(odd.input_capacitor.reason, ContainsSubstring("no pin function on the supply net names an input"));
}

TEST_CASE("input capacitor: the option and the declared loop set the limit", "[converter_input_cap]") {
    const std::vector<std::string> items = {converter(), inductor(), catch_diode(), diode_cap("C1", 12, "10uF X7R", "Capacitor_SMD:C_0805")};
    kr::CommutationLoopAuditOptions opt;
    opt.input_cap_max_mm = 0.0;
    const auto off = audit(items, opt);
    CHECK(off.input_capacitor_findings == 0);
    CHECK(off.loops.at(0).input_capacitor.state == InputCapacitorState::NotChecked);
    opt.input_cap_max_mm = 12.5;
    CHECK(audit(items, opt).loops.at(0).input_capacitor.state == InputCapacitorState::Pass);

    // The declaration has priority over the option. It names no diode, and it replaces the inferred loop.
    opt.declared_loops = kr::parse_commutation_loops_json(R"([{"name": "main", "topology": "buck_monolithic",
        "input_cap_ref": "C1", "high_switch_ref": "U1", "supply_net": "Spare1", "return_net": "GND",
        "input_cap_max_mm": 3.5, "input_cap_rule": "Example datasheet, page 4."}])");
    const auto rep = audit(items, opt);
    REQUIRE(rep.loops.size() == 1);
    CHECK(rep.input_capacitor_findings == 1);
    const auto& ic = rep.loops[0].input_capacitor;
    CHECK(ic.limit_source == "user");
    CHECK(ic.limit_mm == Approx(3.5));
    CHECK_THAT(ic.message, ContainsSubstring("Rule: Example datasheet, page 4. The limit comes from the declared loop."));

    // A declared step-up stage has no check unless the user gives a limit.
    opt.declared_loops[0].topology = "boost_monolithic";
    opt.declared_loops[0].input_cap_max_mm.reset();
    CHECK(audit(items, opt).loops.at(0).input_capacitor.state == InputCapacitorState::NotChecked);
    // A wrong declaration is not known.
    opt.declared_loops[0].topology = "buck_monolithic";
    opt.declared_loops[0].high_switch_ref = opt.declared_loops[0].low_switch_ref = "U99";
    opt.auto_infer_loops = false;
    CHECK(audit(items, opt).loops.at(0).input_capacitor.state == InputCapacitorState::NotKnown);

    CHECK_THROWS_AS(kr::parse_commutation_loops_json(R"([{"input_cap_ref":"C1","high_switch_ref":"U1","supply_net":"V","return_net":"G","input_cap_max_mm":0}])"),
                    std::invalid_argument);
}

TEST_CASE("input capacitor: the kind of a capacitor", "[converter_input_cap]") {
    const auto kind = [](const std::string& value, const std::string& lib, const std::string& f1 = "") {
        kr::KiCadFootprint fp;
        fp.value = value;
        fp.library_id = lib;
        fp.pads.resize(1);
        fp.pads[0].pad_number = "1";
        fp.pads[0].pin_function = f1;
        return kr::classify_capacitor_kind(fp);
    };
    const std::string chip = "Capacitor_SMD:C_0805";
    CHECK(kind("22uF/10V/20%/X5R", chip) == CapacitorKind::Ceramic);
    CHECK(kind("100n c0g", chip) == CapacitorKind::Ceramic);
    CHECK(kind("100n", "Capacitor_THT:C_Disc_D5.0mm") == CapacitorKind::Ceramic);
    CHECK(kind("100n", "My:MLCC_0805") == CapacitorKind::Ceramic);
    CHECK(kind("15uF/100V", "OLIMEX_RCLC-FP:CPOL-RM2.5mm") == CapacitorKind::Electrolytic);
    CHECK(kind("47uF", kElectrolytic) == CapacitorKind::Electrolytic);
    CHECK(kind("47uF", "Capacitor_Tantalum_SMD:X") == CapacitorKind::Electrolytic);
    CHECK(kind("47uF polymer", chip) == CapacitorKind::Electrolytic);
    CHECK(kind("47uF", chip, "+") == CapacitorKind::Electrolytic);
    CHECK(kind("47uF", chip, "-_1") == CapacitorKind::Electrolytic);
    // A chip footprint can also hold a tantalum or a polymer capacitor. A size or a value is not evidence.
    CHECK(kind("22uF", chip) == CapacitorKind::NotKnown);
    CHECK(kind("100nF", "Capacitor_SMD:C_1206") == CapacitorKind::NotKnown);
    CHECK(kind("X7R 10uF", kElectrolytic) == CapacitorKind::NotKnown);
    CHECK(kind("BX7RQ", chip) == CapacitorKind::NotKnown);
    CHECK(std::string(kr::capacitor_kind_str(CapacitorKind::NotKnown)) == "not_known");

    CHECK(kr::is_capacitor_part("C12", ""));
    CHECK(kr::is_capacitor_part("EC1", "Capacitor_THT:CP_Radial_D6.3mm_P2.50mm"));
    CHECK_FALSE(kr::is_capacitor_part("CN1", "Connector:X"));
    CHECK_FALSE(kr::is_capacitor_part("U1", "Capacitor_SMD:C_0805"));
}

TEST_CASE("input capacitor: the report shows the finding and the loop, and the exit code does not change", "[converter_input_cap]") {
    namespace fs = std::filesystem;
    const fs::path dir = fs::temp_directory_path() / ("kr_test_converter_input_cap_" + std::to_string(std::random_device{}()));
    fs::create_directories(dir);
    std::vector<std::string> items = {converter(), inductor(), kOutputCap, catch_diode(),
                                      diode_cap("C1", 4, "47uF", kElectrolytic), diode_cap("C2", 9, "1uF X7R", "Capacitor_SMD:C_0805")};
    const auto run = [&](const std::string& name, const std::vector<std::string>& parts, const std::vector<std::string>& extra) {
        std::ofstream(dir / (name + ".kicad_pcb")) << board_text(parts);
        std::vector<std::string> args = {"--pcb-in", (dir / (name + ".kicad_pcb")).string(), "--audit-json",
                                         (dir / (name + ".json")).string(), "--report-html", (dir / (name + ".html")).string()};
        args.insert(args.end(), extra.begin(), extra.end());
        std::ostringstream out, err;
        const int rc = kr::run_cli(args, out, err);
        INFO(err.str());
        return std::pair<int, std::string>{rc, out.str()};
    };
    const auto on = run("on", items, {"--threads", "1"});
    const auto off = run("off", items, {"--converter-input-cap-mm", "0"});
    CHECK(on.first == off.first);
    CHECK_THAT(on.second, ContainsSubstring("converter_input_capacitor_findings=1"));
    CHECK(off.second.find("converter_input_capacitor_findings") == std::string::npos);

    const std::string json = read_all(dir / "on.json");
    CHECK_THAT(json, ContainsSubstring("\"rule_id\":\"converter-review.input-capacitor-too-far\""));
    CHECK_THAT(json, ContainsSubstring("\"external_diode_ref\":\"D1\""));
    CHECK_THAT(json, ContainsSubstring("\"input_capacitor_findings\": 1"));
    CHECK(read_all(dir / "off.json").find("converter-review.") == std::string::npos);

    // The measured loop goes through C1 and the finding is about C2, thus the report has two figures.
    const std::string html = read_all(dir / "on.html");
    CHECK_THAT(html, ContainsSubstring("Input Capacitors of Step-Down Converters"));
    CHECK_THAT(html, ContainsSubstring("Loop on the board: U1, D1, C1 (16.0 mm of copper)"));
    CHECK_THAT(html, ContainsSubstring("open><summary>Loop on the board: U1, D1, C2 (26.0 mm of copper)"));
    CHECK_THAT(html, ContainsSubstring("data-view=\"board\""));
    CHECK_THAT(html, ContainsSubstring("data-view=\"detail\""));
    // The supply track of the C2 loop, from (11,9) to (20,9).
    CHECK_THAT(html, ContainsSubstring("x1=\"11.000\" y1=\"9.000\""));

    // The order of the parts and the number of threads make no difference to the check.
    const auto audit_text = [](const std::vector<std::string>& parts) {
        return kr::format_commutation_loop_audit_json(audit(parts), 0);
    };
    const std::string first = audit_text(items);
    std::sort(items.begin(), items.end());
    do {
        REQUIRE(audit_text(items) == first);
    } while (std::next_permutation(items.begin(), items.end()));
    run("threads", {converter(), inductor(), kOutputCap, catch_diode(), diode_cap("C1", 4, "47uF", kElectrolytic),
                    diode_cap("C2", 9, "1uF X7R", "Capacitor_SMD:C_0805")}, {"--threads", "4"});
    const std::string threads = read_all(dir / "threads.json");
    const auto section = [](const std::string& s) {
        const auto a = s.find("\"commutation_loop_audit\"");
        return s.substr(a, s.find("\n  }", a) - a);
    };
    CHECK(section(threads) == section(json));

    // A converter without an input capacitor has a finding without a measurement.
    run("none", {converter(), inductor(), kOutputCap}, {});
    CHECK_THAT(read_all(dir / "none.json"), ContainsSubstring("\"no_input_capacitor\""));

    // The option has the same effect when the audit follows a routing run.
    krtest::BoardSpec spec;
    spec.comps = {{"THT2", "R1", 5000, -5000}, {"THT2", "R2", 15000, -5000}};
    spec.nets = {{"A", {"R1-2", "R2-1"}}};
    std::ofstream(dir / "route.dsn") << krtest::make_dsn(spec);
    std::vector<std::string> routed = items;
    for (const auto& [ref, x] : {std::pair<std::string, int>{"R1", 5}, {"R2", 15}}) {
        const std::string left = ref == "R1" ? "" : "A", right = ref == "R1" ? "A" : "";
        routed.push_back("  (footprint \"Test:THT2\" (layer \"F.Cu\") (at " + std::to_string(x) + " 5) (property \"Reference\" \"" + ref +
                         "\")\n    (pad \"1\" thru_hole circle (at -2.54 0) (size 1.6 1.6) (drill 0.8) (layers \"*.Cu\") (net \"" + left +
                         "\"))\n    (pad \"2\" thru_hole circle (at 2.54 0) (size 1.6 1.6) (drill 0.8) (layers \"*.Cu\") (net \"" + right + "\")))\n");
    }
    const std::vector<std::string> route = {"--input", (dir / "route.dsn").string(), "--output", (dir / "route.ses").string()};
    CHECK_THAT(run("route", routed, route).second, ContainsSubstring("converter_input_capacitor_findings=1"));
    std::vector<std::string> route_off = route;
    route_off.insert(route_off.end(), {"--converter-input-cap-mm", "0"});
    const auto quiet = run("route_off", routed, route_off).second;
    CHECK_THAT(quiet, ContainsSubstring("commutation_loops=1"));
    CHECK(quiet.find("converter_input_capacitor_findings") == std::string::npos);

    // A value outside of the range is a usage error.
    CHECK(run("bad", items, {"--converter-input-cap-mm", "-1"}).first != on.first);
    fs::remove_all(dir);
}

namespace {

// A second diode, 2 mm from the switching pin. A capacitor at a distance of `d` mm in `diode_cap` gives
// a loop of d + 4 + 4 + d mm with a diode at x = 24, and d + 2 + 2 + d mm with a diode at x = 22.
std::string diode(const std::string& ref, double x, const std::string& value, const std::string& other = "GND",
                  const std::string& k = "K", const std::string& a = "A") {
    return part("Diode_SMD:D_SMA", ref, value, {{"1", x, 10, "Net-(U1-SW)", k}, {"2", x, 14, other, a}});
}
std::string cap_on(const std::string& ref, double x, const std::string& net, double y = 9, double y_gnd = 11) {
    return part("Capacitor_SMD:C_0805", ref, "10uF X7R", {{"1", x, y, net, ""}, {"2", x, y_gnd, "GND", ""}});
}
// A step-up converter with a filter in its input: the inductor is on +3V3 and the input pin is on VFILT.
std::string filtered_step_up(const std::string& out_fn) {
    return part("Package_SO:SOIC-8", "U1", "TPS61088",
                {{"1", 20, 9, "VFILT", "VIN"}, {"2", 20, 10, "Net-(U1-SW)", "SW"}, {"3", 20, 11, "GND", "GND"},
                 {"4", 22, 9, "+12V", out_fn}}) +
           inductor("+3V3") + cap_on("C1", 8, "VFILT") + track(8, 9, 20, 9, "VFILT") + track(8, 11, 20, 11, "GND");
}

}  // namespace

TEST_CASE("input capacitor: a diode that is not a rectifier is not in the loop", "[converter_input_cap]") {
    const auto plain = only_loop({converter(), inductor(), near_cap("C1", 3, "10uF X7R")});
    REQUIRE(plain.geometry_ok);
    for (const std::string value : {"SMBJ24A", "SMAJ58A", "SMAJ58A/SMA", "BZT52C24", "1N4746A", "MMSZ5242B", "TVS 24V", "Zener 24V", "LED red"}) {
        INFO(value);
        const auto r = only_loop({converter(), inductor(), diode("D1", 24, value), track(20, 11, 20, 14, "GND"), near_cap("C1", 3, "10uF X7R")});
        CHECK(r.topology == "buck_monolithic");
        CHECK(r.low_switch_ref == "U1");
        CHECK(r.total_copper_path_length_mm == Approx(6.0));
        CHECK(r.planar_loop_area_mm2 == Approx(plain.planar_loop_area_mm2));
        CHECK_THAT(r.low_switch_evidence, ContainsSubstring("D1 is a TVS diode, a Zener diode or an LED, thus it is not in the loop"));
        CHECK(r.input_capacitor.state == InputCapacitorState::Pass);
        CHECK(r.input_capacitor.external_diode_ref.empty());
    }
    // The lists of part numbers are not complete, thus a type that no list contains is not evidence.
    for (const std::string value : {"XY1234", "D", "", "SSOP", "1N9999", "B72500", "Schottky TVS"}) {
        INFO(value);
        for (const double d : {3.0, 12.0}) {
            const auto r = only_loop({converter(), inductor(), diode("D1", 24, value), track(20, 11, 20, 14, "GND"), near_cap("C1", d, "10uF X7R")});
            CHECK(r.topology == "buck_monolithic");
            CHECK(r.total_copper_path_length_mm == Approx(2 * d));
            CHECK_THAT(r.low_switch_evidence, ContainsSubstring("the type of D1 is not known, thus it is not in the loop"));
            CHECK(r.input_capacitor.state == InputCapacitorState::NotKnown);
            CHECK_THAT(r.input_capacitor.reason, ContainsSubstring("the type of D1 is not known"));
        }
    }
    for (const std::string value : {"SS34", "SS510/100V/5A", "B340A", "B5819W", "MBRS340", "1N5819", "1N4007", "STPS3L60", "SK34", "Schottky 3A"}) {
        INFO(value);
        const auto r = only_loop({converter(), inductor(), diode("D1", 24, value), track(20, 11, 20, 14, "GND"), diode_cap("C1", 3, "10uF X7R", "Capacitor_SMD:C_0805")});
        CHECK(r.topology == "buck_external_diode");
        CHECK(r.low_switch_ref == "D1");
        CHECK(r.input_capacitor.state == InputCapacitorState::Pass);
    }
    // A diode that is not fitted is not on the board.
    std::string not_fitted = catch_diode();
    not_fitted.replace(not_fitted.find("(at 0 0)"), 8, "(at 0 0) (attr smd dnp)");
    const auto dnp = only_loop({converter(), inductor(), not_fitted, near_cap("C1", 3, "10uF X7R")});
    CHECK(dnp.low_switch_ref == "U1");
    CHECK(dnp.low_switch_evidence.empty());
    CHECK(dnp.input_capacitor.state == InputCapacitorState::Pass);
}

TEST_CASE("input capacitor: more than one diode on the switching net", "[converter_input_cap]") {
    const std::string cap = diode_cap("C1", 10, "10uF X7R", "Capacitor_SMD:C_0805");
    const std::string gnd = track(20, 11, 20, 14, "GND");
    // The rectifier is the catch diode in each order of the names. D1 is 4 mm and D2 is 2 mm from the pin.
    for (const std::string clamp : {"SMAJ58A", "TVS", "XY1234"}) {
        INFO(clamp);
        const auto second = only_loop({converter(), inductor(), diode("D1", 24, clamp), diode("D2", 22, "SS34"), gnd, cap});
        CHECK(second.low_switch_ref == "D2");
        CHECK(second.total_copper_path_length_mm == Approx(24.0));
        CHECK_THAT(second.low_switch_evidence, ContainsSubstring("D2 has its cathode on Net-(U1-SW)"));
        CHECK_THAT(second.low_switch_evidence, ContainsSubstring("D1"));
        CHECK_THAT(second.low_switch_evidence, ContainsSubstring("thus it is not in the loop"));
        CHECK_THAT(second.input_capacitor.message, ContainsSubstring("The loop of C1, U1 and D2 has 24.0 mm of copper."));
        const auto first = only_loop({converter(), inductor(), diode("D1", 24, "SS34"), diode("D2", 22, clamp), gnd, cap});
        CHECK(first.low_switch_ref == "D1");
        CHECK_THAT(first.input_capacitor.message, ContainsSubstring("The loop of C1, U1 and D1 has 28.0 mm of copper."));
    }
    // Two rectifiers: the correct one is not known.
    const auto two = only_loop({converter(), inductor(), diode("D1", 24, "SS34"), diode("D2", 22, "SS34"), gnd, near_cap("C1", 3, "10uF X7R")});
    CHECK(two.topology == "buck_monolithic");
    CHECK_THAT(two.low_switch_evidence, ContainsSubstring("more than one diode can be the catch diode: D1 D2"));
    CHECK(two.input_capacitor.state == InputCapacitorState::NotKnown);
    // The catch diode is clear, but a second diode can take energy to an output.
    const auto output = only_loop({converter(), inductor(), diode("D1", 24, "SS34"), diode("D2", 22, "SS34", "+12V", "", ""), gnd, cap});
    CHECK(output.low_switch_ref == "D1");
    CHECK(output.input_capacitor.state == InputCapacitorState::NotKnown);
    CHECK_THAT(output.input_capacitor.reason, ContainsSubstring("the polarity of D2 is not known"));
    // A dual diode in series between the ground and the input is not a catch diode of a known type.
    const std::string dual = part("Package_TO_SOT_SMD:SOT-23", "D1", "SS34",
                                  {{"3", 24, 10, "Net-(U1-SW)", "K"}, {"1", 24, 14, "GND", "A"}, {"2", 24, 7, "Spare1", "K"}});
    const auto series = only_loop({converter(), inductor(), dual, near_cap("C1", 3, "10uF X7R")});
    CHECK(series.low_switch_ref == "U1");
    CHECK(series.input_capacitor.state == InputCapacitorState::NotKnown);
    CHECK_THAT(series.input_capacitor.reason, ContainsSubstring("D1 connects the switching net to more than one net"));
    // The capacitor is near, but the catch diode returns to a net on which the input has no capacitor.
    const auto other = only_loop({converter(), inductor(), diode("D1", 24, "SS34", "PGND"), near_cap("C1", 3, "10uF X7R")});
    CHECK(other.input_capacitor.state == InputCapacitorState::NotKnown);
    CHECK_THAT(other.input_capacitor.reason, ContainsSubstring("D1 returns to PGND"));
}

TEST_CASE("input capacitor: an inverting stage is not a step-down stage", "[converter_input_cap]") {
    const std::string cap = cap_on("C1", 8, "+12V") + track(8, 9, 20, 9, "+12V") + track(8, 11, 20, 11, "GND");
    for (const std::string& d : {diode("D1", 24, "SS34", "-5V"), diode("D1", 24, "SS34", "-5V", "", ""), std::string()}) {
        const auto loop = only_loop({converter("VIN", "SW", "+12V"), inductor("GND"), d, cap});
        CHECK(loop.topology == "inverting");
        const auto& r = loop.input_capacitor;
        CHECK(r.state == InputCapacitorState::NotChecked);
        CHECK(r.code.empty());
        CHECK_THAT(r.reason, ContainsSubstring("the inductor connects to the ground net GND, thus this is an inverting stage"));
    }
    // The inductor is not on the ground net, but the anode of the diode is on a negative supply.
    const auto odd = only_loop({converter("VIN", "SW", "+12V"), inductor("X1"), diode("D1", 24, "SS34", "-5V"), cap}).input_capacitor;
    CHECK(odd.state == InputCapacitorState::NotKnown);
    CHECK_THAT(odd.reason, ContainsSubstring("the anode of D1 is on -5V"));
}

TEST_CASE("input capacitor: a step-up stage with a filter in its input", "[converter_input_cap]") {
    // A synchronous stage has no diode, but it has an output pin.
    const auto sync_loop = only_loop({filtered_step_up("VOUT"), cap_on("C2", 23, "+12V", 7, 5)});
    CHECK(sync_loop.topology == "boost_monolithic");
    CHECK(sync_loop.supply_net == "+12V");
    CHECK(sync_loop.input_cap_ref == "C2");
    const auto& sync = sync_loop.input_capacitor;
    CHECK(sync.state == InputCapacitorState::NotChecked);
    CHECK_THAT(sync.reason, ContainsSubstring("the output pin 4 of U1 is on +12V, but the inductor is not"));
    // The pin has an unusual name.
    const auto odd = only_loop({filtered_step_up("PWR"), cap_on("C2", 23, "+12V", 7, 5)}).input_capacitor;
    CHECK(odd.state == InputCapacitorState::NotKnown);
    CHECK_THAT(odd.reason, ContainsSubstring("pin 4 of U1 on +12V can be an output"));
    // Without an output pin, the energy goes through a diode without polarity data or through a transistor.
    const auto no_polarity = only_loop({filtered_step_up("EN"), diode("D1", 24, "SS34", "+12V", "", "")}).input_capacitor;
    CHECK(no_polarity.state == InputCapacitorState::NotKnown);
    CHECK_THAT(no_polarity.reason, ContainsSubstring("the polarity of D1 is not known"));
    const std::string q = part("Package_TO_SOT_SMD:SOT-23", "Q1", "X", {{"1", 24, 10, "Net-(U1-SW)", "S"}, {"2", 24, 7, "+12V", "D"}});
    const auto transistor = only_loop({filtered_step_up("EN"), q}).input_capacitor;
    CHECK(transistor.state == InputCapacitorState::NotKnown);
    CHECK_THAT(transistor.reason, ContainsSubstring("the function of Q1 on the switching net is not known"));
    // The inductor on the supply net is sufficient evidence, without a diode and without an output pin.
    const auto direct_loop = only_loop({converter("VIN", "SW", "+3V3"), inductor("+3V3"), cap_on("C1", 8, "+3V3")});
    CHECK(direct_loop.topology == "boost_monolithic");
    const auto& direct = direct_loop.input_capacitor;
    CHECK(direct.state == InputCapacitorState::NotChecked);
    CHECK_THAT(direct.reason, ContainsSubstring("the inductor connects to the supply net"));

    // Control: an output pin on the net of the inductor belongs to a step-down stage.
    const std::string down = part("Package_SO:SOIC-8", "U1", "TPS62160",
                                  {{"1", 20, 9, "Spare1", "VIN"}, {"2", 20, 10, "Net-(U1-SW)", "SW"}, {"3", 20, 11, "GND", "GND"},
                                   {"4", 22, 9, "+5V", "VOUT"}, {"5", 22, 10, "+1V8", "EN"}});
    CHECK(only_loop({down, inductor(), cap_on("C2", 23, "+1V8", 7, 5), near_cap("C1", 3, "10uF X7R")}).input_capacitor.state ==
          InputCapacitorState::Pass);
    CHECK(only_loop({down, inductor(), near_cap("C1", 12, "10uF X7R")}).input_capacitor.state == InputCapacitorState::Warning);
}

TEST_CASE("input capacitor: a stage with external transistors", "[converter_input_cap]") {
    const std::string high = part("Package_TO_SOT_SMD:SOT-223", "Q1", "NMOS", {{"1", 20, 9, "+12V", "D"}, {"2", 20, 10, "Net-(U1-SW)", "S"}});
    const std::string cap = cap_on("C1", 17, "+12V") + track(17, 9, 20, 9, "+12V") + track(17, 11, 20, 11, "GND");
    // A step-down stage and a step-up stage can have the same two transistors.
    const std::string low = part("Package_TO_SOT_SMD:SOT-223", "Q2", "NMOS", {{"1", 20.5, 10, "Net-(U1-SW)", "D"}, {"2", 20, 11, "GND", "S"}});
    const auto two = only_loop({high, low, inductor(), cap});
    CHECK(two.topology == "buck_discrete");
    CHECK(two.input_capacitor.state == InputCapacitorState::NotKnown);
    // A catch diode shows the step-down stage. The clamp D1 is not the low switch.
    const auto down = only_loop({high, diode("D1", 24, "SMAJ58A"), diode("D2", 22, "SS34"), inductor(), cap, track(20, 11, 20, 14, "GND"), track(20, 14, 24, 14, "GND")});
    CHECK(down.low_switch_ref == "D2");
    CHECK(down.input_capacitor.state == InputCapacitorState::Pass);
}

TEST_CASE("input capacitor: a converter with two inputs", "[converter_input_cap]") {
    // Stage 1 has its pins at x = 20, and stage 2 at x = 34.
    const auto dual = [](const std::string& in1, const std::string& in2, const std::string& value = "TPS62420") {
        return part("Package_SO:SOIC-8", "U1", value,
                    {{"1", 20, 9, in1, "PVIN1"}, {"2", 20, 10, "Net-(U1-SW1)", "SW1"}, {"3", 20, 11, "GND", "PGND1"},
                     {"4", 34, 9, in2, "PVIN2"}, {"5", 34, 10, "Net-(U1-SW2)", "SW2"}, {"6", 34, 11, "GND", "PGND2"}}) +
               part("Inductor_SMD:L_6.3x6.3", "L1", "10uH", {{"1", 20, 16, "Net-(U1-SW1)", ""}, {"2", 20, 20, "+3V3", ""}}) +
               part("Inductor_SMD:L_6.3x6.3", "L2", "10uH", {{"1", 34, 16, "Net-(U1-SW2)", ""}, {"2", 34, 20, "+1V8", ""}});
    };
    const auto left = [](const std::string& net) {  // 2 mm from pin 1
        return cap_on("C1", 18, net) + track(18, 9, 20, 9, net) + track(18, 11, 20, 11, "GND");
    };
    const auto right = [](const std::string& net) {  // 12 mm from pin 4
        return cap_on("C2", 46, net) + track(46, 9, 34, 9, net) + track(46, 11, 34, 11, "GND");
    };
    const auto two_results = [](const std::vector<std::string>& items) {
        const auto rep = audit(items);
        REQUIRE(rep.loops.size() == 2);
        CHECK(rep.loops[0].switch_net == "Net-(U1-SW1)");
        CHECK(rep.loops[1].switch_net == "Net-(U1-SW2)");
        CHECK(rep.input_capacitor_findings == 1);
        const auto& a = rep.loops[0].input_capacitor;
        const auto& b = rep.loops[1].input_capacitor;
        CHECK(a.state == InputCapacitorState::Pass);
        CHECK(a.input_pad == "1");
        CHECK(a.capacitor->reference == "C1");
        CHECK(b.state == InputCapacitorState::Warning);
        CHECK(b.input_pad == "4");
        CHECK(b.capacitor->reference == "C2");
        CHECK(b.capacitor->path_mm.value() == Approx(12.0));
        CHECK(b.loop_length_mm.value() == Approx(24.0));
    };
    two_results({dual("+12V", "+5V"), left("+12V"), right("+5V")});
    // The two stages use one supply net. The loop of the second stage starts at its own pin.
    two_results({dual("+12V", "+12V"), left("+12V"), right("+12V")});
    // Nets with ordinary names.
    two_results({dual("Spare1", "Spare2"), left("Spare1"), right("Spare2")});
    // One capacitor near pin 1 for the two stages. Its path to the second stage is 2 + 14 mm.
    const auto one_cap = audit({dual("+12V", "+12V"), left("+12V"), track(20, 9, 34, 9, "+12V"), track(20, 11, 34, 11, "GND")});
    REQUIRE(one_cap.loops.size() == 2);
    CHECK(one_cap.loops[0].input_capacitor.state == InputCapacitorState::Pass);
    CHECK(one_cap.loops[1].forward_path_length_mm == Approx(16.0));
    CHECK(one_cap.loops[1].input_capacitor.state == InputCapacitorState::Warning);
    // The second stage has two input pads. No pad of the first stage is its input.
    std::string two_pads = dual("+12V", "+12V");
    two_pads.insert(two_pads.find("\n  )\n") + 1,
                    "    (pad \"7\" smd rect (at 35 9) (size 0.4 0.4) (layers \"F.Cu\") (net \"+12V\") (pinfunction \"PVIN2\"))\n");
    const auto pads = audit({two_pads, left("+12V"), track(20, 9, 34, 9, "+12V"), track(34, 9, 35, 9, "+12V"), track(20, 11, 34, 11, "GND")});
    REQUIRE(pads.loops.size() == 2);
    CHECK(pads.loops[1].forward_path_length_mm == Approx(16.0));
    CHECK(pads.loops[1].input_capacitor.state == InputCapacitorState::Warning);
    CHECK(pads.loops[1].input_capacitor.input_pad == "4");
    CHECK(pads.loops[1].input_capacitor.capacitor->path_mm.value() == Approx(16.0));
    // The switching pins have numbers, but the one input pin has none. It is the input of the two stages.
    std::string shared = dual("+12V", "X9");
    shared.replace(shared.find("PVIN1"), 5, "PVIN");
    shared.replace(shared.find("PVIN2"), 5, "NC");
    const auto common = audit({shared, left("+12V")});
    REQUIRE(common.loops.size() == 2);
    CHECK(common.loops[1].input_capacitor.state == InputCapacitorState::Pass);
    // The second stage has no input pin with its number.
    std::string missing = dual("+12V", "X9");
    missing.replace(missing.find("PVIN2"), 5, "NC");
    const auto no_pin = audit({missing, left("+12V")});
    REQUIRE(no_pin.loops.size() == 2);
    CHECK(no_pin.loops[0].input_capacitor.state == InputCapacitorState::Pass);
    CHECK(no_pin.loops[1].input_capacitor.state == InputCapacitorState::NotKnown);
    CHECK_THAT(no_pin.loops[1].input_capacitor.reason, ContainsSubstring("no input pin of U1 has the number of its switching pin"));

    // One stage with two input pins. PVIN2 is 11 mm from PVIN1.
    const auto single = [](const std::string& in1, const std::string& in2) {
        return part("Package_SO:SOIC-8", "U1", "TPS62420",
                    {{"1", 20, 9, in1, "PVIN1"}, {"2", 20, 10, "Net-(U1-SW)", "SW"}, {"3", 20, 11, "GND", "GND"}, {"4", 31, 9, in2, "PVIN2"}}) +
               inductor("+3V3");
    };
    for (const auto& [a, b] : {std::pair<std::string, std::string>{"Spare1", "+12V"}, {"+12V", "Spare1"}, {"Spare1", "Spare2"}, {"+12V", "+5V"}}) {
        INFO(a << " " << b);
        const auto r = only_loop({single(a, b), left(a), cap_on("C2", 43, b) + track(43, 9, 31, 9, b)}).input_capacitor;
        CHECK(r.state == InputCapacitorState::NotKnown);
        CHECK_THAT(r.reason, ContainsSubstring("the input pins of U1 are on different nets:"));
        CHECK_THAT(r.reason, ContainsSubstring(a));
        CHECK_THAT(r.reason, ContainsSubstring(b));
    }
    // A stage does not disappear if its input nets have no capacitor.
    CHECK(only_loop({single("Spare1", "+12V")}).input_capacitor.state == InputCapacitorState::NotKnown);
    const auto near_one = only_loop({single("+12V", "+12V"), left("+12V"), track(20, 9, 31, 9, "+12V")}).input_capacitor;
    CHECK(near_one.state == InputCapacitorState::NotKnown);
    CHECK_THAT(near_one.reason, ContainsSubstring("C1 is near one input pin of U1, but pad 4 has no ceramic capacitor within 5.0 mm"));
    const auto near_two = only_loop({single("+12V", "+12V"), left("+12V"), track(20, 9, 31, 9, "+12V"), cap_on("C2", 33, "+12V"),
                                     track(33, 9, 31, 9, "+12V")}).input_capacitor;
    CHECK(near_two.state == InputCapacitorState::Pass);
    const auto far_two = only_loop({single("+12V", "+12V"), cap_on("C1", 8, "+12V"), track(8, 9, 31, 9, "+12V")}).input_capacitor;
    CHECK(far_two.state == InputCapacitorState::Warning);
}

TEST_CASE("input capacitor: declared loops and stages with the same parts", "[converter_input_cap]") {
    const std::string u = part("Package_SO:SOIC-8", "U1", "TPS62420",
                               {{"1", 20, 9, "Spare1", "VIN"}, {"2", 20, 10, "Net-(U1-SW)", "SW1"}, {"3", 20, 11, "GND", "GND"},
                                {"4", 22, 11, "Net-(U1-SW2)", "SW2"}});
    const std::string l2 = part("Inductor_SMD:L_6.3x6.3", "L2", "10uH", {{"1", 34, 16, "Net-(U1-SW2)", ""}, {"2", 34, 20, "+1V8", ""}});
    const std::vector<std::string> items = {u, inductor(), l2, near_cap("C1", 3, "10uF X7R")};
    CHECK(audit(items).loops.size() == 2);
    kr::CommutationLoopAuditOptions opt;
    opt.declared_loops = kr::parse_commutation_loops_json(
        R"json([{"input_cap_ref":"C1","high_switch_ref":"U1","supply_net":"Spare1","return_net":"GND","switch_net":"Net-(U1-SW)","topology":"buck_monolithic"}])json");
    // The declared loop replaces only its own stage.
    const auto one = audit(items, opt);
    REQUIRE(one.loops.size() == 2);
    CHECK(one.declared_loops_evaluated == 1);
    CHECK(one.loops[1].switch_net == "Net-(U1-SW2)");
    // Without a switching net, it replaces each stage with these parts and rails.
    opt.declared_loops[0].switch_net.clear();
    CHECK(audit(items, opt).loops.size() == 1);
}

TEST_CASE("input capacitor: capacitors that do not decide the result", "[converter_input_cap]") {
    const std::string far = near_cap("C1", 12, "10uF X7R");
    // The nearest capacitor has no copper path. The search continues to C3, 4 mm along the copper.
    const std::string open_cap = part("Capacitor_SMD:C_0805", "C2", "10uF X7R", {{"1", 20, 6, "Spare1", ""}, {"2", 20, 4, "GND", ""}});
    const std::string right = part("Capacitor_SMD:C_0805", "C3", "10uF X7R", {{"1", 24, 9, "Spare1", ""}, {"2", 24, 11, "GND", ""}}) +
                              track(24, 9, 20, 9, "Spare1") + track(24, 11, 20, 11, "GND");
    const auto next = only_loop({converter(), inductor(), open_cap, right}).input_capacitor;
    CHECK(next.state == InputCapacitorState::Pass);
    CHECK(next.capacitor->reference == "C3");
    // An electrolytic capacitor is never the necessary capacitor, thus it does not make the result not known.
    const std::string to_pgnd = part(kElectrolytic, "C2", "47uF", {{"1", 18, 9, "Spare1", ""}, {"2", 18, 7, "PGND", ""}});
    CHECK(only_loop({converter(), inductor(), far, to_pgnd}).input_capacitor.state == InputCapacitorState::Warning);
    const std::string no_path = part(kElectrolytic, "C2", "47uF", {{"1", 20, 6, "Spare1", ""}, {"2", 20, 4, "GND", ""}});
    const auto line = only_loop({converter(), inductor(), no_path}).input_capacitor;
    CHECK(line.state == InputCapacitorState::Warning);
    CHECK(line.code == "converter-review.no-ceramic-input-capacitor");
    CHECK_THAT(line.message, ContainsSubstring("3.0 mm in a straight line, without a copper path"));
    // A near capacitor array has more than two nets. A far array makes no difference.
    const auto array = [](double x) {
        return part("Capacitor_SMD:C_Array_Convex_4x0402", "CN1", "4x100nF X7R",
                    {{"1", x, 9, "Spare1", ""}, {"2", x, 8, "+5V", ""}, {"3", x, 7, "GND", ""}, {"4", x, 6, "GND", ""}});
    };
    const auto near_array = only_loop({converter(), inductor(), far, array(18)}).input_capacitor;
    CHECK(near_array.state == InputCapacitorState::NotKnown);
    CHECK_THAT(near_array.reason, ContainsSubstring("CN1 is near, but it has more than two nets"));
    CHECK(only_loop({converter(), inductor(), far, array(12)}).input_capacitor.state == InputCapacitorState::Warning);
    // The message shows that the distance is more than the limit.
    const auto edge = only_loop({converter(), inductor(), near_cap("C1", 5.001, "10uF X7R")}).input_capacitor;
    CHECK(edge.state == InputCapacitorState::Warning);
    CHECK_THAT(edge.message, ContainsSubstring("within 5.0 mm of its input"));
    CHECK_THAT(edge.message, ContainsSubstring("C1, 5.001 mm along the copper"));
}

TEST_CASE("input capacitor: names in the report and the severity of the finding", "[converter_input_cap]") {
    namespace fs = std::filesystem;
    const fs::path dir = fs::temp_directory_path() / ("kr_test_converter_input_cap_names_" + std::to_string(std::random_device{}()));
    fs::create_directories(dir);
    std::ofstream(dir / "b.kicad_pcb") << board_text({converter(), inductor(), near_cap("C1<b>&\\\"x", 12, "10uF X7R")});
    std::ostringstream out, err;
    kr::run_cli({"--pcb-in", (dir / "b.kicad_pcb").string(), "--audit-json", (dir / "b.json").string(), "--report-html",
                 (dir / "b.html").string()}, out, err);
    INFO(err.str());
    const std::string html = read_all(dir / "b.html");
    CHECK(html.find("C1<b>") == std::string::npos);
    CHECK_THAT(html, ContainsSubstring("data-parts=\"U1, C1&lt;b&gt;&amp;&quot;x\""));
    CHECK_THAT(html, ContainsSubstring(">C1&lt;b&gt;&amp;&quot;x</text>"));
    CHECK_THAT(html, ContainsSubstring("<title>Loop U1, C1&lt;b&gt;&amp;&quot;x on the complete board</title>"));

    const std::string json = read_all(dir / "b.json");
    CHECK_THAT(json, ContainsSubstring("\"converter_input_capacitor_findings=1\""));
    const auto rule = json.find("\"rule_id\":\"converter-review.input-capacitor-too-far\"");
    REQUIRE(rule != std::string::npos);
    const std::string witness = json.substr(json.rfind('{', rule), 4000);
    CHECK_THAT(witness.substr(0, witness.find("\"severity\"") + 24), ContainsSubstring("\"severity\":\"warning\""));
    fs::remove_all(dir);
}

namespace {

// A converter with usual control pins. The input pin is at (20,9), and C1 is `d` mm from it.
std::string controller(const std::string& vin, double d, const std::string& more_pads = "") {
    std::string u = part("Package_SO:SOIC-8", "U1", "CONV",
                         {{"1", 20, 9, vin, "VIN"}, {"2", 20, 10, "Net-(U1-SW)", "SW"}, {"3", 20, 11, "GND", "GND"},
                          {"4", 22, 6, "Net-(U1-FB)", "FB"}, {"5", 22, 7, "Net-(U1-EN)", "EN"}, {"6", 22, 8, "Net-(U1-COMP)", "COMP"}});
    u.insert(u.find("\n  )\n") + 1, more_pads);
    return u + cap_on("C1", 20 - d, vin) + track(20 - d, 9, 20, 9, vin) + track(20 - d, 11, 20, 11, "GND");
}
std::string pad_text(const Pad& p) {
    std::ostringstream o;
    o << "    (pad \"" << p.num << "\" smd rect (at " << p.x << " " << p.y << ") (size 0.4 0.4) (layers \"F.Cu\") (net \"" << p.net
      << "\") (pinfunction \"" << p.fn << "\"))\n";
    return o.str();
}
std::string two_pins(const std::string& lib, const std::string& ref, const std::string& value, double x, const std::string& a,
                     const std::string& b, const std::string& fa = "", const std::string& fb = "") {
    return part(lib, ref, value, {{"1", x, 25, a, fa}, {"2", x, 28, b, fb}});
}

}  // namespace

TEST_CASE("input capacitor: a capacitor from the switching net to an output circuit", "[converter_input_cap]") {
    const std::string l1 = inductor("+12V");
    const std::string c3 = two_pins("Capacitor_SMD:C_1206", "C3", "4.7uF X7R", 30, "Net-(U1-SW)", "SW2");
    const std::string bead = two_pins("Inductor_SMD:L_0805", "FB1", "600R", 34, "+12V", "VIN_F");
    const std::string sepic = c3 + two_pins("Inductor_SMD:L_6.3x6.3", "L2", "10uH", 38, "SW2", "GND") +
                              two_pins("Diode_SMD:D_SMA", "D1", "SS34", 42, "+5V_OUT", "SW2", "K", "A");
    const std::string cuk = c3 + two_pins("Inductor_SMD:L_6.3x6.3", "L2", "10uH", 38, "SW2", "-5V") +
                            two_pins("Diode_SMD:D_SMA", "D1", "SS34", 42, "GND", "SW2", "K", "A");
    for (const double d : {3.0, 12.0}) {
        INFO(d);
        const std::vector<std::pair<std::vector<std::string>, std::string>> layouts = {
            {{controller("VIN_F", d), l1, bead, sepic}, "sepic"},
            {{controller("+5V", d), l1, sepic}, "sepic"},
            {{controller("VIN_F", d), l1, bead, cuk}, "cuk"},
        };
        for (const auto& [layout, want_topo] : layouts) {
            const auto lp = only_loop(layout);
            CHECK(lp.topology == want_topo);
            const auto& r = lp.input_capacitor;
            CHECK(r.state == InputCapacitorState::NotKnown);
            CHECK(r.code.empty());
            CHECK_THAT(r.reason, ContainsSubstring("C3 connects the switching net to SW2"));
        }
        // Only the inductor, or only the diode, is on the second net.
        const auto ind_only = only_loop({controller("+5V", d), l1, c3, two_pins("Inductor_SMD:L_6.3x6.3", "L2", "10uH", 38, "SW2", "GND")});
        CHECK(ind_only.topology == "converter_uncertain");
        CHECK(ind_only.input_capacitor.state == InputCapacitorState::NotKnown);
        const auto dio_only = only_loop({controller("+5V", d), l1, c3, two_pins("Diode_SMD:D_SMA", "D1", "SS34", 42, "X", "SW2", "K", "A")});
        CHECK(dio_only.topology == "converter_uncertain");
        CHECK(dio_only.input_capacitor.state == InputCapacitorState::NotKnown);
    }
    // The input pin is on the net of L1.
    const auto sepic_on_l1 = only_loop({controller("+12V", 12), l1, sepic});
    CHECK(sepic_on_l1.topology == "sepic");
    CHECK(sepic_on_l1.input_capacitor.state == InputCapacitorState::NotChecked);

    // Controls: these capacitors are usual in a step-down stage.
    const std::string boot_pad = pad_text({"7", 22, 12, "Net-(D4-K)", "BST"});
    const std::string boot = two_pins("Capacitor_SMD:C_0603", "C3", "100nF X7R", 30, "Net-(U1-SW)", "Net-(D4-K)");
    const std::string boot_diode = two_pins("Diode_SMD:D_SOD-123", "D4", "SS14", 34, "Net-(D4-K)", "+5V", "K", "A");
    const std::string snubber = two_pins("Capacitor_SMD:C_0603", "C3", "470pF C0G", 30, "Net-(U1-SW)", "SNUB") +
                                two_pins("Resistor_SMD:R_0805", "R1", "10", 34, "SNUB", "GND");
    const std::string across_inductor = two_pins("Capacitor_SMD:C_0603", "C3", "470pF C0G", 30, "Net-(U1-SW)", "+3V3") +
                                        two_pins("Diode_SMD:D_SMA", "D4", "SMAJ5.0A", 34, "+3V3", "GND", "K", "A");
    const std::string to_input = two_pins("Capacitor_SMD:C_0603", "C3", "470pF C0G", 30, "Net-(U1-SW)", "Spare1") +
                                 two_pins("Diode_SMD:D_SMA", "D4", "SMAJ24A", 34, "Spare1", "GND", "K", "A");
    const std::string to_ground = two_pins("Capacitor_SMD:C_0603", "C3", "470pF C0G", 30, "Net-(U1-SW)", "GND") +
                                  two_pins("Diode_SMD:D_SMA", "D4", "SMAJ24A", 34, "Spare1", "GND", "K", "A");
    for (const double d : {3.0, 12.0}) {
        INFO(d);
        const auto want = d < 5 ? InputCapacitorState::Pass : InputCapacitorState::Warning;
        CHECK(only_loop({controller("Spare1", d, boot_pad), inductor("+3V3"), boot}).input_capacitor.state == want);
        CHECK(only_loop({controller("Spare1", d, boot_pad), inductor("+3V3"), boot, boot_diode}).input_capacitor.state == want);
        for (const std::string& extra : {snubber, across_inductor, to_input, to_ground}) {
            CHECK(only_loop({controller("Spare1", d), inductor("+3V3"), extra}).input_capacitor.state == want);
        }
    }
}

TEST_CASE("input capacitor: an output pin on a sense net and the internal supply pins", "[converter_input_cap]") {
    const auto with_output = [](const std::string& net, const std::vector<std::string>& more) {
        std::vector<std::string> items = {controller("Spare1", 3, pad_text({"7", 22, 12, net, "VOUT"})), inductor("+3V3")};
        items.insert(items.end(), more.begin(), more.end());
        return only_loop(items).input_capacitor;
    };
    const std::string filter_cap = two_pins("Capacitor_SMD:C_0603", "C3", "100nF X7R", 30, "SENSE1", "GND");
    const std::string r1 = two_pins("Resistor_SMD:R_0603", "R1", "10", 34, "+3V3", "SENSE1");
    const std::string l2 = two_pins("Inductor_SMD:L_0805", "L2", "1uH", 34, "+3V3", "+3V3_F");
    for (const auto& r : {with_output("SENSE1", {}), with_output("SENSE1", {r1}), with_output("SENSE1", {r1, filter_cap}),
                          with_output("+3V3_F", {l2})}) {
        CHECK(r.state == InputCapacitorState::NotKnown);
        CHECK_THAT(r.reason, ContainsSubstring("the output pin 7 of U1 is on "));
        CHECK(r.reason.find("not a step-down stage") == std::string::npos);
    }
    // An output net with its own capacitor and without a connection to the inductor is a different output.
    CHECK(with_output("SENSE1", {filter_cap}).state == InputCapacitorState::NotChecked);
    CHECK(with_output("+12V", {}).state == InputCapacitorState::NotChecked);
    CHECK(with_output("+3V3", {}).state == InputCapacitorState::Pass);

    for (const std::string fn : {"DRVCC", "VL", "LDO", "CSS", "DIM"}) {
        INFO(fn);
        const std::string cap = two_pins("Capacitor_SMD:C_0603", "C3", "1uF X7R", 30, "Net-(C3-Pad1)", "GND");
        const auto state = [&](double d) {
            return only_loop({controller("Spare1", d, pad_text({"7", 22, 12, "Net-(C3-Pad1)", fn})), inductor("+3V3"), cap}).input_capacitor.state;
        };
        CHECK(state(3) == InputCapacitorState::Pass);
        CHECK(state(12) == InputCapacitorState::Warning);
    }
}

TEST_CASE("input capacitor: details that change the result", "[converter_input_cap]") {
    // A near capacitor array without a pad on the return net cannot be the input capacitor.
    const std::string array = part("Capacitor_SMD:C_Array_Convex_4x0402", "CN1", "4x100nF X7R",
                                   {{"1", 18, 9, "Spare1", ""}, {"2", 18, 8, "+5V", ""}, {"3", 18, 7, "+3V3", ""}});
    CHECK(only_loop({converter(), inductor(), near_cap("C1", 12, "10uF X7R"), array}).input_capacitor.state == InputCapacitorState::Warning);

    // The two drain pads of a transistor are one terminal. Pad 4 is 7 mm from C1.
    const std::string q = part("Package_TO_SOT_SMD:SOT-223", "Q1", "NMOS",
                               {{"1", 20, 9, "+12V", "D"}, {"4", 25, 9, "+12V", "D"}, {"2", 20, 10, "Net-(U1-SW)", "S"}});
    const auto drain = only_loop({q, diode("D1", 24, "SS34"), inductor(), cap_on("C1", 18, "+12V"), track(18, 9, 25, 9, "+12V"),
                                  track(18, 11, 18, 14, "GND"), track(18, 14, 24, 14, "GND")});
    CHECK(drain.topology == "buck_discrete");
    CHECK(drain.input_capacitor.state == InputCapacitorState::Pass);

    // VOUT2 is the output of the second stage.
    const std::string dual = part("Package_SO:SOIC-8", "U1", "TPS62420",
                                  {{"1", 20, 9, "+12V", "VIN1"}, {"2", 20, 10, "Net-(U1-SW1)", "SW1"}, {"3", 20, 11, "GND", "GND"},
                                   {"4", 34, 9, "+5V", "VIN2"}, {"5", 34, 10, "Net-(U1-SW2)", "SW2"}, {"6", 34, 11, "GND", "GND"},
                                   {"7", 22, 6, "+3V3", "VOUT1"}, {"8", 32, 6, "+1V8", "VOUT2"}});
    const auto rep = audit({dual, part("Inductor_SMD:L_6.3x6.3", "L1", "10uH", {{"1", 20, 16, "Net-(U1-SW1)", ""}, {"2", 20, 20, "+3V3", ""}}),
                            part("Inductor_SMD:L_6.3x6.3", "L2", "10uH", {{"1", 34, 16, "Net-(U1-SW2)", ""}, {"2", 34, 20, "+1V8", ""}}),
                            cap_on("C1", 18, "+12V"), track(18, 9, 20, 9, "+12V"), track(18, 11, 20, 11, "GND"),
                            cap_on("C2", 46, "+5V"), track(46, 9, 34, 9, "+5V"), track(46, 11, 34, 11, "GND")});
    REQUIRE(rep.loops.size() == 2);
    CHECK(rep.loops[0].input_capacitor.state == InputCapacitorState::Pass);
    CHECK(rep.loops[1].input_capacitor.state == InputCapacitorState::Warning);

    // Only the cathode has a name, thus the polarity is not confirmed.
    const auto half = only_loop({converter(), inductor(), catch_diode("K", ""), near_cap("C1", 3, "10uF X7R")});
    CHECK(half.low_switch_ref == "U1");
    CHECK(half.input_capacitor.state == InputCapacitorState::NotKnown);
    CHECK_THAT(half.input_capacitor.reason, ContainsSubstring("the polarity of D1 is not known"));
}

namespace {

std::string part_typed(const std::string& lib, const std::string& ref, const std::string& value,
                       const std::vector<std::tuple<std::string, double, double, std::string, std::string, std::string>>& pads,
                       bool dnp = false, const std::string& layer = "F.Cu") {
    std::ostringstream o;
    o << "  (footprint \"" << lib << "\" (layer \"" << layer << "\") (at 0 0)";
    if (dnp) o << " (attr smd dnp)";
    o << "\n    (property \"Reference\" \"" << ref << "\") (property \"Value\" \"" << value << "\")\n";
    for (const auto& [num, x, y, net, fn, ptype] : pads) {
        o << "    (pad \"" << num << "\" smd rect (at " << x << " " << y << ") (size 0.4 0.4) (layers \"" << layer
          << "\") (net \"" << net << "\")";
        if (!fn.empty()) o << " (pinfunction \"" << fn << "\")";
        if (!ptype.empty()) o << " (pintype \"" << ptype << "\")";
        o << ")\n";
    }
    o << "  )\n";
    return o.str();
}

}  // namespace

TEST_CASE("item 1087: coupled-inductor Cuk and SEPIC do not false-pass with input off inductor net",
          "[converter_input_cap][item1087]") {
    // Two windings in ONE part L1: winding 1 (Net-(U1-SW), +12V) and winding 2 (SW2, -5V).
    // U1's VIN pin is on VIN_F (behind filter bead FB1), OFF the inductor net!
    const std::string coupled_cuk_l1 = part("Inductor_SMD:L_12x12_Coupled", "L1", "2x10uH",
                                            {{"1", 26, 10, "Net-(U1-SW)", ""}, {"2", 30, 10, "+12V", ""},
                                             {"3", 26, 14, "SW2", ""}, {"4", 30, 14, "-5V", ""}}) +
                                       track(20, 10, 26, 10, "Net-(U1-SW)");
    const std::string c3 = two_pins("Capacitor_SMD:C_1206", "C3", "4.7uF X7R", 32, "Net-(U1-SW)", "SW2");
    const std::string bead = two_pins("Inductor_SMD:L_0805", "FB1", "600R", 34, "+12V", "VIN_F");
    const std::string cuk_d1 = two_pins("Diode_SMD:D_SMA", "D1", "SS34", 42, "GND", "SW2", "K", "A");

    // Near ceramic cap (3 mm) MUST NOT false-pass, and far ceramic cap (12 mm) MUST NOT false-warn!
    for (const double d : {3.0, 12.0}) {
        INFO("coupled Cuk d=" << d);
        const auto lp = only_loop({controller("VIN_F", d), coupled_cuk_l1, bead, c3, cuk_d1});
        // Assert topology, loop terminals, and input-capacitor state separately.
        CHECK(lp.topology == "cuk_coupled");
        CHECK(lp.high_switch_ref == "U1");
        CHECK(lp.low_switch_ref == "U1");
        CHECK(lp.supply_net == "VIN_F");
        CHECK(lp.switch_net == "Net-(U1-SW)");
        CHECK(lp.return_net == "GND");
        CHECK(lp.input_cap_ref == "C1");
        CHECK(lp.input_capacitor.state == InputCapacitorState::NotKnown);
        CHECK(lp.input_capacitor.code.empty());
        CHECK_THAT(lp.input_capacitor.reason, ContainsSubstring("C3 connects the switching net to SW2"));
        CHECK_THAT(lp.input_capacitor.reason, ContainsSubstring("L1 has multiple windings"));
    }

    // Coupled Cuk with incomplete evidence (no diode on SW2): still refused as coupled_inductor_uncertain / NotKnown.
    for (const double d : {3.0, 12.0}) {
        const auto no_diode = only_loop({controller("VIN_F", d), coupled_cuk_l1, bead, c3});
        CHECK(no_diode.topology == "coupled_inductor_uncertain");
        CHECK(no_diode.supply_net == "VIN_F");
        CHECK(no_diode.input_capacitor.state == InputCapacitorState::NotKnown);
        CHECK_THAT(no_diode.input_capacitor.reason, ContainsSubstring("L1 has multiple windings"));
    }

    // Coupled SEPIC (two windings in L1: winding 1 = {SW, +12V}, winding 2 = {SW2, GND}) + SEPIC diode.
    const std::string coupled_sepic_l1 = part("Inductor_SMD:L_12x12_Coupled", "L1", "2x10uH",
                                              {{"1", 26, 10, "Net-(U1-SW)", ""}, {"2", 30, 10, "+12V", ""},
                                               {"3", 26, 14, "SW2", ""}, {"4", 30, 14, "GND", ""}}) +
                                         track(20, 10, 26, 10, "Net-(U1-SW)");
    const std::string sepic_d1 = two_pins("Diode_SMD:D_SMA", "D1", "SS34", 42, "+5V_OUT", "SW2", "K", "A");
    const auto c_sepic = only_loop({controller("VIN_F", 3.0), coupled_sepic_l1, bead, c3, sepic_d1});
    CHECK(c_sepic.topology == "sepic_coupled");
    CHECK(c_sepic.input_capacitor.state == InputCapacitorState::NotKnown);
    CHECK_THAT(c_sepic.input_capacitor.reason, ContainsSubstring("L1 has multiple windings"));

    // Multi-winding transformer T1 without coupling capacitor (e.g. flyback): uncertain topology, NotKnown.
    const std::string flyback_t1 = part("Transformer_SMD:T_EP13", "T1", "Flyback 1:1",
                                        {{"1", 26, 10, "Net-(U1-SW)", ""}, {"2", 30, 10, "+12V", ""},
                                         {"3", 26, 14, "SEC_A", ""}, {"4", 30, 14, "SEC_B", ""}}) +
                                   track(20, 10, 26, 10, "Net-(U1-SW)");
    const auto fb = only_loop({controller("VIN_F", 3.0), flyback_t1, bead});
    CHECK(fb.topology == "coupled_inductor_uncertain");
    CHECK(fb.input_capacitor.state == InputCapacitorState::NotKnown);
    CHECK_THAT(fb.input_capacitor.reason, ContainsSubstring("T1 has multiple windings"));

    // Control: a single-winding inductor with a mechanical SHIELD pad on GND is still a true step-down buck.
    const std::string shielded_l1 = part("Inductor_SMD:L_6.3x6.3", "L1", "10uH",
                                         {{"1", 26, 10, "Net-(U1-SW)", ""}, {"2", 30, 10, "+3V3", ""},
                                          {"3", 28, 12, "GND", "SHIELD"}}) +
                                    track(20, 10, 26, 10, "Net-(U1-SW)");
    const auto sh_pass = only_loop({controller("Spare1", 3.0), shielded_l1});
    CHECK(sh_pass.topology == "buck_monolithic");
    CHECK(sh_pass.input_capacitor.state == InputCapacitorState::Pass);
    const auto sh_warn = only_loop({controller("Spare1", 12.0), shielded_l1});
    CHECK(sh_warn.topology == "buck_monolithic");
    CHECK(sh_warn.input_capacitor.state == InputCapacitorState::Warning);

    // Unknown-type diode with anode on switching net does not false-pass or falsely confirm boost.
    const std::string unknown_up = part("Diode_SMD:D_SMA", "D1", "XY1234",
                                        {{"2", 24, 10, "Net-(U1-SW)", "A"}, {"1", 24, 14, "VOUT", "K"}});
    const auto unk_d = only_loop({converter("VIN", "SW", "VCC"), inductor("+5V"), unknown_up,
                                  cap_on("C1", 17, "VCC"), track(17, 9, 20, 9, "VCC"), track(17, 11, 20, 11, "GND")});
    CHECK(unk_d.input_capacitor.state == InputCapacitorState::NotKnown);
    CHECK_THAT(unk_d.input_capacitor.reason, ContainsSubstring("the type of D1 is not known"));

    // Discrete FET + diode without an inductor must not invent buck/boost.
    const std::string q_hi = part("Package_TO_SOT_SMD:SOT-223", "Q1", "NMOS",
                                  {{"1", 20, 9, "+12V", "D"}, {"2", 20, 10, "Net-(U1-SW)", "S"}});
    const auto no_ind_disc = only_loop({q_hi, diode("D1", 24, "SS34"), cap_on("C1", 17, "+12V"),
                                        track(17, 9, 20, 9, "+12V"), track(17, 11, 24, 14, "GND")});
    CHECK(no_ind_disc.topology == "half_bridge");
    CHECK(no_ind_disc.input_capacitor.state == InputCapacitorState::NotChecked);
    CHECK_THAT(no_ind_disc.input_capacitor.reason, ContainsSubstring("no inductor"));

    // Discrete 2-FET stage with coupled inductor refuses to label buck/boost.
    const std::string q_lo = part("Package_TO_SOT_SMD:SOT-223", "Q2", "NMOS",
                                  {{"1", 20.5, 10, "Net-(U1-SW)", "D"}, {"2", 20, 11, "GND", "S"}});
    const auto disc_coupled = only_loop({q_hi, q_lo, coupled_cuk_l1, cap_on("C1", 17, "+12V"),
                                         track(17, 9, 20, 9, "+12V"), track(17, 11, 20, 11, "GND")});
    CHECK(disc_coupled.topology == "coupled_inductor_uncertain");
    CHECK(disc_coupled.input_capacitor.state == InputCapacitorState::NotKnown);
}

TEST_CASE("item 1087: inductor-free motor drivers do not invent an inductor", "[converter_input_cap][item1087]") {
    const std::string drv = part("Package_SO:SOIC-16", "U2", "TPL7407L",
                                 {{"1", 20, 8, "/MOTOR_A_PHASE_A", ""}, {"7", 20, 11, "GND", ""},
                                  {"8", 21, 11, "GND", ""}, {"9", 20, 9, "+12V", ""},
                                  {"11", 20, 10, "/OUT_A_PHASE_A", ""}, {"12", 21, 10, "/OUT_A_PHASE_B", ""}});
    const std::string motor_hdr = part("Connector_PinHeader_2.54mm:PinHeader_1x03", "J3", "MOTOR_A",
                                       {{"1", 28, 9, "+12V", ""}, {"2", 28, 10, "/OUT_A_PHASE_A", ""},
                                        {"3", 28, 11, "/OUT_A_PHASE_B", ""}});
    const std::string cap = cap_on("C1", 18, "+12V") + track(18, 9, 20, 9, "+12V") + track(18, 11, 20, 11, "GND");
    const kr::KiCadPcb pcb = kr::read_kicad_pcb(board_text({drv, motor_hdr, cap}));
    const kr::RegionInferReport reg = kr::discover_functional_regions(kr::build_infer_board_from_kicad_pcb(pcb));
    REQUIRE_FALSE(reg.commutation_loops.empty());
    for (const auto& inf : reg.commutation_loops) {
        CHECK(inf.topology == "half_bridge");
        CHECK(inf.inductor_ref.empty());
        CHECK(inf.high_switch_ref == "U2");
        CHECK(inf.low_switch_ref == "U2");
        CHECK(inf.supply_net == "+12V");
        CHECK(inf.return_net == "GND");
    }
    const auto rep = kr::audit_commutation_loops(pcb);
    REQUIRE(rep.loops.size() == 1);
    CHECK(rep.loops[0].topology == "half_bridge");
    CHECK(rep.loops[0].high_switch_ref == "U2");
    CHECK(rep.loops[0].low_switch_ref == "U2");
    CHECK(rep.loops[0].supply_net == "+12V");
    CHECK(rep.loops[0].input_capacitor.state == InputCapacitorState::NotChecked);
    CHECK_THAT(rep.loops[0].input_capacitor.reason, ContainsSubstring("no inductor"));
}

TEST_CASE("item 1087: synthetic ESP32-PoE-ISO U5/C27/D5 and Spare1 supply vs unrelated signal",
          "[converter_input_cap][decoupling][item1087]") {
    // Faithful synthetic fixture for Olimex ESP32-PoE-ISO Rev N1 (external board not vendored in repo):
    // U5 (TX4138) buck on Spare1 with external Schottky D5 (SS510) and electrolytic C27 at 10.8 mm,
    // U7 (SY8089) buck on +5V_EXT passing with ceramic C6 at 1.9 mm, plus MCU U9 with an EN input on Spare1.
    const std::string u5 = part_typed("Package_SO:SOIC-8", "U5", "TX4138",
                                      {{"1", 20, 10, "Net-(U5-SW)", "SW_1", "output"},
                                       {"2", 20, 11, "GND", "GND_2", "power_in"},
                                       {"3", 20, 9, "Spare1", "Vin_3", "power_in"},
                                       {"4", 22, 11, "Net-(U5-FB)", "FB_4", "input"}});
    const std::string l1 = part("Inductor_SMD:L_10x10", "L1", "47uH",
                                {{"1", 26, 10, "Net-(U5-SW)", ""}, {"2", 30, 10, "+5V_EXT", ""}}) +
                           track(20, 10, 26, 10, "Net-(U5-SW)");
    const std::string d5 = part("Diode_SMD:D_SMA", "D5", "SS510",
                                {{"1", 24, 10, "Net-(U5-SW)", "K"}, {"2", 24, 14, "GND", "A"}}) +
                           track(20, 11, 20, 14, "GND");
    // C27 at x = 9.2 mm -> exact 10.8 mm copper path to U5 pad 3 at (20, 9).
    const std::string c27 = part("OLIMEX_RCLC-FP:CPOL-RM2.5mm", "C27", "15uF/100V",
                                 {{"1", 9.2, 9, "Spare1", "+"}, {"2", 9.2, 14, "GND", "-"}}) +
                            track(9.2, 9, 20, 9, "Spare1") + track(24, 14, 9.2, 14, "GND");
    const std::string u7 = part_typed("Package_TO_SOT_SMD:SOT-23-5", "U7", "SY8089",
                                      {{"1", 35, 9, "+5V_EXT", "IN", "power_in"},
                                       {"2", 35, 11, "GND", "GND", "power_in"},
                                       {"3", 35, 10, "Net-(U7-SW)", "SW", "output"},
                                       {"4", 37, 11, "Net-(U7-FB)", "FB", "input"}});
    const std::string l2 = part("Inductor_SMD:L_4x4", "L2", "2.2uH",
                                {{"1", 39, 10, "Net-(U7-SW)", ""}, {"2", 42, 10, "+3V3", ""}}) +
                           track(35, 10, 39, 10, "Net-(U7-SW)");
    const std::string c6 = part("Capacitor_SMD:C_0603", "C6", "10uF X7R",
                                {{"1", 33.1, 9, "+5V_EXT", ""}, {"2", 33.1, 11, "GND", ""}}) +
                           track(33.1, 9, 35, 9, "+5V_EXT") + track(33.1, 11, 35, 11, "GND");
    // Secondary MCU U9 with a non-power sense/enable pin tied to Spare1 (must NOT be flagged by automatic decoupling).
    const std::string u9 = part_typed("Package_SO:SOIC-8", "U9", "MCU",
                                      {{"1", 44, 20, "+3V3", "V_{DD}", "power_in"},
                                       {"2", 44, 22, "GND", "GND", "power_in"},
                                       {"3", 46, 20, "Spare1", "EN", "input"},
                                       {"4", 46, 22, "Net-(U9-IO)", "PA0", "bidirectional"}});
    const std::string c9 = part("Capacitor_SMD:C_0603", "C9", "100nF X7R",
                                {{"1", 43, 20, "+3V3", ""}, {"2", 43, 22, "GND", ""}}) +
                           track(43, 20, 44, 20, "+3V3") + track(43, 22, 44, 22, "GND");

    const kr::KiCadPcb pcb = kr::read_kicad_pcb(board_text({u5, l1, d5, c27, u7, l2, c6, u9, c9}));

    // 1. Existing U5/C27/D5 converter result and U7/C6 pass are preserved.
    const auto conv = kr::audit_commutation_loops(pcb);
    REQUIRE(conv.loops.size() == 2);
    CHECK(conv.input_capacitor_findings == 1);
    const auto u5_it = std::find_if(conv.loops.begin(), conv.loops.end(),
                                    [](const auto& l) { return l.high_switch_ref == "U5"; });
    const auto u7_it = std::find_if(conv.loops.begin(), conv.loops.end(),
                                    [](const auto& l) { return l.high_switch_ref == "U7"; });
    REQUIRE(u5_it != conv.loops.end());
    REQUIRE(u7_it != conv.loops.end());
    CHECK(u5_it->topology == "buck_external_diode");
    CHECK(u5_it->low_switch_ref == "D5");
    CHECK(u5_it->supply_net == "Spare1");
    CHECK(u5_it->input_capacitor.state == InputCapacitorState::Warning);
    CHECK(u5_it->input_capacitor.code == "converter-review.no-ceramic-input-capacitor");
    REQUIRE(u5_it->input_capacitor.capacitor);
    CHECK(u5_it->input_capacitor.capacitor->reference == "C27");
    CHECK(u5_it->input_capacitor.capacitor->path_mm.value() == Approx(10.8));
    CHECK(u7_it->topology == "buck_monolithic");
    CHECK(u7_it->input_capacitor.state == InputCapacitorState::Pass);
    REQUIRE(u7_it->input_capacitor.capacitor);
    CHECK(u7_it->input_capacitor.capacitor->reference == "C6");
    CHECK(u7_it->input_capacitor.capacitor->path_mm.value() == Approx(1.9));

    // 2. Separate decoupling review: automatic positive supply-pin evidence vs explicit declaration.
    const auto dec_auto = kr::audit_decoupling_proximity(pcb);
    CHECK(std::find(dec_auto.identified_supply_nets.begin(), dec_auto.identified_supply_nets.end(), "Spare1") !=
          dec_auto.identified_supply_nets.end());
    REQUIRE(dec_auto.findings.size() == 1);
    CHECK(dec_auto.findings[0].rule_id == "decoupling-review.decoupling-too-far");
    CHECK(dec_auto.findings[0].ic_ref == "U5");
    CHECK(dec_auto.findings[0].pin_number == "3");
    CHECK(dec_auto.findings[0].net_name == "Spare1");
    CHECK(dec_auto.findings[0].nearest_cap_ref == "C27");
    CHECK(dec_auto.findings[0].euclidean_distance_um.value() == Approx(10800.0));

    // Explicit supply declaration matches U5 finding (and also audits U9:3 because Spare1 is explicitly declared).
    kr::DecouplingAuditOptions exp_opt;
    exp_opt.explicit_supply_nets = {"Spare1"};
    const auto dec_exp = kr::audit_decoupling_proximity(pcb, exp_opt);
    CHECK(std::any_of(dec_exp.findings.begin(), dec_exp.findings.end(), [](const auto& f) {
        return f.ic_ref == "U5" && f.pin_number == "3" && f.net_name == "Spare1" && f.nearest_cap_ref == "C27";
    }));

    // Explicit exclusion overrides automatic supply-pin inference.
    kr::DecouplingAuditOptions excl_opt;
    excl_opt.excluded_nets = {"Spare1"};
    const auto dec_excl = kr::audit_decoupling_proximity(pcb, excl_opt);
    CHECK(std::find(dec_excl.identified_supply_nets.begin(), dec_excl.identified_supply_nets.end(), "Spare1") ==
          dec_excl.identified_supply_nets.end());
    CHECK(dec_excl.findings.empty());

    // Explicit ground declaration overrides automatic supply-pin inference.
    kr::DecouplingAuditOptions gnd_opt;
    gnd_opt.explicit_ground_nets = {"Spare1"};
    const auto dec_gnd = kr::audit_decoupling_proximity(pcb, gnd_opt);
    CHECK(std::find(dec_gnd.identified_ground_nets.begin(), dec_gnd.identified_ground_nets.end(), "Spare1") !=
          dec_gnd.identified_ground_nets.end());
    CHECK(std::find(dec_gnd.identified_supply_nets.begin(), dec_gnd.identified_supply_nets.end(), "Spare1") ==
          dec_gnd.identified_supply_nets.end());

    // 3. Unrelated signal named Spare1 must NOT be misclassified as a power rail automatically.
    const std::string mcu = part_typed("Package_SO:SOIC-8", "U1", "MCU",
                                       {{"1", 10, 10, "+3V3", "VDD", "power_in"},
                                        {"2", 10, 12, "GND", "GND", "power_in"},
                                        {"3", 12, 10, "Spare1", "PA5", "bidirectional"},
                                        {"4", 12, 12, "Spare1", "SPARE1", "input"},
                                        {"5", 14, 10, "DDR_ZQ", "ZQ", "power_in"},
                                        {"6", 14, 12, "COM", "", "input"}});
    const std::string dnp_ic = part_typed("Package_SO:SOIC-8", "U2", "OPT_REG",
                                          {{"1", 30, 10, "DNP_RAIL", "VIN", "power_in"},
                                           {"2", 30, 12, "GND", "GND", "power_in"},
                                           {"3", 32, 10, "SIG_A", "OUT", "output"},
                                           {"4", 32, 12, "SIG_B", "EN", "input"}},
                                          /*dnp=*/true);
    const std::string c_vdd = part("Capacitor_SMD:C_0603", "C1", "100nF X7R",
                                   {{"1", 8, 10, "+3V3", ""}, {"2", 8, 12, "GND", ""}}) +
                              track(8, 10, 10, 10, "+3V3") + track(8, 12, 10, 12, "GND");
    const std::string c_spare = part("Capacitor_SMD:C_0603", "C2", "100nF X7R",
                                     {{"1", 30, 20, "Spare1", ""}, {"2", 30, 22, "GND", ""}});
    const kr::KiCadPcb sig_pcb = kr::read_kicad_pcb(board_text({mcu, dnp_ic, c_vdd, c_spare}));

    const auto sig_auto = kr::audit_decoupling_proximity(sig_pcb);
    CHECK(sig_auto.passed());
    CHECK(std::find(sig_auto.identified_supply_nets.begin(), sig_auto.identified_supply_nets.end(), "Spare1") ==
          sig_auto.identified_supply_nets.end());
    CHECK(std::find(sig_auto.identified_supply_nets.begin(), sig_auto.identified_supply_nets.end(), "DDR_ZQ") ==
          sig_auto.identified_supply_nets.end());
    CHECK(std::find(sig_auto.identified_supply_nets.begin(), sig_auto.identified_supply_nets.end(), "DNP_RAIL") ==
          sig_auto.identified_supply_nets.end());

    // Explicit supply declaration still forces Spare1 (and even canonical-ground-named COM) to be audited.
    kr::DecouplingAuditOptions sig_exp_opt;
    sig_exp_opt.use_canonical_net_names = false;
    sig_exp_opt.explicit_supply_nets = {"Spare1", "COM"};
    sig_exp_opt.explicit_ground_nets = {"GND"};
    const auto sig_exp = kr::audit_decoupling_proximity(sig_pcb, sig_exp_opt);
    CHECK_FALSE(sig_exp.passed());
    CHECK(std::any_of(sig_exp.findings.begin(), sig_exp.findings.end(),
                      [](const auto& f) { return f.net_name == "Spare1" && f.ic_ref == "U1"; }));
    CHECK(std::any_of(sig_exp.findings.begin(), sig_exp.findings.end(),
                      [](const auto& f) { return f.net_name == "COM" && f.ic_ref == "U1"; }));

    // Positive power_in supply evidence with generic IN / VA11 pin functions on non-canonical nets.
    const std::string adc_ic = part_typed("Package_SO:SOIC-8", "U3", "ADC",
                                          {{"1", 10, 10, "RAIL_IN", "IN_1", "power_in"},
                                           {"2", 10, 12, "RAIL_ANA", "VA11_2", "power_in"},
                                           {"3", 12, 10, "GND", "GND", "power_in"},
                                           {"4", 12, 12, "UNKN_PIN", "MISC", "power_in"}});
    const auto adc_dec = kr::audit_decoupling_proximity(kr::read_kicad_pcb(board_text({adc_ic})));
    CHECK(std::find(adc_dec.identified_supply_nets.begin(), adc_dec.identified_supply_nets.end(), "RAIL_IN") !=
          adc_dec.identified_supply_nets.end());
    CHECK(std::find(adc_dec.identified_supply_nets.begin(), adc_dec.identified_supply_nets.end(), "RAIL_ANA") !=
          adc_dec.identified_supply_nets.end());
    CHECK(std::find(adc_dec.identified_supply_nets.begin(), adc_dec.identified_supply_nets.end(), "UNKN_PIN") ==
          adc_dec.identified_supply_nets.end());
}

TEST_CASE("item 1087: live corpus checks on flat_hierarchy, pic_programmer, splitflap_driver and 1t==4t determinism",
          "[converter_input_cap][item1087]") {
#ifdef KR_SOURCE_DIR
    namespace fs = std::filesystem;
    const fs::path krt_dir = fs::path(KR_SOURCE_DIR) / "bench" / "corpus" / "krt";

    auto check_lt1373_board = [](const fs::path& pcb_path) {
        const kr::KiCadPcb pcb = kr::read_kicad_pcb_file(pcb_path.string());
        const kr::RegionInferReport reg = kr::discover_functional_regions(kr::build_infer_board_from_kicad_pcb(pcb));
        REQUIRE(reg.commutation_loops.size() == 1);
        CHECK(reg.commutation_loops[0].topology == "boost_external_diode");
        CHECK(reg.commutation_loops[0].high_switch_ref == "D10");
        CHECK(reg.commutation_loops[0].low_switch_ref == "U4");
        CHECK(reg.commutation_loops[0].supply_net == "VPP");
        CHECK(reg.commutation_loops[0].switch_net == "Net-(D10-A)");
        CHECK(reg.commutation_loops[0].return_net == "GND");
        CHECK(reg.commutation_loops[0].inductor_ref == "L1");

        const auto rep = kr::audit_commutation_loops(pcb);
        REQUIRE(rep.loops.size() == 1);
        const auto& lp = rep.loops[0];
        CHECK(lp.topology == "boost_external_diode");
        CHECK(lp.high_switch_ref == "D10");
        CHECK(lp.low_switch_ref == "U4");
        CHECK(lp.supply_net == "VPP");
        CHECK(lp.switch_net == "Net-(D10-A)");
        CHECK(lp.return_net == "GND");
        CHECK(lp.input_cap_ref == "C3");
        CHECK(lp.input_capacitor.converter_ref == "U4");
        CHECK(lp.input_capacitor.external_diode_ref == "D10");
        CHECK(lp.input_capacitor.state == InputCapacitorState::NotChecked);
        CHECK_THAT(lp.input_capacitor.reason, ContainsSubstring("the anode of D10 is on the switching net"));
    };

    const fs::path flat_path = krt_dir / "flat_hierarchy.kicad_pcb";
    if (fs::exists(flat_path)) {
        check_lt1373_board(flat_path);
    }

    for (const char* demo_candidate : {"/Applications/KiCad/demos/pic_programmer/pic_programmer.kicad_pcb",
                                       "/usr/share/kicad/demos/pic_programmer/pic_programmer.kicad_pcb"}) {
        if (fs::exists(demo_candidate)) {
            check_lt1373_board(demo_candidate);
            break;
        }
    }

    const fs::path splitflap_path = krt_dir / "splitflap_driver.kicad_pcb";
    if (fs::exists(splitflap_path)) {
        const kr::KiCadPcb pcb = kr::read_kicad_pcb_file(splitflap_path.string());
        const kr::RegionInferReport reg = kr::discover_functional_regions(kr::build_infer_board_from_kicad_pcb(pcb));
        REQUIRE_FALSE(reg.commutation_loops.empty());
        for (const auto& inf : reg.commutation_loops) {
            CHECK(inf.topology == "half_bridge");
            CHECK(inf.inductor_ref.empty());
        }
        const auto rep = kr::audit_commutation_loops(pcb);
        REQUIRE(rep.loops.size() == 4);
        std::set<std::string> refs;
        for (const auto& lp : rep.loops) {
            CHECK(lp.topology == "half_bridge");
            CHECK(lp.high_switch_ref == lp.low_switch_ref);
            CHECK(lp.supply_net == "+12V");
            CHECK(lp.return_net == "GND");
            CHECK(lp.input_capacitor.state == InputCapacitorState::NotChecked);
            CHECK_THAT(lp.input_capacitor.reason, ContainsSubstring("no inductor"));
            refs.insert(lp.high_switch_ref);
        }
        CHECK(refs == std::set<std::string>{"U10", "U2", "U6", "U8"});
    }

    // 1t == 4t deterministic CLI audit equality on both flat_hierarchy and splitflap_driver.
    if (fs::exists(flat_path) && fs::exists(splitflap_path)) {
        const fs::path dir = fs::temp_directory_path() / ("kr_test_item1087_det_" + std::to_string(std::random_device{}()));
        fs::create_directories(dir);
        for (const auto& [tag, pcb_path] : {std::pair<std::string, fs::path>{"flat", flat_path},
                                            std::pair<std::string, fs::path>{"splitflap", splitflap_path}}) {
            std::ostringstream o1, e1, o4, e4;
            const fs::path j1 = dir / (tag + "_1t.json");
            const fs::path j4 = dir / (tag + "_4t.json");
            const int rc1 = kr::run_cli({"--pcb-in", pcb_path.string(), "--audit-json", j1.string(), "--threads", "1"}, o1, e1);
            const int rc4 = kr::run_cli({"--pcb-in", pcb_path.string(), "--audit-json", j4.string(), "--threads", "4"}, o4, e4);
            CHECK(rc1 == rc4);
            CHECK(read_all(j1) == read_all(j4));
        }
        fs::remove_all(dir);
    }
#endif
}
