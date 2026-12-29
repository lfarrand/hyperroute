// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#pragma once

#include "kr/worker_protocol.hpp"

#include <functional>
#include <memory>
#include <stdexcept>

namespace kr {

struct WorkerError : std::runtime_error {
    using std::runtime_error::runtime_error;
};

class WorkerClient {
public:
    using ProgressCallback = std::function<void(worker::Id id, worker::Id sequence, std::string_view event)>;

    // One owner issues synchronous calls. Cancel and one display can run concurrently.
    // Transport failures throw WorkerError. A later start creates a fresh process.
    explicit WorkerClient(std::filesystem::path executable);
    ~WorkerClient();
    WorkerClient(const WorkerClient&) = delete;
    WorkerClient& operator=(const WorkerClient&) = delete;

    void start();
    bool is_alive() const;
    void ping();
    JobResult run_job(const JobRequest& request, ProgressCallback progress = {});
    using DocumentCallback = std::function<void(const worker::DocumentProgress&)>;
    worker::DocumentResult open_document(std::string path, worker::Rules rules = {});
    worker::DocumentResult close_document(worker::Document document);
    worker::DocumentResult route_document(worker::DocumentRoute route, DocumentCallback progress = {});
    // Read the latest frame for the request ID and document revision from progress.
    activity::Snapshot display_activity(activity::Job current) const;
    void cancel(worker::Id id);
    void shutdown();

    std::string stdout_tail() const;
    std::string stderr_tail() const;
    std::uint64_t process_id() const;
    // Relinquish ownership without a shutdown request. The worker cancels on EOF.
    void disconnect();

private:
    struct Impl;
    std::unique_ptr<Impl> impl_;
};

}  // namespace kr
