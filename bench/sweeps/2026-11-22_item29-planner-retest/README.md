# Plan item 29: the escape planner measured again on today's `main` (2026-11-22)

`main` at `a29d38c` (after plan items 9 and 10, and #68; checked again at `9ecbdb9`, below), built with GCC 13 (Release) on a 2-core
cloud machine, KiCad 10.0.8. All 8 KiCad demos, once at default settings and once with
`--escape-planner`, through `tools/bench.py` (strip, export, route, import, KiCad's own DRC):

```
python3 tools/bench.py --demos --route-timeout 3600 --timeout 3600 --out DIR --json default.json --md default.md --router build/hyperroute
python3 tools/bench.py --demos --route-timeout 3600 --timeout 3600 --out DIR --json planner.json --md planner.md --router build/hyperroute -- --escape-planner
```

**What this is and is not.** Routed connections, DRC, vias, track length, expansions and the
sessions do not depend on the machine: those are the result. **No time on this page is a speed
figure.** The machine has 2 cores and was shared with other sessions' router runs the whole time.
Speed is measured on Lee's PC ("What is still to measure", below). This is not a benchmark record
and nothing was filed in `bench/history/`.

## Result, board by board

Routed is KiCad's count after import. New DRC is against the unrouted board.

| board | routed: default | routed: planner | new DRC: default | planner | vias: default | planner | track mm: default | planner | expansions: default | planner | planner / default |
|---|---:|---:|---:|---:|---:|---:|---:|---:|---:|---:|---:|
| `ecc83-pp` | 20/20 | 20/20 | 0 | 0 | 0 | 0 | 206.0 | 206.0 | 51,968 | 51,968 | 1.000x |
| `interf_u` | 198/200 | 198/200 | 0 | 0 | 77 | 77 | 4862.8 | 4862.8 | 57,178,706 | 57,178,706 | 1.000x |
| `pic_programmer` | 125/125 | 125/125 | 0 | 0 | 9 | 9 | 1698.6 | 1698.6 | 5,311,093 | 5,311,093 | 1.000x |
| `StickHub` | 224/226 | 224/226 | 0 | 0 | 65 | 65 | 472.2 | 472.2 | 6,632,984 | 6,632,984 | 1.000x |
| `multichannel_mixer-unrouted` | 160/200 | 160/200 | 0 | 0 | 34 | 34 | 1612.1 | 1612.1 | 5,026,043 | 5,026,043 | 1.000x |
| `complex_hierarchy` | 112/112 | 112/112 | 0 | 0 | 3 | 3 | 1142.8 | 1142.8 | 1,020,459 | 1,020,459 | 1.000x |
| `kit-dev-coldfire-xilinx_5213` | 516/534 | **532/534** | 0 | 0 | 297 | **416** | 7101.7 | 8350.6 | 192,474,031 | 287,853,392 | **1.496x** |
| `video` | 1347/1458 | **1365/1458** | 0 | 0 | 707 | **1044** | 27336.7 | 30812.3 | 715,031,871 | 1,433,824,185 | **2.005x** |
| all 8 | 2702/2875 | **2736/2875** | 0 | 0 | 1192 | 1648 (+38.3%) | 44432.9 | 49157.4 (+10.6%) | 982,727,155 | 1,796,898,830 | 1.828x |

- **The six smaller boards are untouched by the option**: the sessions are byte for byte the
  default's (first line, which holds the file name, apart). The planner plans nothing on five of
  them; on StickHub it looks at 46 fine-pitch pins and gives none an escape ("0 of 46"), as before.
- **coldfire: +16 connections (516 to 532 of 534), 0 new DRC, 119 more vias (+40.1%), 1249 mm
  more track (+17.6%), 49.6% more expansions.** By the router's own count 541 of 542.
- **video: +18 connections (1347 to 1365 of 1458), 0 new DRC, 337 more vias (+47.7%), 3476 mm
  more track (+12.7%), 2.005x the expansions.**
- **No board routes fewer connections with the planner and none gains a DRC violation.**
- 2736 is above every total in `bench/history/` (the highest there with no new violation is
  record 0007's 2725, also with the planner). It is counted on a cloud machine; the routed
  counts do not depend on the machine, but it is not a benchmark record.

**The default run reproduces benchmark record `pc/0003` exactly** on all 8 boards (KiCad's routed
count, vias, track length, expansions, 0 new DRC; checked by script against
`bench/history/pc/0003_2026-11-22_pr-66-plan-item-10_f2f00cc.json`). So the default column is
today's `main`, and the machine made no difference to it.

## Against the figures the planner was last measured with

| | off | `--escape-planner` | source |
|---|---|---|---|
| coldfire, 2026-11-18 | 514/534, 273 vias, 6854.3 mm | 529/534, 406 vias, 8221.0 mm | records 0006 and 0007 (`6285915`, before items 1, 6, 8) |
| coldfire, before item 9 | 516/534, 293,620,764 exp | 530/534, 236,854,861 exp (**0.81x**) | `FULL_BASELINES` and `PLANNER_BASELINES` as they stood before `354b529` |
| coldfire, today | 516/534, 297 vias, 192,474,031 exp | 532/534, 416 vias, 287,853,392 exp (**1.50x**) | this run; `PLANNER_BASELINES` since `354b529` |
| video, 2026-11-18 | 1343/1458, 705 vias, 26695.9 mm | 1362/1458, 1005 vias, 29874.9 mm | records 0006 and 0007 |
| video, today | 1347/1458, 707 vias, 715,031,871 exp | 1365/1458, 1044 vias, 1,433,824,185 exp (**2.01x**) | this run |
| all 8, 2026-11-18 | 2691/2875 | 2725/2875 | records 0006 and 0007 |
| all 8, today | 2702/2875 | 2736/2875 | this run |

Records 0006 and 0007 hold no expansion counts, so for 2026-11-18 only the counts and the copper
can be compared. What changed:

- **The gain in connections is about what it was**: coldfire +15 then, +16 now; video +19 then,
  +18 now; in total +34 both times.
- **The via cost is about what it was**: coldfire +133 then (+48.7%), +119 now (+40.1%); video
  +300 then (+42.6%), +337 now (+47.7%).
- **On coldfire the planner no longer saves work. It costs work.** Before item 9 the planner run
  took 0.81x the default's expansions (and record 0007 had it a third faster in seconds on the
  cloud machine). Item 9's heuristic cut the default run by 34.45% but the planner run went *up*,
  from 236,854,861 to 287,853,392 (+21.5%, while routing 2 more). Today it is 1.50x the default.
  Whether that is 1.5x in seconds on the PC is not measured.
- **On video the planner still doubles the work**: 2.0x the time in record 0007, 2.005x the
  expansions today. Item 9 cut both runs by about the same share.

## Where the extra work is (expansions per phase)

| board, phase | default | planner | difference |
|---|---:|---:|---:|
| coldfire, negotiation | 106,809,538 in 16 passes | 210,566,908 in 23 passes | +103,757,370 |
| coldfire, endgame | 7,604,042 | 12,594,886 | +4,990,844 |
| coldfire, second chance | 27,660,180 | 21,001,858 | -6,658,322 |
| coldfire, repair | 33,004,227 | 14,938,809 | -18,065,418 |
| coldfire, clean-up and its second chance | 17,396,044 | 28,750,931 | +11,354,887 |
| **coldfire, total** | 192,474,031 | 287,853,392 | **+95,379,361** |
| video, negotiation | 510,705,762 in 15 passes | 1,099,807,692 in 12 passes | +589,101,930 |
| video, endgame | 58,963,135 | 106,548,523 | +47,585,388 |
| video, second chance | 93,834,759 | 171,476,443 | +77,641,684 |
| video, repair | 0 | 0 | 0 |
| video, clean-up | 51,528,215 | 55,991,527 | +4,463,312 |
| **video, total** | 715,031,871 | 1,433,824,185 | **+718,792,314** |

- **Negotiation holds the extra work on both boards**: all of coldfire's net increase and 82% of
  video's.
- **coldfire**: seven more passes (23 against 16), and each pass costs more (9.2 M against 6.7 M
  expansions on average). The planner run ends negotiation with fewer nets in conflict (59
  against 68) and then needs less second chance and repair.
- **video**: three *fewer* passes, but a pass costs 2.7x as much (91.7 M against 34.0 M on
  average) for about the same number of searches (26,974 against 32,121 in all): 40,800
  expansions per search against 15,900. Nets in conflict when negotiation stops: 242 against 227.
- **A lead for item 15, observed and not explained**: on video the share of searches that found
  a path inside their coarse-grid corridor falls from 95.0% (13,865 of 14,601) to 82.2% (9,500
  of 11,557) with the planner; a search that fails in its corridor is repeated on the whole
  board. On coldfire the share does not move (94.0% both ways: 6,908 of 7,350 and 6,612 of
  7,032). This fits item 15's hypothesis (the escapes' fixed copper lengthens searches near the
  parts) and its first proposed step (tell the global router about escapes). No router option
  was varied to test it; the screen with `--global-route` further down is the nearest thing,
  and the two options do not help each other as they stand.

The per-pass figures are in each row's `router.phases` in `default.json` and `planner.json`.

## Where the extra vias are

An escape that no routed path touches is dropped before the session is written, so the output
holds no unused escape:

| board | escapes planned | used (kept) | dropped | vias: default | vias: planner | of which escapes | other vias |
|---|---:|---:|---:|---:|---:|---:|---:|
| coldfire | 175 of 183 fine-pitch pins | 156 | 19 | 297 | 416 | 156 | 260 |
| video | 572 of 695 fine-pitch pins | 456 | 116 | 707 | 1044 | 456 | 588 |

- The escapes are more than the whole increase: the router's own vias fall by 37 on coldfire and
  by 119 on video, because a connection that leaves its pin through an escape needs no via of
  its own there.
- **"Used" means a path touches the escape, at its via or part-way along its stub.** A path that
  joins the stub and never changes layer at the via still keeps the via. A screen for that
  (`via_layers.py`, `via_layers.json`): in the routed board, count the vias that their own net's
  tracks touch on fewer than two copper layers. Default: coldfire 36 of 297, video 36 of 707.
  Planner: coldfire 48 of 416, video 111 of 1044. So about 12 more on coldfire and 75 more on
  video. It is an upper bound on escape vias that carry nothing, not a count of them: such a via
  can still be the only join to a pad or a pour on another layer, which the script does not look
  at, and the default boards have 36 each for reasons that have nothing to do with escapes.
  Even if every one could be removed, the increase would be 107 vias on coldfire (+36%) and 262
  on video (+37%).

**Against decision 4** (at most 15% more vias than with the planner off, on the 8 demos in
total): 1192 vias off, so at most 1370; the planner gives 1648 (+38.3%), 278 over the limit.

## Determinism with the planner on

`tools/determinism.py --project-rules ... -- --escape-planner` (two runs at 2 threads, one at 1
thread; sessions byte for byte, expansions and searches equal):

- **All 8 boards pass.** Seven in one run (`determinism-planner-7boards.json`): the six smaller
  ones and coldfire (541 routed, 287,853,392 expansions, 16,776 searches in all three runs).
  video in a run of its own (`determinism-planner-video.json`): 1378 routed by the router's
  count, 1,433,824,185 expansions, 31,027 searches in all three runs.

2 threads against 1 is the widest this machine can compare. 32 threads against 1 with the
planner on is part of the PC run below (`ab_bench.py` compares every session).

## `main` moved while this was measured: checked again at `9ecbdb9`

Plan item 11 (#70, `--global-route`, opt-in) merged during the runs. The branch was merged with
`main` `9ecbdb9` and the merged router run once more on every board, both ways (16 runs, 2
threads, the same DSN files and project rules): **every session is byte for byte the one above,
with the same expansions and searches** (`merged-main-9ecbdb9_check.json`). So every figure on
this page holds for `main` `9ecbdb9`. KiCad's DRC was not repeated on those sessions: they are
the same sessions.

## A screen beyond the item: the planner together with `--global-route`

Item 15's first step is "tell the global router about escapes", and item 11's global router
arrived in `main` the same evening. One run each on the two boards the planner plans, with both
options (`-- --escape-planner --global-route`, the merged build, KiCad's DRC;
`planner-with-global-route_screen.json`). The default, planner and both columns are this page's
runs; the `--global-route` column is item 11's record `pc/0004`.

| board | default | `--escape-planner` | `--global-route` | both |
|---|---|---|---|---|
| coldfire, routed | 516/534 | 532/534 | 515/534 | **516/534** |
| coldfire, vias | 297 | 416 | 337 | 401 |
| coldfire, expansions | 192,474,031 | 287,853,392 | 171,604,169 | 216,131,523 |
| video, routed | 1347/1458 | 1365/1458 | 1342/1458 | **1308/1458** |
| video, vias | 707 | 1044 | 746 | 999 |
| video, expansions | 715,031,871 | 1,433,824,185 | 422,821,560 | 766,839,746 |

0 new DRC in every cell. **The two options do not add up as they stand.** Together they lose
the planner's whole gain on coldfire (516, the default's count, with 104 more vias than the
default) and route 39 fewer than the default on video, while keeping most of the planner's vias.
The expansions do come down (video 1.07x the default against the planner's 2.01x), but that is
no use at 39 connections fewer. On video, negotiation shrinks to 363 M expansions and the
endgame grows to 196 M (59 M at default), and fewer escapes are used (398 against 456; 139
against 156 on coldfire). Why was not looked into. This is a screen of two boards and one run,
not a verdict on the combination: on the other six boards the planner changes nothing, so
"both" there should be item 11's `--global-route` result, which was not run here. What it says
for item 15 is that the global router as merged does not help the planner as it is, and item
15 already names telling it about the escapes as its first step.

## The planner gate

The weekly gate's own commands were run here on `main` `a29d38c`:
`tools/ci_regression.py --baselines escape-planner` on the coldfire row passes (541/542 by the
router, 532 by KiCad, 0 new DRC, 287,853,392 expansions, exactly `PLANNER_BASELINES`), and the
determinism step is the coldfire line above. `--baselines full` on `default.json` passes too.

**The workflow itself was not started on `main`**: this session's request to start it by hand
was refused by its permission system. The last run on `main` is
[44917389070](https://github.com/lfarrand/hyperroute/actions/runs/44917389070) at `ad5cfd7`
(2026-11-21), before items 9 and 10. The newest green run is
[45058787686](https://github.com/lfarrand/hyperroute/actions/runs/45058787686), on pull request
#71's branch, not on `main`.

## What this means for plan item 15 ("Escape planner by default")

Item 15's bar, part by part, with what is measured:

| bar | today | met? |
|---|---|---|
| 0 new DRC on all 8 with the planner | 0 on all 8 | yes |
| coldfire 534/534 | 532/534 | no, 2 short |
| video not slower than with the planner off | 2.005x the expansions; seconds not measured | not measured; a run that expands twice as much being no slower would be a surprise |
| vias within decision 4's limit (+15% in total) | +38.3% in total | no, 278 vias over |
| then video 1458/1458 | 1365/1458 | no, 93 short |

**Turning the planner on by default as it stands: no-go**, on two bars that do not need the PC
(vias, coldfire's last two connections), and very probably on a third (video's time). That is
the outcome item 15 expected to start from: it is the work of item 15, not a reason to drop it.
The planner's case is unchanged in kind: +34 connections with no new violation, for 38% more
vias and 1.8x the search work in total.

What is new for item 15's plan of work:
- coldfire is no longer the board where the planner is free. It costs 1.5x the expansions
  there, all of it in negotiation. Item 15's question "why does video double" now has a
  second, smaller case to study, and a cheaper one to iterate on.
- The corridor figure on video (95.0% to 82.2%) is a concrete thing to test first.
- Removing escape vias that carry nothing can recover at most about 12 vias on coldfire and 75
  on video: not enough for decision 4 by itself. The limit needs a second lever (a smaller via
  class, fewer escapes planned) or a different figure from Lee.
- StickHub is unchanged (224/226, no escape planned): item 15's "plan parts with fewer pins" is
  still untested.

## The PC result: seconds, planner against default (2026-11-22, 20:56 to 21:26 UTC)

Lee's PC (AMD Ryzen 9 9950X3D2, 16 cores / 32 threads, Windows 11 Pro), one build of `main`
`54edc04` with Clang 23.1.6, `--threads 32 --large-pages`, three interleaved rounds, the 8 demos'
DSN files (`run29.cmd`; `pc-ab-planner-vs-default.json`, `.md`). The PC was not known to be
idle: no other router was running when the result was read, and nothing was checked in between.
Seconds are the median and the range of the three rounds.

| board | default (s) | planner (s) | default's time over the planner's |
|---|---|---|---|
| kit-dev-coldfire-xilinx_5213 | 51.48 [51.39..54.08] | 62.60 [62.24..62.73] | 0.82x (slower) |
| video | 153.89 [153.88..156.38] | 286.16 [284.14..292.05] | 0.54x (slower) |
| interf_u | 9.77 [9.35..10.55] | 9.49 [9.49..10.69] | 1.03x (not resolved) |
| StickHub | 2.08 [2.00..2.22] | 2.16 [2.05..2.28] | 0.96x (not resolved) |
| pic_programmer | 1.14 [1.08..1.16] | 1.14 [1.13..1.14] | 1.00x (not resolved) |
| multichannel_mixer-unrouted | 1.01 [1.00..1.04] | 0.98 [0.96..1.01] | 1.03x (not resolved) |
| complex_hierarchy | 0.30 [0.27..0.31] | 0.29 [0.28..0.31] | 1.05x (not resolved) |
| ecc83-pp | 0.04 [0.04..0.05] | 0.05 [0.04..0.05] | 0.95x (not resolved) |

- **video takes 1.86x the time with the planner** (286.16 s against 153.89 s), for 2.005x the
  expansions. Item 15's bar "video not slower than with the planner off" is not met.
- **coldfire takes 1.22x the time** (62.60 s against 51.48 s) for 1.50x the expansions.
- The expansions are this page's on every round: coldfire 192,474,031 and 287,853,392, video
  715,031,871 and 1,433,824,185. The six smaller boards' sessions and expansions are the same
  with and without the planner, and their ratios are the noise: 0.95x to 1.05x, none resolved.
- Each variant gave the same session on all three of its rounds (the tool reports a difference
  only between the variants, on coldfire and video, which is the planner).

Still not run on the PC: 32 threads against 1 with the planner on, the `pc` record with the
planner on, and KiCad's count and DRC of these sessions (the counts above are the cloud run's;
the sessions' expansions match it).

## What is still to measure, on Lee's PC

(The first command below has now been run, as `run29.cmd` with `--dsn-dir`; its result is the
section above. The other two are still to run.)

Seconds. One interleaved A/B, all 8 demos, the two option sets on one build of `main`
(`9ecbdb9` or later; name the commit), three rounds at least:

```
python tools\ab_bench.py --variant default="BUILD\hyperroute.exe::--large-pages" --variant planner="BUILD\hyperroute.exe::--large-pages --escape-planner" --demos --rounds 3 --timeout 1800 --out D:\hr-sweep\item29-planner-ab --json D:\hr-sweep\item29-planner-ab\summary.json --machine "AMD Ryzen 9 9950X3D2, 16 cores / 32 threads, Windows 11 Pro, Clang <version>, KiCad 10.0.8"
```

Not `--require-identical`: the two variants route differently on coldfire and video on purpose.
The tool still flags a variant that differs between its own runs ("DIFF (within NAME)"), which
is the determinism check at 32 threads. To add 1 thread against 32 with the planner on:

```
python tools\ab_bench.py --variant planner32="BUILD\hyperroute.exe::--large-pages --escape-planner --threads 32" --variant planner1="BUILD\hyperroute.exe::--large-pages --escape-planner --threads 1" --demos --rounds 3 --timeout 1800 --require-identical --out D:\hr-sweep\item29-planner-1t-32t --json D:\hr-sweep\item29-planner-1t-32t\summary.json
```

(Check the two command lines against `tools/ab_bench.py --help` on the PC before starting: they
were written from its usage text and not run. If `--demos` needs KiCad's Python there, use
`--dsn-dir D:\hr-sweep\boards` with the DSN files and their rules as item 34's run did.)

And the item's record: `tools/bench.py --demos --route-timeout 1200 ... -- --large-pages
--escape-planner` on the PC, filed with `tools/bench_history.py record ... --series pc
--compiler "..."`. Its counts must be this page's: 2736/2875, 0 new DRC, coldfire
287,853,392 and video 1,433,824,185 expansions. A record with the planner on is not at default
settings, and `ci_regression.baseline_record` passes over it (it reads the record's `settings`;
`tests/python/test_tools.py` already tests that with a planner record in `pc/`), so
`FULL_BASELINES` stays tied to the newest default record.

What the PC result decides:
- **video, planner against default, in seconds**: item 15's bar "not slower than with it off".
  Expected from the expansions: about 2x slower. If so, the bar is not met and item 15 starts
  with the cause. Anything under about 1.2x slower would contradict the expansion counts and
  should be looked at before it is believed.
- **coldfire in seconds**: says whether the 1.5x in expansions is 1.5x in time. Not one of item
  15's bars, but it is what "the planner by default" costs on the board it helps most.
- **the six smaller boards**: the sessions are identical, so any difference there is noise and
  gives the size of the noise.

## Not run, and why

- **Speed**: not measured, by rule (cloud machine). Wall seconds are in the JSON files because
  the tools write them; they were taken with other sessions' routers running beside them and
  mean nothing.
- **`tools/other_routers.py update`** (the item's first step): not run. No other router is
  compared here, and decision 28 holds the other routers off the PC until Lee says how.
- **A benchmark record**: not filed. Records are made on the PC.
- **The planner gate's workflow on `main`**: run since, at Lee's word: [45075426554](https://github.com/lfarrand/hyperroute/actions/runs/45075426554) at `54edc04`, 2026-11-22 22:02 UTC, success.
- **video with the planner was killed three times before it finished once.** All sessions'
  shells on this machine share one 6 GB memory group; a video run holds 1.6 to 2.0 GB, and with
  three of them running the kernel kills the largest, which is the planner's. `bench.py` shows
  that as "router exited with -9" (`planner-run1.md`). It is not a router failure: the fourth
  attempt, with room, finished (`planner-video.md`). `planner.json` is the first run's seven
  rows and that attempt's video row.
- **Peak memory** with the planner on video was about 2.0 GB resident near the end of the run,
  against about 1.9 GB for the default, read from `ps` while they ran. Not a measurement.

## Files

| file | what |
|---|---|
| `default.json`, `default.md` | `bench.py`'s results at default settings, all 8 demos; each row holds the router's whole report (`router`: phases, notes, work counts) |
| `planner.json` | the same with `--escape-planner`: seven rows from the first run, video from the attempt that finished |
| `planner-run1.md` | the first planner run's table, with video killed for memory |
| `planner-video.md` | the table of the video attempt that finished |
| `determinism-planner-7boards.json`, `determinism-planner-video.json` | `tools/determinism.py` with the planner on: seven boards, and video |
| `merged-main-9ecbdb9_check.json` | the merged router (`main` `9ecbdb9`) against the `a29d38c` sessions, 8 boards, both ways |
| `planner-with-global-route_screen.json` | the screen with `--escape-planner --global-route` on coldfire and video |
| `via_layers.py`, `via_layers.json` | the screen for vias touched on fewer than two layers (needs KiCad's `pcbnew`; run with `/usr/bin/python3`) |
