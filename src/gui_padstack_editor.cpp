// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2027 Lee Farrand
#include "gui_padstack_editor.hpp"
#include "kr/padstack_library_editor.hpp"
#include "gui_runner.hpp"

#include <algorithm>
#include <fstream>
#include <sstream>
#include <stdexcept>

namespace kr {
namespace fs = std::filesystem;

PadstackView padstack_view(const HrPad& p) {
    PadstackView view;
    view.layers = PadstackEditor::section(p);
    for (const auto& row : view.layers) {
        const auto& land = row.land;
        auto& spans = view.spans.emplace_back();
        auto add = [&](SectionMaterial material, double start, double end) {
            if (end <= start) return;
            spans.push_back({material, start, end});
            view.radius_nm = std::max(view.radius_nm, end);
        };
        const auto copper = 0.5 * land.diameter_nm, cut = 0.5 * row.hole_nm;
        add(SectionMaterial::Hole, 0, cut - row.barrel_nm);
        add(SectionMaterial::Barrel, cut - row.barrel_nm, cut);
        add(SectionMaterial::Land, cut, copper);
        add(SectionMaterial::Antipad, copper, copper + land.antipad_nm);
        if (land.spokes) add(SectionMaterial::Thermal, copper, copper + land.antipad_nm);
        add(SectionMaterial::Route, land.ring_inner_nm, land.route_outer_nm);
        add(SectionMaterial::Via, land.ring_inner_nm, land.via_outer_nm);
        add(SectionMaterial::Mask, 0, 0.5 * static_cast<double>(row.mask_diameter_nm));
        add(SectionMaterial::Paste, 0, 0.5 * static_cast<double>(row.paste_diameter_nm));
    }
    return view;
}

GuiPadstackEditor::GuiPadstackEditor(HrPad p, HrPadBoards boards, HrPadRules rules, std::vector<HrPad> others)
    : library_(
          [&] {
              others.push_back(p);
              return std::move(others);
          }(),
          std::move(boards), rules),
      history_{p}, id_(p.id) {}

void GuiPadstackEditor::edit(HrPad pad) {
    pad.json();
    if (pad == draft()) return;
    history_.resize(cursor_ + 1);
    history_.push_back(std::move(pad));
    ++cursor_;
    review_.reset();
}

bool GuiPadstackEditor::undo() {
    if (!cursor_) return false;
    --cursor_;
    review_.reset();
    return true;
}

bool GuiPadstackEditor::redo() {
    if (cursor_ + 1 == history_.size()) return false;
    ++cursor_;
    review_.reset();
    return true;
}

void GuiPadstackEditor::preview() {
    review_.reset();
    if (draft().id != id_) throw std::invalid_argument("Select the original padstack ID for propagation.");
    review_ = library_.preview(draft());
}

bool GuiPadstackEditor::approve() {
    if (!review_ || !library_.approve(*review_)) return false;
    review_.reset();
    history_ = {library_.definition(id_)};
    cursor_ = 0;
    return true;
}

bool GuiPadstackEditor::rollback() {
    if (!library_.rollback()) return false;
    review_.reset();
    history_ = {library_.definition(id_)};
    cursor_ = 0;
    return true;
}

void GuiPadstackEditor::export_snapshot(const fs::path& directory) const {
    const auto& boards = library_.boards();
    if (!boards.empty() && draft() != library_.definition(id_))
        throw std::invalid_argument("Approve the board diff before export.");
    auto staging = directory;
    staging += ".staging";
    if (directory.filename().empty() || fs::exists(directory) || !fs::create_directory(staging))
        throw std::invalid_argument("Select a new output directory.");
    try {
        auto write = [&](const fs::path& filename, const std::string& bytes) {
            std::ofstream out;
            out.exceptions(std::ios::failbit | std::ios::badbit);
            out.open(staging / filename, std::ios::binary);
            out << bytes;
            out.close();
        };
        for (const auto& [id, pad] : library_.definitions()) {
            const auto& selected = id == id_ ? draft() : pad;
            auto file = selected.id + ".hrpad";
            if (fs::exists(staging / file)) throw std::invalid_argument("Duplicate output name.");
            write(file, selected.json());
        }
        std::size_t index = 0;
        for (const auto& [path, bytes] : boards)
            write(gui_path(std::to_string(++index) + "-" + gui_path_text(gui_path(path).filename())), bytes);
        fs::rename(staging, directory);
    } catch (...) {
        std::error_code ec;
        fs::remove_all(staging, ec);
        throw;
    }
}

void PadstackPanel::load() {
    std::istringstream lines(inputs);
    std::vector<HrPad> pads;
    HrPadBoards boards;
    for (std::string line; std::getline(lines, line);) {
        if (line.ends_with('\r')) line.pop_back();
        if (line.empty()) continue;
        const auto path = gui_path(line);
        std::ifstream in(path, std::ios::binary);
        if (!in) throw std::invalid_argument("Cannot read " + line);
        std::string bytes{std::istreambuf_iterator<char>(in), {}};
        if (path.extension() == ".hrpad")
            pads.push_back(HrPad::parse(bytes));
        else if (path.extension() != ".kicad_pcb" || !boards.emplace(line, std::move(bytes)).second)
            throw std::invalid_argument("Expected unique KiCad boards or .hrpad files.");
    }
    if (pads.empty()) throw std::invalid_argument("Supply a .hrpad file.");
    auto first = pads.front();
    pads.erase(pads.begin());
    model = GuiPadstackEditor(first, std::move(boards), rules, std::move(pads));
    form = std::move(first);
    layer = 0;
}

} // namespace kr
