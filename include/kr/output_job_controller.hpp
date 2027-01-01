// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2027 Lee Farrand
#pragma once

#include "kr/gui_output_job_studio.hpp"

namespace kr::studio {

// Keep the template independent of the PCB undo stack. Never undo a board
// change when the operator restores a drawing note.
class DrawingEditor {
public:
    explicit DrawingEditor(std::string drawing);
    const std::string& text() const { return history_.at(cursor_); }
    std::string title() const;
    void annotate(std::string title, std::string note, std::string revision);
    bool undo();
    bool redo();
    DrawingSource bind(const std::string& board, const std::string& variant) const;

private:
    std::vector<std::string> history_;
    std::size_t cursor_ = 0;
};

std::string read_studio_file(const std::filesystem::path& file);
Names board_variants(std::string_view board);
Release render_assembly(const Pipeline& pipeline, const GuiSnapshot& snapshot, const DrawingEditor* drawing);
void write_assembly(const std::filesystem::path& board, const std::filesystem::path& job,
                    const std::filesystem::path& destination);

}  // namespace kr::studio
