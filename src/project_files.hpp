// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#pragma once

#include <filesystem>

namespace kr::project_files {
bool local(const std::filesystem::path& path);
bool linked(const std::filesystem::path& path);
} // namespace kr::project_files
