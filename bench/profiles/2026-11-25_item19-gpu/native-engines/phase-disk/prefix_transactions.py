# SPDX-License-Identifier: AGPL-3.0-or-later
"""Reconcile independent speculative expansions against the exact ordered frontier."""
import csv
import json
from pathlib import Path
import subprocess
import sys
from tempfile import TemporaryDirectory
from zipfile import ZipFile

from heap_handback_evidence import replay
from patch_frontier_evidence import decode_rows, words
from radeon_prefix import kernel_source

ROOT = Path(__file__).resolve().parent


def transactional_source(kernel):
    def replace(text, original, changed, expected=1):
        if text.count(original) != expected:
            raise ValueError(f"unexpected search source at {original}")
        return text.replace(original, changed)

    kernel = replace(kernel, "struct Search {", """
struct OfferGuard {
    float cost;
    uint direction, since;
    bool via;
};
struct Overlay {
    Records<Node> nodes;
    Records<Site> sites;
    std::vector<PrefixKey> offers;
    std::map<int,std::vector<std::pair<float,float>>> rejected;
    std::map<int,std::pair<float,float>> passed;
    std::map<int,OfferGuard> improving;
};
struct Search {
    Overlay* overlay = nullptr;
    Node& mutable_node(int i) { return overlay->nodes.access(i, nodes); }
    Site& mutable_site(int i) { return overlay->sites.access(i, sites); }
""")
    # All other node/site reads in this kernel use immutable geometry, corridor and occupancy.
    for original, changed, expected in (
            ("Node& cur=nodes[l*area()+k]", "Node& cur=mutable_node(l*area()+k)", 1),
            ("Node& dest=nodes[l*area()+nk]", "Node& dest=mutable_node(l*area()+nk)", 1),
            ("Node& dest=nodes[j*area()+k]", "Node& dest=mutable_node(j*area()+k)", 2),
            ("Node& prev=nodes[layer(parent)*area()+t]", "Node& prev=mutable_node(layer(parent)*area()+t)", 1),
            ("Site& site=sites[k]", "Site& site=mutable_site(k)", 1)):
        kernel = replace(kernel, original, changed, expected)
    # Preserve the exact binary32 expressions and the original short-circuit gate.
    planar = "g+(stride+b)>=dest.g || g+(stride*(1.0f+dest.history)+b)>=dest.g"
    guard = "if (dest.seen==p->gen && (" + planar + ")) continue;"
    kernel = replace(kernel, guard, "if (dest.seen==p->gen && (" + planar + ")) {"
                     " overlay->rejected[l*area()+nk].emplace_back(g+(stride+b),g+(stride*(1.0f+dest.history)+b)); continue; }")
    via = "g+p->via_cost>=dest.g ||\n                    g+p->via_cost*(1.0f+dest.history)>=dest.g"
    guard = "if (dest.forbidden || (dest.seen==p->gen && (" + via + "))) continue;"
    kernel = replace(kernel, guard, "if (dest.forbidden) continue;\n"
                     "                if (dest.seen==p->gen && (" + via + ")) {"
                     " overlay->rejected[j*area()+k].emplace_back(g+p->via_cost,g+p->via_cost*(1.0f+dest.history)); continue; }")
    kernel = replace(kernel, "            bool terminal=dest.fields", """            overlay->passed[l*area()+nk]={g+(stride+b),g+(stride*(1.0f+dest.history)+b)};
            bool terminal=dest.fields""")
    kernel = replace(kernel, "                mask|=1u<<j;", """                overlay->passed[j*area()+k]={g+p->via_cost,g+p->via_cost*(1.0f+dest.history)};
                mask|=1u<<j;""")
    kernel = replace(kernel, "        bool reopened=seen", """        int idx=layer(nb)*area()+slot(dx(nb),dy(nb));
        if (!overlay->improving.emplace(idx,OfferGuard{cost,direction,since,direction==8}).second)
            throw std::logic_error("same proposal offered a destination twice");
        bool reopened=seen""")
    kernel = replace(kernel, "uint i=size++;", """if (overlay) { overlay->offers.push_back(key); return; }
        uint i=size++;""")
    start = kernel.index("__global__ void run_patch(")
    begin = kernel.index("    const Params* p=", start)
    end = kernel.index("    uint completed=0;", begin)
    setup = kernel[begin:end]
    return kernel[:start] + "Search initial_state(uint* raw, PrefixKey* heap) {\n" + setup + "    return s;\n}\n"


def collect(root=ROOT, compiler_flags=()):
    results = []
    with (ZipFile(root / "m4-queue-prefix.zip") as queue,
          ZipFile(root / "m4-patch-occupancy-halo.zip") as halo,
          ZipFile(root / "m4-heap-handback.zip") as heaps,
          TemporaryDirectory() as tmp):
        path = Path(tmp)
        def source(name):
            return queue.read("live/source/src/" + name).decode()
        kernel = kernel_source(source("patch_kernel.hpp"), source("patch_plane_decode.hpp"))
        ref = kernel.replace("while (completed<1024)", "while (completed<pop_limit)")
        finish = "result[0]=completed; result[1]=uint(reason);"
        if ref.count(finish) != 1:
            raise ValueError("unknown reference exit")
        (path / "reference.hpp").write_text(ref.replace(finish, finish + " reference_heap_size=s.size; reference_valid=s.valid;"))
        (path / "transactions.hpp").write_text(transactional_source(kernel))
        exe = path / "check"
        subprocess.run(["c++", "-std=c++20", "-O2", "-ffp-contract=off", "-I", str(path),
                        *compiler_flags, str(root / "prefix_transactions.cpp"), "-o", str(exe)], check=True)
        for suite, archive, limit in (("halo", halo, 128), ("queue", queue, 1024)):
            for sample in json.loads(archive.read("summary.json"))["samples"]:
                stem = "tiles-{ordinal}-{part}".format(**sample)
                for suffix in (".bin", ".device"):
                    (path / (stem + suffix)).write_bytes(archive.read(stem + suffix))
                output = subprocess.check_output([exe, path / (stem + ".bin"), path / (stem + ".device"),
                                                  str(limit)], text=True)
                widths = [json.loads(line) for line in output.splitlines()]
                if any(r["committed"] != sample["committed"] for r in widths):
                    raise ValueError("commit count differs from live sample")
                if suite == "queue":
                    accepted = decode_rows(words(archive.read(stem + ".device"))[2:])
                    pops, pushes = replay(heaps.read(stem + ".entry-heap"), heaps.read(stem + ".exit-heap"), accepted)
                    if pushes != sample["offers"] or pops < len(accepted):
                        raise ValueError("full host heap handback differs")
                for row in widths:
                    results.append(dict(suite=suite, **{k: sample[k] for k in ("ordinal", "part", "phase", "holdout")},
                                        **row))
    return results


def budgets(rows, root=ROOT):
    """Conditional total per batch, retaining the original placement clocks' trial identity."""
    with (ZipFile(root / "studypc-live-tile-directory.zip") as pc,
          ZipFile(root / "m4-queue-prefix.zip") as queue):
        measured = json.loads(pc.read("summary.json"))
        clocks = [r for r in json.loads(queue.read("summary.json"))["transfer_budget"] if r["engine"] == "hip"]
    selects = {(r["ordinal"], r["part"]): r for r in rows
               if r["suite"] == "queue" and r["width"] == 32 and r["validation"] == "offers"}
    result = []
    for sample, timing in zip(measured["samples"], measured["cpu"], strict=True):
        key = sample["ordinal"], sample["part"]
        r = selects.pop(key)
        if (timing["ordinal"], timing["part"]) != key or r["committed"] != sample["committed"]:
            raise ValueError("mismatched prefix")
        for trial, allowance in zip(clocks, sample["control_integration_allowance_us"], strict=True):
            expected = trial[r["phase"]]["integration_ns_per_pop"] * r["committed"] / 1000
            if expected != allowance:
                raise ValueError("mismatched integration allowance")
            cpu = timing["cpu_expansion_us"]
            result.append(dict(round=trial["round"], ordinal=key[0], part=key[1], phase=r["phase"],
                               holdout=r["holdout"], committed=r["committed"], batches=r["batches"],
                               cpu_us=cpu, integration_us=allowance, total_ns_per_batch=(cpu/3+allowance)*1000/r["batches"],
                               **{k: trial[k] for k in ("negotiation_s", "second_chance_s", "combined_s", "whole_s")}))
    if selects:
        raise ValueError("unmatched prefix")
    return result


def write_csv(rows, stream):
    writer = csv.DictWriter(stream, fieldnames=list(rows[0]), lineterminator="\n")
    writer.writeheader()
    writer.writerows(rows)


if __name__ == "__main__":
    import argparse
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--budgets", action="store_true")
    options = parser.parse_args()
    rows = collect()
    write_csv(budgets(rows) if options.budgets else rows, sys.stdout)
