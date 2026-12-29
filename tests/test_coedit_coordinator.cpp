// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#include "kr/coedit_coordinator.hpp"

#include <catch2/catch_test_macros.hpp>

#include <atomic>
#include <chrono>
#include <cstdint>
#include <filesystem>
#include <fstream>
#include <future>
#include <stdexcept>
#ifdef _WIN32
#include <process.h>
#else
#include <unistd.h>
#endif

namespace {
using namespace kr::coedit;
using namespace std::chrono_literals;
namespace fs = std::filesystem;

const Actor human{"designer", Role::Human}, tool{"router", Role::Tool}, assistant{"helper", Role::Assistant};
const Region west{0, 0, 10, 20}, east{20, 0, 40, 20}, cross{10, 8, 30, 25};

fs::path unique_coedit_root() {
    static std::atomic<std::uint64_t> counter{0};
#ifdef _WIN32
    const auto pid = static_cast<long long>(_getpid());
#else
    const auto pid = static_cast<long long>(::getpid());
#endif
    const auto seq = counter.fetch_add(1, std::memory_order_relaxed);
    const auto tick = Clock::now().time_since_epoch().count();
    return fs::temp_directory_path() /
        ("kr-coedit-" + std::to_string(pid) + "-" + std::to_string(seq) + "-" + std::to_string(tick));
}

struct Workspace {
    fs::path root = unique_coedit_root();
    Target here{root};
    fs::path journal = root / ".hyperroute-coedit";
    Clock::time_point time{};
    Transaction drag{"drag", human, 0, {{"a", "new"}, {"b", "second"}}, west};
    Transaction route{"route", tool, 0, {{"c", "track"}}, east};

    Workspace() { REQUIRE(fs::create_directory(root)); }
    ~Workspace() {
        std::error_code ec;
        fs::remove_all(root, ec);
        CHECK_FALSE(ec);
    }
};

TEST_CASE_METHOD(Workspace, "Disjoint edits share a base and rebase in either arrival order", "[item516]") {
    Coordinator c(root);
    const auto base = c.snapshot();
    drag.base_seq = route.base_seq = base.seq;
    auto a = std::async(std::launch::async, [&] { return c.commit(here, drag); });
    auto b = std::async(std::launch::async, [&] { return c.commit(here, route); });
    const auto during = c.snapshot();
    const auto first = a.get(), second = b.get();
    REQUIRE(first.status == Status::ok);
    REQUIRE(second.status == Status::ok);
    CHECK(first.seq + second.seq == 3);
    CHECK(first.seq != second.seq);
    CHECK(base.items.empty());
    CHECK(during.items.contains("a") == (during.seq >= first.seq));
    CHECK(during.items.contains("b") == (during.seq >= first.seq));
    CHECK(during.items.contains("c") == (during.seq >= second.seq));
    const auto after = c.snapshot();
    CHECK(after.seq == 2);
    CHECK(after.items == Items{{"a", "new"}, {"b", "second"}, {"c", "track"}});
    auto again = c.commit(here, route);
    CHECK(again.replay);
    CHECK(again.seq == second.seq);
    route.items["c"] = "different";
    CHECK(c.commit(here, route).status == Status::batch_id_reused);
    CHECK(c.current_seq() == 2);
}

TEST_CASE_METHOD(Workspace, "Stale groups report exact intersections without partial edits", "[item516]") {
    Coordinator c(root);
    REQUIRE(c.commit(here, drag).status == Status::ok);
    REQUIRE(c.commit(here, route).status == Status::ok);
    Transaction both{"old", assistant, 0, {{"b", "overwrite"}, {"d", "new"}}, cross};
    const auto denied = c.commit(here, both);
    REQUIRE(denied.status == Status::conflict);
    REQUIRE(denied.conflicts.size() == 2);
    CHECK(denied.conflicts[0].blocking_actor == human);
    CHECK(denied.conflicts[0].blocking_seq == 1);
    CHECK(denied.conflicts[0].intersection == Region{10, 8, 10, 20});
    CHECK(denied.conflicts[0].shared_uuids == std::set<std::string>{"b"});
    CHECK(denied.conflicts[1].intersection == Region{20, 8, 30, 20});
    CHECK(denied.conflicts[1].shared_uuids.empty());
    both.region.reset();
    CHECK(c.commit(here, both).status == Status::conflict);
    CHECK_FALSE(c.snapshot().items.contains("d"));
    CHECK(c.snapshot().items.at("b") == "second");
    both.base_seq = 3;
    CHECK(c.commit(here, both).status == Status::invalid);
}

TEST_CASE_METHOD(Workspace, "Region and UUID leases expire at the exact TTL", "[item516]") {
    Coordinator c(root, {}, [&] { return time; });
    CHECK(c.claim_region(tool, west, 0s).status == Status::invalid);
    CHECK(c.claim_region(tool, west, Coordinator::max_ttl + 1ms).status == Status::invalid);
    CHECK(c.claim_region(tool, {1, 0, 0, 5}, 1s).status == Status::invalid);
    CHECK(c.claim_items(human, {}, 1s).status == Status::invalid);
    CHECK(c.claim_items(tool, {"a"}, 1s, true).status == Status::invalid);
    const auto area = c.claim_region(tool, cross, 2s);
    const auto ids = c.claim_items(assistant, {"a", "c"}, 2s);
    REQUIRE(area.status == Status::ok);
    REQUIRE(ids.status == Status::ok);
    time += 1999ms;
    auto region = c.claim_region(human, west, 1s);
    REQUIRE(region.status == Status::conflict);
    REQUIRE(region.conflicts.size() == 1);
    CHECK(region.conflicts.front().intersection == Region{10, 8, 10, 20});
    CHECK(region.conflicts.front().lease_id == area.lease_id);
    auto items = c.claim_items(human, {"b", "c"}, 1s);
    REQUIRE(items.status == Status::conflict);
    REQUIRE(items.conflicts.size() == 1);
    CHECK(items.conflicts[0].shared_uuids == std::set<std::string>{"c"});
    CHECK(items.conflicts[0].blocking_actor == assistant);
    CHECK(c.commit(here, drag).conflicts.size() == 2);
    CHECK(c.release(human, ids.lease_id).status == Status::invalid);
    time += 1ms;
    CHECK(c.release(tool, area.lease_id).status == Status::invalid);
    REQUIRE(c.commit(here, drag).status == Status::ok);
    auto held = c.claim_items(human, {"a"}, Coordinator::max_ttl);
    CHECK(c.release(human, held.lease_id).status == Status::ok);
}

TEST_CASE_METHOD(Workspace, "Active drag preempts only after all other claims pass", "[item516]") {
    Coordinator c(root);
    const auto held = c.claim_region(tool, east, 10s);
    REQUIRE(held.status == Status::ok);
    const auto other = c.claim_region({"peer", Role::Human}, west, 10s);
    REQUIRE(other.status == Status::ok);
    CHECK(c.claim_region(human, cross, 1s, true).status == Status::conflict);
    CHECK(c.take_preemptions(tool).empty());
    REQUIRE(c.claim_region(human, east, 1s, true).status == Status::ok);
    CHECK(c.commit(here, route).status == Status::preempted);
    auto notices = c.take_preemptions(tool);
    REQUIRE(notices.size() == 1);
    CHECK(notices[0].lease_id == held.lease_id);
    CHECK(notices[0].blocking_actor == human);
    CHECK(notices[0].intersection == east);
    CHECK(c.release(tool, held.lease_id).status == Status::invalid);
    CHECK(c.commit(here, route).status == Status::conflict);
    REQUIRE(c.claim_items(assistant, {"a", "b"}, 2s).status == Status::ok);
    REQUIRE(c.claim_items(human, {"b"}, 2s, true).status == Status::ok);
    auto alerts = c.take_preemptions(assistant);
    REQUIRE(alerts.size() == 1);
    CHECK(alerts[0].shared_uuids == std::set<std::string>{"b"});
}

TEST_CASE_METHOD(Workspace, "Actor undo and redo preserve other edits and survive restart", "[item516]") {
    Items before{{"a", "old"}, {"b", "remove"}};
    drag.items["b"] = std::nullopt;
    {
        Coordinator c(root, before);
        CHECK(c.undo(here, human, "u").status == Status::empty_history);
        REQUIRE(c.commit(here, drag).status == Status::ok);
        REQUIRE(c.commit(here, route).status == Status::ok);
        CHECK(c.redo(here, human, "r").status == Status::empty_history);
        REQUIRE(c.undo(here, human, "u").status == Status::ok);
        CHECK(c.undo(here, human, "u").replay);
        CHECK(c.undo(here, tool, "u").status == Status::batch_id_reused);
        CHECK(c.snapshot().items == Items{{"a", "old"}, {"b", "remove"}, {"c", "track"}});
    }
    Coordinator restored(root, before);
    REQUIRE(restored.redo(here, human, "r").seq == 4);
    CHECK(restored.snapshot().items == Items{{"a", "new"}, {"c", "track"}});
    REQUIRE(restored.undo(here, tool, "tu").status == Status::ok);
    REQUIRE(restored.undo(here, human, "u2").status == Status::ok);
    CHECK(restored.snapshot().items == before);
    REQUIRE(restored.commit(here, {"next", human, 6, {{"a", "another"}}}).status == Status::ok);
    CHECK(restored.redo(here, human, "r2").status == Status::empty_history);
    CHECK(restored.redo(here, tool, "tr").status == Status::ok);
    CHECK(restored.snapshot().items.at("c") == "track");
}

TEST_CASE_METHOD(Workspace, "Later shared UUID edits block both undo and redo", "[item516]") {
    Coordinator c(root);
    REQUIRE(c.commit(here, drag).status == Status::ok);
    bool redo = false;
    SECTION("Undo dependency") {}
    SECTION("Redo dependency") {
        REQUIRE(c.undo(here, human, "undo").status == Status::ok);
        redo = true;
    }
    route.base_seq = c.current_seq();
    route.items["a"] = "dependent";
    REQUIRE(c.commit(here, route).status == Status::ok);
    const auto before = c.snapshot().items;
    const auto blocked = redo ? c.redo(here, human, "try") : c.undo(here, human, "try");
    REQUIRE(blocked.status == Status::dependency);
    REQUIRE(blocked.conflicts.size() == 1);
    CHECK(blocked.conflicts[0].blocking_actor == tool);
    CHECK(blocked.conflicts[0].blocking_seq == route.base_seq + 1);
    CHECK(blocked.conflicts[0].shared_uuids == std::set<std::string>{"a"});
    CHECK(c.snapshot().items == before);
    CHECK(c.current_seq() == route.base_seq + 1);
}

TEST_CASE_METHOD(Workspace, "Invalid batches leave no journal or IPC intent", "[item516]") {
    Coordinator c(root);
    auto tx = drag;
    tx.items["z"] = std::nullopt;
    CHECK(c.prepare(here, tx).status == Status::invalid);
    tx.items.clear();
    CHECK(c.prepare(here, tx).status == Status::invalid);
    tx.items[""] = "item";
    CHECK(c.prepare(here, tx).status == Status::invalid);
    tx = drag;
    tx.settings = "";
    CHECK(c.prepare(here, tx).status == Status::invalid);
    tx.settings = "settings";
    CHECK(c.commit(here, tx).status == Status::invalid);
    tx.actor.actor_id.clear();
    CHECK(c.prepare(here, tx).status == Status::invalid);
    CHECK_FALSE(c.pending());
    CHECK_FALSE(fs::exists(journal));
    CHECK(c.snapshot().items.empty());
}

TEST_CASE_METHOD(Workspace, "Unconfirmed IPC groups never replay until explicit reconciliation", "[item516]") {
    drag.items["b"] = std::string("x\0\"\\\ny", 6);
    {
        Coordinator c(root);
        REQUIRE(c.commit(here, route).status == Status::ok);
        REQUIRE(c.prepare(here, drag).status == Status::prepared);
        REQUIRE(c.pending() == drag);
        CHECK(c.finish(here, "wrong", Outcome::committed).status == Status::invalid);
        CHECK(c.finish(here, "drag", Outcome::settings_failed).status == Status::invalid);
        CHECK(c.finish(here, "drag", Outcome::unknown_outcome).status == Status::unknown_outcome);
        CHECK(c.snapshot().items == Items{{"c", "track"}});
        CHECK(c.current_seq() == 1);
    }
    {
        Coordinator recovered(root);
        CHECK(recovered.pending() == drag);
        CHECK(recovered.prepare(here, drag).status == Status::unknown_outcome);
        CHECK(recovered.claim_items(tool, {"a"}, 1s).status == Status::unknown_outcome);
        CHECK(recovered.claim_region(tool, east, 1s).status == Status::ok);
        CHECK(recovered.undo(here, tool, "undo").status == Status::unknown_outcome);
        auto different = drag;
        different.items["b"] = "different";
        CHECK(recovered.prepare(here, different).status == Status::batch_id_reused);
        REQUIRE(recovered.finish(here, "drag", Outcome::rolled_back).status == Status::rolled_back);
        CHECK_FALSE(recovered.pending());
        CHECK(recovered.snapshot().items == Items{{"c", "track"}});
        REQUIRE(recovered.prepare(here, drag).status == Status::prepared);
        REQUIRE(recovered.finish(here, "drag", Outcome::committed).status == Status::ok);
    }
    Coordinator confirmed(root);
    CHECK_FALSE(confirmed.pending());
    CHECK(confirmed.finish(here, "drag", Outcome::committed).replay);
    CHECK(confirmed.prepare(here, drag).replay);
    CHECK(confirmed.snapshot().items.at("b") == *drag.items.at("b"));
    CHECK(confirmed.current_seq() == 2);
}

TEST_CASE_METHOD(Workspace, "IPC partial failure preserves only the rollbackable item history", "[item516]") {
    drag.settings = "board setup";
    drag.refill = true;
    Outcome failure = Outcome::settings_failed;
    SECTION("Settings after commit") {}
    SECTION("Refill after settings") { failure = Outcome::refill_failed; }
    {
        Coordinator c(root);
        REQUIRE(c.prepare(here, drag).status == Status::prepared);
        const auto result = c.finish(here, "drag", failure);
        CHECK(result.status == Status::partial);
        CHECK(result.outcome == failure);
        CHECK(c.snapshot().items.size() == 2);
    }
    Coordinator c(root);
    auto replay = c.prepare(here, drag);
    CHECK(replay.replay);
    CHECK(replay.outcome == failure);
    if (failure == Outcome::refill_failed) {
        route.settings = "old board setup";
        const auto stale = c.prepare(here, route);
        REQUIRE(stale.status == Status::conflict);
        REQUIRE(stale.conflicts.size() == 1);
        CHECK(stale.conflicts[0].shared_settings);
    }
    REQUIRE(c.undo(here, human, "undo").status == Status::ok);
    CHECK(c.snapshot().items.empty());
}

TEST_CASE_METHOD(Workspace, "Each write requires the pinned Git root and the correct checkout", "[item516]") {
    const auto main = root / "main";
    REQUIRE(fs::create_directories(main / ".git"));
    std::ofstream(root / ".git") << "gitdir: main/.git/worktrees/linked\n";
    Coordinator linked(root);
    Target other{main, Checkout::main}, linked_target{root / ".", Checkout::worktree};
    CHECK(linked.commit(here, drag).status == Status::wrong_checkout);
    CHECK(linked.commit({root, Checkout::main}, drag).status == Status::wrong_checkout);
    CHECK(linked.commit({main, Checkout::worktree}, drag).status == Status::wrong_checkout);
    CHECK(linked.commit(other, drag).status == Status::wrong_checkout);
    CHECK_FALSE(fs::exists(journal));
    CHECK_FALSE(fs::exists(main / ".hyperroute-coedit"));
    REQUIRE(linked.prepare(linked_target, drag).status == Status::prepared);
    CHECK(linked.finish(other, "drag", Outcome::committed).status == Status::wrong_checkout);
    REQUIRE(linked.finish(linked_target, "drag", Outcome::committed).status == Status::ok);
    CHECK(linked.undo(here, human, "undo").status == Status::wrong_checkout);
    Coordinator primary(main);
    CHECK(primary.commit({main}, route).status == Status::wrong_checkout);
    REQUIRE(primary.commit(other, route).status == Status::ok);
    CHECK(primary.snapshot().items == Items{{"c", "track"}});
    CHECK_FALSE(linked.snapshot().items.contains("c"));
}

TEST_CASE_METHOD(Workspace, "Journal identity, stale writers and truncation fail closed", "[item516]") {
    Coordinator c(root), stale(root);
    REQUIRE(c.commit(here, drag).status == Status::ok);
    CHECK_THROWS_AS(stale.commit(here, route), std::runtime_error);
    CHECK(stale.snapshot().items.empty());
    const Items different{{"a", "wrong"}};
    CHECK_THROWS_AS(Coordinator(root, different), std::runtime_error);
    const auto copy = root / "other";
    REQUIRE(fs::create_directory(copy));
    REQUIRE(fs::copy_file(journal, copy / journal.filename()));
    CHECK_THROWS_AS(Coordinator{copy}, std::runtime_error);
    fs::resize_file(journal, fs::file_size(journal) - 1);
    CHECK_THROWS_AS(Coordinator{root}, std::runtime_error);
    CHECK_THROWS_AS(Coordinator{journal}, std::invalid_argument);
}

#ifndef _WIN32
TEST_CASE_METHOD(Workspace, "A retargeted checkout link cannot redirect journal writes", "[item516]") {
    const auto a = root / "a", b = root / "b", alias = root / "current";
    REQUIRE(fs::create_directory(a));
    REQUIRE(fs::create_directory(b));
    fs::create_directory_symlink(a, alias);
    Coordinator c(alias);
    REQUIRE(fs::remove(alias));
    fs::create_directory_symlink(b, alias);
    CHECK(c.commit({alias}, drag).status == Status::wrong_checkout);
    fs::create_symlink(b / journal.filename(), a / journal.filename());
    CHECK(c.commit({a}, drag).status == Status::wrong_checkout);
    CHECK_FALSE(fs::exists(b / journal.filename()));
}
#endif
}  // namespace
