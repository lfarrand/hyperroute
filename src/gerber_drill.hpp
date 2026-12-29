// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#pragma once

#include <charconv>
#include <string_view>

namespace kr::detail {

// Common XNC declarations for the inspection and integer certificate readers.
// Layers here are one-based, inclusive. Zero means no declaration yet.
struct DrillHeader {
    using Text = std::string_view;
    int layers;
    Text type = {}, attribute = {};
    int first = 0, last = 0;
    int function_line = 0, type_line = 0, span_line = 0, attribute_line = 0;
    int error_line = 0;
    const char* error = nullptr;
    int definition_line = 0;

    void reject(int line, const char* reason) {
        if (!error) {
            error = reason;
            error_line = line;
        }
    }

    static Text field(Text& s, char sep = ',') {
        auto i = s.find(sep);
        auto result = s.substr(0, i);
        s.remove_prefix(i == Text::npos ? s.size() : i + 1);
        return result;
    }

    static int number(Text s) {
        if (s.empty()) return 0;
        int n = 0;
        auto [end, ec] = std::from_chars(s.data(), s.data() + s.size(), n);
        return ec == std::errc{} && end == s.data() + s.size() ? n : 0;
    }

    static Text plating(Text s) {
        if (s == "PLATED" || s == "PTH") return "pth";
        if (s == "NONPLATED" || s == "NON_PLATED" || s == "NPTH") return "npth";
        if (s == "MIXEDPLATING" || s == "MIXED") return "mixed";
        return {};
    }

    void set_type(Text value, int line) {
        if (definition_line || value.empty() || (!type.empty() && type != value))
            reject(line, "Conflicting drill plating");
        else type = value;
    }

    void span(int a, int b, int line) {
        if (definition_line || a < 1 || b < a || (layers && (b > layers || (a == b && layers > 1))) ||
            (first && (first != a || last != b)))
            reject(line, "Conflicting drill span");
        else {
            first = a;
            last = b;
        }
    }

    void qualifiers(Text fields, Text kind, int line, bool aperture = false) {
        while (!fields.empty()) {
            auto value = field(fields);
            while (value.starts_with(' ') || value.starts_with('\t')) value.remove_prefix(1);
            while (value.ends_with(' ') || value.ends_with('\t')) value.remove_suffix(1);
            const auto declared = plating(value);
            if (!declared.empty() && declared != "mixed" && declared != kind && kind != "mixed")
                reject(line, "Conflicting drill plating");
            if (value.empty() || value == "UNKNOWN" || value.find_first_of("0123456789") != Text::npos ||
                (value == "BACKDRILL" && !first))
                reject(line, "Invalid drill layer span");
            if (value == "BLIND" || value == "BURIED") {
                // KiCad 10 writes TA.AperFunction,Plated,Buried,ViaDrill on both blind and buried drill files.
                const bool invalid = value == "BLIND"
                    ? (first == 1) == (last == layers)
                    : (aperture ? (first == 1 && last == layers) : (first == 1 || last == layers));
                if (!first || (layers && invalid))
                    reject(line, "Invalid drill layer span");
            }
        }
    }

    // The caller normalizes case. Only canonical constant strings survive this call.
    void function(Text fields, int line) {
        set_type(plating(field(fields)), line);
        const int a = number(field(fields));
        span(a, number(field(fields)), line);
        qualifiers(fields, type, line);
    }

    void comment(Text s, int line, bool body) {
        if (s.starts_with("#@!")) s.remove_prefix(3);
        while (s.starts_with(' ') || s.starts_with('\t')) s.remove_prefix(1);
        if (s.ends_with('*')) s.remove_suffix(1);
        auto key = field(s, s.starts_with("TYPE") || s.starts_with("DRILL_SPAN") ? '=' : ',');
        if (key == "TD" || key == "TD.APERFUNCTION") {
            attribute = {};
            attribute_line = 0;
        } else if (key == "TA.APERFUNCTION") {
            const auto next = plating(field(s));
            if (attribute_line > definition_line && attribute != next) reject(line, "Conflicting drill plating");
            attribute = next;
            attribute_line = line;
            if (body || attribute.empty() || attribute == "mixed") reject(line, "Unknown drill plating");
            qualifiers(s, attribute, line, true);
        } else if (key == "TF.FILEFUNCTION") {
            if (body || function_line) reject(line, "Ambiguous drill file function");
            function_line = line;
            function(s, line);
        } else if (key == "TYPE") {
            type_line = line;
            set_type(plating(s), line);
        } else if (key == "DRILL_SPAN") {
            span_line = line;
            const int a = number(field(s, '-'));
            span(a, number(s), line);
        } else if (key.starts_with("TA.APERFUNCTION") || key.starts_with("TF.FILEFUNCTION") ||
                   key.starts_with("DRILL_SPAN") || key.starts_with("TYPE ")) {
            reject(line, "Ambiguous drill file function");
        }
    }

    void finish() {
        if (attribute_line > definition_line) reject(attribute_line, "Unknown drill plating for unused attribute");
    }

    Text define(int line) {
        // A mixed file must identify each tool explicitly. Never infer the
        // next tool's plating from its predecessor or its diameter.
        if (type.empty() || type == "mixed") {
            if (attribute_line <= definition_line) reject(line, "Unknown drill plating");
        } else if (!attribute.empty() && attribute != type) {
            reject(attribute_line, "Conflicting drill plating");
        }
        definition_line = line;
        return attribute.empty() ? type : attribute;
    }
};

}  // namespace kr::detail
