// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2027 Lee Farrand
#include "kr/bond_burial_gate.hpp"
#include "strict_json.hpp"

#include <catch2/catch_test_macros.hpp>

#include <array>
#include <limits>
#include <stdexcept>

namespace {
using namespace kr::burial;

Plan stack() {
    // Two interfaces. The first bond removes P1. The cap hides both pads.
    Access face{std::vector<Layer>{}, 35, {"P1", "P2"}};
    Access middle{std::vector<Layer>{{"resin", 12}}, 30, {"P2"}};
    Access cap{std::vector<Layer>{{"resin", 12}, {"glass", 18}}, 25, {}};
    Envelope optical{10, 25, 5, 15000, 10000, {{"resin", {{12, 500}}}}};
    Envelope acoustic{30, 25, 8, 15000, 10000,
                      {{"resin", {{10, 1000}, {15, 2000}}}, {"glass", {{18, 3000}}}}};
    Plan p;
    p.stages = {{"align", false, {{"AB", face}}},
                {"bond AB", true, {{"AB", face}}},
                {"align C", false, {{"AB", middle}, {"BC", face}}},
                {"bond BC", true, {{"AB", cap}, {"BC", middle}}}};
    p.calibrations = {{"O", {Method::optical, Fault::void_, optical}},
                      {"A", {Method::acoustic, Fault::void_, acoustic}},
                      {"X", {Method::xray, Fault::crack, acoustic}},
                      {"D", {Method::acoustic, Fault::delamination, acoustic}},
                      {"E", {Method::continuity, Fault::open, {}}},
                      {"S", {Method::continuity, Fault::short_, {}}}};
    p.targets = {{"v", "AB", Fault::void_, 1, 3, 8, {}, {}},
                 {"o", "AB", Fault::open, 0, 3, 0, "P1", {}},
                 {"c", "BC", Fault::crack, 2, 3, 8, {}, {}},
                 {"s", "BC", Fault::short_, 3, 3, 0, "P2", {}}};
    return p;
}

Plan buried() {
    Plan p = stack();
    p.targets.resize(1);
    auto& t = p.targets.front();
    t.onset_stage = 3;
    t.opportunities[3] = {{"A", true, {}}};
    return p;
}

std::string status(const Plan& p) {
    const auto report = audit_bond_burial(p);
    const auto& f = report.bonds.back().findings.at(0);
    REQUIRE(report.blocked() == !f.last_observation);
    return f.attempts.back().status;
}

// Independent oracle. Bit k denotes one available instrument at stage k.
// These masks come from the stack drawing, not from the envelope evaluator.
// At AB only the post-onset surface scan and the two P1 checks are valid.
// At BC the new crack and short can also be tested.
std::optional<std::size_t> latest(unsigned mask) {
    if (mask & 8) return 3;
    if (mask & 4) return 2;
    if (mask & 2) return 1;
    if (mask & 1) return 0;
    return {};
}

}  // namespace

TEST_CASE("Bond burial agrees with every three-layer schedule", "[bond_burial]") {
    auto p = stack();
    // All subsets of 12 candidate operations. Each target has one instrument
    // at each stage where its interface exists. Include pre-onset operations.
    for (unsigned mask = 0; mask < 4096; ++mask) {
        for (unsigned i = 0; i < 4; ++i) {
            p.targets[0].opportunities[i] = {{i == 3 ? "A" : "O", bool(mask & (1u << i)), {}}};
            p.targets[1].opportunities[i] = {{"E", bool(mask & (16u << i)), "P1"}};
            if (i < 2) continue;
            p.targets[2].opportunities[i] = {{"X", bool(mask & (64u << i)), {}}};
            p.targets[3].opportunities[i] = {{"S", bool(mask & (256u << i)), "P2"}};
        }
        const auto r = audit_bond_burial(p);
        CAPTURE(mask);
        REQUIRE(r.bonds.size() == 2);
        const std::array<unsigned, 4> choices{mask, mask >> 4, mask >> 6, mask >> 8};
        const std::array<unsigned, 4> available{0b1010, 0b0011, 0b1100, 0b1000};
        bool blocked = false;
        for (const auto& b : r.bonds) {
            const unsigned prefix = b.stage == 1 ? 3 : 15;
            const unsigned count = b.stage == 1 ? 2 : 4;
            REQUIRE(b.findings.size() == count);
            std::size_t structural = 0, electrical = 0;
            for (unsigned j = 0; j < count; ++j) {
                const auto valid = available[j] & prefix;
                const auto expected = latest(choices[j] & valid);
                REQUIRE(b.findings[j].last_observation == expected);
                REQUIRE(b.findings[j].last_access == latest(valid));
                REQUIRE(b.findings[j].onset_stage == p.targets[j].onset_stage);
                REQUIRE(b.findings[j].through_stage == b.stage);
                if (expected) ++(j % 2 ? electrical : structural);
            }
            REQUIRE(b.structural.required == count / 2);
            REQUIRE(b.electrical.required == count / 2);
            REQUIRE(b.structural.covered == structural);
            REQUIRE(b.electrical.covered == electrical);
            REQUIRE(b.blocked() == (structural + electrical < count));
            blocked |= b.blocked();
        }
        REQUIRE(r.blocked() == blocked);
    }
}

TEST_CASE("Bond burial separates a benign void from a buried open", "[bond_burial]") {
    auto p = stack();
    p.targets.resize(2);
    auto& v = p.targets[0];
    v.opportunities = {{0, {{"O", true, {}}}}, {1, {{"E", true, "P1"}}}, {3, {{"A", true, {}}}}};
    auto& o = p.targets[1];
    o.opportunities = {{1, {{"E", false, "P1"}}}, {2, {{"E", true, "P1"}}}};
    auto r = audit_bond_burial(p);
    REQUIRE(r.blocked());
    const auto& first = r.bonds.front();
    REQUIRE(first.structural.covered == 0);
    REQUIRE(first.electrical.covered == 0);
    const auto& void_row = first.findings.front();
    REQUIRE(void_row.onset_stage == 1);
    REQUIRE(void_row.through_stage == 1);
    REQUIRE_FALSE(void_row.last_observation);
    REQUIRE(void_row.attempts.at(0).status == "wrong_modality");
    REQUIRE(first.findings[1].last_access == 1);
    REQUIRE(r.bonds.back().findings[1].attempts[2].status == "pad_inaccessible");
    REQUIRE(r.bonds.back().structural.covered == 1);
    REQUIRE(r.bonds.back().electrical.covered == 0);
    o.opportunities[1][0].scheduled = true;
    r = audit_bond_burial(p);
    REQUIRE(r.bonds[0].electrical.covered == 1);
    REQUIRE(r.bonds[0].structural.covered == 0);
    REQUIRE_FALSE(r.bonds[1].blocked());
    REQUIRE(r.blocked());
    REQUIRE(r.json().find(R"("last_observation":null)") != std::string::npos);
    v.opportunities[1].push_back({"O", true, {}});
    REQUIRE_FALSE(audit_bond_burial(p).blocked());
    o.opportunities[1][0].pad = "P2";
    REQUIRE(audit_bond_burial(p).blocked());
}

TEST_CASE("Bond burial enforces measured imaging limits", "[bond_burial]") {
    auto p = buried();
    auto& a = p.stages[3].interfaces.at("AB");
    auto& e = *p.calibrations.at("A").imaging;
    REQUIRE(status(p) == "observed");  // Equality at all five limits.
    SECTION("optical") {
        p.targets[0].opportunities[3][0].calibration = "O";
        REQUIRE(status(p) == "depth_exceeded");
    }
    SECTION("acoustic") {
        a.overburden->back().thickness_um = 19;
        REQUIRE(status(p) == "depth_exceeded");
    }
    SECTION("X-ray") {
        p.targets[0].fault = Fault::crack;
        p.targets[0].opportunities[3][0].calibration = "X";
        REQUIRE(status(p) == "observed");
        a.overburden->back().thickness_um = std::numeric_limits<int>::max();
        REQUIRE(status(p) == "depth_exceeded");
    }
    SECTION("aperture") {
        a.aperture_um = 24;
        REQUIRE(status(p) == "aperture_below_limit");
        a.aperture_um.reset();
        REQUIRE(status(p) == "missing_aperture");
    }
    SECTION("size") {
        p.targets[0].feature_um = 7;
        REQUIRE(status(p) == "feature_below_limit");
    }
    SECTION("cumulative SNR and upper bin") {
        ++*e.min_snr_mdb;
        REQUIRE(status(p) == "snr_below_limit");
        a.overburden->front().thickness_um = 10;
        REQUIRE(status(p) == "observed");
    }
    SECTION("withheld material data") {
        e.loss_mdb.erase("glass");
        REQUIRE(status(p) == "missing_attenuation");
        a.overburden->back().thickness_um.reset();
        REQUIRE(status(p) == "missing_thickness");
        a.overburden.reset();
        REQUIRE(status(p) == "missing_overburden");
    }
    SECTION("nonphysical or truncated calibration") {
        e.loss_mdb["resin"][15] = 999;
        REQUIRE(status(p) == "invalid_attenuation");
        e.loss_mdb["resin"].erase(15);
        REQUIRE(status(p) == "attenuation_out_of_range");
        e.min_feature_um = 0;
        REQUIRE(status(p) == "invalid_calibration");
    }
    SECTION("withheld SNR limit") {
        e.min_snr_mdb.reset();
        REQUIRE(status(p) == "invalid_calibration");
    }
    SECTION("withheld continuity calibration") {
        auto& t = p.targets[0];
        t.fault = Fault::open;
        t.pad = "P2";
        t.opportunities[3] = {{"E", true, "P2"}};
        p.stages[3].interfaces.at("AB").reachable_pads.insert("P2");
        REQUIRE(status(p) == "observed");
        p.calibrations.at("E") = {};
        REQUIRE(status(p) == "missing_calibration");
        p.calibrations.erase("E");
        REQUIRE(status(p) == "missing_calibration");
        t.opportunities[3] = {{"A", true, "P2"}};
        REQUIRE(status(p) == "wrong_modality");
    }
    SECTION("withheld instrument data") {
        p.calibrations.at("A").imaging.reset();
        REQUIRE(status(p) == "missing_envelope");
        p.calibrations.erase("A");
        REQUIRE(status(p) == "missing_calibration");
    }
    SECTION("wrong defect or interface") {
        p.targets[0].fault = Fault::delamination;
        REQUIRE(status(p) == "wrong_fault");
        p.targets[0].opportunities[3][0].calibration = "D";
        REQUIRE(status(p) == "observed");
        p.stages[3].interfaces.erase("AB");
        REQUIRE(status(p) == "missing_access");
    }
}

TEST_CASE("Bond burial freezes blind predictions before scoring synthetic sections", "[bond_burial]") {
    // Synthetic held-out coupons. The program and process traveler are the
    // only inputs to the gate. The section key uses a different order.
    struct Program {
        std::string coupon;
        Fault fault;
        int size_um;
        std::size_t onset;
        std::string instrument;
        std::size_t inspection;
        int cover_um;
        bool pad_removed;
    };
    const std::vector<Program> program{
        {"K7", Fault::crack, 9, 1, "X", 1, 14, false},
        {"R4", Fault::void_, 14, 1, "E", 1, 0, false},
        {"P3", Fault::open, 0, 0, "E", 1, 0, true},
        {"A6", Fault::delamination, 12, 1, "D", 0, 11, false},
        {"F5", Fault::void_, 7, 0, "A", 1, 13, false},
        {"J2", Fault::open, 0, 0, "E", 0, 0, true},
        {"C9", Fault::void_, 11, 0, "O", 1, 11, false},
        {"T1", Fault::delamination, 13, 1, "D", 1, 13, false},
    };
    std::map<std::string, Finding> sealed;
    for (const auto& w : program) {
        auto p = stack();
        p.stages.resize(2);
        auto& a = p.stages[1].interfaces.at("AB");
        if (w.cover_um) a.overburden->push_back({"resin", w.cover_um});
        if (w.pad_removed) a.reachable_pads.clear();
        p.targets = {{w.coupon, "AB", w.fault, w.onset, 1, w.size_um, "P1",
                      {{w.inspection, {{w.instrument, true, "P1"}}}}}};
        if (w.fault == Fault::open) p.targets[0].opportunities[0] = {{"E", w.inspection == 0, "P1"}};
        const auto r = audit_bond_burial(p);
        sealed.emplace(w.coupon, r.bonds.at(0).findings.at(0));
    }

    // Independent synthetic section labels and inspection logs. A cross-section
    // establishes the fault. Only a matching inspection can detect it in time.
    struct Section {
        Fault identified;
        int measured_um;
        std::optional<std::size_t> detected;
        std::string final_status;
    };
    const std::map<std::string, Section> sections{
        {"A6", {Fault::delamination, 12, {}, "no_test"}},
        {"C9", {Fault::void_, 11, {}, "depth_exceeded"}},
        {"F5", {Fault::void_, 7, {}, "feature_below_limit"}},
        {"J2", {Fault::open, 0, 0, "no_test"}},
        {"K7", {Fault::crack, 9, 1, "observed"}},
        {"P3", {Fault::open, 0, {}, "pad_inaccessible"}},
        {"R4", {Fault::void_, 14, {}, "wrong_modality"}},
        {"T1", {Fault::delamination, 13, 1, "observed"}},
    };
    REQUIRE(sealed.size() == sections.size());
    std::size_t misses = 0;
    for (const auto& w : program) {
        CAPTURE(w.coupon);
        const auto& truth = sections.at(w.coupon);
        const auto& prediction = sealed.at(w.coupon);
        REQUIRE(w.fault == truth.identified);
        REQUIRE(w.size_um == truth.measured_um);
        REQUIRE(prediction.last_observation == truth.detected);
        REQUIRE(prediction.attempts.back().status == truth.final_status);
        if (!prediction.last_observation) ++misses;
    }
    REQUIRE(misses == 5);
    REQUIRE(sealed.at("P3").last_access == 0);
}

TEST_CASE("Bond burial yields identical JSON and findings with one and four workers", "[bond_burial]") {
    auto p = stack();
    p.targets[0].id = "void \"1\"";
    p.stages[1].id = "A\\B";
    p.targets[0].opportunities = {{1, {{"O", true, {}}}}, {3, {{"A", false, {}}}}};
    p.targets[1].opportunities = {{0, {{"E", true, "P1"}}}};
    p.targets[2].opportunities = {{2, {{"X", true, {}}}}};
    p.targets[3].opportunities = {{3, {{"S", false, "P2"}}}};
    const auto reference = audit_bond_burial(p);
    const auto bytes = reference.json();
    kr::detail::JsonValue parsed;
    std::string error;
    REQUIRE(kr::detail::StrictJsonParser(bytes).parse(parsed, error));
    const auto& bonds = parsed.obj_val.at("bonds").arr_val;
    REQUIRE(bonds.at(0).obj_val.at("id").str_val == p.stages[1].id);
    REQUIRE_FALSE(bonds[0].obj_val.at("blocked").bool_val);
    REQUIRE(bonds.at(1).obj_val.at("blocked").bool_val);
    const auto& rows = bonds[1].obj_val.at("findings").arr_val;
    REQUIRE(rows.at(0).obj_val.at("target").str_val == p.targets[0].id);
    REQUIRE(rows[0].obj_val.at("last_access").int_val == 3);
    REQUIRE(rows[0].obj_val.at("last_observation").int_val == 1);
    REQUIRE(rows.at(1).obj_val.at("last_observation").is_int);
    REQUIRE(rows[1].obj_val.at("last_observation").int_val == 0);
    for (auto threads : {1, 4}) {
        for (int run = 0; run < 3; ++run) {
            const auto r = audit_bond_burial(p, threads);
            REQUIRE(r.json() == bytes);
            for (std::size_t i = 0; i < r.bonds.size(); ++i)
                REQUIRE(r.bonds[i].findings == reference.bonds[i].findings);
        }
    }
}

TEST_CASE("Bond burial closes a short interval at the next bond", "[bond_burial]") {
    auto p = buried();
    auto& t = p.targets[0];
    t.onset_stage = t.through_stage = 0;
    t.opportunities[1] = {{"O", true, {}}};
    auto r = audit_bond_burial(p);
    REQUIRE(r.bonds.front().blocked());
    REQUIRE(r.bonds.front().findings.at(0).through_stage == 0);
    REQUIRE(r.bonds.back().findings.empty());
    t.opportunities[0] = {{"O", true, {}}};
    REQUIRE_FALSE(audit_bond_burial(p).blocked());
}

TEST_CASE("Bond burial rejects ambiguous orders and target identities", "[bond_burial]") {
    auto p = stack();
    SECTION("empty") { p.stages.clear(); }
    SECTION("no final gate") { p.stages.back().bond_after = false; }
    SECTION("missing manifest") { p.targets.clear(); }
    SECTION("duplicate stage") { p.stages[0].id = p.stages[1].id; }
    SECTION("duplicate target") { p.targets[0].id = p.targets[1].id; }
    SECTION("out of order") { p.targets[0].through_stage = 0; }
    SECTION("fault outside stack") { p.targets[1].through_stage = 4; }
    SECTION("test outside stack") { p.targets[2].opportunities[4] = {{"X", true, {}}}; }
    SECTION("control character") { p.targets[2].opportunities[2] = {{"X\n", true, {}}}; }
    SECTION("unspecified fault") { p.targets[0].fault = Fault::unspecified; }
    SECTION("unknown fault") { p.targets[0].fault = static_cast<Fault>(50); }
    SECTION("unknown method") {
        p.targets[3].opportunities[3] = {{"S", true, "P2"}};
        p.calibrations.at("S").method = static_cast<Method>(50);
    }
    REQUIRE_THROWS_AS(audit_bond_burial(p, 4), std::invalid_argument);
}
