# SPDX-License-Identifier: AGPL-3.0-or-later
"""Build the resident 32-lane proposal and ordered-commit diagnostic from the pinned prefix."""
from pathlib import Path

from prefix_tile_directory import synchronized_runner, with_directory

ROOT = Path(__file__).resolve().parent


def once(source, old, new):
    if source.count(old) != 1:
        raise ValueError(f"unknown prefix source at {old}")
    return source.replace(old, new)


def wave_kernel(original):
    kernel = with_directory(original)
    kernel = once(kernel, "struct Search {", (ROOT / "prefix_wave_records.hpp").read_text() +
                  "\nstruct Search {\n    WaveProposal* tx;")
    kernel = once(kernel, "uint i=size++;", "if (tx) return;\n        uint i=size++;")
    for index, count in (("l*area()+k", 1), ("l*area()+nk", 1), ("j*area()+k", 2), ("layer(parent)*area()+t", 1)):
        before = "=nodes[" + index + "];"
        if kernel.count(before) != count:
            raise ValueError("mutable node access changed")
        kernel = kernel.replace(before, "=tx->access(nodes," + index + ");")
    kernel = once(kernel, "Site& site=sites[k];", """tx->site_index=k;
        tx->site=sites[k];
        tx->site_seen=tx->site.seen;
        tx->site_memo=tx->site.memo;
        Site& site=tx->site;""")
    before = "if (dest.seen==p->gen && (g+(stride+b)>=dest.g || g+(stride*(1.0f+dest.history)+b)>=dest.g)) continue;"
    kernel = once(kernel, before, """float lower_a=g+(stride+b), lower_b=g+(stride*(1.0f+dest.history)+b);
            bool rejected=dest.seen==p->gen && (lower_a>=dest.g || lower_b>=dest.g);
            tx->bounds(lower_a,lower_b,rejected);
            if (rejected) continue;""")
    before = "if (dest.forbidden || (dest.seen==p->gen && (g+p->via_cost>=dest.g ||\n                    g+p->via_cost*(1.0f+dest.history)>=dest.g))) continue;"
    kernel = once(kernel, before, """if (dest.forbidden) continue;
                float lower_a=g+p->via_cost, lower_b=g+p->via_cost*(1.0f+dest.history);
                bool rejected=dest.seen==p->gen && (lower_a>=dest.g || lower_b>=dest.g);
                tx->bounds(lower_a,lower_b,rejected);
                if (rejected) continue;""")
    kernel = once(kernel, "bool reopened=seen", "tx->offer(cost,direction,since);\n        bool reopened=seen")
    start = kernel.index("__global__ void run_patch(")
    setup = kernel[kernel.index("    const Params* p=", start):kernel.index("    uint completed=0;", start)]
    setup = once(setup, "    Search s;", "    Search& s=owner->search;\n    s.tx=nullptr;")
    setup = once(setup, "__shared__ PrefixTileDirectory directory;", "auto& directory=owner->directory;")
    init = """__global__ void start_waves(uint* raw, PrefixKey* heap, WaveOwner* owner) {
    owner->done=owner->batches=owner->proposals=owner->retired=owner->committed=0;
    owner->preempted=owner->labels=owner->sites=owner->validity=owner->stale=0;
"""
    return (kernel[:start] + (ROOT / "prefix_wave_search.hpp").read_text() + "\n" + init + setup +
            "}\n" + kernel[kernel.index("__global__ void decode_planes", start):])


def wave_runner(original):
    runner = synchronized_runner(original)
    runner = once(runner, "Buffer packet, raw, heap, result;", "Buffer packet, raw, heap, result, owner, proposals;")
    runner = once(runner, "times[0] = elapsed(start);", """state.owner.reserve(sizeof(WaveOwner));
        state.proposals.reserve(32*sizeof(WaveProposal));
        times[0] = elapsed(start);""")
    launch = "run_patch<<<1, 1>>>(state.raw.data, reinterpret_cast<PrefixKey*>(state.heap.data), state.result.data);"
    runner = once(runner, launch, """auto* owner=reinterpret_cast<WaveOwner*>(state.owner.data);
        auto* proposals=reinterpret_cast<WaveProposal*>(state.proposals.data);
        start_waves<<<1,1>>>(state.raw.data,reinterpret_cast<PrefixKey*>(state.heap.data),owner);
        checked(hipGetLastError());
        unsigned progress[10]{}, launches=0;
        do {
            run_waves<<<1,32>>>(owner,proposals,state.result.data);
            checked(hipGetLastError());
            checked(hipMemcpy(progress,owner,sizeof(progress),hipMemcpyDeviceToHost));
            if (++launches>1024) throw std::runtime_error("wave queue did not finish");
        } while (!progress[0]);""")
    return once(runner, "times[3] = elapsed(start);", """times[3] = elapsed(start);
        std::fprintf(stderr,"hr_prefix_schedule %zu %u %zu %zu %u %u %u %u %u %u %u %u %u\\n",
            bytes,launches,sizeof(WaveOwner),32*sizeof(WaveProposal),progress[1],progress[2],
            progress[3],progress[4],progress[5],progress[6],progress[7],progress[8],progress[9]);""")


def measured_batches(log, samples):
    """Join recorded Radeon counters to the independent causal price-and-commit schedule."""
    import csv
    with (ROOT / "prefix-transactions.csv").open() as file:
        expected = {(int(r["ordinal"]), int(r["part"])): r for r in csv.DictReader(file)
                    if (r["suite"], r["width"], r["validation"]) == ("queue", "32", "offers")}
    lines = [line.split()[1:] for line in log.splitlines() if line.startswith("hr_prefix_schedule ")]
    result = []
    fields = ("batches", "proposals", "retired", "committed", "preempted", "label_conflicts",
              "site_conflicts", "valid_conflicts", "stale")
    for sample, line in zip(samples, lines, strict=True):
        packet, launches, owner_bytes, private_bytes, *counters = map(int, line)
        key = sample["ordinal"], sample["part"]
        prior = expected.pop(key)
        row = dict(zip(fields, counters, strict=True))
        if (packet != sample["upload_bytes"] or row["committed"] != sample["committed"]
                or row != {k: int(prior[k]) for k in fields} or launches != (row["batches"]+31)//32
                or min(owner_bytes, private_bytes) <= 0):
            raise ValueError("device batch counters or prefix differ from the independent schedule")
        result.append(dict(ordinal=key[0], part=key[1], launches=launches, owner_bytes=owner_bytes,
                           proposal_bytes=private_bytes, progress_read_bytes=40*launches, **row))
    if expected:
        raise ValueError("missing wave result")
    return result
