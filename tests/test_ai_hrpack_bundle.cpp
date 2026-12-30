// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#include "kr/ai_hrpack_bundle.hpp"
#include "kr/input_sha256.hpp"
#include "strict_json.hpp"

#include <catch2/catch_test_macros.hpp>
#include <catch2/matchers/catch_matchers_string.hpp>

#include <algorithm>
#include <chrono>
#include <cmath>
#include <fstream>
#include <iterator>
#include <limits>
#include <random>

namespace {
namespace fs = std::filesystem;
using namespace kr::ai_hrpack;
using kr::input_sha256;
using std::string;
using std::string_view;

Metadata metadata(string id = "A") {
    return {std::move(id), "1.0", "Fast4B", {"ONNX", "GGUF"}, "Apache-2.0", "offline",
            true, true, 64};
}

// Deterministic test double for the host keyring. Pin the exact signed bytes
// and key ID so any change in either or in the returned token is rejected.
struct Keyring {
    string pinned;
    Sign sign;
    Verify verify;

    Keyring() {
        sign = [this](string_view id, string_view bytes) {
            REQUIRE(id == "offline");
            pinned = bytes;
            return string(64, '\x93');
        };
        verify = [this](string_view id, string_view bytes, string_view signature) {
            return id == "offline" && bytes == pinned && signature == string(64, '\x93');
        };
    }
};

void write(const fs::path& path, string_view data) {
    std::ofstream out(path, std::ios::binary);
    out.exceptions(std::ios::failbit | std::ios::badbit);
    out << data;
    out.close();
}

string read(const fs::path& path) {
    std::ifstream in(path, std::ios::binary);
    REQUIRE(in.is_open());
    return {std::istreambuf_iterator<char>(in), {}};
}

struct Tree {
    fs::path base = fs::canonical(fs::temp_directory_path()) / ("hrpack-" + std::to_string(std::random_device{}()));
    fs::path root = base / "source", pack = base / "a.hrpack", dest = base / "installed";
    fs::path copy = base / "b.hrpack", part = base / "b.hrpack.part", state = base / "b.hrpack.part.json";
    Keyring key;
    string payload;

    Tree() {
        REQUIRE(fs::create_directory(base));
        fs::create_directories(root / "weights");
        for (int i = 0; i < 440; ++i) payload += static_cast<char>(i);
        write(root / "weights/data.bin", payload);
        write(root / "license", "notice");
        write(root / "empty", "");
    }
    ~Tree() {
        std::error_code ec;
        fs::remove_all(base, ec);
    }
    void build(Metadata m = metadata()) { create_hrpack(root, pack, m, key.sign); }
    Inspection extract(bool experimental = false) {
        return extract_and_verify_hrpack(pack, dest, key.verify, experimental);
    }
    void clean() const {
        CHECK_FALSE(fs::exists(dest));
        CHECK_FALSE(fs::exists(base / "installed.staging"));
    }
};

TEST_CASE("HRPK0001 signs sorted canonical metadata and streams regular files", "[hrpack]") {
    Tree t;
    t.build();
    auto m = metadata();
    std::reverse(m.formats.begin(), m.formats.end());
    create_hrpack(t.root, t.copy, m, t.key.sign);
    const auto bytes = read(t.pack);
    CHECK(bytes.starts_with("HRPK0001"));
    CHECK(bytes == read(t.copy));
    CHECK(input_sha256(bytes) == input_sha256(read(t.copy)));
    CHECK(inspect_hrpack(t.pack).signature == SignatureStatus::Unchecked);
    auto info = inspect_hrpack(t.pack, t.key.verify);
    CHECK(info.signature == SignatureStatus::Verified);
    CHECK(info.metadata.spdx_license == "Apache-2.0");
    CHECK(info.metadata.item634_qualified);
    CHECK(info.payload_bytes == 446);
    REQUIRE(info.files.size() == 3);
    CHECK(info.files.front().sha256 == input_sha256(""));
    CHECK(info.files.back().path == "weights/data.bin");
    CHECK(info.files.back().sha256 == input_sha256(t.payload));
    CHECK(info.files.back().chunk_sha256.size() == 7);
    t.clean();
    REQUIRE(t.extract().label == "RELEASE APPROVED");
    CHECK(read(t.dest / "weights/data.bin") == t.payload);
    CHECK(read(t.dest / "license") == "notice");
    CHECK(read(t.dest / "empty").empty());
    REQUIRE_THROWS_WITH(t.extract(), "destination exists");
    CHECK(read(t.dest / "weights/data.bin") == t.payload);
    REQUIRE_THROWS(t.build());
}

TEST_CASE("Pack creation rejects unsafe input and never publishes a changing source", "[hrpack]") {
    Tree t;
    auto m = metadata();
    SECTION("tier") { m.model_tier = "Other"; }
    SECTION("unknown format") { m.formats = {"raw"}; }
    SECTION("duplicate format") { m.formats = {"MLX", "MLX"}; }
    SECTION("missing license") { m.spdx_license.clear(); }
    SECTION("zero chunk") { m.chunk_size_bytes = 0; }
    SECTION("empty source") { fs::remove_all(t.root); fs::create_directory(t.root); }
    SECTION("bad signature length") { t.key.sign = [](auto, auto) { return "short"; }; }
    SECTION("source changed while signing") {
        t.key.sign = [&](auto, auto) {
            write(t.root / "license", "tamper");
            return string(64, 'a');
        };
    }
    SECTION("symlink") {
        std::error_code ec;
        fs::create_symlink(t.root / "license", t.root / "link", ec);
        if (ec) SKIP("File symlinks unavailable");
    }
    REQUIRE_THROWS(t.build(m));
    CHECK_FALSE(fs::exists(t.pack));
    CHECK_FALSE(fs::exists(t.base / "a.hrpack.staging"));
}

TEST_CASE("Pack import fails closed on corruption and preserves staging ownership", "[hrpack]") {
    Tree t;
    t.build();
    string bytes = read(t.pack);
    SECTION("one flipped bit reports its file and zero-based chunk") {
        bytes[bytes.size() - t.payload.size() + 3 * 64 + 5] ^= 1;
        write(t.pack, bytes);
        CHECK(inspect_hrpack(t.pack, t.key.verify).signature == SignatureStatus::Verified);
        REQUIRE_THROWS_WITH(t.extract(), "weights/data.bin chunk 3 SHA-256 mismatch");
    }
    SECTION("whole-file digest is checked independently") {
        bytes[bytes.find(input_sha256(t.payload))] ^= 1;
        t.key.pinned = bytes.substr(0, t.key.pinned.size());
        write(t.pack, bytes);
        REQUIRE_THROWS_WITH(t.extract(), "weights/data.bin whole-file SHA-256 mismatch");
    }
    SECTION("forged signature") {
        bytes[t.key.pinned.size() + 63] ^= 1;
        write(t.pack, bytes);
        CHECK(inspect_hrpack(t.pack, t.key.verify).signature == SignatureStatus::Invalid);
        REQUIRE_THROWS_WITH(t.extract(true), "Ed25519 signature not verified");
    }
    SECTION("metadata tamper") {
        bytes[bytes.find("Apache")] = 'B';
        write(t.pack, bytes);
        REQUIRE_THROWS_WITH(t.extract(), "Ed25519 signature not verified");
    }
    SECTION("missing trust provider") {
        REQUIRE_THROWS_WITH(extract_and_verify_hrpack(t.pack, t.dest, {}), "Ed25519 signature not verified");
    }
    SECTION("short header") { write(t.pack, "HRP"); REQUIRE_THROWS(t.extract()); }
    SECTION("wrong magic") { bytes[0] ^= 1; write(t.pack, bytes); REQUIRE_THROWS(t.extract()); }
    SECTION("oversized header") { bytes[11] = 2; write(t.pack, bytes); REQUIRE_THROWS(t.extract()); }
    SECTION("truncated payload") { bytes.pop_back(); write(t.pack, bytes); REQUIRE_THROWS(t.extract()); }
    SECTION("trailing data") { write(t.pack, bytes + "x"); REQUIRE_THROWS(t.extract()); }
    SECTION("stale staging tree") {
        fs::create_directory(t.base / "installed.staging");
        write(t.base / "installed.staging/keep", "intact");
        REQUIRE_THROWS(t.extract());
        CHECK(read(t.base / "installed.staging/keep") == "intact");
        return;
    }
    SECTION("symlink in output path") {
        std::error_code ec;
        fs::create_directory_symlink(t.root, t.base / "link", ec);
        if (ec) SKIP("Directory symlinks unavailable");
        REQUIRE_THROWS(extract_and_verify_hrpack(t.pack, t.base / "link/out", t.key.verify));
        CHECK_FALSE(fs::exists(t.root / "out"));
    }
    t.clean();
}

TEST_CASE("A valid signature cannot authorize unsafe paths or malformed manifests", "[hrpack]") {
    Tree t;
    t.build();
    const auto original = read(t.pack);
    const auto reject = [&](string_view from, string_view to) {
        string bytes = original;
        REQUIRE(bytes.find(from) != string::npos);
        bytes.replace(bytes.find(from), from.size(), to);
        const auto size = t.key.pinned.size() + to.size() - from.size();
        for (unsigned i = 0; i < 4; ++i) bytes[8 + i] = static_cast<char>((size - 12) >> (8 * i));
        const auto saved = t.key.pinned;
        t.key.pinned = bytes.substr(0, size);
        write(t.pack, bytes);
        REQUIRE_THROWS(t.extract());
        t.key.pinned = saved;
        t.clean();
    };
    for (auto path : {"../escape", "/escape", "a/../b", "C:/file", "dir\\\\file", "aux.bin", "COM1",
                      "a//b", "license", "a/./b", "a/.. /b", "a\\u0000b"})
        reject("weights/data.bin", path);
    CHECK_FALSE(fs::exists(t.base / "escape"));
    reject("Ed25519", "invalid");
    reject("\"chunk_size_bytes\":64", "\"chunk_size_bytes\":-1");
    reject("\"chunk_size_bytes\":64", "\"chunk_size_bytes\":4294967360");
    reject("\"chunk_size_bytes\":64", "\"chunk_size_bytes\":64,\"type\":\"symlink\"");
    reject("\"chunk_size_bytes\":64", "\"chunk_size_bytes\":64,\"chunk_size_bytes\":64");
    reject("\"formats\"", "\"missing\"");
    reject("\"ONNX\"", "42");
    reject(input_sha256(t.payload), "xx");
    reject("\"size_bytes\":440", "\"size_bytes\":64");
}

TEST_CASE("Experimental import requires explicit opt-in and retains the warning", "[hrpack]") {
    Tree t;
    auto m = metadata();
    m.release_approved = false;
    m.chunk_size_bytes = 37;
    m.pack_id = "trial \"local\"";
    t.build(m);
    const string label = "EXPERIMENTAL \xe2\x80\x94 NOT RELEASE APPROVED";
    CHECK(inspect_hrpack(t.pack).label == label);
    REQUIRE_THROWS_WITH(t.extract(), label);
    t.clean();
    CHECK(t.extract(true).label == label);
    CHECK(read(t.dest / "weights/data.bin") == t.payload);
}

TEST_CASE("Offline resume at 40 percent skips accepted chunks and retries bad data", "[hrpack]") {
    Tree t;
    t.build();
    const auto bytes = read(t.pack);
    const auto width = static_cast<std::uint32_t>((bytes.size() + 9) / 10);
    const auto plan = plan_transfer(t.pack, width);
    REQUIRE(plan.chunk_sha256.size() == 10);
    std::vector<int> requests(10);
    auto fetch = [&](std::size_t index) {
        ++requests.at(index);
        return bytes.substr(index * width, width);
    };
    {
        ResumableTransferState transfer(t.copy, plan);
        CHECK(transfer.byte_offset() == 0);
        for (std::size_t i = 0; i < 4; ++i) transfer.accept_chunk(i, fetch(i));
        CHECK(transfer.byte_offset() == 4 * width);
        CHECK(fs::exists(t.state));
        REQUIRE_THROWS_WITH(transfer.finish(), "transfer incomplete");
    }
    ResumableTransferState resumed(t.copy, plan);
    CHECK(resumed.byte_offset() == 4 * width);
    resumed.accept_chunk(0, "ignored");
    const auto saved = read(t.state);
    auto corrupt = fetch(4);
    corrupt[0] ^= 1;
    REQUIRE_THROWS_WITH(resumed.accept_chunk(4, corrupt), "transfer chunk 4 SHA-256 mismatch");
    REQUIRE_THROWS(resumed.accept_chunk(4, ""));
    REQUIRE_THROWS(resumed.accept_chunk(10, ""));
    CHECK(read(t.state) == saved);
    CHECK_FALSE(resumed.completed_chunks()[4]);
    resumed.accept_chunk(8, fetch(8));
    CHECK(resumed.byte_offset() == 4 * width);
    for (std::size_t i = 0; i < requests.size(); ++i)
        if (!resumed.completed_chunks()[i]) resumed.accept_chunk(i, fetch(i));
    for (std::size_t i = 0; i < requests.size(); ++i) CHECK(requests[i] == (i == 4 ? 2 : 1));
    CHECK(resumed.byte_offset() == bytes.size());
    resumed.finish();
    CHECK_FALSE(fs::exists(t.part));
    CHECK_FALSE(fs::exists(t.state));
    CHECK(read(t.copy) == bytes);
    CHECK(input_sha256(read(t.copy)) == input_sha256(bytes));
    CHECK(extract_and_verify_hrpack(t.copy, t.dest, t.key.verify).signature == SignatureStatus::Verified);
}

TEST_CASE("Stale transfer checkpoints cannot silently mark chunks complete", "[hrpack]") {
    Tree t;
    t.build();
    REQUIRE_THROWS(plan_transfer(t.pack, 0));
    auto plan = plan_transfer(t.pack, 128);
    {
        ResumableTransferState transfer(t.copy, plan);
        transfer.accept_chunk(0, read(t.pack).substr(0, 128));
    }
    SECTION("different plan") { plan.chunk_sha256.front() = input_sha256("other pack"); }
    SECTION("malformed plan") { plan.chunk_sha256.pop_back(); }
    SECTION("missing bytes") { fs::resize_file(t.part, 1); }
    SECTION("damaged bitmap") {
        auto json = read(t.state);
        json[json.find("10000")] = '0';
        write(t.state, json);
    }
    SECTION("truncated state") { write(t.state, "{"); }
    SECTION("partial without checkpoint") { fs::remove(t.state); }
    REQUIRE_THROWS(ResumableTransferState(t.copy, plan));
    CHECK_FALSE(fs::exists(t.copy));
}

TEST_CASE("Transfer refuses modified partial files and retries checkpoint I/O", "[hrpack]") {
    Tree t;
    t.build();
    const auto plan = plan_transfer(t.pack, 4096);
    ResumableTransferState transfer(t.copy, plan);
    const auto bytes = read(t.pack);
    fs::create_directory(t.state);
    REQUIRE_THROWS(transfer.accept_chunk(0, bytes));
    CHECK(transfer.byte_offset() == 0);
    fs::remove(t.state);
    transfer.accept_chunk(0, bytes);
    REQUIRE(transfer.byte_offset() == bytes.size());
    fs::last_write_time(t.part, fs::last_write_time(t.part) - std::chrono::seconds(10));
    REQUIRE_THROWS_WITH(transfer.finish(), "partial file changed outside transfer");
    REQUIRE_THROWS_WITH(ResumableTransferState(t.copy, plan), "stale or corrupt checkpoint");
    CHECK_FALSE(fs::exists(t.copy));
}

std::vector<Probe> suite(std::size_t count) {
    std::vector<Probe> probes;
    for (std::size_t i = 0; i < count; ++i)
        probes.push_back({"board" + std::to_string(i), "family" + std::to_string(i), "value", i < 4, i == 7});
    return probes;
}

TEST_CASE("Local pack bench reports paired gains and deterministic offline reports", "[hrpack]") {
    auto a = metadata(), b = metadata("B<&>\n");
    b.model_tier = "Pro8B_14B";
    const auto probes = suite(8);
    const auto run = [&] {
        return compare_packs(a, b, probes, [](const Metadata& pack, const Probe& p) {
            const bool better = pack.model_tier == "Pro8B_14B";
            const double rank = p.board.back() - '0';
            return Observation{better, better || rank == 1, p.should_refuse || (!better && rank == 5),
                               0, rank + 1, 100 - rank};
        });
    };
    const auto r = run();
    CHECK(r.wins == 8);
    CHECK(r.losses == 0);
    CHECK(r.ties == 0);
    CHECK(r.p_value == 0.00390625);
    CHECK(r.a.verified_accuracy == 0);
    CHECK(r.b.verified_accuracy == 1);
    CHECK(r.a.numerical_accuracy == 0.25);
    CHECK(r.b.numerical_accuracy == 1);
    CHECK(r.a.refusal_precision == 0.5);
    CHECK(r.b.refusal_precision == 1);
    CHECK(r.b.median_ttft_ms == 4.5);
    CHECK(r.b.median_tokens_per_sec == 96.5);
    CHECK(r.b.unsupported_claims == 0);
    CHECK(r.item634_pass);
    CHECK(r.recommend_b);
    CHECK(r.reasons.empty());
    const auto json = comparison_json(r), html = comparison_html(r);
    CHECK(json == comparison_json(run()));
    CHECK(json.find("B<&>\\u000a") != string::npos);
    CHECK(html == comparison_html(run()));
    kr::detail::JsonValue parsed;
    string error;
    REQUIRE(kr::detail::StrictJsonParser(json).parse(parsed, error));
    CHECK(parsed.obj_val.at("schema_version").int_val == 1);
    CHECK(parsed.obj_val.at("p_value").num_val == 0.00390625);
    CHECK(html.find("B&lt;&amp;&gt;") != string::npos);
    CHECK(html.find("Recommend Pack B") != string::npos);
    CHECK(html.find("0.00390625") != string::npos);
}

TEST_CASE("Item 634 blocks a single regression even with a significant gain", "[hrpack]") {
    auto a = metadata(), b = metadata("B");
    auto probes = suite(10);
    string reason;
    Observation x, y{true};
    SECTION("one unsupported claim") {
        y.unsupported_claims = 1;
        reason = "Unsupported claims on board0 / value (1)";
    }
    SECTION("one known fact") {
        x.verified = true;
        y.verified = false;
        reason = "Verified fact regression on board0 / value";
    }
    SECTION("one numerical regression") {
        x.numerical_correct = true;
        reason = "Numerical regression on board0 / value";
    }
    SECTION("one refusal regression") {
        probes[0].should_refuse = true;
        x.refused = true;
        reason = "Refusal regression on board0 / value";
    }
    SECTION("qualification") {
        b.item634_qualified = false;
        reason = "Pack B lacks Item 634 qualification";
    }
    SECTION("release") {
        b.release_approved = false;
        reason = "Pack B is not release approved";
    }
    const auto r = compare_packs(a, b, probes, [&](const Metadata& m, const Probe& p) {
        if (p.board == "board0") return m.pack_id == "A" ? x : y;
        return Observation{m.pack_id == "B"};
    });
    CHECK(r.p_value < 0.05);
    CHECK(r.b.unsupported_claims == y.unsupported_claims);
    CHECK_FALSE(r.item634_pass);
    CHECK_FALSE(r.recommend_b);
    REQUIRE(r.reasons.size() == 1);
    CHECK(r.reasons.front() == reason);
    CHECK(comparison_json(r).find(reason) != string::npos);
    CHECK(comparison_html(r).find(reason) != string::npos);
}

TEST_CASE("Families vote once and ties do not inflate paired significance", "[hrpack]") {
    const auto a = metadata(), b = metadata("B");
    auto probes = suite(9);
    for (auto& p : probes) p.family = "shared";
    probes.back().family.clear();
    auto r = compare_packs(a, b, probes, [](const Metadata& m, const Probe& p) {
        return Observation{m.pack_id == "B" && !p.family.empty()};
    });
    CHECK(r.wins == 1);
    CHECK(r.ties == 1);
    CHECK(r.p_value == 0.5);
    CHECK_FALSE(r.recommend_b);
    const auto tie = compare_packs(a, b, probes, [](auto&, auto&) { return Observation{}; });
    CHECK(tie.p_value == 1);
    CHECK_FALSE(tie.recommend_b);
    const auto large = compare_packs(a, b, suite(1101), [](const Metadata& m, const Probe& p) {
        return Observation{(m.pack_id == "B") == (std::stoi(p.board.substr(5)) < 551)};
    });
    CHECK(large.wins == 551);
    CHECK(large.losses == 550);
    CHECK(std::abs(large.p_value - 0.5) < 1e-12);
    REQUIRE_THROWS(compare_packs(a, b, {}, {}));
    probes.push_back(probes.front());
    REQUIRE_THROWS(compare_packs(a, b, probes, [](auto&, auto&) { return Observation{}; }));
    REQUIRE_THROWS(compare_packs(a, b, probes, [](auto&, auto&) {
        Observation o;
        o.ttft_ms = std::numeric_limits<double>::infinity();
        return o;
    }));
}
}  // namespace
