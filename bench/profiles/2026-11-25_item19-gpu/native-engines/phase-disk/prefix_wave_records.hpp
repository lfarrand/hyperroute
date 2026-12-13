// SPDX-License-Identifier: AGPL-3.0-or-later
struct WaveNode {
    int index, parent;
    uint g, seen, fields, visits, rejected;
    Node value;
    bool improving, via;
    float lower_a, lower_b, offered_cost;
    uint direction, since;

    __device__ bool dirty() const {
        return g!=__float_as_uint(value.g) || parent!=value.parent || seen!=value.seen || fields!=value.fields;
    }
    __device__ bool matches(const Node& now, bool popped, uint generation) const {
        uint check=fields^now.fields;
        if (!popped && !dirty()) check &= ~0x1000u;
        if (!check && g==__float_as_uint(now.g) && parent==now.parent && seen==now.seen) return true;
        // Each neighbour occurs at most once in a direction or destination layer.
        if (rejected==1 && visits==1 && now.seen==generation && (lower_a>=now.g || lower_b>=now.g)) return true;
        if (!improving || popped || visits!=(via ? 2u : 1u)) return false;
        bool live=now.seen==generation;
        if (live && (lower_a>=now.g || lower_b>=now.g || offered_cost>=now.g)) return false;
        bool reopen=live && (now.fields&0x1000u);
        bool invalid_now=reopen && since<((now.fields>>16)&255u);
        bool invalid_then=seen==generation && (fields&0x1000u) && since<((fields>>16)&255u);
        if (invalid_now!=invalid_then) return false;
        uint next=(now.fields&~0x10ffu)|direction;
        if (!reopen) next=(next&~0xff0000u)|(since<<16);
        return next==value.fields;
    }
};

struct WaveProposal {
    // The sampled four-layer kernel touches the popped node, eight planar neighbours,
    // three via destinations and at most 12 parent records. Overflow is diagnosed.
    WaveNode labels[24];
    uint used, last;
    int popped, site_index;
    Site site;
    uint site_seen, site_memo;
    uint valid_before, valid_after, row[73], probes[12];
    bool stale, overflow;
    Stop reason;

    __device__ Node& access(Node* nodes, int index) {
        for (uint i=0;i<used;++i) if (labels[i].index==index) {
            last=i;
            ++labels[i].visits;
            return labels[i].value;
        }
        if (used==24) {
            overflow=true;
            last=0;
            return labels[0].value;
        }
        last=used++;
        auto& record=labels[last];
        record.index=index;
        record.value=nodes[index];
        record.g=__float_as_uint(record.value.g);
        record.parent=record.value.parent;
        record.seen=record.value.seen;
        record.fields=record.value.fields;
        record.visits=1;
        record.rejected=0;
        record.improving=false;
        return record.value;
    }
    __device__ void bounds(float a,float b,bool rejected) {
        labels[last].lower_a=a;
        labels[last].lower_b=b;
        labels[last].rejected+=uint(rejected);
    }
    __device__ void offer(float cost,uint direction,uint since) {
        auto& label=labels[last];
        label.improving=true;
        label.via=direction==8;
        label.direction=direction;
        label.since=since;
        label.offered_cost=cost;
    }
};
