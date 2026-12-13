// SPDX-License-Identifier: AGPL-3.0-or-later
// Private, single-thread portable fixture for pinned four-layer first-seed images.
#include <algorithm>
#include <array>
#include <bit>
#include <coroutine>
#include <cstring>
#include <fstream>
#include <iostream>
#include <span>
#include <stdexcept>
#include <vector>

using uint = unsigned;
static_assert(sizeof(uint) == 4 && std::endian::native == std::endian::little);
static constexpr uint cap = 4096, heap_slots = 128+11*cap, absent = ~0u;
static unsigned long long floor_stop;
static uint resident = absent;
static const char* boundary = "kernel";
static int read_x = -1, read_y = -1;
static void record_stop(const char* reason, int x, int y) {
    boundary = reason;
    read_x = x;
    read_y = y;
}
static void check(bool ok, const char* msg) {
    if (!ok) throw std::runtime_error(msg);
}
struct Fault {
    uint window, generation, tile, node, priority, direction;
};
static_assert(sizeof(Fault) == 24);

// The frame holds the current pop, direction, labels, row pointer and all
// local temporaries while control is back in the driver's request handler.
struct Attempt {
    struct promise_type;
    using Handle = std::coroutine_handle<promise_type>;
    struct promise_type {
        uint stop = absent;
        Fault fault{};
        Attempt get_return_object() { return Attempt{Handle::from_promise(*this)}; }
        std::suspend_never initial_suspend() noexcept { return {}; }
        std::suspend_always final_suspend() noexcept { return {}; }
        std::suspend_always yield_value(Fault value) { fault = value; return {}; }
        void return_value(uint value) { stop = value; }
        void unhandled_exception() { throw; }
    };
    Handle frame;
    explicit Attempt(Handle handle) : frame(handle) {}
    Attempt(const Attempt&) = delete;
    ~Attempt() { frame.destroy(); }
};
enum class Mode { control, demand, eager };
static Mode mode;
static const char* reply_path;
static std::vector<uint> read(const char* path);
static uint attempts, resumes, completions, scheduled, rejected;
static uint first_row, prior_offers, prior_probes, queue_size, tie_keys;
static Fault receipt{};
static std::ofstream state;
template<class T> static void save(const T* ptr, size_t n) {
    state.write(reinterpret_cast<const char*>(ptr), n*sizeof(T));
}

#include "portable_run.hpp"

static_assert(sizeof(Site) == 24 && sizeof(Node) == 36);

// One spare, world-addressed tile. Reserve only local scratch at entry and
// leave the original sorted directory, halo, queue and floor unchanged.
static std::vector<Site> sites;
static std::vector<Node> nodes;
static void reserve(Search& s) {
    const uint old = s.p->width*s.p->height;
    sites.resize(old+64);
    nodes.resize(s.p->nl*(old+64));
    std::copy_n(s.sites, old, sites.begin());
    for (uint l=0; l<s.p->nl; ++l)
        std::copy_n(s.nodes+l*old, old, nodes.begin()+l*(old+64));
    s.sites = sites.data();
    s.nodes = nodes.data();
}
static bool install(Search& s, const Fault& expected, std::span<const uint> reply) {
    if (resident!=absent || reply.size()!=3+64*(6+4*9) ||
        reply[0]!=expected.window || reply[1]!=expected.generation || reply[2]!=expected.tile ||
        expected.window!=s.p->ordinal || expected.generation!=s.p->gen) return false;
    uint dest = s.area()-64;
    std::memcpy(s.sites+dest, reply.data()+3, 64*sizeof(Site));
    for (uint l=0; l<4; ++l)
        std::memcpy(s.nodes+l*s.area()+dest, reply.data()+3+64*6+l*64*9, 64*sizeof(Node));
    resident = expected.tile;
    return true;
}
static void start(Search& s) {
    reserve(s);
    if (mode==Mode::eager) {
        auto reply=read(reply_path);
        check(reply.size()>2, "missing eager tile");
        check(install(s, {s.p->ordinal,s.p->gen,reply[2],0,0,0}, reply), "eager install");
    }
}
// Host-side surrogate for the ordered directed-edge checks in the pinned scalar trace.
// On a fault only the earlier directions of this pop have run.
struct Edge { uint node, direction, allowed; };
static std::vector<std::vector<Edge>> decisions;
static bool allow(uint at, uint node, uint mask, bool partial) {
    check(at<decisions.size(), "outside scalar coverage");
    const auto& edges=decisions[at];
    size_t i=0;
    for (uint d=0; d<8; ++d) if (mask & (1u<<d)) {
        check(i<edges.size() && edges[i].node==node && edges[i].direction==d, "scalar geometry mismatch");
        if (!edges[i++].allowed) return false;
    }
    check(partial || i==edges.size(), "omitted geometry request");
    return true;
}
static Stop drive(Search& s, Attempt attempt, uint completed, uint* row) {
    if (attempt.frame.done()) {
        Stop stop=Stop(attempt.frame.promise().stop);
        if (mode==Mode::demand && stop==limit && !allow(completed+1,row[0],s.geometry_requests,false)) {
            ++rejected;
            return geometry;
        }
        return stop;
    }
    auto f = attempt.frame.promise().fault;
    if (++attempts==1) {
        receipt=f; first_row=completed+1;
        prior_offers=row[2]; prior_probes=s.probes[0]; queue_size=s.size;
        tie_keys=std::count_if(s.queue,s.queue+s.size,[&](PrefixKey k){ return uint(k>>32)==f.priority; });
    }
    if (mode==Mode::control || mode==Mode::eager || resident!=absent) return outside;
    if (!allow(completed+1,row[0],s.geometry_requests,true)) { ++rejected; return geometry; }
    ++scheduled;
    std::ofstream request;
    request.exceptions(std::ios::badbit | std::ios::failbit);
    request.open("request.bin",std::ios::binary);
    request.write(reinterpret_cast<const char*>(&f),sizeof(f));
    request.close();
    auto reply=read(reply_path);
    if (!install(s,f,reply)) { ++rejected; return outside; }
    // A replayed reply must not overwrite any live state or trigger execution.
    check(!install(s,f,reply), "duplicate delivery accepted");
    record_stop("kernel",-1,-1);
    ++resumes;
    attempt.frame.resume();
    if (!attempt.frame.done()) return outside; // A different neighbour can be absent in this row.
    Stop reason=Stop(attempt.frame.promise().stop);
    if (reason==limit && !allow(completed+1,row[0],s.geometry_requests,false)) {
        ++rejected;
        return geometry;
    }
    completions += reason==limit;
    return reason;
}
static void finish(Search& s) {
    save(&s.valid,1); save(&s.geometry_requests,1); save(&s.size,1);
    save(s.queue,s.size); save(s.sites,sites.size()); save(s.nodes,nodes.size());
}
static std::vector<uint> read(const char* path) {
    std::ifstream in;
    in.exceptions(std::ios::badbit | std::ios::failbit);
    in.open(path,std::ios::binary|std::ios::ate);
    auto bytes=in.tellg();
    check(bytes>=0 && bytes%4==0 && bytes<=16*1024*1024, "bad file size");
    std::vector<uint> v(bytes/4);
    in.seekg(0);
    in.read(reinterpret_cast<char*>(v.data()),bytes);
    return v;
}
int main(int argc,char** argv) try {
    check(argc==8, "mode dense bounds reply edges packet state");
    std::string m=argv[1];
    if (m=="control") mode=Mode::control;
    else if (m=="demand") mode=Mode::demand;
    else if (m=="eager") mode=Mode::eager;
    else throw std::runtime_error("unknown mode");
    auto dense=read(argv[2]), bounds=read(argv[3]);
    check(dense.at(5)==4 && dense.at(15)==648 && dense.at(26)<=128 &&
          bounds.size()==16 && !bounds[10] && !bounds[15], "first-seed layout");
    reply_path=argv[4];
    auto trace=read(argv[5]);
    check(trace.size()%4==1, "scalar edge file");
    decisions.resize(1+trace.at(0));
    for (size_t i=1; i<trace.size(); i+=4)
        decisions.at(trace[i]).push_back({trace[i+1],trace[i+2],trace[i+3]});
    state.exceptions(std::ios::badbit | std::ios::failbit);
    state.open(argv[7],std::ios::binary);
    std::vector<PrefixKey> heap(heap_slots);
    std::vector<uint> result(2+85*cap+(cap+3)/4);
    run_patch(dense.data(),heap.data(),result.data(),bounds.data(),bounds.data());
    // Includes partial row/probes. A completed journal has a separate packed file.
    save(result.data(),result.size());
    state.close();
    uint n=result[0];
    check(n<=cap, "too many rows");
    state.open(argv[6],std::ios::binary);
    save(result.data(),2+73*n);
    save(result.data()+2+73*cap,12*n);
    save(result.data()+2+85*cap,(n+3)/4);
    state.close();
    std::cout << boundary << ' ' << read_x << ' ' << read_y << ' ' << attempts << ' '
              << first_row << ' ' << receipt.tile << ' ' << receipt.node << ' ' << receipt.priority
              << ' ' << receipt.direction << ' ' << prior_offers << ' ' << prior_probes << ' '
              << queue_size << ' ' << tie_keys << ' ' << scheduled << ' ' << resumes << ' '
              << completions << ' ' << rejected << ' ' << floor_stop << '\n';
    return 0;
} catch (const std::exception& e) {
    std::cerr << e.what() << '\n';
    return 1;
}
