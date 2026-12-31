// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#include "kr/ai_house_style_learner.hpp"

#include "kr/ai_project_memory.hpp"
#include "strict_json.hpp"

#include <algorithm>
#include <array>
#include <charconv>
#include <fstream>
#include <limits>
#include <stdexcept>

namespace kr::ai_house_style {
namespace {
namespace fs = std::filesystem;
using Json = detail::JsonValue;
using Kind = Json::Kind;

constexpr std::array record_names{"preference", "observed", "notes", "feedback", "approved_part", "erratum", "auto_fix"};
constexpr int max_count = 64;
constexpr std::size_t max_bytes = 32768;
constexpr std::array strategies{"clean-reroute", "footprint-move", "stitching-via", "clearance-waiver"};
constexpr std::array disciplines{"routing", "placement", "fabrication", "electrical"};
constexpr std::array reasons{"none", "clearance", "signal-integrity", "assembly", "readability"};

struct Code {
    const char* name;
    std::string Preferences::*member;
};
struct Dimension {
    const char* name;
    int Preferences::*member;
};
constexpr Code codes[] = {
    {"fab_profile", &Preferences::fab_profile}, {"layer_stack", &Preferences::layer_stack},
    {"passive_floor", &Preferences::passive_floor}, {"thermal_relief", &Preferences::thermal_relief},
    {"regulator_family", &Preferences::regulator_family}, {"mcu_family", &Preferences::mcu_family},
};
constexpr Dimension dimensions[] = {
    {"via_drill_um", &Preferences::via_drill_um}, {"annular_ring_um", &Preferences::annular_ring_um},
    {"refdes_height_um", &Preferences::refdes_height_um}, {"clearance_um", &Preferences::clearance_um},
};

// The shared parser decodes escapes but passes raw string bytes through.
// Reject overlong encodings, surrogates and out-of-range code points.
bool valid_notes(std::string_view notes) {
    if (notes.size() > 2048) return false;
    for (std::size_t i = 0; i < notes.size();) {
        const auto lead = static_cast<unsigned char>(notes[i++]);
        if (lead < 0x80) continue;
        if (lead < 0xc2 || lead > 0xf4) return false;
        const unsigned extra = lead < 0xe0 ? 1 : lead < 0xf0 ? 2 : 3;
        if (notes.size() - i < extra) return false;
        const auto next = static_cast<unsigned char>(notes[i]);
        if ((lead == 0xe0 && next < 0xa0) || (lead == 0xed && next >= 0xa0) ||
            (lead == 0xf0 && next < 0x90) || (lead == 0xf4 && next >= 0x90)) return false;
        for (unsigned j = 0; j < extra; ++j) {
            if ((static_cast<unsigned char>(notes[i++]) & 0xc0) != 0x80) return false;
        }
    }
    return true;
}

bool valid(const Preferences& p) {
    constexpr auto alphabet = "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789_-+";
    for (auto field : codes) {
        const auto& code = p.*field.member;
        if (code.size() > 40 || code.find_first_not_of(alphabet) != code.npos) return false;
    }
    for (auto field : dimensions) {
        if (p.*field.member < 0) return false;
    }
    const auto& floor = p.passive_floor;
    return floor.empty() || (floor.size() == 4 && floor.find_first_not_of("0123456789") == floor.npos);
}

// Overlay only specified values. A hard value always wins, even when the
// softer value looks more conservative (e.g. a larger drill may not fit).
bool overlay(Preferences& base, const Preferences& priority) {
    bool conflict = false;
    auto apply = [&](auto member, auto empty) {
        auto& value = base.*member;
        const auto& next = priority.*member;
        if (next != empty) {
            if (value != empty && value != next) conflict = true;
            value = next;
        }
    };
    for (auto field : codes) apply(field.member, "");
    for (auto field : dimensions) apply(field.member, 0);
    return conflict;
}

std::string quote(std::string_view text) {
    constexpr auto hex = "0123456789abcdef";
    std::string out = "\"";
    for (unsigned char c : text) {
        if (c < 32) {
            out += "\\u00";
            out += hex[c >> 4];
            out += hex[c & 15];
        } else {
            if (c == '"' || c == '\\') out += '\\';
            out += static_cast<char>(c);
        }
    }
    return out + '"';
}

// Sparse, fixed field order shared by the audit, export and context snippet.
std::string style_json(const Preferences& p) {
    std::string out = "{";
    auto append = [&](const char* name, const std::string& value) {
        if (out.size() > 1) out += ',';
        out += quote(name) + ":" + value;
    };
    for (auto field : codes) {
        if (!(p.*field.member).empty()) append(field.name, quote(p.*field.member));
    }
    for (auto field : dimensions) {
        if (p.*field.member) append(field.name, std::to_string(p.*field.member));
    }
    return out + '}';
}

void require(bool ok) {
    if (!ok) throw std::invalid_argument("Invalid house-style profile");
}

const Json& field(const Json& object, const char* name, Kind type) {
    const auto it = object.obj_val.find(name);
    require(it != object.obj_val.end() && it->second.kind == type);
    return it->second;
}

int integer(const Json& object, const char* name, int limit) {
    const auto& value = field(object, name, Kind::Number);
    require(value.is_int && value.int_val >= 0 && value.int_val <= limit);
    return static_cast<int>(value.int_val);
}

template<class Enum, class Names>
Enum read_enum(const Json& row, const char* name, const Names& names) {
    const auto& value = field(row, name, Kind::String).str_val;
    const auto it = std::find(names.begin(), names.end(), value);
    require(it != names.end());
    return static_cast<Enum>(it - names.begin());
}

Preferences read_style(const Json& root, const char* name) {
    const auto& style = field(root, name, Kind::Object);
    Preferences p;
    std::size_t seen = 0;
    for (auto code : codes) {
        if (style.obj_val.contains(code.name)) {
            p.*code.member = field(style, code.name, Kind::String).str_val;
            ++seen;
        }
    }
    for (auto dim : dimensions) {
        if (style.obj_val.contains(dim.name)) {
            p.*dim.member = integer(style, dim.name, std::numeric_limits<int>::max());
            ++seen;
        }
    }
    require(seen == style.obj_val.size() && valid(p));
    return p;
}

Json parse(std::string_view text, std::size_t fields) {
    Json root;
    std::string error;
    require(text.size() <= max_bytes && detail::StrictJsonParser(text).parse(root, error));
    require(root.obj_val.size() == fields && integer(root, "schema_version", 1) == 1);
    return root;
}

bool valid_key(FixStrategyKind strategy, Discipline discipline) {
    return static_cast<std::size_t>(strategy) < strategies.size() &&
           static_cast<std::size_t>(discipline) < disciplines.size();
}

bool can_promote(const FixCandidate& fix) {
    return fix.verification == Verification::Verified && valid_key(fix.strategy, fix.discipline);
}

int feedback_score(const Counts& c) {
    // Modified is neutral. Two prior observations temper small samples.
    return 1000 * (c.accepted - c.rejected) / (c.total() + 2);
}

void sort_fixes(std::vector<RankedFix>& ranked) {
    std::stable_sort(ranked.begin(), ranked.end(), [](const RankedFix& a, const RankedFix& b) {
        if (a.eligible != b.eligible) return a.eligible;
        return a.score > b.score;
    });
}

}  // namespace

Learner::Learner(const fs::path& workspace)
    : file_(fs::absolute(workspace) / ".hyperroute-house-style.json") {}

Learner::Learner(const fs::path& workspace, const std::string& workspace_id) {
    auto profile = ai_memory::workspace_profile(workspace, workspace_id);
    file_ = std::move(profile.file);
    binding_ = std::move(profile.binding);
}

bool Learner::set_preferences(const Preferences& preferences, std::string_view local_notes) {
    if (!learning_opt_in_ || !valid(preferences) || !valid_notes(local_notes)) return false;
    explicit_ = preferences;
    notes_ = local_notes;
    return true;
}

bool Learner::observe_preferences(const Preferences& choices) {
    if (!learning_opt_in_ || !valid(choices)) return false;
    overlay(observed_, choices);
    return true;
}

bool Learner::record_feedback(Feedback event) {
    if (!learning_opt_in_ || !valid_key(event.strategy, event.discipline) ||
        static_cast<std::size_t>(event.reason) >= reasons.size() ||
        event.decision < Decision::Accepted || event.decision > Decision::Modified) return false;
    auto& c = feedback_[{event.strategy, event.discipline}];
    // Decay by event count, independently per strategy and discipline.
    if (c.total() == max_count) {
        c.accepted /= 2;
        c.rejected /= 2;
        c.modified /= 2;
        c.decayed = true;
    }
    switch (event.decision) {
    case Decision::Accepted: ++c.accepted; break;
    case Decision::Rejected: ++c.rejected; break;
    case Decision::Modified: ++c.modified; break;
    }
    c.last_reason = event.reason;
    return true;
}

Counts Learner::counts(FixStrategyKind strategy, Discipline discipline) const {
    const auto it = feedback_.find({strategy, discipline});
    return learning_opt_in_ && it != feedback_.end() ? it->second : Counts{};
}

Resolution Learner::resolve(const ProjectRules& rules) const {
    require(valid(rules.required));
    Resolution result;
    if (learning_opt_in_) {
        result.values = observed_;
        overlay(result.values, explicit_);
    }
    result.rule_override_blocked = overlay(result.values, rules.required);
    return result;
}

std::string Learner::context_snippet(const ProjectRules& rules) const {
    if (!learning_opt_in_) return {};
    const auto style = style_json(resolve(rules).values);
    if (style == "{}") return {};
    return "House style (advisory only, project and safety rules take precedence) " + style;
}

std::vector<RankedFix> Learner::rank_fix_candidates(const std::vector<FixCandidate>& candidates) const {
    std::vector<RankedFix> ranked;
    for (std::size_t i = 0; i < candidates.size(); ++i) {
        const auto& fix = candidates[i];
        const bool eligible = can_promote(fix);
        const auto c = eligible ? counts(fix.strategy, fix.discipline) : Counts{};
        const int score = feedback_score(c);
        ranked.push_back({i, eligible, score, {}});
    }
    sort_fixes(ranked);

    auto evidence = [](const FixCandidate& fix, const Counts& c, bool omit_subject) {
        const bool negative = c.rejected > c.accepted;
        const auto ratio = std::to_string(negative ? c.rejected : c.accepted) + "/" + std::to_string(c.total());
        const auto strategy = strategies[static_cast<std::size_t>(fix.strategy)];
        if (c.decayed) {
            return std::string(negative ? "weighted rejections " : "weighted acceptances ") +
                   ratio + " for " + strategy + " fixes";
        }
        return std::string(omit_subject ? "" : "you ") + (negative ? "rejected " : "accepted ") +
               ratio + " " + strategy + " fixes";
    };
    for (std::size_t i = 0; i < ranked.size(); ++i) {
        auto& row = ranked[i];
        if (!row.eligible) {
            row.explanation = "Excluded from promotion: verification did not pass";
            continue;
        }
        row.explanation = "Ranked #" + std::to_string(i + 1) + ": ";
        if (!row.score) {
            row.explanation += "no net preference in this workspace";
            continue;
        }
        const auto& fix = candidates[row.input_index];
        const auto c = counts(fix.strategy, fix.discipline);
        row.explanation += evidence(fix, c, false);
        if (i == 0 && row.score > 0) {
            for (const auto& other : ranked) {
                const auto& alternative = candidates[other.input_index];
                if (other.score < 0 && alternative.discipline == fix.discipline) {
                    const auto against = counts(alternative.strategy, alternative.discipline);
                    row.explanation += " and " + evidence(alternative, against, !c.decayed);
                    break;
                }
            }
        }
        row.explanation += " in this workspace";
    }
    return ranked;
}

namespace {

std::string feedback_key(FixStrategyKind strategy, Discipline discipline) {
    return std::string(strategies[static_cast<int>(strategy)]) + "/" + disciplines[static_cast<int>(discipline)];
}

bool valid_record(EntryKind kind, const std::string& key, const std::string& value) {
    // Pattern IDs must be distinguishable in a single-line inspector.
    if (key.empty() || key.size() > 128 || key.front() == ' ' || key.back() == ' ' ||
        !std::all_of(key.begin(), key.end(), [](unsigned char c) { return c >= 32 && c < 127; }) ||
        value.empty() || value.find('\0') != value.npos || !valid_notes(value))
        return false;
    if (kind == EntryKind::AutoFix)
        return value == "accepted" || value == "tweaked" || value == "rejected";
    return kind == EntryKind::ApprovedPart || kind == EntryKind::Erratum;
}

} // namespace

std::vector<MemoryEntry> Learner::list_entries() const {
    std::vector<MemoryEntry> rows;
    if (!learning_opt_in_) return rows;
    auto append = [&](EntryKind kind, const Preferences& p) {
        for (auto field : codes)
            if (!(p.*field.member).empty()) rows.push_back({kind, field.name, p.*field.member});
        for (auto field : dimensions)
            if (p.*field.member) rows.push_back({kind, field.name, std::to_string(p.*field.member)});
    };
    append(EntryKind::Preference, explicit_);
    append(EntryKind::Observed, observed_);
    if (!notes_.empty()) rows.push_back({EntryKind::Notes, "notes", notes_});
    for (const auto& [key, c] : feedback_)
        rows.push_back({EntryKind::Feedback, feedback_key(key.first, key.second), {}, c});
    for (const auto& [key, value] : records_) rows.push_back({key.first, key.second, value});
    return rows;
}

bool Learner::edit(const MemoryEntry& row, bool erase) {
    if (row.kind == EntryKind::Feedback) {
        const auto& c = row.counts;
        if (!erase && (c.accepted < 0 || c.accepted > max_count || c.rejected < 0 || c.rejected > max_count ||
            c.modified < 0 || c.modified > max_count || !c.total() || c.total() > max_count ||
            static_cast<std::size_t>(c.last_reason) >= reasons.size())) return false;
        for (std::size_t i = 0; i < strategies.size(); ++i) {
            for (std::size_t j = 0; j < disciplines.size(); ++j) {
                const auto key = std::pair{static_cast<FixStrategyKind>(i), static_cast<Discipline>(j)};
                if (feedback_key(key.first, key.second) != row.key) continue;
                if (erase) return feedback_.erase(key) != 0;
                feedback_[key] = c;
                return true;
            }
        }
        return false;
    }
    if (row.kind == EntryKind::Notes) {
        if (row.key != "notes" || !valid_notes(row.value) || (erase ? notes_.empty() : row.value.empty()))
            return false;
        notes_ = row.value;
        return true;
    }
    if (row.kind == EntryKind::Preference || row.kind == EntryKind::Observed) {
        auto& p = row.kind == EntryKind::Preference ? explicit_ : observed_;
        for (auto field : codes) {
            if (row.key != field.name) continue;
            if (erase ? (p.*field.member).empty() : row.value.empty()) return false;
            p.*field.member = row.value;
            return valid(p);
        }
        for (auto field : dimensions) {
            if (row.key != field.name) continue;
            int n = 0;
            if (erase) {
                if (!(p.*field.member)) return false;
            } else {
                const auto end = row.value.data() + row.value.size();
                const auto parsed = std::from_chars(row.value.data(), end, n);
                if (parsed.ec != std::errc{} || parsed.ptr != end || n <= 0) return false;
            }
            p.*field.member = n;
            return true;
        }
        return false;
    }
    const auto key = std::pair{row.kind, row.key};
    if (erase) return records_.erase(key) != 0;
    if (!valid_record(row.kind, row.key, row.value)) return false;
    records_[key] = row.value;
    return true;
}

bool Learner::persist_edit(const MemoryEntry& row, bool erase) {
    if (!learning_opt_in_ || binding_.empty()) return false;
    auto next = *this;
    if (!next.edit(row, erase) || !next.save()) return false;
    *this = std::move(next);
    return true;
}

bool Learner::upsert_entry(const MemoryEntry& row) {
    return persist_edit(row, false);
}

bool Learner::delete_entry(EntryKind kind, std::string_view key) {
    return persist_edit({kind, std::string(key), {}}, true);
}

std::vector<RankedFix> Learner::rerank_autofix_candidates(const std::vector<AutoFixCandidate>& candidates) const {
    std::vector<RankedFix> ranked;
    for (std::size_t i = 0; i < candidates.size(); ++i) {
        const auto& [fix, pattern] = candidates[i];
        const bool eligible = can_promote(fix);
        const auto c = counts(fix.strategy, fix.discipline);
        const auto record = records_.find({EntryKind::AutoFix, pattern});
        RankedFix row{i, eligible, 0, "No preference"};
        if (!eligible) row.explanation = "Verification did not pass";
        else if (learning_opt_in_ && record != records_.end()) {
            // Explicit decisions outrank any aggregate, even after many old votes.
            row.score = record->second == "accepted" ? 2000 : record->second == "tweaked" ? 1000 : -1000;
            row.explanation = "Last choice for this pattern was " + record->second;
        } else if (c.total()) {
            row.score = feedback_score(c);
            row.explanation = "Workspace feedback for " + feedback_key(fix.strategy, fix.discipline);
        }
        ranked.push_back(std::move(row));
    }
    sort_fixes(ranked);
    return ranked;
}

std::string Learner::audit_json() const {
    if (!learning_opt_in_) return {};
    std::string out = R"({"schema_version":1,"preferences":)" + style_json(explicit_) +
                      R"(,"observed":)" + style_json(observed_) +
                      R"(,"notes":)" + quote(notes_) + R"(,"feedback":[)";
    for (const auto& [key, c] : feedback_) {
        if (out.back() != '[') out += ',';
        out += R"({"strategy":)" + quote(strategies[static_cast<std::size_t>(key.first)]) +
               R"(,"discipline":)" + quote(disciplines[static_cast<std::size_t>(key.second)]) +
               R"(,"accepted":)" + std::to_string(c.accepted) +
               R"(,"rejected":)" + std::to_string(c.rejected) +
               R"(,"modified":)" + std::to_string(c.modified) +
               R"(,"decayed":)" + (c.decayed ? "true" : "false") +
               R"(,"last_reason":)" + quote(reasons[static_cast<std::size_t>(c.last_reason)]) + "}";
    }
    if (!binding_.empty()) {
        out += R"(],"workspace_sha256":)" + quote(binding_) + R"(,"entries":[)";
        for (const auto& [key, value] : records_) {
            if (out.back() != '[') out += ',';
            out += R"({"kind":)" + quote(record_names[static_cast<int>(key.first)]) +
                   R"(,"key":)" + quote(key.second) + R"(,"value":)" + quote(value) + "}";
        }
    }
    return out + "]}\n";
}

std::string Learner::export_profile() const {
    if (!learning_opt_in_) return {};
    return R"({"schema_version":1,"preferences":)" + style_json(resolve({}).values) + "}\n";
}

bool Learner::import_profile(std::string_view json) {
    if (!learning_opt_in_) return false;
    try {
        explicit_ = read_style(parse(json, 2), "preferences");
        return true;
    } catch (const std::invalid_argument&) {
        return false;
    }
}

bool Learner::save() const {
    if (!learning_opt_in_) return false;
    if (!binding_.empty() && !profile_seen_) {
        std::error_code error;
        if (fs::symlink_status(file_, error).type() != fs::file_type::not_found) return false;
    }
    const auto text = audit_json();
    if (text.size() > max_bytes) return false;
    // An exclusive staging directory on the same filesystem prevents
    // concurrent writers from sharing a temporary file or following a link.
    auto staging = file_;
    staging += ".tmp";
    std::error_code ec;
    if (!fs::create_directory(staging, ec)) return false;
    const auto temp = staging / "profile";
    std::ofstream out(temp, std::ios::binary);
    out << text;
    out.close();
    if (out) fs::rename(temp, file_, ec);
    const bool saved = out && !ec;
    if (!saved) fs::remove(temp, ec);
    fs::remove(staging, ec);
    if (saved && !binding_.empty()) profile_seen_ = true;
    return saved;
}

bool Learner::load() {
    if (!learning_opt_in_) return false;
    std::error_code ec;
    if (!fs::is_regular_file(fs::symlink_status(file_, ec))) return false;
    std::ifstream in(file_, std::ios::binary);
    std::string text(max_bytes + 1, '\0');
    in.read(text.data(), static_cast<std::streamsize>(text.size()));
    if (!in.eof() || in.bad()) return false;
    text.resize(static_cast<std::size_t>(in.gcount()));
    try {
        const auto root = parse(text, binding_.empty() ? 5 : 7);
        decltype(records_) records;
        if (!binding_.empty()) {
            require(field(root, "workspace_sha256", Kind::String).str_val == binding_);
            for (const auto& row : field(root, "entries", Kind::Array).arr_val) {
                require(row.obj_val.size() == 3);
                const auto kind = read_enum<EntryKind>(row, "kind", record_names);
                const auto& key = field(row, "key", Kind::String).str_val;
                const auto& value = field(row, "value", Kind::String).str_val;
                require(valid_record(kind, key, value) && records.emplace(std::pair{kind, key}, value).second);
            }
        }
        auto preferences = read_style(root, "preferences");
        auto observed = read_style(root, "observed");
        const auto& notes = field(root, "notes", Kind::String).str_val;
        require(valid_notes(notes));
        decltype(feedback_) feedback;
        for (const auto& row : field(root, "feedback", Kind::Array).arr_val) {
            require(row.obj_val.size() == 7);
            const auto strategy = read_enum<FixStrategyKind>(row, "strategy", strategies);
            const auto discipline = read_enum<Discipline>(row, "discipline", disciplines);
            Counts c{integer(row, "accepted", max_count), integer(row, "rejected", max_count),
                     integer(row, "modified", max_count), read_enum<Reason>(row, "last_reason", reasons),
                     field(row, "decayed", Kind::Bool).bool_val};
            require(c.total() > 0 && c.total() <= max_count);
            require(feedback.emplace(std::pair{strategy, discipline}, c).second);
        }
        // Commit only after validating the whole document, including the last row.
        notes_ = notes;
        explicit_ = std::move(preferences);
        observed_ = std::move(observed);
        feedback_ = std::move(feedback);
        records_ = std::move(records);
        profile_seen_ = true;
        return true;
    } catch (const std::invalid_argument&) {
        return false;
    }
}

bool Learner::reset_all() {
    if (!learning_opt_in_) return false;
    std::error_code ec;
    const auto status = fs::symlink_status(file_, ec);
    if (status.type() != fs::file_type::not_found &&
        (!fs::is_regular_file(status) || !fs::remove(file_, ec))) return false;
    explicit_ = {};
    observed_ = {};
    notes_.clear();
    feedback_.clear();
    records_.clear();
    profile_seen_ = false;
    return true;
}

}  // namespace kr::ai_house_style
