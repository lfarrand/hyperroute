// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#pragma once

#include <catch2/catch_test_macros.hpp>

#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <string>

#ifdef _WIN32
#ifndef NOMINMAX
#define NOMINMAX
#endif
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>
#ifdef near
#undef near
#endif
#ifdef far
#undef far
#endif
#endif

namespace krtest {
namespace fs = std::filesystem;

inline int run_cmd_quiet(const std::string& cmd) {
#ifdef _WIN32
    STARTUPINFOA si{};
    si.cb = sizeof(si);
    PROCESS_INFORMATION pi{};
    std::string mutable_cmd = cmd;
    if (!CreateProcessA(nullptr, mutable_cmd.data(), nullptr, nullptr, FALSE, CREATE_NO_WINDOW, nullptr, nullptr, &si,
                        &pi)) {
        return -1;
    }
    WaitForSingleObject(pi.hProcess, INFINITE);
    DWORD code = 1;
    GetExitCodeProcess(pi.hProcess, &code);
    CloseHandle(pi.hProcess);
    CloseHandle(pi.hThread);
    return static_cast<int>(code);
#else
    return std::system(cmd.c_str());
#endif
}

inline std::string find_kicad_cli() {
    const char* cands[] = {
#ifdef _WIN32
        "C:/Program Files/KiCad/10.0/bin/kicad-cli.exe",
#else
#ifdef __APPLE__
        "/Applications/KiCad/KiCad.app/Contents/MacOS/kicad-cli",
#endif
        "/usr/bin/kicad-cli",
        "/usr/local/bin/kicad-cli",
#endif
    };
    for (const char* p : cands) {
        std::error_code ec;
        if (fs::exists(p, ec)) return p;
    }
    return {};
}

inline bool require_live_kicad() {
#ifdef _WIN32
    char buf[16]{};
    const DWORD n = GetEnvironmentVariableA("KR_REQUIRE_LIVE", buf, static_cast<DWORD>(sizeof(buf)));
    return n > 0 && buf[0] == '1';
#else
    const char* v = std::getenv("KR_REQUIRE_LIVE");
    return v != nullptr && v[0] == '1';
#endif
}

inline void check_kicad_drc_file(const fs::path& pcb_path, bool refill_all) {
    const std::string kicad_cli = find_kicad_cli();
    if (kicad_cli.empty()) {
        if (require_live_kicad()) {
            FAIL("KR_REQUIRE_LIVE=1 but kicad-cli was not found");
        }
    } else {
        const fs::path drc_json = pcb_path.string() + ".drc.json";
        const std::string cmd =
            "\"" + kicad_cli + "\" pcb drc --all-track-errors " +
            (refill_all ? "--refill-zones --severity-all " : "--severity-error ") + "--format json --output \"" +
            drc_json.string() + "\" \"" + pcb_path.string() + "\"";
        const int rc = run_cmd_quiet(cmd);
        CHECK(rc == 0);
        std::ifstream input(drc_json);
        REQUIRE(input.good());
        const std::string drc{std::istreambuf_iterator<char>(input), std::istreambuf_iterator<char>()};
        INFO(drc);
        CHECK(drc.find("\"violations\": []") != std::string::npos);
        CHECK(drc.find("\"unconnected_items\": []") != std::string::npos);
    }
}

inline void check_kicad_drc(const fs::path& pcb_path) { check_kicad_drc_file(pcb_path, false); }

inline void check_kicad_drc(const std::string& name, const std::string& pcb, bool refill_all = false) {
    const auto file = fs::temp_directory_path() / (name + ".kicad_pcb");
    std::ofstream out(file);
    out << pcb;
    out.close();
    REQUIRE(out.good());
    check_kicad_drc_file(file, refill_all);
    fs::remove(file.string() + ".drc.json");
    fs::remove(file);
}

}  // namespace krtest
