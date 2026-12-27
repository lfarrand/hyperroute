# Incremental PCB write-back final gate verification (2026-12-27)

This record reports the final verification gates for commit `2fdd8d24ad12219fb58650ba121e3dd15fc17a90` on branch `fix-incremental-pcb-writeback` (parent `3fbd1cfd2fd2b0a3483b3704f2202c62dcefa51d`).

All checks ran inside one locked slot on native WSL ext4 storage with KiCad `10.0.9`, ordinary pages, and the PC in use. The first CTest attempt started with `--parallel 4` and was stopped early (`ctest=143`) after four concurrent `kicad-cli` processes were flagged. The rerun of CTest used strict `-j1` (`ctest_j1=0`), and every other gate check ran serially with at most one router or `kicad-cli` process active at a time. Original WSL logs stay untouched. These results verify functional behavior, counts, KiCad DRC, determinism, and line coverage. They make no wall-clock speed claims.

## Build and provenance

- Target commit: `2fdd8d24ad12219fb58650ba121e3dd15fc17a90`
- Base commit: `3fbd1cfd2fd2b0a3483b3704f2202c62dcefa51d`
- Files touched by `2fdd8d24a` (12 files): `README.md`, `docs/ARCHITECTURE.md`, `docs/USER_GUIDE.md`, `src/audit_report.cpp`, `src/cli.cpp`, `src/dru_rules.cpp`, `src/router.cpp`, `tests/test_audit_report.cpp`, `tests/test_cli.cpp`, `tests/test_dru_router.cpp`, `tests/test_dru_rules.cpp`, `tests/test_incremental.cpp`.
- Branch overlap note:
  - `merge-train-20` (`29207c0798c335591ca9136202fd8aab0cc4009b`) is 14 commits ahead of `3fbd1cfd2` and overlaps six files (`README.md`, `docs/ARCHITECTURE.md`, `docs/USER_GUIDE.md`, `src/cli.cpp`, `src/router.cpp`, `tests/test_cli.cpp`).
  - Merge Train 21 (`5a7afffe509edd248a3cb01f1575ceec1a25cbd0`) overlaps seven files, adding `src/audit_report.cpp` (`README.md`, `docs/ARCHITECTURE.md`, `docs/USER_GUIDE.md`, `src/audit_report.cpp`, `src/cli.cpp`, `src/router.cpp`, `tests/test_cli.cpp`).
  - This branch stays directly on `2fdd8d24ad12219fb58650ba121e3dd15fc17a90` so all checks test the exact final patch and binary from the INA228 trial.
- Source diff SHA-256 (`git diff --binary --full-index 3fbd1cfd2..2fdd8d24a`): `81ccbc5a3f9d83abfaa6b3224f5ce25520a471169bdc9106d6f69842ca09c047` (exact match between the Windows worktree and native WSL ext4 trees).
- Compiler (Release gate build): GCC `13.3.0` (`g++-13`), `-O3 -DNDEBUG -std=c++20 -Wall -Wextra -Wpedantic -ffp-contract=off -Werror`, `KR_WERROR=ON`, `KR_BUILD_TESTS=ON`.
- Compiler (coverage build): Ubuntu Clang `18.1.3` (`clang++-18`), Debug, `-DKR_COVERAGE=ON -ffp-contract=off`.
- KiCad: `kicad-cli` `10.0.9`, `pcbnew` `10.0.9-10.0.9~ubuntu24.04.1`.
- Host: Ubuntu 24.04 WSL2 on Windows 11 Pro, AMD Ryzen 9 9950X3D2 (16 cores, 32 threads), ordinary pages, PC in use.
- Final Release binary SHA-256 hashes:
  - `hyperroute`: `df93379bdc4da62091cbe81721c698c32bbb1890a0f02b24022b3154cd90ca5d`
  - `kr_tests`: `debe0bd2a8f5b2359b37e682a0e0b0d7b6140802c17891238b2c10b624d0e65b`
  - `kr_verify_fixture`: `f3329564bc672d9e089e0c55a8ed567a9109b8ae094aaabb57fb23fc7fd65250`

## Gate summary

| Check | Result | Key evidence |
| --- | --- | --- |
| CTest attempt 1 (`--parallel 4`) | STOPPED (`143`) | Started 4 concurrent Python/`kicad-cli` tests; 1 of `2,677` passed (`python_krt_drc_reproduction`) before `SIGTERM` stop |
| CTest attempt 2 (`-j1`, final) | PASS (`0`) | `2,677/2,677` passed, `0` failed, `0` missing executables (`kr_verify_fixture` present) |
| Regression gate (`tools/ci_regression.py`) | PASS | `8/8` boards matched baselines, `0` new KiCad 10.0.9 DRC violations |
| Determinism gate (`tools/determinism.py`) | PASS | `8/8` boards identical across repeated runs and thread counts |
| `pic_programmer` incremental check (`Q1`, `dy=3`) | PASS | `0` unrouted (`0` full, `3` moved), `7,163` expansions, `0` new DRC, `0` untouched nets changed |
| Weekly ColdFire incremental gate (`C105`, `dy=-1.5`) | PASS | `0` unrouted (`0` full, `2` moved), `1,411` expansions, `0` new DRC, `0` untouched nets changed |
| 8 KiCad demos (`tools/ci_regression.py --baselines full`) | PASS | `2,805/2,835` routed, `1,305,287,321` expansions, `1,465` vias, `12,557` tracks, `0` new DRC |
| 21 KRT boards (`bench/corpus/krt`) | PASS | `3,924/4,688` routed, `3,695,007,593` expansions, `1,680` vias, `13,182` tracks, `0` new DRC |
| Changed-line coverage (Clang 18 `KR_COVERAGE=ON`) | PASS (with `llvm-cov` warning) | `107/107` executable changed lines (`100.00%`); overall `src+include` `286,072/300,718` (`95.13%`); two `warning: 60 functions have mismatched data` messages |
| Static checks (`check_local_paths`, `check_options`, `test_briefs`, `git diff --check`) | PASS | `0` local paths, `278` documented options, `47/47` brief tests |

## CTest attempt history

1. **Attempt 1 (`ctest --parallel 4`, aborted, exit `143`):** The initial gate script ran CTest with `--parallel 4`. Four Python tests (`python_item16_via_prep`, `python_graphic_keepouts`, `python_krt_drc_reproduction`, `python_connectivity_score`) started together and spawned four concurrent `kicad-cli` processes. After `python_krt_drc_reproduction` passed (1 of 2,677), only that CTest process subtree was stopped with `SIGTERM` (`ctest=143`) while keeping the host locks.
2. **Attempt 2 (`ctest -j1`, passed, exit `0`):** After verifying zero active `hyperroute` or `kicad-cli` processes inside the same locked slot, `ctest --output-on-failure -j1` ran serially from test 1 through test 2,677 and passed `2,677/2,677` tests with `0` failures and `0` missing executables. Both original WSL logs (`ctest.log` and `ctest-j1.log`) stay retained without edits.

## Incremental gates

Both incremental gates ran through `tools/incremental_check.py` with KiCad `10.0.9` and `--max-seconds 10`:

- `pic_programmer` (`--part Q1 --dy 3`): exit `0`, `42/42` connections routed (`39` existing, `3` new), `7,163` expansions, `0` unrouted (`0` full, `3` moved), `0` new DRC violations, `0` untouched nets changed, `0` untouched nets different in session, maximum round-trip coordinate shift `500 nm`.
- `kit-dev-coldfire-xilinx_5213` (`--part C105 --dy -1.5`, matching `.github/workflows/incremental-gate.yml`): exit `0`, `127/127` connections routed (`125` existing, `2` new), `1,411` expansions, `0` unrouted (`0` full, `2` moved), `0` new DRC violations, `0` untouched nets changed, `0` untouched nets different in session, maximum round-trip coordinate shift `500 nm`.

## 29-board functional comparison

An earlier helper script (`compare_29.py`) read wrong keys (`router.routed`, `score.vias`, `score.tracks` instead of `router.connections_routed`, `copper.vias`, `copper.tracks`) and exited `0` because its exit check only tested `new_drc_total > 0` even when `exact_match` was `false`. The figures below come from a read-only Python comparison on the already-saved `demos.json` and `krt.json` outputs using the real keys (`score.routed`, `score.connections`, `router.connections_routed`, `router.expansions`, `copper.vias`, `copper.tracks`, `copper.track_mm`, and `new_violations`).

### Comparison against `pc/0037` and `krt-boards/0031` (records on base `3fbd1cfd2`)

- **Core routing parity (`29/29` exact match):** Every board matched `pc/0037` (`92830d5`, 8 demos) and `krt-boards/0031` (`ec92aa9`, 21 KRT boards) on KiCad routed count, connection count, router-reported routed count (`router.connections_routed`), A* expansions (`router.expansions`), via count (`copper.vias`), and `0` new KiCad 10.0.9 DRC violations.
- **Track differences from older records (`16` boards differ in `copper.tracks`, plus `1` board differs in `track_mm` only):**
  - 5 demos differ in `copper.tracks`:
    - `StickHub`: `556` vs `553` (`+3`), `track_mm` `520.7` vs `520.4` (`+0.3`)
    - `interf_u`: `1,057` vs `1,048` (`+9`), `track_mm` `4698.3` vs `4697.7` (`+0.6`)
    - `kit-dev-coldfire-xilinx_5213`: `2,573` vs `2,550` (`+23`), `track_mm` `8702.8` vs `8701.4` (`+1.4`)
    - `pic_programmer`: `335` vs `334` (`+1`), `track_mm` `1781.5` vs `1781.5` (`0.0`)
    - `video`: `7,287` vs `7,218` (`+69`), `track_mm` `33488.6` vs `33486.4` (`+2.2`)
  - 11 KRT boards differ in `copper.tracks`:
    - `fb_t2q_fresh`: `796` vs `786` (`+10`), `track_mm` `1038.3` vs `1038.3` (`0.0`)
    - `fb_t2q_human`: `755` vs `751` (`+4`), `track_mm` `1033.2` vs `1033.1` (`+0.1`)
    - `fb_t2q_pairs`: `796` vs `786` (`+10`), `track_mm` `1038.3` vs `1038.3` (`0.0`)
    - `fb_t2q_pairs2`: `665` vs `661` (`+4`), `track_mm` `981.2` vs `981.3` (`-0.1`)
    - `glasgow_revC`: `2,278` vs `2,271` (`+7`), `track_mm` `3471.5` vs `3471.5` (`0.0`)
    - `haasoscope_pro_max_test`: `987` vs `984` (`+3`), `track_mm` `2985.4` vs `2984.9` (`+0.5`)
    - `orangecrab_ext_pll`: `1,409` vs `1,402` (`+7`), `track_mm` `1444.2` vs `1443.3` (`+0.9`)
    - `rp2350_fpga_eensy_prePlane`: `670` vs `668` (`+2`), `track_mm` `756.8` vs `756.8` (`0.0`)
    - `tigard`: `895` vs `888` (`+7`), `track_mm` `1614.7` vs `1614.6` (`+0.1`)
    - `ulx3s`: `1,981` vs `1,969` (`+12`), `track_mm` `4229.5` vs `4227.6` (`+1.9`)
    - `watchy`: `497` vs `495` (`+2`), `track_mm` `688.1` vs `688.1` (`0.0`)
  - 1 KRT board has equal `copper.tracks` (`158` vs `158`) with a `0.1 mm` `track_mm` difference:
    - `lvds_converter_dualclk`: `track_mm` `431.9` vs `431.8` (`+0.1`)
  - The remaining `12` boards (`3` demos and `9` KRT boards) match `pc/0037` and `krt-boards/0031` on every field.

### Comparison against `pc/0038` and `krt-boards/0032` (records at commit `7684f17` in Merge Train 21 `5a7afffe5`)

- **All-field parity (`29/29` exact match, `0` diffs):** Comparing the same saved `demos.json` and `krt.json` outputs against `bench/history/pc/0038_2026-12-26_item-296-repeatable-pc-results-for-kicad-demos_7684f17.json` (`8/8`) and `bench/history/krt-boards/0032_2026-12-26_item-296-repeatable-pc-results-for-krt-boards_7684f17.json` (`21/21`) matched every board on all eight checked fields: `score.routed`, `score.connections`, `router.connections_routed`, `router.expansions`, `copper.vias`, `copper.tracks`, `copper.track_mm`, and `0` new DRC violations. This confirms that the 16 track-count differences against `pc/0037` and `krt-boards/0031` came from commits already in base `3fbd1cfd2`, not from `2fdd8d24a`.

Combined 29-board totals: `6,729/7,523` routed, `5,000,294,914` expansions, `3,145` vias, `25,739` tracks, `0` new DRC violations.

### 8 KiCad demos

| Board | KiCad routed | Router routed | Expansions | Vias | Tracks | Track (mm) | New DRC |
| --- | ---: | ---: | ---: | ---: | ---: | ---: | ---: |
| `ecc83-pp` | 20/20 | 20 | 51,955 | 0 | 36 | 206.0 | 0 |
| `interf_u` | 198/200 | 198 | 32,889,047 | 86 | 1,057 | 4698.3 | 0 |
| `pic_programmer` | 125/125 | 125 | 3,247,439 | 4 | 335 | 1781.5 | 0 |
| `StickHub` | 222/226 | 222 | 8,840,897 | 50 | 556 | 520.7 | 0 |
| `multichannel_mixer-unrouted` | 160/160 (40 off-board) | 160 | 4,342,918 | 38 | 424 | 1644.4 | 0 |
| `complex_hierarchy` | 112/112 | 112 | 1,029,658 | 1 | 289 | 1172.7 | 0 |
| `kit-dev-coldfire-xilinx_5213` | 534/534 | 534 | 251,654,514 | 359 | 2,573 | 8702.8 | 0 |
| `video` | 1434/1458 | 1434 | 1,003,230,893 | 927 | 7,287 | 33488.6 | 0 |

### 21 KRT boards

| Board | KiCad routed | Router routed | Expansions | Vias | Tracks | Track (mm) | New DRC |
| --- | ---: | ---: | ---: | ---: | ---: | ---: | ---: |
| `cap_chain` | 4/4 | 4 | 3,252 | 0 | 8 | 26.9 | 0 |
| `esp_prog` | 45/46 | 45 | 882,569 | 14 | 132 | 274.5 | 0 |
| `fb_t2q_fresh` | 115/139 | 115 | 155,665,937 | 124 | 796 | 1038.3 | 0 |
| `fb_t2q_human` | 118/139 | 118 | 127,439,869 | 115 | 755 | 1033.2 | 0 |
| `fb_t2q_pairs` | 115/139 | 115 | 155,665,937 | 124 | 796 | 1038.3 | 0 |
| `fb_t2q_pairs2` | 118/139 | 118 | 117,590,150 | 103 | 665 | 981.2 | 0 |
| `flat_hierarchy` | 127/127 | 127 | 5,283,367 | 2 | 330 | 1813.6 | 0 |
| `glasgow_revC` | 739/811 | 807 | 229,017,623 | 266 | 2,278 | 3471.5 | 0 |
| `haasoscope_pro_max_test` | 336/544 | 336 | 2,043,978,323 | 173 | 987 | 2985.4 | 0 |
| `lvds_converter_dualclk` | 54/54 | 54 | 1,547,820 | 17 | 158 | 431.9 | 0 |
| `orangecrab_ext_pll` | 542/735 | 547 | 220,168,196 | 124 | 1,409 | 1444.2 | 0 |
| `qfn_csi_underpad_diff` | 4/4 | 4 | 1,511,886 | 3 | 16 | 74.2 | 0 |
| `qfn_diffpair_escape` | 1/1 | 1 | 4 | 0 | 1 | 0.3 | 0 |
| `qfn_interior_pads` | 3/3 | 3 | 38 | 0 | 3 | 1.4 | 0 |
| `qfn_underpad_coupling` | 0/0 | 0 | 0 | 0 | 0 | 0.0 | 0 |
| `rp2350_fpga_eensy_prePlane` | 179/227 | 193 | 98,788,999 | 79 | 670 | 756.8 | 0 |
| `sonde_u` | 66/66 | 66 | 1,221,785 | 3 | 156 | 527.7 | 0 |
| `splitflap_driver` | 201/201 | 201 | 9,764,432 | 96 | 649 | 2530.4 | 0 |
| `tigard` | 290/290 | 311 | 16,395,620 | 108 | 895 | 1614.7 | 0 |
| `ulx3s` | 689/827 | 693 | 502,891,487 | 256 | 1,981 | 4229.5 | 0 |
| `watchy` | 178/192 | 178 | 7,190,299 | 73 | 497 | 688.1 | 0 |

## Changed-line coverage

Single-process `kr_tests` built with Ubuntu Clang `18.1.3` (`-DKR_COVERAGE=ON`) passed `2,548` test cases (`7,090,075` assertions).

Scope and warnings:
- The profile data came from the single-process `kr_tests` C++ suite only (not from the standalone `hyperroute` executable or Python tests).
- Both `llvm-cov-18 export` commands passed `kr_tests` together with `-object hyperroute` (`--summary-only` for `src/` and `include/`, and `-format=lcov` for the four changed `src/*.cpp` files). Each command printed `warning: 60 functions have mismatched data` (two messages, at lines 5785 and 5786 of the retained `compare29.log`).
- The LCOV export (`changed.lcov`) recorded non-zero hits on all `107/107` executable changed lines across the four modified `src/` files:

- `src/audit_report.cpp`: `3/3` executable changed lines (`100.00%`)
- `src/cli.cpp`: `31/31` executable changed lines (`100.00%`)
- `src/dru_rules.cpp`: `4/4` executable changed lines (`100.00%`)
- `src/router.cpp`: `69/69` executable changed lines (`100.00%`)
- Total changed executable lines in `src/`: `107/107` (`100.00%`)
- Overall `src/` and `include/` line coverage: `286,072/300,718` (`95.13%`)
