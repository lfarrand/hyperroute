// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#pragma once

#include <filesystem>
#include <string>
#include <string_view>

namespace kr {

struct Board;
struct RouteResult;

// Append routed copper to an unmodified direct reader input. Pass the board used
// for routing and its original binary bytes. Returns a new binary image only
// after native read-back, clearance and pad connectivity checks. Throws
// std::invalid_argument with a native.* refusal code on unsupported edits.
std::string write_native_copper(std::string_view source, const Board& board, const RouteResult& route);

// Publish a verified copy at a new path. Never overwrite any existing entry.
// Throws std::invalid_argument with native.output_exists or native.output_io
// if the filesystem cannot publish the complete image without replacement.
void write_native_copper_file(const std::filesystem::path& destination, std::string_view source,
                              const Board& board, const RouteResult& route);

}  // namespace kr
