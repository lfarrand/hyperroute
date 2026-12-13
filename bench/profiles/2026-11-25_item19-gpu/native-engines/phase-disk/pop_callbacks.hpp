// SPDX-License-Identifier: AGPL-3.0-or-later
#pragma once
#include <algorithm>
#include <array>
#include <cstdint>
#include <cstdio>
#include <exception>
#include <fstream>
#include <stdexcept>
#include <string>
#include <vector>

namespace pop_callbacks {
enum Event : unsigned char { edge_miss=1, exact=2, via_request=4, via_miss=8, parent_walk=16, rekey=32 };
inline thread_local unsigned char* current = nullptr;
inline void mark(Event event) { if (current) *current |= event; }

struct Window {
    unsigned ordinal;
    bool target, save, rekey_pending = false;
    std::vector<unsigned char> events;

    struct Pop {
        explicit Pop(Window& w) {
            if (current) throw std::logic_error("nested accepted pop");
            if (w.target) {
                w.events.push_back(w.rekey_pending ? rekey : 0);
                w.rekey_pending = false;
                current = &w.events.back();
            }
        }
        ~Pop() { current = nullptr; }
    };

    // Consecutive accepted pops with none of the indicated callbacks. A rekey
    // between pops ends a span before the next pop, even if that pop is eligible.
    void spans(std::size_t first, unsigned mask) const {
        unsigned length=0, total=0, runs=0, long32=0, long256=0, longest=0;
        auto finish = [&]() {
            if (!length) return;
            total += length;
            ++runs;
            if (length >= 32) long32 += length;
            if (length >= 256) long256 += length;
            longest = std::max(longest, length);
            length = 0;
        };
        for (std::size_t i=first; i<events.size(); ++i) {
            const auto e=events[i];
            if (e & (mask | rekey)) finish();
            if (!(e & mask)) ++length;
        }
        finish();
        std::fprintf(stderr," %u %u %u %u %u",total,runs,long32,long256,longest);
    }

    ~Window() noexcept(false) {
        if (!target || std::uncaught_exceptions()) return;
        if (save) {
            std::ofstream out("callbacks-"+std::to_string(ordinal)+".bin", std::ios::binary);
            out.exceptions(std::ios::badbit | std::ios::failbit);
            out.write(reinterpret_cast<const char*>(events.data()),events.size());
            out.close();
        }
        std::array<unsigned,6> count{};
        for (auto e : events)
            for (unsigned k=0;k<count.size();++k) count[k] += (e>>k)&1u;
        std::fprintf(stderr,"hr_callbacks %u %zu",ordinal,events.size());
        for (auto n : count) std::fprintf(stderr," %u",n);
        for (auto first : {0u,8192u}) {
            spans(first,edge_miss | exact | via_request | parent_walk);
            spans(first,edge_miss | exact | via_miss | parent_walk);
            spans(first,edge_miss | exact | via_miss);
            spans(first,edge_miss | exact);
        }
        std::fputc('\n',stderr);
    }
};
}
