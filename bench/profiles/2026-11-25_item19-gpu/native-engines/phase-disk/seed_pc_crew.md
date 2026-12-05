# Six StudyPC trials of one CPU replica at issue distances 2 and 14

Holding the speculative producer at one FIFO CPU replica and the router at two threads across six rotated interleaved video trials on StudyPC shows that extending second-chance issue distance from 2 to 14 triples issue lead time (`48.38–57.43 ms` to `168.89–173.52 ms`) without advancing worker execution start lead (`0.89–1.00 ms` vs `0.86–0.90 ms`) or approaching any target. All six trials missed the 41.997 s whole-video target by **80.559–117.274 s** and missed both half-phase targets. On the three clean distance-14 trials, whole-process time was **124.823 s [122.587–133.312]** and second chance took **24.043 s [23.581–25.473]**, including **20.122–21.979 s** of master stall waiting on active worker results. Because two of the three distance-2 trials saw sampled foreign processes (`r1-d2`: 11 samples with `kicad-cli.exe`/`cmd.exe`; `r2-d2`: 1 sample with `pwsh.exe`), an isolated speed verdict between distance 2 and distance 14 is withheld; all six trials and overlap records are retained unchanged. [Raw StudyPC archive](studypc-fixed-crew.zip) · [Offline joins and tables](seed_pc_crew_joins.zip) · [Mac correctness control](seed_versioned_crew.md)

## Per-trial clocks and overlap attribution

All trials used the same pinned Release CPU executable (`8e27e3fd0a78823eaab52b4e44e20b8c7a24e96808926f67cbaead78bd3a7096`, `LLVM clang 23.1.6`, `-DKR_NATIVE_GPU=OFF`), `--threads 2 --speculate 2 --profile-residual --large-pages`, `HR_GPU_ENGINE=cpu`, and the pinned video export (`24b73ce27ab69e0894a2ab4c74e01bb54c53807b32fe9ed79a9e58d475647471`) on StudyPC (`AMD Ryzen 9 9950X3D2`, 16 cores / 32 logical processors, Windows 11 Pro). Every trial exited with expected code 2.

| Trial | Distance | Host overlap | Process (s) | CPU (s) | Route (s) | Negotiation (s) | Second chance (s) | Neg. + SC (s) | Phase sum (s) |
|---|---:|---|---:|---:|---:|---:|---:|---:|---:|
| `r1-d2` | 2 | 11/26 (`kicad-cli.exe`, `cmd.exe`) | 159.271 | 163.438 | 159.130 | 96.561 | 36.107 | 132.669 | 159.043 |
| `r1-d14` | 14 | 0/23 (clean) | 133.312 | 133.734 | 128.086 | 80.384 | 25.473 | 105.857 | 127.929 |
| `r2-d14` | 14 | 0/21 (clean) | 122.587 | 128.672 | 122.372 | 77.617 | 23.581 | 101.198 | 122.217 |
| `r2-d2` | 2 | 1/21 (`pwsh.exe`, PID 15092) | 122.556 | 128.000 | 122.441 | 77.230 | 23.931 | 101.161 | 122.363 |
| `r3-d2` | 2 | 0/22 (clean) | 126.682 | 132.234 | 126.563 | 78.930 | 26.129 | 105.059 | 126.485 |
| `r3-d14` | 14 | 0/21 (clean) | 124.823 | 130.969 | 124.725 | 78.907 | 24.043 | 102.950 | 124.569 |

Aggregate medians and full ranges across all three trials per arm (plus clean-only subsets):

| Arm | Scope | Process (s) | Negotiation (s) | Second chance (s) | Neg. + SC (s) |
|---|---|---:|---:|---:|---:|
| Distance 2 | All 3 (2 overlapped) | 126.682 [122.556–159.271] | 78.930 [77.230–96.561] | 26.129 [23.931–36.107] | 105.059 [101.161–132.669] |
| Distance 2 | Clean only (`r3-d2`, n=1) | 126.682 | 78.930 | 26.129 | 105.059 |
| Distance 14 | All 3 (all clean) | 124.823 [122.587–133.312] | 78.907 [77.617–80.384] | 24.043 [23.581–25.473] | 102.950 [101.198–105.857] |

## Speculative work, readiness and stall accounting

Every trial executed the same 223 actual second-chance units, 190 accepted speculative issues, 243 accepted calls and 1,044 of 1,150 second-chance fine windows (`79,468,512` accepted expansions; `14,368,566` second-chance expansions remained scalar-only).

| Trial | Issued | Synced | Accepted | Ready at unit entry (units / exp.) | Wasted exp. | Worker (s) | Discarded worker (s) | Sync (s) | Master late wait (s) | Median issue / start lead (ms) |
|---|---:|---:|---:|---|---:|---:|---:|---:|---:|---:|
| `r1-d2` | 247 | 215 | 190 | 23 / 138,742 | 709,776 | 27.957 | 0.283 | 0.179 | 31.428 | 57.43 / 1.00 |
| `r1-d14` | 571 | 218 | 190 | 25 / 100,379 | 1,837,654 | 21.146 | 0.529 | 0.138 | 21.979 | 173.52 / 0.90 |
| `r2-d14` | 571 | 218 | 190 | 26 / 1,207,388 | 2,005,155 | 20.723 | 0.581 | 0.132 | 20.122 | 173.14 / 0.86 |
| `r2-d2` | 247 | 215 | 190 | 25 / 146,433 | 719,835 | 20.209 | 0.209 | 0.139 | 20.393 | 48.38 / 0.89 |
| `r3-d2` | 247 | 214 | 190 | 26 / 1,253,759 | 712,632 | 21.548 | 0.219 | 0.139 | 22.491 | 52.50 / 0.95 |
| `r3-d14` | 571 | 218 | 190 | 26 / 104,571 | 1,875,106 | 21.016 | 0.556 | 0.138 | 20.390 | 168.89 / 0.90 |

With one FIFO replica, queueing 14 nets ahead instead of 2 cannot start the next heavy net earlier because the replica is occupied by the immediately preceding net until ~1 ms before demand. Sync overhead (`0.132–0.139 s` clean) and discarded worker time (`0.209–0.581 s` clean) are small; the dominant cost is the single 1× worker executing `79,468,512` accepted expansions in `20.2–21.5 s` sequentially on the critical path.

## Verification and reproduction

- **Copper and logical work:** All six `video.ses` outputs were byte-for-byte identical (`761edb859a2be6ebb4feb2c9aa25e20dea3a35a2d956152fe475c6d3b34f4569`) and matched the canonical scalar session digest `4da8408e2ef04ce2257ec60f0d8bd2f098f00c3fe1af333f572a8114f7f1a6a7`. Every trial matched the complete scalar non-time report (37,011 searches, 715,034,267 expansions, all phases).
- **Fresh KiCad 10.0.8 imports:** Both `r1-d2` and `r1-d14` ran fresh same-export KiCad 10.0.8 imports on StudyPC and matched the scalar golden receipt: 1,347/1,458 connections routed, 111 unconnected, 5,371 tracks, 707 vias, 27,336.7 mm track length, zero new DRC violations.
- **Recovery note:** The guard stopped after `r1-d2` (foreign KiCad overlap) and again after `r2-d2` (single unrelated `pwsh.exe` sample). Both completed trials were retained without repetition; the sequence resumed only missing trials and exited cleanly after sealing `results.zip` (SHA-256 `e131dcf884f6a9207c8a0216a0b6cf34295ce545ad1423850cb77cc6e2b90a94`, 603,651 bytes).

Run from this directory to verify the raw archive and regenerate all offline joins byte for byte:

```sh
python3 -B -m unittest -v seed_pc_crew_test
```

[Host guard](seed_pc_crew_host.ps1) · [Runner](seed_pc_crew_run.py) · [Packager](seed_pc_crew_pack.py) · [Offline analyzer](seed_pc_crew_analysis.py) · [Unit tests](seed_pc_crew_test.py)
