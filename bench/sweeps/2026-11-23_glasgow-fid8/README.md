# Glasgow FID8 native replay

KiCad 10.0.8 reports a clearance violation and a front solder-mask bridge on the same pair. FID8's unnetted F.Cu pad is a 0.5 mm circle at (78.6, 90.4) mm with 0.25 mm local clearance and mask expansion. The other object is a 0.2 mm F.Cu track on `/IO_Banks/Z11_N` from (76.4, 87.4) to (80.4, 91.4) mm. The measured copper gap is 0.2157 mm. Each import assigns a fresh track UUID. The archived and replayed SES SHA-256 agrees, as do the positions, net, layer, score and work counters. [Historical replay](https://github.com/lfarrand/hyperroute/actions/runs/45248493917)

| Glasgow source | KiCad routed | Missing terminal notes | Expansions | New DRC errors |
|---|---:|---:|---:|---:|
| #95 `a63eca9` | 44/811 | 967 | 1,348,095 | 0 |
| #103 `23b06be` | 657/811 | 0 | 251,218,556 | 2 |
| #103 plus #98 `61c9129` | 657/811 | 0 | 251,218,556 | 2 |
| #103 plus #100 `815c83b` | 657/811 | 0 | 251,204,182 | 0 |

All three controls used the same exported DSN. The two repaired builds reproduced the historical session byte for byte, including the two FID8 errors. #98 changes the router's own connection accounting. All three builds reproduced their own session and counters across two two-worker runs and one single-worker run. All eight KiCad demos passed the full gate on #103. [Glasgow controls](https://github.com/lfarrand/hyperroute/actions/runs/45247482682) · [Full gate](https://github.com/lfarrand/hyperroute/actions/runs/45247512761)

#100 emits FID8's 250 µm floor on its 500 µm front pad. #104 handles footprint graphics and fields, while FID8's copper and mask opening come from the pad. A single additional hosted route combines #103 at `23b06be` with #100 at `3cc3823`. It uses the archived #103 result as its control. The comparison checks the native input hashes, DSN after removing only local-floor records, the closest foreign front copper, physical connectivity between U30-K1 and J5-3, and the board-wide native DRC result. [Per-pad comparison](https://github.com/lfarrand/hyperroute/actions/runs/45265397139)

[evidence.json](evidence.json) contains the artifact IDs, verified archive digests, source pins, session digests, native DRC objects and full gate counts. This record contains hosted functional results. The 29-board PC qualification is separate.

## Result with the per-pad clearance floor

The combined source `815c83b852a21fbbaa755bfc38fd2cd0f7c1cbfb` passes the Glasgow board threshold. KiCad 10.0.8 retained 657/811 connections and its connectivity graph joins U30-K1 to J5-3 on `/IO_Banks/Z11_N`. The two FID8 errors disappeared. The stripped and routed native DRC reports each contain 74 existing findings, with identical multisets of violation types and item UUIDs.

The closest front copper is now a 0.20 mm track on the same net, from (77.9, 90.6) to (78.4, 91.1) mm. The gap to FID8 is 0.286396 mm, 0.036396 mm above the required 0.250 mm. Recomputing both point-to-segment distances from the archived endpoints and copper widths gives 0.215685 mm for the historical track and 0.286396 mm for the new one.

The candidate added seven physical-pad floor records. Removing just those records reproduces the control DSN SHA-256. The candidate produced a different SES, routed 791 connections by its own count, used 251,204,182 expansions and 28,397 searches, and reported zero missing-terminal notes. #103 alone still has two new native errors on this board. Its eight required checks and eight-demo gate passed on `23b06be`. The combined candidate was routed once on the hosted runner. Its Windows determinism and 29-board qualification remain open.

[Authenticated ZIP](glasgow-fid8-pad-floor-comparison.zip) · [Receipt and per-board controls](evidence.json) · [Hosted run](https://github.com/lfarrand/hyperroute/actions/runs/45265397139)

The archive is artifact `14867246023`, 50,729 bytes, SHA-256 `438a1221f400461d9ed7f6cd2147c7a5a2366fbd5ad3e9f9db30123a5fc72569`. It includes both native reports, the comparison, tool and source receipts, and the benchmark result. It does not contain the routed board or SES. The KiCad connectivity and SES digest are from the pinned hosted check; both raw DRC reports and the two track gaps were checked again from the downloaded ZIP.

## Windows qualification

The exclusive-slot request in `D:/hr-pc-qualification/pr-103.json` names the exact combined tree and both parents. [qualify.ps1](qualify.ps1) is the staged launcher; [audit-pc.py](audit-pc.py) compares all 29 boards to the retained PC control and checks native connectivity and clearance at FID8. The launcher defaults to displaying the plan. After the coordinator releases the slot, `-Run` builds out of tree with Clang 23.1.6 and runs the eight demos followed by the 21 KRT boards with 32 workers and large pages. It retains separate DRC reports, SES files, work counters and a 2t/2t/1t Glasgow determinism receipt. The full benchmark and its records belong to the actual integration revision. If that revision changes routing inputs, exporter or router code, requalify those changes before filing release baselines.
