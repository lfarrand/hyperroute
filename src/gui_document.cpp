// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#include "kr/project_view_only.hpp"
#include "kr/gui_document.hpp"
#include "kr/library_repair.hpp"
#include "kr/gui_schematic_editor.hpp"
#include "kr/gui_schematic_view.hpp"

#include "file_set.hpp"
#include "gui_runner.hpp"
#include "kr/board_input.hpp"
#include "kr/checkpoint.hpp"
#include "kr/hr_format.hpp"

#include <algorithm>
#include <array>
#include <cerrno>
#include <chrono>
#include <fstream>
#include <iostream>
#include <stdexcept>
#include <thread>
#include <utility>

#ifdef _WIN32
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#else
#include <fcntl.h>
#include <unistd.h>
#endif

namespace kr {
namespace {
namespace fs = std::filesystem;

void rename_retry(const fs::path& src, const fs::path& dst, std::error_code& ec) {
    fs::rename(src, dst, ec);
#ifdef _WIN32
    for (int attempt = 0; attempt < 10 && ec; ++attempt) {
        if (ec != std::errc::permission_denied && ec.value() != ERROR_ACCESS_DENIED &&
            ec.value() != ERROR_SHARING_VIOLATION) break;
        std::this_thread::sleep_for(std::chrono::milliseconds(10));
        ec.clear();
        fs::rename(src, dst, ec);
    }
#endif
}

void rename_retry(const fs::path& src, const fs::path& dst) {
    std::error_code ec;
    rename_retry(src, dst, ec);
    if (ec) throw fs::filesystem_error("rename", src, dst, ec);
}

fs::path board_path(const fs::path& path) {
    if (path.extension() != ".kicad_pcb" && path.extension() != ".hr")
        throw std::invalid_argument("Select a .hr or .kicad_pcb file.");
    return fs::absolute(path);
}

std::optional<std::string> read_file(const fs::path& path) {
    const auto status = fs::symlink_status(path);
    if (!fs::exists(status)) return std::nullopt;
    if (!fs::is_regular_file(status)) throw std::runtime_error("Expected a regular file at " + gui_path_text(path));
    std::ifstream in(path, std::ios::binary);
    const auto size = fs::file_size(path);
    if (path.extension() == ".hr" && size > HrReadLimits{}.file_bytes) throw HrError("hr.size: file too large");
    std::string bytes(size, '\0');
    if (!in.read(bytes.data(), static_cast<std::streamsize>(bytes.size())) ||
        in.peek() != std::char_traits<char>::eof() || in.bad()) {
        throw std::runtime_error("Cannot read " + gui_path_text(path));
    }
    return bytes;
}

// Use names for records that can move. Distinguish identical records by occurrence.
void index_objects(GuiDesign& design, const KiCadSExpr& parent, const std::string& scope) {
    std::map<std::string, std::size_t> counts;
    for (const auto& item : parent.items) {
        if (!item.is_list) continue;
        const auto* uuid = item.find("uuid");
        if (!uuid) uuid = item.find("tstamp");
        std::string key;
        if (uuid && uuid->size() > 1 && !uuid->items[1].atom.empty()) {
            key = "uuid:" + uuid->atom_at(1);
        } else {
            key = scope + "/" + item.head() + ":";
            if ((item.head() == "property" || item.head() == "net" || item.head() == "pad") &&
                item.size() > 1 && !item.items[1].is_list) {
                key += item.atom_at(1);
            } else if (const auto* ref = item.find("property");
                       ref && ref->size() > 2 && ref->items[1].atom == "Reference") {
                key += ref->items[2].atom;
            } else if (item.head() != "at" && item.head() != "layer") {
                // A footprint owns one position and one layer. Their values can change.
                key += input_sha256(std::string_view(design.board).substr(item.byte_start,
                                                                         item.byte_end - item.byte_start));
            }
        }
        const auto occurrence = counts[key]++;
        if (occurrence) key = "duplicate:" + std::to_string(occurrence) + ":" + key;
        design.object_keys.emplace(item.byte_start, key);
        if (item.head() == "footprint" || item.head() == "module") index_objects(design, item, key);
    }
}

std::shared_ptr<const GuiDesign> make_design(GuiDesign design) {
    const auto pcb = read_kicad_pcb(design.board, UnknownBoardToken::Preserve);
    index_objects(design, pcb.root, "board");
    return std::make_shared<const GuiDesign>(std::move(design));
}

struct Target {
    fs::path path;
    const std::string* before;
    const std::string* after;
    fs::path replacement;
    fs::path backup;
    bool published = false;

    void check() const {
        const auto bytes = read_file(path);
        if (before ? !bytes || *bytes != *before : bytes.has_value()) {
            throw std::runtime_error("The file changed outside the document or already exists. " + gui_path_text(path));
        }
    }

    bool changed() const {
        return before && after ? *before != *after : before != after;
    }
};

std::vector<Target> targets(const fs::path& board, const GuiDesign* before, const GuiDesign& after) {
    const auto file = [](const std::optional<std::string>& value) { return value ? &*value : nullptr; };
    std::vector<Target> files{
        {board, before ? &before->board : nullptr, &after.board, {}, {}},
        {fs::path(board).replace_extension(".kicad_pro"), before ? file(before->project) : nullptr,
         file(after.project), {}, {}},
        {fs::path(board).replace_extension(".kicad_dru"), before ? file(before->rules) : nullptr,
         file(after.rules), {}, {}},
    };
    for (const auto& [name, text] : after.sheets)
        files.push_back({board.parent_path() / gui_path(name), before ? &before->sheets.at(name) : nullptr,
                         &text, {}, {}});
    return files;
}

bool try_link(GuiDocument::LinkFile& link_file, const fs::path& source, const fs::path& destination) {
    std::error_code ec;
    link_file(source, destination, ec);
    if (!ec) return true;
    if (ec == std::errc::operation_not_supported || ec == std::errc::not_supported ||
        ec == std::errc::function_not_supported || ec == std::errc::cross_device_link) return false;
#ifdef _WIN32
    if (ec.category() == std::system_category() &&
        (ec.value() == ERROR_INVALID_FUNCTION || ec.value() == ERROR_NOT_SUPPORTED ||
         ec.value() == ERROR_NOT_SAME_DEVICE || ec.value() == ERROR_CALL_NOT_IMPLEMENTED)) return false;
#else
    // Some file systems report EPERM for a hard link.
    if (ec == std::errc::operation_not_permitted) return false;
#endif
    throw fs::filesystem_error("Cannot create a hard link", source, destination, ec);
}

void write_exclusive(Target& file) {
#ifdef _WIN32
    const auto handle = CreateFileW(file.path.c_str(), GENERIC_WRITE, 0, nullptr, CREATE_NEW,
                                    FILE_ATTRIBUTE_NORMAL, nullptr);
    if (handle == INVALID_HANDLE_VALUE) {
        const std::error_code ec(static_cast<int>(GetLastError()), std::system_category());
        throw fs::filesystem_error("Cannot create the file", file.path, ec);
    }
#else
    const int handle = ::open(file.path.c_str(), O_WRONLY | O_CREAT | O_EXCL, 0666);
    if (handle == -1) {
        const std::error_code ec(errno, std::generic_category());
        throw fs::filesystem_error("Cannot create the file", file.path, ec);
    }
#endif
    // Rollback must remove a partial file only if this call created it.
    file.published = true;
    std::error_code error;
    std::string_view bytes = *file.after;
    while (!bytes.empty()) {
        const auto size = std::min<std::size_t>(bytes.size(), 1024 * 1024);
#ifdef _WIN32
        DWORD count = 0;
        if (!WriteFile(handle, bytes.data(), static_cast<DWORD>(size), &count, nullptr)) {
            error = {static_cast<int>(GetLastError()), std::system_category()};
            break;
        }
#else
        const auto count = ::write(handle, bytes.data(), size);
        if (count < 0) {
            if (errno == EINTR) continue;
            error = {errno, std::generic_category()};
            break;
        }
#endif
        if (count == 0) {
            error = std::make_error_code(std::errc::io_error);
            break;
        }
        bytes.remove_prefix(static_cast<std::size_t>(count));
    }
#ifdef _WIN32
    if (!CloseHandle(handle) && !error) error = {static_cast<int>(GetLastError()), std::system_category()};
#else
    if (::close(handle) != 0 && !error) error = {errno, std::generic_category()};
#endif
    if (error) throw fs::filesystem_error("Cannot write the file", file.path, error);
}

// Stage each replacement on its destination volume. Keep all originals until
// the last replacement and cancellation check succeed.
void publish(std::span<Target> files, GuiDocument::LinkFile& link_file, const std::function<bool()>& cancel = {}) {
    for (const auto& file : files) inspect::require_write(file.path);
    std::map<fs::path, fs::path> directories;
    const auto check_cancel = [&] {
        if (cancel && cancel()) throw std::runtime_error("File publication stopped.");
    };
    const auto clean = [&] {
        for (const auto& [parent, scratch] : directories) {
            if (!scratch.empty()) fs::remove_all(scratch);
        }
    };
    try {
        for (auto& file : files) {
            check_cancel();
            file.check();
            auto& scratch = directories[file.path.parent_path()];
            if (scratch.empty()) {
                auto path = file.path;
                path += ".save";
                if (!fs::create_directory(path)) throw std::runtime_error("Check the save directory " + gui_path_text(path));
                scratch = std::move(path);
#ifndef _WIN32
                fs::permissions(scratch, fs::perms::owner_all);
#endif
            }
            if (!file.changed()) continue;
            file.replacement = scratch / file.path.filename();
            file.backup = file.replacement;
            file.backup += ".old";
            if (file.after && file.after->starts_with(hr_magic)) {
                std::string error;
                if (!write_file_atomic(file.replacement, *file.after, &error, nullptr, true)) throw HrError(error);
            } else if (file.after) {
                std::ofstream out(file.replacement, std::ios::binary);
                out.write(file.after->data(), static_cast<std::streamsize>(file.after->size()));
                out.close();
                if (!out) throw std::runtime_error("Cannot write " + gui_path_text(file.replacement));
            }
        }
        for (auto& file : files) {
            check_cancel();
            file.check();
            if (!file.changed()) continue;
            if (file.before) {
                const auto perms = fs::status(file.path).permissions();
                constexpr auto writable = fs::perms::owner_write | fs::perms::group_write | fs::perms::others_write;
                if ((perms & writable) == fs::perms::none) {
                    throw std::runtime_error("The file is read-only. " + gui_path_text(file.path));
                }
                if (!try_link(link_file, file.path, file.backup)) {
                    fs::copy_file(file.path, file.backup, fs::copy_options::overwrite_existing);
                }
                if (file.after) {
                    fs::permissions(file.replacement, perms);
                    rename_retry(file.replacement, file.path);
                } else {
                    fs::remove(file.path);
                }
            } else if (!try_link(link_file, file.replacement, file.path)) {
                write_exclusive(file);
            }
            file.published = true;
        }
        check_cancel();
    } catch (const std::exception& error) {
        std::string failures;
        for (auto it = files.rbegin(); it != files.rend(); ++it) {
            if (!it->published) continue;
            std::error_code ec;
            if (it->before) rename_retry(it->backup, it->path, ec);
            else fs::remove(it->path, ec);
            if (ec) failures += " " + gui_path_text(it->path) + " " + ec.message();
        }
        if (!failures.empty()) {
            for (const auto& [parent, scratch] : directories) failures += " Check " + gui_path_text(scratch);
            throw std::runtime_error(std::string(error.what()) + " Restore failed." + failures);
        }
        clean();
        throw;
    }
    // The files are committed. A cleanup problem must not turn a successful
    // publication into a refusal after the backups are gone.
    for (const auto& [parent, scratch] : directories) {
        std::error_code ec;
        fs::remove_all(scratch, ec);
        if (ec) std::cerr << "warning: Cannot remove " << scratch << ": " << ec.message() << '\n';
    }
}

}  // namespace

detail::FileUpdate::FileUpdate(const fs::path& destination)
    : path(fs::absolute(destination)), original(read_file(path)) {}

void detail::publish_files(std::span<const FileUpdate> files, const std::function<bool()>& cancel) {
    for (const auto& file : files)
        if (!file.candidate) throw std::logic_error("The output has no candidate.");
    replace_files(files, cancel);
}

void detail::replace_files(std::span<const FileUpdate> files, const std::function<bool()>& cancel) {
    std::vector<Target> updates;
    for (const auto& file : files)
        updates.push_back({file.path, file.original ? &*file.original : nullptr, file.candidate, {}, {}});
    publish(updates, fs::create_hard_link, cancel);
}

GuiSnapshot GuiDocument::inspect(GuiDesign design) {
    return {0, make_design(std::move(design))};
}

bool GuiDocument::view_only() const { return inspect::locked(path_); }

void GuiDocument::set_view_only(bool enabled) { inspect::set_project_lock(path_, enabled); }

void GuiDocument::close() {
    if (dirty() || preview_) throw std::logic_error("Save or discard the current edits first.");
    path_.clear();
    history_.clear();
    actions_.clear();
    build_ = {};
    activate(GuiPcbTool::Select);
    saved_.reset();
    saved_hr_.clear();
    cursor_ = 0;
    ++revision_;
}

void GuiDocument::open(const fs::path& board) {
    auto path = board_path(board);
    auto bytes = read_file(path);
    if (!bytes) throw std::runtime_error("Cannot find " + gui_path_text(path));
    std::string binary;
    if (path.extension() == ".hr") {
        binary = std::move(*bytes);
        *bytes = read_hr_bytes(binary, {}, UnknownBoardToken::Preserve).raw_text;
    }
    auto design = make_design({std::move(*bytes), read_file(fs::path(path).replace_extension(".kicad_pro")),
                               read_file(fs::path(path).replace_extension(".kicad_dru")), {}});
    auto files = targets(path, design.get(), *design);
    if (!binary.empty()) files[0].before = &binary;
    for (const auto& file : files) file.check();
    saved_hr_ = std::move(binary);
    build_ = {};
    action_ = Action::Edit;
    history_ = {{design, {}, false}};
    actions_.clear();
    activate(GuiPcbTool::Select);
    saved_ = std::move(design);
    path_ = std::move(path);
    cursor_ = 0;
    cancel();
    ++revision_;
}

GuiSnapshot GuiDocument::snapshot() const {
    return {revision_, std::make_shared<const GuiDesign>(*history_.at(cursor_).design)};
}

void GuiDocument::check_source() const {
    if (!saved_) throw std::logic_error("Open a board first.");
    auto files = targets(path_, saved_.get(), *saved_);
    if (!saved_hr_.empty()) files[0].before = &saved_hr_;
    for (const auto& file : files) file.check();
}

void GuiDocument::attach_schematic() {
    if (path_.extension() != ".kicad_pcb" || preview_ || dirty() || can_undo() || can_redo())
        throw std::logic_error("Open a clean KiCad board first.");
    check_source();
    if (!saved_->sheets.empty()) return;
    const auto sheet = fs::path(path_).replace_extension(".kicad_sch");
    GuiSchematicEditor editor;
    editor.open(sheet);
    auto design = std::make_shared<GuiDesign>(*saved_);
    design->root_sheet = gui_path_text(sheet.filename());
    design->sheets = editor.document().files();
    for (const auto& file : targets(path_, design.get(), *design)) file.check();
    history_[cursor_].design = saved_ = std::move(design);
    ++revision_;
}

void GuiDocument::apply_project(GuiDesign candidate, std::uint64_t base_revision) {
    inspect::require_write(path_);
    if (revision_ != base_revision || history_.empty() || preview_)
        throw std::logic_error("Check the local project revision.");
    const auto& old = *history_[cursor_].design;
    if (candidate.root_sheet != old.root_sheet || candidate.sheets.size() != old.sheets.size())
        throw std::logic_error("The sheet list changed.");
    for (const auto& [name, text] : old.sheets)
        if (!candidate.sheets.contains(name)) throw std::logic_error("A sheet is missing.");
    candidate.object_keys.clear();
    preview_ = make_design(std::move(candidate));
    try {
        accept();
    } catch (...) {
        cancel();
        throw;
    }
}

void GuiDocument::stage(const GuiCommand& command) {
    inspect::require_write(path_);
    if (command.base_revision != revision_) throw std::logic_error("The command uses an old revision.");
    if (preview_) throw std::logic_error("Accept or cancel the preview first.");
    check_source();
    const auto& current = *history_[cursor_].design;
    const auto pcb = read_kicad_pcb(current.board, UnknownBoardToken::Preserve);
    // Replace only the value atom. A property can contain unknown fields and comments.
    auto edits = command.edits;
    for (const auto& property : pcb.properties) {
        const auto count = edits.upsert_properties.size();
        std::string value;
        std::erase_if(edits.upsert_properties, [&](const KiCadBoardProperty& edit) {
            if (edit.key != property.key) return false;
            value = edit.value;
            return true;
        });
        if (count == edits.upsert_properties.size()) continue;
        const auto& atom = pcb.root.items[property.top_level_index].items[2];
        auto raw = current.board.substr(property.byte_start, property.byte_end - property.byte_start);
        raw.replace(atom.byte_start - property.byte_start, atom.byte_end - atom.byte_start, quote_kicad_string(value));
        edits.replace_top_level_raw.emplace_back(property.top_level_index, std::move(raw));
    }
    preview_ = make_design({pcb.write_with_edits(edits),
                            command.project ? command.project : current.project,
                            command.rules ? command.rules : current.rules, {}, current.root_sheet, current.sheets});
}

void GuiDocument::apply_placement(const KiCadPcb& pcb, std::uint64_t base_revision, GuiBuild build) {
    inspect::require_write(path_);
    if (revision_ != base_revision || history_.empty()) throw std::logic_error("Reopen Fast Placement for this revision.");
    if (preview_) throw std::logic_error("Accept or cancel the preview first.");
    const auto& current = *history_[cursor_].design;
    if (pcb.raw_text == current.board) return;
    apply_project({pcb.raw_text, current.project, current.rules, {}, current.root_sheet, current.sheets}, base_revision);
    build_ = std::move(build);
}

void GuiDocument::accept(std::string label) {
    inspect::require_write(path_);
    if (!preview_) throw std::logic_error("There is no preview.");
    check_source();
    commit({preview_, settings(), false}, {});
    if (!label.empty()) actions_.back().edit.label = std::move(label);
}

void GuiDocument::push(Entry entry) {
    commit(std::move(entry), {});
}

void GuiDocument::apply_repair(const LibraryRepair& repair) {
    inspect::require_write(path_);
    if (dirty() || preview_ || !repair.count()) throw std::logic_error("Save the board and preview the repair first.");
    check_source();
    auto design = make_design({repair.preview().at(repair.name_), saved_->project, saved_->rules, {}});
    commit({std::move(design), settings(), false}, std::make_shared<const LibraryRepair>(repair));
}

void GuiDocument::undo() {
    inspect::require_write(path_);
    if (!can_undo()) throw std::logic_error("There is no command to undo.");
    replay(false);
}

void GuiDocument::redo() {
    inspect::require_write(path_);
    if (!can_redo()) throw std::logic_error("There is no command to redo.");
    replay(true);
}

void GuiDocument::save() {
    inspect::require_write(path_);
    check_source();
    if (!dirty()) return;
    auto files = targets(path_, saved_.get(), *history_[cursor_].design);
    std::string binary;
    if (!saved_hr_.empty()) {
        binary = write_hr_bytes(read_kicad_pcb(history_[cursor_].design->board, UnknownBoardToken::Preserve));
        files[0].before = &saved_hr_;
        files[0].after = &binary;
    }
    publish(files, link_file_);
    saved_hr_ = std::move(binary);
    saved_ = history_[cursor_].design;
}

void GuiDocument::save_as(const fs::path& board) {
    inspect::require_write(path_);
    inspect::require_write(board);
    check_source();
    auto path = board_path(board);
    if (!history_[cursor_].design->sheets.empty())
        throw std::logic_error("Save the shared project in its original folder.");
    auto files = targets(path, nullptr, *history_[cursor_].design);
    std::string binary;
    if (path.extension() == ".hr") {
        binary = write_hr_bytes(read_kicad_pcb(history_[cursor_].design->board, UnknownBoardToken::Preserve));
        files[0].after = &binary;
    }
    // A format change with the same stem retains the existing project and rules.
    if (path.parent_path() == path_.parent_path() && path.stem() == path_.stem()) {
        const auto current = targets(path_, saved_.get(), *history_[cursor_].design);
        files[1].before = current[1].before;
        files[2].before = current[2].before;
    }
    publish(files, link_file_);
    saved_hr_ = std::move(binary);
    path_ = std::move(path);
    saved_ = history_[cursor_].design;
    cancel();
    ++revision_;
}

namespace {
std::string probe_id(std::string id) {
    for (char& c : id)
        if (c >= 'A' && c <= 'F') c = static_cast<char>(c - 'A' + 'a');
    return id;
}

std::string field(const KiCadSExpr& node, std::string_view name) {
    const auto* child = node.find(name);
    return child && child->size() > 1 ? child->atom_at(1) : "";
}
}  // namespace

void GuiCrossProbe::open(const fs::path& schematic, const GuiDocument* active) {
    GuiCrossProbe next;
    KiCadSExpr netlist;
    const auto board = fs::path(schematic).replace_extension(".kicad_pcb");
    if (active || fs::exists(board)) {
        GuiDocument doc;
        if (!active) doc.open(board);
        next.pcb_.load(active ? active->snapshot() : doc.snapshot(), true);
        const auto bytes = read_file(fs::path(schematic).replace_extension(".net"));
        netlist = bytes ? parse_kicad_sexpr(*bytes) : KiCadSExpr{};
        if (bytes && (netlist.head() != "export" || !netlist.find("components") || !netlist.find("nets")))
            throw std::invalid_argument("Use a KiCad S-expression netlist.");
    }
    // Retain the sheet cameras when the user reloads the same file.
    clear();
    viewer_.open(schematic);
    next.viewer_ = std::move(viewer_);
    next.index(netlist);
    *this = std::move(next);
}

void GuiCrossProbe::open(const schematic::Viewer& viewer, const GuiDocument& board) {
    GuiCrossProbe next;
    next.viewer_ = viewer;
    next.pcb_.load(board.snapshot(), true);
    // An unsaved schematic has no reliable companion netlist.
    next.index({});
    *this = std::move(next);
}

void GuiCrossProbe::index(const KiCadSExpr& netlist) {
    // A PCB path starts below the root UUID. A netlist component can list several unit UUIDs.
    using Key = std::pair<std::string, std::string>;
    std::map<Key, const KiCadSExpr*> units;
    std::map<Key, std::vector<std::string>> names;
    if (const auto* components = netlist.find("components")) {
        for (const auto* comp : components->find_all("comp")) {
            const auto* sheet = comp->find("sheetpath");
            const auto* ids = comp->find("tstamps");
            if (!sheet || !ids) continue;
            const auto prefix = probe_id(field(*sheet, "tstamps"));
            if (prefix.empty() || prefix.back() != '/') continue;
            for (std::size_t i = 1; i < ids->size(); ++i) {
                const Key key{prefix + probe_id(ids->atom_at(i)), field(*comp, "ref")};
                auto [it, unique] = units.emplace(key, ids);
                if (!unique) it->second = nullptr;
            }
        }
        for (const auto* net : netlist.find("nets")->find_all("net"))
            for (const auto* node : net->find_all("node"))
                names[{field(*node, "ref"), field(*node, "pin")}].push_back(field(*net, "name"));
    }
    std::map<Key, std::vector<Pin>> symbols;
    const auto& sheets = viewer_.sheets();
    for (std::size_t i = 0; i < sheets.size(); ++i) {
        const auto prefix = sheets[i].path.substr(sheets.front().path.size()) + "/";
        for (std::size_t j = 0; j < sheets[i].pins.size(); ++j) {
            const auto& pin = sheets[i].pins[j];
            if (pin.unit > 0 && !pin.symbol_id.empty() && !pin.number.empty() && !pin.reference.empty())
                symbols[{prefix + probe_id(pin.symbol_id), pin.reference}].emplace_back(i, j);
        }
    }
    std::map<Pin, std::vector<Contact>> candidates;
    const auto& parts = pcb_.board().footprints;
    const auto identity = [&](const KiCadFootprint& fp) {
        const auto& node = pcb_.board().root.items.at(fp.top_level_index);
        return Key{probe_id(field(node, "path")), fp.reference};
    };
    std::map<Key, std::size_t> counts;
    for (const auto& fp : parts) ++counts[identity(fp)];
    for (std::size_t i = 0; i < parts.size(); ++i) {
        const auto& fp = parts[i];
        const auto key = identity(fp);
        const auto& path = key.first;
        std::vector<std::string> paths{path};
        bool duplicate = counts.at(key) != 1;
        if (netlist.is_list) {
            if (!units.contains(key)) continue;
            const auto* ids = units.at(key);
            duplicate |= !ids;
            if (ids) {
                const auto prefix = path.substr(0, path.rfind('/') + 1);
                paths.clear();
                for (std::size_t j = 1; j < ids->size(); ++j)
                    paths.push_back(prefix + probe_id(ids->atom_at(j)));
            }
        }
        std::map<std::string, std::vector<Pin>> numbers;
        for (const auto& id : paths)
            for (auto pin : symbols[{id, fp.reference}])
                numbers[sheets[pin.first].pins[pin.second].number].push_back(pin);
        for (std::size_t j = 0; j < fp.pads.size(); ++j) {
            const auto& pad = fp.pads[j];
            const auto& pins = numbers[pad.pad_number];
            if (pins.empty()) continue;
            const auto& expected = names[{fp.reference, pad.pad_number}];
            if (netlist.is_list && expected.empty()) continue;
            if (duplicate || pins.size() != 1 || (netlist.is_list &&
                (expected.size() != 1 || expected.front() != pad.net_name))) {
                for (auto pin : pins) pins_[pin] = {};
                pads_[{i, j}] = std::nullopt;
                continue;
            }
            auto pin = pins.front();
            candidates[pin].push_back({pin, {i, j}, pad.net_name});
        }
    }
    for (const auto& [pin, group] : candidates) {
        const auto& first = group.front();
        // Several physical pads are valid only on one footprint and one net.
        if (pins_.contains(pin) || std::any_of(group.begin(), group.end(), [&](const Contact& c) {
                return c.pad.first != first.pad.first || c.net != first.net;
            })) {
            pins_[pin] = {};
            for (const auto& c : group) pads_[c.pad] = std::nullopt;
            continue;
        }
        pins_[pin] = group;
        for (const auto& c : group) {
            pads_[c.pad] = c;
            if (!c.net.empty()) nets_[c.net].push_back(c);
        }
    }
}

std::size_t GuiCrossProbe::sheet() {
    return static_cast<std::size_t>(&viewer_.current() - viewer_.sheets().data());
}

void GuiCrossProbe::layer(std::size_t index, bool show) {
    pcb_.show(index, show);
    if (show) pcb_.activate(index);
}

void GuiCrossProbe::clear() {
    if (prior_) {
        for (std::size_t i = 0; i < prior_->visible.size(); ++i)
            if (pcb_.visible(i) != prior_->visible[i]) pcb_.show(i, prior_->visible[i]);
        pcb_.activate(prior_->active);
        for (std::size_t i = 0; i < prior_->cameras.size(); ++i) {
            viewer_.visit(i);
            viewer_.current().camera = prior_->cameras[i];
        }
        viewer_.visit(prior_->sheet);
        prior_.reset();
    }
    focus_.reset();
    colors_.clear();
    status_ = Status::Clear;
}

void GuiCrossProbe::fail(Status status) {
    clear();
    status_ = status;
}

void GuiCrossProbe::select(const Contact& c, bool add, bool part) {
    if (!prior_) {
        prior_ = View{sheet(), pcb_.active(), {}, {}};
        for (std::size_t i = 0; i < pcb_.layers().size(); ++i) prior_->visible.push_back(pcb_.visible(i));
        for (const auto& s : viewer_.sheets()) prior_->cameras.push_back(s.camera);
    }
    for (std::size_t i = 0; i < pcb_.layers().size(); ++i)
        if (!pcb_.visible(i)) pcb_.show(i, true);
    if (!add || part) colors_.clear();
    if (!part && !c.net.empty()) {
        // Use a fixed order. Keep white for parts and black for objects without a selection.
        colors_.try_emplace(c.net, 0);
        constexpr Color palette[] = {0x00d9ff, 0xffb532, 0xe67bff, 0x6aff79, 0xff6682, 0x928aff};
        std::size_t i = 0;
        Color extra = 0;
        for (auto& entry : colors_) {
            if (i < std::size(palette)) entry.second = palette[i++];
            else {
                do {
                    extra = (extra + 0x9e3779) & 0xffffff;
                } while (extra == part_color || std::find(std::begin(palette), std::end(palette), extra)
                                                 != std::end(palette));
                entry.second = extra;
            }
        }
    }
    status_ = Status::Selected;
    part_ = part;
    focus_ = c;
    viewer_.visit(c.pin.first);
    auto& s = viewer_.current();
    if (s.camera.scale) s.camera.center = s.pins[c.pin.second].contact;
}

void GuiCrossProbe::from_pin(Pin pin, bool add, bool part) {
    const auto it = pins_.find(pin);
    if (it == pins_.end()) return fail(Status::Absent);
    if (it->second.empty()) return fail(Status::Ambiguous);
    select(it->second.front(), add, part);
}

std::string_view GuiCrossProbe::net(const GuiPcbObject& obj) const {
    const auto& b = pcb_.board();
    switch (obj.kind) {
    case GuiPcbKind::Segment: return b.segments.at(obj.index).net_name;
    case GuiPcbKind::Arc: return b.arcs.at(obj.index).net_name;
    case GuiPcbKind::Via: return b.vias.at(obj.index).net_name;
    case GuiPcbKind::Zone: return b.zones.at(obj.index).net_name;
    case GuiPcbKind::Pad: return b.footprints.at(obj.index).pads.at(obj.pad).net_name;
    default: return {};
    }
}

void GuiCrossProbe::from_board(const GuiPcbObject& obj, bool add) {
    const bool part = obj.kind == GuiPcbKind::Part;
    if (part || obj.kind == GuiPcbKind::Pad) {
        const auto it = pads_.lower_bound({obj.index, part ? 0 : obj.pad});
        if (it == pads_.end() || it->first.first != obj.index || (!part && it->first.second != obj.pad))
            return fail(Status::Absent);
        if (!it->second) return fail(Status::Ambiguous);
        select(*it->second, add, part);
    } else {
        const auto it = nets_.find(net(obj));
        if (it == nets_.end()) return fail(Status::Absent);
        select(it->second.front(), add, false);
    }
}

void GuiCrossProbe::step(std::string_view name) {
    if (!focus_) return;
    if (!name.empty() && name != focus_->net) {
        if (colors_.contains(name)) select(nets_.find(name)->second.front(), true, false);
        return;
    }
    const auto& c = *focus_;
    const auto& group = c.net.empty() || part_ ? pins_.at(c.pin) : nets_.at(c.net);
    auto it = std::find_if(group.begin(), group.end(), [&](const Contact& other) { return other.pad == c.pad; });
    if (++it == group.end()) it = group.begin();
    select(*it, true, part_);
}

GuiCrossProbe::Color GuiCrossProbe::highlight(Pin pin) const {
    const auto it = pins_.find(pin);
    if (!focus_ || it == pins_.end() || it->second.empty()) return 0;
    const auto& c = it->second.front();
    if (part_) return c.pad.first == focus_->pad.first ? part_color : 0;
    if (c.net.empty()) return pin == focus_->pin ? part_color : 0;
    const auto color = colors_.find(c.net);
    return color == colors_.end() ? 0 : color->second;
}

GuiCrossProbe::Color GuiCrossProbe::highlight(const GuiPcbObject& obj) const {
    if (!focus_) return 0;
    if (obj.kind == GuiPcbKind::Part) return obj.index == focus_->pad.first ? part_color : 0;
    if (part_) return obj.kind == GuiPcbKind::Pad && obj.index == focus_->pad.first ? part_color : 0;
    if (obj.kind == GuiPcbKind::Pad && net(obj).empty()) {
        const auto it = pads_.find({obj.index, obj.pad});
        return it != pads_.end() && it->second && it->second->pin == focus_->pin ? part_color : 0;
    }
    const auto color = colors_.find(net(obj));
    return color == colors_.end() ? 0 : color->second;
}

void GuiCrossProbe::pick_sheet(schematic::Point cursor, double tolerance, bool add) {
    const auto hits = viewer_.current().hits(cursor, tolerance);
    if (hits.empty()) return clear();
    if (hits.size() != 1) return fail(Status::Ambiguous);
    from_pin({sheet(), hits.front()}, add);
}

void GuiCrossProbe::pick_board(Vec2 pixel, bool add) {
    const auto& camera = pcb_.camera();
    if (!camera.contains(pixel)) return;
    const auto world = camera.world(pixel);
    const GuiPcbObject* hit = nullptr;
    bool conflict = false;
    double best = 3;
    int priority = -1;
    for (auto id : pcb_.draw_order()) {
        const auto& obj = pcb_.object(id);
        if (obj.kind == GuiPcbKind::Edge) continue;
        const int rank = obj.kind == GuiPcbKind::Zone ? 0 : obj.kind == GuiPcbKind::Part ? 1 :
                         obj.kind == GuiPcbKind::Pad ? 3 : 2;
        const auto distance = dist_point_shape(world, obj.shape) * camera.scale;
        if (distance > 3 || (rank == 0 && distance > 0)) continue;
        // A zone cannot hide a track. A nearby pad cannot hide a direct hit on a track.
        if (rank == 0 && priority > 0) continue;
        if (rank > 0 && priority == 0) best = 3;
        if (distance > best || (distance == best && rank < priority)) continue;
        if (rank == priority && distance == best) {
            if (rank == 1 || rank == 3)
                conflict |= hit->index != obj.index || hit->pad != obj.pad;
            else conflict |= net(*hit) != net(obj);
        } else conflict = false;
        hit = &obj;
        priority = rank;
        best = distance;
    }
    if (conflict) return fail(Status::Ambiguous);
    if (!hit) return clear();
    from_board(*hit, add);
}

}  // namespace kr
