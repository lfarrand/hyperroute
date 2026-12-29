// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#include "kr/command_predictor.hpp"

#include "strict_json.hpp"

#include <algorithm>
#include <array>
#include <optional>
#include <utility>

namespace kr {
namespace {
using Predictor = LocalCommandPredictor;
using Mode = Predictor::Mode;
using Selection = Predictor::Selection;
using Tool = Predictor::Tool;
using Context = Predictor::Context;
using State = Predictor::State;
using Id = std::string_view;

struct Command {
    Id id, label;
    unsigned prior;
    std::optional<Mode> mode = {};
    std::optional<Selection> selection = {};
};

// Only these tokens can enter the model. Never use a design target, query,
// translated menu caption or file name as an ID.
constexpr Command commands[] = {
    {"Route", "Route Track", 10, Mode::PCB_2D},
    {"RouteDiffPair", "Route Differential Pair", 6, Mode::PCB_2D},
    {"TuneDiffPairSkew", "Tune Diff Pair Skew", 16, Mode::PCB_2D, Selection::DIFF_PAIR},
    {"AddVia", "Add Via", 14, Mode::PCB_2D},
    {"Gloss", "Gloss Tracks", 12, Mode::PCB_2D, Selection::TRACK},
    {"InspectPad", "Inspect Pad", 12, Mode::PCB_2D, Selection::PAD},
    {"RefillZone", "Refill Zone", 12, Mode::PCB_2D, Selection::ZONE},
    {"ToggleThermalOverlay", "Toggle Thermal Overlay", 2, Mode::PCB_2D},
    {"DRC", "Run DRC", 7, Mode::PCB_2D},
    {"Place", "Place Symbol", 10, Mode::SCHEMATIC},
    {"Rotate", "Rotate Component", 12, Mode::SCHEMATIC, Selection::COMPONENT},
    {"Wire", "Draw Wire", 8, Mode::SCHEMATIC},
    {"Label", "Add Net Label", 6, Mode::SCHEMATIC},
    {"ERC", "Run ERC", 5, Mode::SCHEMATIC},
    {"Orbit", "Orbit Board", 10, Mode::VIEW_3D},
    {"Measure", "Measure Distance", 8, Mode::VIEW_3D},
    {"NextViolation", "Next Violation", 10, Mode::REVIEW},
    {"InspectViolation", "Inspect Violation", 12, Mode::REVIEW, Selection::DRC_VIOLATION},
    {"Undo", "Undo", 1},
    {"Redo", "Redo", 1},
    {"Find", "Find", 2},
    {"ZoomFit", "Zoom to Fit", 2},
};

// The compact JSON row has three quoted ID fields and at most 32 other
// bytes (single-digit editor enums and two five-digit counters).
static_assert([] {
    for (const auto& c : commands)
        if (c.id.empty() || c.id.size() > 30 || c.label.size() > 64 ||
            c.id.find_first_not_of("ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789") != Id::npos)
            return false;
    return 32 + Predictor::max_entries * (3 * 30 + 32) <= Predictor::max_json_bytes;
}());

constexpr Id selections[] = {"NONE", "COMPONENT", "TRACK", "DIFF_PAIR", "PAD", "DRC_VIOLATION", "ZONE"};

const Command* lookup(Id id) {
    for (const auto& c : commands)
        if (c.id == id) return &c;
    return nullptr;
}

bool valid(State s) {
    return s.mode >= Mode::PCB_2D && s.mode <= Mode::REVIEW &&
           s.selection >= Selection::NONE && s.selection <= Selection::ZONE &&
           s.tool >= Tool::SELECT && s.tool <= Tool::MEASURE;
}

bool applicable(const Command& command, State s) {
    if (command.mode && *command.mode != s.mode) return false;
    if (command.selection && *command.selection != s.selection) return false;
    return command.id != "AddVia" || s.tool == Tool::ROUTE || s.selection == Selection::TRACK;
}

bool eligible(const Command& command, const Context& ctx) {
    return applicable(command, ctx.state) && (command.id != "Undo" || ctx.can_undo) &&
           (command.id != "Redo" || ctx.can_redo) &&
           std::find(ctx.enabled.begin(), ctx.enabled.end(), command.id) != ctx.enabled.end();
}

char fold(char c) {
    return c >= 'A' && c <= 'Z' ? static_cast<char>(c + ('a' - 'A')) : c;
}

// A whole word prefix outranks initials, then a compact subsequence. Spacing
// leaves room for the learned prior to reorder matches of comparable quality.
struct Match {
    unsigned score;
    Id reason;
};

Match fuzzy(Id text, Id query) {
    std::size_t matched = 0, first = 0, initials = 0;
    unsigned subsequence = 0;
    for (std::size_t i = 0; i < text.size(); ++i) {
        const bool boundary = i == 0 || text[i - 1] == ' ';
        if (boundary) {
            std::size_t j = 0;
            while (j < query.size() && i + j < text.size() && fold(text[i + j]) == query[j]) ++j;
            if (j == query.size()) return {i == 0 ? 60000u : 45000u, "fuzzy_prefix"};
            if (initials < query.size() && fold(text[i]) == query[initials]) ++initials;
        }
        if (matched == query.size() || fold(text[i]) != query[matched]) continue;
        if (matched == 0) first = i;
        if (++matched == query.size())
            subsequence = 15000 - 100 * static_cast<unsigned>(i + 1 - first - matched);
    }
    if (initials == query.size()) return {30000, "fuzzy_initials"};
    return {subsequence, "fuzzy_subsequence"};
}

constexpr std::uint32_t unit = 10000;
constexpr std::uint32_t event = 1024;
constexpr std::uint32_t decay = 32;
constexpr std::uint32_t max_count = 65535;

struct Counts {
    std::uint64_t recent = 0, bigram = 0, trigram = 0;
};

// Interpolate each conditional distribution with two observations from the
// previous level. Integer division rounds down at each level on every host.
std::uint32_t smooth(std::uint64_t hits, std::uint64_t total, std::uint32_t prior,
                     std::uint32_t weight = 2) {
    return static_cast<std::uint32_t>((unit * hits + weight * prior) / (total + weight));
}
} // namespace

std::span<const std::string_view> LocalCommandPredictor::command_ids() {
    static constexpr auto ids = [] {
        std::array<Id, std::size(commands)> result{};
        for (std::size_t i = 0; i < result.size(); ++i) result[i] = commands[i].id;
        return result;
    }();
    return ids;
}

bool LocalCommandPredictor::Transition::intern_previous() {
    if (!prev_2.empty() && prev_1.empty()) return false;
    const auto intern = [](Id& id) {
        const auto* cmd = lookup(id);
        if (!cmd && !id.empty()) return false;
        id = cmd ? cmd->id : Id{};
        return true;
    };
    return intern(prev_2) && intern(prev_1);
}

void LocalCommandPredictor::set_history_enabled(bool enabled) {
    history_enabled_ = enabled;
    if (!enabled) clear_history();
}

void LocalCommandPredictor::clear_history() {
    std::vector<Entry>{}.swap(history_);
}

bool LocalCommandPredictor::record(const Context& ctx, Id id) {
    const auto* cmd = lookup(id);
    if (!history_enabled_ || !valid(ctx.state) || !cmd || !eligible(*cmd, ctx)) return false;
    Transition key{ctx.state, ctx.prev_2, ctx.prev_1, cmd->id};
    if (!key.intern_previous()) return false;

    // Age by successful edits, independent of the wall clock or palette opens.
    for (auto& entry : history_) entry.recent = entry.recent * (decay - 1) / decay;
    auto it = std::find_if(history_.begin(), history_.end(), [&](const auto& e) { return e.transition == key; });
    Entry updated{key, 1, event};
    if (it != history_.end()) {
        updated.count = std::min(max_count, it->count + 1);
        updated.recent += it->recent;
        history_.erase(it);
    } else if (history_.size() == max_entries) {
        history_.erase(history_.begin());
    }
    history_.push_back(updated);
    return true;
}

std::vector<LocalCommandPredictor::Suggestion>
LocalCommandPredictor::suggest(const Context& ctx, Id query, std::size_t k) const {
    if (!valid(ctx.state) || !k) return {};
    std::string needle;
    for (char c : query) {
        if (detail::is_ascii_space(c)) continue;
        if (needle.size() == 64) return {}; // longer than every ID and label
        needle += fold(c);
    }
    if (needle.empty()) k = std::min<std::size_t>(k, 5);

    std::array<Counts, std::size(commands)> counts{};
    Counts totals;
    unsigned prior_sum = 0;
    for (std::size_t i = 0; i < counts.size(); ++i) {
        const auto& cmd = commands[i];
        if (!eligible(cmd, ctx)) continue;
        prior_sum += cmd.prior;
        auto& n = counts[i];
        for (const auto& e : history_) {
            const auto& t = e.transition;
            if (t.state != ctx.state || t.next != cmd.id) continue;
            n.recent += e.recent;
            if (t.prev_1 != ctx.prev_1) continue;
            // The empty predecessor marks a session boundary. Weight opening
            // actions by recency so a changed startup routine can take over.
            n.bigram += ctx.prev_1.empty() ? e.recent : e.count;
            if (!ctx.prev_2.empty() && t.prev_2 == ctx.prev_2) n.trigram += e.count;
        }
        totals.recent += n.recent;
        totals.bigram += n.bigram;
        totals.trigram += n.trigram;
    }

    std::vector<Suggestion> result;
    for (std::size_t i = 0; i < counts.size(); ++i) {
        const auto& cmd = commands[i];
        if (!eligible(cmd, ctx)) continue;
        Match match{};
        if (!needle.empty()) {
            match = fuzzy(cmd.label, needle);
            const auto by_id = fuzzy(cmd.id, needle);
            if (by_id.score > match.score) match = by_id;
            if (!match.score) continue;
        }
        const auto& n = counts[i];
        const auto recent = smooth(n.recent, totals.recent, unit * cmd.prior / prior_sum, 2 * event);
        const auto bigram = smooth(n.bigram, totals.bigram, recent, ctx.prev_1.empty() ? 2 * event : 2);
        const auto score = smooth(n.trigram, totals.trigram, bigram);
        Suggestion hit{cmd.id, cmd.label, score + match.score, {}};
        if (match.score) hit.reasons.emplace_back(match.reason);
        if (cmd.selection)
            hit.reasons.emplace_back("context_match:" + std::string(selections[static_cast<unsigned>(*cmd.selection)]));
        if (n.bigram) {
            if (ctx.prev_1.empty()) hit.reasons.emplace_back("session_start");
            else hit.reasons.emplace_back("frequent_after:" + std::string(ctx.prev_1));
        }
        if (n.trigram) hit.reasons.emplace_back("trigram");
        if (n.recent) hit.reasons.emplace_back("recent");
        if (!n.bigram && !n.recent) hit.reasons.emplace_back("workflow_prior");
        result.push_back(std::move(hit));
    }
    std::sort(result.begin(), result.end(), [](const auto& a, const auto& b) {
        return a.score != b.score ? a.score > b.score : a.command_id < b.command_id;
    });
    if (result.size() > k) result.resize(k);
    return result;
}

std::string LocalCommandPredictor::history_json() const {
    std::string out = R"({"version":1,"entries":[)";
    for (const auto& e : history_) {
        const auto& t = e.transition;
        if (&e != &history_.front()) out += ',';
        out += '[';
        out += std::to_string(static_cast<int>(t.state.mode)) + ',';
        out += std::to_string(static_cast<int>(t.state.selection)) + ',';
        out += std::to_string(static_cast<int>(t.state.tool));
        for (Id id : {t.prev_2, t.prev_1, t.next}) {
            out += ",\"";
            out += id;
            out += '"';
        }
        out += ',' + std::to_string(e.count) + ',' + std::to_string(e.recent) + ']';
    }
    out += "]}";
    return out;
}

bool LocalCommandPredictor::restore_history(std::string_view json) {
    if (!history_enabled_ || json.size() > max_json_bytes) return false;
    using Value = detail::JsonValue;
    using Kind = Value::Kind;
    Value root;
    std::string error;
    if (!detail::StrictJsonParser(json).parse(root, error) || root.obj_val.size() != 2) return false;
    const auto& version = root.obj_val["version"];
    const auto& entries = root.obj_val["entries"];
    if (!version.is_int || version.int_val != 1 || entries.kind != Kind::Array ||
        entries.arr_val.size() > max_entries) return false;

    std::vector<Entry> restored;
    std::uint64_t mass = 0;
    for (const auto& row : entries.arr_val) {
        const auto& a = row.arr_val;
        auto within = [&](std::size_t i, unsigned limit) {
            return a[i].is_int && a[i].int_val >= 0 && a[i].int_val <= limit;
        };
        if (a.size() != 8 || !within(0, static_cast<unsigned>(Mode::REVIEW)) ||
            !within(1, static_cast<unsigned>(Selection::ZONE)) || !within(2, static_cast<unsigned>(Tool::MEASURE)) ||
            !within(6, max_count) || !a[6].int_val || !within(7, event * decay)) return false;
        State state{static_cast<Mode>(a[0].int_val), static_cast<Selection>(a[1].int_val),
                    static_cast<Tool>(a[2].int_val)};
        const auto* cmd = lookup(a[5].str_val);
        if (!cmd || !applicable(*cmd, state) || a[3].kind != Kind::String || a[4].kind != Kind::String)
            return false;
        Transition key{state, a[3].str_val, a[4].str_val, cmd->id};
        if (!key.intern_previous()) return false;
        if (std::any_of(restored.begin(), restored.end(), [&](const auto& e) { return e.transition == key; }))
            return false;
        const auto count = static_cast<std::uint32_t>(a[6].int_val);
        const auto recent = static_cast<std::uint32_t>(a[7].int_val);
        mass += recent;
        if (mass > event * decay || recent > count * event) return false;
        restored.push_back({key, count, recent});
    }
    history_ = std::move(restored);
    return true;
}

} // namespace kr
