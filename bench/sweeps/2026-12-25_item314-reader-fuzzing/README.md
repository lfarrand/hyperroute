# Item 314: structure-aware fuzzing for the Altium, Allegro and Gerber readers

- **Date:** 2026-12-25
- **Base commit:** `8df7a18c`
- **Compiler:** Ubuntu Clang 18.1.3 (`-fsanitize=fuzzer,address,undefined -fno-sanitize-recover=undefined`, `-DKR_FUZZ=ON`)
- **Environment:** WSL2 ext4 (`~/hr-work/t15-314`), `ASAN_OPTIONS=detect_leaks=1`, `UBSAN_OPTIONS=print_stacktrace=1:halt_on_error=1`, `-rss_limit_mb=2048`, `-timeout=10`

## Targets, dictionaries and seed corpora

| Target | Source | Dictionary | Seed corpus | Structure-aware mutator |
|---|---|---|---|---|
| `fuzz_altium_reader` | `fuzz/fuzz_altium_reader.cpp` | `fuzz/altium.dict` | `fuzz/altium_corpus/` (3 files from `tests/fixtures/cross_format/altium/`) | Unpacks and repacks valid MS-CFB v3 and v4 containers, mutates pipe and binary stream records, updates section headers, and mutates `.PrjPcb` text |
| `fuzz_allegro_reader` | `fuzz/fuzz_allegro_reader.cpp` | `fuzz/allegro.dict` | `fuzz/allegro_corpus/` (4 files from `tests/fixtures/` and `tests/fixtures/cross_format/allegro/`) | Unpacks and repacks valid little-endian and big-endian Allegro binary containers, mutates record payloads and root lists, and mutates Extracta text |
| `fuzz_gerber_reader` | `fuzz/fuzz_gerber_reader.cpp` | `fuzz/gerber.dict` | `fuzz/gerber_corpus/` (12 files and bundles from `tests/fixtures/gerber_*` and `tests/fixtures/cross_format/gerber/`) | Keeps `%FS`/`%MO` headers, Excellon headers, and package envelopes valid while mutating commands, aperture macros, drill slots, and JSON manifests |

Each harness verifies that every exception or issue on a malformed input carries an `input.*` or `preflight.*` refusal code.
`fuzz_allegro_reader` also verifies that `read_allegro_input()` never throws an uncaught exception.

## Findings corrected before the clean one-hour run

An initial two-minute discovery screen and reader audit found these faults:

1. **Altium `discretize_arc()` infinite loop (`src/altium_reader.cpp`):** huge finite arc angles (`1e200` to `-1e200`) caused `while (sweep <= 0.0) sweep += 360.0;` to hang. Corrected with `std::fmod`. Saved as `fuzz/regressions/altium-arc-huge-angle.PcbDoc` (replays in 5 ms).
2. **Altium missing refusal codes and deep CFB recursion (`src/altium_reader.cpp`):** unchecked `.at("X")`/`.at("Y")` in pipe `Pads6/Data` and `.at(pfx + "XSIZE")`/`.at(pfx + "YSIZE")` in FullStack subrecord 5 threw raw `std::out_of_range` without a refusal code; `Arcs6/Data` skipped post-origin range checks; recursive CFB directory traversal risked stack overflow on deep chains. Replaced with explicit `input.geometry` refusals, range checks, and an iterative walk.
3. **Allegro budget throw and pre-bounds vector reservation (`src/allegro_reader.cpp`):** `discretize_arc_um()` could throw uncaught `std::length_error` on budget exhaustion; `PadstackLayer`, `Shape`, and `ShapeVoid` called `reserve()` before checking remaining payload bytes; out-of-range arc endpoints were still passed to `discretize_arc_um()`. Converted budget failure into `AllegroDecodeError`, added payload-remaining guards before `reserve()`, and gated arc emission on valid endpoints.
4. **Gerber missing refusal codes, unbounded counts and macro depth (`src/gerber_reader.cpp`):** `parse_gerber_supplement()` used unchecked `.at()` and untyped field reads; `parse_gerber_job()` accepted huge `LayerNumber` and `copper_index` values; `parse_excellon_drill()` accepted out-of-range `FILE_FORMAT` values; `MacroExpr` lacked recursion depth bounds; polygon apertures and `%LS` scale lacked range checks; region vertices and pairwise intersection sweeps bypassed `InputBudget`. Added strict refusal-coded helpers (`input.geometry`, `input.units`, `preflight.stack`), depth limit 64, and budget accounting.
5. **Gerber sliver bottleneck timeout (`src/fab_profile_audit.cpp`):** `evaluate_gerber_eroded_connectivity()` rebuilt the fine quadtree and ran a full Dijkstra search per split component, and mapped fine leaves with per-leaf polygon scans. Hoisted the fine quadtree once per split island, replaced the polygon scan with sorted coarse-leaf lookup, and replaced per-component searches with one single-source widest-path Dijkstra per split island. Saved as `fuzz/regressions/gerber-sliver-bottleneck-timeout.gtl` (replays in 836 ms).

## One-hour ASan + UBSan campaign results

Run window: `2026-12-25T11:49:37Z` to `2026-12-25T12:49:41Z` (three targets in one `heavy.sh` slot, `-max_total_time=3600` each).

| Target | Duration (s) | Executions | Avg exec/s | Coverage edges | Features | Reduced corpus | Peak RSS (MB) | Slowest unit (s) | Findings |
|---|---:|---:|---:|---:|---:|---|---:|---:|---:|
| `fuzz_altium_reader` | 3,601 | 6,299,422 | 1,749 | 4,613 | 18,977 | 2,995 files (19 MB) | 527 | 0 | 0 |
| `fuzz_allegro_reader` | 3,601 | 7,281,886 | 2,022 | 4,136 | 15,841 | 2,721 files (8.7 MB) | 545 | 0 | 0 |
| `fuzz_gerber_reader` | 3,603 | 37,963 | 10 | 9,999 | 45,471 | 2,435 files (4.2 MB) | 788 | 0 | 0 |

All three targets exited with code 0 and produced zero crashes, leaks, OOM errors, timeouts, UBSan errors, or missing refusal codes.
After the Catch2 `[fab_profile_audit]` suite found a grid-scale mismatch between coarse and fine quadtrees in `map_fine_leaves_to_coarse_comp()`, the lookup was converted to world coordinates and re-verified under `[fab_profile_audit]` (47/47 cases, 3,677 assertions), `fuzz/regressions/gerber-sliver-bottleneck-timeout.gtl` (633 ms), and 1,000 fixed-seed ASan + UBSan runs.
