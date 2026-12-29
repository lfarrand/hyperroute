// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#pragma once

#include "kr/ai_worker_protocol.hpp"

#include <chrono>
#include <filesystem>
#include <optional>

namespace kr::ai {

// Trusted host configuration. Never obtain approvals from a project.
struct Artifact {
    std::filesystem::path path;
    std::string sha256;
};
struct Manifest {
    Artifact executable, model, tokenizer;
};
struct Project {
    std::filesystem::path directory;
    Scope scope;
    bool consent = false;
    bool operator==(const Project&) const = default;
};

inline constexpr std::chrono::milliseconds max_timeout{5000};

// One owner per project. Calls are synchronous. A second request fails immediately.
// Call close on revocation or revision change. It interrupts a pending exchange.
// Reopen after a timeout, cancellation or failure. No request is replayed.
class Client {
public:
    Client();
    ~Client();
    Client(const Client&) = delete;
    Client& operator=(const Client&) = delete;

    bool open(const Project&, const Manifest&, std::chrono::milliseconds timeout = max_timeout);
    std::optional<std::string> predict(const Project&, Grant, std::chrono::milliseconds timeout = max_timeout);
    void close();
    std::uint64_t process_id() const;

private:
    struct Impl;
    std::unique_ptr<Impl> impl_;
};

}  // namespace kr::ai
