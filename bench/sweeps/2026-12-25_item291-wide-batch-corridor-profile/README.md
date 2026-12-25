# Plan Item 291: Wide-Batch Corridor Profile Verification (2026-12-25)

**Label:** `PC in use, screen only`, ordinary pages (no `--large-pages`), no exclusive speed
claims. Wall-clock seconds on a shared PC are not speed evidence. This record verifies full-pass
corridor profile coverage in default `--wide-batch` mode, byte-identical `.ses` output with
`--profile-corridors` on and off, exact repeat identity, and exact `1t == 4t == 8t` (`8t == 16t`
on `video-4x`) corridor profile equality.

Raw sanitized measurements: [results.json](results.json).

## Environment

- **Host:** Lee PC, Windows 11 Pro on AMD Ryzen 9 9950X3D2 (16 cores, 32 threads, 126 GiB RAM).
- **Slot:** `PC in use, screen only` (no exclusive PC timing slot).
- **Page mode:** Ordinary pages (`large_pages.requested == false` on all runs).
- **Compiler (sweep runs):** MSVC 19.52.37032.0 (Visual Studio 18 Community), Release `/O2 -DKR_WERROR=ON`.
- **Compiler (unit tests and `-Werror` check):** GCC 13.3.0 (`g++-13`) in WSL2 Ubuntu 24.04, Release `-O3 -DNDEBUG -DKR_WERROR=ON -DCMAKE_COMPILE_WARNING_AS_ERROR=ON`.
- **KiCad:** `10.0.9` (`pcbnew 10.0.9` DSN export with `tools/kicad_roundtrip.py` and project rules).
- **Base commit:** `8df7a18c`.

## Summary

1. **Every negotiation pass is covered in default `--wide-batch` mode.**
   On all four boards (`glasgow_revC`, `lpddr4-test-board`, `video`, and synthetic `video-4x`),
   all 20 of 20 negotiation passes emit `phases[].corridors` with `searches > 0`,
   `corridors.expansions == phase.expansions`, and exact partition
   `corridor_expansions + window_expansions + full_board_expansions == phase.expansions`.
   Non-negotiation phases do not emit `corridors`.
2. **Routes stay 100% byte-identical with `--profile-corridors` on or off.**
   On all four boards, `.ses` SHA-256 hashes, `connections_routed`, and total `expansions` match
   exactly between `--profile-corridors` off and on across all thread counts.
3. **Corridor profiles stay identical across repeats and thread counts.**
   Two repeated runs at the primary thread count give identical `phases[].corridors` JSON on all
   20 passes on every board. Thread-count checks confirm exact equality for full 20-pass
   `1t == 4t == 8t` on `glasgow_revC`, full 20-pass `4t == 8t` on `lpddr4-test-board` and `video`,
   full 20-pass `8t == 16t` on `video-4x`, and bounded 2-pass (`--max-iterations 2 --no-cleanup`,
   covering pass-1 single-wave and pass-2 `K=4` multi-wave wide-batch merges) `1t == 4t == 8t` on
   `lpddr4-test-board`, `video`, and `video-4x`.
4. **Exclusive overhead gate remains open.**
   With `--profile-corridors` off, the wide-batch path executes one predicted-not-taken branch per
   net and per wave. With `--profile-corridors` on, shared-PC screen times show wide host-load
   variance (`-10.89%` to `+68.38%` total route time; `+4.15%` mean total and `+39.69%` mean
   negotiation time on `video-4x`). Measuring whether total overhead with `--profile-corridors` on
   stays below 2% requires an exclusive PC timing slot under the M1/M2 PC timing protocol
   (`tools/ab_bench.py`, at least three interleaved AB/BA rounds, ordinary pages).

## Board Summary (Default `--wide-batch`, 20 Passes Each)

| Board | Suite | Routed | Total Expansions | Neg. Expansions (% run) | Neg. Searches (corr / win / full) | Passes Covered | `.ses` SHA-256 (`on == off`) | `run1 == run2` | Thread Equality |
|---|---|---:|---:|---:|---|---:|---|---|---|
| `glasgow_revC` | `krt` | 807 / 879 | 229,017,623 | 134,955,184 (58.9%) | 11,723 (5,850 / 5,840 / 33) | 20 / 20 | `1e36e49c4cc9` | Pass | Full `1t == 4t == 8t` |
| `lpddr4-test-board` | `large` | 1,328 / 1,331 | 315,144,902 | 240,636,683 (76.4%) | 15,507 (12,471 / 3,016 / 20) | 20 / 20 | `a776f5299329` | Pass | Full `4t == 8t`; 2-pass `1t == 4t == 8t` |
| `video` | `demo` | 1,434 / 1,458 | 1,003,230,893 | 733,268,361 (73.1%) | 22,821 (15,675 / 7,114 / 32) | 20 / 20 | `71af0aac8d17` | Pass | Full `4t == 8t`; 2-pass `1t == 4t == 8t` |
| `video-4x` | `synthetic-tiled-video` | 5,650 / 5,832 | 5,638,682,057 | 3,271,902,951 (58.0%) | 97,682 (69,123 / 28,559 / 0) | 20 / 20 | `fa701bda92ec` | Pass | Full `8t == 16t`; 2-pass `1t == 4t == 8t` |

## Representative Pass Profiles (`pass 1` and `pass 20`)

| Board | Pass | Batches | Nets | Expansions | Searches (corr / win / full) | Confined % | Confined DAG 8w | Confined LPT 8w | Confined Oracle 8w | Expanded Oracle 8w | Path DAG 8w |
|---|---|---:|---:|---:|---|---:|---:|---:|---:|---:|---:|
| `glasgow_revC` | `negotiate 1` | 1 | 226 | 43,827,491 | 929 (344 / 552 / 33) | 17.64% | 1.004x | 1.020x | 1.020x | 1.049x | 1.028x |
| `glasgow_revC` | `negotiate 20` | 4 | 64 | 4,111,820 | 496 (276 / 220 / 0) | 100.00% | 1.066x | 1.202x | 1.202x | 1.678x | 2.870x |
| `lpddr4-test-board` | `negotiate 1` | 1 | 325 | 18,878,903 | 1,327 (803 / 523 / 1) | 97.81% | 1.441x | 3.016x | 3.053x | 5.716x | 2.983x |
| `lpddr4-test-board` | `negotiate 20` | 9 | 11 | 4,171,230 | 525 (477 / 47 / 1) | 90.13% | 1.135x | 3.967x | 4.027x | 7.438x | 1.454x |
| `video` | `negotiate 1` | 1 | 371 | 26,367,582 | 1,475 (888 / 585 / 2) | 97.16% | 1.255x | 3.160x | 3.588x | 4.656x | 1.617x |
| `video` | `negotiate 20` | 4 | 145 | 28,785,680 | 952 (694 / 257 / 1) | 99.93% | 1.285x | 2.556x | 2.614x | 4.086x | 1.820x |
| `video-4x` | `negotiate 1` | 1 | 1,484 | 107,978,433 | 5,883 (3,740 / 2,143 / 0) | 100.00% | 3.657x | 7.638x | 8.000x | 8.000x | 5.914x |
| `video-4x` | `negotiate 20` | 4 | 808 | 151,362,070 | 4,323 (3,195 / 1,128 / 0) | 100.00% | 3.313x | 5.707x | 5.738x | 7.224x | 5.310x |

## Screen Timing and Peak Working Set (`PC in use, screen only`)

These numbers carry no speed claim. Background work ran on the host during the screen.

| Board | Main Threads | Off Router (s) | On Run 1 (s) | On Run 2 (s) | Screen Total Delta (mean) | Off Neg. (s) | On Neg. Mean (s) | Screen Neg. Delta | Peak WS Off (MiB) | Peak WS On (MiB) |
|---|---:|---:|---:|---:|---:|---:|---:|---:|---:|---:|
| `glasgow_revC` | 8 | 71.717 | 64.051 | 63.762 | -10.89% | 23.177 | 25.550 | +10.24% | 735.75 | 841.39 |
| `lpddr4-test-board` | 8 | 72.731 | 75.878 | 169.049 | +68.38% | 34.582 | 50.437 | +45.85% | 3,092.88 | 3,180.72 |
| `video` | 8 | 177.311 | 164.519 | 204.585 | +4.08% | 91.099 | 88.985 | -2.32% | 3,644.36 | 4,019.73 |
| `video-4x` | 16 | 452.371 | 490.240 | 452.085 | +4.15% | 108.881 | 152.093 | +39.69% | 8,788.02 | 9,253.86 |
