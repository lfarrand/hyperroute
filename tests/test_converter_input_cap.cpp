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
    CHECK(up.input_capacitor.state == InputCapacitorState::NotChecked);
    CHECK_THAT(up.input_capacitor.reason, ContainsSubstring("step-up"));
    // The diode alone is sufficient evidence.
    const auto diode_only = only_loop({converter("VIN", "SW", "VCC"), inductor("X1"), up_diode,
                                       part("Capacitor_SMD:C_0805", "C1", "10uF X7R", {{"1", 5, 9, "VCC", ""}, {"2", 5, 11, "GND", ""}})});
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
