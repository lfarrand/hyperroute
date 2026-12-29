// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#include "kr/ai_native_runtime.hpp"

#include "kr/input_sha256.hpp"
#include "strict_json.hpp"

#include <catch2/catch_test_macros.hpp>

#include <algorithm>
#include <array>
#include <stdexcept>

namespace {
using namespace kr::ai_runtime;
using namespace std::string_view_literals;

constexpr auto tool = SchemaKind::ToolCallEnvelope;
constexpr auto response = SchemaKind::CopilotResponseWithCitations;
constexpr auto patch = SchemaKind::AutoFixPatchCard;

struct Host final : WorkerHost {
    bool installed = true, fault = false;
    SandboxAttestation evidence{true, false, false, true, true, true, true, 4096, 20};
    std::string absent;
    std::vector<std::string> symbols;
    std::vector<Backend> supported, attempts;
    std::string grammar;
    Engine engine = Engine::LlamaGguf;

    std::optional<SandboxAttestation> prepare(const WorkerConfig& config) override {
        CHECK(config.executable == "hyperroute-ai-worker");
        CHECK(config.sandbox.environment.empty());
        CHECK(config.sandbox.read_only_models);
        if (!installed) return std::nullopt;
        return evidence;
    }

    bool has_export(Engine requested, std::string_view name) override {
        engine = requested;
        symbols.emplace_back(name);
        return name != absent;
    }

    bool start(Engine requested, Backend backend, std::string_view gbnf) override {
        CHECK(engine == requested);
        attempts.push_back(backend);
        grammar = gbnf;
        if (fault) throw std::runtime_error("Worker exited");
        return std::find(supported.begin(), supported.end(), backend) != supported.end();
    }
};

WorkerConfig config() {
    WorkerConfig c;
    c.sandbox.isolation = Isolation::SeccompNetns;
    c.sandbox.memory_bytes = 4096;
    c.sandbox.timeout_ms = 20;
    return c;
}

TEST_CASE("Native worker qualifies backends in stable order for each engine", "[ai_native_runtime]") {
    const std::vector order{Backend::Vulkan, Backend::Metal, Backend::ROCm, Backend::CUDA,
                            Backend::DirectML, Backend::CPU_AVX2, Backend::CPU_NEON, Backend::CPU_SCALAR};
    for (auto engine : {Engine::LlamaGguf, Engine::OnnxRuntime}) {
        auto cfg = config();
        cfg.engine = engine;
        cfg.schema = response;
        for (auto it = order.begin(); it != order.end(); ++it) {
            Host host;
            host.supported.assign(it, order.end());
            std::reverse(host.supported.begin(), host.supported.end());
            const auto result = launch_worker(cfg, host);
            CHECK(result.status == RuntimeStatus::Ready);
            CHECK(result.backend == *it);
            CHECK(result.attempted == std::vector<Backend>(order.begin(), it + 1));
            CHECK(host.attempts == result.attempted);
            CHECK(host.engine == engine);
            if (engine == Engine::OnnxRuntime) {
                CHECK(host.symbols == std::vector<std::string>{"OrtGetApiBase"});
                CHECK(host.grammar.empty());
            } else {
                CHECK(host.symbols.size() == 4);
                CHECK(host.grammar == generate_gbnf_grammar(response));
                CHECK(result.grammar_sha256 == kr::input_sha256(host.grammar));
            }
        }
    }
}

TEST_CASE("Missing native components and worker faults stay offline", "[ai_native_runtime]") {
    Host host;
    auto cfg = config();
    SECTION("no binary") { host.installed = false; }
    SECTION("no GGUF grammar export") { host.absent = "llama_sampler_init_grammar"; }
    SECTION("no ONNX C API") {
        cfg.engine = Engine::OnnxRuntime;
        host.absent = "OrtGetApiBase";
    }
    SECTION("no supported device") {
        CHECK(launch_worker(cfg, host).attempted.size() == 8);
        host.attempts.clear();
    }
    SECTION("supervisor failure") { host.fault = true; }
    const auto result = launch_worker(cfg, host);
    CHECK(result.status == RuntimeStatus::BackendUnavailable);
    CHECK_FALSE(result.backend);
    if (!host.installed || !host.absent.empty()) CHECK(host.attempts.empty());
    if (host.fault) CHECK(host.attempts.size() == 1);
}

TEST_CASE("Confinement is verified before even probing native exports", "[ai_native_runtime]") {
    Host host;
    host.supported = {Backend::CPU_SCALAR};
    auto cfg = config();
    SECTION("unverified") { host.evidence.sandbox_enforced = false; }
    SECTION("no namespace") { host.evidence.netns = false; }
    SECTION("no syscall filter") { host.evidence.seccomp = false; }
    SECTION("wrong platform") { cfg.sandbox.isolation = Isolation::Seatbelt; }
    SECTION("unsupported profile") { cfg.sandbox.isolation = Isolation::Unsupported; }
    SECTION("environment inherited") { host.evidence.empty_environment = false; }
    SECTION("writable models") { host.evidence.read_only_models = false; }
    SECTION("unbounded memory") { host.evidence.memory_bytes = 0; }
    SECTION("excess memory") { ++host.evidence.memory_bytes; }
    SECTION("watchdog absent") { host.evidence.timeout_ms = 0; }
    SECTION("deadline missed") { ++host.evidence.timeout_ms; }
    SECTION("invalid budget") { cfg.sandbox.memory_bytes = 0; }
    SECTION("invalid timeout") { cfg.sandbox.timeout_ms = 0; }
    const auto result = launch_worker(cfg, host);
    CHECK(result.status == RuntimeStatus::SandboxRefused);
    CHECK_FALSE(result.backend);
    CHECK(host.symbols.empty());
    CHECK(host.attempts.empty());
}

TEST_CASE("Attestation matches requested platform controls", "[ai_native_runtime]") {
    auto cfg = config();
    Host host;
    host.supported = {Backend::Metal, Backend::DirectML};
    host.evidence.seccomp = host.evidence.netns = false;
    cfg.sandbox.isolation = Isolation::AppContainer;
    host.evidence.app_container = true;
    CHECK(launch_worker(cfg, host).status == RuntimeStatus::Ready);
    cfg.sandbox.isolation = Isolation::Seatbelt;
    host.evidence.seatbelt = true;
    CHECK(launch_worker(cfg, host).status == RuntimeStatus::Ready);
    cfg.sandbox.require_network_isolation = false;
    host.evidence.sandbox_enforced = false;
    CHECK(launch_worker(cfg, host).status == RuntimeStatus::Ready);
    host.evidence.empty_environment = false;
    CHECK(launch_worker(cfg, host).status == RuntimeStatus::SandboxRefused);
}

kr::detail::JsonValue parse(std::string_view text) {
    kr::detail::JsonValue result;
    std::string error;
    REQUIRE(kr::detail::StrictJsonParser(text).parse(result, error));
    return result;
}

void valid(SchemaKind schema, std::string_view text) {
    INFO(text);
    parse(text);
    for (const auto stride : {std::size_t{1}, std::size_t{7}, text.size()}) {
        IncrementalGrammarGuard guard(schema);
        for (std::size_t at = 0; at < text.size(); at += stride) {
            CAPTURE(at);
            CHECK_FALSE(guard.complete());
            const auto token = text.substr(at, stride);
            REQUIRE(guard.allows(token));
            REQUIRE(guard.accept(token));
        }
        REQUIRE(guard.complete());
        CHECK_FALSE(guard.accept("}"));
        CHECK(guard.complete());
    }
}

const std::string board(64, 'a');
const auto operations = R"({"board_sha256":")" + board + R"(","operations":[{"op":")";

TEST_CASE("GBNF and streaming masks cover all closed productions", "[ai_native_runtime]") {
    for (auto schema : {tool, response, patch}) {
        const auto grammar = generate_gbnf_grammar(schema);
        CHECK(grammar.starts_with("root ::= "));
        CHECK(grammar == generate_gbnf_grammar(schema));
        CHECK(grammar.find("shell") == grammar.npos);
    }
    CHECK(generate_gbnf_grammar(tool).find("lookup_part") != std::string::npos);
    CHECK(generate_gbnf_grammar(response).find("finding:") != std::string::npos);
    CHECK(generate_gbnf_grammar(patch).find("[0-9a-f]{64}") != std::string::npos);
    valid(tool, R"({"tool":"lookup_part","arguments":{"ref":"U1"}})");
    valid(tool, R"({"tool":"check_opens","arguments":{"net":"USB_D-"}})");
    valid(tool, R"({"tool":"datasheet_page","arguments":{"ref":"D2","page":12}})");
    valid(response, R"({"answer":"See \"pin 2\".\n\u00b5","citations":["[ref:U1]","[net:/IO+]","[finding:a_1]","[datasheet:abc.2]"]})");
    valid(response, R"({"answer":"No data","citations":[],"abstain":{"reason":"Insufficient evidence"}})");
    valid(response, "{\"answer\":\"\xc2\xb5\xe2\x82\xac\xf0\x9f\x8c\x90\",\"citations\":[]}");
    valid(patch, operations + R"(move_component","ref":"R9","dx_um":-12,"dy_um":0},{"op":"set_track_width","net":"VCC","width_um":250}],"rationale":"Clearance"})");
}

TEST_CASE("Reject the first impossible token without advancing the prefix", "[ai_native_runtime]") {
    IncrementalGrammarGuard guard(tool);
    CHECK_FALSE(guard.accept(""));
    CHECK_FALSE(guard.accept("["));
    REQUIRE(guard.accept(R"({"tool":"look)"));
    const std::array candidates{"x"sv, "up"sv, "up_part\""sv, "up_part\"}"sv, ""sv};
    CHECK(guard.mask(candidates) == std::vector<bool>{false, true, true, false, false});
    CHECK_FALSE(guard.accept("out"));
    REQUIRE(guard.accept(R"(up_part","arguments":{")"));
    CHECK_FALSE(guard.accept("net"));
    REQUIRE(guard.accept(R"(ref":)"));
    CHECK_FALSE(guard.accept("7"));
    CHECK_FALSE(guard.accept(R"("R1","extra")"));
    REQUIRE(guard.accept(R"("R1"}})"));
    REQUIRE(guard.complete());

    IncrementalGrammarGuard page(tool);
    REQUIRE(page.accept(R"({"tool":"datasheet_page","arguments":{"ref":"U1","page":)"));
    CHECK_FALSE(page.accept("0"));
    CHECK_FALSE(page.accept("\""));
    CHECK_FALSE(page.accept("2.0"));
    REQUIRE(page.accept("999999999"));
    CHECK_FALSE(page.accept("0"));
    REQUIRE(page.accept("}}"));
    CHECK(page.complete());

    IncrementalGrammarGuard card(patch);
    CHECK_FALSE(card.accept(R"({"board_sha256":"g)"));
    CHECK_FALSE(card.accept(R"({"board_sha256":"abc")"));
    REQUIRE(card.accept(operations));
    CHECK_FALSE(card.accept("write_file"));
    REQUIRE(card.accept("s"));
    CHECK_FALSE(card.accept("h"));
    REQUIRE(card.accept(R"(et_track_width","net":"VCC","width_um":)"));
    CHECK_FALSE(card.accept("-"));
    CHECK_FALSE(card.accept("0"));
    CHECK_FALSE(card.accept(R"(200,"path":)"));
    REQUIRE(card.accept(R"(1}],"rationale":"fixed"})"));
    CHECK(card.complete());
}

TEST_CASE("Citation tags, JSON escapes and split UTF-8 cannot bypass the mask", "[ai_native_runtime]") {
    IncrementalGrammarGuard guard(response);
    REQUIRE(guard.accept(R"({"answer":")"));
    for (const auto bad : {"\n", "\\x", "\\uD8", "\x80", "\xc0", "\xf5", "\xe0\x9f", "\xed\xa0",
                           "\xf0\x8f", "\xf4\x90"}) {
        CHECK_FALSE(guard.accept(bad));
    }
    REQUIRE(guard.accept("\xe0"));
    CHECK_FALSE(guard.accept("\""));
    CHECK_FALSE(guard.complete());
    REQUIRE(guard.accept("\xa0\x80"));
    REQUIRE(guard.accept(R"(\uD700","citations":[)"));
    CHECK_FALSE(guard.accept(","));
    CHECK_FALSE(guard.accept(R"(,"[ref:R98]"]})"));
    REQUIRE(guard.accept(R"("[)"));
    CHECK_FALSE(guard.accept("url:"));
    REQUIRE(guard.accept("ref:"));
    CHECK_FALSE(guard.accept(std::string(97, 'x')));
    CHECK(guard.allows(std::string(96, 'x')));
    CHECK_FALSE(guard.accept("]"));
    REQUIRE(guard.accept(R"(U1]"])"));
    CHECK_FALSE(guard.accept(",\"abstain\":false"));
    REQUIRE(guard.accept("}"));
    CHECK(guard.complete());
}

KvPrefixKey key(char model) {
    return {std::string(64, model), board, std::string(64, 'b'), std::string(64, 'c'), std::string(64, 'd')};
}

TEST_CASE("Resident KV bytes belong only to the current revision", "[ai_native_runtime]") {
    KvPrefixSlotManager cache(3, 32);
    const auto a = key('1'), b = key('2');
    std::vector<std::byte> bytes(8, std::byte{1});
    REQUIRE(cache.lookup(a).lookup == KvLookup::Miss);
    REQUIRE(cache.store(a, 100, bytes));
    bytes[0] = std::byte{2};
    const auto hit = cache.lookup(a);
    REQUIRE(hit.lookup == KvLookup::Hit);
    CHECK(hit.reused_tokens == 100);
    REQUIRE(hit.state.size() == 8);
    CHECK(hit.state.front() == std::byte{1});
    CHECK(cache.lookup(b).lookup == KvLookup::Miss);
    REQUIRE(cache.store(b, 23, bytes));

    auto changed = a;
    SECTION("board revision") { changed.board_sha256[0] = 'f'; }
    SECTION("rules") { changed.rules_sha256[0] = 'e'; }
    SECTION("stackup") { changed.stackup_sha256[0] = '0'; }
    SECTION("datasheets") { changed.datasheet_bundle_sha256[0] = '9'; }
    SECTION("missing digest") { changed.rules_sha256.clear(); }
    const auto stale = cache.lookup(changed);
    REQUIRE(stale.lookup == KvLookup::InvalidatedStale);
    CHECK(stale.state.empty());
    CHECK(stale.reused_tokens == 0);
    CHECK_FALSE(cache.store(b, 23, bytes));
    CHECK(cache.stats().slots == 0);
    CHECK(cache.stats().bytes == 0);
    CHECK(cache.stats().invalidations == 2);
    CHECK(cache.stats().hits == 1);
    CHECK(cache.stats().reused_tokens == 100);
    CHECK(cache.lookup(a).lookup != KvLookup::Hit);
    CHECK(cache.lookup(b).lookup == KvLookup::Miss);
}

TEST_CASE("KV replacement and eviction respect both bounds and access order", "[ai_native_runtime]") {
    std::size_t slots = 2, limit = 16;
    SECTION("slot limit") { slots = 2; }
    SECTION("byte limit") { slots = 4; limit = 8; }
    KvPrefixSlotManager cache(slots, limit);
    const auto a = key('1'), b = key('2'), c = key('3');
    const std::vector<std::byte> bytes(4);
    for (const auto& k : {a, b}) {
        REQUIRE(cache.lookup(k).lookup == KvLookup::Miss);
        REQUIRE(cache.store(k, 1, bytes));
    }
    REQUIRE(cache.lookup(a).lookup == KvLookup::Hit);
    CHECK(cache.lookup(c).lookup == KvLookup::Miss);
    REQUIRE(cache.store(c, 2, bytes));
    CHECK(cache.stats().evictions == 1);
    CHECK(cache.lookup(b).lookup == KvLookup::Miss);
    CHECK(cache.lookup(a).lookup == KvLookup::Hit);
    CHECK(cache.lookup(c).lookup == KvLookup::Hit);
    REQUIRE(cache.store(c, 3, bytes));
    CHECK(cache.stats().bytes == 8);
    CHECK(cache.stats().evictions == 1);
    CHECK(cache.lookup(c).reused_tokens == 3);
    CHECK_FALSE(cache.store(c, 3, std::vector<std::byte>(limit + 1)));
    CHECK_FALSE(cache.store(c, 0, bytes));
    CHECK_FALSE(cache.store(c, 1, {}));
    CHECK(cache.lookup(c).reused_tokens == 3);
    CHECK(cache.stats().slots == 2);
    KvPrefixSlotManager disabled(0, 100);
    disabled.lookup(a);
    CHECK_FALSE(disabled.store(a, 1, bytes));
}

TEST_CASE("Greedy verification accepts only a matching prefix and replays the suffix", "[ai_native_runtime]") {
    const std::vector<Token> target{7, 8, 9, 10};
    for (const auto& draft : std::vector<std::vector<Token>>{
             target, {7, 8, 3, 10}, {0, 8, 9, 10}, {7, 8}, {7, 8, 9, 10, 11}, {}}) {
        const auto verified = verify_draft_tokens(draft, target);
        CHECK(verified.output == target);
        CHECK(verified.proposed == draft.size());
        if (draft.empty() || draft.front() == 0) {
            CHECK(verified.accepted == 0);
            CHECK(verified.acceptance_rate == 0);
            CHECK(verified.target_passes == 4);
            CHECK(verified.effective_speedup == 1);
        } else if (draft.size() == 2 || draft[2] == 3) {
            CHECK(verified.accepted == 2);
            CHECK(verified.acceptance_rate == (draft.size() == 2 ? 1 : 0.5));
            CHECK(verified.target_passes == 2);
            CHECK(verified.effective_speedup == 2);
        } else {
            CHECK(verified.accepted == 4);
            CHECK(verified.acceptance_rate == (draft.size() == 4 ? 1 : 0.8));
            CHECK(verified.target_passes == 1);
            CHECK(verified.effective_speedup == 4);
        }
    }
    const auto empty = verify_draft_tokens(target, {});
    CHECK(empty.output.empty());
    CHECK(empty.target_passes == 0);
    CHECK(empty.effective_speedup == 0);
}

TEST_CASE("A divergent speculative branch never supplies later greedy IDs", "[ai_native_runtime]") {
    const std::array<Token, 4> target{7, 8, 9, 10};
    const auto replay = [](std::span<const Token> prefix) { return prefix.back() + 1; };
    for (std::size_t accepted = 0; accepted <= target.size(); ++accepted) {
        auto draft = target;
        auto batch = target;
        if (accepted < target.size()) {
            draft[accepted] = 0;
            // These scores are conditional on the wrong token.
            std::fill(batch.begin() + accepted + 1, batch.end(), -1);
        }
        const auto verified = verify_draft_tokens(draft, batch, target.size(), replay);
        CHECK(verified.accepted == accepted);
        CHECK(std::ranges::equal(verified.output, target));
        CHECK(verified.target_passes == std::max<std::size_t>(1, target.size() - accepted));
    }
    CHECK_THROWS_AS(verify_draft_tokens(target, {}, 4, replay), std::invalid_argument);
    CHECK_THROWS_AS(verify_draft_tokens(target, target, 2, replay), std::invalid_argument);
}

TEST_CASE("Worker handshake and telemetry have invariant versioned JSON", "[ai_native_runtime]") {
    Host host;
    host.supported = {Backend::Metal};
    const auto worker = launch_worker(config(), host);
    const KvStats kv{1, 2, 3, 4, 5, 6, 7};
    const std::array<Token, 2> draft{7, 0}, target{7, 8};
    const auto verified = verify_draft_tokens(draft, target);
    const auto json = telemetry_json(worker, kv, verified);
    CHECK(json == telemetry_json(launch_worker(config(), host), kv, verified));
    const auto parsed = parse(json);
    const auto& fields = parsed.obj_val;
    CHECK(fields.at("schema_version").int_val == 1);
    CHECK(fields.at("engine").str_val == "llama.cpp");
    CHECK(fields.at("backend").str_val == "Metal");
    CHECK(fields.at("grammar_sha256").str_val == kr::input_sha256(generate_gbnf_grammar(tool)));
    CHECK(fields.at("sandbox").obj_val.at("timeout_ms").int_val == 20);
    CHECK(fields.at("attestation").obj_val.at("netns").bool_val);
    CHECK(fields.at("kv").obj_val.at("evictions").int_val == 4);
    CHECK(fields.at("draft").obj_val.at("acceptance_rate").num_val == 0.5);
    CHECK(fields.at("draft").obj_val.at("effective_speedup").int_val == 2);
    host.installed = false;
    const auto missing = parse(telemetry_json(launch_worker(config(), host), {}, {}));
    CHECK(missing.obj_val.at("backend").kind == kr::detail::JsonValue::Kind::Null);
    CHECK(missing.obj_val.at("status").str_val == "BackendUnavailable");
}
}  // namespace
