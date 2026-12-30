// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#include "kr/context_properties_dock.hpp"
#include "kr/cad_console_strokes.hpp"

#include <algorithm>
#include <set>
#include <utility>

namespace kr::inspector {
namespace {
using enum Field;

bool length(Field f) {
    return f == Width || f == Gap || f == Grid || f == Clearance || f == Drill;
}

bool valid(Field field, std::string_view s) {
    if (length(field)) {
        if (!(s.ends_with("mm") || s.ends_with("mil") || s.ends_with("um"))) return false;
        auto nm = cad::distance_nm(s);
        return nm && *nm > 0;
    }
    if (field == Locked) return s == "true" || s == "false";
    if (field == Angle) return s == "45" || s == "90" || s == "free";
    if (s.empty() || std::any_of(s.begin(), s.end(), [](unsigned char c) { return c < 32 || c == 127; }))
        return false;
    return field == Text || (s != "<Mixed>" && s.front() != ' ' && s.back() != ' ');
}

bool applies(Kind kind, Field field) {
    switch (field) {
    case Layer:
    case Locked:
        return true;
    case NetClass:
        return kind == Kind::Track || kind == Kind::Via || kind == Kind::Pad || kind == Kind::Zone;
    case Width:
        return kind == Kind::Track || kind == Kind::Text;
    case ViaStructure:
        return kind == Kind::Via;
    case Drill:
        return kind == Kind::Via || kind == Kind::Pad;
    case Text:
        return kind == Kind::Text;
    case Clearance:
        return kind == Kind::Zone || kind == Kind::Pad;
    default:
        return false;
    }
}

bool equivalent(Field field, std::string_view a, std::string_view b) {
    if (a == b) return true;
    return length(field) && valid(field, a) && valid(field, b) && cad::distance_nm(a) == cad::distance_nm(b);
}

// Enumerate from the current snapshot on every query, including immediately
// after a tool switch. A duplicate selection handle never adds a second edit.
template <class Visit> void visit(const Model& model, Visit fn) {
    if (model.active != Tool::Select) {
        const auto it = model.state.defaults.find(model.active);
        if (it != model.state.defaults.end())
            for (const auto& [field, value] : it->second)
                fn(std::string{}, field, value);
        return;
    }
    std::set<std::string_view> seen;
    for (const auto& key : model.selection) {
        auto it = model.objects.find(key);
        if (it == model.objects.end() || !seen.insert(key).second) continue;
        for (const auto& [field, value] : it->second.fields)
            if (applies(it->second.kind, field)) fn(key, field, value);
    }
}
} // namespace

State::State() {
    Fields common{{Layer, "Top"}, {Grid, "0.1mm"}, {Locked, "false"}};
    defaults[Tool::PlaceText] = common;
    common.emplace(ViaStructure, "through");
    defaults[Tool::PlaceVia] = common;
    common.emplace(Width, "0.2mm");
    common.emplace(Angle, "45");
    defaults[Tool::Route] = common;
    common.emplace(Gap, "0.15mm");
    defaults[Tool::Differential] = common;
}

std::vector<Row> Dock::rows() const {
    std::map<Field, Row> aggregate;
    visit(model_, [&](const auto&, Field f, const std::string& value) {
        auto [it, first] = aggregate.try_emplace(f, Row{f, 0, value});
        Row& row = it->second;
        ++row.count;
        if (!first && row.shared && !equivalent(f, *row.shared, value)) row.shared.reset();
    });
    std::vector<Row> result;
    for (auto& [field, row] : aggregate)
        result.push_back(std::move(row));
    return result;
}

void Dock::refresh() {
    if (seen_ != model_.revision) {
        past_.clear();
        future_.clear();
        seen_ = model_.revision;
    }
}

bool Dock::edit(Field field, std::string_view value) {
    refresh();
    if (!valid(field, value)) return false;
    Batch batch;
    visit(model_, [&](const std::string& key, Field f, const std::string& old) {
        if (f == field && !equivalent(f, old, value))
            batch.push_back({model_.active, key, field, std::string(value)});
    });
    if (batch.empty()) return false;
    past_.push_back(std::move(batch));
    future_.clear();
    apply(past_.back());
    return true;
}

void Dock::apply(Batch& batch) {
    // Resolve the original targets, even after selection or focus changes.
    // No allocation between the first swap and publication of the revision.
    for (auto& c : batch) {
        Fields& fields =
            c.tool == Tool::Select ? model_.objects.at(c.key).fields : model_.state.defaults.at(c.tool);
        fields.at(c.field).swap(c.other);
    }
    seen_ = ++model_.revision;
}

bool Dock::transfer(std::vector<Batch>& source, std::vector<Batch>& destination) {
    refresh();
    if (source.empty()) return false;
    destination.push_back(std::move(source.back()));
    source.pop_back();
    apply(destination.back());
    return true;
}

bool Dock::undo() {
    return transfer(past_, future_);
}
bool Dock::redo() {
    return transfer(future_, past_);
}
} // namespace kr::inspector
