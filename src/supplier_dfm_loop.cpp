// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#include "kr/supplier_dfm_loop.hpp"

#include "assembly_csv.hpp"
#include "strict_json.hpp"

#include <algorithm>
#include <charconv>
#include "kr/portable_from_chars.hpp"
#include <cmath>
#include <set>
#include <stdexcept>
#include <utility>

namespace kr {
namespace {

using Fields = std::map<std::string, std::string>;
using State = DfmState;

void require(bool valid, const std::string& reason) {
    if (!valid) throw std::invalid_argument(reason);
}

bool present(std::string_view value) {
    return value.find_first_not_of(" \t\r\n") != value.npos;
}

std::string digest(std::string value) {
    require(value.size() == 64 && value.find_first_not_of("0123456789abcdefABCDEF") == value.npos,
            "Expected a package SHA-256");
    for (char& c : value)
        if (c >= 'A' && c <= 'F') c = static_cast<char>(c - 'A' + 'a');
    return value;
}

std::string field(const Fields& row, const std::string& name, bool required = true) {
    auto it = row.find(name);
    if (!required && it == row.end()) return {};
    require(it != row.end() && (!required || present(it->second)), "Missing DFM field: " + name);
    return it->second;
}

void check_column(const std::string& name) {
    static const std::set<std::string> columns{
        "supplier_id", "eq_id", "category", "severity", "submission_package_sha256",
        "rule_id", "process", "instance_id", "feature_id", "layer", "refdes", "net",
        "x_mm", "y_mm", "x", "y", "units", "proposed_modification"};
    require(columns.contains(name), "Unknown DFM field: " + name);
}

std::int64_t coordinate(const std::string& text, double scale) {
    double value = 0;
    const auto end = text.data() + text.size();
    const auto parsed = kr::from_chars_double(text.data(), end, value);
    require(parsed.ec == std::errc{} && parsed.ptr == end && std::abs(value * scale) <= 1e13,
            "Invalid DFM coordinate");
    return std::llround(value * scale);
}

DfmAnchor locate(const Fields& row, const DfmFrames& frames) {
    static const std::set<std::string> categories{
        "annular_ring", "solder_mask_sliver", "silkscreen_on_pad", "drill_to_copper",
        "impedance_stackup", "bom_polarity", "courtyard_collision", "panel_tab"};
    DfmAnchor a;
    a.category = field(row, "category");
    require(categories.contains(a.category), "Unknown DFM category");
    a.rule_id = row.contains("rule_id") ? field(row, "rule_id") : a.category;
    a.process = field(row, "process", false);
    a.instance_id = field(row, "instance_id", false);
    a.feature_id = field(row, "feature_id", false);
    a.layer = field(row, "layer");
    a.refdes = field(row, "refdes", false);
    a.net = field(row, "net", false);
    require(present(a.refdes) || present(a.net) || present(a.feature_id), "Missing DFM feature anchor");

    const bool mm = row.contains("x_mm") || row.contains("y_mm");
    const auto units = row.contains("units") ? field(row, "units") : std::string{};
    if (mm) {
        require(!row.contains("x") && !row.contains("y") && (units.empty() || units == "mm"),
                "Conflicting DFM coordinates or units");
    } else {
        require(units == "mm" || units == "mil" || units == "in", "Unknown DFM units");
    }
    const double scale = units == "mil" ? 25400 : units == "in" ? 25400000 : 1000000;
    a.x_nm = coordinate(field(row, mm ? "x_mm" : "x"), scale);
    a.y_nm = coordinate(field(row, mm ? "y_mm" : "y"), scale);
    if (a.instance_id.empty() && frames.empty()) return a;

    const auto it = frames.find(a.instance_id);
    require(present(a.instance_id) && it != frames.end(), "Missing panel instance transform");
    const auto& f = it->second;
    constexpr std::int64_t limit = 10'000'000'000'000;
    require(f.origin_x_nm >= -limit && f.origin_x_nm <= limit &&
            f.origin_y_nm >= -limit && f.origin_y_nm <= limit, "Invalid panel origin");
    const auto x = a.x_nm - f.origin_x_nm, y = a.y_nm - f.origin_y_nm;
    switch (f.clockwise_degrees) {
        case 0: a.x_nm = x; a.y_nm = y; break;
        case 90: a.x_nm = y; a.y_nm = -x; break;
        case 180: a.x_nm = -x; a.y_nm = -y; break;
        case 270: a.x_nm = -y; a.y_nm = x; break;
        default: throw std::invalid_argument("Unsupported panel rotation");
    }
    if (f.mirror_bottom_x && a.layer.starts_with("B.")) a.x_nm = -a.x_nm;
    return a;
}

}  // namespace

SupplierDfmLoop::SupplierDfmLoop(std::string sha256) {
    current_.baseline_sha256 = digest(std::move(sha256));
    current_.candidate_sha256 = current_.baseline_sha256;
}

void SupplierDfmLoop::ingest_json(std::string_view report, const DfmFrames& frames) {
    using Kind = detail::JsonValue::Kind;
    detail::JsonValue root;
    std::string error;
    if (!detail::StrictJsonParser(report).parse(root, error))
        throw std::invalid_argument("DFM JSON: " + error);
    require(root.kind == Kind::Array, "Expected a DFM array");
    std::vector<Fields> rows;
    for (const auto& entry : root.arr_val) {
        require(entry.kind == Kind::Object, "Expected a DFM object");
        auto& row = rows.emplace_back();
        for (const auto& [name, value] : entry.obj_val) {
            check_column(name);
            const bool number = name == "x_mm" || name == "y_mm" || name == "x" || name == "y";
            require(value.kind == (number ? Kind::Number : Kind::String), "Wrong DFM type: " + name);
            if (number) {
                const auto token = report.substr(value.byte_start);
                row[name] = token.substr(0, token.find_first_of(",} \t\r\n"));
            } else {
                row[name] = value.str_val;
            }
        }
    }
    ingest(rows, frames);
}

void SupplierDfmLoop::ingest_csv(std::string_view report, const DfmFrames& frames) {
    const auto csv = detail::read_csv(report, "DFM CSV");
    require(!csv.empty(), "Missing DFM CSV header");
    const auto& header = csv.front();
    std::set<std::string> seen;
    for (const auto& name : header) {
        check_column(name);
        require(seen.insert(name).second, "Repeated DFM column: " + name);
    }
    std::vector<Fields> rows;
    for (std::size_t i = 1; i < csv.size(); ++i) {
        require(csv[i].size() == header.size(), "Wrong DFM CSV column count");
        auto& row = rows.emplace_back();
        for (std::size_t j = 0; j < header.size(); ++j) row[header[j]] = csv[i][j];
    }
    ingest(rows, frames);
}

void SupplierDfmLoop::ingest(const std::vector<Fields>& rows, const DfmFrames& frames) {
    // Stage a batch so a malformed final row cannot leave a partial inspection.
    auto next = current_.findings;
    std::map<std::pair<std::string, DfmAnchor>, DfmKey> by_feature;
    for (const auto& [key, finding] : next)
        by_feature.emplace(std::make_pair(key.supplier_id, finding.anchor), key);
    for (const auto& row : rows) {
        DfmKey key{field(row, "supplier_id"), field(row, "eq_id")};
        DfmFinding f;
        f.submission_package_sha256 = digest(field(row, "submission_package_sha256"));
        require(f.submission_package_sha256 == current_.baseline_sha256, "Stale DFM report");
        f.reported_round = history_.size() + 1;
        f.anchor = locate(row, frames);
        f.severity = field(row, "severity");
        require(f.severity == "HOLD_BLOCKING" || f.severity == "CLARIFICATION" ||
                f.severity == "ADVISORY", "Unknown DFM severity");
        f.proposed_modification = field(row, "proposed_modification", false);
        // A renumbering must not free an ID for a different feature in the
        // same report. Check the original round independently of row order.
        const auto old = current_.findings.find(key);
        require(old == current_.findings.end() || old->second.anchor == f.anchor,
                "DFM query ID reassigned to a different feature");
        auto [match, added] = by_feature.emplace(std::make_pair(key.supplier_id, f.anchor), key);
        if (!added) {
            const auto& previous = next.at(match->second);
            require(previous.reported_round < f.reported_round, "Duplicate DFM feature in inspection");
            f.previous_eq_id = match->second.eq_id;
            f.state = State::Reopened;
            next.erase(match->second);
            match->second = key;
        }
        require(next.emplace(key, std::move(f)).second, "Conflicting DFM query ID");
    }
    current_.findings.swap(next);
}

void SupplierDfmLoop::set_candidate(std::string sha256) {
    sha256 = digest(std::move(sha256));
    if (current_.candidate_sha256 == sha256) return;
    current_.candidate_sha256 = std::move(sha256);
    // A package digest alone cannot prove that a particular feature was untouched.
    for (auto& [key, f] : current_.findings)
        if (f.decision) f.state = State::StaleResubmissionRequired;
}

void SupplierDfmLoop::investigate(const DfmKey& key) {
    auto& f = current_.findings.at(key);
    require(f.state == State::Open || f.state == State::Reopened, "DFM query is not open");
    f.state = State::Investigating;
}

void SupplierDfmLoop::dispose(const DfmKey& key, const DfmDecision& decision) {
    auto& f = current_.findings.at(key);
    require(f.state == State::Investigating, "Investigate the DFM query first");
    require(present(decision.resolution_note), "Missing DFM resolution note");
    const auto state = decision.disposition;
    const bool adjust = state == State::FabricatorAutoAdjustApproved;
    const bool waive = state == State::WaivedWithRationale;
    require(adjust || waive || state == State::FixedInCandidate || state == State::RejectedFalsePositive,
            "Invalid DFM disposition");
    if (adjust || waive) {
        require(present(decision.reviewer_id), "Missing engineering reviewer");
        require(!adjust || present(f.proposed_modification), "Missing fabrication proposal");
        require(decision.acknowledged_modification == f.proposed_modification,
                "Engineering approval must identify the exact fabrication proposal");
        if (f.anchor.category == "impedance_stackup")
            require(present(decision.signed_waiver_id), "Controlled impedance requires a signed waiver");
    } else {
        require(decision.acknowledged_modification.empty() && decision.signed_waiver_id.empty(),
                "This disposition cannot authorize a fabrication change");
    }
    f.decision = decision;
    f.disposition_sha256 = current_.candidate_sha256;
    f.state = state;
}

void SupplierDfmLoop::verify(const DfmEvidence& proof) {
    auto& f = current_.findings.at(proof.key);
    require(f.decision && f.state == f.decision->disposition, "No current DFM disposition");
    require(proof.inspection_round == history_.size() + 1 && proof.anchor == f.anchor &&
            digest(proof.submission_package_sha256) == f.submission_package_sha256 &&
            digest(proof.candidate_sha256) == current_.candidate_sha256 &&
            f.disposition_sha256 == current_.candidate_sha256, "DFM evidence binding mismatch");
    require(proof.cleared && present(proof.report_id) &&
            (proof.check == DfmCheck::LocalRuleCheck || proof.check == DfmCheck::SupplierReaudit),
            "Missing affirmative DFM clearance");
    if (f.state == State::FixedInCandidate)
        require(current_.candidate_sha256 != current_.baseline_sha256 &&
                current_.candidate_sha256 != f.submission_package_sha256, "Unchanged fabrication package");
    f.evidence = proof;
    f.state = State::VerifiedClosed;
}

void SupplierDfmLoop::reopen(const DfmKey& key) {
    auto& f = current_.findings.at(key);
    require(f.decision.has_value(), "No DFM disposition to reopen");
    f.decision.reset();
    f.evidence.reset();
    f.disposition_sha256.clear();
    f.state = State::Reopened;
}

bool SupplierDfmLoop::resubmission_ready() const {
    if (current_.findings.empty()) return false;
    for (const auto& [key, f] : current_.findings) {
        if (f.state == State::StaleResubmissionRequired ||
            (f.severity == "HOLD_BLOCKING" && f.state != State::VerifiedClosed)) return false;
    }
    return true;
}

void SupplierDfmLoop::resubmit() {
    require(resubmission_ready(), "Unresolved DFM holds or stale dispositions");
    history_.push_back(current_);
    current_.baseline_sha256 = current_.candidate_sha256;
}

namespace {

std::string state_name(State state) {
    switch (state) {
        case State::Open: return "OPEN";
        case State::Investigating: return "INVESTIGATING";
        case State::FixedInCandidate: return "FIXED_IN_CANDIDATE";
        case State::WaivedWithRationale: return "WAIVED_WITH_RATIONALE";
        case State::FabricatorAutoAdjustApproved: return "FABRICATOR_AUTO_ADJUST_APPROVED";
        case State::RejectedFalsePositive: return "REJECTED_FALSE_POSITIVE";
        case State::VerifiedClosed: return "VERIFIED_CLOSED";
        case State::Reopened: return "REOPENED";
        case State::StaleResubmissionRequired: return "STALE_RESUBMISSION_REQUIRED";
    }
    throw std::invalid_argument("Invalid DFM state");
}

std::string quoted_field(std::string_view value, bool json) {
    constexpr char hex[] = "0123456789abcdef";
    std::string out = "\"";
    for (unsigned char c : value) {
        if (json && c < 32) {
            out += "\\u00";
            out += hex[c >> 4];
            out += hex[c & 15];
        } else {
            if (json && (c == '"' || c == '\\')) out += '\\';
            if (!json && c == '"') out += '"';
            out += static_cast<char>(c);
        }
    }
    return out + '"';
}

// The two response formats share a schema and supplier/query ordering.
std::string sheet(const DfmRound& round, std::size_t number, bool json, bool ready) {
    std::string out;
    if (json) {
        out = "{\"round\":" + std::to_string(number) + ",\"baseline_sha256\":\"" + round.baseline_sha256 +
              "\",\"candidate_sha256\":\"" + round.candidate_sha256 + "\",\"resubmission_ready\":" +
              (ready ? "true" : "false") + ",\"findings\":[";
    }
    bool first = true;
    for (const auto& [key, f] : round.findings) {
        const auto& a = f.anchor;
        std::string header, row;
        auto add = [&](const std::string& name, const std::string& value, bool numeric = false) {
            if (!row.empty()) row += ',';
            if (json) row += "\"" + name + "\":";
            else if (first) header += (header.empty() ? "" : ",") + name;
            row += numeric ? value : quoted_field(value, json);
        };
        add("supplier_id", key.supplier_id);
        add("eq_id", key.eq_id);
        add("reported_round", std::to_string(f.reported_round), true);
        add("change", f.reported_round != number ? "carried" : f.previous_eq_id.empty() ? "new" : "recurring");
        add("previous_eq_id", f.previous_eq_id);
        add("category", a.category);
        add("rule_id", a.rule_id);
        add("severity", f.severity);
        add("process", a.process);
        add("instance_id", a.instance_id);
        add("feature_id", a.feature_id);
        add("layer", a.layer);
        add("refdes", a.refdes);
        add("net", a.net);
        add("x_nm", std::to_string(a.x_nm), true);
        add("y_nm", std::to_string(a.y_nm), true);
        add("state", state_name(f.state));
        add("disposition", f.decision ? state_name(f.decision->disposition) : "");
        add("resolution_note", f.decision ? f.decision->resolution_note : "");
        add("reviewer_id", f.decision ? f.decision->reviewer_id : "");
        add("proposed_modification", f.proposed_modification);
        add("acknowledged_modification", f.decision ? f.decision->acknowledged_modification : "");
        add("signed_waiver_id", f.decision ? f.decision->signed_waiver_id : "");
        add("check", !f.evidence ? "" : f.evidence->check == DfmCheck::LocalRuleCheck ?
            "local_rule_check" : "supplier_reaudit");
        add("report_id", f.evidence ? f.evidence->report_id : "");
        add("inspection_round", f.evidence ? std::to_string(f.evidence->inspection_round) : "", f.evidence.has_value());
        add("submission_package_sha256", f.submission_package_sha256);
        add("disposition_sha256", f.disposition_sha256);
        add("candidate_sha256", round.candidate_sha256);
        if (json) {
            if (!first) out += ',';
            out += "{" + row + "}";
        } else {
            if (first) out += header + "\n";
            out += row + "\n";
        }
        first = false;
    }
    if (json) out += "]}\n";
    return out;
}

}  // namespace

std::string SupplierDfmLoop::response_json() const {
    return sheet(current_, history_.size() + 1, true, resubmission_ready());
}

std::string SupplierDfmLoop::response_csv() const {
    return sheet(current_, history_.size() + 1, false, resubmission_ready());
}

}  // namespace kr
