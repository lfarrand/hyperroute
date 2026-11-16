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

## v0.1: 2026-11-16, KiCad 10.0.8, 2-core x86-64 VM, single thread

| board | layers | routed | nets complete | time (s) | KiCad DRC new violations | unconnected after |
|---|---|---|---|---|---|---|
| ecc83-pp | 2 | 20/20 | 9/9 | 0.04 | 0 | 0 |
| complex_hierarchy | 2 | 112/112 | 50/50 | 1.77 | 0 | 0 |
| pic_programmer | 2 | 125/125 | 34/34 | 2.96 | 0 | 0 |
| multichannel_mixer-unrouted | 2 | 160/200 | 59/79 | 2.52 | 0 | 40 ¹ |
| StickHub | 2 | 196/233 | 38/45 | 12.58 | 0 | 37 |
| interf_u | 2 | 177/200 | 104/110 | 40.63 | 0 | 23 |
| kit-dev-coldfire-xilinx_5213 | 4 | 486/542 | 193/208 | 438.37 | 0 | 57 ² |
| video | 4 | 392/1471 | 163/371 | 608.67 ³ | 0 | 499 |

¹ All 40 involve parts placed outside the board outline in that demo; nothing else is unrouted.
² 34 of the misses are fine-pitch pads on the 0.4 mm `+3.3V` class, which can't reach them
without neck-down (roadmap).
³ Hit the 600 s limit. Large 4-layer boards are speed-bound in v0.1: about 1 M A* expansions/s
on one thread.

**Correctness:** every routed connection on every board passed KiCad's DRC. The router's own
exact verifier did not need to remove any net.

**Not yet compared:** Freerouting and OrthoRoute on the same boards, with the same scoring
(roadmap). Times above are the router only, excluding KiCad export, import and DRC.
