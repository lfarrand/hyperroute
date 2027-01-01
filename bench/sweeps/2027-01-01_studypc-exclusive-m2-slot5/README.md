# StudyPC Exclusive Slot 5 (Step M1/M2) — Calibration and Items 847, 321, 984, and 402 (2027-01-01)

Exclusive StudyPC Step M1/M2 timing pass on pre-built MSVC Release binaries at Merge Train 32 Wave 9 commit `10268c88165750446c5b9781e82be553dbe8c72a`.
Blocks 0 to 4 completed cleanly between `08:48:52 UTC` and `09:01:52 UTC` with zero competing processes before and after every block (`forbidden_processes = []`).
All four measured items (`847`, `321`, `984`, and `402`) passed their exclusive StudyPC criteria and moved to `done 2027-01-01`.

At `09:02:27 UTC` (35 seconds after Block 4 ended), the pre-block boundary check before Block 5 detected an unrelated `hyperdrc` MSVC Release build and `ctest` run on StudyPC.
Per the [PC timing protocol](../../docs/BENCHMARKS.md#pc-timing-protocol), Blocks 5 and 6 (`745`, `998`, and `853`) did not run timed trials while StudyPC was shared.
Those items stay at their existing statuses (`745` `in progress`, `998` `open`, `853` `open`) for Slot 5B.

## Machine and Run Controls

| Setting | Verified value |
| --- | --- |
| Host | StudyPC, Microsoft Windows 11 Pro (`10.0.26300`, x86-64) |
| CPU | AMD Ryzen 9 9950X3D2 (16 cores, 32 logical processors) |
| Memory | 128 GB installed (`131,716,448` KB visible to Windows) |
| GPU | AMD Radeon RX 9070 XT (`0x00007550`, driver `32.0.33002.161`, ANGLE D3D11) |
| Host uptime at start | `73.42` hours (`264,155.7` s) |
| Commit | `10268c88165750446c5b9781e82be553dbe8c72a` (`merge-train-32`) |
| `hyperroute.exe` SHA-256 | `1048e3895c5b785462e0d9e61675406ddefc4564c4007edb03d5a252afc9e82b` |
| `kr_tests.exe` SHA-256 | `9043d809e0bb99ec401cf74a78247448c954145e808abe0b5db49f10c74301c3` |
| `kr_gui_tests.exe` SHA-256 | `c709f1dc5f31c9005aae73e1680193f159c264c9b971750642ec8e202199ca80` |
| KiCad | `kicad-cli` `10.0.9`, bundled `pcbnew` `10.0.9` (`KR_NO_SWIG=0`) |
| Power plan and AC | High performance (`8c5e7fda-e8bf-4a96-9a85-a6e23a8c635c`), AC power, `STANDBYIDLE = 0`, `HIBERNATEIDLE = 0` |
| Sleep guard | `SetThreadExecutionState(ES_CONTINUOUS | ES_SYSTEM_REQUIRED)` held during every timed block |
| Page mode | Ordinary pages only (`--large-pages` omitted in every run) |
| Execution order | One process at a time; zero compilation during Blocks 0 to 4; discarded warm-up before every timed block |

### Exclusive Boundary Telemetry (Blocks 0 to 4)

| Block | Window (UTC) | Power / sleep checks | Forbidden processes before / after | Other CPU before / after | Valid exclusive |
| --- | --- | --- | --- | ---: | --- |
| Block 0a (`interf_u`) | `08:49:01`–`08:49:27` | High performance, `0 / 0` | `[]` / `[]` | `2.93%` / `1.11%` | Yes |
| Block 0b (`coldfire`) | `08:50:05`–`08:52:49` | High performance, `0 / 0` | `[]` / `[]` | `0.78%` / `1.11%` | Yes |
| Block 1 (`847`) | `08:53:25`–`08:53:35` | High performance, `0 / 0` | `[]` / `[]` | `1.40%` / `1.50%` | Yes |
| Block 2 (`321`) | `08:54:37`–`08:55:10` | High performance, `0 / 0` | `[]` / `[]` | `1.04%` / `1.14%` | Yes |
| Block 3 (`984`) | `08:55:25`–`08:55:32` | High performance, `0 / 0` | `[]` / `[]` | `3.94%` / `1.69%` | Yes |
| Block 4 (`402`) | `08:58:02`–`09:01:52` | High performance, `0 / 0` | `[]` / `[]` | `1.79%` / `1.33%` | Yes |
| Block 5 pre-check | `09:02:27` | High performance, `0 / 0` | Competing `hyperdrc` `cmake`/`MSBuild`/`cl`/`ctest` | — | Halted cleanly |

## Block 0 — Host Calibration (`block0_calibration.json`)

Source: [env_before.json](env_before.json) and [block0_calibration.json](block0_calibration.json).
`python tools/bench.py --check-env` with KiCad `10.0.9` bundled Python passed (`rc = 0`, `exclusive=yes`, `pcbnew_version=10.0.9`).

| Calibration board | Rounds (after 1 warm-up) | Min (s) | Median (s) | Max (s) | Spread | Expansions | Session SHA-256 (identical) |
| --- | ---: | ---: | ---: | ---: | ---: | ---: | --- |
| `interf_u` | 5 | 3.982 | 4.257 | 4.276 | 6.91% | 32,889,047 | `e1d82c435c762a62` (5/5) |
| `kit-dev-coldfire-xilinx_5213` | 3 | 38.881 | 39.212 | 39.266 | **0.98%** | 251,654,514 | `dd8dfaaf8f52caec` (3/3) |

`kit-dev-coldfire-xilinx_5213` confirmed `0.98%` ordinary-page spread (`<= 5%` limit), exact session repeatability, and `251,654,514` expansions matching `pc/0038` and Slot 4.

## Block 1 — P0 Item 847: `--audit-cuts` on All 8 KiCad 10.0.9 Demos (`block1_item847_audit_cuts.json`)

Source: [block1_item847_audit_cuts.json](block1_item847_audit_cuts.json) and [block1_item847_audit_cuts.csv](block1_item847_audit_cuts.csv).
Method: `hyperroute.exe --audit-cuts --pcb-in <board>` with `1` discarded warm-up and `5` timed ordinary-page runs per board, plus separate `--threads 1` and `--threads 4` byte-parity checks.

| Board | Core demo | Status | Overfull | No-room vias | Min (ms) | Median (ms) | Max (ms) | Spread | `< 1,000 ms` | `1t == 4t == def` | Report SHA-256 |
| --- | --- | --- | ---: | ---: | ---: | ---: | ---: | ---: | --- | --- | --- |
| `ecc83-pp` | Yes | `ok` | 0 | 0 | 18.52 | 19.94 | 20.53 | 10.07% | Yes (5/5) | Yes | `143efa5417a7` |
| `interf_u` | Yes | `ok` | 0 | 0 | 34.79 | 37.42 | 40.42 | 15.03% | Yes (5/5) | Yes | `5b8f762ac8ff` |
| `pic_programmer` | Yes | `ok` | 0 | 0 | 30.55 | 37.92 | 38.93 | 22.10% | Yes (5/5) | Yes | `11cf3701f177` |
| `complex_hierarchy` | Yes | `ok` | 0 | 0 | 35.87 | 41.40 | 45.48 | 23.23% | Yes (5/5) | Yes | `c669025641e9` |
| `multichannel_mixer-unrouted` | Yes | `ok` | 0 | 0 | 62.09 | 67.57 | 81.02 | 28.01% | Yes (5/5) | Yes | `dae5da1e29a5` |
| `kit-dev-coldfire-xilinx_5213` | Yes | `ok` | 0 | 0 | 127.81 | 128.47 | 140.03 | 9.51% | Yes (5/5) | Yes | `b2b175a94018` |
| `StickHub` | Yes | `ok` | 0 | 0 | 138.11 | 148.00 | 155.08 | 11.47% | Yes (5/5) | Yes | `88a34144afa6` |
| `video` | Yes | `ok` | 0 | 0 | 320.03 | **344.53** | **354.28** | 9.94% | Yes (5/5) | Yes | `c193f9c2d2b1` |
| `multichannel_mixer` (routed) | Extra | `ok` | 0 | 0 | 76.66 | 77.54 | 87.97 | 14.59% | Yes (5/5) | Yes | `f61dbfc3b040` |

**Verdict (Item 847 — PASS -> `done 2027-01-01`):** Every KiCad `10.0.9` demo returned `status="ok"`, `0` overfull cuts, `0` no-room vias, exact `1t == 4t == default` report equality, and `< 1.000 s` across all timed rounds (slowest demo `video`: `344.53 ms` median, `354.28 ms` max).

## Block 2 — Item 321: `tools/visual_report.py` Before vs After on `video.kicad_pcb` (`block2_item321_visual_report_video.json`)

Source: [block2_item321_visual_report_video.json](block2_item321_visual_report_video.json) and [block2_item321_visual_report_video.csv](block2_item321_visual_report_video.csv).
Method: Confirmed `video.kicad_pcb` (`5,979,548` bytes; next largest `kit-dev-coldfire-xilinx_5213` at `2,813,171` bytes) is the largest of the 29 benchmark boards.
Ran `1` discarded warm-up and `5` interleaved `AB/BA` rounds comparing pre-321 (`51c0b99a5~1:tools/visual_report.py`) against post-321 (`HEAD:tools/visual_report.py`) with a single-segment width change (`0.2 -> 0.25 mm` on `Net-(BUS1-TDI)`).

| Measurement scope | Pre-321 min / med / max (s) | Pre spread | Post-321 min / med / max (s) | Post spread | Delta med (s) | Ratio (Post / Pre) | Verdict | Byte-identical (5/5) |
| --- | --- | ---: | --- | ---: | ---: | ---: | --- | --- |
| End-to-end CLI (`--before` + `--pcb` -> HTML + JSON) | `1.2986 / 1.3289 / 1.4225` | 9.33% | `2.3740 / 2.4896 / 2.5454` | 6.88% | `+1.1607` | `1.87x` | resolved slower | Yes (`5/5` HTML & JSON) |
| Isolated `compute_board_diff` (parsed boards in memory) | `0.0261 / 0.0363 / 0.0435` | 47.86% | `0.6100 / 0.7615 / 0.7712` | 21.17% | `+0.7251` | `20.99x` | resolved slower | Yes |

Post-321 HTML SHA-256 (`5/5`): `f4c4a073c6e9830aa6ae599d44daccb951d1eb7d8b02f5273c1d3ccc9aa13c90`.
Post-321 JSON summary SHA-256 (`5/5`): `5a1d02863b6118c2a43111637fe564fa3c1c6a6c3569a785afeaf9714f1f754e`.

**Verdict (Item 321 — PASS -> `done 2027-01-01`):** Exclusive before-and-after times on the largest of the 29 boards (`video.kicad_pcb`) are filed with `5/5` byte-identical outputs. The `+1.16 s` end-to-end cost (`0.76 s` in `compute_board_diff`) reflects full nanometre-precision comparison of arcs, zone outlines, saved zone fills, pad nets, canonical collinear tracks, and all remaining non-UUID board records.

## Block 3 — P1 Item 984: Fixed 480-Frame Drag Trace (`block3_item984_net_drag.json`)

Source: [block3_item984_net_drag.json](block3_item984_net_drag.json) and [block3_item984_net_drag.csv](block3_item984_net_drag.csv).
Method: `1` discarded warm-up and `5` timed rounds of `kr_tests.exe "[item984][net-drag]"` (`480` frames per round, including missing-material refusal every 12th frame), followed by full `kr_tests.exe "[item984]"` (`692` assertions in `7` test cases) and `KR_NET_PREVIEW_KICAD=1 kr_gui_tests.exe "[item984][gui]"` (`104` assertions with live KiCad `10.0.9` DRC).

| Percentile | Min (ms) | Median (ms) | Max (ms) | Spread | Limit (ms) | Pass (5/5) |
| --- | ---: | ---: | ---: | ---: | ---: | --- |
| `p50` | 0.2144 | 0.2350 | 0.2611 | 19.87% | — | — |
| `p95` | 0.2995 | **0.3068** | 0.3368 | 12.16% | `<= 16.7` | **Yes (`54.4x` headroom)** |
| `p99` | 0.3456 | 0.3538 | 0.4540 | 30.64% | — | — |
| `max` | 0.6261 | 0.7046 | 0.8906 | 37.54% | — | `<= 16.7` on all 2,400 frames |

- `1t == 4t` replay SHA-256: `2be9c4792935a65a5e5a3a9b306faa2fa511b618645f9076c0a2b0a771a57d76`.
- Full `[item984]` settled-vs-full-audit and missing-material refusal checks: PASS (`rc = 0`, `692` assertions).
- Live KiCad `10.0.9` DRC `[item984][gui]` (`KR_NET_PREVIEW_KICAD=1`): PASS (`rc = 0`, `0` violations, `0` unconnected items).

**Verdict (Item 984 — PASS -> `done 2027-01-01`):** All five exclusive rounds met the `<= 16.7 ms` p95 frame budget with `54.4x` headroom (`0.3068 ms` median p95, `0.8906 ms` worst single frame across 2,400 frames).

## Block 4 — Item 402: `package_3d` STEP/GLB 3D Viewer Frame Rate vs Item 378 (`block4_item402_3d_framerate.json`)

Source: [block4_item402_3d_framerate.json](block4_item402_3d_framerate.json) and [block4_item402_3d_framerate.csv](block4_item402_3d_framerate.csv).
Method: Generated all `16` Item 401/402 package families with `--gen-footprint SPEC --package-3d`, assembled `item402-16parts.kicad_pcb`, and verified `kicad-cli pcb export step` produced `13,653,517` bytes with `0` warnings and `0` missing models.
Repeated Item 378's `1920 x 1080` WebGL2 viewer test (`hyperroute.exe --live-board <target> --live-port 0`, headless Chrome with fresh temporary profile per run, ANGLE D3D11 on `AMD Radeon RX 9070 XT (0x00007550)`, `12` warm-up + `300` measured drag intervals at `~0.004 rad/frame`, release to `96` still samples) across `1` discarded warm-up round and `3` timed rounds per target.

| Target | Scene bytes | Missing models | Mean fps med `[min..max]` | Fps spread | Slowest 1% med fps | Release-to-96 med `[min..max]` (ms) | Rel spread | Pass (`>= 30 fps`, `<= 3,000 ms`) |
| --- | ---: | ---: | --- | ---: | ---: | --- | ---: | --- |
| `ecc83-pp` (378 ref) | 1,779,928 | 4 | `105.15` `[104.84..105.43]` | 0.56% | 93.46 | `905.6` `[905.2..908.4]` | 0.35% | Yes |
| `StickHub` (378 ref) | 8,316,180 | 8 | `105.03` `[104.72..105.15]` | 0.41% | 94.64 | `909.5` `[908.0..910.0]` | 0.22% | Yes |
| `pic_programmer` (378 ref) | 15,064,256 | 7 | `105.02` `[104.64..105.09]` | 0.43% | 93.75 | `910.3` `[907.7..910.8]` | 0.34% | Yes |
| `item402-16parts` (16 STEP/GLB) | 6,306,692 | **0** | `105.02` `[104.98..105.29]` | **0.30%** | **94.94** | `910.9` `[908.3..916.0]` | 0.85% | Yes |
| `BGA-64.glb` (direct GLB) | 1,059,288 | **0** | `105.37` `[104.82..105.43]` | 0.58% | 93.75 | `911.0` `[907.1..911.9]` | 0.53% | Yes |
| `QFN-24.glb` (direct GLB) | 23,568 | **0** | `105.23` `[104.89..105.30]` | 0.40% | 93.75 | `909.4` `[905.5..911.0]` | 0.60% | Yes |

Every target matched `ANGLE (AMD, AMD Radeon RX 9070 XT (0x00007550) Direct3D11 vs_5_0 ps_5_0, D3D11)` and ran at the display's full refresh cadence (~105 Hz, well above Item 378's 60 Hz reference of `58.23`–`58.93 fps` and `1,630.9`–`1,708.6 ms` release time).
Item 402 scenes (`item402-16parts`, `BGA-64.glb`, `QFN-24.glb`) matched the Item 378 reference boards with `0` missing models and zero frame-rate regression.

**Verdict (Item 402 — PASS -> `done 2027-01-01`):** All 16 families exported valid STEP and GLB packages, KiCad `10.0.9` exported the 16-part STEP assembly with zero warnings, and the 3D viewer rendered all Item 402 scenes with zero frame-rate regression against Item 378.

## Deferred to Slot 5B (Blocks 5 and 6 — Halted Cleanly at `09:02:27 UTC`)

At `09:02:27 UTC`, before Block 5 timed runs began, the mandatory boundary guard detected an unrelated `hyperdrc` MSVC Release build (`cmake.exe --build build --config Release --parallel`, `MSBuild.exe`, `cl.exe`) followed by `ctest` and `hd_tests.exe` on StudyPC.
Per Step M1/M2 rules, no timed trials ran after `09:01:52 UTC`:

- **Block 5 (P1 Item `745`):** Standalone `probe_745.exe` (baseline `kr::replay_dense_shove` plus deterministic seeded slowdown) is compiled and ready outside the repository for the next exclusive slot. Item `745` remains `in progress`.
- **Block 6 (P1 Items `998` and `853`):** All 29 benchmark DSNs (`8` KiCad demos + `21` KRT boards) and 6 hydrated Antmicro large-board DSNs are pre-exported with KiCad `10.0.9` bundled Python (`(host_version "10.0.9")` verified) and staged outside the repository for Slot 5B `tools/ab_bench.py --idle` runs. Items `998` and `853` remain `open`.

## Artifacts in This Directory

- [env_before.json](env_before.json) — StudyPC hardware, power, KiCad, binary hashes, and zero-competing-process snapshot (`08:48:52 UTC`)
- [env_after.json](env_after.json) — post-slot snapshot documenting the `09:02:27 UTC` Block 5 boundary halt
- [block0_calibration.json](block0_calibration.json) — `bench.py --check-env`, `interf_u` (5r), and `kit-dev-coldfire-xilinx_5213` (3r, `0.98%` spread) ordinary-page calibration
- [block1_item847_audit_cuts.json](block1_item847_audit_cuts.json) and [block1_item847_audit_cuts.csv](block1_item847_audit_cuts.csv) — Block 1 (`P0 Item 847`) 8-demo + routed `multichannel_mixer` `--audit-cuts` timings and `1t == 4t` parity
- [block2_item321_visual_report_video.json](block2_item321_visual_report_video.json) and [block2_item321_visual_report_video.csv](block2_item321_visual_report_video.csv) — Block 2 (`Item 321`) pre/post `visual_report.py` timings on `video.kicad_pcb`
- [block3_item984_net_drag.json](block3_item984_net_drag.json) and [block3_item984_net_drag.csv](block3_item984_net_drag.csv) — Block 3 (`P1 Item 984`) 480-frame drag-trace timings, `1t == 4t` replay SHA-256, and live KiCad `10.0.9` DRC
- [block4_item402_3d_framerate.json](block4_item402_3d_framerate.json) and [block4_item402_3d_framerate.csv](block4_item402_3d_framerate.csv) — Block 4 (`Item 402`) 16-family STEP/GLB and Item 378 reference 3D viewer frame-rate checks on RX 9070 XT D3D11
