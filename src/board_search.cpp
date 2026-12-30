// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#include "kr/board_search.hpp"

#include "kr/dru_rules.hpp"

#include <algorithm>
#include <array>
#include <cctype>
#include <charconv>
#include "kr/portable_from_chars.hpp"
#include <cmath>
#include <cstdio>
#include <limits>
#include <map>
#include <unordered_map>
#include <utility>

namespace kr {
namespace {

constexpr double kCoordEpsilonUm = 1e-6;
constexpr std::size_t kCancelCheckStride = 256;

std::string_view trim_view(std::string_view s) {
    while (!s.empty() && std::isspace(static_cast<unsigned char>(s.front()))) {
        s.remove_prefix(1);
    }
    while (!s.empty() && std::isspace(static_cast<unsigned char>(s.back()))) {
        s.remove_suffix(1);
    }
    return s;
}

std::string ascii_lower(std::string_view s) {
    std::string out;
    out.reserve(s.size());
    for (unsigned char c : s) {
        out.push_back(static_cast<char>(std::tolower(c)));
    }
    return out;
}

bool is_word_boundary_char(char c) {
    return c == ' ' || c == '\t' || c == '.' || c == '_' || c == '-' || c == '/' || c == ':' || c == ',';
}

std::string format_trimmed_double(double value, int decimals) {
    if (!std::isfinite(value)) return {};
    if (std::abs(value) < 0.5e-6) value = 0.0;
    char buf[64];
    const int n = std::snprintf(buf, sizeof(buf), "%.*f", decimals, value);
    if (n <= 0 || static_cast<std::size_t>(n) >= sizeof(buf)) return {};
    std::string out(buf, static_cast<std::size_t>(n));
    if (out.find('.') != std::string::npos) {
        while (!out.empty() && out.back() == '0') out.pop_back();
        if (!out.empty() && out.back() == '.') out.pop_back();
    }
    if (out == "-0") out = "0";
    return out;
}

std::string format_coord_text_lower(Vec2 pos_um) {
    const double x_mm = pos_um.x / kBoardSearchUmPerMm;
    const double y_mm = pos_um.y / kBoardSearchUmPerMm;
    const double x_mil = pos_um.x / kBoardSearchUmPerMil;
    const double y_mil = pos_um.y / kBoardSearchUmPerMil;

    std::string out;
    out.reserve(96);
    out += format_trimmed_double(x_mm, 3);
    out += "mm ";
    out += format_trimmed_double(y_mm, 3);
    out += "mm ";
    out += format_trimmed_double(x_mil, 2);
    out += "mil ";
    out += format_trimmed_double(y_mil, 2);
    out += "mil ";
    out += format_trimmed_double(pos_um.x, 1);
    out += "um ";
    out += format_trimmed_double(pos_um.y, 1);
    out += "um";
    return ascii_lower(out);
}

std::string format_length_summary(double um) {
    std::string out = format_trimmed_double(um / kBoardSearchUmPerMm, 4) + "mm (" +
                      format_trimmed_double(um / kBoardSearchUmPerMil, 2) + "mil, " +
                      format_trimmed_double(um, 1) + "um)";
    return out;
}

std::optional<BoardLengthUnit> parse_unit_suffix(std::string_view raw) {
    const std::string u = ascii_lower(trim_view(raw));
    if (u == "mm") return BoardLengthUnit::Millimetres;
    if (u == "mil" || u == "mils") return BoardLengthUnit::Mils;
    if (u == "um" || u == "\xc2\xb5m") return BoardLengthUnit::Micrometres;
    return std::nullopt;
}

double unit_scale_um(BoardLengthUnit unit) {
    switch (unit) {
        case BoardLengthUnit::Millimetres: return kBoardSearchUmPerMm;
        case BoardLengthUnit::Mils: return kBoardSearchUmPerMil;
        case BoardLengthUnit::Micrometres: return 1.0;
    }
    return kBoardSearchUmPerMm;
}

struct ParsedLengthParts {
    double raw_number = 0.0;
    std::optional<BoardLengthUnit> explicit_unit;
};

std::optional<ParsedLengthParts> parse_length_parts(std::string_view text) {
    text = trim_view(text);
    if (text.empty()) return std::nullopt;

    std::size_t idx = 0;
    if (text[idx] == '+' || text[idx] == '-') {
        ++idx;
    }
    const std::size_t digits_start = idx;
    bool has_digit = false;
    bool has_dot = false;
    while (idx < text.size()) {
        const unsigned char ch = static_cast<unsigned char>(text[idx]);
        if (std::isdigit(ch)) {
            has_digit = true;
            ++idx;
        } else if (ch == '.' && !has_dot) {
            has_dot = true;
            ++idx;
        } else {
            break;
        }
    }
    if (!has_digit || idx == digits_start) return std::nullopt;

    std::string_view num_view = text.substr(0, idx);
    if (!num_view.empty() && num_view.front() == '+') {
        num_view.remove_prefix(1);
    }
    double val = 0.0;
    const auto res = kr::from_chars_double(num_view.data(), num_view.data() + num_view.size(),
                                     val, std::chars_format::fixed);
    if (res.ec != std::errc{} || res.ptr != num_view.data() + num_view.size() || !std::isfinite(val)) {
        return std::nullopt;
    }

    const std::string_view suffix = trim_view(text.substr(idx));
    std::optional<BoardLengthUnit> unit;
    if (!suffix.empty()) {
        unit = parse_unit_suffix(suffix);
        if (!unit) return std::nullopt;
    }
    return ParsedLengthParts{val, unit};
}

void merge_range(std::optional<BoardCoordRange>& target, const BoardCoordRange& added) {
    if (added.empty()) return;
    if (!target) {
        target = added;
        return;
    }
    if (added.min_x_um) {
        target->min_x_um = target->min_x_um ? std::max(*target->min_x_um, *added.min_x_um) : *added.min_x_um;
    }
    if (added.max_x_um) {
        target->max_x_um = target->max_x_um ? std::min(*target->max_x_um, *added.max_x_um) : *added.max_x_um;
    }
    if (added.min_y_um) {
        target->min_y_um = target->min_y_um ? std::max(*target->min_y_um, *added.min_y_um) : *added.min_y_um;
    }
    if (added.max_y_um) {
        target->max_y_um = target->max_y_um ? std::min(*target->max_y_um, *added.max_y_um) : *added.max_y_um;
    }
}

std::vector<std::string> tokenize_query_text(std::string_view text) {
    std::vector<std::string> raw;
    std::size_t i = 0;
    while (i < text.size()) {
        while (i < text.size() && std::isspace(static_cast<unsigned char>(text[i]))) ++i;
        if (i >= text.size()) break;

        std::string tok;
        bool in_quote = false;
        while (i < text.size()) {
            const char c = text[i];
            if (c == '"') {
                in_quote = !in_quote;
                ++i;
                continue;
            }
            if (!in_quote && std::isspace(static_cast<unsigned char>(c))) {
                break;
            }
            tok.push_back(c);
            ++i;
        }
        if (!tok.empty()) raw.push_back(std::move(tok));
    }

    // Join tokens split after a comma so inputs such as "10mm, 20mm" or "@10, 20, 2mm" stay intact.
    std::vector<std::string> merged;
    merged.reserve(raw.size());
    for (std::size_t k = 0; k < raw.size(); ++k) {
        if (!merged.empty() && merged.back().back() == ',') {
            merged.back() += raw[k];
        } else if (!merged.empty() && raw[k].front() == ',') {
            merged.back() += raw[k];
        } else {
            merged.push_back(std::move(raw[k]));
        }
    }
    return merged;
}

std::vector<std::string> expand_rule_layers(std::string_view clause,
                                            const std::vector<std::string>& copper_layers) {
    const std::string_view trimmed = trim_view(clause);
    if (trimmed.empty()) return {};
    std::vector<std::string> out;
    if (!copper_layers.empty()) {
        const std::uint64_t mask = dru_layer_mask(trimmed, copper_layers);
        for (std::size_t i = 0; i < copper_layers.size() && i < 64; ++i) {
            if ((mask & (static_cast<std::uint64_t>(1u) << i)) != 0) {
                out.push_back(copper_layers[i]);
            }
        }
    }
    if (out.empty() && trimmed != "*" && trimmed != "*.Cu") {
        out.emplace_back(trimmed);
    }
    std::sort(out.begin(), out.end());
    out.erase(std::unique(out.begin(), out.end()), out.end());
    return out;
}

void sort_dedupe_strings(std::vector<std::string>& values) {
    values.erase(std::remove_if(values.begin(), values.end(),
                                [](const std::string& s) { return s.empty(); }),
                 values.end());
    std::sort(values.begin(), values.end());
    values.erase(std::unique(values.begin(), values.end()), values.end());
}

std::uint16_t pack_bigram(unsigned char a, unsigned char b) {
    return static_cast<std::uint16_t>((static_cast<std::uint16_t>(a) << 8u) | b);
}

std::uint32_t pack_trigram(unsigned char a, unsigned char b, unsigned char c) {
    return (static_cast<std::uint32_t>(a) << 16u) |
           (static_cast<std::uint32_t>(b) << 8u) |
           static_cast<std::uint32_t>(c);
}

int score_field_match(std::string_view haystack, std::string_view needle) {
    if (haystack.empty() || needle.empty()) return 0;
    const std::size_t pos = haystack.find(needle);
    if (pos == std::string_view::npos) return 0;
    if (pos == 0 && haystack.size() == needle.size()) return 120;
    if (pos == 0) return 80;
    if (is_word_boundary_char(haystack[pos - 1])) return 55;
    return 30;
}

struct ItemSearchCache {
    std::string label_lower;
    std::string detail_lower;
    std::string reference_lower;
    std::string value_lower;
    std::string mpn_lower;
    std::string footprint_lower;
    std::string pin_number_lower;
    std::string pin_function_lower;
    std::string pin_type_lower;
    std::string net_name_lower;
    std::vector<std::string> nets_lower;
    std::vector<std::string> layers_lower;
    std::string rule_kind_lower;
    std::string rule_severity_lower;
    std::string rule_condition_lower;
    std::string finding_code_lower;
    std::string finding_check_lower;
    std::string finding_severity_lower;
    std::string finding_other_lower;
    std::string finding_message_lower;
    std::string coord_lower;
};

struct SpatialEntry {
    double x0 = 0.0;
    double x1 = 0.0;
    double y0 = 0.0;
    double y1 = 0.0;
    double prefix_max_x1 = 0.0;
    std::uint32_t item_id = 0;
};

int proximity_bonus(const Box& bbox, const BoardCoordPointQuery& pq, bool& matched) {
    matched = false;
    if (!std::isfinite(pq.radius_um) || pq.radius_um < 0.0) return 0;
    const double dx = std::max({bbox.x0 - pq.target_um.x, 0.0, pq.target_um.x - bbox.x1});
    const double dy = std::max({bbox.y0 - pq.target_um.y, 0.0, pq.target_um.y - bbox.y1});
    const double dist_sq = dx * dx + dy * dy;
    const double r = pq.radius_um + kCoordEpsilonUm;
    const double r_sq = r * r;
    if (dist_sq > r_sq) return 0;

    matched = true;
    if (dist_sq <= kCoordEpsilonUm * kCoordEpsilonUm) return 100;
    if (dist_sq * 16.0 <= r_sq) return 80;
    if (dist_sq * 4.0 <= r_sq) return 60;
    if (dist_sq * 16.0 <= r_sq * 9.0) return 40;
    return 20;
}

bool range_matches_box(const Box& bbox, const BoardCoordRange& range) {
    if (range.is_contradictory()) return false;
    if (range.min_x_um && bbox.x1 + kCoordEpsilonUm < *range.min_x_um) return false;
    if (range.max_x_um && bbox.x0 - kCoordEpsilonUm > *range.max_x_um) return false;
    if (range.min_y_um && bbox.y1 + kCoordEpsilonUm < *range.min_y_um) return false;
    if (range.max_y_um && bbox.y0 - kCoordEpsilonUm > *range.max_y_um) return false;
    return true;
}

bool layer_filters_match(const ItemSearchCache& cache, const std::vector<std::string>& filters) {
    for (const auto& f : filters) {
        bool ok = false;
        for (const auto& layer : cache.layers_lower) {
            if (layer.find(f) != std::string::npos) {
                ok = true;
                break;
            }
        }
        if (!ok) return false;
    }
    return true;
}

bool net_filters_match(const ItemSearchCache& cache, const std::vector<std::string>& filters) {
    for (const auto& f : filters) {
        bool ok = false;
        for (const auto& net : cache.nets_lower) {
            if (net.find(f) != std::string::npos) {
                ok = true;
                break;
            }
        }
        if (!ok) return false;
    }
    return true;
}

struct FieldScore {
    int score = 0;
    BoardSearchCategory category = BoardSearchCategory::Part;
};

FieldScore score_term_on_category(const BoardSearchItem& item,
                                  const ItemSearchCache& cache,
                                  BoardSearchCategory category,
                                  std::string_view term) {
    FieldScore best{0, category};
    const auto consider = [&](std::string_view field, int weight, BoardSearchCategory cat) {
        const int base = score_field_match(field, term);
        if (base <= 0) return;
        const int total = base + weight;
        if (total > best.score) {
            best.score = total;
            best.category = cat;
        }
    };

    switch (category) {
        case BoardSearchCategory::Part:
            if (item.kind == BoardObjectKind::Part) {
                consider(cache.reference_lower, 20, BoardSearchCategory::Reference);
                consider(cache.mpn_lower, 15, BoardSearchCategory::Mpn);
                consider(cache.value_lower, 10, BoardSearchCategory::Value);
                consider(cache.footprint_lower, 10, BoardSearchCategory::Footprint);
            }
            break;
        case BoardSearchCategory::Reference:
            if (item.kind == BoardObjectKind::Part) {
                consider(cache.reference_lower, 20, BoardSearchCategory::Reference);
            }
            break;
        case BoardSearchCategory::Value:
            if (item.kind == BoardObjectKind::Part) {
                consider(cache.value_lower, 10, BoardSearchCategory::Value);
            }
            break;
        case BoardSearchCategory::Mpn:
            if (item.kind == BoardObjectKind::Part) {
                consider(cache.mpn_lower, 15, BoardSearchCategory::Mpn);
            }
            break;
        case BoardSearchCategory::Footprint:
            if (item.kind == BoardObjectKind::Part) {
                consider(cache.footprint_lower, 10, BoardSearchCategory::Footprint);
            }
            break;
        case BoardSearchCategory::Net:
            if (item.kind == BoardObjectKind::Net) {
                consider(cache.net_name_lower, 20, BoardSearchCategory::Net);
                consider(cache.label_lower, 15, BoardSearchCategory::Net);
            }
            break;
        case BoardSearchCategory::Pin:
            if (item.kind == BoardObjectKind::Pin) {
                consider(cache.label_lower, 20, BoardSearchCategory::Pin);
                consider(cache.reference_lower, 15, BoardSearchCategory::Pin);
                consider(cache.pin_number_lower, 15, BoardSearchCategory::Pin);
                consider(cache.pin_function_lower, 15, BoardSearchCategory::Pin);
                consider(cache.pin_type_lower, 10, BoardSearchCategory::Pin);
                consider(cache.net_name_lower, 10, BoardSearchCategory::Pin);
            }
            break;
        case BoardSearchCategory::Rule:
            if (item.kind == BoardObjectKind::Rule) {
                consider(cache.label_lower, 15, BoardSearchCategory::Rule);
                consider(cache.rule_kind_lower, 10, BoardSearchCategory::Rule);
                consider(cache.rule_severity_lower, 8, BoardSearchCategory::Rule);
                consider(cache.rule_condition_lower, 8, BoardSearchCategory::Rule);
                consider(cache.detail_lower, 5, BoardSearchCategory::Rule);
                consider(cache.net_name_lower, 5, BoardSearchCategory::Rule);
            }
            break;
        case BoardSearchCategory::Coordinate:
            if (item.has_position) {
                consider(cache.coord_lower, 5, BoardSearchCategory::Coordinate);
            }
            break;
        case BoardSearchCategory::AuditResult:
            if (item.kind == BoardObjectKind::AuditResult) {
                consider(cache.finding_code_lower, 15, BoardSearchCategory::AuditResult);
                consider(cache.label_lower, 15, BoardSearchCategory::AuditResult);
                consider(cache.finding_check_lower, 12, BoardSearchCategory::AuditResult);
                consider(cache.finding_severity_lower, 10, BoardSearchCategory::AuditResult);
                consider(cache.reference_lower, 10, BoardSearchCategory::AuditResult);
                consider(cache.pin_number_lower, 8, BoardSearchCategory::AuditResult);
                consider(cache.net_name_lower, 8, BoardSearchCategory::AuditResult);
                consider(cache.finding_other_lower, 6, BoardSearchCategory::AuditResult);
                consider(cache.detail_lower, 5, BoardSearchCategory::AuditResult);
                consider(cache.finding_message_lower, 5, BoardSearchCategory::AuditResult);
            }
            break;
    }
    return best;
}

BoardSearchCategoryMask item_category_mask(const BoardSearchItem& item) {
    BoardSearchCategoryMask mask = 0;
    switch (item.kind) {
        case BoardObjectKind::Part:
            mask |= board_search_category_bit(BoardSearchCategory::Part);
            if (!item.reference.empty()) mask |= board_search_category_bit(BoardSearchCategory::Reference);
            if (!item.value.empty()) mask |= board_search_category_bit(BoardSearchCategory::Value);
            if (!item.mpn.empty()) mask |= board_search_category_bit(BoardSearchCategory::Mpn);
            if (!item.footprint.empty()) mask |= board_search_category_bit(BoardSearchCategory::Footprint);
            break;
        case BoardObjectKind::Pin:
            mask |= board_search_category_bit(BoardSearchCategory::Pin);
            break;
        case BoardObjectKind::Net:
            mask |= board_search_category_bit(BoardSearchCategory::Net);
            break;
        case BoardObjectKind::Rule:
            mask |= board_search_category_bit(BoardSearchCategory::Rule);
            break;
        case BoardObjectKind::AuditResult:
            mask |= board_search_category_bit(BoardSearchCategory::AuditResult);
            break;
    }
    if (item.has_position) {
        mask |= board_search_category_bit(BoardSearchCategory::Coordinate);
    }
    return mask;
}

BoardSearchCategory default_matched_category(const BoardSearchItem& item,
                                             BoardSearchCategoryMask active_mask) {
    if (item.kind == BoardObjectKind::Part) {
        if ((active_mask & board_search_category_bit(BoardSearchCategory::Part)) != 0) {
            return BoardSearchCategory::Part;
        }
        if ((active_mask & board_search_category_bit(BoardSearchCategory::Reference)) != 0) {
            return BoardSearchCategory::Reference;
        }
        if ((active_mask & board_search_category_bit(BoardSearchCategory::Mpn)) != 0) {
            return BoardSearchCategory::Mpn;
        }
        if ((active_mask & board_search_category_bit(BoardSearchCategory::Value)) != 0) {
            return BoardSearchCategory::Value;
        }
        if ((active_mask & board_search_category_bit(BoardSearchCategory::Footprint)) != 0) {
            return BoardSearchCategory::Footprint;
        }
        return BoardSearchCategory::Coordinate;
    }
    if (item.kind == BoardObjectKind::Pin &&
        (active_mask & board_search_category_bit(BoardSearchCategory::Pin)) != 0) {
        return BoardSearchCategory::Pin;
    }
    if (item.kind == BoardObjectKind::Net &&
        (active_mask & board_search_category_bit(BoardSearchCategory::Net)) != 0) {
        return BoardSearchCategory::Net;
    }
    if (item.kind == BoardObjectKind::Rule &&
        (active_mask & board_search_category_bit(BoardSearchCategory::Rule)) != 0) {
        return BoardSearchCategory::Rule;
    }
    if (item.kind == BoardObjectKind::AuditResult &&
        (active_mask & board_search_category_bit(BoardSearchCategory::AuditResult)) != 0) {
        return BoardSearchCategory::AuditResult;
    }
    return BoardSearchCategory::Coordinate;
}

BoardSelectionTarget make_target(std::uint64_t revision_id, const BoardSearchItem& item) {
    BoardSelectionTarget target;
    target.revision_id = revision_id;
    target.kind = item.kind;
    target.object_key = item.object_key;
    target.primary_index = item.primary_index;
    target.secondary_index = item.secondary_index;
    target.finding_number = item.finding_number;
    target.finding_member = item.finding_member;
    target.uuid = item.uuid;
    target.byte_start = item.byte_start;
    target.has_position = item.has_position;
    target.position_um = item.position_um;
    target.bbox_um = item.bbox_um;
    return target;
}

bool evaluate_item(std::uint64_t revision_id,
                   const BoardSearchItem& item,
                   const ItemSearchCache& cache,
                   const BoardSearchParsedQuery& parsed,
                   BoardSearchHit& out_hit) {
    const BoardSearchCategoryMask active_mask = item_category_mask(item) & parsed.categories;
    if (active_mask == 0) return false;

    if (!parsed.layer_filters.empty() && !layer_filters_match(cache, parsed.layer_filters)) {
        return false;
    }
    if (!parsed.net_filters.empty() && !net_filters_match(cache, parsed.net_filters)) {
        return false;
    }

    int total_score = 0;
    BoardSearchCategory best_cat = default_matched_category(item, active_mask);
    int best_field_score = -1;

    if (parsed.coord_range) {
        if (!item.has_position || !range_matches_box(item.bbox_um, *parsed.coord_range)) {
            return false;
        }
        total_score += 10;
    }

    if (parsed.coord_point) {
        if (!item.has_position) return false;
        bool matched = false;
        const int bonus = proximity_bonus(item.bbox_um, *parsed.coord_point, matched);
        if (!matched) return false;
        total_score += bonus;
        if (parsed.text_terms.empty() && parsed.field_terms.empty() &&
            active_mask == board_search_category_bit(BoardSearchCategory::Coordinate)) {
            best_cat = BoardSearchCategory::Coordinate;
        }
    }

    for (const auto& ft : parsed.field_terms) {
        const BoardSearchCategoryMask bit = board_search_category_bit(ft.field);
        if ((active_mask & bit) == 0) return false;
        const FieldScore fs = score_term_on_category(item, cache, ft.field, ft.term);
        if (fs.score <= 0) return false;
        total_score += fs.score;
        if (fs.score > best_field_score) {
            best_field_score = fs.score;
            best_cat = fs.category;
        }
    }

    for (const auto& term : parsed.text_terms) {
        FieldScore term_best{0, best_cat};
        for (std::size_t c = 0; c < kBoardSearchCategoryCount; ++c) {
            const auto cat = static_cast<BoardSearchCategory>(c);
            if ((active_mask & board_search_category_bit(cat)) == 0) continue;
            const FieldScore fs = score_term_on_category(item, cache, cat, term);
            if (fs.score > term_best.score) {
                term_best = fs;
            }
        }
        if (term_best.score <= 0) return false;
        total_score += term_best.score;
        if (term_best.score > best_field_score) {
            best_field_score = term_best.score;
            best_cat = term_best.category;
        }
    }

    if (total_score == 0) {
        total_score = 10;
    }

    out_hit.revision_id = revision_id;
    out_hit.item_id = item.item_id;
    out_hit.kind = item.kind;
    out_hit.matched_category = best_cat;
    out_hit.score = total_score;
    out_hit.object_key = item.object_key;
    out_hit.label = item.label;
    out_hit.detail = item.detail;
    out_hit.target = make_target(revision_id, item);
    return true;
}

bool hit_less(const BoardSearchHit& a, const BoardSearchHit& b) {
    if (a.score != b.score) return a.score > b.score;
    if (a.kind != b.kind) {
        return static_cast<std::uint8_t>(a.kind) < static_cast<std::uint8_t>(b.kind);
    }
    if (a.object_key != b.object_key) return a.object_key < b.object_key;
    return a.item_id < b.item_id;
}

bool intersect_sorted_into(const std::vector<std::uint32_t>& a,
                           const std::vector<std::uint32_t>& b,
                           std::vector<std::uint32_t>& out,
                           const BoardSearchCancelToken* cancel) {
    out.clear();
    if (a.empty() || b.empty()) return true;
    const auto* small_v = a.size() <= b.size() ? &a : &b;
    const auto* large_v = a.size() <= b.size() ? &b : &a;
    out.reserve(small_v->size());

    if (large_v->size() > small_v->size() * 8) {
        auto it = large_v->begin();
        for (std::size_t idx = 0; idx < small_v->size(); ++idx) {
            if ((idx & (kCancelCheckStride - 1)) == 0 && cancel != nullptr && cancel->is_cancelled()) {
                return false;
            }
            const std::uint32_t v = (*small_v)[idx];
            it = std::lower_bound(it, large_v->end(), v);
            if (it == large_v->end()) break;
            if (*it == v) {
                out.push_back(v);
                ++it;
            }
        }
        return true;
    }

    std::size_t i = 0;
    std::size_t j = 0;
    std::size_t steps = 0;
    while (i < small_v->size() && j < large_v->size()) {
        if ((++steps & (kCancelCheckStride - 1)) == 0 && cancel != nullptr && cancel->is_cancelled()) {
            return false;
        }
        const std::uint32_t va = (*small_v)[i];
        const std::uint32_t vb = (*large_v)[j];
        if (va == vb) {
            out.push_back(va);
            ++i;
            ++j;
        } else if (va < vb) {
            ++i;
        } else {
            ++j;
        }
    }
    return true;
}

bool union_sorted_lists(const std::vector<const std::vector<std::uint32_t>*>& lists,
                        std::vector<std::uint32_t>& out,
                        const BoardSearchCancelToken* cancel) {
    out.clear();
    std::size_t total = 0;
    for (const auto* list : lists) total += list->size();
    out.reserve(total);
    std::size_t count = 0;
    for (const auto* list : lists) {
        for (std::uint32_t id : *list) {
            if ((++count & (kCancelCheckStride - 1)) == 0 && cancel != nullptr && cancel->is_cancelled()) {
                return false;
            }
            out.push_back(id);
        }
    }
    std::sort(out.begin(), out.end());
    out.erase(std::unique(out.begin(), out.end()), out.end());
    return true;
}

std::string unique_key(std::map<std::string, std::size_t>& seen, std::string base) {
    const std::size_t occ = seen[base]++;
    if (occ == 0) return base;
    return base + "#" + std::to_string(occ);
}

void index_text_ngrams(std::uint32_t item_id,
                       std::string_view text,
                       std::array<std::vector<std::uint32_t>, 128>& unigrams,
                       std::unordered_map<std::uint16_t, std::vector<std::uint32_t>>& bigrams,
                       std::unordered_map<std::uint32_t, std::vector<std::uint32_t>>& trigrams) {
    const std::size_t n = text.size();
    for (std::size_t i = 0; i < n; ++i) {
        const unsigned char c0 = static_cast<unsigned char>(text[i]);
        if (c0 < 128) {
            auto& u = unigrams[c0];
            if (u.empty() || u.back() != item_id) u.push_back(item_id);
        }
        if (i + 1 < n) {
            const unsigned char c1 = static_cast<unsigned char>(text[i + 1]);
            auto& b = bigrams[pack_bigram(c0, c1)];
            if (b.empty() || b.back() != item_id) b.push_back(item_id);
        }
        if (i + 2 < n) {
            const unsigned char c1 = static_cast<unsigned char>(text[i + 1]);
            const unsigned char c2 = static_cast<unsigned char>(text[i + 2]);
            auto& t = trigrams[pack_trigram(c0, c1, c2)];
            if (t.empty() || t.back() != item_id) t.push_back(item_id);
        }
    }
}

std::string format_dru_constraint_summary(const DruConstraint& c) {
    std::string out = c.kind;
    if (c.min_um) out += " min=" + format_length_summary(*c.min_um);
    if (c.opt_um) out += " opt=" + format_length_summary(*c.opt_um);
    if (c.max_um) out += " max=" + format_length_summary(*c.max_um);
    if (c.min_ps) out += " min=" + format_trimmed_double(*c.min_ps, 2) + "ps";
    if (c.opt_ps) out += " opt=" + format_trimmed_double(*c.opt_ps, 2) + "ps";
    if (c.max_ps) out += " max=" + format_trimmed_double(*c.max_ps, 2) + "ps";
    if (c.min_count) out += " min=" + std::to_string(*c.min_count);
    if (c.opt_count) out += " opt=" + std::to_string(*c.opt_count);
    if (c.max_count) out += " max=" + std::to_string(*c.max_count);
    for (const auto& item : c.disallowed_items) {
        out += " disallow=" + item;
    }
    if (!c.span_start_layer.empty() || !c.span_end_layer.empty()) {
        out += " span=" + c.span_start_layer + "-" + c.span_end_layer;
    }
    return out;
}

}  // namespace

struct BoardSearchIndex::Impl {
    std::vector<ItemSearchCache> caches;
    std::array<std::vector<std::uint32_t>, kBoardSearchCategoryCount> category_postings;
    std::array<std::vector<std::uint32_t>, 128> unigram_postings;
    std::unordered_map<std::uint16_t, std::vector<std::uint32_t>> bigram_postings;
    std::unordered_map<std::uint32_t, std::vector<std::uint32_t>> trigram_postings;
    std::vector<std::pair<std::string, std::vector<std::uint32_t>>> layer_postings;
    std::vector<std::pair<std::string, std::vector<std::uint32_t>>> net_postings;
    std::vector<SpatialEntry> spatial_by_x;
    std::vector<std::pair<std::string, std::uint32_t>> key_lookup;

    bool query_spatial_candidates(const std::optional<BoardCoordRange>& range,
                                  const std::optional<BoardCoordPointQuery>& point,
                                  std::vector<std::uint32_t>& out,
                                  const BoardSearchCancelToken* cancel) const {
        out.clear();
        if (spatial_by_x.empty()) return true;

        BoardCoordRange box;
        if (range) box = *range;
        if (point) {
            if (!std::isfinite(point->radius_um) || point->radius_um < 0.0) return true;
            const double padded_r = point->radius_um + kCoordEpsilonUm;
            BoardCoordRange pt_box;
            pt_box.min_x_um = point->target_um.x - padded_r;
            pt_box.max_x_um = point->target_um.x + padded_r;
            pt_box.min_y_um = point->target_um.y - padded_r;
            pt_box.max_y_um = point->target_um.y + padded_r;
            std::optional<BoardCoordRange> combined = box;
            merge_range(combined, pt_box);
            if (combined) box = *combined;
        }
        if (box.is_contradictory()) return true;

        std::size_t start_idx = 0;
        if (box.min_x_um) {
            const double target_min_x = *box.min_x_um - kCoordEpsilonUm;
            auto it = std::lower_bound(spatial_by_x.begin(), spatial_by_x.end(), target_min_x,
                                       [](const SpatialEntry& e, double v) { return e.prefix_max_x1 < v; });
            start_idx = static_cast<std::size_t>(it - spatial_by_x.begin());
        }

        std::size_t end_idx = spatial_by_x.size();
        if (box.max_x_um) {
            const double target_max_x = *box.max_x_um + kCoordEpsilonUm;
            auto it = std::upper_bound(spatial_by_x.begin() + static_cast<std::ptrdiff_t>(start_idx),
                                       spatial_by_x.end(), target_max_x,
                                       [](double v, const SpatialEntry& e) { return v < e.x0; });
            end_idx = static_cast<std::size_t>(it - spatial_by_x.begin());
        }

        for (std::size_t i = start_idx; i < end_idx; ++i) {
            if (((i - start_idx) & (kCancelCheckStride - 1)) == 0 &&
                cancel != nullptr && cancel->is_cancelled()) {
                return false;
            }
            const auto& e = spatial_by_x[i];
            if (box.min_x_um && e.x1 + kCoordEpsilonUm < *box.min_x_um) continue;
            if (box.min_y_um && e.y1 + kCoordEpsilonUm < *box.min_y_um) continue;
            if (box.max_y_um && e.y0 - kCoordEpsilonUm > *box.max_y_um) continue;
            out.push_back(e.item_id);
        }
        std::sort(out.begin(), out.end());
        return true;
    }
};

const char* board_object_kind_name(BoardObjectKind kind) {
    switch (kind) {
        case BoardObjectKind::Part: return "part";
        case BoardObjectKind::Pin: return "pin";
        case BoardObjectKind::Net: return "net";
        case BoardObjectKind::Rule: return "rule";
        case BoardObjectKind::AuditResult: return "audit_result";
    }
    return "part";
}

const char* board_search_category_name(BoardSearchCategory category) {
    switch (category) {
        case BoardSearchCategory::Part: return "part";
        case BoardSearchCategory::Reference: return "reference";
        case BoardSearchCategory::Value: return "value";
        case BoardSearchCategory::Mpn: return "mpn";
        case BoardSearchCategory::Footprint: return "footprint";
        case BoardSearchCategory::Net: return "net";
        case BoardSearchCategory::Pin: return "pin";
        case BoardSearchCategory::Rule: return "rule";
        case BoardSearchCategory::Coordinate: return "coordinate";
        case BoardSearchCategory::AuditResult: return "audit_result";
    }
    return "part";
}

std::optional<BoardSearchCategory> parse_board_search_category(std::string_view token) {
    const std::string t = ascii_lower(trim_view(token));
    if (t == "part" || t == "parts") return BoardSearchCategory::Part;
    if (t == "ref" || t == "refs" || t == "reference" || t == "references") {
        return BoardSearchCategory::Reference;
    }
    if (t == "val" || t == "value" || t == "values") return BoardSearchCategory::Value;
    if (t == "mpn" || t == "mpns") return BoardSearchCategory::Mpn;
    if (t == "fp" || t == "footprint" || t == "footprints") return BoardSearchCategory::Footprint;
    if (t == "net" || t == "nets") return BoardSearchCategory::Net;
    if (t == "pin" || t == "pins" || t == "pad" || t == "pads") return BoardSearchCategory::Pin;
    if (t == "rule" || t == "rules" || t == "dru") return BoardSearchCategory::Rule;
    if (t == "coord" || t == "coords" || t == "coordinate" || t == "coordinates") {
        return BoardSearchCategory::Coordinate;
    }
    if (t == "audit" || t == "audit_result" || t == "finding" || t == "findings" || t == "drc") {
        return BoardSearchCategory::AuditResult;
    }
    return std::nullopt;
}

std::optional<double> parse_board_length_um(std::string_view text, BoardLengthUnit default_unit) {
    const auto parts = parse_length_parts(text);
    if (!parts) return std::nullopt;
    const BoardLengthUnit unit = parts->explicit_unit.value_or(default_unit);
    const double result = parts->raw_number * unit_scale_um(unit);
    if (!std::isfinite(result)) return std::nullopt;
    return result;
}

bool parse_board_axis_range_um(std::string_view text,
                               std::optional<double>& min_um,
                               std::optional<double>& max_um,
                               BoardLengthUnit default_unit) {
    text = trim_view(text);
    if (text.empty()) return false;

    const std::size_t dots = text.find("..");
    if (dots != std::string_view::npos) {
        const std::string_view left = trim_view(text.substr(0, dots));
        const std::string_view right = trim_view(text.substr(dots + 2));
        if (left.empty() && right.empty()) return false;

        std::optional<ParsedLengthParts> lo;
        std::optional<ParsedLengthParts> hi;
        if (!left.empty()) {
            lo = parse_length_parts(left);
            if (!lo) return false;
        }
        if (!right.empty()) {
            hi = parse_length_parts(right);
            if (!hi) return false;
        }
        BoardLengthUnit shared_unit = default_unit;
        if (hi && hi->explicit_unit) {
            shared_unit = *hi->explicit_unit;
        } else if (lo && lo->explicit_unit) {
            shared_unit = *lo->explicit_unit;
        }
        if (lo) {
            const double v = lo->raw_number * unit_scale_um(lo->explicit_unit.value_or(shared_unit));
            if (!std::isfinite(v)) return false;
            min_um = v;
        }
        if (hi) {
            const double v = hi->raw_number * unit_scale_um(hi->explicit_unit.value_or(shared_unit));
            if (!std::isfinite(v)) return false;
            max_um = v;
        }
        return true;
    }

    if (text.starts_with(">=")) {
        const auto v = parse_board_length_um(text.substr(2), default_unit);
        if (!v) return false;
        min_um = *v;
        return true;
    }
    if (text.starts_with("<=")) {
        const auto v = parse_board_length_um(text.substr(2), default_unit);
        if (!v) return false;
        max_um = *v;
        return true;
    }
    if (text.starts_with(">")) {
        const auto v = parse_board_length_um(text.substr(1), default_unit);
        if (!v) return false;
        min_um = *v;
        return true;
    }
    if (text.starts_with("<")) {
        const auto v = parse_board_length_um(text.substr(1), default_unit);
        if (!v) return false;
        max_um = *v;
        return true;
    }

    const auto single = parse_board_length_um(text, default_unit);
    if (!single) return false;
    min_um = *single;
    max_um = *single;
    return true;
}

std::optional<BoardCoordRange> parse_board_box_range_um(std::string_view text,
                                                        BoardLengthUnit default_unit) {
    text = trim_view(text);
    if (text.empty()) return std::nullopt;

    std::vector<std::string_view> pieces;
    const std::size_t dots = text.find("..");
    if (dots != std::string_view::npos) {
        const std::string_view p0 = trim_view(text.substr(0, dots));
        const std::string_view p1 = trim_view(text.substr(dots + 2));
        const std::size_t c0 = p0.find(',');
        const std::size_t c1 = p1.find(',');
        if (c0 == std::string_view::npos || c1 == std::string_view::npos) return std::nullopt;
        pieces = {p0.substr(0, c0), p0.substr(c0 + 1), p1.substr(0, c1), p1.substr(c1 + 1)};
    } else {
        std::size_t pos = 0;
        while (pos <= text.size()) {
            const std::size_t comma = text.find(',', pos);
            if (comma == std::string_view::npos) {
                pieces.push_back(text.substr(pos));
                break;
            }
            pieces.push_back(text.substr(pos, comma - pos));
            pos = comma + 1;
        }
        if (pieces.size() != 4) return std::nullopt;
    }

    std::array<ParsedLengthParts, 4> parsed;
    BoardLengthUnit shared_unit = default_unit;
    for (std::size_t i = 0; i < 4; ++i) {
        const auto p = parse_length_parts(pieces[i]);
        if (!p) return std::nullopt;
        parsed[i] = *p;
        if (p->explicit_unit) shared_unit = *p->explicit_unit;
    }

    std::array<double, 4> vals{};
    for (std::size_t i = 0; i < 4; ++i) {
        vals[i] = parsed[i].raw_number * unit_scale_um(parsed[i].explicit_unit.value_or(shared_unit));
        if (!std::isfinite(vals[i])) return std::nullopt;
    }

    BoardCoordRange range;
    range.min_x_um = std::min(vals[0], vals[2]);
    range.max_x_um = std::max(vals[0], vals[2]);
    range.min_y_um = std::min(vals[1], vals[3]);
    range.max_y_um = std::max(vals[1], vals[3]);
    return range;
}

std::optional<BoardCoordPointQuery> parse_board_coord_point_um(std::string_view text,
                                                               double default_radius_um,
                                                               BoardLengthUnit default_unit) {
    text = trim_view(text);
    if (text.empty()) return std::nullopt;
    if (text.front() == '@') {
        text.remove_prefix(1);
        text = trim_view(text);
    }
    if (text.size() >= 2 && text.front() == '(' && text.back() == ')') {
        text.remove_prefix(1);
        text.remove_suffix(1);
        text = trim_view(text);
    }

    std::vector<std::string_view> pieces;
    std::size_t pos = 0;
    while (pos <= text.size()) {
        const std::size_t comma = text.find(',', pos);
        if (comma == std::string_view::npos) {
            pieces.push_back(text.substr(pos));
            break;
        }
        pieces.push_back(text.substr(pos, comma - pos));
        pos = comma + 1;
    }
    if (pieces.size() != 2 && pieces.size() != 3) return std::nullopt;

    std::vector<ParsedLengthParts> parsed;
    parsed.reserve(pieces.size());
    BoardLengthUnit shared_unit = default_unit;
    for (const auto piece : pieces) {
        const auto p = parse_length_parts(piece);
        if (!p) return std::nullopt;
        if (p->explicit_unit) shared_unit = *p->explicit_unit;
        parsed.push_back(*p);
    }

    const double x = parsed[0].raw_number * unit_scale_um(parsed[0].explicit_unit.value_or(shared_unit));
    const double y = parsed[1].raw_number * unit_scale_um(parsed[1].explicit_unit.value_or(shared_unit));
    double radius = default_radius_um;
    if (parsed.size() == 3) {
        radius = parsed[2].raw_number * unit_scale_um(parsed[2].explicit_unit.value_or(shared_unit));
    }
    if (!std::isfinite(x) || !std::isfinite(y) || !std::isfinite(radius) || radius < 0.0) {
        return std::nullopt;
    }
    return BoardCoordPointQuery{Vec2{x, y}, radius};
}

BoardSearchParsedQuery parse_board_search_query(const BoardSearchQuery& query) {
    BoardSearchParsedQuery out;
    out.categories = query.categories & kBoardSearchAllCategories;
    if (query.coord_range && !query.coord_range->empty()) {
        out.coord_range = query.coord_range;
    }
    if (query.coord_point) {
        out.coord_point = query.coord_point;
    }

    const std::string explicit_layer = ascii_lower(trim_view(query.layer_filter));
    if (!explicit_layer.empty()) out.layer_filters.push_back(explicit_layer);

    const std::string explicit_net = ascii_lower(trim_view(query.net_filter));
    if (!explicit_net.empty()) out.net_filters.push_back(explicit_net);

    BoardSearchCategoryMask inline_cat_mask = 0;
    const auto tokens = tokenize_query_text(query.text);
    for (const auto& tok : tokens) {
        const std::size_t colon = tok.find(':');
        if (colon != std::string::npos) {
            const std::string key = ascii_lower(std::string_view(tok).substr(0, colon));
            const std::string_view val = trim_view(std::string_view(tok).substr(colon + 1));

            if (key == "cat" || key == "category" || key == "type") {
                if (const auto cat = parse_board_search_category(val)) {
                    inline_cat_mask |= board_search_category_bit(*cat);
                }
                continue;
            }
            if (key == "layer" || key == "l") {
                const std::string lower_val = ascii_lower(val);
                if (!lower_val.empty()) out.layer_filters.push_back(lower_val);
                continue;
            }
            if (key == "net" || key == "n") {
                const std::string lower_val = ascii_lower(val);
                if (!lower_val.empty()) out.net_filters.push_back(lower_val);
                continue;
            }
            if (key == "x") {
                if (!val.empty()) {
                    BoardCoordRange r;
                    if (parse_board_axis_range_um(val, r.min_x_um, r.max_x_um, query.default_unit)) {
                        merge_range(out.coord_range, r);
                    } else {
                        out.text_terms.push_back(ascii_lower(tok));
                    }
                }
                continue;
            }
            if (key == "y") {
                if (!val.empty()) {
                    BoardCoordRange r;
                    if (parse_board_axis_range_um(val, r.min_y_um, r.max_y_um, query.default_unit)) {
                        merge_range(out.coord_range, r);
                    } else {
                        out.text_terms.push_back(ascii_lower(tok));
                    }
                }
                continue;
            }
            if (key == "box" || key == "rect") {
                if (!val.empty()) {
                    if (const auto box = parse_board_box_range_um(val, query.default_unit)) {
                        merge_range(out.coord_range, *box);
                    } else {
                        out.text_terms.push_back(ascii_lower(tok));
                    }
                }
                continue;
            }
            if (key == "ref" || key == "reference" || key == "val" || key == "value" ||
                key == "mpn" || key == "fp" || key == "footprint" || key == "pin" ||
                key == "pad" || key == "rule" || key == "audit" || key == "finding") {
                const auto cat = parse_board_search_category(key);
                if (cat) {
                    inline_cat_mask |= board_search_category_bit(*cat);
                    const std::string lower_val = ascii_lower(val);
                    if (!lower_val.empty()) {
                        out.field_terms.push_back({*cat, lower_val});
                    }
                }
                continue;
            }
        }

        if (tok.front() == '@' || tok.find(',') != std::string::npos) {
            if (const auto pt = parse_board_coord_point_um(tok, query.default_coord_radius_um,
                                                           query.default_unit)) {
                out.coord_point = *pt;
                continue;
            }
        }

        const std::string lower_tok = ascii_lower(tok);
        if (!lower_tok.empty()) {
            out.text_terms.push_back(lower_tok);
        }
    }

    if (inline_cat_mask != 0) {
        out.categories &= inline_cat_mask;
    }

    sort_dedupe_strings(out.text_terms);
    std::sort(out.field_terms.begin(), out.field_terms.end(),
              [](const BoardSearchFieldTerm& a, const BoardSearchFieldTerm& b) {
                  if (a.field != b.field) {
                      return static_cast<std::uint8_t>(a.field) < static_cast<std::uint8_t>(b.field);
                  }
                  return a.term < b.term;
              });
    out.field_terms.erase(std::unique(out.field_terms.begin(), out.field_terms.end()),
                          out.field_terms.end());
    sort_dedupe_strings(out.layer_filters);
    sort_dedupe_strings(out.net_filters);

    out.has_any_constraint = !out.text_terms.empty() || !out.field_terms.empty() ||
                             !out.layer_filters.empty() || !out.net_filters.empty() ||
                             out.coord_range.has_value() || out.coord_point.has_value() ||
                             out.categories != kBoardSearchAllCategories;
    return out;
}

std::shared_ptr<const BoardSearchIndex> BoardSearchIndex::build(const BoardSearchBuildInput& input) {
    auto index = std::shared_ptr<BoardSearchIndex>(new BoardSearchIndex());
    auto impl = std::make_shared<Impl>();
    index->revision_id_ = input.revision_id;

    std::map<std::string, std::size_t> seen_keys;
    auto& items = index->items_;

    const auto push_item = [&](BoardSearchItem item) {
        item.item_id = static_cast<std::uint32_t>(items.size());
        sort_dedupe_strings(item.nets);
        sort_dedupe_strings(item.layers);
        items.push_back(std::move(item));
    };

    std::vector<std::string> copper_layers;
    if (input.pcb != nullptr) {
        copper_layers = input.pcb->copper_layer_names();

        // Collect net layers and bounding boxes across pads, segments, arcs, vias, and zones.
        struct NetExtent {
            std::vector<std::string> layers;
            Box bbox;
            bool has_pos = false;
        };
        std::map<std::string, NetExtent> net_extents;

        const auto record_net_point = [&](const std::string& net_name, Vec2 pt,
                                          std::string_view layer_name) {
            if (net_name.empty()) return;
            auto& ext = net_extents[net_name];
            if (!layer_name.empty()) ext.layers.emplace_back(layer_name);
            ext.bbox.add(pt);
            ext.has_pos = true;
        };

        for (const auto& seg : input.pcb->segments) {
            record_net_point(seg.net_name, seg.start_um, seg.layer);
            record_net_point(seg.net_name, seg.end_um, seg.layer);
        }
        for (const auto& arc : input.pcb->arcs) {
            record_net_point(arc.net_name, arc.start_um, arc.layer);
            record_net_point(arc.net_name, arc.mid_um, arc.layer);
            record_net_point(arc.net_name, arc.end_um, arc.layer);
        }
        for (const auto& via : input.pcb->vias) {
            if (via.net_name.empty()) continue;
            auto& ext = net_extents[via.net_name];
            for (const auto& layer : via.span_layers) ext.layers.push_back(layer);
            ext.bbox.add(via.position_um);
            ext.has_pos = true;
        }
        for (const auto& zone : input.pcb->zones) {
            if (zone.net_name.empty() || zone.is_keepout) continue;
            auto& ext = net_extents[zone.net_name];
            for (const auto& layer : zone.layers) ext.layers.push_back(layer);
            for (const auto& pt : zone.outline_um) {
                ext.bbox.add(pt);
                ext.has_pos = true;
            }
        }

        // 1. Parts and Pins (footprints and pads).
        for (std::size_t fi = 0; fi < input.pcb->footprints.size(); ++fi) {
            const auto& fp = input.pcb->footprints[fi];

            std::string part_key;
            if (input.object_keys != nullptr) {
                const auto it = input.object_keys->find(fp.byte_start);
                if (it != input.object_keys->end()) {
                    part_key = unique_key(seen_keys, "part:" + it->second);
                }
            }
            if (part_key.empty()) {
                if (!fp.uuid.empty()) {
                    part_key = unique_key(seen_keys, "part:uuid:" + fp.uuid);
                } else {
                    part_key = unique_key(seen_keys, "part:ref:" + fp.reference);
                }
            }

            BoardSearchItem part;
            part.kind = BoardObjectKind::Part;
            part.object_key = part_key;
            part.label = fp.reference.empty() ? "(unnamed part)" : fp.reference;
            part.reference = fp.reference;
            part.value = fp.value;
            part.mpn = fp.mpn;
            part.footprint = fp.library_id;
            if (!fp.layer.empty()) part.layers.push_back(fp.layer);
            part.primary_index = fi;
            part.uuid = fp.uuid;
            part.byte_start = fp.byte_start;
            part.has_position = true;
            part.position_um = fp.position_um;
            part.bbox_um.add(fp.position_um);

            std::string detail;
            if (!fp.value.empty()) detail += fp.value;
            if (!fp.mpn.empty()) {
                if (!detail.empty()) detail += " | ";
                detail += "MPN " + fp.mpn;
            }
            if (!fp.library_id.empty()) {
                if (!detail.empty()) detail += " | ";
                detail += fp.library_id;
            }
            part.detail = std::move(detail);

            for (std::size_t pi = 0; pi < fp.pads.size(); ++pi) {
                const auto& pad = fp.pads[pi];
                if (!pad.net_name.empty()) {
                    part.nets.push_back(pad.net_name);
                    auto& ext = net_extents[pad.net_name];
                    for (const auto& layer : pad.copper_layers) ext.layers.push_back(layer);
                    ext.bbox.add(pad.position_um);
                    ext.has_pos = true;
                }

                std::string pin_key;
                if (input.object_keys != nullptr) {
                    const auto it = input.object_keys->find(pad.byte_start);
                    if (it != input.object_keys->end()) {
                        pin_key = unique_key(seen_keys, "pin:" + it->second);
                    }
                }
                if (pin_key.empty()) {
                    if (!pad.uuid.empty()) {
                        pin_key = unique_key(seen_keys, "pin:uuid:" + pad.uuid);
                    } else {
                        pin_key = unique_key(seen_keys, "pin:" + part_key + "/pad:" + pad.pad_number);
                    }
                }

                BoardSearchItem pin;
                pin.kind = BoardObjectKind::Pin;
                pin.object_key = std::move(pin_key);
                pin.reference = fp.reference;
                pin.pin_number = pad.pad_number;
                pin.pin_function = pad.pin_function;
                pin.pin_type = pad.pin_type;
                pin.net_name = pad.net_name;
                if (!pad.net_name.empty()) pin.nets.push_back(pad.net_name);
                pin.layers = pad.copper_layers;
                if (pin.layers.empty() && !fp.layer.empty()) pin.layers.push_back(fp.layer);
                pin.label = fp.reference + "." + pad.pad_number;
                std::string pin_detail;
                if (!pad.net_name.empty()) pin_detail += "net " + pad.net_name;
                if (!pad.pin_function.empty()) {
                    if (!pin_detail.empty()) pin_detail += " | ";
                    pin_detail += pad.pin_function;
                }
                if (!pad.pin_type.empty()) {
                    if (!pin_detail.empty()) pin_detail += " | ";
                    pin_detail += pad.pin_type;
                }
                pin.detail = std::move(pin_detail);
                pin.primary_index = fi;
                pin.secondary_index = pi;
                pin.uuid = pad.uuid;
                pin.byte_start = pad.byte_start;
                pin.has_position = true;
                pin.position_um = pad.position_um;
                pin.bbox_um = pad.copper_shape_world().bbox();
                pin.bbox_um.add(pad.position_um);
                push_item(std::move(pin));
            }

            push_item(std::move(part));
        }

        // 2. Nets.
        for (std::size_t ni = 0; ni < input.pcb->nets.size(); ++ni) {
            const auto& net = input.pcb->nets[ni];
            if (net.name.empty()) continue;

            BoardSearchItem item;
            item.kind = BoardObjectKind::Net;
            item.object_key = unique_key(seen_keys, "net:" + net.name);
            item.label = net.name;
            item.detail = "net id " + std::to_string(net.id);
            item.net_name = net.name;
            item.nets.push_back(net.name);
            item.primary_index = ni;

            const auto ext_it = net_extents.find(net.name);
            if (ext_it != net_extents.end()) {
                item.layers = ext_it->second.layers;
                if (ext_it->second.has_pos) {
                    item.has_position = true;
                    item.bbox_um = ext_it->second.bbox;
                    item.position_um = {(item.bbox_um.x0 + item.bbox_um.x1) * 0.5,
                                        (item.bbox_um.y0 + item.bbox_um.y1) * 0.5};
                }
            }
            push_item(std::move(item));
        }

        // 3. Keepout and rule-area zones.
        for (std::size_t zi = 0; zi < input.pcb->zones.size(); ++zi) {
            const auto& zone = input.pcb->zones[zi];
            if (!zone.is_keepout) continue;

            BoardSearchItem rule;
            rule.kind = BoardObjectKind::Rule;
            const std::string name = zone.name.empty() ? "keepout_zone" : zone.name;
            rule.object_key = !zone.uuid.empty()
                                  ? unique_key(seen_keys, "rule:keepout:uuid:" + zone.uuid)
                                  : unique_key(seen_keys, "rule:keepout:" + name);
            rule.label = name;
            rule.rule_kind = "keepout_zone";
            rule.rule_severity = "error";
            rule.detail = "keepout zone";
            if (!zone.net_name.empty()) {
                rule.net_name = zone.net_name;
                rule.nets.push_back(zone.net_name);
                rule.detail += " net " + zone.net_name;
            }
            rule.layers = zone.layers;
            rule.primary_index = zi;
            rule.uuid = zone.uuid;
            rule.byte_start = zone.byte_start;
            if (!zone.outline_um.empty()) {
                for (const auto& pt : zone.outline_um) rule.bbox_um.add(pt);
                rule.has_position = true;
                rule.position_um = {(rule.bbox_um.x0 + rule.bbox_um.x1) * 0.5,
                                    (rule.bbox_um.y0 + rule.bbox_um.y1) * 0.5};
            }
            push_item(std::move(rule));
        }
    }

    // 4. Design rules from KiCadDesignRules and raw .kicad_dru text.
    std::size_t rule_seq = 0;
    const auto add_board_scalar_rule = [&](std::string_view name, std::optional<double> value_um) {
        if (!value_um) return;
        BoardSearchItem rule;
        rule.kind = BoardObjectKind::Rule;
        rule.object_key = unique_key(seen_keys, "rule:board:" + std::string(name));
        rule.label = std::string(name);
        rule.rule_kind = "board_rule";
        rule.rule_severity = "error";
        rule.detail = format_length_summary(*value_um);
        rule.layers = copper_layers;
        rule.primary_index = rule_seq++;
        push_item(std::move(rule));
    };

    if (input.rules != nullptr) {
        const auto& br = input.rules->board_rules;
        add_board_scalar_rule("board.min_track_width", br.min_track_width_um);
        add_board_scalar_rule("board.min_clearance", br.min_clearance_um);
        add_board_scalar_rule("board.min_via_diameter", br.min_via_diameter_um);
        add_board_scalar_rule("board.min_via_drill", br.min_via_drill_um);
        add_board_scalar_rule("board.min_via_annular_width", br.min_via_annular_width_um);
        add_board_scalar_rule("board.min_microvia_diameter", br.min_microvia_diameter_um);
        add_board_scalar_rule("board.min_microvia_drill", br.min_microvia_drill_um);
        add_board_scalar_rule("board.min_hole_clearance", br.min_hole_clearance_um);
        add_board_scalar_rule("board.min_hole_to_hole", br.min_hole_to_hole_um);
        add_board_scalar_rule("board.min_copper_edge_clearance", br.min_copper_edge_clearance_um);

        std::map<std::string, std::vector<std::string>> nets_by_class;
        for (const auto& [net_name, class_list] : input.rules->netclass_assignments) {
            for (const auto& cls : class_list) {
                nets_by_class[cls].push_back(net_name);
            }
        }

        for (const auto& nc : input.rules->net_classes) {
            BoardSearchItem rule;
            rule.kind = BoardObjectKind::Rule;
            rule.object_key = unique_key(seen_keys, "rule:net_class:" + nc.name);
            rule.label = nc.name;
            rule.rule_kind = "net_class";
            rule.rule_severity = "info";
            rule.layers = copper_layers;
            rule.net_name = nc.name;
            rule.nets.push_back(nc.name);
            const auto nc_nets = nets_by_class.find(nc.name);
            if (nc_nets != nets_by_class.end()) {
                for (const auto& n : nc_nets->second) rule.nets.push_back(n);
            }
            std::string detail;
            if (nc.clearance_um) detail += "clearance=" + format_length_summary(*nc.clearance_um);
            if (nc.track_width_um) {
                if (!detail.empty()) detail += " | ";
                detail += "track_width=" + format_length_summary(*nc.track_width_um);
            }
            if (nc.via_diameter_um) {
                if (!detail.empty()) detail += " | ";
                detail += "via_diameter=" + format_length_summary(*nc.via_diameter_um);
            }
            if (nc.diff_pair_width_um) {
                if (!detail.empty()) detail += " | ";
                detail += "diff_width=" + format_length_summary(*nc.diff_pair_width_um);
            }
            if (nc.diff_pair_gap_um) {
                if (!detail.empty()) detail += " | ";
                detail += "diff_gap=" + format_length_summary(*nc.diff_pair_gap_um);
            }
            rule.detail = std::move(detail);
            rule.primary_index = rule_seq++;
            push_item(std::move(rule));
        }

        for (const auto& pat : input.rules->netclass_patterns) {
            BoardSearchItem rule;
            rule.kind = BoardObjectKind::Rule;
            rule.object_key = unique_key(seen_keys, "rule:netclass_pattern:" + pat.pattern + ":" + pat.netclass);
            rule.label = pat.pattern + " -> " + pat.netclass;
            rule.rule_kind = "netclass_pattern";
            rule.rule_severity = "info";
            rule.net_name = pat.netclass;
            rule.nets.push_back(pat.netclass);
            rule.nets.push_back(pat.pattern);
            rule.detail = "assigns " + pat.pattern + " to " + pat.netclass;
            rule.primary_index = rule_seq++;
            push_item(std::move(rule));
        }

        for (const auto& lc : input.rules->layer_constraints) {
            BoardSearchItem rule;
            rule.kind = BoardObjectKind::Rule;
            rule.object_key = unique_key(seen_keys, "rule:layer_constraint:" + lc.name);
            rule.label = lc.name.empty() ? "layer_constraint" : lc.name;
            rule.rule_kind = "layer_constraint";
            rule.rule_severity = "error";
            rule.layers = expand_rule_layers(lc.layer_pattern, copper_layers);
            if (!lc.net_pattern.empty()) {
                rule.net_name = lc.net_pattern;
                rule.nets.push_back(lc.net_pattern);
            }
            if (!lc.net_class_pattern.empty()) {
                rule.nets.push_back(lc.net_class_pattern);
            }
            std::string detail;
            if (lc.min_width_um) detail += "min_width=" + format_length_summary(*lc.min_width_um);
            if (lc.min_clearance_um) {
                if (!detail.empty()) detail += " | ";
                detail += "min_clearance=" + format_length_summary(*lc.min_clearance_um);
            }
            if (lc.min_gap_um) {
                if (!detail.empty()) detail += " | ";
                detail += "min_gap=" + format_length_summary(*lc.min_gap_um);
            }
            rule.detail = std::move(detail);
            rule.primary_index = rule_seq++;
            push_item(std::move(rule));
        }

        for (const auto& pr : input.rules->placement_rules) {
            BoardSearchItem rule;
            rule.kind = BoardObjectKind::Rule;
            rule.object_key = unique_key(seen_keys, "rule:placement:" + pr.name);
            rule.label = pr.name.empty() ? "placement_rule" : pr.name;
            rule.rule_kind = "placement_rule";
            rule.rule_severity = pr.severity;
            rule.rule_condition = pr.condition;
            rule.layers = expand_rule_layers(pr.layer, copper_layers);
            std::string detail;
            if (pr.courtyard_um) detail += "courtyard=" + format_length_summary(*pr.courtyard_um);
            if (pr.physical_um) {
                if (!detail.empty()) detail += " | ";
                detail += "physical=" + format_length_summary(*pr.physical_um);
            }
            rule.detail = std::move(detail);
            rule.primary_index = rule_seq++;
            push_item(std::move(rule));
        }
    }

    std::vector<DruRule> dru_rules;
    if (!input.raw_dru_text.empty()) {
        std::vector<std::string> warnings;
        std::vector<std::string> errors;
        dru_rules = parse_dru_rules(input.raw_dru_text, &warnings, &errors);
    } else if (input.rules != nullptr && !input.rules->custom_rules.empty()) {
        dru_rules = convert_kicad_dru_rules(input.rules->custom_rules);
    }
    for (const auto& dr : dru_rules) {
        BoardSearchItem rule;
        rule.kind = BoardObjectKind::Rule;
        rule.object_key = unique_key(seen_keys, "rule:custom_dru:" + dr.name);
        rule.label = dr.name.empty() ? "custom_dru" : dr.name;
        rule.rule_kind = "custom_dru";
        rule.rule_severity = dr.severity;
        rule.rule_condition = dr.condition;
        rule.layers = expand_rule_layers(dr.layer_filter, copper_layers);
        std::string detail;
        for (const auto& c : dr.constraints) {
            if (!detail.empty()) detail += "; ";
            detail += format_dru_constraint_summary(c);
        }
        rule.detail = std::move(detail);
        rule.primary_index = rule_seq++;
        push_item(std::move(rule));
    }

    // 5. Audit results.
    std::size_t audit_seq = 0;
    const auto add_finding = [&](const FindingRecord& rec, int number, int member, bool has_multiple) {
        BoardSearchItem item;
        item.kind = BoardObjectKind::AuditResult;
        std::string base_key = "audit:";
        if (number > 0) {
            base_key += std::to_string(number) + "." + std::to_string(member) + ":";
        } else {
            base_key += std::to_string(audit_seq) + ":";
        }
        base_key += rec.code;
        item.object_key = unique_key(seen_keys, std::move(base_key));

        if (number > 0) {
            item.label = "#" + std::to_string(number);
            if (has_multiple) item.label += "." + std::to_string(member);
            if (!rec.code.empty()) item.label += " " + rec.code;
        } else {
            item.label = rec.code.empty() ? "audit_finding" : rec.code;
        }
        item.detail = !rec.object.empty() ? rec.object : rec.message;
        item.reference = rec.reference;
        item.pin_number = rec.pad;
        item.net_name = rec.net;
        if (!rec.net.empty()) item.nets.push_back(rec.net);
        if (!rec.layer.empty()) item.layers.push_back(rec.layer);
        item.finding_code = rec.code;
        item.finding_check = rec.check;
        item.finding_severity = rec.severity;
        item.finding_other = rec.other;
        item.finding_message = rec.message;
        item.primary_index = audit_seq++;
        item.secondary_index = member > 0 ? static_cast<std::size_t>(member - 1) : 0;
        item.finding_number = number;
        item.finding_member = member;
        if (rec.position_um) {
            item.has_position = true;
            item.position_um = *rec.position_um;
            item.bbox_um.add(*rec.position_um);
            if (rec.end_um) item.bbox_um.add(*rec.end_um);
        } else if (rec.end_um) {
            item.has_position = true;
            item.position_um = *rec.end_um;
            item.bbox_um.add(*rec.end_um);
        }
        push_item(std::move(item));
    };

    if (input.finding_order != nullptr) {
        for (const auto& row : input.finding_order->rows) {
            const bool multi = row.findings.size() > 1;
            for (std::size_t mi = 0; mi < row.findings.size(); ++mi) {
                add_finding(row.findings[mi], row.number, static_cast<int>(mi + 1), multi);
            }
        }
    }
    for (const auto& rec : input.extra_findings) {
        add_finding(rec, 0, 0, false);
    }

    // Build pre-lowercased caches, inverted postings, spatial index, and object key table.
    impl->caches.resize(items.size());
    std::map<std::string, std::vector<std::uint32_t>> layer_map;
    std::map<std::string, std::vector<std::uint32_t>> net_map;
    impl->key_lookup.reserve(items.size());

    for (std::size_t i = 0; i < items.size(); ++i) {
        const auto& item = items[i];
        const auto id = item.item_id;
        auto& c = impl->caches[i];

        c.label_lower = ascii_lower(item.label);
        c.detail_lower = ascii_lower(item.detail);
        c.reference_lower = ascii_lower(item.reference);
        c.value_lower = ascii_lower(item.value);
        c.mpn_lower = ascii_lower(item.mpn);
        c.footprint_lower = ascii_lower(item.footprint);
        c.pin_number_lower = ascii_lower(item.pin_number);
        c.pin_function_lower = ascii_lower(item.pin_function);
        c.pin_type_lower = ascii_lower(item.pin_type);
        c.net_name_lower = ascii_lower(item.net_name);
        c.rule_kind_lower = ascii_lower(item.rule_kind);
        c.rule_severity_lower = ascii_lower(item.rule_severity);
        c.rule_condition_lower = ascii_lower(item.rule_condition);
        c.finding_code_lower = ascii_lower(item.finding_code);
        c.finding_check_lower = ascii_lower(item.finding_check);
        c.finding_severity_lower = ascii_lower(item.finding_severity);
        c.finding_other_lower = ascii_lower(item.finding_other);
        c.finding_message_lower = ascii_lower(item.finding_message);
        if (item.has_position) {
            c.coord_lower = format_coord_text_lower(item.position_um);
        }

        c.layers_lower.reserve(item.layers.size());
        for (const auto& l : item.layers) {
            std::string ll = ascii_lower(l);
            auto& posting = layer_map[ll];
            if (posting.empty() || posting.back() != id) posting.push_back(id);
            c.layers_lower.push_back(std::move(ll));
        }
        c.nets_lower.reserve(item.nets.size());
        for (const auto& n : item.nets) {
            std::string nl = ascii_lower(n);
            auto& posting = net_map[nl];
            if (posting.empty() || posting.back() != id) posting.push_back(id);
            c.nets_lower.push_back(std::move(nl));
        }

        const BoardSearchCategoryMask mask = item_category_mask(item);
        for (std::size_t ci = 0; ci < kBoardSearchCategoryCount; ++ci) {
            if ((mask & (static_cast<BoardSearchCategoryMask>(1u) << ci)) != 0) {
                impl->category_postings[ci].push_back(id);
            }
        }

        const auto index_field = [&](std::string_view s) {
            if (!s.empty()) {
                index_text_ngrams(id, s, impl->unigram_postings,
                                  impl->bigram_postings, impl->trigram_postings);
            }
        };
        index_field(c.label_lower);
        index_field(c.detail_lower);
        index_field(c.reference_lower);
        index_field(c.value_lower);
        index_field(c.mpn_lower);
        index_field(c.footprint_lower);
        index_field(c.pin_number_lower);
        index_field(c.pin_function_lower);
        index_field(c.pin_type_lower);
        index_field(c.net_name_lower);
        index_field(c.rule_kind_lower);
        index_field(c.rule_severity_lower);
        index_field(c.rule_condition_lower);
        index_field(c.finding_code_lower);
        index_field(c.finding_check_lower);
        index_field(c.finding_severity_lower);
        index_field(c.finding_other_lower);
        index_field(c.finding_message_lower);
        index_field(c.coord_lower);

        if (item.has_position) {
            impl->spatial_by_x.push_back({item.bbox_um.x0, item.bbox_um.x1,
                                          item.bbox_um.y0, item.bbox_um.y1,
                                          item.bbox_um.x1, id});
        }
        impl->key_lookup.emplace_back(item.object_key, id);
    }

    impl->layer_postings.reserve(layer_map.size());
    for (auto& [k, v] : layer_map) impl->layer_postings.emplace_back(k, std::move(v));

    impl->net_postings.reserve(net_map.size());
    for (auto& [k, v] : net_map) impl->net_postings.emplace_back(k, std::move(v));

    std::sort(impl->spatial_by_x.begin(), impl->spatial_by_x.end(),
              [](const SpatialEntry& a, const SpatialEntry& b) {
                  if (a.x0 != b.x0) return a.x0 < b.x0;
                  return a.item_id < b.item_id;
              });
    double running_max_x1 = -std::numeric_limits<double>::infinity();
    for (auto& entry : impl->spatial_by_x) {
        if (entry.x1 > running_max_x1) running_max_x1 = entry.x1;
        entry.prefix_max_x1 = running_max_x1;
    }

    std::sort(impl->key_lookup.begin(), impl->key_lookup.end(),
              [](const auto& a, const auto& b) { return a.first < b.first; });

    index->impl_ = std::move(impl);
    return index;
}

std::shared_ptr<const BoardSearchIndex> BoardSearchIndex::build_from_snapshot(
    const GuiSnapshot& snapshot,
    const FindingOrder* finding_order,
    std::span<const FindingRecord> extra_findings) {
    BoardSearchBuildInput input;
    input.revision_id = snapshot.revision;
    input.finding_order = finding_order;
    input.extra_findings = extra_findings;

    if (!snapshot.design) {
        return build(input);
    }

    KiCadPcb pcb = read_kicad_pcb(snapshot.design->board, UnknownBoardToken::Preserve);
    input.pcb = &pcb;
    input.object_keys = &snapshot.design->object_keys;

    KiCadDesignRules rules;
    if (snapshot.design->project && !snapshot.design->project->empty()) {
        try {
            rules = parse_kicad_project_rules(*snapshot.design->project);
            input.rules = &rules;
        } catch (const std::exception&) {
            // Keep the board index usable when a companion project file has partial edits.
        }
    }
    if (snapshot.design->rules && !snapshot.design->rules->empty()) {
        input.raw_dru_text = *snapshot.design->rules;
    }
    return build(input);
}

std::size_t BoardSearchIndex::category_count(BoardSearchCategory category) const {
    const auto idx = static_cast<std::size_t>(category);
    if (!impl_ || idx >= kBoardSearchCategoryCount) return 0;
    return impl_->category_postings[idx].size();
}

const BoardSearchItem* BoardSearchIndex::find_by_key(std::string_view object_key) const {
    if (!impl_) return nullptr;
    const auto it = std::lower_bound(
        impl_->key_lookup.begin(), impl_->key_lookup.end(), object_key,
        [](const auto& entry, std::string_view key) { return entry.first < key; });
    if (it == impl_->key_lookup.end() || it->first != object_key) return nullptr;
    return &items_[it->second];
}

BoardSearchResult BoardSearchIndex::search_linear(const BoardSearchQuery& query,
                                                  const BoardSearchCancelToken* cancel) const {
    BoardSearchResult result;
    result.revision_id = revision_id_;
    result.query_generation = cancel != nullptr ? cancel->expected_generation : 0;

    if (cancel != nullptr && cancel->is_cancelled()) {
        result.cancelled = true;
        return result;
    }

    const auto parsed = parse_board_search_query(query);
    if (!parsed.has_any_constraint && !query.include_all_when_blank) return result;
    if (parsed.categories == 0) return result;
    if (parsed.coord_range && parsed.coord_range->is_contradictory()) return result;

    if (!impl_) return result;

    for (std::size_t i = 0; i < items_.size(); ++i) {
        if ((i & (kCancelCheckStride - 1)) == 0 && cancel != nullptr && cancel->is_cancelled()) {
            result.cancelled = true;
            result.hits.clear();
            result.total_matches = 0;
            return result;
        }
        ++result.candidates_evaluated;
        BoardSearchHit hit;
        if (evaluate_item(revision_id_, items_[i], impl_->caches[i], parsed, hit)) {
            result.hits.push_back(std::move(hit));
        }
    }

    if (cancel != nullptr && cancel->is_cancelled()) {
        result.cancelled = true;
        result.hits.clear();
        result.total_matches = 0;
        return result;
    }

    result.total_matches = result.hits.size();
    if (query.max_results > 0 && result.hits.size() > query.max_results) {
        std::partial_sort(result.hits.begin(),
                          result.hits.begin() + static_cast<std::ptrdiff_t>(query.max_results),
                          result.hits.end(), hit_less);
        result.hits.resize(query.max_results);
    } else {
        std::sort(result.hits.begin(), result.hits.end(), hit_less);
    }
    return result;
}

BoardSearchResult BoardSearchIndex::search(const BoardSearchQuery& query,
                                           const BoardSearchCancelToken* cancel) const {
    BoardSearchResult result;
    result.revision_id = revision_id_;
    result.query_generation = cancel != nullptr ? cancel->expected_generation : 0;

    if (cancel != nullptr && cancel->is_cancelled()) {
        result.cancelled = true;
        return result;
    }

    const auto parsed = parse_board_search_query(query);
    if (!parsed.has_any_constraint && !query.include_all_when_blank) return result;
    if (parsed.categories == 0) return result;
    if (parsed.coord_range && parsed.coord_range->is_contradictory()) return result;

    if (!impl_ || items_.empty()) return result;

    // Collect exact-superset sorted posting lists.
    std::vector<const std::vector<std::uint32_t>*> ref_lists;
    std::vector<std::vector<std::uint32_t>> owned_lists;

    const auto add_term_postings = [&](std::string_view term) -> bool {
        if (term.empty()) return true;
        if (term.size() >= 3) {
            for (std::size_t i = 0; i + 2 < term.size(); ++i) {
                const std::uint32_t tri = pack_trigram(
                    static_cast<unsigned char>(term[i]),
                    static_cast<unsigned char>(term[i + 1]),
                    static_cast<unsigned char>(term[i + 2]));
                const auto it = impl_->trigram_postings.find(tri);
                if (it == impl_->trigram_postings.end()) return false;
                ref_lists.push_back(&it->second);
            }
            return true;
        }
        if (term.size() == 2) {
            const std::uint16_t bi = pack_bigram(
                static_cast<unsigned char>(term[0]),
                static_cast<unsigned char>(term[1]));
            const auto it = impl_->bigram_postings.find(bi);
            if (it == impl_->bigram_postings.end()) return false;
            ref_lists.push_back(&it->second);
            return true;
        }
        const unsigned char ch = static_cast<unsigned char>(term[0]);
        if (ch < 128) {
            const auto& uni = impl_->unigram_postings[ch];
            if (uni.empty()) return false;
            ref_lists.push_back(&uni);
        }
        return true;
    };

    for (const auto& term : parsed.text_terms) {
        if (!add_term_postings(term)) return result;
    }
    for (const auto& ft : parsed.field_terms) {
        if (!add_term_postings(ft.term)) return result;
    }

    if (parsed.categories != kBoardSearchAllCategories) {
        std::vector<const std::vector<std::uint32_t>*> cat_lists;
        for (std::size_t c = 0; c < kBoardSearchCategoryCount; ++c) {
            if ((parsed.categories & (static_cast<BoardSearchCategoryMask>(1u) << c)) != 0) {
                if (!impl_->category_postings[c].empty()) {
                    cat_lists.push_back(&impl_->category_postings[c]);
                }
            }
        }
        if (cat_lists.empty()) return result;
        if (cat_lists.size() == 1) {
            ref_lists.push_back(cat_lists[0]);
        } else {
            std::vector<std::uint32_t> merged;
            if (!union_sorted_lists(cat_lists, merged, cancel)) {
                result.cancelled = true;
                return result;
            }
            owned_lists.push_back(std::move(merged));
        }
    }

    for (const auto& lf : parsed.layer_filters) {
        std::vector<const std::vector<std::uint32_t>*> matched_layers;
        for (const auto& [name, ids] : impl_->layer_postings) {
            if (name.find(lf) != std::string::npos) matched_layers.push_back(&ids);
        }
        if (matched_layers.empty()) return result;
        if (matched_layers.size() == 1) {
            ref_lists.push_back(matched_layers[0]);
        } else {
            std::vector<std::uint32_t> merged;
            if (!union_sorted_lists(matched_layers, merged, cancel)) {
                result.cancelled = true;
                return result;
            }
            owned_lists.push_back(std::move(merged));
        }
    }

    for (const auto& nf : parsed.net_filters) {
        std::vector<const std::vector<std::uint32_t>*> matched_nets;
        for (const auto& [name, ids] : impl_->net_postings) {
            if (name.find(nf) != std::string::npos) matched_nets.push_back(&ids);
        }
        if (matched_nets.empty()) return result;
        if (matched_nets.size() == 1) {
            ref_lists.push_back(matched_nets[0]);
        } else {
            std::vector<std::uint32_t> merged;
            if (!union_sorted_lists(matched_nets, merged, cancel)) {
                result.cancelled = true;
                return result;
            }
            owned_lists.push_back(std::move(merged));
        }
    }

    if (parsed.coord_range || parsed.coord_point) {
        std::vector<std::uint32_t> spatial_ids;
        if (!impl_->query_spatial_candidates(parsed.coord_range, parsed.coord_point, spatial_ids, cancel)) {
            result.cancelled = true;
            return result;
        }
        if (spatial_ids.empty()) return result;
        owned_lists.push_back(std::move(spatial_ids));
    }

    std::vector<const std::vector<std::uint32_t>*> all_lists;
    all_lists.reserve(ref_lists.size() + owned_lists.size());
    for (const auto* l : ref_lists) all_lists.push_back(l);
    for (const auto& l : owned_lists) all_lists.push_back(&l);

    std::vector<std::uint32_t> candidates;
    const std::vector<std::uint32_t>* candidate_ptr = nullptr;

    if (!all_lists.empty()) {
        std::sort(all_lists.begin(), all_lists.end(),
                  [](const auto* a, const auto* b) { return a->size() < b->size(); });
        if (all_lists.size() == 1) {
            candidate_ptr = all_lists[0];
        } else {
            std::vector<std::uint32_t> current = *all_lists[0];
            std::vector<std::uint32_t> next;
            for (std::size_t li = 1; li < all_lists.size(); ++li) {
                if (!intersect_sorted_into(current, *all_lists[li], next, cancel)) {
                    result.cancelled = true;
                    return result;
                }
                current.swap(next);
                if (current.empty()) return result;
            }
            candidates = std::move(current);
            candidate_ptr = &candidates;
        }
    }

    if (candidate_ptr != nullptr) {
        for (std::size_t ci = 0; ci < candidate_ptr->size(); ++ci) {
            if ((ci & (kCancelCheckStride - 1)) == 0 && cancel != nullptr && cancel->is_cancelled()) {
                result.cancelled = true;
                result.hits.clear();
                result.total_matches = 0;
                return result;
            }
            const std::uint32_t id = (*candidate_ptr)[ci];
            ++result.candidates_evaluated;
            BoardSearchHit hit;
            if (evaluate_item(revision_id_, items_[id], impl_->caches[id], parsed, hit)) {
                result.hits.push_back(std::move(hit));
            }
        }
    } else {
        for (std::size_t i = 0; i < items_.size(); ++i) {
            if ((i & (kCancelCheckStride - 1)) == 0 && cancel != nullptr && cancel->is_cancelled()) {
                result.cancelled = true;
                result.hits.clear();
                result.total_matches = 0;
                return result;
            }
            ++result.candidates_evaluated;
            BoardSearchHit hit;
            if (evaluate_item(revision_id_, items_[i], impl_->caches[i], parsed, hit)) {
                result.hits.push_back(std::move(hit));
            }
        }
    }

    if (cancel != nullptr && cancel->is_cancelled()) {
        result.cancelled = true;
        result.hits.clear();
        result.total_matches = 0;
        return result;
    }

    result.total_matches = result.hits.size();
    if (query.max_results > 0 && result.hits.size() > query.max_results) {
        std::partial_sort(result.hits.begin(),
                          result.hits.begin() + static_cast<std::ptrdiff_t>(query.max_results),
                          result.hits.end(), hit_less);
        result.hits.resize(query.max_results);
    } else {
        std::sort(result.hits.begin(), result.hits.end(), hit_less);
    }
    return result;
}

std::optional<BoardSelectionTarget> BoardSearchIndex::resolve_selection(const BoardSearchHit& hit) const {
    if (hit.revision_id != revision_id_) return std::nullopt;
    if (hit.item_id >= items_.size()) return std::nullopt;
    const auto& item = items_[hit.item_id];
    if (item.object_key != hit.object_key || item.kind != hit.kind) return std::nullopt;
    if (item.primary_index != hit.target.primary_index ||
        item.secondary_index != hit.target.secondary_index) {
        return std::nullopt;
    }
    return make_target(revision_id_, item);
}

bool BoardSearchSession::publish_index(std::shared_ptr<const BoardSearchIndex> index) {
    if (!index) return false;
    std::lock_guard<std::mutex> lock(mutex_);
    if (index->revision_id() < active_revision_) {
        return false;
    }
    active_revision_ = index->revision_id();
    index_ = std::move(index);
    generation_.fetch_add(1, std::memory_order_acq_rel);
    return true;
}

void BoardSearchSession::invalidate(std::uint64_t new_revision_id) {
    std::lock_guard<std::mutex> lock(mutex_);
    if (new_revision_id > active_revision_) {
        active_revision_ = new_revision_id;
    }
    index_.reset();
    generation_.fetch_add(1, std::memory_order_acq_rel);
}

void BoardSearchSession::clear() {
    std::lock_guard<std::mutex> lock(mutex_);
    index_.reset();
    active_revision_ = 0;
    generation_.fetch_add(1, std::memory_order_acq_rel);
}

std::uint64_t BoardSearchSession::active_revision() const {
    std::lock_guard<std::mutex> lock(mutex_);
    return active_revision_;
}

std::uint64_t BoardSearchSession::current_generation() const {
    return generation_.load(std::memory_order_acquire);
}

std::shared_ptr<const BoardSearchIndex> BoardSearchSession::active_index() const {
    std::lock_guard<std::mutex> lock(mutex_);
    return index_;
}

std::uint64_t BoardSearchSession::begin_query() {
    return generation_.fetch_add(1, std::memory_order_acq_rel) + 1;
}

void BoardSearchSession::cancel_queries() {
    generation_.fetch_add(1, std::memory_order_acq_rel);
}

BoardSearchResult BoardSearchSession::run_query(const BoardSearchQuery& query,
                                                std::uint64_t query_generation,
                                                const std::atomic<bool>* extra_stop) const {
    std::shared_ptr<const BoardSearchIndex> snapshot;
    std::uint64_t expected_revision = 0;
    {
        std::lock_guard<std::mutex> lock(mutex_);
        snapshot = index_;
        expected_revision = active_revision_;
    }

    BoardSearchResult empty;
    empty.revision_id = expected_revision;
    empty.query_generation = query_generation;

    if (generation_.load(std::memory_order_acquire) != query_generation) {
        empty.cancelled = true;
        return empty;
    }
    if (!snapshot || snapshot->revision_id() != expected_revision) {
        empty.stale = true;
        return empty;
    }

    BoardSearchCancelToken token{&generation_, query_generation, extra_stop};
    BoardSearchResult res = snapshot->search(query, &token);
    res.query_generation = query_generation;

    // Confirm that neither the query generation nor the active revision changed before handoff.
    if (generation_.load(std::memory_order_acquire) != query_generation) {
        res.cancelled = true;
        res.hits.clear();
        res.total_matches = 0;
        return res;
    }
    {
        std::lock_guard<std::mutex> lock(mutex_);
        if (!index_ || index_->revision_id() != expected_revision || index_.get() != snapshot.get()) {
            res.stale = true;
            res.hits.clear();
            res.total_matches = 0;
            return res;
        }
    }
    return res;
}

BoardSearchResult BoardSearchSession::query_latest(const BoardSearchQuery& query) const {
    const std::uint64_t gen = generation_.fetch_add(1, std::memory_order_acq_rel) + 1;
    return run_query(query, gen, nullptr);
}

std::optional<BoardSelectionTarget> BoardSearchSession::select_hit(const BoardSearchHit& hit) const {
    std::lock_guard<std::mutex> lock(mutex_);
    if (!index_ || index_->revision_id() != active_revision_) return std::nullopt;
    return index_->resolve_selection(hit);
}

}  // namespace kr
