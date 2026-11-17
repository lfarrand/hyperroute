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
