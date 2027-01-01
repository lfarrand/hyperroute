// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#include "kr/ai_ambient_coach.hpp"

#include "kr/input_sha256.hpp"

#include <algorithm>
#include <charconv>
#include <cmath>
#include <locale>
#include <map>
#include <sstream>
#include <tuple>
#include <utility>

namespace kr::ai_coach {
namespace {

bool digest(std::string_view text) {
    return text.size() == 64 && text.find_first_not_of("0123456789abcdef") == text.npos;
}

bool valid(const Region& r) {
    return std::isfinite(r.left) && std::isfinite(r.top) && std::isfinite(r.right) &&
           std::isfinite(r.bottom) && r.left <= r.right && r.top <= r.bottom;
}

bool valid(const Target& t) {
    return !t.geometry_fingerprint.empty() && valid(t.region_mm);
}

bool valid(const Finding& f) {
    return !f.domain.empty() && !f.rule.empty() &&
           (!f.measurement || (std::isfinite(f.measurement->measured) && std::isfinite(f.measurement->limit)));
}

double relevance(const View& view, const Target& t) {
    const auto& v = view.viewport_mm;
    const auto& r = t.region_mm;
    if ((!view.active_layer.empty() && !t.layer.empty() && view.active_layer != t.layer) ||
        r.left > v.right || r.right < v.left || r.top > v.bottom || r.bottom < v.top)
        return 0;
    return r.left >= v.left && r.right <= v.right && r.top >= v.top && r.bottom <= v.bottom ? 1 : 0.5;
}

// Shortest round-trip decimal, independent of the host locale. Normalize signed zero.
std::string number(double value) {
    char buffer[64];
    auto result = std::to_chars(buffer, buffer + sizeof(buffer), value == 0 ? 0 : value,
                                std::chars_format::general);
    return {buffer, result.ptr};
}

std::string quote(std::string_view text) {
    constexpr char hex[] = "0123456789abcdef";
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
    out += '"';
    return out;
}

std::string target_json(const Target& t) {
    const auto& r = t.region_mm;
    return "{\"board_sha256\":" + quote(t.board_sha256) + ",\"net_name\":" + quote(t.net_name) +
           ",\"ref\":" + quote(t.ref) + ",\"layer\":" + quote(t.layer) +
           ",\"geometry_fingerprint\":" + quote(t.geometry_fingerprint) + ",\"region_mm\":[" +
           number(r.left) + "," + number(r.top) + "," + number(r.right) + "," + number(r.bottom) + "]}";
}

// The identity excludes transient confidence, model version, notes and severity.
// Use framed fields so punctuation in an object name cannot alias another key.
std::string key(const Target& t, std::string_view domain, std::string_view rule) {
    return input_sha256(target_json(t) + "," + quote(domain) + "," + quote(rule));
}

bool higher(const Hint& a, const Hint& b) {
    if (a.score != b.score) return a.score > b.score;
    return std::tie(a.hint_key, a.model_pack_id) < std::tie(b.hint_key, b.model_pack_id);
}

struct Advice {
    Fix fix;
    std::string consequence;
};

Advice advice(const Finding& f) {
    switch (f.kind) {
    case Kind::clearance:
        return {Fix::adjust_clearance_or_move, "Closely spaced copper can short during fabrication"};
    case Kind::split_plane_crossing:
        return {Fix::reroute_around_split, "A return current detour can increase loop area and emissions"};
    case Kind::narrow_trace:
        return {Fix::widen_trace, "Excess current density can overheat the trace"};
    case Kind::thermal_hotspot:
        return {Fix::none_manual_required, "Excess heat can shorten component life"};
    case Kind::missing_decoupling:
        return {Fix::none_manual_required, "Supply transients can disturb the part"};
    case Kind::unverified_datasheet:
        return {Fix::none_manual_required, "The part may operate outside its ratings"};
    case Kind::missing_return_via:
        return {Fix::add_stitching_via, "A longer return path can increase loop inductance"};
    case Kind::other:
        return {Fix::none_manual_required, f.consequence.empty() ?
                "The physical impact needs engineering review" : f.consequence};
    }
    return {};
}

std::string measurement(const Finding& f) {
    if (f.kind == Kind::unverified_datasheet) return "has an unverified datasheet";
    if (!f.measurement) return "has no measured comparison";
    const auto& m = *f.measurement;
    if (!std::isfinite(m.measured) || !std::isfinite(m.limit)) return "has an invalid measurement or limit";
    const char* bound = m.bound == Measurement::Bound::minimum ? "minimum" :
                        m.bound == Measurement::Bound::maximum ? "maximum" : "target";
    const std::string unit = m.unit.empty() ? "" : " " + m.unit;
    return "measured " + number(m.measured) + unit + " against a " + bound + " of " + number(m.limit) + unit;
}

}  // namespace

void submit_watch_findings(AiWatchController::Pass& pass, const View& view,
                           std::span<const Finding> findings) {
    if (!digest(view.board_sha256) || !valid(view.viewport_mm)) return;
    pass.limit_pills(view.max_visible_hints);
    for (const auto& f : findings) {
        if (pass.cancelled()) return;
        const auto& t = f.target;
        if (t.board_sha256 != view.board_sha256 || !valid(t) || !valid(f) ||
            (t.ref.empty() && t.net_name.empty()) || !relevance(view, t)) continue;
        std::string kind, action;
        switch (f.kind) {
        case Kind::clearance:
            kind = "clearance";
            action = "Increase copper clearance.";
            break;
        case Kind::split_plane_crossing:
            kind = "return-path";
            action = "Route the signal over a continuous plane.";
            break;
        case Kind::narrow_trace:
            kind = "narrow-trace";
            action = "Widen the trace.";
            break;
        case Kind::thermal_hotspot:
            kind = "thermal";
            action = "Increase spacing from the heat source.";
            break;
        case Kind::missing_decoupling:
            kind = "decoupling";
            action = "Place a bypass capacitor near the supply pin.";
            break;
        case Kind::unverified_datasheet:
            if (t.ref.empty()) continue;
            kind = "unindexed-datasheet";
            action = "Index the part datasheet to verify ratings.";
            break;
        case Kind::missing_return_via:
            kind = "return-via";
            action = "Add a return via.";
            break;
        default: continue;  // No grounded action.
        }
        const auto& r = t.region_mm;
        Box bounds{r.left * 1000, r.top * 1000, r.right * 1000, r.bottom * 1000};
        pass.submit(bounds, {kind, t.ref.empty() ? t.net_name : t.ref, t.net_name, action,
                             {bounds.x0, bounds.y0}, f.severity == Severity::error,
                             WatchEvidence::SolverVerified, 1, {}, {}, t.layer, t.geometry_fingerprint,
                             f.severity == Severity::advisory});
    }
}

Coach::Coach(std::set<std::string> dismissed_keys) : dismissed_(std::move(dismissed_keys)) {}

void Coach::dismiss_hint(std::string hint_key) {
    dismissed_.insert(std::move(hint_key));
}

void Coach::enable_hint(const std::string& hint_key) {
    dismissed_.erase(hint_key);
}

Snapshot Coach::refresh(const View& view, std::span<const Prediction> predictions,
                        std::span<const Finding> findings, std::span<const MemoryNote> notes) const {
    Snapshot out;
    out.board_sha256 = view.board_sha256;
    out.dismissed_keys = dismissed_;
    auto& counts = out.counts;
    counts.inputs = predictions.size() + findings.size();
    std::map<std::string, Hint> unique;
    const bool current = digest(view.board_sha256);
    auto weight = [&](const Target& t, bool valid_source) {
        if (!current || t.board_sha256 != view.board_sha256) {
            ++counts.stale;
            return 0.0;
        }
        if (!valid_source || !valid(t) || !valid(view.viewport_mm)) {
            ++counts.invalid;
            return 0.0;
        }
        const double value = relevance(view, t);
        if (!value) ++counts.outside_view;
        return value;
    };
    auto add = [&](Hint hint) {
        auto [it, inserted] = unique.try_emplace(hint.hint_key, std::move(hint));
        if (!inserted) {
            ++counts.duplicates;
            if (higher(hint, it->second)) it->second = std::move(hint);
        }
    };
    for (const auto& p : predictions) {
        const double prob = p.conflict_prob;
        const bool named = !p.target.net_name.empty() || !p.target.ref.empty();
        const double w = weight(p.target, named && !p.model_pack_id.empty() && prob >= 0 && prob <= 1);
        if (!w) continue;
        if (prob == 0) {
            ++counts.no_conflict;
            continue;
        }
        add({key(p.target, "", ""), p.target, Severity::warning, Provenance::TIER2_CONFLICT_PREDICTION,
             prob, static_cast<int>(Severity::warning) * prob * w,
             "Possible routing or placement conflict", p.model_pack_id, {}});
    }
    for (const auto& f : findings) {
        const double w = weight(f.target, valid(f));
        if (!w) continue;
        add({key(f.target, f.domain, f.rule), f.target, f.severity, Provenance::VERIFIED_RULE_FINDING,
             1, static_cast<int>(f.severity) * w, f.domain + " " + f.rule, "", {}});
    }
    out.stale = counts.stale != 0;
    for (auto& [id, hint] : unique) {
        if (dismissed_.contains(id)) ++counts.dismissed;
        else out.hints.push_back(std::move(hint));
    }
    const auto visible = std::min(view.max_visible_hints, out.hints.size());
    counts.capped = out.hints.size() - visible;
    std::partial_sort(out.hints.begin(), out.hints.begin() + visible, out.hints.end(), higher);
    out.hints.resize(visible);
    // Notes are context, never evidence. Join only to the few visible objects.
    for (auto& hint : out.hints) {
        for (const auto& note : notes) {
            if (note.board_sha256 != view.board_sha256 || note.text.empty() ||
                (note.ref.empty() && note.net_name.empty())) continue;
            if ((note.ref.empty() || note.ref == hint.target.ref) &&
                (note.net_name.empty() || note.net_name == hint.target.net_name))
                hint.notes.push_back(note.text);
        }
        std::sort(hint.notes.begin(), hint.notes.end());
        hint.notes.erase(std::unique(hint.notes.begin(), hint.notes.end()), hint.notes.end());
    }
    return out;
}

bool PreviewFixAction::available_for(std::string_view current_board_sha256) const {
    return kind != Fix::none_manual_required && digest(current_board_sha256) &&
           target.board_sha256 == current_board_sha256;
}

Card explain(std::string_view current_board_sha256, const Finding& f, const OfflineProse& prose) {
    Card card;
    const auto& t = f.target;
    if (!digest(current_board_sha256) || t.board_sha256 != current_board_sha256) {
        card.stale = true;
        return card;
    }
    card.severity = f.severity;
    card.hint_key = key(t, f.domain, f.rule);
    const auto detail = advice(f);
    const bool actionable = valid(t) && valid(f);
    card.preview_fix = {actionable ? detail.fix : Fix::none_manual_required, t, f.domain, f.rule};
    std::string source;
    if (const auto& c = f.datasheet; c && f.kind != Kind::unverified_datasheet && !t.ref.empty() &&
        c->ref == t.ref && c->rule == f.rule && !c->document.empty() && digest(c->document_sha256) && c->page > 0) {
        card.citation = c;
        card.missing_datasheet = false;
        source = " [" + c->document + ", page " + std::to_string(c->page) + "]";
    }
    std::string subject = t.ref.empty() ? t.net_name : t.ref;
    if (!t.ref.empty() && !t.net_name.empty()) subject += " on " + t.net_name;
    if (subject.empty()) subject = t.layer.empty() ? "the board" : t.layer;
    const std::string rule = f.domain + " " + f.rule;
    const auto ending = " " + measurement(f) + ". " + detail.consequence + source + ".";
    card.explanation = rule + " for " + subject + ending;
    if (prose) {
        // Whole-sentence verification also catches swapped quantities, a changed
        // inequality, extra claims and invented citations with correct numbers.
        const auto alternate = "For " + subject + ", " + rule + ending;
        try {
            auto text = prose(card.explanation, alternate);
            if (text == alternate) card.explanation = std::move(text);
            else card.prose_fallback = text != card.explanation;
        } catch (...) {
            card.prose_fallback = true;
        }
    }
    return card;
}

namespace {

const char* label(Severity severity) {
    switch (severity) {
    case Severity::advisory: return "Advisory";
    case Severity::warning: return "Warning";
    case Severity::error: return "Error";
    }
    return "Unknown";
}

std::string_view provenance_fields(Provenance source) {
    switch (source) {
    case Provenance::TIER2_CONFLICT_PREDICTION:
        return R"("provenance":"TIER2_CONFLICT_PREDICTION","provenance_label":"Predicted conflict")";
    case Provenance::VERIFIED_RULE_FINDING:
        return R"("provenance":"VERIFIED_RULE_FINDING","provenance_label":"Verified rule finding")";
    case Provenance::CITED_DATASHEET:
        return R"("provenance":"CITED_DATASHEET","provenance_label":"Cited datasheet")";
    }
    return R"("provenance":"UNKNOWN","provenance_label":"Unknown")";
}

const char* label(Fix fix) {
    switch (fix) {
    case Fix::adjust_clearance_or_move: return "adjust_clearance_or_move";
    case Fix::reroute_around_split: return "reroute_around_split";
    case Fix::widen_trace: return "widen_trace";
    case Fix::add_stitching_via: return "add_stitching_via";
    case Fix::none_manual_required: return "none_manual_required";
    }
    return "none_manual_required";
}

void strings(std::ostream& out, const auto& values) {
    out << '[';
    bool first = true;
    for (const auto& value : values) {
        if (!first) out << ',';
        out << quote(value);
        first = false;
    }
    out << ']';
}

std::string card_fields(const Card& card) {
    std::ostringstream out;
    out.imbue(std::locale::classic());
    const auto& action = card.preview_fix;
    out << std::boolalpha << "\"hint_key\":" << quote(card.hint_key)
        << ",\"severity\":" << quote(label(card.severity))
        << ',' << provenance_fields(Provenance::VERIFIED_RULE_FINDING)
        << ",\"explanation\":" << quote(card.explanation)
        << ",\"prose_fallback\":" << card.prose_fallback
        << ",\"missing_datasheet\":" << card.missing_datasheet << ",\"citation\":";
    if (const auto& c = card.citation) {
        out << '{' << provenance_fields(Provenance::CITED_DATASHEET)
            << ",\"ref\":" << quote(c->ref) << ",\"rule\":" << quote(c->rule)
            << ",\"document\":" << quote(c->document)
            << ",\"document_sha256\":" << quote(c->document_sha256) << ",\"page\":" << c->page << '}';
    } else {
        out << "null";
    }
    out << ",\"preview_fix\":{\"kind\":" << quote(label(action.kind))
        << ",\"label\":" << quote(action.kind == Fix::none_manual_required ? "Manual review required" : "Preview Fix")
        << ",\"target\":" << target_json(action.target) << ",\"domain\":" << quote(action.domain)
        << ",\"rule\":" << quote(action.rule) << '}';
    return out.str();
}

}  // namespace

std::string to_json(const Snapshot& snapshot, std::span<const Card> cards) {
    std::ostringstream out;
    out.imbue(std::locale::classic());
    out << std::boolalpha << "{\"schema_version\":1,\"board_sha256\":" << quote(snapshot.board_sha256)
        << ",\"stale\":" << snapshot.stale << ",\"hints\":[";
    std::size_t focus = 0;
    for (const auto& h : snapshot.hints) {
        if (focus) out << ',';
        out << "{\"focus_order\":" << ++focus << ",\"hint_key\":" << quote(h.hint_key)
            << ",\"target\":" << target_json(h.target) << ",\"severity\":" << quote(label(h.severity))
            << ',' << provenance_fields(h.provenance) << ",\"label\":" << quote(h.label)
            << ",\"confidence\":" << number(h.confidence) << ",\"score\":" << number(h.score)
            << ",\"model_pack_id\":" << quote(h.model_pack_id) << ",\"notes\":";
        strings(out, h.notes);
        out << '}';
    }
    out << "],\"dismissed_keys\":";
    strings(out, snapshot.dismissed_keys);
    out << ",\"cards\":[";
    // A selected finding need not have made the pin budget. Discard delayed
    // replies from previous boards and order cards independently of arrival.
    std::set<std::string> current;
    for (const auto& card : cards) {
        const auto& t = card.preview_fix.target;
        if (!card.stale && t.board_sha256 == snapshot.board_sha256 && valid(t.region_mm))
            current.insert(card_fields(card));
    }
    for (const auto& text : current) {
        if (focus != snapshot.hints.size()) out << ',';
        out << "{\"focus_order\":" << ++focus << ',' << text << '}';
    }
    const auto& c = snapshot.counts;
    out << "],\"telemetry\":{\"inputs\":" << c.inputs << ",\"stale\":" << c.stale
        << ",\"invalid\":" << c.invalid << ",\"no_conflict\":" << c.no_conflict
        << ",\"outside_view\":" << c.outside_view
        << ",\"duplicates\":" << c.duplicates << ",\"dismissed\":" << c.dismissed
        << ",\"capped\":" << c.capped << ",\"visible\":" << snapshot.hints.size()
        << ",\"cards\":" << current.size() << "}}";
    return out.str();
}

}  // namespace kr::ai_coach
