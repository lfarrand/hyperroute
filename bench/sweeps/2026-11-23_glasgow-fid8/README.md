# Glasgow FID8 native replay

KiCad 10.0.8 reports a clearance violation and a front solder-mask bridge on the same pair. FID8's unnetted F.Cu pad is a 0.5 mm circle at (78.6, 90.4) mm with 0.25 mm local clearance and mask expansion. The other object is a 0.2 mm F.Cu track on `/IO_Banks/Z11_N` from (76.4, 87.4) to (80.4, 91.4) mm. The measured copper gap is 0.2157 mm. Each import assigns a fresh track UUID. The archived and replayed SES SHA-256 agrees, as do the positions, net, layer, score and work counters. [Historical replay](https://github.com/lfarrand/hyperroute/actions/runs/45248493917)

| Glasgow source | KiCad routed | Missing terminal notes | Expansions | New DRC errors |
|---|---:|---:|---:|---:|
| #95 `a63eca9` | 44/811 | 967 | 1,348,095 | 0 |
| #103 `23b06be` | 657/811 | 0 | 251,218,556 | 2 |
| #103 plus #98 `61c9129` | 657/811 | 0 | 251,218,556 | 2 |

All three controls used the same exported DSN. The two repaired builds reproduced the historical session byte for byte, including the two FID8 errors. #98 changes the router's own connection accounting. All three builds reproduced their own session and counters across two two-worker runs and one single-worker run. All eight KiCad demos passed the full gate on #103. [Glasgow controls](https://github.com/lfarrand/hyperroute/actions/runs/45247482682) · [Full gate](https://github.com/lfarrand/hyperroute/actions/runs/45247512761)

#100 emits FID8's 250 µm floor on its 500 µm front pad. #104 handles footprint graphics and fields, while FID8's copper and mask opening come from the pad. A single additional hosted route combines #103 at `23b06be` with #100 at `3cc3823`. It uses the archived #103 result as its control. The comparison checks the native input hashes, DSN after removing only local-floor records, the closest foreign front copper, physical connectivity between U30-K1 and J5-3, and the board-wide native DRC result. [Per-pad comparison](https://github.com/lfarrand/hyperroute/actions/runs/45265397139)

[evidence.json](evidence.json) contains the artifact IDs, verified archive digests, source pins, session digests, native DRC objects and full gate counts. This record contains hosted functional results. The 29-board PC qualification is separate.
