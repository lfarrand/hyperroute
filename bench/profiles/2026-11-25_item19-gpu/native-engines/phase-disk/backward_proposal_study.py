# SPDX-License-Identifier: AGPL-3.0-or-later
"""Prepare a private wave-pricing build on the pinned split backward heap."""
from hashlib import sha256

from corner_batch_bound import ROOT
from corner_page_batch import replace


def prepare(tree):
    src = tree/"src"
    path = src/"backward_kernels.hpp"
    hip = src/"radeon_backward.hip"
    for f, digest in ((path, KERNEL_PIN), (hip, HIP_PIN)):
        if sha256(f.read_bytes()).hexdigest() != digest:
            raise ValueError("split queue source pin differs")
    source = path.read_text()
    start = source.index("__device__ float via_price(")
    end = source.index("__global__ void walk(", start)
    via = source[start:end].replace("via_price(", "proposal_via(").replace("Site* sites", "const Site* sites")
    via = replace(via, "Site& site=sites[i];", "Site site=sites[i];")
    load = source.index("__global__ void load_rows(", end)
    path.write_text(source[:start]+via+'#include "backward_proposals.hpp"\n'+source[load:])
    (src/"backward_proposals.hpp").write_bytes((ROOT/"backward_proposals.hpp").read_bytes())
    s = replace(hip.read_text(), "    Buffer<uint4> status;", """    Buffer<uint4> status;
    Buffer<U> proposal_words, batch_count;
    Buffer<Batch> batches;""")
    s = replace(s, "    state=new State;", """    if (prop.warpSize!=32) throw std::runtime_error("unexpected Radeon wave width");
    state=new State;""")
    s = replace(s, "        s.pops.reserve(256);", """        s.proposal_words.reserve(32*(2*(12+4*(L-1))+4*(4+2*16)));
        s.batches.reserve(s.seed.capacity+s.generated.capacity+1);
        s.batch_count.reserve(1);
        s.pops.reserve(256);""")
    s = replace(s, "walk<<<1,64,", "walk<<<1,32,")
    s = replace(s, "s.journal.ptr,s.vvalid.ptr,s.svalid.ptr,shape);",
                "s.journal.ptr,s.vvalid.ptr,s.svalid.ptr,shape,s.proposal_words.ptr,s.batches.ptr,s.batch_count.ptr);")
    s = replace(s, "    auto applied=Clock::now();", """    U rounds;
    s.batch_count.get(&rounds,1);
    if (!rounds || rounds>s.batches.capacity) throw std::runtime_error("invalid wave round count");
    std::vector<Batch> ledger(rounds);
    static_assert(sizeof(Batch)==24);
    s.batches.get(ledger.data(),rounds);
    auto applied=Clock::now();
    char batch_name[80];
    std::snprintf(batch_name,sizeof(batch_name),"wave-%u-part-%u.bin",build,sequence);
    write_file(batch_name,ledger.data(),rounds*sizeof(Batch));""")
    hip.write_text(s)


KERNEL_PIN = "3d083ed94b0cb2e30fc21f4388410585789c17a0fc02ec99d6a69693f28c3f22"
HIP_PIN = "2771b1cc9ecec05a6095e786da50ff7c2bd324875fe00207d702541adc3008e8"


def prepare_coalescing(tree):
    src = tree/"src"
    path = src/"backward_proposals.hpp"
    if path.read_bytes() != (ROOT/path.name).read_bytes():
        raise ValueError("original proposal code differs")
    s = path.read_text()
    a = s.index("__device__ uint cache_conflict(")
    b = s.index("__device__ void commit(", a)
    s = s[:a]+'#include "backward_cache_commit.hpp"\n\n'+s[b:]
    s = replace(s, "const uint* words=scratch+i*stride;", "uint* words=scratch+i*stride;")
    path.write_text(replace(s, "cache_conflict(words,p.words,sq,sites)", "reconcile_cache(words,p.words,sq,sites,c)"))
    (src/"backward_cache_commit.hpp").write_bytes((ROOT/"backward_cache_commit.hpp").read_bytes())
