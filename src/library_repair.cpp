// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#include "kr/library_repair.hpp"

#include "file_set.hpp"
#include "gui_runner.hpp"
#include "kr/input_sha256.hpp"
#include "kr/kicad_pcb.hpp"
#include "kr/project_resources.hpp"

#include <stdexcept>

namespace kr {
namespace {
namespace fs = std::filesystem;
using Kind = LibraryKind;

ResourceKind resource(Kind kind) {
    if (kind == Kind::symbol) return ResourceKind::symbol;
    if (kind == Kind::footprint) return ResourceKind::footprint;
    return ResourceKind::model;
}

fs::path local(const fs::path& board, const std::string& name) {
    const auto path = fs::canonical(board.parent_path()) / gui_path(name);
    if (fs::canonical(path) != path) throw std::runtime_error("The library path changed.");
    return path;
}

std::string read(const fs::path& board, const ProjectResource& file) {
    auto bytes = detail::FileUpdate(local(board, file.source.file)).original;
    if (!bytes || input_sha256(*bytes) != file.sha256) throw std::runtime_error("The project changed during scan.");
    return std::move(*bytes);
}

ResourceUse target_use(const LibraryKey& target) {
    return {"repair", resource(target.kind), library_reference(target)};
}

ProjectResourceAudit audit(const fs::path& board, const LibraryReplacements& replacements) {
    ProjectResourceRequest request;
    request.board = gui_path_text(board.filename());
    for (const auto& [source, target] : replacements) request.outputs.push_back(target_use(target));
    return audit_project_resources(board.parent_path(), request);
}

// Unit drawings contain the pin numbers. A missing number or an inherited
// definition without a complete contact list cannot establish compatibility.
void pins(const KiCadSExpr& symbol, std::vector<std::string>& result) {
    if (symbol.find("extends")) throw std::invalid_argument("Select a symbol with explicit pins.");
    for (const auto* pin : symbol.find_all("pin")) {
        const auto numbers = pin->find_all("number");
        if (numbers.size() != 1) throw std::invalid_argument("Check the symbol pin numbers.");
        result.push_back(numbers.front()->atom_at(1));
    }
    for (const auto* unit : symbol.find_all("symbol")) pins(*unit, result);
}

LibraryCatalog resolve(const fs::path& board, const LibraryReplacements& replacements) {
    const auto report = audit(board, replacements);
    LibraryCatalog catalog;
    for (const auto& [source, target] : replacements) {
        if (catalog.contains(target)) continue;
        const auto& file = report.resources.at(target_use(target));
        if (file.status != ResourceStatus::verified)
            throw std::invalid_argument("Cannot verify replacement " + library_reference(target));
        auto& contacts = catalog[target];
        if (target.kind == Kind::model) continue;
        const auto root = parse_kicad_sexpr(read(board, file));
        if (target.kind == Kind::footprint) {
            for (const auto* pad : root.find_all("pad")) contacts.push_back(pad->atom_at(1));
        } else {
            for (const auto* symbol : root.find_all("symbol"))
                if (symbol->atom_at(1) == target.entry) pins(*symbol, contacts);
        }
    }
    return catalog;
}

}  // namespace

LibraryRepair::LibraryRepair(const fs::path& board)
    : board_(fs::absolute(board).lexically_normal()), name_(gui_path_text(board.filename())) {
    if (board_.extension() != ".kicad_pcb") throw std::invalid_argument("Open a KiCad board for library repair.");
    const auto report = audit(board_, {});
    for (const auto& [use, file] : report.resources) {
        if (use.kind != ResourceKind::board && use.kind != ResourceKind::sheet && use.kind != ResourceKind::output)
            continue;
        if (use.kind == ResourceKind::sheet && use.owner == "project" && file.status == ResourceStatus::missing)
            continue;  // A board can stand alone.
        if (file.status != ResourceStatus::verified)
            throw std::runtime_error("Cannot scan " + use.reference);
        if (!before_.contains(file.source.file)) before_.emplace(file.source.file, read(board_, file));
    }
    missing_ = missing_libraries(before_, {});
    for (const auto& [use, file] : report.resources) {
        if (file.status != ResourceStatus::verified) continue;
        // A model in a library directory can have the same relative name as a missing board model.
        if (!before_.contains(use.owner.substr(0, use.owner.rfind('#')))) continue;
        if (use.kind == ResourceKind::symbol || use.kind == ResourceKind::footprint || use.kind == ResourceKind::model) {
            const auto kind = use.kind == ResourceKind::symbol ? Kind::symbol :
                              use.kind == ResourceKind::footprint ? Kind::footprint : Kind::model;
            missing_.erase(library_key(kind, use.reference));
        }
    }
}

void LibraryRepair::prepare(const LibraryReplacements& replacements) {
    discard_preview();
    std::size_t count = 0;
    for (const auto& [source, target] : replacements) {
        if (!missing_.contains(source)) throw std::invalid_argument("Select a missing binding.");
        count += missing_.at(source);
    }
    auto candidate = before_;
    repair_libraries(candidate, resolve(board_, replacements), replacements);
    targets_ = replacements;
    after_.swap(candidate);
    count_ = count;
}

void LibraryRepair::publish(const fs::path& board, bool forward) const {
    if (board.lexically_normal() != board_) throw std::logic_error("The repair belongs to another board.");
    if (forward) {
        // Recheck the complete group and each target at Apply and Redo.
        LibraryRepair current(board_);
        if (current.before_ != before_) throw std::logic_error("Scan the changed project again.");
        current.prepare(targets_);
        if (current.after_ != after_) throw std::logic_error("Preview the repair again.");
    }
    const auto& source = forward ? before_ : after_;
    const auto& destination = forward ? after_ : before_;
    std::vector<detail::FileUpdate> updates;
    for (const auto& [name, bytes] : source) {
        auto& update = updates.emplace_back(local(board_, name));
        if (update.original != bytes) throw std::logic_error("The project changed. Check " + name);
        update.candidate = &destination.at(name);
    }
    detail::publish_files(updates, {});
}

}  // namespace kr
