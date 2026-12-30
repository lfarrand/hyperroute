// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#include "kr/part_library_workflow.hpp"

#include "kr/input_sha256.hpp"
#include "strict_json.hpp"

#include <algorithm>
#include <array>
#include <limits>
#include <stdexcept>
#include <utility>

namespace kr {
namespace {

using Fields = std::map<std::string, std::string>;
using Json = detail::JsonValue;

void require(bool valid, const char* reason) {
    if (!valid) throw std::invalid_argument(reason);
}

bool present(std::string_view value) {
    return value.find_first_not_of(" \t\r\n\f\v") != std::string_view::npos;
}

bool digest(std::string_view value) {
    return value.size() == 64 && value.find_first_not_of("0123456789abcdefABCDEF") == value.npos;
}

// Identity matching is independent of the process locale.
std::string folded(std::string_view value) {
    std::string result;
    for (char c : value) {
        if (detail::is_ascii_space(c) || c == '\v' || c == '\f') continue;
        result += c >= 'a' && c <= 'z' ? static_cast<char>(c - 'a' + 'A') : c;
    }
    return result;
}

std::string order_code(std::string_view value) {
    auto result = folded(value);
    std::erase_if(result, [](char c) { return c == '-' || c == '_'; });
    return result;
}

// One insertion, deletion or substitution. Similarity alone never aliases parts.
bool near(std::string_view a, std::string_view b) {
    if (a.size() < b.size()) std::swap(a, b);
    if (a.size() - b.size() > 1) return false;
    const auto prefix = std::mismatch(b.begin(), b.end(), a.begin()).first - b.begin();
    const auto n = static_cast<std::size_t>(prefix);
    return n == b.size() || a.substr(n + 1) == b.substr(n + (a.size() == b.size()));
}

std::string quote(std::string_view value) {
    constexpr char hex[] = "0123456789abcdef";
    std::string out = "\"";
    for (unsigned char c : value) {
        if (c < 32) {
            out += "\\u00";
            out += hex[c / 16];
            out += hex[c % 16];
        } else {
            if (c == '"' || c == '\\') out += '\\';
            out += static_cast<char>(c);
        }
    }
    return out + '"';
}

std::string boolean(bool value) { return value ? "true" : "false"; }

template<class Range, class Format>
std::string array(const Range& values, Format format) {
    std::string out = "[";
    for (const auto& value : values) {
        if (out.size() > 1) out += ',';
        out += format(value);
    }
    return out + ']';
}

std::string fields(const Fields& values) {
    std::string out = "{";
    for (const auto& [key, value] : values) {
        if (out.size() > 1) out += ',';
        out += quote(key) + ":" + quote(value);
    }
    return out + '}';
}

std::string request_json(const PartRequest& r) {
    return "{\"request_id\":" + quote(r.request_id) + ",\"requester\":" + quote(r.requester) +
           ",\"manufacturer\":" + quote(r.manufacturer) + ",\"mpn\":" + quote(r.mpn) +
           ",\"datasheet_sha256\":" + quote(r.datasheet_sha256) + ",\"package_code\":" + quote(r.package_code) +
           ",\"target_library\":" + quote(r.target_library) + ",\"needed_by_project\":" + quote(r.needed_by_project) +
           ",\"parametric_fields\":" + fields(r.parametric_fields) +
           ",\"expected_pin_count\":" + std::to_string(r.expected_pin_count) + "}";
}

std::string assets_json(const PartAssets& a) {
    return "{\"symbol_sha256\":" + quote(a.symbol_sha256) + ",\"footprint_sha256\":" + quote(a.footprint_sha256) +
           ",\"model3d_sha256\":" + quote(a.model3d_sha256) + ",\"pin_map_sha256\":" + quote(a.pin_map_sha256) +
           ",\"symbol_pins\":" + array(a.symbol_pins, quote) + ",\"footprint_pads\":" + array(a.footprint_pads, quote) +
           ",\"pin_to_pad\":" + fields(a.pin_to_pad) + ",\"pad_anchors\":" + fields(a.pad_anchors) +
           ",\"datasheet_pin_count\":" + std::to_string(a.datasheet_pin_count) +
           ",\"ipc7351_courtyard\":" + boolean(a.ipc7351_courtyard) + ",\"silkscreen\":" + boolean(a.silkscreen) +
           ",\"pin1_indicator\":" + boolean(a.pin1_indicator) + ",\"body_height_um\":" + std::to_string(a.body_height_um) +
           ",\"orientation_degrees\":" + std::to_string(a.orientation_degrees) + ",\"lifecycle\":" + quote(a.lifecycle) +
           ",\"rohs\":" + quote(a.rohs) + ",\"reach\":" + quote(a.reach) +
           ",\"exemption_reason\":" + quote(a.exemption_reason) + "}";
}

std::string promotion_json(const PartPromotion& p) {
    return "{\"request_id\":" + quote(p.request_id) + ",\"target_library\":" + quote(p.target_library) +
           ",\"manufacturer\":" + quote(p.manufacturer) + ",\"mpn\":" + quote(p.mpn) +
           ",\"package_code\":" + quote(p.package_code) + ",\"revision\":" + std::to_string(p.revision) +
           ",\"review_sha256\":" + quote(p.review_sha256) + ",\"reviewer_id\":" + quote(p.reviewer_id) + "}";
}

std::string state_name(PartState state) {
    static constexpr std::array names{"DRAFT", "DUPLICATE_CHECKED", "ASSETS_ATTACHED", "CHECKLIST_PASSED",
                                      "IN_REVIEW", "APPROVED_RELEASED", "REJECTED_REWORK", "DEPRECATED_SUPERSEDED"};
    return names.at(static_cast<std::size_t>(state));
}

bool complete_map(const PartAssets& a) {
    std::set<std::string> pins(a.symbol_pins.begin(), a.symbol_pins.end());
    std::set<std::string> pads(a.footprint_pads.begin(), a.footprint_pads.end());
    if (pins.empty() || pins.size() != a.symbol_pins.size() || pads.size() != a.footprint_pads.size())
        return false;
    for (const auto& [pin, pad] : a.pin_to_pad) {
        if (!present(pin) || !present(pad) || !pins.erase(pin) || !pads.erase(pad)) return false;
    }
    for (const auto& [pad, tag] : a.pad_anchors) {
        if (!present(pad) || (tag != "thermal" && tag != "mechanical") || !pads.erase(pad)) return false;
    }
    return pins.empty() && pads.empty();
}

std::vector<std::string> findings(const PartRecord& part) {
    const auto& a = part.assets;
    std::vector<std::string> issues;
    if (!digest(a.symbol_sha256) || !digest(a.footprint_sha256) ||
        !digest(a.model3d_sha256) || !digest(a.pin_map_sha256))
        issues.emplace_back("Missing or invalid asset SHA-256");
    if (!complete_map(a)) issues.emplace_back("Pin and pad mapping is incomplete or ambiguous");
    const int expected = part.request.expected_pin_count;
    if (a.datasheet_pin_count <= 0 || static_cast<std::size_t>(a.datasheet_pin_count) != a.symbol_pins.size() ||
        (expected && expected != a.datasheet_pin_count))
        issues.emplace_back("Datasheet pin count disagrees with symbol or request");
    if (!a.ipc7351_courtyard || !a.silkscreen || !a.pin1_indicator)
        issues.emplace_back("Missing IPC-7351 courtyard, silkscreen or pin-1 indicator");
    if (a.body_height_um <= 0 || a.orientation_degrees < 0 || a.orientation_degrees >= 360)
        issues.emplace_back("Missing or invalid 3D height or orientation");
    const auto life = order_code(a.lifecycle);
    if (life.empty() || life == "UNKNOWN" || life.find("EOL") != life.npos ||
        life.find("ENDOFLIFE") != life.npos || life.find("OBSOLETE") != life.npos)
        issues.emplace_back("Missing or retired lifecycle");
    if (!present(a.rohs) || !present(a.reach))
        issues.emplace_back("Missing compliance evidence");
    if ((life == "EXEMPT" || folded(a.rohs) == "EXEMPT" || folded(a.reach) == "EXEMPT") &&
        !present(a.exemption_reason))
        issues.emplace_back("Exemption requires a rationale");
    return issues;
}

}  // namespace

PartLibraryWorkflow::PartLibraryWorkflow(bool require_independent_reviewer)
    : independent_(require_independent_reviewer),
      audit_sha256_(input_sha256("part-library-workflow:1:" + boolean(independent_))) {}

PartRecord& PartLibraryWorkflow::lookup(const std::string& id) {
    auto it = records_.find(id);
    require(it != records_.end(), "Unknown canonical request ID");
    return it->second;
}

const PartRecord& PartLibraryWorkflow::record(const std::string& id) const {
    return records_.at(id);
}

void PartLibraryWorkflow::log(const PartRecord& part, const std::string& action, const std::string& details) {
    const auto event = "{\"previous_sha256\":" + quote(audit_sha256_) + ",\"action\":" + quote(action) +
                       ",\"id\":" + quote(part.request.request_id) + ",\"state\":" + quote(state_name(part.state)) +
                       ",\"revision\":" + std::to_string(part.revision) + ",\"review_sha256\":" +
                       quote(part.review_sha256) + ",\"details\":" + details + "}";
    events_.push_back(event);
    audit_sha256_ = input_sha256(event);
}

PartSubmission PartLibraryWorkflow::submit(const PartRequest& r) {
    require(present(r.request_id) && !submitted_.contains(r.request_id), "Missing or reused request ID");
    require(present(r.requester) && present(r.manufacturer) && !order_code(r.mpn).empty() &&
            present(r.package_code) && present(r.target_library) && present(r.needed_by_project) &&
            r.expected_pin_count >= 0, "Incomplete part request");
    require(digest(r.datasheet_sha256), "A datasheet SHA-256 citation is required");
    for (const auto& [key, value] : r.parametric_fields)
        require(present(key) && present(value), "Empty parametric field");

    PartSubmission result;
    const auto code = order_code(r.mpn);
    const auto manufacturer = folded(r.manufacturer);
    for (const auto& [id, part] : records_) {
        const auto& other = part.request;
        const auto other_code = order_code(other.mpn);
        const bool same = code == other_code && folded(other.manufacturer) == manufacturer;
        if (!same && !catalog_.contains(id)) continue;
        const bool similar = !same && near(code, other_code);
        const bool equivalent = !r.parametric_fields.empty() && r.parametric_fields == other.parametric_fields &&
                                folded(r.package_code) == folded(other.package_code);
        if (same || similar || equivalent) result.matches.push_back({id, same, similar, equivalent});
        if (!same) continue;
        result.canonical_id = id;
        if (part.state == PartState::DEPRECATED_SUPERSEDED)
            result.conflict = "Superseded by " + part.replacement_id;
        else if (r.expected_pin_count != other.expected_pin_count ||
                 folded(r.package_code) != folded(other.package_code) ||
                 folded(r.datasheet_sha256) != folded(other.datasheet_sha256) ||
                 r.parametric_fields != other.parametric_fields)
            result.conflict = "Order code conflicts with the existing pin count, package, datasheet or parameters";
    }
    submitted_.insert(r.request_id);
    if (result.canonical_id.empty()) {
        result.canonical_id = r.request_id;
        auto& part = records_[r.request_id];
        part.request = r;
        part.state = PartState::DUPLICATE_CHECKED;
    }
    const auto matches = array(result.matches, [](const LibraryPartMatch& m) {
        return "{\"id\":" + quote(m.request_id) + ",\"same_order_code\":" + boolean(m.same_order_code) +
               ",\"similar_mpn\":" + boolean(m.similar_mpn) +
               ",\"equivalent_parameters\":" + boolean(m.equivalent_parameters) + "}";
    });
    log(record(result.canonical_id), "submit", "{\"request\":" + request_json(r) +
        ",\"matches\":" + matches + ",\"conflict\":" + quote(result.conflict) + "}");
    return result;
}

void PartLibraryWorkflow::attach(const std::string& id, const std::string& author_id,
                                 PartAssets assets, std::string revised_package) {
    auto& part = lookup(id);
    require(part.state != PartState::DEPRECATED_SUPERSEDED, "Cannot edit a superseded part");
    require(present(author_id), "Missing author");
    if (revised_package.empty()) revised_package = part.request.package_code;
    require(present(revised_package), "Missing package");
    std::sort(assets.symbol_pins.begin(), assets.symbol_pins.end());
    std::sort(assets.footprint_pads.begin(), assets.footprint_pads.end());
    if (part.revision && part.state != PartState::REJECTED_REWORK && part.author_id == author_id &&
        part.request.package_code == revised_package && part.assets == assets)
        return;

    // Rebuild the candidate so no decision fields can survive an edit. Even a
    // revert to previously reviewed bytes receives a fresh revision.
    PartRecord next;
    next.request = part.request;
    next.request.package_code = std::move(revised_package);
    next.assets = std::move(assets);
    next.author_id = author_id;
    next.revision = part.revision + 1;
    next.state = PartState::ASSETS_ATTACHED;
    const auto details = "{\"author_id\":" + quote(next.author_id) + ",\"package_code\":" +
                         quote(next.request.package_code) + ",\"assets\":" + assets_json(next.assets) + "}";
    next.review_sha256 = input_sha256(request_json(next.request) + "\n" + std::to_string(next.revision) + "\n" + details);
    catalog_.erase(id);
    part = std::move(next);
    log(part, "attach", details);
}

std::vector<std::string> PartLibraryWorkflow::check(const std::string& id) {
    auto& part = lookup(id);
    require(part.state == PartState::ASSETS_ATTACHED, "Attach assets before checking");
    auto issues = findings(part);
    if (issues.empty()) part.state = PartState::CHECKLIST_PASSED;
    log(part, "check", array(issues, quote));
    return issues;
}

std::string PartLibraryWorkflow::begin_review(const std::string& id) {
    auto& part = lookup(id);
    require(part.state == PartState::CHECKLIST_PASSED, "Checklist has not passed");
    part.state = PartState::IN_REVIEW;
    log(part, "begin_review", "{}");
    return part.review_sha256;
}

void PartLibraryWorkflow::decide(const std::string& id, const std::string& review_sha256,
                                 std::string reviewer_id, PartDisposition disposition,
                                 std::string reason, std::string replacement_id) {
    auto& part = lookup(id);
    const bool retire = disposition == PartDisposition::Deprecate;
    require(part.state == PartState::IN_REVIEW || (retire && part.state == PartState::APPROVED_RELEASED),
            "No open review for this decision");
    require(review_sha256 == part.review_sha256, "Stale review digest");
    require(present(reviewer_id) && (!independent_ || folded(reviewer_id) != folded(part.author_id)),
            "Reviewer missing or not independent");
    require(disposition == PartDisposition::Approve || present(reason), "Disposition requires a reason");
    require(retire ? replacement_id != id && catalog_.contains(replacement_id) : replacement_id.empty(),
            "Only deprecation takes a replacement and it must be a different released part");

    std::string details = "{\"reviewer_id\":" + quote(reviewer_id) + ",\"reason\":" + quote(reason) +
                          ",\"replacement_id\":" + quote(replacement_id);
    const auto& r = part.request;
    if (disposition == PartDisposition::Approve) {
        PartPromotion promotion{id, r.target_library, r.manufacturer, r.mpn, r.package_code,
                                part.revision, review_sha256, reviewer_id};
        details += ",\"promotion\":" + promotion_json(promotion);
        catalog_.emplace(id, std::move(promotion));
        part.state = PartState::APPROVED_RELEASED;
    } else if (disposition == PartDisposition::Reject) {
        part.state = PartState::REJECTED_REWORK;
    } else {
        require(retire, "Invalid disposition");
        catalog_.erase(id);
        part.state = PartState::DEPRECATED_SUPERSEDED;
    }
    part.reviewer_id = std::move(reviewer_id);
    part.reason = std::move(reason);
    part.replacement_id = std::move(replacement_id);
    log(part, "decide", details + "}");
}

std::string PartLibraryWorkflow::to_json() const {
    return "{\"schema\":1,\"require_independent_reviewer\":" + boolean(independent_) +
           ",\"events\":" + array(events_, [](const auto& e) -> const auto& { return e; }) +
           ",\"audit_sha256\":" + quote(audit_sha256_) + ",\"catalog\":" +
           array(catalog_, [](const auto& entry) { return promotion_json(entry.second); }) + "}";
}

namespace {

const Json& member(const Json& obj, const char* key) {
    const auto it = obj.obj_val.find(key);
    require(it != obj.obj_val.end(), "Missing workflow field");
    return it->second;
}

const std::string& text(const Json& obj, const char* key) {
    return member(obj, key).str_val;
}

int number(const Json& obj, const char* key) {
    const auto& value = member(obj, key);
    require(value.is_int && value.int_val >= std::numeric_limits<int>::min() &&
            value.int_val <= std::numeric_limits<int>::max(), "Invalid workflow integer");
    return static_cast<int>(value.int_val);
}

Fields read_fields(const Json& obj) {
    Fields result;
    for (const auto& [key, value] : obj.obj_val) result.emplace(key, value.str_val);
    return result;
}

std::vector<std::string> read_list(const Json& list) {
    std::vector<std::string> result;
    for (const auto& item : list.arr_val) result.push_back(item.str_val);
    return result;
}

PartRequest read_request(const Json& r) {
    return {text(r, "request_id"), text(r, "requester"), text(r, "manufacturer"), text(r, "mpn"),
            text(r, "datasheet_sha256"), text(r, "package_code"), text(r, "target_library"),
            text(r, "needed_by_project"), read_fields(member(r, "parametric_fields")), number(r, "expected_pin_count")};
}

PartAssets read_assets(const Json& a) {
    return {text(a, "symbol_sha256"), text(a, "footprint_sha256"), text(a, "model3d_sha256"),
            text(a, "pin_map_sha256"), read_list(member(a, "symbol_pins")), read_list(member(a, "footprint_pads")),
            read_fields(member(a, "pin_to_pad")), read_fields(member(a, "pad_anchors")), number(a, "datasheet_pin_count"),
            member(a, "ipc7351_courtyard").bool_val, member(a, "silkscreen").bool_val, member(a, "pin1_indicator").bool_val,
            number(a, "body_height_um"), number(a, "orientation_degrees"), text(a, "lifecycle"),
            text(a, "rohs"), text(a, "reach"), text(a, "exemption_reason")};
}

PartDisposition read_disposition(const std::string& state) {
    if (state == "APPROVED_RELEASED") return PartDisposition::Approve;
    if (state == "REJECTED_REWORK") return PartDisposition::Reject;
    require(state == "DEPRECATED_SUPERSEDED", "Invalid decision state");
    return PartDisposition::Deprecate;
}

}  // namespace

PartLibraryWorkflow PartLibraryWorkflow::from_json(std::string_view json, bool require_independent_reviewer) {
    Json root;
    std::string error;
    if (!detail::StrictJsonParser(json).parse(root, error)) throw std::invalid_argument(error);
    PartLibraryWorkflow workflow(require_independent_reviewer);
    for (const auto& event : member(root, "events").arr_val) {
        const auto& action = text(event, "action");
        const auto& id = text(event, "id");
        const auto& d = member(event, "details");
        if (action == "submit") {
            workflow.submit(read_request(member(d, "request")));
        } else if (action == "attach") {
            workflow.attach(id, text(d, "author_id"), read_assets(member(d, "assets")), text(d, "package_code"));
        } else if (action == "check") {
            workflow.check(id);
        } else if (action == "begin_review") {
            workflow.begin_review(id);
        } else {
            require(action == "decide", "Unknown workflow event");
            workflow.decide(id, text(event, "review_sha256"), text(d, "reviewer_id"),
                            read_disposition(text(event, "state")), text(d, "reason"), text(d, "replacement_id"));
        }
    }
    // Exact canonical comparison also checks field types, unknown fields, event
    // order, derived findings, revision digests, promotions and the caller's policy.
    require(workflow.to_json() == json, "Noncanonical or inconsistent workflow log");
    return workflow;
}

}  // namespace kr
