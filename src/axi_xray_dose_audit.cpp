// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#include "kr/axi_xray_dose_audit.hpp"

#include <algorithm>
#include <limits>
#include <locale>
#include <sstream>
#include <string_view>

namespace kr::axi_xray {
namespace {

bool blank(std::string_view s) {
    return s.find_first_not_of(" \t\r\n\v\f") == s.npos;
}

bool valid(const Lifetime& device) {
    return !blank(device.device_instance_id) && device.device_lifetime != 0;
}

const char* family_name(Family family) {
    switch (family) {
    case Family::Flash: return "Flash";
    case Family::EEPROM: return "EEPROM";
    case Family::FRAM: return "FRAM";
    default: return "Unknown";
    }
}

bool calibrated(const AuditInput& input, const Exposure& e) {
    const auto it = input.calibrations.find(e.calibration_id);
    if (it == input.calibrations.end() || blank(e.calibration_id) ||
        blank(e.machine_id) || blank(e.beam_recipe)) return false;
    const auto& c = it->second;
    if (c.machine_id != e.machine_id || c.beam_recipe != e.beam_recipe ||
        c.calibrated_s < 0 || e.time_s < c.calibrated_s || e.time_s > c.valid_through_s)
        return false;
    const auto service = input.service_times_s.find(e.machine_id);
    if (service == input.service_times_s.end()) return true;
    // A service at the same time as calibration requires a new certificate.
    return std::none_of(service->second.begin(), service->second.end(), [&](auto time) {
        return time < 0 || (time >= c.calibrated_s && time <= e.time_s);
    });
}

using Records = std::map<std::string, std::vector<const Exposure*>>;

const char* check_record(const AuditInput& input, const Records& records, const Lifetime& device,
                         const std::string& id, bool proposed, Interval& total) {
    const auto it = records.find(id);
    if (blank(id) || it == records.end()) return "missing_exposure";
    const auto& rows = it->second;
    const auto& e = *rows.front();
    if (rows.size() > 1) {
        const bool identical = std::all_of(rows.begin(), rows.end(), [&](const auto* row) {
            return *row == e;
        });
        return identical ? "duplicate_exposure" : "conflicting_exposure";
    }
    if (e.unit_serial != input.unit_serial || e.device != device) return "wrong_device";
    const bool historical = e.stage == Stage::Incoming || e.stage == Stage::AXI ||
                            e.stage == Stage::CT || e.stage == Stage::Rework;
    if (proposed ? e.stage != Stage::Proposed : !historical) return "wrong_stage";
    if (e.basis != Basis::MilliGraySi) return "unverified_material";
    if (!calibrated(input, e)) return "invalid_calibration";
    if (!e.die_dose) return "missing_die_dose";
    const auto [low, high] = *e.die_dose;
    if (low < 0 || high < low) return "invalid_interval";
    if (high > std::numeric_limits<std::int64_t>::max() - total.max_mgy) return "dose_overflow";
    total.min_mgy += low;
    total.max_mgy += high;
    return nullptr;
}

Budget budget(Interval dose, std::optional<std::int64_t> limit) {
    Budget result;
    result.total = dose;
    if (limit) {
        result.remaining = Interval{*limit - dose.max_mgy, *limit - dose.min_mgy};
        if (dose.max_mgy <= *limit) result.decision = Decision::Accept;
        if (dose.min_mgy > *limit) result.decision = Decision::Reject;
    }
    return result;
}

PartReport assess(const AuditInput& input, const Device& part, const Records& records,
                  const std::set<std::string>& observed) {
    PartReport report;
    report.device = part.device;
    report.family = part.family;
    const auto& evidence = part.retention;
    if ((part.family == Family::Flash || part.family == Family::EEPROM || part.family == Family::FRAM) &&
        evidence.family == part.family && !blank(evidence.retention_test_id) &&
        evidence.limit_mgy_si && *evidence.limit_mgy_si >= 0) {
        report.limit_mgy_si = evidence.limit_mgy_si;
        report.retention_test_id = evidence.retention_test_id;
    } else {
        report.issues.insert("missing_retention_evidence");
    }

    std::set<std::string> expected(part.history_ids.begin(), part.history_ids.end());
    bool complete = part.history_complete;
    if (!complete) report.issues.insert("unknown_history");
    if (expected.size() != part.history_ids.size() || expected.contains(part.proposed_id)) {
        report.issues.insert("duplicate_log_id");
        complete = false;
    }
    for (const auto& id : observed) {
        if (id != part.proposed_id && !expected.contains(id)) {
            report.issues.insert("unlisted_exposure");
            complete = false;
        }
    }

    Interval total{0, 0};
    std::int64_t latest = -1;
    for (const auto& id : expected) {
        if (const auto* issue = check_record(input, records, part.device, id, false, total)) {
            report.issues.insert(issue);
            complete = false;
        } else {
            latest = std::max(latest, records.at(id).front()->time_s);
        }
    }
    if (!complete) return report;
    report.without_scan = budget(total, report.limit_mgy_si);
    if (const auto* issue = check_record(input, records, part.device, part.proposed_id, true, total)) {
        report.issues.insert(issue);
    } else if (records.at(part.proposed_id).front()->time_s < latest) {
        report.issues.insert("scan_before_history");
    } else {
        report.with_scan = budget(total, report.limit_mgy_si);
    }
    return report;
}

// Select the least guaranteed margin. Reference order breaks a tie.
std::optional<std::string> limiting(const Report& report, Budget PartReport::*scenario) {
    std::optional<std::string> reference;
    std::int64_t smallest = 0;
    for (const auto& [ref, part] : report.parts) {
        const auto& remaining = (part.*scenario).remaining;
        if (!remaining) return std::nullopt;
        if (!reference || remaining->min_mgy < smallest) {
            smallest = remaining->min_mgy;
            reference = ref;
        }
    }
    return reference;
}

} // namespace

std::optional<Interval> outward_mgy(std::int64_t min_ugy_si, std::int64_t max_ugy_si) {
    if (min_ugy_si < 0 || max_ugy_si < min_ugy_si) return std::nullopt;
    return Interval{min_ugy_si / 1000, max_ugy_si / 1000 + (max_ugy_si % 1000 != 0)};
}

Report audit(const AuditInput& input) {
    Report report;
    report.unit_serial = input.unit_serial;
    if (blank(input.unit_serial) || input.installed.empty()) report.issues.insert("missing_inventory");
    std::map<Lifetime, std::set<std::string>> observed;
    for (const auto& [ref, part] : input.installed) {
        if (blank(ref) || !valid(part.device) || input.retired.contains(part.device) ||
            !observed.try_emplace(part.device).second) report.issues.insert("invalid_inventory");
    }
    if (!report.issues.empty()) return report;

    Records records;
    for (const auto& e : input.exposures) {
        records[e.exposure_id].push_back(&e);
        const auto it = observed.find(e.device);
        if (e.unit_serial != input.unit_serial || !valid(e.device) || blank(e.exposure_id)) {
            report.issues.insert("invalid_exposure_identity");
        } else if (it != observed.end()) {
            it->second.insert(e.exposure_id);
        } else if (!input.retired.contains(e.device) || e.stage == Stage::Proposed) {
            report.issues.insert("unbound_exposure");
        }
    }
    for (const auto& [id, rows] : records) {
        if (rows.size() > 1) report.issues.insert("repeated_exposure_id");
    }

    bool reject = false;
    bool hold = false;
    for (const auto& [ref, part] : input.installed) {
        auto& result = report.parts[ref];
        result = assess(input, part, records, observed.at(part.device));
        reject |= result.with_scan.decision == Decision::Reject;
        hold |= result.with_scan.decision == Decision::Hold;
    }
    report.limiting_without_scan = limiting(report, &PartReport::without_scan);
    report.limiting_with_scan = limiting(report, &PartReport::with_scan);
    if (report.issues.empty()) {
        if (reject) report.decision = Decision::Reject;
        else if (!hold) report.decision = Decision::Accept;
    }
    return report;
}

namespace {

std::string quote(std::string_view s) {
    constexpr char hex[] = "0123456789abcdef";
    std::string result = "\"";
    for (unsigned char ch : s) {
        if (ch < 0x20) {
            result += "\\u00";
            result += hex[ch >> 4];
            result += hex[ch & 15];
        } else {
            if (ch == '"' || ch == '\\') result += '\\';
            result += static_cast<char>(ch);
        }
    }
    return result + '"';
}

const char* name(Decision decision) {
    if (decision == Decision::Accept) return "Accept";
    if (decision == Decision::Reject) return "Reject";
    return "Hold";
}

void write_issues(std::ostream& out, const std::set<std::string>& issues) {
    out << '[';
    for (auto it = issues.begin(); it != issues.end(); ++it) {
        if (it != issues.begin()) out << ',';
        out << quote(*it);
    }
    out << ']';
}

void write_interval(std::ostream& out, const std::optional<Interval>& interval) {
    if (interval) out << '[' << interval->min_mgy << ',' << interval->max_mgy << ']';
    else out << "null";
}

void write_budget(std::ostream& out, const Budget& b) {
    out << "{\"decision\":" << quote(name(b.decision)) << ",\"total_mgy\":";
    write_interval(out, b.total);
    out << ",\"remaining_mgy\":";
    write_interval(out, b.remaining);
    out << '}';
}

} // namespace

std::string Report::json() const {
    std::ostringstream out;
    out.imbue(std::locale::classic());
    out << "{\"unit_serial\":" << quote(unit_serial) << ",\"basis\":\"mGy(Si)\",\"decision\":"
        << quote(name(decision)) << ",\"limiting_without_scan\":"
        << (limiting_without_scan ? quote(*limiting_without_scan) : "null")
        << ",\"limiting_with_scan\":" << (limiting_with_scan ? quote(*limiting_with_scan) : "null")
        << ",\"issues\":";
    write_issues(out, issues);
    out << ",\"parts\":[";
    for (auto it = parts.begin(); it != parts.end(); ++it) {
        if (it != parts.begin()) out << ',';
        const auto& [ref, part] = *it;
        out << "{\"reference\":" << quote(ref)
            << ",\"device_instance_id\":" << quote(part.device.device_instance_id)
            << ",\"device_lifetime\":" << part.device.device_lifetime
            << ",\"family\":" << quote(family_name(part.family))
            << ",\"retention_test_id\":" << quote(part.retention_test_id)
            << ",\"limit_mgy_si\":";
        if (part.limit_mgy_si) out << *part.limit_mgy_si;
        else out << "null";
        out << ",\"without_scan\":";
        write_budget(out, part.without_scan);
        out << ",\"with_scan\":";
        write_budget(out, part.with_scan);
        out << ",\"issues\":";
        write_issues(out, part.issues);
        out << '}';
    }
    out << "]}\n";
    return out.str();
}

} // namespace kr::axi_xray
