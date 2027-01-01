// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2027 Lee Farrand
#include "kr/output_job_controller.hpp"

#include "aperture_check.hpp"
#include "strict_json.hpp"

#include <fstream>
#include <stdexcept>

namespace kr::studio {
namespace {
using detail::JsonValue;
using detail::plot_json_string;
using Kind = JsonValue::Kind;
namespace fs = std::filesystem;

JsonValue field(const std::string& text, const std::string& name, Kind kind) {
    JsonValue root;
    std::string error;
    if (!detail::StrictJsonParser(text).parse(root, error)) throw std::invalid_argument(error);
    const auto& value = root.obj_val.at(name);
    if (value.kind != kind) throw std::invalid_argument("Wrong type for " + name);
    return value;
}

// Edit only the selected JSON token. Keep all other annotations and their
// original whitespace, decimal precision and object order.
std::string replace_text(std::string text, const std::string& key, const std::string& value) {
    const auto start = field(text, key, Kind::String).byte_start;
    auto end = start + 1;
    while (text.at(end) != '"') end += text.at(end) == '\\' ? 2 : 1;
    text.replace(start, end + 1 - start, plot_json_string(value));
    return text;
}
}  // namespace

DrawingEditor::DrawingEditor(std::string drawing) : history_{std::move(drawing)} {
    title();
}

std::string DrawingEditor::title() const { return field(text(), "title", Kind::String).str_val; }

void DrawingEditor::annotate(std::string heading, std::string note, std::string revision) {
    if (heading.empty()) throw std::invalid_argument("Enter a drawing title");
    auto next = replace_text(text(), "title", heading);
    auto prepend = [&](const char* key, const std::string& line) {
        if (line.empty()) return;
        const auto array = field(next, key, Kind::Array);
        next.insert(array.byte_start + 1, plot_json_string(line) + (array.arr_val.empty() ? "" : ","));
    };
    prepend("notes", note);
    prepend("revisions", revision);
    if (next == text()) return;
    history_.resize(cursor_ + 1);
    history_.push_back(std::move(next));
    ++cursor_;
}

bool DrawingEditor::undo() {
    if (!cursor_) return false;
    --cursor_;
    return true;
}

bool DrawingEditor::redo() {
    if (cursor_ + 1 == history_.size()) return false;
    ++cursor_;
    return true;
}

DrawingSource DrawingEditor::bind(const std::string& board, const std::string& variant) const {
    return {board, replace_text(text(), "variant", variant), variant, {}};
}

std::string read_studio_file(const fs::path& file) {
    std::ifstream in(file, std::ios::binary);
    if (!in) throw std::runtime_error("Cannot read " + file.string());
    in.exceptions(std::ios::badbit);
    return {std::istreambuf_iterator<char>(in), {}};
}

Names board_variants(std::string_view board) {
    Names variants{""};
    const auto root = parse_kicad_sexpr(board);
    if (const auto* list = root.find("variants")) {
        for (const auto* item : list->find_all("variant")) {
            const auto* name = item->find("name");
            if (!name || name->atom_at(1) == "base" || !variants.insert(name->atom_at(1)).second)
                throw std::invalid_argument("Reserved or duplicate variant");
        }
    }
    return variants;
}

Release render_assembly(const Pipeline& pipeline, const GuiSnapshot& snapshot, const DrawingEditor* drawing) {
    Pipeline native;
    std::map<std::string, DrawingSource> sources;
    std::map<std::string, DrawingStudio> studios;
    for (const auto& step : pipeline) {
        if (step.output == Output::Drawings) {
            if (!drawing || !snapshot.design) throw std::invalid_argument("Missing drawing input");
            for (const auto& variant : step.variants) {
                auto& source = sources[variant];
                source = drawing->bind(snapshot.design->board, variant);
                studios[variant].preview(source);
            }
        } else if (step.output != Output::AssemblyPdf && step.output != Output::AssemblyHtml) {
            continue;  // The release runner owns CAM and schematic-checked BOM/CPL.
        }
        native.push_back(step);
    }
    return run(native, snapshot, studios, sources);
}

void write_assembly(const fs::path& board, const fs::path& job, const fs::path& destination) {
    GuiDocument doc;
    doc.open(board);
    const auto steps = parse_hrjob(read_studio_file(job));
    std::optional<DrawingEditor> drawing;
    for (const auto& step : steps)
        if (step.output == Output::Drawings)
            drawing.emplace(read_studio_file(board.parent_path() / "kr_drawing.json"));
    const auto result = render_assembly(steps, doc.snapshot(), drawing ? &*drawing : nullptr);
    if (!fs::create_directory(destination)) throw std::invalid_argument("Use a new render directory");
    for (const auto& [name, data] : result.files) {
        const auto file = destination / name;
        fs::create_directories(file.parent_path());
        std::ofstream out(file, std::ios::binary);
        out.exceptions(std::ios::failbit | std::ios::badbit);
        out << data;
        out.close();
    }
}
}  // namespace kr::studio
