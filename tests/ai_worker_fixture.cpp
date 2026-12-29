// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
// An approved test peer. Stop after a partial reply or send a stale response.
#include "kr/ai_worker_protocol.hpp"
#include "kr/worker_frame.hpp"

#include <array>
#include <csignal>
#include <iostream>
#include <sys/prctl.h>
#include <unistd.h>

int main() {
    using namespace kr::ai;
    if (prctl(PR_SET_PDEATHSIG, SIGKILL)) return 1;
    // Leave a large load in the request pipe to exercise the write deadline.
    std::array<unsigned char, 4> header{};
    if (read(0, header.data(), header.size()) != 4) return 1;
    if (header[2] || header[3]) raise(SIGSTOP);
    std::string body(header[0] + 256U * header[1], '\0');
    if (!std::cin.read(body.data(), static_cast<std::streamsize>(body.size()))) return 1;
    const auto load = decode(body);
    kr::worker::write_frame(1, encode({Kind::reply, Grant::load, 1, load.scope, "ready"}));
    auto request = decode(kr::worker::read_frame(0).value());
    if (request.grant == Grant::selection) {
        if (write(1, "\x90\0\0\0HRA", 7) != 7) return 1;
        raise(SIGSTOP);
    } else {
        request.kind = Kind::reply;
        request.body = "unknown";
        if (request.grant == Grant::divider) ++request.sequence;
        if (request.grant == Grant::divider_example) request.scope.revision[0] = '0';
        if (request.grant == Grant::selection_example) request.scope.project[0] = '0';
        kr::worker::write_frame(1, encode(request));
    }
}
