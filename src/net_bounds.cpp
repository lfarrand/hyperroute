// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#include "kr/net_bounds.hpp"

#include <algorithm>
#include <cmath>
#include <limits>
#include <stdexcept>

#include "kr/kicad_pcb.hpp"
#include "strict_json.hpp"

namespace kr {
namespace {

// The JSON reader decodes escapes. Check raw UTF-8 and reject control codes in net names.
bool valid_name(std::string_view name) {
    if (name.find_first_not_of(' ') == name.npos) return false;
    for (std::size_t i = 0; i < name.size();) {
        const auto c = static_cast<unsigned char>(name[i++]);
        if (c < 0x20 || c == 0x7f) return false;
        if (c < 0x80) continue;
        if (c < 0xc2 || c > 0xf4) return false;
        const unsigned extra = c < 0xe0 ? 1 : c < 0xf0 ? 2 : 3;
        if (extra > name.size() - i) return false;
        const auto first = static_cast<unsigned char>(name[i]);
        if ((c == 0xe0 && first < 0xa0) || (c == 0xed && first >= 0xa0) ||
            (c == 0xf0 && first < 0x90) || (c == 0xf4 && first >= 0x90)) return false;
        for (unsigned n = 0; n < extra; ++n)
            if ((name[i++] & 0xc0) != 0x80) return false;
    }
    return true;
}

}  // namespace

NetBoundsMap parse_net_bounds_json(std::string_view text) {
    using Kind = detail::JsonValue::Kind;
    detail::JsonValue root;
    std::string error;
    if (!detail::StrictJsonParser(text).parse(root, error)) throw std::invalid_argument(error);
    const auto& fields = root.obj_val;
    if (fields.size() != 2 || !fields.contains("schema_version") || !fields.contains("nets") ||
        fields.at("schema_version").kind != Kind::Number || fields.at("schema_version").num_val != 1 ||
        fields.at("nets").obj_val.empty())
        throw std::invalid_argument("Specify only schema_version 1 and a nonempty nets object.");

    NetBoundsMap bounds;
    for (const auto& [name, entry] : fields.at("nets").obj_val) {
        if (!valid_name(name)) throw std::invalid_argument("Invalid net name.");
        if (entry.obj_val.empty()) throw std::invalid_argument("Specify a bound for net " + name);
        auto& b = bounds[name];
        for (const auto& [key, value] : entry.obj_val) {
            if (value.kind != Kind::Number || value.num_val <= 0)
                throw std::invalid_argument("Specify a positive number for " + name + " / " + key);
            if (key == "max_area_mm2") b.max_area_mm2 = value.num_val;
            else if (key == "max_length_mm") b.max_length_mm = value.num_val;
            else if (key == "min_width_mm") b.min_width_mm = value.num_val;
            else throw std::invalid_argument("Unknown bound for " + name + " / " + key);
        }
    }
    return bounds;
}

}  // namespace kr
