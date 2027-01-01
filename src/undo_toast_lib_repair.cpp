// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#include "kr/library_repair.hpp"

#include "kr/input_sha256.hpp"
#include "kr/kicad_pcb.hpp"

#include <algorithm>
#include <cmath>
#include <numeric>
#include <stdexcept>

namespace kr {
namespace {

bool valid(Box box) {
    return !box.empty() && std::isfinite(box.x1 - box.x0) && std::isfinite(box.y1 - box.y0);
}

std::string digest(const RepairFiles& files) {
    std::string bytes;
    for (const auto& [path, content] : files) {
        bytes += std::to_string(path.size()) + ":" + path;
        bytes += std::to_string(content.size()) + ":" + content;
    }
    return input_sha256(bytes);
}

}  // namespace

using Kind = LibraryKind;
LibraryKey library_key(Kind kind, const std::string& id) {
    const auto sep = kind == Kind::model ? id.find_last_of("/\\") : id.find(':');
    if (id.empty() || (sep != id.npos && sep + 1 == id.size()) || id.find_first_of("\r\n\0", 0, 3) != id.npos)
        throw std::invalid_argument("invalid library reference");
    if (sep == id.npos) return {kind, {}, id};
    return {kind, id.substr(0, sep), id.substr(sep + 1)};
}

std::string library_reference(const LibraryKey& key) {
    const auto id = key.library.empty() ? key.entry :
        key.library + (key.kind == Kind::model ? "/" : ":") + key.entry;
    if (library_key(key.kind, id) != key) throw std::invalid_argument("ambiguous replacement identifier");
    return id;
}

namespace {
struct Instance {
    std::string path;
    std::size_t offset, size;
    std::vector<std::string> contacts;
    std::size_t cache_offset = 0;
};
using Groups = std::map<LibraryKey, std::vector<Instance>>;

Groups scan(const RepairFiles& files, const LibraryCatalog& catalog) {
    Groups groups;
    for (const auto& [path, bytes] : files) {
        const auto root = parse_kicad_sexpr(bytes);
        const bool board = root.head() == "kicad_pcb";
        if (!board && root.head() != "kicad_sch") throw std::invalid_argument("expected board or schematic");
        for (const auto* item : root.find_all(board ? "footprint" : "symbol")) {
            auto record = [&](Kind kind, const KiCadSExpr& field, std::size_t index = 1) {
                const auto key = library_key(kind, field.atom_at(index));
                if (catalog.contains(key)) return;
                const auto& atom = field.items[index];
                Instance instance{path, atom.byte_start, atom.byte_end - atom.byte_start, {}};
                // Keep the local drawing linked to its original cache key.
                if (kind == Kind::symbol && !item->find("lib_name") && root.find("lib_symbols"))
                    instance.cache_offset = field.byte_end;
                if (kind != Kind::model) {
                    for (const auto* pin : item->find_all(board ? "pad" : "pin"))
                        instance.contacts.push_back(pin->atom_at(1));
                    std::sort(instance.contacts.begin(), instance.contacts.end());
                }
                groups[key].push_back(std::move(instance));
            };
            if (board) {
                record(Kind::footprint, *item);
                for (const auto* model : item->find_all("model")) record(Kind::model, *model);
            } else {
                const auto ids = item->find_all("lib_id");
                if (ids.size() != 1) throw std::invalid_argument("expected one symbol identifier");
                record(Kind::symbol, *ids.front());
                for (const auto* property : item->find_all("property"))
                    if (property->atom_at(1) == "Footprint" && !property->atom_at(2).empty())
                        record(Kind::footprint, *property, 2);
            }
        }
    }
    return groups;
}

}  // namespace

void ToastHistory::accepted(std::string label, Box affected) {
    if (label.empty() || !valid(affected)) throw std::invalid_argument("invalid action");
    history_.resize(cursor_);
    history_.push_back({std::move(label), affected});
    ++cursor_;
}

UndoToast GuiHistoryAction::toast(bool redo, Box viewport, double padding) const {
    const auto b = affected;
    const auto w = viewport.x1 - viewport.x0, h = viewport.y1 - viewport.y0;
    if (!valid(viewport) || w <= 0 || h <= 0 || !std::isfinite(padding) || padding < 0)
        throw std::invalid_argument("invalid viewport");
    UndoToast toast{(redo ? "Redo: " : "Undo: ") + label, b, {}};
    if (b.empty() || (viewport.contains({b.x0, b.y0}) && viewport.contains({b.x1, b.y1}))) return toast;
    const auto fit = b.inflated(padding);
    const double scale = std::max((fit.x1 - fit.x0) / w, (fit.y1 - fit.y0) / h);
    const double dx = w * (scale == 0 ? 1 : scale) / 2, dy = h * (scale == 0 ? 1 : scale) / 2;
    const double x = std::midpoint(b.x0, b.x1), y = std::midpoint(b.y0, b.y1);
    toast.show = Box{x - dx, y - dy, x + dx, y + dy};
    if (!valid(*toast.show)) throw std::overflow_error("camera target outside world");
    return toast;
}

UndoToast ToastHistory::undo(Box viewport, double padding) {
    if (!cursor_) throw std::out_of_range("nothing to undo");
    auto toast = history_.at(cursor_ - 1).toast(false, viewport, padding);
    --cursor_;
    return toast;
}

UndoToast ToastHistory::redo(Box viewport, double padding) {
    auto toast = history_.at(cursor_).toast(true, viewport, padding);
    ++cursor_;
    return toast;
}

MissingLibraries missing_libraries(const RepairFiles& files, const LibraryCatalog& catalog) {
    MissingLibraries result;
    for (const auto& [key, items] : scan(files, catalog)) result.emplace(key, items.size());
    return result;
}

LibraryRestore::LibraryRestore(const RepairFiles& files) : before_(files), before_hash_(digest(files)) {}

void LibraryRestore::restore(RepairFiles& files) const {
    if (digest(files) != after_hash_ || digest(before_) != before_hash_)
        throw std::logic_error("project changed since library repair");
    auto restored = before_;
    files.swap(restored);
}

LibraryRestore repair_libraries(RepairFiles& files, const LibraryCatalog& catalog,
                                const LibraryReplacements& replacements) {
    if (replacements.empty()) throw std::invalid_argument("no libraries selected");
    const auto groups = scan(files, catalog);
    struct Change { std::size_t size; std::string text; };
    std::map<std::string, std::map<std::size_t, Change, std::greater<>>> changes;
    for (const auto& [source, target] : replacements) {
        if (source.kind != target.kind || !catalog.contains(target) || !groups.contains(source))
            throw std::invalid_argument("unknown or incompatible library replacement");
        auto required = catalog.at(target);
        std::sort(required.begin(), required.end());
        const auto replacement = quote_kicad_string(library_reference(target));
        for (const auto& instance : groups.at(source)) {
            if (required != instance.contacts || (source.kind != Kind::model && (required.empty() || required.front().empty())))
                throw std::invalid_argument("pin or pad identifiers do not match");
            auto& patches = changes[instance.path];
            patches.emplace(instance.offset, Change{instance.size, replacement});
            if (instance.cache_offset) {
                const auto name = quote_kicad_string(library_reference(source));
                patches.emplace(instance.cache_offset, Change{0, " (lib_name " + name + ")"});
            }
        }
    }
    LibraryRestore snapshot(files);
    auto repaired = files;
    for (const auto& [path, spans] : changes)
        for (const auto& [offset, patch] : spans) repaired.at(path).replace(offset, patch.size, patch.text);
    snapshot.after_hash_ = digest(repaired);
    files.swap(repaired);
    return snapshot;
}

}  // namespace kr
