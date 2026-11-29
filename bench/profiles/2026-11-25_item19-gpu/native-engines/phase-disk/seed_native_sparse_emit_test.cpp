// SPDX-License-Identifier: AGPL-3.0-or-later
#include <algorithm>
#include <bit>
#include <cmath>
#include <fstream>
#include <filesystem>
#include <source_location>
#include <sanitizer/asan_interface.h>
#include <string>
#include "seed_native_sparse_decode.hpp"
#include "seed_native_sparse_emit.hpp"

using uint = unsigned;
using std::min;
using std::max;
using std::isfinite;
#define __device__
#define __global__
struct { unsigned x; } blockIdx{}, threadIdx{};
struct uint2 { unsigned x,y; };
inline uint2 make_uint2(unsigned x,unsigned y){return {x,y};}
inline unsigned __float_as_uint(float x){return std::bit_cast<unsigned>(x);}
inline float __uint_as_float(unsigned x){return std::bit_cast<float>(x);}
inline double __longlong_as_double(unsigned long long x){return std::bit_cast<double>(x);}
inline unsigned __popc(unsigned x){return std::popcount(x);}
#include "emulated_dll.hpp"

using patch_live::Words;
namespace ns = native_sparse;
static void check(bool ok, std::source_location where = std::source_location::current()) {
    if (!ok) throw std::runtime_error(std::string(where.file_name()) + ':' + std::to_string(where.line()));
}
static Words read_file(const char* name) {
    std::ifstream f(name,std::ios::binary|std::ios::ate);
    f.exceptions(std::ios::badbit|std::ios::failbit);
    size_t bytes = f.tellg();
    check(bytes%4 == 0);
    Words words(bytes/4);
    f.seekg(0);
    f.read(reinterpret_cast<char*>(words.data()),bytes);
    return words;
}
static void save(const char* name,const Words& data) {
    std::ofstream f;
    f.exceptions(std::ios::badbit|std::ios::failbit);
    f.open(name,std::ios::binary);
    f.write(reinterpret_cast<const char*>(data.data()),4*data.size());
}

static Words transfer(const Words& packed) {
    const uint extent = ns::occupied(packed.data());
    check(extent && extent <= packed.size());
    Words received(extent);
    unsigned calls = 0, total = 0;
    check(ns::download(packed.data(),received.data(),extent,[&](auto dst,auto src,uint n) {
        check(n && src == packed.data()+total && dst == received.data()+total && n <= extent-total);
        std::copy_n(src,n,dst);
        ++calls;
        total += n;
    }) == extent);
    check(calls == 1u+(extent>3) && total == extent);
    return received;
}

static std::vector<size_t> expected_downloads(size_t packet_words, size_t audit_words) {
    std::vector<size_t> bytes{12};
    if (packet_words > 3) bytes.push_back(4*(packet_words-3));
    if (audit_words) bytes.push_back(4*audit_words);
    return bytes;
}

static void replay(uint offset) {
    const auto wire = read_file("input");
    check(wire.size() >= 34 && offset+16ull <= wire.size() && wire[0] == 1);
    const auto grid = seed_return::Grid(seed_return::View(wire).subspan(4));
    Words raw(wire[1],0xdeadbeef);
    const uint* p = wire.data()+4;
    const uint tiles = p[15]/8, halos = p[12], copies = p[17] && !p[16] ? p[5] : 1;
    const uint groups = tiles*38+halos*copies+(wire[2]+2*halos+63)/64;
    for (blockIdx.x=0; blockIdx.x<groups; ++blockIdx.x)
        for (threadIdx.x=0; threadIdx.x<64; ++threadIdx.x)
            decode_vectors(wire.data(),wire.data(),raw.data(),nullptr);
    auto snapshot = raw;
    Words result(ns::scratch_words,0xfeedface), packed(ns::max_words,0xcdcdcdcd);
    std::vector<PrefixKey> heap(256+11*1024);
    run_patch(raw.data(),heap.data(),result.data(),wire.data()+offset,wire.data()+offset);
    check(result[0] <= ns::cap && result[1] <= 6);

    // Make unused slot tails inaccessible while encoding. The production scratch
    // is reused and the attempted row that stopped the search may be incomplete.
    ASAN_POISON_MEMORY_REGION(result.data(),4*result.size());
    ASAN_UNPOISON_MEMORY_REGION(result.data(),8);
    uint n = result[0];
    for (uint i = 0; i < n; ++i) {
        auto row = result.data()+2+73*i, probes = result.data()+ns::probes_at+12*i;
        ASAN_UNPOISON_MEMORY_REGION(row,7*4);
        ASAN_UNPOISON_MEMORY_REGION(probes,4);
        check(row[2] <= 11 && probes[0] <= 11);
        ASAN_UNPOISON_MEMORY_REGION(row,4*(7+6*row[2]));
        ASAN_UNPOISON_MEMORY_REGION(probes,4*(1+probes[0]));
    }
    ASAN_UNPOISON_MEMORY_REGION(result.data()+ns::masks_at,4*n);
    check(ns::emit(result.data(),result.size(),raw[3],raw[4],raw[5],raw[7],packed.data(),packed.size()));
    replay_committed(snapshot.data(),result.data(),wire[2],packed.data());
    ASAN_UNPOISON_MEMORY_REGION(result.data(),4*result.size());
    auto packet = transfer(packed);
    for (bool auditing : {true,false}) {
        Words host(ns::max_words+1,0xaaaaaaaa), audit(auditing ? raw.size() : 0);
        unsigned used=~0u;
        double times[8]{};
        downloads.clear();
        check(!hr_prefix_run_sparse_v1(wire.data(),wire.size()*4,raw.size()*4,0,groups,wire[2],0,offset,
                                       host.data(),ns::max_words,&used,auditing ? audit.data() : nullptr,times));
        check(used==packet.size() && std::equal(packet.begin(),packet.end(),host.begin()));
        check(host[used]==0xaaaaaaaau);
        if (auditing) {
            check(audit==snapshot);
        } else check(times[7]==0);
        check(downloads==expected_downloads(used,audit.size()));
    }
    // Re-enter the actual C++ host adapter with the archived dense image.
    // All sampled commands use stage-zero bounds (no layer payload).
    auto dense_input = read_file("dense_input");
    Words bounds(wire.begin()+offset,wire.end());
    check(bounds.size()==16 && bounds[10]==0 && bounds[15]==0);
    const uint tiles_at=wire[2]-tiles;
    for (uint t=0;t<tiles;++t) bounds.push_back((dense_input.at(tiles_at+t)<<8)|t);
    auto root=std::filesystem::current_path();
    const auto stem=std::to_string(dense_input[1])+"-0.bin";
    for (bool auditing : {false,true}) {
        auto dir=root/(auditing ? "host-audit" : "host-compact");
        std::filesystem::create_directories(dir);
        std::filesystem::current_path(dir);
        check(!setenv("HR_SEED_SPARSE_AUDIT",auditing ? "1" : "0",1));
        downloads.clear();
        auto actual=patch_live::run(dense_input,bounds,nullptr,nullptr);
        check(actual.pops.size()==packet[0] && actual.stop==packet[1]);
        check(read_file(("return-"+stem).c_str())==packet && read_file(("wire-"+stem).c_str())==wire);
        check(patch_live::committed_input()==snapshot);
        check(std::filesystem::exists("audit-"+stem)==auditing);
        if (auditing) check(read_file(("audit-"+stem).c_str())==snapshot);
        check(downloads==expected_downloads(packet.size(),auditing ? snapshot.size() : 0));
        const auto expected=seed_return::decode(packet,grid);
        for (size_t i=0;i<expected.pops.size();++i) {
            auto& a=actual.pops[i]; auto& b=expected.pops[i];
            check(a.geometry_requests==b.geometry_requests && a.words[2]==b.words[2] && a.probes[0]==b.probes[0]);
            check(std::equal(a.words.begin(),a.words.begin()+7+6*a.words[2],b.words.begin()));
            check(std::equal(a.probes.begin(),a.probes.begin()+1+a.probes[0],b.probes.begin()));
        }
        patch_live::discard_speculative_snapshot();
        check(patch_live::committed_input().empty());
        std::filesystem::current_path(root);
    }
    const auto batch = seed_return::decode(packet,grid);
    Words rows{uint(batch.pops.size()),batch.stop}, probes, masks;
    for (const auto& pop : batch.pops) {
        rows.insert(rows.end(),pop.words.begin(),pop.words.begin()+7+6*pop.words[2]);
        probes.insert(probes.end(),pop.probes.begin(),pop.probes.begin()+1+pop.probes[0]);
        masks.push_back(pop.geometry_requests);
    }
    save("rows",rows);
    save("probes",probes);
    save("masks",masks);
    save("packet",packet);
    save("audit",snapshot);
}

static void bounds() {
    const seed_return::Grid grid(Words{0,0,0,3,3,4,0,19});
    const auto neighbors = grid.neighbors(4);
    Words scratch(ns::scratch_words,0xdddddddd), packed(ns::max_words+1,0xacacacac);
    for (uint i = 0; i < ns::cap; ++i) {
        auto r = scratch.data()+2+73*i, probes = scratch.data()+ns::probes_at+12*i;
        r[0]=4; r[1]=42; r[3]=1; r[4]=0; r[5]=19; r[6]=0xffff;
        uint j=0;
        for (uint d=0; d<12; ++d) {
            if (d==8) continue;
            auto v=r+7+6*j;
            probes[++j]=uint(neighbors[d]);
            v[0]=probes[j]; v[1]=0xff000000u+j; v[2]=0x7fc00000u+j;
            v[3]=4; v[4]=19; v[5]=0xffffff00u+j+16;
        }
        probes[0]=r[2]=j;
        scratch[ns::masks_at+i]=i%256;
    }
    auto emit = [&](uint src_words,uint dst_words) {
        return ns::emit(scratch.data(),src_words,3,3,4,19,packed.data(),dst_words);
    };
    for (uint n=0; n<=ns::cap; ++n) {
        scratch[0]=n;
        scratch[1]=n%7;
        const uint exact=3+39*n+(n+3)/4, size=n ? ns::masks_at+n : 2;
        packed[exact]=0xacacacac;
        check(emit(size,exact) && ns::occupied(packed.data())==exact && packed[exact]==0xacacacac);
        const auto batch=seed_return::decode(transfer(packed),grid);
        check(batch.stop==n%7 && batch.pops.size()==n);
        for (uint i=0; i<n; ++i) {
            auto& p=batch.pops[i];
            check(std::equal(p.words.begin(),p.words.end(),scratch.begin()+2+73*i));
            check(std::equal(p.probes.begin(),p.probes.end(),scratch.begin()+ns::probes_at+12*i));
            check(p.geometry_requests==i%256);
        }
        check(!emit(size-1,exact) && !ns::occupied(packed.data()));
        check(!emit(size,exact-1));
    }
    scratch[0]=1; scratch[1]=0;
    for (uint hits=0; hits<=11; ++hits) for (uint offers=0; offers<=hits; ++offers) {
        scratch[ns::probes_at]=hits;
        scratch[4]=offers;
        check(emit(ns::scratch_words,ns::max_words));
        const auto batch=seed_return::decode(transfer(packed),grid);
        check(batch.pops.at(0).probes[0]==hits && batch.pops[0].words[2]==offers);
    }
    auto corrupt = [&](uint at,uint value) {
        const uint old=scratch[at];
        scratch[at]=value;
        check(!emit(ns::scratch_words,ns::max_words) && !ns::occupied(packed.data()));
        scratch[at]=old;
    };
    for (uint excess : {481u,1024u,4096u,16384u,~0u}) corrupt(0,excess);
    corrupt(1,7); corrupt(1,~0u); corrupt(2,36);
    corrupt(4,12); corrupt(5,2); corrupt(6,2); corrupt(ns::probes_at,12);
    corrupt(ns::probes_at+1,4); corrupt(ns::probes_at+2,scratch[ns::probes_at+1]);
    corrupt(9,4); corrupt(9+3,0); corrupt(9+4,0); corrupt(ns::masks_at,256);
    // At the corner, a request for W would index outside the host grid.
    scratch[2]=0; scratch[ns::probes_at]=scratch[4]=0; scratch[ns::masks_at]=16;
    check(!emit(ns::scratch_words,ns::max_words));
    scratch[ns::masks_at]=0;
    check(!ns::emit(scratch.data(),ns::scratch_words,0,3,4,19,packed.data(),ns::max_words));
    check(!ns::emit(scratch.data(),ns::scratch_words,3,3,5,19,packed.data(),ns::max_words));
    check(!ns::emit(scratch.data(),ns::scratch_words,1u<<30,2,4,19,packed.data(),ns::max_words));
    scratch[2]=~0u;
    check(ns::emit(scratch.data(),ns::scratch_words,1u<<30,1,4,19,packed.data(),ns::max_words));
    check(transfer(packed)[3]==~0u);
    scratch[2]=~0u-1;
    scratch[ns::probes_at]=1;
    scratch[ns::probes_at+1]=~0u; // The last node is also a legal destination.
    check(ns::emit(scratch.data(),ns::scratch_words,1u<<30,1,4,19,packed.data(),ns::max_words));
    const seed_return::Grid large(Words{0,0,0,1u<<30,1,4,0,19});
    check(seed_return::decode(transfer(packed),large).pops[0].probes[1]==~0u);
    scratch[ns::probes_at]=0;
    auto reject_packet = [&](Words data) {
        try { (void)seed_return::decode(data,grid); }
        catch (const std::invalid_argument&) { return; }
        throw std::runtime_error("corrupt packet accepted");
    };
    const uint five=ns::flag|5;
    reject_packet({1,0,five,4,0,0,0,0,256}); // Dirty mask padding.
    reject_packet({1,0,five,0,0,0,0,0,16});  // Off-board request.
    reject_packet({1,0,five,4,0,1u<<12,0,0,0}); // Offer without probe.
    reject_packet({1,0,five,4,0,1u<<8,0,0,0});  // Own layer.
    reject_packet({1,0,five,4,0,1u<<26,0,0,0}); // Excess literal bits.
    reject_packet({1,0,five,4,0,1u|(1u<<12)|(1u<<26),0,0,0});
    reject_packet({1,0,five,4,0,7u|(7u<<12),0,0,0}); // Missing directory.
    reject_packet({1,0,five,4,0,0,0,0});
    reject_packet({1,0,five,4,0,0,0,0,0,0});
    // A valid node outside the resident tile cannot enter the snapshot.
    Words snapshot(1+30+384+4*64*9);
    snapshot[3]=16; snapshot[4]=8; snapshot[15]=8; snapshot[30]=0;
    auto before=snapshot;
    scratch[2]=8; scratch[ns::masks_at]=0;
    check(ns::emit(scratch.data(),ns::scratch_words,16,8,4,19,packed.data(),ns::max_words));
    replay_committed(snapshot.data(),scratch.data(),31,packed.data());
    check(snapshot==before && !ns::occupied(packed.data()));
    // If emission already failed, even a corrupt result count is never replayed.
    scratch[0]=~0u;
    replay_committed(snapshot.data(),scratch.data(),31,packed.data());
    check(snapshot==before);
    check(!ns::download(nullptr,nullptr,2,[](auto,auto,uint){check(false);}));
    for (Words hdr : {Words{481,0,ns::flag},Words{0,7,ns::flag},Words{0,0,0},
                      Words{1,0,ns::flag|4},Words{1,0,ns::flag|40},Words{1,0,five}}) {
        uint observed[3], copied=0;
        check(!ns::download(hdr.data(),observed,3,[&](auto dst,auto src,uint n) {
            check(!copied && n==3); copied=n; std::copy_n(src,n,dst);
        }) && copied==3);
    }
}
int main(int argc,char** argv) {
    if (argc==1) bounds();
    else { check(argc==2); replay(std::stoul(argv[1])); }
}
