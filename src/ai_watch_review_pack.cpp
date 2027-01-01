// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#include "kr/ai_watch_review_pack.hpp"
#include "kr/finding_order.hpp"
#include "kr/input_sha256.hpp"

#include <algorithm>
#include <charconv>
#include <cmath>
#include <stdexcept>
#include <tuple>
#include <utility>

namespace kr {
namespace {

bool valid(Box box) {
    return !box.empty() && std::isfinite(box.x0) && std::isfinite(box.x1) &&
           std::isfinite(box.y0) && std::isfinite(box.y1);
}

Box span_box(Vec2 a, Vec2 b) {
    if (!std::isfinite(a.x) || !std::isfinite(a.y) || !std::isfinite(b.x) || !std::isfinite(b.y))
        return {};
    Box box;
    box.add(a);
    box.add(b);
    return box;
}

bool overlaps(Box a, Box b) {
    return valid(a) && a.x0 <= b.x1 && a.x1 >= b.x0 && a.y0 <= b.y1 && a.y1 >= b.y0;
}

bool cited(const ReviewCitation& source) {
    return !source.file.empty() && source.page > 0;
}

bool trusted(const WatchAdvisory& a, double minimum) {
    return (a.evidence == WatchEvidence::SolverVerified ||
            (a.evidence == WatchEvidence::DatasheetCited && cited(a.citation))) &&
           a.confidence >= minimum && a.confidence <= 1 && !a.rule.empty() && !a.object.empty() &&
           std::isfinite(a.location.x) && std::isfinite(a.location.y) &&
           (!a.improvement_ratio || (std::isfinite(*a.improvement_ratio) && *a.improvement_ratio > 0));
}

std::string number(double value) {
    if (!std::isfinite(value)) throw std::invalid_argument("Non-finite review measurement");
    char buffer[64];
    auto result = std::to_chars(buffer, buffer + sizeof buffer, value == 0 ? 0 : value,
                                std::chars_format::general);
    return {buffer, result.ptr};
}

std::string grid(Vec2 point) {
    return number(std::round(point.x / 50)) + "," + number(std::round(point.y / 50));
}

// Clip the segment against the open interior. Edge-following tracks and
// single-point corner contacts have no distance over the void.
bool clip_axis(double start, double delta, double low, double high, double& enter, double& leave) {
    if (delta == 0) return low < start && start < high;
    double a = (low - start) / delta, b = (high - start) / delta;
    if (a > b) std::swap(a, b);
    enter = std::max(enter, a);
    leave = std::min(leave, b);
    return enter < leave;
}

}  // namespace

HazardKey WatchAdvisory::fingerprint() const {
    return {rule, net, object, layer};
}

AiWatchController::AiWatchController(WatchPreferences preferences, PillMemory memory, std::string session)
    : preferences_(std::move(preferences)), memory_(std::move(memory)), session_(std::move(session)) {
    std::erase_if(memory_, [&](const auto& entry) {
        return entry.second.session && entry.second.session != session_;
    });
    const auto& p = preferences_;
    if (!(p.min_confidence >= 0 && p.min_confidence <= 1) ||
        !(p.decoupling_target_mm > 0 && p.hot_exclusion_mm >= 0 && p.clearance_warning_mm >= 0) ||
        !std::isfinite(p.decoupling_target_mm + p.hot_exclusion_mm + p.clearance_warning_mm))
        throw std::invalid_argument("Invalid Watch thresholds");
}

bool AiWatchController::set_dragging(bool dragging, std::uint64_t now_ms) {
    if (now_ms < edited_ms_ || dragging == dragging_) return false;
    dragging_ = dragging;
    edited_ms_ = now_ms;
    if (active_) active_->request_stop();
    active_.reset();
    return true;
}

bool AiWatchController::edit(std::uint64_t revision, std::uint64_t now_ms, Box dirty) {
    if ((latest_ && revision <= *latest_) || now_ms < edited_ms_ || !valid(dirty)) return false;
    if (active_) active_->request_stop();
    active_.reset();
    latest_ = revision;
    edited_ms_ = now_ms;
    dirty_.add(dirty);
    return true;
}

AiWatchController::Pass::Pass(std::uint64_t revision, Box dirty, std::stop_token stop,
                              WatchPreferences preferences)
    : revision_(revision), dirty_(dirty), stop_(std::move(stop)), preferences_(std::move(preferences)) {}

std::optional<AiWatchController::Pass> AiWatchController::begin_pass(std::uint64_t now_ms, bool immediate) {
    if (dragging_ || dirty_.empty() || active_ || now_ms < edited_ms_ ||
        (!immediate && now_ms - edited_ms_ < preferences_.debounce_ms))
        return {};
    return Pass(*latest_, dirty_, active_.emplace().get_token(), preferences_);
}

bool AiWatchController::Finding::operator<(const Finding& other) const {
    auto key = [](const Finding& f) {
        const auto& a = f.advisory;
        return std::tie(a.rule, a.object, a.net, a.layer, a.geometry_fingerprint,
                        a.location.x, a.location.y, a.note, a.critical, a.advisory_only,
                        a.evidence, a.confidence, a.citation.file, a.citation.page, a.improvement_ratio,
                        f.bounds.x0, f.bounds.y0, f.bounds.x1, f.bounds.y1);
    };
    return key(*this) < key(other);
}

void AiWatchController::Pass::limit_pills(std::size_t count) {
    limit_ = std::min(limit_, count);
}

void AiWatchController::Pass::submit(Box bounds, WatchAdvisory advisory) {
    if (cancelled() || !overlaps(bounds, dirty_) || !trusted(advisory, preferences_.min_confidence))
        return;
    if (advisory.geometry_fingerprint.empty()) advisory.geometry_fingerprint = grid(advisory.location);
    findings_.insert({bounds, std::move(advisory)});
}

void AiWatchController::Pass::decoupling(std::string capacitor, std::string vdd_pin, Vec2 cap, Vec2 pin) {
    const Box bounds = span_box(cap, pin);
    if (cancelled() || !overlaps(bounds, dirty_)) return;
    const double distance = norm(cap - pin) / 1000;
    const double target = preferences_.decoupling_target_mm;
    if (distance > target && std::isfinite(distance)) {
        submit(bounds, {"decoupling", capacitor, {}, "Distance to " + vdd_pin + " is " +
                        number(std::round(distance * 100) / 100) + " mm. Move within " + number(target) + " mm.",
                        cap, false, WatchEvidence::SolverVerified, 1, {}, distance / target,
                        {}, grid(cap) + "/" + grid(pin)});
    }
}

void AiWatchController::Pass::return_path(std::string net, Vec2 start, Vec2 end, Box ground_void,
                                          bool high_speed) {
    Box bounds = span_box(start, end);
    if (cancelled() || !high_speed || !valid(bounds) || !valid(ground_void)) return;
    bounds.add(ground_void);
    const Vec2 delta = end - start;
    double enter = 0, leave = 1;
    if (!overlaps(bounds, dirty_) || (delta.x == 0 && delta.y == 0) ||
        !clip_axis(start.x, delta.x, ground_void.x0, ground_void.x1, enter, leave) ||
        !clip_axis(start.y, delta.y, ground_void.y0, ground_void.y1, enter, leave)) return;
    submit(bounds, {"return-path", net, net, "Ground-plane split interrupts the return path.",
                    start + delta * enter, true, WatchEvidence::SolverVerified, 1, {}, {}, {},
                    grid(start + delta * enter) + "/" + grid(start + delta * leave)});
}

void AiWatchController::Pass::thermal(std::string hot, std::string sensitive, Vec2 source, Vec2 victim) {
    const Box bounds = span_box(source, victim);
    if (cancelled() || !overlaps(bounds, dirty_)) return;
    const double distance = norm(source - victim) / 1000;
    if (distance < preferences_.hot_exclusion_mm) {
        submit(bounds, {"thermal", sensitive, {}, "Only " + number(std::round(distance * 100) / 100) + " mm from " + hot +
                        ". Keep at least " + number(preferences_.hot_exclusion_mm) + " mm away.",
                        victim, false, WatchEvidence::SolverVerified, 1, {}, {}, {},
                        grid(source) + "/" + grid(victim)});
    }
}

void AiWatchController::Pass::clearance(std::string object, Vec2 at, double previous_mm,
                                       double current_mm, double required_mm) {
    const Box bounds = span_box(at, at);
    if (!cancelled() && overlaps(bounds, dirty_) && std::isfinite(previous_mm) &&
        previous_mm > current_mm && required_mm >= 0 && current_mm >= required_mm &&
        current_mm <= required_mm + preferences_.clearance_warning_mm) {
        submit(bounds, {"clearance", object, {}, "Clearance fell from " + number(previous_mm) +
                        " to " + number(current_mm) + " mm. Minimum " + number(required_mm) + " mm.",
                        at, false, WatchEvidence::SolverVerified, 1, {}, {}, {},
                        grid(at) + "/" + number(std::round(current_mm / 0.005))});
    }
}

bool AiWatchController::publish(Pass&& pass) {
    if (!active_ || pass.stop_ != active_->get_token()) return false;
    std::erase_if(findings_, [&](const Finding& f) { return overlaps(f.bounds, dirty_); });
    findings_.merge(pass.findings_);
    published_ = pass.revision_;
    limit_ = pass.limit_;
    // Rank once per publication. The ordered set breaks ties deterministically.
    ranked_.clear();
    for (const auto& f : findings_)
        if (f.advisory.confidence >= 0.9 && f.advisory.note.find_first_not_of(" \r\n\t") != std::string::npos)
            ranked_.push_back(f.advisory);
    std::stable_sort(ranked_.begin(), ranked_.end(), [](const auto& a, const auto& b) {
        return std::tuple(a.confidence, a.critical, !a.advisory_only, a.improvement_ratio) >
               std::tuple(b.confidence, b.critical, !b.advisory_only, b.improvement_ratio);
    });
    std::set<HazardKey> seen;
    std::erase_if(ranked_, [&](const auto& a) {
        const auto key = a.fingerprint();
        if (!seen.insert(key).second) return true;
        const auto muted = memory_.find(key);
        if (muted != memory_.end() && muted->second.geometry_fingerprint != a.geometry_fingerprint)
            memory_.erase(muted);
        return false;
    });
    std::erase_if(memory_, [&](const auto& entry) {
        const auto until = entry.second.until_revision;
        return until && *until <= published_;
    });
    dirty_ = {};
    active_.reset();
    return true;
}

void AiWatchController::mute(std::string rule, std::string object, std::optional<std::uint64_t> until_ms) {
    std::erase_if(mutes_, [&](const Mute& m) { return m.rule == rule && m.object == object; });
    mutes_.push_back({std::move(rule), std::move(object), until_ms});
}

bool AiWatchController::suppressed(const WatchAdvisory& a, std::uint64_t now_ms) const {
    const auto& disabled = preferences_.disabled_rules;
    return std::find(disabled.begin(), disabled.end(), a.rule) != disabled.end() ||
           std::any_of(mutes_.begin(), mutes_.end(), [&](const Mute& m) {
               return m.rule == a.rule && (m.object.empty() || m.object == a.object) &&
                      (!m.until || now_ms < *m.until);
           });
}

WatchReport AiWatchController::report(std::uint64_t now_ms) const {
    WatchReport result;
    result.revision = published_;
    result.badge.stale_revision = !dirty_.empty();
    for (const auto& f : findings_) {
        const auto& a = f.advisory;
        if (suppressed(a, now_ms)) {
            ++result.badge.suppressed_count;
        } else {
            result.advisories.push_back(a);
            if (a.critical) ++result.badge.critical_count;
            else ++result.badge.advisory_count;
        }
    }
    return result;
}

void AiWatchController::dismiss(const WatchAdvisory& pill) {
    snooze(pill);
}

void AiWatchController::snooze(const WatchAdvisory& pill, std::optional<std::uint64_t> until_revision,
                               bool this_session_only) {
    if (this_session_only && session_.empty())
        throw std::invalid_argument("Supply a session ID for a session snooze");
    memory_[pill.fingerprint()] = {pill.geometry_fingerprint, until_revision,
                                   this_session_only ? std::optional(session_) : std::nullopt};
}

void AiWatchController::clear_silence(const HazardKey& key) {
    memory_.erase(key);
}

std::vector<WatchAdvisory> AiWatchController::inline_pills(std::uint64_t now_ms) const {
    if (dragging_ || !dirty_.empty() || !limit_) return {};
    std::vector<WatchAdvisory> pills;
    for (const auto& a : ranked_) {
        if (suppressed(a, now_ms)) continue;
        const auto muted = memory_.find(a.fingerprint());
        if (muted != memory_.end() && muted->second.geometry_fingerprint == a.geometry_fingerprint &&
            (!muted->second.until_revision || published_ < *muted->second.until_revision)) continue;
        pills.push_back(a);
        if (pills.size() == limit_) break;
    }
    return pills;
}

namespace {

constexpr std::string_view hex = "0123456789abcdef";

// Reject malformed UTF-8 before signing. In particular, overlong encodings,
// surrogates and code points above U+10FFFF cannot appear in a JSON string.
void check_utf8(std::string_view text) {
    for (std::size_t i = 0; i < text.size();) {
        const unsigned char lead = text[i++];
        if (lead < 0x80) continue;
        const unsigned length = lead < 0xe0 ? 2 : lead < 0xf0 ? 3 : 4;
        if (lead < 0xc2 || lead > 0xf4 || text.size() - i < length - 1)
            throw std::invalid_argument("Invalid UTF-8 in review");
        const unsigned char second = text[i];
        if ((lead == 0xe0 && second < 0xa0) || (lead == 0xed && second >= 0xa0) ||
            (lead == 0xf0 && second < 0x90) || (lead == 0xf4 && second >= 0x90))
            throw std::invalid_argument("Invalid UTF-8 code point");
        for (unsigned k = 1; k < length; ++k)
            if ((text[i++] & 0xc0) != 0x80) throw std::invalid_argument("Invalid UTF-8 continuation");
    }
}

std::string quote(std::string_view text) {
    check_utf8(text);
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

// finding_text already escaped markup and flattened line breaks. Protect
// Markdown links, code spans, emphasis and table boundaries too.
std::string markdown_text(std::string_view safe_text) {
    std::string out;
    for (unsigned char c : safe_text) {
        if (std::string_view("\\|*_[]()~`").find(c) != std::string_view::npos)
            out += "&#" + std::to_string(c) + ";";
        else
            out += static_cast<char>(c);
    }
    return out;
}

struct Cell {
    std::string text;
    bool literal = false;
    Cell(std::string value, bool raw = false) : text(std::move(value)), literal(raw) {}
    auto operator<=>(const Cell&) const = default;
};
using Row = std::vector<Cell>;
using Rows = std::vector<Row>;

Cell count(std::uint64_t n) { return {std::to_string(n), true}; }
Cell measurement(double n) { return {number(n), true}; }
Cell flag(bool value) { return {value ? "true" : "false", true}; }

struct Documents {
    // The CSP pins the exact style block, including both line breaks at its boundaries.
    std::string html = R"(<!doctype html><html lang="en"><head><meta charset="utf-8">
<meta http-equiv="Content-Security-Policy" content="default-src 'none'; style-src 'sha256-LLLYFYx+0gum/pJwL6617Jgm9irYLz6yt3WrXCRYUV4='; base-uri 'none'; form-action 'none'">
<title>Hardware design review</title><style>
body{font:1rem/1.5 system-ui,sans-serif;margin:2rem auto;max-width:70rem;padding:0 1rem;overflow-wrap:anywhere}
h2{border-bottom:1px solid #456}article{margin:1em 0;break-inside:avoid}
article div{display:grid;grid-template-columns:minmax(7em,22%) 1fr;gap:1em}mark{justify-self:start}
footer{border-top:1px solid #456;padding:1em 0;font-family:monospace}
b{color:#345}mark{background:#def;color:#124;border-radius:.4em;padding:.15em .45em}
@media print{body{font-size:10pt;margin:0}h2{break-after:avoid}mark{border:1px solid}}
</style></head><body><h1>Hardware design review</h1>
)";
    std::string markdown = "# Hardware design review\n";
    std::string json = R"({"schema_version":1,"sections":{)";

    // Column names and section titles are fixed schema constants. The ledger
    // alone has semantic order. Every other collection is sorted as whole rows.
    void section(const std::string& key, const std::string& title,
                 const std::vector<std::string>& columns, Rows rows) {
        if (key != "ledger") std::sort(rows.begin(), rows.end());
        html += "<h2>" + title + "</h2>\n";
        markdown += "\n## " + title + "\n\n";
        if (json.back() != '{') json += ',';
        json += quote(key) + ":[";
        for (const auto& row : rows) {
            if (json.back() != '[') json += ',';
            json += '{';
            html += "<article>";
            markdown += "- ";
            bool first = true;
            for (std::size_t i = 0; i < columns.size(); ++i) {
                const auto& name = columns[i];
                const auto& cell = row.at(i);
                if (i) json += ',';
                json += quote(name) + ":" + (cell.literal ? cell.text : quote(cell.text));
                if (cell.text.empty() || (cell.literal && cell.text == "null")) continue;
                if (!first) markdown += " · ";
                first = false;
                auto label = name;
                std::replace(label.begin(), label.end(), '_', ' ');
                const auto value = finding_text(cell.text);
                html += "<div><b>" + label + "</b> " +
                        (name == "evidence" ? "<mark>" + value + "</mark>" : value) + "</div>";
                markdown += "**" + label + "** " + markdown_text(value);
            }
            json += '}';
            html += "</article>\n";
            markdown += '\n';
        }
        json += ']';
    }
};

std::string event_digest(const std::string& previous, const std::string& event) {
    return input_sha256(previous + "\n" + event);
}

Rows ledger_rows(const DesignReviewInput& input) {
    Rows rows;
    std::string previous(64, '0');
    for (const auto& entry : input.ledger) {
        if (entry.previous_sha256 != previous || event_digest(previous, entry.event) != entry.sha256)
            throw std::invalid_argument("Broken verification ledger");
        rows.push_back({entry.event, previous, entry.sha256});
        previous = entry.sha256;
    }
    return rows;
}

Rows delta_rows(const std::vector<ReviewDelta>& deltas) {
    Rows rows;
    for (const auto& d : deltas)
        rows.push_back({d.object, d.metric, d.unit, measurement(d.before), measurement(d.after),
                        measurement(d.after - d.before)});
    return rows;
}

Documents render(const DesignReviewInput& input) {
    auto digest = [](std::string_view sha) {
        return sha.size() == 64 && sha.find_first_not_of(hex) == std::string_view::npos;
    };
    if (input.board.empty() || !digest(input.revision_sha256) ||
        (!input.baseline_sha256.empty() && !digest(input.baseline_sha256)))
        throw std::invalid_argument("Missing board or invalid revision SHA-256");
    Documents docs;
    docs.section("board", "Board", {"name", "revision_sha256", "baseline_sha256", "notes"},
                 {{input.board, input.revision_sha256, input.baseline_sha256, input.notes}});
    Rows red;
    for (const auto& f : input.red_team) red.push_back({f.severity, f.object, f.net, f.note});
    docs.section("red_team", "Red team", {"severity", "object", "net", "note"}, std::move(red));

    const auto& badge = input.watch.badge;
    docs.section("watch_status", "Watch status",
                 {"revision", "stale_revision", "critical", "advisory", "suppressed"},
                 {{count(input.watch.revision), flag(badge.stale_revision), count(badge.critical_count),
                   count(badge.advisory_count), count(badge.suppressed_count)}});
    Rows watch;
    for (const auto& a : input.watch.advisories) {
        if (!trusted(a, 0)) throw std::invalid_argument("Unverified Watch finding");
        std::string evidence = a.evidence == WatchEvidence::SolverVerified ? "SolverVerified" : "DatasheetCited";
        watch.push_back({a.rule, a.object, a.net, a.note, measurement(a.location.x), measurement(a.location.y),
                         flag(a.critical), evidence, measurement(a.confidence), a.citation.file,
                         a.citation.page ? count(a.citation.page) : Cell("null", true),
                         a.improvement_ratio ? measurement(*a.improvement_ratio) : Cell("null", true)});
    }
    docs.section("watch", "Watch advisories",
                 {"rule", "object", "net", "note", "x_um", "y_um", "critical", "evidence",
                  "confidence", "file", "page", "improvement_ratio"}, std::move(watch));
    const std::vector<std::string> columns{"object", "metric", "unit", "before", "after", "delta"};
    docs.section("parasitic_deltas", "Parasitic changes", columns, delta_rows(input.parasitic_deltas));
    docs.section("thermal_deltas", "Thermal changes", columns, delta_rows(input.thermal_deltas));
    Rows checks;
    for (const auto& c : input.preflight) checks.push_back({c.name, c.detail, flag(c.passed)});
    docs.section("preflight", "Reliability preflight", {"name", "detail", "passed"}, std::move(checks));
    Rows citations;
    for (const auto& c : input.citations) {
        if (!cited(c)) throw std::invalid_argument("Missing datasheet file or page");
        citations.push_back({c.file, count(c.page)});
    }
    docs.section("citations", "Datasheet citations", {"file", "page"}, std::move(citations));
    docs.section("ledger", "Verification ledger", {"event", "previous_sha256", "sha256"}, ledger_rows(input));
    docs.json += '}';
    return docs;
}

std::string manifest(std::string_view html, std::string_view markdown, std::string_view json) {
    return R"({"schema_version":1,"html_sha256":")" + input_sha256(html) +
           R"(","markdown_sha256":")" + input_sha256(markdown) +
           R"(","json_sha256":")" + input_sha256(json) + "\"}";
}

struct Footers {
    std::string html, markdown, json;
};

Footers footers(const AiWatchReviewPack& pack) {
    std::string signature;
    if (pack.signature) {
        for (auto byte : *pack.signature) {
            signature += hex[byte >> 4];
            signature += hex[byte & 15];
        }
    }
    const std::string proof = pack.signature ? "Ed25519 " + signature : "Unsigned";
    return {"<footer>Manifest SHA-256 " + pack.manifest_sha256 + "<br>" + proof + "</footer></body></html>\n",
            "\n---\n\nManifest SHA-256 " + pack.manifest_sha256 + "\n\n" + proof + "\n",
            ",\"manifest\":" + pack.manifest + ",\"manifest_sha256\":" + quote(pack.manifest_sha256) +
            ",\"ed25519\":" + (pack.signature ? quote(signature) : "null") + "}\n"};
}

}  // namespace

void DesignReviewInput::append_event(std::string event) {
    const auto previous = ledger.empty() ? std::string(64, '0') : ledger.back().sha256;
    ledger.push_back({event, previous, event_digest(previous, event)});
}

AiWatchReviewPack export_design_review_pack(const DesignReviewInput& input, const ReviewSigner& sign) {
    auto docs = render(input);
    AiWatchReviewPack pack;
    pack.manifest = manifest(docs.html, docs.markdown, docs.json);
    pack.manifest_sha256 = input_sha256(pack.manifest);
    if (sign) pack.signature = sign(pack.manifest_sha256);
    auto footer = footers(pack);
    pack.html = std::move(docs.html) + footer.html;
    pack.markdown = std::move(docs.markdown) + footer.markdown;
    pack.json = std::move(docs.json) + footer.json;
    return pack;
}

bool verify_design_review_pack(const AiWatchReviewPack& pack, const ReviewVerifier& verify) {
    if (pack.signature.has_value() != static_cast<bool>(verify) ||
        input_sha256(pack.manifest) != pack.manifest_sha256) return false;
    const auto footer = footers(pack);
    auto body = [](std::string_view text, std::string_view suffix) {
        return text.substr(0, text.size() - suffix.size());
    };
    return pack.html.ends_with(footer.html) && pack.markdown.ends_with(footer.markdown) &&
           pack.json.ends_with(footer.json) &&
           manifest(body(pack.html, footer.html), body(pack.markdown, footer.markdown),
                    body(pack.json, footer.json)) == pack.manifest &&
           (!verify || verify(pack.manifest_sha256, *pack.signature));
}

}  // namespace kr
