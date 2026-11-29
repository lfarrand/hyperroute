// SPDX-License-Identifier: AGPL-3.0-or-later
#pragma once
#include <array>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <set>
#include <stdexcept>

namespace pending_batches {
using Key = std::uint64_t;
using Count = unsigned long long;

struct Plan {
    bool guard;
    std::array<Key,32> ranked{};
    std::array<int,32> xs{}, ys{};
    std::array<Count,33> useful{};
    unsigned length=0, cursor=0, settled=0;
    Count batches=0, staged=0, interrupted=0, conflicts=0;

    void close() {
        if (length) ++useful.at(settled);
        length=cursor=settled=0;
    }
    void accept(const std::multiset<Key>& queue, Key top, unsigned kind, int width, int height) {
        if (cursor==length || ranked[cursor]!=top) {
            if (cursor<length) ++interrupted;
            close();
            for (Key key : queue) {
                unsigned node=static_cast<unsigned>(key);
                int x=node%width, y=(node/width)%height;
                bool overlap=false;
                if (guard) {
                    for (unsigned i=0;i<length;++i) {
                        if (std::abs(xs[i]-x)<=2 && std::abs(ys[i]-y)<=2) {
                            overlap=true;
                            break;
                        }
                    }
                }
                if (overlap) { ++conflicts; break; }
                xs[length]=x;
                ys[length]=y;
                ranked[length++]=key;
                if (length==ranked.size()) break;
            }
            if (!length || ranked[0]!=top) throw std::logic_error("wrong ranked minimum");
            ++batches;
            staged+=length;
        }
        ++cursor;
        settled+=kind==1;
    }
};

struct Observer {
    inline static thread_local unsigned serial=0;
    const unsigned build=++serial;
    int width,height;
    std::multiset<Key> queue;
    Plan pure{false}, guarded{true};
    Count pushes=0, pops=0, stale=0, capped=0;
    std::FILE* sample=nullptr;

    Observer(int w,int h):width(w),height(h) {
        // First build of 100-500 and 3,000-10,000 settlements per active phase,
        // excluding the nine builds already used for exact corner-lane studies.
        if (build==8 || build==13 || build==303 || build==304 || build==749 || build==761) {
            char name[64];
            std::snprintf(name,sizeof(name),"pending-%u.bin",build);
            sample=std::fopen(name,"wbx");
            if (!sample) throw std::runtime_error("expected fresh pending trace");
        }
    }
    void record(Key kind,Key key) {
        const Key row[]{kind,key};
        if (sample && std::fwrite(row,sizeof(Key),2,sample)!=2) throw std::runtime_error("pending write");
    }
    void push(Key key) {
        queue.insert(key);
        ++pushes;
        record(0,key);
    }
    void retire(Key top,unsigned kind) {
        if (queue.empty() || *queue.begin()!=top) throw std::logic_error("shadow heap differs");
        pure.accept(queue,top,kind,width,height);
        guarded.accept(queue,top,kind,width,height);
        queue.erase(queue.begin());
        ++pops;
        stale+=kind==2;
        capped+=kind==3;
        record(kind,top);
    }
    ~Observer() {
        for (auto* p : {&pure,&guarded}) {
            p->close();
            std::fprintf(stderr,"hr_pending %u %d %d %u %llu %llu %llu %llu %llu %llu %llu %llu",
                build,width,height,unsigned(p->guard),pushes,pops,stale,capped,
                p->batches,p->staged,p->interrupted,p->conflicts);
            for (Count n : p->useful) std::fprintf(stderr," %llu",n);
            std::fputc('\n',stderr);
        }
        if (sample && std::fclose(sample)) std::abort();
    }
};
}
