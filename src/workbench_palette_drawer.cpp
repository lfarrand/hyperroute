// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#include "kr/workbench_palette_drawer.hpp"

#include <algorithm>
#include <charconv>
#include "kr/portable_from_chars.hpp"
#include <cmath>
#include <fstream>
#include <set>
#include <stdexcept>
#include <tuple>
#include <utility>

#include "kr/fab_price_tier.hpp"
#include "kr/fab_profile_audit.hpp"
#include "strict_json.hpp"

namespace kr::workbench {
namespace fs = std::filesystem;

std::string_view palette_shortcut(Platform platform) {
    return platform == Platform::MacOS ? "Cmd+K" : "Ctrl+K";
}

Palette::Palette(std::vector<Command> commands) : commands_(std::move(commands)) {
    search("");
}

bool Palette::open(Platform platform, char key, bool cmd, bool ctrl, bool shift, bool alt) {
    if ((key != 'k' && key != 'K') || shift || alt || cmd == ctrl || cmd != (platform == Platform::MacOS))
        return false;
    search("");
    return true;
}

void Palette::search(std::string_view query) {
    auto fold = [](char c) { return c >= 'A' && c <= 'Z' ? c + ('a' - 'A') : int(c); };
    using Hit = std::tuple<std::size_t, std::size_t, const Command*>;
    std::vector<Hit> hits;
    for (const auto& cmd : commands_) {
        const auto text = cmd.label + " " + cmd.id + " " + cmd.keywords;
        std::size_t pos = 0, first = 0, matched = 0;
        for (char c : query) {
            if (detail::is_ascii_space(c)) continue;
            while (pos < text.size() && fold(text[pos]) != fold(c)) ++pos;
            if (pos == text.size()) {
                pos = std::string::npos;
                break;
            }
            if (!matched) first = pos;
            ++matched;
            ++pos;
        }
        if (pos != std::string::npos) hits.emplace_back(pos - first - matched, first, &cmd);
    }
    // Fewest skipped bytes, then earliest match, then stable command identity.
    std::sort(hits.begin(), hits.end(), [](const Hit& a, const Hit& b) {
        auto key = [](const Hit& hit) {
            const auto& [gaps, start, c] = hit;
            return std::tie(gaps, start, c->target, c->id, c->label, c->keywords);
        };
        return key(a) < key(b);
    });
    matches_.clear();
    for (const auto& hit : hits) matches_.push_back(*std::get<2>(hit));
    cursor_ = 0;
}

void Palette::step(bool forward) {
    const auto n = matches_.size();
    if (n) cursor_ = (cursor_ + (forward ? 1 : n - 1)) % n;
}

std::optional<Command> Palette::enter() const {
    if (matches_.empty()) return std::nullopt;
    return matches_[cursor_];
}

bool BomGroup::matches(Chip chip) const {
    switch (chip) {
    case Chip::Issues: return issue || part.empty() || !stock || *stock < references.size();
    case Chip::Out: return stock == 0;
    case Chip::Unmatched: return part.empty();
    case Chip::Extended: return extended;
    default: return true;
    }
}

std::vector<BomGroup> group_bom(std::vector<BomPart> parts) {
    std::sort(parts.begin(), parts.end(), [](const auto& a, const auto& b) {
        return std::tie(a.part, a.reference) < std::tie(b.part, b.reference);
    });
    std::set<std::string> seen;
    std::vector<BomGroup> groups;
    for (const auto& p : parts) {
        if (p.reference.empty() || !seen.insert(p.reference).second)
            throw std::invalid_argument("Missing or duplicate BOM reference");
        if (groups.empty() || p.part.empty() || groups.back().part != p.part)
            groups.push_back({p.part, {}, p.stock, p.extended, p.issue});
        auto& g = groups.back();
        if (g.stock != p.stock || g.extended != p.extended)
            throw std::invalid_argument("Inconsistent supply data for " + p.part);
        g.issue |= p.issue;
        g.references.push_back(p.reference);
    }
    return groups;
}

void Drawer::select(Tab tab) {
    active = tab;
    collapsed = false;
}

void Drawer::append(Output line) {
    if (!capacity_) return;
    if (terminal_.size() == capacity_) terminal_.pop_front();
    terminal_.push_back(std::move(line));
}

std::size_t Drawer::count(Tab tab) const {
    std::size_t n = 0;
    switch (tab) {
    case Tab::BOM:
        for (const auto& g : bom) n += g.references.size();
        break;
    case Tab::Lifecycle: return lifecycle_alerts;
    case Tab::Checks:
        for (const auto& check : {drc, erc, audit})
            if (check && !check->stale(current)) n += check->count;
        break;
    case Tab::Terminal: return terminal_.size();
    case Tab::Fab: return fab_reviews;
    }
    return n;
}

Limits price_limits(const std::vector<FabTierLimit>& limits) {
    Limits out;
    for (const auto& l : limits) {
        if (l.minimum && l.unit == "um") {
            if (l.name == "plated_drill") out.via_hole = l.value;
            if (l.name == "trace_width") out.track_width = l.value;
            if (l.name == "silk_text_height") out.silk_text_height = l.value;
            if (l.name == "silk_line_width") out.silk_line_width = l.value;
        }
        if (!l.minimum && l.unit == "layers" && l.name == "layer_count") out.layers = l.value;
    }
    return out;
}

Limits capability_limits(const FabCapabilityProfile& profile, int copper_layers) {
    Limits out;
    if (profile.expected_copper_layers > 0) {
        out.layers = profile.expected_copper_layers;
        out.exact_layers = true;
        if (copper_layers != profile.expected_copper_layers) return out;
    }
    if (profile.limit_confirmed("min_track_width") && profile.min_track_width_um > 0)
        out.track_width = profile.min_track_width_um;
    if (profile.limit_confirmed("min_via_drill") && profile.has_ring_and_drill_limits(copper_layers) &&
        profile.min_via_drill_um > 0)
        out.via_hole = profile.min_via_drill_um;
    return out;
}

namespace {

// StrictJsonParser validates structure, keys and numbers first. Locate only
// direct members of a validated object so an unrelated value stays byte-exact.
std::size_t member(std::string_view text, std::size_t start, std::string_view name) {
    if (start == text.npos || text[start] != '{') return text.npos;
    int depth = 1;
    for (auto i = start + 1; depth; ++i) {
        if (text[i] == '{' || text[i] == '[') ++depth;
        if (text[i] == '}' || text[i] == ']') --depth;
        if (text[i] != '"') continue;
        const auto begin = ++i;
        while (text[i] != '"') {
            if (text[i] == '\\') ++i;
            ++i;
        }
        if (depth != 1 || text.substr(begin, i - begin) != name) continue;
        const auto colon = text.find_first_not_of(" \t\r\n", i + 1);
        if (text[colon] == ':') return text.find_first_not_of(" \t\r\n", colon + 1);
    }
    return text.npos;
}

// KiCad lengths have nanometre resolution. Do not round a profile floor down.
std::string millimetres(double um) {
    auto nm = static_cast<long long>(std::round(um * 1000));
    std::string digits = std::to_string(1000000 + nm % 1000000).substr(1);
    while (digits.size() > 1 && digits.back() == '0') digits.pop_back();
    return std::to_string(nm / 1000000) + "." + digits;
}

struct Field {
    Rule rule;
    std::optional<double> value;
    std::size_t offset = 0;
    std::string original = {};
};

Field project_field(std::string_view text, std::size_t rules, Rule rule, std::string_view key) {
    const auto start = member(text, rules, key);
    if (start == text.npos) return {rule, std::nullopt};
    double mm = 0;
    const auto [end, ec] = kr::from_chars_double(text.data() + start, text.data() + text.size(), mm);
    if (ec != std::errc{} || mm < 0) return {rule, std::nullopt};
    return {rule, mm * 1000, start, std::string(text.data() + start, end)};
}

constexpr std::string_view silk_name = "HyperRoute silk line width";
constexpr std::string_view condition =
    "A.Type == 'Graphic' && (A.Layer == 'F.SilkS' || A.Layer == 'B.SilkS')";
constexpr std::string_view prefix = "A.Line_Width >= ";

// Change only an assertion of our exact form. KiCad's silk_line_width
// drawing default is not a DRC limit. Never repurpose text thickness.
Field silk_field(std::string_view text) {
    const auto forms = parse_kicad_sexpr_list(text);
    if (!forms.empty() && (forms.front().head() != "version" || forms.front().atom_at(1) != "1"))
        throw std::invalid_argument("Unsupported KiCad custom rule version");
    Field field{Rule::SilkLineWidth, std::nullopt, text.size()};
    for (std::size_t i = 1; i < forms.size(); ++i) {
        const auto& rule = forms[i];
        if (rule.head() != "rule") throw std::invalid_argument("Expected a KiCad rule");
        if (rule.atom_at(1) != silk_name) continue;
        const auto* when = rule.find("condition");
        const auto* constraint = rule.find("constraint");
        if (field.value || rule.size() != 4 || !when || when->size() != 2 || when->atom_at(1) != condition ||
            !constraint || constraint->size() != 3 || constraint->atom_at(1) != "assertion")
            throw std::invalid_argument("Ambiguous silk line rule");
        const auto& expr = constraint->atom_at(2);
        double mm = 0;
        if (!expr.starts_with(prefix) || !expr.ends_with("mm"))
            throw std::invalid_argument("Unknown silk line expression");
        const auto* end = expr.data() + expr.size() - 2;
        const auto result = kr::from_chars_double(expr.data() + prefix.size(), end, mm);
        if (result.ec != std::errc{} || result.ptr != end || !std::isfinite(mm) || mm < 0)
            throw std::invalid_argument("Invalid silk line width");
        const auto& atom = constraint->items[2];
        field = {Rule::SilkLineWidth, mm * 1000, atom.byte_start,
                 std::string(text.substr(atom.byte_start, atom.byte_end - atom.byte_start))};
    }
    return field;
}

std::string silk_change(std::string_view text, bool existing, const std::string& mm) {
    const auto expr = "\"" + std::string(prefix) + mm + "mm\"";
    if (existing) return expr;
    const std::string nl = text.find("\r\n") == text.npos ? "\n" : "\r\n";
    std::string add = text.empty() || text.back() == '\n' ? "" : nl;
    if (parse_kicad_sexpr_list(text).empty()) add += "(version 1)" + nl;
    return add + "(rule \"" + std::string(silk_name) + "\"" + nl +
           "  (condition \"" + std::string(condition) + "\")" + nl +
           "  (constraint assertion " + expr + "))" + nl;
}

Comparison compare(const Field& f, const Limits& limits) {
    const std::array values{limits.via_hole, limits.track_width, limits.silk_text_height,
                            limits.silk_line_width, limits.layers};
    const auto target = values[static_cast<std::size_t>(f.rule)];
    if (!target || !std::isfinite(*target) || *target <= 0) return {std::nullopt, Verdict::Unsupported};
    if (f.rule == Rule::Layers) {
        if (!f.value || std::trunc(*target) != *target) return {target, Verdict::Unsupported};
        const bool mismatch = limits.exact_layers ? *target != *f.value : *f.value > *target;
        return {target, mismatch ? Verdict::LayerMismatch : Verdict::Meets};
    }
    if ((!f.value && f.rule != Rule::SilkLineWidth) || *target > 1e6 ||
        std::round(*target * 1000) / 1000 != *target)
        return {target, Verdict::Unsupported};
    if (!f.value || *f.value < *target - 1e-9) return {target, Verdict::Tighten};
    return {target, *f.value > *target + 1e-9 ? Verdict::Stricter : Verdict::Meets};
}

}  // namespace

Review::Review(fs::path project, int copper_layers, const Profile& profile,
               Tier tier, const std::vector<Rule>& selected)
    : project_(fs::absolute(project)), custom_(project_), single_(selected.size() == 1) {
    if (profile.id.empty() || project_.extension() != ".kicad_pro")
        throw std::invalid_argument("Select a fabrication profile and a KiCad project");
    custom_.replace_extension(".kicad_dru");
    before_ = read();
    after_ = before_;
    const auto& text = before_.project;
    detail::JsonValue json;
    std::string error;
    if (!detail::StrictJsonParser(text).parse(json, error)) throw std::invalid_argument(error);
    const auto board = member(text, text.find_first_not_of(" \t\r\n"), "board");
    const auto rules = member(text, member(text, board, "design_settings"), "rules");
    const std::string_view dru = before_.custom ? std::string_view(*before_.custom) : std::string_view{};
    const std::array fields{
        project_field(text, rules, Rule::ViaHole, "min_through_hole_diameter"),
        project_field(text, rules, Rule::TrackWidth, "min_track_width"),
        project_field(text, rules, Rule::SilkTextHeight, "min_text_height"),
        silk_field(dru),
        Field{Rule::Layers, copper_layers > 0 ? std::optional<double>(copper_layers) : std::nullopt}};
    for (const auto& f : fields) {
        auto& row = rows_[static_cast<std::size_t>(f.rule)];
        row = {f.rule, f.value, compare(f, profile.base), compare(f, profile.higher)};
        const auto& choice = tier == Tier::Base ? row.base : row.higher;
        if (choice.verdict != Verdict::Tighten ||
            std::find(selected.begin(), selected.end(), f.rule) == selected.end()) continue;
        const auto mm = millimetres(*choice.limit);
        const bool custom = f.rule == Rule::SilkLineWidth;
        changes_.push_back({f.rule, custom, f.offset, f.original,
                            custom ? silk_change(dru, f.value.has_value(), mm) : mm});
    }
    // Apply from high offsets down. Every offset refers to the reviewed input.
    std::sort(changes_.begin(), changes_.end(), [](const Change& a, const Change& b) {
        return std::tie(a.offset, a.custom) > std::tie(b.offset, b.custom);
    });
    for (const auto& c : changes_) {
        if (c.custom && !after_.custom) after_.custom.emplace();
        auto& file = c.custom ? *after_.custom : after_.project;
        file.replace(c.offset, c.before.size(), c.after);
    }
}

namespace {

std::string read_file(const fs::path& path) {
    if (!fs::is_regular_file(fs::symlink_status(path)))
        throw std::runtime_error("Expected a regular KiCad file: " + path.string());
    std::ifstream in;
    in.exceptions(std::ios::failbit | std::ios::badbit);
    in.open(path, std::ios::binary | std::ios::ate);
    std::string bytes(static_cast<std::size_t>(in.tellg()), '\0');
    in.seekg(0);
    in.read(bytes.data(), static_cast<std::streamsize>(bytes.size()));
    return bytes;
}

void stage(const fs::path& file, const std::string& bytes, const fs::path& original) {
    std::ofstream out;
    out.exceptions(std::ios::failbit | std::ios::badbit);
    out.open(file, std::ios::binary);
    out.write(bytes.data(), static_cast<std::streamsize>(bytes.size()));
    out.close();
    if (fs::exists(original)) fs::permissions(file, fs::status(original).permissions());
}

}  // namespace

Files Review::read() const {
    Files files{read_file(project_), std::nullopt};
    if (fs::exists(fs::symlink_status(custom_))) files.custom = read_file(custom_);
    return files;
}

void Review::commit(Replace replace) {
    const auto& from = written_ ? after_ : before_;
    const auto& to = written_ ? before_ : after_;
    if (!replace) replace = [](const auto& src, const auto& dst) { fs::rename(src, dst); };
    auto dir = project_;
    dir += ".hyperroute-edit";
    const auto backup = dir / "original";
    const auto project = dir / "project";
    const auto custom = dir / "custom";
    const bool pro = from.project != to.project;
    const bool dru = from.custom != to.custom;
    bool restore = false;
    if (!fs::create_directory(dir)) throw std::runtime_error("A project edit is in progress");
    try {
        if (pro) {
            stage(project, to.project, project_);
            if (dru) stage(backup, from.project, project_);
        }
        if (dru && to.custom) stage(custom, *to.custom, custom_);
        if (read() != from) throw std::runtime_error("KiCad files changed since review");
        if (pro) {
            replace(project, project_);
            restore = dru;
        }
        if (dru) {
            if (to.custom) replace(custom, custom_);
            else fs::rename(custom_, custom);  // undo creation of a new rule file
        }
    } catch (...) {
        // If restoration itself fails, keep the original bytes for recovery.
        if (restore) fs::rename(backup, project_);
        fs::remove_all(dir);
        throw;
    }
    // A cleanup error after both replacements must not lose the undo state.
    written_ = !written_;
    fs::remove_all(dir);
}

bool Review::apply() {
    if (!single_) throw std::logic_error("Apply needs one reviewed rule");
    return write();
}

bool Review::write(Replace replace) {
    if (written_ || changes_.empty()) {
        if (read() != after_) throw std::runtime_error("KiCad files changed since review");
        return false;
    }
    commit(replace);
    return true;
}

bool Review::undo(Replace replace) {
    if (!written_) return false;
    commit(replace);
    return true;
}

}  // namespace kr::workbench
