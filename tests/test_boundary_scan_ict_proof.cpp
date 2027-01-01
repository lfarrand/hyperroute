// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2027 Lee Farrand
#include "kr/boundary_scan_ict_proof.hpp"
#include "strict_json.hpp"

#include <catch2/catch_test_macros.hpp>

#include <algorithm>
#include <future>
#include <stdexcept>

namespace {
using namespace kr;
using namespace kr::scan;

// Synthetic two-device chain. Cell 14 has no definition. An ICT contact
// observes DATA. Both bus pads have a weak pull-up.
const std::string chip = R"bsdl(
entity Link is
  generic (PHYSICAL_PIN_MAP : string := "Small");
  port (D: inout bit_vector(0 to 3); EN, AUX, OFF: out bit);
  attribute DESIGN_WARNING of Link : entity is "No test access on AUX";
  attribute PIN_MAP of Link : entity is PHYSICAL_PIN_MAP;
  constant Small : PIN_MAP_STRING := "D:(A,B,C,D), EN:E, AUX:F, OFF:G";
  attribute INSTRUCTION_LENGTH of Link : entity is 3;
  attribute INSTRUCTION_OPCODE of Link : entity is
      "PRELOAD (010), EXTEST (000), EXTEST_PULSE (101), BYPASS (111)";
  attribute BOUNDARY_LENGTH of Link : entity is 15;
  attribute BOUNDARY_REGISTER of Link : entity is
    "0 (BC_1, *, control, 1), 1 (BC_7, D(0), bidir, X, 0, 1, Z)," &
    "2 (BC_2, *, controlr, 0), 3 (BC_3, D(1), output3, 0, 2, 0, Z)," &
    "4 (BC_1, *, control, 1), 5 (AC_1, D(2), bidir, X, 4, 1, Z)," &
    "6 (BC_1, *, control, 1), 7 (AC_1, D(3), bidir, X, 6, 1, Z)," &
    "8 (BC_1, *, control, 1), 9 (BC_5, EN, output3, 0, 8, 1, Z)," &
    "10 (BC_1, *, control, 1), 11 (BC_99, AUX, output3, X, 10, 1, Z)," &
    "12 (BC_1, *, control, 1), 13 (BC_6, OFF, output3, 0, 12, 1, Z)";
end Link;
)bsdl";

void replace(std::string& s, const std::string& from, const std::string& to) {
    s.replace(s.find(from), from.size(), to);
}

scan::Board fixture() {
    scan::Board b;
    b.chain = {{"U1", chip}, {"U2", chip}};
    b.powered = {"IO", "CORE"};
    b.clamps["ENABLE"] = false;
    b.differential.emplace_back("TX+", "TX-");
    for (const auto& ref : {"U1", "U2"}) {
        auto add = [&](std::string pin, std::string net, std::string rail, std::optional<bool> pull = {}) {
            SwapPad id{ref, pin};
            b.pads[id] = {net, rail, rail == "CORE" ? 1800u : 3300u, cosynth::Drive::Released, pull};
            b.permit.insert(id);
        };
        add("A", "BUS", "IO", true);
        add("B", "DATA", "CORE");
        add("C", "TX+", "IO");
        add("D", "TX-", "IO");
        add("E", "ENABLE", "IO", false);
        add("F", "AUX", "IO");
        add("G", "SLEEP", "IO");
    }
    b.pads[{"U2", "G"}].rail = "OFF";
    TestContact c;
    c.pin = 7;
    c.net = "DATA";
    c.site = "TP1.1";
    b.contacts.push_back(c);
    return b;
}

void accepted(const Program& p) {
    if (p.proof.failure) FAIL(p.proof.failure->reason << " on " << p.proof.failure->net);
    REQUIRE_FALSE(p.svf.empty());
    REQUIRE_FALSE(p.stapl.empty());
    REQUIRE_FALSE(p.json.empty());
}

TEST_CASE("Read the complete package and reject ambiguous scan instructions", "[973]") {
    const auto reg = parse_bsdl(chip);
    CHECK(reg.entity == "LINK");
    CHECK(reg.modes.at("C") == "INOUT");
    CHECK(reg.length == 15);
    CHECK(reg.cells.size() == 14);
    const auto& cell = reg.cells.at(3);
    CHECK(cell.port == "D(1)");
    CHECK(cell.pin == "B");
    CHECK(cell.control == 2);
    CHECK(cell.disable == 0);
    CHECK(cell.safe == "0");
    CHECK(cell.result == "Z");
    CHECK(reg.opcodes.at("EXTEST_PULSE") == "101");
    for (const auto& [from, to] : std::vector<TestNetPair>{{"EN, AUX, OFF", "EN, AUX, OFF, EXTRA"},
                                                           {"(101)", "(111)"},
                                                           {"(101)", "(000)"},
                                                           {"is 15;", "is 13;"},
                                                           {"(101)", "(1X1)"},
                                                           {"(101)", "(010)"},
                                                           {"(101)", "(01)"},
                                                           {"BC_1, *, control, 1", "BC_0, *, control, 1"},
                                                           {"AC_1, D(2)", "AC_1, D(9)"},
                                                           {"1, Z", "1, PULL1"},
                                                           {"control, 1", "internal, 1"},
                                                           {"13 (BC_6", "12 (BC_6"},
                                                           {"bidir, X, 0, 1", "bidir, X, 0, 2"},
                                                           {"EN, output3", "EN, input"},
                                                           {"PRELOAD", "UNDEFINED"},
                                                           {"(010)", "(010), PRELOAD(000)"}}) {
        auto b = fixture();
        replace(b.chain.front().bsdl, from, to);
        CHECK_THROWS_AS(generate(b), std::invalid_argument);
    }
}

TEST_CASE("Every shift holds its outputs and every accessible fault has a capture", "[973]") {
    const auto b = fixture();
    const auto p = generate(b);
    accepted(p);
    const auto& proof = p.proof;
    REQUIRE(proof.accessible == std::vector<std::string>{"BUS", "DATA", "TX+", "TX-"});
    CHECK(proof.excluded == std::vector<std::string>{"AUX", "ENABLE", "SLEEP"});
    CHECK(proof.stuck_at == 8);
    CHECK(proof.bridges == 6);
    REQUIRE(proof.trace.size() == 13);
    CHECK(p.svf.starts_with("ENDIR IDLE;\nENDDR IDLE;\nSIR 6 TDI (12);\n"));
    CHECK(p.svf.find("SIR 6 TDI (2D);") != std::string::npos);
    CHECK(p.svf.find("RUNTEST IDLE 2 TCK") != std::string::npos);
    CHECK(p.stapl.find("IRSCAN 6, $2D;") != std::string::npos);
    CHECK(p.stapl.find("COMPARE $") != std::string::npos);
    detail::JsonValue report;
    std::string error;
    REQUIRE(detail::StrictJsonParser(p.json).parse(report, error));
    CHECK(report.obj_val.at("scans").arr_val.size() == p.scans.size());
    // Decode each exported word independently, including the non-byte boundary.
    std::size_t svf = 0, jam = 0;
    auto read_word = [](const std::string& text, std::size_t& pos, const std::string& prefix) {
        const auto start = text.find(prefix, pos);
        REQUIRE(start != text.npos);
        pos = start + prefix.size();
        return std::stoul(text.substr(pos), nullptr, 16);
    };
    std::size_t step = 0;
    std::vector<std::string> rows;
    for (std::size_t i = 0; i < p.scans.size(); ++i) {
        const auto& s = p.scans[i];
        const auto& w = proof.trace[i];
        const auto& js = report.obj_val.at("scans").arr_val.at(i).obj_val;
        CHECK(js.at("tdi").str_val == s.tdi);
        const auto word = std::stoul(std::string(s.tdi.rbegin(), s.tdi.rend()), nullptr, 2);
        CHECK(read_word(p.svf, svf, "TDI (") == word);
        CHECK(read_word(p.stapl, jam, "SCAN " + std::to_string(s.tdi.size()) + ", $") == word);
        if (w.mask.find('1') != w.mask.npos) {
            const auto mask = std::stoul(std::string(w.mask.rbegin(), w.mask.rend()), nullptr, 2);
            const auto tdo = std::stoul(std::string(w.expected.rbegin(), w.expected.rend()), nullptr, 2);
            CHECK(read_word(p.svf, svf, "TDO (") == tdo);
            CHECK(read_word(p.svf, svf, "MASK (") == mask);
            CHECK(read_word(p.stapl, jam, "COMPARE $") == tdo);
            CHECK(read_word(p.stapl, jam, ", $") == mask);
        }
        CHECK(w.capture == step++);
        std::string shift(s.tdi.size(), 'X');
        for (const auto tdi : s.tdi) {
            shift.erase(0, 1);
            shift.push_back(tdi);
            CHECK(step++ < w.update);
        }
        CHECK(shift == s.tdi);
        CHECK(w.update == step++);
        if (w.pulse) step += 2;
        if (!s.instruction) {
            for (int offset : {0, 15}) {
                CHECK(shift.substr(offset + 8, 7) == "1010100");
                CHECK(w.mask.substr(offset + 8, 7) == "0000000");
            }
        }
        if (w.drivers.empty()) continue;
        REQUIRE(w.drivers.size() == 4);
        REQUIRE(w.probes.size() == 1);
        CHECK(w.probes.front().pin == 7);
        const bool first = w.drivers.at("BUS").first == "U1";
        const auto rx = first ? 15 : 0;
        const auto tx = first ? 0 : 15;
        std::string row;
        for (int pin : {1, 3, 5, 7}) {
            const char level = p.scans[i - 1].tdi[tx + pin];
            if (pin == 3)
                CHECK(w.probes.front().high == (level == '1'));
            else {
                CHECK(w.mask[rx + pin] == '1');
                CHECK(w.expected[rx + pin] == level);
            }
            row += level;
        }
        CHECK(row[2] != row[3]);
        rows.push_back(row);
    }
    CHECK(proof.steps == step);
    CHECK(step == 388);
    REQUIRE(rows.size() == 8);
    for (int x = 0; x < 4; ++x) {
        for (char stuck : {'0', '1'})
            CHECK(std::any_of(rows.begin(), rows.end(), [&](const auto& row) { return row[x] != stuck; }));
        for (int y = x + 1; y < 4; ++y)
            CHECK(std::any_of(rows.begin(), rows.end(), [&](const auto& row) { return row[x] != row[y]; }));
    }
}

TEST_CASE("Reject a modified serial stream at the first unsafe update", "[973]") {
    const auto b = fixture();
    const auto p = generate(b);
    accepted(p);
    auto inject = [&](std::size_t index, std::size_t pos, std::string reason, std::string net, SwapPad pin) {
        auto scans = p.scans;
        auto& c = scans[index].tdi[pos];
        c = c == '1' ? '0' : '1';
        const auto f = check(b, scans).failure;
        REQUIRE(f);
        CHECK(f->scan == index);
        CHECK(f->step == p.proof.trace[index].update);
        CHECK(f->reason == reason);
        CHECK(f->net == net);
        CHECK(f->pin == pin);
    };
    inject(3, 15, "multiple drivers", "BUS", {"U2", "A"});
    inject(3, 12, "unpowered rail", "SLEEP", {"U2", "G"});
    inject(3, 8, "actuator enabled", "ENABLE", {"U1", "E"});
    inject(3, 10, "masked cell", "AUX", {"U1", "F"});
    inject(3, 11, "masked cell", "AUX", {"U1", "F"});
    inject(3, 14, "masked cell", "", {"U1", "#14"});
    inject(3, 7, "invalid differential drive", "TX+", {"U1", "C"});
    inject(2, 1, "wrong instruction", "", {});
    inject(1, 0, "missing release frame", "BUS", {"U1", "A"});
    auto scans = p.scans;
    scans.erase(scans.begin() + 7);
    auto f = check(b, scans).failure;
    REQUIRE(f);
    CHECK(f->reason == "handoff without release");
    CHECK(f->scan == 7);
    CHECK(f->net == "BUS");
    CHECK(f->pin == SwapPad{"U2", "A"});
    scans.front().tdi.pop_back();
    CHECK(check(b, scans).failure->reason == "invalid scan");
    CHECK(check(b, {}).failure->reason == "incomplete sequence");
}

TEST_CASE("Power, direction, isolation and actuator guards apply before export", "[973]") {
    auto b = fixture();
    const auto scans = generate(b).scans;
    SECTION("Powered voltage boundary") {
        b.pads.at({"U2", "B"}).mv = 3300;
        const auto f = check(b, scans).failure;
        REQUIRE(f);
        CHECK(f->reason == "voltage domain mismatch");
        CHECK(f->net == "DATA");
        CHECK(f->pin == SwapPad{"U2", "B"});
        CHECK(generate(b).proof.accessible.size() == 3);
    }
    SECTION("Weak sources can back-drive a receiver") {
        b.pads.at({"U2", "A"}).rail = "OFF";
        const auto p = generate(b);
        REQUIRE(p.proof.failure);
        CHECK(p.proof.failure->step == 0);
        CHECK(p.svf.empty());
        CHECK(p.stapl.empty());
        CHECK(p.json.empty());
    }
    SECTION("A missing or opposed pull cannot hold the gate") {
        b.pads.at({"U1", "E"}).pull_up = true;
        CHECK(check(b, scans).failure->reason == "opposed pulls");
        b.pads.at({"U1", "E"}).pull_up.reset();
        b.pads.at({"U2", "E"}).pull_up.reset();
        CHECK(check(b, scans).failure->reason == "unsafe actuator level");
    }
    SECTION("A disconnected off-rail receiver cannot observe data") {
        b.isolated.insert({"U2", "G"});
        b.isolated.insert({"U2", "C"});
        b.contacts.front().rejection = "blocked";
        const auto p = generate(b);
        accepted(p);
        CHECK(p.proof.accessible == std::vector<std::string>{"BUS"});
    }
    SECTION("Drive ownership is explicit") {
        b.permit.erase({"U1", "B"});
        CHECK(check(b, scans).failure->reason == "no scan ownership");
        b.pads.at({"U1", "A"}).owner = cosynth::Drive::High;
        b.pads.at({"U2", "A"}).owner = cosynth::Drive::DrainLow;
        CHECK(check(b, scans).failure->reason == "multiple drivers");
    }
    SECTION("No output can escape a shared control mask") {
        for (auto& d : b.chain) replace(d.bsdl, "X, 10, 1", "X, 0, 1");
        const auto p = generate(b);
        accepted(p);
        CHECK(p.proof.accessible.size() == 3);
        CHECK(check(b, scans).failure->reason == "masked cell");
    }
    SECTION("A late control cell cannot override disable zero with safe one") {
        for (auto& d : b.chain) {
            replace(d.bsdl, "2 (BC_2, *, controlr, 0)", "14 (BC_2, *, controlr, 1)");
            replace(d.bsdl, "0, 2, 0, Z", "0, 14, 0, Z");
        }
        const auto p = generate(b);
        accepted(p);
        CHECK(p.scans[1].tdi[14] == '0');
        CHECK(p.scans[1].tdi[29] == '0');
        CHECK(p.scans[3].tdi[14] == '1');
        CHECK(p.scans[3].tdi[29] == '0');
    }
    SECTION("EXTEST removes the functional clamp on a masked output") {
        b.clamps["AUX"] = false;
        b.pads.at({"U1", "F"}).owner = cosynth::Drive::Low;
        const auto f = check(b, scans).failure;
        REQUIRE(f);
        CHECK(f->reason == "unsafe actuator level");
        CHECK(f->scan == 2);
    }
    SECTION("Only a safe fixed output can hold an actuator") {
        replace(b.chain.front().bsdl, "EN, output3, 0, 8, 1, Z", "EN, output2, 0");
        accepted(generate(b));
        replace(b.chain.front().bsdl, "EN, output2, 0", "EN, output2, 1");
        CHECK_THROWS_AS(generate(b), std::invalid_argument);
    }
    SECTION("DC-only chain and no accessible nets") {
        b.differential.clear();
        b.permit.clear();
        const auto p = generate(b);
        accepted(p);
        CHECK(p.proof.accessible.empty());
        CHECK(p.svf.find("SIR 6 TDI (00);") != std::string::npos);
        CHECK(p.svf.find("RUNTEST") == std::string::npos);
    }
}

TEST_CASE("Three runs at one and four concurrent callers give the same bytes", "[973]") {
    const auto b = fixture();
    const auto reference = generate(b);
    accepted(reference);
    for (int threads : {1, 4}) {
        for (int repeat = 0; repeat < 3; ++repeat) {
            std::vector<std::future<Program>> jobs;
            for (int t = 0; t < threads; ++t)
                jobs.push_back(std::async(std::launch::async, [&] { return generate(b); }));
            for (auto& job : jobs) {
                const auto p = job.get();
                CHECK(p.svf == reference.svf);
                CHECK(p.stapl == reference.stapl);
                CHECK(p.json == reference.json);
            }
        }
    }
}

} // namespace
