# Backward via-mask release attribution on 29 boards

Only five of 58 board-and-engine comparisons yielded three clean pairs. Four had overlapping whole-process ranges. On the fifth, ulx3s HIP, the mask took 9.788–19.065 s longer in every pair. Of that increase, 9.601–17.302 s occurred outside endgame, second chance and cleanup. Video had one clean pair on each engine. Its observed whole-process savings were 7.004 s on CPU and 5.049 s on HIP. The release clocks do not isolate how many seconds the mask itself saved. [All paired results](via_release_attribution_ranges.csv)

## Which parts of each route could move

The table uses the single checked mask HIP route on each board. Percentages divide the named clocks by in-router seconds. The iteration count and search work matched across all timed arms. The CSV gives each named phase’s searches, fine expansions and coarse expansions. The route-wide via checks and HIP price counters repeat across phase rows. A blank cell means no measurement. The last column adds three broad phases containing the backward mask's measured call sites on video. Each includes other work. A zero search count is exact. A displayed 0.00% can include a small positive duration. [All checked phases, work counters and native price batches](via_release_attribution.csv) · [Verification reports and fresh KiCad imports](studypc-via-lanes-checks.zip)

| Board | Iterations | Negotiation, % | Second-chance searches | Second chance, % | Endgame + second chance + cleanup, % |
|---|---:|---:|---:|---:|---:|
| ecc83-pp | 2 | 1.34 | 0 | 0.00 | 0.01 |
| interf_u | 19 | 33.98 | 155 | 16.60 | 26.11 |
| pic_programmer | 17 | 59.20 | 0 | 0.00 | 7.30 |
| StickHub | 40 | 75.35 | 20 | 0.20 | 5.23 |
| multichannel_mixer-unrouted | 10 | 42.37 | 0 | 0.00 | 7.25 |
| complex_hierarchy | 9 | 23.45 | 0 | 0.00 | 3.15 |
| kit-dev-coldfire-xilinx_5213 | 15 | 47.79 | 641 | 15.47 | 24.24 |
| video | 15 | 64.86 | 1721 | 18.75 | 34.04 |
| cap_chain | 1 | 0.17 | 0 | 0.00 | 0.00 |
| esp_prog | 22 | 27.14 | 4 | 0.51 | 4.53 |
| fb_t2q_fresh | 12 | 31.75 | 424 | 8.20 | 12.99 |
| fb_t2q_human | 12 | 35.21 | 313 | 13.84 | 21.82 |
| fb_t2q_pairs | 12 | 30.78 | 424 | 8.18 | 13.30 |
| fb_t2q_pairs2 | 13 | 28.84 | 375 | 9.83 | 30.22 |
| flat_hierarchy | 7 | 49.56 | 0 | 0.00 | 9.59 |
| glasgow_revC | 17 | 61.28 | 2091 | 12.29 | 15.77 |
| haasoscope_pro_max_test | 14 | 64.70 | 663 | 5.85 | 7.32 |
| lvds_converter_dualclk | 10 | 28.32 | 0 | 0.00 | 5.01 |
| orangecrab_ext_pll | 16 | 62.46 | 1260 | 8.25 | 10.26 |
| qfn_csi_underpad_diff | 4 | 12.52 | 0 | 0.00 | 15.45 |
| qfn_diffpair_escape | 1 | 0.05 | 0 | 0.00 | 0.00 |
| qfn_interior_pads | 1 | 0.06 | 0 | 0.00 | 0.00 |
| qfn_underpad_coupling | 0 | 0.00 | 0 | 0.00 | 0.00 |
| rp2350_fpga_eensy_prePlane | 13 | 19.35 | 353 | 4.71 | 5.99 |
| sonde_u | 5 | 21.04 | 0 | 0.00 | 1.70 |
| splitflap_driver | 31 | 78.88 | 0 | 0.00 | 7.80 |
| tigard | 15 | 51.28 | 130 | 5.92 | 9.66 |
| ulx3s | 25 | 81.59 | 1199 | 1.87 | 4.00 |
| watchy | 16 | 51.90 | 219 | 7.77 | 14.15 |

Thirteen boards issued zero second-chance searches. Other phases still ran on those boards. On splitflap_driver, for example, 31 negotiation iterations occupied 78.88% of the checked router time and endgame plus cleanup accounted for nearly all of the 7.80% in the three later phases. StickHub used 40 iterations and 75.35% in negotiation, with 0.20% in second chance. Video needed only 15 iterations, yet second chance made 1,721 searches and used 18.75%. Iteration and search counts describe the logical workload. Neither measures the time spent testing a via candidate.

## Whole-process change and the part outside the three phases

Each board has three rotated control/mask rounds per engine on the Ryzen 9 9950X3D2, one worker and large pages. HIP used the Radeon RX 9070 XT. The PC was available for ordinary work. A clean trial had at least one host sample identifying its active router and no detected competing job in those samples. An overlap means the observer saw both the router and a competing job together. An unknown trial passed its pre-route guard but the observer never identified its active router. Even a clean trial can have activity between samples. [Per-trial host observations and journal](studypc-via-lanes-all-board-timings.zip)

Of 348 trials, 109 were clean by this definition, 222 were unknown and 17 had observed overlap. Three clean pairs were available on two CPU and three HIP comparisons. At the other extreme, 17 CPU and 18 HIP comparisons had zero clean pairs. The guard waited on 89 of its 466 checks. The separate observer recorded 444 samples, one failed poll and a longest gap of 816.9 s. A foreign job was observed alongside a timed router on interf_u, coldfire, orangecrab_ext_pll, tigard, ulx3s and video. The journal includes every affected round. For ulx3s CPU, round two’s control and round three’s mask had detected interference, leaving only round one clean.

For each round, Δwhole is control elapsed seconds minus mask elapsed seconds. A positive value means the mask run finished sooner. Δelsewhere subtracts endgame, second chance and cleanup from each arm's elapsed time **before** taking the same paired difference. It includes negotiation, setup, other phases and process overhead. The two differences can have opposite signs. Subtract within a single round to obtain the difference inside the three phases. Separately computed medians need not add.

The tables give median [minimum, maximum] in seconds. “All” retains all three comparisons, including any with unknown status or observed overlap. “Clean” retains a round only when **both arms** were clean. A single clean pair shows its individual value. A dash means zero pairs. The CSV also gives each clean arm's absolute time and percentage of process time for every phase. With three clean pairs its range relation compares the two arms' absolute ranges. A paired difference can keep one sign while those ranges overlap. Short trials can be absent from the clean subset more often than long trials. [Joined ranges for every board, engine and phase](via_release_attribution_ranges.csv) · [All timed arm ranges and individual trials](studypc-via-lanes-all-board-timings.md)

### CPU

| Board | Clean control / mask / pairs | All Δwhole (s) | Clean Δwhole (s) | All Δelsewhere (s) | Clean Δelsewhere (s) |
|---|---:|---:|---:|---:|---:|
| ecc83-pp | 0 / 0 / 0 | -0.005 [-0.005, +0.002] | — | -0.005 [-0.005, +0.002] | — |
| interf_u | 1 / 2 / 1 | +0.103 [-1.169, +3.981] | +0.103 | +0.013 [-0.762, +3.739] | +0.013 |
| pic_programmer | 0 / 0 / 0 | -0.031 [-4.971, +0.272] | — | -0.031 [-4.992, +0.326] | — |
| StickHub | 0 / 0 / 0 | -0.206 [-1.003, -0.127] | — | -0.196 [-1.000, -0.113] | — |
| multichannel_mixer-unrouted | 0 / 0 / 0 | +0.009 [-2.769, +0.158] | — | +0.002 [-2.786, +0.126] | — |
| complex_hierarchy | 0 / 0 / 0 | -0.001 [-0.018, +0.756] | — | +0.001 [-0.012, +0.759] | — |
| kit-dev-coldfire-xilinx_5213 | 2 / 2 / 2 | -0.143 [-2.119, +6.627] | -1.131 [-2.119, -0.143] | +0.348 [-0.882, +6.121] | -0.267 [-0.882, +0.348] |
| video | 1 / 1 / 1 | +7.004 [-13.580, +71.399] | +7.004 | +4.004 [-8.602, +45.830] | +4.004 |
| cap_chain | 0 / 0 / 0 | +0.014 [-0.001, +0.063] | — | +0.014 [-0.001, +0.063] | — |
| esp_prog | 0 / 0 / 0 | -0.027 [-0.495, -0.011] | — | -0.026 [-0.464, -0.011] | — |
| fb_t2q_fresh | 3 / 3 / 3 | -1.938 [-2.188, +2.125] | -1.938 [-2.188, +2.125] | -2.090 [-2.591, +2.088] | -2.090 [-2.591, +2.088] |
| fb_t2q_human | 2 / 2 / 2 | +1.344 [-0.305, +6.274] | +2.984 [-0.305, +6.274] | +0.926 [+0.060, +4.691] | +2.376 [+0.060, +4.691] |
| fb_t2q_pairs | 2 / 2 / 2 | +0.106 [-1.932, +1.688] | -0.122 [-1.932, +1.688] | +0.113 [-1.021, +0.557] | -0.232 [-1.021, +0.557] |
| fb_t2q_pairs2 | 2 / 2 / 2 | +0.105 [-0.018, +9.224] | +4.603 [-0.018, +9.224] | +0.147 [-0.097, +5.867] | +2.885 [-0.097, +5.867] |
| flat_hierarchy | 0 / 1 / 0 | +0.085 [+0.058, +0.120] | — | +0.083 [+0.065, +0.104] | — |
| glasgow_revC | 2 / 2 / 2 | -0.238 [-0.275, +0.396] | +0.079 [-0.238, +0.396] | +0.116 [-0.339, +0.520] | +0.318 [+0.116, +0.520] |
| haasoscope_pro_max_test | 2 / 2 / 2 | -1.843 [-14.246, +0.215] | -8.045 [-14.246, -1.843] | -1.842 [-14.485, +0.250] | -8.163 [-14.485, -1.842] |
| lvds_converter_dualclk | 0 / 0 / 0 | -0.038 [-1.665, +0.069] | — | -0.041 [-1.673, +0.071] | — |
| orangecrab_ext_pll | 2 / 2 / 2 | -1.231 [-3.307, +4.491] | +1.630 [-1.231, +4.491] | -0.545 [-3.193, +3.857] | +1.656 [-0.545, +3.857] |
| qfn_csi_underpad_diff | 0 / 1 / 0 | -0.021 [-0.650, +0.066] | — | -0.007 [-0.653, +0.049] | — |
| qfn_diffpair_escape | 0 / 0 / 0 | -0.001 [-0.013, -0.000] | — | -0.001 [-0.013, -0.000] | — |
| qfn_interior_pads | 0 / 0 / 0 | +0.020 [-0.003, +0.059] | — | +0.020 [-0.004, +0.059] | — |
| qfn_underpad_coupling | 0 / 0 / 0 | +0.002 [+0.000, +0.009] | — | +0.002 [+0.000, +0.009] | — |
| rp2350_fpga_eensy_prePlane | 3 / 3 / 3 | -3.434 [-3.707, +0.109] | -3.434 [-3.707, +0.109] | -3.062 [-3.447, +0.229] | -3.062 [-3.447, +0.229] |
| sonde_u | 0 / 0 / 0 | +0.018 [+0.007, +0.069] | — | +0.017 [+0.009, +0.067] | — |
| splitflap_driver | 0 / 1 / 0 | +0.762 [+0.245, +0.818] | — | +0.739 [+0.286, +0.897] | — |
| tigard | 0 / 0 / 0 | -0.924 [-2.573, +1.439] | — | -0.912 [-2.231, +1.488] | — |
| ulx3s | 2 / 2 / 1 | +11.477 [-10.290, +20.761] | -10.290 | +11.147 [-9.800, +21.178] | -9.800 |
| watchy | 0 / 0 / 0 | -0.263 [-0.268, +0.085] | — | -0.267 [-0.310, -0.014] | — |

### HIP

| Board | Clean control / mask / pairs | All Δwhole (s) | Clean Δwhole (s) | All Δelsewhere (s) | Clean Δelsewhere (s) |
|---|---:|---:|---:|---:|---:|
| ecc83-pp | 0 / 0 / 0 | -0.027 [-0.045, +0.380] | — | -0.026 [-0.045, +0.380] | — |
| interf_u | 0 / 0 / 0 | -0.002 [-1.670, +0.173] | — | -0.158 [-0.965, -0.045] | — |
| pic_programmer | 1 / 1 / 0 | -0.286 [-0.551, +0.168] | — | -0.258 [-0.582, +0.178] | — |
| StickHub | 0 / 0 / 0 | -0.497 [-2.562, -0.080] | — | -0.492 [-2.556, -0.071] | — |
| multichannel_mixer-unrouted | 0 / 0 / 0 | +0.211 [-0.025, +0.338] | — | +0.202 [-0.065, +0.225] | — |
| complex_hierarchy | 0 / 0 / 0 | -0.045 [-5.351, -0.012] | — | -0.044 [-5.350, -0.011] | — |
| kit-dev-coldfire-xilinx_5213 | 3 / 3 / 3 | +0.096 [-12.044, +1.128] | +0.096 [-12.044, +1.128] | +0.345 [-6.842, +0.513] | +0.345 [-6.842, +0.513] |
| video | 2 / 1 / 1 | +5.049 [-24.452, +102.504] | +5.049 | +0.258 [-23.287, +58.347] | +0.258 |
| cap_chain | 0 / 0 / 0 | -0.188 [-0.697, +0.143] | — | -0.188 [-0.697, +0.143] | — |
| esp_prog | 0 / 0 / 0 | -0.014 [-0.617, +0.006] | — | -0.015 [-0.614, +0.007] | — |
| fb_t2q_fresh | 3 / 3 / 3 | -1.134 [-4.253, +0.591] | -1.134 [-4.253, +0.591] | -0.620 [-3.557, +0.099] | -0.620 [-3.557, +0.099] |
| fb_t2q_human | 2 / 2 / 2 | +0.589 [-1.299, +4.190] | +1.445 [-1.299, +4.190] | +0.545 [-1.014, +3.312] | +1.149 [-1.014, +3.312] |
| fb_t2q_pairs | 2 / 2 / 2 | -0.812 [-8.322, +0.470] | -4.567 [-8.322, -0.812] | -0.575 [-5.044, +0.406] | -2.809 [-5.044, -0.575] |
| fb_t2q_pairs2 | 2 / 2 / 2 | +0.016 [-1.038, +8.483] | +3.723 [-1.038, +8.483] | -0.094 [-0.783, +2.958] | +1.088 [-0.783, +2.958] |
| flat_hierarchy | 1 / 0 / 0 | +0.035 [-0.098, +2.466] | — | +0.026 [-0.083, +2.482] | — |
| glasgow_revC | 2 / 2 / 2 | -1.552 [-2.089, +0.171] | -1.820 [-2.089, -1.552] | -1.289 [-2.367, +0.053] | -1.828 [-2.367, -1.289] |
| haasoscope_pro_max_test | 2 / 2 / 2 | +0.855 [-6.467, +3.863] | -1.302 [-6.467, +3.863] | +0.780 [-5.683, +3.534] | -1.075 [-5.683, +3.534] |
| lvds_converter_dualclk | 0 / 1 / 0 | -0.102 [-0.153, -0.042] | — | -0.098 [-0.138, -0.040] | — |
| orangecrab_ext_pll | 3 / 1 / 1 | +0.877 [-11.146, +4.499] | -11.146 | +0.050 [-10.878, +3.905] | -10.878 |
| qfn_csi_underpad_diff | 0 / 0 / 0 | -0.074 [-0.109, +1.479] | — | -0.075 [-0.106, +1.568] | — |
| qfn_diffpair_escape | 0 / 0 / 0 | -0.019 [-0.513, +0.035] | — | -0.019 [-0.513, +0.035] | — |
| qfn_interior_pads | 0 / 0 / 0 | -0.035 [-0.530, +0.041] | — | -0.035 [-0.530, +0.041] | — |
| qfn_underpad_coupling | 0 / 0 / 0 | +0.040 [-0.007, +0.047] | — | +0.040 [-0.007, +0.047] | — |
| rp2350_fpga_eensy_prePlane | 1 / 2 / 0 | +1.069 [-1.633, +1.571] | — | +1.055 [-1.415, +1.529] | — |
| sonde_u | 0 / 0 / 0 | -0.113 [-1.724, +0.151] | — | -0.112 [-1.723, +0.152] | — |
| splitflap_driver | 0 / 0 / 0 | -0.838 [-1.757, -0.421] | — | -0.870 [-1.635, -0.443] | — |
| tigard | 2 / 2 / 1 | +1.383 [-0.444, +2.240] | +1.383 | +1.193 [-0.660, +2.386] | +1.193 |
| ulx3s | 3 / 3 / 3 | -10.989 [-19.065, -9.788] | -10.989 [-19.065, -9.788] | -10.206 [-17.302, -9.601] | -10.206 [-17.302, -9.601] |
| watchy | 1 / 0 / 0 | -0.333 [-1.372, +0.131] | — | -0.375 [-1.114, +0.124] | — |

The four fully observed comparisons with overlapping whole-process ranges were fb_t2q_fresh on both engines, rp2350_fpga_eensy_prePlane on CPU and coldfire on HIP. Each had pairs of both signs. On ulx3s HIP the control took 78.451–89.205 s and the mask took 97.516–98.992 s. Negotiation alone took 7.234–13.484 s longer in the mask runs, with identical logical work. It occupied 81.59% of the checked route, compared with 4.00% across the three later phases. The clocks locate most of the elapsed increase outside those phases. They cannot establish why negotiation slowed.

On shorter routes, unobserved pairs can show superficially consistent differences. All three splitflap_driver CPU runs finished sooner with the mask, by 0.245–0.818 s, although the board made no second-chance search. The differences outside the three phases were 0.286–0.897 s, and none of those pairs had active observations on both arms. The release evidence cannot distinguish host load, ordinary run variation and an indirect effect of the build on the rest of the process.

## Video on CPU and HIP

| Engine | Measure | Round 1 control (s) | Round 1 mask (s) | Round 1 saving (s) | All three paired savings (s) |
|---|---|---:|---:|---:|---:|
| CPU | negotiation | 90.977 | 87.160 | +3.818 | +3.818 [-7.079, +42.563] |
| CPU | endgame | 10.274 | 10.891 | -0.617 | -0.617 [-1.491, +4.017] |
| CPU | second chance | 26.232 | 23.658 | +2.574 | +2.574 [-4.455, +15.580] |
| CPU | cleanup | 11.175 | 10.133 | +1.043 | +1.043 [+0.968, +5.972] |
| CPU | negotiation plus second chance | 117.210 | 110.818 | +6.392 | +6.392 [-11.534, +58.143] |
| CPU | whole process | 140.313 | 133.309 | +7.004 | +7.004 [-13.580, +71.399] |
| CPU | whole outside endgame, second chance and cleanup | 92.632 | 88.628 | +4.004 | +4.004 [-8.602, +45.830] |
| HIP | negotiation | 91.093 | 88.144 | +2.949 | +2.949 [-23.050, +51.109] |
| HIP | endgame | 11.438 | 10.271 | +1.167 | +1.167 [-2.974, +11.891] |
| HIP | second chance | 26.463 | 24.311 | +2.152 | +2.152 [-3.098, +23.084] |
| HIP | cleanup | 11.383 | 9.911 | +1.473 | +4.907 [+1.473, +9.182] |
| HIP | negotiation plus second chance | 117.556 | 112.455 | +5.101 | +5.101 [-26.147, +74.194] |
| HIP | whole process | 141.577 | 136.528 | +5.049 | +5.049 [-24.452, +102.504] |
| HIP | whole outside endgame, second chance and cleanup | 92.293 | 92.035 | +0.258 | +0.258 [-23.287, +58.347] |

Round one was the only clean pair on either engine. On CPU, 4.004 s of the 7.004 s whole-process difference came from outside the three phases, leaving 3.000 s inside them. On HIP, 0.258 s of 5.049 s came from outside, leaving 4.791 s inside. Both negotiation clocks also moved, although the video diagnostic recorded zero backward builds there. On HIP the 2.949 s negotiation difference was partly offset by other time outside the three phases. Each of rounds two and three had detected host overlap on at least one arm of each engine. The raw whole-process differences change sign on both engines.

None of the six mask routes halved negotiation or second chance against its same-round control, or reached the 41.997 s whole-process target. Even in round one, second chance finished 10.542 s above its half-control target on CPU and 11.079 s above on HIP. The corresponding whole-process gaps were 91.312 s and 94.531 s. [Per-round thresholds and raw clocks](studypc-via-lanes-all-board-timings.md#video-targets-on-the-release-images)

The independent video capture recorded 1,182 nonempty backward block builds. Endgame skipped 50,804,437 visits, second chance skipped 62,166,375 and cleanup skipped 73,373,366. Negotiation had zero backward activations. Second chance made 459 block calls (456 nonempty builds) and 80 fine calls. The 62,166,375 skips were 31.24% of its 198,993,109 original scalar visits. The six separately instrumented StudyPC trials placed at most 34.50–35.80% of second-chance time in block windows with any skip, even granting the entire block call and free mask construction. The release reports have neither per-visit costs nor separate activation clocks. The other 28 boards lack matched activation captures. A speed contribution per skipped visit, and its transfer to other boards, remain unknown. [Per-build evidence and diagnostic clock bounds](via_mask_attribution.md) · [Activation counts](m4-activation-stages.zip)

## Reproduce the join

From this directory, unzip the StudyPC via-mask timings into a fresh directory. Substitute that directory for RUN below.

```sh
python3 -B via_release_attribution.py > via_release_attribution.csv
python3 -B via_release_attribution.py --timings RUN/timings \
  --audit RUN/trial-observations.csv > via_release_attribution_ranges.csv
python3 -B -m unittest -v via_release_attribution_test
```

The archive test reopens the SHA-256 manifests, the 132-row pre-resume prefix and its settings, then regenerates the joined CSV from all 348 via-mask rows. It checks clean-pair counts and the whole and outside-phase ranges against the individual reports and host observations. The terminal-box archive appears only in a parser fixture and an image-rejection test. [Join and evidence definitions](via_release_attribution.py) · [Archive and fixture checks](via_release_attribution_test.py)
