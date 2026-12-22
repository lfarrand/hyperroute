#include "page_alloc.hpp"
#include <algorithm>
#include <cstdio>
#include <cstdlib>
using namespace kr::detail;
void require(bool ok, const char* why) {
    if (!ok) { std::fprintf(stderr, "FAIL %s\n", why); std::exit(1); }
}

void check(std::size_t bytes, bool injected) {
    PageUsage usage;
    PagePool pool;
    pool.track(usage);
    pool.configure(true);
    const auto page = pool.system_page_bytes();
    require(page == 2097152, "Windows large page size");
    pool.refuse_for_test(injected);
    auto* data = static_cast<unsigned char*>(pool.allocate("boundary", bytes));
    std::fill_n(data, bytes, 0xb6);
    require(std::all_of(data, data + bytes, [](unsigned char x) { return x == 0xb6; }), "write/read");
    const auto s = pool.stats();
    const auto& a = s.arrays.at(0);
    require(s.requested && s.page_bytes == page && a.name == "boundary", "request");
    require(s.bytes == bytes && a.bytes == bytes && a.blocks == 1, "live bytes");
    require(usage.total.live == bytes && usage.arrays.at("boundary").peak == bytes, "usage");
    if (injected || bytes < page || s.status != "ok") {
        require(s.large_bytes == 0 && a.large_blocks == 0 && a.refused == (injected && bytes >= page), "fallback");
    } else {
        require((a.refused == 1 && a.large_blocks == 0 && s.large_bytes == 0) ||
                (a.refused == 0 && a.large_blocks == 1 && s.large_bytes == bytes), "real allocation");
    }
    require(a.large_bytes == s.large_bytes, "per-array backing");
    std::printf("CASE %zu %d %zu %zu %zu %s\n", bytes, int(injected), s.large_bytes, a.large_blocks, a.refused, s.status.c_str());
    pool.deallocate(data, bytes);
    require(usage.total.live == 0 && usage.arrays.at("boundary").live == 0 && pool.stats().bytes == 0, "free");
}

int main() {
    for (bool injected : {false, true})
        for (auto n : {2097151, 2097152, 2097153})
            check(n, injected);
}
