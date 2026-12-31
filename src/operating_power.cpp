// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#include "kr/operating_power.hpp"

#include <charconv>
#include "kr/portable_from_chars.hpp"
#include <cmath>
#include <stdexcept>
#include <string_view>
#include <utility>

namespace kr {
namespace {

std::string_view trim(std::string_view s) {
    constexpr auto space = " \t\r\n\f\v";
    const auto first = s.find_first_not_of(space);
    if (first == s.npos) return {};
    return s.substr(first, s.find_last_not_of(space) - first + 1);
}

std::string lower(std::string_view s) {
    std::string value(trim(s));
    for (char& c : value) {
        if (c >= 'A' && c <= 'Z') c = static_cast<char>(c - 'A' + 'a');
    }
    return value;
}

PowerField parse_field(const std::string& ref, const std::string& name, const std::string& text,
                       std::string& decimal_w) {
    const auto fail = [&] {
        throw std::invalid_argument(ref + ": invalid " + name + " '" + text +
                                    "'. Use a non-negative decimal in W, mW, µW or uW.");
    };
    auto value = trim(text);
    const auto end = value.find_first_not_of("0123456789.");
    const auto number = value.substr(0, end);
    const auto unit = trim(value.substr(number.size()));
    std::size_t shift = 0;
    if (unit == "mW") shift = 3;
    else if (unit == "µW" || unit == "uW") shift = 6;
    else if (unit != "W" && !(name == "FYTA_POWER" && unit.empty())) fail();

    // Compare decimal watts before rounding. Two different values can map to one double.
    std::string digits(number);
    if (const auto dot = digits.find('.'); dot != digits.npos) {
        shift += digits.size() - dot - 1;
        digits.erase(dot, 1);
    }
    if (digits.empty() || digits.find('.') != digits.npos) fail();
    digits.erase(0, digits.find_first_not_of('0'));
    if (digits.empty()) {
        decimal_w = "0";
        return {name, text, std::string(unit), 0.0};
    }
    while (shift && digits.back() == '0') {
        digits.pop_back();
        --shift;
    }
    decimal_w = digits + "e-" + std::to_string(shift);
    double watts = 0.0;
    const auto last = decimal_w.data() + decimal_w.size();
    const auto result = kr::from_chars_double(decimal_w.data(), last, watts, std::chars_format::general);
    if (result.ec != std::errc{} || result.ptr != last || !(watts > 0) || !std::isfinite(watts)) fail();
    return {name, text, std::string(unit), watts};
}

}  // namespace

FootprintPower read_footprint_power(const KiCadPcb& pcb, const KiCadFootprint& fp) {
    FootprintPower power;
    if (!fp.top_level_index || fp.top_level_index >= pcb.root.size()) return power;
    const auto& node = pcb.root.items[fp.top_level_index];
    for (const auto* attr : node.find_all("attr")) {
        for (std::size_t i = 1; i < attr->size(); ++i) {
            if (!attr->items[i].is_list && lower(attr->atom_at(i)) == "dnp") power.dnp = true;
        }
    }
    std::string first_decimal;
    for (const auto* prop : node.find_all("property")) {
        if (prop->size() < 2 || prop->items[1].is_list) continue;
        const auto& name = prop->atom_at(1);
        const bool has_text = prop->size() >= 3 && !prop->items[2].is_list;
        if (lower(name) == "dnp" && has_text) {
            const auto v = lower(prop->atom_at(2));
            if (!v.empty() && v != "0" && v != "no" && v != "false") power.dnp = true;
        }
        if (name != "PowerDissipation" && name != "FYTA_POWER") continue;
        if (fp.reference.empty()) throw std::invalid_argument(name + " needs a footprint reference");
        std::string decimal;
        auto field = parse_field(fp.reference, name, has_text ? prop->atom_at(2) : "", decimal);
        if (power.fields.empty()) first_decimal = std::move(decimal);
        else if (first_decimal != decimal) {
            const auto& first = power.fields.front();
            throw std::invalid_argument(fp.reference + ": conflicting " + first.name + " '" + first.text +
                                        "' and " + name + " '" + field.text + "'");
        }
        power.fields.push_back(std::move(field));
    }
    return power;
}

OperatingPower resolve_operating_power(std::string ref, PowerInputs inputs) {
    OperatingPower result{std::move(ref), std::move(inputs), std::nullopt, "missing"};
    const auto& in = result.inputs;
    for (const auto w : {in.case_w, in.caller_w, in.rating_w, in.inferred_max_w}) {
        if (w && (!std::isfinite(*w) || *w < 0.0))
            throw std::invalid_argument(result.ref + ": power must be finite and non-negative");
    }
    if (in.footprint.dnp) {
        result.source = "dnp";
        result.watts = 0.0;
    } else if (in.case_w) {
        result.source = "case";
        result.watts = in.case_w;
    } else if (in.caller_w) {
        result.source = "caller";
        result.watts = in.caller_w;
    } else if (!in.footprint.fields.empty()) {
        result.source = "footprint";
        result.watts = in.footprint.fields.front().watts;
    } else if (in.rating_w.value_or(0) > in.inferred_max_w.value_or(0)) {
        result.source = "legacy_rating";
        result.watts = in.rating_w;
    } else if (in.inferred_max_w.value_or(0) > 0) {
        result.source = "legacy_inferred_max";
        result.watts = in.inferred_max_w;
    }
    return result;
}

}  // namespace kr
