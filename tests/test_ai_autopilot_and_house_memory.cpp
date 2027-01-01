// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#include "kr/ai_autopilot_setup.hpp"
#include "kr/ai_house_style_learner.hpp"
#include "kr/ai_project_memory.hpp"

#include <catch2/catch_test_macros.hpp>

#include <algorithm>
#include <chrono>
#include <fstream>
#include <future>
#include <iterator>
#include <random>
#include <stdexcept>
#include <tuple>

namespace {
using namespace kr::ai_autopilot;
using namespace kr::ai_house_style;
namespace fs = std::filesystem;
namespace pack = kr::ai_hrpack;

struct Scratch {
    fs::path root = fs::canonical(fs::temp_directory_path()) / ("hr-local-" + std::to_string(std::random_device{}()));
    Scratch() { REQUIRE(fs::create_directory(root)); }
    ~Scratch() {
        std::error_code ec;
        fs::remove_all(root, ec);
    }
};

void check_labels(const SetupView& view) {
    CHECK_FALSE(view.advanced);
    for (auto label : {view.recommendation, view.status, view.pack_badge, view.sandbox_badge,
                       view.speed_label, view.delay_label, view.memory_label}) {
        CHECK_FALSE(label.empty());
        for (auto term : {"Item 634", "GGUF", "imatrix", "KV quant", "--n-cpu-moe", "MoE", "TTFT", "VRAM"})
            CHECK(label.find(term) == label.npos);
    }
}

TEST_CASE("The pinned graph scores and ranks offline before any language model", "[autopilot]") {
    HardwareAutoPilot setup({{8}});
    const auto view = setup.view();
#ifndef KR_TEST_ED25519
    CHECK_FALSE(view.offline_ready);
    CHECK_THROWS(setup.score_offline({}));
    return;
#endif
    CHECK(view.offline_ready);
    CHECK(view.phase == Phase::Idle);
    CHECK_FALSE(view.pack_verified);
    CHECK_FALSE(view.sandbox_enforced);
    CHECK_FALSE(setup.report_runtime(true, true));
    check_labels(view);
    std::string bytes(setup.embedded_pack());
    REQUIRE(bytes.size() < 5'000'000);
    CHECK_FALSE(setup.verify_micro_pack(bytes.substr(0, 8)));
    bytes.front() ^= 1;
    CHECK_FALSE(setup.verify_micro_pack(bytes));
    bytes.front() ^= 1;
    REQUIRE(setup.verify_micro_pack(bytes));
    bytes.back() ^= 1;
    CHECK_FALSE(setup.verify_micro_pack(bytes));
    CHECK_FALSE(setup.verify_micro_pack(std::string(5 * 1024 * 1024 + 1, 'x')));

    kr::Board board;
    board.layers = {{"front"}, {"back"}};
    board.boundaries = {{{0, 0}, {8000, 0}, {8000, 8000}, {0, 8000}}};
    board.pads.resize(8);
    for (auto& pad : board.pads) {
        pad.pos = {7500, 500};
        pad.copper.push_back({0, kr::Shape::circle(pad.pos, 25)});
    }
    const auto map = setup.score_offline(board);
    REQUIRE(map.pressure.size() == 128);
    REQUIRE(map.priority.size() == map.pressure.size());
    CHECK(map.priority.front() == 7);
    CHECK(map.pressure[7] > map.pressure[6]);
    CHECK(map.pressure[6] > 0);
    CHECK(map.pressure[15] == map.pressure[6]);
    CHECK(map.pressure[8] == 0);
    CHECK(map.pressure[71] == 0);
    for (int threads : {1, 4}) {
        std::vector<std::future<Heatmap>> jobs;
        for (int i = 0; i < threads; ++i)
            jobs.push_back(std::async(std::launch::async, [&] { return setup.score_offline(board); }));
        for (auto& job : jobs) {
            auto replay = job.get();
            CHECK(replay.priority == map.priority);
            CHECK(replay.pressure == map.pressure);
        }
    }
}

TEST_CASE("One hardware recommendation locks verified precision and hides knobs", "[autopilot]") {
    Hardware metal{{64, 0, true}, true};
    Hardware vulkan{{16, 10}, false, true};
    Hardware npu{{16}, false, false, true, true};
    Hardware cpu{{8}}, lite{{6}};
    for (auto [hw, backend, tier] : {
             std::tuple{metal, Backend::Metal, Tier::ProMoe30B_A3B},
             std::tuple{vulkan, Backend::Vulkan, Tier::Pro8B},
             std::tuple{npu, Backend::FastFlowLM, Tier::Fast4B},
             std::tuple{cpu, Backend::Cpu, Tier::Fast4B},
             std::tuple{lite, Backend::Cpu, Tier::MicroOnnx}}) {
        HardwareAutoPilot pilot(hw);
        REQUIRE(pilot.view(true).advanced.has_value());
        CHECK(pilot.preset().backend == backend);
        CHECK(pilot.preset().tier == tier);
        CHECK(pilot.preset().precision == Precision::FP16);
        CHECK(pilot.preset().archive.ends_with(".hrpack"));
        check_labels(pilot.view());
        CHECK_THROWS_AS(HardwareAutoPilot(hw, Precision::Q4_0, true), std::invalid_argument);
        CHECK_THROWS_AS(HardwareAutoPilot(hw, Precision::Q8_0), std::invalid_argument);
        if (tier != Tier::MicroOnnx)
            CHECK_THROWS_AS(HardwareAutoPilot(hw, Precision::Q8_0, true), std::invalid_argument);
    }
    CHECK(HardwareAutoPilot(lite, Precision::Q8_0, true).preset().precision == Precision::Q8_0);
    npu.flm_trusted = false;
    CHECK(HardwareAutoPilot(npu).preset().backend == Backend::Cpu);
    HardwareAutoPilot offline(Hardware{});
    CHECK(offline.view().offline_ready == offline.verify_micro_pack(offline.embedded_pack()));
    CHECK(offline.view().phase == Phase::OfflineOnly);
    CHECK(offline.preset().archive.empty());
    CHECK_FALSE(offline.install_on_worker({}));
    check_labels(offline.view());
}

struct Archive : Scratch {
    std::string message;
    Install job;
    Archive(bool qualified = true) {
        job.archive = root / "Fast.hrpack";
        job.destination = root / "installed";
        job.pack_id = "fast";
        job.version = "v1";
        fs::create_directory(root / "source");
        std::ofstream(root / "source" / "weights", std::ios::binary) << std::string(300, 'w');
        // Test double for the trusted host keyring, bound to the signed bytes.
        pack::create_hrpack(root / "source", job.archive,
            {"fast", "v1", "Fast4B", {"GGUF"}, "MIT", "key", true, qualified, 128},
            [&](auto, auto bytes) { message = bytes; return std::string(64, 's'); });
        job.verify_ed25519 = [&](auto key, auto bytes, auto signature) {
            return key == "key" && bytes == message && signature == std::string(64, 's');
        };
    }
};

TEST_CASE("Only a qualified signed pack with intact payload authorizes loading", "[autopilot]") {
    HardwareAutoPilot setup({{8}});
    Archive archive;
    auto& job = archive.job;
    SECTION("Unchecked signature") { job.verify_ed25519 = {}; }
    SECTION("Invalid signature") { archive.message.clear(); }
    SECTION("Different catalog entry") { job.pack_id = "another"; }
    SECTION("Wrong tier") {
        HardwareAutoPilot other({{6}});
        CHECK_FALSE(other.install_on_worker(job));
        CHECK_FALSE(other.view().pack_verified);
        return;
    }
    SECTION("Qualification missing") {
        Archive experimental(false);
        CHECK_FALSE(setup.install_on_worker(experimental.job));
        CHECK_FALSE(fs::exists(experimental.job.destination));
        return;
    }
    SECTION("Payload changed after signing") {
        std::fstream out(job.archive, std::ios::binary | std::ios::in | std::ios::out);
        out.seekp(-1, std::ios::end);
        out.put('x');
    }
    CHECK_FALSE(setup.install_on_worker(job));
    CHECK_FALSE(setup.report_runtime(true, true));
    const auto view = setup.view();
    CHECK(view.phase == Phase::Failed);
    CHECK_FALSE(view.pack_verified);
    CHECK_FALSE(view.sandbox_enforced);
    if (!job.verify_ed25519) CHECK(view.signature == pack::SignatureStatus::Unchecked);
    if (archive.message.empty()) CHECK(view.signature == pack::SignatureStatus::Invalid);
    CHECK_FALSE(fs::exists(job.destination));
    check_labels(view);
}

TEST_CASE("A paused transfer resumes by verified chunk and runtime badges follow evidence", "[autopilot]") {
    Archive archive;
    auto& job = archive.job;
    job.transfer = pack::plan_transfer(job.archive, 128);
    std::ifstream in(job.archive, std::ios::binary);
    const std::string payload((std::istreambuf_iterator<char>(in)), {});
    job.archive = archive.root / "resumed.hrpack";
    HardwareAutoPilot paused({{8}}), resumed({{8}});
    job.fetch_chunk = [&](std::size_t i) {
        if (i == 1) paused.cancel();
        return payload.substr(i * 128, 128);
    };
    CHECK_FALSE(paused.install_on_worker(job));
    CHECK(paused.view().phase == Phase::Cancelled);
    CHECK(paused.view().received_bytes == 256);
    CHECK_FALSE(paused.view().pack_verified);
    std::vector<std::size_t> requests;
    job.fetch_chunk = [&](std::size_t i) {
        requests.push_back(i);
        check_labels(resumed.view());
        return payload.substr(i * 128, 128);
    };
    REQUIRE(resumed.install_on_worker(job));
    REQUIRE_FALSE(requests.empty());
    CHECK(requests.front() == 2);
    CHECK(resumed.view().received_bytes == payload.size());
    CHECK(resumed.view().total_bytes == payload.size());
    CHECK(resumed.view().phase == Phase::Loading);
    CHECK(resumed.view().pack_verified);
    CHECK(resumed.view().signature == pack::SignatureStatus::Verified);
    CHECK_FALSE(resumed.view().sandbox_enforced);
    check_labels(resumed.view());
    CHECK_FALSE(resumed.install_on_worker(job));
    REQUIRE(resumed.report_runtime(true, true, {24, 72, 8000}));
    auto live = resumed.view();
    CHECK(live.phase == Phase::Streaming);
    CHECK(live.sandbox_enforced);
    CHECK(live.gauges.tokens_per_second == 24);
    CHECK(live.gauges.first_token_ms == 72);
    CHECK(live.gauges.vram_bytes == 8000);
    check_labels(live);
    CHECK(resumed.report_runtime(true, true, {-1, 4, 9}));
    CHECK(resumed.view().gauges.tokens_per_second == 24);
    CHECK_FALSE(resumed.report_runtime(true, false));
    CHECK_FALSE(resumed.view().sandbox_enforced);
    CHECK(resumed.view().phase == Phase::Failed);
}

TEST_CASE("Cancellation while verifying cannot start a load or turn a badge green", "[autopilot]") {
    Archive archive;
    HardwareAutoPilot setup({{8}});
    archive.job.verify_ed25519 = [&](auto, auto, auto) {
        const auto frame = setup.view();
        CHECK(frame.phase == Phase::Verifying);
        CHECK_FALSE(frame.pack_verified);
        check_labels(frame);
        setup.cancel();
        return true;
    };
    CHECK_FALSE(setup.install_on_worker(archive.job));
    CHECK(setup.view().phase == Phase::Cancelled);
    CHECK_FALSE(setup.view().pack_verified);
    CHECK_FALSE(fs::exists(archive.job.destination));
}

TEST_CASE("UI acknowledges mid-stream cancel without waiting on the worker", "[autopilot]") {
    Archive archive;
    HardwareAutoPilot setup({{8}});
    std::promise<bool> started;
    auto ready = started.get_future();
    std::promise<void> release;
    auto signal = release.get_future();
    auto worker = std::async(std::launch::async, [&] {
        started.set_value(setup.install_on_worker(archive.job) && setup.report_runtime(true, true));
        signal.wait();
        return setup.report_runtime(true, true, {100, 42, 500});
    });
    const bool streaming = ready.get();
    const auto begin = std::chrono::steady_clock::now();
    setup.cancel();
    const auto frame = setup.view();
    const auto elapsed = std::chrono::steady_clock::now() - begin;
    release.set_value();
    CHECK(streaming);
    CHECK_FALSE(worker.get());
    CHECK(elapsed < std::chrono::milliseconds(100));
    CHECK(frame.phase == Phase::Cancelled);
    CHECK_FALSE(frame.sandbox_enforced);
    check_labels(frame);
}

using K = EntryKind;
TEST_CASE("Inspector edits, exports and erases every workspace preference", "[house-memory]") {
    Scratch project;
    Learner learner(project.root, "board");
    const MemoryEntry size{K::Preference, "passive_floor", "0603"};
    CHECK_FALSE(learner.upsert_entry(size));
    CHECK_FALSE(learner.delete_entry(size.kind, size.key));
    CHECK(learner.list_entries().empty());
    learner.set_learning_opt_in(true);
    REQUIRE(learner.upsert_entry(size));
    REQUIRE(learner.upsert_entry({size.kind, size.key, "0805"}));
    REQUIRE(learner.upsert_entry({K::Preference, "fab_profile", "four_layer"}));
    REQUIRE(learner.upsert_entry({K::Preference, "clearance_um", "180"}));
    REQUIRE(learner.upsert_entry({K::ApprovedPart, "regulator", "ABC-123"}));
    REQUIRE(learner.upsert_entry({K::Erratum, "rev1", "Move \"C3\"\nnext to U1"}));
    REQUIRE(learner.upsert_entry({K::Notes, "notes", "local only"}));
    REQUIRE(learner.upsert_entry({K::Observed, "clearance_um", "150"}));
    REQUIRE(learner.upsert_entry({K::Feedback, "footprint-move/placement", {}, {1, 2, 3}}));
    REQUIRE(learner.upsert_entry({K::AutoFix, "reroute", "rejected"}));
    CHECK(learner.resolve({}).values.passive_floor == "0805");
    CHECK(learner.resolve({}).values.clearance_um == 180);
    ProjectRules rules;
    rules.required.clearance_um = 225;
    CHECK(learner.resolve(rules).values.clearance_um == 225);
    CHECK(learner.export_profile().find("ABC-123") == std::string::npos);
    CHECK(learner.export_json().find("ABC-123") != std::string::npos);
    const auto rows = learner.list_entries();
    REQUIRE(rows.size() == 9);
    Learner copy(project.root, "board");
    copy.set_learning_opt_in(true);
    CHECK_FALSE(copy.upsert_entry(size)); // cannot overwrite an unread workspace
    REQUIRE(copy.load());
    CHECK(copy.export_json() == learner.export_json());
    CHECK(copy.list_entries() == rows);
    for (const auto& row : rows) {
        REQUIRE(copy.delete_entry(row.kind, row.key));
        CHECK_FALSE(copy.delete_entry(row.kind, row.key));
    }
    REQUIRE(learner.load());
    CHECK(learner.list_entries().empty());
    REQUIRE(learner.upsert_entry(size));
    REQUIRE(learner.reset_workspace());
    CHECK_FALSE(copy.load());
    CHECK(learner.list_entries().empty());
}

TEST_CASE("Workspace file and contents bind to both canonical root and ID", "[house-memory]") {
    Scratch a, b;
    const std::string id = "../shared";
    const auto source = kr::ai_memory::workspace_profile(a.root, id);
    CHECK(source.file.parent_path() == fs::canonical(a.root));
    CHECK(source.binding.size() == 64);
    CHECK(kr::ai_memory::workspace_profile(a.root / ".", id).binding == source.binding);
    CHECK_THROWS_AS(kr::ai_memory::workspace_profile(a.root, ""), std::invalid_argument);
    Learner first(a.root, id);
    first.set_learning_opt_in(true);
    REQUIRE(first.upsert_entry({K::Erratum, "private", "do not copy"}));
    for (const auto& [root, name] : {std::pair{b.root, id}, std::pair{a.root, std::string("second")}}) {
        Learner other(root, name);
        other.set_learning_opt_in(true);
        CHECK_FALSE(other.load());
        const auto destination = kr::ai_memory::workspace_profile(root, name);
        CHECK(destination.binding != source.binding);
        fs::copy_file(source.file, destination.file);
        CHECK_FALSE(other.load());
        CHECK(other.list_entries().empty());
        REQUIRE(other.reset_workspace());
        REQUIRE(first.load());
    }
}

TEST_CASE("Rejected patterns immediately lose priority and edits replace stale feedback", "[house-memory]") {
    Scratch project;
    Learner learner(project.root, "one");
    learner.set_learning_opt_in(true);
    const FixCandidate fix{FixStrategyKind::CleanReroute, Discipline::Routing, Verification::Verified};
    auto unsafe = fix;
    unsafe.verification = Verification::Rejected;
    const std::vector<AutoFixCandidate> choices{{fix, "a"}, {fix, "b"}, {fix, "c"}, {fix, "d"}, {unsafe, "b"}};
    auto rank = [&] { return learner.rerank_autofix_candidates(choices); };
    CHECK(rank().front().input_index == 0);
    REQUIRE(learner.record_feedback({fix.strategy, fix.discipline, Decision::Accepted}));
    REQUIRE(learner.save()); // a new scoped writer can edit its own file without reopening
    REQUIRE(learner.upsert_entry({K::AutoFix, "a", "rejected"}));
    CHECK(rank().front().input_index == 1);
    REQUIRE(learner.upsert_entry({K::AutoFix, "c", "tweaked"}));
    REQUIRE(learner.upsert_entry({K::AutoFix, "b", "accepted"}));
    auto result = rank();
    CHECK(result == rank());
    CHECK(result[0].input_index == 1);
    CHECK(result[1].input_index == 2);
    CHECK(result[2].input_index == 3);
    CHECK(result[3].input_index == 0);
    CHECK_FALSE(result[4].eligible);
    REQUIRE(learner.upsert_entry({K::AutoFix, "b", "rejected"}));
    CHECK(rank()[0].input_index == 2);
    REQUIRE(learner.delete_entry(K::AutoFix, "a"));
    CHECK(rank()[1].input_index == 0);
    learner.set_learning_opt_in(false);
    CHECK(rank()[0].input_index == 0);
    CHECK(learner.list_entries().empty());
    CHECK(learner.export_json().empty());
    learner.set_learning_opt_in(true);
    REQUIRE(learner.reset_workspace());
    CHECK(rank()[0].score == 0);
}

TEST_CASE("Malformed or oversized edits leave the persisted inspector unchanged", "[house-memory]") {
    Scratch project;
    Learner learner(project.root, "ID");
    learner.set_learning_opt_in(true);
    const auto before = learner.export_json();
    for (const MemoryEntry& row : std::vector<MemoryEntry>{
             {K::Preference, "passive_floor", "bad"}, {K::Preference, "clearance_um", "0"},
             {K::Preference, "clearance_um", "13mm"}, {K::Observed, "unknown", "x"},
             {K::Notes, "other", "x"}, {K::ApprovedPart, "", "x"}, {K::Erratum, "rev", ""},
             {K::AutoFix, "hidden\npattern", "rejected"}, {K::AutoFix, "trailing ", "accepted"},
             {K::AutoFix, "fix", "maybe"}, {K::Feedback, "unknown", {}, {1, 1, 1}},
             {K::Feedback, "clean-reroute/routing", {}, {-1, 1, 1}}})
        CHECK_FALSE(learner.upsert_entry(row));
    CHECK(learner.export_json() == before);
    for (int i = 0; i < 15; ++i)
        REQUIRE(learner.upsert_entry({K::Erratum, std::to_string(i), std::string(2048, 'a')}));
    CHECK_FALSE(learner.upsert_entry({K::Erratum, "large", std::string(2048, 'x')}));
    REQUIRE(learner.load());
    CHECK(learner.list_entries().size() == 15);
}
} // namespace
