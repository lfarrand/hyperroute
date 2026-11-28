# Four workers on both halves of each CCD

The archive contains the individual router reports, SES files, clock samples, and KiCad DRC reports. Each row in `measurements.json` names its directory in the archive. [Raw runs](raw-runs.tar.gz)

On 28 November 2026, the other four cores on CCD B completed `video` sooner than their CCD A counterparts in all three rounds. Their median was **131.035 s** on B and **131.966 s** on A. The difference between medians was 0.931 s (0.7%). The three paired differences were 3.614, 0.931, 4.453 s. The ranges overlap. This screen leaves the size and cause of a die-wide advantage unresolved.

| Four-worker placement | Windows logical processors | Round 1 (s) | Round 2 (s) | Round 3 (s) | Median (s) | Range (s) |
|---|---|---:|---:|---:|---:|---:|
| CCD A · other four | 8, 10, 12, 14 | 130.368 | 131.966 | 150.772 | 131.966 | 130.368–150.772 |
| CCD B · other four | 24, 26, 28, 30 | 126.754 | 131.035 | 146.319 | 131.035 | 126.754–146.319 |
| CCD A · original four | 0, 2, 4, 6 | 127.824 | 129.167 | 159.502 | 129.167 | 127.824–159.502 |
| CCD B · original four | 16, 18, 20, 22 | 120.046 | 134.064 | 136.663 | 134.064 | 120.046–136.663 |
| Windows default | All 32 | 144.748 | 157.467 | 157.624 | 157.467 | 144.748–157.624 |

Both new core groups finished sooner than unrestricted Windows placement in each round. Windows default had a median of 157.467 s. On the original core groups B won two rounds, while A had the lower median. This differs from the first session, where the original B group won all three rounds. Every placement recorded its longest time in round three. [Per-run measurements](measurements.json) · [First session](../2026-11-27_video-ccd-affinity/README.md)

## Clocks, load and memory

| Placement | Median clock (GHz) | Background CPU, median (range) | Large-page coverage, range |
|---|---:|---:|---:|
| CCD A · other four | 5.363 | 26.3% (26.1–28.9%) | 97.2–100.0% |
| CCD B · other four | 5.293 | 24.9% (22.5–27.5%) | 94.4–100.0% |
| CCD A · original four | 5.425 | 21.2% (20.9–28.2%) | 100.0–100.0% |
| CCD B · original four | 5.299 | 23.8% (22.5–26.7%) | 94.4–100.0% |
| Windows default | 5.339 | 25.1% (23.0–29.1%) | 94.4–100.0% |

Windows supplied 1,033 samples at roughly two-second intervals. The clock is Windows’ Actual Frequency for eligible logical processors, weighted by their busy time. It includes other work on those processors. The background figure uses system busy CPU time minus router CPU time, as a percentage of all 32 logical processors’ capacity. Lee’s PC was in use. Background work occupied between 20.9% and 29.1% of machine capacity during the timed runs. The new B group recorded both a lower average clock under load and lower median background activity than the new A group. These measurements leave the cause of the timing difference open. [Verified statistics and all 15 per-run records](summary.json)

The first launcher retried to match the previous session’s large-page allocation exactly. I set aside all four setup launches, then ran three fixed rounds and kept every timed run. All 15 requested large pages. Coverage ranged from 94.4% to 100% of the requested bytes. All four search-node arrays received large pages in every timed run. Each run folder contains its allocation report, CPU samples, launch mask and session.

## Verification

The same MSVC Release binary from revision `cbd8f73cd521eb2426dfa723b94cfde4419c141d` ran each trial on the Ryzen 9 9950X3D2. The Windows power plan was Bitsum Highest Performance. The launcher checked the binary, DSN, board and project hashes against the first session, and verified the process affinity before executing the router. Each restricted group contained one logical processor per physical core. The controller checked for competing routers during each run and recorded zero overlaps. [Host, flags, hashes and order](environment.json) · [Test script](repeat.py)

Every SES matched SHA-256 `761edb859a2be6ebb4feb2c9aa25e20dea3a35a2d956152fe475c6d3b34f4569`. Each run routed 1,347 of 1,458 connections, with 37,011 searches and 715,031,871 expansions. Expansion counts also matched in every phase. KiCad checked the common session and found zero new DRC violations and 111 open connections. [KiCad result](drc.json)
