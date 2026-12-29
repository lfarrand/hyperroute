// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#include <catch2/catch_test_macros.hpp>

#include <filesystem>
#include <fstream>
#include <limits>
#include <random>
#include <sstream>
#include <stdexcept>

#include "kr/job_spec.hpp"
#include "fixtures.hpp"
#include "strict_json.hpp"

namespace {
namespace fs = std::filesystem;
using namespace kr;

struct Files {
    fs::path dir = fs::temp_directory_path() / ("kr-job-test-" + std::to_string(std::random_device{}()));
    Files() { REQUIRE(fs::create_directory(dir)); }
    ~Files() {
        std::error_code ec;
        fs::remove_all(dir, ec);
    }

    std::string request(const std::string& bytes) const {
        const auto path = dir / "job.json";
        std::ofstream file(path, std::ios::binary);
        file << bytes;
        file.close();
        REQUIRE(file.good());
        return path.string();
    }
};

std::int64_t expansions(const fs::path& file) {
    detail::JsonValue report;
    std::string error;
    const auto bytes = read_job_file(file);
    REQUIRE(detail::StrictJsonParser(bytes).parse(report, error));
    return report.obj_val.at("expansions").int_val;
}

TEST_CASE("Job requests preserve argument boundaries and Unicode escapes", "[job_spec]") {
    const auto job = parse_job_request(R"({"schema":"kr.job.v1","v":1,"revision":0,"document_id":"doc",
        "request_id":"a","working_dir":"a b","result_path":"result.json","args":["","\\\"\n","\ud83d\ude80"]})");
    CHECK(job.args == std::vector<std::string>{"", "\\\"\n", "\xf0\x9f\x9a\x80"});
    const auto json = serialize_job_request(job);
    CHECK(parse_job_request(json) == job);
    CHECK(serialize_job_request(parse_job_request(json)) == json);
    CHECK(parse_job_request(serialize_job_request({})) == JobRequest{});
    const auto exact = json + std::string(kMaxJobBytes - json.size(), ' ');
    CHECK(parse_job_request(exact) == job);
    CHECK_THROWS_AS(parse_job_request(exact + " "), std::invalid_argument);
}

TEST_CASE("Job requests reject invalid JSON, schemas, arguments and paths", "[job_spec]") {
    for (const auto* bad : {
        "", "[]", "{", R"({"v":1,"args":[]})", R"({"schema":"kr.job.v1","args":[]})",
        R"({"schema":"kr.job.v2","v":1,"args":[]})", R"({"schema":"kr.job.v1","v":2,"args":[]})",
        R"({"schema":"kr.job.v1","v":1.0,"args":[]})", R"({"schema":"kr.job.v1","v":1})",
        R"({"schema":"kr.job.v1","v":1,"args":[],"args":[]})", R"({"schema":"kr.job.v1","v":1,"args":{}})",
        R"({"schema":"kr.job.v1","v":1,"args":[1]})", R"({"schema":"kr.job.v1","v":1,"args":["\u0000"]})",
        R"({"schema":"kr.job.v1","v":1,"args":["--help","--job\u002dfile"]})",
        R"({"schema":"kr.job.v1","v":1,"args":[],"extra":false})",
        R"({"schema":"kr.job.v1","v":1,"args":[],"result_path":""})",
        R"({"schema":"kr.job.v1","v":1,"args":[],"revision":-1})",
        R"({"schema":"kr.job.v1","v":1,"args":[],"request_id":null})"}) {
        CAPTURE(bad);
        CHECK_THROWS_AS(parse_job_request(bad), std::invalid_argument);
    }
    JobRequest job;
    for (const auto& bad : std::vector<std::string>{"\xc1", "\xe2", "\xe2XY", "\xed\xa0\x80", "\xf4\x90\x80\x80",
                                                   "\xe0\x80\x80", std::string("a\0b", 3)}) {
        job.args = {bad};
        CHECK_THROWS_AS(serialize_job_request(job), std::invalid_argument);
        CHECK_THROWS_AS(parse_job_request("{\"schema\":\"kr.job.v1\",\"v\":1,\"args\":[\"" + bad + "\"]}"),
                        std::invalid_argument);
    }
    job.args = {std::string(kMaxJobBytes, 'x')};
    CHECK_THROWS_AS(serialize_job_request(job), std::invalid_argument);
    job.v = 2;
    CHECK_THROWS_AS(serialize_job_request(job), std::invalid_argument);
}

TEST_CASE("Job results check status against every CLI exit code", "[job_spec]") {
    JobResult result;
    result.request_id = "request";
    result.revision = 9007199254740993LL;
    result.summary = "two\nlines";
    result.error = "quoted \"path\"";
    result.artifacts = {{"session", "a b.ses"}, {"report", "r.json"}};
    result.elapsed_ms = -0.0;
    CHECK(serialize_job_result(result).find("\"elapsed_ms\":0,") != std::string::npos);
    result.elapsed_ms = 1.234567890123;
    for (int code : {kExitOk, kExitPartial, kExitDrcFailed, kExitError, kExitSimulationFailed, kExitUsage}) {
        result.exit_code = code;
        result.status = job_status(code);
        const auto json = serialize_job_result(result);
        CHECK(parse_job_result(json) == result);
        CHECK(serialize_job_result(parse_job_result(json)) == json);
    }
    result.status = JobStatus::Cancelled;
    CHECK_THROWS_AS(serialize_job_result(result), std::invalid_argument);
    result.exit_code = kExitPartial;
    CHECK(parse_job_result(serialize_job_result(result)) == result);
    result.elapsed_ms = std::numeric_limits<double>::infinity();
    CHECK_THROWS_AS(serialize_job_result(result), std::invalid_argument);
    for (const auto* invalid : {
        R"("exit_code":0,"status":"partial")", R"("exit_code":0,"status":"ok","extra":1)",
        R"("exit_code":9,"status":"error")", R"("exit_code":4294967296,"status":"ok")",
        R"("exit_code":0,"status":"ok","summary":"\u0000")"}) {
        const auto bytes = std::string(R"({"schema":"kr.job-result.v1","v":1,"elapsed_ms":0,"artifacts":{},)") +
                           invalid + "}";
        CHECK_THROWS_AS(parse_job_result(bytes), std::invalid_argument);
    }
}

TEST_CASE("Job file and ordinary arguments produce identical sessions and expansion counts", "[job_spec]") {
    Files files;
    const auto session = files.dir / "route.ses";
    const auto report = files.dir / "route.json";
    const auto fixture = fs::path(KR_SOURCE_DIR) / "tests/fixtures/bypass/alternate.dsn";
    JobRequest job;
    job.args = {"--input", fixture.string(), "--output", session.string(), "--report", report.string(),
                "--threads", "1"};
    job.request_id = "route-1";
    job.revision = 42;
    job.working_dir = files.dir.string();
    job.result_path = "result.json";
    std::ostringstream out, err;
    const auto direct = run_cli(job.args, out, err);
    INFO(err.str());
    REQUIRE(direct == kExitOk);
    const auto bytes = read_job_file(session);
    const auto count = expansions(report);
    REQUIRE(count > 0);
    REQUIRE(fs::remove(session));
    REQUIRE(fs::remove(report));
    const auto cwd = fs::current_path();
    const auto code = run_cli({"--job-file", files.request(serialize_job_request(job))}, out, err);
    INFO(err.str());
    REQUIRE(fs::current_path() == cwd);
    REQUIRE(code == direct);
    CHECK(read_job_file(session) == bytes);
    CHECK(expansions(report) == count);
    const auto result = parse_job_result(read_job_file(files.dir / "result.json"));
    CHECK(result.exit_code == code);
    CHECK(result.status == JobStatus::Ok);
    CHECK(result.request_id == job.request_id);
    CHECK(result.revision == job.revision);
    CHECK(result.elapsed_ms >= 0);
    CHECK(result.artifacts.at("session") == session.string());
    CHECK(result.artifacts.at("report") == report.string());
}

TEST_CASE("A job lists only the outputs that the route publishes", "[job_spec]") {
    Files files;
    krtest::BoardSpec spec;
    spec.comps = {{"TP1", "A1", 2000, 3000}, {"TP1", "A2", 18000, 3000}};
    spec.nets = {{"A", {"A1-1", "A2-1"}}};
    std::ofstream(files.dir / "test.dsn") << krtest::make_dsn(spec);
    std::ofstream(files.dir / "test.kicad_pcb") << R"pcb((kicad_pcb (version 20260206) (generator "pcbnew")
      (general (thickness 1.6)) (layers (0 "F.Cu" signal) (2 "B.Cu" signal) (25 "Edge.Cuts" user))
      (gr_rect (start 0 -10) (end 20 0) (stroke (width 0.1) (type solid)) (layer "Edge.Cuts"))
      (footprint "T:TP" (layer "F.Cu") (at 2 -3) (property "Reference" "A1" (at 0 0) (layer "F.SilkS"))
        (pad "1" thru_hole circle (at 0 0) (size 1.6 1.6) (drill 0.8) (layers "*.Cu") (net "A")))
      (footprint "T:TP" (layer "F.Cu") (at 18 -3) (property "Reference" "A2" (at 0 0) (layer "F.SilkS"))
        (pad "1" thru_hole circle (at 0 0) (size 1.6 1.6) (drill 0.8) (layers "*.Cu") (net "A")))))pcb";
    JobRequest job;
    job.working_dir = files.dir.string();
    job.result_path = "result.json";
    job.args = {"--input", "test.dsn", "--output", "out.ses", "--pcb-in", "test.kicad_pcb",
                "--pcb-out", "out.kicad_pcb", "--report", "route.json"};
    bool cancelled = false;
    SECTION("ordinary output") {}
    SECTION("verified output") { job.args.push_back("--require-complete"); }
    SECTION("cancelled output") {
        cancelled = true;
        std::ofstream(files.dir / "cancel") << "stop";
        std::ofstream(files.dir / "out.ses") << "old";
        job.args.insert(job.args.end(), {"--require-complete", "--cancel-file", "cancel"});
    }
    std::ostringstream out, err;
    const auto code = run_cli({"--job-file", files.request(serialize_job_request(job))}, out, err);
    INFO(err.str());
    REQUIRE(code == (cancelled ? kExitPartial : kExitOk));
    const auto result = parse_job_result(read_job_file(files.dir / *job.result_path));
    CHECK(result.artifacts.at("report") == "route.json");
    if (cancelled) {
        CHECK(result.status == JobStatus::Cancelled);
        CHECK(result.artifacts.size() == 1);
        CHECK(read_job_file(files.dir / "out.ses") == "old");
    } else {
        CHECK(result.artifacts.at("session") == "out.ses");
        CHECK(result.artifacts.at("pcb_out") == "out.kicad_pcb");
    }
}

TEST_CASE("Job dispatch rejects mixed options, recursion and invalid files", "[job_spec]") {
    Files files;
    std::ostringstream out, err;
    const auto path = files.request(R"({"schema":"kr.job.v1","v":1,"args":["--job-file","loop"]})");
    for (const auto& args : std::vector<std::vector<std::string>>{
        {"--job-file"}, {"--job-file", path}, {"--help", "--job-file", path},
        {"--job-file", path, "--version"}, {"--job-file", (files.dir / "missing").string()}}) {
        CHECK(run_cli(args, out, err) == kExitUsage);
    }
    CHECK(run_cli({"--job-file", files.request(std::string(kMaxJobBytes + 1, ' '))}, out, err) == kExitUsage);
    CHECK(out.str().empty());
    JobRequest job;
    job.args = {"--version"};
    const auto run = [&] { return run_cli({"--job-file", files.request(serialize_job_request(job))}, out, err); };
    CHECK(run() == kExitOk);
    CHECK_FALSE(out.str().empty());
    job.working_dir = files.dir.string();
    job.args = {"--unknown-job-option"};
    job.result_path = "failed.json";
    CHECK(run() == kExitUsage);
    CHECK(parse_job_result(read_job_file(files.dir / *job.result_path)).status == JobStatus::UsageError);
    job.args = {"--version"};
    CHECK(run() == kExitUsage);
    CHECK(parse_job_result(read_job_file(files.dir / *job.result_path)).status == JobStatus::UsageError);
    job.result_path = "absent/result.json";
    CHECK(run() == kExitError);
    job.working_dir = (files.dir / "absent").string();
    CHECK(run() == kExitError);
    job.working_dir = files.dir.string();
    job.result_path = "output.ses";
    job.args = {"--input", KR_SOURCE_DIR "/tests/fixtures/bypass/alternate.dsn", "--output", "output.ses"};
    CHECK(run() == kExitUsage);
    CHECK(read_job_file(files.dir / "output.ses").starts_with("(session"));
}

}  // namespace
