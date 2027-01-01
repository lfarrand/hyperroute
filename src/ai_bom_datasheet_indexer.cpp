// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#include "kr/ai_bom_datasheet_indexer.hpp"
#include "kr/ai_datasheet_rag_bboxes.hpp"

#include <algorithm>
#include <charconv>
#include <cmath>
#include <set>
#include <utility>

#ifdef _WIN32
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#endif

namespace kr::bom_datasheet {
namespace {
namespace fs = std::filesystem;
using View = std::string_view;
using namespace pdf_datasheet;
using ai_memory::DatasheetSpec;
using ai_memory::Fact;
} // namespace

std::string normalize_mpn(std::string_view s) {
    std::string out;
    for (char c : s) {
        if (c >= 'a' && c <= 'z') c -= 'a' - 'A';
        if ((c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9')) out += c;
        else if (c != '-' && c != '_' && c != ' ' && c != '.') return {};
    }
    return out;
}

namespace {
bool family(View a, View b) {
    if (a.size() > b.size()) std::swap(a, b);
    return a.size() >= 4 && a.find_first_of("0123456789") != a.npos &&
           b.starts_with(a) && b.size() > a.size() && b.size() - a.size() <= 8 && b[a.size()] >= 'A';
}

std::string utf8(const fs::path& p) {
    const auto s = p.generic_u8string();
    return {s.begin(), s.end()};
}

bool local(const fs::path& p) {
    std::error_code ec;
    if (fs::is_symlink(fs::symlink_status(p, ec)) || ec) return false;
#ifdef _WIN32
    if (GetFileAttributesW(p.c_str()) & FILE_ATTRIBUTE_REPARSE_POINT) return false;
#endif
    return true;
}

struct File {
    fs::path path;
    std::string stem;
};

using Files = std::map<std::string, File>;
void scan(const fs::path& root, const fs::path& relative, Files& files, unsigned depth) {
    if (depth > 32 || !local(root / relative)) return;
    std::error_code ec;
    for (fs::directory_iterator it(root / relative, ec), end; !ec && it != end; it.increment(ec)) {
        const auto& path = it->path();
        const auto name = utf8(path.filename());
        if (name.empty() || name.find_first_of("\\:") != name.npos ||
            name.back() == ' ' || name.back() == '.' || !local(path)) continue;
        const auto child = relative / path.filename();
        std::error_code error;
        const auto status = it->symlink_status(error);
        if (fs::is_directory(status)) {
            if (!relative.empty() || name == "datasheets") scan(root, child, files, depth + 1);
        } else if (fs::is_regular_file(status) && name.size() > 4 && name[name.size()-4] == '.' &&
                 normalize_mpn(utf8(path.extension())) == "PDF")
            files.emplace(utf8(child), File{path, normalize_mpn(utf8(path.stem()))});
    }
}

std::string decimal(double value) {
    char buf[64];
    const auto r = std::to_chars(buf, buf + sizeof(buf), value, std::chars_format::general);
    return {buf, r.ptr};
}

DatasheetSpec record(const Extraction& pdf, const std::string& filename, const std::string& mpn) {
    DatasheetSpec s;
    s.filename = filename;
    s.pdf_sha256 = pdf.pdf_sha256;
    s.page_count = static_cast<int>(pdf.pages.size());
    s.mpn = mpn;
    s.manufacturer = pdf.manufacturer.value_or("unknown");
    s.package = pdf.package.value_or("unknown");
    for (const auto& pin : pdf.pins)
        s.pin_table.push_back({pin.number + " " + pin.name + " " + pin.description,
                               static_cast<int>(pin.page), "Pin table"});
    auto ratings = [](const auto& limits, auto& facts, const std::string& section) {
        for (const auto& limit : limits) {
            auto text = limit.parameter;
            if (limit.min) text += " min " + decimal(*limit.min);
            if (limit.typical) text += " typ " + decimal(*limit.typical);
            if (limit.max) text += " max " + decimal(*limit.max);
            facts.push_back({text + " " + limit.unit, static_cast<int>(limit.page), section});
        }
    };
    ratings(pdf.absolute_maximum_ratings, s.abs_max_ratings, "Absolute Maximum Ratings");
    ratings(pdf.operating_conditions, s.recommended_operating, "Recommended Operating Conditions");
    if (const auto& t = pdf.theta_ja_c_per_w)
        s.thermal_theta_ja = Fact{decimal(t->value) + " C/W", static_cast<int>(t->page), "Thermal theta JA"};
    for (const auto& note : pdf.application_notes)
        s.notes.push_back({note.text, static_cast<int>(note.page), "Application notes"});
    return s;
}

// Rail punctuation carries electrical meaning. In particular, -VIN and
// VIN are distinct even though MPN matching ignores hyphens.
std::string rail_key(View name) {
    std::string key(name);
    for (auto& c : key) if (c >= 'a' && c <= 'z') c -= 'a' - 'A';
    return key;
}

void audit(const Component& part, const Extraction& pdf, Match& match) {
    const auto& file = match.candidates.front();
    std::set<std::string> pins;
    for (const auto& pin : pdf.pins) pins.insert(pin.number);
    if (!pins.empty() && part.observed_pin_count && *part.observed_pin_count != pins.size())
        match.findings.push_back({"pin_count_mismatch", file, pdf.pins.front().page, {},
                                  double(*part.observed_pin_count), double(pins.size()), pdf.pins.front().y_pt});
    const std::set<std::string> rails(part.connected_rails.begin(), part.connected_rails.end());
    for (const auto& rail : rails) {
        const auto it = part.rail_voltages_v.find(rail);
        if (it == part.rail_voltages_v.end() || !std::isfinite(it->second)) continue;
        const auto key = rail_key(rail);
        if (key.empty()) continue;
        auto compare = [&](const ElectricalLimit& limit, const char* code) {
            const auto label = View(limit.parameter);
            auto symbol = rail_key(label.substr(0, label.find_first_of(" (")));
            if (symbol.ends_with("_MAX") || symbol.ends_with("_MIN")) symbol.resize(symbol.size() - 4);
            if (symbol != key) return;
            if (limit.unit != "V" && limit.unit != "mV" && limit.unit != "kV") return;
            const double scale = limit.unit == "mV" ? 0.001 : limit.unit == "kV" ? 1000 : 1;
            const auto v = it->second;
            if (limit.min && v < *limit.min * scale)
                match.findings.push_back({code, file, limit.page, rail, v, *limit.min * scale, limit.y_pt});
            else if (limit.max && v > *limit.max * scale)
                match.findings.push_back({code, file, limit.page, rail, v, *limit.max * scale, limit.y_pt});
        };
        for (const auto& row : pdf.absolute_maximum_ratings) compare(row, "absolute_maximum_violation");
        for (const auto& row : pdf.operating_conditions) compare(row, "outside_operating_range");
    }
}

std::string quote(View s) {
    std::string out = "\"";
    constexpr char digits[] = "0123456789abcdef";
    for (unsigned char c : s) {
        if (c < 32) {
            out += "\\u00";
            out += digits[c >> 4];
            out += digits[c & 15];
        } else {
            if (c == '"' || c == '\\') out += '\\';
            out += static_cast<char>(c);
        }
    }
    return out + '"';
}

std::string array(const auto& rows, auto encode) {
    std::string out = "[";
    for (const auto& row : rows) {
        if (out.size() > 1) out += ',';
        out += encode(row);
    }
    return out + ']';
}
} // namespace

bool local_path(const fs::path& path) {
    const auto& name = path.native();
    const auto separator = [](auto c) { return c == '/' || c == '\\'; };
    if (name.empty() || name.find(fs::path::value_type{}) != name.npos ||
        (name.size() >= 2 && separator(name[0]) && separator(name[1]))) return false;
    for (const auto& part : path.relative_path()) {
        if (part == "." || part.empty()) continue;
        const auto s = utf8(part);
        if (s == ".." || s.find_first_of("\\:") != s.npos || s.back() == '.' || s.back() == ' ')
            return false;
    }
    std::error_code ec;
    const auto full = fs::absolute(path, ec);
    if (ec) return false;
    auto current = full.root_path();
    for (const auto& part : full.relative_path()) {
        current /= part;
        if (!local(current)) return false;
    }
    return true;
}

Index index(const fs::path& root, std::span<const Component> parts,
            const OcrPageCallback& ocr, Limits limits, bool require_boxes) {
    Files files;
    // Check the native spelling before generic path conversion can collapse
    // leading separators. Component strings never become filesystem paths.
    const auto& base = root.native();
    const auto separator = [](auto c) { return c == '/' || c == '\\'; };
    const bool network = base.size() >= 2 && separator(base[0]) && separator(base[1]);
    if (!base.empty() && !network && base.find(fs::path("://").native()) == base.npos &&
        std::find(root.begin(), root.end(), "..") == root.end() && local(root))
        scan(root, {}, files, 0);
    Index out;
    std::map<std::string, std::vector<std::size_t>> groups;
    for (const auto& part : parts) {
        auto& match = out.components.emplace_back(Match{part.refdes, part.mpn, part.value, {}, {}, {}});
        const auto key = normalize_mpn(part.mpn);
        std::vector<std::string> variants;
        for (const auto& [name, file] : files) {
            if (!key.empty() && file.stem == key) match.candidates.push_back(name);
            else if (family(key, file.stem)) variants.push_back(name);
        }
        if (match.candidates.empty()) match.candidates = std::move(variants);
        if (match.candidates.size() == 1)
            groups[match.candidates.front()].push_back(out.components.size() - 1);
        else match.findings.push_back({match.candidates.empty() ? "missing_datasheet" : "ambiguous_datasheet",
                                       {}, 0, {}, {}, {}});
    }
    for (const auto& [name, indices] : groups) {
        auto pdf = extract_file(files.at(name).path, limits, ocr);
        // The interactive audit can only publish rows the viewer can locate.
        // Preserve the page-only API for callers with baseline-only OCR.
        std::map<std::pair<std::size_t, double>, std::string> rows;
        if (require_boxes && pdf.status == Status::Ok) {
            auto located = datasheet_rag::from_extraction(files.at(name).path, pdf);
            for (auto& row : located.chunks)
                rows.emplace(std::pair{row.citation.page, row.baseline}, std::move(row.citation.excerpt));
            auto missing = [&](const Location& loc) { return !rows.contains({loc.page, loc.y_pt}); };
            std::erase_if(pdf.pins, missing);
            std::erase_if(pdf.absolute_maximum_ratings, missing);
            std::erase_if(pdf.operating_conditions, missing);
            std::erase_if(pdf.application_notes, missing);
            if (pdf.theta_ja_c_per_w && missing(*pdf.theta_ja_c_per_w)) pdf.theta_ja_c_per_w.reset();
        }
        std::set<std::string> emitted;
        for (auto i : indices) {
            auto& match = out.components[i];
            auto issue = [&](const char* code, std::size_t page = 0) {
                match.findings.push_back({code, name, page, {}, {}, {}});
            };
            if (pdf.status != Status::Ok) {
                issue("extraction_failed");
                continue;
            }
            for (std::size_t j = 0; j < pdf.pages.size(); ++j) {
                if (pdf.pages[j].needs_ocr) issue("needs_ocr", j + 1);
                else if (pdf.pages[j].extraction_source == "ocr_callback") match.ocr_callback_pages.push_back(j + 1);
            }
            const auto key = normalize_mpn(match.mpn);
            if (pdf.mpn && normalize_mpn(*pdf.mpn) != key && !family(key, normalize_mpn(*pdf.mpn))) {
                issue("mpn_mismatch");
                continue;
            }
            audit(parts[i], pdf, match);
            if (pdf.pins.empty() && pdf.absolute_maximum_ratings.empty() && pdf.operating_conditions.empty()
                && pdf.application_notes.empty() && !pdf.theta_ja_c_per_w) {
                issue("no_cited_facts");
                continue;
            }
            if (!emitted.insert(match.mpn).second) continue;
            auto& sheet = out.records.emplace_back(record(pdf, name, match.mpn));
            if (require_boxes) {
                auto cite = [&](Fact& fact, const Location& loc) {
                    fact.text = rows.at({loc.page, loc.y_pt});
                    fact.section += " y=" + decimal(loc.y_pt);
                };
                auto table = [&](auto& facts, const auto& locations) {
                    for (std::size_t n = 0; n < facts.size(); ++n) cite(facts[n], locations[n]);
                };
                table(sheet.pin_table, pdf.pins);
                table(sheet.abs_max_ratings, pdf.absolute_maximum_ratings);
                table(sheet.recommended_operating, pdf.operating_conditions);
                table(sheet.notes, pdf.application_notes);
                if (sheet.thermal_theta_ja) cite(*sheet.thermal_theta_ja, *pdf.theta_ja_c_per_w);
            }
        }
    }
    return out;
}

std::string to_json(const Index& index) {
    auto number = [](auto n) { return n && std::isfinite(*n) ? decimal(*n) : "null"; };
    auto finding = [&](const Finding& f) {
        return "{\"code\":" + quote(f.code) + ",\"filename\":" + quote(f.filename) +
               ",\"page\":" + std::to_string(f.page) + ",\"rail\":" + quote(f.rail) +
               ",\"observed\":" + number(f.observed) + ",\"bound\":" + number(f.bound) + "}";
    };
    auto match = [&](const Match& m) {
        return "{\"refdes\":" + quote(m.refdes) + ",\"mpn\":" + quote(m.mpn) + ",\"value\":" + quote(m.value) +
               ",\"candidates\":" + array(m.candidates, quote) + ",\"findings\":" + array(m.findings, finding) +
               ",\"ocr_callback_pages\":" + array(m.ocr_callback_pages, [](auto p) { return std::to_string(p); }) + "}";
    };
    auto fact = [](const Fact& f) {
        return "{\"text\":" + quote(f.text) + ",\"page\":" + std::to_string(f.page) +
               ",\"section\":" + quote(f.section) + "}";
    };
    auto sheet = [&](const DatasheetSpec& s) {
        return "{\"filename\":" + quote(s.filename) + ",\"pdf_sha256\":" + quote(s.pdf_sha256) +
               ",\"page_count\":" + std::to_string(s.page_count) + ",\"mpn\":" + quote(s.mpn) +
               ",\"manufacturer\":" + quote(s.manufacturer) + ",\"package\":" + quote(s.package) +
               ",\"pin_table\":" + array(s.pin_table, fact) + ",\"abs_max_ratings\":" + array(s.abs_max_ratings, fact) +
               ",\"recommended_operating\":" + array(s.recommended_operating, fact) +
               ",\"thermal_theta_ja\":" + (s.thermal_theta_ja ? fact(*s.thermal_theta_ja) : "null") +
               ",\"notes\":" + array(s.notes, fact) + "}";
    };
    return "{\"schema_version\":1,\"components\":" + array(index.components, match) +
           ",\"records\":" + array(index.records, sheet) + "}";
}

} // namespace kr::bom_datasheet
