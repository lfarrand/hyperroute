// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2027 Lee Farrand
#pragma once

#include "kr/concurrent_lan_session.hpp"

#include <functional>

namespace kr::concurrent {

// Use a new authenticated channel for each request. The public ID selects
// the seat key. Only the encrypted message can change the session.
class Exchange {
public:
    using Lookup = std::function<Secret(const std::string&)>;
    using Handle = std::function<std::string(const std::string&, std::string_view)>;
    Exchange(const std::string& address, Lookup lookup, Handle handle);
    ~Exchange();
    std::uint16_t port() const;
    static std::string request(const std::string& address, std::uint16_t port,
                               const Secret& key, std::string_view message);
    static std::string id(const Secret& key);

private:
    struct State;
    std::unique_ptr<State> state_;
};
}  // namespace kr::concurrent
