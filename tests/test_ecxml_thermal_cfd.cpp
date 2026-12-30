// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#include "kr/ecxml_thermal_cfd.hpp"

#include <catch2/catch_approx.hpp>
#include <catch2/catch_test_macros.hpp>

#include <algorithm>
#include <cmath>
#include <limits>
#include <stdexcept>
#include <string>

namespace {
using Catch::Approx;
using Handoff = kr::EcxmlThermalHandoff;
using Format = Handoff::Format;
const Handoff exchange("abc");
const std::string header = "board_sha256,target,h_conv_top,h_conv_bot,T_fluid_ref\r\n";

Handoff::Model duct() {
    Handoff::Model m;
    m.length = 0.15;
    m.width = 0.09;
    m.height = 0.04;
    m.wall = 0.001;
    m.wall_k = 150;
    m.inlet_c = m.wall_c = 25;
    m.emissivity = 0.75;
    m.inlet = m.outlet = {0.005, 0.005, 0.08, 0.03, 1, 0};
    m.duct_k = 500000;
    m.fan = {{0, 100}, {0.01, 50}, {0.02, 0}};
    m.pcb_x = m.pcb_y = 0.005;
    m.pcb_z = 0.01;
    m.pcb_length = 0.125;
    m.pcb_width = 0.0625;
    m.layers = {{0.000035, 0.75}, {0.00153, 0}, {0.000035, 0.5}};
    Handoff::Package p;
    p.ref = "U1";
    p.zone = "power";
    p.x = 0.02;
    p.y = 0.01;
    p.z = 0.0116;
    p.w = p.l = 0.02;
    p.h = 0.003;
    p.r_jb = 5;
    p.r_jc = 2;
    p.power_w = 1.5;
    p.tj_max_c = 105;
    m.packages.push_back(p);
    p.x = 0.09;
    p.ref = "U2";
    m.packages.push_back(p);
    return m;
}

void balanced(const Handoff::Result& r) {
    CHECK(r.imbalance_w < 1e-6);
    CHECK(std::abs(r.input_w - r.air_w - r.radiation_w) < 1e-6);
    CHECK(r.max_residual_w < 1e-9);
    CHECK(r.iterations > 1);
}

std::string replace(std::string text, const std::string& from, const std::string& to) {
    return text.replace(text.find(from), from.size(), to);
}

TEST_CASE("ECXML orthotropic laminate uses ply thickness and individual fills", "[ecxml]") {
    auto m = duct();
    const auto k = Handoff::conductivity(m);
    CHECK(k.thickness_m == Approx(0.0016));
    CHECK(k.k_xy_inplane == Approx((35 * (300.075 + 200.15) + 1530 * 0.3) / 1600));
    CHECK(k.k_z_throughplane == Approx(1600 / (35 / 300.075 + 35 / 200.15 + 1530 / 0.3)));
    m.k_fr4 = 0.4;
    m.layers = {{0.001, 0}};
    CHECK(Handoff::conductivity(m).k_z_throughplane == Approx(0.4));
    m.layers.front().copper_fraction = 1.01;
    CHECK_THROWS_AS(Handoff::conductivity(m), std::invalid_argument);
    m.layers.clear();
    CHECK_THROWS_AS(exchange.prescreen(m), std::invalid_argument);
}

TEST_CASE("ECXML native geometry, compact branches, materials and fan survive exchange", "[ecxml]") {
    auto m = duct();
    m.vertical = true;
    auto& p = m.packages.front();
    p.pads = {{0.0001, 4}, {0.0002, 3}};
    p.sink = Handoff::Sink{8, 0.01, 0.001, 0.002, 190};
    p.branches = {{3, 4, 2}, {0, 3, 1}, {4, 2, 4}, {3, 1, 5}};
    const auto xml = exchange.export_ecxml(m);
    CHECK(xml.find("<neutralXML>") != xml.npos);
    CHECK(xml.find("<orthotropic>") != xml.npos);
    CHECK(xml.find("<twoResistorModel>") != xml.npos);
    CHECK(xml.find("<name>U1.fin7</name>") != xml.npos);
    CHECK(xml.find("<grille>") != xml.npos);
    CHECK(xml.find("<fanCurvePoint>") != xml.npos);
    CHECK_THROWS_AS(exchange.parse_ecxml(replace(xml, "branches=\"4\"", "branches=\"5\"")),
                    std::invalid_argument);
    const auto model = exchange.parse_ecxml(xml);
    CHECK(exchange.export_ecxml(model) == xml);
    CHECK(model.packages[0].branches[2].kelvin_per_w == 4);
    CHECK(model.packages[0].pads[1].k == 3);
    CHECK(model.packages[0].sink->fins == 8);
    auto r = exchange.prescreen(model);
    balanced(r);
    CHECK(r.devices.front().tj_c == exchange.prescreen(m).devices.front().tj_c);
    p.branches.clear();
    CHECK(r.devices.front().tj_c < exchange.prescreen(m).devices.front().tj_c);
    p.sink.reset();
    CHECK(r.devices.front().tj_c < exchange.prescreen(m).devices.front().tj_c);
    m.fan.clear();
    CHECK(exchange.parse_ecxml(exchange.export_ecxml(m)).fan.empty());
}

TEST_CASE("ECXML accepts only the bounded profile and the bound board", "[ecxml]") {
    const auto xml = exchange.export_ecxml(duct());
    CHECK(exchange.board_sha256() == "ba7816bf8f01cfea414140de5dae2223b00361a396177a9cb410ff61f20015ad");
    CHECK_THROWS_AS(Handoff(""), std::invalid_argument);
    CHECK_THROWS_AS(Handoff("abc\n").parse_ecxml(xml), std::invalid_argument);
    const auto reject = [&](const std::string& data) {
        CHECK_THROWS_AS(exchange.parse_ecxml(data), std::invalid_argument);
    };
    reject(replace(xml, "<neutralXML>", "<!DOCTYPE x [<!ENTITY ext SYSTEM 'file:///missing'>]><neutralXML>"));
    reject(replace(xml, "<name>U1", "<name>&ext;"));
    reject(replace(xml, "<neutralXML>", "<!DOCTYPE x [<!ENTITY a '&a;&a;'>]><neutralXML>"));
    reject(replace(xml, "<thetaJB>5</thetaJB>", ""));
    reject(replace(xml, "<thetaJC>2", "<thetaJC>1e999"));
    reject(replace(xml, "<thetaJC>2", "<thetaJC>nan"));
    reject(replace(xml, "<thetaJC>2", "<thetaJC>"));
    reject(replace(xml, "<orthotropic>", "<orthotropic><x>3</x>"));
    reject(replace(xml, "vertical=\"0\"", "vertical=\"3\""));
    reject(replace(xml, "zone=\"power\"", "zone=\"&a;\""));
    reject(replace(xml, "devices=\"2\"", "devices=\"1\""));
    reject(replace(xml, "fanPoints=\"3\"", "fanPoints=\"2\""));
    reject(xml + "<extra/>");
    reject(xml.substr(0, xml.size() - 15));
    reject(std::string(2 * 1024 * 1024 + 1, 'x'));
    std::string deep, many;
    for (int i = 0; i < 129; ++i) {
        deep += "<geometry>";
        many += "<?kr-layer thickness=\"0.001\" fill=\"0\"?>";
    }
    reject(replace(xml, "<geometry>", deep));
    reject(replace(xml, "<?kr-layer", many + "<?kr-layer"));
}

TEST_CASE("Natural, mixed and forced convection conserve power with radiation", "[ecxml]") {
    auto m = duct();
    auto forced = exchange.prescreen(m);
    balanced(forced);
    CHECK(forced.mode == Handoff::Mode::reduced_order_enclosure_prescreen);
    CHECK(forced.flow_m3_s == Approx(0.01));
    CHECK(forced.flow_cfm == Approx(21.1888).epsilon(1e-5));
    CHECK(forced.pressure_pa == Approx(50));
    CHECK(forced.radiation_w > 0);
    const auto& d = forced.devices.front();
    const double radiation = m.emissivity * 5.670374419e-8 *
        (std::pow(d.top_c + 273.15, 4) - std::pow(m.wall_c + 273.15, 4));
    CHECK(d.top_flux_w_m2 == Approx(d.h_conv_top * (d.top_c - d.fluid_c) + radiation));
    CHECK(forced.within_limits);
    m.inlet.loss_coefficient = 1.25;
    m.outlet.loss_coefficient = 0.75;
    const auto restricted = exchange.prescreen(m);
    CHECK(restricted.flow_m3_s < forced.flow_m3_s);
    CHECK(restricted.pressure_pa == Approx(100 - 5000 * restricted.flow_m3_s));
    CHECK(restricted.pressure_pa == Approx((m.duct_k + m.air.rho / (0.0024 * 0.0024)) *
                                           restricted.flow_m3_s * restricted.flow_m3_s));
    m.outlet.free_ratio = 0;
    const auto blocked = exchange.prescreen(m);
    balanced(blocked);
    CHECK(blocked.flow_m3_s == 0);
    CHECK(blocked.pressure_pa == 100);
    m.fan.clear();
    auto natural = exchange.prescreen(m);
    balanced(natural);
    CHECK(natural.devices[0].tj_c == blocked.devices[0].tj_c);
    CHECK(natural.air_internal_c > m.inlet_c);
    CHECK(forced.devices[0].tj_c < natural.devices[0].tj_c);
    m.vertical = true;
    const auto upright = exchange.prescreen(m);
    CHECK(upright.devices[0].h_conv_bot != natural.devices[0].h_conv_bot);
    m.height = 0.019;
    m.inlet.height = m.outlet.height = 0.01;
    CHECK(exchange.prescreen(m).devices[0].h_conv_top != upright.devices[0].h_conv_top);
}

TEST_CASE("Heated duct advects each watt once in station order including equal X", "[ecxml]") {
    auto m = duct();
    m.emissivity = 0;
    m.packages[1].tj_max_c = 26;
    const auto r = exchange.prescreen(m);
    balanced(r);
    const double capacity = m.air.cp * m.air.rho * r.flow_m3_s;
    CHECK(r.devices[0].air_inlet_c == 25);
    CHECK(r.devices[1].air_inlet_c == Approx(25 + 1.5 / capacity));
    CHECK(r.devices[0].fluid_c == Approx(25 + 1.5 / capacity));
    CHECK(r.devices[1].fluid_c == Approx(25 + 3 / capacity));
    CHECK(r.air_outlet_c == r.devices[1].fluid_c);
    CHECK(r.devices[1].tj_c > r.devices[0].tj_c);
    CHECK(r.devices[1].tj_margin_c < 0);
    CHECK_FALSE(r.within_limits);
    CHECK(r.devices[0].top_flux_w_m2 * 0.0004 +
          r.devices[0].bottom_flux_w_m2 * m.pcb_length * m.pcb_width / 2 == Approx(1.5));
    std::reverse(m.packages.begin(), m.packages.end());
    CHECK(exchange.prescreen(m).devices[0].tj_c == Approx(r.devices[1].tj_c));
    m.packages[1].x = m.packages[0].x;
    m.packages[1].y = 0.04;
    const auto side = exchange.prescreen(m);
    CHECK(side.devices[0].fluid_c == side.devices[1].fluid_c);
    CHECK(side.devices[0].tj_c == Approx(side.devices[1].tj_c));
    m.duct_k = 0;
    m.fan = {{0, 500}, {0.3, 0}};
    const auto turbulent = exchange.prescreen(m);
    balanced(turbulent);
    CHECK(turbulent.devices[0].h_conv_top > side.devices[0].h_conv_top);
}

TEST_CASE("CFD film mapping matches an independent parallel resistance calculation", "[ecxml]") {
    auto m = duct();
    m.emissivity = 0;
    const auto sha = exchange.board_sha256();
    const auto csv = header + sha + ",U2,120,40,32\r\n" + sha + ",U1,120,40,32";
    const auto json = "[{\"board_sha256\":\"" + sha +
        "\",\"target\":\"zone:power\",\"h_conv_top\":120,\"h_conv_bot\":40,\"T_fluid_ref\":32}]";
    const auto a = exchange.solve_imported(m, Format::csv, csv);
    const auto b = exchange.solve_imported(exchange.parse_ecxml(exchange.export_ecxml(m)), Format::json, json);
    balanced(a);
    balanced(b);
    CHECK(b.mode == Handoff::Mode::imported_cfd_boundary_conditions);
    CHECK(a.devices[0].tj_c == b.devices[1].tj_c);
    CHECK(a.devices[0].h_conv_top == 120);
    CHECK(a.devices[1].h_conv_bot == 40);
    CHECK(a.air_internal_c == 32);
    m.packages[1].zone = "driver";
    const auto mixed = exchange.solve_imported(m, Format::csv,
        header + sha + ",zone:driver,80,30,44\n" + sha + ",U1,120,40,32");
    balanced(mixed);
    CHECK(mixed.devices[0].tj_c == Approx(a.devices[0].tj_c));
    CHECK(mixed.devices[1].tj_c > a.devices[1].tj_c);
    CHECK(mixed.devices[1].fluid_c == 44);
    m.packages[1].zone = "power";
    const double area = m.pcb_length * m.pcb_width / 2;
    const double top = 2 + 1 / (120 * 0.0004);
    const double bottom = 5 + 1 / (40 * area) + (35 / 300.075 + 1530 / 0.3 + 35 / 200.15) * 1e-6 / area +
        std::log(area / 0.0004) / (4 * std::acos(-1.0) * (35 * 500.225 + 1530 * 0.3) * 1e-6);
    const double rise = 1.5 / (1 / top + 1 / bottom);
    CHECK(a.devices[0].tj_c == Approx(32 + rise));
    CHECK(a.devices[0].tb_c == Approx(32 + rise - 5 * rise / bottom));
    CHECK_THROWS_AS(Handoff("abd").solve_imported(m, Format::csv, csv), std::invalid_argument);
    CHECK_THROWS_AS(Handoff("abc\r").solve_imported(m, Format::json, json), std::invalid_argument);
    for (const auto& bad : {replace(json, "120", "\"120\""), replace(json, "40,", "40,\"extra\":0,"),
                     replace(json, "120", "null"), replace(json, "120", "120,\"h_conv_top\":2"),
                     replace(json, "zone:power", "U1"), json + "x"}) {
        CHECK_THROWS_AS(exchange.solve_imported(m, Format::json, bad), std::invalid_argument);
    }
    for (const auto& bad : {header, csv + ",", csv + "\nshort", replace(csv, "U1", "U2"), replace(csv, "U1", "U3"),
                     replace(csv, "U1", "zone:power"), replace(csv, "120", "-1"), replace(csv, "40,32", "40,-300"),
                     replace(csv, "target", "ref")}) {
        CHECK_THROWS_AS(exchange.solve_imported(m, Format::csv, bad), std::invalid_argument);
    }
}

TEST_CASE("Uniform board dissipation and passive packages preserve the duct balance", "[ecxml]") {
    auto m = duct();
    for (auto& p : m.packages) p.power_w = 0;
    m.emissivity = 0;
    CHECK(exchange.prescreen(m).iterations == 1);
    m.pcb_loss_w = 2.5;
    const auto r = exchange.prescreen(exchange.parse_ecxml(exchange.export_ecxml(m)));
    balanced(r);
    CHECK(r.input_w == 2.5);
    CHECK(r.air_w == Approx(2.5));
    CHECK(r.devices.front().tb_c > r.devices.front().tj_c);
    CHECK(r.devices.back().air_inlet_c > m.inlet_c);
}

TEST_CASE("Unresolved heat balances fail closed", "[ecxml]") {
    auto m = duct();
    // At this resistance the temperature resolution of double precision
    // cannot resolve a nanowatt in the junction-to-case path.
    m.packages[0].r_jc = 1e-10;
    CHECK_THROWS_AS(exchange.prescreen(m), std::runtime_error);
}

TEST_CASE("Inconsistent solids, loads and fluid boundaries produce no result", "[ecxml]") {
    auto reject = [](auto change) {
        auto m = duct();
        change(m);
        CHECK_THROWS_AS(exchange.prescreen(m), std::invalid_argument);
        CHECK_THROWS_AS(exchange.export_ecxml(m), std::invalid_argument);
    };
    reject([](auto& m) { m.air.cp = 0; });
    reject([](auto& m) { m.inlet.width = 1; });
    reject([](auto& m) { m.wall = -0.1; });
    reject([](auto& m) { m.pcb_loss_w = -0.1; });
    reject([](auto& m) { m.packages.clear(); });
    reject([](auto& m) { m.fan.pop_back(); });
    reject([](auto& m) { m.fan[1].flow_m3_s = 0; });
    reject([](auto& m) { m.fan[1].pressure_pa = 150; });
    reject([](auto& m) { m.packages[1].ref = "U1"; });
    reject([](auto& m) { m.packages[1].x = 0.025; });
    reject([](auto& m) { m.packages[1].z = 0.0; });
    reject([](auto& m) { m.packages[1].ref = "<U1>"; });
    reject([](auto& m) { m.packages[1].power_w = std::numeric_limits<double>::infinity(); });
    reject([](auto& m) { m.packages[0].branches = {{0, 8, 2}}; });
    reject([](auto& m) { m.packages[0].branches = {{3, 4, 2}}; });
    reject([](auto& m) { m.packages[0].pads = {{0.0002, 0}}; });
    reject([](auto& m) { m.packages[0].sink = Handoff::Sink{10, 0.005, 0.003, 0.002, 205}; });
    reject([](auto& m) { m.packages[0].h = 0.1; });
}

// Independent finite volumes for an isothermal heated package spanning the
// board. March a unit junction-to-inlet difference down the duct. Each slice
// has its own laminar film and two parallel paths to the air. No radiation,
// buoyancy or board spreading in this reference. The outlet rise determines
// the heat removed per kelvin and hence the junction rise at the given loss.
double mesh_peak(const Handoff::Model& m, double flow, int cells) {
    const auto& p = m.packages.front();
    const double velocity = flow / (0.088 * 0.038 - 0.0016 * p.l);
    const double capacity = flow * 1.177 * 1005;
    const double dx = p.w / cells;
    double air = 0;
    for (int i = 0; i < cells; ++i) {
        const double x = dx * (i + 0.5);
        const double h = 0.332 * 0.02624 * std::sqrt(velocity / (15.89e-6 * x)) * std::cbrt(0.716);
        const double film = 1 / (h * dx * p.l);
        const double through = 0.0016 / (0.3 * dx * p.l);
        const double conductance = 1 / (cells * p.r_jc + film) + 1 / (cells * p.r_jb + film + through);
        air += (1 - air) * conductance / (capacity + conductance);
    }
    return m.inlet_c + p.power_w / (capacity * air);
}

TEST_CASE("Mapped peak agrees with a refined duct mesh as a vent closes", "[ecxml]") {
    auto m = duct();
    m.emissivity = 0;
    m.layers = {{0.0016, 0}};
    m.packages.resize(1);
    auto& p = m.packages.front();
    p.x = m.pcb_x;
    p.y = m.pcb_y;
    p.w = m.pcb_length;
    p.l = m.pcb_width;
    m.outlet.loss_coefficient = 1;
    double previous = 0;
    for (double ratio : {1.0, 0.25}) {
        m.outlet.free_ratio = ratio;
        const auto r = exchange.prescreen(m);
        const double coarse = mesh_peak(m, r.flow_m3_s, 128);
        const double refined = mesh_peak(m, r.flow_m3_s, 1024);
        const double peak = r.devices.front().tj_c;
        CAPTURE(ratio, coarse, refined, peak);
        balanced(r);
        CHECK(std::abs(coarse - refined) < 0.05);
        CHECK(std::abs(peak - refined) < 3);
        CHECK(peak > previous);
        previous = peak;
    }
}
}  // namespace
