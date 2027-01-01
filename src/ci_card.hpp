// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2027 Lee Farrand
#pragma once

#include <filesystem>
#include <iosfwd>
#include <string>
#include <vector>

namespace kr::card {

struct Options {
    std::string base, head, repo, out;
};

int run(const Options& options, std::ostream& out);

// Use the native plan process controls for both local tools.
std::string invoke(const std::filesystem::path& scratch, std::vector<std::filesystem::path> args);

}  // namespace kr::card
