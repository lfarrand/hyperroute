// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#include "kr/compliance_audit.hpp"

#include "kr/input_sha256.hpp"
#include "strict_json.hpp"

#include <algorithm>
#include <chrono>
#include <cmath>
#include <limits>
#include <set>
#include <stdexcept>
#include <tuple>

namespace kr {
namespace {

using Status = ComplianceStatus;
using Json = detail::JsonValue;
using Object = std::map<std::string, Json>;
using View = std::string_view;

void require(bool valid, View field) {
    if (!valid) throw std::invalid_argument("Invalid compliance declaration: " + std::string(field));
}

bool text(View value) {
    return !value.empty() && value.front() != ' ' && value.back() != ' ' &&
           std::none_of(value.begin(), value.end(), [](unsigned char c) { return c < 32 || c == 127; });
}

bool digits(View value) {
    return !value.empty() && value.find_first_not_of("0123456789") == View::npos;
}

bool date(View s) {
    if (s.size() != 10 || s[4] != '-' || s[7] != '-') return false;
    auto number = [](View v) {
        unsigned n = 0;
        if (!digits(v)) return n;
        for (char c : v) n = n * 10 + static_cast<unsigned>(c - '0');
        return n;
    };
    const auto y = number(s.substr(0, 4));
    return y != 0 && std::chrono::year_month_day{std::chrono::year{static_cast<int>(y)},
        std::chrono::month{number(s.substr(5, 2))}, std::chrono::day{number(s.substr(8))}}.ok();
}

bool valid_cas(View s) {
    if (s.size() < 7 || s.size() > 12 || s.front() == '0' || s[s.size() - 5] != '-' ||
        s[s.size() - 2] != '-' || !digits(s.substr(0, s.size() - 5)) ||
        !digits(s.substr(s.size() - 4, 2)) || !digits(s.substr(s.size() - 1))) return false;
    int sum = 0, weight = 1;
    for (auto it = s.rbegin() + 1; it != s.rend(); ++it)
        if (*it != '-') sum += (*it - '0') * weight++;
    return sum % 10 == s.back() - '0';
}

// Reject decimal inputs that could round across an integer ppm boundary.
// Input has already passed the JSON number grammar.
void check_precision(View number) {
    const auto mantissa = number.substr(0, number.find_first_not_of("-0123456789."));
    const auto digits_count = std::count_if(mantissa.begin(), mantissa.end(),
        [](char c) { return c >= '0' && c <= '9'; });
    require(digits_count <= std::numeric_limits<double>::digits10, "ppm precision");
}

Json parse_json(View input) {
    Json result;
    std::string error;
    if (!detail::StrictJsonParser(input).parse(result, error)) throw std::invalid_argument(error);
    return result;
}

// The normalized XML profile has one root and empty Substance children. No
// directives, external entities, mixed content or recursive element parsing.
class DeclarationXml {
public:
    explicit DeclarationXml(View input) : in_(input) {}

    Object parse() {
        consume("<?xml version=\"1.0\"?>");
        whitespace();
        expect("<Declaration");
        auto root = attributes();
        if (!consume("/>")) {
            expect(">");
            whitespace();
            Json list;
            list.kind = Json::Kind::Array;
            while (consume("<Substance")) {
                Json row;
                row.kind = Json::Kind::Object;
                row.obj_val = attributes();
                expect("/>");
                list.arr_val.push_back(std::move(row));
                whitespace();
            }
            expect("</Declaration>");
            require(root.emplace("substances", std::move(list)).second, "substances");
        }
        whitespace();
        require(in_.empty(), "trailing XML");
        return root;
    }

private:
    View in_;
    bool consume(View token) {
        if (!in_.starts_with(token)) return false;
        in_.remove_prefix(token.size());
        return true;
    }
    void expect(View token) { require(consume(token), token); }
    bool whitespace() {
        const auto size = in_.size();
        while (!in_.empty() && detail::is_ascii_space(in_.front())) in_.remove_prefix(1);
        return size != in_.size();
    }
    std::string quoted() {
        require(!in_.empty() && (in_.front() == '"' || in_.front() == '\''), "attribute quote");
        const char end = in_.front();
        in_.remove_prefix(1);
        std::string value;
        while (!in_.empty() && in_.front() != end) {
            if (in_.front() != '&') {
                require(in_.front() != '<' && static_cast<unsigned char>(in_.front()) >= 32, "attribute");
                value += in_.front();
                in_.remove_prefix(1);
            } else if (consume("&amp;")) value += '&';
            else if (consume("&quot;")) value += '"';
            else if (consume("&apos;")) value += '\'';
            else if (consume("&lt;")) value += '<';
            else if (consume("&gt;")) value += '>';
            else require(false, "XML entity");
        }
        require(!in_.empty(), "unterminated attribute");
        in_.remove_prefix(1);
        return value;
    }
    Object attributes() {
        Object fields;
        while (whitespace() && !in_.starts_with('>') && !in_.starts_with('/')) {
            const auto length = in_.find_first_not_of("abcdefghijklmnopqrstuvwxyz_0123456789");
            require(length != 0 && length != View::npos, "attribute name");
            const std::string name(in_.substr(0, length));
            in_.remove_prefix(length);
            whitespace();
            expect("=");
            whitespace();
            Json field;
            field.kind = Json::Kind::String;
            field.str_val = quoted();
            if (name == "ppm" || name == "signed" || name == "single_source" || name == "complete") {
                auto scalar = parse_json(field.str_val);
                if (name == "ppm") check_precision(View(field.str_val).substr(scalar.byte_start));
                field = std::move(scalar);
            }
            require(fields.emplace(name, std::move(field)).second, "duplicate attribute");
        }
        return fields;
    }
};

Object decode(View input) {
    while (!input.empty() && detail::is_ascii_space(input.front())) input.remove_prefix(1);
    if (input.starts_with('<')) return DeclarationXml(input).parse();
    auto root = parse_json(input);
    require(root.kind == Json::Kind::Object, "root");
    if (auto list = root.obj_val.find("substances"); list != root.obj_val.end()) {
        for (const auto& row : list->second.arr_val) {
            if (auto ppm = row.obj_val.find("ppm"); ppm != row.obj_val.end())
                check_precision(input.substr(ppm->second.byte_start));
        }
    }
    return std::move(root.obj_val);
}

std::string take(Object& fields, const std::string& key) {
    auto node = fields.extract(key);
    if (!node) return {};
    require(node.mapped().kind == Json::Kind::String, key);
    return std::move(node.mapped().str_val);
}

std::optional<bool> flag(Object& fields, const std::string& key) {
    auto node = fields.extract(key);
    if (!node) return std::nullopt;
    require(node.mapped().kind == Json::Kind::Bool, key);
    return node.mapped().bool_val;
}

// 2011/65/EU, Annex II as amended by (EU) 2015/863. The normalized
// profile reports group totals for Cr(VI), PBB and PBDE under these keys.
const std::map<std::string, int> rohs_limits{
    {"7439-92-1", 1000}, {"7439-97-6", 1000}, {"7440-43-9", 100}, {"18540-29-9", 1000},
    {"59536-65-1", 1000}, {"32534-81-9", 1000}, {"117-81-7", 1000}, {"85-68-7", 1000},
    {"84-74-2", 1000}, {"84-69-5", 1000}
};

bool applicable(const SubstanceCheck& s) {
    if (s.cas != "7439-92-1") return false;
    if (s.exemption == "6(c)") return s.application == "copper_alloy" && s.ppm <= 40000;
    if (s.exemption == "7(a)") return s.application == "high_melting_solder" && s.ppm >= 850000;
    return s.exemption == "7(c)-I" && s.application == "glass_or_ceramic";
}

SubstanceCheck substance(Object& fields, bool rohs, View as_of) {
    SubstanceCheck s;
    s.scope = take(fields, "scope");
    s.cas = take(fields, "cas");
    require(text(s.scope) && valid_cas(s.cas), "scope or CAS");
    auto ppm = fields.extract("ppm");
    require(ppm && ppm.mapped().kind == Json::Kind::Number, "ppm");
    s.ppm = ppm.mapped().num_val;
    require(s.ppm >= 0 && s.ppm <= 1000000, "ppm range");
    s.limit_ppm = 1000;
    if (rohs) {
        require(rohs_limits.contains(s.cas), "RoHS group");
        s.limit_ppm = rohs_limits.at(s.cas);
        s.exemption = take(fields, "exemption");
        s.application = take(fields, "application");
        s.valid_from = take(fields, "valid_from");
        s.valid_until = take(fields, "valid_until");
    }
    require(fields.empty(), "unexpected substance field");
    s.status = Status::Pass;
    if (s.ppm <= s.limit_ppm) s.reason = "within limit";
    else if (!rohs) s.reason = "SVHC disclosure threshold exceeded";
    else if (s.exemption.empty()) s.reason = "homogeneous material limit exceeded";
    else if (!applicable(s)) s.reason = "inapplicable exemption";
    else if (!date(s.valid_from) || !date(s.valid_until) || s.valid_from > as_of)
        s.reason = "invalid or future exemption";
    else if (s.valid_until < as_of) s.reason = "expired exemption";
    else {
        s.reason = "active exemption";
        return s;
    }
    if (s.ppm > s.limit_ppm) s.status = Status::NonCompliant;
    return s;
}

void materials(Object& fields, ComplianceEvidence& doc, bool rohs, View as_of) {
    const auto complete = flag(fields, "complete");
    auto list = fields.extract("substances");
    if (!list) {
        doc.reason = "missing substances";
        return;
    }
    require(list.mapped().kind == Json::Kind::Array, "substances");
    std::map<std::string, std::set<std::string>> seen;
    Status status = Status::Pass;
    for (auto& row : list.mapped().arr_val) {
        require(row.kind == Json::Kind::Object, "substance");
        auto s = substance(row.obj_val, rohs, as_of);
        require(seen[s.scope].insert(s.cas).second, "duplicate scope and CAS");
        status = std::max(status, s.status);
        doc.substances.push_back(std::move(s));
    }
    std::sort(doc.substances.begin(), doc.substances.end());
    const bool all_groups = !seen.empty() && std::all_of(seen.begin(), seen.end(), [](const auto& entry) {
        return entry.second.size() == rohs_limits.size();
    });
    if (!complete.value_or(false) || (rohs && !all_groups))
        status = std::max(status, Status::Unassessed);
    doc.status = status;
    if (status == Status::NonCompliant) doc.reason = "threshold exceeded";
    else if (status == Status::Unassessed) doc.reason = "incomplete substance coverage";
    else doc.reason = "declared limits met";
}

void minerals(Object& fields, ComplianceEvidence& doc) {
    doc.status = Status::Pass;
    for (const auto* metal : {"tin", "tantalum", "tungsten", "gold"}) {
        auto& response = doc.minerals[metal];
        response = take(fields, metal);
        if (response == "adverse") doc.status = Status::NonCompliant;
        else if (response != "conflict_free" && response != "not_present")
            doc.status = std::max(doc.status, Status::Unassessed);
    }
    if (doc.status == Status::Pass) doc.reason = "3TG declaration supplied";
    else if (doc.status == Status::NonCompliant) doc.reason = "adverse 3TG declaration";
    else doc.reason = "incomplete 3TG declaration";
}

SupplyRisk supply_risk(const ComplianceEvidence& d) {
    if (d.lifecycle == "EOL") return SupplyRisk::EOL;
    if (d.lifecycle == "LTB") return SupplyRisk::LTB;
    if (d.lifecycle == "NRND") return SupplyRisk::NRND;
    if (d.lifecycle != "Active" || !d.single_source) return SupplyRisk::Unknown;
    return *d.single_source ? SupplyRisk::SingleSource : SupplyRisk::Low;
}

void lifecycle(Object& fields, ComplianceEvidence& doc) {
    doc.lifecycle = take(fields, "lifecycle");
    doc.single_source = flag(fields, "single_source");
    const auto risk = supply_risk(doc);
    if (risk == SupplyRisk::Unknown) doc.reason = "unknown lifecycle or sourcing";
    else if (risk == SupplyRisk::Low) {
        doc.status = Status::Pass;
        doc.reason = "active and multi-source";
    } else {
        doc.status = Status::NonCompliant;
        doc.reason = risk == SupplyRisk::SingleSource ? "single source" : doc.lifecycle;
    }
}

void check_provenance(ComplianceEvidence& doc, View as_of) {
    if (!doc.signed_declaration) doc.reason = "unsigned declaration";
    else if (!text(doc.issuer)) doc.reason = "missing issuer";
    else if (!date(doc.issued) || !date(doc.retrieved) || !date(doc.expires) ||
             doc.issued > doc.retrieved || doc.retrieved > as_of || doc.issued > doc.expires)
        doc.reason = "invalid or future declaration dates";
    else if (doc.expires < as_of) doc.reason = "expired declaration";
    else return;
    doc.status = Status::Unassessed;
}

bool identified(const VariantCostPart& part) {
    return text(part.manufacturer) && text(part.order_code) && text(part.package);
}

ComplianceCheck resolve(std::vector<ComplianceEvidence> docs) {
    std::sort(docs.begin(), docs.end(), [](const auto& a, const auto& b) { return a.sha256 < b.sha256; });
    const auto& first = docs.front();
    if (docs.size() == 1) return {first.status, first.reason, std::move(docs)};
    return {Status::Unassessed, "ambiguous declarations", std::move(docs)};
}

}  // namespace

ComplianceAuditor::ComplianceAuditor(std::string as_of, std::string jurisdiction)
    : as_of_(std::move(as_of)), jurisdiction_(std::move(jurisdiction)) {
    require(date(as_of_) && text(jurisdiction_), "audit date or jurisdiction");
}

void ComplianceAuditor::ingest(std::string_view bytes) {
    auto fields = decode(bytes);
    VariantCostPart part{take(fields, "manufacturer"), take(fields, "mpn"), take(fields, "package")};
    auto revision = take(fields, "revision");
    const auto jurisdiction = take(fields, "jurisdiction");
    require(identified(part) && text(revision) && text(jurisdiction), "applicability");
    const auto kind = take(fields, "kind");
    ComplianceEvidence doc;
    doc.standard = take(fields, "standard");
    doc.issuer = take(fields, "issuer");
    doc.issued = take(fields, "issued");
    doc.retrieved = take(fields, "retrieved");
    doc.expires = take(fields, "expires");
    doc.signed_declaration = flag(fields, "signed").value_or(false);
    doc.sha256 = input_sha256(bytes);
    if (kind == "rohs" || kind == "reach") {
        require(doc.standard == "IPC-1752A" || doc.standard == "IPC-1754", "material standard");
        materials(fields, doc, kind == "rohs", as_of_);
    } else if (kind == "3tg") {
        require(doc.standard == "IPC-1755", "minerals standard");
        minerals(fields, doc);
    } else {
        require(kind == "lifecycle" && doc.standard == "snapshot", "lifecycle snapshot");
        lifecycle(fields, doc);
    }
    require(fields.empty(), "unexpected declaration field");
    check_provenance(doc, as_of_);
    if (jurisdiction != jurisdiction_) return;
    auto& docs = documents_[{std::move(part), std::move(revision)}][kind];
    if (std::none_of(docs.begin(), docs.end(), [&](const auto& d) { return d.sha256 == doc.sha256; }))
        docs.push_back(std::move(doc));
}

PartCompliance ComplianceAuditor::assess(const VariantCostPart& part, const std::string& revision) const {
    PartCompliance result;
    result.part = part;
    result.revision = revision;
    result.jurisdiction = jurisdiction_;
    result.as_of = as_of_;
    const auto found = documents_.find({part, revision});
    if (found == documents_.end()) return result;
    const auto& kinds = found->second;
    if (kinds.contains("rohs")) result.rohs = resolve(kinds.at("rohs"));
    if (kinds.contains("reach")) result.reach = resolve(kinds.at("reach"));
    if (kinds.contains("3tg")) result.minerals = resolve(kinds.at("3tg"));
    if (kinds.contains("lifecycle")) result.lifecycle = resolve(kinds.at("lifecycle"));
    if (result.lifecycle.status != Status::Unassessed)
        result.risk = supply_risk(result.lifecycle.documents.front());
    result.environmental_status = std::max({result.rohs.status, result.reach.status, result.minerals.status});
    result.status = std::max(result.environmental_status, result.lifecycle.status);
    return result;
}

ComplianceReport ComplianceAuditor::audit(const AssemblyVariantReport& assembly) const {
    ComplianceReport report{assembly.variant, assembly.revision, jurisdiction_, as_of_, {}};
    for (const auto& p : assembly.parts) {
        if (p.dnp) continue;
        auto assessment = assess({p.manufacturer, p.mpn, p.package}, assembly.revision);
        if (!text(p.reference) || p.status == "unassessed" || p.status == "violated")
            assessment.status = std::max(assessment.status, Status::Unassessed);
        if (report.fitted.empty()) report.status = assessment.status;
        else report.status = std::max(report.status, assessment.status);
        report.fitted.push_back({p.reference, p.object_id, std::move(assessment)});
    }
    std::sort(report.fitted.begin(), report.fitted.end(), [](const auto& a, const auto& b) {
        return std::tie(a.reference, a.object_id, a.assessment.part, a.assessment.status) <
               std::tie(b.reference, b.object_id, b.assessment.part, b.assessment.status);
    });
    return report;
}

AlternateComparison AlternateEquivalenceChecker::check(const AlternateParameters& required,
        const AlternateParameters& alternate, const ComplianceAuditor& auditor, const std::string& revision) {
    AlternateComparison result;
    result.candidate = auditor.assess(alternate.part, revision);
    auto& ok = result.passed;
    const auto& a = alternate;
    const auto& r = required;
    ok["identity"] = identified(r.part) && identified(a.part);
    ok["package"] = text(r.part.package) && a.part.package == r.part.package;
    ok["footprint"] = text(r.footprint) && a.footprint == r.footprint;
    ok["value"] = text(r.value) && a.value == r.value;
    ok["pinout"] = !r.pins.empty() && a.pins == r.pins &&
        std::all_of(r.pins.begin(), r.pins.end(), [](const auto& pin) {
            return text(pin.first) && text(pin.second);
        });
    auto at_least = [](const auto& actual, const auto& limit) {
        return actual && limit && std::isfinite(*actual) && std::isfinite(*limit) &&
               *limit >= 0 && *actual >= *limit;
    };
    ok["voltage_v"] = at_least(a.voltage_v, r.voltage_v);
    ok["current_a"] = at_least(a.current_a, r.current_a);
    ok["power_w"] = at_least(a.power_w, r.power_w);
    ok["tolerance_pct"] = at_least(r.tolerance_pct, a.tolerance_pct);
    const bool omit = r.omit_capacitor_checks && !r.esr_ohm && r.dielectric.empty();
    ok["esr_ohm"] = omit || at_least(r.esr_ohm, a.esr_ohm);
    ok["dielectric"] = omit ||
                       (text(r.dielectric) && a.dielectric == r.dielectric);
    auto range = [](const auto& p) {
        return p.temperature_min_c && p.temperature_max_c &&
               std::isfinite(*p.temperature_min_c) && std::isfinite(*p.temperature_max_c) &&
               *p.temperature_min_c <= *p.temperature_max_c;
    };
    const bool valid_range = range(a) && range(r);
    ok["temperature_min_c"] = valid_range && *a.temperature_min_c <= *r.temperature_min_c;
    ok["temperature_max_c"] = valid_range && *a.temperature_max_c >= *r.temperature_max_c;
    ok["rohs"] = result.candidate.rohs.status == Status::Pass;
    ok["reach"] = result.candidate.reach.status == Status::Pass;
    ok["3tg"] = result.candidate.minerals.status == Status::Pass;
    ok["compliance"] = result.candidate.environmental_status == Status::Pass;
    ok["lifecycle"] = result.candidate.lifecycle.status == Status::Pass;
    result.equivalent = std::all_of(ok.begin(), ok.end(), [](const auto& check) { return check.second; });
    return result;
}

}  // namespace kr
