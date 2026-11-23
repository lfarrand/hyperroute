# Item 29 on Lee's PC, 23 November 2026

The 29-board qualification started at 19:19 UTC using HyperRoute `9557422` and KiCad 10.0.8.
The PC was in use. The launch check found zero competing HyperRoute or KiCad CLI processes.
The scored runs use stripped pours, project rules, a 1200 s route cap, 32 threads and large
pages. The KRT off control comes from the same executable in the first KRT PC record.

The serial queue runs both settings on the demos and the planner on the KRT corpus. Two
interleaved comparisons follow on each suite: planner off/on at 32 threads and planner on
at one/32 threads. Each comparison has three rounds. The fresh demo off control passed the full gate, with 2703/2835 KiCad connections and
zero new DRC violations across eight boards. Each board agrees with the previous PC control
on KiCad score, copper, new violations, router work and router routed count. With the planner, KiCad counts 2737/2835 and zero new DRC violations. Coldfire gains 16
connections (517 to 533) and video gains 18 (1347 to 1365); the total vias rise from 1192
to 1648. The pinned planner gate passes at 542/543 router connections on coldfire, 533/534
by KiCad and 287,855,248 expansions. The KRT scoring is complete. The timing comparisons are running.

[Default demo gate](demos-off-full-gate.txt) · [Planner demo gate](demos-on-planner-gate.txt)

[Host, executable and control provenance](provenance.json) · [Run commands](../2026-11-22_item29-planner-retest/PC_RECORD.md)

## OrangeCrab planner DRC failure

At `9557422`, enabling the planner on `orangecrab_ext_pll` reduced KiCad's routed count
from 494/735 to 478/735 and introduced four violations. Two B.Cu P3.3V segments pass
the FID1 fiducial pad at 0.3492 and 0.2689 mm clearance against its 0.3750 mm minimum.
KiCad also reports a rear solder-mask bridge between the pad and each segment. The
same-build default scores zero new violations. This board fails the KRT planner gate.
[Four KiCad DRC entries](orangecrab-planner-drc.json).

## KRT scored results

Across the 21 KRT boards, the planner routed 2901/4688 connections against the default's
2916/4688. KiCad found 40 new violations across the planner runs and 32 across the default
runs. OrangeCrab exceeds its zero limit by four. On ulx3s the count rises from 20 to 26
(8 to 10 clearances, 1 to 2 shorts, 2 to 1 hole clearances and 9 to 13 solder-mask bridges).
KiCad counts 603/827 routed there with the planner against 609/827 by default. The other 19
boards meet their DRC ceilings. Both settings reproduce the known off-board pad disagreement
on rp2350_fpga_eensy_prePlane. The KRT planner result is retained as failed evidence.
[Scored board checks](krt-score-check.json).

### ulx3s copper clearance

Against each setting’s own stripped-board report, the default adds 20 violations and
loses zero; the planner adds 26 and loses one. These counts retain repeated KiCad
entries. The lost entry is a rear solder-mask bridge involving RP3.

On the planner board, the +5V B.Cu track at (163.8797, 74.9000) mm passes D9’s
no-net B.Cu polygon at **0.1591 mm** against a **0.2000 mm** clearance rule. There is
no D9 track violation among the default additions. This copper finding stands
independently of the 13 added mask-bridge entries. At BAT1, added pad-clearance
entries rise from four to six and hole-clearance entries fall from two to one.

[Signed KiCad differences with item positions and report hashes](ulx3s-signed-drc.json).

## Demo timing at 32 threads

Wall seconds on the PC in use, median [minimum–maximum] over three interleaved rounds.
All 48 runs reproduced the scored session and work counts for their board and setting.

| Board | Default (s) | Planner (s) |
|---|---:|---:|
| ecc83-pp | 0.044 [0.042–0.066] | 0.038 [0.036–0.050] |
| interf_u | 9.956 [9.598–9.977] | 10.186 [10.083–10.210] |
| pic_programmer | 1.169 [0.850–1.325] | 0.964 [0.930–0.972] |
| StickHub | 1.478 [1.455–1.568] | 1.537 [1.378–2.079] |
| multichannel_mixer-unrouted | 0.811 [0.652–1.478] | 0.883 [0.657–1.785] |
| complex_hierarchy | 0.307 [0.224–0.413] | 0.317 [0.235–0.356] |
| kit-dev-coldfire-xilinx_5213 | 46.483 [41.683–61.447] | 67.920 [55.976–86.017] |
| video | 186.117 [137.872–196.881] | 399.394 [319.229–407.029] |

[Raw demo timing summary](raw/ab-demos.json.gz) · [Per-run phase counts and timings](raw/ab-demos-runs.jsonl.gz)

## KRT timing at 32 threads

Wall seconds on the PC in use, median [minimum–maximum] over three interleaved rounds.
All 126 runs reproduced the scored session and work counts for their board and setting.

| Board | Default (s) | Planner (s) |
|---|---:|---:|
| cap_chain | 0.050 [0.031–0.054] | 0.047 [0.025–0.054] |
| esp_prog | 0.257 [0.159–0.352] | 0.215 [0.209–0.258] |
| fb_t2q_fresh | 25.712 [24.690–29.834] | 25.423 [22.247–26.147] |
| fb_t2q_human | 21.590 [21.072–23.201] | 21.454 [20.741–24.031] |
| fb_t2q_pairs | 23.870 [23.783–25.576] | 25.423 [24.798–25.876] |
| fb_t2q_pairs2 | 28.718 [26.476–30.093] | 26.128 [24.678–28.873] |
| flat_hierarchy | 1.864 [1.863–1.989] | 1.695 [1.555–1.909] |
| glasgow_revC | 0.886 [0.785–0.920] | 0.931 [0.917–1.207] |
| haasoscope_pro_max_test | 34.078 [30.267–34.782] | 75.895 [70.385–86.668] |
| lvds_converter_dualclk | 0.272 [0.272–0.320] | 0.229 [0.223–0.248] |
| orangecrab_ext_pll | 43.176 [39.188–45.986] | 33.583 [29.230–33.611] |
| qfn_csi_underpad_diff | 0.183 [0.172–0.224] | 0.040 [0.038–0.054] |
| qfn_diffpair_escape | 0.026 [0.021–0.028] | 0.025 [0.022–0.030] |
| qfn_interior_pads | 0.027 [0.023–0.029] | 0.026 [0.025–0.033] |
| qfn_underpad_coupling | 0.026 [0.025–0.026] | 0.028 [0.022–0.030] |
| rp2350_fpga_eensy_prePlane | 10.812 [9.739–11.323] | 15.704 [15.552–17.183] |
| sonde_u | 0.214 [0.176–0.593] | 0.182 [0.167–0.592] |
| splitflap_driver | 3.268 [3.031–4.230] | 3.314 [3.144–3.575] |
| tigard | 8.386 [7.751–9.926] | 2.807 [2.332–2.891] |
| ulx3s | 85.322 [82.316–88.572] | 86.297 [83.904–93.377] |
| watchy | 1.738 [1.604–1.787] | 1.073 [1.042–1.260] |

[Raw KRT timing summary](raw/ab-krt.json.gz) · [Per-run phase counts and timings](raw/ab-krt-runs.jsonl.gz)

## Demo planner timing at one and 32 threads

Wall seconds on the PC in use, median [minimum–maximum] over three interleaved rounds.
All eight boards produced identical sessions and work counts across both thread counts
and all three rounds.

| Board | One thread (s) | 32 threads (s) |
|---|---:|---:|
| ecc83-pp | 0.052 [0.051–0.053] | 0.054 [0.047–0.057] |
| interf_u | 19.536 [10.832–24.476] | 17.069 [11.645–21.407] |
| pic_programmer | 2.292 [1.030–2.514] | 2.196 [1.242–3.381] |
| StickHub | 2.108 [1.719–3.484] | 2.213 [1.826–3.545] |
| multichannel_mixer-unrouted | 1.611 [0.945–1.987] | 2.181 [1.349–2.288] |
| complex_hierarchy | 0.456 [0.324–0.747] | 0.431 [0.309–0.553] |
| kit-dev-coldfire-xilinx_5213 | 89.598 [76.766–138.103] | 99.606 [93.583–112.563] |
| video | 652.993 [583.527–734.200] | 707.863 [466.759–764.994] |

[Raw demo thread summary](raw/ab-planner-threads-demos.json.gz) · [Per-run phase counts and timings](raw/ab-planner-threads-demos-runs.jsonl.gz)
