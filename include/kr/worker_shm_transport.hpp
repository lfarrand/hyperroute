// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#pragma once

#include "kr/worker_protocol.hpp"

#include <memory>
#include <span>

namespace kr::worker {

// Private to two supervised, same-user processes on one host. Exchange these
// capabilities only over an inherited pipe, after negotiating shared memory.
// Never log a descriptor. Each has one receiver. Keep the owner alive until
// the receiver acknowledges attachment. Pipe EOF still ends the session.
class ShmSegment {
public:
    static constexpr std::size_t max_bytes = 256U << 20;
    explicit ShmSegment(std::size_t bytes);
    ~ShmSegment();
    ShmSegment(ShmSegment&&) noexcept;
    ShmSegment& operator=(ShmSegment&&) noexcept;

    std::string_view token() const;
    std::span<const char> bytes() const;

private:
    friend class ShmSnapshotSlot;
    friend class ShmRingChannel;
    struct Mapping;
    std::unique_ptr<Mapping> map_;
    ShmSegment(std::string_view token, std::size_t bytes, bool read_only);
    char* writable() const;
    void seal();
};

// One publication per mapping. The descriptor binds the expected digest
// independently of the header. A verified view borrows the slot's lifetime.
class ShmSnapshotSlot {
public:
    static constexpr std::size_t max_payload = ShmSegment::max_bytes - 96;
    ShmSnapshotSlot(Id snapshot_id, std::string_view bytes);
    explicit ShmSnapshotSlot(std::string_view descriptor);
    std::string_view descriptor() const { return descriptor_; }
    Id snapshot_id() const;
    std::string_view verified_bytes() const;

private:
    std::string descriptor_;
    ShmSegment segment_;
};

// One channel per direction. Capacity includes the four-byte frame prefix
// and must be a power of two. False/nullopt mean full/empty. Invalid frames
// and corrupt state throw and invalidate the session. Never spin on full.
// Use the request channel for cancellation, with the same increasing IDs
// as the pipe. A delayed cancel cannot cancel a subsequent request.
class ShmRingChannel {
public:
    explicit ShmRingChannel(std::size_t capacity);
    explicit ShmRingChannel(std::string_view descriptor);
    std::string_view descriptor() const { return descriptor_; }
    bool try_push(std::string_view frame);
    std::optional<std::string> try_pop();
    void cancel(Id request);
    Id cancel_epoch() const;

private:
    struct Header;
    Header& header() const;
    std::string descriptor_;
    ShmSegment segment_;
};

}  // namespace kr::worker
