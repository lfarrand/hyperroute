// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#include "kr/gui_ai_abstention_quickfill.hpp"

#include "aperture_check.hpp"
#include "file_set.hpp"
#include "strict_json.hpp"

#include <charconv>
#include "kr/portable_from_chars.hpp"
#include <cmath>
#include <map>
#include <set>
#include <stdexcept>
#include <utility>

namespace kr::gui_ai {
namespace {
using Json = detail::JsonValue;
using Kind = Json::Kind;
using detail::plot_json_string;

std::string_view unit_name(InputUnit unit) {
    switch (unit) {
    case InputUnit::Ohm: return "Ω";
    case InputUnit::Ampere: return "A";
    case InputUnit::Dimensionless: return "1";
    }
    throw std::invalid_argument("Unsupported unit");
}

std::filesystem::path destination(const std::filesystem::path& dir, PersistTarget target) {
    switch (target) {
    case PersistTarget::Intent: return dir / ".hrintent.json";
    case PersistTarget::Vault: return dir / ".hrvault";
    }
    throw std::invalid_argument("Unknown fact store");
}

std::string_view trim(std::string_view s) {
    while (!s.empty() && detail::is_ascii_space(s.front())) s.remove_prefix(1);
    while (!s.empty() && detail::is_ascii_space(s.back())) s.remove_suffix(1);
    return s;
}

// Decimal notation with a case-sensitive SI prefix. Convert just once,
// after applying the prefix, to keep inclusive endpoints such as 30 mΩ.
std::optional<double> parse_value(const MissingInput& field, std::string_view text) {
    text = trim(text);
    if (text.empty()) return {};
    double value;
    const auto end = text.data() + text.size();
    const auto [ptr, error] = kr::from_chars_double(text.data(), end, value, std::chars_format::fixed);
    if (error != std::errc{} || !std::isfinite(value)) return {};
    auto suffix = trim({ptr, end});
    if (field.unit == InputUnit::Dimensionless) {
        if (!suffix.empty()) return {};
    } else {
        auto base = unit_name(field.unit);
        if (field.unit == InputUnit::Ohm && suffix.ends_with("ohm")) base = "ohm";
        if (!suffix.ends_with(base)) return {};
        suffix.remove_suffix(base.size());
        if (!suffix.empty()) {
            static const std::map<std::string_view, std::string_view> powers{
                {"p", "e-12"}, {"n", "e-9"}, {"µ", "e-6"}, {"μ", "e-6"}, {"m", "e-3"},
                {"k", "e3"}, {"M", "e6"}, {"G", "e9"}};
            const auto it = powers.find(suffix);
            if (it == powers.end()) return {};
            std::string scaled(text.data(), ptr);
            scaled += it->second;
            const auto last = scaled.data() + scaled.size();
            const auto result = std::from_chars(scaled.data(), last, value);
            if (result.ec != std::errc{} || result.ptr != last) return {};
        }
    }
    if (value < field.valid_min || value > field.valid_max) return {};
    return value;
}

std::string encode(const ConfirmedFact& f) {
    char number[64];
    const auto result = std::to_chars(number, number + sizeof number, f.value);
    return "{\"field_id\":" + plot_json_string(f.field_id) + ",\"target_entity\":" + plot_json_string(f.target_entity) +
           ",\"unit\":" + plot_json_string(unit_name(f.unit)) + ",\"value\":" + std::string(number, result.ptr) +
           ",\"timestamp\":" + std::to_string(f.timestamp) + ",\"provenance\":" + plot_json_string(f.provenance) + "}";
}

Json decode(std::string_view bytes) {
    Json root;
    std::string error;
    if (!detail::StrictJsonParser(bytes).parse(root, error) || root.kind != Kind::Object)
        throw std::invalid_argument("Invalid fact store " + error);
    const auto it = root.obj_val.find("quick_fill");
    if (it != root.obj_val.end() && it->second.kind != Kind::Array)
        throw std::invalid_argument("Invalid quick_fill array");
    return root;
}

ConfirmedFact fact(const Json& item) {
    const auto& fields = item.obj_val;
    const auto text = [&](const char* key) {
        const auto& field = fields.at(key);
        if (field.kind != Kind::String || trim(field.str_val).empty()) throw std::invalid_argument("Invalid fact text");
        return field.str_val;
    };
    const auto& value = fields.at("value");
    const auto& time = fields.at("timestamp");
    if (value.kind != Kind::Number || !time.is_int || time.int_val <= 0)
        throw std::invalid_argument("Invalid fact value or timestamp");
    for (auto unit : {InputUnit::Ohm, InputUnit::Ampere, InputUnit::Dimensionless})
        if (text("unit") == unit_name(unit))
            return {text("field_id"), text("target_entity"), unit, value.num_val, time.int_val, text("provenance")};
    throw std::invalid_argument("Unknown fact unit");
}

// Insert into the original bytes. Re-serializing a whole project through
// doubles could silently change an unrelated high-precision numeric ID.
std::string prepend(std::string bytes, const std::string& entries) {
    const auto root = decode(bytes);
    const auto it = root.obj_val.find("quick_fill");
    if (it == root.obj_val.end()) {
        bytes.insert(root.byte_start + 1, "\"quick_fill\":[" + entries + "]" + (root.obj_val.empty() ? "" : ","));
    } else {
        for (const auto& old : it->second.arr_val) fact(old);
        bytes.insert(it->second.byte_start + 1, entries + (it->second.arr_val.empty() ? "" : ","));
    }
    return bytes;
}

} // namespace

QuickFillCard::QuickFillCard(Abstention request)
    : request_(std::move(request)), rows_(request_.missing_inputs.size()) {
    if (rows_.empty() || trim(request_.explanation).empty()) throw std::invalid_argument("Missing abstention");
    std::set<std::pair<std::string, std::string>> ids;
    for (const auto& field : request_.missing_inputs) {
        if (trim(field.field_id).empty() || trim(field.target_entity).empty() ||
            !ids.emplace(field.target_entity, field.field_id).second ||
            !std::isfinite(field.valid_min) || !std::isfinite(field.valid_max) || field.valid_min > field.valid_max)
            throw std::invalid_argument("Invalid missing input");
        unit_name(field.unit);
        destination({}, field.persist_target);
    }
}

bool QuickFillCard::enter(std::size_t row, std::string_view text) {
    if (row >= rows_.size()) return false;
    state_ = CheckState::Abstained;
    rows_[row].reset();
    const auto& field = request_.missing_inputs[row];
    const auto value = parse_value(field, text);
    if (!value) return false;
    rows_[row] = ConfirmedFact{field.field_id, field.target_entity, field.unit, *value, 0, "user"};
    return true;
}

bool QuickFillCard::bind_pdf(std::size_t row, const pdf_datasheet::Extraction& pdf, std::size_t span) {
    if (row >= rows_.size()) return false;
    state_ = CheckState::Abstained;
    rows_[row].reset();
    if (!request_.missing_inputs[row].accepts_datasheet_pdf || pdf.status != pdf_datasheet::Status::Ok ||
        pdf.pdf_sha256.size() != 64 || pdf.pdf_sha256.find_first_not_of("0123456789abcdef") != std::string::npos ||
        span >= pdf.spans.size()) return false;
    const auto& source = pdf.spans[span];
    if (!source.page || source.page > pdf.pages.size() || !enter(row, source.text)) return false;
    rows_[row]->provenance = "pdf:" + pdf.pdf_sha256 + ":page:" + std::to_string(source.page) +
                             ":span:" + std::to_string(span);
    return true;
}

bool QuickFillCard::confirm(const std::filesystem::path& directory, std::int64_t timestamp, const Verify& verify) {
    if (state_ != CheckState::Abstained || timestamp <= 0 || !verify) return false;
    std::vector<ConfirmedFact> facts;
    std::map<PersistTarget, std::string> entries;
    for (std::size_t i = 0; i < rows_.size(); ++i) {
        if (!rows_[i]) return false;
        auto& f = facts.emplace_back(*rows_[i]);
        f.timestamp = timestamp;
        auto& group = entries[request_.missing_inputs[i].persist_target];
        if (!group.empty()) group += ',';
        group += encode(f);
    }
    std::vector<detail::FileUpdate> files;
    for (auto& [store, group] : entries) {
        auto& file = files.emplace_back(destination(directory, store));
        group = prepend(file.original.value_or("{}\n"), group);
        file.candidate = &group;
    }
    detail::publish_files(files, {});
    state_ = CheckState::Failed;
    // A new edit during a host check supersedes the submitted values.
    if (verify(facts) && state_ == CheckState::Failed) state_ = CheckState::Verified;
    return true;
}

std::vector<ConfirmedFact> QuickFillCard::read(const std::filesystem::path& directory, PersistTarget target) {
    const detail::FileUpdate file(destination(directory, target));
    const auto root = decode(file.original.value_or("{}"));
    std::vector<ConfirmedFact> result;
    if (const auto it = root.obj_val.find("quick_fill"); it != root.obj_val.end())
        for (const auto& item : it->second.arr_val) result.push_back(fact(item));
    return result;
}

} // namespace kr::gui_ai
