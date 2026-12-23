# Item 328: decoupling capacitors at the supply pins

This record compares `--place-decoupling off` and `on`. The rule stays off by default, because the kill criterion applies.
It reduces most decoupling distances, but the router then connects fewer nets on several boards.

All runs used the PC while other work ran on it. The figures are counts and distances. This record makes no speed claim.
The router routed with one thread. KiCad 10.0.9 did the DRC with a zone refill. No held-out board was used.

## USB-C test board

`tools/decoupling_placement_eval.py` moves the eight capacitors off the board and places them again. The table has inferred weights.
Each capacitor on the 3.3 V net is inside its limit with each seed. The report gives the reason for C7, which is on `VBUS`.

| Capacitor | Net | Designer | inferred, off, seed 1 | inferred, off, seed 2 | inferred, off, seed 3 | inferred, on, seed 1 | inferred, on, seed 2 | inferred, on, seed 3 |
|---|---|---:|---:|---:|---:|---:|---:|---:|
| C1 | VBIAS | 1.56 | 1.56 | 1.56 | 1.56 | 1.56 | 1.56 | 1.56 |
| C2 | +3V3 | 2.10 | 8.01 | 6.47 | 7.59 | 1.50 | 1.50 | 1.80 |
| C3 | +3V3 | 1.86 | 6.70 | 6.71 | 8.69 | 1.57 | 2.41 | 1.55 |
| C4 | +3V3 | 4.12 | 7.63 | 7.52 | 8.53 | 1.83 | 2.56 | 1.58 |
| C7 | VBUS | 16.73 | 7.01 | 6.62 | 6.52 | 3.37 | 6.06 | 3.24 |
| C8 | +3V3 | 5.44 | 8.82 | 8.49 | 8.13 | 3.28 | 1.86 | 3.71 |
| Median |  | 3.11 | 7.32 | 6.67 | 7.86 | 1.70 | 2.14 | 1.69 |
| Largest |  | 16.73 | 8.82 | 8.49 | 8.69 | 3.37 | 6.06 | 3.71 |
| Legal |  |  | yes | yes | yes | yes | yes | yes |

These figures do not repeat the plan text exactly. The plan gives 7.6 to 15.7 mm for the 3.3 V capacitors without the rule. This measurement gives 6.5 to 8.8 mm.

## Routed connections on the eight demo boards

The method is that of [item 178](../2026-12-20_item178-demo-placement/README.md): 68 placements, with seeds 1, 2 and 3 for inferred weights and seed 1 for uniform weights.
Each figure is the number of routed connections with the rule on, minus the number with the rule off.

| Board | First weight, all trials | Half weight, missing parts | Half weight, all parts | Half weight, worst trial |
|---|---:|---:|---:|---:|
| ecc83-pp | 0 (8 trials) | 0 | 0 | 0 |
| interf_u | -24 (8 trials) | -6 | -12 | -22 |
| pic_programmer | -4 (8 trials) | 0 | +1 | 0 |
| StickHub | -7 (8 trials) | +4 | -4 | -5 |
| multichannel_mixer-unrouted | 0 (12 trials) | 0 | 0 | 0 |
| complex_hierarchy | +2 (8 trials) | 0 | +2 | 0 |
| kit-dev-coldfire-xilinx_5213 | -27 (8 trials) | -1 | -2 | -5 |
| video | -62 (5 trials) | +5 | -319 | -190 |

The first run stopped at its time limit, so `video` has 5 of 8 trials there. The counts come from its log.
The 65 trials that both runs completed with the rule off gave the same counts.
Item 328 permits one correction of the weight. The correction is a factor of 0.5 for each capacitor.
The USB-C board gave this factor: with 0.25, one 3.3 V capacitor was not inside its limit.

With half the weight, `interf_u`, `StickHub`, `kit-dev-coldfire-xilinx_5213` and `video` lose connections in one or more trials.
A small change of the placement also changes the routing, so one trial does not show the effect of the rule on its own.
`video` with all parts loses connections in each of its four trials.

## Other conditions

- Legal placement: the rule changes no result. `StickHub` has one part without a position, with the rule off and on.
- New DRC violations: `StickHub` with all parts and seed 3 has 3 (`solder_mask_bridge`) with the rule on and 1 with the rule off. No other trial has more with the rule on.
- Item 178 distance: the median is smaller in 38 of 60 trials, equal in 15 and larger in 7. The largest distance is smaller in 38, equal in 16 and larger in 6.
- The item 178 distance uses only the ICs that the label file calls digital. The rule can select a different IC.
  With all ICs, the median is smaller in 47 trials, equal in 13 and larger in none. The largest distance is smaller in 44, equal in 13 and larger in 3.

`results.json` has all trials with half the weight. `usb_c.json` has the USB-C runs, also with uniform weights.

## Repeat the runs

```bash
python3 tools/decoupling_placement_eval.py --router build/hyperroute --weights inferred,uniform
python3 tools/demo_placement_score.py --router build/hyperroute --out-dir out-on --seeds 1,2,3 \
  --router-args "--threads 1" --route-timeout 7200 --place-decoupling on
```

## All trials

Distances are in millimeters. A dash shows that the board has no capacitor for this measurement.

| Board | Trial | Weights | Median off | Median on | Largest off | Largest on | All ICs: median off | on | All ICs: largest off | on |
|---|---|---|---:|---:|---:|---:|---:|---:|---:|---:|
| ecc83-pp | all | inferred_s1 | - | - | - | - | - | - | - | - |
| ecc83-pp | all | inferred_s2 | - | - | - | - | - | - | - | - |
| ecc83-pp | all | inferred_s3 | - | - | - | - | - | - | - | - |
| ecc83-pp | all | uniform_s1 | - | - | - | - | - | - | - | - |
| ecc83-pp | 1 in 10 | inferred_s1 | - | - | - | - | - | - | - | - |
| ecc83-pp | 1 in 10 | inferred_s2 | - | - | - | - | - | - | - | - |
| ecc83-pp | 1 in 10 | inferred_s3 | - | - | - | - | - | - | - | - |
| ecc83-pp | 1 in 10 | uniform_s1 | - | - | - | - | - | - | - | - |
| interf_u | all | inferred_s1 | 19.03 | 4.25 | 23.28 | 4.50 | 12.84 | 4.25 | 19.84 | 4.50 |
| interf_u | all | inferred_s2 | 19.76 | 6.25 | 31.21 | 11.64 | 19.76 | 5.94 | 31.21 | 10.88 |
| interf_u | all | inferred_s3 | 20.49 | 8.07 | 23.65 | 17.68 | 12.32 | 7.31 | 15.46 | 17.68 |
| interf_u | all | uniform_s1 | 27.04 | 4.25 | 37.78 | 6.49 | 14.42 | 4.25 | 22.98 | 6.13 |
| interf_u | 1 in 10 | inferred_s1 | 13.08 | 9.42 | 67.36 | 67.36 | 13.08 | 9.42 | 17.65 | 17.65 |
| interf_u | 1 in 10 | inferred_s2 | 13.08 | 9.42 | 67.36 | 67.36 | 13.08 | 9.42 | 17.65 | 17.65 |
| interf_u | 1 in 10 | inferred_s3 | 13.08 | 9.42 | 67.36 | 67.36 | 13.08 | 9.42 | 17.65 | 17.65 |
| interf_u | 1 in 10 | uniform_s1 | 9.42 | 9.42 | 67.36 | 67.36 | 9.42 | 9.42 | 17.65 | 17.65 |
| pic_programmer | all | inferred_s1 | 56.09 | 58.94 | 56.09 | 58.94 | 12.12 | 5.98 | 12.12 | 5.98 |
| pic_programmer | all | inferred_s2 | 96.16 | 61.00 | 96.16 | 61.00 | 24.44 | 5.38 | 24.44 | 5.38 |
| pic_programmer | all | inferred_s3 | 82.02 | 86.40 | 82.02 | 86.40 | 19.45 | 14.62 | 19.45 | 14.62 |
| pic_programmer | all | uniform_s1 | 18.23 | 33.32 | 18.23 | 33.32 | 18.23 | 13.17 | 18.23 | 13.17 |
| pic_programmer | 1 in 10 | inferred_s1 | 52.15 | 35.56 | 52.15 | 35.56 | 44.43 | 6.89 | 44.43 | 6.89 |
| pic_programmer | 1 in 10 | inferred_s2 | 54.60 | 35.56 | 54.60 | 35.56 | 46.61 | 6.89 | 46.61 | 6.89 |
| pic_programmer | 1 in 10 | inferred_s3 | 54.56 | 35.56 | 54.56 | 35.56 | 46.41 | 6.89 | 46.41 | 6.89 |
| pic_programmer | 1 in 10 | uniform_s1 | 28.43 | 35.66 | 28.43 | 35.66 | 28.43 | 5.62 | 28.43 | 5.62 |
| StickHub | all | inferred_s1 | 9.23 | 7.63 | 15.03 | 15.03 | 7.77 | 5.83 | 14.76 | 11.49 |
| StickHub | all | inferred_s2 | 9.10 | 7.63 | 15.03 | 15.03 | 7.80 | 5.74 | 14.76 | 11.49 |
| StickHub | all | inferred_s3 | 9.10 | 7.63 | 15.03 | 16.62 | 7.59 | 5.74 | 14.28 | 11.49 |
| StickHub | all | uniform_s1 | 9.06 | 7.34 | 15.03 | 15.36 | 7.05 | 5.83 | 14.28 | 11.49 |
| StickHub | 1 in 10 | inferred_s1 | 7.29 | 6.39 | 14.62 | 14.62 | 6.21 | 5.30 | 14.48 | 14.10 |
| StickHub | 1 in 10 | inferred_s2 | 7.29 | 6.39 | 14.62 | 14.62 | 6.21 | 5.30 | 14.10 | 14.10 |
| StickHub | 1 in 10 | inferred_s3 | 7.29 | 6.39 | 14.62 | 14.62 | 6.21 | 5.30 | 14.10 | 14.10 |
| StickHub | 1 in 10 | uniform_s1 | 6.98 | 6.39 | 14.62 | 14.62 | 5.72 | 5.30 | 14.10 | 14.10 |
| multichannel_mixer-unrouted | all | inferred_s1 | 42.49 | 2.63 | 52.13 | 2.71 | 42.49 | 2.63 | 52.13 | 2.71 |
| multichannel_mixer-unrouted | all | inferred_s2 | 54.26 | 2.63 | 64.95 | 2.76 | 54.26 | 2.63 | 64.95 | 2.76 |
| multichannel_mixer-unrouted | all | inferred_s3 | 41.11 | 2.55 | 65.00 | 6.16 | 41.11 | 2.55 | 65.00 | 6.16 |
| multichannel_mixer-unrouted | all | uniform_s1 | 10.13 | 2.55 | 16.46 | 2.81 | 10.13 | 2.55 | 16.46 | 2.81 |
| multichannel_mixer-unrouted | native | inferred_s1 | 3.81 | 3.81 | 11.61 | 4.55 | 3.81 | 3.81 | 11.61 | 4.55 |
| multichannel_mixer-unrouted | native | inferred_s2 | 3.81 | 3.81 | 11.39 | 4.55 | 3.81 | 3.81 | 11.39 | 4.55 |
| multichannel_mixer-unrouted | native | inferred_s3 | 3.81 | 3.81 | 19.59 | 4.55 | 3.81 | 3.81 | 19.59 | 4.55 |
| multichannel_mixer-unrouted | native | uniform_s1 | 3.81 | 3.81 | 10.41 | 4.55 | 3.81 | 3.81 | 10.41 | 4.55 |
| multichannel_mixer-unrouted | 1 in 10 | inferred_s1 | 3.81 | 3.81 | 11.67 | 4.55 | 3.81 | 3.81 | 11.67 | 4.55 |
| multichannel_mixer-unrouted | 1 in 10 | inferred_s2 | 3.81 | 3.81 | 11.35 | 4.55 | 3.81 | 3.81 | 11.35 | 4.55 |
| multichannel_mixer-unrouted | 1 in 10 | inferred_s3 | 3.81 | 3.81 | 10.70 | 4.55 | 3.81 | 3.81 | 10.70 | 4.55 |
| multichannel_mixer-unrouted | 1 in 10 | uniform_s1 | 3.81 | 3.81 | 8.81 | 4.55 | 3.81 | 3.81 | 8.81 | 4.55 |
| complex_hierarchy | all | inferred_s1 | 6.25 | 3.86 | 9.38 | 4.50 | 6.25 | 3.86 | 9.38 | 4.50 |
| complex_hierarchy | all | inferred_s2 | 16.59 | 7.65 | 28.69 | 11.94 | 16.59 | 7.65 | 28.69 | 11.94 |
| complex_hierarchy | all | inferred_s3 | 11.24 | 3.88 | 14.21 | 4.50 | 11.24 | 3.88 | 14.21 | 4.50 |
| complex_hierarchy | all | uniform_s1 | 29.70 | 4.04 | 40.77 | 4.71 | 29.70 | 4.04 | 40.77 | 4.71 |
| complex_hierarchy | 1 in 10 | inferred_s1 | 31.24 | 31.24 | 33.96 | 33.96 | 31.24 | 31.24 | 33.96 | 33.96 |
| complex_hierarchy | 1 in 10 | inferred_s2 | 31.24 | 31.24 | 33.96 | 33.96 | 31.24 | 31.24 | 33.96 | 33.96 |
| complex_hierarchy | 1 in 10 | inferred_s3 | 31.24 | 31.24 | 33.96 | 33.96 | 31.24 | 31.24 | 33.96 | 33.96 |
| complex_hierarchy | 1 in 10 | uniform_s1 | 31.24 | 31.24 | 33.96 | 33.96 | 31.24 | 31.24 | 33.96 | 33.96 |
| kit-dev-coldfire-xilinx_5213 | all | inferred_s1 | 22.74 | 2.61 | 81.29 | 50.07 | 15.97 | 2.20 | 50.15 | 15.63 |
| kit-dev-coldfire-xilinx_5213 | all | inferred_s2 | 13.49 | 2.58 | 69.17 | 36.19 | 10.00 | 2.54 | 44.06 | 34.45 |
| kit-dev-coldfire-xilinx_5213 | all | inferred_s3 | 26.88 | 2.39 | 89.32 | 74.43 | 8.43 | 2.18 | 52.68 | 74.43 |
| kit-dev-coldfire-xilinx_5213 | all | uniform_s1 | 27.49 | 2.71 | 57.61 | 52.70 | 22.37 | 2.42 | 52.50 | 52.70 |
| kit-dev-coldfire-xilinx_5213 | 1 in 10 | inferred_s1 | 3.65 | 3.07 | 61.92 | 38.82 | 3.07 | 2.78 | 34.84 | 19.26 |
| kit-dev-coldfire-xilinx_5213 | 1 in 10 | inferred_s2 | 3.65 | 3.07 | 61.00 | 38.82 | 3.07 | 2.78 | 35.33 | 19.26 |
| kit-dev-coldfire-xilinx_5213 | 1 in 10 | inferred_s3 | 3.65 | 3.07 | 61.92 | 38.82 | 3.07 | 2.78 | 34.84 | 19.26 |
| kit-dev-coldfire-xilinx_5213 | 1 in 10 | uniform_s1 | 3.65 | 3.07 | 38.82 | 38.82 | 3.07 | 2.78 | 19.26 | 19.26 |
| video | all | inferred_s1 | 28.81 | 11.17 | 51.08 | 40.53 | 5.79 | 0.16 | 30.90 | 3.90 |
| video | all | inferred_s2 | 26.68 | 15.75 | 49.69 | 41.00 | 6.38 | 0.16 | 28.54 | 4.03 |
| video | all | inferred_s3 | 28.10 | 20.55 | 43.24 | 43.07 | 5.66 | 0.15 | 24.56 | 4.08 |
| video | all | uniform_s1 | 12.20 | 13.28 | 43.32 | 41.83 | 7.46 | 0.24 | 29.09 | 11.15 |
| video | 1 in 10 | inferred_s1 | 28.28 | 28.62 | 87.49 | 72.26 | 4.63 | 4.22 | 29.63 | 28.83 |
| video | 1 in 10 | inferred_s2 | 28.62 | 28.62 | 86.99 | 72.26 | 4.63 | 4.22 | 29.26 | 28.83 |
| video | 1 in 10 | inferred_s3 | 28.62 | 28.62 | 90.04 | 72.26 | 4.63 | 4.25 | 32.18 | 28.83 |
| video | 1 in 10 | uniform_s1 | 23.47 | 28.62 | 72.26 | 72.26 | 4.41 | 4.01 | 28.83 | 28.83 |

| Board | Trial | Weights | Legal off/on | Routed off | Routed on | Change | New DRC off/on | Vias off/on | Inside the limit |
|---|---|---|---|---:|---:|---:|---|---|---|
| ecc83-pp | all | inferred_s1 | yes/yes | 20/20 | 20/20 | +0 | 0/0 | 1/1 | 0 of 0 |
| ecc83-pp | all | inferred_s2 | yes/yes | 20/20 | 20/20 | +0 | 0/0 | 1/1 | 0 of 0 |
| ecc83-pp | all | inferred_s3 | yes/yes | 20/20 | 20/20 | +0 | 0/0 | 0/0 | 0 of 0 |
| ecc83-pp | all | uniform_s1 | yes/yes | 20/20 | 20/20 | +0 | 0/0 | 0/0 | 0 of 0 |
| ecc83-pp | 1 in 10 | inferred_s1 | yes/yes | 20/20 | 20/20 | +0 | 0/0 | 0/0 | 0 of 0 |
| ecc83-pp | 1 in 10 | inferred_s2 | yes/yes | 20/20 | 20/20 | +0 | 0/0 | 0/0 | 0 of 0 |
| ecc83-pp | 1 in 10 | inferred_s3 | yes/yes | 20/20 | 20/20 | +0 | 0/0 | 0/0 | 0 of 0 |
| ecc83-pp | 1 in 10 | uniform_s1 | yes/yes | 20/20 | 20/20 | +0 | 0/0 | 0/0 | 0 of 0 |
| interf_u | all | inferred_s1 | yes/yes | 136/200 | 131/200 | -5 | 0/0 | 98/100 | 4 of 5 |
| interf_u | all | inferred_s2 | yes/yes | 148/200 | 127/200 | -21 | 0/0 | 80/79 | 2 of 5 |
| interf_u | all | inferred_s3 | yes/yes | 144/200 | 122/200 | -22 | 0/0 | 83/58 | 2 of 5 |
| interf_u | all | uniform_s1 | yes/yes | 134/200 | 170/200 | +36 | 0/0 | 85/69 | 3 of 5 |
| interf_u | 1 in 10 | inferred_s1 | yes/yes | 187/200 | 189/200 | +2 | 0/0 | 109/108 | 1 of 5 |
| interf_u | 1 in 10 | inferred_s2 | yes/yes | 187/200 | 184/200 | -3 | 0/0 | 109/127 | 1 of 5 |
| interf_u | 1 in 10 | inferred_s3 | yes/yes | 187/200 | 182/200 | -5 | 0/0 | 109/97 | 1 of 5 |
| interf_u | 1 in 10 | uniform_s1 | yes/yes | 189/200 | 189/200 | +0 | 0/0 | 103/97 | 1 of 5 |
| pic_programmer | all | inferred_s1 | yes/yes | 124/125 | 125/125 | +1 | 0/0 | 37/14 | 3 of 3 |
| pic_programmer | all | inferred_s2 | yes/yes | 124/125 | 124/125 | +0 | 0/0 | 36/62 | 3 of 3 |
| pic_programmer | all | inferred_s3 | yes/yes | 123/125 | 123/125 | +0 | 0/0 | 49/35 | 2 of 3 |
| pic_programmer | all | uniform_s1 | yes/yes | 125/125 | 125/125 | +0 | 0/0 | 29/30 | 2 of 3 |
| pic_programmer | 1 in 10 | inferred_s1 | yes/yes | 125/125 | 125/125 | +0 | 0/0 | 14/10 | 0 of 3 |
| pic_programmer | 1 in 10 | inferred_s2 | yes/yes | 125/125 | 125/125 | +0 | 0/0 | 7/10 | 0 of 3 |
| pic_programmer | 1 in 10 | inferred_s3 | yes/yes | 125/125 | 125/125 | +0 | 0/0 | 19/7 | 0 of 3 |
| pic_programmer | 1 in 10 | uniform_s1 | yes/yes | 125/125 | 125/125 | +0 | 0/0 | 7/10 | 1 of 3 |
| StickHub | all | inferred_s1 | no/no | 184/220 | 182/220 | -2 | 0/0 | 89/80 | 9 of 36 |
| StickHub | all | inferred_s2 | no/no | 180/220 | 180/220 | +0 | 1/0 | 68/67 | 9 of 36 |
| StickHub | all | inferred_s3 | no/no | 180/220 | 183/220 | +3 | 1/3 | 88/93 | 9 of 36 |
| StickHub | all | uniform_s1 | no/no | 185/220 | 180/220 | -5 | 1/0 | 83/78 | 9 of 36 |
| StickHub | 1 in 10 | inferred_s1 | no/no | 219/220 | 219/220 | +0 | 0/0 | 65/63 | 13 of 36 |
| StickHub | 1 in 10 | inferred_s2 | no/no | 218/220 | 219/220 | +1 | 0/0 | 67/61 | 13 of 36 |
| StickHub | 1 in 10 | inferred_s3 | no/no | 218/220 | 219/220 | +1 | 0/0 | 67/61 | 13 of 36 |
| StickHub | 1 in 10 | uniform_s1 | no/no | 217/220 | 219/220 | +2 | 0/0 | 59/61 | 13 of 36 |
| multichannel_mixer-unrouted | all | inferred_s1 | yes/yes | 200/200 | 200/200 | +0 | 0/0 | 164/180 | 5 of 5 |
| multichannel_mixer-unrouted | all | inferred_s2 | yes/yes | 200/200 | 200/200 | +0 | 0/0 | 182/161 | 5 of 5 |
| multichannel_mixer-unrouted | all | inferred_s3 | yes/yes | 200/200 | 200/200 | +0 | 0/0 | 188/134 | 4 of 5 |
| multichannel_mixer-unrouted | all | uniform_s1 | yes/yes | 200/200 | 200/200 | +0 | 0/0 | 70/76 | 5 of 5 |
| multichannel_mixer-unrouted | native | inferred_s1 | yes/yes | 200/200 | 200/200 | +0 | 0/0 | 72/63 | 5 of 5 |
| multichannel_mixer-unrouted | native | inferred_s2 | yes/yes | 200/200 | 200/200 | +0 | 0/0 | 71/66 | 5 of 5 |
| multichannel_mixer-unrouted | native | inferred_s3 | yes/yes | 200/200 | 200/200 | +0 | 0/0 | 68/64 | 5 of 5 |
| multichannel_mixer-unrouted | native | uniform_s1 | yes/yes | 200/200 | 200/200 | +0 | 0/0 | 51/56 | 5 of 5 |
| multichannel_mixer-unrouted | 1 in 10 | inferred_s1 | yes/yes | 200/200 | 200/200 | +0 | 0/0 | 84/75 | 5 of 5 |
| multichannel_mixer-unrouted | 1 in 10 | inferred_s2 | yes/yes | 200/200 | 200/200 | +0 | 0/0 | 88/82 | 5 of 5 |
| multichannel_mixer-unrouted | 1 in 10 | inferred_s3 | yes/yes | 200/200 | 200/200 | +0 | 0/0 | 80/88 | 5 of 5 |
| multichannel_mixer-unrouted | 1 in 10 | uniform_s1 | yes/yes | 200/200 | 200/200 | +0 | 0/0 | 63/66 | 5 of 5 |
| complex_hierarchy | all | inferred_s1 | yes/yes | 112/112 | 112/112 | +0 | 1/0 | 6/9 | 3 of 3 |
| complex_hierarchy | all | inferred_s2 | yes/yes | 111/112 | 112/112 | +1 | 2/1 | 16/12 | 2 of 3 |
| complex_hierarchy | all | inferred_s3 | yes/yes | 112/112 | 112/112 | +0 | 0/0 | 6/4 | 3 of 3 |
| complex_hierarchy | all | uniform_s1 | yes/yes | 111/112 | 112/112 | +1 | 0/0 | 3/4 | 3 of 3 |
| complex_hierarchy | 1 in 10 | inferred_s1 | yes/yes | 112/112 | 112/112 | +0 | 0/0 | 0/0 | 0 of 3 |
| complex_hierarchy | 1 in 10 | inferred_s2 | yes/yes | 112/112 | 112/112 | +0 | 0/0 | 0/0 | 0 of 3 |
| complex_hierarchy | 1 in 10 | inferred_s3 | yes/yes | 112/112 | 112/112 | +0 | 0/0 | 1/1 | 0 of 3 |
| complex_hierarchy | 1 in 10 | uniform_s1 | yes/yes | 112/112 | 112/112 | +0 | 0/0 | 1/1 | 0 of 3 |
| kit-dev-coldfire-xilinx_5213 | all | inferred_s1 | yes/yes | 512/534 | 509/534 | -3 | 0/0 | 518/537 | 27 of 32 |
| kit-dev-coldfire-xilinx_5213 | all | inferred_s2 | yes/yes | 509/534 | 519/534 | +10 | 0/0 | 547/491 | 26 of 32 |
| kit-dev-coldfire-xilinx_5213 | all | inferred_s3 | yes/yes | 519/534 | 514/534 | -5 | 0/0 | 500/632 | 29 of 32 |
| kit-dev-coldfire-xilinx_5213 | all | uniform_s1 | yes/yes | 527/534 | 523/534 | -4 | 0/0 | 410/561 | 29 of 32 |
| kit-dev-coldfire-xilinx_5213 | 1 in 10 | inferred_s1 | yes/yes | 533/534 | 532/534 | -1 | 0/0 | 397/391 | 22 of 32 |
| kit-dev-coldfire-xilinx_5213 | 1 in 10 | inferred_s2 | yes/yes | 534/534 | 531/534 | -3 | 0/0 | 409/382 | 22 of 32 |
| kit-dev-coldfire-xilinx_5213 | 1 in 10 | inferred_s3 | yes/yes | 533/534 | 533/534 | +0 | 0/0 | 408/379 | 22 of 32 |
| kit-dev-coldfire-xilinx_5213 | 1 in 10 | uniform_s1 | yes/yes | 531/534 | 534/534 | +3 | 0/0 | 375/381 | 22 of 32 |
| video | all | inferred_s1 | yes/yes | 1065/1455 | 1056/1458 | -9 | 0/0 | 1053/1154 | 26 of 26 |
| video | all | inferred_s2 | yes/yes | 1092/1456 | 1034/1458 | -58 | 0/0 | 1265/1099 | 26 of 26 |
| video | all | inferred_s3 | yes/yes | 1132/1458 | 1070/1458 | -62 | 0/0 | 1069/1149 | 26 of 26 |
| video | all | uniform_s1 | yes/yes | 1128/1455 | 938/1455 | -190 | 0/0 | 1403/1211 | 23 of 26 |
| video | 1 in 10 | inferred_s1 | yes/yes | 1420/1458 | 1417/1458 | -3 | 0/0 | 1061/1032 | 10 of 26 |
| video | 1 in 10 | inferred_s2 | yes/yes | 1427/1458 | 1424/1458 | -3 | 0/0 | 1137/1096 | 10 of 26 |
| video | 1 in 10 | inferred_s3 | yes/yes | 1426/1458 | 1434/1458 | +8 | 0/0 | 1046/1079 | 10 of 26 |
| video | 1 in 10 | uniform_s1 | yes/yes | 1422/1458 | 1425/1458 | +3 | 0/0 | 1039/1045 | 10 of 26 |
