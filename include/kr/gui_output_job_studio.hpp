// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#pragma once

#include "kr/assembly_variant.hpp"
#include "kr/fab_drawings.hpp"
#include "kr/gui_document.hpp"
#include "kr/job_spec.hpp"
#include "kr/order_file_gate.hpp"

#include <functional>
#include <set>

namespace kr::studio {

enum class Output { Gerber, Drill, Ipc2581, Odb, Bom, Cpl, Drawings, AssemblyPdf, AssemblyHtml };
std::string_view output_name(Output);
using Names = std::set<std::string>;
struct Step {
    std::string id;
    Output output;
    Names variants, layers; // An empty variant name means the base design.
    bool operator==(const Step&) const = default;
};
using Pipeline = std::vector<Step>;
std::string hrjob(const Pipeline&);
Pipeline parse_hrjob(std::string_view);

class JobEditor {
  public:
    explicit JobEditor(Pipeline initial = {});
    const Pipeline& steps() const { return history_[cursor_]; }
    void add(Step);
    void remove(std::size_t);
    void move(std::size_t from, std::size_t to);
    void bind(std::size_t, std::string variant, bool enabled);
    void layers(std::size_t, Names);
    bool undo();
    bool redo();

  private:
    void edit(Pipeline);
    std::vector<Pipeline> history_;
    std::size_t cursor_ = 0;
};

struct DrawingSource {
    std::string board, drawing_template, variant, approved_record;
    bool operator==(const DrawingSource&) const = default;
};

// Rebind on document change. Regenerate lazily once for a burst of edits.
// current() is the release guard even when a notification was missed.
class DrawingStudio {
  public:
    bool dirty(const DrawingSource&) const;
    const FabDrawings& preview(const DrawingSource&);
    const FabDrawings& current(const DrawingSource&) const;

  private:
    std::optional<DrawingSource> rendered_;
    FabDrawings sheets_;
};

using Files = std::map<std::string, std::string>;
// Host CAM adapter. args = format, variant, sorted layers. Return relative
// paths and exact deterministic bytes. The report contains fitted parts only.
using Fabricator = std::function<Files(const JobRequest&, const GuiDesign&, const AssemblyVariantReport&)>;
struct Release {
    Files files; // Includes jobset-manifest.json, recognised by OrderFileGate.
    std::string manifest_sha256;
    std::vector<OrderFile> review;
};
Release run(const Pipeline&, const GuiSnapshot&, const std::map<std::string, DrawingStudio>& drawings = {},
            const std::map<std::string, DrawingSource>& sources = {}, const Fabricator& fabricate = {},
            const Files& previous = {});

} // namespace kr::studio
