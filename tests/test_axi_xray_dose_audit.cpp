// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#include "kr/axi_xray_dose_audit.hpp"
#include "strict_json.hpp"

#include <catch2/catch_test_macros.hpp>

#include <algorithm>
#include <limits>

namespace {
using namespace kr::axi_xray;
using enum Decision;

AuditInput logbook() {
    AuditInput in;
    in.unit_serial = "board-42";
    in.calibrations["cert"] = {"machine", "recipe", 1, 50};
    in.installed["U1"] = {{"A", 1}, Family::Flash, {Family::Flash, "test-A", 100},
                          true, {"incoming", "axi"}, "scan"};
    in.exposures = {
        {"incoming", "board-42", {"A", 1}, Stage::Incoming, "machine", "recipe", "cert",
         1, Basis::MilliGraySi, Interval{45, 55}},
        {"axi", "board-42", {"A", 1}, Stage::AXI, "machine", "recipe", "cert",
         20, Basis::MilliGraySi, Interval{30, 35}},
        {"scan", "board-42", {"A", 1}, Stage::Proposed, "machine", "recipe", "cert",
         50, Basis::MilliGraySi, Interval{9, 12}}
    };
    return in;
}

PartReport held(const AuditInput& in, const std::string& issue) {
    const auto report = audit(in);
    REQUIRE(report.decision == Hold);
    const auto& part = report.parts.at("U1");
    CHECK(part.with_scan.decision == Hold);
    CHECK(part.issues.contains(issue));
    CHECK_FALSE(report.limiting_with_scan);
    return part;
}

TEST_CASE("AXI checks both bounds against the inclusive limit", "[axi_xray_dose_audit]") {
    auto in = logbook();
    const auto report = audit(in);
    const auto& part = report.parts.at("U1");
    CHECK(report.decision == Hold);
    CHECK(part.without_scan.decision == Accept);
    CHECK(part.without_scan.total == Interval{75, 90});
    CHECK(part.without_scan.remaining == Interval{10, 25});
    CHECK(part.with_scan.decision == Hold);
    CHECK(part.with_scan.total == Interval{84, 102});
    CHECK(part.with_scan.remaining == Interval{-2, 16});
    CHECK(report.limiting_with_scan == "U1");
    CHECK(report.limiting_without_scan == "U1");
    in.exposures.back().die_dose = Interval{9, 10};
    CHECK(audit(in).decision == Accept);
    in.exposures.back().die_dose = Interval{25, 26};
    CHECK(audit(in).decision == Hold);
    in.exposures.back().die_dose = Interval{26, 30};
    CHECK(audit(in).decision == Reject);
    CHECK(audit(in).parts.at("U1").with_scan.remaining == Interval{-20, -1});
    CHECK(audit(in).json().find("\"decision\":\"Reject\"") != std::string::npos);
}

TEST_CASE("AXI rounds measured microgray bounds outwards", "[axi_xray_dose_audit]") {
    auto in = logbook();
    auto& scan = in.exposures.back();
    scan.die_dose = outward_mgy(9001, 10000);
    CHECK(scan.die_dose == Interval{9, 10});
    CHECK(audit(in).decision == Accept);
    scan.die_dose = outward_mgy(9000, 10001);
    CHECK(scan.die_dose == Interval{9, 11});
    CHECK(audit(in).decision == Hold);
    CHECK_FALSE(outward_mgy(-1, 1));
    CHECK_FALSE(outward_mgy(1, 0));
    constexpr auto maximum = std::numeric_limits<std::int64_t>::max();
    CHECK(outward_mgy(0, maximum) == Interval{0, maximum / 1000 + 1});
}

TEST_CASE("AXI compares synthetic reinspection logs with every possible dose", "[axi_xray_dose_audit]") {
    auto in = logbook();
    in.exposures[0].stage = Stage::CT;
    in.exposures[1].stage = Stage::Rework;
    for (int start : {0, 5, 10, 24, 25, 26, 30}) {
        in.exposures.back().die_dose = Interval{start, start + 2};
        int least = 1000;
        int most = 0;
        for (int ct = 45; ct <= 55; ++ct) {
            for (int rework = 30; rework <= 35; ++rework) {
                for (int scan = start; scan <= start + 2; ++scan) {
                    least = std::min(least, ct + rework + scan);
                    most = std::max(most, ct + rework + scan);
                }
            }
        }
        const auto result = audit(in);
        CHECK(result.parts.at("U1").with_scan.total == Interval{least, most});
        CHECK(result.decision == (most <= 100 ? Accept : least > 100 ? Reject : Hold));
    }
}

TEST_CASE("AXI detects repeated IDs without adding the dose twice", "[axi_xray_dose_audit]") {
    auto in = logbook();
    in.exposures.back().die_dose = Interval{1, 1};
    in.exposures.push_back(in.exposures.back());
    CHECK_FALSE(held(in, "duplicate_exposure").with_scan.total);
    in.exposures.back().die_dose = Interval{2, 2};
    CHECK_FALSE(held(in, "conflicting_exposure").with_scan.total);
    in.exposures.back().die_dose = Interval{1, 1};
    in.exposures.back().beam_recipe = "other";
    const auto first = audit(in).json();
    CHECK_FALSE(held(in, "conflicting_exposure").with_scan.total);
    std::reverse(in.exposures.begin(), in.exposures.end());
    CHECK(audit(in).json() == first);
    in = logbook();
    in.installed.at("U1").history_ids.push_back("axi");
    CHECK_FALSE(held(in, "duplicate_log_id").without_scan.total);
}

TEST_CASE("AXI requires a complete and consistent log", "[axi_xray_dose_audit]") {
    auto in = logbook();
    auto& part = in.installed.at("U1");
    std::string issue;
    SECTION("The operator cannot confirm the history") {
        part.history_complete = false;
        issue = "unknown_history";
    }
    SECTION("A historical record is absent") {
        in.exposures.erase(in.exposures.begin());
        issue = "missing_exposure";
    }
    SECTION("A dose has no entry in the inspection log") {
        part.history_ids.clear();
        issue = "unlisted_exposure";
    }
    SECTION("The record belongs to another unit") {
        in.exposures[0].unit_serial = "board-43";
        issue = "wrong_device";
    }
    SECTION("The record belongs to another lifetime") {
        in.exposures[0].device.device_lifetime = 2;
        issue = "wrong_device";
    }
    SECTION("A proposal cannot replace a recorded scan") {
        in.exposures[0].stage = Stage::Proposed;
        issue = "wrong_stage";
    }
    SECTION("A required exposure has no ID") {
        part.history_ids[0].clear();
        in.exposures[0].exposure_id.clear();
        issue = "missing_exposure";
    }
    const auto result = held(in, issue);
    CHECK_FALSE(result.without_scan.total);
    CHECK_FALSE(result.with_scan.total);
    CHECK_FALSE(result.without_scan.remaining);
}

TEST_CASE("AXI does not derive die dose from tube settings or air dose", "[axi_xray_dose_audit]") {
    auto in = logbook();
    auto& scan = in.exposures.back();
    std::string issue;
    SECTION("No measured bounds") {
        scan.die_dose = Interval{};
        issue = "invalid_interval";
    }
    SECTION("No proposal") {
        in.exposures.pop_back();
        issue = "missing_exposure";
    }
    SECTION("No dose material") {
        scan.basis = Basis::Unknown;
        issue = "unverified_material";
    }
    SECTION("No conversion from Gy of air") {
        scan.basis = Basis::GrayAir;
        issue = "unverified_material";
    }
    SECTION("Tube settings alone") {
        scan.beam_recipe = "90 kV 1 mA 10 s";
        scan.calibration_id = "tube";
        in.calibrations["tube"] = {"machine", scan.beam_recipe, 1, 50};
        scan.die_dose.reset();
        issue = "missing_die_dose";
    }
    SECTION("Reversed interval") {
        scan.die_dose = Interval{3, 2};
        issue = "invalid_interval";
    }
    SECTION("Negative dose") {
        scan.die_dose = Interval{-1, 1};
        issue = "invalid_interval";
    }
    SECTION("The upper bound exceeds the integer range") {
        scan.die_dose = Interval{0, std::numeric_limits<std::int64_t>::max()};
        issue = "dose_overflow";
    }
    SECTION("The proposed scan predates the last scan") {
        scan.time_s = 19;
        issue = "scan_before_history";
    }
    SECTION("The proposed record is a past scan") {
        scan.stage = Stage::CT;
        issue = "wrong_stage";
    }
    const auto result = held(in, issue);
    CHECK(result.without_scan.total == Interval{75, 90});
    CHECK_FALSE(result.with_scan.total);
    CHECK_FALSE(result.with_scan.remaining);
}

TEST_CASE("AXI checks the certificate at each scan", "[axi_xray_dose_audit]") {
    auto in = logbook();
    auto& scan = in.exposures.back();
    scan.die_dose = Interval{0, 1};
    in.service_times_s["machine"] = {0, 51};
    in.service_times_s["other"] = {20};
    REQUIRE(audit(in).decision == Accept);
    in.service_times_s["machine"].push_back(50);
    CHECK(held(in, "invalid_calibration").without_scan.total == Interval{75, 90});
    in.service_times_s["machine"] = {40};
    in.calibrations["new"] = {"machine", "recipe", 41, 50};
    scan.calibration_id = "new";
    CHECK(audit(in).decision == Accept);
}

TEST_CASE("AXI holds scans outside the certificate scope", "[axi_xray_dose_audit]") {
    auto in = logbook();
    auto& scan = in.exposures.back();
    scan.die_dose = Interval{0, 1};
    REQUIRE(audit(in).decision == Accept);
    SECTION("Service at calibration") { in.service_times_s["machine"] = {1}; }
    SECTION("Unknown service date") { in.service_times_s["machine"] = {-1}; }
    SECTION("Expired certificate") { scan.time_s = 51; }
    SECTION("Scan before calibration") { scan.time_s = 0; }
    SECTION("Other recipe") { scan.beam_recipe = "other"; }
    SECTION("Other machine") { scan.machine_id = "other"; }
    SECTION("Missing certificate") { scan.calibration_id.clear(); }
    SECTION("Blank machine") { scan.machine_id = " "; }
    SECTION("Invalid calibration time") { in.calibrations.at("cert").calibrated_s = -1; }
    SECTION("Blank recipe") { scan.beam_recipe = " "; }
    CHECK_FALSE(held(in, "invalid_calibration").with_scan.total);
}

TEST_CASE("AXI keeps the neighbour's dose through one replacement", "[axi_xray_dose_audit]") {
    auto in = logbook();
    in.installed["U2"] = {{"B", 1}, Family::EEPROM, {Family::EEPROM, "test-B", 100},
                          true, {"ct"}, "repeat"};
    in.exposures.push_back({"ct", "board-42", {"B", 1}, Stage::CT, "machine", "recipe",
                            "cert", 18, Basis::MilliGraySi, Interval{60, 65}});
    in.exposures.push_back({"repeat", "board-42", {"B", 1}, Stage::Proposed, "machine",
                            "recipe", "cert", 50, Basis::MilliGraySi, Interval{41, 45}});
    auto result = audit(in);
    CHECK(result.limiting_without_scan == "U1");
    CHECK(result.limiting_with_scan == "U2");
    CHECK(result.decision == Reject);
    CHECK(result.parts.at("U2").with_scan.total == Interval{101, 110});

    in.retired.insert({"A", 1});
    in.installed["U1"] = {{"C", 2}, Family::FRAM, {Family::FRAM, "test-C", 100},
                          true, {}, "new-scan"};
    // Remove the old proposal. Keep both completed scans in the log.
    in.exposures.erase(in.exposures.begin() + 2);
    in.exposures.push_back({"new-scan", "board-42", {"C", 2}, Stage::Proposed, "machine",
                            "recipe", "cert", 50, Basis::MilliGraySi, Interval{3, 7}});
    result = audit(in);
    CHECK(result.decision == Reject);
    CHECK(result.limiting_without_scan == "U2");
    CHECK(result.limiting_with_scan == "U2");
    CHECK(result.parts.at("U1").without_scan.total == Interval{0, 0});
    CHECK(result.parts.at("U1").with_scan.remaining == Interval{93, 97});
    CHECK(result.parts.at("U2").without_scan.total == Interval{60, 65});
    CHECK(result.parts.at("U2").with_scan.total == Interval{101, 110});
    CHECK(result.parts.at("U2").with_scan.remaining == Interval{-10, -1});
    CHECK(result.json().find("EEPROM") != std::string::npos);
    CHECK(result.json().find("FRAM") != std::string::npos);
    in.installed.at("U1").history_complete = false;
    CHECK_FALSE(audit(in).parts.at("U1").without_scan.total);
    CHECK(audit(in).parts.at("U2").with_scan.decision == Reject);
}

TEST_CASE("AXI requires qualified limits for each family", "[axi_xray_dose_audit]") {
    for (auto family : {Family::Flash, Family::EEPROM, Family::FRAM}) {
        auto in = logbook();
        in.exposures.back().die_dose = Interval{0, 0};
        auto& part = in.installed.at("U1");
        part.family = family;
        part.retention = {family, "qualified", 90};
        CHECK(audit(in).decision == Accept);
        part.retention.family = family == Family::Flash ? Family::FRAM : Family::Flash;
        CHECK_FALSE(held(in, "missing_retention_evidence").limit_mgy_si);
        part.retention = {family, "safe at low power", std::nullopt};
        CHECK_FALSE(held(in, "missing_retention_evidence").with_scan.remaining);
        part.retention = {family, " ", 100};
        CHECK_FALSE(held(in, "missing_retention_evidence").limit_mgy_si);
        part.retention = {family, "qualified", -1};
        CHECK_FALSE(held(in, "missing_retention_evidence").limit_mgy_si);
        part.retention = {family, "qualified", 0};
        CHECK(audit(in).decision == Reject);
    }
}

TEST_CASE("AXI holds ambiguous inventory and unbound records", "[axi_xray_dose_audit]") {
    auto in = logbook();
    in.exposures.back().die_dose = Interval{1, 2};
    REQUIRE(audit(in).decision == Accept);
    SECTION("Missing unit") { in.unit_serial.clear(); }
    SECTION("No installed parts") { in.installed.clear(); }
    SECTION("Two references for one lifetime") { in.installed["U2"] = in.installed.at("U1"); }
    SECTION("Retired and installed") { in.retired.insert({"A", 1}); }
    SECTION("Missing instance") { in.installed.at("U1").device.device_instance_id.clear(); }
    SECTION("Missing lifetime") { in.installed.at("U1").device.device_lifetime = 0; }
    SECTION("No installed device for a scan") {
        auto extra = in.exposures.front();
        extra.device.device_instance_id = "unknown";
        extra.exposure_id = "other";
        in.exposures.push_back(extra);
    }
    const auto report = audit(in);
    CHECK(report.decision == Hold);
    CHECK_FALSE(report.issues.empty());
}

TEST_CASE("AXI writes deterministic JSON with signed margins and null unknowns", "[axi_xray_dose_audit]") {
    auto in = logbook();
    in.unit_serial = "board\"\\\n";
    for (auto& row : in.exposures) row.unit_serial = in.unit_serial;
    const auto first = audit(in).json();
    CHECK(first == audit(in).json());
    std::reverse(in.exposures.begin(), in.exposures.end());
    std::reverse(in.installed.at("U1").history_ids.begin(), in.installed.at("U1").history_ids.end());
    CHECK(first == audit(in).json());
    kr::detail::JsonValue root;
    std::string error;
    REQUIRE(kr::detail::StrictJsonParser(first).parse(root, error));
    CHECK(root.obj_val.at("unit_serial").str_val == in.unit_serial);
    CHECK(root.obj_val.at("basis").str_val == "mGy(Si)");
    const auto& part = root.obj_val.at("parts").arr_val.at(0).obj_val;
    CHECK(part.at("with_scan").obj_val.at("remaining_mgy").arr_val.at(0).int_val == -2);
    in.installed.at("U1").family = Family::Unknown;
    in.installed.at("U1").history_complete = false;
    const auto missing = audit(in).json();
    CHECK(missing.find("\"total_mgy\":null") != std::string::npos);
    CHECK(missing.find("\"limit_mgy_si\":null") != std::string::npos);
    CHECK(missing.find("\"limiting_with_scan\":null") != std::string::npos);
    CHECK(missing.find("\"family\":\"Unknown\"") != std::string::npos);
}

} // namespace
