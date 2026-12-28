// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#include "kr/select_similar.hpp"

#include <algorithm>
#include <cmath>
#include <iomanip>
#include <locale>
#include <sstream>
#include <stdexcept>

namespace kr {
namespace {

bool matches(const SimilarProperties& sample, const SimilarProperties& fields, const SimilarQuery& query) {
    for (const auto& [key, test] : query.tests) {
        if (test == SimilarTest::Any) continue;
        auto a = sample.find(key), b = fields.find(key);
        if (a == sample.end() || b == fields.end()) return false;
        if ((a->second == b->second) != (test == SimilarTest::Equal)) return false;
    }
    return true;
}

std::string millimetres(double um) {
    if (!std::isfinite(um) || um < 0.001 || um > 2147483.647 ||
        std::abs(std::round(um * 1000) - um * 1000) > 1e-6) {
        throw std::invalid_argument("Use a positive dimension in whole nanometres.");
    }
    std::ostringstream out;
    out.imbue(std::locale::classic());
    out << std::fixed << std::setprecision(6) << um / 1000;
    return out.str();
}

}  // namespace

void SelectSimilar::Object::properties(const KiCadSExpr& node, bool symbol) {
    for (const auto* prop : node.find_all("property")) {
        if (prop->size() < 3 || prop->items[1].is_list || prop->items[2].is_list) continue;
        const auto& key = prop->items[1].atom;
        const auto& value = prop->items[2];
        // A custom field must not shadow a structural field or change an identity.
        if (key == "Width" || key == "Drill" || key == "Net" ||
            key == "Layer" || key == "Side" || (!symbol && key == "Footprint")) continue;
        if (!fields.emplace(key, value.atom).second) {
            writable.erase(key);  // Ambiguous property.
        } else if (key != "Reference" && key != "Class") {
            writable.emplace(key, Span{value.byte_start, value.byte_end});
        }
    }
}

void SelectSimilar::Object::dimension(const KiCadSExpr& node, const std::string& key,
                                      const char* tag, double um) {
    fields[key] = um;
    const auto entries = node.find_all(tag);
    if (entries.size() != 1 || entries.front()->size() != 2 || entries.front()->items[1].is_list) return;
    const auto& atom = entries.front()->items[1];
    writable.emplace(key, Span{atom.byte_start, atom.byte_end});
}

SelectSimilar::SelectSimilar(GuiDocument& board, const SimilarQuery& query, HiddenLayers hidden)
    : board_(&board), hidden_(std::move(hidden)), revision_(board.revision()) {
    const auto snapshot = board.snapshot();
    source_ = snapshot.design->board;
    const auto pcb = read_kicad_pcb(source_, UnknownBoardToken::Preserve);
    const auto rules = snapshot.design->project ? parse_kicad_project_rules(*snapshot.design->project)
                                                : KiCadDesignRules{};
    std::vector<Object> objects;
    auto add = [&](const char* type, const auto& item, std::size_t index, bool locked,
                   std::vector<std::string> layers) -> Object& {
        auto& obj = objects.emplace_back();
        obj.id = snapshot.design->object_keys.at(item.byte_start);
        obj.index = index;
        const auto& owner = pcb.root.items.at(index);
        obj.owner = {owner.byte_start, owner.byte_end};
        std::sort(layers.begin(), layers.end());
        const bool visible = std::any_of(layers.begin(), layers.end(), [&](const auto& layer) {
            return !layer.empty() && !hidden_.contains(layer);
        });
        obj.fields = {{"Type", std::string(type)}, {"Layer", layers}, {"Locked", locked}, {"Visible", visible}};
        if (layers.size() == 1) obj.fields["Side"] = layers.front();
        if constexpr (requires { item.net_name; }) {
            obj.fields["Net"] = item.net_name;
            obj.fields["Class"] = rules.net_classes_for_net(item.net_name);
        }
        return obj;
    };
    for (const auto& fp : pcb.footprints) {
        const auto& node = pcb.root.items.at(fp.top_level_index);
        auto& part = add("Footprint", fp, fp.top_level_index, fp.locked, {fp.layer});
        part.fields["Footprint"] = fp.library_id;
        part.properties(node, false);
        part.fields.try_emplace("Value", fp.value);
        const auto pads = node.find_all("pad");
        for (std::size_t i = 0; i < fp.pads.size(); ++i) {
            const auto& pad = fp.pads[i];
            auto& obj = add("Pad", pad, fp.top_level_index, fp.locked || pad.locked, pad.copper_layers);
            obj.fields["Footprint"] = fp.library_id;
            obj.fields["Side"] = fp.layer;
            obj.fields["Value"] = fp.value;  // Never edit the parent through a pad.
            if (pad.drill_um > 0) {
                const auto& raw = *pads.at(i);
                if (raw.byte_start != pad.byte_start) throw std::logic_error("Pad identity mismatch.");
                obj.dimension(raw, "Drill", "drill", pad.drill_um);
            }
        }
    }
    auto track = [&](const char* type, const KiCadSegment& seg) {
        auto& obj = add(type, seg, seg.top_level_index, seg.locked, {seg.layer});
        obj.dimension(pcb.root.items.at(obj.index), "Width", "width", seg.width_um);
    };
    for (const auto& seg : pcb.segments) track("Segment", seg);
    for (const auto& arc : pcb.arcs) track("Arc", arc);
    for (const auto& via : pcb.vias) {
        auto& obj = add("Via", via, via.top_level_index, via.locked, via.span_layers);
        const auto& node = pcb.root.items.at(obj.index);
        obj.dimension(node, "Width", "size", via.size_um);
        obj.dimension(node, "Drill", "drill", via.drill_um);
    }
    select(std::move(objects), query);
}

SelectSimilar::SelectSimilar(SchematicEditor& editor, const std::string& file, const SimilarQuery& query)
    : editor_(&editor), file_(file), source_(editor.files().at(file)), revision_(editor.revision()) {
    const auto root = parse_kicad_sexpr(source_);
    std::vector<Object> objects;
    for (const auto* node : root.find_all("symbol")) {
        const auto* id = node->find("uuid");
        if (!id || id->atom_at(1).empty()) throw std::invalid_argument("Missing symbol UUID.");
        auto& obj = objects.emplace_back();
        obj.id = id->atom_at(1);
        const auto* lock = node->find("locked");
        const bool locked = (lock && (lock->size() == 1 || lock->atom_at(1) != "no")) ||
            std::any_of(node->items.begin(), node->items.end(), [](const auto& item) {
                return !item.is_list && !item.quoted && item.atom == "locked";
            });
        obj.fields = {{"Type", std::string("Symbol")}, {"Visible", true}, {"Locked", locked}};
        obj.properties(*node, true);
    }
    select(std::move(objects), query);
}

void SelectSimilar::select(std::vector<Object> objects, const SimilarQuery& query) {
    const auto sample = std::find_if(objects.begin(), objects.end(), [&](const auto& o) { return o.id == query.id; });
    if (sample == objects.end()) throw std::invalid_argument("Unknown template object.");
    const auto fields = sample->fields;
    std::set<std::string> ids;
    for (auto& obj : objects) {
        if (!ids.insert(obj.id).second) throw std::invalid_argument("Duplicate object identity.");
        if (!matches(fields, obj.fields, query)) {
            selection_.masked.push_back(obj.id);
            continue;
        }
        selection_.matched.push_back(obj.id);
        std::vector<SimilarExclusion> reasons;
        if (std::get<bool>(obj.fields.at("Locked"))) reasons.push_back(SimilarExclusion::Locked);
        if (!query.include_hidden && !std::get<bool>(obj.fields.at("Visible"))) {
            reasons.push_back(SimilarExclusion::HiddenLayer);
        }
        if (obj.writable.empty()) reasons.push_back(SimilarExclusion::NoEditableProperty);
        if (!reasons.empty()) {
            selection_.excluded.emplace(obj.id, std::move(reasons));
            continue;
        }
        auto& shared = selection_.shared;
        if (targets_.empty()) {
            for (const auto& [key, span] : obj.writable) shared.emplace(key, obj.fields.at(key));
        } else {
            for (auto it = shared.begin(); it != shared.end();) {
                if (!obj.writable.contains(it->first)) {
                    it = shared.erase(it);
                } else {
                    if (it->second != obj.fields.at(it->first)) it->second.reset();
                    ++it;
                }
            }
        }
        selection_.editable.push_back(obj.id);
        targets_.push_back(std::move(obj));
    }
}

void SelectSimilar::check_revision() const {
    if ((board_ ? board_->revision() : editor_->revision()) != revision_ ||
        (editor_ && (editor_->files().at(file_) != source_ ||
                     (pending_ && pending_->review.sheets != editor_->preview(file_))))) {
        throw std::logic_error("Select the objects again after a document change.");
    }
}

const SimilarPreview& SelectSimilar::preview(const SimilarProperties& edits) {
    cancel();
    check_revision();
    Pending next;
    next.board.base_revision = revision_;
    next.gesture.file = file_;
    if (editor_) next.review.sheets = editor_->preview(file_);

    std::map<std::string, std::string> replacements;
    for (const auto& [key, value] : edits) {
        if (!selection_.shared.contains(key)) throw std::invalid_argument("Not a shared editable property: " + key);
        if (key == "Width" || key == "Drill") {
            if (!std::holds_alternative<double>(value)) throw std::invalid_argument("Expected a dimension.");
            replacements[key] = millimetres(std::get<double>(value));
        } else {
            const auto* text = std::get_if<std::string>(&value);
            if (!text || text->find('\0') != std::string::npos) throw std::invalid_argument("Expected property text.");
            replacements[key] = quote_kicad_string(*text);
        }
    }

    // Only the recorded atoms can change. Several pads can share one top-level record.
    struct Patch {
        Span span;
        std::string value;
    };
    std::vector<Patch> patches;
    std::map<std::size_t, Span> owners;
    for (const auto& obj : targets_) {
        SchematicSymbolUpdate update;
        update.target_uuid = obj.id;
        const auto count = patches.size();
        for (const auto& [key, value] : edits) {
            if (obj.fields.at(key) == value) continue;
            patches.push_back({obj.writable.at(key), replacements.at(key)});
            if (editor_) update.set_properties.emplace_back(key, std::get<std::string>(value));
        }
        if (count == patches.size()) continue;
        if (obj.fields.contains("Width") && obj.fields.contains("Drill")) {
            auto dimension = [&](const char* key) {
                return std::get<double>((edits.contains(key) ? edits : obj.fields).at(key));
            };
            if (dimension("Drill") >= dimension("Width")) throw std::invalid_argument("The drill must be smaller than the via.");
        }
        next.review.changed.push_back(obj.id);
        if (board_) owners.emplace(obj.index, obj.owner);
        else next.gesture.commands.emplace_back(std::move(update));
    }
    std::sort(patches.begin(), patches.end(), [](const auto& a, const auto& b) { return a.span.begin < b.span.begin; });
    auto& text = next.review.text;
    std::size_t cursor = 0;
    auto patch = patches.begin();
    auto append = [&](std::size_t end) {
        for (; patch != patches.end() && patch->span.begin < end; ++patch) {
            if (patch->span.begin < cursor || patch->span.end > end) throw std::logic_error("Invalid edit span.");
            text.append(source_, cursor, patch->span.begin - cursor);
            text += patch->value;
            cursor = patch->span.end;
        }
        text.append(source_, cursor, end - cursor);
        cursor = end;
    };
    for (const auto& [index, owner] : owners) {
        append(owner.begin);
        const auto start = text.size();
        append(owner.end);
        next.board.edits.replace_top_level_raw.emplace_back(index, text.substr(start));
    }
    append(source_.size());
    if (editor_) {
        auto copy = *editor_;
        copy.apply(next.gesture, next.review.sheets);
        if (copy.files().at(file_) != text) throw std::logic_error("Sheet edit differs from the preview.");
    } else {
        read_kicad_pcb(text, UnknownBoardToken::Preserve);
    }
    return pending_.emplace(std::move(next)).review;
}

bool SelectSimilar::apply(const HiddenLayers& hidden, const std::optional<SheetImpact>& confirmed) {
    if (!pending_ || pending_->review.changed.empty()) return false;
    check_revision();
    if (hidden != hidden_) throw std::logic_error("Layer visibility changed. Select again.");
    if (board_) {
        board_->stage(pending_->board);
        if (board_->preview()->board != pending_->review.text) {
            board_->cancel();
            throw std::logic_error("Board edit differs from the preview.");
        }
        try {
            board_->accept();
        } catch (...) {
            board_->cancel();
            throw;
        }
    } else {
        editor_->apply(pending_->gesture, confirmed);
    }
    cancel();
    return true;
}

}  // namespace kr
