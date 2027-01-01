// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#pragma once
#include "kr/gui_constraint_matrix.hpp"
#include "kr/gui_pcb.hpp"
#include <future>

struct ImFont;

namespace kr {
class GuiMatrixPanel {
    using Model = std::shared_ptr<const GuiConstraintMatrix>;
    struct Draft {
        enum Kind { None, Cell, Paste, Query, Remove, Sets, Reset } kind = None;
        WorkbookEdit edit;
        CSetTarget target{};
        CSetField field{};
        std::string data, layer;
        MatrixRule rule{"Custom", "NetClass = 'Default'", "width", "0.25mm"};
        MatrixView view = MatrixView::PCB;
    };
    struct Result {
        Model base, next;
        GuiConstraintMatrix::Preview change;
        MatrixMatches matches;
        std::string deck, error;
    };
    using Key = std::weak_ptr<const GuiDesign>;
    std::map<Key, Model, std::owner_less<Key>> history_;
    std::shared_ptr<const GuiDesign> design_;
    std::future<Result> worker_;
    std::uint64_t generation_ = 0, running_ = 0;
    bool open_ = false, focus_ = false, pending_ = false, pairs_ = true, query_ = false, sets_ = false;
    Draft draft_;
    Result result_;
    std::string selected_, layer_, detail_;
    void refresh();
    void grid();
    void sets(ImFont *bold);
    void query();
    void trace();
    static Result evaluate(Model base, const GuiSnapshot &snapshot, const Draft &draft);

  public:
    void open(MatrixView source);
    void sync(const GuiDocument &document);
    void render(GuiDocument &document, ImFont *bold = nullptr);
    bool highlights(const GuiPcb &pcb, const GuiPcbObject &object) const;
    bool highlights(const std::string &reference, const std::string &number) const;
    bool violation(const GuiPcb &pcb, const GuiPcbObject &object) const;
    bool busy() const { return pending_ || worker_.valid(); }
    const auto &result() const { return result_; }
};
} // namespace kr
