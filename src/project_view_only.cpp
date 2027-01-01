// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#include "kr/project_view_only.hpp"

#include <stdexcept>
#include <string_view>

namespace kr::inspect {
namespace fs = std::filesystem;
namespace {
constexpr char marker[] = ".hr-view-only";

bool marked(fs::path dir) {
    for (;;) {
        std::error_code ec;
        const auto status = fs::symlink_status(dir / marker, ec);
        if (fs::exists(status)) return true;
        if (ec && ec != std::errc::no_such_file_or_directory && ec != std::errc::not_a_directory &&
            ec != std::errc::invalid_argument && ec != std::errc::filename_too_long) return true;
        if (dir == dir.root_path()) return false;
        dir = dir.parent_path();
    }
}
}  // namespace

bool locked(const fs::path& path) {
    if (path.empty()) return false;
    std::error_code ec;
    const auto absolute = fs::absolute(path, ec).lexically_normal();
    if (ec || marked(absolute)) return true;
    const auto resolved = fs::weakly_canonical(absolute, ec);
    return !ec && resolved != absolute && marked(resolved);
}

void require_write(const fs::path& path) {
    if (locked(path)) throw std::runtime_error(refusal);
}

void set_project_lock(const fs::path& file, bool enabled) {
    if (file.empty()) throw std::logic_error("Open a project first.");
    const auto path = fs::canonical(file).parent_path() / marker;
    if (enabled) {
        if (!locked(file)) fs::create_directory(path);
    } else if (locked(file)) {
        if (!fs::is_directory(fs::symlink_status(path)))
            throw std::runtime_error("Remove View Only at the project root.");
        fs::remove(path);  // Never remove a non-empty directory or a user file.
    }
}

bool locked_arguments(const std::vector<std::string>& args) {
    if (locked(".")) return true;
    for (std::size_t i = 0; i < args.size(); ++i) {
        const auto& arg = args[i];
        if (arg == "--prompt") {
            ++i;  // The description is free text. The output and edit options take paths.
            continue;
        }
        // An inline net list can exceed the Windows path limit. Only @FILE is a path.
        if (arg == "--only-nets" || arg == "--only-parts" || arg == "--protect-nets" || arg == "--reroute-nets") {
            if (++i == args.size()) break;
            const auto& names = args[i];
            if (names.starts_with('@') && locked(fs::path(std::u8string(names.begin() + 1, names.end()))))
                return true;
            continue;
        }
        if (arg.empty() || (arg.front() == '-' && arg.find_first_of("/\\=") == std::string::npos)) continue;
        if (locked(fs::path(std::u8string(arg.begin(), arg.end())))) return true;
        const auto equal = arg.find('=');
        if (equal != std::string::npos &&
            locked(fs::path(std::u8string(arg.begin() + equal + 1, arg.end())))) return true;
    }
    return false;
}

// Admit only complete, stdout-only operations. A new output option defaults to refusal.
bool inspection_command(const std::vector<std::string>& args) {
    bool query = false;
    for (std::size_t i = 0; i < args.size(); ++i) {
        const std::string_view flag = args[i];
        if (flag == "--view-only") continue;
        if (flag == "--version" || flag == "--help" || flag == "-h" || flag == "--doctor" ||
            flag == "--doctor=json" || flag == "--preflight" || flag == "--audit-board" || flag == "--assembly-list") {
            query = true;
            continue;
        }
        if (flag == "--explain-rule") {
            for (++i; i < args.size(); ++i)
                if (args[i].starts_with('-') && args[i] != "--view-only") return false;
            return true;
        }
        if (flag == "--board-facts" || flag == "--list-diff-pairs") {
            if (i + 1 < args.size() && args[i + 1] == "--") return i + 3 == args.size();
            query = true;
        } else if (flag == "--verify-intervals" || flag == "--verify-against-input" || flag == "--check-apertures" ||
                   flag == "--inspect-hr" || flag == "--inspect-gerber" || flag == "--inspect-channel" ||
                   flag == "--inspect-diff-pair" || flag == "--check-floorplan" || flag == "--check-heights" ||
                   flag == "--check-ses-target" || flag == "--fab-price-class" ||
                   flag == "--query-point" || flag == "--query-via-sites" || flag == "--compare-schematic-netlist") {
            query = true;
        } else if (flag != "--pcb-in" && flag != "--input" && flag != "--rule-areas" && flag != "--grid-um" &&
                   flag != "--edge-clearance-um" && flag != "--min-clearance-um" && flag != "--hole-clearance-um" &&
                   flag != "--hole-to-hole-um" && flag != "--hole-to-hole-other-net-um" &&
                   flag != "--clearance-margin-um" && flag != "--class-width-um" && flag != "--class-clearance-um" &&
                   flag != "--net-width-um" && flag != "--net-clearance-um") {
            return false;
        }
        if (++i == args.size() || args[i].starts_with('-')) return false;
    }
    return query;
}
}  // namespace kr::inspect
