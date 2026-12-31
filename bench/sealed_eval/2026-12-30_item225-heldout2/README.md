# Item 225 · CRTP on the second sealed corpus

**REJECT_KEEP_CURRENT_DEFAULTS**. KiCad found 272 new errors on three boards in each configuration. The frozen rule required zero new errors on every board. CRTP gained two clean connections across 20 completed pairs, with two gains, 18 ties and no losses. CRTP sessions matched byte for byte at 1 and 12 threads on all 20 boards.

**`bench/corpus/heldout2` is now OPENED & RETIRED.** Do not reuse it for tuning or another decision.

This evaluation on `ub-2` Linux covers functionality, connectivity, expansions and DRC only. No StudyPC wall-clock speed claim is made. Defaults and golden hashes remain unchanged pending exclusive StudyPC timing and a promotion PR.

## Frozen proposal

- Proposal `item225-v03-defaults-crtp-heldout2-2026-12-30`
- Operator Lee Farrand (authorized 2026-12-30, executed on ub-2 Linux)
- Start `2026-12-30T22:40:45.385588Z` and finish `2026-12-30T22:44:38.940877Z`
- Source `781b00cf1f837f46d9635caf2e2ea65081c12a5d`
- Release binary SHA-256 `ffd2180d9ef6081b1dc584e5c5090ec7fb31f8ae2248cf4bd9d30b70dec66699`
- Corpus manifest SHA-256 `cb715cd3a65bf49120790bc3c70851f5a763d3958ead4bad231ab186d2fb13e7`
- GCC 15.2.0, `-O3 -DNDEBUG -ffp-contract=off`, `-DKR_BUILD_GUI=OFF -DKR_BUILD_TESTS=OFF`
- KiCad CLI 10.0.9, pcbnew `10.0.9-10.0.9~ubuntu26.04.1`, `KR_NO_SWIG=0`
- Control `--pass-rollback --threads 12`
- CRTP `--pass-rollback --conflict-repair --post-smooth-recovery --route-tidy --pour-layer-cost --threads 12`

Commit `51483a531f639e6db89c75cbd794ed2f7a2983e2` froze the proposal before corpus access under the Item 134 protocol. Each board retained its placement and project rules. The held-out evaluation stripped and exported each board once without pours. All three runs read that same DSN and used ordinary pages. Each run started once. There was no tuning or selection. Only the two 12-thread runs contribute to the paired scores. The 1-thread CRTP run supplied the determinism check.

KiCad imported each session. Opens come from pcbnew and exclude off-board connections. Raw connections equal stripped opens minus remaining opens. The clean score excludes connections invalidated by new DRC errors using the held-out scorer’s pad groups and net attribution. New DRC errors are counted against the stripped board by signature and multiplicity. Wire lengths use the imported tracks, rounded to 0.1 mm per board. Total expansions add the main report count and `clear_path_recovery.expansions`.

## Decision

**DRC failure on `chaos_papagali`.** The stripped board had 0 errors. Control and both CRTP sessions each introduced 199 `track_width` errors. Control closed 89 connections and CRTP closed 89. After DRC attribution, 6 and 7 counted as clean, respectively.

**DRC failure on `raspberry-pi-power-hub`.** The stripped board had 0 errors. Control and both CRTP sessions each introduced 47 `drill_out_of_range` errors. Control closed 186 connections and CRTP closed 186. After DRC attribution, 130 and 130 counted as clean, respectively.

**DRC failure on `stm32c5-evaluation-board`.** The stripped board had 8 errors. Control and both CRTP sessions each introduced 26 `via_diameter` errors. Control closed 131 connections and CRTP closed 131. After DRC attribution, 52 and 52 counted as clean, respectively.

The tables show all 20 completed pairs for audit. Only 17 pairs met the zero-new-DRC requirement. Those pairs had 1,785 → 1,786 clean connections (+1). All three failures count toward the decision. The offline test checks the zero-new-DRC rule and verifies that these observations force rejection.

- **Pass** — 20/20 valid paired evaluations with no missing, crashed or incomplete runs.
- **Fail** — Zero new KiCad 10.0.9 DRC violations on every board for both control and candidate.
- **Pass** — `candidate_12t.clean_conns >= control.clean_conns` on every board.
- **Pass** — Byte-identical CRTP 1t and 12t SES SHA-256 on all 20 boards.
- **Pass** — The combined clean connection gain was positive.

All five criteria must pass for `PASS_FOR_V03_DEFAULTS`. Any failure gives `REJECT_KEEP_CURRENT_DEFAULTS`.

## Totals across all completed pairs

| Metric | Control | CRTP | Change |
|---|---:|---:|---:|
| Clean connections | 1,973 | 1,975 | +2 |
| Opens | 29 | 28 | -1 |
| Vias | 654 | 660 | +6 |
| Wire (mm) | 19,481.7 | 20,869.6 | +1,387.9 |
| Main expansions | 148,940,597 | 150,680,629 | +1,740,032 |
| Recovery expansions | 0 | 60 | +60 |
| Total expansions | 148,940,597 | 150,680,689 | +1,740,092 |
| New DRC errors | 272 | 272 | 0 |

## Paired results

Each arrow reads from control to CRTP. Available counts exclude off-board connections.

| Board | Available | Clean | Δ clean | Opens | Vias | Wire (mm) | Expansions | New DRC |
|---|---:|---:|---:|---:|---:|---:|---:|---:|
| `stm32_board` | 73 | 73 → 73 | 0 | 0 → 0 | 17 → 17 | 379.6 → 406.9 | 1,050,747 → 1,050,747 | 0 → 0 |
| `AnothaOne_2` | 25 | 25 → 25 | 0 | 0 → 0 | 1 → 1 | 525.8 → 546.7 | 554,850 → 554,850 | 0 → 0 |
| `Plant1337` | 125 | 125 → 125 | 0 | 0 → 0 | 38 → 38 | 1,203.8 → 1,284.6 | 10,619,835 → 10,619,835 | 0 → 0 |
| `RP2040_Fan_Controller` | 61 | 61 → 61 | 0 | 0 → 0 | 0 → 0 | 739.3 → 807.5 | 1,362,664 → 1,362,664 | 0 → 0 |
| `mfk5` | 79 | 78 → 79 | +1 | 1 → 0 | 26 → 32 | 934.7 → 1,017.0 | 8,938,990 → 10,679,022 | 0 → 0 |
| `flight_controller_rev2` | 154 | 153 → 153 | 0 | 1 → 1 | 54 → 54 | 1,134.8 → 1,233.0 | 7,532,995 → 7,533,055 | 0 → 0 |
| `DoughLee2` | 129 | 129 → 129 | 0 | 0 → 0 | 41 → 41 | 1,192.0 → 1,284.6 | 9,999,746 → 9,999,746 | 0 → 0 |
| `mgm210l_sensor` | 22 | 18 → 18 | 0 | 4 → 4 | 1 → 1 | 156.7 → 176.4 | 827,334 → 827,334 | 0 → 0 |
| `ByteSizedEncoderDecoder` | 56 | 56 → 56 | 0 | 0 → 0 | 17 → 17 | 354.5 → 398.7 | 1,019,026 → 1,019,026 | 0 → 0 |
| `resonant-converter` | 245 | 245 → 245 | 0 | 0 → 0 | 31 → 31 | 724.4 → 826.2 | 2,965,727 → 2,965,727 | 0 → 0 |
| `diy-ert` | 202 | 202 → 202 | 0 | 0 → 0 | 170 → 170 | 5,037.5 → 5,200.2 | 71,720,620 → 71,720,620 | 0 → 0 |
| `trailcurrent-tapper` | 114 | 114 → 114 | 0 | 0 → 0 | 41 → 41 | 1,643.6 → 1,753.8 | 5,339,200 → 5,339,200 | 0 → 0 |
| `chaos_papagali` | 89 | 6 → 7 | +1 | 0 → 0 | 7 → 7 | 368.3 → 420.7 | 1,969,124 → 1,969,124 | 199 → 199 |
| `progetto` | 152 | 152 → 152 | 0 | 0 → 0 | 56 → 56 | 1,624.0 → 1,694.5 | 6,082,708 → 6,082,708 | 0 → 0 |
| `skibidi-usb-c-hub` | 89 | 89 → 89 | 0 | 0 → 0 | 26 → 26 | 371.5 → 399.6 | 2,898,267 → 2,898,267 | 0 → 0 |
| `raspberry-pi-power-hub` | 186 | 130 → 130 | 0 | 0 → 0 | 47 → 47 | 577.4 → 658.3 | 4,870,672 → 4,870,672 | 47 → 47 |
| `stm32c5-evaluation-board` | 131 | 52 → 52 | 0 | 0 → 0 | 26 → 26 | 638.3 → 721.6 | 6,606,509 → 6,606,509 | 26 → 26 |
| `HW_Radar` | 241 | 222 → 222 | 0 | 19 → 19 | 51 → 51 | 1,636.6 → 1,750.8 | 4,038,419 → 4,038,419 | 0 → 0 |
| `esp-led-dimmer` | 28 | 28 → 28 | 0 | 0 → 0 | 1 → 1 | 114.3 → 142.5 | 183,198 → 183,198 | 0 → 0 |
| `sht45-qt` | 19 | 15 → 15 | 0 | 4 → 4 | 3 → 3 | 124.6 → 146.0 | 359,966 → 359,966 | 0 → 0 |
| **Total** | 2220 | 1,973 → 1,975 | +2 | 29 → 28 | 654 → 660 | 19,481.7 → 20,869.6 | 148,940,597 → 150,680,689 | 272 → 272 |

## Strata

Each axis groups the same 20 boards independently.

| Axis and stratum (boards) | Available | Clean | Δ clean | Opens | Vias | Wire (mm) | Expansions | New DRC |
|---|---:|---:|---:|---:|---:|---:|---:|---:|
| Origin · real (20) | 2220 | 1,973 → 1,975 | +2 | 29 → 28 | 654 → 660 | 19,481.7 → 20,869.6 | 148,940,597 → 150,680,689 | 272 → 272 |
| Layer count · 2L (15) | 1436 | 1,269 → 1,271 | +2 | 28 → 27 | 464 → 470 | 14,588.4 → 15,519.6 | 111,215,785 → 112,955,817 | 246 → 246 |
| Layer count · 4L (5) | 784 | 704 → 704 | 0 | 1 → 1 | 190 → 190 | 4,893.3 → 5,350.0 | 37,724,812 → 37,724,872 | 26 → 26 |
| Density · high (17) | 2112 | 1,869 → 1,871 | +2 | 25 → 24 | 652 → 658 | 18,059.9 → 19,339.0 | 146,195,749 → 147,935,841 | 272 → 272 |
| Density · medium (3) | 108 | 104 → 104 | 0 | 4 → 4 | 2 → 2 | 1,421.8 → 1,530.6 | 2,744,848 → 2,744,848 | 0 → 0 |
| Pad access · dense-bga-like (6) | 921 | 822 → 822 | 0 | 20 → 20 | 269 → 269 | 7,869.3 → 8,438.3 | 39,599,577 → 39,599,637 | 26 → 26 |
| Pad access · fine-pitch-smd (11) | 1011 | 863 → 865 | +2 | 9 → 8 | 214 → 220 | 5,309.8 → 5,876.9 | 35,702,886 → 37,442,918 | 246 → 246 |
| Pad access · standard-tht (3) | 288 | 288 → 288 | 0 | 0 → 0 | 171 → 171 | 6,302.6 → 6,554.4 | 73,638,134 → 73,638,134 | 0 → 0 |

## Session SHA-256

[results.json](results.json) records the proposal, run timestamps, board and project hashes, scores and expansion components. These digests cover the unmodified session bytes.

| Board | Control 12t | CRTP 12t | CRTP 1t |
|---|---|---|---|
| `stm32_board` | `8850a4761a48480094b46acfe516e72675ab4c4b3eef93b5ba3b37cd65049336` | `f271191721e059203f6d77bc35fb4dd29ed992eec139d5838c06d9c1445c327e` | `f271191721e059203f6d77bc35fb4dd29ed992eec139d5838c06d9c1445c327e` |
| `AnothaOne_2` | `28a5cad6a1f03e2ca07083cc623d9402861b4b982cff155b520a31261ce9fa33` | `e9957c9c58827f3f478412b8e7e15b5f2eeb54c14277c78e4b95b5428528a5d2` | `e9957c9c58827f3f478412b8e7e15b5f2eeb54c14277c78e4b95b5428528a5d2` |
| `Plant1337` | `c1b806bb17fdad4c169b377e0b04cdfbb2743f258141b3f6afc3b7d435fe6808` | `329d1773b6e2cb8ea4d54b331c65f97cc64a5fb5b8ceacee81aa1b9fde96587c` | `329d1773b6e2cb8ea4d54b331c65f97cc64a5fb5b8ceacee81aa1b9fde96587c` |
| `RP2040_Fan_Controller` | `291d9102311e1887ea2d6eda667863c042595bba379fd3f46a48cd467c8bf63a` | `9f675cee6598a97ece1eabdfac699629bc6710cf2ae193b17216c4726b40ed01` | `9f675cee6598a97ece1eabdfac699629bc6710cf2ae193b17216c4726b40ed01` |
| `mfk5` | `82a79bcb3bc1d82c8dda647aafc37dce08bd5ca281f2a2214b08177f161c6306` | `cf4799d58296cbf513cda4f09464513a8e15b4b006862ace4ffc275c63a8e71a` | `cf4799d58296cbf513cda4f09464513a8e15b4b006862ace4ffc275c63a8e71a` |
| `flight_controller_rev2` | `f0c5360dfbe6d80a6f9b07aefc7a2f95ab3daf4920a3bf725a2946952de0867e` | `b810c2e262b1a3bccd8b4adbe4f44627e660fb315a73796cd7f8df35cff3fc39` | `b810c2e262b1a3bccd8b4adbe4f44627e660fb315a73796cd7f8df35cff3fc39` |
| `DoughLee2` | `ff21c29fbe2853f64553cc95c0e829491f693ac0af38d32e95145335bfe58919` | `56e6cae766b599c8c5ab2e0719b38837cb2694237e9b89c71e584c45df533f59` | `56e6cae766b599c8c5ab2e0719b38837cb2694237e9b89c71e584c45df533f59` |
| `mgm210l_sensor` | `11c5158e23178d708575585eae4ce1cb9bfd7b48afaf5759c58480d4dc7e979e` | `470e9e328fb55a2b00d6c26fc90c275e129ab2c6d6810511edb6c8f6aa94ef7b` | `470e9e328fb55a2b00d6c26fc90c275e129ab2c6d6810511edb6c8f6aa94ef7b` |
| `ByteSizedEncoderDecoder` | `b86c7cebc8bf74b1564a2a204e7ef977db7da4535293ce912b72b329b3564c07` | `16e40412c65ca4a7e4d58176ff4e0d30db24e82f241c85a3ad51a487001fdec3` | `16e40412c65ca4a7e4d58176ff4e0d30db24e82f241c85a3ad51a487001fdec3` |
| `resonant-converter` | `d0f91ee3516fd93d14c862dfe92d9099f3f7db216e639ee3e40becc4a2a3efd4` | `bd4ee689f7c04239d22f30d6842b8aa130b47b9803e61f0c2b7ad6b441ad90d6` | `bd4ee689f7c04239d22f30d6842b8aa130b47b9803e61f0c2b7ad6b441ad90d6` |
| `diy-ert` | `031686706b1dfc30a66a8d2dcbed310b406dfb52933bf2aaf6bd3e41375d596c` | `b96f9720a1a786b388251c534b3d68f8a96a281b14d702fcd452c5742af27536` | `b96f9720a1a786b388251c534b3d68f8a96a281b14d702fcd452c5742af27536` |
| `trailcurrent-tapper` | `d9375006e207748fbbfc4c2a4a5d8e20236abbc99848bf81bf605320c51b2f31` | `7f88a57c07638994d82f28e4f0ba59f171647e891673ddd3622c12d434097f7a` | `7f88a57c07638994d82f28e4f0ba59f171647e891673ddd3622c12d434097f7a` |
| `chaos_papagali` | `069cd65060573a98946ab04c3aa75a672904fe7895f4b05d226b4f08c3e28d27` | `b6923422b2e7c963c49143ac699fa00f0d36db60f4b9243ba7ba203b66e777e2` | `b6923422b2e7c963c49143ac699fa00f0d36db60f4b9243ba7ba203b66e777e2` |
| `progetto` | `85125583d35876e8aeb183591458c9c5b5ac8ed43d24af2f8422c3522aff94ee` | `6be7452c6c41ae62908ce920332dfd1ccf2222fd2b7a04534a0437ef03f1f3c5` | `6be7452c6c41ae62908ce920332dfd1ccf2222fd2b7a04534a0437ef03f1f3c5` |
| `skibidi-usb-c-hub` | `4e1f0c822f72da1f19acae4edfd602d21cfc4d803344d60ecf1d82a39b69896b` | `1fefbffe95ed24721206b359b2d2a37ddb5cad78e4881dbe44a424033d5a7efb` | `1fefbffe95ed24721206b359b2d2a37ddb5cad78e4881dbe44a424033d5a7efb` |
| `raspberry-pi-power-hub` | `5afffb7d7f8cc7c588d1f83a07497624879ee85ea87bec25af77d8422c582002` | `85c5ea844aa47690e6d54c962c08cb1cdb001b122b995ab04ae09d07ef203df8` | `85c5ea844aa47690e6d54c962c08cb1cdb001b122b995ab04ae09d07ef203df8` |
| `stm32c5-evaluation-board` | `c6e4bc1374f8287d917c3c6fbd6a06528d9d844173bda3b682fa125bf3583457` | `45e9a2f15b62ca12717c4f8ee7bcce383e1f478660f17a4725b95e9860ea32e1` | `45e9a2f15b62ca12717c4f8ee7bcce383e1f478660f17a4725b95e9860ea32e1` |
| `HW_Radar` | `4ad894c37f3350589e6656b468d94aa776401b68ca06dbfe95ba51338a1e41d4` | `e3576e6dff723fc09a662051fa7b1f60cbbce2b06f9667324c301804f665b84c` | `e3576e6dff723fc09a662051fa7b1f60cbbce2b06f9667324c301804f665b84c` |
| `esp-led-dimmer` | `88cbee54b795f5fd6efbfc2ff8975fe775811a1534c1f604bdcb206194ca61b9` | `a02634f19c26c13ae9cea59a703c651e89127646af661d4684062bb99124114d` | `a02634f19c26c13ae9cea59a703c651e89127646af661d4684062bb99124114d` |
| `sht45-qt` | `cb77d63e26e34d2a2ab30ad0c0a6f968e51ffd73c4362293683263be6d2a42f4` | `dbaf34d3e82dce24a6daa7bd511446952160c2a101695264d0c511aeea292915` | `dbaf34d3e82dce24a6daa7bd511446952160c2a101695264d0c511aeea292915` |
