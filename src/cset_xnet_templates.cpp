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
    if (f < F::MinDelayPs || f > F::ShapeUm || family(f) != kind)
        throw std::invalid_argument("wrong constraint family");
    if (f == F::Topology) {
        const auto* text = std::get_if<std::string>(&value);
        if (!text || text->empty()) throw std::invalid_argument("invalid topology");
    } else if (f == F::ViaList) {
        const auto* list = std::get_if<std::vector<std::string>>(&value);
        if (!list || list->empty() || std::ranges::find(*list, "") != list->end())
            throw std::invalid_argument("invalid via list");
    } else {
        auto number = std::get_if<double>(&value);
        if (!number || !std::isfinite(*number) || *number < 0 ||
            (*number == 0 && (f == F::WindowUm || kind == CSetKind::PCSet)))
            throw std::invalid_argument("invalid constraint value");
        if (floors.contains(f) && *number < floors.at(f))
            throw std::invalid_argument("below fabrication floor");
    }
}

std::string passive_name(PassiveKind kind) {
    switch (kind) {
    case PassiveKind::SeriesResistor:
        return "series_resistor";
    case PassiveKind::AcCapacitor:
        return "ac_capacitor";
    case PassiveKind::ResistorPack:
        return "resistor_pack";
    case PassiveKind::CommonModeChoke:
        return "common_mode_choke";
    case PassiveKind::Ferrite:
        return "ferrite";
    default:
        return {};
    }
}
} // namespace

CSetLibrary::CSetLibrary(double width, double clearance, std::map<F, double> floors)
    : floors_(std::move(floors)) {
    if (!std::isfinite(width) || !std::isfinite(clearance) || width <= 0 || clearance < 0)
        throw std::invalid_argument("invalid fabrication floors");
    for (const auto& [field, value] : floors_)
        if (!std::isfinite(value) || value < 0 || field == F::ViaList || field == F::Topology)
            throw std::invalid_argument("invalid field floor");
    for (auto f : {F::MinWidthUm, F::PreferredWidthUm, F::MaxWidthUm, F::DiffWidthUm, F::NeckWidthUm})
        floors_[f] = std::max(floors_[f], width);
    for (auto f : {F::DiffGapUm, F::NeckGapUm, F::LineUm, F::PadUm, F::ViaUm, F::ShapeUm})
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
    return view;
}

void CSetLibrary::publish(State next) {
    for (const auto& [name, def] : next.templates)
        evaluate(next, def.kind, {name, {}});
    for (const auto& [target, binding] : next.bindings)
        evaluate(next, target.kind, binding);
    past_.push_back(std::move(live_));
    live_ = std::move(next);
    future_.clear();
}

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

PassiveDiscovery discover_passive_xnets(const KiCadPcb& pcb, const std::vector<PassiveApproval>& tables) {
    PassiveDiscovery result;
    std::map<std::string, const PassiveApproval*> approved;
    for (const auto& t : tables)
        if (!approved.emplace(t.ref, &t).second) result.refused[t.ref] = "duplicate approval";
    std::map<std::string, const KiCadFootprint*> parts;
    for (const auto& fp : pcb.footprints)
        if (!parts.emplace(fp.reference, &fp).second) result.refused[fp.reference] = "duplicate instance";
    for (const auto& [ref, t] : approved)
        if (!parts.contains(ref)) result.refused[ref] = "missing instance";

    struct Edge {
        std::string to;
        XSignalSeriesComponentSpec hop;
    };
    std::map<std::string, std::vector<Edge>> graph;
    for (const auto& [ref, fp] : parts) {
        if (result.refused.contains(ref)) continue;
        if (!approved.contains(ref)) {
            result.refused[ref] = "unapproved";
            continue;
        }
        const auto& t = *approved.at(ref);
        auto kind = passive_name(t.kind);
        if (kind.empty() || ref.empty() || fp->dnp || t.library_id.empty() || t.value.empty() ||
            fp->library_id != t.library_id || fp->value != t.value || t.channels.empty()) {
            result.refused[ref] = "unsupported or mismatched part";
            continue;
        }
        std::map<std::string, std::string> nets;
        for (const auto& pad : fp->pads) {
            if ((!pad.pin_type.empty() && pad.pin_type != "passive" && pad.pin_type != "unspecified") ||
                !nets.emplace(pad.pad_number, pad.net_name).second)
                result.refused[ref] = "active or ambiguous pin";
        }
        std::set<std::string> used;
        for (const auto& [a, b, delay] : t.channels) {
            if (a.empty() || b.empty() || !used.insert(a).second || !used.insert(b).second ||
                nets[a].empty() || nets[b].empty() || nets[a] == nets[b] ||
                (delay && (!std::isfinite(*delay) || *delay < 0)))
                result.refused[ref] = "invalid channel";
        }
        if (result.refused.contains(ref)) continue;
        for (const auto& [a, b, delay] : t.channels) {
            graph[nets[a]].push_back({nets[b], {ref, kind, a, b, delay}});
            graph[nets[b]].push_back({nets[a], {ref, kind, b, a, delay}});
        }
    }

    std::set<std::string> visited;
    for (const auto& [root, edges] : graph) {
        if (!visited.insert(root).second) continue;
        std::vector<std::string> component{root}, ends;
        for (std::size_t i = 0; i < component.size(); ++i) {
            const auto& neighbours = graph.at(component[i]);
            if (neighbours.size() == 1) ends.push_back(component[i]);
            for (const auto& e : neighbours)
                if (visited.insert(e.to).second) component.push_back(e.to);
        }
        if (ends.size() != 2 ||
            std::ranges::any_of(component, [&](const auto& n) { return graph.at(n).size() > 2; })) {
            for (const auto& n : component)
                for (const auto& e : graph.at(n))
                    result.refused[e.hop.ref + "." + e.hop.in_pin] = "branch or cycle";
            continue;
        }
        PassiveXNet path;
        std::string prev, net = std::min(ends[0], ends[1]);
        while (true) {
            path.nets.push_back(net);
            const auto& neighbours = graph.at(net);
            auto edge = std::ranges::find_if(neighbours, [&](const Edge& e) { return e.to != prev; });
            if (edge == neighbours.end()) break;
            path.hops.push_back(edge->hop);
            prev = net;
            net = edge->to;
        }
        result.paths.push_back(std::move(path));
    }
    return result;
}
} // namespace kr
