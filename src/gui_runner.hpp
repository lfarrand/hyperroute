// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#pragma once

#include <atomic>
#include <chrono>
#include <cstdint>
#include <mutex>
#include <string>
#include <thread>
#include <vector>

namespace kr {

enum class GuiRunStatus {
    Idle = 0,
    Running = 1,
    Finished = 2,
    Cancelled = 3,
    SpawnFailed = 4,
};

struct GuiRunSnapshot {
    GuiRunStatus status = GuiRunStatus::Idle;
    int exit_code = 0;
    double elapsed_s = 0.0;
    std::string live_viewer_url;
    std::string status_detail;
    std::vector<std::string> lines;
};

// Locate the hyperroute CLI binary next to the GUI executable or on PATH.
std::string gui_find_hyperroute_binary(const std::string& preferred_path = {});

class GuiProcessRunner {
public:
    GuiProcessRunner() = default;
    ~GuiProcessRunner();

    GuiProcessRunner(const GuiProcessRunner&) = delete;
    GuiProcessRunner& operator=(const GuiProcessRunner&) = delete;

    bool start(const std::string& binary,
               const std::vector<std::string>& args,
               const std::string& working_dir = {});
    void stop();
    void clear_log();

    bool is_running() const;
    GuiRunSnapshot snapshot() const;

private:
    void append_text(const char* data, std::size_t len);
    void finish_line_buffer();
    void join_worker();

    mutable std::mutex mu_;
    GuiRunStatus status_ = GuiRunStatus::Idle;
    int exit_code_ = 0;
    std::chrono::steady_clock::time_point started_at_{};
    double final_elapsed_s_ = 0.0;
    std::string live_viewer_url_;
    std::string status_detail_;
    std::vector<std::string> lines_;
    std::string partial_line_;

    std::atomic<bool> running_{false};
    std::atomic<bool> cancel_requested_{false};
    std::intptr_t native_proc_ = 0;
    std::thread worker_;
};

}  // namespace kr
