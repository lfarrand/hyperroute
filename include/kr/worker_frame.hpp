// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#pragma once

#include <chrono>
#include <cstdint>
#include <optional>
#include <stop_token>
#include <string>
#include <string_view>

namespace kr::worker {

#ifdef _WIN32
using Pipe = void*;
#else
using Pipe = int;
#endif
using Clock = std::chrono::steady_clock;
inline constexpr std::size_t max_frame_bytes = 1U << 20;

void check_frame_size(std::size_t size);

// A clean EOF between frames or a stop request returns nullopt. Truncation,
// invalid frames and I/O errors throw. Each endpoint has a single reader.
std::optional<std::string> read_frame(Pipe pipe, std::stop_token stop = {},
                                      Clock::time_point deadline = Clock::time_point::max());
void write_frame(Pipe pipe, std::string_view bytes);

}  // namespace kr::worker
