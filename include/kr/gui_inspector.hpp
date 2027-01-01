// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2027 Lee Farrand
#pragma once

#include "kr/gui_pcb.hpp"

namespace kr {

struct GuiInspectorRow {
    std::string value;
    std::set<std::size_t> targets;
    bool mixed = false;
};

// Each row identifies only the records that have that field.
class GuiInspector {
public:
    explicit GuiInspector(GuiDocument& document) : doc_(document) {}
    using Rows = std::map<std::string, GuiInspectorRow>;
    const Rows& rows();
    const std::map<std::size_t, std::string>& objects();
    static std::optional<std::size_t> record(const GuiPcb& view, const GuiPcbObject& object);
    void select(std::optional<std::size_t> index, bool extend);
    void edit(const std::string& field, const std::string& value);
    static std::string mm(int nm);

private:
    GuiDocument& doc_;
    std::shared_ptr<const GuiDesign> design_;
    KiCadPcb pcb_;
    KiCadDesignRules rules_;
    std::map<std::size_t, std::string> objects_, nets_;
    std::map<std::size_t, std::size_t> footprints_;
    Rows rows_;
    std::uint64_t revision_ = 0;
    GuiPcbTool tool_ = GuiPcbTool::Select;
    std::set<std::size_t> selection_;
    void load();
    void add_record(std::size_t index);
    GuiCommand command(const std::string& field, const std::string& value, const GuiInspectorRow& row) const;
};

} // namespace kr
