// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#include "kr/kicad11_schema_preserve.hpp"

#include <algorithm>
#include <cmath>
#include <set>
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
        if ((child.head() == "property" && value(child) == "Reference") ||
            (child.head() == "fp_text" && value(child) == "reference"))
            ids.push_back(value(child, 2));
        if (descendants && child.is_list) collect_ids(child, ids, true);
    }
}

void constraint_targets(const Node& n, Targets& ids) {
    for (const auto& child : n.items) {
        const auto& key = child.head();
        if (key == "target" || key == "targets" || key == "items" || key == "item" || key == "object" ||
            key == "members" || key == "ref" || key == "target_uuid" || key == "object_uuid" ||
            key == "net" || key == "net_name") {
            for (std::size_t i = 1; i < child.size(); ++i)
                if (!child.items[i].is_list) ids.push_back(child.items[i].atom);
            collect_ids(child, ids, true);
        }
        if (child.is_list) constraint_targets(child, ids);
    }
}

std::optional<bool> lock_flag(const Node& flag) {
    if (flag.size() != 2) return std::nullopt;
    const auto state = value(flag);
    if (state == "yes" || state == "true" || state == "1") return true;
    if (state == "no" || state == "false" || state == "0") return false;
    return std::nullopt;
}

bool numbers(const Node* n, std::size_t count, bool positive = false) {
    if (!n || n->size() != count + 1) return false;
    for (std::size_t i = 1; i <= count; ++i) {
        double x = 0;
        if (!parse_number(value(*n, i), x) || !std::isfinite(x) || (positive && x <= 0)) return false;
    }
    return true;
}

bool read_mapping(const Node& n, PreviewPrimitive& p) {
    std::string pin = value(n), pad = value(n, 2);
    if (const auto* field = n.find("pin")) {
        pin = value(*field);
        const auto* dest = n.find("pad");
        if (!dest || dest->size() != 2 || field->size() != 2) return false;
        pad = value(*dest);
    }
    if (pin.empty() || pad.empty() || n.size() != 3) return false;
    p.pin_map.emplace_back(pin, pad);
    return true;
}

bool constraint(std::string_view key) {
    return key == "constraint" || key == "geometric_constraint" || key == "locked_constraint" ||
           key == "locked_geometric_constraint" || key == "rule_locked";
}

void scan(const Node& n, const Node& parent, const Targets& owners, std::size_t index, KiCad11Audit& audit) {
    const auto& h = n.head();
    auto record = [&](PreviewKind kind) -> PreviewPrimitive& {
        return audit.primitives.emplace_back(PreviewPrimitive{
            kind, n, owners, {PreviewSupport::Preserve, n.byte_start,
                              "Preview data preserved verbatim. Editing requires item 162."},
            {}, {}, {}, index, false});
    };
    auto malformed = [&](PreviewPrimitive& p) {
        p.diagnostic = {PreviewSupport::Malformed, n.byte_start, "Malformed " + h + ". Edit refused."};
    };
    if (h == "gr_ellipse" || h == "fp_ellipse") {
        auto& p = record(PreviewKind::Ellipse);
        const auto* radii = n.find("radius");
        if (!radii) radii = n.find("radii");
        if (!numbers(n.find("center"), 2) ||
            !(numbers(radii, 2, true) || (numbers(n.find("radius_x"), 1, true) &&
                                         numbers(n.find("radius_y"), 1, true))))
            malformed(p);
    } else if ((parent.head() == "stroke" && (h == "end_cap" || h == "end" || h == "cap")) ||
               (h == "cap" && (parent.head() == "gr_line" || parent.head() == "fp_line"))) {
        auto& p = record(PreviewKind::EndCap);
        p.cap = value(n);
        const auto* shape = n.find("shape");
        if (!shape) shape = n.find("cap");
        if (shape && shape->size() == 2) p.cap = value(*shape);
        if (p.cap.empty() || n.size() != 2) malformed(p);
        else if (p.cap != "flat" && p.cap != "square" && p.cap != "round" && p.cap != "butt")
            p.diagnostic = {PreviewSupport::UnknownStyle, n.byte_start,
                            "Unknown stroke cap preserved verbatim. Editing requires item 162."};
    } else if (h == "thieving" || h == "copper_thieving" || h == "thieving_array") {
        auto& p = record(PreviewKind::Thieving);
        const auto* array = n.find("array");
        if (n.size() < 2 || !n.items[1].is_list || n.find_all("array").size() > 1 ||
            (n.find("spacing") && !numbers(n.find("spacing"), 1, true)) ||
            (array && (!numbers(array, 2, true) || std::trunc(array->number_at(1)) != array->number_at(1) ||
                       std::trunc(array->number_at(2)) != array->number_at(2))))
            malformed(p);
    } else if (h == "pin_to_pad_map" || h == "pin_to_pad") {
        auto& p = record(PreviewKind::PinToPadMap);
        if (n.find("entry")) {
            for (const auto* entry : n.find_all("entry"))
                if (!read_mapping(*entry, p)) malformed(p);
        } else if (!read_mapping(n, p)) malformed(p);
    } else if (h == "scale" && parent.head() == "footprint") {
        auto& p = record(PreviewKind::FootprintScale);
        p.targets.clear();
        collect_ids(parent, p.targets, true);
        const Node* xyz = n.find("xyz");
        const Node& factors = xyz ? *xyz : n;
        if (parent.find_all("scale").size() != 1 || (xyz && n.size() != 2) ||
            factors.size() < 2 || factors.size() > 4 || !numbers(&factors, factors.size() - 1, true)) {
            p.diagnostic = {PreviewSupport::InvalidScale, n.byte_start, "Invalid footprint scale. Edit refused."};
        } else {
            for (std::size_t i = 1; i < factors.size(); ++i) p.scale.push_back(factors.number_at(i));
            if (std::any_of(p.scale.begin(), p.scale.end(), [](double x) { return x != 1; }))
                p.diagnostic = {PreviewSupport::ScaledFootprint, n.byte_start,
                                "Scaled footprint. Editing requires item 162."};
        }
    } else if (constraint(h)) {
        auto& p = record(PreviewKind::Constraint);
        const bool rule_flag = h == "rule_locked" && !value(n).empty();
        bool is_locked = h == "locked_constraint" || h == "locked_geometric_constraint" ||
                         (h == "rule_locked" && !rule_flag);
        const auto* flag = rule_flag ? &n : n.find("locked");
        constraint_targets(n, p.targets);
        for (std::size_t i = 1; !rule_flag && i < n.size(); ++i) {
            if (n.items[i].is_list) continue;
            if (!n.items[i].quoted && value(n, i) == "locked") is_locked = true;
            else p.targets.push_back(value(n, i));
        }
        // A constraint's own UUID never binds an otherwise untargeted lock.
        p.unbound = p.targets.empty();
        const bool empty_target = std::find(p.targets.begin(), p.targets.end(), "") != p.targets.end();
        collect_ids(n, p.targets, false);
        const auto state = flag ? lock_flag(*flag) : std::optional<bool>(is_locked);
        if (n.size() == 1 || empty_target || n.find_all("locked").size() > 1 ||
            !state || (is_locked && !*state))
            malformed(p);
        else if (*state)
            p.diagnostic = {PreviewSupport::LockedConstraint, n.byte_start,
                            "Locked geometric constraint. Editing requires item 162."};
    }

    if (std::none_of(n.items.begin(), n.items.end(), [](const auto& c) { return c.is_list; })) return;
    Targets nested = owners;
    collect_ids(n, nested, false);
    for (const auto& child : n.items)
        if (child.is_list) scan(child, n, nested, index, audit);
}

KiCad11Audit inspect(const Node& root) {
    KiCad11Audit audit;
    for (std::size_t i = 1; i < root.size(); ++i)
        if (root.items[i].is_list) scan(root.items[i], root, {}, i, audit);
    return audit;
}

void relocate(Node& n, std::size_t offset, int lines) {
    n.byte_start += offset;
    n.byte_end += offset;
    n.line += lines;
    for (auto& child : n.items) relocate(child, offset, lines);
}
}  // namespace

bool detail::preview_version(int version, UnknownBoardToken policy) {
    return policy == UnknownBoardToken::Preview &&
           (version == kKiCad1099NightlyBoardVersion || version == 20270101);
}

bool detail::preview_record(std::string_view h) {
    return h == "gr_ellipse" || h == "thieving" || h == "copper_thieving" || h == "thieving_array" ||
           h == "pin_to_pad" || h == "pin_to_pad_map" || constraint(h);
}

void detail::inspect_preview(KiCadPcb& pcb, UnknownBoardToken policy) {
    auto audit = inspect(pcb.root);
    if (policy == UnknownBoardToken::Preview || !audit.primitives.empty())
        pcb.preview = std::make_shared<KiCad11Audit>(std::move(audit));
}

KiCad11Audit detail::inspect_preview_record(std::string_view bytes, std::size_t offset, int line,
                                           std::size_t index) {
    auto record = parse_kicad_sexpr(bytes);
    relocate(record, offset, line - 1);
    KiCad11Audit audit;
    scan(record, {}, {}, index, audit);
    return audit;
}

std::size_t KiCad11Audit::count(PreviewKind kind) const {
    return std::count_if(primitives.begin(), primitives.end(), [=](const auto& p) { return p.kind == kind; });
}

KiCad11Schema::KiCad11Schema(std::string bytes) : bytes_(std::move(bytes)) {
    const auto root = parse_kicad_sexpr(bytes_);
    if (root.head() != "kicad_pcb") throw ParseError("Expected kicad_pcb", root.line);
    if (auto* schema = root.find("version")) version_ = schema->atom_at(1);
    audit_ = inspect(root);
}

std::optional<PreviewDiagnostic> KiCad11Schema::check_mutation(std::string_view target) const {
    return audit_.check_mutation(target);
}

std::optional<PreviewDiagnostic> KiCad11Audit::check_mutation(std::string_view target) const {
    for (const auto& p : primitives) {
        const auto code = p.diagnostic.code;
        if (code == PreviewSupport::Preserve || code == PreviewSupport::UnknownStyle) continue;
        if (code == PreviewSupport::Malformed || code == PreviewSupport::InvalidScale ||
            target.empty() || p.unbound || p.targets.empty() ||
            std::find(p.targets.begin(), p.targets.end(), target) != p.targets.end())
            return p.diagnostic;
    }
    return std::nullopt;
}

namespace {
using Names = std::set<std::string>;

void collect_nets(const Node& n, Names& nets) {
    if (n.head() == "net" || n.head() == "net_name") {
        for (std::size_t i = 1; i < n.size(); ++i)
            if (!value(n, i).empty()) nets.insert(value(n, i));
    }
    for (const auto& child : n.items)
        if (child.is_list) collect_nets(child, nets);
}

void collect_bindings(const Node& record, Names& available) {
    if (constraint(record.head())) return;
    Targets ids;
    collect_ids(record, ids, false);
    for (const auto& id : ids)
        if (!id.empty()) available.insert(id);
    for (const auto& child : record.items)
        if (child.is_list) collect_bindings(child, available);
}

bool targets_object(const Node& record, const Names& targets) {
    Targets ids;
    collect_ids(record, ids, true);
    return std::any_of(ids.begin(), ids.end(), [&](const auto& id) { return targets.contains(id); });
}

// Freeze the complete owner, including UUID, parent transform and any future fields.
// Also freeze external targets and their nets. Compare in file order, with multiplicity.
// This checks the actual patches, including pad edits and raw inserts, before file I/O.
struct ProtectedRecords {
    Names targets;
    Names nets;
    bool global = false;

    explicit ProtectedRecords(const KiCadPcb& board) {
        Names available;
        collect_bindings(board.root, available);
        for (const auto& net : board.nets)
            if (!net.name.empty()) available.insert(net.name);
        for (const auto& p : board.preview->primitives) {
            const auto code = p.diagnostic.code;
            if (code == PreviewSupport::Malformed || code == PreviewSupport::InvalidScale)
                throw std::invalid_argument(p.diagnostic.message + " Line " + std::to_string(p.fields.line));
            if (code != PreviewSupport::ScaledFootprint && code != PreviewSupport::LockedConstraint) continue;
            global |= p.unbound || std::none_of(p.targets.begin(), p.targets.end(), [&](const auto& id) {
                return available.contains(id);
            });
            targets.insert(p.targets.begin(), p.targets.end());
            collect_nets(board.root.items[p.top_level_index], nets);
        }
        for (const auto& record : board.root.items)
            if (targets_object(record, targets)) collect_nets(record, nets);
        for (const auto& net : board.nets) {
            const auto id = std::to_string(net.id);
            if (nets.contains(id) || nets.contains(net.name) || targets.contains(net.name)) {
                nets.insert(id);
                nets.insert(net.name);
            }
        }
    }

    std::vector<std::string_view> frozen(const KiCadPcb& board) const {
        std::set<std::size_t> owners;
        for (const auto& p : board.preview->primitives) owners.insert(p.top_level_index);
        std::vector<std::string_view> result;
        for (std::size_t i = 1; i < board.root.size(); ++i) {
            const auto& item = board.root.items[i];
            const auto& h = item.head();
            bool keep = global || owners.contains(i) || h == "version" || h == "layers" || h == "setup" ||
                        targets_object(item, targets);
            if (!keep && !targets.empty()) {
                Names used;
                collect_nets(item, used);
                const bool copper = h == "segment" || h == "arc" || h == "via" || h == "zone";
                keep = (copper && used.empty()) || std::any_of(used.begin(), used.end(), [&](const auto& net) {
                    return nets.contains(net) || targets.contains(net);
                });
            }
            if (keep)
                result.push_back(std::string_view(board.raw_text).substr(item.byte_start, item.byte_end - item.byte_start));
        }
        return result;
    }
};
}  // namespace

void detail::check_preview_output(const KiCadPcb& board, std::string_view output) {
    const ProtectedRecords guard(board);
    const auto candidate = read_kicad_pcb(output, UnknownBoardToken::Preview);
    if (guard.frozen(board) != guard.frozen(candidate))
        throw std::invalid_argument("KiCad 11 edit refused. The edit changes a preview record, a locked "
                                    "constraint or a scaled footprint. Full editing requires item 162.");
}
}  // namespace kr
