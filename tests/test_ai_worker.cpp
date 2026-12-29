// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#include "kr/ai_worker_client.hpp"
#include "kr/input_sha256.hpp"
#include "kr/dsn_reader.hpp"
#include "kr/engine_activity.hpp"
#include "kr/router.hpp"
#include "kr/ses_writer.hpp"
#include "fixtures.hpp"

#include <catch2/catch_test_macros.hpp>
#include <fstream>
#include <future>
#include <random>
#include <sstream>
#ifdef __linux__
#include <csignal>
#include <sys/wait.h>
#endif

namespace {

using namespace kr::ai;
using namespace std::chrono_literals;
namespace fs = std::filesystem;

const Scope scope{std::string(64, 'a'), std::string(64, 'b')};
constexpr auto words = R"({"version":1,"license":"MIT","words":["selection","alone","inspect","selected","pins",".","review"]})";
constexpr auto model = R"({"version":1,"license":"MIT","trigrams":[[0,1,6,1],[0,1,2,1],[1,2,3,1],[2,3,4,1],[3,4,5,1]]})";

Artifact approve(const fs::path& path) {
    std::ifstream input(path, std::ios::binary);
    REQUIRE(input.good());
    return {path, kr::input_sha256(std::string(std::istreambuf_iterator<char>(input), {}))};
}

struct Files {
    fs::path root = fs::temp_directory_path() / ("hr ai " + std::to_string(std::random_device{}()));
    Project project{root / "A", scope, true};
    Manifest manifest;
    Files() {
        REQUIRE(fs::create_directories(project.directory));
        std::ofstream(root / "model") << model;
        std::ofstream(root / "words") << words;
        manifest = {approve(KR_AI_WORKER), approve(root / "model"), approve(root / "words")};
    }
    ~Files() {
        std::error_code error;
        fs::remove_all(root, error);
    }
};

TEST_CASE("Offline worker frames bind one task to one project revision", "[ai_worker]") {
    Frame load{Kind::request, Grant::load, 1, scope, pack_model(model, words)};
    Frame request{Kind::request, Grant::selection, 2, scope, {}};
    CHECK(decode(encode(load)) == load);
    CHECK(decode(encode(request)) == request);
    CHECK_THROWS(pack_model("", words));
    CHECK_THROWS(pack_model(model, std::string(max_artifact + 1, 'x')));
    CHECK_THROWS(decode(""));
    CHECK_THROWS(decode(std::string(1024 * 1024, 'x')));
    CHECK_THROWS(decode(encode(request) + "run"));
    CHECK_THROWS(decode(encode(load).substr(0, 146)));
    for (const auto index : {3, 4, 5, 14, 78}) {
        auto bytes = encode(request);
        bytes[index] = '?';
        CHECK_THROWS(decode(bytes));
    }
    Session session;
    CHECK_THROWS(session.accept(request));
    const auto ready = session.accept(load);
    CHECK(matches(load, decode(encode(ready))));
    CHECK_THROWS(session.accept(load));
    auto other = request;
    other.scope.project[2] = '1';
    CHECK_THROWS(session.accept(other));
    other = request;
    other.scope.revision[2] = '2';
    CHECK_THROWS(session.accept(other));
    auto reply = session.accept(request);
    CHECK(reply.body == "inspect selected pins");
    CHECK(matches(request, decode(encode(reply))));
    CHECK_THROWS(session.accept(request));
    CHECK_THROWS(session.accept(reply));
    CHECK_FALSE(matches(other, reply));
    reply.body = "edit";
    CHECK_THROWS(encode(reply));
    request.grant = Grant::divider_example;
    ++request.sequence;
    CHECK(session.accept(request).body == "unknown");
}

TEST_CASE("Offline worker checks the approved control data before use", "[ai_worker]") {
    for (const auto* bad : {"{}", "x", R"({"version":1,"license":"MIT","words":["a","a"]})",
                           R"({"version":1,"license":"MIT","words":["A"]})",
                           R"({"version":1,"license":"other","words":["a"]})"}) {
        Session session;
        CHECK_THROWS(session.accept({Kind::request, Grant::load, 1, scope, pack_model(model, bad)}));
    }
    for (const auto* rows : {"[]", "[[0,1,2]]", "[[1,1,1,0]]", "[[-1,0,1,1]]", "[[0,1,7,1]]"}) {
        const auto bad = std::string(R"({"version":1,"license":"MIT","trigrams":)") + rows + "}";
        Session session;
        CHECK_THROWS(session.accept({Kind::request, Grant::load, 1, scope, pack_model(bad, words)}));
    }
}

TEST_CASE("Offline worker is optional and reuses only a consented project", "[ai_worker]") {
    Files f;
    Client owner;
    auto& p = f.project;
    CHECK_FALSE(owner.predict(p, Grant::selection));
    p.consent = false;
    CHECK_FALSE(owner.open(p, f.manifest));
    p.consent = true;
    CHECK_FALSE(owner.open(p, f.manifest, 0ms));
    CHECK_FALSE(owner.open(p, f.manifest, 5001ms));
    REQUIRE(owner.open(p, f.manifest));
    const auto pid = owner.process_id();
    REQUIRE(pid != 0);
    Client duplicate;
    CHECK_FALSE(duplicate.open(p, f.manifest));
    auto other = p;
    other.scope.revision[0] = 'c';
    CHECK_FALSE(owner.predict(other, Grant::selection));
    CHECK_FALSE(owner.predict(p, Grant::load));
    CHECK_FALSE(owner.predict(p, Grant::selection, 5001ms));
    CHECK(owner.predict(p, Grant::selection) == "inspect selected pins");
    CHECK(owner.predict(p, Grant::selection_example) == "unknown");
    CHECK(owner.process_id() == pid);
    owner.close();
    CHECK(owner.process_id() == 0);
    CHECK(duplicate.open(p, f.manifest));
    auto corrupt = f.manifest;
    corrupt.executable.sha256 = std::string(64, '0');
    CHECK_FALSE(duplicate.open(p, corrupt));
    CHECK(duplicate.process_id() == 0);
    corrupt = f.manifest;
    corrupt.tokenizer.path = "//server/share/words";
    CHECK_FALSE(owner.open(p, corrupt));
    p.directory = f.root;
    CHECK_FALSE(owner.open(p, f.manifest));
}

TEST_CASE("Offline worker failure preserves inspector evidence and CPU sessions", "[ai_worker][golden]") {
    using namespace kr::activity;
    Files f;
    Client owner;
    Inspector ui;
    const Selection selected{34, scope.revision, Subject::net, "GND", Field::vias};
    REQUIRE_FALSE(ui.query(selected, 34, ".").empty());
    REQUIRE(ui.accept(selected, R"({"schema":"hyperroute-design-query","schema_version":1,)"
                      R"("operation":"read_pcb","status":"ok","input_manifest_sha256":")" + scope.revision +
                      R"(","mode":"net","resolved_from":"GND","net":"GND","via_count":0})"));
    const auto route = [] {
        auto board = kr::read_dsn(krtest::make_dsn(krtest::reverse_conflict_board(4000)));
        kr::RouterOptions options;
        options.grid_um = 50;
        options.max_iterations = 2;
        options.repair_rounds = 0;
        options.threads = 1;
        const auto result = kr::route_board(board, options);
        std::ostringstream output;
        kr::write_ses(output, board, result, "golden", "golden.dsn");
        return output.str();
    };
    const auto before = route();
    REQUIRE_FALSE(before.empty());
    REQUIRE(owner.open(f.project, f.manifest));
    CHECK(route() == before);
    auto corrupt = f.manifest;
    corrupt.model.sha256.assign(64, '0');
    CHECK_FALSE(owner.open(f.project, corrupt));
    CHECK_FALSE(owner.predict(f.project, Grant::divider));
    CHECK(ui.answer(selected) == "net=GND\nvia_count=0");
    CHECK(route() == before);
}

#ifdef __linux__
TEST_CASE("Offline worker stops on a partial reply and releases its slot", "[ai_worker]") {
    Files f;
    Client owner;
    auto hostile = f.manifest;
    hostile.executable = approve(KR_AI_FIXTURE);
    auto large = hostile;
    std::ofstream(f.root / "large") << std::string(max_artifact, ' ');
    large.model = approve(f.root / "large");
    CHECK_FALSE(owner.open(f.project, large, 100ms));
    CHECK(owner.process_id() == 0);
    for (auto grant : {Grant::divider, Grant::divider_example, Grant::selection_example}) {
        REQUIRE(owner.open(f.project, hostile));
        CHECK_FALSE(owner.predict(f.project, grant));
        CHECK(owner.process_id() == 0);
    }
    REQUIRE(owner.open(f.project, hostile));
    CHECK_FALSE(owner.predict(f.project, Grant::selection, 50ms));
    CHECK(owner.process_id() == 0);
    for (bool change : {false, true}) {
        REQUIRE(owner.open(f.project, hostile));
        const auto pid = static_cast<pid_t>(owner.process_id());
        auto pending = std::async(std::launch::async, [&] { return owner.predict(f.project, Grant::selection); });
        int status = 0;
        REQUIRE(waitpid(pid, &status, WUNTRACED) == pid);
        REQUIRE(WIFSTOPPED(status));
        CHECK_FALSE(owner.predict(f.project, Grant::divider));
        if (change) {
            auto next = f.project;
            next.directory = f.root / "B";
            fs::create_directory(next.directory);
            next.scope.project[0] = 'c';
            REQUIRE(owner.open(next, f.manifest));
            CHECK_FALSE(owner.predict(f.project, Grant::selection));
            CHECK(owner.predict(next, Grant::selection) == "inspect selected pins");
        } else {
            owner.close();
        }
        CHECK_FALSE(pending.get());
        CHECK(waitpid(pid, &status, WNOHANG) == -1);
        CHECK(errno == ECHILD);
    }
    REQUIRE(owner.open(f.project, f.manifest));
    REQUIRE(kill(static_cast<pid_t>(owner.process_id()), SIGKILL) == 0);
    CHECK_FALSE(owner.predict(f.project, Grant::selection));
    CHECK(owner.process_id() == 0);
    REQUIRE(owner.open(f.project, f.manifest));
    CHECK(owner.predict(f.project, Grant::selection) == "inspect selected pins");
}
#endif

}  // namespace
