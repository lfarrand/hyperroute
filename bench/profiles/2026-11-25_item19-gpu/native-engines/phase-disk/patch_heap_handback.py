# SPDX-License-Identifier: AGPL-3.0-or-later
"""Apply a committed device prefix to the live host radix heap in one handback."""
from argparse import ArgumentParser
from pathlib import Path

from instrument import change


def prepare(tree):
    src = tree/"src"
    kernel = src/"patch_kernel.hpp"
    change(kernel, "    device ulong* queue;", """    device ulong* queue;
    device uint* origin;
    device uint* removed_at;
    uint row_index, popped_origin;""")
    change(kernel, "    void push(ulong key) {", "    void push(ulong key,uint tag) {")
    change(kernel, "            queue[i]=queue[parent];", "            origin[i]=origin[parent]; queue[i]=queue[parent];")
    change(kernel, "        queue[i]=key;", "        origin[i]=tag; queue[i]=key;")
    change(kernel, "        ulong key=queue[0], last=queue[--size];",
           "        popped_origin=origin[0];\n        ulong key=queue[0], last=queue[--size];\n        uint last_tag=origin[size];")
    change(kernel, "            queue[i]=queue[child];", "            origin[i]=origin[child]; queue[i]=queue[child];")
    change(kernel, "        if (size) queue[i]=last;", "        if (size) { queue[i]=last; origin[i]=last_tag; }")
    change(kernel, "        push((ulong(hi)<<32)|uint(nb));", """        const uint tag=11*row_index+row[2];
        removed_at[tag]=~0u;
        push((ulong(hi)<<32)|uint(nb),tag);""")
    change(kernel, "    device uint* ptr=raw+30;", """    const uint entries=1024+11*1024;
    s.origin=reinterpret_cast<device uint*>(heap+entries);
    device uint* header=result+2+1024*(73+12);
    device uint* sequence=header+2;
    s.removed_at=sequence+2*entries;
    device uint* masks=s.removed_at+11*1024;
    header[0]=0; header[1]=0;
    uint sequence_size=0,retired=0;
    device uint* ptr=raw+30;""")
    change(kernel, "s.push((ulong(ptr[1])<<32)|ptr[0]);", "s.push((ulong(ptr[1])<<32)|ptr[0],~0u);")
    change(kernel, "        ulong k=s.pop();", """        s.row_index=completed;
        ulong k=s.pop();
        sequence[2*sequence_size]=uint(k); sequence[2*sequence_size+1]=uint(k>>32); ++sequence_size;
        if (s.popped_origin==~0u) ++retired;
        else s.removed_at[s.popped_origin]=completed;""")
    change(kernel, "        ++completed;", """        ++completed;
        // A later interrupted expansion has no effect on the committed boundary.
        header[0]=sequence_size; header[1]=retired;""")
    change(kernel, "    result[0]=completed;", """    for (uint i=0;i<completed;++i) {
        uint mask=0;
        for (uint j=0;j<result[2+73*i+2];++j) {
            if (s.removed_at[11*i+j]>=completed) mask|=1u<<j;
        }
        masks[i]=mask;
    }
    result[0]=completed;""")
    batch = src/"patch_live.hpp"
    change(batch, "    uint32_t stop=0;", """    uint32_t stop=0, retired=0;
    std::vector<uint64_t> sequence, survivors;""")
    host = src/"patch_live.mm"
    change(host, "8*(1024+1024*11)", "12*(1024+1024*11)")
    change(host, "4*(2+1024*(73+12))", "4*(2+1024*(73+12)+2+2*(1024+11*1024)+11*1024+1024)")
    change(host, "        for (unsigned i=0;i<data[0];++i) {", """        constexpr unsigned entries=1024+11*1024;
        const auto* header=data+2+1024*(73+12);
        const auto* sequence=header+2;
        const auto* masks=sequence+2*entries+11*1024;
        batch.retired=header[1];
        if (header[0]>entries || header[1]>input[26]) throw std::runtime_error("invalid retired queue prefix");
        for (unsigned i=0;i<header[0];++i) {
            batch.sequence.push_back((uint64_t(sequence[2*i+1])<<32)|sequence[2*i]);
        }
        for (unsigned i=0;i<data[0];++i) {""")
    change(host, "            std::copy_n(src,7+6*src[2],p.words.begin());", """            if ((masks[i]>>src[2])!=0) throw std::runtime_error("invalid surviving offer mask");
            for (unsigned j=0;j<src[2];++j) if (masks[i]&(1u<<j)) {
                const auto* offer=src+7+j*6;
                batch.survivors.push_back((uint64_t(offer[1])<<32)|offer[0]);
            }
            std::copy_n(src,7+6*src[2],p.words.begin());""")
    heap = src/"astar_heap.hpp"
    change(heap, "    std::size_t size() const { return size_; }",
           "    std::size_t size() const { return size_; }\n    uint64_t pivot() const { return last_; }")
    search = src/"router_search.cpp"
    change(search, "    size_t cursor=0;", """    size_t cursor=0, returned_key=0;
    std::vector<uint64_t> original_keys;
    auto audit_heap=[&](const std::string& path) {
        std::size_t examined=0;
        auto keys=open.first_keys(open.size(),examined);
        const uint64_t prefix[]{open.pivot(),uint64_t(keys.size())};
        std::ofstream out;
        out.exceptions(std::ios::badbit|std::ios::failbit);
        out.open(path,std::ios::binary);
        out.write(reinterpret_cast<const char*>(prefix),sizeof(prefix));
        out.write(reinterpret_cast<const char*>(keys.data()),std::streamsize(8*keys.size()));
    };""")
    change(search, "    while (!open.empty()) {\n        auto trigger_rekey",
           "    while (!open.empty() || cursor<device.pops.size()) {\n        auto trigger_rekey")
    change(search, "            device.pops.clear(); cursor=0;",
           '            if (cursor<device.pops.size()) throw std::logic_error("rekey inside sampled device prefix");\n            device.pops.clear(); cursor=0;')
    change(search, "        const uint64_t top = open.pop();\n        const int n = detail::heap_node(top);\n        const float f_pop",
           "        const uint64_t top = cursor<device.pops.size() ? device.sequence.at(returned_key++) : open.pop();\n        const int n = detail::heap_node(top);\n        const float f_pop")
    change(search, "            device=patch_live::run(input);", """            audit_heap(stem+".entry-heap");
            device=patch_live::run(input);
            original_keys=keys;
            returned_key=1; // The host popped the accepted entry before the handoff.
            if (!device.pops.empty() && (!device.retired || device.sequence.empty() || device.sequence.front()!=top))
                throw std::runtime_error("invalid first device key");""")
    change(search, "                open.push((uint64_t(data[1])<<32)|data[0]);", "")
    change(search, "row[2],row[4],pop.probes[0]);", """row[2],row[4],pop.probes[0]);
            if (cursor==device.pops.size()) {
                if (returned_key!=device.sequence.size()) throw std::runtime_error("unused device keys");
                for (unsigned i=1;i<device.retired;++i)
                    if (open.empty() || open.pop()!=original_keys.at(i)) throw std::runtime_error("wrong original key retired");
                const uint64_t maximum=*std::max_element(device.sequence.begin(),device.sequence.end());
                const bool advance=maximum>open.pivot();
                if (advance) {
                    open.push(maximum);
                    if (open.pop()!=maximum || open.pivot()!=maximum) throw std::runtime_error("wrong radix pivot");
                }
                for (auto key:device.survivors) open.push(key);
                const auto stem="tiles-"+std::to_string(ordinal)+"-"+std::to_string(part);
                audit_heap(stem+".exit-heap");
                std::fprintf(stderr,"hr_heap_exit %u %d %zu %u %zu %d\\n",
                             ordinal,part,returned_key,device.retired,device.survivors.size(),int(advance));
            }""")


if __name__=="__main__":
    parser=ArgumentParser(description=__doc__)
    parser.add_argument("source",type=Path)
    prepare(parser.parse_args().source)
