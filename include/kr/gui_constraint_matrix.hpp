// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#pragma once
#include "kr/constraint_workbook.hpp"
#include "kr/multichannel_rooms.hpp"
#include "kr/gui_document.hpp"

namespace kr {
struct MatrixDiagnostic {
    size_t offset = 0, line = 1, column = 1;
    std::string expected, message;
};
struct MatrixObject {
    std::string id, net, layer, kind;
    std::string footprint = {}, pad = {}, component_class = {};
    Shape geometry = {};
    std::optional<KiCadArc> arc = {};
    std::map<std::string, double> measured = {}; // um, ps, ohm, V
};
struct MatrixRule {
    std::string id, query, field, literal;
    int priority = 0;
    bool verified_waiver = false;
};
struct MatrixTrace {
    std::string winner;
    std::optional<double> value;
    std::vector<std::pair<std::string, std::string>> decisions;
    std::optional<RuleExplanation> native;
};
struct MatrixMatches {
    std::set<std::string> nets, references;
    std::set<std::pair<std::string, std::string>> pins;
    std::string condition; // Empty if there is no exact KiCad expression.
    std::optional<MatrixDiagnostic> error;
    std::set<std::string> ids;
    std::set<std::pair<std::string, std::string>> instances; // object id, copper layer
};
struct MatrixViolation {
    std::string field, a, b, layer = {};
    auto operator<=>(const MatrixViolation &) const = default;
};
enum class MatrixView { Schematic, PCB };

// One controller per document. Both views use the same immutable revision.
// Each preview is bound to the exact document and revision that created it.
class GuiConstraintMatrix {
    struct State;
    using Snapshot = std::shared_ptr<const State>;

  public:
    struct Preview {
        std::optional<MatrixDiagnostic> error;
        std::set<std::string> affected_nets;
        std::set<MatrixViolation> introduced, resolved;
        bool ok() const { return next_ && !error; }

      private:
        friend class GuiConstraintMatrix;
        Snapshot base_, next_;
        std::uint64_t revision_ = 0;
    };
    GuiConstraintMatrix(KiCadPcb board, KiCadDesignRules rules, DruEngineConfig config = {},
                        std::vector<BoardRoom> rooms = {}, std::vector<MatrixObject> extra = {},
                        std::map<std::string, double> fabrication_minima = {});
    static GuiConstraintMatrix load(const GuiSnapshot &snapshot);
    std::string deck() const;
    const std::set<MatrixViolation> &violations() const;
    const std::set<std::string> &classes() const { return classes_; }
    static const std::vector<std::string> &columns();
    std::string cell(WorkbookCell address) const;
    std::vector<MatrixRule> rules() const;
    const auto &objects() const { return *objects_; }
    bool flagged(const std::string &id) const;
    MatrixMatches highlight(std::string_view expression) const;
    MatrixTrace explain(std::string field, std::string a, std::string b = {}, std::string layer = {}) const;
    Preview preview(const std::vector<WorkbookEdit> &edits, bool verified_waiver = false) const;
    Preview preview_sets(const CSetDocument &sets) const;
    Preview reset_to_template(const CSetTarget &target, std::optional<CSetField> field = {}) const;
    Preview preview_rule(MatrixRule rule) const; // empty query removes by id
    Preview paste(std::string_view table, char delimiter = ',', std::string layer = {},
                  bool verified_waiver = false) const;
    std::string table(bool clearance, char delimiter = ',', std::string layer = {}) const;
    bool commit(MatrixView source, const Preview &preview);
    bool undo();
    bool redo();
    std::uint64_t revision(MatrixView) const { return revision_; }
    MatrixView last_editor() const { return editor_; }
    std::string canonical(MatrixView) const;
    const ConstraintWorkbook &workbook() const;

  private:
    using Objects = std::map<std::pair<std::string, std::string>, MatrixObject>;
    std::shared_ptr<const Objects> objects_;
    double pad_reach_ = 0;
    std::map<std::string, std::string> primary_layer_;
    std::vector<BoardRoom> rooms_;
    std::map<std::string, double> floors_;
    std::set<std::string> classes_;
    std::string original_deck_;
    Snapshot live_;
    std::vector<Snapshot> undo_, redo_;
    std::uint64_t revision_ = 0;
    MatrixView editor_ = MatrixView::PCB;
    Preview stage(const std::vector<WorkbookEdit> &, bool, std::optional<MatrixRule>,
                  const CSetDocument *sets = nullptr) const;
    MatrixTrace resolve(const State &, const std::string &, const MatrixObject &, const MatrixObject *) const;
};
} // namespace kr
