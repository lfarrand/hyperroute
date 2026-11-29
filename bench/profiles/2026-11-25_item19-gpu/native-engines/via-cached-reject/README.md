# Skip via destinations already rejected in the current search

In the StudyPC profile, 576 of 8,645 CPU samples reached the destination generation load in the via prefilter. Each popped node can test destinations on several other layers before calling `via_check`. Different layers at the same coordinate can already have checked the via. Its cached occupancy applies throughout that search. A static rejection, or positive occupancy during hard routing, rules out all destinations at that coordinate. The candidate tests the cache generation before consuming the value. Positive occupancy during negotiation can still be legal and continues through the original pricing path.

The audit evaluated the shortcut alongside the original destination scans, including the original `via_check` wherever a destination passed. Every predicted rejection that reached that call also failed the original via admission test. Across all three boards on the M5 Max, both the audit and optimized native Metal builds reproduced the independent scalar copper, searches, expansions and every non-time work counter in the report. All used one worker and checked native pricing. [Six sessions, logs, reports and binary identities](m5-max-checked.zip)

| Board | Expanded sites eligible for destination scan, including repeat visits | Cached static rejection | Cached hard occupancy rejection | Scans bypassed in optimized code | Of these, scans that would call via_check |
|---|---:|---:|---:|---:|---:|
| ecc83-pp | 51,736 | 829 | 0 | 829 | 0 |
| StickHub | 6,364,415 | 322,540 | 17,012 | 339,552 | 1,795 |
| video | 624,642,704 | 106,593,009 | 37,004,911 | 143,597,920 | 95,266,947 |

On video the shortcut bypasses 22.99% of eligible destination scans. It preserved all 355,590,013 uncached via checks, 715,034,267 logical expansions, 37,011 searches and 1,347/1,458 connections. The 95,266,947 avoided calls would have returned a result already cached by the original router. The reduction counts operations of different costs. A whole-route comparison measures the benefit after paying for the added generation test.

For reproduction, prepare the [via owner field source](../via-owners/README.md) on `0c39bb0`. Run `python3 instrument.py SOURCE --audit` on one copy and `python3 instrument.py SOURCE` on another. Build both in Release with the native engine and owner fields enabled. The comparison uses the original owner-field binary as control, the optimized build as candidate, and the same native pricing module on both. The Mac launched three interleaved rounds on these three boards after correctness checks.

## M5 Max whole-route timings

All 36 interleaved trials passed the independent scalar session and work checks. Both controls already used precomputed via permissions. The shortcut shortened each of the three video runs in both CPU and Metal comparisons, with separated ranges. On StickHub the CPU candidate median rose and both comparison ranges overlap. Each value is median seconds [minimum–maximum] over three rounds. The Mac was available for ordinary use. [All sessions, reports, pins and timings](m5-max-timings.zip) · [Whole-route plot](m5-max-timings.svg)

| Board | CPU control | CPU shortcut | Metal control | Metal shortcut |
|---|---:|---:|---:|---:|
| ecc83-pp | 0.014 [0.014–0.015] | 0.015 [0.014–0.015] | 0.032 [0.029–0.034] | 0.030 [0.030–0.031] |
| StickHub | 0.895 [0.866–0.905] | 0.910 [0.903–0.947] | 0.930 [0.897–0.933] | 0.921 [0.908–0.976] |
| video | 98.764 [98.238–99.215] | 97.819 [97.416–97.915] | 98.739 [98.488–98.859] | 97.435 [95.979–97.550] |

| Video arm | Static build (s) | All negotiation passes (s) |
|---|---:|---:|
| CPU control | 0.814 [0.792–0.820] | 67.645 [67.230–68.048] |
| CPU shortcut | 0.803 [0.796–0.827] | 67.293 [67.152–67.483] |
| Metal control | 0.373 [0.347–0.378] | 67.986 [67.655–68.058] |
| Metal shortcut | 0.350 [0.339–0.360] | 67.511 [66.132–67.578] |

### StudyPC comparison

[study.ps1](study.ps1) waits for the 312 remaining owner-field timings and takes the host timing lock. In a separate build directory it applies the shortcut to a copy of the StudyPC owner-field sources and reuses the pinned owner-field candidate as its control. Both arms use the same pinned HIP pricing DLL. Before the four-arm timing screen, the release candidate runs with price verification on ecc83-pp, StickHub and video against the saved scalar sessions and project rules. These are three independent checks followed by 36 interleaved timing trials.

All three Radeon verification routes and 36 timed routes matched the independent scalar sessions and work. On video the HIP median fell from 115.912 to 113.563 s (2.0%), with separated three-run ranges. The two CPU ranges on video overlapped. On StickHub the CPU shortcut took longer in every trial than the slowest control run, and the two HIP ranges overlapped. Both comparisons overlapped on ecc83-pp. This three-board screen supports testing the shortcut on the remaining boards before choosing a default. [Whole-route, static-build and negotiation ranges on each board, verification logs and all trials](studypc-timings.md)

The [remaining-board driver](remaining-study.ps1) waits for the compact-field screen to release StudyPC, then reuses the same two pinned binaries for the other 26 Radeon verification routes and 312 timed trials.

All 29 RX 9070 XT release verification routes now match the independent scalar route and its non-time work. Fresh KiCad 10.0.8 imports on the same stripped boards matched all 29 scalar imports. [Per-board connectivity, copper, DRC and raw comparisons](studypc-kicad-29.md)

All 348 timed routes across 29 boards now match the scalar sessions and non-time counters. With HIP pricing, the shortcut had a lower nonoverlapping range on video, haasoscope_pro_max_test, orangecrab_ext_pll and rp2350_fpga_eensy_prePlane, a higher range on cap_chain, and overlapping ranges on the other 24 boards. With CPU pricing, orangecrab_ext_pll and rp2350_fpga_eensy_prePlane had lower ranges, StickHub had a higher range and 26 overlapped. [Per-board whole-route, preparation and negotiation medians, full ranges and all raw trials](studypc-all-board-timings.md)
