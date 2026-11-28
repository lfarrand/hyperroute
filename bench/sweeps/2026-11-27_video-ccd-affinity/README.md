# Four-worker CCD affinity on the video board

The archive contains the individual router reports, SES files, placement samples, and KiCad DRC reports. Each row in `measurements.json` names its directory in the archive. [Raw runs](raw-runs.tar.gz) · [Follow-up on the other four cores](../2026-11-28_video-ccd-core-groups/README.md)

On Lee’s Ryzen 9 9950X3D2, the four selected cores on CCD B routed `video` fastest in all three rounds. They took **116.19 s** at the median, **6.69 s (5.4%) less** than unrestricted Windows placement. The four selected cores on CCD A took 130.60 s. Both single-CCD placements keep the router on one die, so the choice of cores or CCD also matters on this PC.

## Timings

Router-reported seconds in the Release binary. Each row contains three interleaved runs. The final column measures elapsed time from resuming the suspended router through process exit.

| Eligible physical cores | Round 1 | Round 2 | Round 3 | Median | Range | Elapsed median |
|---|---:|---:|---:|---:|---|---:|
| Four on CCD B | 116.310 | 116.185 | 115.803 | 116.185 | 115.803–116.310 | 116.467 |
| Windows default (32 logical processors eligible) | 122.870 | 121.919 | 122.937 | 122.870 | 121.919–122.937 | 123.170 |
| Two on A and two on B | 125.126 | 126.490 | 124.364 | 125.126 | 124.364–126.490 | 125.421 |
| Four on CCD A | 134.802 | 130.596 | 124.261 | 130.596 | 124.261–134.802 | 130.882 |

The split took 8.94 s more than CCD B. The CCD A range overlapped the split range. In the negotiation phase, the median was 73.85 s on B, 77.99 s unrestricted, 78.81 s split, and 79.41 s on A. CCD B also had the shortest second-chance median, 21.68 s versus 23.15 s unrestricted. [All measurements](measurements.json) · [Timing summary](timings.json)

## What ran

The controller waited for the preceding 18-run benchmark to exit on 27 November 2026. It then built revision `cbd8f73cd521eb2426dfa723b94cfde4419c141d` with MSVC 19.52.37029.0, in Release mode. The runs finished on 28 November. Windows 11 Pro build 26300 used the existing Bitsum Highest Performance plan. The PC remained available for normal use. Background load, core clocks and temperature were uncontrolled. The build directory is `D:/hr-ccd-screen-04f5d584`. [Environment, flags, hashes and CPU topology](environment.json)

Each run used the same `video.dsn`, project rule floors, `--threads 4 --max-scratch-mb 2048 --large-pages`. All 12 received the same large-page allocation. The launcher set the process affinity before the router executed and checked it again during routing. The eligible Windows logical processors were 0, 2, 4, 6 on A, 16, 18, 20, 22 on B, and 0, 2, 16, 18 for the split. Each masked run used one eligible logical processor per physical core. Windows could schedule the four workers anywhere within the mask. The unrestricted control also allowed SMT siblings. The controller checked for competing router processes between trials and during each run. [Launcher and run order](run.py)

## Correctness

All 12 raw SES files had SHA-256 `761edb859a2be6ebb4feb2c9aa25e20dea3a35a2d956152fe475c6d3b34f4569`. Every run reported **1,347 of 1,458 connections**, 37,011 searches and **715,031,871 expansions**. Each phase also had the same expansion count across placements. KiCad 10.0.8 checked the common route once. It found zero new DRC violations and 111 connections still open. The first launch produced the expected partial route. The original launcher treated its exit code 2 as an error. Its replacement supplied the first timed split run. The 12-row table contains only the accepted series. [KiCad DRC](drc.json)

## Where the search ran

A diagnostic build recorded the logical processor on the first fine-grid A* expansion per thread, then every 65,536 expansions. The matched split and unrestricted runs each produced 9,806 samples, the same route and the same full large-page allocation as the timed runs. A sample pair on different CCDs proves that the thread changed CCD at least once in that interval. A thread can cross and return between samples. [Sampling code](placement_probe.py) · [Per-thread counts](placement.json)

| Placement | Samples on A | Samples on B | Observed CCD changes across four threads | Changes on the busiest search thread |
|---|---:|---:|---:|---:|
| Two on each | 8,401 | 1,405 | 1,179 | 735 |
| Windows default | 9,730 | 76 | 136 | 82 |

With unrestricted placement, Windows ran the search on CCD A in **99.2%** of samples. Under the split mask, the busiest search thread accounted for 8,426 of 9,806 samples. Windows moved it between CCDs more often. A separate first split capture also saw crossings. It received fewer large-page bytes, so a repeat with matched page coverage supplies the table above. The probe records thread placement. Measuring transfers of shared cache lines requires hardware-counter or memory-access evidence.

## Interpretation

A placement effect is visible on this board. All three CCD B runs finished before the fastest unrestricted run. The split encouraged migration, making cache refill a plausible cost. The time difference between CCD A and CCD B also shows that crossing CCDs cannot explain the full spread. To distinguish a die-wide effect from the particular cores selected, rotate to the other four physical cores on each CCD and record effective core clocks. A project-wide affinity decision would need the full 29-board benchmark. This screen covers `video` only.
