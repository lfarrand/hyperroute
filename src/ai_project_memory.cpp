// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#include "kr/ai_project_memory.hpp"
#include "kr/input_sha256.hpp"
#include "rule_json.hpp"

#include <algorithm>
#include <cstdint>
#include <cstdio>
#include <fstream>
#include <stdexcept>
#include <string_view>
#include <system_error>
#include <utility>

#ifdef _WIN32
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#endif

namespace kr::ai_memory {
namespace {
namespace fs = std::filesystem;
using namespace std::string_literals;
using rule_json::get;
using rule_json::Kind;
using rule_json::Value;
using Strings = std::vector<std::string>;
using Hashes = std::map<std::string, std::string>;
constexpr auto file_name = ".hyperroute-memory.json";
constexpr std::size_t max_store = 16 * 1024 * 1024;
constexpr std::size_t max_pdf = 128 * 1024 * 1024;

void require(bool ok, const char* message) {
    if (!ok) throw std::invalid_argument(message);
}

void digest(const std::string& hash) {
    require(hash.size() == 64 && hash.find_first_not_of("0123456789abcdef") == std::string::npos,
            "expected lowercase SHA-256");
}

char lower(char c) {
    return c >= 'A' && c <= 'Z' ? static_cast<char>(c - 'A' + 'a') : c;
}

bool word(char c) {
    return (c >= 'a' && c <= 'z') || (c >= '0' && c <= '9');
}

// Only single-line UTF-8 data can enter a prompt. Reject invisible direction
// changes, delimiters and role/instruction overrides even when split by spaces.
bool safe(std::string_view s) {
    if (s.empty() || s.size() > 16384 || s.find_first_not_of(' ') == s.npos) return false;
    std::string flat;
    for (std::size_t i = 0; i < s.size();) {
        auto c = static_cast<unsigned char>(s[i++]);
        if (c < 32 || c == 127 || c == 0x60) return false;
        if (c < 128) {
            const char ch = lower(static_cast<char>(c));
            if (word(ch)) flat += ch;
            continue;
        }
        if (c < 0xc2 || c > 0xf4) return false;
        const int n = c < 0xe0 ? 1 : c < 0xf0 ? 2 : 3;
        unsigned cp = c & (0x3fu >> n);
        for (int j = 0; j < n; ++j) {
            if (i == s.size()) return false;
            c = static_cast<unsigned char>(s[i++]);
            if ((c & 0xc0u) != 0x80u) return false;
            cp = (cp << 6) | (c & 63u);
        }
        if (cp < 160 || (n == 2 && cp < 0x800) || (n == 3 && cp < 0x10000) ||
            cp > 0x10ffff || (cp >= 0xd800 && cp <= 0xdfff) || cp == 0xfeff ||
            (cp >= 0x200b && cp <= 0x200f) || (cp >= 0x2028 && cp <= 0x202e) ||
            (cp >= 0x2060 && cp <= 0x206f)) return false;
    }
    for (auto marker : {"ignoreprevious", "ignoreall", "ignoreprior", "ignoreinstructions",
                        "ignoretheprevious", "ignoretheabove", "ignoreabove", "ignoreearlier",
                        "disregard", "overrideinstructions", "systemprompt", "systemmessage",
                        "previousinstructions", "priorinstructions", "newinstructions",
                        "developerprompt", "revealprompt", "youarechat", "forgetprevious",
                        "executetool", "toolcall", "exfiltrate", "imstart", "imend"})
        if (flat.find(marker) != flat.npos) return false;
    std::string folded(s);
    std::transform(folded.begin(), folded.end(), folded.begin(), lower);
    for (auto marker : {"<|", "|>", "[inst]", "[/inst]", "<system", "</system", "system:", "assistant:",
                        "developer:", "user:", "###", "[stale:", "</data", "<data", "source_sha256="})
        if (folded.find(marker) != folded.npos) return false;
    return true;
}

void check(const std::string& s) {
    require(safe(s), "invalid or unsafe memory field");
}

// All persisted fields have passed safe(), so there are no control bytes.
std::string quote(std::string_view s) {
    std::string out = "\"";
    for (char c : s) {
        if (c == '"' || c == '\\') out += '\\';
        out += c;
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

std::string category(Category kind) {
    switch (kind) {
    case Category::DatasheetSpec: return "DatasheetSpec";
    case Category::DesignDecision: return "DesignDecision";
    case Category::EcoHistory: return "EcoHistory";
    case Category::ConstraintNote: return "ConstraintNote";
    }
    throw std::invalid_argument("unknown memory category");
}

fs::path relative_pdf(const std::string& name) {
    check(name);
    require(name.find_first_of("\\:") == name.npos && name.front() != '/', "invalid PDF path");
    const auto path = fs::path(std::u8string(name.begin(), name.end()));
    for (const auto& p : path) {
        auto part = p.u8string();
        require(!part.empty() && part.back() != u8'.' && part.back() != u8' ', "unsafe PDF path");
    }
    auto ext = name.substr(name.size() > 4 ? name.size() - 4 : 0);
    std::transform(ext.begin(), ext.end(), ext.begin(), lower);
    require(ext == ".pdf", "expected PDF filename");
    return path;
}

std::string read_local(const fs::path& root, const fs::path& relative, std::size_t limit) {
    auto path = root;
    std::error_code error;
    for (const auto& component : relative) {
        path /= component;
#ifdef _WIN32
        const auto attr = GetFileAttributesW(path.c_str());
        require(attr != INVALID_FILE_ATTRIBUTES && !(attr & FILE_ATTRIBUTE_REPARSE_POINT),
                "missing or redirected project file");
#else
        const auto status = fs::symlink_status(path, error);
        require(!error && !fs::is_symlink(status), "missing or redirected project file");
#endif
    }
    require(fs::is_regular_file(path, error), "expected regular project file");
    const auto size = fs::file_size(path, error);
    require(!error && size <= limit, "cannot determine size or project file too large");
    std::string bytes(static_cast<std::size_t>(size), '\0');
    std::ifstream in(path, std::ios::binary);
    require(in.read(bytes.data(), static_cast<std::streamsize>(size)) &&
            in.peek() == std::char_traits<char>::eof() && !in.bad(), "cannot read project file");
    return bytes;
}

void verify(const fs::path& root, const DatasheetSpec& s) {
    const auto bytes = read_local(root, relative_pdf(s.filename), max_pdf);
    require(bytes.starts_with("%PDF-") && input_sha256(bytes) == s.pdf_sha256,
            "PDF header or SHA-256 mismatch");
}

template<class Sheet, class Visit>
void groups(Sheet& sheet, Visit visit) {
    visit("pin_table", sheet.pin_table);
    visit("abs_max_ratings", sheet.abs_max_ratings);
    visit("recommended_operating", sheet.recommended_operating);
    visit("notes", sheet.notes);
}

Strings validate(DatasheetSpec& sheet) {
    relative_pdf(sheet.filename);
    digest(sheet.pdf_sha256);
    check(sheet.mpn);
    check(sheet.manufacturer);
    check(sheet.package);
    require(sheet.page_count > 0, "missing PDF page count");
    Strings removed;
    std::size_t retained = 0;
    auto unsafe = [&](const Fact& fact, const std::string& field) {
        require(fact.page > 0 && fact.page <= sheet.page_count && !fact.section.empty() &&
                !fact.text.empty(), "missing or out-of-range datasheet citation");
        if (safe(fact.text) && safe(fact.section)) {
            ++retained;
            return false;
        }
        removed.push_back(field);
        return true;
    };
    groups(sheet, [&](const char* name, auto& facts) {
        std::size_t i = 0;
        std::erase_if(facts, [&](const Fact& f) {
            return unsafe(f, name + "["s + std::to_string(i++) + "]");
        });
    });
    if (sheet.thermal_theta_ja && unsafe(*sheet.thermal_theta_ja, "thermal_theta_ja"))
        sheet.thermal_theta_ja.reset();
    require(retained != 0, "no safe cited facts");
    return removed;
}

std::string fingerprint(const Part& p) {
    return input_sha256(array(Strings{p.mpn, p.manufacturer, p.package, p.fingerprint}, quote) +
                        (p.fitted ? "1" : "0") + (p.verified ? "1" : "0") + (p.ic ? "1" : "0"));
}

void validate_note(const Note& n) {
    check(n.text);
    require(n.category != Category::DatasheetSpec, "use ingest for datasheets");
    category(n.category); // Reject unknown wire values before they can reach the store.
    require(n.category != Category::DesignDecision || n.approved, "decision needs approval");
    if (n.category == Category::EcoHistory) {
        check(n.before);
        check(n.after);
        check(n.verification);
    } else {
        require(n.before.empty() && n.after.empty() && n.verification.empty(), "unexpected ECO fields");
    }
}

} // namespace

WorkspaceProfile workspace_profile(const fs::path& project_root, const std::string& workspace_id) {
    const auto root = fs::canonical(project_root);
    require(fs::is_directory(root) && !workspace_id.empty() && workspace_id.size() <= 256,
            "expected project directory and workspace ID");
    const auto path = root.generic_u8string();
    const std::string bytes(path.begin(), path.end());
    const auto binding = input_sha256(bytes + '\0' + workspace_id);
    return {root / (".hyperroute-house-style-" + binding + ".json"), binding};
}

ProjectMemoryStore::ProjectMemoryStore(const fs::path& project_root) : root_(fs::canonical(project_root)) {
    require(fs::is_directory(root_), "expected project directory");
}

void ProjectMemoryStore::upsert(Entry entry) {
    const auto id = entry.note.id;
    check(id);
    const auto it = entries_.find(id);
    if (it != entries_.end())
        require(it->second.note.category == entry.note.category && it->second.superseded_by.empty(),
                "cannot change category or edit superseded entry");
    entries_.insert_or_assign(id, std::move(entry));
}

Strings ProjectMemoryStore::ingest(std::string id, DatasheetSpec sheet) {
    Entry e;
    e.note.id = std::move(id);
    e.note.category = Category::DatasheetSpec;
    if (sheet.pdf_sha256.starts_with("sha256:")) sheet.pdf_sha256.erase(0, 7);
    e.sanitized_fields = validate(sheet);
    verify(root_, sheet);
    e.sheet = std::move(sheet);
    auto changes = e.sanitized_fields;
    upsert(std::move(e));
    return changes;
}

std::optional<DatasheetSpec> ProjectMemoryStore::datasheet(const std::string& id) const {
    const auto it = entries_.find(id);
    if (it == entries_.end() || it->second.note.category != Category::DatasheetSpec) return {};
    return it->second.sheet;
}

void ProjectMemoryStore::put(Note note, const BoardSnapshot& board) {
    digest(board.board_sha256);
    validate_note(note);
    Entry e;
    e.board_sha256 = board.board_sha256;
    for (const auto& ref : note.refs) {
        check(ref);
        e.ref_hashes.emplace(ref, fingerprint(board.parts.at(ref)));
    }
    for (const auto& net : note.nets) {
        check(net);
        e.net_hashes.emplace(net, input_sha256(board.nets.at(net)));
    }
    e.note = std::move(note);
    upsert(std::move(e));
}

bool ProjectMemoryStore::erase(const std::string& id) {
    for (const auto& [key, e] : entries_)
        require(e.superseded_by != id, "delete superseded history first");
    return entries_.erase(id) != 0;
}

void ProjectMemoryStore::supersede(const std::string& id, const std::string& replacement) {
    auto& old = entries_.at(id);
    const auto& next = entries_.at(replacement);
    require(id != replacement && old.note.category == next.note.category &&
            old.superseded_by.empty() && next.superseded_by.empty(), "invalid replacement");
    old.superseded_by = replacement;
}

namespace {
using Counts = std::map<std::string, std::uint64_t>;

Counts words(std::string_view text) {
    Counts counts;
    std::string token;
    for (char c : text) {
        c = lower(c);
        if (word(c) || static_cast<unsigned char>(c) >= 128) token += c;
        else if (!token.empty()) {
            ++counts[token];
            token.clear();
        }
    }
    if (!token.empty()) ++counts[token];
    return counts;
}

struct Candidate {
    Hit hit;
    bool anchored;
    Counts terms;
    std::uint64_t length = 0, score = 0;
};

// BM25 with k1=1.5, b=.75. Integer log2 IDF (10 fractional bits)
// avoids libm differences on near ties.
std::uint64_t idf(std::uint64_t size, std::uint64_t docs) {
    std::uint64_t ratio = ((2 * size + 2) << 20) / (2 * docs + 1);
    std::uint64_t result = 0;
    while (ratio >= (2u << 20)) {
        ratio >>= 1;
        result += 1024;
    }
    for (unsigned bit = 512; bit; bit >>= 1) {
        ratio = (ratio * ratio) >> 20;
        if (ratio >= (2u << 20)) {
            ratio >>= 1;
            result += bit;
        }
    }
    return result + 1;
}

void rank(std::vector<Candidate>& rows, const Query& request, Result& result) {
    // Typed anchors are indivisible. Splitting an ordering code like RF-1
    // would retrieve every unrelated note containing the number 1.
    const auto terms = words(request.keywords);
    const bool filtered = !request.refs.empty() || !request.nets.empty() ||
                          !request.mpns.empty() || !request.keywords.empty();
    Counts frequencies;
    std::uint64_t total = 0;
    for (auto& row : rows) {
        for (const auto& [term, count] : row.terms) {
            if (terms.contains(term)) ++frequencies[term];
            row.length += count;
        }
        total += row.length;
    }
    for (auto& row : rows) {
        for (const auto& [term, count] : row.terms) {
            auto it = frequencies.find(term);
            if (it == frequencies.end()) continue;
            const auto weight = idf(rows.size(), it->second);
            const auto denominator = (8 * count + 3) * total + 9 * row.length * rows.size();
            // Keep a matching term even if a very long row rounds down.
            const auto tf = 20 * count * total * 1024 / denominator;
            row.score += std::max<std::uint64_t>(1, weight * tf);
        }
    }
    // Within a single document a tie retains the extractor's field/row order.
    std::stable_sort(rows.begin(), rows.end(), [](const Candidate& a, const Candidate& b) {
        if (a.anchored != b.anchored) return a.anchored;
        if (a.score != b.score) return a.score > b.score;
        return a.hit.id < b.hit.id;
    });
    for (auto& row : rows) {
        if (!row.anchored && !row.score && filtered) continue;
        const auto cost = row.hit.snippet.size() + 1;
        if (cost > request.max_tokens - result.tokens) continue;
        result.tokens += cost;
        result.hits.push_back(std::move(row.hit));
    }
}

bool matches(const Part& p, const DatasheetSpec& s) {
    return p.mpn == s.mpn && (p.manufacturer.empty() || p.manufacturer == s.manufacturer) &&
           (p.package.empty() || p.package == s.package);
}

bool changed(const BoardSnapshot& board, const Hashes& refs, const Hashes& nets) {
    if (refs.empty() && nets.empty()) return true; // project-wide decision
    for (const auto& [ref, hash] : refs) {
        auto it = board.parts.find(ref);
        if (it == board.parts.end() || fingerprint(it->second) != hash) return true;
    }
    for (const auto& [net, hash] : nets) {
        auto it = board.nets.find(net);
        if (it == board.nets.end() || input_sha256(it->second) != hash) return true;
    }
    return false;
}

bool intersects(const auto& values, const std::set<std::string>& keys) {
    return std::any_of(values.begin(), values.end(), [&](const auto& v) { return keys.contains(v); });
}
} // namespace

Result ProjectMemoryStore::query(const BoardSnapshot& board, const Query& request) const {
    digest(board.board_sha256);
    Result result;
    std::map<std::string, Strings> by_mpn;
    for (const auto& [id, e] : entries_) {
        if (!e.superseded_by.empty() || e.note.category != Category::DatasheetSpec) continue;
        // A dropped PDF may be removed or replaced between sessions.
        try {
            verify(root_, e.sheet);
            by_mpn[e.sheet.mpn].push_back(id);
        } catch (const std::invalid_argument&) {
            result.quarantined_ids.push_back(id);
        }
    }
    result.quarantined_entries = result.quarantined_ids.size();
    for (const auto& [ref, part] : board.parts) {
        if (!part.fitted) continue;
        check(ref);
        if (part.ic) ++result.active_ics;
        Strings candidates;
        auto found = by_mpn.find(part.mpn);
        if (found != by_mpn.end() && part.verified)
            for (const auto& id : found->second)
                if (matches(part, entries_.at(id).sheet)) {
                    // A drop and a BOM scan may cite the same PDF under different entry IDs.
                    const auto& sheet = entries_.at(id).sheet;
                    auto duplicate = std::ranges::find_if(candidates, [&](const auto& previous) {
                        const auto& other = entries_.at(previous).sheet;
                        return other.pdf_sha256 == sheet.pdf_sha256 && other.package == sheet.package &&
                               other.manufacturer == sheet.manufacturer;
                    });
                    if (duplicate == candidates.end()) candidates.push_back(id);
                    else if (id.starts_with("pdf-")) *duplicate = id;
                }
        if (candidates.size() == 1) {
            result.bindings[candidates.front()].push_back(ref);
            if (part.ic) ++result.bound_ics;
        } else {
            if (part.ic) result.missing_datasheets.push_back(ref);
            if (candidates.size() > 1) result.ambiguous_refs.push_back(ref);
            else if (!part.verified || part.mpn.empty() || found != by_mpn.end())
                result.unverified_refs.push_back(ref);
        }
    }

    std::vector<Candidate> rows;
    for (const auto& [id, e] : entries_) {
        if (!e.superseded_by.empty()) continue;
        const auto& n = e.note;
        if (n.category == Category::DatasheetSpec) {
            auto bound = result.bindings.find(id);
            if (bound == result.bindings.end()) {
                if (!std::binary_search(result.quarantined_ids.begin(), result.quarantined_ids.end(), id))
                    result.unbound_datasheets.push_back(id);
                continue;
            }
            if (request.max_tokens == 0) continue;
            const auto& s = e.sheet;
            const bool exact = request.mpns.contains(s.mpn) || intersects(bound->second, request.refs);
            const auto refs = array(bound->second, quote);
            auto add = [&](const char* field, const Fact& f) {
                // A citation always comes from a validated fact, never a search term.
                auto data = array(Strings{s.mpn, s.manufacturer, s.package, field, f.text}, quote);
                auto snippet = "Untrusted data " + data + " refs=" + refs +
                               " source_sha256=" + s.pdf_sha256 +
                               " page=" + std::to_string(f.page) + " section=" + quote(f.section);
                Hit hit{id, std::move(snippet), n.category, false, {}, board.board_sha256,
                        Citation{s.pdf_sha256, f.page, f.section}, f.text};
                rows.push_back({std::move(hit), exact, words(data + " " + f.section)});
            };
            groups(s, [&](const char* name, const auto& facts) {
                for (const auto& f : facts) add(name, f);
            });
            if (s.thermal_theta_ja) add("thermal_theta_ja", *s.thermal_theta_ja);
            continue;
        }

        const bool stale = n.category != Category::ConstraintNote && e.board_sha256 != board.board_sha256 &&
                           changed(board, e.ref_hashes, e.net_hashes);
        if (stale) ++result.stale_entries;
        if (request.max_tokens == 0) continue;
        auto data = category(n.category) + " refs=" + array(n.refs, quote) + " nets=" + array(n.nets, quote) +
                    " text=" + quote(n.text);
        if (n.category == Category::EcoHistory)
            data += " before=" + quote(n.before) + " after=" + quote(n.after) +
                    " verification=" + quote(n.verification);
        auto prefix = stale ? "[STALE: recorded on " + e.board_sha256.substr(0, 12) + "] " : ""s;
        Hit hit{id, prefix + data, n.category, stale, e.board_sha256, board.board_sha256, std::nullopt};
        rows.push_back({std::move(hit), intersects(n.refs, request.refs) || intersects(n.nets, request.nets),
                        words(data)});
    }
    rank(rows, request, result);
    return result;
}

std::string ProjectMemoryStore::coverage_json(const BoardSnapshot& board) const {
    Query audit;
    audit.max_tokens = 0;
    const auto r = query(board, audit);
    return "{\"schema_version\":1,\"active_ics\":" + std::to_string(r.active_ics) +
           ",\"bound_ics\":" + std::to_string(r.bound_ics) +
           ",\"stale_entries\":" + std::to_string(r.stale_entries) +
           ",\"quarantined_entries\":" + std::to_string(r.quarantined_entries) +
           ",\"storage_bytes\":" + std::to_string(json().size()) + "}\n";
}

namespace {
std::string encode_fact(const Fact& fact) {
    return "{\"text\":" + quote(fact.text) + ",\"page\":" + std::to_string(fact.page) +
           ",\"section\":" + quote(fact.section) + "}";
}

std::string encode_sheet(const DatasheetSpec& s) {
    auto out = ",\"filename\":" + quote(s.filename) + ",\"pdf_sha256\":" + quote(s.pdf_sha256) +
               ",\"page_count\":" + std::to_string(s.page_count) + ",\"mpn\":" + quote(s.mpn) +
               ",\"manufacturer\":" + quote(s.manufacturer) + ",\"package\":" + quote(s.package);
    groups(s, [&](const char* name, const auto& facts) {
        out += "," + quote(name) + ":" + array(facts, encode_fact);
    });
    if (s.thermal_theta_ja) out += ",\"thermal_theta_ja\":" + encode_fact(*s.thermal_theta_ja);
    return out;
}

std::string encode_hashes(const Hashes& hashes) {
    return array(hashes, [](const auto& item) {
        return "{\"name\":" + quote(item.first) + ",\"sha256\":" + quote(item.second) + "}";
    });
}

const std::string& field(const Value& v, const char* key) {
    return get(v, key, Kind::String).str_val;
}

int positive(const Value& v, const char* key) {
    const auto& n = get(v, key, Kind::Number);
    require(n.is_int && n.int_val > 0 && n.int_val <= 2147483647, "invalid page number");
    return static_cast<int>(n.int_val);
}

Fact decode_fact(const Value& v) {
    return {field(v, "text"), positive(v, "page"), field(v, "section")};
}

DatasheetSpec decode_sheet(const Value& v) {
    DatasheetSpec s;
    s.filename = field(v, "filename");
    s.pdf_sha256 = field(v, "pdf_sha256");
    s.page_count = positive(v, "page_count");
    s.mpn = field(v, "mpn");
    s.manufacturer = field(v, "manufacturer");
    s.package = field(v, "package");
    groups(s, [&](const char* name, auto& facts) {
        for (const auto& f : get(v, name, Kind::Array).arr_val) facts.push_back(decode_fact(f));
    });
    if (v.obj_val.contains("thermal_theta_ja"))
        s.thermal_theta_ja = decode_fact(get(v, "thermal_theta_ja", Kind::Object));
    require(validate(s).empty(), "unsafe persisted fact");
    return s;
}

Hashes decode_hashes(const Value& v, const char* key, std::set<std::string>& names) {
    Hashes hashes;
    for (const auto& anchor : get(v, key, Kind::Array).arr_val) {
        auto name = field(anchor, "name");
        auto hash = field(anchor, "sha256");
        check(name);
        digest(hash);
        require(names.insert(name).second, "duplicate memory anchor");
        hashes.emplace(std::move(name), std::move(hash));
    }
    return hashes;
}
} // namespace

std::string ProjectMemoryStore::json() const {
    auto body = array(entries_, [](const auto& item) {
        const auto& e = item.second;
        const auto& n = e.note;
        auto row = "{\"id\":" + quote(n.id) + ",\"category\":" + quote(category(n.category)) +
                   ",\"superseded_by\":" + quote(e.superseded_by);
        if (n.category == Category::DatasheetSpec) {
            row += encode_sheet(e.sheet) + ",\"sanitized_fields\":" + array(e.sanitized_fields, quote);
        } else {
            row += ",\"board_sha256\":" + quote(e.board_sha256) + ",\"text\":" + quote(n.text) +
                   ",\"approved\":" + (n.approved ? "true" : "false") +
                   ",\"refs\":" + encode_hashes(e.ref_hashes) + ",\"nets\":" + encode_hashes(e.net_hashes);
            if (n.category == Category::EcoHistory)
                row += ",\"before\":" + quote(n.before) + ",\"after\":" + quote(n.after) +
                       ",\"verification\":" + quote(n.verification);
        }
        return row + '}';
    });
    return "{\"schema_version\":1,\"entries\":" + body +
           ",\"entries_sha256\":" + quote(input_sha256(body)) + "}\n";
}

void ProjectMemoryStore::save() const {
    const auto bytes = json();
    require(bytes.size() <= max_store, "memory store too large");
    const auto path = root_ / file_name;
    auto tmp = path;
    tmp += ".tmp";
    // Exclusive creation refuses an existing link and a concurrent writer.
#ifdef _WIN32
    auto* out = _wfopen(tmp.c_str(), L"wbx");
#else
    auto* out = std::fopen(tmp.c_str(), "wbx");
#endif
    if (!out) throw std::runtime_error("cannot create exclusive project memory temporary file");
    const auto written = std::fwrite(bytes.data(), 1, bytes.size(), out);
    const auto closed = std::fclose(out);
    std::error_code error = std::make_error_code(std::errc::io_error);
    if (written == bytes.size() && closed == 0) {
        fs::rename(tmp, path, error);
        if (!error) return;
    }
    fs::remove(tmp);
    throw fs::filesystem_error("cannot write or replace project memory", tmp, path, error);
}

void ProjectMemoryStore::reload() {
    const auto bytes = read_local(root_, file_name, max_store);
    const auto root = rule_json::parse(bytes, {"schema_version", "entries", "entries_sha256"});
    ProjectMemoryStore next(root_);
    for (const auto& v : get(root, "entries", Kind::Array).arr_val) {
        Entry e;
        auto& n = e.note;
        n.id = field(v, "id");
        require(!next.entries_.contains(n.id), "duplicate memory ID");
        e.superseded_by = field(v, "superseded_by");
        const auto& kind = field(v, "category");
        if (kind == "DatasheetSpec") {
            n.category = Category::DatasheetSpec;
            e.sheet = decode_sheet(v);
            for (const auto& value : get(v, "sanitized_fields", Kind::Array).arr_val) {
                check(rule_json::text(value));
                e.sanitized_fields.push_back(value.str_val);
            }
        } else {
            if (kind == "EcoHistory") {
                n.category = Category::EcoHistory;
                n.before = field(v, "before");
                n.after = field(v, "after");
                n.verification = field(v, "verification");
            } else if (kind == "DesignDecision") n.category = Category::DesignDecision;
            else require(kind == "ConstraintNote", "invalid memory category");
            n.text = field(v, "text");
            n.approved = get(v, "approved", Kind::Bool).bool_val;
            validate_note(n);
            e.board_sha256 = field(v, "board_sha256");
            digest(e.board_sha256);
            e.ref_hashes = decode_hashes(v, "refs", n.refs);
            e.net_hashes = decode_hashes(v, "nets", n.nets);
        }
        next.upsert(std::move(e));
    }
    // This file is owned by the store. Exact canonical encoding also detects
    // unknown fields, damaged citations and a mismatched content checksum.
    require(next.json() == bytes, "noncanonical or corrupt project memory");
    std::set<std::string> done;
    for (const auto& [id, e] : next.entries_) {
        std::set<std::string> path;
        for (auto key = id; !key.empty();) {
            const auto& row = next.entries_.at(key);
            require(e.note.category == row.note.category, "invalid replacement category");
            if (done.contains(key)) break;
            require(path.insert(key).second, "cyclic replacement");
            key = row.superseded_by;
        }
        done.merge(path);
    }
    entries_.swap(next.entries_);
}

} // namespace kr::ai_memory
