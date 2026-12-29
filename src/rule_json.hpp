// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#pragma once

#include "strict_json.hpp"
#include <algorithm>
#include <initializer_list>
#include <stdexcept>

namespace kr::rule_json {
using Value = detail::JsonValue;
using Kind = Value::Kind;

inline void fields(const Value& obj, std::initializer_list<std::string_view> allowed) {
    if (obj.kind != Kind::Object) throw std::invalid_argument("expected a JSON object");
    for (const auto& [key, value] : obj.obj_val)
        if (std::find(allowed.begin(), allowed.end(), key) == allowed.end())
            throw std::invalid_argument("unknown rule field: " + std::string(key));
}

inline const Value& get(const Value& obj, std::string_view key, Kind kind) {
    auto it = obj.obj_val.find(std::string(key));
    if (it == obj.obj_val.end() || it->second.kind != kind)
        throw std::invalid_argument("missing or invalid rule field: " + std::string(key));
    return it->second;
}

inline const std::string& text(const Value& value) {
    if (value.kind != Kind::String || value.str_val.find_first_not_of(" \r\n\t") == std::string::npos)
        throw std::invalid_argument("expected non-empty rule text");
    return value.str_val;
}

inline const std::string& text(const Value& obj, std::string_view key) {
    return text(get(obj, key, Kind::String));
}

inline Value parse(std::string_view json, std::initializer_list<std::string_view> keys) {
    Value root;
    std::string error;
    if (!detail::StrictJsonParser(json).parse(root, error)) throw std::invalid_argument(error);
    fields(root, keys);
    const auto& version = get(root, "schema_version", Kind::Number);
    if (!version.is_int || version.int_val != 1) throw std::invalid_argument("expected rule schema version 1");
    return root;
}
}  // namespace kr::rule_json
