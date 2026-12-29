// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#include "kr/reliability_preflight_audit.hpp"
#include "strict_json.hpp"

#include <catch2/catch_test_macros.hpp>

#include <algorithm>
#include <cmath>
#include <cstdlib>
#include <iostream>
#include <limits>
#include <numbers>
#include <stdexcept>

namespace {
using namespace kr::reliability_preflight;

Crystal oscillator() {
    Crystal c;
    c.reference = "Y1";
    c.f0_hz = 16e6;
    c.esr_ohm = 40;
    c.c0_pf = 2;
    c.cl_target_pf = 12;
    c.c1_pf = c.c2_pf = 20;
    c.c_stray_pf = 2;
    c.gm_ms = 2;
    return c;
}

double metric(const Finding& f, const std::string& name) { return f.measurements.at(name); }

TEST_CASE("Crystal startup, load and drive are independent checks", "[reliability]") {
    auto c = oscillator();
    const auto result = audit_crystal(c);
    CHECK(result.verdict == Verdict::Pass);
    CHECK(metric(result, "cl_actual_pf") == 12);
    const double gm = 4 * 40 * std::pow(2 * std::numbers::pi * 16e6 * 14e-12, 2) * 1000;
    CHECK(std::abs(metric(result, "gm_crit_ms") - gm) < 1e-12);
    CHECK(metric(result, "safety_factor") > 5);
    c.gm_ms = metric(result, "gm_crit_ms") * 5;
    CHECK(audit_crystal(c).verdict == Verdict::Pass);
    c.esr_ohm = 100;
    CHECK(audit_crystal(c).verdict == Verdict::Fail);
    c = oscillator();
    c.gm_ms.reset();
    c.r_neg_ohm = -300;
    const auto neg = audit_crystal(c);
    CHECK(neg.verdict == Verdict::Pass);
    CHECK(std::abs(metric(neg, "r_crit_ohm") - 40 * 49. / 36) < 1e-10);
    c.min_safety_factor = 6;
    CHECK(audit_crystal(c).verdict == Verdict::Fail);
    c = oscillator();
    c.cl_target_pf = 10;
    CHECK(audit_crystal(c).verdict == Verdict::Warn);
    CHECK(metric(audit_crystal(c), "cl_error_pct") == 20);
    c.drive_level_max_uw = 20;
    CHECK(audit_crystal(c).verdict == Verdict::Unassessed);
    c.i_drive_rms_a = .001;
    CHECK(audit_crystal(c).verdict == Verdict::Fail);
    CHECK(std::abs(metric(audit_crystal(c), "drive_ratio") - 2) < 1e-12);
    c.i_drive_rms_a.reset();
    c.v_osc_rms = 1;
    CHECK(audit_crystal(c).verdict == Verdict::Fail);
    c.gm_ms = .1;
    CHECK(audit_crystal(c).reason == "insufficient startup margin, drive limit exceeded");
}

TEST_CASE("Absent crystal parameters cannot pass", "[reliability]") {
    for (auto field : {&Crystal::f0_hz, &Crystal::c0_pf, &Crystal::esr_ohm, &Crystal::cl_target_pf,
                       &Crystal::c1_pf, &Crystal::c2_pf, &Crystal::c_stray_pf, &Crystal::gm_ms}) {
        auto c = oscillator();
        (c.*field).reset();
        CHECK(audit_crystal(c).verdict == Verdict::Unassessed);
    }
    auto c = oscillator();
    c.esr_ohm.reset();
    c.gm_ms.reset();
    CHECK(audit_crystal(c).reason == "missing esr_ohm, missing gm_ms or r_neg_ohm");
    c = oscillator();
    c.gm_ms = 0;
    CHECK(audit_crystal(c).reason == "invalid gm_ms");
    c = oscillator();
    c.f0_hz = 1e300;
    CHECK(audit_crystal(c).verdict == Verdict::Unassessed);
}

constexpr auto supply = Rail::Supply;
constexpr auto back = Rail::Return;
Network chain() {
    return {"src", {{"src", "PS"}, {"a", "board", .5}, {"b", "board", 1.5}},
            {{"src", "a", "J1", {{"1", supply, supply, 10, 1}, {"2", supply, supply, 30, 1},
                                 {"3", back, back, 5, 3, 5}}},
             {"a", "b", "J1", {{"1", supply, supply, 20, 2}, {"2", back, back, 10, 2}}}}};
}

const Finding& row(const Findings& rows, const std::string& audit_name, const std::string& subject,
                   const std::string& rail = "supply") {
    for (const auto& f : rows)
        if (f.audit == audit_name && f.subject == subject && f.details.at("rail") == rail) return f;
    throw std::runtime_error("missing row " + subject + " " + rail);
}

TEST_CASE("Unequal contacts and repeated boards carry both sides of daisy-chain demand", "[reliability]") {
    const auto rows = audit_network(chain());
    const auto& p1 = row(rows, "contact", "src/J1/a/1");
    const auto& p2 = row(rows, "contact", "src/J1/a/2");
    CHECK(std::abs(metric(p1, "current_a") - 1.5) < 1e-6);
    CHECK(std::abs(metric(p2, "current_a") - .5) < 1e-6);
    CHECK(std::abs(metric(p1, "drop_mv") - 15) < 1e-3);
    CHECK(std::abs(metric(p1, "power_mw") - 22.5) < 1e-6);
    CHECK(std::abs(metric(p1, "utilization_pct") - 150) < 1e-6);
    CHECK(p1.verdict == Verdict::Fail);
    CHECK(p2.verdict == Verdict::Pass);
    CHECK(row(rows, "connector", "src/J1/a").details.at("limiting_contact") == p1.subject);
    CHECK(row(rows, "connector", "src/J1/a").verdict == Verdict::Fail);
    for (const auto side : {"supply", "return"}) {
        const auto& a = row(rows, "instance", "a", side);
        const auto& b = row(rows, "instance", "b", side);
        CHECK(a.details.at("board_ref") == b.details.at("board_ref"));
        CHECK(std::abs(metric(a, "kcl_error_a")) < 1e-6);
        CHECK(std::abs(metric(b, "kcl_error_a")) < 1e-6);
        CHECK(std::abs(metric(a, "current_a") - 2) < 1e-6);
        CHECK(std::abs(metric(a, "onward_a") - 1.5) < 1e-6);
        CHECK(std::abs(metric(row(rows, "connector", "a/J1/b", side), "current_a") - 1.5) < 1e-6);
    }
    CHECK(row(rows, "instance", "b").details.at("path_to_source") == "a/J1/b/1 <- src/J1/a/1");
    CHECK(std::abs(metric(row(rows, "instance", "b"), "drop_mv") - 45) < 1e-3);
    CHECK(std::abs(metric(row(rows, "instance", "b", "return"), "drop_mv") - 35) < 1e-3);
    const auto& ret = row(rows, "contact", "src/J1/a/3", "return");
    CHECK(ret.details.at("current_from") == "a");
    CHECK(std::abs(metric(ret, "contact_power_mw") - 20) < 1e-6);
}

TEST_CASE("Mesh currents follow resistance and ratings follow ambient temperature", "[reliability]") {
    auto n = chain();
    auto& pin = n.connectors[1].contacts[0];
    pin.derating = {{20, 1}, {80, .4}};
    n.ambient_c = 50;
    CHECK(row(audit_network(n), "contact", "a/J1/b/1").verdict == Verdict::Fail);
    CHECK(std::abs(metric(row(audit_network(n), "contact", "a/J1/b/1"), "rating_a") - 1.4) < 1e-9);
    n.ambient_c = 100;
    CHECK(metric(row(audit_network(n), "contact", "a/J1/b/1"), "rating_a") == .8);
    n.instances[2].local_a = 0;
    n.instances[2].downstream_a = 1.5;
    n.connectors.push_back({"b", "src", "J2", {{"4", supply, supply, 17.5, 2}}});
    const auto rows = audit_network(n);
    // Open-circuit 45 mV into 27.5 mOhm plus 17.5 mOhm gives a 1 A bypass.
    CHECK(std::abs(metric(row(rows, "contact", "b/J2/src/4"), "current_a") - 1) < 1e-6);
    CHECK(std::abs(metric(row(rows, "instance", "b"), "drop_mv") - 17.5) < 1e-3);
    CHECK(std::abs(metric(row(rows, "instance", "b", "return"), "onward_a") - 1.5) < 1e-6);
}

TEST_CASE("Source demand and idle branches are independent of mate order", "[reliability]") {
    auto n = chain();
    n.instances[0].local_a = .25;
    n.instances[1].local_a = n.instances[2].local_a = 0;
    for (auto& c : n.connectors) std::swap(c.from, c.to);
    const auto rows = audit_network(n);
    for (const auto rail : {"supply", "return"}) {
        CHECK(metric(row(rows, "instance", "src", rail), "current_a") == .25);
        CHECK(metric(row(rows, "instance", "src", rail), "kcl_error_a") == 0);
        CHECK(metric(row(rows, "instance", "b", rail), "current_a") == 0);
        CHECK(row(rows, "instance", "b", rail).verdict == Verdict::Pass);
    }
}

TEST_CASE("Network faults retain explicit diagnoses", "[reliability]") {
    auto n = chain();
    auto& pin = n.connectors.front().contacts.front();
    pin.mate_rail = back;
    CHECK(audit_network(n).front().verdict == Verdict::Fail);
    CHECK(audit_network(n).front().reason == "reversed mate polarity");
    pin.mate_rail = supply;
    pin.i_rated_a.reset();
    CHECK(audit_network(n).front().verdict == Verdict::Unassessed);
    CHECK(audit_network(n).front().reason == "missing i_rated_a");
    pin.r_contact_mohm.reset();
    CHECK(audit_network(n).front().reason == "missing r_contact_mohm, missing i_rated_a");
    pin = {"1", supply, supply, 10, 1};
    pin.derating = {{20, 1}, {20, .8}};
    CHECK(audit_network(n).front().verdict == Verdict::Unassessed);
    pin.derating = {{20, 1.2}};
    CHECK(audit_network(n).front().verdict == Verdict::Unassessed);
    pin.derating.clear();
    n.connectors[0].contacts.pop_back();
    CHECK(audit_network(n).back().reason == "open return path to src");
    CHECK(audit_network(n).back().verdict == Verdict::Fail);
    pin.pin = "2";
    CHECK(audit_network(n).front().reason == "missing or duplicate pin");
    n.connectors.front().from = "absent";
    CHECK(audit_network(n).front().verdict == Verdict::Unassessed);
    n.source_id = "absent";
    CHECK(audit_network(n).front().reason == "unknown source");
    n.instances[2].instance_id = "a";
    CHECK(audit_network(n).front().verdict == Verdict::Unassessed);
    CHECK(audit_network({}).front().verdict == Verdict::Unassessed);
}

HotplugCorner bare() {
    HotplugCorner c;
    c.name = "ceramic";
    c.v_bus_v = 5;
    c.v_abs_max_v = 5.25;
    c.l_cable_nh = 1000;
    c.r_cable_mohm = 20;
    c.c_mlcc_uf = 20;
    c.dc_bias_factor = .5;
    c.esr_mlcc_mohm = 5;
    c.t_plug_ns = 10;
    return c;
}

TEST_CASE("Hot-plug corners need complete data and a successful local run", "[reliability]") {
    auto c = bare();
    const Simulator missing{"./does-not-exist-ngspice"};
    auto result = audit_hotplug(c, missing);
    CHECK(result.verdict == Verdict::Unavailable);
    CHECK(metric(result, "rlc_step_peak_v") > 9);
    CHECK_FALSE(result.measurements.contains("peak_v"));
    c.l_cable_nh.reset();
    CHECK(audit_hotplug(c, missing).verdict == Verdict::Unassessed);
    CHECK(audit_hotplug(c, missing).reason == "missing l_cable_nh");
    CHECK(build_hotplug_netlist(c).empty());
    c = bare();
    c.dc_bias_factor = 1.2;
    CHECK(build_hotplug_netlist(c).empty());
    c = bare();
    c.c_bulk_uf = 220;
    CHECK(audit_hotplug(c, missing).reason == "missing esr_bulk_ohm");
    c.esr_bulk_ohm = .25;
    CHECK(build_hotplug_netlist(c).find("Rbulk") != std::string::npos);
    c.v_clamp_v = 5.05;
    CHECK(audit_hotplug(c, missing).reason == "missing r_clamp_ohm");
    c = bare();
    c.t_plug_ns = 1e20;
    CHECK(build_hotplug_netlist(c).empty());
    c = bare();
    c.r_cable_mohm = c.esr_mlcc_mohm = 0;
    CHECK(metric(audit_hotplug(c, missing), "rlc_step_peak_v") == 10);
    c.r_cable_mohm = 1000;
    CHECK(metric(audit_hotplug(c, missing), "rlc_step_peak_v") == 5);
    CHECK(audit_hotplug(c, {{}, std::chrono::milliseconds(0)}).verdict == Verdict::Unassessed);
#ifndef _WIN32
    CHECK(audit_hotplug(c, {"/usr/bin/true"}).reason == "missing peak or incomplete transient");
    CHECK(audit_hotplug(c, {"/usr/bin/false"}).reason == "ngspice failed");
#endif
}

TEST_CASE("Live hot-plug sweep separates a ringing rail from a clamped rail", "[reliability][ngspice]") {
    auto c = bare();
    auto tvs = c;
    tvs.name = "clamp";
    tvs.v_clamp_v = 5.05;
    tvs.r_clamp_ohm = .01;
    const auto deck = build_hotplug_netlist(tvs);
    tvs.name = "clamp\n.include untrusted";
    CHECK(build_hotplug_netlist(tvs) == deck);
    Input input;
    input.corners = {c, tvs};
    const auto report = audit(input);
    REQUIRE(report.findings.size() == 2);
    const auto& high = report.findings.front();
    const auto& safe = report.findings.back();
#ifdef _WIN32
    std::size_t size = 0;
    const bool required = getenv_s(&size, nullptr, 0, "KR_TEST_NGSPICE") == 0 && size > 1;
#else
    const bool required = std::getenv("KR_TEST_NGSPICE") != nullptr;
#endif
    if (high.verdict == Verdict::Unavailable && !required) SKIP("ngspice unavailable");
    INFO(to_json(report));
    REQUIRE(high.verdict == Verdict::Fail);
    REQUIRE(safe.verdict == Verdict::Pass);
    CHECK(metric(high, "peak_v") > 5.25);
    CHECK(metric(safe, "peak_v") < 5.25);
    CHECK(metric(safe, "peak_v") > 5);
    CHECK(std::abs(metric(high, "peak_v") - metric(high, "rlc_step_peak_v")) < .01);
    CHECK(to_json(audit(input)) == to_json(report));
    std::cout << "Hot-plug peaks: " << metric(high, "peak_v") << " V bare, "
              << metric(safe, "peak_v") << " V clamped\n";
}

constexpr auto rules = R"({"schema_version":1,"rules":[
 {"id":"E1","mpn":"IC","silicon_revision":"A","pin":"1","net":"RST","fact":"reset.pull",
  "equals":"up","mitigation":"Fit pull-up"},
 {"id":"E2","mpn":"IC","silicon_revision":"A","fact":"cap_nf","minimum":100,
  "severity":"warn","mitigation":"Fit 100 nF"},
 {"id":"E3","mpn":"IC","silicon_revision":"A","fact":"patch","firmware":true,
  "mitigation":"Enable patch","package":"Q","stepping":"2"}]})";

Device device() {
    return {"U1", "IC", "A", "Q", "2", {{"reset.pull", "up"}}, {{"cap_nf", 100}}, {{"patch", true}}};
}

TEST_CASE("Local errata bind exact silicon and require positive evidence", "[reliability]") {
    auto d = device();
    auto rows = audit_errata(rules, {d});
    REQUIRE(rows.size() == 3);
    for (const auto& f : rows) CHECK(f.verdict == Verdict::Pass);
    d.bindings["reset.pull"] = "down";
    d.values["cap_nf"] = 99;
    d.firmware["patch"] = false;
    rows = audit_errata(rules, {d});
    CHECK(rows[0].verdict == Verdict::Fail);
    CHECK(rows[0].details.at("erratum_id") == "E1");
    CHECK(rows[0].subject == "U1");
    CHECK(rows[0].details.at("pin") == "1");
    CHECK(rows[0].details.at("net") == "RST");
    CHECK(rows[0].reason == "Fit pull-up");
    CHECK(rows[1].verdict == Verdict::Warn);
    CHECK(rows[2].verdict == Verdict::FirmwareWorkaroundRequired);
    d.firmware.clear();
    d.bindings.clear();
    d.values.clear();
    for (const auto& f : audit_errata(rules, {d})) CHECK(f.verdict == Verdict::Unassessed);
    d.package.clear();
    CHECK(audit_errata(rules, {d}).back().reason == "missing package or stepping");
    d.package = "X";
    CHECK(audit_errata(rules, {d}).size() == 2);
    d.package = "Q";
    d.stepping = "3";
    CHECK(audit_errata(rules, {d}).size() == 2);
    d = device();
    d.silicon_revision = "B";
    rows = audit_errata(rules, {d});
    REQUIRE(rows.size() == 1);
    CHECK(rows.front().verdict == Verdict::Unassessed);
    CHECK_FALSE(rows.front().details.contains("erratum_id"));
    d.silicon_revision = "A";
    d.mpn = "ic";
    CHECK(audit_errata(rules, {d}).front().verdict == Verdict::Unassessed);
    CHECK(audit_errata(rules, {}).front().verdict == Verdict::Unassessed);
    CHECK(audit_errata("invalid", {d}).front().verdict == Verdict::Unassessed);
    for (const auto condition : {R"("firmware":false)", R"("minimum":1,"equals":"x")", R"("severity":"none")"}) {
        const std::string json = R"({"schema_version":1,"rules":[{"id":"a","mpn":"ic","silicon_revision":"A","fact":"x","mitigation":"m",)";
        CHECK(audit_errata(json + condition + "}]}", {d}).front().subject == "rules");
    }
}

TEST_CASE("Single offline report preserves escaped facts, counts and stable order", "[reliability]") {
    auto c = oscillator();
    c.reference = "<Y&1>\"\\\n";
    c.cl_target_pf = 10;
    auto d = device();
    d.firmware["patch"] = false;
    Input input{{c}, {chain()}, {bare()}, rules, {d}};
    const Simulator missing{"./missing-local-simulator"};
    auto report = audit(input, missing);
    const auto json = to_json(report);
    const auto page = to_html(report);
    CHECK(json == to_json(audit(input, missing)));
    CHECK(page == to_html(audit(input, missing)));
    CHECK(page.find("&lt;Y&amp;1&gt;") != std::string::npos);
    CHECK(page.find("<Y&1>") == std::string::npos);
    CHECK(page.find("firmware_workaround_required") != std::string::npos);
    CHECK(page.find("unavailable") != std::string::npos);
    kr::detail::JsonValue root;
    std::string error;
    REQUIRE(kr::detail::StrictJsonParser(json).parse(root, error));
    CHECK(root.obj_val.at("schema_version").int_val == 1);
    CHECK(root.obj_val.at("overall").str_val == "fail");
    const auto& counts = root.obj_val.at("counts").obj_val;
    CHECK(counts.at("warn").int_val == 1);
    CHECK(counts.at("fail").int_val == 5);
    CHECK(counts.at("unassessed").int_val == 1);
    const auto& rows = root.obj_val.at("findings").arr_val;
    REQUIRE(rows.size() == report.findings.size());
    CHECK(rows.front().obj_val.at("subject").str_val == c.reference);
    CHECK(to_json({{audit_crystal({})}}).find("missing f0_hz") != std::string::npos);
    CHECK(to_json({}).find("\"overall\":\"unassessed\"") != std::string::npos);
    CHECK(to_json({{audit_crystal(c)}}).find("\"overall\":\"warn\"") != std::string::npos);
    CHECK(to_json({{audit_crystal(oscillator())}}).find("\"overall\":\"pass\"") != std::string::npos);
    report.findings.front().measurements["bad"] = std::numeric_limits<double>::infinity();
    CHECK(to_json(report).find("\"bad\":null") != std::string::npos);
}
}  // namespace
