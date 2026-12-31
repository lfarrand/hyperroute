// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#include "kr/ai_fastpath_prefix_delta.hpp"
#include "kr/ai_progressive_verify.hpp"
#include "kr/gui_ai_trust_persistence.hpp"
#include "kr/input_sha256.hpp"

#include <catch2/catch_test_macros.hpp>

#include <atomic>
#include <chrono>
#include <fstream>
#include <limits>
#include <stdexcept>
#include <thread>
#include <tuple>

namespace {
namespace fast = kr::ai_fastpath;
namespace slot = kr::ai_kv_offload;
namespace deep = kr::ai_progressive;
namespace gui = kr::gui_ai_trust;
using namespace std::chrono_literals;
using kr::input_sha256;

fast::BoardIndex board() {
    fast::BoardIndex b;
    b.revision = fast::digest({});
    b.pin_nets = {{{"U3", "14"}, {"VCC"}}, {{"U3", "1"}, {"GND"}},
                  {{"J1", "A2"}, {"D+"}}, {{"X1", "3"}, {"A", "B"}}};
    b.via_counts = {{"GND", 13}, {"VCC", 0}, {"D+", 2}, {"VREF", 5}};
    b.capacitors = {{{"0402", "100nF"}, {"C5", "C1"}}, {{"0603", "1uF"}, {"C8"}},
                    {{"0201", "2pF"}, {}}};
    b.solver = fast::BoardIndex::SolverCache{b.revision.electrical_topology_sha256,
                                            {{"T3", 25001}, {"T1", 25000}, {"T2", 9000}}};
    return b;
}

TEST_CASE("Direct facts never wake the worker and uncertain questions never get invented answers") {
    auto b = board();
    unsigned workers = 0;
    const auto dispatch = [&](std::string_view prompt) {
        auto result = fast::query(b, prompt);
        if (result.route == fast::Route::EscalateToLocalAI) ++workers;
        return result;
    };
    const std::pair<const char*, const char*> facts[] = {
        {"Which net is U3 pin 14 on?", "VCC"}, {"Which net is U3 pin 1 on?", "GND"},
        {"which net is J1 pin A2 on", "D+"}, {"  WHICH NET IS U3 PIN 14 ON?  ", "VCC"},
        {"List all 0402 100nF caps", "C1, C5"}, {"List all 0603 1uF capacitors?", "C8"},
        {"list all 0201 2pF caps.", "None"}, {"List  all 0402 100nF capacitors", "C1, C5"},
        {"Count vias on GND", "13"}, {"Count vias on VCC?", "0"}, {"count vias on D+", "2"},
        {"COUNT VIAS ON VREF.", "5"}, {"Count\tvias on GND?", "13"},
        {"Which traces exceed 25 mV drop?", "T3"}, {"Which traces exceed 9 mV drop?", "T1, T3"},
        {"Which traces exceed 26 mV drop?", "None"}, {"Which traces exceed 0 mV drop", "T1, T2, T3"}};
    for (auto [prompt, answer] : facts) {
        CAPTURE(prompt);
        const auto result = dispatch(prompt);
        REQUIRE(result.route == fast::Route::Direct);
        REQUIRE(result.answer == answer);
        REQUIRE(result.badge().starts_with("Direct "));
        REQUIRE(result.elapsed < 10ms);
    }
    REQUIRE(workers == 0);
    const char* uncertain[] = {
        "", "   ", "Why is GND noisy?", "Count vias", "Count vias on GND and VCC",
        "Count vias on UNKNOWN", "Count vias on gnd", "Which net is U3 pin 1 on and why?",
        "Which net is X1 pin 3 on?", "Which net is U3 pin 5 on?", "Which pin is this?",
        "List all 0402 caps", "List all 0402 100NF caps", "Can I swap C1 with C5?",
        "Should I reduce the via count?", "Route this board", "Which traces exceed -1 mV drop?",
        "Which traces exceed 1x mV drop?", "Which traces exceed 25 MV drop?",
        "Which traces exceed 18446744073709551615 mV drop?", "Optimize drop vs cost"};
    for (const auto* prompt : uncertain) {
        CAPTURE(prompt);
        const auto result = dispatch(prompt);
        REQUIRE(result.answer.empty());
        REQUIRE(result.route == fast::Route::EscalateToLocalAI);
    }
    REQUIRE(workers == std::size(uncertain));
    b.revision.electrical_topology_sha256 = input_sha256("edit");
    REQUIRE(dispatch("Which traces exceed 0 mV drop?").answer.empty());
    b.solver.reset();
    REQUIRE(dispatch("Which traces exceed 0 mV drop?").answer.empty());
    b.revision = {};
    REQUIRE(dispatch("Count vias on GND").answer.empty());
}

TEST_CASE("Slot 0 preserves cosmetic edits and revokes actual leases on every electrical mutation") {
    fast::BoardFacts facts;
    fast::Prefix prefix;
    prefix.key = {input_sha256("model"), {}, input_sha256("rules"), input_sha256("pdf"), "q4_0"};
    prefix.full_prefix_tokens = 4096;
    unsigned prefills = 0;
    std::uint64_t bytes = 0;
    std::string type;
    slot::Slot0Manager manager({128, 0, {}}, {
        [&](const auto& k) { ++prefills; type = k.kv_quant_type; bytes = 16; return true; },
        [] { return slot::Snapshot(16); }, [&](auto s) { bytes = s.size(); return true; },
        [&] { bytes = 0; }, [&] { return bytes; }});
    const auto acquire = [&] {
        return fast::acquire(manager, fast::digest(facts), prefix, slot::Consumer::CopilotDrawer, 0);
    };
    auto use = acquire();
    REQUIRE(use.prefilled);
    REQUIRE(type == "f16");
    using F = fast::BoardFacts;
    for (auto member : {&F::silkscreen, &F::text, &F::viewport, &F::visibility}) {
        auto before = fast::digest(facts);
        facts.*member = "changed";
        auto after = fast::digest(facts);
        REQUIRE(before.cosmetic_annotation_sha256 != after.cosmetic_annotation_sha256);
        REQUIRE(before.electrical_topology_sha256 == after.electrical_topology_sha256);
        use = acquire();
        REQUIRE(use.reused_tokens == prefix.full_prefix_tokens);
        REQUIRE_FALSE(use.prefilled);
    }
    REQUIRE(prefills == 1);
    for (auto member : {&F::nets, &F::pads, &F::traces, &F::vias, &F::zones, &F::clearances,
                        &F::values, &F::mpns, &F::stackup, &F::rules}) {
        facts.*member = "edited";
        auto prior = use.lease;
        use = acquire();
        REQUIRE_FALSE(manager.release(prior, 0));
        REQUIRE(use.lease.result == slot::Acquisition::InvalidatedStale);
        REQUIRE(use.reused_tokens == 0);
        REQUIRE(use.prefilled);
    }
    REQUIRE(manager.telemetry().stale_invalidations == 10);
    REQUIRE(manager.release(use.lease, 0));
    const gui::Controls controls{
        [] { return true; },
        [&](auto target) { return target == gui::Mode::Ram && manager.offload_to_ram(); },
        [&](auto) { use = acquire(); return use.lease.id != 0; }};
    const auto yielded = gui::update(gui::Mode::Running, {true, 128, 0, 16, bytes}, controls);
    REQUIRE(yielded.mode == gui::Mode::Ram);
    REQUIRE(bytes == 0);
    REQUIRE(manager.telemetry().ram_kv_bytes == 16);
    REQUIRE(gui::update(yielded.mode, {false, 128, 16, 16, 16}, controls).mode == gui::Mode::Running);
    REQUIRE(bytes == 16);
    REQUIRE(use.reused_tokens == 4096);
    REQUIRE(use.lease.result == slot::Acquisition::RestoredFromRam);
    prefix.requested = kr::ai_kv_quant::KvQuantType::Q8_0;
    REQUIRE_THROWS_AS(acquire(), std::invalid_argument);
    prefix.qualification = {input_sha256("other"), true};
    REQUIRE_THROWS_AS(acquire(), std::invalid_argument);
    prefix.qualification.export_sha256 = prefix.key.model_pack_sha256;
    REQUIRE(acquire().prefilled);
    REQUIRE(type == "q8_0");
    prefix.cross_layer_sharing = true;
    REQUIRE_THROWS_AS(acquire(), std::invalid_argument);
    prefix.cross_layer_sharing = false;
    prefix.requested = kr::ai_kv_quant::KvQuantType::Q4_0;
    REQUIRE_THROWS_AS(acquire(), std::invalid_argument);
    facts.nets = "ab";
    facts.pads = "c";
    const auto key = fast::digest(facts);
    facts.nets = "a";
    facts.pads = "bc";
    REQUIRE(key.electrical_topology_sha256 != fast::digest(facts).electrical_topology_sha256);
}

using deep::Stage;
deep::Review approve(const deep::Draft&, std::stop_token) { return {true, {}}; }
deep::Proof proof(const deep::Draft& d, std::stop_token) {
    return {0, 50.125, 12.5, true, d.candidate == "better" ? 1.0 : 2.0};
}

deep::Result run(deep::Draft draft, deep::DeepReview review = approve, deep::Check check = proof) {
    std::function<void()> job;
    deep::Verification v(draft, [&](auto task) { job = std::move(task); }, review, check);
    v.poll(draft.revision);
    if (job) job();
    v.poll(draft.revision);
    return v.result();
}

TEST_CASE("Deep review checks both candidates and requires strict solver improvement") {
    deep::Draft draft{4, "patch", true};
    auto result = run(draft);
    REQUIRE(result.stage == Stage::Verified);
    REQUIRE(result.apply_allowed);
    REQUIRE(result.proof->drc_violations == 0);
    REQUIRE(result.proof->z0_ohm == 50.125);
    REQUIRE(result.proof->drop_mv == 12.5);
    const auto propose = [](const auto&, auto) { return deep::Review{true, "better"}; };
    result = run(draft, propose);
    REQUIRE(result.stage == Stage::Revised);
    REQUIRE(result.candidate == "better");
    REQUIRE(result.proof->cost == 1);
    REQUIRE(result.apply_allowed);
    result = run(draft, [](const auto&, auto) { return deep::Review{true, "equal"}; });
    REQUIRE(result.stage == Stage::Verified);
    REQUIRE(result.candidate == "patch");
    const auto bad = [](const auto& d, auto token) {
        auto p = proof(d, token);
        p.drc_violations = 1;
        return p;
    };
    result = run(draft, approve, bad);
    REQUIRE(result.stage == Stage::Retracted);
    REQUIRE(result.proof->drc_violations == 1);
    REQUIRE_FALSE(result.apply_allowed);
    REQUIRE(run(draft, propose, [&](const auto& d, auto t) {
        return d.candidate == "better" ? bad(d, t) : proof(d, t);
    }).stage == Stage::Retracted);
    REQUIRE(run(draft, [](const auto&, auto) { return deep::Review{}; }).stage == Stage::Retracted);
    REQUIRE(run(draft, approve, {}).stage == Stage::Retracted);
    REQUIRE(run(draft, approve, [](const auto&, auto) -> deep::Proof {
        throw std::runtime_error("solver failed");
    }).reason == "solver failed");
    deep::Verification failed(draft, [](auto) { throw std::runtime_error("queue closed"); }, approve, proof);
    REQUIRE(failed.result().stage == Stage::Retracted);
    REQUIRE(failed.result().reason == "queue closed");
    draft.edit = false;
    REQUIRE(run(draft).stage == Stage::Draft);
    for (auto flag : {&deep::Draft::uncertain, &deep::Draft::power, &deep::Draft::rf, &deep::Draft::high_speed}) {
        auto elevated = draft;
        elevated.*flag = true;
        result = run(elevated);
        REQUIRE(result.stage == Stage::Verified);
        REQUIRE_FALSE(result.apply_allowed);
        if (flag != &deep::Draft::uncertain) {
            REQUIRE(run(elevated, approve, [](const auto&, auto) {
                return deep::Proof{0, {}, {}, true, 0};
            }).stage == Stage::Retracted);
        }
    }
}

TEST_CASE("A blocked review cannot delay a frame, apply, or resurrect a cancelled or stale diff") {
    for (const bool esc : {false, true}) {
        std::promise<void> started;
        std::atomic<bool> saw_stop = false;
        std::atomic<int> checks = 0;
        std::jthread worker;
        std::string board_bytes = "untouched";
        deep::Verification v({10, "patch", true}, [&](auto task) { worker = std::jthread(std::move(task)); },
            [&](const auto&, std::stop_token token) {
                started.set_value();
                const auto until = std::chrono::steady_clock::now() + 2s;
                while (!token.stop_requested() && std::chrono::steady_clock::now() < until)
                    std::this_thread::yield();
                saw_stop = token.stop_requested();
                return deep::Review{true, {}};
            }, [&](const auto& d, auto t) { ++checks; return proof(d, t); });
        REQUIRE(started.get_future().wait_for(2s) == std::future_status::ready);
        REQUIRE(v.result().stage == Stage::Draft);
        REQUIRE(v.result().candidate == "patch");
        REQUIRE_FALSE(v.result().apply_allowed);
        const auto start = std::chrono::steady_clock::now();
        v.poll(10);
        v.poll(10);
        REQUIRE(std::chrono::steady_clock::now() - start < 10ms);
        REQUIRE(v.result().stage == Stage::Checking);
        if (esc) v.cancel();
        else v.board_changed(11);
        REQUIRE(v.result().stage == (esc ? Stage::Cancelled : Stage::StaleBoard));
        worker.join();
        v.poll(10);
        REQUIRE(saw_stop.load());
        REQUIRE(checks.load() == 0);
        REQUIRE_FALSE(v.result().apply_allowed);
        REQUIRE(v.result().stage == (esc ? Stage::Cancelled : Stage::StaleBoard));
        if (v.can_apply(10)) board_bytes = v.result().candidate;
        REQUIRE(board_bytes == "untouched");
    }
    std::function<void()> task;
    deep::Verification v({3, "patch", true}, [&](auto job) { task = std::move(job); }, approve, proof);
    task();
    v.poll(3);
    v.poll(3);
    REQUIRE(v.result().apply_allowed);
    v.board_changed(2);
    REQUIRE(v.result().stage == Stage::StaleBoard);
    REQUIRE_FALSE(v.result().apply_allowed);
}

TEST_CASE("Ribbon counts the union of moved, removed and added copper and every new DRC identity") {
    gui::GhostDiff diff;
    diff.before = {{"trace", false, {{-1000, 0, 1000, 1000}}}, {"removed", true, {{0, 0, 500, 500}}}};
    diff.after = {{"trace", false, {{0, 0, 2000, 1000}, {0, 1000, 1000, 2000}}},
                  {"via-a", true, {{0, 500, 500, 1000}}}, {"via-b", true, {{3000, 0, 3500, 500}}}};
    diff.drc_before = {"resolved", "old"};
    diff.drc_after = {"old", "old", "new"};
    diff.impedance_ohm = 49.75;
    auto r = gui::summarize(diff, {"trace", "removed", "via-a", "pad"});
    REQUIRE(r.touched_entity_ids == std::set<std::string>{"trace", "removed", "via-a", "via-b"});
    REQUIRE(r.dimmed_entity_ids == std::set<std::string>{"pad"});
    REQUIRE(r.touched_area_mm2 == 4.25);
    REQUIRE(r.via_delta == 1);
    REQUIRE(r.new_drc_violations == 2);
    REQUIRE(r.impedance_ohm == 49.75);
    REQUIRE(r.undo_steps == 1);
    diff.after.clear();
    REQUIRE(gui::summarize(diff, {}).via_delta == -1);
    diff.after.push_back({"bad", true, {}});
    REQUIRE_THROWS(gui::summarize(diff, {}));
    diff.after.front().footprint = {{0, 0, 0, 1}};
    REQUIRE_THROWS(gui::summarize(diff, {}));
    diff.impedance_ohm = std::numeric_limits<double>::quiet_NaN();
    REQUIRE_THROWS(gui::summarize(diff, {}));
}

TEST_CASE("The live privacy inspector refuses unknown, degraded or inconsistent evidence") {
    gui::Evidence e;
    auto& a = e.sandbox;
    a.sandbox_enforced = a.empty_environment = a.read_only_models = true;
    a.memory_bytes = 1024;
    a.timeout_ms = 10;
    a.app_container = a.seatbelt = a.seccomp = a.netns = true;
    e.hrpack_sha256 = input_sha256("pack");
    e.ed25519_verified = true;
    e.network_sockets = e.bytes_sent = 0;
    const auto click = [&] { return gui::inspect([&] { return e; }); };
    REQUIRE(click().offline_verified);
    REQUIRE(click().label.find("0 bytes sent") != std::string::npos);
    REQUIRE(click().evidence.hrpack_sha256 == e.hrpack_sha256);
    a.sandbox_enforced = false;
    REQUIRE_FALSE(click().offline_verified);
    REQUIRE(click().label.find("Offline Verified") == std::string::npos);
    a.sandbox_enforced = true;
    a.app_container = a.seatbelt = a.netns = false;
    REQUIRE_FALSE(click().offline_verified);
    a.app_container = a.seatbelt = a.netns = true;
    e.network_sockets = 1;
    REQUIRE_FALSE(click().offline_verified);
    e.network_sockets = 0;
    e.bytes_sent.reset();
    REQUIRE_FALSE(click().offline_verified);
    e.bytes_sent = 0;
    e.ed25519_verified = false;
    REQUIRE_FALSE(click().offline_verified);
    e.ed25519_verified = true;
    e.hrpack_sha256.clear();
    REQUIRE_FALSE(click().offline_verified);
    REQUIRE_FALSE(gui::inspect({}).offline_verified);
    REQUIRE_FALSE(gui::inspect([]() -> gui::Evidence { throw std::runtime_error("worker exited"); }).offline_verified);
}

TEST_CASE("Restart ignores interrupted saves, checks integrity and retains stale status across saves") {
    namespace fs = std::filesystem;
    const auto dir = fs::temp_directory_path() /
        ("hr-dd-" + std::to_string(std::chrono::steady_clock::now().time_since_epoch().count()));
    REQUIRE(fs::create_directory(dir));
    const auto path = dir / "session";
    const auto board_path = dir / "project.kicad_pcb";
    std::ofstream(board_path, std::ios::binary) << "original board";
    const auto board_hash = input_sha256("original board");
    REQUIRE_THROWS(gui::recover(path, board_path));
    gui::save(path, {});
    REQUIRE(gui::recover(path, board_path).conversations.empty());
    {
        gui::Session live{{"conversation\n1", std::string("two\0parts", 9)}, {"spec.pdf#page=3"},
                          {{board_hash, "move U3", false}, {board_hash, "add via", true}}};
        gui::save(path, live);
    }
    const auto interrupted = dir / "session.kr-tmp-interrupted";
    std::ofstream(interrupted) << "incomplete";
    auto recovered = gui::recover(path, board_path);
    REQUIRE(recovered.conversations == std::vector<std::string>{"conversation\n1", std::string("two\0parts", 9)});
    REQUIRE(recovered.pinned_pdf_citations == std::vector<std::string>{"spec.pdf#page=3"});
    REQUIRE(recovered.unapplied.size() == 2);
    REQUIRE(recovered.unapplied[0].payload == "move U3");
    REQUIRE_FALSE(recovered.unapplied[0].stale_requires_reverify);
    REQUIRE(recovered.unapplied[1].stale_requires_reverify);
    std::function<void()> job;
    deep::Verification verification({3, "move U3", true}, [&](auto j) { job = std::move(j); }, approve, proof);
    REQUIRE_FALSE(recovered.unapplied[0].apply_allowed(verification, board_hash, 3));
    job();
    verification.poll(3);
    verification.poll(3);
    REQUIRE(recovered.unapplied[0].apply_allowed(verification, board_hash, 3));
    REQUIRE_FALSE(recovered.unapplied[0].apply_allowed(verification, board_hash, 4));
    REQUIRE_FALSE(recovered.unapplied[0].apply_allowed(verification, input_sha256("changed"), 3));
    REQUIRE(gui::recover(path, dir / "absent").unapplied[0].stale_requires_reverify);
    std::ofstream(board_path, std::ios::binary) << "edited on disk";
    recovered = gui::recover(path, board_path);
    REQUIRE(recovered.unapplied[0].stale_requires_reverify);
    std::ofstream(board_path, std::ios::binary) << "original board";
    REQUIRE_FALSE(recovered.unapplied[0].apply_allowed(verification, board_hash, 3));
    gui::save(path, recovered);
    REQUIRE(gui::recover(path, board_path).unapplied[0].stale_requires_reverify);
    recovered.unapplied[0].board_sha256.clear();
    REQUIRE_THROWS(gui::save(path, recovered));
    REQUIRE_THROWS(gui::save(dir / "missing" / "session", {}));
    std::ofstream(path, std::ios::binary | std::ios::app) << 'X';
    REQUIRE_THROWS(gui::recover(path, board_path));
    for (const std::string malformed : {"HRSESSIONZ0:", "HRSESSIONC5:a", "HRSESSIOND1:a0:"}) {
        std::ofstream(path, std::ios::binary) << input_sha256(malformed) << malformed;
        REQUIRE_THROWS(gui::recover(path, board_path));
    }
    REQUIRE(fs::remove(interrupted));
    REQUIRE(fs::remove(board_path));
    REQUIRE(fs::remove(path));
    REQUIRE(fs::remove(dir));
}

TEST_CASE("Render yield reserves scratch, avoids OOM and retries restore after pressure clears") {
    using gui::Mode;
    for (const auto expected : {Mode::Ram, Mode::Nvme, Mode::Paused}) {
        unsigned pauses = 0, spills = 0, restores = 0;
        const gui::Controls controls{
            [&] { ++pauses; return true; },
            [&](Mode m) { ++spills; return m == expected; },
            [&](Mode m) { ++restores; return m == expected && restores > 1; }};
        gui::Pressure p{true, 200, 0, 20, 100};
        if (expected == Mode::Nvme) p.ram_free = 50;
        if (expected == Mode::Paused) p.ram_free = 10;
        auto state = gui::update(Mode::Running, p, controls);
        REQUIRE(state.mode == expected);
        REQUIRE(state.indicator.find("MiB RAM free") != std::string::npos);
        REQUIRE(gui::update(state.mode, p, controls).mode == expected);
        REQUIRE(pauses == 1);
        REQUIRE(spills == (expected == Mode::Paused ? 0u : 1u));
        p.heavy_render = false;
        REQUIRE(gui::update(state.mode, p, controls).mode == expected);
        REQUIRE(restores == 0);
        p.vram_free = 100;
        p.ram_free = 200;
        REQUIRE(gui::update(state.mode, p, controls).mode == expected);
        REQUIRE(gui::update(state.mode, p, controls).mode == Mode::Running);
        REQUIRE(restores == 2);
    }
    REQUIRE_THROWS(gui::update(Mode::Running, {true, 0, 0, 0, 0}, {[] { return false; }, {}, {}}));
}

TEST_CASE("One and four concurrent workers produce identical facts, keys, proofs and geometry") {
    const auto index = board();
    const auto sample = [&] {
        const auto answer = fast::query(index, "Which traces exceed 9 mV drop?");
        const auto verified = run({7, "patch", true});
        gui::GhostDiff diff;
        diff.after = {{"V1", true, {{0, 0, 100, 100}}}};
        const auto ribbon = gui::summarize(diff, {});
        return std::tuple{answer.route, answer.answer, fast::digest({}).electrical_topology_sha256,
                          verified.stage, verified.candidate, verified.proof.value().z0_ohm,
                          ribbon.via_delta, ribbon.touched_area_mm2, ribbon.touched_entity_ids};
    };
    const auto one = sample();
    std::vector<std::future<decltype(sample())>> workers;
    for (int i = 0; i < 4; ++i) workers.push_back(std::async(std::launch::async, sample));
    for (auto& worker : workers) REQUIRE(worker.get() == one);
}

} // namespace
