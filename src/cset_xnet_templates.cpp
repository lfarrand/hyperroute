// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#include "kr/cset_xnet_templates.hpp"

#include <algorithm>
#include <cmath>
#include <stdexcept>

namespace kr {
namespace {
using F = CSetField;

CSetKind family(F f) {
    if (f <= F::Topology) return CSetKind::ECSet;
    return f <= F::MaxNeckUm ? CSetKind::PCSet : CSetKind::SCSet;
}

void validate(CSetKind kind, F f, const CSetValue& value, const std::map<F, double>& floors) {
    if (f < F::MinDelayPs || f > F::ClassClearanceUm || family(f) != kind)
        throw std::invalid_argument("wrong constraint family");
    if (f == F::Topology || f == F::PeerClass) {
        const auto* text = std::get_if<std::string>(&value);
        if (!text || text->empty()) throw std::invalid_argument("invalid constraint text");
    } else if (f == F::ViaList || f == F::LayerList) {
        const auto* list = std::get_if<std::vector<std::string>>(&value);
        if (!list || list->empty() || std::ranges::find(*list, "") != list->end())
            throw std::invalid_argument("invalid via or layer list");
    } else {
        auto number = std::get_if<double>(&value);
        if (!number || !std::isfinite(*number) || *number < 0 ||
            (f == F::MaxViaCount && (*number > 2147483647 || std::trunc(*number) != *number)) ||
            (*number == 0 && (f == F::WindowUm || f == F::DiffImpedanceOhm || kind == CSetKind::PCSet)))
            throw std::invalid_argument("invalid constraint value");
        if (floors.contains(f) && *number < floors.at(f))
            throw std::invalid_argument("below fabrication floor for " + cset_field_name(f));
    }
}

} // namespace

CSetLibrary::CSetLibrary(double width, double clearance, std::map<F, double> floors)
    : floors_(std::move(floors)) {
    if (!std::isfinite(width) || !std::isfinite(clearance) || width <= 0 || clearance < 0)
        throw std::invalid_argument("invalid fabrication floors");
    for (const auto& [field, value] : floors_)
        if (!std::isfinite(value) || value < 0 || field == F::ViaList || field == F::LayerList ||
            field == F::PeerClass || field == F::Topology)
            throw std::invalid_argument("invalid field floor");
    for (auto f : {F::MinWidthUm, F::PreferredWidthUm, F::MaxWidthUm, F::DiffWidthUm, F::NeckWidthUm})
        floors_[f] = std::max(floors_[f], width);
    for (auto f : {F::DiffGapUm, F::NeckGapUm, F::LineUm, F::PadUm, F::ViaUm, F::ShapeUm,
                   F::PadToPadUm, F::CopperToEdgeUm, F::ClassClearanceUm})
        floors_[f] = std::max(floors_[f], clearance);
}

CSetView CSetLibrary::evaluate(const State& state, CSetKind kind, const Binding& binding) const {
    CSetView view;
    std::set<std::string> seen;
    for (auto name = binding.name; !name.empty();) {
        auto it = state.templates.find(name);
        if (it == state.templates.end() || it->second.kind != kind || !seen.insert(name).second)
            throw std::invalid_argument("missing, incompatible or cyclic template: " + name);
        for (const auto& [field, value] : it->second.fields) {
            validate(kind, field, value, floors_);
            view.try_emplace(field, CSetCell{value, value, name});
        }
        name = it->second.parent;
    }
    for (const auto& [field, value] : binding.local) {
        validate(kind, field, value, floors_);
        auto& cell = view[field];
        cell.effective = value;
        cell.overridden = true;
    }
    check_ranges(view);
    return view;
}

void CSetLibrary::check(const CSetDocument& doc, const CSetTarget& target) const {
    evaluate(doc, target.kind, doc.bindings.at(target));
}

void CSetLibrary::check_ranges(const CSetView& view) {
    auto order = [&](F lo, F hi) {
        if (view.contains(lo) && view.contains(hi) &&
            std::get<double>(view.at(lo).effective) > std::get<double>(view.at(hi).effective))
            throw std::invalid_argument("inverted constraint range");
    };
    order(F::MinDelayPs, F::MaxDelayPs);
    order(F::MinWidthUm, F::MaxWidthUm);
    order(F::MinWidthUm, F::PreferredWidthUm);
    order(F::PreferredWidthUm, F::MaxWidthUm);
    order(F::NeckWidthUm, F::DiffWidthUm);
    order(F::NeckGapUm, F::DiffGapUm);
    if (view.contains(F::PeerClass) != view.contains(F::ClassClearanceUm))
        throw std::invalid_argument("Specify the peer class and its clearance together.");
}

void CSetLibrary::publish(State next) {
    for (const auto& [name, def] : next.templates) {
        if (name.empty() || def.kind < CSetKind::ECSet || def.kind > CSetKind::SCSet)
            throw std::invalid_argument("invalid template");
        evaluate(next, def.kind, {name, {}});
    }
    for (const auto& [target, binding] : next.bindings) {
        if (target.name.empty() || binding.name.empty() || target.scope < CSetScope::NetClass ||
            target.scope > CSetScope::XNet)
            throw std::invalid_argument("invalid binding");
        evaluate(next, target.kind, binding);
    }
    past_.push_back(std::move(live_));
    live_ = std::move(next);
    future_.clear();
}

void CSetLibrary::replace(CSetDocument document) { publish(std::move(document)); }

void CSetLibrary::define(std::string name, CSetTemplate def) {
    if (name.empty()) throw std::invalid_argument("empty template");
    auto next = live_;
    next.templates[std::move(name)] = std::move(def);
    publish(std::move(next));
}
void CSetLibrary::attach(CSetTarget target, std::string name, CSetFields local) {
    if (target.name.empty() || name.empty()) throw std::invalid_argument("empty binding");
    auto next = live_;
    next.bindings[std::move(target)] = {std::move(name), std::move(local)};
    publish(std::move(next));
}
void CSetLibrary::override_fields(const CSetTarget& target, const CSetFields& patch) {
    auto next = live_;
    for (const auto& [field, value] : patch)
        next.bindings.at(target).local[field] = value;
    publish(std::move(next));
}
void CSetLibrary::reset(const CSetTarget& target, std::optional<F> field) {
    auto next = live_;
    auto& local = next.bindings.at(target).local;
    if (field)
        local.erase(*field);
    else
        local.clear();
    publish(std::move(next));
}
CSetView CSetLibrary::resolve(const CSetTarget& target) const {
    return evaluate(live_, target.kind, live_.bindings.at(target));
}
CSetView CSetLibrary::diff(const CSetTarget& target) const {
    auto view = resolve(target);
    std::erase_if(view, [](const auto& entry) { return !entry.second.differs(); });
    return view;
}
bool CSetLibrary::undo() {
    if (past_.empty()) return false;
    future_.push_back(std::move(live_));
    live_ = std::move(past_.back());
    past_.pop_back();
    return true;
}
bool CSetLibrary::redo() {
    if (future_.empty()) return false;
    past_.push_back(std::move(live_));
    live_ = std::move(future_.back());
    future_.pop_back();
    return true;
}

} // namespace kr
