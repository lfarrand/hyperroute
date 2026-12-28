// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#include "kr/gui_document.hpp"

#include "file_set.hpp"
#include "kr/board_input.hpp"

#include <algorithm>
#include <array>
#include <cerrno>
#include <fstream>
#include <iostream>
#include <stdexcept>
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

fs::path board_path(const fs::path& path) {
    if (path.extension() != ".kicad_pcb") throw std::invalid_argument("Select a .kicad_pcb file.");
    return fs::absolute(path);
}

std::optional<std::string> read_file(const fs::path& path) {
    const auto status = fs::symlink_status(path);
    if (!fs::exists(status)) return std::nullopt;
    if (!fs::is_regular_file(status)) throw std::runtime_error("Expected a regular file at " + path.string());
    std::ifstream in(path, std::ios::binary);
    std::string bytes(fs::file_size(path), '\0');
    if (!in.read(bytes.data(), static_cast<std::streamsize>(bytes.size())) ||
        in.peek() != std::char_traits<char>::eof() || in.bad()) {
        throw std::runtime_error("Cannot read " + path.string());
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
            throw std::runtime_error("The file changed outside the document or already exists. " + path.string());
        }
    }

    bool changed() const {
        return before && after ? *before != *after : before != after;
    }
};

std::array<Target, 3> targets(const fs::path& board, const GuiDesign* before, const GuiDesign& after) {
    const auto file = [](const std::optional<std::string>& value) { return value ? &*value : nullptr; };
    return {{
        {board, before ? &before->board : nullptr, &after.board, {}, {}},
        {fs::path(board).replace_extension(".kicad_pro"), before ? file(before->project) : nullptr,
         file(after.project), {}, {}},
        {fs::path(board).replace_extension(".kicad_dru"), before ? file(before->rules) : nullptr,
         file(after.rules), {}, {}},
    }};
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
                if (!fs::create_directory(path)) throw std::runtime_error("Check the save directory " + path.string());
                scratch = std::move(path);
#ifndef _WIN32
                fs::permissions(scratch, fs::perms::owner_all);
#endif
            }
            if (!file.changed()) continue;
            file.replacement = scratch / file.path.filename();
            file.backup = file.replacement;
            file.backup += ".old";
            if (file.after) {
                std::ofstream out(file.replacement, std::ios::binary);
                out.write(file.after->data(), static_cast<std::streamsize>(file.after->size()));
                out.close();
                if (!out) throw std::runtime_error("Cannot write " + file.replacement.string());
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
                    throw std::runtime_error("The file is read-only. " + file.path.string());
                }
                if (!try_link(link_file, file.path, file.backup)) {
                    fs::copy_file(file.path, file.backup, fs::copy_options::overwrite_existing);
                }
                if (file.after) {
                    fs::permissions(file.replacement, perms);
                    fs::rename(file.replacement, file.path);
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
            if (it->before) fs::rename(it->backup, it->path, ec);
            else fs::remove(it->path, ec);
            if (ec) failures += " " + it->path.string() + " " + ec.message();
        }
        if (!failures.empty()) {
            for (const auto& [parent, scratch] : directories) failures += " Check " + scratch.string();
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
    std::vector<Target> updates;
    for (const auto& file : files) {
        if (!file.candidate) throw std::logic_error("The output has no candidate.");
        updates.push_back({file.path, file.original ? &*file.original : nullptr, file.candidate, {}, {}});
    }
    publish(updates, fs::create_hard_link, cancel);
}

void GuiDocument::open(const fs::path& board) {
    auto path = board_path(board);
    auto bytes = read_file(path);
    if (!bytes) throw std::runtime_error("Cannot find " + path.string());
    auto design = make_design({std::move(*bytes), read_file(fs::path(path).replace_extension(".kicad_pro")),
                               read_file(fs::path(path).replace_extension(".kicad_dru")), {}});
    for (const auto& file : targets(path, design.get(), *design)) file.check();
    history_ = {design};
    saved_ = std::move(design);
    path_ = std::move(path);
    cursor_ = 0;
    cancel();
    ++revision_;
}

GuiSnapshot GuiDocument::snapshot() const {
    return {revision_, std::make_shared<const GuiDesign>(*history_.at(cursor_))};
}

void GuiDocument::check_source() const {
    if (!saved_) throw std::logic_error("Open a board first.");
    for (const auto& file : targets(path_, saved_.get(), *saved_)) file.check();
}

void GuiDocument::stage(const GuiCommand& command) {
    if (command.base_revision != revision_) throw std::logic_error("The command uses an old revision.");
    if (preview_) throw std::logic_error("Accept or cancel the preview first.");
    check_source();
    const auto& current = *history_[cursor_];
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
                            command.rules ? command.rules : current.rules, {}});
}

void GuiDocument::accept() {
    if (!preview_) throw std::logic_error("There is no preview.");
    check_source();
    history_.resize(cursor_ + 1);
    history_.push_back(std::move(preview_));
    ++cursor_;
    ++revision_;
}

void GuiDocument::undo() {
    if (!can_undo()) throw std::logic_error("There is no command to undo.");
    cancel();
    --cursor_;
    ++revision_;
}

void GuiDocument::redo() {
    if (!can_redo()) throw std::logic_error("There is no command to redo.");
    cancel();
    ++cursor_;
    ++revision_;
}

void GuiDocument::save() {
    check_source();
    if (!dirty()) return;
    auto files = targets(path_, saved_.get(), *history_[cursor_]);
    publish(files, link_file_);
    saved_ = history_[cursor_];
}

void GuiDocument::save_as(const fs::path& board) {
    check_source();
    auto path = board_path(board);
    auto files = targets(path, nullptr, *history_[cursor_]);
    publish(files, link_file_);
    path_ = std::move(path);
    saved_ = history_[cursor_];
    cancel();
    ++revision_;
}

}  // namespace kr
