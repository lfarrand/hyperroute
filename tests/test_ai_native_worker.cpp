// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#include "kr/ai_native_worker_protocol.hpp"
#include <catch2/catch_test_macros.hpp>

#include <algorithm>
#include <limits>

namespace {
using namespace kr::ai_worker_proto;
using namespace std::chrono_literals;

Request request(Operation op) {
    Request r;
    r.op = op;
    r.id = "a\"\\\t\n雪";
    return r;
}

Request prompt() {
    auto r = request(Operation::infer_stream);
    r.board_sha256 = std::string(64, 'a');
    r.prompt = "inspect U1";
    return r;
}

Response receive(NativeWorkerClient& worker) {
    auto r = worker.read(10s);
    REQUIRE(r.has_value());
    return *r;
}

Response exchange_one(NativeWorkerClient& worker, const Request& r) {
    worker.send(r);
    auto reply = receive(worker);
    REQUIRE(reply.id == r.id);
    return reply;
}

Response stream(NativeWorkerClient& worker, const Request& r, const std::string& expected) {
    worker.send(r);
    std::string text;
    int count = 0;
    for (;;) {
        auto event = receive(worker);
        REQUIRE(event.id == r.id);
        if (event.event == Event::done) {
            REQUIRE_FALSE(event.cancelled);
            REQUIRE(event.generated_tokens == count);
            REQUIRE(text == expected);
            return event;
        }
        REQUIRE(event.event == Event::token);
        text += event.token;
        ++count;
    }
}

TEST_CASE("Native worker attests isolation and answers three health probes", "[native-worker]") {
    NativeWorkerClient worker(KR_NATIVE_WORKER);
    auto caps = exchange_one(worker, request(Operation::probe_capabilities));
    REQUIRE(caps.event == Event::capabilities);
    REQUIRE(caps.sandbox_enforced);
    REQUIRE_FALSE(caps.fixture);
    REQUIRE(caps.locality == "100% LOCAL · ZERO NETWORK");
    auto health = exchange_one(worker, request(Operation::self_test));
    REQUIRE(health.event == Event::self_test);
    REQUIRE(health.sandbox_enforced);
    REQUIRE(health.runtime_ok);
    REQUIRE(health.grounded_json);
    REQUIRE(health.missing_input_refused);
    REQUIRE_FALSE(worker.read(2ms));
    auto load = request(Operation::load_model);
    load.pack_path = "missing.gguf";
    load.sha256 = std::string(64, 'f');
    load.draft_model_path = "draft.gguf";
    load.draft_sha256 = std::string(64, '0');
    auto failure = exchange_one(worker, load);
    REQUIRE(failure.event == Event::error);
    if (!caps.llamacpp) REQUIRE(failure.error == "backend_unavailable");
    auto score = request(Operation::onnx_score);
    score.features = {-1.25F, 0, 1.0e-8F};
    REQUIRE(decode_request(encode(score)).features == score.features);
    auto scored = exchange_one(worker, score);
    REQUIRE(scored.event == Event::error);
    if (!caps.onnxruntime) REQUIRE(scored.error == "backend_unavailable");
    if (!caps.llamacpp) REQUIRE(exchange_one(worker, prompt()).error == "backend_unavailable");
    load.pack_path = "fixture";
    REQUIRE(exchange_one(worker, load).event == Event::error);
    REQUIRE(worker.shutdown());
    REQUIRE(worker.shutdown());
    REQUIRE_THROWS(worker.send(load));
    REQUIRE_THROWS(worker.read(1s));
}

TEST_CASE("Native worker reuses only matching token prefixes in retained board slots", "[native-worker]") {
    NativeWorkerClient worker(KR_NATIVE_WORKER, true);
    REQUIRE(exchange_one(worker, request(Operation::probe_capabilities)).fixture);
    auto r = prompt();
    auto expected = "{\"board_sha256\":\"" + r.board_sha256 + "\"}";
    REQUIRE_FALSE(stream(worker, r, expected).kv_cache_hit);
    REQUIRE(stream(worker, r, expected).reused_tokens == 9);
    r.prompt = "inspect U2";
    r.grammar = R"(root ::= "OK\n雪")";
    REQUIRE(stream(worker, r, "OK\n雪").reused_tokens == 9);
    r.prompt = "different";
    REQUIRE_FALSE(stream(worker, r, "OK\n雪").kv_cache_hit);
    r.board_sha256[0] = 'b';
    REQUIRE_FALSE(stream(worker, r, "OK\n雪").kv_cache_hit);
    r.board_sha256[0] = 'a';
    REQUIRE_FALSE(stream(worker, r, "OK\n雪").kv_cache_hit);
    auto load = request(Operation::load_model);
    load.pack_path = "fixture";
    load.kv_slots = 2;
    REQUIRE(exchange_one(worker, load).backend == "fixture");
    r.max_tokens = 1;
    REQUIRE_FALSE(stream(worker, r, "O").kv_cache_hit);
    r.board_sha256[0] = 'b';
    REQUIRE_FALSE(stream(worker, r, "O").kv_cache_hit);
    r.board_sha256[0] = 'a';
    REQUIRE(stream(worker, r, "O").kv_cache_hit);
    REQUIRE(worker.shutdown());
}

TEST_CASE("Native worker refuses malformed frames and grammar without poisoning the stream", "[native-worker]") {
    NativeWorkerClient worker(KR_NATIVE_WORKER, true);
    for (auto frame :
         {"{", "[]", "{}", R"({"protocol_version":2,"op":"shutdown"})",
          R"({"protocol_version":1,"op":"shutdown","op":"self_test"})",
          R"({"protocol_version":1,"op":"cancel"})", R"({"protocol_version":1,"op":"load_model","kv_slots":0})",
          R"({"protocol_version":1,"op":"load_model","context_size":131072,"kv_slots":3})",
          R"({"protocol_version":1,"op":"load_model","pack_path":"a\u0000b"})",
          R"({"protocol_version":1,"op":"onnx_score","features":[1e80]})"}) {
        worker.send_line(frame);
        REQUIRE(receive(worker).error == "invalid_request");
    }
    worker.send_line(R"({"protocol_version":1,"id":"missing","op":"bad"})");
    auto unknown = receive(worker);
    CHECK(unknown.id == "missing");
    CHECK(unknown.error == "unknown_operation");
    worker.send_line(R"({"protocol_version":2,"id":"version","op":"shutdown"})");
    CHECK(receive(worker).id == "version");
    worker.send_line(R"({"protocol_version":1,"id":"slots","op":"load_model","kv_slots":0})");
    CHECK(receive(worker).id == "slots");
    auto r = prompt();
    auto line = encode(r);
    line.replace(line.find("\"temperature\":0"), 15, "\"temperature\":1");
    REQUIRE_THROWS(decode_request(line));
    r.board_sha256 = "wrong";
    REQUIRE_THROWS(decode_request(encode(r)));
    r = prompt();
    for (auto rule :
         {"bad", "root = \"a\"", "root ::= ", "root ::= \"unclosed", "root ::= [0-9]", "root ::= \"x\" junk"}) {
        r.grammar = rule;
        REQUIRE(exchange_one(worker, r).error == "invalid_grammar");
    }
    r.prompt.clear();
    REQUIRE(exchange_one(worker, r).error == "missing_input");
    r = prompt();
    r.max_tokens = 5000;
    REQUIRE(exchange_one(worker, r).error == "context_exceeded");
    REQUIRE(exchange_one(worker, request(Operation::cancel)).error == "not_active");
    REQUIRE_THROWS(worker.send_line("a\nb"));
    REQUIRE_THROWS(worker.send_line(std::string(max_line + 1, ' ')));
    REQUIRE(worker.shutdown());
}

TEST_CASE("Native worker cancels only the addressed active stream and remains reusable", "[native-worker]") {
    NativeWorkerClient worker(KR_NATIVE_WORKER, true);
    auto load = request(Operation::load_model);
    load.pack_path = "fixture";
    load.context_size = 65536;
    REQUIRE(exchange_one(worker, load).event == Event::loaded);
    auto r = prompt();
    r.max_tokens = 32768;
    r.grammar = "root ::= \"" + std::string(32768, 'x') + "\"";
    worker.send(r);
    REQUIRE(receive(worker).event == Event::token);
    auto wrong = request(Operation::cancel);
    wrong.id = "another";
    worker.send(wrong);
    worker.send(request(Operation::self_test));
    worker.send(request(Operation::cancel));
    bool mismatch = false, busy = false, cancelled = false;
    while (!cancelled || !mismatch || !busy) {
        auto event = receive(worker);
        if (event.event == Event::done) {
            REQUIRE(event.id == r.id);
            REQUIRE(event.cancelled);
            REQUIRE(event.generated_tokens < r.max_tokens);
            cancelled = true;
        } else if (event.event == Event::error) {
            if (event.id == wrong.id)
                mismatch = event.error == "not_active";
            else
                busy = event.error == "busy";
        } else
            REQUIRE(event.event == Event::token);
    }
    r.grammar = R"(root ::= "ok")";
    stream(worker, r, "ok");
    r.grammar = "root ::= \"" + std::string(32768, 'x') + "\"";
    worker.send(r);
    REQUIRE(receive(worker).event == Event::token);
    REQUIRE(worker.shutdown());
}

TEST_CASE("Native frame limits, FP32 replies, child failure and forced reap", "[native-worker]") {
    auto r = prompt();
    for (auto s : {"\x80", "\xc2", "\xe0\x80\x80", "\xed\xa0\x80", "\xf4\x90\x80\x80", "\xf0xxx"}) {
        r.prompt = s;
        REQUIRE_THROWS(encode(r));
    }
    r.prompt = "😀";
    REQUIRE(decode_request(encode(r)).prompt == r.prompt);
    r.prompt.assign(max_line, 'x');
    REQUIRE_THROWS(encode(r));
    Response out;
    out.event = Event::score;
    out.score = 0.375F;
    REQUIRE(decode_response(encode(out)).score == out.score);
    out.score = std::numeric_limits<float>::infinity();
    REQUIRE_THROWS(encode(out));
    out.event = Event::capabilities;
    out.devices = {"cpu", "metal"};
    REQUIRE(decode_response(encode(out)).devices == out.devices);
    out.event = Event::done;
    out.kv_cache_hit = true;
    REQUIRE_THROWS(decode_response(encode(out)));
    REQUIRE_THROWS(NativeWorkerClient("nonexistent-worker-directory/worker"));
    NativeWorkerClient force(KR_NATIVE_WORKER);
    REQUIRE_FALSE(force.shutdown(0ms));
    NativeWorkerClient eof(KR_NATIVE_WORKER);
    REQUIRE(exchange_one(eof, request(Operation::shutdown)).event == Event::shutdown);
    REQUIRE_THROWS(eof.read(5s));
}
} // namespace
