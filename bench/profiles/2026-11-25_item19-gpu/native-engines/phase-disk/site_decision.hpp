// SPDX-License-Identifier: AGPL-3.0-or-later
#pragma once
#include <cstdint>
#include <memory>
#include <vector>

namespace site_decision {
using U = std::uint32_t;
struct Params { U nx,ny,nl,bx,r,net,gen,mode,nspans; };
struct Span { int dy, lo, hi; };
struct Reply { int value; U seen, packed, branch; };
class Slice {
    struct Impl;
    std::unique_ptr<Impl> impl;
public:
    Slice(unsigned ordinal, unsigned part, const Params&, const std::vector<Span>&);
    ~Slice();
    bool needs(U tile) const;
    void add(U tile,const std::vector<U>& words);
    Reply query(U cell,U pop);
    void finish();
};
struct Window {
    static thread_local Window* current;
    unsigned ordinal;
    long long start,late;
    int part = -1;
    std::unique_ptr<Slice> slice;
    Window(unsigned i,long long e,long long l) : ordinal(i),start(e),late(l) { if (l) current=this; }
    ~Window() noexcept(false);
    int segment(long long accepted) const {
        if (accepted>=8193 && accepted<8321) return 0;
        if (accepted>=late && accepted<late+128) return 1;
        return -1;
    }
};
}
