// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#pragma once

#include "kr/engine_activity.hpp"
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

enum class Kind { Hello, Ready, Ping, RunJob, Shutdown, Progress, Heartbeat, Result, Cancel,
                  OpenDocument, CloseDocument, RouteDocument };

inline constexpr std::size_t max_documents = 4;

struct Document {
    std::string document_id;
    Id revision = 0;
    bool operator==(const Document&) const = default;
};

// Same rule floors and units as the DSN session. A change requires a new open.
struct Rules {
    double min_clearance_um = 0, edge_clearance_um = 500, hole_clearance_um = 250, hole_to_hole_um = 250;
    bool operator==(const Rules&) const = default;
};

struct DocumentRoute {
    Document document;
    std::string session, report;
    std::vector<std::string> only_nets;
    int threads = 1;
    Id max_expansions = 0;
};

struct DocumentProgress {
    Id id, sequence, revision;
    std::string phase;
    Id pass, nets_in_conflict, routed, total, expansions;
    std::vector<activity::Region> regions{};
};

struct DocumentResult {
    Document document;
    std::string fingerprint;
    JobStatus status = JobStatus::Ok;
    int exit_code = kExitOk;
    std::string error;
    Id connections = 0, connections_routed = 0, expansions = 0;
    bool board_cache_hit = false, grid_cache_hit = false;
    std::map<std::string, std::string> artifacts;
};

std::string serialize_rules(const Rules& rules);
std::string serialize_document_result(const DocumentResult& result);

struct Message {
    Kind kind;
    Id id = 0;
    Id sequence = 0;
    JobRequest job;
    JobResult result;
    std::string path;
    Rules rules;
    DocumentRoute route;
    std::optional<DocumentProgress> progress;
    std::optional<DocumentResult> document_result;
    bool documents = true;  // Echo the original capability list for a Phase 3 owner.
    bool overlay = true;    // Phase 4 owners require the original progress fields.

    explicit Message(Kind type, Id number = 0, Id seq = 0) : kind(type), id(number), sequence(seq) {}
};

std::string encode(const Message& message);
Message decode(std::string_view bytes);

// Entry points shared with the CLI. Only the worker process runs the server.
int serve(const std::vector<std::string>& args, std::ostream& out, std::ostream& err);
int execute(const JobRequest& job, std::ostream& out, std::ostream& err, JobResult& result);

}  // namespace kr::worker
