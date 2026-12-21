# Item 178: Missing-Part and Full Placement on All Eight KiCad Demos

This report gives the placement and routing results for all eight KiCad 10.0.9 demos.
All trials ran on the Windows PC while the PC was in use. This report makes no wall-clock speed claims.
The harness removed all designer tracks, vias, and cached zone fills before placement.
The harness discarded the original coordinates of every movable part and staged movable parts off the board by reference order.
Each trial records separate SHA-256 digests for the prepared placer input and the withheld designer coordinates.
All controls and candidates routed with the same HyperRoute binary, the same KiCad project rules, and KiCad 10.0.9 DRC with zone refill.

## Designer Controls and Native Off-Board Parts

| Board | Off-board parts | Control routed (KiCad) | Total incl. off-board | Control track (mm) | Vias | New DRC | Zones |
|---|---:|---:|---:|---:|---:|---:|---:|
| ecc83-pp | 0 | 20/20 | 20 | 206.0 | 0 | 0 | yes |
| interf_u | 0 | 198/200 | 200 | 4697.7 | 86 | 0 | yes |
| pic_programmer | 0 | 125/125 | 125 | 1790.2 | 1 | 0 | yes |
| StickHub | 0 | 222/226 | 226 | 466.0 | 51 | 0 | yes |
| multichannel_mixer-unrouted | 19 | 143/160 | 200 | 1694.2 | 21 | 0 | yes |
| complex_hierarchy | 0 | 112/112 | 112 | 1172.7 | 1 | 0 | yes |
| kit-dev-coldfire-xilinx_5213 | 0 | 534/534 | 534 | 8712.5 | 359 | 0 | yes |
| video | 0 | 1425/1458 | 1458 | 33093.5 | 967 | 0 | yes |

## Native Missing Placement (`multichannel_mixer`, 19 Off-Board Parts)

Item 46 proposed bar: place all 19 off-board parts legally with zero new DRC violations and route at least 195 of 200 connections (control routes 160 with 40 off-board connections excluded).

| Board | Weights | Placed | Legal | Routed (KiCad) | Track (mm) | Vias | New DRC | Smooth obj | Bar status / misses |
|---|---|---:|---|---:|---:|---:|---:|---:|---|
| multichannel_mixer-unrouted | uniform | 19/19 | yes | 175/200 | 2136.5 | 33 | 0 | 2069180.00 | MISS: multichannel_routed=175<195 |
| multichannel_mixer-unrouted | inferred | 19/19 | yes | 172/200 | 2293.0 | 50 | 0 | 4784232.02 | MISS: multichannel_routed=172<195 |

## Synthetic Missing Placement (1-in-10 Parts Removed) Across All Eight Demos

Item 46 proposed bars: legal placement on each board, routed connections at least 98% of control, total track length within 15% of control, and zero new KiCad DRC violations.

| Board | Weights | Movable | Placed | Legal | Routed vs control | Track vs control | New DRC | Bar status / misses |
|---|---|---:|---:|---|---|---|---|---|
| ecc83-pp | uniform | 2 | 2 | yes | 20/20 (100.0%) | 210.2/206.0 (+2.0%) | 0 | PASS |
| ecc83-pp | inferred | 2 | 2 | yes | 20/20 (100.0%) | 210.2/206.0 (+2.0%) | 0 | PASS |
| interf_u | uniform | 3 | 3 | yes | 189/198 (95.5%) | 6427.7/4697.7 (+36.8%) | 0 | MISS: routed_ratio=0.9545<0.98 (189/198); track_length_delta=+0.3683 exceeds +/-0.15 (6427.7 vs 4697.7 mm) |
| interf_u | inferred | 3 | 3 | yes | 187/198 (94.4%) | 6021.7/4697.7 (+28.2%) | 0 | MISS: routed_ratio=0.9444<0.98 (187/198); track_length_delta=+0.2818 exceeds +/-0.15 (6021.7 vs 4697.7 mm) |
| pic_programmer | uniform | 7 | 7 | yes | 125/125 (100.0%) | 1978.4/1790.2 (+10.5%) | 0 | PASS |
| pic_programmer | inferred | 7 | 7 | yes | 125/125 (100.0%) | 2035.7/1790.2 (+13.7%) | 0 | PASS |
| StickHub | uniform | 10 | 9 | no | 217/222 (97.8%) | 491.2/466.0 (+5.4%) | 0 | MISS: placement_illegal; routed_ratio=0.9775<0.98 (217/222) |
| StickHub | inferred | 10 | 9 | no | 219/222 (98.7%) | 562.0/466.0 (+20.6%) | 0 | MISS: placement_illegal; track_length_delta=+0.2060 exceeds +/-0.15 (562.0 vs 466.0 mm) |
| multichannel_mixer-unrouted | uniform | 29 | 29 | yes | 172/143 (120.3%) | 2518.1/1694.2 (+48.6%) | 0 | MISS: track_length_delta=+0.4863 exceeds +/-0.15 (2518.1 vs 1694.2 mm) |
| multichannel_mixer-unrouted | inferred | 29 | 29 | yes | 168/143 (117.5%) | 2332.1/1694.2 (+37.6%) | 0 | MISS: track_length_delta=+0.3765 exceeds +/-0.15 (2332.1 vs 1694.2 mm) |
| complex_hierarchy | uniform | 7 | 7 | yes | 112/112 (100.0%) | 1145.1/1172.7 (-2.4%) | 0 | PASS |
| complex_hierarchy | inferred | 7 | 7 | yes | 112/112 (100.0%) | 1217.7/1172.7 (+3.8%) | 0 | PASS |
| kit-dev-coldfire-xilinx_5213 | uniform | 16 | 16 | yes | 532/534 (99.6%) | 8651.8/8712.5 (-0.7%) | 0 | PASS |
| kit-dev-coldfire-xilinx_5213 | inferred | 16 | 16 | yes | 533/534 (99.8%) | 8971.9/8712.5 (+3.0%) | 0 | PASS |
| video | uniform | 19 | 19 | yes | 1422/1425 (99.8%) | 35450.7/33093.5 (+7.1%) | 0 | PASS |
| video | inferred | 19 | 18 | no | 1314/1425 (92.2%) | 34873.8/33093.5 (+5.4%) | 0 | MISS: placement_illegal; routed_ratio=0.9221<0.98 (1314/1425) |

## Full Placement (`all`) Across All Eight Demos

Item 46 sets no numeric completion bar for full placement until these measurements exist. Every legality failure, unplaced part, and new DRC violation is listed below.

| Board | Weights | Movable | Placed | Legal | Routed (KiCad) | Control routed | Track (mm) | Vias | New DRC | Smooth obj |
|---|---|---:|---:|---|---:|---:|---:|---:|---:|---:|
| ecc83-pp | uniform | 15 | 15 | yes | 20/20 | 20 | 229.4 | 0 | 0 | 261100.00 |
| ecc83-pp | inferred | 15 | 15 | yes | 20/20 | 20 | 208.2 | 0 | 0 | 285106.55 |
| interf_u | uniform | 23 | 23 | yes | 132/200 | 198 | 4119.3 | 92 | 0 | 5261100.00 |
| interf_u | inferred | 23 | 23 | yes | 139/200 | 198 | 3764.6 | 65 | 0 | 5556267.19 |
| pic_programmer | uniform | 63 | 63 | yes | 124/125 | 125 | 1919.1 | 9 | 0 | 1500820.00 |
| pic_programmer | inferred | 63 | 63 | yes | 124/125 | 125 | 2471.2 | 25 | 0 | 1471166.48 |
| StickHub | uniform | 94 | 91 | no | 192/226 | 222 | 738.2 | 79 | 3 | 1495477.50 |
| StickHub | inferred | 94 | 90 | no | 167/226 | 222 | 647.9 | 59 | 3 | 5537458.45 |
| multichannel_mixer-unrouted | uniform | 114 | 114 | yes | 167/200 | 143 | 2113.3 | 47 | 0 | 2040890.00 |
| multichannel_mixer-unrouted | inferred | 114 | 114 | no | 143/200 | 143 | 3824.4 | 80 | 0 | 7268586.39 |
| complex_hierarchy | uniform | 68 | 68 | yes | 112/112 | 112 | 1059.9 | 0 | 0 | 1009060.00 |
| complex_hierarchy | inferred | 68 | 68 | yes | 112/112 | 112 | 1272.9 | 5 | 0 | 1643325.44 |
| kit-dev-coldfire-xilinx_5213 | uniform | 160 | 160 | yes | 525/534 | 534 | 8969.6 | 424 | 0 | 7906394.50 |
| kit-dev-coldfire-xilinx_5213 | inferred | 160 | 160 | yes | 512/534 | 534 | 12995.6 | 665 | 0 | 19503089.46 |
| video | uniform | 183 | 183 | yes | 1148/1454 | 1425 | 37150.5 | 1246 | 0 | 39490901.50 |
| video | inferred | 183 | 183 | yes | 1137/1458 | 1425 | 33245.8 | 1203 | 0 | 53552975.38 |

## Uniform vs Inferred Weights (Item 47 Criteria)

Item 47 checks smaller power loop area, smaller digital decoupling distance, legal placement, zero new DRC, and no fewer routed connections with inferred weights than with uniform weights.

| Board | Trial | Power loop U -> I (mm^2) | Decoupling U -> I (mm) | Routed U -> I | Legal (I) | New DRC (I) | Misses |
|---|---|---|---:|---:|---|---:|---|
| ecc83-pp | synthetic_missing | n/a | n/a | 20 -> 20 | yes | 0 | none |
| ecc83-pp | all | n/a | n/a | 20 -> 20 | yes | 0 | none |
| interf_u | synthetic_missing | n/a | 23.70 -> 25.67 | 189 -> 187 | yes | 0 | decoupling_distance_not_smaller (25.67 vs 23.70 mm); inferred_routed_fewer (187 < 189) |
| interf_u | all | n/a | 23.89 -> 16.78 | 132 -> 139 | yes | 0 | none |
| pic_programmer | synthetic_missing | 1155.49 -> 1257.11 | 17.85 -> 52.15 | 125 -> 125 | yes | 0 | power_loop_area_not_smaller (1257.11 vs 1155.49 mm^2); decoupling_distance_not_smaller (52.15 vs 17.85 mm) |
| pic_programmer | all | 1098.24 -> 2390.63 | 40.31 -> 55.54 | 124 -> 124 | yes | 0 | power_loop_area_not_smaller (2390.63 vs 1098.24 mm^2); decoupling_distance_not_smaller (55.54 vs 40.31 mm) |
| StickHub | synthetic_missing | 325.94 -> 309.07 | 6.96 -> 7.20 | 217 -> 219 | no | 0 | decoupling_distance_not_smaller (7.20 vs 6.96 mm); inferred_placement_illegal |
| StickHub | all | 309.61 -> 278.86 | 9.80 -> 10.24 | 192 -> 167 | no | 3 | decoupling_distance_not_smaller (10.24 vs 9.80 mm); inferred_placement_illegal; inferred_new_drc=3; inferred_routed_fewer (167 < 192) |
| multichannel_mixer-unrouted | native_missing | n/a | 5.28 -> 5.52 | 175 -> 172 | yes | 0 | decoupling_distance_not_smaller (5.52 vs 5.28 mm); inferred_routed_fewer (172 < 175) |
| multichannel_mixer-unrouted | synthetic_missing | n/a | 4.96 -> 5.05 | 172 -> 168 | yes | 0 | decoupling_distance_not_smaller (5.05 vs 4.96 mm); inferred_routed_fewer (168 < 172) |
| multichannel_mixer-unrouted | all | n/a | 13.38 -> 34.42 | 167 -> 143 | no | 0 | decoupling_distance_not_smaller (34.42 vs 13.38 mm); inferred_placement_illegal; inferred_routed_fewer (143 < 167) |
| complex_hierarchy | synthetic_missing | 167.42 -> 167.42 | 31.24 -> 31.24 | 112 -> 112 | yes | 0 | power_loop_area_not_smaller (167.42 vs 167.42 mm^2); decoupling_distance_not_smaller (31.24 vs 31.24 mm) |
| complex_hierarchy | all | 114.78 -> 83.48 | 20.69 -> 3.80 | 112 -> 112 | yes | 0 | none |
| kit-dev-coldfire-xilinx_5213 | synthetic_missing | 7765.60 -> 8556.43 | 9.17 -> 12.07 | 532 -> 533 | yes | 0 | power_loop_area_not_smaller (8556.43 vs 7765.60 mm^2); decoupling_distance_not_smaller (12.07 vs 9.17 mm) |
| kit-dev-coldfire-xilinx_5213 | all | 8008.56 -> 8009.26 | 29.52 -> 43.44 | 525 -> 512 | yes | 0 | power_loop_area_not_smaller (8009.26 vs 8008.56 mm^2); decoupling_distance_not_smaller (43.44 vs 29.52 mm); inferred_routed_fewer (512 < 525) |
| video | synthetic_missing | n/a | 24.53 -> 35.73 | 1422 -> 1314 | no | 0 | decoupling_distance_not_smaller (35.73 vs 24.53 mm); inferred_placement_illegal; inferred_routed_fewer (1314 < 1422) |
| video | all | n/a | 15.02 -> 21.29 | 1148 -> 1137 | yes | 0 | decoupling_distance_not_smaller (21.29 vs 15.02 mm); inferred_routed_fewer (1137 < 1148) |

## Smooth Score Correlation and Rank Inversions

| Board | Trial | Candidates | Spearman(smooth, track) | Spearman(smooth, routed) | Spearman(HPWL, track) | Rank inversions |
|---|---|---:|---:|---:|---:|---:|
| ecc83-pp | synthetic_missing | 3 | n/a | n/a | n/a | 0 |
| ecc83-pp | all | 3 | -0.5000 | n/a | +1.0000 | 2 |
| interf_u | synthetic_missing | 3 | -1.0000 | -1.0000 | +1.0000 | 0 |
| interf_u | all | 3 | +0.5000 | +0.5000 | +1.0000 | 2 |
| pic_programmer | synthetic_missing | 3 | +0.5000 | n/a | -0.5000 | 1 |
| pic_programmer | all | 3 | -0.5000 | n/a | -1.0000 | 3 |
| StickHub | synthetic_missing | 3 | +1.0000 | +0.5000 | +1.0000 | 2 |
| StickHub | all | 3 | -1.0000 | -1.0000 | -1.0000 | 1 |
| multichannel_mixer-unrouted | native_missing | 3 | +1.0000 | -0.5000 | +0.5000 | 1 |
| multichannel_mixer-unrouted | synthetic_missing | 3 | -0.5000 | -0.5000 | -0.5000 | 1 |
| multichannel_mixer-unrouted | all | 3 | +1.0000 | -0.5000 | +1.0000 | 1 |
| complex_hierarchy | synthetic_missing | 3 | +0.5000 | n/a | -0.5000 | 3 |
| complex_hierarchy | all | 3 | +1.0000 | -0.8660 | -0.5000 | 0 |
| kit-dev-coldfire-xilinx_5213 | synthetic_missing | 3 | +1.0000 | +0.0000 | +1.0000 | 1 |
| kit-dev-coldfire-xilinx_5213 | all | 3 | +1.0000 | -0.5000 | +1.0000 | 1 |
| video | synthetic_missing | 3 | -1.0000 | -1.0000 | -1.0000 | 0 |
| video | all | 3 | -0.5000 | -0.5000 | -1.0000 | 1 |
| **Pooled (all trials)** | all | 34 | +0.8652 | +0.8198 | +0.8539 | 432 |

## Hard Constraints and KiCad 10.0.9 Verification Checks

Each candidate checks fixed parts (zero drift), floorplan fences, same-side movable courtyard overlaps (zero allowed), preserved copper zones with KiCad 10.0.9 refill, on-board movable parts, and zero new KiCad 10.0.9 DRC violations.

| Board | Trial | Candidate | Fixed drift | Movable overlaps | Fences ok | Zones kept/refilled | Off-board movable | Pre-existing fixed viols | New DRC |
|---|---|---|---:|---:|---|---|---:|---:|---:|
| ecc83-pp | synthetic_missing | uniform_s1 | 0 | 0 | yes | 1/1 (refill) | 0 | 2 | 0 |
| ecc83-pp | synthetic_missing | inferred_s1 | 0 | 0 | yes | 1/1 (refill) | 0 | 2 | 0 |
| ecc83-pp | all | uniform_s1 | 0 | 0 | yes | 1/1 (refill) | 0 | 0 | 0 |
| ecc83-pp | all | inferred_s1 | 0 | 0 | yes | 1/1 (refill) | 0 | 0 | 0 |
| interf_u | synthetic_missing | uniform_s1 | 0 | 0 | yes | 1/1 (refill) | 0 | 2 | 0 |
| interf_u | synthetic_missing | inferred_s1 | 0 | 0 | yes | 1/1 (refill) | 0 | 2 | 0 |
| interf_u | all | uniform_s1 | 0 | 0 | yes | 1/1 (refill) | 0 | 2 | 0 |
| interf_u | all | inferred_s1 | 0 | 0 | yes | 1/1 (refill) | 0 | 2 | 0 |
| pic_programmer | synthetic_missing | uniform_s1 | 0 | 0 | yes | 1/1 (refill) | 0 | 7 | 0 |
| pic_programmer | synthetic_missing | inferred_s1 | 0 | 0 | yes | 1/1 (refill) | 0 | 7 | 0 |
| pic_programmer | all | uniform_s1 | 0 | 0 | yes | 1/1 (refill) | 0 | 0 | 0 |
| pic_programmer | all | inferred_s1 | 0 | 0 | yes | 1/1 (refill) | 0 | 0 | 0 |
| StickHub | synthetic_missing | uniform_s1 | 0 | 0 | yes | 5/5 (refill) | 1 | 138 | 0 |
| StickHub | synthetic_missing | inferred_s1 | 0 | 0 | yes | 5/5 (refill) | 1 | 138 | 0 |
| StickHub | all | uniform_s1 | 0 | 1 | yes | 5/5 (refill) | 3 | 0 | 3 |
| StickHub | all | inferred_s1 | 0 | 1 | yes | 5/5 (refill) | 4 | 0 | 3 |
| multichannel_mixer-unrouted | native_missing | uniform_s1 | 0 | 0 | yes | 5/5 (refill) | 0 | 34 | 0 |
| multichannel_mixer-unrouted | native_missing | inferred_s1 | 0 | 0 | yes | 5/5 (refill) | 0 | 34 | 0 |
| multichannel_mixer-unrouted | synthetic_missing | uniform_s1 | 0 | 0 | yes | 5/5 (refill) | 0 | 26 | 0 |
| multichannel_mixer-unrouted | synthetic_missing | inferred_s1 | 0 | 0 | yes | 5/5 (refill) | 0 | 26 | 0 |
| multichannel_mixer-unrouted | all | uniform_s1 | 0 | 0 | yes | 5/5 (refill) | 0 | 0 | 0 |
| multichannel_mixer-unrouted | all | inferred_s1 | 0 | 1 | yes | 5/5 (refill) | 0 | 0 | 0 |
| complex_hierarchy | synthetic_missing | uniform_s1 | 0 | 0 | yes | 168/168 (refill) | 0 | 2 | 0 |
| complex_hierarchy | synthetic_missing | inferred_s1 | 0 | 0 | yes | 168/168 (refill) | 0 | 2 | 0 |
| complex_hierarchy | all | uniform_s1 | 0 | 0 | yes | 168/168 (refill) | 0 | 0 | 0 |
| complex_hierarchy | all | inferred_s1 | 0 | 0 | yes | 168/168 (refill) | 0 | 0 | 0 |
| kit-dev-coldfire-xilinx_5213 | synthetic_missing | uniform_s1 | 0 | 0 | yes | 3/3 (refill) | 0 | 5 | 0 |
| kit-dev-coldfire-xilinx_5213 | synthetic_missing | inferred_s1 | 0 | 0 | yes | 3/3 (refill) | 0 | 5 | 0 |
| kit-dev-coldfire-xilinx_5213 | all | uniform_s1 | 0 | 0 | yes | 3/3 (refill) | 0 | 0 | 0 |
| kit-dev-coldfire-xilinx_5213 | all | inferred_s1 | 0 | 0 | yes | 3/3 (refill) | 0 | 0 | 0 |
| video | synthetic_missing | uniform_s1 | 0 | 0 | yes | 2/2 (refill) | 0 | 29 | 0 |
| video | synthetic_missing | inferred_s1 | 0 | 0 | yes | 2/2 (refill) | 1 | 29 | 0 |
| video | all | uniform_s1 | 0 | 0 | yes | 2/2 (refill) | 0 | 6 | 0 |
| video | all | inferred_s1 | 0 | 0 | yes | 2/2 (refill) | 0 | 6 | 0 |

## Input and Withheld Reference SHA-256 Digests

| Board | Trial | Prepared input SHA-256 | Withheld reference SHA-256 |
|---|---|---|---|
| ecc83-pp | synthetic_missing | `c2d5e914cc79afe4e066a203260e4a705ffae638efd1cf573130ab12e94a5b30` | `7704ba2b2946608231ee87500aed7f78f9dac24b05be9e83ef8a56fb9ec73c48` |
| ecc83-pp | all | `422d342153130c1a5bb8b9421e269ea2c77c77fc27b52031aacb9e62c836578b` | `fec581c192800fe7f4d86f65a16237c53220b25fc5e321b78bc17c5ee86135fa` |
| interf_u | synthetic_missing | `a784d6926558abbe28d3b4ab02a20ea27f85e17f0b069abf08d99c0fc4c6781e` | `e48647f57f4418bdf5988725fad8546d129c0d7eedb5d20be97ca8a21183870a` |
| interf_u | all | `8124d9d14cc965e63d40530c78286bc352b9c54eb5b6dea1d6ce4ea0b0e777e8` | `46cf1724f5d1c6604d1319647b6bcf6d7f45120d49b7e61140228e3222c28ed6` |
| pic_programmer | synthetic_missing | `f0be3e05e4dcbbe47688eed26022447daa094308efcec89238eddfa2ca1ab5c3` | `0de4ecce598b57ae6e3f3633938992c85625179b25f0e410c15f79c57b994e01` |
| pic_programmer | all | `8bdc4a25cb76a0720d08d69b3b2526a718da1bd4b45db788520c5d972b26b8ae` | `7ee702d0cae7d8e35166c85b4513d5d834fe274aad38f6576f1c97d8a84d71d8` |
| StickHub | synthetic_missing | `bca5e27098593904dcefb4538c67f68193236eb7d1d7cfb092461edf7ad2825c` | `e0e43614698cf186300ec71cd9010a25f0ae930538693fe330f10c349b40b9ca` |
| StickHub | all | `7883964057da89762607960af0cfec47c5ed669541c09bd6ae0d9d1e7546df6c` | `2f9412a16da31055bc0b933f0601d35daad8bcc150d9e65ebb882a214e53ea13` |
| multichannel_mixer-unrouted | native_missing | `e836e9c140bacc1f48810c15766ce4588c6fed5af505220a3e2810d00e260732` | `d04fd9ce5b1bfb5f658be19083ce084481ab35243b72f8c05ac051571f5e8ff3` |
| multichannel_mixer-unrouted | synthetic_missing | `0253e0dc9b77bb7b47b29e06f59fbbf0f7a8c1aedaffa0c2a0c2a62ace9f9aaa` | `1ccba557d536faa72d293426fc4b74c60df611f97ff5868585edf2359065a9c3` |
| multichannel_mixer-unrouted | all | `ace8372b69d853546caa72c3b6db7d5d36d70e3fec31eb2900a85a2a627bcb5e` | `c5fbbe04529a19e5c724ee15e7bfc0b0d169674c859f1da8975519ce09dc7432` |
| complex_hierarchy | synthetic_missing | `eaca43c7d6e5d559ffdd017c6ac29995d1e89d8ca6143b70f7c806372c1c1f69` | `d42d42565bb347eea91b19dfe14a86d86012cc7545c2e913a4191cf6ac606bd6` |
| complex_hierarchy | all | `4f103847b18599ca39766b0ae6599f0ba76a7770907bc3c0d9873a5488864407` | `4e9c8fac3ccf5d5446d92fc1c6ee04952ab9770156ea1bb6aa141071063c0224` |
| kit-dev-coldfire-xilinx_5213 | synthetic_missing | `fd7d66536ec0aff44bd03ba451bef4d146920326cdb4d414afe5c7f9a6f874b7` | `14da88ea616b14e6206829854959f2ac9abd4d9e31de9d48992e22ae37a1e468` |
| kit-dev-coldfire-xilinx_5213 | all | `c41a36279a3e712065665e1b68d2795a8c12c9b0f8a934b8aa7bb723f203c9ff` | `2fd18fad566b9da39d436ddd4e87f35ae6fec22a871835316ec951be114dfbbf` |
| video | synthetic_missing | `10b421140888090a84404df0d576a50451d419710efceeb6e569ae27c56becfe` | `cc01fbae7b1eb1ec6353ba33dacfaf31ea38659edede0d5461c9ae05204f1da7` |
| video | all | `569de4f18a43a3d288a6d9d94186f38ae15daea7a5b0bec312bfb8f63762c235` | `6dab40395e561ff09856d8c9b305788ac20cd89e0fa11e1e00d2d51bd32bccef` |
