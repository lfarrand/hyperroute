// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#include <catch2/catch_test_macros.hpp>

#include "gui_runner.hpp"

#include <chrono>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <random>
#include <string>
#include <thread>

namespace {
namespace fs = std::filesystem;

struct Scratch {
    fs::path path = fs::temp_directory_path() / ("kr-mfg-" + std::to_string(std::random_device{}()));
    Scratch() { REQUIRE(fs::create_directory(path)); }
    ~Scratch() {
        std::error_code ec;
        fs::remove_all(path, ec);
    }
};

std::string bytes(const fs::path& path) {
    std::ifstream stream(path, std::ios::binary);
    REQUIRE(stream.good());
    return {std::istreambuf_iterator<char>(stream), std::istreambuf_iterator<char>()};
}

void run_package(const std::string& action, const fs::path& file, int expected = 0) {
    kr::GuiProcessRunner runner;
    REQUIRE(runner.start(KR_RUNNER_PYTHON, {KR_SOURCE_DIR "/tools/verify_mfg_package.py", action,
                         KR_SOURCE_DIR "/tests/fixtures/mfg-mixed.kicad_pcb", kr::gui_path_text(file)}));
    const auto limit = std::chrono::steady_clock::now() + std::chrono::seconds(60);
    while (runner.is_running() && std::chrono::steady_clock::now() < limit)
        std::this_thread::sleep_for(std::chrono::milliseconds(10));
    const auto result = runner.snapshot();
    REQUIRE(result.status == kr::GuiRunStatus::Finished);
    REQUIRE_FALSE(result.lines.empty());
    INFO(result.lines.back());
    REQUIRE(result.exit_code == expected);
    CHECK(result.lines.back().find(expected ? "ipc2581.feature_lost" : "Board and package agree") != std::string::npos);
}
}  // namespace

TEST_CASE("Export mixed board twice and verify the saved IPC and ODB files", "[mfg-package]") {
    Scratch tmp;
    for (const std::string ext : {".xml", ".zip"}) {
        auto a = tmp.path / ("first" + ext);
        auto b = tmp.path / ("second" + ext);
        run_package("export", a);
        run_package("export", b);
        run_package("verify", a);
        CHECK(bytes(a) == bytes(b));
    }
}

TEST_CASE("Reject a lost IPC drill and a missing ODB layer", "[mfg-package]") {
    Scratch tmp;
    const auto xml = tmp.path / "board.xml";
    run_package("export", xml);
    auto text = bytes(xml);
    const auto hole = text.find("<Hole ");
    const auto end = text.find("/>", hole);
    REQUIRE(hole != std::string::npos);
    REQUIRE(end != std::string::npos);
    text.erase(hole, end + 2 - hole);
    std::ofstream(xml, std::ios::binary) << text;
    run_package("verify", xml, 1);

    const auto job = tmp.path / "job";
    run_package("export", job);
    REQUIRE(fs::remove(job / "steps/pcb/layers/in1.cu/features"));
    run_package("verify", job, 1);
}
