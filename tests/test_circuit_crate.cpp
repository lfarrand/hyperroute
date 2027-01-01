// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2027 Lee Farrand
#include "kr/circuit_crate.hpp"

#include "kr/em3d_blackbox_comp.hpp"
#include "kr/hw_fw_fpga_cosynth.hpp"
#include "kr/input_sha256.hpp"

#include <catch2/catch_test_macros.hpp>
#include <catch2/matchers/catch_matchers.hpp>
#include <algorithm>
#include <stdexcept>

namespace {
using namespace kr;
using namespace kr::crate;
using std::string;

constexpr EcoSeed seed{1, 9, 6, 3};

Module part(string id, string version = "1.0.0") {
    Module m;
    m.name = id;
    m.version = version;
    m.thermal = {310000, 320000, 500, 10000, 350000, 5000};
    m.em = {20, 10, 60, 30, 1000, 20};
    m.fab = {1500, 1700, 4, 100, 100, 200, 5000, 4000, 3000};
    m.files = {{"block.bin", string("data\0\n", 6) + id}};
    return m;
}

Catalog catalog(const std::vector<Module>& parts, Strings roots) {
    Catalog c;
    c.roots = std::move(roots);
    for (const auto& m : parts) {
        c.trusted_keys[m.name] = eco_public_key(seed);
        c.archives.push_back(pack(m, seed));
    }
    return c;
}

struct Project {
    Module pmic = part("pmic"), mcu = part("mcu"), rf = part("rf"), motor = part("motor");
    kr::crate::Board b{};
    Project() {
        pmic.supplies = {{"IO", 3200, 3400, 500, 800}};
        mcu.dependencies = {{"pmic", "^1.0.0"}};
        rf.dependencies = {{"mcu", "~1.0.0"}};
        motor.dependencies = {{"pmic", ">=1.0.0 <2.0.0"}};
        mcu.loads = {{"IO", "G", 3100, 3500, 100, 50, 10, 6000}};
        rf.loads = {{"IO", "G", 3100, 3500, 100, 100, 20, 6000}};
        motor.loads = {{"IO", "G", 3100, 3500, 300, 400, 300, 30000}};
        mcu.pads = {{"SPI", "U1", "PA1", true, 3200, 3400, 500, 300, 50, 4000, 2}};
        rf.pads = {{"SPI", "U2", "A1", false, 3100, 3500, 450, 250, 50, 2000, 0}};
        motor.pads = rf.pads;
        motor.pads.front().ref = "U3";
        b.returns = {{"G", {10, 20}}, {"M", {10, 20}}};
        for (auto id : {"pmic", "mcu", "rf", "motor"}) b.sites[id] = {5000, 4000, 3000, 1000, 20};
        b.ambient_mk = 300000;
        b.edge_mk = 310000;
        b.coupling_mk_per_w = 3000;
        b.thickness_um = 1600;
        b.layers = 4;
        b.trace_um = b.space_um = 100;
        b.drill_um = 200;
    }
    void isolate() {
        motor.loads.front().path = "M";
        motor.loads.front().extra_inrush_ma = 150;
        motor.loads.front().slew_ma_per_us = 50;
    }
    Catalog inputs() const {
        return catalog({pmic, motor, mcu, rf}, {{"rf", "1.0.0"}, {"motor", "=1.0.0"}});
    }
    Proof run() const {
        auto c = inputs();
        return prove(c, resolve(c), b);
    }
};

Bound find(const Proof& p, const string& domain, const string& rule, const string& id) {
    auto it = std::find_if(p.bounds.begin(), p.bounds.end(), [&](const Bound& v) {
        return v.domain == domain && v.assumption == rule && v.consumer == id;
    });
    REQUIRE(it != p.bounds.end());
    return *it;
}

TEST_CASE("The Ed25519 signature covers every byte of the archive", "[crate]") {
    auto m = part("pmic");
    m.supplies.push_back({"IO", 3200, 3400, 500, 800});
    m.files["empty"] = "";
    auto bytes = pack(m, seed);
    const Strings keys{{m.name, eco_public_key(seed)}};
    REQUIRE(bytes == pack(m, seed));
    CHECK(unpack(bytes, keys).files == m.files);
    CHECK_THROWS(unpack(bytes, {}));
    CHECK_THROWS(unpack(bytes, {{m.name, eco_public_key({})}}));
    CHECK_THROWS(unpack(bytes + "x", keys));
    CHECK_THROWS(unpack(bytes.substr(1), keys));
    for (std::size_t i = 0; i < bytes.size(); ++i) {
        CAPTURE(i);
        bytes[i] ^= 1;
        CHECK_THROWS_AS(unpack(bytes, keys), std::invalid_argument);
        bytes[i] ^= 1;
    }
    bytes.resize(bytes.size() - 128);
    bytes.back() ^= 1;
    CHECK_THROWS_WITH(unpack(bytes + eco_sign(seed, bytes), keys), "File digest mismatch");
    m.files["../escape"] = "x";
    CHECK_THROWS(pack(m, seed));
    m.files.clear();
    CHECK_THROWS(pack(m, seed));
    m.files["bad.hremcomp"] = "x";
    CHECK_THROWS(pack(m, seed));
    m.files = {{"bad.hrintent.json", "{}"}};
    CHECK_THROWS(pack(m, seed));
}

TEST_CASE("SemVer selection revisits earlier choices and rejects cycles", "[crate]") {
    auto a = part("a", "0.2.1"), newer = part("a", "0.2.2"), b = part("b");
    b.dependencies = {{"a", ">0.2.0 <=0.2.1"}};
    auto c = catalog({a, newer, b, part("a", "0.3.0")}, {{"a", "^0.2.0"}, {"b", "1.0.0"}});
    auto lock = resolve(c);
    CHECK(lock.find("crate a 0.2.1 " + input_sha256(c.archives.front())) != string::npos);
    c.roots.erase("b");
    CHECK(resolve(c).find("crate a 0.2.2 ") != string::npos);
    c.roots["a"] = "~0.2.1";
    CHECK(resolve(c).find("crate a 0.2.2 ") != string::npos);
    c.roots["a"] = "^0.0.1";
    CHECK_THROWS(resolve(c));
    c.roots["a"] = ">=0.2.1";
    CHECK(resolve(c).find("crate a 0.3.0 ") != string::npos);
    c.archives.push_back(c.archives[0]);
    CHECK_THROWS(resolve(c));
    newer.dependencies = {{"b", "1.0.0"}};
    b.dependencies = {{"a", "^0.2.1"}};
    c = catalog({newer, b}, {{"a", "^0.2.1"}});
    CHECK_THROWS(resolve(c));
    c.archives.push_back(pack(a, seed));
    CHECK(resolve(c).find("crate b ") == string::npos);
    c.roots["missing"] = "2.0.0";
    CHECK_THROWS(resolve(c));
    CHECK_THROWS(resolve(c, 0));
    for (auto bad : {"1.2", "01.2.3", "1.2.3-", "1.2.3+", "1.2.3-01", "1.2.3+a..b",
                     "1.2.3-tail_", "1.2.3.4", "1.2.3\n", "1.2.3-A."}) {
        CHECK_THROWS(pack(part("a", bad), seed));
    }
    c = catalog({part("a", "1.0.0-rc.2"), part("a", "1.0.0-rc.10+sha.1"), part("a", "1.0.0-rc.1")},
                {{"a", ">=1.0.0-rc.1 <1.0.0"}});
    CHECK(resolve(c).find("crate a 1.0.0-rc.10+sha.1 ") != string::npos);
    c.roots["a"] = ">=0.0.1";
    CHECK_THROWS(resolve(c));
    c.roots["a"] = "==1.0.0";
    CHECK_THROWS(resolve(c));
}

TEST_CASE("Regulator and return proofs use simultaneous worst cases", "[crate]") {
    Project p;
    auto bad = p.run();
    REQUIRE_FALSE(bad.passed());
    auto overload = find(bad, "power", "inrush-mA", "pmic");
    CHECK(overload.providers == "mcu,motor,rf");
    CHECK(overload.margin() == -250);
    CHECK(find(bad, "power", "steady-mA", "pmic").margin() == 0);
    for (auto id : {"mcu", "rf"}) {
        auto bounce = find(bad, "power", "bounce-uV", id);
        CHECK(bounce.providers == "mcu,motor,rf");
        CHECK(bounce.margin() == -11100);
    }
    p.pmic.supplies.front().peak_ma = 1050;
    CHECK_FALSE(p.run().passed());
    p.pmic.supplies.front().peak_ma = 800;
    p.isolate();
    auto c = p.inputs();
    auto lock = resolve(c);
    REQUIRE(verify_lock(c, lock));
    auto proof = prove(c, lock, p.b);
    REQUIRE(proof.passed());
    CHECK(find(proof, "power", "bounce-uV", "rf").margin() == 1900);
    CHECK(find(proof, "thermal", "junction-uK", "rf").actual == 319500000);
    CHECK(find(proof, "em", "near-uV/m", "rf").margin() == 0);
    CHECK(replay(c, p.b, proof));
    for (int i = 0; i < 3; ++i) {
        std::rotate(c.archives.begin(), c.archives.begin() + 1, c.archives.end());
        for (unsigned threads : {1u, 4u}) {
            CHECK(resolve(c, threads) == lock);
            CHECK(prove(c, lock, p.b, threads) == proof);
        }
    }
    proof.bounds.back().limit++;
    CHECK_FALSE(replay(c, p.b, proof));
    lock.back() ^= 1;
    CHECK_FALSE(verify_lock(c, lock));
    CHECK_THROWS(prove(c, lock, p.b));
    c.archives.back().back() ^= 1;
    CHECK_THROWS(resolve(c, 4));
}

TEST_CASE("Signed assumptions reject violations in each domain", "[crate]") {
    Project p;
    p.isolate();
    p.motor.loads.front().steady_ma++;
    p.pmic.supplies.front().low_mv = 3099;
    p.rf.pads.front().low_mv = 3201;
    p.rf.pads.front().setup_ps++;
    p.rf.pads.front().hold_ps++;
    p.rf.pads.front().skew_ps--;
    p.rf.pads.front().capacitance_ff++;
    p.mcu.pads.front().fanout--;
    p.b.ambient_mk = 310001;
    p.b.edge_mk = 320001;
    p.rf.thermal.junction_mk = 329500;
    p.rf.thermal.coupled_mk = 4499;
    p.motor.em.near_uv_m++;
    p.motor.em.far_uv_m++;
    p.b.sites.at("rf").shield_db--;
    p.b.sites.at("rf").keepaway_um--;
    p.b.sites.at("rf").height_um--;
    p.b.layers--;
    p.b.thickness_um = 1701;
    p.b.trace_um--;
    p.b.space_um--;
    p.b.drill_um--;
    auto proof = p.run();
    REQUIRE_FALSE(proof.passed());
    CHECK(find(proof, "power", "steady-mA", "pmic").margin() == -1);
    CHECK(find(proof, "power", "low-mV", "mcu").margin() == -1);
    for (auto rule : {"low-mV", "setup-ps", "hold-ps", "skew-ps"})
        CHECK(find(proof, "signal", rule, "rf").margin() == -1);
    for (auto rule : {"load-fF", "fanout"})
        CHECK(find(proof, "signal", rule, "mcu").margin() == -1);
    for (auto rule : {"ambient-mK", "edge-mK", "coupling-uK", "junction-uK"})
        CHECK(find(proof, "thermal", rule, "rf").margin() < 0);
    for (auto rule : {"near-uV/m", "far-uV/m", "shield-dB", "keepaway-um"})
        CHECK(find(proof, "em", rule, "rf").margin() == -1);
    for (auto rule : {"thickness-high-um", "layers", "trace-um", "space-um", "drill-um", "height-um"})
        CHECK(find(proof, "fab", rule, "rf").margin() == -1);
}

TEST_CASE("Missing and multiple providers cannot give a vacuous proof", "[crate]") {
    Project p;
    p.isolate();
    p.b.returns.erase("G");
    p.b.sites.erase("motor");
    p.motor.pads = p.rf.pads;
    p.rf.pads.front().driver = true;
    p.pmic.supplies.clear();
    auto proof = p.run();
    CHECK(find(proof, "power", "one-source", "mcu,motor,rf").margin() == -1);
    CHECK(find(proof, "power", "return", "mcu").margin() == -1);
    CHECK(find(proof, "signal", "one-driver", "mcu,motor,rf").margin() == -1);
    CHECK(find(proof, "signal", "pad-owner", "rf").margin() == -1);
    CHECK(find(proof, "fab", "site", "motor").margin() == -1);
    p.b.coupling_mk_per_w = 1000001;
    CHECK_THROWS(p.run());
}

TEST_CASE("The crate uses the native EM, intent and temporal power readers", "[crate]") {
    Project p;
    p.isolate();
    EmComponent em;
    em.high_m = {.004, .004, .002};
    em.divisions = {2, 2, 1};
    em.ports.push_back({{0, .001, .000035}, {0, .001, .000535}, -1, 50});
    em.samples = em_component_snp("# GHz S RI R 50\n2.4 0 -.125", em.ports);
    em.currents.resize(16);
    em.currents.back().m[0] = EmPhasor{1};
    p.rf.files["antenna.hremcomp"] = export_hremcomp(em);
    auto& intent = p.rf.files["rf.hrintent.json"];
    intent = R"({"schema_version":1,"requirements":[
        {"id":"a","metric":"min_sequence_us","object":"CORE:IO","limit":100},
        {"id":"b","metric":"min_clearance_nm","object":"IO","limit":100000,
         "standard":"board","working_mv":3300}]})";
    CHECK_FALSE(p.run().passed());
    cosynth::Power power{{100, 12, 5,
                          {{"CORE", 1800, {900, 900}, {900, 900}, 1500, 1600, 1900, 2000},
                           {"IO", 3300, {1650, 1650}, {1650, 1650}, 2900, 3000, 3400, 3600, {{0}}}},
                          {}, {{{0, 1}, {0, 1}, {1, 1}}}},
                         ai_design::IntentContract::parse(intent)};
    p.b.power = &power;
    REQUIRE(p.run().passed());
    p.b.space_um--;
    CHECK(find(p.run(), "fab", "intent-space-nm", "rf").margin() == -1000);
    power.tree.rails.back().enable.clear();
    CHECK(find(p.run(), "power", "intent-sequence", "rf").margin() == -1);
    cosynth::Files incomplete;
    p.b.firmware = &incomplete;
    CHECK_THROWS(p.run());
}
} // namespace
