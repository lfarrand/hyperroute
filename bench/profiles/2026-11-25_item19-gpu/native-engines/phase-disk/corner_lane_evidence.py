# SPDX-License-Identifier: AGPL-3.0-or-later
"""Reopen the live corner waves and replay all accepted keys and first-use cache reads."""
import hashlib
import json
from pathlib import Path
import struct
import subprocess
from tempfile import TemporaryDirectory
from zipfile import ZipFile

from corner_batch_bound import ROOT, activation_trace, block_time, clock_trials, verified_trace

BUILDS = (161, 530, 540, 560, 614, 679, 745, 1121, 1164)
COUNTERS = ("build", "settled", "first_prices", "offered", "improved", "batches", "singletons", "full_batches",
            "unlimited_batches", "device_corners", "device_offers", "device_improved", "track_prices", "via_prices",
            "fresh_corners", "two_stage_corners", "gated_tracks", "extra_track_requests",
            "extra_later_requested", "extra_distinct_later_requested")


def census(log, records, phases):
    bins = {}
    summaries = {}
    lines = [s for s in log.splitlines() if s.startswith("hr_corner_misses ")]
    for i, (line, old, phase) in enumerate(zip(lines, records, phases, strict=True), 1):
        build, settled, *counts = map(int, line.split()[1:])
        if (build != i or len(counts) != 21 or min(counts) < 0 or sum(counts) != settled
                or settled != old["settled"]):
            raise ValueError("cache census or settlement identity differs")
        bins[i] = counts
        totals = summaries.setdefault(phase["phase"], [0]*21)
        for n, count in enumerate(counts):
            totals[n] += count
    return bins, summaries


def compile_reference(tree, header, heap):
    if hashlib.sha256(header).hexdigest() != "55a612ebdcd4cf6493b1b805ba9300142ebc8982a929da5162e98f4337f89e94":
        raise ValueError("unexpected scalar coarse source")
    source = header.decode()
    old = "            const bool cur = (cr.tag & kGenMask) == g;\n            if (cur && (cr.tag & kBitSeen) && nd >= cr.d) return;"
    new = """            const bool cur = (cr.tag & kGenMask) == g;
            replay->offer(vi,nd,cur && (cr.tag & kBitSeen) ? cr.d : kHeurInf,hs_corner(VX,VY),heap_key(nd+hs_corner(VX,VY),vi));
            if (cur && (cr.tag & kBitSeen) && nd >= cr.d) return;"""
    mark = "            const float du = cr.d;\n"
    if source.count(old) != 1 or source.count(mark) != 1:
        raise ValueError("reference source anchors differ")
    source = source.replace(old, new).replace(mark, mark+"            replay->settle(vi,du);\n")
    # At entry, the via price is available only for an already evaluated square. An unpriced
    # destination square needs a second stage when that first via price proves finite.
    via = "                        const float vw = get_via(l, X, Y);"
    if source.count(via) != 1:
        raise ValueError("unexpected via callback")
    source = source.replace(via, """                        const bool fresh=via_eval_[s_idx(l,X,Y)].gen!=g;
""" + via + """
                        if (fresh) {
                            for (int lp=0;lp<nl_;++lp) {
                                if (lp==l) continue;
                                const bool src=(corners_[v_idx(lp,VX,VY)].tag & (kGenMask|kBitSrc))==(g|kBitSrc);
                                const auto si=s_idx(lp,X,Y);
                                if (!src && sq_eval_[si].gen!=g)
                                    replay->conditional(static_cast<unsigned>(si),std::isfinite(vw));
                            }
                        }""")
    (tree / "corner_reference.hpp").write_text(source)
    if hashlib.sha256(heap).hexdigest() != "e47ba48348ea1ddac4d148ee039b5e49739e1de5be4bf87fe6069ed694e90cdb":
        raise ValueError("unexpected heap source")
    (tree / "astar_heap.hpp").write_bytes(heap)
    subprocess.run(["c++", "-std=c++20", "-O2", "-ffp-contract=off", "-I", str(tree),
                    str(ROOT / "corner_lane_replay.cpp"), "-o", str(tree / "check")], check=True)


def verify(read):
    with ZipFile(ROOT / "m4-corner-via-offers.zip") as archive:
        control = json.loads(archive.read("counts.json"))
    with ZipFile(ROOT.parent / "field-profile/m4-distance-comparison.zip") as archive:
        records = json.loads(archive.read("comparison.json"))["rows"]
    log = read("audit/checks/video-0-metal.log").decode()
    if [s for s in log.splitlines() if s.startswith("hr_corner_device ")] != ["hr_corner_device Apple M4 Pro 32"]:
        raise ValueError("unexpected Metal device")
    bins, summary = census(log, records, control["builds"])
    with TemporaryDirectory() as temp:
        tree = Path(temp)
        with ZipFile(ROOT / "m4-activation-stages.zip") as archive:
            compile_reference(tree, archive.read("audit/source/src/heuristic.hpp"), archive.read("audit/source/src/astar_heap.hpp"))
        for build in BUILDS:
            for suffix in ("prices","lanes"):
                name = f"corner-{build}.{suffix}"
                (tree / name).write_bytes(read(name))
        with (tree / "trace").open("wb") as trace:
            verified_trace(trace, records, control["matched_corner_trace_sha256"])
        raw = subprocess.check_output([tree / "check", tree / "trace"], cwd=tree, text=True)
    rows = [dict(zip(COUNTERS, map(int, s.split(",")), strict=True)) for s in raw.splitlines()]
    if tuple(r["build"] for r in rows) != BUILDS:
        raise ValueError("missing selected build")
    with ZipFile(ROOT.parent / "coarse-square-replay/video-squares.zip") as original:
        for r in rows:
            b = r["build"]
            counts = bins[b]
            if (sum(i*n for i,n in enumerate(counts)) != r["first_prices"]
                    or r["track_prices"]+r["via_prices"] != r["first_prices"]
                    or r["fresh_corners"] != r["settled"]-counts[0]):
                raise ValueError("first-use journal and histogram differ")
            data = read(f"corner-{b}.prices")
            label = f"captures/build-{b}.bin"
            if label in original.namelist():
                track = [(l,x,y,bits) for _,via,l,x,y,bits in struct.iter_unpack("<6I",data) if not via]
                old = [(s[0],s[1],s[2],s[5]) for s in struct.iter_unpack("<54I",original.read(label)[44:])]
                if track != old:
                    raise ValueError("original track-square demands or bits differ")
            r.update(window=control["builds"][b-1]["window"], phase=control["builds"][b-1]["phase"],
                     packet_journal_bytes=len(read(f"corner-{b}.lanes")))
    return dict(rows=rows, phase_histograms=summary)


def budgets(result):
    modes, calls = activation_trace()
    hist = result["phase_histograms"]["second chance"]
    totals = sum(hist[1:])
    out = []
    for trial, records in clock_trials():
        block = sum(block_time(c,rec) for m,c,rec in zip(modes,calls,records,strict=True) if m["phase"]=="second chance")
        out.append(dict(**trial, scope="all second chance", block_ns=block, fresh_corners=totals,
                        ns_per_fresh_corner_at_2x=block/(2*totals)))
        for row in result["rows"]:
            i = row["window"]
            if ([expanded for _,fine,_,expanded in calls[i] if not fine] != [row["settled"]]
                    or modes[i]["phase"] != row["phase"]):
                raise ValueError("clock and build differ")
            elapsed = block_time(calls[i],records[i])
            out.append(dict(**trial,scope=str(i),block_ns=elapsed,fresh_corners=row["fresh_corners"],
                            ns_per_fresh_corner_at_2x=elapsed/(2*row["fresh_corners"]),
                            ns_per_batch_at_2x=elapsed/(2*row["batches"])))
    return out
