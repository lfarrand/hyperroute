// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#include "kr/input_sha256.hpp"
#include "kr/session_replay_gpu_backoff.hpp"
#include "kr/trace_style_neck_report.hpp"
#include <algorithm>
#include <array>
#include <iostream>
#include <stdexcept>
#include <thread>

namespace {
using namespace kr;
using namespace kr::gpu;
using exact::Point;
int checks = 0;
#define CHECK(...)                                                                                           \
    do {                                                                                                     \
        ++checks;                                                                                            \
        if (!(__VA_ARGS__)) throw std::runtime_error("failed: " #__VA_ARGS__);                               \
    } while (false)

template <class F> void rejects(F f, std::string_view message = "") {
    try {
        f();
    } catch (const std::exception& e) {
        if (std::string_view(e.what()).find(message) == std::string_view::npos)
            std::cerr << "expected " << message << ", got " << e.what() << "\n";
        CHECK(std::string_view(e.what()).find(message) != std::string_view::npos);
        return;
    }
    throw std::runtime_error("expected rejection");
}

TraceLayout escape(std::int64_t boundary) {
    // At tangency the 200 um clearance radius has components 160 and 120.
    return {{{{0, 0}, {10000000, 0}, 1, 0, 100000, 300000, true}},
            {{{boundary - 160000, 120000}, {boundary - 160000, 120000}, 2, 0},
             {{5000000, 0}, {5000000, 0}, 1, 0, 200000},
             {{7000000, 0}, {7000000, 0}, 3, 1, 500000}},
            50000};
}

void necks() {
    auto board = escape(2000000);
    CHECK(parse_max_neck_mm(".000001") == 1 && parse_max_neck_mm("1000000") == 1000000000000);
    for (auto bad : {"-1", ".", "1.2.3", "0.0000001", "99999999999999999999", "1000001"})
        rejects([&] { parse_max_neck_mm(bad); });
    auto r = split_and_widen_necks(board, parse_max_neck_mm("2.0"));
    CHECK(r.widened == 1 && r.excessive.empty() && board.tracks.size() == 2);
    CHECK(board.tracks[0].b == Point{2000000, 0} && board.tracks[0].width_nm == 100000);
    CHECK(board.tracks[1].a == board.tracks[0].b && board.tracks[1].b == Point{10000000, 0});
    CHECK(board.tracks[1].width_nm == 300000 && !board.tracks[1].contact_a);
    CHECK(trace_clearance_violations(board) == 0);
    board.tracks[1].a.x--;
    CHECK(trace_clearance_violations(board) == 1);
    // Two asymmetric escapes. The midpoint is blocked, but 6..8 mm is clear.
    board = escape(2000000);
    board.tracks[0].contact_a = false;
    board.obstacles = {{{0, 0}, {0, 0}, 1, 0, 500000},
                       {{10000000, 0}, {10000000, 0}, 1, 0, 500000},
                       {{0, 120000}, {5840000, 120000}, -1, 0},
                       {{8160000, 120000}, {10000000, 120000}, 2, 0}};
    CHECK(lint_trace_style(board, {11000000, 0, 0}).short_segments.empty());
    CHECK(split_and_widen_necks(board, 6000000).widened == 1);
    CHECK(board.tracks.at(1).a.x == 6000000 && board.tracks[1].b.x == 8000000);
    CHECK(trace_clearance_violations(board) == 0);
    // The primitive diagonal step is (1,1), so round the neck length up
    // for display only. The centre distance at (3,3) is sqrt(20) > 4.
    board = {{{{0, 0}, {20, 20}, 1, 0, 1, 7, true}}, {{{-1, 1}, {-1, 1}, 2, 0, 1}}, 0};
    auto excessive = split_and_widen_necks(board, 4).excessive;
    CHECK(excessive.at(0).required_nm == 5 && excessive[0].boundary == Point{3, 3});
    CHECK(split_and_widen_necks(board, 5).widened == 1 && trace_clearance_violations(board) == 0);
    board = escape(3000000);
    auto before = board.tracks;
    r = split_and_widen_necks(board, 2000000);
    CHECK(r.widened == 0 && r.excessive.size() == 1 && board.tracks == before);
    CHECK(r.excessive[0].required_nm == 3000000 && r.excessive[0].boundary == Point{3000000, 0});
    board.tracks[0].tuned = true;
    CHECK(split_and_widen_necks(board, 4000000).widened == 0);
    CHECK(split_and_widen_necks(board, 4000000, true).widened == 1);
    board = escape(2000000);
    board.tracks[0] = {{10000000, 0}, {0, 0}, 1, 0, 100000, 300000, false, true};
    CHECK(split_and_widen_necks(board, 2000000).widened == 1);
    CHECK(board.tracks.front().b.x == 2000000 && board.tracks.back().contact_b);
    board = escape(2000000);
    board.tracks[0].contact_b = true;
    board.obstacles.push_back({{8160000, 120000}, {9000000, 500000}, -1, -1, 0, 0, true});
    CHECK(split_and_widen_necks(board, 2000000).widened == 1 && board.tracks.size() == 3);
    CHECK(board.tracks[1].b.x == 8000000 && trace_clearance_violations(board) == 0);
    board = escape(2000000);
    board.obstacles.push_back({{0, -130000}, {10000000, -130000}});
    CHECK(split_and_widen_necks(board, 2000000).excessive.at(0).required_nm == 10000000);
    board.obstacles.clear();
    CHECK(split_and_widen_necks(board, 0).widened == 1 && board.tracks.size() == 1);
    CHECK(split_and_widen_necks(board, 0).widened == 0);
    rejects([&] { split_and_widen_necks(board, -1); });
    board.clearance_nm = -1;
    rejects([&] { lint_trace_style(board); });
    board.clearance_nm = 0;
    board.obstacles.push_back({{0, 0}, {0, 1}, -1, -1, -1});
    rejects([&] { lint_trace_style(board); });
    board.tracks[0].width_nm = 0;
    rejects([&] { lint_trace_style(board); });
}

TraceSegment leg(Point a, Point b, int net = 0) { return {a, b, net, 0, 2, 2}; }

void style() {
    TraceLayout board{{leg({0, 0}, {5, 0}), leg({5, 0}, {5, 5}), leg({5, 5}, {10, 5}), leg({10, 5}, {10, 10}),
                       leg({10, 10}, {20, 19}), leg({20, 19}, {60, 59})},
                      {},
                      0};
    board.tracks[0].contact_a = true;
    auto report = lint_trace_style(board, {6, 10, 0});
    CHECK(report.stair_steps == std::vector<std::size_t>{0});
    CHECK(report.short_segments == std::vector<std::size_t>{1, 2, 3});
    CHECK(report.off_angle == std::vector<std::size_t>{4});
    CHECK(lint_trace_style(board, {5, 10, 1}).off_angle.empty());
    rejects([&] { lint_trace_style(board, {-1, 0, 0}); });
    board.tracks = {leg({0, 0}, {5, 5}), leg({5, 5}, {10, 5}), leg({10, 5}, {15, 10})};
    CHECK(lint_trace_style(board).stair_steps.size() == 1);
}

TraceLayout fixture() {
    TraceLayout board{{}, {{{20, 20}, {20, 20}, -1, 0, 2}}, 1};
    for (int i = 0; i < 10; ++i)
        board.tracks.push_back(leg({0, 100 * i}, {60, 100 * i + 20}, i));
    board.tracks[7].tuned = true;
    board.tracks[8].diff_pair = true;
    board.tracks[9].length_matched = true;
    return board;
}

void cleanup() {
    auto board = fixture();
    auto old = board.tracks;
    CHECK(trace_clearance_violations(board) == 0);
    CHECK(cleanup_octilinear_doglegs(board, 2) == 7);
    CHECK(board.tracks.front().b == Point{40, 0}); // first orientation blocked
    CHECK(lint_trace_style(board).off_angle.size() == 3);
    CHECK(trace_clearance_violations(board) == 0);
    std::size_t k = 0;
    for (const auto& t : old) {
        Point cursor = t.a;
        while (k < board.tracks.size() && board.tracks[k].net == t.net) {
            CHECK(board.tracks[k].a == cursor);
            cursor = board.tracks[k++].b;
        }
        CHECK(cursor == t.b);
    }
    CHECK(cleanup_octilinear_doglegs(board, 1, true) == 3);
    CHECK(lint_trace_style(board).off_angle.empty());
    board = {{leg({0, 0}, {60, 20}), leg({0, 0}, {8, -2})}, {}, 0};
    CHECK(cleanup_octilinear_doglegs(board, 2) == 0); // acute or too short
    board.tracks.resize(1);
    board.obstacles = {{{30, 10}, {30, 10}, 0, 0, 2}};
    CHECK(cleanup_octilinear_doglegs(board) == 0); // retain mid-track contact
    board.obstacles.clear();
    board.tracks.push_back(leg({30, 10}, {30, 60}));
    CHECK(cleanup_octilinear_doglegs(board) == 0);
    board.tracks[1] = leg({30, 20}, {30, 24}, 2);
    board.obstacles = {{{30, 0}, {30, 0}, 3, -1, 3}};
    CHECK(cleanup_octilinear_doglegs(board) == 0 && trace_clearance_violations(board) == 0);
}

void reports() {
    std::string json = R"({"a/b~":[[1.23600,0,null,"partial","unknown",4,true]],"":9})";
    auto sha = input_sha256(json);
    CHECK(escape_pointer_token("a/b~") == "a~1b~0");
    CHECK(unescape_pointer_token("~01~1") == "~1/");
    rejects([] { unescape_pointer_token("~2"); });
    auto p = [](int i) { return "/a~1b~0/0/" + std::to_string(i); };
    std::vector<ReportMetricRecord> records{{"length", "mm", {p(0)}, 2},
                                            {"zero", "", {p(1)}},
                                            {"missing", "", {p(2)}},
                                            {"progress", "", {p(3)}},
                                            {"status", "", {p(4)}},
                                            {"flag", "", {p(6)}},
                                            {"<total>", "a&b\"", {p(0), p(5)}, 2, MetricOperation::Sum},
                                            {"delta", "mm", {p(5), p(1)}, -1, MetricOperation::Difference},
                                            {"ratio", "", {p(5), p(0)}, 1, MetricOperation::Ratio},
                                            {"zero divisor", "", {p(5), p(1)}, 0, MetricOperation::Ratio},
                                            {"uncertain", "", {p(0), p(4)}, 2, MetricOperation::Sum},
                                            {"incomplete", "", {p(3), p(0)}, 2, MetricOperation::Sum},
                                            {"null sum", "", {p(2), p(0)}, 2, MetricOperation::Sum},
                                            {"blank key", "", {"/"}}};
    auto result = render_report_metrics(json, sha, records);
    CHECK(result.html.find("data-json-pointer=\"" + p(0) + "\" data-source-sha256=\"" + sha +
                           "\" data-units=\"mm\"") != std::string::npos);
    CHECK(result.html.find("data-exact=\"1.23600\"") != std::string::npos);
    CHECK(result.html.find("data-derived-expression=\"(" + p(0) + ") + (" + p(5) + ")\"") !=
          std::string::npos);
    CHECK(result.html.find("&lt;total&gt;") != std::string::npos &&
          result.html.find("a&amp;b&quot;") != std::string::npos);
    CHECK(result.html.find("://") == std::string::npos);
    for (std::string value : {"1.24", "0", "null", "partial", "unknown", "true", "5.24", "4", "3.2", "9"}) {
        CHECK(result.html.find(">" + value + "</span>") != std::string::npos);
        CHECK(result.text.find("\t" + value + "\t") != std::string::npos);
    }
    CHECK(render_report_metrics("0", input_sha256("0"), {{"root", "", {""}}}).text.find("root\t0") !=
          std::string::npos);
    rejects([&] { render_report_metrics(json + " ", sha, records); }, "SHA-256");
    rejects([&] { render_report_metrics("{", input_sha256("{"), records); });
    for (std::string path : {"bad", "/a~1b~0/00", "/a~1b~0/0/-", "/a~1b~0/2", "/a~1b~0", "/missing"})
        rejects([&] { render_report_metrics(json, sha, {{"bad", "", {path}}}); });
    rejects([&] { render_report_metrics(json, sha, {{"bad", "", {}}}); });
}

// Independent net batches, merged by input index, exercise actual threaded
// geometry work during replay. A refused batch always takes the CPU path.
std::string batch(DeviceBackoff* device = nullptr) {
    if (device && device->admit(32, 64, 16) == AdmissionDecision::AdmitGpu)
        throw std::runtime_error("unexpected GPU admission");
    auto board = fixture();
    cleanup_octilinear_doglegs(board);
    std::string bytes;
    for (const auto& s : board.tracks)
        bytes += std::to_string(s.net) + ":" + std::to_string(s.a.x) + "," + std::to_string(s.a.y) + "-" +
                 std::to_string(s.b.x) + "," + std::to_string(s.b.y) + "\n";
    return bytes;
}

std::string route_batch(const SessionRoutes& state, const std::string& net, unsigned threads) {
    std::array<std::string, 4> parts;
    std::vector<std::jthread> workers;
    for (unsigned i = 0; i < threads; ++i)
        workers.emplace_back([&, i] {
            for (auto j = i; j < parts.size(); j += threads)
                parts[j] = std::to_string(j) + batch();
        });
    workers.clear();
    auto data = net + std::to_string(state.size());
    for (auto& s : parts)
        data += s;
    return data;
}

void replay() {
    rejects([] { TransactionalSession s(route_batch, 0); });
    TransactionalSession s(route_batch);
    rejects([&] { s.undo(); });
    rejects([&] { s.commit(); });
    rejects([&] { s.route(""); });
    rejects([&] { s.rip_net("none"); });
    rejects([&] { s.restore(999); });
    auto start = s.state_sha256();
    std::string net = "A\n\"\\";
    auto dry = s.dry_run(net);
    CHECK(s.session_log().empty() && start == s.state_sha256());
    s.route(net);
    rejects([&] { s.save(); });
    s.commit();
    auto rev = s.revision();
    CHECK(rev->id == 1 && rev->routes.at(net) == dry);
    s.rip_net(net);
    CHECK(s.revision()->routes.empty() && !rev->routes.empty());
    s.undo();
    CHECK(s.revision() == rev);
    s.route("B");
    s.undo();
    s.route("C");
    s.commit();
    s.restore(2);
    CHECK(s.revision()->routes.empty());
    s.restore(3);
    auto bytes = s.save();
    auto log = s.session_log();
    for (auto n : {1, 4}) {
        auto played = replay_session_log(log, route_batch, n);
        CHECK(played.state_sha256() == s.state_sha256());
        CHECK(played.session_log() == log && played.save() == bytes);
    }
    DeviceBackoff pressure;
    auto refused = replay_session_log(
        log,
        [&](const auto& state, const auto& name, unsigned threads) {
            if (pressure.admit(0, 1024, 16) == AdmissionDecision::AdmitGpu)
                throw std::runtime_error("unexpected GPU");
            return route_batch(state, name, threads);
        },
        4);
    CHECK(refused.save() == bytes && pressure.telemetry().cpu_fallbacks == 3);
    auto tamper = log;
    auto i = tamper.find("post_sha256\":\"", tamper.find("rip_net")) + 14;
    tamper[i] = tamper[i] == '0' ? '1' : '0';
    rejects([&] { replay_session_log(tamper, route_batch); }, "step 3: post_sha256");
    rejects([&] { replay_session_log(log, route_batch, 1, {{"wrong", "board"}}); }, "step 1: pre_sha256");
    rejects([&] { replay_session_log(log, [](auto&, auto&, unsigned) { return "diverged"; }); },
            "step 1: post_sha256");
    rejects([&] { replay_session_log(" " + log, route_batch); }, "noncanonical");
    rejects([&] { replay_session_log(log + "{", route_batch); }, "step 12");
    tamper = log;
    tamper.replace(tamper.find("rip_net"), 7, "bogus");
    rejects([&] { replay_session_log(tamper, route_batch); }, "step 3: unknown");
}

void backoff_tests() {
    using enum AdmissionDecision;
    using namespace std::chrono_literals;
    DeviceBackoff::Clock::time_point now{};
    DeviceBackoff d([&] { return now; });
    for (int seconds : {30, 60, 120, 240, 480, 900, 900}) {
        CHECK(d.admit(100, 90, 11) == RefuseInsufficientVramCpuFallback);
        CHECK(d.cooldown().count() == seconds);
        now += d.cooldown() - 1ns;
        CHECK(d.admit(101, 90, 11) == SkipBackoffCpuFallback);
        now += 1ns;
    }
    CHECK(d.telemetry().json() == R"({"gpu_refusals":7,"gpu_backoff_skips":7,"cpu_fallbacks":14})");
    CHECK(d.admit(101, 90, 11) == AdmitGpu);
    d.allocation_result(true);
    CHECK(d.cooldown() == 0s);
    d.allocation_result(false);
    CHECK(d.cooldown() == 30s);
    d.allocation_result(true);
    CHECK(d.admit(UINT64_MAX, UINT64_MAX, 1) == RefuseInsufficientVramCpuFallback);
    DeviceBackoff shared([&] { return now; });
    std::vector<std::jthread> workers;
    for (int i = 0; i < 8; ++i)
        workers.emplace_back([&] {
            for (int j = 0; j < 2000; ++j) {
                shared.admit(1, 2, 0);
                (void)shared.telemetry();
                (void)shared.cooldown();
            }
        });
    workers.clear();
    auto t = shared.telemetry();
    CHECK(t.gpu_refusals == 1 && t.gpu_backoff_skips == 15999 && t.cpu_fallbacks == 16000);
    DeviceBackoff pressure;
    auto baseline = batch();
    CHECK(batch(&pressure) == baseline && batch(&pressure) == baseline);
    CHECK(pressure.telemetry().cpu_fallbacks == 2);
}

// Optional release timing check, kept separate from instrumented unit tests.
// Measure the incremental admission cost per CPU batch independently so host
// scheduling noise in two long router runs is not subtracted.
void benchmark() {
    using Clock = DeviceBackoff::Clock;
    DeviceBackoff d;
    constexpr int tries = 100000, batches = 500;
    auto begin = Clock::now();
    std::vector<std::jthread> workers;
    for (int i = 0; i < 4; ++i)
        workers.emplace_back([&] {
            for (int j = 0; j < tries / 4; ++j)
                d.admit(32, 64, 16);
        });
    workers.clear();
    auto mid = Clock::now();
    std::size_t bytes = 0;
    for (int i = 0; i < batches; ++i)
        bytes += batch().size();
    auto end = Clock::now();
    double overhead = 100.0 * (mid - begin).count() * batches / tries / (end - mid).count();
    std::cout << "admission / CPU batch: " << overhead << "% (" << bytes << " bytes)\n";
    CHECK(d.telemetry().gpu_backoff_skips == tries - 1 && overhead < 1);
}
} // namespace

int main(int argc, char** argv) {
    necks();
    style();
    cleanup();
    reports();
    replay();
    backoff_tests();
    if (argc == 2 && std::string_view(argv[1]) == "--benchmark") benchmark();
    std::cout << "6 groups passed, " << checks << " checks\n";
}
