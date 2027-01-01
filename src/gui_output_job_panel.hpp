// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2027 Lee Farrand
#pragma once

#include "gui_runner.hpp"
#include "kr/gui_order_check_panel.hpp"
#include "kr/output_job_controller.hpp"

namespace kr {

struct GuiOutputJobPanel {
    bool draw(const GuiDocument&, std::unique_ptr<GuiOrderCheckPanel>&, std::string& error);
    void load(const GuiDocument&);
    void save();
    void start(const GuiDocument&);
    void review(std::unique_ptr<GuiOrderCheckPanel>&);

    studio::JobEditor editor;
    std::optional<studio::DrawingEditor> drawing;
    studio::DrawingStudio preview;
    studio::Names variants;
    std::filesystem::path board, job, config, review_dir;
    std::string variant, page = "outline", heading, note, revision, previous;
    std::string script = "tools/release_jobset.py", output, message, saved_job, saved_template;
    GuiProcessRunner runner;
    bool visible = false, pending = false;
    float zoom = 1;
    std::uint64_t generation = 0;
    std::string source;
    double next_read = 0;
    std::uint64_t seen_revision = 0;
    bool was_staged = false;
};

}  // namespace kr
