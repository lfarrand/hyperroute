// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#include "kr/ai_gpu_arbiter.hpp"

#include <algorithm>
#include <stdexcept>
#include <utility>

namespace kr::ai_gpu {

Arbiter::Arbiter(std::uint64_t idle_bytes, std::uint64_t foreground_bytes,
                 std::chrono::milliseconds hysteresis, Drain drain)
    : idle_bytes_(idle_bytes), foreground_bytes_(foreground_bytes),
      hysteresis_(hysteresis), drain_(std::move(drain)) {
    if (!drain_ || foreground_bytes > idle_bytes || hysteresis.count() < 0 ||
        hysteresis > std::chrono::hours(24))
        throw std::invalid_argument("Invalid GPU arbitration policy");
}

Arbiter::Claim::~Claim() {
    const std::lock_guard lock(owner_.mutex_);
    if (--owner_.foreground_ == 0) {
        owner_.resume_ = Clock::now() + owner_.hysteresis_;
        owner_.changed_.notify_all();
    }
}

Arbiter& shared_device() {
    // The worker checks live device memory. The process gate limits background
    // work to one worker and requires it to drop its KV contexts on revocation.
    static Arbiter device(INT64_MAX, 0, std::chrono::milliseconds(50), [](auto) { return true; });
    return device;
}

void Arbiter::interrupt(Workload foreground) {
    if (foreground < Workload::Autoroute || foreground > Workload::InteractivePanZoom)
        throw std::invalid_argument("Expected a foreground GPU workload");
    std::unique_lock lock(mutex_);
    ++foreground_;
    auto source = interrupt_;
    lock.unlock();
    source.request_stop();
}

void Arbiter::drain() {
    std::unique_lock lock(mutex_);
    changed_.wait(lock, [&] { return !running_; });
    lock.unlock();
    const std::lock_guard serialize(drain_mutex_);
    if (!drain_(foreground_bytes_)) throw std::runtime_error("GPU budget could not be reclaimed");
}

std::shared_ptr<Arbiter::Claim> Arbiter::revoke(Workload foreground) {
    if (foreground < Workload::Autoroute || foreground > Workload::InteractivePanZoom)
        throw std::invalid_argument("Expected a foreground GPU workload");
    auto claim = std::unique_ptr<Claim>(new Claim(*this));
    interrupt(foreground);
    return claim;
}

Arbiter::Claim Arbiter::claim(Workload foreground) {
    interrupt(foreground);
    try {
        drain();
    } catch (...) {
        Claim release(*this);
        throw;
    }
    return Claim(*this);
}

Admission Arbiter::admission(Workload ai, Clock::time_point now) const {
    if (ai != Workload::AiBackgroundPrewarm && ai != Workload::AiInteractiveQuery)
        throw std::invalid_argument("Expected an AI workload");
    const std::lock_guard lock(mutex_);
    const bool busy = foreground_ || now < resume_;
    return {busy && ai == Workload::AiBackgroundPrewarm, busy ? foreground_bytes_ : idle_bytes_};
}

std::future<bool> Arbiter::project_open(ai_kv_offload::Slot0Manager& slot, ai_kv_offload::KvPrefixKey key,
                                        std::uint64_t required_bytes, std::stop_token cancel) {
    return project_open([&slot, key = std::move(key), required_bytes](std::stop_token stop) {
        if (!slot.prewarm(key, stop)) return false;
        if (slot.telemetry().gpu_kv_bytes <= required_bytes) return true;
        slot.yield_gpu(0);
        return false;
    }, required_bytes, cancel);
}

std::future<bool> Arbiter::project_open(Warm warm, std::uint64_t required_bytes, std::stop_token cancel) {
    return std::async(std::launch::async, [this, warm = std::move(warm), required_bytes, cancel] {
        if (!required_bytes || required_bytes > idle_bytes_) return false;
        std::unique_lock lock(mutex_);
        while (changed_.wait(lock, cancel, [&] { return !foreground_ && !running_; })) {
            if (cancel.stop_requested()) return false;
            if (Clock::now() < resume_) {
                const auto deadline = resume_;
                changed_.wait_until(lock, cancel, deadline, [&] { return foreground_ != 0; });
                continue;
            }
            interrupt_ = std::stop_source{};
            auto source = interrupt_;
            running_ = true;
            lock.unlock();
            bool warmed = false;
            std::exception_ptr error;
            try {
                std::stop_callback stop(cancel, [&source] { source.request_stop(); });
                warmed = warm(source.get_token());
            } catch (...) {
                error = std::current_exception();
            }
            lock.lock();
            running_ = false;
            changed_.notify_all();
            if (error) std::rethrow_exception(error);
            if (!foreground_ && !source.stop_requested()) return warmed;
        }
        return false;
    });
}

double SpeculativeStats::acceptance_rate() const {
    return drafted ? static_cast<double>(accepted) / static_cast<double>(drafted) : 0;
}

bool DraftVerify::check_parity(std::span<const Token> actual, std::span<const Token> standalone) {
    const auto [a, b] = std::mismatch(actual.begin(), actual.end(), standalone.begin(), standalone.end());
    if (a == actual.end() && b == standalone.end()) return true;
    if (enabled()) stats_.divergence = static_cast<std::size_t>(a - actual.begin());
    return false;
}

Tokens DraftVerify::decode(const Decoders& model, Token pending, std::size_t limit, unsigned width,
                           std::optional<std::span<const Token>> standalone) {
    const bool speculate = enabled() && width;
    if (width > 16 || !model.verify || !model.end || (speculate && (!model.draft || !model.trim)) ||
        (standalone && standalone->size() > limit))
        throw std::invalid_argument("Invalid speculative decoder");
    stats_.drafted = stats_.accepted = 0;
    Tokens output;
    auto fallback = [&] {
        if (model.emit)
            for (auto token : standalone->subspan(output.size())) model.emit(token);
        return Tokens(standalone->begin(), standalone->end());
    };
    while (output.size() < limit) {
        Tokens inputs{pending}, proposals;
        if (speculate) {
            const auto count = std::min<std::size_t>(width, limit - output.size());
            for (std::size_t i = 0; i < count; ++i) {
                proposals.push_back(model.draft(inputs.back()));
                ++stats_.drafted;
                if (model.end(proposals.back())) break;
                if (i + 1 < count) inputs.push_back(proposals.back());
            }
        }
        const auto verified = model.verify(inputs);
        if (verified.size() != inputs.size()) throw std::runtime_error("Incomplete Pro batch");
        std::size_t used = 0;
        bool done = false;
        for (auto token : verified) {
            if (standalone && (output.size() == standalone->size() || (*standalone)[output.size()] != token)) {
                if (enabled()) stats_.divergence = output.size();
                return fallback();
            }
            const bool match = speculate && token == proposals[used];
            if (match) ++stats_.accepted;
            ++used;
            output.push_back(token);
            if (model.emit) model.emit(token);
            pending = token;
            done = model.end(token);
            if (done || !match) break;
        }
        if (used < inputs.size() && !model.trim(inputs.size() - used))
            throw std::runtime_error("Speculative rollback failed");
        if (done) break;
    }
    if (standalone && !check_parity(output, *standalone)) return fallback();
    return output;
}

} // namespace kr::ai_gpu
