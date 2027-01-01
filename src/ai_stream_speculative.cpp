// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#include "kr/ai_stream_speculative.hpp"

#include <algorithm>
#include <array>
#include <condition_variable>
#include <mutex>
#include <stdexcept>
#include <thread>
#include <utility>

namespace kr::ai_stream {
using ai_copilot::TurnState;
using namespace ai_worker_proto;

bool greedy_match(Response& done, bool& disabled, std::int32_t batch, std::int32_t standalone) {
    if (batch != standalone) disabled = true;
    done.speculative_fallback = disabled;
    return !disabled;
}

Stream::Stream(Send send) : send_(std::move(send)) {}

std::string Stream::start(Request request) {
    if (card_.state == TurnState::Streaming || request.op != Operation::infer_stream)
        throw std::logic_error("Expected an idle text stream");
    request.id = std::to_string(++turn_);
    card_ = {};
    card_.id = request.id;
    card_.state = TurnState::Streaming;
    sequence_ = 0;
    wire_sequence_ = 0;
    numbered_ = request.stream_events;
    if (draining_.empty())
        send_(request);
    else
        waiting_ = std::move(request);
    return card_.id;
}

void Stream::append(std::string frame) {
    frame.pop_back();
    frame += ",\"sequence\":" + std::to_string(sequence_ + 1) + "}\n";
    if (frame.size() > max_line + 1) throw std::length_error("Stream event too long");
    card_.ndjson += frame;
    ++sequence_;
}

bool Stream::receive(const Response& response) {
    const bool terminal = response.event == Event::done || response.event == Event::error ||
                          response.event == Event::cancelled;
    if (!draining_.empty() && response.id == draining_) {
        // Wait for the worker's terminal frame before issuing another infer.
        // Tokens already in the pipe must never reach either card.
        if (terminal) {
            draining_.clear();
            if (waiting_) {
                send_(*waiting_);
                waiting_.reset();
            }
        }
        return false;
    }
    if (waiting_ || response.id != card_.id || card_.state != TurnState::Streaming ||
        (!terminal && response.event != (numbered_ ? Event::token_delta : Event::token)) ||
        (numbered_ && response.sequence != wire_sequence_ + 1))
        return false;
    auto entry = response;
    entry.sequence = 0; // Local progress and wire events share the card sequence.
    append(encode(entry));
    ++wire_sequence_;
    if (terminal)
        card_.state = response.cancelled ? TurnState::Cancelled : TurnState::Finished;
    else
        card_.text += response.token;
    return true;
}

bool Stream::progress(std::string_view id, Tool tool, std::uint64_t ms, std::optional<Evidence> evidence) {
    static constexpr std::array names{"reading_datasheet", "checking_drc", "running_spice",
                                      "computing_ghost_diff"};
    if (id != card_.id || card_.state != TurnState::Streaming || waiting_) return false;
    if (evidence && std::any_of(evidence->citations.begin(), evidence->citations.end(),
                                [](const auto& c) { return c.status != ai_copilot::CitationStatus::Resolved; }))
        return false;
    append("{\"protocol_version\":" + std::to_string(protocol_version) + ",\"id\":\"" + card_.id +
           "\",\"event\":\"tool_progress\",\"tool\":\"" + names.at(static_cast<std::size_t>(tool)) +
           "\",\"elapsed_ms\":" + std::to_string(ms) + ",\"completed\":" + (evidence ? "true}" : "false}"));
    if (evidence) card_.completed.push_back({tool, sequence_, std::move(*evidence)});
    return true;
}

bool Stream::cancel(std::string_view id) {
    if (card_.state != TurnState::Streaming || id != card_.id) return false;
    Response done;
    done.id = card_.id;
    done.event = numbered_ ? Event::cancelled : Event::done;
    done.cancelled = true;
    append(encode(done));
    card_.state = TurnState::Cancelled;
    if (waiting_)
        waiting_.reset();
    else {
        Request stop;
        stop.id = draining_ = card_.id;
        stop.op = Operation::cancel;
        send_(stop);
    }
    return true;
}

struct Hover::State {
    struct Job {
        Snapshot board;
        std::string hazard;
        std::stop_token stop;
        Preview preview;
    };
    Compute compute;
    std::mutex mutex;
    std::condition_variable_any changed;
    std::stop_source current;
    std::optional<Job> pending;
    std::optional<Patch> result;
    std::string diff, digest;
    std::uint64_t revision = 0;
    std::string hazard;
    bool busy = false;
    std::jthread worker;

    explicit State(Compute fn)
        : compute(std::move(fn)), worker([this](std::stop_token quit) {
              std::unique_lock lock(mutex);
              while (changed.wait(lock, quit, [&] { return pending.has_value(); })) {
                  auto job = std::move(*pending);
                  pending.reset();
                  lock.unlock();
                  std::optional<Patch> patch;
                  std::string diff;
                  try {
                      if (job.preview) diff = job.preview(job.stop);
                      else {
                          auto candidate = compute(job.board, job.hazard, job.stop);
                          if (candidate.board_sha256 == job.board.board_sha256 && candidate.verifier_passed &&
                              !candidate.operations.empty())
                              patch = std::move(candidate);
                      }
                  } catch (...) {
                      // A speculative failure is a cache miss. Keep the worker reusable.
                  }
                  lock.lock();
                  if (!job.stop.stop_requested()) {
                      result = std::move(patch);
                      this->diff = std::move(diff);
                      busy = false;
                      changed.notify_all();
                  }
              }
          }) {}
};

Hover::Hover(Compute fn) : state_(std::make_unique<State>(std::move(fn))) {}
Hover::~Hover() { leave(); }

void Hover::leave() {
    auto& s = *state_;
    s.current.request_stop();
    std::lock_guard lock(s.mutex);
    s.pending.reset();
    s.result.reset();
    s.diff.clear();
    s.busy = false;
    s.changed.notify_all();
}

void Hover::edited(std::uint64_t revision) {
    if (state_->revision != revision) leave();
}

bool Hover::select(const Snapshot& board, std::uint64_t revision, std::string hazard, Admission a, Preview preview) {
    leave();
    if (!a.gpu_available || !a.required_bytes || a.reserve_bytes > a.free_bytes ||
        a.required_bytes > a.free_bytes - a.reserve_bytes || board.board_sha256.empty() || hazard.empty() ||
        !board.findings.contains(hazard))
        return false;
    auto& s = *state_;
    std::lock_guard lock(s.mutex);
    s.revision = revision;
    s.hazard = hazard;
    s.current = std::stop_source{};
    s.digest = board.board_sha256;
    s.pending.emplace(preview ? Snapshot{} : board, std::move(hazard), s.current.get_token(), std::move(preview));
    s.busy = true;
    s.changed.notify_all();
    return true;
}

bool Hover::busy() const {
    std::lock_guard lock(state_->mutex);
    return state_->busy;
}

bool Hover::wait_ready(std::chrono::milliseconds timeout) const {
    auto& s = *state_;
    std::unique_lock lock(s.mutex);
    if (timeout.count() > 0) s.changed.wait_for(lock, timeout, [&] { return !s.busy; });
    return !s.busy && (s.result || !s.diff.empty());
}

std::string Hover::take_preview(const Snapshot& live, std::uint64_t revision, std::string_view hazard) {
    auto& s = *state_;
    std::lock_guard lock(s.mutex);
    if (revision != s.revision || hazard != s.hazard || live.board_sha256 != s.digest ||
        !live.findings.contains(s.hazard)) return {};
    return std::exchange(s.diff, {});
}

bool Hover::apply(const Snapshot& live, std::uint64_t revision, std::string_view hazard, const Commit& commit) {
    auto& s = *state_;
    std::unique_lock lock(s.mutex);
    if (!s.result) return false;
    auto patch = std::exchange(s.result, std::nullopt);
    lock.unlock();
    return revision == s.revision && hazard == s.hazard && live.board_sha256 == patch->board_sha256 &&
           live.findings.contains(s.hazard) && commit(revision, *patch);
}
}  // namespace kr::ai_stream
