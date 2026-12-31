# Overnight StudyPC Slot 4 of 4 (Block D) — 29-Board Ordinary-Page Baseline and Tail Items (2026-12-31)

Exclusive-slot StudyPC measurement pass covering the full 29-board ordinary-page baseline (8 KiCad demos + 21 `bench/corpus/krt` boards) and tail items `135`, `94`, `95`, `232`, `96`, `745`, `819`, and `958` at commit `42e19c1289a8b89e789c64ddaf40f9186fc13993`.

## Telemetry & Execution Window Disclosure

- **Exclusive process slot:** Zero competing compilers, linkers, routers, probes, or KiCad processes (`forbidden_processes = []`) at all three boundary checks (`env_before`, Block 3 resume pre-check, `env_after`).
- **Honest `WmiPrvSE.exe` / `MsMpEng.exe` telemetry:** A persistent `WmiPrvSE.exe` host service (PID `26592`) consumed `~87.4%` of one logical processor (`2.844%` of 32 logical CPUs) at `env_before`, `2.945%` at Block 3 resume, and `~88.9%` of one logical processor (`2.891%` host CPU) at `env_after`. `MsMpEng.exe` measured `0.023%` / `1.304%` / `0.359%` host CPU. Because `WmiPrvSE.exe` occupied roughly one background logical core (~2.9% of the 32-thread host), interpret tight sub-3% wall deltas cautiously and rely on strict non-overlapping `[min..max]` Step M2 intervals.
- **Two-part sequential execution:** Blocks 1 and 2 completed cleanly in `03:27:37`–`04:02 UTC` (`env_before.json`, `baseline_29boards.json`, `item135_variant_portfolio.json`). Blocks 3, 4, and 5 resumed on the exact same frozen binaries (`hyperroute.exe` and `probe_slot4.exe` SHA-256 verified) after a 5 s settle + discarded `ecc83-pp` warm-up in `05:31:30`–`06:10:47 UTC`, followed immediately by `env_after.json` before any post-timing KiCad `10.0.9` DRC runs.
- **KiCad `10.0.9` DRC gate (`KR_NO_SWIG=0`):** Verified `48` unique routed sessions across Blocks 1–4. Blocks 1, 2, and 3 achieved **`0` new KiCad `10.0.9` DRC violations** on every single board and arm (29/29 baseline boards, 14/14 Item 135 arms, 18/18 Item 94/95 arms). In Block 4 (Item 232 Antmicro large boards), 5 of 6 boards achieved **`0` new DRC violations**; `polarfire-som` reported **`199` `drill_out_of_range` violations** (all `199` are router-placed through-vias with `0.1000 mm` drill vs `polarfire-som`'s `0.1500 mm` board setup minimum hole floor; `0` clearance, shorting, or copper-spacing errors).

## Machine and Run Controls

| Setting | Observed value |
| --- | --- |
| Host | StudyPC, Windows 11 Pro (x86-64) |
| CPU | AMD Ryzen 9 9950X3D2 (16 cores, 32 logical processors) |
| Physical memory | `134,877,642,752` bytes (`125.61` GiB) |
| GPU / Vulkan | AMD Radeon RX 9070 XT, 26.30.02 (LLPC), conformance `1.4.3.3` |
| Commit | `42e19c1289a8b89e789c64ddaf40f9186fc13993` |
| Frozen `hyperroute.exe` SHA-256 | `1e5ccb750224ec6998d6fedf2110705790736a139c6717e61302252081aa9026` |
| Frozen `probe_slot4.exe` SHA-256 | `eb0a0d144b19ec9f17357d7ad98f2530eac118432804399110b3d4b4035e3be6` |
| KiCad | `kicad-cli` `10.0.9`, bundled `pcbnew` `10.0.9` (`KR_NO_SWIG=0`, all 35 DSNs verified `(host_version "10.0.9")`) |
| Power plan & AC | High performance (`8c5e7fda-e8bf-4a96-9a85-a6e23a8c635c`), AC power, `STANDBYIDLE = 0`, `HIBERNATEIDLE = 0` at all boundaries |
| Sleep guard | `SetThreadExecutionState` with `ES_CONTINUOUS` and `ES_SYSTEM_REQUIRED` held throughout timed runs, released on exit |
| Page mode | Ordinary pages (`large_pages.status == "off"`) across every run |
| Protocol | Strictly sequential (1 process at a time); discarded warm-up before timed rounds; alternating `AB/BA` or rotating `ABC/BCA/CAB`; touching/overlapping `[min..max]` ranges labelled **not resolved** |

### Environment Boundary Snapshots

| Boundary | UTC | Uptime (h) | Commit / Phys | Power checks | `WmiPrvSE` host % | `MsMpEng` host % | Forbidden procs |
| --- | --- | ---: | ---: | --- | ---: | ---: | --- |
| [env_before.json](env_before.json) | `2026-12-31T03:27:37Z` | 44.06 | 37.52% | all true | 2.844% | 0.023% | none |
| Block 3 resume pre-check | `2026-12-31T05:31:30Z` | 46.13 | 39.17% | all true | 2.945% | 1.304% | none |
| [env_after.json](env_after.json) | `2026-12-31T06:10:47Z` | 46.78 | 44.19% | all true | 2.891% | 0.359% | none |

## Block 1 — Full 29-Board Ordinary-Page Baseline (`baseline_29boards.json`)

Source: [baseline_29boards.json](baseline_29boards.json). Single sequential default-settings pass (after discarded `ecc83-pp` + `kit-dev-coldfire-xilinx_5213` warm-up) compared against StudyPC historical records `pc/0038` (`7684f17`, 2026-12-26) for the 8 KiCad demos and `krt-boards/0032` (`7684f17`, 2026-12-26) for the 21 KRT boards. Because Block 1 is `n=1` per board, wall-time deltas vs historical records are descriptive (not interleaved M2 A/B intervals).

### Suite Totals vs `pc/0038` & `krt-boards/0032`

| Suite | Boards | Routed / Conns | Δ Routed | Vias | Δ Vias | Expansions | Δ Expansions | Wall s | Ref s | Wall Ratio (Ref/Now) | Max RSS MiB | New DRC |
| --- | ---: | ---: | ---: | ---: | ---: | ---: | ---: | ---: | ---: | ---: | ---: | ---: |
| 8 KiCad demos (vs `pc/0038`) | 8 | 2,805/2,835 | 0 | 1,465 | 0 | 1,305,287,321 | 0 | 156.08 | 176.83 | 1.13x | 4380.5 | 0 |
| 21 KRT boards (vs `krt/0032`) | 21 | 3,924/4,688 | 0 | 1,680 | 0 | 3,702,123,501 | +7,115,908 | 309.63 | 326.56 | 1.05x | 8514.0 | 0 |
| **All 29 boards** | **29** | **6,729/7,523** | **0** | **3,145** | **0** | **5,007,410,822** | **+7,115,908** | **465.71** | **503.39** | **1.08x** | **8514.0** | **0** |

### Per-Board Results (All 29 Boards)

| Suite | Board | Wall s | Ref s | Routed / Conns | Vias | Expansions | Δ Exp vs Ref | Peak RSS MiB | New DRC | `.ses` Body SHA-256 |
| --- | --- | ---: | ---: | ---: | ---: | ---: | ---: | ---: | ---: | --- |
| demo | `ecc83-pp` | 0.055 | 0.05 | 20/20 | 0 | 51,955 | 0 | 53.0 | 0 | `28c58a7798af` |
| demo | `interf_u` | 4.065 | 4.91 | 198/200 | 86 | 32,889,047 | 0 | 1172.1 | 0 | `9ae30701839f` |
| demo | `pic_programmer` | 1.315 | 1.02 | 125/125 | 4 | 3,247,439 | 0 | 970.8 | 0 | `b4fea602ad4c` |
| demo | `StickHub` | 2.298 | 1.70 | 222/226 | 50 | 8,840,897 | 0 | 298.6 | 0 | `21c1e14c26b5` |
| demo | `multichannel_mixer-unrouted` | 0.897 | 0.77 | 160/160 | 38 | 4,342,918 | 0 | 1767.9 | 0 | `84e4dd016765` |
| demo | `complex_hierarchy` | 0.515 | 0.43 | 112/112 | 1 | 1,029,658 | 0 | 529.6 | 0 | `bd3ddcb36c52` |
| demo | `kit-dev-coldfire-xilinx_5213` | 39.216 | 42.23 | 534/534 | 359 | 251,654,514 | 0 | 2579.0 | 0 | `09fc2256cb7e` |
| demo | `video` | 107.716 | 125.72 | 1434/1458 | 927 | 1,003,230,893 | 0 | 4380.5 | 0 | `433ebe3e426f` |
| krt | `cap_chain` | 0.039 | 0.02 | 4/4 | 0 | 3,252 | 0 | 39.2 | 0 | `3b2ee8266239` |
| krt | `esp_prog` | 0.236 | 0.21 | 45/46 | 14 | 882,569 | 0 | 77.4 | 0 | `2c11fae7df45` |
| krt | `fb_t2q_fresh` | 23.315 | 22.73 | 115/139 | 124 | 155,665,937 | 0 | 1519.8 | 0 | `50b42b2b650e` |
| krt | `fb_t2q_human` | 17.933 | 20.68 | 118/139 | 115 | 127,439,869 | 0 | 1484.8 | 0 | `09bca96a0134` |
| krt | `fb_t2q_pairs` | 22.280 | 21.85 | 115/139 | 124 | 155,665,937 | 0 | 1523.6 | 0 | `d594e235f9ce` |
| krt | `fb_t2q_pairs2` | 13.632 | 13.79 | 118/139 | 103 | 117,590,150 | 0 | 1412.0 | 0 | `c3373db51728` |
| krt | `flat_hierarchy` | 2.373 | 2.00 | 127/127 | 2 | 5,283,367 | 0 | 455.7 | 0 | `f483a65e0e88` |
| krt | `glasgow_revC` | 33.648 | 34.68 | 739/811 | 266 | 233,218,779 | +4,201,156 | 2270.6 | 0 | `72c83c732e77` |
| krt | `haasoscope_pro_max_test` | 137.289 | 142.76 | 336/544 | 173 | 2,046,280,318 | +2,301,995 | 8514.0 | 0 | `d94bdfbda328` |
| krt | `lvds_converter_dualclk` | 0.294 | 0.29 | 54/54 | 17 | 1,547,820 | 0 | 160.4 | 0 | `f6c311e1dd9f` |
| krt | `orangecrab_ext_pll` | 20.532 | 22.96 | 542/735 | 124 | 220,780,953 | +612,757 | 1337.5 | 0 | `41451ec19dbe` |
| krt | `qfn_csi_underpad_diff` | 0.265 | 0.28 | 4/4 | 3 | 1,511,886 | 0 | 73.9 | 0 | `66705ca32333` |
| krt | `qfn_diffpair_escape` | 0.039 | 0.02 | 1/1 | 0 | 4 | 0 | 31.5 | 0 | `7bca7e9a0824` |
| krt | `qfn_interior_pads` | 0.040 | 0.03 | 3/3 | 0 | 38 | 0 | 33.1 | 0 | `7cd804912c96` |
| krt | `qfn_underpad_coupling` | 0.034 | 0.02 | 0/0 | 0 | 0 | 0 | 30.8 | 0 | `08dffa8469ff` |
| krt | `rp2350_fpga_eensy_prePlane` | 8.358 | 9.02 | 179/227 | 79 | 98,788,999 | 0 | 618.9 | 0 | `004e23badb5b` |
| krt | `sonde_u` | 0.485 | 0.30 | 66/66 | 3 | 1,221,785 | 0 | 447.0 | 0 | `0e459fa284f0` |
| krt | `splitflap_driver` | 1.775 | 1.66 | 201/201 | 96 | 9,764,432 | 0 | 1306.1 | 0 | `7d092399065b` |
| krt | `tigard` | 2.004 | 1.60 | 290/290 | 108 | 16,395,620 | 0 | 735.5 | 0 | `080086d8f5c9` |
| krt | `ulx3s` | 23.998 | 30.61 | 689/827 | 256 | 502,891,487 | 0 | 2902.0 | 0 | `fca1add75693` |
| krt | `watchy` | 1.058 | 1.05 | 178/192 | 73 | 7,190,299 | 0 | 542.7 | 0 | `e78f27b7cd79` |

All 8 KiCad demos matched `pc/0038` bit-for-bit on routed count, vias, and expansions (`+0` on every board). Across the 21 KRT boards, routed counts (`3,924/4,688`) and vias (`1,680`) matched `krt-boards/0032` on all 21 boards, with modest expansion deltas on 3 boards (`glasgow_revC` `+4,201,156`, `haasoscope_pro_max_test` `+2,301,995`, `orangecrab_ext_pll` `+612,757`; `+0.19%` total KRT expansions) and `0` new KiCad `10.0.9` DRC violations everywhere.

## Block 2 — Item 135 (`--variant-portfolio`) M2 Screen (`item135_variant_portfolio.json`)

Source: [item135_variant_portfolio.json](item135_variant_portfolio.json). 1 discarded warm-up per arm + 3 interleaved rounds (`AB / BA / AB`) across 7 KiCad demos (ordinary pages). `Ratio` is `VP / Default` wall-time median; `Verdict` follows strict non-overlapping `[min..max]` intervals.

| Board | Default min / med / max (ms) | Def Spr | VP min / med / max (ms) | VP Spr | VP / Def | Verdict | Def Routed (Vias) | VP Routed (Vias) | Δ Routed / Δ Vias | Repeat 3/3 | New DRC (Def/VP) | VP `.ses` SHA-256 |
| --- | --- | ---: | --- | ---: | ---: | --- | --- | --- | --- | --- | --- | --- |
| `ecc83-pp` | 47.0 / 51.2 / 51.2 | 8.21% | 162.0 / 164.0 / 193.5 | 19.23% | 3.21x | resolved slower | 20/20 (0) | 20/20 (0) | 0 / 0 | 3/3 & 3/3 | 0/0 | `28c58a7798af` |
| `pic_programmer` | 1311.0 / 1348.8 / 1349.3 | 2.84% | 9171.0 / 9186.4 / 9561.6 | 4.25% | 6.81x | resolved slower | 125/125 (4) | 125/125 (1) | 0 / -3 | 3/3 & 3/3 | 0/0 | `ab1e8bfa3148` |
| `StickHub` | 2304.7 / 2374.8 / 2394.4 | 3.78% | 13753.5 / 13833.0 / 14038.6 | 2.06% | 5.82x | resolved slower | 222/226 (50) | 222/226 (50) | 0 / 0 | 3/3 & 3/3 | 0/0 | `21c1e14c26b5` |
| `complex_hierarchy` | 509.5 / 517.3 / 520.1 | 2.05% | 3268.4 / 3272.3 / 3282.4 | 0.43% | 6.33x | resolved slower | 112/112 (1) | 112/112 (0) | 0 / -1 | 3/3 & 3/3 | 0/0 | `ee92de39592e` |
| `multichannel_mixer-unrouted` | 897.9 / 942.7 / 953.1 | 5.86% | 5467.0 / 5510.5 / 5639.8 | 3.14% | 5.85x | resolved slower | 160/160 (38) | 160/160 (34) | 0 / -4 | 3/3 & 3/3 | 0/0 | `63a334eb3446` |
| `interf_u` | 3971.3 / 4131.5 / 4383.0 | 9.96% | 33357.8 / 33524.3 / 34259.8 | 2.69% | 8.11x | resolved slower | 198/200 (86) | 198/200 (86) | 0 / 0 | 3/3 & 3/3 | 0/0 | `9ae30701839f` |
| `kit-dev-coldfire-xilinx_5213` | 38920.2 / 39714.5 / 39920.1 | 2.52% | 282693.3 / 283454.1 / 286276.1 | 1.26% | 7.14x | resolved slower | 534/534 (359) | 534/534 (359) | 0 / 0 | 3/3 & 3/3 | 0/0 | `09fc2256cb7e` |

**Takeaway:** `--variant-portfolio` is strictly `resolved slower` (`3.21x` to `8.11x` wall time, consistent with running multiple portfolio variants) with `3/3` SHA-256 repeatability and `0` new DRC violations on all 7 demos. On already-100%-routed demos it trimmed vias on `pic_programmer` (`4 -> 1`, `-3` vias), `complex_hierarchy` (`1 -> 0`, `-1` via), and `multichannel_mixer-unrouted` (`38 -> 34`, `-4` vias), with `+0` net routed connections on the 7 tested demos.

## Block 3 — Item 94 (`--post-smooth-recovery`) & Item 95 (`--wide-batch` / Sharded Coarse Heuristic) (`items_94_95_recovery_coarse.json`)

Source: [items_94_95_recovery_coarse.json](items_94_95_recovery_coarse.json). 1 discarded warm-up per arm + 3 rotating rounds (`ABC / BCA / CAB`) across 6 boards (`StickHub`, `interf_u`, `kit-dev-coldfire-xilinx_5213`, `glasgow_revC`, `orangecrab_ext_pll`, `ulx3s`). Note: `--parallel-coarse-heur` is not exposed as a CLI flag on `hyperroute.exe` at `42e19c128`; Item 95's sharded `B=4` coarse heuristic (`kr::detail::build_coarse_heuristic_sharded` / `SharedCoarseHeuristicTable`) is benchmarked directly via `probe_slot4.exe` below alongside the CLI `--wide-batch` (default) vs `--no-wide-batch` screen.

### Item 94: `--post-smooth-recovery` vs Default (`--wide-batch`)

| Board | Default min / med / max (ms) | Def Spr | PSR min / med / max (ms) | PSR Spr | PSR / Def | Verdict | Def Routed (Vias) | PSR Routed (Vias) | Δ Routed / Δ Vias | Repeat 3/3 | New DRC | PSR `.ses` SHA-256 |
| --- | --- | ---: | --- | ---: | ---: | --- | --- | --- | --- | --- | --- | --- |
| `StickHub` | 1912.7 / 1977.1 / 1990.4 | 3.93% | 2118.6 / 2121.7 / 2132.9 | 0.67% | 1.07x | resolved slower | 222/226 (50) | 223/226 (50) | +1 / 0 | 3/3 & 3/3 | 0/0 | `974717f7510d` |
| `interf_u` | 3104.5 / 3146.9 / 3217.4 | 3.59% | 3193.7 / 3281.5 / 3284.7 | 2.77% | 1.04x | not resolved | 198/200 (86) | 198/200 (86) | 0 / 0 | 3/3 & 3/3 | 0/0 | `9ae30701839f` |
| `kit-dev-coldfire-xilinx_5213` | 28679.9 / 28802.9 / 39696.7 | 38.25% | 28566.3 / 28779.3 / 40005.6 | 39.75% | 1.00x | not resolved | 534/534 (359) | 534/534 (359) | 0 / 0 | 3/3 & 3/3 | 0/0 | `09fc2256cb7e` |
| `glasgow_revC` | 25937.1 / 26304.3 / 27584.2 | 6.26% | 27693.2 / 28595.7 / 29974.6 | 7.98% | 1.09x | resolved slower | 739/811 (266) | 743/811 (267) | +4 / +1 | 3/3 & 3/3 | 0/0 | `e918be20ad9b` |
| `orangecrab_ext_pll` | 17611.5 / 17819.4 / 18578.6 | 5.43% | 19600.0 / 19979.6 / 20090.9 | 2.46% | 1.12x | resolved slower | 542/735 (124) | 550/735 (124) | +8 / 0 | 3/3 & 3/3 | 0/0 | `33fcd6ce1864` |
| `ulx3s` | 20773.9 / 20781.1 / 24917.2 | 19.94% | 22028.3 / 22469.4 / 27766.4 | 25.54% | 1.08x | not resolved | 689/827 (256) | 690/827 (258) | +1 / +2 | 3/3 & 3/3 | 0/0 | `10543866393c` |

**Item 94 takeaway:** `--post-smooth-recovery` recovers additional routed connections on 4 of the 5 partial boards (`orangecrab_ext_pll` `+8`, `glasgow_revC` `+4`, `StickHub` `+1`, `ulx3s` `+1`; total `+14` connections across the 6 boards) at modest wall overhead (`1.00x`–`1.12x`; `resolved slower` on `StickHub`, `glasgow_revC`, `orangecrab_ext_pll`, `not resolved` on `interf_u`, `coldfire`, `ulx3s`), with `3/3` SHA-256 repeatability and **`0` new DRC violations**.

### Item 95A (CLI): Default `--wide-batch` vs `--no-wide-batch`

| Board | `--no-wide-batch` min / med / max (ms) | NWB Spr | Default `--wide-batch` min / med / max (ms) | WB Spr | Speedup (NWB / WB) | Verdict | NWB Routed (Vias) | WB Routed (Vias) | Δ Routed (WB−NWB) | New DRC | NWB `.ses` SHA-256 |
| --- | --- | ---: | --- | ---: | ---: | --- | --- | --- | ---: | --- | --- |
| `StickHub` | 1716.1 / 1717.8 / 1718.6 | 0.15% | 1912.7 / 1977.1 / 1990.4 | 3.93% | 0.87x | resolved slower | 223/226 (44) | 222/226 (50) | -1 | 0/0 | `7bb939b689c4` |
| `interf_u` | 5591.1 / 5664.9 / 5756.1 | 2.91% | 3104.5 / 3146.9 / 3217.4 | 3.59% | 1.80x | resolved faster | 197/200 (68) | 198/200 (86) | +1 | 0/0 | `62b662c3865d` |
| `kit-dev-coldfire-xilinx_5213` | 41338.3 / 41711.1 / 49326.1 | 19.15% | 28679.9 / 28802.9 / 39696.7 | 38.25% | 1.45x | resolved faster | 534/534 (368) | 534/534 (359) | 0 | 0/0 | `b6f96dc17332` |
| `glasgow_revC` | 49296.1 / 49608.5 / 49758.0 | 0.93% | 25937.1 / 26304.3 / 27584.2 | 6.26% | 1.89x | resolved faster | 746/811 (287) | 739/811 (266) | -7 | 0/0 | `4d1a2913354d` |
| `orangecrab_ext_pll` | 30079.3 / 30662.8 / 30811.8 | 2.39% | 17611.5 / 17819.4 / 18578.6 | 5.43% | 1.72x | resolved faster | 547/735 (143) | 542/735 (124) | -5 | 0/0 | `3861f461b1dc` |
| `ulx3s` | 86092.0 / 91872.5 / 92523.7 | 7.00% | 20773.9 / 20781.1 / 24917.2 | 19.94% | 4.42x | resolved faster | 703/827 (264) | 689/827 (256) | -14 | 0/0 | `0f5e6886c82b` |

**Item 95A takeaway:** Default `--wide-batch` is `resolved faster` on 5 of 6 boards: `4.42x` on `ulx3s` (`20.8 s` vs `91.9 s`), `1.89x` on `glasgow_revC`, `1.80x` on `interf_u`, `1.72x` on `orangecrab_ext_pll`, and `1.45x` on `coldfire`, while `StickHub` (small board, ~2 s) is `0.87x` `resolved slower`. `--no-wide-batch` routes slightly more connections on some congested KRT boards (`ulx3s` `+14`, `glasgow_revC` `+7`, `orangecrab_ext_pll` `+5`), at `1.72x`–`4.42x` wall cost. All arms have `0` new DRC violations.

### Item 95B (C++ Kernel): `build_coarse_heuristic_sharded` (`1` vs `4` vs `8` Shards, 1w + 5r Rotating)

| Grid | Shared Table Bytes | 1-Shard min / med / max (ms) | 4-Shard min / med / max (ms) | 4 vs 1 | 8-Shard min / med / max (ms) | 8 vs 1 | Peak RSS MiB | 15/15 Bit-Identical | SHA-256 |
| --- | ---: | --- | --- | --- | --- | --- | ---: | --- | --- |
| `video_s14_6114x2107x4` | 12,892,576 | 608.49 / 660.94 / 755.43 (22.2%) | 407.03 / 447.45 / 640.34 (52.1%) | 1.48x (not resolved) | 420.05 / 427.28 / 456.10 (8.4%) | 1.55x (resolved faster) | 65.6 | True | `772ec4bab9f1` |
| `video_s14_6528x2256x4` | 14,727,216 | 609.01 / 674.40 / 705.26 (14.3%) | 357.24 / 392.57 / 429.46 (18.4%) | 1.72x (resolved faster) | 364.58 / 379.80 / 394.36 (7.8%) | 1.78x (resolved faster) | 73.3 | True | `ee5b425380b1` |

## Block 4 — Item 232: 6 Large Antmicro Boards (`item232_large_boards.json`)

Source: [item232_large_boards.json](item232_large_boards.json). All 6 hydrated Antmicro large boards (`bench/corpus/large`) routed sequentially under ordinary pages with `--threads 16 --time-limit-s 60` and scored with KiCad `10.0.9` (`KR_NO_SWIG=0`).

| Board | Source MiB | Wall s | Stopped Early | KiCad Routed / Conns (%) | Vias | Expansions | Peak RSS MiB | New DRC | `.ses` Body SHA-256 |
| --- | ---: | ---: | --- | ---: | ---: | ---: | ---: | ---: | --- |
| `jetson-agx-thor-baseboard` | 85.0 | 67.55 | True | 2,696/3,462 (77.9%) | 1,187 | 656,005,971 | 6262.3 | 0 | `a1327be87373` |
| `k410t-devboard` | 84.4 | 66.69 | True | 2,291/3,231 (70.9%) | 803 | 1,115,915,290 | 4980.4 | 0 | `0e7c00529494` |
| `lpddr4-test-board` | 46.1 | 54.46 | False | 1,328/1,331 (99.8%) | 402 | 315,144,184 | 3931.0 | 0 | `fb2d61090789` |
| `polarfire-som` | 43.0 | 62.94 | True | 1,523/1,667 (91.4%) | 995 | 910,784,995 | 4122.8 | 199 | `2e57a7b210eb` |
| `data-center-rdimm-ddr4-tester` | 63.5 | 63.98 | True | 1,624/2,209 (73.5%) | 679 | 1,051,011,096 | 4651.9 | 0 | `6bd1eac00660` |
| `data-center-rdimm-ddr5-tester` | 72.8 | 64.77 | True | 2,134/2,544 (83.9%) | 1,014 | 943,086,703 | 4262.2 | 0 | `0704fecca4af` |
| **Total (6 boards)** | — | **380.39** | — | **11,596/14,444 (80.3%)** | **5,080** | **4,991,948,239** | **6262.3** | **199** | — |

**Block 4 findings:** All 6 large boards hydrated, routed, and stayed comfortably within 128 GB StudyPC memory (peak RSS `6262.3` MiB on `jetson-agx-thor-baseboard`). `lpddr4-test-board` finished `1,328/1,331` (`99.8%`) in `54.46 s` without hitting the 60 s time limit, and 5 of 6 boards had **`0` new KiCad `10.0.9` DRC violations**. **`polarfire-som` DRC finding:** All `199` new violations on `polarfire-som` are `drill_out_of_range` (`Hole size out of range (board setup constraints min hole 0.1500 mm; actual 0.1000 mm)` on router-placed through-vias); there are `0` clearance, shorting, or track-width violations. The router's via-drill floor should respect the board setup `min_hole` constraint on HDI boards like `polarfire-som`.

## Block 5 — Items 96, 745, 819, and 958 C++ Latency & Scaling (`items_96_745_819_958.json`)

Source: [items_96_745_819_958.json](items_96_745_819_958.json). Every case used `probe_slot4.exe` under ordinary pages with 1 discarded warm-up + 5 interleaved rounds (`AB/BA/AB/BA/AB` or rotating 3-arm).

### Item 96A — Serial Thermal (`501x503`) & DC (`501x501`) Multigrid (Geometric vs Aggregation)

| Solver Kind | Cells | Geometric min / med / max (ms) | Geo Spr | Aggregation min / med / max (ms) | Agg Spr | Geo / Agg | Verdict | PCG Iters (Geo/Agg) | 5/5 Repeat | Geo / Agg SHA-256 |
| --- | ---: | --- | ---: | --- | ---: | ---: | --- | --- | --- | --- |
| `thermal` | 252,003 | 420.90 / 437.15 / 485.92 | 14.87% | 576.57 / 600.55 / 637.29 | 10.11% | 0.73x | resolved slower | 40/35 | 5/5 & 5/5 | `1181f01b` / `9e529602` |
| `dc` | 251,001 | 1143.88 / 1162.09 / 1187.16 | 3.72% | 1366.07 / 1446.14 / 1596.06 | 15.90% | 0.80x | resolved slower | 125/112 | 5/5 & 5/5 | `7e08930d` / `6262ac75` |

### Item 96B — Thermal Placement Superposition Thread Scaling (`2,000` Parts, `400` Sources, `20` Iters)

| Threads | Min ms | Median ms | Max ms | Spread | Speedup vs 1t | Verdict vs 1t | Peak RSS MiB | 15/15 Bit-Identical | SHA-256 |
| ---: | ---: | ---: | ---: | ---: | ---: | --- | ---: | --- | --- |
| 1t | 7335.46 | 7413.96 | 8415.37 | 14.57% | 1.00x | baseline | 24.5 | True | `5ef80dd8b2c7` |
| 4t | 2364.36 | 2392.02 | 2414.65 | 2.10% | 3.10x | resolved faster | 24.5 | True | `5ef80dd8b2c7` |
| 16t | 730.30 | 737.49 | 743.38 | 1.77% | 10.05x | resolved faster | 24.6 | True | `5ef80dd8b2c7` |

### Item 96C — Analytical Global Placer + Legalizer Scaling (`500`, `1,000`, `2,000` Parts)

| Parts | Default min / med / max (ms) | Def Spr | Fast-Legalize min / med / max (ms) | Fast Spr | Speedup (Def/Fast) | Verdict | All Legal | Poses Identical | 5/5 Repeat | SHA-256 |
| ---: | --- | ---: | --- | ---: | ---: | --- | --- | --- | --- | --- |
| 500 | 7.68 / 9.39 / 10.00 | 24.64% | 6.91 / 9.70 / 11.24 | 44.63% | 0.97x | not resolved | yes | True | 5/5 & 5/5 | `275e2b94cdf1` |
| 1,000 | 20.35 / 20.92 / 24.58 | 20.20% | 16.09 / 21.86 / 25.32 | 42.22% | 0.96x | not resolved | yes | True | 5/5 & 5/5 | `bc7e47082239` |
| 2,000 | 56.47 / 68.41 / 71.12 | 21.40% | 40.91 / 42.05 / 53.08 | 28.96% | 1.63x | resolved faster | yes | True | 5/5 & 5/5 | `1b23bdde82fe` |

### Item 745 — Dense 10-Layer Shove & Live Rule Latency (`sequential` vs `burst`, 1w + 5r)

| Dispatch | Replay min / med / max (ms) | Spread | Peak RSS MiB | Violations | Stale Frames | Parity Fails | 5/5 Repeat | Cross-Dispatch SHA Match | SHA-256 |
| --- | --- | ---: | ---: | ---: | ---: | ---: | --- | --- | --- |
| `sequential` | 5866.4 / 6730.6 / 7940.8 | 30.82% | 69.7 | 0 | 0 | 0 | True | True | `339b7d800e99` |
| `burst` | 6677.3 / 7155.3 / 7362.7 | 9.58% | 69.7 | 0 | 0 | 0 | True | True | `339b7d800e99` |

Burst vs sequential replay wall ratio: `0.94x` (`not resolved`, `+6.31%` overhead). Per-gesture total latency (median / p95 / max ms):

| Gesture | Outcome | Sequential med / p95 / max (ms) | Burst med / p95 / max (ms) |
| --- | --- | ---: | ---: |
| `Single` | `Applied` | 754.249 / 890.687 / 908.250 | 650.765 / 802.462 / 808.263 |
| `ViaCascade` | `Applied` | 763.404 / 848.735 / 867.258 | 1533.285 / 1709.674 / 1718.252 |
| `Pair` | `Applied` | 1085.919 / 1236.722 / 1249.075 | 2454.866 / 2716.578 / 2728.479 |
| `Blocked` | `Blocked` | 705.450 / 896.998 / 919.128 | 3352.059 / 3534.194 / 3549.978 |
| `Gloss` | `Applied` | 706.697 / 915.704 / 927.940 | 4018.515 / 4307.739 / 4349.855 |
| `Retrace` | `Applied` | 638.269 / 922.071 / 937.805 | 4833.292 / 5036.358 / 5078.724 |
| `Cancel` | `Cancelled` | 766.727 / 903.521 / 920.368 | 5656.144 / 5849.907 / 5870.865 |
| `Undo` | `Undone` | 677.855 / 881.770 / 897.890 | 6432.869 / 6628.118 / 6633.038 |

### Item 819 — Persistent Slot-0 NVMe Restore (`<= 200 ms`), GPU Arbiter & DraftVerify (1w + 5r)

| KV Size | NVMe Restore min / med / max (ms) | Spread | `<= 200 ms` (5/5) | RAM Offload / Restore med (ms) | Arbiter Yield / Re-prewarm med (ms) | DraftVerify med (ms) | Parity & SHA | 5/5 Repeat | SHA-256 |
| ---: | --- | ---: | --- | ---: | ---: | ---: | --- | --- | --- |
| 32 MiB | 123.81 / 129.68 / 144.62 | 16.04% | True | 101.81 / 106.32 | 0.908 / 132.646 | 0.0480 | True | True | `aa17351e7835` |
| 64 MiB | 235.67 / 259.32 / 266.55 | 11.91% | False | 204.03 / 196.59 | 1.697 / 259.573 | 0.0473 | True | True | `4ee972ca2f26` |

**Item 819 takeaway:** `32 MiB` Slot-0 NVMe restore passes the `<= 200 ms` budget on all 5/5 rounds (`129.68 ms` median, max `144.62 ms`); `64 MiB` sits at `259.32 ms` median (`[235.67..266.55] ms`, ~`253 MiB/s` effective restore throughput on this NVMe path, above the 200 ms bar). Arbiter yield (`0.91–1.70 ms`), DraftVerify (`0.047–0.048 ms`), parity, and `5/5` SHA-256 determinism all pass.

### Item 958 — Blast-Radius Ribbon, Privacy Lock, Session Persist & Low-VRAM Yield (1w + 5r)

| Config | Ribbon med [min..max] (ms) | Privacy med (ms) | Session Save / Recover med (ms) | Yield / Resume RAM med (ms) | Yield / Resume NVMe med (ms) | Fastpath med / max (ms) | `< 10 ms` (5/5) | 5/5 Repeat | SHA-256 |
| --- | --- | ---: | ---: | ---: | ---: | ---: | --- | --- | --- |
| `medium_256e_10k` | 1.068 [0.750..1.100] | 0.0072 | 1.703 / 2.192 | 0.849 / 125.738 | 0.754 / 128.462 | 0.0052 / 0.0070 | True | True | `9013997b735d` |
| `large_1024e_25k` | 3.494 [2.996..4.301] | 0.0078 | 2.187 / 2.248 | 0.870 / 127.452 | 0.761 / 126.478 | 0.0055 / 0.0062 | True | True | `ecdbc0786907` |

## Artifacts in This Directory

- [env_before.json](env_before.json) — pre-run StudyPC hardware, power, KiCad, Vulkan, and process CPU snapshot (`03:27:37 UTC`)
- [env_after.json](env_after.json) — post-run StudyPC snapshot captured immediately after Block 5 (`06:10:47 UTC`), prior to KiCad DRC
- [baseline_29boards.json](baseline_29boards.json) — Block 1 full 29-board ordinary-page baseline + KiCad `10.0.9` DRC + deltas vs `pc/0038` & `krt-boards/0032`
- [item135_variant_portfolio.json](item135_variant_portfolio.json) — Block 2 Item 135 7-demo AB/BA timing + KiCad `10.0.9` DRC
- [items_94_95_recovery_coarse.json](items_94_95_recovery_coarse.json) — Block 3 Item 94 & Item 95 6-board 3-arm rotating screen + C++ sharded coarse heuristic + KiCad `10.0.9` DRC
- [item232_large_boards.json](item232_large_boards.json) — Block 4 Item 232 6 hydrated Antmicro large boards + KiCad `10.0.9` DRC
- [items_96_745_819_958.json](items_96_745_819_958.json) — Block 5 Items 96, 745, 819, and 958 C++ latency & scaling M2 checks
