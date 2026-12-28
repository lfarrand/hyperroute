// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#include "kr/multi_layout_project.hpp"

#include "file_set.hpp"
#include "gui_runner.hpp"
#include "kr/gui_document.hpp"
#include "strict_json.hpp"

#include <fstream>
#include <random>
#include <stdexcept>

namespace kr {
namespace {
namespace fs = std::filesystem;
using detail::FileUpdate;
using Sheets = std::map<std::string, std::string>;

void require(bool ok, const std::string& message) {
    if (!ok) throw std::runtime_error(message);
}

fs::path sibling(fs::path path, const char* extension) {
    return path.replace_extension(extension);
}

// Compare existing directories by identity, including case aliases on Windows.
bool inside(const fs::path& file, const fs::path& directory) {
    if (!fs::exists(directory)) return false;
    for (auto path = file.parent_path(); ; path = path.parent_path()) {
        if (fs::equivalent(path, directory)) return true;
        if (path == path.root_path()) return false;
    }
}

Sheets read_sheets(const fs::path& root) {
    Sheets files;
    for (const auto& name : extract_schematic_netlist_file(root.string()).loaded_sheets) {
        const auto path = root.parent_path() / name;
        require(path.extension() == ".kicad_sch" && fs::canonical(path) == path,
                "Select a local schematic sheet. " + name);
        files.emplace(name, FileUpdate(path).original.value());
    }
    return files;
}

// Each job starts in a new directory. Keep the sheet name and hierarchy,
// and map only this layout's board and rules to the sheet stem.
struct Stage {
    fs::path dir = fs::canonical(fs::temp_directory_path()) / ("kr-layout-" + std::to_string(std::random_device{}()));
    fs::path sheet, board;

    Stage() {
        require(fs::create_directory(dir), "Cannot create a private layout directory.");
    }
    ~Stage() {
        std::error_code ec;
        fs::remove_all(dir, ec);
    }

    void populate(const Sheets& sheets, const BoardLayout& layout) {
#ifndef _WIN32
        fs::permissions(dir, fs::perms::owner_all);
#endif
        const auto write = [](const fs::path& file, const std::string& text) {
            fs::create_directories(file.parent_path());
            std::ofstream out(file, std::ios::binary);
            out.exceptions(std::ios::badbit | std::ios::failbit);
            out << text;
            out.close();
        };
        sheet = dir / layout.root_sheet.filename();
        board = sibling(sheet, ".kicad_pcb");
        for (const auto& [name, bytes] : sheets) write(dir / name, bytes);
        const auto& files = layout.current();
        write(board, files.board);
        if (files.project) write(sibling(sheet, ".kicad_pro"), *files.project);
        if (files.rules) write(sibling(sheet, ".kicad_dru"), *files.rules);
    }
};

LayoutFiles read_layout(const fs::path& board) {
    GuiDocument document;
    document.open(board);
    const auto snapshot = document.snapshot();
    return {snapshot.design->board, snapshot.design->project, snapshot.design->rules};
}

void publish(const fs::path& board, const LayoutFiles* before, const LayoutFiles& after) {
    require(fs::canonical(board.parent_path()) == board.parent_path(), "The layout directory changed.");
    std::vector<FileUpdate> changes;
    const auto add = [&](const fs::path& path, const std::string* old, const std::string* candidate) {
        FileUpdate file(path);
        require(old ? file.original && *file.original == *old : !file.original,
                "The layout file changed or already exists. " + path.string());
        if (candidate) {
            file.candidate = candidate;
            changes.push_back(std::move(file));
        }
    };
    add(board, before ? &before->board : nullptr, &after.board);
    const auto ptr = [](const auto& value) { return value ? &*value : nullptr; };
    add(sibling(board, ".kicad_pro"), before ? ptr(before->project) : nullptr, ptr(after.project));
    add(sibling(board, ".kicad_dru"), before ? ptr(before->rules) : nullptr, ptr(after.rules));
    detail::publish_files(changes, {});
}

void invalidate(BoardLayout& layout) {
    layout.needs_sync = layout.needs_check = true;
}

LayoutParity parity(const Stage& stage, const SyncChecks& checks) {
    const auto board = stage.board.filename().string();
    const std::vector<std::string> args{"pcb", "drc", "--schematic-parity", "--severity-all",
                                        "--format", "json", "--output", "parity.json", board};
    if (checks.run) {
        checks.run(checks.kicad_cli, args, stage.dir);
    } else {
        GuiProcessRunner process;
        if (process.start(checks.kicad_cli, args, stage.dir.string())) {
            while (process.is_running()) std::this_thread::sleep_for(std::chrono::milliseconds(10));
        }
        const auto result = process.snapshot();
        if (result.status != GuiRunStatus::Finished || result.exit_code != 0) {
            auto message = checks.kicad_cli + " failed. " + result.status_detail;
            for (const auto& line : result.lines) message += "\n" + line;
            throw std::runtime_error(message);
        }
    }
    auto report = FileUpdate(stage.dir / "parity.json").original;
    require(report.has_value(), "KiCad did not write a parity report.");
    detail::JsonValue json;
    std::string error;
    if (!detail::StrictJsonParser(*report).parse(json, error)) throw std::runtime_error(error);
    const auto& differences = json.obj_val.at("schematic_parity");
    require(json.obj_val.at("source").str_val == board && json.obj_val.at("kicad_version").str_val == "10.0.9" &&
            differences.kind == detail::JsonValue::Kind::Array, "Invalid KiCad parity report.");
    return {differences.arr_val.empty(), std::move(*report)};
}

}  // namespace

MultiLayoutProject::MultiLayoutProject(const fs::path& root_sheet) : root_(fs::canonical(root_sheet)) {
    require(root_.extension() == ".kicad_sch", "Select the root schematic.");
    refresh();
}

void MultiLayoutProject::check_name(const std::string& name, LayoutId except) const {
    require(name.find_first_not_of(" \t\r\n") != std::string::npos, "Enter a layout name.");
    for (const auto& [id, other] : layouts_) {
        require(id == except || other.name != name, "This layout name already exists.");
    }
}

LayoutId MultiLayoutProject::add(std::string name, const fs::path& board, std::optional<LayoutFiles> initial) {
    check_name(name);
    require(board.extension() == ".kicad_pcb", "Select a PCB file.");
    BoardLayout row;
    row.name = std::move(name);
    row.root_sheet = root_;
    row.board = fs::canonical(fs::absolute(board).parent_path()) / board.filename();
    row.outputs = sibling(row.board, ".outputs");
    require(!inside(root_, row.outputs), "The output directory contains the schematic.");
    for (const auto& [id, other] : layouts_) {
        require(row.board != other.board && (initial || !fs::equivalent(row.board, other.board)),
                "This board already has a layout.");
        require(!inside(row.board, other.outputs) && !inside(other.board, row.outputs),
                "Keep boards outside layout output directories.");
    }
    row.saved_ = initial ? std::move(*initial) : read_layout(row.board);
    row.history_.push_back(row.saved_);
    const bool created = fs::create_directory(row.outputs);
    require(created || (!initial && !fs::is_symlink(row.outputs)), "Select a separate output directory.");
    if (initial) {
        try {
            publish(row.board, nullptr, row.saved_);
        } catch (...) {
            fs::remove(row.outputs);
            throw;
        }
    }
    const auto id = next_++;
    layouts_.emplace(id, std::move(row));
    if (!active_) active_ = id;
    return id;
}

LayoutId MultiLayoutProject::bind(std::string name, const fs::path& existing_board) {
    return add(std::move(name), existing_board, std::nullopt);
}

LayoutId MultiLayoutProject::create_empty(std::string name, const fs::path& board, unsigned layers,
                                           std::optional<std::string> project, std::optional<std::string> rules) {
    require(layers >= 2 && layers <= 32 && layers % 2 == 0, "Select an even layer count from 2 to 32.");
    std::string text = "(kicad_pcb (version 20260206) (generator \"hyperroute\") (layers (0 \"F.Cu\" signal)";
    for (unsigned i = 1; i <= layers - 2; ++i) {
        text += " (" + std::to_string(2 * i + 2) + " \"In" + std::to_string(i) + ".Cu\" signal)";
    }
    text += " (2 \"B.Cu\" signal)) (setup))\n";
    return add(std::move(name), board, LayoutFiles{std::move(text), std::move(project), std::move(rules)});
}

LayoutId MultiLayoutProject::copy(LayoutId source, std::string name, const fs::path& board) {
    return add(std::move(name), board, layout(source).current());
}

void MultiLayoutProject::rename(LayoutId id, std::string name) {
    check_name(name, id);
    layouts_.at(id).name = std::move(name);
}

void MultiLayoutProject::select(LayoutId id) {
    require(layouts_.contains(id), "Unknown layout.");
    active_ = id;
}

void MultiLayoutProject::remove(LayoutId id) {
    require(layouts_.erase(id) == 1, "Unknown layout.");
    if (active_ == id) {
        active_.reset();
        if (!layouts_.empty()) active_ = layouts_.begin()->first;
    }
}

void MultiLayoutProject::edit(LayoutId id, LayoutFiles files) {
    auto& row = layouts_.at(id);
    const auto& old = row.current();
    if (old == files) return;
    require(old.project.has_value() == files.project.has_value() && old.rules.has_value() == files.rules.has_value(),
            "Keep the layout's companion files.");
    read_kicad_pcb(files.board, UnknownBoardToken::Preserve);
    row.history_.push_back(std::move(files));
    invalidate(row);
}

void MultiLayoutProject::undo(LayoutId id) {
    auto& row = layouts_.at(id);
    require(row.can_undo(), "No layout edit to undo.");
    row.history_.pop_back();
    invalidate(row);
}

void MultiLayoutProject::save(LayoutId id) {
    auto& row = layouts_.at(id);
    publish(row.board, &row.saved_, row.current());
    row.saved_ = row.current();
}

bool MultiLayoutProject::refresh() {
    const auto mark_all = [&] {
        ++sheet_revision_;
        for (auto& [id, row] : layouts_) invalidate(row);
    };
    try {
        auto files = read_sheets(root_);
        if (files == sheets_) return false;
        sheets_ = std::move(files);
    } catch (...) {
        mark_all();
        throw;
    }
    mark_all();
    return true;
}

BoardSyncReport MultiLayoutProject::synchronize(LayoutId id, const SyncChecks& checks, const BoardSyncOptions& options) {
    refresh();
    Stage stage;
    stage.populate(sheets_, layout(id));
    const auto revision = sheet_revision_;
    const auto before = layout(id).current();
    SyncSchPcbWorkflow sync(SyncCommand::SchematicToPcb, stage.sheet, options);
    auto report = sync.preview();
    if (report.updated_pcb_text != before.board) sync.apply(checks);
    refresh();
    require(revision == sheet_revision_ && before == layout(id).current(), "The design changed during synchronization.");
    edit(id, {report.updated_pcb_text, before.project, before.rules});
    layouts_.at(id).needs_sync = false;
    return report;
}

void MultiLayoutProject::check_parity(LayoutId id, const SyncChecks& checks) {
    refresh();
    layouts_.at(id).needs_check = true;
    Stage stage;
    stage.populate(sheets_, layout(id));
    const auto revision = sheet_revision_;
    const auto before = layout(id).current();
    auto result = parity(stage, checks);
    refresh();
    require(revision == sheet_revision_ && before == layout(id).current(), "The design changed during the parity check.");
    require(read_layout(stage.board) == before && read_sheets(stage.sheet) == sheets_,
            "The parity tool changed a staged input.");
    auto& row = layouts_.at(id);
    row.last_check = std::move(result);
    row.needs_check = false;
}

}  // namespace kr
