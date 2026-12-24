// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
// A test executable for the export process. No KiCad installation is needed.
#ifdef KR_SCENE_DECOY
int main() { return 73; }
#else

#include <filesystem>
#include <fstream>
#include <iostream>

#ifndef _WIN32
#include <netinet/in.h>
#include <sys/socket.h>
#endif

#ifdef _WIN32
int wmain(int argc, wchar_t** argv) {
#else
int main(int argc, char** argv) {
#endif
    namespace fs = std::filesystem;
    const auto folder = fs::path(argv[0]).parent_path();
    if (argc < 8 || fs::path(argv[argc - 3]) != "-o") return 11;
    bool omit_dnp = false;
    for (int i = 1; i < argc; ++i) {
        if (fs::path(argv[i]) == "--no-dnp") omit_dnp = true;
        if (fs::path(argv[i]) == "--define-var" && i + 1 < argc)
            std::ofstream(folder / "project-var") << fs::path(argv[i + 1]).string();
    }
    if (!omit_dnp) return 12;
    const fs::path board(argv[argc - 1]);
#ifndef _WIN32
    if ((fs::status(board.parent_path()).permissions() & (fs::perms::group_all | fs::perms::others_all)) !=
        fs::perms::none) return 13;
    // Do not assume a particular descriptor number for the server.
    unsigned short port = 0;
    std::ifstream(folder / "port") >> port;
    for (int fd = 3; fd < 1024; ++fd) {
        sockaddr_in addr{};
        socklen_t len = sizeof(addr);
        if (getsockname(fd, reinterpret_cast<sockaddr*>(&addr), &len) == 0 &&
            addr.sin_family == AF_INET && ntohs(addr.sin_port) == port) return 14;
    }
#endif
    fs::copy_file(board, folder / "exported");
    fs::copy_file(folder / "mesh", fs::path(argv[argc - 2]));
    std::cerr << "No model for filename \033[31m/private/part.step\033[0m\n";
    return 2;
}
#endif
