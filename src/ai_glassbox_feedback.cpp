// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#include "kr/ai_glassbox_feedback.hpp"
#include "kr/input_sha256.hpp"

#include <sqlite3.h>

#include <algorithm>
#include <fstream>
#include <stdexcept>
#include <utility>

namespace kr::ai_glassbox {
namespace {
using View = std::string_view;
constexpr View hex = "0123456789abcdef";
constexpr View letters = "abcdefghijklmnopqrstuvwxyzABCDEFGHIJKLMNOPQRSTUVWXYZ0123456789";

bool hash(View s) { return s.size() == 64 && s.find_first_not_of(hex) == View::npos; }
bool local(View key) {
    if (key.empty() || key.front() == '/' || key.back() == '/' || key.find("..") != View::npos ||
        key.find("//") != View::npos)
        return false;
    return std::all_of(key.begin(), key.end(), [](char c) {
        return letters.find(c) != View::npos || View("-_./").find(c) != View::npos;
    });
}
bool valid(Check type, const Jump& j) {
    if (!local(j.artifact)) return false;
    if (auto crop = std::get_if<Crop>(&j.target))
        return type == Check::DatasheetPage && crop->page > 0 && crop->left >= 0 && crop->top >= 0 &&
               crop->right > crop->left && crop->bottom > crop->top;
    if (auto wave = std::get_if<Waveform>(&j.target))
        return type == Check::Ngspice && !wave->node.empty() && wave->node.find("..") == std::string::npos &&
               std::all_of(wave->node.begin(), wave->node.end(), [](char c) {
                   return letters.find(c) != View::npos || View("_-.()[]+").find(c) != View::npos;
               });
    if (auto loc = std::get_if<Location>(&j.target)) {
        if (type != Check::KiCadDrc || loc->uuid.size() != 36) return false;
        for (unsigned i = 0; i < 36; ++i) {
            bool dash = i == 8 || i == 13 || i == 18 || i == 23;
            if (dash ? loc->uuid[i] != '-' : hex.find(loc->uuid[i]) == View::npos) return false;
        }
        return true;
    }
    if (type == Check::DatasheetPage || type == Check::Ngspice) return false;
    const auto& ptr = std::get<Json>(j.target).pointer;
    if (ptr.size() < 2 || ptr.front() != '/' || ptr.find("..") != View::npos ||
        ptr.find_first_of(":\\") != View::npos)
        return false;
    for (std::size_t i = 0; i < ptr.size(); ++i) {
        if (static_cast<unsigned char>(ptr[i]) < 32) return false;
        if (ptr[i] == '~' && (++i == ptr.size() || (ptr[i] != '0' && ptr[i] != '1'))) return false;
    }
    return true;
}

void require(bool ok) {
    if (!ok) throw std::invalid_argument("Invalid vault field");
}
bool present(View value) {
    return value.find_first_not_of(" \r\n\t") != View::npos && value.find('\0') == View::npos;
}
void validate(const Scope& s) { require(present(s.project) && hash(s.board_sha256) && s.revision >= 0); }
std::string integrity(const Correction& c) {
    validate(c.scope);
    require(present(c.subject) && present(c.payload) && present(c.rationale) && c.timestamp >= 0);
    std::string bytes = "hr-pin-v1";
    auto append = [&](View v) {
        bytes += std::to_string(v.size()) + ":";
        bytes.append(v);
    };
    append(c.scope.project);
    append(c.scope.board_sha256);
    append(std::to_string(c.scope.revision));
    append(c.subject);
    append(c.payload);
    append(c.rationale);
    append(std::to_string(c.timestamp));
    return input_sha256(bytes);
}
void check(bool ok) {
    if (!ok) throw std::runtime_error("Local correction vault operation failed");
}
constexpr std::array suffixes{"-wal", "-shm", "-journal"};
bool clean(const std::filesystem::path& path) {
    for (auto suffix : suffixes) {
        auto file = path;
        file += suffix;
        std::error_code ec;
        auto status = std::filesystem::symlink_status(file, ec);
        if (status.type() != std::filesystem::file_type::not_found) return false;
    }
    return true;
}

struct Statement {
    std::unique_ptr<sqlite3_stmt, decltype(&sqlite3_finalize)> stmt{nullptr, sqlite3_finalize};
    Statement(sqlite3* db, const char* sql) {
        sqlite3_stmt* raw = nullptr;
        int result = sqlite3_prepare_v2(db, sql, -1, &raw, nullptr);
        stmt.reset(raw);
        check(result == SQLITE_OK);
    }
    void bind(int i, View v) {
        check(sqlite3_bind_text64(stmt.get(), i, v.data(), v.size(), SQLITE_TRANSIENT, SQLITE_UTF8) ==
              SQLITE_OK);
    }
    void bind(int i, std::int64_t n) { check(sqlite3_bind_int64(stmt.get(), i, n) == SQLITE_OK); }
    bool row() {
        int rc = sqlite3_step(stmt.get());
        check(rc == SQLITE_ROW || rc == SQLITE_DONE);
        return rc == SQLITE_ROW;
    }
    std::string text(int i) const {
        const auto* bytes = sqlite3_column_text(stmt.get(), i);
        check(bytes != nullptr);
        return {reinterpret_cast<const char*>(bytes),
                static_cast<std::size_t>(sqlite3_column_bytes(stmt.get(), i))};
    }
};
} // namespace

Pill ProofStrip::resolve(Check type, View board, const Inventory& inventory) const {
    Pill p{type};
    auto it = evidence.find(type);
    if (it == evidence.end()) return p;
    const auto& e = it->second;
    p.stale = e.board_sha256 != board;
    if (p.stale || !hash(board) || !present(e.tool) || !hash(e.output_sha256) || e.status == Status::Unrun ||
        !valid(type, e.jump))
        return p;
    auto found = inventory.find(e.jump.artifact);
    if (found == inventory.end()) return p;
    const auto& w = found->second;
    p.stale = w.board_sha256 != board;
    if (p.stale || w.check != type || w.target != e.jump.target || w.tool != e.tool || w.bytes.empty() ||
        w.status == Status::Unrun || input_sha256(w.bytes) != e.output_sha256)
        return p;
    p.jump = e.jump;
    if (w.status == Status::Failed || e.status == Status::Failed)
        p.badge = Badge::Red;
    else if (w.status == Status::Passed && e.status == Status::Passed)
        p.badge = Badge::Green;
    return p;
}

std::array<Pill, 7> ProofStrip::pills(View board, const Inventory& inventory) const {
    std::array<Pill, 7> result{};
    for (std::size_t i = 0; i < result.size(); ++i)
        result[i] = resolve(static_cast<Check>(i), board, inventory);
    return result;
}

std::string ProofStrip::one_line(View board, const Inventory& inventory) const {
    static constexpr std::array names{"Netlist",      "KiCad DRC", "Ngspice",    "Datasheet",
                                      "Zero network", "Sandbox",   "Constraints"};
    std::string line;
    for (const auto& p : pills(board, inventory)) {
        if (!line.empty()) line += " | ";
        line += names[static_cast<unsigned>(p.check)];
        line += p.stale                   ? " stale"
                : p.badge == Badge::Green ? " verified"
                : p.badge == Badge::Red   ? " failed"
                                          : " unverified";
    }
    return line;
}
std::vector<Pill> ProofStrip::details(View board, const Inventory& inventory) const {
    if (!expanded) return {};
    auto all = pills(board, inventory);
    return {all.begin(), all.end()};
}

struct Vault::Impl {
    std::filesystem::path path;
    std::unique_ptr<sqlite3, decltype(&sqlite3_close_v2)> conn{nullptr, sqlite3_close_v2};
    void exec(const char* sql) {
        check(sqlite3_exec(conn.get(), sql, nullptr, nullptr, nullptr) == SQLITE_OK);
    }
    explicit Impl(const std::filesystem::path& file) : path(file) {
        auto utf8 = file.u8string();
        std::string name(utf8.begin(), utf8.end());
        require(present(name) && name != ":memory:" && !name.starts_with("file:"));
        sqlite3* raw = nullptr;
        int rc = sqlite3_open_v2(name.c_str(), &raw, SQLITE_OPEN_READWRITE | SQLITE_OPEN_CREATE, nullptr);
        conn.reset(raw);
        check(rc == SQLITE_OK);
        path = std::filesystem::canonical(path);
        auto setting = [&](const char* sql, View expected) {
            Statement stmt(raw, sql);
            check(stmt.row() && stmt.text(0) == expected);
        };
        setting("PRAGMA journal_mode = DELETE", "delete");
        setting("PRAGMA secure_delete = ON", "1");
        exec("PRAGMA temp_store = MEMORY;"
             "CREATE TABLE IF NOT EXISTS hr_pins("
             "digest TEXT PRIMARY KEY NOT NULL, project TEXT NOT NULL, board TEXT NOT NULL,"
             "revision INTEGER NOT NULL, subject TEXT NOT NULL, payload TEXT NOT NULL,"
             "rationale TEXT NOT NULL, stamp INTEGER NOT NULL) WITHOUT ROWID");
    }
    std::size_t remove(const char* sql, std::initializer_list<View> args) {
        exec("BEGIN IMMEDIATE");
        try {
            Statement stmt(conn.get(), sql);
            int index = 0;
            for (auto arg : args)
                stmt.bind(++index, arg);
            check(!stmt.row());
            exec("COMMIT");
        } catch (...) {
            sqlite3_exec(conn.get(), "ROLLBACK", nullptr, nullptr, nullptr);
            throw;
        }
        auto count = sqlite3_changes(conn.get());
        exec("VACUUM");
        // DELETE mode normally unlinks the journal itself. Only clean up
        // orphaned regular files after SQLite has recovered, compacted and
        // locked this private database. No writes in this second transaction.
        if (!clean(path)) {
            exec("BEGIN EXCLUSIVE");
            try {
                for (auto suffix : suffixes) {
                    auto sidecar = path;
                    sidecar += suffix;
                    auto status = std::filesystem::symlink_status(sidecar);
                    if (std::filesystem::exists(status)) {
                        check(std::filesystem::is_regular_file(status));
                        check(std::filesystem::remove(sidecar));
                    }
                }
                exec("COMMIT");
            } catch (...) {
                sqlite3_exec(conn.get(), "ROLLBACK", nullptr, nullptr, nullptr);
                throw;
            }
        }
        check(clean(path));
        return static_cast<std::size_t>(count);
    }
};

Vault::Vault(const std::filesystem::path& path) : db_(std::make_unique<Impl>(path)) {}
Vault::~Vault() = default;
std::string Vault::pin_verified(const Correction& c) {
    auto id = integrity(c);
    Statement stmt(db_->conn.get(),
                   "INSERT INTO hr_pins VALUES(?,?,?,?,?,?,?,?) ON CONFLICT(digest) DO NOTHING");
    stmt.bind(1, id);
    stmt.bind(2, c.scope.project);
    stmt.bind(3, c.scope.board_sha256);
    stmt.bind(4, c.scope.revision);
    stmt.bind(5, c.subject);
    stmt.bind(6, c.payload);
    stmt.bind(7, c.rationale);
    stmt.bind(8, c.timestamp);
    check(!stmt.row());
    return id;
}
std::vector<Advice>
Vault::retrieve_pinned_for_prompt(const Scope& scope,
                                  const std::vector<std::pair<std::string, std::string>>& generic) const {
    validate(scope);
    Statement stmt(db_->conn.get(),
                   "SELECT digest,subject,payload,rationale,stamp FROM hr_pins "
                   "WHERE project=? AND board=? AND revision=? ORDER BY stamp DESC,digest ASC");
    stmt.bind(1, scope.project);
    stmt.bind(2, scope.board_sha256);
    stmt.bind(3, scope.revision);
    std::vector<Advice> out;
    while (stmt.row()) {
        Correction c{scope, stmt.text(1), stmt.text(2), stmt.text(3),
                     sqlite3_column_int64(stmt.stmt.get(), 4)};
        auto id = stmt.text(0);
        check(integrity(c) == id);
        out.push_back({c.subject, c.payload, std::move(c), std::move(id)});
    }
    for (const auto& [subject, payload] : generic)
        out.push_back({subject, payload});
    return out;
}
std::size_t Vault::erase(View id) {
    require(hash(id));
    return db_->remove("DELETE FROM hr_pins WHERE digest=?", {id});
}
std::size_t Vault::purge_excluded(View project, View pattern) {
    require(present(project) && present(pattern));
    return db_->remove("DELETE FROM hr_pins WHERE project=?1 AND "
                       "(subject GLOB ?2 OR payload GLOB ?2 OR rationale GLOB ?2)",
                       {project, pattern});
}
std::size_t Vault::wipe() { return db_->remove("DELETE FROM hr_pins", {}); }

bool verify_zero_residual_markers(const std::filesystem::path& path,
                                  const std::vector<std::string>& markers) {
    std::error_code ec;
    auto resolved = std::filesystem::canonical(path, ec);
    if (ec || !clean(path) || !clean(resolved) || !std::filesystem::is_regular_file(resolved, ec))
        return false;
    std::ifstream input(resolved, std::ios::binary);
    std::string buffer(65536, '\0');
    std::size_t overlap = 0;
    for (const auto& marker : markers) {
        if (marker.empty()) return false;
        overlap = std::max(overlap, marker.size() - 1);
    }
    std::string window;
    bool found = false;
    while (input.read(buffer.data(), buffer.size()) || input.gcount()) {
        window.append(buffer.data(), static_cast<std::size_t>(input.gcount()));
        for (const auto& marker : markers)
            if (window.find(marker) != std::string::npos) found = true;
        if (window.size() > overlap) window.erase(0, window.size() - overlap);
    }
    return !found && input.eof() && !input.bad() && clean(path) && clean(resolved);
}
} // namespace kr::ai_glassbox
