// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#include "kr/mbe_reqif_library_gov.hpp"
#include "kr/input_sha256.hpp"

#include <algorithm>
#include <array>
#include <cmath>
#include <fstream>
#include <iomanip>
#include <iterator>
#include <sstream>
#include <stdexcept>
#include <tuple>

namespace kr::mbe {
namespace fs = std::filesystem;
namespace {
void require(bool ok, const char *message) {
    if (!ok) throw std::invalid_argument(message);
}
constexpr std::string_view hex = "0123456789abcdef";
bool digest(std::string_view s) { return s.size() == 64 && s.find_first_not_of(hex) == s.npos; }
std::string escape_html(std::string_view s) {
    std::string out;
    for (unsigned char c : s) {
        switch (c) {
        case '&':
            out += "&amp;";
            break;
        case '<':
            out += "&lt;";
            break;
        case '>':
            out += "&gt;";
            break;
        case '"':
            out += "&quot;";
            break;
        default:
            out += static_cast<char>(c);
        }
    }
    return out;
}
std::string escape(std::string_view s) {
    require(s.size() <= 1024 &&
                std::all_of(s.begin(), s.end(), [](unsigned char c) { return c >= 32 && c <= 126; }),
            "expected a printable ASCII identifier of up to 1024 bytes");
    return escape_html(s);
}

std::string timestamp(std::chrono::sys_seconds when) {
    using namespace std::chrono;
    auto day = floor<days>(when);
    require(day >= sys_days(year(1) / 1 / 1) && day <= sys_days(year(9999) / 12 / 31),
            "invalid recording time");
    year_month_day ymd(day);
    hh_mm_ss clock(when - day);
    std::ostringstream s;
    s.imbue(std::locale::classic());
    s << std::setfill('0') << std::setw(4) << int(ymd.year()) << '-' << std::setw(2) << unsigned(ymd.month())
      << '-' << std::setw(2) << unsigned(ymd.day()) << 'T' << std::setw(2) << clock.hours().count() << ':'
      << std::setw(2) << clock.minutes().count() << ':' << std::setw(2) << clock.seconds().count() << 'Z';
    return s.str();
}

std::string file_hash(const fs::path &path) {
    require(fs::is_regular_file(path) && !fs::is_symlink(path), "invalid library asset");
    const auto size = fs::file_size(path);
    require(size <= 256 * 1024 * 1024, "library asset exceeds 256 MiB");
    std::ifstream in(path, std::ios::binary);
    std::string bytes(static_cast<std::size_t>(size), 0);
    in.read(bytes.data(), static_cast<std::streamsize>(size));
    require(in && in.peek() == std::char_traits<char>::eof() && !in.bad(), "incomplete library asset");
    return input_sha256(bytes);
}
using Key = std::tuple<std::string, std::string, std::string>;
using Rows = std::map<Key, Record>;

Rows expand(const Suite &suite) {
    Rows rows;
    std::set<std::string> ids;
    require(!suite.requirements.empty() && !suite.builds.empty(), "empty regression suite");
    const std::set<std::string> supported{"DRC", "DFM", "SI", "Thermal", "SPICE", "Solver"};
    for (const auto &req : suite.requirements) {
        require(!req.id.empty() && ids.insert(req.id).second && digest(req.sha256) && !req.checks.empty(),
                "invalid requirement");
        for (const auto &v : req.variants) require(suite.builds.contains(v), "unknown assembly");
        for (const auto &[v, rev] : suite.builds) {
            if (!req.variants.empty() && !req.variants.contains(v)) continue;
            require(!v.empty() && digest(rev.board_sha256) && digest(rev.variant_sha256),
                    "invalid build digest");
            for (const auto &check : req.checks) {
                require(supported.contains(check), "unsupported check");
                require(rows.size() < 1200, "too many verification records");
                rows.emplace(Key{req.id, v, check},
                             Record{req.id, req.sha256, v, check, rev, "unassessed", "", "", ""});
            }
        }
    }
    return rows;
}

Records render(const Suite &suite, Rows rows) {
    const auto time = timestamp(suite.recorded_at);
    auto tag = [&](std::string kind, std::string id) {
        return "<" + kind + " IDENTIFIER=\"_" + id + "\" LAST-CHANGE=\"" + time + "\"";
    };
    const std::array<std::string, 10> names{
        "Requirement", "RequirementSHA256", "Variant",      "BoardSHA256",    "VariantSHA256",
        "Check",       "Verdict",           "ReportSHA256", "PreviousSHA256", "RecordSHA256"};
    Records result{"", input_sha256("ReqIF verification " + time), true};
    auto &xml = result.xml;
    xml =
        "<REQ-IF xmlns=\"http://www.omg.org/spec/ReqIF/20110401/reqif.xsd\">"
        "<THE-HEADER><REQ-IF-HEADER IDENTIFIER=\"_header\"><CREATION-TIME>" +
        time +
        "</CREATION-TIME><REQ-IF-TOOL-ID>Verification</REQ-IF-TOOL-ID><REQ-IF-VERSION>1.0</REQ-IF-VERSION>"
        "<SOURCE-TOOL-ID>Regression</SOURCE-TOOL-ID><TITLE>Verification</TITLE></REQ-IF-HEADER></THE-HEADER>"
        "<CORE-CONTENT><REQ-IF-CONTENT><DATATYPES>" +
        tag("DATATYPE-DEFINITION-STRING", "text") + " MAX-LENGTH=\"1024\"/></DATATYPES><SPEC-TYPES>" +
        tag("SPEC-OBJECT-TYPE", "record") + " LONG-NAME=\"Verification\"><SPEC-ATTRIBUTES>";
    for (const auto &name : names)
        xml += tag("ATTRIBUTE-DEFINITION-STRING", name) + " LONG-NAME=\"" + name +
               "\"><TYPE><DATATYPE-DEFINITION-STRING-REF>_text</DATATYPE-DEFINITION-STRING-REF></TYPE></"
               "ATTRIBUTE-DEFINITION-STRING>";
    xml += "</SPEC-ATTRIBUTES></SPEC-OBJECT-TYPE>" + tag("SPECIFICATION-TYPE", "suite") +
           "/></SPEC-TYPES><SPEC-OBJECTS>";
    std::string children;
    for (auto &[key, row] : rows) {
        row.previous_sha256 = result.head_sha256;
        std::array<std::string, 10> fields{row.requirement,
                                           row.requirement_sha256,
                                           row.variant,
                                           row.revision.board_sha256,
                                           row.revision.variant_sha256,
                                           row.check,
                                           row.status,
                                           row.report_sha256,
                                           row.previous_sha256,
                                           ""};
        std::string payload;
        for (size_t i = 0; i + 1 < fields.size(); ++i)
            payload += std::to_string(fields[i].size()) + ":" + fields[i];
        fields.back() = result.head_sha256 = input_sha256(payload);
        result.passed &= row.status == "pass";
        row.sha256 = result.head_sha256;
        result.rows.push_back(std::move(row));
        const auto &id = result.head_sha256;
        xml += tag("SPEC-OBJECT", id) + "><VALUES>";
        for (size_t i = 0; i < fields.size(); ++i)
            xml += "<ATTRIBUTE-VALUE-STRING THE-VALUE=\"" + escape(fields[i]) +
                   "\"><DEFINITION><ATTRIBUTE-DEFINITION-STRING-REF>_" + names[i] +
                   "</ATTRIBUTE-DEFINITION-STRING-REF></DEFINITION></ATTRIBUTE-VALUE-STRING>";
        xml += "</VALUES><TYPE><SPEC-OBJECT-TYPE-REF>_record</SPEC-OBJECT-TYPE-REF></TYPE></SPEC-OBJECT>";
        children += tag("SPEC-HIERARCHY", "node" + id) + "><OBJECT><SPEC-OBJECT-REF>_" + id +
                    "</SPEC-OBJECT-REF></OBJECT></SPEC-HIERARCHY>";
    }
    xml += "</SPEC-OBJECTS><SPECIFICATIONS>" + tag("SPECIFICATION", "verification") + "><CHILDREN>" +
           children +
           "</CHILDREN><TYPE><SPECIFICATION-TYPE-REF>_suite</SPECIFICATION-TYPE-REF></TYPE></SPECIFICATION>"
           "</SPECIFICATIONS></REQ-IF-CONTENT></CORE-CONTENT></REQ-IF>";
    require(xml.size() <= 4 * 1024 * 1024, "ReqIF exceeds 4 MiB");
    return result;
}
} // namespace

Suite instantiate(const ReqIfTraceabilityEngine &source, std::map<std::string, Revision> builds,
                  std::chrono::sys_seconds time) {
    Suite suite{{}, std::move(builds), time};
    for (const auto &[id, requirement] : source.requirements()) suite.requirements.push_back(requirement);
    return suite;
}

Records populate(const Suite &suite, const std::vector<Evidence> &reports, Missing missing) {
    auto rows = expand(suite);
    for (const auto &report : reports) {
        auto it = rows.find({report.requirement, report.variant, report.check});
        require(it != rows.end(), "unbound report");
        auto &row = it->second;
        require(row.report_sha256.empty(), "duplicate evidence");
        require(row.revision == report.revision && row.requirement_sha256 == report.requirement_sha256 &&
                    !report.report_bytes.empty(),
                "stale or empty evidence");
        row.status = report.passed ? "pass" : "fail";
        row.report_sha256 = input_sha256(report.report_bytes);
    }
    require(missing == Missing::Unassessed || reports.size() == rows.size(), "missing report");
    return render(suite, std::move(rows));
}

Records import_records(const Suite &suite, std::string_view xml, std::string_view trusted_head) {
    auto rows = expand(suite);
    auto values = ReqIfTraceabilityEngine::verification_values(xml);
    require(values.size() == rows.size(), "incomplete verification exchange");
    // Accept only status and report digest from the exchange. Reconstruct every other
    // field from the trusted suite. Compare all bytes, including hierarchy and order.
    auto it = values.begin();
    for (auto &[key, row] : rows) {
        auto &attributes = *it++;
        row.status = attributes["Verdict"];
        row.report_sha256 = attributes["ReportSHA256"];
        require((row.status == "unassessed" && row.report_sha256.empty()) ||
                    ((row.status == "pass" || row.status == "fail") && digest(row.report_sha256)),
                "invalid verification result");
    }
    auto result = render(suite, std::move(rows));
    require(result.head_sha256 == trusted_head && result.xml == xml, "stale or damaged verification chain");
    return result;
}

bool verify(const Suite &suite, const std::vector<Evidence> &reports, const Records &records,
            std::string_view trusted_head) {
    try {
        return records.head_sha256 == trusted_head &&
               populate(suite, reports, Missing::Unassessed) == records;
    } catch (const std::invalid_argument &) {
        return false;
    }
}

std::vector<Unit> synthesize(std::vector<Pin> pins, Standard standard, unsigned limit) {
    require(standard == Standard::IEEE315 || standard == Standard::IEC60617, "unknown symbol standard");
    require(!pins.empty() && limit > 0, "invalid unit capacity");
    std::sort(pins.begin(), pins.end(), [](const Pin &a, const Pin &b) {
        return std::tie(a.group, a.partition, a.number) < std::tie(b.group, b.partition, b.number);
    });
    std::vector<Unit> units;
    std::set<std::string> numbers;
    const bool iec = standard == Standard::IEC60617;
    const double pitch = iec ? 2500 : 2540;
    unsigned left = 0, right = 0;
    for (const auto &p : pins) {
        const auto label = [](const std::string &s) {
            return s.find_first_not_of(' ') != s.npos &&
                   std::none_of(s.begin(), s.end(), [](unsigned char c) { return c < 32 || c == 127; });
        };
        require(label(p.number) && label(p.name) && numbers.insert(p.number).second,
                "invalid or duplicate pin");
        require(p.group >= Group::Power && p.group <= Group::Interface && p.role >= Role::Input &&
                    p.role <= Role::NoConnect,
                "unknown group or electrical type");
        const bool named = p.group == Group::Bank || p.group == Group::Interface;
        require(named ? label(p.partition) : p.partition.empty(), "invalid pin partition");
        const bool supply = p.role == Role::Supply || p.role == Role::PowerOutput;
        require(supply == (p.group == Group::Power || p.group == Group::Ground) &&
                    (!p.inverted || p.role <= Role::Bidirectional) &&
                    (p.group != Group::Clock || p.role <= Role::Bidirectional),
                "incompatible pin properties");
        if (units.empty() || units.back().group != p.group || units.back().partition != p.partition ||
            units.back().contacts.size() == limit) {
            units.push_back({p.group, {8 * pitch, 0}, {}, p.partition});
            left = right = 0;
        }
        auto &unit = units.back();
        bool output = p.role == Role::Output || p.role == Role::PowerOutput ||
                      (p.role == Role::Bidirectional && left > right);
        double x = output ? unit.body_size.x : 0;
        double y = pitch * (output ? ++right : ++left);
        std::string mark;
        if (p.group == Group::Clock) mark = iec ? "dynamic" : "triangle";
        if (p.inverted) mark += iec ? " polarity" : " bubble";
        unit.contacts.push_back({p, {x, y}, mark});
        unit.body_size.y = pitch * (1. + std::max(left, right));
    }
    return units;
}

SchematicLibSymbol symbol(std::string id, std::vector<Pin> pins, Standard standard,
                          std::set<std::string> package, unsigned limit) {
    require(!id.empty(), "missing symbol ID");
    const auto units = synthesize(std::move(pins), standard, limit);
    SchematicLibSymbol result;
    result.lib_id = std::move(id);
    static constexpr std::array types{"input",     "output",  "bidirectional", "power_in",
                                      "power_out", "passive", "no_connect"};
    const bool iec = standard == Standard::IEC60617;
    const double length = iec ? 2.5 : 2.54;
    double height = 0;
    int index = 0;
    for (const auto &unit : units) {
        ++index;
        height = std::max(height, unit.body_size.y);
        for (const auto &contact : unit.contacts) {
            const auto &pin = contact.pin;
            require(package.erase(pin.number) == 1, "unmapped symbol pin");
            const bool right = contact.connection.x != 0;
            std::string style = "line";
            if (pin.group == Group::Clock)
                style = !pin.inverted ? "clock" : iec ? "clock_low" : "inverted_clock";
            else if (pin.inverted)
                style = !iec ? "inverted" : right ? "output_low" : "input_low";
            result.pins.push_back({pin.number, pin.name, types.at(static_cast<size_t>(pin.role)), style,
                                   contact.connection.x / 1000 + (right ? length : -length),
                                   -contact.connection.y / 1000, right ? 180. : 0., length, false, index});
        }
    }
    require(package.empty(), "missing symbol pin");
    result.rectangles.push_back({0, 0, units.front().body_size.x / 1000, -height / 1000});
    return result;
}

namespace {
void validate_uuid(std::string uuid) {
    require(uuid.size() == 36, "invalid UUID");
    for (size_t i : {8, 13, 18, 23}) {
        require(uuid[i] == '-', "invalid UUID");
        uuid[i] = '0';
    }
    require(uuid.find_first_not_of(hex) == uuid.npos && uuid.find_first_not_of('0') != uuid.npos,
            "invalid UUID");
}

std::optional<Kind> kind(const fs::path &path) {
    auto ext = path.extension().string();
    for (char &c : ext)
        if (c >= 'A' && c <= 'Z') c = static_cast<char>(c - 'A' + 'a');
    if (ext == ".kicad_sym") return Kind::Symbol;
    if (ext == ".kicad_mod") return Kind::Footprint;
    if (ext == ".hrpad") return Kind::Padstack;
    if (ext == ".step" || ext == ".stp" || ext == ".wrl") return Kind::Model;
    return {};
}

using Inventory = std::map<fs::path, Binding>;
Inventory inventory(const fs::path &root, bool models_only = false) {
    require(fs::is_directory(root) && !fs::is_symlink(root), "invalid library directory");
    Inventory files;
    for (const auto &file : fs::recursive_directory_iterator(root)) {
        require(!file.is_symlink(), "linked library entry");
        const auto type = kind(file.path());
        if (!type || (models_only && *type != Kind::Model) || file.is_directory()) continue;
        auto rel = file.path().lexically_relative(root);
        files.emplace(rel, Binding{*type, rel, file_hash(file.path())});
    }
    return files;
}
} // namespace

fs::path resolve(const Asset &asset, const Registry &registry, const fs::path &root) {
    validate_uuid(asset.uuid);
    require(digest(asset.content_sha256) && registry.contains(asset.uuid), "unknown model");
    const auto &path = registry.at(asset.uuid);
    require(kind(path) == Kind::Model && !fs::is_symlink(path), "invalid model path");
    std::set<fs::path> reserved;
    for (const auto &[uuid, location] : registry)
        if (uuid != asset.uuid) reserved.insert(fs::weakly_canonical(location));
    require(!reserved.contains(fs::weakly_canonical(path)), "duplicate model binding");
    if (fs::exists(path) || root.empty()) {
        require(file_hash(path) == asset.content_sha256, "model content mismatch");
        return path;
    }
    fs::path found;
    for (const auto &[relative, file] : inventory(root, true)) {
        if (file.sha256 != asset.content_sha256 || reserved.contains(fs::canonical(root / relative)))
            continue;
        require(found.empty(), "ambiguous relocated model");
        found = root / relative;
    }
    require(!found.empty(), "missing model");
    return found;
}

FabPadstack chamfered(double width, double height, double c, double drill, double plating, int layers) {
    FabLand land;
    land.shape = FabPadShape::CustomPoly;
    land.size = {drill, drill};
    land.polygon = chamfer_polygon(width, height, c);
    require(plating > 0 && drill > 2 * plating && layers >= 2 && layers <= 256 &&
                dist_point_polyline_closed({}, land.polygon) > drill / 2,
            "invalid plated land");
    FabPadstack pad;
    pad.hole = FabHole{drill, drill - 2 * plating, 0, plating};
    for (int i = 0; i < layers; ++i) pad.lands.emplace(i, land);
    return pad;
}

std::vector<Drift> audit(const std::vector<fs::path> &projects, const std::vector<Binding> &released) {
    std::vector<Drift> drift;
    for (const auto &root : projects) {
        require(fs::is_directory(root), "missing project");
        for (const auto &binding : released) {
            const auto &rel = binding.relative;
            require(digest(binding.sha256) && !rel.empty() && rel.is_relative(), "invalid release binding");
            auto path = fs::canonical(root);
            for (const auto &component : rel) {
                require(component != "..", "outside project");
                path /= component;
                require(!fs::is_symlink(path), "linked project asset");
            }
            auto hash = fs::exists(path) ? file_hash(path) : std::string{};
            if (hash != binding.sha256)
                drift.push_back({root, binding, hash, hash.empty() ? Issue::Missing : Issue::Modified});
        }
    }
    return drift;
}

std::vector<Binding> baseline(const fs::path &root, const Registry &models) {
    auto files = inventory(root);
    for (const auto &[uuid, relative] : models) {
        validate_uuid(uuid);
        const auto it = files.find(relative);
        require(it != files.end() && it->second.kind == Kind::Model && it->second.uuid.empty(),
                "missing or duplicate model path");
        it->second.uuid = uuid;
    }
    std::vector<Binding> result;
    for (auto &[path, file] : files) result.push_back(std::move(file));
    return result;
}

namespace {
std::string utf8(const fs::path &path) {
    const auto bytes = path.generic_u8string();
    return {bytes.begin(), bytes.end()};
}

std::string quote(std::string_view value) {
    std::string out = "\"";
    for (unsigned char c : value) {
        if (c < 32) {
            out += '\\';
            out += "u00";
            out += hex[c / 16];
            out += hex[c % 16];
        } else {
            if (c == '"' || c == '\\') out += '\\';
            out += static_cast<char>(c);
        }
    }
    return out + '"';
}

void reports(Audit &result) {
    constexpr std::array kinds{"symbol", "footprint", "padstack", "model"};
    constexpr std::array issues{"missing", "stale", "modified", "orphan", "model-mismatch", "ambiguous"};
    constexpr std::array labels{"project",         "path",         "kind", "issue", "uuid",
                                "expected_sha256", "actual_sha256"};
    result.json = "{\"schema_version\":1,\"findings\":[";
    result.html = "<!doctype html><meta charset=utf-8><title>Central Library Governance</title>"
                  "<style>body{font:1rem system-ui}table{border-collapse:collapse}th,td{padding:.5rem;"
                  "text-align:left;border:1px solid #abb}td{overflow-wrap:anywhere}</style>"
                  "<h1>Central Library Governance</h1><table><thead><tr>";
    for (auto label : labels) {
        result.html += std::string("<th>") + label + "</th>";
        if (!result.text.empty()) result.text += '\t';
        result.text += label;
    }
    result.html += "</tr></thead><tbody>";
    result.text += '\n';
    for (const auto &finding : result.findings) {
        const auto &b = finding.expected;
        const std::array<std::string, 7> fields{utf8(finding.project),
                                                utf8(b.relative),
                                                kinds.at(static_cast<size_t>(b.kind)),
                                                issues.at(static_cast<size_t>(finding.issue)),
                                                b.uuid,
                                                b.sha256,
                                                finding.actual_sha256};
        if (result.json.back() != '[') result.json += ',';
        result.json += '{';
        result.html += "<tr>";
        for (size_t i = 0; i < fields.size(); ++i) {
            const auto value = quote(fields[i]);
            if (i) {
                result.json += ',';
                result.text += '\t';
            }
            result.json += quote(labels[i]) + ":" + value;
            result.text += value;
            result.html += "<td>" + escape_html(fields[i]) + "</td>";
        }
        result.json += '}';
        result.html += "</tr>";
        result.text += '\n';
    }
    result.json += "]}\n";
    result.html += "</tbody></table>\n";
}
} // namespace

Audit scan(const std::vector<fs::path> &projects, const std::vector<Binding> &released) {
    require(!projects.empty(), "no project directories");
    Inventory expected;
    std::set<std::string> uuids;
    for (const auto &b : released) {
        const auto &rel = b.relative;
        require(!rel.empty() && rel.is_relative() && rel.lexically_normal() == rel && *rel.begin() != ".." &&
                    kind(rel) == b.kind && digest(b.sha256) && expected.emplace(rel, b).second,
                "invalid or duplicate release path");
        for (const auto &old : b.superseded)
            require(digest(old) && old != b.sha256, "invalid previous release");
        if (!b.uuid.empty()) {
            validate_uuid(b.uuid);
            require(b.kind == Kind::Model && uuids.insert(b.uuid).second, "invalid model index");
        }
    }
    Audit result;
    for (const auto &root : std::set<fs::path>(projects.begin(), projects.end())) {
        auto local = inventory(root);
        // Reserve every exact path before looking for a moved model. A copy that
        // belongs to another UUID must never repair a missing binding.
        std::map<std::string, std::vector<fs::path>> candidates;
        std::map<std::string, size_t> absent;
        for (const auto &[path, b] : local)
            if (b.kind == Kind::Model && !expected.contains(path)) candidates[b.sha256].push_back(path);
        for (const auto &[path, b] : expected)
            if (!b.uuid.empty() && !local.contains(path)) ++absent[b.sha256];
        for (const auto &[path, b] : expected) {
            auto it = local.find(path);
            if (it == local.end()) {
                auto &matches = candidates[b.sha256];
                if (!b.uuid.empty() && !matches.empty()) {
                    if (matches.size() == 1 && absent.at(b.sha256) == 1)
                        local.erase(matches.front());
                    else
                        result.findings.push_back({root, b, {}, Issue::Ambiguous});
                } else {
                    result.findings.push_back({root, b, {}, Issue::Missing});
                }
                continue;
            }
            const auto &hash = it->second.sha256;
            if (hash != b.sha256) {
                auto issue = b.superseded.contains(hash) ? Issue::Stale
                             : b.kind == Kind::Model     ? Issue::ModelMismatch
                                                         : Issue::Modified;
                result.findings.push_back({root, b, hash, issue});
            }
            local.erase(it);
        }
        for (const auto &[path, b] : local)
            result.findings.push_back({root, {b.kind, path, {}}, b.sha256, Issue::Orphan});
    }
    reports(result);
    return result;
}
} // namespace kr::mbe
