// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#include "kr/rf_regulatory_ota.hpp"
#include "strict_json.hpp"

#include <catch2/catch_approx.hpp>
#include <catch2/catch_test_macros.hpp>

#include <algorithm>
#include <cmath>
#include <limits>
#include <numbers>

namespace {
using namespace kr;
using Catch::Approx;
using P = RfProfile;

RfRegulatoryOtaInput radio(P profile = P::fcc_247_dts, double f = 2440) {
    RfRegulatoryOtaInput i;
    i.dated_evidence_id = "2026-12-29 fixture";
    i.operating_state = "maximum power";
    i.profile = profile;
    i.frequency_mhz = f;
    i.conducted_dbm = 30;
    i.peak_realized_gain_dbi = 6;
    i.insertion_loss_db = 0;
    i.occupied_mhz = 1;
    i.bandwidth_6db_mhz = 0.5;
    i.conducted_dbm_3khz = 8;
    return i;
}

RfOtaFinding get(const RfRegulatoryOtaReport& r, std::string_view name) {
    INFO(name);
    auto it = std::find_if(r.findings.begin(), r.findings.end(), [&](const auto& f) { return f.name == name; });
    REQUIRE(it != r.findings.end());
    return *it;
}

RfRegulatoryOtaReport screen(const RfRegulatoryOtaInput& i) {
    return RfRegulatoryOtaScreener::screen(i);
}

TEST_CASE("US ordinary digital and hopping limits depend on gain and channel count", "[rf_ota]") {
    for (double f : {915., 2440.}) {
        auto i = radio(P::fcc_247_dts, f);
        auto r = screen(i);
        CHECK(get(r, "eirp_dbm").margin == 0);
        CHECK(get(r, "conducted_dbm").limit == 30);
        CHECK(get(r, "bandwidth_6db_mhz").margin == 0);
        CHECK(get(r, "conducted_dbm_3khz").margin == 0);
        i.peak_realized_gain_dbi = 8;
        i.conducted_dbm_3khz = 8.1;
        i.bandwidth_6db_mhz = 0.499;
        r = screen(i);
        CHECK(get(r, "conducted_dbm").limit == 28);
        CHECK(get(r, "gain_backoff_db").value == 2);
        CHECK(get(r, "eirp_dbm").margin == -2);
        CHECK(get(r, "conducted_dbm_3khz").status == "risk");
        CHECK(get(r, "bandwidth_6db_mhz").status == "risk");
        i.profile = P::fcc_247_fhss;
        CHECK(get(screen(i), "hopping_channels").status == "unassessed");
        i.hopping_channels = 25;
        i.bandwidth_20db_mhz = 0.25;
        i.peak_realized_gain_dbi = 6;
        r = screen(i);
        CHECK(get(r, "conducted_dbm").limit.value() == Approx(10 * std::log10(f < 1000 ? 250 : 125)));
        i.bandwidth_20db_mhz = 0.249;
        i.hopping_channels = 14;
        CHECK(get(screen(i), "hopping_channels").status == "risk");
        i.hopping_channels = 75;
        CHECK(get(screen(i), "conducted_dbm").limit == 30);
    }
    auto i = radio(P::fcc_249, 5800);
    CHECK(get(screen(i), "eirp_dbm").limit.value() == Approx(-1.2506).margin(0.0001));
    CHECK(get(screen(i), "h2_field_dbuv_m_3m").limit.has_value());
    i = radio(P::fcc_247_dts, 2483.5);
    CHECK(get(screen(i), "occupied_mhz").status == "risk");
    i.frequency_mhz += 0.001;
    CHECK(get(screen(i), "outside_profile_band").status == "risk");
}

TEST_CASE("European mean power, measured PSD and dipole-referenced sub-bands", "[rf_ota]") {
    auto i = radio(P::en_300_328_non_hopping);
    i.conducted_dbm = 15;
    i.eirp_dbm_mhz = 10.1;
    auto r = screen(i);
    CHECK(get(r, "eirp_dbm").margin == -1);
    CHECK(get(r, "eirp_dbm_mhz").status == "risk");
    CHECK(r.to_json().find("restricted_band") == std::string::npos);
    i.profile = P::en_300_328_fhss;
    CHECK(screen(i).to_json().find("eirp_dbm_mhz") == std::string::npos);
    i.profile = P::en_300_220_duty;
    i.conducted_dbm = 10;
    i.occupied_mhz = 0.1;
    i.duty_percent = 1;
    for (double f : {862.5, 864., 866., 868.3, 869., 869.5, 869.8}) {
        i.frequency_mhz = f;
        r = screen(i);
        CHECK(get(r, "erp_dbm").value.value() == Approx(13.85));
        CHECK(get(r, "erp_dbm").limit.value() == Approx(10 * std::log10(f == 869.5 ? 500 : 25)));
        CHECK(get(r, "duty_percent").limit == (f < 865 || f == 869 ? 0.1 : f == 869.5 ? 10 : 1));
    }
    i.frequency_mhz = 868.3;
    i.occupied_mhz = 0.6;
    CHECK(get(screen(i), "occupied_mhz").margin == 0);
    i.occupied_mhz = 0.600001;
    CHECK(get(screen(i), "occupied_mhz").status == "risk");
    i.frequency_mhz = 869.8;
    i.conducted_dbm = 0;
    CHECK(get(screen(i), "erp_dbm").limit.value() == Approx(10 * std::log10(5)));
    i.frequency_mhz = 868.65;
    CHECK(get(screen(i), "outside_profile_band").status == "risk");
}

TEST_CASE("Canadian power limits keep occupied bandwidth and PSD reference separate", "[rf_ota]") {
    auto i = radio(P::rss_247_dts);
    CHECK(get(screen(i), "eirp_dbm").limit.value() == Approx(10 * std::log10(4000)));
    i.profile = P::rss_247_indoor_ap;
    i.frequency_mhz = 5200;
    i.occupied_mhz.reset();
    CHECK(get(screen(i), "occupied_mhz").status == "unassessed");
    i.occupied_mhz = 10;
    CHECK(get(screen(i), "eirp_dbm").limit == 20);
    i.occupied_mhz = 40;
    CHECK(get(screen(i), "eirp_dbm").limit.value() == Approx(10 * std::log10(200)));
    for (double f : {5300., 5500.}) {
        i.frequency_mhz = f;
        auto r = screen(i);
        CHECK(get(r, "conducted_dbm").limit.value() == Approx(10 * std::log10(250)));
        CHECK(get(r, "eirp_dbm").limit == 30);
        CHECK(get(r, "conducted_dbm_mhz").limit == 11);
        CHECK(r.lab_cases.size() == 5);
    }
    i.frequency_mhz = 5725;
    CHECK(get(screen(i), "unsupported_or_split_subband").status == "review");
    i.frequency_mhz = 5800;
    i.peak_realized_gain_dbi = 9;
    CHECK(get(screen(i), "conducted_dbm_500khz").limit == 27);
    i.occupied_mhz = 20;
    i.frequency_mhz = 5875;
    CHECK(get(screen(i), "eirp_dbm_mhz").limit == 20);
    i.profile = P::rss_247_indoor_client;
    CHECK(get(screen(i), "eirp_dbm_mhz").limit == 14);
    CHECK(get(screen(i), "eirp_dbm").limit == 30);
}

TEST_CASE("UWB masks distinguish indoor, handheld, satellite navigation and generic EU bins", "[rf_ota]") {
    auto i = radio(P::fcc_517_indoor, 6500);
    i.occupied_mhz = 500;
    i.eirp_dbm_mhz = -41.3;
    i.peak_eirp_dbm_50mhz = 0.1;
    i.uwb_spectrum = {{1176, -80, -80}, {1575, -90, -86}, {1800, -60, {}},
                      {3100, -60, {}}, {900, {}, {}}};
    auto r = screen(i);
    CHECK(get(r, "eirp_dbm_mhz").margin == 0);
    CHECK(get(r, "peak_eirp_dbm_50mhz").status == "risk");
    CHECK(get(r, "uwb_1_gps_eirp_dbm").status == "risk");
    CHECK(get(r, "uwb_2_gps_eirp_dbm").limit == -85.3);
    CHECK(get(r, "uwb_3_eirp_dbm_mhz").limit == -53.3);
    CHECK(get(r, "uwb_4_eirp_dbm_mhz").limit == -51.3);
    CHECK(get(r, "uwb_5_unsupported_frequency").status == "unassessed");
    i.profile = P::fcc_519_handheld;
    r = screen(i);
    CHECK(get(r, "uwb_3_eirp_dbm_mhz").limit == -63.3);
    CHECK(get(r, "uwb_4_eirp_dbm_mhz").limit == -61.3);
    i.uwb_spectrum.clear();
    CHECK(get(screen(i), "gps_1559_1610_mhz").status == "unassessed");
    i.frequency_mhz = 3000;
    CHECK(get(screen(i), "outside_profile_band").status == "risk");
    i.profile = P::en_302_065_generic;
    for (auto [f, limit] : {std::pair{1500., -90.}, {2000., -85.}, {3300., -70.}, {3700., -80.},
                            {6000., -70.}, {6500., -41.3}, {9000., -65.}, {11000., -85.}}) {
        i.frequency_mhz = f;
        CHECK(get(screen(i), "eirp_dbm_mhz").limit == limit);
    }
}

TEST_CASE("KDB 996369 review never hides antenna, drawing or host departures", "[rf_ota]") {
    auto i = radio();
    CHECK(screen(i).grant_review == "unassessed");
    i.grant = {"2026-12-29 module", RfAntenna::PCB_IFA, 6, 200, false, {"A", "B", "C", "D", "E"}};
    i.antenna_type = RfAntenna::PCB_IFA;
    i.host = i.grant.approved;
    i.separation_mm = 200;
    i.co_located_tx = false;
    CHECK(screen(i).grant_review == "PERMISSIVE_REUSE_ELIGIBLE");
    constexpr auto change = "CLASS_II_PERMISSIVE_CHANGE_REQUIRED";
    constexpr auto host = "NEW_EQUIPMENT_AUTHORIZATION_REQUIRED";
    i.peak_realized_gain_dbi = 6.01;
    CHECK(screen(i).grant_review == change);
    i.peak_realized_gain_dbi = 0;
    for (auto type : {RfAntenna::Chip, RfAntenna::Dipole, RfAntenna::Patch, RfAntenna::Monopole}) {
        auto altered = i;
        altered.antenna_type = type;
        CHECK(screen(altered).grant_review == change);
    }
    for (auto field : {&RfLayout::dimensions, &RfLayout::stackup, &RfLayout::keepout,
                       &RfLayout::feed_trace, &RfLayout::ground_plane}) {
        auto altered = i;
        altered.host.*field = "changed";
        CHECK(screen(altered).grant_review == change);
        (altered.host.*field).clear();
        CHECK(screen(altered).grant_review == "unassessed");
    }
    i.separation_mm = 199;
    CHECK(screen(i).grant_review == host);
    i.separation_mm = 200;
    i.co_located_tx = true;
    CHECK(screen(i).grant_review == host);
    i.grant.co_located_tx_allowed = true;
    CHECK(screen(i).grant_review == "PERMISSIVE_REUSE_ELIGIBLE");
    i.profile = P::fcc_519_handheld;
    i.frequency_mhz = 6500;
    i.host.ground_plane = "altered";
    CHECK(screen(i).grant_review == change);
    i.host = i.grant.approved;
    i.grant.grant_max_gain_dbi.reset();
    CHECK(screen(i).grant_review == "unassessed");
}

TEST_CASE("Only measured source bins contribute to FCC harmonic and edge risks", "[rf_ota]") {
    auto i = radio();
    i.harmonics[0] = {-35, 5, 2};
    i.harmonics[1] = {-40, 3, 4};
    i.harmonics[2] = {-30, 2, 0};
    i.harmonics[3] = {-50, 2, 0};
    i.band_edges = {{2483.4, {-41, 0, 0, 0.4}}, {2500, {-45, 0, 0}}, {915, {}}};
    const auto r = screen(i);
    CHECK(get(r, "h2_mhz").value == 4880);
    CHECK(get(r, "h2_eirp_dbm").value == -38);
    CHECK(get(r, "h2_field_dbuv_m_3m").value.value() == Approx(57.23));
    CHECK(get(r, "h2_field_dbuv_m_3m").status == "risk");
    CHECK(get(r, "h3_mhz").value == 7320);
    CHECK(get(r, "h3_field_dbuv_m_3m").value.value() == Approx(56.23));
    CHECK(get(r, "h3_field_dbuv_m_3m").status == "risk");
    CHECK(get(r, "h4_restricted_band").status == "outside");
    CHECK_FALSE(get(r, "h4_field_dbuv_m_3m").limit);
    CHECK(get(r, "h5_eirp_dbm").status == "within_mask");
    CHECK(get(r, "edge_1_eirp_dbm").status == "risk");
    CHECK(get(r, "edge_2_eirp_dbm").status == "within_mask");
    CHECK(get(r, "edge_3_detector").status == "unassessed");
    const double floor = 20 * std::log10(500.) - 95.23;
    i.harmonics[0] = {floor, 0, 0};
    CHECK(get(screen(i), "h2_field_dbuv_m_3m").margin == 0);
    i.harmonics[0].conducted_dbm = floor + 0.001;
    CHECK(get(screen(i), "h2_field_dbuv_m_3m").status == "risk");
    i.frequency_mhz = 2400;
    CHECK(get(screen(i), "h3_restricted_band").status == "outside");
    i.harmonics = {};
    CHECK(get(screen(i), "h2_eirp_dbm").status == "unassessed");
    i.harmonics[0] = {-20, -1, 2};
    CHECK_FALSE(get(screen(i), "h2_field_dbuv_m_3m").value);
}

RfSphere uniform(double a, double b) {
    return {3, 4, std::vector<std::array<double, 2>>(12, {a, b})};
}

TEST_CASE("Dual-polarisation sphere power and reciprocal active sensitivity use distinct reference planes", "[rf_ota]") {
    auto i = radio();
    auto& o = i.ota;
    o.realized_gain = uniform(0.2, 0.3);
    o.measured_eirp_mw = uniform(4, 6);
    o.active_eis_mw = uniform(2e-9, 2e-9);
    o.rx_sensitivity_dbm = -100;
    o.desense_db = 3;
    auto r = screen(i);
    CHECK(get(r, "measured_trp_dbm").value.value() == Approx(10));
    CHECK(get(r, "trp_dbm").value.value() == Approx(26.9897).margin(0.0001));
    CHECK_FALSE(get(r, "estimated_tis_dbm").value);
    CHECK_FALSE(get(r, "measured_tis_dbm").value);
    o.active_rx_test_id = "receiver threshold sweep";
    i.insertion_loss_db = 2;
    r = screen(i);
    CHECK(get(r, "total_efficiency").value.value() == Approx(0.5));
    CHECK(get(r, "estimated_tis_dbm").value.value() == Approx(-91.9897).margin(0.0001));
    CHECK(get(r, "trp_dbm").value.value() == Approx(24.9897).margin(0.0001));
    CHECK(get(r, "measured_tis_dbm").value.value() == Approx(-90));
    // Middle ring covers half the sphere. A dB average or equal cell
    // weights would both give a different answer.
    for (unsigned j = 4; j < 8; ++j) o.measured_eirp_mw.cells[j] = {90, 100};
    CHECK(get(screen(i), "measured_trp_dbm").value.value() == Approx(20));
    o.realized_gain.phi_count = 2;
    o.realized_gain.cells.resize(6);
    o.measured_eirp_mw.cells.pop_back();
    o.active_eis_mw.cells.front()[0] = 0;
    r = screen(i);
    CHECK_FALSE(get(r, "measured_tis_dbm").value);
    CHECK_FALSE(get(r, "measured_trp_dbm").value);
    CHECK_FALSE(get(r, "trp_dbm").value);
    o.realized_gain = {};
    o.total_efficiency = 1;
    CHECK(get(screen(i), "trp_dbm").value == 28);
    o.total_efficiency = 1.01;
    CHECK_FALSE(get(screen(i), "trp_dbm").value);
    o.total_efficiency = 0.6;
    i.conducted_dbm.reset();
    CHECK(get(screen(i), "trp_dbm").status == "unassessed");
}

TEST_CASE("Directional Friis and log-distance range include desense and fade reserve once", "[rf_ota]") {
    auto i = radio(P::unspecified, 299.792458);
    auto& o = i.ota;
    o.active_rx_test_id = "active";
    o.rx_sensitivity_dbm = -80;
    o.desense_db = 3;
    o.peer_eirp_dbm = 0;
    o.rx_directional_gain_dbi = 2;
    i.insertion_loss_db = 1;
    o.extra_loss_db = 8;
    o.required_margin_db = 10;
    o.distance_m = 100;
    for (auto service : {RfService::BLE, RfService::WiFi, RfService::LoRa,
                         RfService::LTE_M, RfService::NB_IoT, RfService::GNSS}) {
        o.service = service;
        auto r = screen(i);
        CHECK(get(r, "fade_margin_db").value.value() == Approx(30 - 20 * std::log10(4 * std::numbers::pi)));
        CHECK(get(r, "fade_margin_db").status == "risk");
        CHECK(get(r, "range_m").value.value() == Approx(1000 / (4 * std::numbers::pi)));
    }
    o.path_exponent = 3;
    const double range = get(screen(i), "range_m").value.value();
    o.distance_m = range;
    CHECK(get(screen(i), "fade_margin_db").value.value() == Approx(10));
    o.desense_db = 0;
    CHECK(get(screen(i), "fade_margin_db").value.value() == Approx(13));
    o.active_rx_test_id.clear();
    CHECK(get(screen(i), "directional_link").status == "unassessed");
}

TEST_CASE("Offline reports keep gaps, labels and escaped evidence deterministic", "[rf_ota]") {
    auto i = radio();
    i.operating_state = "<tx> & \"mode\"\n\\";
    i.peak_realized_gain_dbi = std::numeric_limits<double>::quiet_NaN();
    i.insertion_loss_db.reset();
    const auto r = screen(i);
    CHECK(get(r, "gain_backoff_db").status == "unassessed");
    CHECK(get(r, "insertion_loss_db").status == "unassessed");
    CHECK(get(r, "eirp_dbm").status == "unassessed");
    const auto json = r.to_json();
    const auto html = r.to_html();
    CHECK(screen(i).to_json() == json);
    CHECK(screen(i).to_html() == html);
    CHECK(html.find("<tx>") == std::string::npos);
    CHECK(html.find("&lt;tx&gt; &amp;") != std::string::npos);
    CHECK(html.find("prescreen_only: true") != std::string::npos);
    CHECK(html.find("NOT_ACCREDITED_CERTIFICATION_LAB_TESTING_REQUIRED") != std::string::npos);
    detail::JsonValue root;
    std::string error;
    REQUIRE(detail::StrictJsonParser(json).parse(root, error));
    CHECK(root.obj_val.at("prescreen_only").bool_val);
    CHECK(root.obj_val.at("disclaimer").str_val == "NOT_ACCREDITED_CERTIFICATION_LAB_TESTING_REQUIRED");
    CHECK(root.obj_val.at("operating_state").str_val == i.operating_state);
    CHECK(root.obj_val.at("lab_cases").arr_val.size() == 4);
    i.profile = static_cast<P>(-1);
    i.ota.service = static_cast<RfService>(1000);
    const auto unknown = screen(i);
    CHECK(get(unknown, "profile").status == "unassessed");
    CHECK(unknown.service == "unspecified");
    CHECK(get(unknown, "desense_db").status == "unassessed");
    CHECK(get(unknown, "rx_sensitivity_dbm").status == "unassessed");
    const auto empty = screen({});
    CHECK(get(empty, "dated_evidence_id").status == "unassessed");
    CHECK(get(empty, "frequency_mhz").status == "unassessed");
    CHECK(empty.grant_review == "unassessed");
    CHECK(empty.to_json().find("\"prescreen_only\":true") != std::string::npos);
}
}  // namespace
