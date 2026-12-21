// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#include "kr/assembly_variant.hpp"

#include "kr/board_input.hpp"
#include "kr/finding_witness.hpp"
#include "strict_json.hpp"

#include <algorithm>
#include <charconv>
#include <map>
#include <set>
#include <stdexcept>
#include <tuple>

namespace kr {

const char* assembly_issue_code_name(AssemblyIssue issue) {
    switch (issue) {
        case AssemblyIssue::Unassessed: return "assembly.unassessed";
        case AssemblyIssue::Duplicate: return "assembly.duplicate";
        case AssemblyIssue::Quantity: return "assembly.quantity";
        case AssemblyIssue::Missing: return "assembly.missing";
        case AssemblyIssue::Extra: return "assembly.extra";
        case AssemblyIssue::Alternate: return "assembly.alternate";
        case AssemblyIssue::Fit: return "assembly.fit";
    }
    throw std::logic_error("Unknown assembly issue");
}

namespace {

using Issue = AssemblyIssue;
using Json = detail::JsonValue;

std::string child(const KiCadSExpr* node, std::string_view key) {
    const auto* field = node ? node->find(key) : nullptr;
    return field ? field->atom_at(1) : "";
}

void check_variant(const KiCadPcb& pcb, const AssemblyVariantOptions& opt) {
    Json project;
    std::string error;
    if (!detail::StrictJsonParser(opt.project_json).parse(project, error) || project.kind != Json::Kind::Object)
        throw std::invalid_argument("Invalid assembly project. " + error);
    std::set<std::string> board_names, project_names;
    if (const auto* list = pcb.root.find("variants")) {
        for (const auto* v : list->find_all("variant")) board_names.insert(child(v, "name"));
    }
    const auto& schematic = project.obj_val["schematic"];
    if (auto it = schematic.obj_val.find("variants"); it != schematic.obj_val.end()) {
        if (it->second.kind != Json::Kind::Array) throw std::invalid_argument("Expected a list of variants");
        for (const auto& v : it->second.arr_val) {
            const auto& name = v.obj_val.contains("name") ? v.obj_val.at("name") : v;
            if (name.kind != Json::Kind::String || name.str_val.empty())
                throw std::invalid_argument("Missing project variant name");
            project_names.insert(name.str_val);
        }
    }
    if (opt.variant.empty()) return;
    if (!board_names.contains(opt.variant) && !project_names.contains(opt.variant))
        throw std::invalid_argument("Unknown assembly variant '" + opt.variant + "'");
    if ((!board_names.empty() && !board_names.contains(opt.variant)) ||
        (!project_names.empty() && !project_names.contains(opt.variant)))
        throw std::invalid_argument("Board and project disagree on the assembly variant");
}

// The schematic update writes the effective sheet and symbol overrides to
// each footprint. The instance path distinguishes occurrences of one symbol.
AssemblyPart resolve(const KiCadPcb& pcb, const KiCadFootprint& fp, const AssemblyVariantOptions& opt) {
    const auto& node = pcb.root.items.at(fp.top_level_index);
    AssemblyPart p;
    p.uuid = fp.uuid;
    p.path = child(&node, "path");
    p.position_um = fp.position_um;
    p.layer = fp.layer;
    p.reference = fp.reference;
    p.package = fp.library_id;
    p.value = fp.value;
    p.reference_source = "property.Reference";
    p.package_source = "footprint";
    p.value_source = "property.Value";
    p.mpn_source = "absent";
    for (const auto* prop : node.find_all("property")) {
        const auto& name = prop->atom_at(1);
        if (name == "MPN" || (name == "Manufacturer Part Number" && p.mpn_source == "absent")) {
            p.mpn = prop->atom_at(2);
            p.mpn_source = "property." + name;
        }
    }
    const KiCadSExpr* selected = nullptr;
    for (const auto* v : node.find_all("variant")) {
        if (opt.variant.empty() || child(v, "name") != opt.variant) continue;
        if (selected) throw std::invalid_argument("Duplicate variant on " + p.reference);
        selected = v;
    }
    const std::string source = "variant[" + opt.variant + "].";
    if (selected) {
        for (const auto* field : selected->find_all("field")) {
            const auto name = child(field, "name");
            auto set = [&](std::string& value, std::string& origin) {
                value = child(field, "value");
                origin = source + "field." + name;
            };
            if (name == "MPN" || name == "Manufacturer Part Number") set(p.mpn, p.mpn_source);
            if (name == "Reference") set(p.reference, p.reference_source);
            if (name == "Footprint") set(p.package, p.package_source);
            if (name == "Value") set(p.value, p.value_source);
        }
    }
    auto flag = [&](const std::string& key, std::string& reason) {
        if (const auto* bit = selected ? selected->find(key) : nullptr) {
            reason = source + key;
            if (bit->size() == 1 || bit->atom_at(1) == "yes" || bit->atom_at(1) == "true") return true;
            if (bit->atom_at(1) == "no" || bit->atom_at(1) == "false") return false;
            throw std::invalid_argument("Invalid " + key + " on " + p.reference);
        }
        const auto* attr = node.find("attr");
        const bool present = attr && std::any_of(attr->items.begin(), attr->items.end(),
            [&](const auto& item) { return item.atom == key; });
        reason = (present ? "attr." : "default.") + key;
        return present;
    };
    p.dnp = flag("dnp", p.dnp_source);
    p.exclude_from_bom = flag("exclude_from_bom", p.bom_source);
    p.exclude_from_pos_files = flag("exclude_from_pos_files", p.position_source);
    const bool filtered = p.dnp && opt.exclude_dnp;
    p.in_bom = !p.exclude_from_bom && !filtered;
    p.in_position_file = !p.exclude_from_pos_files && !filtered;
    p.bom_reason = filtered && !p.exclude_from_bom ? "--exclude-dnp" : p.bom_source;
    p.position_reason = filtered && !p.exclude_from_pos_files ? "--exclude-dnp" : p.position_source;
    p.object_id = make_assembly_object_id(fp, p.path);
    p.status = p.in_bom ? "listed" : "excluded";
    return p;
}

using Row = std::vector<std::string>;

std::vector<Row> read_csv(std::string_view csv) {
    if (csv.starts_with("\xef\xbb\xbf")) csv.remove_prefix(3);
    std::vector<Row> rows;
    Row row;
    std::string cell;
    bool quoted = false, closed = false;
    for (std::size_t i = 0; i < csv.size(); ++i) {
        const char c = csv[i];
        if (quoted) {
            if (c != '"') cell += c;
            else if (i + 1 < csv.size() && csv[i + 1] == '"') { cell += c; ++i; }
            else { quoted = false; closed = true; }
        } else if (c == ',' || c == '\n' || c == '\r') {
            row.push_back(cell);
            cell.clear();
            closed = false;
            if (c != ',') {
                if (row.size() != 1 || !row.front().empty()) rows.push_back(std::move(row));
                row.clear();
                if (c == '\r' && i + 1 < csv.size() && csv[i + 1] == '\n') ++i;
            }
        } else if (closed || (c == '"' && !cell.empty())) {
            throw std::invalid_argument("Invalid quote in BOM");
        } else if (c == '"') quoted = true;
        else cell += c;
    }
    if (quoted) throw std::invalid_argument("Unclosed quote in BOM");
    if (!row.empty() || !cell.empty() || closed) {
        row.push_back(cell);
        rows.push_back(std::move(row));
    }
    return rows;
}

std::optional<unsigned> number(std::string_view text) {
    unsigned n = 0;
    auto [end, ec] = std::from_chars(text.data(), text.data() + text.size(), n);
    if (ec != std::errc{} || end != text.data() + text.size()) return std::nullopt;
    return n;
}

std::string_view trim(std::string_view s) {
    while (!s.empty() && detail::is_ascii_space(s.front())) s.remove_prefix(1);
    while (!s.empty() && detail::is_ascii_space(s.back())) s.remove_suffix(1);
    return s;
}

// Limit expansion before allocation. Preserve zero padding on numbered references.
Row references(std::string_view group) {
    Row refs;
    do {
        const auto comma = group.find(',');
        auto token = trim(group.substr(0, comma));
        const auto dash = token.find('-');
        if (token.empty()) return {};
        if (dash == token.npos) refs.emplace_back(token);
        else {
            auto left = trim(token.substr(0, dash));
            auto right = trim(token.substr(dash + 1));
            const auto start = left.find_last_not_of("0123456789") + 1;
            const auto prefix = left.substr(0, start);
            if (prefix.empty()) return {};
            if (right.starts_with(prefix)) right.remove_prefix(prefix.size());
            auto digits = left.substr(start);
            const auto lo = number(digits), hi = number(right);
            if (!lo || !hi || *hi < *lo || digits.size() > 10 || prefix.size() > 256 ||
                refs.size() >= 100000 || *hi - *lo >= 100000 - refs.size()) return {};
            for (unsigned offset = 0; offset <= *hi - *lo; ++offset) {
                auto suffix = std::to_string(*lo + offset);
                if (digits.starts_with('0') && suffix.size() < digits.size())
                    suffix.insert(0, digits.size() - suffix.size(), '0');
                refs.push_back(std::string(prefix) + suffix);
            }
        }
        if (comma == group.npos) break;
        group.remove_prefix(comma + 1);
    } while (true);
    return refs;
}

void compare(AssemblyVariantReport& report, const AssemblyVariantOptions& opt) {
    std::map<std::string, std::vector<AssemblyPart*>> by_ref;
    std::map<std::pair<std::string, std::string>, int> keys;
    for (auto& p : report.parts) {
        by_ref[p.reference].push_back(&p);
        ++keys[{p.uuid, p.path}];
    }
    auto finding = [&](Issue issue, AssemblyPart* part, const std::string& ref,
                       std::string message, std::size_t row = 0) {
        if (part && part->status != "violated")
            part->status = issue == Issue::Unassessed ? "unassessed" : "violated";
        report.findings.push_back({issue, part ? part->object_id : make_board_scope_object_id("bom|" + ref),
                                   ref, std::move(message), row});
    };
    for (auto& p : report.parts) {
        if (p.uuid.empty() || p.path.empty() || p.reference.empty() || keys.at({p.uuid, p.path}) != 1 ||
            by_ref.at(p.reference).size() != 1) {
            finding(Issue::Unassessed, &p, p.reference, "Missing or ambiguous UUID, path or reference");
        }
        if (p.in_bom && (trim(p.value).empty() || trim(p.package).empty() || trim(p.mpn).empty()))
            finding(Issue::Unassessed, &p, p.reference, "Missing board value, footprint or MPN");
    }
    if (!opt.bom_csv) {
        if (opt.bom_variant || opt.bom_revision) throw std::invalid_argument("Missing BOM for the export identity");
        return;
    }
    if (opt.bom_variant && *opt.bom_variant != report.variant)
        throw std::invalid_argument("BOM variant differs from the requested variant");
    if (opt.bom_revision && *opt.bom_revision != report.revision)
        throw std::invalid_argument("BOM revision differs from the board revision");

    auto rows = read_csv(*opt.bom_csv);
    std::map<std::string, std::size_t> columns;
    if (!rows.empty()) {
        for (std::size_t i = 0; i < rows[0].size(); ++i) {
            auto name = std::string(trim(rows[0][i]));
            if (name == "Reference") name = "Refs";
            if (name == "Quantity" || name == "QUANTITY") name = "Qty";
            if (name == "Manufacturer Part Number") name = "MPN";
            if (!columns.emplace(name, i).second) {
                finding(Issue::Unassessed, nullptr, "", "Ambiguous BOM column " + name);
                for (auto& p : report.parts) if (p.in_bom) p.status = "unassessed";
                return;
            }
        }
    }
    std::set<std::string> seen;
    bool complete = columns.contains("Refs");
    if (!complete) finding(Issue::Unassessed, nullptr, "", "Missing BOM reference column");
    for (std::size_t i = 1; i < rows.size(); ++i) {
        const auto& row = rows[i];
        auto cell = [&](const std::string& key) -> std::string {
            auto it = columns.find(key);
            return it == columns.end() || it->second >= row.size() ? "" : row[it->second];
        };
        if ((columns.contains("Variant") && cell("Variant") != report.variant) ||
            (columns.contains("Revision") && cell("Revision") != report.revision) ||
            (columns.contains("ExcludeDNP") && cell("ExcludeDNP") != (opt.exclude_dnp ? "true" : "false")))
            throw std::invalid_argument("Stale BOM identity or export options at row " + std::to_string(i + 1));
        const auto group = cell("Refs");
        const auto refs = references(group);
        if (refs.empty() || row.size() != rows[0].size()) {
            finding(Issue::Unassessed, nullptr, group, "Invalid reference group or row width", i + 1);
            complete = false;
            continue;
        }
        const auto qty = number(cell("Qty"));
        for (const auto& ref : refs) {
            auto it = by_ref.find(ref);
            AssemblyPart* p = it != by_ref.end() && it->second.size() == 1 ? it->second.front() : nullptr;
            auto add = [&](Issue issue, const std::string& reason) { finding(issue, p, ref, reason, i + 1); };
            if (!seen.insert(ref).second) add(Issue::Duplicate, "Duplicate BOM reference");
            if (!qty) add(Issue::Unassessed, "Missing or invalid quantity");
            else if (*qty != refs.size()) add(Issue::Quantity, "Quantity differs from the reference count");
            if (it == by_ref.end() || (p && !p->in_bom)) {
                add(Issue::Extra, "Unexpected BOM reference");
                continue;
            }
            if (!p) continue;  // Ambiguous board reference. Do not select one instance.
            auto check_field = [&](const std::string& field, const std::string& expected) {
                const auto actual = cell(field);
                if (trim(actual).empty()) add(Issue::Unassessed, "Missing BOM " + field);
                else if (!trim(expected).empty() && actual != expected)
                    add(Issue::Alternate, "BOM " + field + " differs from the board");
            };
            check_field("Value", p->value);
            check_field("Footprint", p->package);
            check_field("MPN", p->mpn);
            if (columns.contains("DNP")) {
                const auto dnp = cell("DNP");
                if (!dnp.empty() && dnp != "DNP") add(Issue::Unassessed, "Unknown DNP marker");
                else if (p->dnp != !dnp.empty()) add(Issue::Fit, "BOM DNP differs from the board");
            }
            if (p->status == "listed") p->status = "verified";
        }
    }
    for (auto& p : report.parts) {
        if (p.in_bom && !seen.contains(p.reference) && !p.reference.empty() && by_ref.at(p.reference).size() == 1) {
            if (complete) finding(Issue::Missing, &p, p.reference, "Missing BOM reference");
            else finding(Issue::Unassessed, &p, p.reference, "Incomplete BOM reference data");
        }
    }
}

}  // namespace

AssemblyVariantReport audit_assembly_variant(const KiCadPcb& pcb, const AssemblyVariantOptions& opt) {
    check_variant(pcb, opt);
    AssemblyVariantReport report;
    report.variant = opt.variant;
    report.revision = child(pcb.root.find("title_block"), "rev");
    report.board_sha256 = input_sha256(pcb.raw_text);
    report.project_sha256 = input_sha256(opt.project_json);
    if (opt.bom_csv) report.bom_sha256 = input_sha256(*opt.bom_csv);
    report.exclude_dnp = opt.exclude_dnp;
    for (const auto& fp : pcb.footprints) report.parts.push_back(resolve(pcb, fp, opt));
    std::sort(report.parts.begin(), report.parts.end(), [](const auto& a, const auto& b) {
        return std::tie(a.uuid, a.path, a.object_id) < std::tie(b.uuid, b.path, b.object_id);
    });
    compare(report, opt);
    return report;
}

}  // namespace kr
