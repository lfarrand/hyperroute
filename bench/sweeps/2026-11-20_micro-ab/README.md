# A/B tests of micro-optimisations, 2026-11-20

The figures behind "Micro-optimisation A/B" in [docs/PERFORMANCE.md](../../../docs/PERFORMANCE.md).
Six ways of making the same routing run faster, each compared with `main` on real boards. No
router source changed: this folder is a measurement. It is not a series of the benchmark
history, and `tools/bench_history.py` does not read it.

- **Machine:** the 2-core cloud VM (Intel Xeon at 2.10 GHz, 7 GB, Ubuntu 24.04, glibc 2.39).
  Transparent huge pages were in `madvise` mode. It has no hardware performance counters
  (`perf_event_open` fails), so nothing here counts instructions or TLB misses.
- **Build:** `main` at `13a9977`, Release, GCC 13.3 `-O3`, unless the variant says otherwise.
- **Boards:** the DSN files the PC's first sweep exported from KiCad 10.0.8's demos (interf_u,
  coldfire, video; `D:\hr-sweep\sweep\BOARD\hyperroute-t1`), with the options the harness derives
  from each project (`args.json`). KiCad was not installed here, so nothing was imported or
  checked by KiCad's DRC: the sessions are compared instead.
- **Every run** used `--threads 1`, one process at a time, the order of the variants rotated each
  round (`ab.py`). Times are the router process's user CPU seconds.

## The variants

| name | what differs from `base` |
|---|---|
| `base` | nothing |
| `thp` | environment `GLIBC_TUNABLES=glibc.malloc.hugetlb=1`: glibc asks for transparent huge pages (2 MB) for its large allocations. No code change. |
| `jemalloc` | `LD_PRELOAD` of jemalloc 5.3 in place of glibc's allocator |
| `clang` | built with Clang 18.1 `-O3` |
| `v3` | built with `-march=x86-64-v3` (AVX2, BMI2) |
| `hoist` | `hoist.patch`: in `search_window`, everything the A* loop reads and no search changes is copied into locals first |
| `thp+hoist` | both |

## The slices

| slice | what is routed | expansions |
|---|---|---|
| `interf_u` | the whole board, default settings | 64,367,582 |
| `coldfire-2pass` | coldfire with `--max-iterations 2 --no-cleanup --repair-rounds 0` | 113,171,767 |
| `video-third` | video, every third net of the DSN (`--only-nets @video_nets3.txt`) | 100,254,402 |
| `coldfire` | the whole board, default settings | 293,643,806 |
| `video` | the whole board, default settings | 1,178,726,653 |

The three whole boards expand exactly what the PC's sweep and record 0013 did, and their sessions
are the PC's byte for byte after the first lines, which hold file names. The two cut-down slices
exist only to make a round short; their routing is not a result.

## Results

Every run of every variant gave the same expansions, routed count and session as `base` on its
slice (the `session` column: sha256 of the session without its first line). Speed-up is `base`'s
median over the variant's.

First screen, `screen1.csv`, three rounds:

| variant | interf_u | coldfire-2pass | video-third |
|---|---|---|---|
| `base` (median, s) | 28.15 | 77.77 | 48.11 |
| `thp` | 1.00x | **1.18x** | 1.03x |
| `jemalloc` | 0.98x | 0.99x | 0.94x |
| `clang` | 0.94x | 0.99x | 0.93x |
| `v3` | 1.00x | 1.00x | 0.99x |
| `hoist` | 1.03x | 1.00x | 0.98x |

Second screen, `screen2.csv`, three rounds:

| variant | interf_u | coldfire-2pass |
|---|---|---|
| `base` (median, s) | 30.41 | 80.52 |
| `thp` | 1.05x | **1.20x** |
| `thp+hoist` | 1.09x | 1.19x |

Whole boards, `full.csv`:

| board | `base` (s) | `thp` (s) | speed-up | runs |
|---|---|---|---|---|
| coldfire | 257.7, 273.5 | 231.3, 233.1 | **1.14x** | two each, interleaved |
| video | 685.1 | 599.6 | 1.14x | **one each** |

coldfire by phase, from the last `base` and `thp` runs (257.7 s and 231.3 s):

| phase | expansions | `base` (s) | `thp` (s) | speed-up |
|---|---|---|---|---|
| negotiation | 152,245,138 | 129.0 | 122.2 | 1.06x |
| endgame | 15,797,762 | 9.6 | 7.6 | 1.26x |
| second chance | 83,355,134 | 78.5 | 68.2 | 1.15x |
| repair | 5,508,707 | 12.2 | 9.3 | 1.32x |
| clean-up | 36,737,065 | 29.5 | 24.8 | 1.19x |

## How far to trust it

- `base` alone ranged from 27.8 s to 31.4 s on interf_u over the two screens (13%) and from
  74.2 s to 82.7 s on coldfire-2pass (11%). A speed-up under about 5% is not resolved by three
  rounds: `v3`, `jemalloc`, `clang` and `hoist` are "no gain shown", and `clang`'s and
  `jemalloc`'s losses on two slices are no more certain than that.
- `thp` on coldfire is resolved: on coldfire-2pass its six runs (63.3 to 70.1 s) lie wholly below
  `base`'s six (74.2 to 82.7 s), and on the whole board its two runs lie below `base`'s two.
- `thp` on video is one pair of runs on a machine that drifts by 10%: 1.14x is an indication.
- `hoist` was faster than `base` in every round on interf_u (three of three, and `thp+hoist`
  against `thp` three of three), by 3 to 4%; on the two larger grids it showed nothing.
- **Why huge pages help is an inference, not a measurement.** The process held 92 MB on interf_u,
  about 0.6 GB on coldfire and 1.3 GB on video, nearly all of it in huge pages under `thp` (the
  `thp_mb` column). The gain grows with the memory and with how widely a phase's searches range
  over it, which is what fewer address-translation misses would look like. No counter was read.
- One thread only. Nothing here says what happens at 8 threads.
- **Linux only.** The tunable is glibc's. Windows has no transparent huge pages: a program there
  must ask for large pages itself, and the account needs the "Lock pages in memory" right. So
  none of this applies to the PC's build as it stands.

## Not tested, and why

- Huge pages requested by the router itself (`madvise` on its grid arrays; large pages on
  Windows): the tunable shows what there is to gain on Linux; the code is not written.
- One packed record per cell in place of the separate static, occupancy and history arrays: a
  refactor of the stamping code, not an A/B of an evening.
- A sentinel border: the neighbour loop's bounds test is against the search window, not the
  grid's edge, so a border removes nothing.
- Flat hash maps and type erasure: the A* loop uses neither.
- False sharing, memory bandwidth and NUMA placement: they need a machine with cores.
- The loop split by mode with a template parameter: `hoist` showed the loop is not held back by
  reloads on the larger boards, which leaves little for this to find.

## Files

- `screen1.csv`, `screen2.csv`, `full.csv`: one row per run, as `ab.py` wrote them.
- `ab.py`: the harness. Its paths are this session's (`/home/claude/build/...`): read it as the
  record of what ran. `summ.py` prints the medians and ranges from the CSV files.
- `hoist.patch`: the hoisting change, against `13a9977`. Not applied to `main`. **It no longer applies to `main`:** item 23 (#39) added a line to the same loop that marks a search as having met its window's edge (`cx.met_edge`), which the patch, being older, does not have. Anyone who ports it keeps that line; without it a failed search that reached the edge would be read as interior and its fallback skipped.
- `args.json`, `video_nets3.txt`: the options per board, and video-third's nets.
