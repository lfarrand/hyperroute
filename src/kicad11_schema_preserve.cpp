// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#include "kr/kicad11_schema_preserve.hpp"

#include <algorithm>
#include <cmath>
#include <utility>

namespace kr {
namespace {
using Node = KiCadSExpr;
using Targets = std::vector<std::string>;

std::string value(const Node& n, std::size_t i = 1) {
    return n.size() > i && !n.items[i].is_list ? n.items[i].atom : "";
}

void collect_ids(const Node& n, Targets& ids, bool descendants) {
    for (const auto& child : n.items) {
        if (child.head() == "uuid" || child.head() == "tstamp" || child.head() == "id" ||
            child.head() == "reference")
            ids.push_back(value(child));
        if (child.head() == "property" && value(child) == "Reference") ids.push_back(value(child, 2));
        if (descendants && child.is_list) collect_ids(child, ids, true);
    }
}

void constraint_targets(const Node& n, Targets& ids) {
    for (const auto& child : n.items) {
        const auto& key = child.head();
        if (key == "target" || key == "targets" || key == "items" || key == "item" || key == "object" ||
            key == "members" || key == "ref" || key == "target_uuid" || key == "object_uuid") {
            for (std::size_t i = 1; i < child.size(); ++i)
                if (!child.items[i].is_list) ids.push_back(child.items[i].atom);
            collect_ids(child, ids, true);
        }
        if (child.is_list) constraint_targets(child, ids);
    }
}

bool locked(const Node& n) {
    const auto* flag = n.find("locked");
    if (n.head() == "locked_constraint") return true;
    for (const auto& item : n.items)
        if (!item.is_list && !item.quoted && item.atom == "locked") return true;
    return flag && value(*flag) != "no" && value(*flag) != "false" && value(*flag) != "0";
}

void scan(const Node& n, const Node& parent, const Targets& owners, std::vector<PreviewPrimitive>& result) {
    const auto& h = n.head();
    auto record = [&](PreviewKind kind) -> PreviewPrimitive& {
        return result.emplace_back(PreviewPrimitive{
            kind,
            n,
            owners,
            {PreviewSupport::Preserve, n.byte_start, "Recognized preview primitive, preserved verbatim"},
            {},
            {}});
    };
    if (h == "gr_ellipse" || h == "fp_ellipse") {
        record(PreviewKind::Ellipse);
    } else if (h == "end_cap" && parent.head() == "stroke") {
        auto& p = record(PreviewKind::EndCap);
        p.cap = value(n);
        if (p.cap != "flat" && p.cap != "square" && p.cap != "round")
            p.diagnostic = {PreviewSupport::UnknownStyle, n.byte_start,
                            "Unknown stroke cap preserved verbatim"};
    } else if (h == "thieving") {
        record(PreviewKind::Thieving);
    } else if (h == "pin_to_pad_map") {
        record(PreviewKind::PinToPadMap);
    } else if (h == "scale" && parent.head() == "footprint") {
        auto& p = record(PreviewKind::FootprintScale);
        p.targets.clear();
        collect_ids(parent, p.targets, true);
        const Node& factors = n.find("xyz") ? *n.find("xyz") : n;
        for (std::size_t i = 1; i < factors.size(); ++i) {
            double x = 0;
            if (!parse_number(value(factors, i), x) || !std::isfinite(x) || x <= 0) break;
            p.scale.push_back(x);
        }
        if (p.scale.empty() || p.scale.size() > 3 || p.scale.size() + 1 != factors.size())
            p.diagnostic = {PreviewSupport::InvalidScale, n.byte_start,
                            "Invalid footprint scale, edit refused"};
        else if (std::any_of(p.scale.begin(), p.scale.end(), [](double x) { return x != 1; }))
            p.diagnostic = {PreviewSupport::ScaledFootprint, n.byte_start, "Scaled footprint, edit refused"};
    } else if (h == "constraint" || h == "locked_constraint") {
        auto& p = record(PreviewKind::Constraint);
        collect_ids(n, p.targets, false);
        constraint_targets(n, p.targets);
        for (std::size_t i = 1; i < n.size(); ++i)
            if (!value(n, i).empty() && value(n, i) != "locked") p.targets.push_back(value(n, i));
        if (locked(n))
            p.diagnostic = {PreviewSupport::LockedConstraint, n.byte_start,
                            "Locked geometric constraint, edit refused"};
    }

    Targets nested = owners;
    if (h != "kicad_pcb") collect_ids(n, nested, false);
    for (const auto& child : n.items)
        if (child.is_list) scan(child, n, nested, result);
}
}  // namespace

KiCad11Schema::KiCad11Schema(std::string bytes) : bytes_(std::move(bytes)) {
    const auto root = parse_kicad_sexpr(bytes_);
    if (root.head() != "kicad_pcb") throw ParseError("Expected kicad_pcb", root.line);
    if (auto* schema = root.find("version")) version_ = schema->atom_at(1);
    scan(root, root, {}, primitives_);
}

std::optional<PreviewDiagnostic> KiCad11Schema::check_mutation(std::string_view target) const {
    for (const auto& p : primitives_) {
        const auto code = p.diagnostic.code;
        if (code == PreviewSupport::Preserve || code == PreviewSupport::UnknownStyle) continue;
        if (target.empty() || p.targets.empty() ||
            std::find(p.targets.begin(), p.targets.end(), target) != p.targets.end())
            return p.diagnostic;
    }
    return std::nullopt;
}
}  // namespace kr
