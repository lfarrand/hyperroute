// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#include "kr/mcu_cosim_bridge.hpp"

#include "kr/input_sha256.hpp"
#include "strict_json.hpp"

#include <algorithm>
#include <atomic>
#include <limits>
#include <locale>
#include <map>
#include <memory>
#include <set>
#include <sstream>
#include <utility>

#ifdef _WIN32
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#include <userenv.h>
#else
#include <cerrno>
#include <chrono>
#include <csignal>
#include <fcntl.h>
#include <poll.h>
#ifdef __linux__
#include <sys/syscall.h>
#endif
#include <sys/wait.h>
#include <unistd.h>
#endif

namespace kr::mcu_cosim {
namespace {

bool complete(const Identity& id) {
    return !id.build_id.empty() && !id.board_revision.empty() &&
           !id.device_mpn.empty() && !id.variant_id.empty();
}

bool valid_digest(std::string_view digest) {
    return digest.size() == 64 && digest.find_first_not_of("0123456789abcdef") == digest.npos;
}

using Json = detail::JsonValue;
const Json& member(const Json& value, const std::string& key) {
    static const Json missing;
    auto it = value.obj_val.find(key);
    return it == value.obj_val.end() ? missing : it->second;
}

bool number(const Json& value, std::optional<Count>& out) {
    if (value.kind == Json::Kind::Null) return true;
    if (!value.is_int || value.int_val < 0) return false;
    out = static_cast<Count>(value.int_val);
    return true;
}

constexpr Count largest = std::numeric_limits<Count>::max();
using Range = std::pair<Count, Count>;

// Decode fields bytewise. No host alignment, native struct layout or pointer
// arithmetic on unvalidated offsets is required.
class Elf {
    std::string_view data;
    bool wide = false, little = false;

    bool fits(Count pos, Count size) const {
        return pos <= data.size() && size <= data.size() - pos;
    }
    bool addressable(Count base, Count bytes) const {
        return bytes <= (wide ? largest : Count{1} << 32) - base;
    }
    Count field(Count pos, unsigned size) const {
        Count value = 0;
        for (unsigned i = 0; i < size; ++i) {
            const Count offset = little ? size - i - 1 : i;
            value = (value << 8) | static_cast<unsigned char>(data[static_cast<std::size_t>(pos + offset)]);
        }
        return value;
    }
    Count word(Count pos) const { return field(pos, wide ? 8 : 4); }

public:
    explicit Elf(std::string_view bytes) : data(bytes) {}

    bool ranges(std::vector<Range>& occupied) {
        if (!fits(0, 16) || data.substr(0, 4) != "\x7f" "ELF" ||
            (data[4] != 1 && data[4] != 2) || (data[5] != 1 && data[5] != 2) || data[6] != 1)
            return false;
        wide = data[4] == 2;
        little = data[5] == 1;
        const Count header = wide ? 64 : 52;
        if (!fits(0, header) || field(20, 4) != 1 || field(header - 12, 2) != header ||
            (field(16, 2) != 2 && field(16, 2) != 3)) return false;
        const Count ph = word(wide ? 32 : 28), sh = word(wide ? 40 : 32);
        const Count ps = field(header - 10, 2), pn = field(header - 8, 2);
        const Count ss = field(header - 6, 2), sn = field(header - 4, 2);
        const Count names = field(header - 2, 2);
        if ((pn && (ph < header || ps != (wide ? 56u : 32u) || !fits(ph, pn * ps))) ||
            (sn && (sh < header || ss != (wide ? 64u : 40u) || !fits(sh, sn * ss))) ||
            (!sn && sh) || (!pn && ph) || (names && names >= sn)) return false;

        for (Count i = 0; i < pn; ++i) {
            const Count p = ph + i * ps;
            if (field(p, 4) != 1) continue;  // PT_LOAD
            const Count offset = word(p + (wide ? 8 : 4));
            const Count vma = word(p + (wide ? 16 : 8)), lma = word(p + (wide ? 24 : 12));
            const Count file = word(p + (wide ? 32 : 16)), mem = word(p + (wide ? 40 : 20));
            if (file > mem || !fits(offset, file) || !addressable(vma, mem) || !addressable(lma, file))
                return false;
            if (mem) occupied.emplace_back(vma, vma + mem);
            if (file) occupied.emplace_back(lma, lma + file);
        }
        const bool loads = !occupied.empty();
        if (pn && !loads) return false;
        const Count name_header = sh + names * ss;
        const Count name_offset = names ? word(name_header + (wide ? 24 : 16)) : 0;
        const Count name_size = names ? word(name_header + (wide ? 32 : 20)) : 0;
        if (names && (field(name_header + 4, 4) != 3 || !name_size ||
                      !fits(name_offset, name_size) || field(name_offset + name_size - 1, 1)))
            return false;
        for (Count i = 0; i < sn; ++i) {
            const Count s = sh + i * ss;
            const Count type = field(s + 4, 4), addr = word(s + (wide ? 16 : 12));
            const Count offset = word(s + (wide ? 24 : 16)), size = word(s + (wide ? 32 : 20));
            if ((names && field(s, 4) >= name_size) || (type != 8 && !fits(offset, size)) ||
                !addressable(addr, size)) return false;
            // SHF_ALLOC covers .text, .rodata, .data and .bss (SHT_NOBITS).
            // Section-only images convey VMAs but no separate load addresses.
            if (!loads && type && size && (word(s + 8) & 2)) occupied.emplace_back(addr, addr + size);
        }
        return !occupied.empty();
    }
};

MemoryResult memory(const Manifest& manifest, std::optional<std::string_view> image) {
    MemoryResult result;
    result.identity = manifest.identity;
    result.firmware_sha256 = manifest.firmware_sha256;
    auto invalid = [&](std::string reason) {
        result.status = Status::Fail;
        result.reason = std::move(reason);
        return result;
    };
    if (!complete(manifest.identity) || !valid_digest(manifest.firmware_sha256))
        return invalid("incomplete build identity or SHA-256");
    std::vector<Range> ranges;
    if (image) {
        if (!Elf(*image).ranges(ranges)) return invalid("invalid or unsupported ELF");
        if (input_sha256(*image) != manifest.firmware_sha256) return invalid("firmware digest mismatch");
    }
    if (manifest.regions.empty()) {
        result.reason = "no declared regions";
        return result;
    }
    std::set<std::string> names;
    std::map<Count, std::size_t> banks;
    for (const auto& region : manifest.regions) {
        if (region.name.empty() || !names.insert(region.name).second)
            return invalid("missing or duplicate region");
        if (image && (!region.window_bytes || region.window_bytes > largest - region.origin ||
                      !banks.emplace(region.origin, result.regions.size()).second))
            return invalid("invalid memory window");
        Budget budget;
        budget.name = region.name;
        budget.limit_bytes = region.limit_bytes;
        budget.used_bytes = image ? std::optional<Count>{0} : region.used_bytes;
        result.regions.push_back(budget);
    }
    if (image) {
        Count end = 0;
        for (const auto& [start, index] : banks) {
            if (start < end) return invalid("overlapping memory windows");
            end = start + manifest.regions[index].window_bytes;
        }
        std::sort(ranges.begin(), ranges.end());
        end = 0;
        for (const auto& [start, stop] : ranges) {
            Count pos = std::max(start, end);
            while (pos < stop) {
                auto it = banks.upper_bound(pos);
                if (it == banks.begin()) return invalid("unmapped ELF address");
                const auto& [origin, index] = *--it;
                const Count next = std::min(stop, origin + manifest.regions[index].window_bytes);
                if (next <= pos) return invalid("unmapped ELF address");
                *result.regions[index].used_bytes += next - pos;
                pos = next;
            }
            end = std::max(end, stop);
        }
    }
    result.status = Status::Pass;
    for (auto& budget : result.regions) {
        if (!budget.limit_bytes || !budget.used_bytes) {
            if (result.status == Status::Pass) result.status = Status::Unassessed;
            continue;
        }
        const auto limit = *budget.limit_bytes, used = *budget.used_bytes;
        budget.headroom_bytes = used < limit ? limit - used : 0;
        budget.overflow_bytes = used > limit ? used - limit : 0;
        budget.status = used > limit ? Status::Fail : Status::Pass;
        if (used > limit) result.status = Status::Fail;
    }
    return result;
}

}  // namespace

std::optional<Manifest> parse_manifest(std::string_view json, std::string& error) {
    Json doc;
    error.clear();
    if (!detail::StrictJsonParser(json).parse(doc, error)) return std::nullopt;
    Manifest m;
    m.identity = {member(doc, "build_id").str_val, member(doc, "board_revision").str_val,
                  member(doc, "device_mpn").str_val, member(doc, "variant_id").str_val};
    m.firmware_sha256 = member(doc, "firmware_sha256").str_val;
    if (!complete(m.identity) || !valid_digest(m.firmware_sha256) || member(doc, "regions").arr_val.empty()) {
        error = "expected build identity, SHA-256 and regions";
        return std::nullopt;
    }
    for (const auto& entry : member(doc, "regions").arr_val) {
        Region region;
        region.name = member(entry, "name").str_val;
        std::optional<Count> origin, window;
        if (region.name.empty() || !number(member(entry, "origin"), origin) ||
            !number(member(entry, "window_bytes"), window) ||
            !number(member(entry, "limit_bytes"), region.limit_bytes) ||
            !number(member(entry, "used_bytes"), region.used_bytes)) {
            error = "invalid memory region";
            return std::nullopt;
        }
        region.origin = origin.value_or(0);
        region.window_bytes = window.value_or(0);
        m.regions.push_back(region);
    }
    return m;
}

MemoryResult verify_memory(const Manifest& manifest) { return memory(manifest, std::nullopt); }
MemoryResult verify_elf(const Manifest& manifest, std::string_view image) { return memory(manifest, image); }

namespace {
std::string state(Direction direction, bool high) {
    const char* name = "input";
    if (direction == Direction::PushPull) name = "push-pull";
    if (direction == Direction::OpenDrain) name = "open-drain";
    if (direction == Direction::Analog) name = "analog";
    return std::string(name) + (high ? " high" : " low");
}
}  // namespace

PinResult verify_pins(const Board& board, const Firmware& firmware, const Trace& trace) {
    PinResult result;
    result.identity = board.identity;
    if (!complete(board.identity) || board.identity != firmware.identity || board.identity != trace.identity) {
        result.reason = "missing or mismatched build, revision, device or variant";
        result.mux = result.trace = Status::Fail;
        return result;
    }
    if (trace.samples.size() > max_samples) {
        result.reason = "trace exceeds sample bound";
        result.trace = Status::Fail;
        return result;
    }
    std::map<Pin, const PinFact*> facts;
    for (const auto& fact : board.pins) {
        if (fact.pin.device_ref.empty() || fact.pin.resolved_pin.empty() ||
            !facts.emplace(fact.pin, &fact).second) {
            result.reason = "ambiguous fitted interface";
            result.mux = result.trace = Status::Fail;
            return result;
        }
    }
    auto finding = [&](const Pin& pin, std::string expected, std::string observed) {
        auto it = facts.find(pin);
        return Finding{board.identity.variant_id, pin, it == facts.end() ? "" : it->second->net_name,
                       std::nullopt, {}, std::move(expected), std::move(observed)};
    };
    std::set<Pin> assigned;
    for (const auto& a : firmware.assignments) {
        auto conflict = [&](const std::string& expected, const std::string& actual) {
            result.conflicts.push_back(finding(a.pin, expected, actual));
        };
        const auto it = facts.find(a.pin);
        if (it == facts.end() || !it->second->fitted) {
            conflict("fitted device and pin", "absent");
            continue;
        }
        const auto& fact = *it->second;
        if (!assigned.insert(a.pin).second) conflict("unique assignment", "duplicate");
        if (a.direction == Direction::PushPull && (fact.input_only || fact.rail))
            conflict(fact.rail ? "power or ground" : "input only", "push-pull");
        if (fact.function != a.function) conflict(fact.function, a.function);
        if (a.required && a.direction == Direction::Input && (fact.floating || fact.net_name.empty()))
            conflict("connected input", "floating");
    }
    if (!result.conflicts.empty()) result.mux = Status::Fail;
    else if (!assigned.empty()) result.mux = Status::Pass;

    using Key = std::pair<std::string, Pin>;
    std::map<Key, const Expectation*> rules;
    std::set<std::string> required(board.required_modes.begin(), board.required_modes.end());
    std::map<std::string, std::size_t> pending;
    for (const auto& e : board.expectations) {
        if (e.mode.empty() || !rules.emplace(Key{e.mode, e.pin}, &e).second) {
            result.reason = "empty or duplicate mode expectation";
            result.trace = Status::Fail;
            return result;
        }
        required.insert(e.mode);
        ++pending[e.mode];
    }
    std::set<Key> checked;
    std::set<std::string> observed, failed;
    if ((board.active_high_latch && board.active_high_latch->signal == board.active_high_latch->reset) ||
        (board.bootstrap && board.bootstrap->reset == board.bootstrap->strap)) {
        result.reason = "ambiguous reset signal";
        result.trace = Status::Fail;
        return result;
    }
    std::optional<Count> asserted, stable_since;
    bool booted = false, latched = false, latch_seen = false;
    Count previous = 0;
    for (const auto& sample : trace.samples) {
        const auto& pin = sample.pin;
        const Count now = sample.timestamp_us;
        auto divergence = [&](std::string expected, std::string actual) {
            failed.insert(sample.mode);
            if (result.first_divergence) return;
            auto issue = finding(pin, std::move(expected), std::move(actual));
            issue.timestamp_us = now;
            issue.mode = sample.mode;
            result.first_divergence = std::move(issue);
        };
        if (now < previous) {
            divergence("timestamp >= " + std::to_string(previous), std::to_string(now));
            result.reason = "non-monotonic trace";
            break;
        }
        previous = now;
        observed.insert(sample.mode);
        auto it = facts.find(pin);
        if (it == facts.end() || !it->second->fitted) {
            divergence("fitted device and pin", "absent");
            continue;
        }
        const auto& fact = *it->second;
        if (sample.mode.empty()) divergence("named mode", "empty");
        if (sample.direction == Direction::PushPull && (fact.input_only || fact.rail))
            divergence(fact.rail ? "power or ground" : "input only", "push-pull");
        const Key key{sample.mode, pin};
        if (auto rule = rules.find(key); rule != rules.end()) {
            const auto& e = *rule->second;
            if (checked.insert(key).second) --pending[e.mode];
            if (sample.direction != e.direction || sample.high != e.high)
                divergence(state(e.direction, e.high), state(sample.direction, sample.high));
        }
        if (board.bootstrap) {
            const auto& boot = *board.bootstrap;
            if (pin == boot.reset && sample.high == boot.reset_active_high) {
                if (!asserted) asserted = now;
            } else if (pin == boot.strap) {
                if (sample.high != boot.strap_high) stable_since.reset();
                else if (!stable_since) stable_since = now;
            } else if (pin == boot.reset && (!booted || asserted)) {
                if (!asserted) divergence("reset asserted first", "release without assertion");
                else if (now - *asserted > boot.release_by_us)
                    divergence("release within " + std::to_string(boot.release_by_us) + " us",
                               std::to_string(now - *asserted) + " us");
                if (!stable_since || now - *stable_since < boot.setup_us)
                    divergence("stable bootstrap strap", "setup time not met");
                asserted.reset();
                booted = true;
            }
            if (asserted && now - *asserted > boot.release_by_us)
                divergence("reset release", "deadline exceeded");
        }
        if (board.active_high_latch) {
            const auto& latch = *board.active_high_latch;
            if (pin == latch.reset && sample.high == latch.reset_active_high) latched = false;
            if (pin == latch.signal) {
                if (latched && !sample.high) divergence("latched until reset", "cleared");
                latched = latched || sample.high;
                latch_seen = latch_seen || latched;
            }
        }
    }
    result.observed.assign(observed.begin(), observed.end());
    result.failed.assign(failed.begin(), failed.end());
    for (const auto& mode : required) {
        if (!observed.contains(mode)) result.missing.push_back(mode);
        else if (!failed.contains(mode) && (!pending.contains(mode) || pending.at(mode)))
            result.unverified.push_back(mode);
    }
    if (!failed.empty()) result.trace = Status::Fail;
    else if (!result.missing.empty() || !result.unverified.empty() || required.empty() ||
             (board.bootstrap && (!booted || asserted)) || (board.active_high_latch && !latch_seen))
        result.reason = "incomplete mode, bootstrap or latch evidence";
    else result.trace = Status::Pass;
    return result;
}

namespace {
std::string encode_step(const Step& step) {
    std::ostringstream line;
    line.imbue(std::locale::classic());
    const auto& r = step.registers;
    line << step.step_index << ' ' << step.virtual_time_us << ' ' << r.gpio << ' '
         << r.adc << ' ' << r.pwm << ' ' << r.dac << '\n';
    return line.str();
}

std::optional<Reply> parse_reply(const std::string& response) {
    const auto last = response.find_last_of(" \t");
    if (last == response.npos || response.find_first_not_of("0123456789 \t") < last)
        return std::nullopt;
    std::istringstream fields(response);
    fields.imbue(std::locale::classic());
    Reply reply;
    auto& s = reply.output;
    auto& out = s.registers;
    std::string extra;
    if (!(fields >> s.step_index >> s.virtual_time_us >> out.gpio >> out.adc >> out.pwm >>
          out.dac >> reply.latched >> reply.unmodeled_peripheral) || fields >> extra)
        return std::nullopt;
#ifndef _WIN32
    // Formatted extraction accepts "1-" as a bool and a string. Require
    // the whole final token to be the peripheral on the POSIX wire.
    if (reply.unmodeled_peripheral.size() != response.size() - last - 1) return std::nullopt;
#endif
    if (reply.unmodeled_peripheral == "-") reply.unmodeled_peripheral.clear();
    return reply;
}

#ifndef _WIN32
using Clock = std::chrono::steady_clock;
using namespace std::chrono_literals;
constexpr auto exchange_timeout = 2s;

struct Pipe {
    int reader = -1, writer = -1;
    Pipe() = default;
    Pipe(const Pipe&) = delete;
    Pipe& operator=(const Pipe&) = delete;
    ~Pipe() { reset(); }

    void reset() {
        close_writer();
        if (reader >= 0) close(std::exchange(reader, -1));
    }

    void close_writer() {
        if (writer >= 0) close(std::exchange(writer, -1));
    }

    bool open(bool write_to_child) {
        int ends[2];
#ifdef __linux__
        if (pipe2(ends, O_CLOEXEC) != 0) return false;
#else
        if (pipe(ends) != 0) return false;
#endif
        reader = ends[0];
        writer = ends[1];
#ifndef __linux__
        if (fcntl(reader, F_SETFD, FD_CLOEXEC) < 0 || fcntl(writer, F_SETFD, FD_CLOEXEC) < 0)
            return false;
#endif
        const int host = write_to_child ? writer : reader;
        return fcntl(host, F_SETFL, O_NONBLOCK) == 0;
    }
};

// Retry interrupted or short transfers against the same deadline, including
// when a peer keeps a partial line alive by sending one byte at a time.
bool ready(int fd, short events, Clock::time_point deadline, std::stop_token cancel) {
    pollfd descriptor{fd, events, 0};
    while (!cancel.stop_requested() && Clock::now() < deadline) {
        const int rc = poll(&descriptor, 1, 10);
        if (rc > 0) return Clock::now() < deadline && (descriptor.revents & (events | POLLHUP)) != 0;
        if (rc < 0 && errno != EINTR) return false;
    }
    return false;
}

class Adapter {
    // Keep the request reader open in the parent too. Even if the adapter
    // exits between poll and write, the host cannot receive SIGPIPE. Closing
    // the writer still delivers EOF, and the response pipe detects exit.
    Pipe request, response;
    pid_t pid = -1;

    std::optional<Reply> transfer(std::string_view message, std::stop_token cancel) {
        const auto deadline = Clock::now() + exchange_timeout;
        while (!message.empty()) {
            if (!ready(request.writer, POLLOUT, deadline, cancel)) return std::nullopt;
            const auto n = write(request.writer, message.data(), message.size());
            if (n < 0 && (errno == EINTR || errno == EAGAIN)) continue;
            if (n <= 0) return std::nullopt;
            message.remove_prefix(static_cast<std::size_t>(n));
        }
        char buffer[256];
        std::size_t used = 0;
        while (used < sizeof(buffer) && ready(response.reader, POLLIN, deadline, cancel)) {
            const auto n = read(response.reader, buffer + used, sizeof(buffer) - used);
            if (n < 0 && (errno == EINTR || errno == EAGAIN)) continue;
            if (n <= 0) return std::nullopt;
            used += static_cast<std::size_t>(n);
            const std::string_view line(buffer, used);
            const auto end = line.find('\n');
            if (end == line.npos) continue;
            if (end + 1 != used || line.find_first_of("\r\0", 0, 2) != line.npos)
                return std::nullopt;
            return parse_reply(std::string(line.substr(0, end)));
        }
        return std::nullopt;
    }

public:
    ~Adapter() { stop(); }

    void stop() {
        if (pid <= 0) return;
        // The child may not have reached setpgid yet on immediate cancellation.
        if (kill(-pid, SIGKILL) != 0) kill(pid, SIGKILL);
        while (waitpid(pid, nullptr, 0) < 0 && errno == EINTR) {}
        pid = -1;
        request.reset();
        response.reset();
    }

    bool start(const std::filesystem::path& path) {
        std::error_code error;
        if (!path.is_absolute() || path.native().find('\0') != std::string::npos ||
            !std::filesystem::is_regular_file(path, error) || access(path.c_str(), X_OK) != 0)
            return false;
        const long limit = sysconf(_SC_OPEN_MAX);
        if (limit <= 0 || limit > std::numeric_limits<int>::max() ||
            !request.open(true) || !response.open(false)) return false;
        auto program = path.string();
        char* argv[] = {program.data(), nullptr};
        char locale[] = "LC_ALL=C", search[] = "PATH=/usr/bin:/bin";
        char* env[] = {locale, search, nullptr};
        pid = fork();
        if (pid == 0) {
            // Only async-signal-safe operations until exec. If stdin was
            // already closed, dup2(0, 0) alone would leave CLOEXEC set.
            if (setpgid(0, 0) != 0 || dup2(request.reader, STDIN_FILENO) < 0 ||
                fcntl(STDIN_FILENO, F_SETFD, 0) < 0 ||
                dup2(response.writer, STDOUT_FILENO) < 0 ||
                dup2(response.writer, STDERR_FILENO) < 0) _exit(126);
#ifdef SYS_close_range
            if (syscall(SYS_close_range, 3U, ~0U, 0U) != 0)
#endif
            {
                for (int fd = 3; fd < limit; ++fd) close(fd);
            }
            execve(argv[0], argv, env);
            _exit(127);
        }
        response.close_writer();
        return pid > 0;
    }

    std::optional<Reply> exchange(const Step& step, std::stop_token cancel) {
        if (pid <= 0) return std::nullopt;
        auto reply = transfer(encode_step(step), cancel);
        if (!reply || cancel.stop_requested()) {
            stop();
            return std::nullopt;
        }
        return reply;
    }

    // The last reply alone cannot establish success. Require a clean EOF
    // and exit code, keeping the leader waitable until group cleanup.
    bool finish(std::stop_token cancel) {
        request.close_writer();
        const auto deadline = Clock::now() + exchange_timeout;
        while (ready(response.reader, POLLIN, deadline, cancel)) {
            char extra;
            const auto n = read(response.reader, &extra, 1);
            if (n < 0 && (errno == EINTR || errno == EAGAIN)) continue;
            if (n != 0) return false;
            while (!cancel.stop_requested() && Clock::now() < deadline) {
                siginfo_t info{};
                if (waitid(P_PID, static_cast<id_t>(pid), &info, WEXITED | WNOHANG | WNOWAIT) < 0) {
                    if (errno == EINTR) continue;
                    return false;
                }
                if (info.si_pid == pid) return info.si_code == CLD_EXITED && info.si_status == 0;
                poll(nullptr, 0, 1);
            }
            break;
        }
        return false;
    }
};

struct PosixEmulator {
    std::shared_ptr<Adapter> process;
    std::stop_token cancel;
    std::optional<Reply> operator()(const Step& step) const { return process->exchange(step, cancel); }
};

struct SessionEnd {
    const PosixEmulator* adapter;
    ~SessionEnd() { if (adapter) adapter->process->stop(); }
};
#endif
}  // namespace

Simulation simulate(const Scenario& scenario, const Plant& plant, const Emulator& emulator) {
#ifndef _WIN32
    const SessionEnd session{emulator.target<PosixEmulator>()};
#endif
    Simulation result;
    result.identity = scenario.identity;
    result.max_trip_time_us = scenario.max_trip_time_us;
    auto stop = [&](Status status, std::string reason) {
        result.status = status;
        result.reason = std::move(reason);
        return result;
    };
    if (!scenario.unmodeled_peripherals.empty())
        return stop(Status::Unassessed, "unmodeled peripheral: " + scenario.unmodeled_peripherals.front());
    if (!emulator) return stop(Status::Unavailable, "no isolated emulator");
    if (!complete(scenario.identity) || !plant || !scenario.period_us || !scenario.steps ||
        scenario.steps > max_samples || scenario.steps - 1 > largest / scenario.period_us)
        return stop(Status::Unassessed, "invalid scenario or step bound");
    Registers previous;
    for (Count index = 0; index < scenario.steps; ++index) {
        const Count now = index * scenario.period_us;
        const auto reply = emulator({index, now, plant(now, previous)});
        if (!reply) return stop(Status::Unavailable, "emulator exchange unavailable");
        if (!reply->unmodeled_peripheral.empty())
            return stop(Status::Unassessed, "unmodeled peripheral: " + reply->unmodeled_peripheral);
        if (reply->output.step_index != index || reply->output.virtual_time_us != now)
            return stop(Status::Fail, "step or virtual time mismatch");
        previous = reply->output.registers;
        ++result.steps_run;
        if (result.trip_time_us && !reply->latched)
            return stop(Status::Fail, "latch cleared without reset");
        if (reply->latched && !result.trip_time_us) result.trip_time_us = now;
        if (!result.trip_time_us && now >= scenario.max_trip_time_us)
            return stop(Status::Fail, "no trip by deadline");
        if (result.trip_time_us && *result.trip_time_us > scenario.max_trip_time_us)
            return stop(Status::Fail, "late trip");
    }
#ifndef _WIN32
    if (session.adapter && !session.adapter->process->finish(session.adapter->cancel))
        return stop(Status::Unavailable, "emulator did not exit cleanly");
#endif
    if (!result.trip_time_us) return stop(Status::Unassessed, "stimulus ended before deadline");
    result.status = Status::Pass;
    return result;
}

#ifdef _WIN32
namespace {

struct Handle {
    HANDLE value = nullptr;
    Handle() = default;
    Handle(const Handle&) = delete;
    Handle& operator=(const Handle&) = delete;
    ~Handle() { if (value) CloseHandle(value); }
};

struct Attributes {
    LPPROC_THREAD_ATTRIBUTE_LIST list = nullptr;
    SECURITY_CAPABILITIES caps{};
    ~Attributes() {
        if (list) DeleteProcThreadAttributeList(list);
        if (caps.AppContainerSid) FreeSid(caps.AppContainerSid);
    }
};

class Adapter {
    Handle input, output, process;
    std::wstring profile;

public:
    ~Adapter() {
        if (process.value) {
            TerminateProcess(process.value, 0);
            WaitForSingleObject(process.value, INFINITE);
        }
        if (!profile.empty()) DeleteAppContainerProfile(profile.c_str());
    }

    bool start(std::filesystem::path path) {
        path.make_preferred();
        // Do not search PATH, consult a share or invoke a command interpreter.
        const auto drive = path.root_name().native();
        if (!path.is_absolute() || drive.size() != 2 || drive[1] != L':' ||
            path.extension() != L".exe" || GetDriveTypeW(path.root_path().c_str()) != DRIVE_FIXED ||
            path.native().find(L'\0') != std::wstring::npos) return false;
        std::error_code error;
        if (!std::filesystem::is_regular_file(path, error)) return false;
        Handle reader, writer;
        SECURITY_ATTRIBUTES sa{sizeof(sa), nullptr, TRUE};
        if (!CreatePipe(&reader.value, &input.value, &sa, 0) ||
            !CreatePipe(&output.value, &writer.value, &sa, 0) ||
            !SetHandleInformation(input.value, HANDLE_FLAG_INHERIT, 0) ||
            !SetHandleInformation(output.value, HANDLE_FLAG_INHERIT, 0)) return false;

        SIZE_T bytes = 0;
        InitializeProcThreadAttributeList(nullptr, 3, 0, &bytes);
        if (!bytes) return false;
        std::vector<unsigned char> storage(bytes);
        auto* list = reinterpret_cast<LPPROC_THREAD_ATTRIBUTE_LIST>(storage.data());
        Attributes attributes;
        if (!InitializeProcThreadAttributeList(list, 3, 0, &bytes)) return false;
        attributes.list = list;
        HANDLE handles[] = {reader.value, writer.value};
        DWORD policy = PROCESS_CREATION_CHILD_PROCESS_RESTRICTED;
        static std::atomic<unsigned> serial{0};
        auto name = L"HyperRoute.MCU." + std::to_wstring(GetCurrentProcessId()) + L"." +
                    std::to_wstring(++serial);
        if (FAILED(CreateAppContainerProfile(name.c_str(), name.c_str(), name.c_str(),
                                             nullptr, 0, &attributes.caps.AppContainerSid))) return false;
        profile = std::move(name);
        if (!UpdateProcThreadAttribute(list, 0, PROC_THREAD_ATTRIBUTE_SECURITY_CAPABILITIES,
                                       &attributes.caps, sizeof(attributes.caps), nullptr, nullptr) ||
            !UpdateProcThreadAttribute(list, 0, PROC_THREAD_ATTRIBUTE_CHILD_PROCESS_POLICY,
                                       &policy, sizeof(policy), nullptr, nullptr) ||
            !UpdateProcThreadAttribute(list, 0, PROC_THREAD_ATTRIBUTE_HANDLE_LIST,
                                       handles, sizeof(handles), nullptr, nullptr)) return false;
        STARTUPINFOEXW info{};
        info.StartupInfo.cb = sizeof(info);
        info.StartupInfo.dwFlags = STARTF_USESTDHANDLES;
        info.StartupInfo.hStdInput = reader.value;
        info.StartupInfo.hStdOutput = info.StartupInfo.hStdError = writer.value;
        info.lpAttributeList = list;
        // Supply only the environment needed by the AppContainer loader.
        std::wstring system(MAX_PATH, L'\0');
        const UINT length = GetWindowsDirectoryW(system.data(), static_cast<UINT>(system.size()));
        if (!length || length >= system.size()) return false;
        system.resize(length);
        std::wstring env = L"LOCALAPPDATA=" + system + L'\0' + L"SystemRoot=" + system + L'\0';
        PROCESS_INFORMATION pi{};
        std::wstring command = L"\"" + path.wstring() + L"\"";
        // A detached child uses only the pipes. Attaching a hidden console
        // can fail during AppContainer initialisation on a headless host.
        if (!CreateProcessW(path.c_str(), command.data(), nullptr, nullptr, TRUE,
                            CREATE_UNICODE_ENVIRONMENT | DETACHED_PROCESS | EXTENDED_STARTUPINFO_PRESENT,
                            env.data(), system.c_str(), &info.StartupInfo, &pi)) return false;
        CloseHandle(pi.hThread);
        process.value = pi.hProcess;
        return true;
    }

    std::optional<Reply> exchange(const Step& step, std::stop_token cancel) {
        std::stop_callback interrupt(cancel, [this] { TerminateProcess(process.value, 1); });
        if (cancel.stop_requested()) return std::nullopt;
        const std::string message = encode_step(step);
        DWORD size = 0;
        if (!WriteFile(input.value, message.data(), static_cast<DWORD>(message.size()), &size, nullptr) ||
            size != message.size()) return std::nullopt;
        std::string response;
        for (;;) {
            char ch = 0;
            if (!ReadFile(output.value, &ch, 1, &size, nullptr) || !size || response.size() >= 256)
                return std::nullopt;
            if (ch == '\n') break;
            response += ch;
        }
        return parse_reply(response);
    }
};
}  // namespace
#endif

Emulator isolated_emulator(const std::filesystem::path& adapter, std::stop_token cancel) {
    if (cancel.stop_requested()) return {};
    auto process = std::make_shared<Adapter>();
    if (!process->start(adapter)) return {};
#ifdef _WIN32
    return [process, cancel](const Step& step) { return process->exchange(step, cancel); };
#else
    return PosixEmulator{process, cancel};
#endif
}

Status Scorecard::overall() const {
    if (!complete(memory.identity) || memory.identity != pins.identity ||
        memory.identity != simulation.identity) return Status::Fail;
    Status result = Status::Pass;
    for (Status s : {memory.status, pins.mux, pins.trace, simulation.status}) {
        if (s == Status::Fail) return s;
        if (s == Status::Unavailable || (result == Status::Pass && s == Status::Unassessed)) result = s;
    }
    return result;
}

namespace {
const char* label(Status status) {
    switch (status) {
    case Status::Pass: return "Pass";
    case Status::Fail: return "Fail";
    case Status::Unavailable: return "Unavailable";
    case Status::Unassessed: return "Unassessed";
    }
    return "Unassessed";
}

std::string quote(std::string_view value) {
    std::string out = "\"";
    constexpr char hex[] = "0123456789abcdef";
    for (char c : value) {
        const auto byte = static_cast<unsigned char>(c);
        if (byte < 32) {
            out += "\\u00";
            out += hex[byte >> 4];
            out += hex[byte & 15];
        } else {
            if (c == '"' || c == '\\') out += '\\';
            out += c;
        }
    }
    return out + '"';
}

std::string amount(std::optional<Count> value) {
    return value ? std::to_string(*value) : "null";
}

template<class T, class Encode>
std::string array(const std::vector<T>& values, Encode encode) {
    std::string out = "[";
    for (const auto& value : values) {
        if (out.size() > 1) out += ',';
        out += encode(value);
    }
    return out + ']';
}

std::string issue_json(const Finding& issue) {
    return "{\"variant_id\":" + quote(issue.variant_id) + ",\"device_ref\":" + quote(issue.pin.device_ref) +
           ",\"resolved_pin\":" + quote(issue.pin.resolved_pin) + ",\"net_name\":" + quote(issue.net_name) +
           ",\"timestamp_us\":" + amount(issue.timestamp_us) + ",\"mode\":" + quote(issue.mode) +
           ",\"expected\":" + quote(issue.expected) + ",\"observed\":" + quote(issue.observed) + "}";
}

std::string html(std::string_view text) {
    std::string escaped;
    for (char ch : text) {
        if (ch == '&') escaped += "&amp;";
        else if (ch == '<') escaped += "&lt;";
        else if (ch == '>') escaped += "&gt;";
        else escaped += ch;
    }
    return escaped;
}
}  // namespace

std::string to_json(const Scorecard& report) {
    const auto& m = report.memory;
    const auto& id = m.identity;
    const auto& p = report.pins;
    const auto& s = report.simulation;
    auto region = [](const Budget& r) {
        return "{\"name\":" + quote(r.name) + ",\"status\":" + quote(label(r.status)) +
               ",\"used_bytes\":" + amount(r.used_bytes) + ",\"limit_bytes\":" + amount(r.limit_bytes) +
               ",\"headroom_bytes\":" + amount(r.headroom_bytes) + ",\"overflow_bytes\":" +
               amount(r.overflow_bytes) + "}";
    };
    return "{\"schema_version\":1,\"build_id\":" + quote(id.build_id) +
           ",\"board_revision\":" + quote(id.board_revision) + ",\"device_mpn\":" + quote(id.device_mpn) +
           ",\"variant_id\":" + quote(id.variant_id) + ",\"firmware_sha256\":" + quote(m.firmware_sha256) +
           ",\"overall\":" + quote(label(report.overall())) + ",\"identity_match\":" +
           (id == p.identity && id == s.identity ? "true" : "false") +
           ",\"memory\":{\"status\":" + quote(label(m.status)) + ",\"reason\":" + quote(m.reason) +
           ",\"regions\":" + array(m.regions, region) + "},\"pin_mux\":{\"status\":" + quote(label(p.mux)) +
           ",\"findings\":" + array(p.conflicts, issue_json) + "},\"trace\":{\"status\":" +
           quote(label(p.trace)) + ",\"reason\":" + quote(p.reason) +
           ",\"observed\":" + array(p.observed, quote) + ",\"missing\":" + array(p.missing, quote) +
           ",\"failed\":" + array(p.failed, quote) + ",\"unverified\":" + array(p.unverified, quote) +
           ",\"first_divergence\":" + (p.first_divergence ? issue_json(*p.first_divergence) : "null") +
           "},\"cosim\":{\"status\":" + quote(label(s.status)) + ",\"reason\":" + quote(s.reason) +
           ",\"steps_run\":" + std::to_string(s.steps_run) + ",\"trip_time_us\":" + amount(s.trip_time_us) +
           ",\"max_trip_time_us\":" + std::to_string(s.max_trip_time_us) + "}}";
}

std::string to_html(const Scorecard& report) {
    const auto& m = report.memory;
    const auto& p = report.pins;
    const auto& s = report.simulation;
    std::string out = "<!doctype html><html lang=en><meta charset=utf-8><title>MCU verification</title>"
                      "<style>body{font:16px system-ui;max-width:65em;margin:2em auto}td,th{padding:.4em;"
                      "border-bottom:1px solid #aaa;text-align:left}pre{white-space:pre-wrap;overflow-wrap:anywhere}"
                      "</style><h1>MCU verification · ";
    out += label(report.overall());
    out += "</h1><p>Build " + html(m.identity.build_id) + " · Board " + html(m.identity.board_revision) +
           " · Device " + html(m.identity.device_mpn) + " · Variant " + html(m.identity.variant_id) +
           "</p><h2>Memory · " + label(m.status) + "</h2><p>" + html(m.reason) +
           "</p><table><tr><th>Region<th>Used (B)<th>Limit (B)<th>Free (B)<th>Over (B)<th>Result";
    for (const auto& r : m.regions)
        out += "<tr><td>" + html(r.name) + "<td>" + amount(r.used_bytes) + "<td>" + amount(r.limit_bytes) +
               "<td>" + amount(r.headroom_bytes) + "<td>" + amount(r.overflow_bytes) + "<td>" + label(r.status);
    out += std::string("</table><h2>Pin mux · ") + label(p.mux) + "</h2>";
    auto show = [&](const Finding& f) {
        out += "<p>" + html(f.pin.device_ref + "." + f.pin.resolved_pin + " " + f.net_name + " " + f.mode);
        if (f.timestamp_us) out += " at " + amount(f.timestamp_us) + " µs";
        out += " expected " + html(f.expected) + ", observed " + html(f.observed) + "</p>";
    };
    for (const auto& f : p.conflicts) show(f);
    out += std::string("<h2>Trace · ") + label(p.trace) + "</h2><p>" + html(p.reason) +
           "</p><p>Observed " + html(array(p.observed, quote)) + " · Missing " + html(array(p.missing, quote)) +
           " · Failed " + html(array(p.failed, quote)) + " · Unverified " + html(array(p.unverified, quote)) + "</p>";
    if (p.first_divergence) show(*p.first_divergence);
    out += std::string("<h2>Fault latch · ") + label(s.status) + "</h2><p>Trip " + amount(s.trip_time_us) +
           " µs · Deadline " + std::to_string(s.max_trip_time_us) + " µs " + html(s.reason) +
           "</p><details><summary>Schema v1 evidence</summary><pre>" + html(to_json(report)) +
           "</pre></details></html>";
    return out;
}

}  // namespace kr::mcu_cosim
