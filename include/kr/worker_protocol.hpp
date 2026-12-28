// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#pragma once

#include "kr/job_spec.hpp"

#include <chrono>
#include <stop_token>

namespace kr::worker {

#ifdef _WIN32
using Pipe = void*;
#else
using Pipe = int;
#endif
using Clock = std::chrono::steady_clock;
using Id = std::int64_t;
inline constexpr std::size_t max_frame_bytes = 1U << 20;

// A clean EOF between frames or a stop request returns nullopt. Truncation,
// invalid frames and I/O errors throw. Each endpoint has a single reader.
std::optional<std::string> read_frame(Pipe pipe, std::stop_token stop = {},
                                      Clock::time_point deadline = Clock::time_point::max());
void write_frame(Pipe pipe, std::string_view bytes);

enum class Kind { Hello, Ready, Ping, RunJob, Shutdown, Progress, Heartbeat, Result, Cancel };

struct Message {
    Kind kind;
    Id id = 0;
    Id sequence = 0;
    JobRequest job;
    JobResult result;

    explicit Message(Kind type, Id number = 0, Id seq = 0) : kind(type), id(number), sequence(seq) {}
};

std::string encode(const Message& message);
Message decode(std::string_view bytes);

// Entry points shared with the CLI. Only the worker process runs the server.
int serve(const std::vector<std::string>& args, std::ostream& out, std::ostream& err);
int execute(const JobRequest& job, std::ostream& out, std::ostream& err, JobResult& result);

}  // namespace kr::worker
