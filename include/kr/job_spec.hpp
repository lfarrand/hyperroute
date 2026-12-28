// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#pragma once

#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <map>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

#include "kr/cli.hpp"

namespace kr {

inline constexpr std::size_t kMaxJobBytes = 1024 * 1024;

struct JobRequest {
    int v = 1;
    std::optional<std::string> request_id;
    std::optional<std::string> document_id;
    std::optional<std::int64_t> revision;
    std::vector<std::string> args;  // UTF-8, without the executable
    std::optional<std::string> working_dir;
    std::optional<std::string> result_path;
    bool operator==(const JobRequest&) const = default;
};

enum class JobStatus { Ok, Partial, DrcFailed, UsageError, Error, Cancelled };

struct JobResult {
    int v = 1;
    std::optional<std::string> request_id;
    std::optional<std::int64_t> revision;
    int exit_code = kExitOk;
    JobStatus status = JobStatus::Ok;
    double elapsed_ms = 0;
    std::optional<std::string> summary;
    std::optional<std::string> error;
    std::map<std::string, std::string> artifacts;
    bool operator==(const JobResult&) const = default;
};

// Invalid wire data or model fields throw std::invalid_argument.
// File errors throw std::runtime_error. Reads stop at the payload limit.
JobStatus job_status(int exit_code);
std::string serialize_job_request(const JobRequest& request);
std::string serialize_job_result(const JobResult& result);
JobRequest parse_job_request(std::string_view bytes);
JobResult parse_job_result(std::string_view bytes);
std::string read_job_file(const std::filesystem::path& path);

}  // namespace kr
