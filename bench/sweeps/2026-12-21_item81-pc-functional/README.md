# Item 81. Parallel endgame and portal joins

PC in use (functional/determinism check, zero wall-clock speed claims).

On 21 December 2026, I compared [82dbb849](https://github.com/lfarrand/hyperroute/commit/82dbb84977a3d6a47dd7ab671169780dc19a4799)
with [main at ddc12eee](https://github.com/lfarrand/hyperroute/commit/ddc12eee3b7c3b7e706b1cab064b1ab2615d781d).
KiCad 10.0.9 found no new DRC violations in 103 runs.
The verifier removed no nets. All runs used ordinary pages.

## Standard boards

All 29 default sessions matched main byte for byte. Their expansion counts also matched.
The parallel endgame kept the same connections on each board.
The eight demos kept 2,805 of 2,835. The 21 KRT boards kept 3,940 of 4,688.

Each set had 1,663 second chance attempts. The count matched on every board.

Only `interf_u` changed its session with `--parallel-endgame`.
It used 83 vias. The default used 86. Both left one connection open on each of `/DONE` and `/PC-A5`.

On the six boards with both options, all sessions matched the default.
None of the six met the conditions for a region split.

## Synthetic boards

I used `tools/tiled_video.py` with the installed video demo.
The control used the candidate with both options off.
The parallel run added `--parallel-endgame`. The RND runs also added `--rnd-decompose`.
All runs on `video-4x` used `--global-route`.
All runs on `video-8x` used `--max-iterations 1` without global routing.

| Synthetic board | Run | Requested threads | Workers | KiCad connections | Second chance attempts | Portal searches | Connections from joins |
| --- | --- | ---: | ---: | ---: | ---: | ---: | ---: |
| `video-4x` | Control | 16 | 9 | 5,520/5,832 | 645 | 0 | 0 |
| `video-4x` | Parallel | 16 | 9 | 5,525/5,832 | 667 | 0 | 0 |
| `video-4x` | RND | 1 | 1 | 5,532/5,832 | 667 | 892 | 7 |
| `video-4x` | RND | 8 | 8 | 5,532/5,832 | 667 | 892 | 7 |
| `video-4x` | RND | 16 | 9 | 5,532/5,832 | 667 | 892 | 7 |
| `video-8x` | Control | 16 | 8 | 10,021/11,664 | 3,087 | 0 | 0 |
| `video-8x` | Parallel | 16 | 8 | 10,058/11,664 | 3,087 | 0 | 0 |
| `video-8x` | RND | 1 | 1 | 10,106/11,664 | 3,087 | 4,024 | 48 |
| `video-8x` | RND | 8 | 8 | 10,106/11,664 | 3,087 | 4,024 | 48 |
| `video-8x` | RND | 16 | 8 | 10,106/11,664 | 3,087 | 4,024 | 48 |

On each synthetic board, all three RND sessions had the same SHA-256, search count and expansion count.

| Synthetic board | Regions | Portals | RND session SHA-256 |
| --- | ---: | ---: | --- |
| `video-4x` | 4 | 492 | `393a731e46ec1c04b5af11665d8329f811a3d13ed74128d37b01696d7dc5b0b8` |
| `video-8x` | 8 | 1,048 | `6278917c268fdef17ffbec1215c7241922348d3c517b518737435c8327c86146` |

Compared with the parallel run, the joins added seven connections on `video-4x` and 48 on `video-8x`.
No net lost a connection at this step.

Compared with the control, the parallel run on `video-4x` gained seven connections and lost two.
The RND run gained 14 and lost the same two.
Both left `T01_/WRFULL` and `T04_/graphic/RESERV1` open.
The parallel and RND runs each made 22 more second chance attempts than the control.

On the bounded `video-8x` run, the parallel endgame gained 47 connections and lost ten against the control.
RND gained 95 and lost the same ten.
All five runs had 3,087 attempts each.
One pass cannot establish whether the earlier 1,116 versus 1,065 difference persists at the full pass limit.

## Method and limits

I used WSL2 Ubuntu on the Ryzen 9 9950X3D2 with ext4, Ninja, Clang 18 and a Release build.
I set `KR_WERROR=ON` and used three build jobs.
I held `route.lock` for each group of board runs and released it after each group.

I used `tools/kicad_roundtrip.py` to remove the original copper, export one DSN per board and apply the project rules.
I imported each session and compared the DRC error signatures with those on the stripped board.
KiCad connectivity counts exclude pads outside the board.
I used the router reports to compare missing connections by net.

[The run data](results.json) give the options, hashes, counts and changes by net.
A positive value in `router_net_changes` indicates a gain against the control.

The attempt count is `batched_nets` in the `second chance` phase. It excludes the separate cleanup phase.

After the merge of `560e3641`, I repeated the DSN export.
All 31 files matched after exclusion of the first line with the output path.
The live results apply to `82dbb849`.

Keep both options off by default. Trace the changes by net on the synthetic boards.
Repeat the full checks on `video-8x`. Use an exclusive PC slot for the 1.5× Step M2 test.
