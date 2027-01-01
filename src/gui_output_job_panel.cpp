// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2027 Lee Farrand
#include "gui_output_job_panel.hpp"

#include "kr/checkpoint.hpp"
#include "imgui.h"
#include "misc/cpp/imgui_stdlib.h"

#include <algorithm>
#include <stdexcept>

namespace kr {
namespace {
using namespace studio;
namespace fs = std::filesystem;
constexpr auto initial = R"({
  "schema_version":1, "sheet_mm":[420,297], "title":"Fabrication and assembly", "variant":"",
  "viewports":["outline","drill","top","bottom"], "tables":["drills","stackup","impedance","bom"],
  "notes":[], "revisions":[], "tolerance_mm":{}, "impedance_ohm":{}, "dimensions":[], "callouts":[]
}
)";

std::string existing(const fs::path& path) {
    if (fs::is_symlink(path)) throw std::runtime_error("Use local job files");
    return fs::exists(path) ? read_studio_file(path) : "";
}

void write(const fs::path& file, std::string& saved, const std::string& text) {
    if (text == saved) return;
    std::string reason;
    if (!write_file_atomic(file, text, &reason)) throw std::runtime_error(reason);
    saved = text;
}

void canvas(const FabDrawings& sheets, std::string& page, float& zoom) {
    using namespace ImGui;
    if (!sheets.strokes.contains(page)) page = sheets.strokes.begin()->first;
    if (BeginCombo("Sheet", page.c_str())) {
        for (const auto& [name, lines] : sheets.strokes)
            if (Selectable(name.c_str(), name == page)) page = name;
        EndCombo();
    }
    SliderFloat("Zoom", &zoom, 0.5f, 5, "%.1fx");
    for (const auto& issue : sheets.issues) TextWrapped("%s", issue.c_str());
    if (BeginChild("Paper", {}, ImGuiChildFlags_Borders, ImGuiWindowFlags_HorizontalScrollbar)) {
        const auto origin = GetCursorScreenPos();
        const double scale = std::max(1.f, GetContentRegionAvail().x) * zoom / sheets.width_mm;
        const auto point = [&](double x, double y) {
            return ImVec2(origin.x + float(x * scale), origin.y + float(y * scale));
        };
        auto* list = GetWindowDrawList();
        list->AddRectFilled(origin, point(sheets.width_mm, sheets.height_mm), IM_COL32_WHITE);
        for (const auto& s : sheets.strokes.at(page)) {
            const auto color = IM_COL32(s.rgb >> 16, (s.rgb >> 8) & 255, s.rgb & 255, 255);
            list->AddLine(point(s.ax, s.ay), point(s.bx, s.by), color, std::max(0.7f, float(s.width * scale)));
        }
        Dummy({float(sheets.width_mm * scale), float(sheets.height_mm * scale)});
    }
    EndChild();
}

void pipeline(JobEditor& editor, const std::string& variant) {
    using namespace ImGui;
    if (Button("Undo job")) editor.undo();
    SameLine();
    if (Button("Redo job")) editor.redo();
    for (int i = 0; i <= int(Output::AssemblyHtml); ++i) {
        const auto kind = static_cast<Output>(i);
        const std::string name(output_name(kind));
        const auto& steps = editor.steps();
        const auto it = std::find_if(steps.begin(), steps.end(), [&](const Step& s) {
            return s.output == kind && s.variants.contains(variant);
        });
        bool selected = it != steps.end();
        if (Checkbox(name.c_str(), &selected)) {
            if (selected) {
                const auto match = std::find_if(steps.begin(), steps.end(),
                                                [&](const Step& s) { return s.output == kind; });
                if (match == steps.end()) editor.add({name, kind, {variant}, {}});
                else editor.bind(match - steps.begin(), variant, true);
            } else if (it->variants.size() == 1) {
                editor.remove(it - steps.begin());
            } else {
                editor.bind(it - steps.begin(), variant, false);
            }
        }
        if (i % 3 != 2) SameLine();
    }
}
}  // namespace

void GuiOutputJobPanel::load(const GuiDocument& doc) {
    if (doc.path().extension() != ".kicad_pcb") throw std::runtime_error("Open a KiCad PCB first");
    const auto path = fs::path(doc.path()).replace_extension(".hrjob");
    const auto sheet = path.parent_path() / "kr_drawing.json";
    const auto job_text = existing(path), template_text = existing(sheet);
    auto model = JobEditor(job_text.empty() ? Pipeline{} : parse_hrjob(job_text));
    auto draft = DrawingEditor(template_text.empty() ? initial : template_text);
    board = doc.path();
    job = path;
    config = sheet;
    saved_job = job_text;
    saved_template = template_text;
    editor = std::move(model);
    drawing = std::move(draft);
    heading = drawing->title();
    variant.clear();
    note.clear();
    revision.clear();
    output = gui_path_text(path.parent_path() / "releases");
    source.clear();
    next_read = 0;
    message.clear();
}

void GuiOutputJobPanel::save() {
    if (existing(job) != saved_job || existing(config) != saved_template)
        throw std::runtime_error("Job or template changed on disk. Reload before saving.");
    write(config, saved_template, drawing->text());
    write(job, saved_job, hrjob(editor.steps()));
    message = "Saved " + gui_path_text(job);
}

void GuiOutputJobPanel::start(const GuiDocument& doc) {
    if (doc.dirty() || doc.preview() || doc.path() != board || read_studio_file(board) != doc.snapshot().design->board)
        throw std::runtime_error("Save or reload the PCB before release");
    if (editor.steps().empty()) throw std::runtime_error("Select an output");
    if (output.empty() || !fs::is_regular_file(gui_path(script))) throw std::runtime_error("Check runner and output paths");
    save();
    review_dir = gui_path(output) / ("review-" + std::to_string(generation++));
    while (fs::exists(review_dir)) review_dir = gui_path(output) / ("review-" + std::to_string(generation++));
    const auto router = gui_find_hyperroute_binary();
    auto renderer = gui_application_dir() / "kr_hrjob";
#ifdef _WIN32
    renderer += ".exe";
    const auto python = "python";
#else
    const auto python = "python3";
#endif
    pending = runner.start(python, {script, "--run-jobset", gui_path_text(job), "--output", output,
                                    "--router", router, "--renderer", gui_path_text(renderer),
                                    "--review-dir", gui_path_text(review_dir)});
    message = pending ? "Running release checks..." : "Could not start Python";
}

void GuiOutputJobPanel::review(std::unique_ptr<GuiOrderCheckPanel>& gate) {
    OrderScanOptions scan;
    if (!previous.empty()) scan.previous_manifest_json = read_studio_file(gui_path(previous));
    for (const auto& entry : fs::recursive_directory_iterator(review_dir)) {
        const auto name = entry.path().filename();
        const auto path = entry.path().lexically_relative(review_dir).generic_string();
        if (path.ends_with("/fonts/standard")) scan.classifications[path] = OrderCategory::Odb;
        if (name == "assembly.html" || name == "drawing.json") scan.classifications[path] = OrderCategory::Drawing;
    }
    gate = std::make_unique<GuiOrderCheckPanel>(review_dir, scan);
    visible = false;
}

bool GuiOutputJobPanel::draw(const GuiDocument& doc, std::unique_ptr<GuiOrderCheckPanel>& gate, std::string& error) {
    using namespace ImGui;
    try {
        if (pending && !runner.is_running()) {
            pending = false;
            const auto status = runner.snapshot();
            message = status.lines.empty() ? status.status_detail : status.lines.back();
            if (status.status == GuiRunStatus::Finished && status.exit_code == 0) {
                review(gate);
                error.clear();
            }
        }
        if (Button(visible ? "Return to approval" : "Output Job and Drawing Studio")) visible = !visible;
        if (!visible) return false;
        SameLine();
        if (pending) {
            TextUnformatted("Running release checks...");
            return true;
        }
        if (Button("Reload from disk") || board != doc.path() || !drawing) load(doc);
        if (!message.empty()) TextWrapped("%s", message.c_str());
        const auto* staged = doc.preview();
        // Include staged edits. For a clean document also follow external
        // board saves. start() refuses any difference from the open document.
        if (staged || was_staged || source.empty() || seen_revision != doc.revision() || GetTime() >= next_read) {
            const auto current = staged ? staged->board : doc.dirty() ? doc.snapshot().design->board
                                                                      : read_studio_file(board);
            if (source != current) {
                variants = board_variants(current);
                source = current;
                if (!variants.contains(variant)) variant.clear();
            }
            was_staged = staged != nullptr;
            seen_revision = doc.revision();
            next_read = GetTime() + 1;
        }
        TextUnformatted(gui_path_text(job).c_str());
        for (const auto& v : variants) {
            if (RadioButton(v.empty() ? "Base" : v.c_str(), variant == v)) variant = v;
            SameLine();
        }
        NewLine();
        const auto origin = GetCursorPos();
        const bool wide = GetContentRegionAvail().x > 52 * GetFontSize();
        const float controls = wide ? 30 * GetFontSize() : GetContentRegionAvail().x;
        pipeline(editor, variant);
        PushItemWidth(controls * 0.52f);
        InputText("Title", &heading);
        InputText("New instruction", &note);
        InputText("Revision note", &revision);
        PopItemWidth();
        if (Button("Apply notes") && !heading.empty()) {
            drawing->annotate(heading, note, revision);
            note.clear();
            revision.clear();
        }
        SameLine();
        if (Button("Undo notes") && drawing->undo()) heading = drawing->title();
        SameLine();
        if (Button("Redo notes") && drawing->redo()) heading = drawing->title();
        PushItemWidth(controls * 0.52f);
        InputText("Release runner", &script);
        InputText("Output directory", &output);
        InputText("Previous approval (optional)", &previous);
        PopItemWidth();
        const bool save_job = Button("Save job");
        SameLine();
        const bool run_job = Button("Save and run");
        if (save_job) save();
        if (run_job) start(doc);
        if (wide) SetCursorPos({origin.x + controls, origin.y});
        const auto& sheets = preview.preview(drawing->bind(source, variant));
        if (wide) PushItemWidth(GetContentRegionAvail().x * 0.7f);
        canvas(sheets, page, zoom);
        if (wide) PopItemWidth();
    } catch (const std::exception& e) {
        message = e.what();
        TextWrapped("%s", message.c_str());
    }
    return visible;
}
}  // namespace kr
