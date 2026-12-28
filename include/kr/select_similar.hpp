// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#pragma once

#include "kr/gui_document.hpp"
#include "kr/schematic_editor.hpp"

#include <set>

namespace kr {

enum class SimilarTest { Any, Equal, Different };
enum class SimilarExclusion { Locked, HiddenLayer, NoEditableProperty };
using SimilarValue = std::variant<std::string, double, bool, std::vector<std::string>>;
using SimilarProperties = std::map<std::string, SimilarValue>;
using HiddenLayers = std::set<std::string>;

struct SimilarQuery {
    // GuiDesign object key, or symbol UUID in the specified sheet file.
    std::string id;
    // Type, Footprint, Side, Layer (layer set), Net, Class (net classes),
    // Locked, Visible, Width and Drill (um), or a KiCad property such as Value.
    // A missing property satisfies only Any. Omitted tests are Any.
    std::map<std::string, SimilarTest> tests;
    bool include_hidden = false;
};

struct SimilarSelection {
    std::vector<std::string> matched, editable, masked;
    std::map<std::string, std::vector<SimilarExclusion>> excluded;
    // A shared key with no value has mixed values among the editable targets.
    std::map<std::string, std::optional<SimilarValue>> shared;
};

struct SimilarPreview {
    std::string text;
    std::vector<std::string> changed;
    std::optional<SheetImpact> sheets;
};

// The document must outlive the selection. Preview and cancel do not stage a
// command in the document. Apply checks the revision and current layer mask.
// Undo and Redo belong to the original document. Re-select after a revision.
class SelectSimilar {
public:
    SelectSimilar(GuiDocument& board, const SimilarQuery& query, HiddenLayers hidden = {});
    SelectSimilar(SchematicEditor& editor, const std::string& file, const SimilarQuery& query);
    const SimilarSelection& selection() const { return selection_; }
    const SimilarPreview& preview(const SimilarProperties& edits);
    void cancel() { pending_.reset(); }
    bool apply(const HiddenLayers& hidden = {}, const std::optional<SheetImpact>& confirmed = {});

private:
    struct Span {
        std::size_t begin, end;
    };
    struct Object {
        std::string id;
        SimilarProperties fields;
        std::map<std::string, Span> writable;
        std::size_t index = 0;
        Span owner{};
        void properties(const KiCadSExpr& node, bool symbol);
        void dimension(const KiCadSExpr& node, const std::string& key, const char* tag, double um);
    };
    struct Pending {
        SimilarPreview review;
        GuiCommand board;
        SchematicGesture gesture;
    };
    void select(std::vector<Object> objects, const SimilarQuery& query);
    void check_revision() const;

    GuiDocument* board_ = nullptr;
    SchematicEditor* editor_ = nullptr;
    std::string file_, source_;
    HiddenLayers hidden_;
    std::uint64_t revision_;
    SimilarSelection selection_;
    std::vector<Object> targets_;
    std::optional<Pending> pending_;
};

}  // namespace kr
