// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#include "kr/ai_flm_npu_provider.hpp"
#include "strict_json.hpp"

#include <catch2/catch_test_macros.hpp>

#include <limits>
#include <stdexcept>
#include <thread>

#ifdef _WIN32
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <winsock2.h>
#endif

namespace {
using namespace kr::ai_flm;
using namespace std::chrono_literals;
using Tier = kr::ai_moe::Tier;
using Request = kr::ai_worker_proto::Request;
using Value = kr::detail::JsonValue;

Config config() {
    Config c;
    c.binary = std::filesystem::path(KR_SOURCE_DIR) / "tests" / "test_ai_flm_npu_provider.cpp";
    return c;
}

bool ready() { return true; }
bool trusted(const std::filesystem::path&) { return true; }

Request question() {
    Request q;
    q.op = kr::ai_worker_proto::Operation::infer_stream;
    q.board_sha256.assign(64, 'a');
    q.prefix_text = "[ref:U1] regulator\n[net:VCC] \"3.3 V\"";
    q.prompt = "Trace \\ \"VCC\"?\n";
    return q;
}

const std::string answer = R"({"answer":"3.3 V","citations":["[net:VCC]"]})";

std::string envelope(std::string_view content) {
    std::string json = R"({"choices":[{"finish_reason":"stop","message":{"role":"assistant","content":")";
    for (char c : content) {
        if (c == '"' || c == '\\') json += '\\';
        json += c;
    }
    return json + R"("}}]})";
}

Transport response(const std::string& text, unsigned code = 200) {
    return [=](auto, auto, auto, auto, auto) { return HttpReply{code, text}; };
}

Value parse(std::string_view text) {
    Value value;
    std::string error;
    REQUIRE(kr::detail::StrictJsonParser(text).parse(value, error));
    return value;
}

TEST_CASE("FLM rejects every origin except canonical IPv4 loopback and a pinned port", "[ai][flm]") {
    auto c = config();
    for (const auto* origin : {"http://192.168.1.5", "https://example.com", "http://[2001:db8::1]:80",
             "http://[::1]:80", "http://localhost:80", "https://127.0.0.1:80", "http://127.0.0.10:80",
             "http://127.0.0.1:80@evil", "http://127.0.0.1.evil:80", "http://127.0.0.1:80\r\nHost: evil",
             "http://127.0.0.1:80%0aHost:evil", "http://127.0.0.1:80/path", "http://127.0.0.1:80#x",
             "http://127.0.0.1:80?host=evil", "http://127.0.0.1:", "http://127.0.0.1:0",
             "http://127.0.0.1:01", "http://127.0.0.1:65536", "http://127.0.0.1:-1"}) {
        CAPTURE(origin);
        c.origin = origin;
        CHECK_THROWS_AS(Provider(c, ready, trusted), std::invalid_argument);
    }
    c.origin = "http://127.0.0.1:80";
    c.origin.push_back('\0');
    CHECK_THROWS_AS(Provider(c, ready, trusted), std::invalid_argument);
}

TEST_CASE("FLM checks the exact executable and trust before probing hardware", "[ai][flm]") {
    auto c = config();
    bool probed = false;
    auto probe = [&] { return probed = true; };
    CHECK_THROWS(Provider(c, probe));
    CHECK_THROWS(Provider(c, probe, [](const auto&) { return false; }));
    CHECK_THROWS(Provider(c, probe, [](const auto&) -> bool { throw std::runtime_error("tampered"); }));
    CHECK_FALSE(probed);
    CHECK_THROWS(Provider(c, [] { return false; }, trusted));
    c.require_signed_binary = false;
    CHECK_NOTHROW(Provider(c, probe));
    CHECK(probed);
    c.binary += ".missing";
    CHECK_THROWS(Provider(c, ready, trusted));
}

TEST_CASE("FLM launch pins the loopback port and performance mode", "[ai][flm]") {
    auto c = config();
    c.origin = "http://127.0.0.1:65535";
    const Provider provider(c, ready, trusted);
    CHECK(provider.executable() == std::filesystem::canonical(c.binary));
    const std::vector<std::string> args{"serve", "qwen3-it:4b", "--pmode", "performance",
                                        "--ctx-len", "8192", "--host", "127.0.0.1", "--port", "65535"};
    CHECK(provider.serve_args() == args);
    CHECK(provider.serve_args() == args);
    c.model = "--host";
    CHECK_THROWS(Provider(c, ready, trusted));
    c.model = "model --host evil";
    CHECK_THROWS(Provider(c, ready, trusted));
    c = config();
    c.context_tokens = 0;
    CHECK_THROWS(Provider(c, ready, trusted));
    c = config();
    c.timeout = 0ms;
    CHECK_THROWS(Provider(c, ready, trusted));
}

TEST_CASE("FLM system prefix is stable across questions and changes on board revision", "[ai][flm]") {
    const Provider provider(config(), ready, trusted);
    std::vector<std::string> bodies;
    std::uint16_t port = 0;
    std::string path;
    bool budget = false;
    Transport capture = [&](auto p, auto url, auto body, auto deadline, auto stop) {
        port = p;
        path = url;
        bodies.emplace_back(body);
        budget = deadline > std::chrono::steady_clock::now() && !stop.stop_requested();
        return HttpReply{200, envelope(answer)};
    };
    auto q = question();
    const auto reply = provider.complete(q, false, {}, capture);
    REQUIRE(reply.error.empty());
    CHECK_FALSE(reply.abstained);
    CHECK(reply.json == answer);
    CHECK(port == 52625);
    CHECK(path == "/v1/chat/completions");
    CHECK(budget);
    CHECK(provider.complete(q, false, {}, capture).json == reply.json);
    q.prompt = "Which pin?";
    CHECK(provider.complete(q, false, {}, capture).json == answer);
    q.board_sha256[0] = 'b';
    CHECK(provider.complete(q, false, {}, capture).json == answer);
    REQUIRE(bodies.size() == 4);
    CHECK(bodies[0] == bodies[1]);
    const auto root = parse(bodies[0]);
    CHECK(root.obj_val.at("temperature").int_val == 0);
    CHECK(root.obj_val.at("seed").int_val == 42);
    CHECK(root.obj_val.at("max_tokens").int_val == q.max_tokens);
    CHECK_FALSE(root.obj_val.at("stream").bool_val);
    CHECK(root.obj_val.at("model").str_val == "qwen3-it:4b");
    const auto& messages = root.obj_val.at("messages").arr_val;
    REQUIRE(messages.size() == 2);
    CHECK(messages[0].obj_val.at("role").str_val == "system");
    CHECK(messages[1].obj_val.at("role").str_val == "user");
    CHECK(messages[1].obj_val.at("content").str_val == question().prompt);
    const auto system = [&](unsigned i) {
        return parse(bodies[i]).obj_val.at("messages").arr_val.at(0).obj_val.at("content").str_val;
    };
    CHECK(system(0).ends_with(q.prefix_text));
    CHECK(system(0).find(question().prompt) == std::string::npos);
    CHECK(system(0) == system(2));
    CHECK(system(2) != system(3));
    CHECK(system(3).find(q.board_sha256) != std::string::npos);
}

TEST_CASE("FLM accepts only grounded answers or explicit abstentions", "[ai][flm]") {
    const Provider provider(config(), ready, trusted);
    auto run = [&](std::string_view content) {
        return provider.complete(question(), false, {}, response(envelope(content)));
    };
    const auto refusal = run(R"({"citations":[], "abstain":{"reason":"No datasheet"}, "answer":"No data"})");
    CHECK(refusal.abstained);
    CHECK(refusal.error.empty());
    CHECK(refusal.json == R"({"answer":"No data","citations":[],"abstain":{"reason":"No datasheet"}})");
    for (auto bad : {"invalid", "{}", R"({"answer":"A","citations":[]})",
            R"({"answer":"A","citations":["[ref:U2]"]})",
            R"({"answer":"A","citations":["U1"]})",
            R"({"answer":"A","citations":["[ref:U1]"],"foo":1})",
            R"({"answer":"A","answer":"B","citations":["[ref:U1]"]})",
            R"({"answer":"A","citations":[],"abstain":{"reason":"No source"}})",
            R"({"answer":"No data","citations":[],"abstain":{"reason":" "}})",
            R"({"answer":"No data","citations":["[ref:U1]"],"abstain":{"reason":"Missing"}})",
            R"({"answer":"A","citations":["[ref:U1]"]} garbage)"}) {
        CAPTURE(bad);
        const auto rejected = run(bad);
        CHECK(rejected.abstained);
        CHECK(rejected.json.empty());
        CHECK_FALSE(rejected.error.empty());
    }
    for (const auto& post : {response("bad"), response("{}"), response(R"({"choices":[]})"),
            response(envelope(answer), 302), response(envelope(answer), 500),
            response(std::string(kr::ai_worker_proto::max_line + 1, ' '))}) {
        const auto rejected = provider.complete(question(), false, {}, post);
        CHECK(rejected.abstained);
        CHECK_FALSE(rejected.error.empty());
    }
}

TEST_CASE("FLM stream needs a stop and DONE before releasing any JSON", "[ai][flm]") {
    const Provider provider(config(), ready, trusted);
    const std::string events =
        ": keepalive\r\n\r\n"
        R"(data: {"choices":[{"delta":{"role":"assistant"},"finish_reason":null}]})" "\r\n\r\n"
        R"(data: {"choices":[{"delta":{"content":"{\"answer\":\"3.3 V\","}}]})" "\n\n"
        R"(data:{"choices":[{"delta":{"content":"\"citations\":[\"[net:VCC]\"]}"}}]})" "\n\n";
    const std::string finish = R"(data: {"choices":[{"delta":{},"finish_reason":"stop"}]})" "\n\n";
    const std::string done = "data: [DONE]\n\n";
    auto run = [&](std::string text) { return provider.complete(question(), true, {}, response(text)); };
    bool requested_stream = false;
    const Transport post = [&](auto, auto, std::string_view body, auto, auto) {
        requested_stream = body.ends_with("\"stream\":true}");
        return HttpReply{200, events + finish + done};
    };
    CHECK(provider.complete(question(), true, {}, post).json == answer);
    CHECK(requested_stream);
    CHECK(run(events + R"(data: {"choices":[{"index":1,"delta":{},"finish_reason":"stop"}]})" +
              "\n\n" + done).abstained);
    CHECK(run(events + R"(data: {"choices":[{"delta":{"tool_calls":[{}]},"finish_reason":"stop"}]})" +
              "\n\n" + done).abstained);
    CHECK(run(events + finish).abstained);
    CHECK(run(events + done).abstained);
    CHECK(run(events + finish + done + done).abstained);
    CHECK(run(events + "data: invalid\n\n" + finish + done).abstained);
    CHECK(run(events + R"(data: {"choices":[{"delta":{},"finish_reason":"length"}]})" + "\n\n" + done).abstained);
}

TEST_CASE("FLM invalid input and cancellation never publish a result", "[ai][flm]") {
    const Provider provider(config(), ready, trusted);
    std::stop_source source;
    unsigned calls = 0;
    Transport cancel = [&](auto, auto, auto, auto, auto stop) {
        ++calls;
        if (stop.stop_possible()) source.request_stop();
        return HttpReply{200, envelope(answer)};
    };
    auto run = [&](Request q) { return provider.complete(q, false, source.get_token(), cancel); };
    auto q = question();
    q.op = kr::ai_worker_proto::Operation::prewarm_board;
    CHECK(run(q).abstained);
    q = question();
    q.prefix_text.clear();
    CHECK(run(q).abstained);
    q = question();
    q.board_sha256 = "unknown";
    CHECK(run(q).abstained);
    q = question();
    q.max_tokens = 8192;
    CHECK(run(q).abstained);
    CHECK(calls == 0);
    CHECK(run(question()).error == "FLM cancelled");
    CHECK(run(question()).error == "FLM cancelled");
    CHECK(calls == 1);
    Transport timeout = [](auto, auto, auto, auto, auto) -> HttpReply { throw std::runtime_error("timed out"); };
    CHECK(provider.complete(question(), false, {}, timeout).error == "timed out");
}

TEST_CASE("Fast board audits prefer trusted XDNA2 and account for the cached prefix only", "[ai][flm]") {
    HardwareProfile host;
    host.xdna2 = host.flm_trusted = host.vulkan_igpu = true;
    host.npu.decode_tps = 20;
    host.igpu.decode_tps = 40;
    PromptWorkload work{Tier::Fast4B, 2475, 384, 0, true, 3072};
    auto select = [&] { return select_local_ai_backend(host, work); };
    const auto cold = select();
    CHECK(cold.backend == Backend::XDNA2_NPU_FLM);
    CHECK(cold.estimated_ttft_ms == 2475000.0 / 420);
    CHECK(cold.estimated_decode_ms == 19200);
    CHECK(cold.vram_reserved_mib == 0);
    CHECK_FALSE(cold.rationale.empty());
    CHECK(select().rationale == cold.rationale);
    work.cached_prefix_tokens = 2350;
    CHECK(select().estimated_ttft_ms == 1000.0 * (125 + 2350 / 4.7) / 420);
    work = {Tier::Fast4B, 512, 384, 0, true, 3072};
    CHECK(select().backend == cold.backend);
    work.structured = false;
    CHECK(select().backend == cold.backend);
    work.output_tokens = 1024;
    CHECK(select().backend == Backend::VULKAN_IGPU);
    CHECK(select().estimated_decode_ms == 25600);
    CHECK(select().vram_reserved_mib == 3072);
    work.prompt_tokens = 50000;
    CHECK(select().backend == cold.backend);
    work = {Tier::Fast4B, 2475, 384, 0, true, 3072};
    host.flm_trusted = false;
    CHECK(select().backend == Backend::VULKAN_IGPU);
    host.xdna2 = false;
    host.flm_trusted = true;
    CHECK(select().backend == Backend::VULKAN_IGPU);
}

TEST_CASE("Pro routing respects discrete budgets, Metal, CPU and invalid measurements", "[ai][flm]") {
    HardwareProfile host;
    host.discrete_available_mib = 16384;
    host.discrete = {1000, 100};
    host.metal = {500, 50};
    host.cpu = {100, 10};
    PromptWorkload work{Tier::ProMoe30B_A3B, 1024, 256, 0, true, 8192};
    auto select = [&] { return select_local_ai_backend(host, work); };
    CHECK(select().backend == Backend::DISCRETE_GPU);
    CHECK(select().vram_reserved_mib == 8192);
    host.discrete_available_mib = 12288;
    work.tier = Tier::Pro8B;
    CHECK(select().backend == Backend::DISCRETE_GPU);
    host.discrete_available_mib = 4096;
    CHECK(select().backend == Backend::CPU);
    host.discrete_available_mib = 0;
    host.apple_metal = true;
    CHECK(select().backend == Backend::APPLE_METAL);
    CHECK(select().estimated_ttft_ms == 2048);
    host.apple_metal = false;
    CHECK(select().backend == Backend::CPU);
    CHECK(select().estimated_decode_ms == 25600);
    CHECK(select().vram_reserved_mib == 0);
    work.cached_prefix_tokens = 1025;
    CHECK_THROWS(select());
    work.cached_prefix_tokens = 0;
    host.cpu.decode_tps = 0;
    CHECK_THROWS(select());
    host.cpu.decode_tps = std::numeric_limits<double>::quiet_NaN();
    CHECK_THROWS(select());
}

#ifdef _WIN32
struct Socket {
    SOCKET value;
    ~Socket() { if (value != INVALID_SOCKET) closesocket(value); }
};

TEST_CASE("FLM native WinHTTP uses the pinned listener and can cancel a pending read", "[ai][flm]") {
    WSADATA data{};
    REQUIRE(WSAStartup(MAKEWORD(2, 2), &data) == 0);
    struct Cleanup { ~Cleanup() { WSACleanup(); } } cleanup;
    Socket listener{socket(AF_INET, SOCK_STREAM, IPPROTO_TCP)};
    REQUIRE(listener.value != INVALID_SOCKET);
    sockaddr_in local{};
    local.sin_family = AF_INET;
    local.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
    int size = sizeof(local);
    REQUIRE(bind(listener.value, reinterpret_cast<sockaddr*>(&local), size) == 0);
    REQUIRE(getsockname(listener.value, reinterpret_cast<sockaddr*>(&local), &size) == 0);
    REQUIRE(listen(listener.value, 1) == 0);
    auto c = config();
    c.origin = "http://127.0.0.1:" + std::to_string(ntohs(local.sin_port));
    c.timeout = 5s;
    const Provider provider(c, ready, trusted);
    enum class Scenario { Post, Cancel, Redirect };
    Scenario scenario = Scenario::Post;
    SECTION("POST a complete request") { scenario = Scenario::Post; }
    SECTION("Cancel before response headers") { scenario = Scenario::Cancel; }
    SECTION("Never follow a redirect even to the same listener") { scenario = Scenario::Redirect; }
    std::stop_source source;
    std::string received;
    std::jthread server([&] {
        WSAPOLLFD poll{listener.value, POLLRDNORM, 0};
        if (WSAPoll(&poll, 1, 5000) != 1) return;
        Socket client{accept(listener.value, nullptr, nullptr)};
        if (client.value == INVALID_SOCKET) return;
        const DWORD timeout = 5000;
        if (setsockopt(client.value, SOL_SOCKET, SO_RCVTIMEO, reinterpret_cast<const char*>(&timeout),
                       sizeof(timeout)) != 0) return;
        char buf[4096];
        while (!received.ends_with("\"stream\":false}")) {
            int n = recv(client.value, buf, sizeof(buf), 0);
            if (n <= 0 || received.size() > 8192) return;
            received.append(buf, static_cast<std::size_t>(n));
        }
        if (scenario == Scenario::Cancel) {
            source.request_stop();
            // The client must close the pending request without waiting for headers.
            recv(client.value, buf, sizeof(buf), 0);
            return;
        }
        if (scenario == Scenario::Redirect) {
            const auto redirect = "HTTP/1.1 307 Temporary Redirect\r\nLocation: " + c.origin +
                                  "/elsewhere\r\nContent-Length: 0\r\nConnection: close\r\n\r\n";
            send(client.value, redirect.data(), static_cast<int>(redirect.size()), 0);
            return;
        }
        auto body = envelope(answer);
        const auto reply = "HTTP/1.1 200 OK\r\nConnection: close\r\nContent-Length: " +
                           std::to_string(body.size()) + "\r\n\r\n" + body;
        send(client.value, reply.data(), static_cast<int>(reply.size()), 0);
    });
    const auto reply = provider.complete(question(), false, source.get_token());
    server.join();
    INFO(reply.error);
    REQUIRE(received.starts_with("POST /v1/chat/completions HTTP/1.1\r\n"));
    CHECK(received.find("Host: " + c.origin.substr(7) + "\r\n") != std::string::npos);
    if (scenario == Scenario::Redirect) {
        CHECK(reply.abstained);
        CHECK(reply.error == "FLM HTTP status 307");
    } else if (scenario == Scenario::Cancel) {
        CHECK(reply.abstained);
        CHECK(reply.error == "FLM cancelled");
    } else {
        CHECK(reply.json == answer);
    }
}
#endif
} // namespace

TEST_CASE("A foreground claim stops FLM warm-up and retries only after release", "[ai][flm][slot819]") {
    using namespace kr::ai_gpu;
    const Provider provider(config(), ready, trusted);
    std::promise<void> start;
    std::atomic_int attempts = 0;
    Transport post = [&](auto, auto, std::string_view body, auto, std::stop_token token) {
        if (body.find("\"max_tokens\":1") == body.npos) return HttpReply{400, {}};
        if (++attempts == 1) {
            std::promise<void> pause;
            std::stop_callback stop(token, [&] { pause.set_value(); });
            start.set_value();
            pause.get_future().wait();
            throw std::runtime_error("Cancelled");
        }
        return HttpReply{200, "ignored"};
    };
    std::stop_source close;
    auto job = provider.project_open(question(), close.get_token(), post);
    start.get_future().wait();
    {
        auto claim = shared_device().claim(Workload::StudioGpuRender);
        CHECK(attempts == 1);
        CHECK(job.wait_for(1ms) == std::future_status::timeout);
    }
    REQUIRE(job.get());
    CHECK(attempts == 2);
    CHECK_FALSE(provider.project_open(question(), {}, response("", 500)).get());
}
