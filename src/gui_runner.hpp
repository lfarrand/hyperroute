// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#pragma once

#include "kr/job_spec.hpp"

#include <atomic>
#include <chrono>
#include <deque>
#include <filesystem>
#include <functional>
#include <mutex>
#include <string>
#include <system_error>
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
    std::optional<JobResult> job_result;
    std::string binary, route_input, published_output;
    std::vector<std::string> executed_args, launch_args;
};

// Locate the hyperroute CLI binary next to the GUI executable or on PATH.
std::filesystem::path gui_application_dir();
std::filesystem::path gui_resolve_command(const std::filesystem::path& command);
std::string gui_find_hyperroute_binary(const std::string& preferred_path = {});
std::filesystem::path gui_sibling_binary(const std::filesystem::path& executable);

#ifndef _WIN32
namespace detail {
using LinkBoard = void(const std::filesystem::path&, const std::filesystem::path&, std::error_code&);
void publish_routed_board(const std::filesystem::path& staged, const std::filesystem::path& destination,
                          LinkBoard& link = std::filesystem::create_hard_link);
}  // namespace detail
#endif

// GUI text and command arguments use UTF-8, including on Windows.
inline std::filesystem::path gui_path(const std::string& text) {
    return std::u8string(text.begin(), text.end());
}

inline std::string gui_path_text(const std::filesystem::path& path) {
    const auto bytes = path.u8string();
    return {bytes.begin(), bytes.end()};
}

inline std::string gui_generic_path(const std::filesystem::path& path) {
    const auto bytes = path.generic_u8string();
    return {bytes.begin(), bytes.end()};
}

class GuiProcessRunner {
public:
    // Keep the returned function alive through child exit. Run it off the UI
    // thread before spawn to wait for the previous device owner.
    using Gate = std::function<void()>;
    std::function<Gate(const std::vector<std::string>&)> reserve;
    GuiProcessRunner() = default;
    ~GuiProcessRunner();

    GuiProcessRunner(const GuiProcessRunner&) = delete;
    GuiProcessRunner& operator=(const GuiProcessRunner&) = delete;

    bool start(const std::string& binary,
               const std::vector<std::string>& args,
               const std::string& working_dir = {});
    bool start_job(const std::string& binary, const JobRequest& request, bool quick_route = false);
    void stop();
    void clear_log();

    bool is_running() const;
    GuiRunSnapshot snapshot() const;

private:
    bool launch(const std::string& binary, const std::vector<std::string>& args,
                const std::string& working_dir, const JobRequest* request, bool quick_route = false);
    void append_text(const char* data, std::size_t len);
    void finish_line();
    void reset_log();
    void join_worker();

    mutable std::mutex mu_;
    GuiRunStatus status_ = GuiRunStatus::Idle;
    int exit_code_ = 0;
    std::chrono::steady_clock::time_point started_at_{};
    double final_elapsed_s_ = 0.0;
    std::string live_viewer_url_;
    std::string status_detail_;
    std::optional<JobResult> job_result_;
    std::string binary_, route_input_, published_output_;
    std::vector<std::string> executed_args_, launch_args_;
    std::deque<std::string> lines_;
    std::size_t log_bytes_ = 0;
    bool line_open_ = false;
    bool truncated_ = false;

    std::atomic<bool> running_{false};
    std::atomic<bool> cancel_requested_{false};
    std::thread worker_;
};

}  // namespace kr
