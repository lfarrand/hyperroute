// SPDX-License-Identifier: AGPL-3.0-or-later
#include "portable_run.hpp"
#include <fstream>
#include <string>

using seed_return::Words;

static void check(bool ok) {
    if (!ok) throw std::runtime_error("fixture comparison failed");
}

template<class F> static void rejects(F fn) {
    try { fn(); }
    catch (const std::invalid_argument&) { return; }
    throw std::runtime_error("invalid fixture accepted");
}

static Words read_words(const char* path) {
    std::ifstream f(path, std::ios::binary | std::ios::ate);
    f.exceptions(std::ios::badbit | std::ios::failbit);
    const size_t bytes = static_cast<size_t>(f.tellg());
    check(bytes%4 == 0);
    Words data(bytes/4);
    f.seekg(0);
    f.read(reinterpret_cast<char*>(data.data()), bytes);
    return data;
}

static void write_words(const char* path, const Words& words) {
    std::ofstream f;
    f.exceptions(std::ios::badbit | std::ios::failbit);
    f.open(path, std::ios::binary);
    f.write(reinterpret_cast<const char*>(words.data()), 4*words.size());
}

static void bounds() {
    using namespace seed_return;
    const Grid grid(Words{0,0,0,3,3,4,0,5});
    Words scratch(mask_base+120);
    check(encode(scratch, grid) == Words({0,0,sparse}));
    check(decode(Words{0,0,sparse}, grid).pops.empty());
    scratch[0] = cap;
    const unsigned node = 4;
    const auto neighbors = grid.neighbors(node);
    for (unsigned i = 0; i < cap; ++i) {
        auto row = scratch.data()+2+73*i;
        auto probes = scratch.data()+probe_base+12*i;
        row[0] = node;
        row[2] = 11;
        unsigned j = 0;
        for (unsigned d = 0; d < 12; ++d) {
            if (d == 8) continue;  // Via to the current layer.
            probes[++j] = unsigned(neighbors[d]);
            auto v = row+7+6*(j-1);
            v[0] = probes[j];
            v[1] = 0x80000000u+j;
            v[2] = 0x7fc00000u+j;
            v[3] = node;
            v[4] = grid.generation;
            v[5] = 0xffffff00u+j+16;
        }
        probes[0] = j;
        scratch[mask_base+i/4] = 0x3f80ff00;
    }
    const auto packet = encode(scratch, grid);
    check(packet.size()*4 == 75372); // 12 + 480*(5+1+33)*4 + 480
    auto batch = decode(packet, grid);
    for (unsigned i = 0; i < cap; ++i) {
        const auto& p = batch.pops[i];
        check(std::equal(p.words.begin(), p.words.end(), scratch.begin()+2+73*i));
        check(std::equal(p.probes.begin(), p.probes.end(), scratch.begin()+probe_base+12*i));
        check(p.geometry_requests == ((0x3f80ff00u >> (8*(i%4))) & 255));
    }
    auto malformed = [&](size_t at, unsigned value) {
        auto damaged = packet;
        damaged[at] = value;
        rejects([&] { decode(damaged, grid); });
    };
    malformed(0, 481);
    malformed(1, 7);
    malformed(2, 0);
    malformed(2, 0xffffffffu);
    malformed(3, 36);                       // Pop outside grid.
    malformed(5, packet[5] | (1u << 8));    // Probe via to own layer.
    malformed(5, packet[5] & ~1u);          // Offer without probe.
    malformed(8, 0xffffffffu);              // Unused high directory bits.
    rejects([&] { decode(View(packet).first(packet.size()-1), grid); });
    rejects([&] { decode(Words{1,0,sparse|5,4,0,0,0,0,256}, grid); });
    rejects([&] { decode(Words{1,0,sparse|5,4,0,7u|(7u<<12),0,0,0}, grid); });
    rejects([&] { decode(Words{1,0,sparse|5,4,0,1u|(1u<<12)|(1u<<26),0,0,0}, grid); });
    rejects([&] { decode(Words{1,0,sparse|6,4,0,0,0,0,0,0}, grid); });
    rejects([&] { encode(View(scratch).first(mask_base+119), grid); });
    auto bad_scratch = [&](size_t at, unsigned value) {
        auto damaged = scratch;
        damaged[at] = value;
        rejects([&] { encode(damaged, grid); });
    };
    bad_scratch(0, 481);
    bad_scratch(4, 12);
    bad_scratch(probe_base, 12);
    bad_scratch(probe_base+1, 36);
    bad_scratch(2+7+3, node+1);
    bad_scratch(2+7+4, grid.generation+1);
    bad_scratch(0, 1); // Leaves nonzero mask padding in the first word.
}

int main(int argc, char** argv) {
    if (argc == 1) {
        bounds();
        return 0;
    }
    check(argc == 3);
    // Only pinned first-part inputs validated by the Python driver reach the
    // diagnostic kernel. Reopen its complete adapter packet and host Batch.
    const auto wire = read_words(argv[1]);
    const unsigned offset = std::stoul(argv[2]);
    const auto raw = seed_return::View(wire).subspan(4);
    const seed_return::Grid grid(raw);
    const unsigned tiles = raw[15]/8, halos = raw[12];
    const unsigned copies = raw[17] && !raw[16] ? raw[5] : 1;
    const unsigned groups = tiles*38+halos*copies+(wire[2]+2*halos+63)/64;
    Words returned, audit(wire[1]);
    double times[8]{};
    check(portable_run(wire.data(),4*wire.size(),4*audit.size(),0,groups,wire[2],0,offset,
                       returned,audit.data(),times) == 0);
    const auto batch = seed_return::decode(returned, grid);
    Words rows{unsigned(batch.pops.size()),batch.stop}, probes, masks;
    for (const auto& p : batch.pops) {
        rows.insert(rows.end(), p.words.begin(), p.words.begin()+7+6*p.words[2]);
        probes.insert(probes.end(), p.probes.begin(), p.probes.begin()+1+p.probes[0]);
        masks.push_back(p.geometry_requests);
    }
    write_words("packet", returned);
    write_words("rows", rows);
    write_words("probes", probes);
    write_words("masks", masks);
    write_words("audit", audit);
}
