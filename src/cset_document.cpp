// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#include "kr/cset_xnet_templates.hpp"
#include "rule_json.hpp"

#include <array>
#include <charconv>
#include <cmath>

namespace kr {
namespace {
using namespace rule_json;
constexpr std::array field_names{
    "MinDelayPs", "MaxDelayPs", "RelativeDelayPs", "StaticPhasePs", "StaticPhaseUm",
    "DynamicPhasePs", "DynamicPhaseUm", "WindowUm", "MaxSkewPs", "DiffImpedanceOhm",
    "MaxViaCount", "MaxStubUm", "Topology", "MinWidthUm", "PreferredWidthUm", "MaxWidthUm",
    "ViaList", "LayerList", "DiffWidthUm", "DiffGapUm", "NeckWidthUm", "NeckGapUm",
    "MaxNeckUm", "LineUm", "PadUm", "ViaUm", "ShapeUm", "PadToPadUm", "CopperToEdgeUm",
    "PeerClass", "ClassClearanceUm"};
static_assert(field_names.size() == static_cast<size_t>(CSetField::ClassClearanceUm) + 1);
constexpr std::array scopes{"NetClass", "Bus", "DiffPair", "XNet"};
constexpr std::array kinds{"ECSet", "PCSet", "SCSet"};
constexpr std::array parts{"series_resistor", "ac_capacitor", "resistor_pack", "common_mode_choke",
                           "ferrite", "unknown", "active"};

template<class T, size_t N>
T lookup(const std::array<const char*, N>& names, const std::string& name) {
    const auto it = std::find(names.begin(), names.end(), name);
    if (it == names.end()) throw std::invalid_argument("Unknown set entry " + name);
    return static_cast<T>(it - names.begin());
}

std::string quote(const std::string& s) {
    if (std::ranges::any_of(s, [](unsigned char ch) { return ch < 32; }))
        throw std::invalid_argument("Remove control characters from the set.");
    return quote_kicad_string(s);
}

std::string number(double n) {
    if (!std::isfinite(n)) throw std::invalid_argument("Invalid set number.");
    char buf[64];
    return {buf, std::to_chars(buf, buf + sizeof(buf), n == 0 ? 0.0 : n).ptr};
}

template<class Range, class Emit>
std::string array_text(const Range& items, Emit emit) {
    std::string s = "[";
    for (const auto& entry : items) {
        if (s.size() > 1) s += ',';
        s += emit(entry);
    }
    return s + "]";
}

std::string write_fields(const CSetFields& fields) {
    std::string s = "{";
    for (const auto& [key, value] : fields) {
        if (s.size() > 1) s += ',';
        s += quote(cset_field_name(key)) + ":" + cset_value_text(value);
    }
    return s + "}";
}

CSetFields read_fields(const Value& row) {
    CSetFields out;
    for (const auto& [name, v] : get(row, "fields", Kind::Object).obj_val) {
        auto& field = out[lookup<CSetField>(field_names, name)];
        if (v.kind == Kind::Number) field = v.num_val;
        else if (v.kind == Kind::Array) {
            std::vector<std::string> list;
            for (const auto& item : v.arr_val) list.push_back(text(item));
            field = std::move(list);
        } else field = text(v);
    }
    return out;
}
} // namespace

std::string cset_field_name(CSetField f) { return field_names.at(static_cast<size_t>(f)); }
std::string cset_scope_name(CSetScope s) { return scopes.at(static_cast<size_t>(s)); }

std::string cset_value_text(const CSetValue& value) {
    if (auto n = std::get_if<double>(&value)) return number(*n);
    if (auto s = std::get_if<std::string>(&value)) return quote(*s);
    return array_text(std::get<std::vector<std::string>>(value), quote);
}

std::string passive_kind_name(PassiveKind kind) {
    if (kind < PassiveKind::SeriesResistor || kind > PassiveKind::Ferrite) return {};
    return parts.at(static_cast<size_t>(kind));
}

std::string passive_approval_json(const PassiveApproval& t) {
    if (t.kind < PassiveKind::SeriesResistor || t.kind > PassiveKind::Active)
        throw std::invalid_argument("Unknown part function.");
    std::vector<std::string> channels;
    for (const auto& [a, b, delay] : t.channels)
        channels.push_back("[" + quote(std::min(a, b)) + "," + quote(std::max(a, b)) +
                           (delay ? "," + number(*delay) : "") + "]");
    std::ranges::sort(channels);
    return R"({"ref":)" + quote(t.ref) + R"(,"library":)" + quote(t.library_id) + R"(,"value":)" +
           quote(t.value) + R"(,"kind":)" + quote(parts.at(static_cast<size_t>(t.kind))) +
           R"(,"channels":)" + array_text(channels, std::identity{}) + "}";
}

std::string CSetDocument::to_json() const {
    const auto defs = array_text(templates, [](const auto& entry) {
        const auto& [name, def] = entry;
        return R"({"name":)" + quote(name) + R"(,"kind":)" + quote(kinds.at(static_cast<size_t>(def.kind))) +
               R"(,"parent":)" + quote(def.parent) + R"(,"fields":)" + write_fields(def.fields) + "}";
    });
    const auto links = array_text(bindings, [](const auto& entry) {
        const auto& [target, bind] = entry;
        return R"({"scope":)" + quote(cset_scope_name(target.scope)) + R"(,"name":)" + quote(target.name) +
               R"(,"kind":)" + quote(kinds.at(static_cast<size_t>(target.kind))) + R"(,"template":)" +
               quote(bind.name) + R"(,"members":)" + array_text(bind.members, quote) +
               R"(,"fields":)" + write_fields(bind.local) + "}";
    });
    std::vector<std::string> tables;
    for (const auto& t : approvals) tables.push_back(passive_approval_json(t));
    std::ranges::sort(tables);
    return R"({"schema_version":1,"templates":)" + defs + R"(,"bindings":)" + links +
           R"(,"approvals":)" + array_text(tables, std::identity{}) + "}";
}

CSetDocument CSetDocument::from_json(std::string_view json) {
    using namespace rule_json;
    const auto root = parse(json, {"schema_version", "templates", "bindings", "approvals"});
    CSetDocument doc;
    for (const auto& row : get(root, "templates", Kind::Array).arr_val) {
        fields(row, {"name", "kind", "parent", "fields"});
        CSetTemplate def{lookup<CSetKind>(kinds, text(row, "kind")), get(row, "parent", Kind::String).str_val,
                         read_fields(row)};
        if (!doc.templates.emplace(text(row, "name"), std::move(def)).second)
            throw std::invalid_argument("Duplicate template.");
    }
    for (const auto& row : get(root, "bindings", Kind::Array).arr_val) {
        fields(row, {"scope", "kind", "name", "template", "members", "fields"});
        CSetTarget target{lookup<CSetScope>(scopes, text(row, "scope")), text(row, "name"),
                          lookup<CSetKind>(kinds, text(row, "kind"))};
        CSetBinding binding{text(row, "template"), read_fields(row)};
        for (const auto& net : get(row, "members", Kind::Array).arr_val)
            if (!binding.members.insert(text(net)).second) throw std::invalid_argument("Duplicate member.");
        if (!doc.bindings.emplace(target, std::move(binding)).second)
            throw std::invalid_argument("Duplicate binding.");
    }
    for (const auto& row : get(root, "approvals", Kind::Array).arr_val) {
        fields(row, {"ref", "library", "value", "kind", "channels"});
        PassiveApproval table{text(row, "ref"), text(row, "library"), text(row, "value"),
                              lookup<PassiveKind>(parts, text(row, "kind")), {}};
        for (const auto& pair : get(row, "channels", Kind::Array).arr_val) {
            const auto& pins = pair.arr_val;
            if (pins.size() != 2 && (pins.size() != 3 || pins[2].kind != Kind::Number))
                throw std::invalid_argument("Specify two pins and an optional delay in ps.");
            PassiveChannel channel{text(pins[0]), text(pins[1])};
            if (pins.size() == 3) channel.delay_ps = pins[2].num_val;
            table.channels.push_back(std::move(channel));
        }
        doc.approvals.push_back(std::move(table));
    }
    return doc;
}
} // namespace kr
