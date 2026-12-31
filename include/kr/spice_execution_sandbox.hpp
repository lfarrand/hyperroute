// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#pragma once

#include <chrono>
#include <cstdint>
#include <filesystem>
#include <string>
#include <string_view>
#include <vector>

namespace kr::spice_sandbox {

inline constexpr std::uint64_t model_limit = 16ULL << 20;
inline constexpr std::uint64_t input_limit = 64ULL << 20;
inline constexpr std::uint64_t memory_limit = 2ULL << 30;

struct Options {
    // Trusted absolute directories. Relative includes resolve beside their
    // including file first, then against these roots in order.
    std::vector<std::filesystem::path> roots;
    std::uint64_t memory_bytes = memory_limit;
    std::chrono::milliseconds timeout{30000};
};

struct Result {
    int exit_code;
    bool timed_out;
    bool rss_exceeded;
    bool success() const { return !timed_out && !rss_exceeded && exit_code == 0; }
};

// Input starts with a card, a '*' comment or an explicit .title. The returned
// self-contained deck has a generated title and no filesystem references.
// Policy and setup errors throw. No input is passed through a shell.
std::string sanitize(std::string_view cards, const Options& options);

// Check device cards before the adapter adds its fixed output commands.
std::string sanitize_elements(std::string_view cards, const std::vector<std::filesystem::path>& roots);
std::string read_deck(const std::filesystem::path& directory);

// The host selects a trusted absolute batch executable and a fresh directory
// under a private parent. The caller owns deck, log and raw after the run.
Result run(const std::filesystem::path& executable, const std::filesystem::path& directory,
           std::string_view cards, const Options& options);

} // namespace kr::spice_sandbox
