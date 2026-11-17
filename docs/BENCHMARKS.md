# Benchmarks

Run with:

```bash
python3 tools/bench.py --router build/kicad-router --demos -- --time-limit-s 600
```

Each KiCad demo board is copied and stripped of tracks, vias and copper pours. Copper and
solder-mask graphics become temporary keepouts. The board is then exported to DSN, routed,
imported back, and checked with `kicad-cli pcb drc`, using the project's own design rules.
"New violations" are violations in the routed board's report that are absent from the unrouted
copy's, matched by identity (type plus the UUIDs of the items involved), so issues already in the
demo are not counted and a fixed violation can't hide a new one. Both boards are checked with the
project's `.kicad_pro`/`.kicad_dru` rules.

## PR #3 (d65b6eb): 2026-11-17, KiCad 10.0.8, 2-core x86-64 VM, all threads

Adds coarse corridors, clash-free no-sharing reroutes, exact checks for wider classes, and
stopping negotiation after 6 passes without progress. Times are the router only, with a 600 s
limit.

| board | layers | routed | nets complete | time (s) | new DRC violations | unconnected after | v0.1 routed |
|---|---|---|---|---|---|---|---|
| ecc83-pp | 2 | 20/20 | 9/9 | 0.04 | 0 | 0 | 20 |
| complex_hierarchy | 2 | 112/112 | 50/50 | 1.13 | 0 | 0 | 112 |
| pic_programmer | 2 | 125/125 | 34/34 | 3.96 | 0 | 0 | 125 |
| multichannel_mixer-unrouted | 2 | 160/200 | 59/79 | 3.01 | 0 | 40 ¹ | 160 |
| StickHub | 2 | 222/233 | 38/45 | 6.74 | 0 | 11 | 211 |
| interf_u | 2 | 188/200 | 98/110 | 19.86 | 0 | 12 | 183 |
| kit-dev-coldfire-xilinx_5213 | 4 | 520/542 | 187/208 | 139.07 | 0 | 23 ² | 468 |
| video | 4 | 1340/1471 | 279/371 | 604.95 ³ | 0 | 131 | 423 |

¹ All 40 are parts placed outside the board outline.
² All but two of the misses are on one LQFP-100 (U102, 0.5 mm pitch): escape routing is next
on the roadmap.
³ Hit the 600 s limit. Against v0.1, video routes three times as many connections. Its
unconnected count went from 499 to 131.

## PR #2 (aa521e6): 2026-11-17, KiCad 10.0.8, 2-core x86-64 VM

Faster A*, batched threads, the safer endgame, clean-up and pull-tight. Two runs: all
threads (2 here) and `--threads 1`. Times are the router only, with a 600 s limit.

| board | layers | routed (2 threads) | time (s) | routed (1 thread) | time (s) | new DRC violations | v0.1 routed |
|---|---|---|---|---|---|---|---|
| ecc83-pp | 2 | 20/20 | 0.03 | 20/20 | 0.04 | 0 | 20 |
| complex_hierarchy | 2 | 112/112 | 1.31 | 112/112 | 1.30 | 0 | 112 |
| pic_programmer | 2 | 125/125 | 2.89 | 125/125 | 2.95 | 0 | 125 |
| multichannel_mixer-unrouted | 2 | 160/200 | 2.52 | 160/200 | 2.69 | 0 | 160 |
| StickHub | 2 | 216/233 | 10.56 | 216/233 | 10.75 | 0 | 211 |
| interf_u | 2 | 179/200 | 38.12 | 179/200 | 38.71 | 0 | 183 |
| kit-dev-coldfire-xilinx_5213 | 4 | 507/542 | 456.88 | 504/542 | 460.95 | 0 | 468 |
| video | 4 | 1023/1471 | 601.37 ¹ | 1026/1471 | 601.57 ¹ | 0 | 423 |

¹ Hit the 600 s limit. With a time limit the results can differ between thread counts,
because the limit cuts the run at a different point; without one they are identical.

The big gains are on the 4-layer boards: video more than doubles, mostly because the endgame
no longer deletes big nets that clash. Two threads barely help on these boards. Most of the
time goes into a few very large searches and the sequential endgame, not into batches that
could run side by side. Profiling video showed that about 88% of the time is spent in A*,
nearly all of it in a few dozen searches that flood large windows to get round dense
obstacles. Coarse-grid corridors (#3) target exactly that.

## v0.1 (main, 51b8ab0): 2026-11-16, KiCad 10.0.8, 2-core x86-64 VM, single thread

Includes the 10 µm clearance safety margin (see ARCHITECTURE.md).

| board | layers | routed | nets complete | time (s) | KiCad DRC new violations | unconnected after |
|---|---|---|---|---|---|---|
| ecc83-pp | 2 | 20/20 | 9/9 | 0.03 | 0 | 0 |
| complex_hierarchy | 2 | 112/112 | 50/50 | 1.72 | 0 | 0 |
| pic_programmer | 2 | 125/125 | 34/34 | 2.69 | 0 | 0 |
| multichannel_mixer-unrouted | 2 | 160/200 | 59/79 | 2.64 | 0 | 40 ¹ |
| StickHub | 2 | 211/233 | 37/45 | 10.46 | 0 | 22 |
| interf_u | 2 | 183/200 | 108/110 | 36.46 | 0 | 17 |
| kit-dev-coldfire-xilinx_5213 | 4 | 468/542 | 185/208 | 436.80 | 0 | 74 ² |
| video | 4 | 423/1471 | 187/371 | 604.40 ³ | 0 | 499 |

¹ All 40 involve parts placed outside the board outline in that demo; nothing else is unrouted.
² Most misses are fine-pitch pads on the 0.4 mm `+3.3V` class, which can't reach them
without neck-down (added after v0.1). The margin cost coldfire 18 connections against the
run without it (486/542), in exchange for no sub-micron DRC misses.
³ Hit the 600 s limit. Large 4-layer boards are speed-bound in v0.1: about 1 M A* expansions/s
on one thread.

**Correctness:** every routed connection on every board passed KiCad's DRC. The router's own
exact verifier did not need to remove any net.

**Not yet compared:** Freerouting and OrthoRoute on the same boards, with the same scoring
(roadmap). Times above are the router only, excluding KiCad export, import and DRC.
