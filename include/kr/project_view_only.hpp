// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#pragma once

#include <filesystem>
#include <string>
#include <vector>

namespace kr::inspect {
inline constexpr char refusal[] = "View Only: The project is read-only. No changes permitted.";
bool locked(const std::filesystem::path& path);
void require_write(const std::filesystem::path& path);
void set_project_lock(const std::filesystem::path& file, bool enabled);
bool locked_arguments(const std::vector<std::string>& args);
bool inspection_command(const std::vector<std::string>& args);
}  // namespace kr::inspect
