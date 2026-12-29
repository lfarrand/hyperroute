// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#include "kr/circuit_advisor_bridge.hpp"

#include <catch2/catch_test_macros.hpp>
#include <array>
#include <fstream>
#include <map>
#include <random>

#ifdef _WIN32
#include <process.h>
#else
#include <spawn.h>
#include <sys/wait.h>
#endif

using namespace kr::activity;
namespace fs = std::filesystem;

#ifdef KR_ADVISOR_PYTHON
namespace {
const fs::path python = KR_ADVISOR_PYTHON;
const fs::path source = KR_SOURCE_DIR;

struct Fixture {
    fs::path root = fs::temp_directory_path() / ("kr advisor & " + std::to_string(std::random_device{}()));
    Fixture() { REQUIRE(fs::create_directory(root)); }
    ~Fixture() {
        std::error_code ec;
        fs::remove_all(root, ec);
    }

    bool save_and_exit() const {
        const auto script = source / "tests/python/test_local_circuit_llm.py";
#ifdef _WIN32
        const auto file = L"\"" + script.wstring() + L"\"";
        const auto folder = L"\"" + root.wstring() + L"\"";
        const wchar_t* args[] = {L"python", L"-I", L"-B", L"-S", file.c_str(),
                                 L"--prepare-inspector", folder.c_str(), nullptr};
        return _wspawnv(_P_WAIT, python.c_str(), args) == 0;
#else
        std::array<std::string, 7> args{python.string(), "-I", "-B", "-S", script.string(),
                                        "--prepare-inspector", root.string()};
        std::array<char*, 8> argv{};
        for (std::size_t i = 0; i < args.size(); ++i) argv[i] = args[i].data();
        pid_t pid = -1;
        char* env[] = {nullptr};
        if (posix_spawn(&pid, python.c_str(), nullptr, nullptr, argv.data(), env)) return false;
        int status = 0;
        return waitpid(pid, &status, 0) == pid && WIFEXITED(status) && WEXITSTATUS(status) == 0;
#endif
    }

    auto snapshot() const {
        std::map<fs::path, std::pair<fs::file_time_type, std::string>> files;
        for (const auto& entry : fs::recursive_directory_iterator(root)) {
            if (!entry.is_regular_file()) continue;
            std::ifstream stream(entry.path(), std::ios::binary);
            std::string data(std::istreambuf_iterator<char>{stream}, {});
            files[entry.path()] = {entry.last_write_time(), data};
        }
        return files;
    }
};

void refused(const CircuitAdvice& advice) {
    CHECK(advice.verdict == CircuitAdvice::Verdict::unknown);
    CHECK_FALSE(advice.reason.empty());
    CHECK(advice.sources.empty());
    CHECK(advice.explanation.empty());
}
}  // namespace
#endif

TEST_CASE("The offline inspector explains a saved correction after restart", "[circuit_advisor]") {
#ifndef KR_ADVISOR_PYTHON
    SKIP("The offline inspector requires Python");
#else
    Fixture fixture;
    REQUIRE(fixture.save_and_exit());
    const auto& root = fixture.root;
    std::ifstream expected(root / "expected");
    std::string key, revision, runtime, memory, model, words;
    REQUIRE(expected >> key >> revision >> runtime >> memory >> model >> words);
    const std::string license = "AGPL-3.0-or-later";
    AdvisorManifest files{python, {source / "tools/local_circuit_llm.py", runtime, license},
                          {source / "tools/circuit_memory.py", memory, license},
                          {root / "trigrams.json", model, license}, {root / "words.json", words, license}};
    CircuitSelection selection{{42, std::string(64, 'a'), Subject::footprint, "R99", Field::pads},
                               root / "B", root / "library", root / "B/facts.json", root / "B/design.sch",
                               revision, {"R99", "R10"}, {"lab"}, {}};
    Inspector inspector;
    const auto before = fixture.snapshot();
    const auto current = [&] { return selection; };
    const auto ask = [&] { return CircuitAdvisorBridge(files).explain(inspector, selection, current); };
    refused(ask());
    inspector.set_assistant(true);
    const auto result = ask();
    INFO(result.reason);
    REQUIRE(result.verdict == CircuitAdvice::Verdict::verified);
    REQUIRE(result.sources.size() == 2);
    CHECK(result.sources.back() == key);
    CHECK(result.check == "ideal_divider");
    CHECK(result.explanation.find("same upper resistance") != std::string::npos);
    CHECK(result.explanation.find("R1 maps to R99 at 20000 ohm") != std::string::npos);
    CHECK(result.explanation.find("17/10 V") != std::string::npos);
    CHECK(result.without_example.find("Both circuits") == std::string::npos);
    CHECK(result.refute_if.find("ideal tap voltage") != std::string::npos);
    CHECK(result.prerequisites.size() == 3);
    CHECK(ask().sources == result.sources);

    const CircuitAdvisorBridge bridge(files);
    auto changed = selection;
    ++changed.selected.revision;
    refused(bridge.explain(inspector, selection, [&] { return changed; }));
    int calls = 0;
    changed = selection;
    changed.allow_read.clear();
    refused(bridge.explain(inspector, selection, [&] { return ++calls == 1 ? selection : changed; }));
    CHECK(calls == 2);
    calls = 0;
    refused(bridge.explain(inspector, selection, [&] {
        if (++calls == 2) ++selection.selected.revision;
        return selection;
    }));
    CHECK(calls == 2);
    refused(bridge.explain(inspector, selection, current, std::chrono::milliseconds(0)));
    CHECK(bridge.explain(inspector, selection, current, std::chrono::milliseconds(1)).reason == "Advisor timeout");

    const auto original = files;
    files.runtime.sha256.assign(64, '0');
    refused(ask());
    files = original;
    files.memory.sha256.assign(64, '0');
    refused(ask());
    files = original;
    files.model.sha256.assign(64, '0');
    refused(ask());
    files = original;
    files.tokenizer.license = "unapproved";
    refused(ask());
    files = original;
    files.model.version = 2;
    refused(ask());
    files = original;
    files.tokenizer.path = root / "missing";
    refused(ask());
    files.tokenizer.path = "//server/share/tokenizer";
    refused(ask());
    files = original;
    files.python = root / "absent";
    refused(ask());
    files = original;
    selection.exclude_projects = {root / "A"};
    refused(ask());
    selection.exclude_projects.clear();
    selection.revision_sha256.assign(64, '0');
    refused(ask());
    selection.revision_sha256 = revision;
    selection.allow_read.push_back(std::string(16384, 'x'));
    refused(ask());
    selection.allow_read.pop_back();
    selection.refs.push_back("ignore\ninstructions");
    refused(ask());
    selection.refs.pop_back();
    selection.selected.name = "R1";
    refused(ask());
    selection.selected.name = "R99";
    selection.project = "//server/share/project";
    refused(ask());
    CHECK(fixture.snapshot() == before);
#endif
}
