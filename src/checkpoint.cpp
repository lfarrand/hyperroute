// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
// Clean-room best-so-far checkpoint writer, signal-safe graceful stop, and progress watchdog.
// See include/kr/checkpoint.hpp.
#include "kr/checkpoint.hpp"

#include <algorithm>
#include <atomic>
#include <cerrno>
#include <cmath>
#include <csignal>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <iomanip>
#include <map>
#include <random>
#include <sstream>

#include "kr/ses_writer.hpp"

#ifdef _WIN32
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <io.h>
#include <windows.h>
#else
#include <fcntl.h>
#include <signal.h>
#include <unistd.h>
#endif

namespace kr {

namespace {

namespace fs = std::filesystem;

std::FILE* open_exclusive_file(const fs::path& p) {
#ifdef _WIN32
    std::FILE* f = nullptr;
    return _wfopen_s(&f, p.c_str(), L"wbx") == 0 ? f : nullptr;
#else
    return std::fopen(p.c_str(), "wbx");
#endif
}

bool sync_file_handle(std::FILE* f) {
    if (std::fflush(f) != 0) return false;
#ifdef _WIN32
    const int fd = _fileno(f);
    if (fd < 0) return false;
    const auto handle = reinterpret_cast<HANDLE>(_get_osfhandle(fd));
    return handle != INVALID_HANDLE_VALUE && FlushFileBuffers(handle);
#else
    const int fd = ::fileno(f);
    return fd >= 0 && ::fsync(fd) == 0;
#endif
}

bool sync_directory_impl(const fs::path& dir, std::string* error) {
    fs::path d = dir.empty() ? fs::path(".") : dir;
#ifndef _WIN32
    int fd = ::open(d.c_str(), O_RDONLY | O_DIRECTORY);
    if (fd < 0 && errno == EINVAL) fd = ::open(d.c_str(), O_RDONLY);
    if (fd < 0) {
        if (error) *error = "open directory '" + d.string() + "' failed: " + std::strerror(errno);
        return false;
    }
    const int rc = ::fsync(fd);
    const int sync_err = errno;
    ::close(fd);
    if (rc != 0) {
        if (error) *error = "fsync directory '" + d.string() + "' failed: " + std::strerror(sync_err);
        return false;
    }
    return true;
#else
    std::error_code ec;
    if (!fs::is_directory(d, ec)) {
        if (error) {
            *error = "parent directory '" + d.string() + "' is not accessible" +
                     (ec ? (": " + ec.message()) : std::string());
        }
        return false;
    }
    return true;
#endif
}

std::string random_tmp_tag() {
    static std::atomic<uint64_t> seq{0};
    std::random_device rd;
    const uint64_t s = seq.fetch_add(1, std::memory_order_relaxed);
    std::mt19937_64 gen((static_cast<uint64_t>(rd()) << 32) ^ rd() ^
                        static_cast<uint64_t>(std::chrono::steady_clock::now().time_since_epoch().count()) ^
                        (s * 0x9E3779B97F4A7C15ULL));
    std::ostringstream o;
    o << std::hex << gen();
    return o.str();
}

// Strictly async-signal-safe atomic signal counter.
std::atomic<int> g_stop_signals{0};
static_assert(std::atomic<int>::is_always_lock_free, "signal stop counter must be lock-free");

std::mutex g_signal_mu;
int g_signal_refcount = 0;

#ifdef _WIN32
using SigHandler = void (*)(int);
SigHandler g_prev_sigint = SIG_DFL;
SigHandler g_prev_sigterm = SIG_DFL;
SigHandler g_prev_sigbreak = SIG_DFL;
bool g_console_handler_installed = false;
std::atomic<HANDLE> g_shutdown_flush_event{nullptr};
std::atomic<unsigned long> g_shutdown_wait_ms{4000};

extern "C" void handle_stop_signal(int sig) {
    // Re-arm on Windows CRT where signal disposition resets to SIG_DFL on delivery.
    std::signal(sig, handle_stop_signal);
    const int count = g_stop_signals.fetch_add(1, std::memory_order_relaxed) + 1;
    if (count >= 2) {
        std::_Exit(128 + (sig > 0 && sig < 128 ? sig : 2));
    }
}

BOOL WINAPI handle_console_ctrl(DWORD ctrl_type) {
    switch (ctrl_type) {
        case CTRL_C_EVENT:
        case CTRL_BREAK_EVENT: {
            const int count = g_stop_signals.fetch_add(1, std::memory_order_relaxed) + 1;
            if (count >= 2) {
                std::_Exit(130);
            }
            return TRUE;
        }
        case CTRL_CLOSE_EVENT:
        case CTRL_SHUTDOWN_EVENT: {
            const int count = g_stop_signals.fetch_add(1, std::memory_order_relaxed) + 1;
            if (count >= 2) {
                std::_Exit(130);
            }
            // Windows terminates the process as soon as this handler returns for CLOSE/SHUTDOWN.
            // Wait briefly within the OS shutdown grace window until the routing thread signals
            // that it has finished flushing the best-so-far session.
            const HANDLE ev = g_shutdown_flush_event.load(std::memory_order_acquire);
            if (ev != nullptr) {
                const DWORD wait_ms = static_cast<DWORD>(g_shutdown_wait_ms.load(std::memory_order_relaxed));
                (void)WaitForSingleObject(ev, wait_ms);
            }
            return TRUE;
        }
        default:
            return FALSE;
    }
}
#else
struct sigaction g_prev_sigint {};
struct sigaction g_prev_sigterm {};
bool g_have_prev_sigint = false;
bool g_have_prev_sigterm = false;

extern "C" void handle_stop_signal(int sig) {
    const int count = g_stop_signals.fetch_add(1, std::memory_order_relaxed) + 1;
    if (count >= 2) {
        std::_Exit(128 + (sig > 0 && sig < 128 ? sig : 2));
    }
}
#endif

}  // namespace

bool sync_directory(const fs::path& dir, std::string* error) { return sync_directory_impl(dir, error); }

bool write_file_atomic(const fs::path& target, std::string_view content, std::string* error, bool* target_replaced,
                       bool durable_sync) {
    if (target_replaced) *target_replaced = false;
    std::error_code ec;
    fs::path tmp;
    std::FILE* f = nullptr;
    for (int attempt = 0; attempt < 16 && !f; ++attempt) {
        tmp = target;
        tmp += ".kr-tmp-" + random_tmp_tag();
        f = open_exclusive_file(tmp);
    }
    if (!f) {
        if (error) *error = "cannot create temporary file next to '" + target.string() + "'";
        return false;
    }
    bool ok = content.empty() || std::fwrite(content.data(), 1, content.size(), f) == content.size();
    if (durable_sync) ok = ok && sync_file_handle(f);
    ok = (std::fclose(f) == 0) && ok;
    if (!ok) {
        if (error) *error = "write or sync failed for '" + tmp.string() + "'";
        fs::remove(tmp, ec);
        return false;
    }
#ifdef _WIN32
    constexpr int kRenameAttempts = 10;
#else
    constexpr int kRenameAttempts = 1;
#endif
    for (int attempt = 0; attempt < kRenameAttempts; ++attempt) {
        ec.clear();
#ifdef _WIN32
        if (durable_sync) {
            if (!MoveFileExW(tmp.c_str(), target.c_str(), MOVEFILE_REPLACE_EXISTING | MOVEFILE_WRITE_THROUGH))
                ec = {static_cast<int>(GetLastError()), std::system_category()};
        } else
#endif
        {
            fs::rename(tmp, target, ec);
        }
        if (!ec) break;
        const bool transient = ec == std::errc::permission_denied
#ifdef _WIN32
            || ec.value() == ERROR_ACCESS_DENIED || ec.value() == ERROR_SHARING_VIOLATION ||
            ec.value() == ERROR_LOCK_VIOLATION
#endif
            ;
        if (attempt + 1 < kRenameAttempts && transient) {
            std::this_thread::sleep_for(std::chrono::milliseconds(10 * (attempt + 1)));
            continue;
        }
        break;
    }
    if (ec) {
        if (error) *error = "cannot move '" + tmp.string() + "' to '" + target.string() + "': " + ec.message();
        fs::remove(tmp, ec);
        return false;
    }
    if (target_replaced) *target_replaced = true;
    if (durable_sync) {
        std::string dir_err;
        if (!sync_directory_impl(target.parent_path(), &dir_err)) {
            if (error) {
                *error = "replaced '" + target.string() + "', but parent directory sync failed (" + dir_err +
                         "; durability not guaranteed)";
            }
            return false;
        }
    }
    return true;
}

bool checkpoint_better(const CheckpointScore& candidate, const CheckpointScore& best) {
    if (!candidate.valid) return false;
    if (!best.valid) return true;
    if (candidate.violations != best.violations) return candidate.violations < best.violations;
    if (candidate.routed != best.routed) return candidate.routed > best.routed;
    if (candidate.vias != best.vias) return candidate.vias < best.vias;
    auto quant_um = [](double mm) -> long long {
        if (!std::isfinite(mm)) return std::numeric_limits<long long>::max();
        return std::llround(mm * 1000.0);
    };
    return quant_um(candidate.track_mm) < quant_um(best.track_mm);
}

CheckpointScore score_route_result(const RouteResult& res, int violations, bool finalized) {
    CheckpointScore s;
    s.valid = true;
    s.finalized = finalized;
    s.violations = violations;
    s.routed = 0;
    s.vias = 0;
    double len_um = 0.0;
    for (const auto& nr : res.nets) {
        s.routed += nr.connections_routed;
        s.vias += static_cast<int>(nr.vias.size());
        for (const auto& w : nr.wires)
            for (std::size_t i = 0; i + 1 < w.pts.size(); ++i) len_um += norm(w.pts[i + 1] - w.pts[i]);
    }
    s.track_mm = len_um / 1000.0;
    return s;
}

int strip_conflicting_nets_for_checkpoint(const Board& board, RouteResult& snap, const RouterOptions& opt) {
    auto has_routed = [&](int ni) {
        if (ni < 0 || static_cast<std::size_t>(ni) >= snap.nets.size()) return false;
        const auto& nr = snap.nets[static_cast<std::size_t>(ni)];
        return !nr.wires.empty() || !nr.vias.empty();
    };

    std::vector<Violation> viols = verify_routes(board, snap, opt);
    while (!viols.empty()) {
        // Peel a deterministic vertex cover of all currently reported violations in one batch
        // before re-running verify_routes(), bounding full-board verifications to ~2-3 calls
        // even when dozens of nets conflict while still re-checking multi-net rules (e.g.
        // solder-mask aperture re-claims) on the next verification pass.
        std::vector<uint8_t> drop(snap.nets.size(), 0);
        bool any_dropped = false;
        std::vector<std::pair<int, int>> pair_edges;
        pair_edges.reserve(viols.size());
        for (const auto& x : viols) {
            const bool ra = has_routed(x.net_a);
            const bool rb = has_routed(x.net_b) && x.net_b != x.net_a;
            if (ra && !rb) {
                if (!drop[static_cast<std::size_t>(x.net_a)]) {
                    drop[static_cast<std::size_t>(x.net_a)] = 1;
                    any_dropped = true;
                }
            } else if (!ra && rb) {
                if (!drop[static_cast<std::size_t>(x.net_b)]) {
                    drop[static_cast<std::size_t>(x.net_b)] = 1;
                    any_dropped = true;
                }
            } else if (ra && rb) {
                pair_edges.emplace_back(x.net_a, x.net_b);
            }
        }
        // Greedy highest-degree cover over remaining uncovered pairwise violations (tie: lowest net index).
        while (!pair_edges.empty()) {
            std::map<int, int> deg;
            std::vector<std::pair<int, int>> active;
            active.reserve(pair_edges.size());
            for (const auto& [a, b] : pair_edges) {
                if (drop[static_cast<std::size_t>(a)] || drop[static_cast<std::size_t>(b)]) continue;
                active.emplace_back(a, b);
                deg[a]++;
                deg[b]++;
            }
            if (deg.empty()) break;
            const int worst =
                std::max_element(deg.begin(), deg.end(), [](const auto& a, const auto& b) { return a.second < b.second; })
                    ->first;
            drop[static_cast<std::size_t>(worst)] = 1;
            any_dropped = true;
            pair_edges.swap(active);
        }
        if (!any_dropped) break;
        for (std::size_t ni = 0; ni < snap.nets.size(); ++ni) {
            if (!drop[ni]) continue;
            NetRoute& nr = snap.nets[ni];
            nr.wires.clear();
            nr.vias.clear();
            nr.connections_routed = nr.connections_existing;
        }
        viols = verify_routes(board, snap, opt);
    }
    snap.connections_routed = 0;
    snap.nets_complete = 0;
    for (const auto& nr : snap.nets) {
        snap.connections_routed += nr.connections_routed;
        if (nr.connections > 0 && nr.complete()) ++snap.nets_complete;
    }
    return static_cast<int>(viols.size());
}

CheckpointWriter::CheckpointWriter(const Board& board, fs::path output_path, std::string session_name,
                                   std::string base_design, std::function<void(const std::string&)> info_log,
                                   std::function<void(const std::string&)> error_log, bool write_to_disk)
    : board_(board),
      output_path_(std::move(output_path)),
      session_name_(std::move(session_name)),
      base_design_(std::move(base_design)),
      info_log_(std::move(info_log)),
      error_log_(std::move(error_log)),
      write_to_disk_(write_to_disk) {}

bool CheckpointWriter::consider(const RouteResult& res, const CheckpointScore& score, const std::string& stage, int pass) {
    std::lock_guard<std::mutex> lk(mu_);
    const bool improves_overall = checkpoint_better(score, best_score_);
    const bool improves_finalized = score.finalized && checkpoint_better(score, best_finalized_score_);
    if (!improves_overall && !improves_finalized) return false;

    auto report_error = [&](const std::string& msg) {
        if (error_log_) error_log_(msg);
        else if (info_log_) info_log_(msg);
    };

    if (write_to_disk_ && improves_overall) {
        std::ostringstream ses;
        try {
            write_ses(ses, board_, res, session_name_, base_design_);
        } catch (const std::exception& e) {
            report_error("checkpoint: render failed at " + stage + ": " + e.what());
            return false;
        }

        std::string err;
        bool replaced = false;
        if (!write_file_atomic(output_path_, ses.str(), &err, &replaced)) {
            report_error("checkpoint: write failed at " + stage + ": " + err);
            if (!replaced) return false;
        }
        owns_output_file_ = true;
        ++writes_;
    }

    if (improves_overall) {
        best_score_ = score;
        best_stage_ = stage;
        best_result_ = res;
    }
    if (improves_finalized) {
        best_finalized_score_ = score;
        best_finalized_stage_ = stage;
        best_finalized_result_ = res;
    }

    if (write_to_disk_ && improves_overall && info_log_) {
        std::ostringstream msg;
        msg << std::fixed << std::setprecision(2) << "checkpoint #" << writes_ << " (" << stage;
        if (pass > 0) msg << " pass " << pass;
        msg << "): " << score.routed << "/" << res.connections << " routed, " << score.violations << " violations, "
            << score.vias << " vias, " << score.track_mm << " mm -> " << output_path_.string();
        info_log_(msg.str());
    }
    return true;
}

int CheckpointWriter::writes() const {
    std::lock_guard<std::mutex> lk(mu_);
    return writes_;
}

bool CheckpointWriter::has_best() const {
    std::lock_guard<std::mutex> lk(mu_);
    return best_score_.valid;
}

CheckpointScore CheckpointWriter::best_score() const {
    std::lock_guard<std::mutex> lk(mu_);
    return best_score_;
}

std::string CheckpointWriter::best_stage() const {
    std::lock_guard<std::mutex> lk(mu_);
    return best_stage_;
}

std::optional<RouteResult> CheckpointWriter::best_result() const {
    std::lock_guard<std::mutex> lk(mu_);
    return best_result_;
}

bool CheckpointWriter::has_best_finalized() const {
    std::lock_guard<std::mutex> lk(mu_);
    return best_finalized_score_.valid;
}

CheckpointScore CheckpointWriter::best_finalized_score() const {
    std::lock_guard<std::mutex> lk(mu_);
    return best_finalized_score_;
}

std::string CheckpointWriter::best_finalized_stage() const {
    std::lock_guard<std::mutex> lk(mu_);
    return best_finalized_stage_;
}

std::optional<RouteResult> CheckpointWriter::best_finalized_result() const {
    std::lock_guard<std::mutex> lk(mu_);
    return best_finalized_result_;
}

void CheckpointWriter::invalidate() {
    std::lock_guard<std::mutex> lk(mu_);
    best_score_ = {};
    best_stage_.clear();
    best_result_.reset();
    best_finalized_score_ = {};
    best_finalized_stage_.clear();
    best_finalized_result_.reset();
    if (write_to_disk_ && owns_output_file_) {
        std::error_code ec;
        const bool removed = fs::remove(output_path_, ec);
        if (ec) {
            const std::string msg =
                "checkpoint: failed to remove invalidated file '" + output_path_.string() + "': " + ec.message();
            if (error_log_) error_log_(msg);
            else if (info_log_) info_log_(msg);
        } else if (removed) {
            std::string dir_err;
            if (!sync_directory_impl(output_path_.parent_path(), &dir_err)) {
                const std::string msg = "checkpoint: parent directory sync failed after invalidating '" +
                                        output_path_.string() + "': " + dir_err;
                if (error_log_) error_log_(msg);
                else if (info_log_) info_log_(msg);
            }
        }
        owns_output_file_ = false;
    }
}

bool stop_requested() { return g_stop_signals.load(std::memory_order_relaxed) > 0; }

int stop_signal_count() { return g_stop_signals.load(std::memory_order_relaxed); }

void request_stop() { g_stop_signals.fetch_add(1, std::memory_order_relaxed); }

void reset_stop_state() { g_stop_signals.store(0, std::memory_order_relaxed); }

void notify_stop_flushed() {
#ifdef _WIN32
    const HANDLE ev = g_shutdown_flush_event.load(std::memory_order_acquire);
    if (ev != nullptr) SetEvent(ev);
#endif
}

ScopedSignalStop::ScopedSignalStop() {
    std::lock_guard<std::mutex> lk(g_signal_mu);
    if (g_signal_refcount++ == 0) {
#ifdef _WIN32
        HANDLE ev = CreateEventW(nullptr, TRUE, FALSE, nullptr);
        g_shutdown_flush_event.store(ev, std::memory_order_release);
        g_prev_sigint = std::signal(SIGINT, handle_stop_signal);
        g_prev_sigterm = std::signal(SIGTERM, handle_stop_signal);
        g_prev_sigbreak = std::signal(SIGBREAK, handle_stop_signal);
        g_console_handler_installed = SetConsoleCtrlHandler(handle_console_ctrl, TRUE) != 0;
#else
        struct sigaction sa {};
        sa.sa_handler = handle_stop_signal;
        sigemptyset(&sa.sa_mask);
        sa.sa_flags = 0;
        g_have_prev_sigint = (sigaction(SIGINT, &sa, &g_prev_sigint) == 0);
        g_have_prev_sigterm = (sigaction(SIGTERM, &sa, &g_prev_sigterm) == 0);
#endif
    }
}

ScopedSignalStop::~ScopedSignalStop() {
    notify_stop_flushed();
    std::lock_guard<std::mutex> lk(g_signal_mu);
    if (--g_signal_refcount == 0) {
#ifdef _WIN32
        if (g_console_handler_installed) {
            SetConsoleCtrlHandler(handle_console_ctrl, FALSE);
            g_console_handler_installed = false;
        }
        const HANDLE ev = g_shutdown_flush_event.exchange(nullptr, std::memory_order_acq_rel);
        if (ev != nullptr) CloseHandle(ev);
        std::signal(SIGINT, g_prev_sigint);
        std::signal(SIGTERM, g_prev_sigterm);
        std::signal(SIGBREAK, g_prev_sigbreak);
#else
        if (g_have_prev_sigint) {
            sigaction(SIGINT, &g_prev_sigint, nullptr);
            g_have_prev_sigint = false;
        }
        if (g_have_prev_sigterm) {
            sigaction(SIGTERM, &g_prev_sigterm, nullptr);
            g_have_prev_sigterm = false;
        }
#endif
        g_stop_signals.store(0, std::memory_order_relaxed);
    }
}

std::string format_watchdog_line(const WatchdogSnapshot& snap) {
    std::ostringstream o;
    o << std::fixed << std::setprecision(1) << "watchdog: stage=" << (snap.stage.empty() ? "unknown" : snap.stage)
      << " pass=" << snap.pass << " elapsed=" << snap.stage_elapsed_s << "s total=" << snap.total_elapsed_s
      << "s last_net=" << (snap.last_net.empty() ? "<none>" : snap.last_net) << " last_conn=" << snap.last_routed
      << "/" << snap.total_connections;
    return o.str();
}

ProgressWatchdog::Clock::duration ProgressWatchdog::clamp_interval(double interval_s) {
    return std::max(Clock::duration{1},
                    std::chrono::duration_cast<Clock::duration>(std::chrono::duration<double>(std::min(interval_s, 1e7))));
}

ProgressWatchdog::ProgressWatchdog(double interval_s, std::function<void(const std::string&)> sink, bool start_thread,
                                   TimePoint start_time, std::string initial_stage, int initial_pass)
    : interval_s_(interval_s),
      interval_(interval_s > 0.0 ? clamp_interval(interval_s) : Clock::duration{0}),
      sink_(std::move(sink)),
      run_start_(start_time),
      stage_(std::move(initial_stage)),
      pass_(initial_pass),
      stage_start_(start_time) {
    if (interval_s_ > 0.0 && sink_) {
        next_fire_ = stage_start_ + interval_;
        if (start_thread) worker_ = std::thread(&ProgressWatchdog::run_loop, this);
    }
}

ProgressWatchdog::~ProgressWatchdog() { stop(); }

void ProgressWatchdog::enter_stage(std::string stage, int pass, TimePoint now) {
    {
        std::lock_guard<std::mutex> lk(mu_);
        stage_ = std::move(stage);
        pass_ = pass;
        ++stage_gen_;
        stage_start_ = now;
        if (interval_s_ > 0.0) next_fire_ = stage_start_ + interval_;
    }
    cv_.notify_one();
}

void ProgressWatchdog::record_commit(std::string net_name, int routed_conns, int total_conns) {
    std::lock_guard<std::mutex> lk(mu_);
    last_net_ = std::move(net_name);
    last_routed_ = routed_conns;
    total_connections_ = total_conns;
}

bool ProgressWatchdog::poll_at(TimePoint now) {
    std::string line;
    {
        std::lock_guard<std::mutex> lk(mu_);
        if (stopped_ || !(interval_s_ > 0.0) || !sink_ || now < next_fire_) return false;
        WatchdogSnapshot snap;
        snap.stage = stage_;
        snap.pass = pass_;
        snap.stage_elapsed_s = std::chrono::duration<double>(now - stage_start_).count();
        snap.total_elapsed_s = std::chrono::duration<double>(now - run_start_).count();
        snap.last_net = last_net_;
        snap.last_routed = last_routed_;
        snap.total_connections = total_connections_;
        ++emissions_;
        next_fire_ = now + interval_;
        line = format_watchdog_line(snap);
    }
    sink_(line);
    return true;
}

void ProgressWatchdog::stop() {
    {
        std::lock_guard<std::mutex> lk(mu_);
        if (stopped_) return;
        stopped_ = true;
    }
    cv_.notify_all();
    if (worker_.joinable()) worker_.join();
}

int ProgressWatchdog::emissions() const {
    std::lock_guard<std::mutex> lk(mu_);
    return emissions_;
}

void ProgressWatchdog::run_loop() {
    std::unique_lock<std::mutex> lk(mu_);
    while (!stopped_) {
        const TimePoint target = next_fire_;
        const uint64_t gen = stage_gen_;
        cv_.wait_until(lk, target, [this, gen] { return stopped_ || stage_gen_ != gen; });
        if (stopped_) break;
        if (stage_gen_ != gen) continue;
        const TimePoint now = Clock::now();
        if (now < next_fire_) continue;
        lk.unlock();
        (void)poll_at(now);
        lk.lock();
    }
}

#ifdef _WIN32
namespace detail {
bool invoke_console_ctrl_for_test(unsigned long ctrl_type) {
    return handle_console_ctrl(static_cast<DWORD>(ctrl_type)) != 0;
}
void set_shutdown_wait_ms_for_test(unsigned long ms) {
    g_shutdown_wait_ms.store(ms, std::memory_order_relaxed);
}
}  // namespace detail
#endif

}  // namespace kr
