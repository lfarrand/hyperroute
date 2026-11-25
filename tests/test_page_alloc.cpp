// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
// The allocator of the grid's large arrays (src/page_alloc.hpp, plan item 34), and the router
// with RouterOptions::large_pages.
//
// What a machine gives when large pages are asked for is the machine's business (the right on
// the account, the kernel's setting, how fragmented its memory is), so no test here requires
// that any be obtained: they require that the answer is reported truthfully, that a refusal
// falls back, and that the routes do not change.
#include <catch2/catch_test_macros.hpp>

#include <atomic>
#include <cstdint>
#include <cstring>
#include <limits>
#include <new>
#include <set>
#include <sstream>
#include <string>
#include <thread>
#include <vector>

#include "fixtures.hpp"
#include "kr/dsn_reader.hpp"
#include "kr/router.hpp"
#include "kr/ses_writer.hpp"
#include "page_alloc.hpp"
#include "reverse_bar.hpp"
#include "route_checks.hpp"

using namespace kr;
using kr::detail::PageAllocator;
using kr::detail::PageArrayStat;
using kr::detail::PagePool;
using kr::detail::PageStats;
using kr::detail::PageVec;
using krtest::BoardSpec;
using krtest::make_dsn;

TEST_CASE("replica page peaks count simultaneous live bytes, including fallback allocations", "[pages]") {
    kr::detail::PageUsage usage;
    PagePool pool;
    pool.configure(true);
    pool.track(usage);
    auto* first = pool.allocate("nodes", 1024);
    auto* second = pool.allocate("nodes", 128);
    pool.deallocate(first, 1024);
    auto* third = pool.allocate("sites", 512);
    CHECK(usage.total.peak == 1152);
    CHECK(usage.total.live == 640);
    CHECK(usage.arrays.at("nodes").peak == 1152);
    CHECK(usage.arrays.at("sites").peak == 512);
    pool.deallocate(second, 128);
    pool.deallocate(third, 512);
    CHECK(usage.total.live == 0);
    CHECK(usage.total.peak == 1152);
}

namespace {
constexpr std::size_t kMiB = std::size_t{1} << 20;

const PageArrayStat* find(const PageStats& s, const std::string& name) {
    for (const auto& a : s.arrays)
        if (a.name == name) return &a;
    return nullptr;
}

// The statuses a pool that was asked can report on some system.
bool known_status(const std::string& s) {
    return s == "ok" || s == "privilege not held" || s == "thp never" || s == "unsupported";
}

// What holds of any statistics, whatever the system gave.
void check_consistent(const PageStats& s) {
    std::size_t bytes = 0, large = 0;
    std::set<std::string> names;
    for (const auto& a : s.arrays) {
        CHECK(names.insert(a.name).second);
        CHECK(a.large_blocks <= a.blocks);
        CHECK(a.large_bytes <= a.bytes);
        if (a.large_blocks == 0) CHECK(a.large_bytes == 0);
        bytes += a.bytes;
        large += a.large_bytes;
    }
    CHECK(s.bytes == bytes);
    CHECK(s.large_bytes == large);
    if (s.status != "ok") CHECK(s.large_bytes == 0);
}

RouterOptions opts() {
    RouterOptions o;
    o.edge_clearance_um = 300;
    return o;
}

std::string session(const Board& b, const RouteResult& r) {
    std::ostringstream os;
    write_ses(os, b, r, "pages", "pages.dsn");
    return os.str();
}

// Twelve short nets and a long one that crosses them, on two layers.
Board board() {
    BoardSpec s;
    int k = 0;
    for (int row = 0; row < 3; ++row)
        for (int col = 0; col < 4; ++col) {
            std::string a = "A" + std::to_string(k), b = "B" + std::to_string(k);
            s.comps.push_back({"TP1", a, 1500.0 + col * 4500, 1500.0 + row * 3000});
            s.comps.push_back({"TP1", b, 3500.0 + col * 4500, 2500.0 + row * 3000});
            s.nets.push_back({"N" + std::to_string(k), {a + "-1", b + "-1"}});
            ++k;
        }
    s.nets.push_back({"LONG", {"A0-1", "B11-1"}});
    return read_dsn(make_dsn(s));
}

void check_sound(const Board& b, const RouteResult& r) {
    CHECK(verify_routes(b, r, opts()).empty());
    CHECK(r.nets_dropped_by_verifier == 0);
    int complete = 0;
    for (std::size_t n = 0; n < r.nets.size(); ++n)
        if (r.nets[n].complete() && r.nets[n].connections > 0) {
            CHECK(krtest::copper_connected(b, r, static_cast<int>(n)));
            ++complete;
        }
    CHECK(complete > 0);
}
}  // namespace

TEST_CASE("pages: an allocator with no pool, or over a pool that is off, is the ordinary allocator", "[pages]") {
    PageVec<int> plain;
    plain.assign(1000, 7);
    CHECK(plain[999] == 7);

    PagePool pool;
    CHECK_FALSE(pool.on());
    {
        PageVec<std::uint32_t> v{PageAllocator<std::uint32_t>(&pool, "v")};
        v.assign(3 * kMiB, 5u);  // 12 MiB: far above any large page size
        CHECK(v.back() == 5u);
        const PageStats s = pool.stats();
        CHECK_FALSE(s.requested);
        CHECK(s.status == "off");
        CHECK(s.page_bytes == 0);
        CHECK(s.arrays.empty());  // a pool that is off keeps no account
        CHECK(s.bytes == 0);
        CHECK(s.large_bytes == 0);
    }
    // configure(false) is the same thing said aloud.
    pool.configure(false);
    CHECK_FALSE(pool.on());
    CHECK(pool.stats().status == "off");
}

TEST_CASE("pages: a refused request falls back to the ordinary allocation and is counted", "[pages]") {
    PagePool pool;
    pool.configure(true);
    pool.refuse_for_test(true);
    REQUIRE(pool.on());
    {
        PageVec<std::uint8_t> big{PageAllocator<std::uint8_t>(&pool, "big")};
        big.assign(8 * kMiB, std::uint8_t{0xAB});
        PageVec<std::uint8_t> small{PageAllocator<std::uint8_t>(&pool, "small")};
        small.assign(4096, std::uint8_t{1});
        // The memory is real: written and read back at both ends.
        CHECK(big.front() == 0xAB);
        CHECK(big.back() == 0xAB);
        big[big.size() / 2] = 3;
        CHECK(big[big.size() / 2] == 3);

        const PageStats s = pool.stats();
        check_consistent(s);
        CHECK(s.requested);
        CHECK(s.status == "refused (test)");
        const PageArrayStat* b = find(s, "big");
        REQUIRE(b);
        CHECK(b->blocks == 1);
        CHECK(b->bytes == 8 * kMiB);
        CHECK(b->refused == 1);
        CHECK(b->large_blocks == 0);
        CHECK(b->large_bytes == 0);
        // Below one large page nothing is asked for, so nothing is refused.
        const PageArrayStat* sm = find(s, "small");
        REQUIRE(sm);
        CHECK(sm->blocks == 1);
        CHECK(sm->bytes == 4096);
        CHECK(sm->refused == 0);
        CHECK(s.bytes == 8 * kMiB + 4096);
        CHECK(s.large_bytes == 0);
    }
    // Freed: no block is left, and the refusal stays on the record.
    const PageStats after = pool.stats();
    const PageArrayStat* b = find(after, "big");
    REQUIRE(b);
    CHECK(b->blocks == 0);
    CHECK(b->bytes == 0);
    CHECK(b->refused == 1);
    CHECK(find(after, "small") == nullptr);
    CHECK(after.bytes == 0);
    // Configuring again starts a new record.
    pool.configure(true);
    CHECK(pool.stats().arrays.empty());
}

TEST_CASE("pages: a pool that is on reports what the system gave, and the memory is usable either way", "[pages]") {
    PagePool pool;
    pool.configure(true);
    const std::size_t page = PagePool::system_page_bytes();
    {
        const PageStats s0 = pool.stats();
        CHECK(s0.requested);
        CHECK(known_status(s0.status));
        CHECK(s0.page_bytes == page);
        if (page == 0) CHECK(s0.status == "unsupported");
        if (s0.status == "ok") CHECK(page >= 4096);
        CHECK(s0.arrays.empty());
    }
    PageVec<std::uint64_t> a{PageAllocator<std::uint64_t>(&pool, "a")};
    a.assign(kMiB, 0x0123456789ABCDEFull);  // 8 MiB, every page written
    PageVec<std::uint64_t> b1{PageAllocator<std::uint64_t>(&pool, "b")}, b2{PageAllocator<std::uint64_t>(&pool, "b")};
    b1.assign(kMiB / 2, 1);
    b2.assign(kMiB / 2 + 3, 2);  // not a multiple of the page size
    PageVec<std::uint16_t> tiny{PageAllocator<std::uint16_t>(&pool, "tiny")};
    tiny.assign(100, 9);
    CHECK(a.front() == 0x0123456789ABCDEFull);
    CHECK(a.back() == 0x0123456789ABCDEFull);
    CHECK(b1.back() == 1);
    CHECK(b2.back() == 2);
    CHECK(tiny.back() == 9);

    const PageStats s = pool.stats();
    check_consistent(s);
    const PageArrayStat* sa = find(s, "a");
    const PageArrayStat* sb = find(s, "b");
    const PageArrayStat* st = find(s, "tiny");
    REQUIRE(sa);
    REQUIRE(sb);
    REQUIRE(st);
    CHECK(sa->blocks == 1);
    CHECK(sa->bytes == 8 * kMiB);
    CHECK(sb->blocks == 2);
    CHECK(sb->bytes == (kMiB / 2 + kMiB / 2 + 3) * 8);
    CHECK(st->blocks == 1);
    CHECK(st->large_blocks == 0);  // smaller than a large page: never asked for
    CHECK(st->refused == 0);
    if (s.status == "ok") {
        // Each large request was either mapped or refused, and a mapped block starts on a
        // large page boundary.
        CHECK(sa->large_blocks + sa->refused == 1);
        CHECK(sb->large_blocks + sb->refused == 2);
        if (sa->large_blocks == 1) CHECK(reinterpret_cast<std::uintptr_t>(a.data()) % page == 0);
    } else {
        CHECK(sa->large_blocks == 0);
        CHECK(sa->refused == 0);
        CHECK(sb->large_blocks == 0);
    }
    INFO("status " << s.status << ", page " << s.page_bytes << ", large bytes " << s.large_bytes << " of " << s.bytes);
    CHECK(s.large_bytes <= s.bytes);

    // Growing a vector moves it to a new block and frees the old one.
    const std::uint64_t* before = b1.data();
    b1.resize(2 * kMiB, 4);
    CHECK(b1.front() == 1);
    CHECK(b1.back() == 4);
    CHECK(b1.data() != before);
    const PageStats grown = pool.stats();
    check_consistent(grown);
    REQUIRE(find(grown, "b"));
    CHECK(find(grown, "b")->blocks == 2);
    CHECK(find(grown, "b")->bytes == b1.capacity() * 8 + b2.capacity() * 8);
}

TEST_CASE("pages: vectors over a pool move, swap and copy like vectors, and keep their names", "[pages]") {
    PagePool pool;
    pool.configure(true);
    pool.refuse_for_test(true);
    PageAllocator<int> named(&pool, "named");
    {
        // Move assignment brings the allocator with it: this is how the router gives a default
        // vector its pool (init_ctx, begin_forbid).
        PageVec<int> v;
        v = PageVec<int>(named);
        v.assign(100, 3);
        CHECK(v.get_allocator().pool == &pool);
        CHECK(std::string(v.get_allocator().name) == "named");
        REQUIRE(find(pool.stats(), "named"));
        CHECK(find(pool.stats(), "named")->blocks == 1);

        PageVec<int> w(PageAllocator<int>(&pool, "other"));
        w.assign(200, 4);
        const int* vp = v.data();
        v.swap(w);
        CHECK(w.data() == vp);  // no element moved
        CHECK(v.size() == 200);
        CHECK(w.size() == 100);

        PageVec<int> c = v;  // a copy allocates from the same pool
        CHECK(c == v);
        CHECK(c.get_allocator().pool == &pool);

        // A vector with no pool takes one from a vector that has it, and gives its block back
        // to operator delete, not to the pool.
        PageVec<int> none;
        none.assign(5, 1);
        none = std::move(w);
        CHECK(none.size() == 100);
        CHECK(none.get_allocator().pool == &pool);
    }
    const PageStats s = pool.stats();
    CHECK(s.bytes == 0);
    for (const auto& a : s.arrays) CHECK(a.blocks == 0);

    // Atomics (the edge cache): made in place, never moved or copied.
    {
        PageVec<std::atomic<std::int32_t>> e{PageAllocator<std::atomic<std::int32_t>>(&pool, "edge")};
        e = PageVec<std::atomic<std::int32_t>>(1000, PageAllocator<std::atomic<std::int32_t>>(&pool, "edge"));
        CHECK(e[999].load() == 0);
        e[999].store(-7);
        CHECK(e[999].load() == -7);
        e = PageVec<std::atomic<std::int32_t>>(PageAllocator<std::atomic<std::int32_t>>(&pool, "edge"));
        CHECK(e.empty());
        REQUIRE(find(pool.stats(), "edge") == nullptr);
    }

    // A few bytes (a library's own bookkeeping) are not an array: not in the account.
    {
        PageVec<char> few{PageAllocator<char>(&pool, "few")};
        few.assign(PageAllocator<char>::kUntracked - 1, 'x');
        few.shrink_to_fit();
        CHECK(few.back() == 'x');
        if (few.capacity() < PageAllocator<char>::kUntracked) CHECK(find(pool.stats(), "few") == nullptr);
        few.assign(PageAllocator<char>::kUntracked, 'y');
        REQUIRE(find(pool.stats(), "few"));
        CHECK(find(pool.stats(), "few")->blocks == 1);
    }

    // Allocators are equal when they share a pool, whatever they are named or hold.
    PageAllocator<int> a1(&pool, "x"), a2(&pool, "y"), a3;
    PageAllocator<char> rebound(a1);
    CHECK(a1 == a2);
    CHECK(a1 != a3);
    CHECK(a1 == rebound);
    CHECK(rebound.pool == &pool);
    CHECK(std::string(rebound.name) == "x");
    // A count whose size in bytes does not fit is refused before any system call.
    CHECK_THROWS_AS(a1.allocate(std::numeric_limits<std::size_t>::max() / 2), std::bad_array_new_length);
    CHECK_THROWS_AS(a3.allocate(std::numeric_limits<std::size_t>::max() / 2), std::bad_array_new_length);
}

TEST_CASE("pages: a mark array keeps its allocator through its generations", "[pages]") {
    PagePool pool;
    pool.configure(true);
    pool.refuse_for_test(true);
    PageVec<std::uint32_t> marks{PageAllocator<std::uint32_t>(&pool, "forbid")};
    std::uint32_t gen = 0;
    detail::next_generation(marks, gen, 64);
    CHECK(marks.size() == 64);
    CHECK(gen == 1);
    marks[5] = gen;
    gen = std::numeric_limits<std::uint32_t>::max();
    detail::next_generation(marks, gen, 64);  // the counter wraps: every mark cleared
    CHECK(gen == 1);
    CHECK(marks[5] == 0);
    CHECK(marks.size() == 64);
    CHECK(marks.get_allocator().pool == &pool);
    REQUIRE(find(pool.stats(), "forbid"));
    CHECK(find(pool.stats(), "forbid")->blocks == 1);
}

TEST_CASE("pages: threads allocate and free at once", "[pages]") {
    for (const bool refuse : {true, false}) {
        PagePool pool;
        pool.configure(true);
        pool.refuse_for_test(refuse);
        std::atomic<long long> sum{0};
        {
            std::vector<std::thread> ts;
            for (int t = 0; t < 8; ++t)
                ts.emplace_back([&pool, &sum, t] {
                    for (int round = 0; round < 6; ++round) {
                        PageVec<std::uint32_t> v{PageAllocator<std::uint32_t>(&pool, "nodes")};
                        // Some blocks above a large page, some below.
                        v.assign(round % 2 ? 1000 : 600 * 1024, static_cast<std::uint32_t>(t + 1));
                        sum += v.back();
                        (void)pool.stats();
                    }
                });
            for (auto& th : ts) th.join();
        }
        CHECK(sum.load() == 6 * (1 + 2 + 3 + 4 + 5 + 6 + 7 + 8));
        const PageStats s = pool.stats();
        check_consistent(s);
        CHECK(s.bytes == 0);
        const PageArrayStat* n = find(s, "nodes");
        if (refuse) {
            REQUIRE(n);
            CHECK(n->refused == 8 * 3);  // the 2.3 MiB blocks, each refused
        }
        if (n) CHECK(n->blocks == 0);
    }
}

TEST_CASE("pages: the router routes the same with large pages asked for, and says what it got", "[pages]") {
    Board b = board();
    RouterOptions o = opts();
    o.grid_um = 50;  // 400 x 200 cells on two layers: the per-node arrays pass 2 MiB
    o.threads = 2;
    const RouteResult off = route_board(b, o);
    check_sound(b, off);
    CHECK_FALSE(off.large_pages.requested);
    CHECK(off.large_pages.status == "off");
    CHECK(off.large_pages.arrays.empty());
    CHECK(off.large_pages.bytes == 0);
    CHECK(off.large_pages.large_bytes == 0);

    o.large_pages = true;
    const RouteResult on = route_board(b, o);
    check_sound(b, on);
    CHECK(session(b, on) == session(b, off));
    CHECK(on.expansions == off.expansions);
    CHECK(on.searches == off.searches);

    const LargePagesReport& lp = on.large_pages;
    CHECK(lp.requested);
    CHECK(known_status(lp.status));
    CHECK(lp.page_bytes == static_cast<long long>(PagePool::system_page_bytes()));
    long long bytes = 0, large = 0;
    std::set<std::string> names;
    for (const auto& a : lp.arrays) {
        names.insert(a.name);
        CHECK(a.blocks >= 1);
        CHECK(a.bytes > 0);
        CHECK(a.large_blocks <= a.blocks);
        CHECK(a.large_bytes <= a.bytes);
        CHECK(a.refused >= 0);
        bytes += a.bytes;
        large += a.large_bytes;
    }
    CHECK(lp.bytes == bytes);
    CHECK(lp.large_bytes == large);
    if (lp.status != "ok") CHECK(lp.large_bytes == 0);
    // Every array the allocator covers that this run sized, by the name the report gives it.
    for (const char* n : {"static_cell", "edge_slot", "no_via", "count", "count_m", "site_occ", "site_m_nz",
                          "stamp_mark", "hist", "nodes", "sites"})
        CHECK(names.count(n) == 1);
    // The node records are 16 bytes a node, one block for each thread that routed.
    const std::size_t nodes = static_cast<std::size_t>(on.grid_nx) * on.grid_ny * b.layers.size();
    for (const auto& a : lp.arrays) {
        if (a.name == "nodes") {
            CHECK(a.blocks >= 1);
            CHECK(a.blocks <= 2);
            CHECK(a.bytes == static_cast<long long>(nodes * 16) * a.blocks);
            CHECK(a.bytes >= static_cast<long long>(2 * kMiB));
        }
        if (a.name == "static_cell") CHECK(a.bytes == static_cast<long long>(nodes * 4));
    }
    // One thread and many give the same routes with the option on, as without it.
    o.threads = 1;
    const RouteResult one = route_board(b, o);
    CHECK(session(b, one) == session(b, on));
}
