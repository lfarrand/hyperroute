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
    if (!ok)
        throw std::invalid_argument(message);
}
constexpr std::string_view hex = "0123456789abcdef";
bool digest(std::string_view s) {
    return s.size() == 64 && s.find_first_not_of(hex) == s.npos;
}
std::string escape(std::string_view s) {
    require(!s.empty() && s.size() <= 1024, "missing or oversize identifier");
    std::string out;
    for (unsigned char c : s) {
        require(c >= 32 && c <= 126, "expected printable ASCII identifier");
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
    std::ifstream in(path, std::ios::binary);
    require(in && fs::is_regular_file(path), "unreadable library asset");
    std::string bytes{std::istreambuf_iterator<char>(in), {}};
    require(!in.bad(), "incomplete library asset");
    return input_sha256(bytes);
}
} // namespace

Records populate(const Suite &suite, const std::vector<Evidence> &reports) {
    using Key = std::tuple<std::string, std::string, std::string>;
    std::map<Key, const Evidence *> index;
    std::set<std::string> ids;
    require(!suite.requirements.empty() && !suite.builds.empty(), "empty regression suite");
    for (const auto &report : reports)
        require(index.emplace(Key{report.requirement, report.variant, report.check}, &report).second,
                "duplicate evidence");
    std::map<Key, const Evidence *> ordered;
    const std::set<std::string> supported{"DRC", "DFM", "SI", "Thermal", "SPICE"};
    for (const auto &req : suite.requirements) {
        require(ids.insert(req.id).second && digest(req.sha256) && !req.checks.empty(),
                "invalid requirement");
        for (const auto &v : req.variants)
            require(suite.builds.contains(v), "unknown assembly");
        for (const auto &[v, rev] : suite.builds) {
            if (!req.variants.empty() && !req.variants.contains(v))
                continue;
            for (const auto &check : req.checks) {
                Key key{req.id, v, check};
                require(supported.contains(check) && index.contains(key),
                        "unsupported check or missing report");
                auto e = index.at(key);
                require(digest(rev.board_sha256) && digest(rev.variant_sha256) && rev == e->revision &&
                            e->requirement_sha256 == req.sha256 && !e->report_bytes.empty(),
                        "stale or empty evidence");
                ordered.emplace(key, e);
            }
        }
    }
    require(index.size() == ordered.size(), "unbound report");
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
    for (const auto &[key, e] : ordered) {
        std::array<std::string, 10> fields{e->requirement,
                                           e->requirement_sha256,
                                           e->variant,
                                           e->revision.board_sha256,
                                           e->revision.variant_sha256,
                                           e->check,
                                           e->passed ? "Pass" : "Fail",
                                           input_sha256(e->report_bytes),
                                           result.head_sha256,
                                           ""};
        std::string payload;
        for (size_t i = 0; i + 1 < fields.size(); ++i)
            payload += std::to_string(fields[i].size()) + ":" + fields[i];
        fields.back() = result.head_sha256 = input_sha256(payload);
        result.passed &= e->passed;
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
    return result;
}

bool verify(const Suite &suite, const std::vector<Evidence> &reports, const Records &records,
            std::string_view trusted_head) {
    try {
        return records.head_sha256 == trusted_head && populate(suite, reports) == records;
    } catch (const std::invalid_argument &) {
        return false;
    }
}

std::vector<Unit> synthesize(std::vector<Pin> pins, Standard standard, unsigned limit) {
    require(!pins.empty() && limit > 0, "invalid unit capacity");
    std::sort(pins.begin(), pins.end(), [](const Pin &a, const Pin &b) {
        return std::tie(a.group, a.number) < std::tie(b.group, b.number);
    });
    std::vector<Unit> units;
    std::set<std::string> numbers;
    const bool iec = standard == Standard::IEC60617;
    const double pitch = iec ? 2500 : 2540;
    unsigned left = 0, right = 0;
    for (const auto &p : pins) {
        require(!p.number.empty() && !p.name.empty() && numbers.insert(p.number).second,
                "invalid or duplicate pin");
        if (units.empty() || units.back().group != p.group || units.back().contacts.size() == limit) {
            units.push_back({p.group, {8 * pitch, 0}, {}});
            left = right = 0;
        }
        auto &unit = units.back();
        bool output = p.role == Role::Output || (p.role == Role::Bidirectional && left > right);
        double x = output ? unit.body_size.x : 0;
        double y = pitch * (output ? ++right : ++left);
        std::string mark;
        if (p.group == Group::Clock)
            mark = iec ? "dynamic" : "triangle";
        if (p.inverted)
            mark += iec ? " polarity" : " bubble";
        unit.contacts.push_back({p, {x, y}, mark});
        unit.body_size.y = pitch * (1. + std::max(left, right));
    }
    return units;
}

fs::path resolve(const Asset &asset, const Registry &registry, const fs::path &root) {
    auto uuid = asset.uuid;
    require(uuid.size() == 36 && digest(asset.content_sha256) && registry.contains(uuid), "unknown model");
    for (size_t i : {8, 13, 18, 23}) {
        require(uuid[i] == '-', "invalid UUID");
        uuid[i] = '0';
    }
    require(uuid.find_first_not_of(hex) == uuid.npos && uuid.find_first_not_of('0') != uuid.npos,
            "invalid UUID");
    const auto &path = registry.at(asset.uuid);
    if (fs::exists(path) || root.empty()) {
        require(file_hash(path) == asset.content_sha256, "model content mismatch");
        return path;
    }
    fs::path found;
    for (const auto &file : fs::recursive_directory_iterator(root)) {
        if (file.is_symlink() || !file.is_regular_file() || file_hash(file.path()) != asset.content_sha256)
            continue;
        require(found.empty(), "ambiguous relocated model");
        found = file.path();
    }
    require(!found.empty(), "missing model");
    return found;
}

FabPadstack chamfered(double width, double height, double c, double drill, double plating, int layers) {
    double x = width / 2, y = height / 2;
    require(std::isfinite(width + height) && c > 0 && c < std::min(x, y) && plating > 0 &&
                drill > 2 * plating && drill < std::min(width, height) &&
                (x + y - c) > drill / std::sqrt(2.) && layers >= 2 && layers <= 256,
            "invalid plated land");
    FabLand land;
    land.shape = FabPadShape::CustomPoly;
    land.size = {drill, drill};
    land.polygon = {{-x + c, -y}, {x - c, -y}, {x, -y + c}, {x, y - c},
                    {x - c, y},   {-x + c, y}, {-x, y - c}, {-x, -y + c}};
    FabPadstack pad;
    pad.hole = FabHole{drill, drill - 2 * plating, 0, plating};
    for (int i = 0; i < layers; ++i)
        pad.lands.emplace(i, land);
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
                drift.push_back({root, binding, hash});
        }
    }
    return drift;
}

} // namespace kr::mbe
