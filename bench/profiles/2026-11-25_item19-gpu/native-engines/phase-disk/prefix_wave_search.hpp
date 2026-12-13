// SPDX-License-Identifier: AGPL-3.0-or-later
struct WaveOwner {
    uint done, batches, proposals, retired, committed, preempted, labels, sites, validity, stale;
    uint count;
    PrefixKey keys[32];
    Search search;
    PrefixTileDirectory directory;
};

__device__ void select_keys(WaveOwner& owner) {
    // Enumerate a sorted prefix of the binary heap without copying or modifying it.
    const Search& s=owner.search;
    uint candidates[33], count=1;
    candidates[0]=0;
    owner.count=0;
    while (count && owner.count<32) {
        uint best=0;
        for (uint i=1;i<count;++i)
            if (s.queue[candidates[i]]<s.queue[candidates[best]]) best=i;
        uint index=candidates[best];
        candidates[best]=candidates[--count];
        auto key=s.queue[index];
        owner.keys[owner.count++]=key;
        if (s.p->limited && key>=((PrefixKey(s.p->floor_hi)<<32)|s.p->floor_lo)) break;
        uint left=2*index+1;
        if (left<s.size) candidates[count++]=left;
        if (left+1<s.size) candidates[count++]=left+1;
    }
    ++owner.batches;
    owner.proposals+=owner.count;
}

__device__ void price_key(const WaveOwner& owner,uint ordinal,WaveProposal& p) {
    Search s=owner.search;
    s.tx=&p;
    s.probes=p.probes;
    p.popped=p.site_index=-1;
    p.used=p.probes[0]=p.row[2]=0;
    p.valid_before=p.valid_after=s.valid;
    p.overflow=p.stale=false;
    auto key=owner.keys[ordinal];
    if (s.p->limited && key>=((PrefixKey(s.p->floor_hi)<<32)|s.p->floor_lo)) {
        p.reason=external_key;
        return;
    }
    int n=int(uint(key)), x=s.dx(n), y=s.dy(n), l=s.layer(n), k=s.slot(x,y);
    if (k<0) { p.reason=outside; return; }
    p.popped=l*s.area()+k;
    auto& node=p.access(s.nodes,p.popped);
    if (node.seen!=s.p->gen) { p.reason=Stop(7); return; }
    if ((node.fields&0x1000u) || !isfinite(node.heuristic)) { p.stale=true; return; }
    uint hi=uint(key>>32);
    float f=__uint_as_float((hi&0x80000000u)?(hi&0x7fffffffu):~hi);
    p.reason=s.expand(key,n,l,x,y,k,f,p.row);
    p.valid_after=s.valid;
}

__device__ void finish_wave(WaveOwner& owner,uint* result,Stop reason) {
    owner.done=1;
    result[0]=owner.committed;
    result[1]=uint(reason);
}

__device__ void commit_wave(WaveOwner& o,WaveProposal* proposed,uint* result) {
    auto& s=o.search;
    for (uint i=0;i<o.count;++i) {
        auto& p=proposed[i];
        if (s.queue[0]!=o.keys[i]) { ++o.preempted; break; }
        if (p.overflow) { finish_wave(o,result,Stop(7)); return; }
        for (uint j=0;j<p.used;++j) {
            const auto& r=p.labels[j];
            if (!r.matches(s.nodes[r.index],r.index==p.popped,s.p->gen)) { ++o.labels; return; }
        }
        if (p.site_index>=0 && (s.sites[p.site_index].seen!=p.site_seen || s.sites[p.site_index].memo!=p.site_memo)) {
            ++o.sites;
            return;
        }
        if (s.valid!=p.valid_before) { ++o.validity; return; }
        s.pop();
        ++o.retired;
        if (p.stale) { ++o.stale; continue; }
        for (uint j=0;j<p.used;++j) {
            const auto& r=p.labels[j];
            if (r.dirty()) s.nodes[r.index]=r.value;
        }
        if (p.site_index>=0) {
            auto& site=s.sites[p.site_index];
            site.seen=p.site.seen;
            site.memo=p.site.memo;
        }
        s.valid=p.valid_after;
        for (uint j=0;j<p.row[2];++j) {
            const uint* offer=p.row+7+6*j;
            s.push((PrefixKey(offer[1])<<32)|offer[0]);
        }
        if (p.reason!=limit) { finish_wave(o,result,p.reason); return; }
        uint* row=result+2+73*o.committed;
        for (uint j=0;j<7+6*p.row[2];++j) row[j]=p.row[j];
        uint* probes=result+2+73*1024+12*o.committed;
        for (uint j=0;j<=p.probes[0];++j) probes[j]=p.probes[j];
        if (++o.committed==1024) { finish_wave(o,result,limit); return; }
    }
    if (!s.size) finish_wave(o,result,empty_queue);
}

__global__ void run_waves(WaveOwner* owner,WaveProposal* proposals,uint* result) {
    for (uint b=0;b<32;++b) {
        if (owner->done) return;
        if (!threadIdx.x) select_keys(*owner);
        __syncthreads();
        if (threadIdx.x<owner->count) price_key(*owner,threadIdx.x,proposals[threadIdx.x]);
        __syncthreads();
        if (!threadIdx.x) commit_wave(*owner,proposals,result);
        __syncthreads();
    }
}
