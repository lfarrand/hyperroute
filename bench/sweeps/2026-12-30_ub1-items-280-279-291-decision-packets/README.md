# Items 280, 279 and 291 on the public KiCad boards

**Measured on Linux `ub-1` — functional set sizes, read-only invariants, determinism, pass coverage, and KiCad 10.0.9 DRC verification only (no PC speed claim; Item 291's `< 2%` overhead timing claim stays for StudyPC).**

## Decisions for Lee

- **280.** 17 of 29 boards offered a choice. Only 12 boards returned one choice, below the removal threshold of 25. Across 56 sessions, KiCad found no new violations. 21 boards offered fewer vias and 9 offered more completed connections than a plain route. The ship decision remains open.
- **279.** The draft reached neither the session nor the board in these 5 cases. **The ordinary command wrote a session in all five cases.** If zero file creation is a release requirement, the pinned implementation fails it. The live dialog offered only Close. Lee’s usefulness review on ten connections of his own boards remains open.
- **291.** The profiles cover all 40 negotiation passes across the two boards at each thread count. Session bytes, expansion counts and wave order agree across all four settings per board. The exclusive timing gate remains open.

## Reproduction and scoring

Commit `2829a362f608ff4308aba81e9cd347aa33ee9af8`, Linux x86-64, GCC 14.3.0, CMake Release, `KR_BUILD_TESTS=OFF`, KiCad and pcbnew 10.0.9. All 21 KRT PCB files were hydrated (zero pointers). The demo list is `tools/bench.py`’s `DEMOS`. The four fb_t2q boards count separately.

For each source, use `tools/kicad_roundtrip.py`’s `prepare` with pcbnew, stripping tracks, vias and pours. Keep the stem for both DSN and SES and use `project_rules` from the source. Each JSON row records the arguments. The DSN header includes its export location, so moving the export can change the DSN hash. The session includes basenames. Use separate output directories per run.

Use `hyperroute --input STEM.dsn --output STEM.ses --report report.json --threads N --progress` with those rules and the options below. No time or expansion cap was set for 280 or 291. The four-thread ecc83-pp Pareto run under `strace -f -e trace=network` produced only process exits, zero network calls. IPC uses local KiCad sockets. The record tests read local files only.

Routed counts are HyperRoute connections before import. For DRC, import each distinct output under test with `import_ses`, copying project rules, then run KiCad CLI through `drc`. Compare against the stripped board with `new_violations` by type and item identity, preserving multiplicity. Existing violations and open connections are separate from new violations. The JSON retains both DRC totals and KiCad’s reported unconnected count, which may be capped.

## 280 · Four-attempt portfolio

Twelve boards returned one member, eight returned two, eight returned three and one returned four. The size depends on the portfolio. Four attempts match the plugin’s high-completeness preset.

**Default** is a separate one-thread run without either portfolio option. Its counts match attempt 0. **Automatic** is the winner of a four-thread `--portfolio 4` run. Adding `--portfolio-pareto` preserved the automatic output byte for byte on all 29 boards. The first pair of deltas below compares each member with the plain default. The second compares it with the automatic portfolio winner.

**What manual selection adds.** Against plain routing, 17 boards offered a via reduction without losing completion. Against the automatic portfolio winner, 9 boards offered a lower via count. Every such choice gave up at least one connection. No member improved completion over the winner. On ColdFire, for example, choosing 237 vias instead of 359 leaves three additional connections open.

The JSON joins `portfolio_pareto.frontier` to `portfolio.attempts` by index for expansions. Eligible routes pass the router’s clearance and connectivity checks. Fewer opens, fewer vias and shorter length are preferred. Equal triples retain the lowest attempt index. Automatic ranking uses micrometre ties. We checked each embedded session’s UTF-8 bytes against its reported digest and imported each session separately. The six rows marked yes in the final column repeated the complete frontier at one thread, including order, session bytes, metrics and expansions. A dash denotes no repeat.

| Board | Default routed | Vias | Length mm | Default SES SHA-256 | Set size | Lower vias | More routed | 1t = 4t |
|---|---:|---:|---:|---|---:|---|---|---|
| `ecc83-pp` | 20/20 | 0 | 206.036 | `5ac6e1e20abe486347c8f10d15136b868023756557adbb64b31f54026f116056` | 1 | no | no | — |
| `interf_u` | 198/200 | 86 | 4698.266 | `4eac340394912ca1fc47462b57f376296cb0957b4af1f48e257ad20cc7c6f6ff` | 3 | yes | no | yes |
| `pic_programmer` | 125/125 | 4 | 1781.501 | `b322b8dbcba09e189d7fa123f7670eb469cb0aea5f526942b3150e0c61993107` | 3 | yes | no | yes |
| `StickHub` | 222/226 | 50 | 520.746 | `49109c462cdea6b306a6fde37a4fd788804256530d4a1bc13c5497bfe17396b8` | 2 | yes | yes | yes |
| `multichannel_mixer-unrouted` | 160/160 | 38 | 1644.392 | `624e8084bcdd8b091622f73e219ab0f8a8d9d0f4e342071849d03ab1663ed485` | 1 | yes | no | — |
| `complex_hierarchy` | 112/112 | 1 | 1172.677 | `14f6a629341c598c650bf44321674a20bbf0477847afe02422dd66e49c9abf12` | 2 | yes | no | yes |
| `kit-dev-coldfire-xilinx_5213` | 534/534 | 359 | 8702.805 | `17f4e0bcff0ebc8f937d745b8807561e220ea5644ef366f02c1aaf47ff121390` | 4 | yes | no | yes |
| `video` | 1434/1458 | 927 | 33488.624 | `355cc5450a1dc9926e320e912fff4fad2b31cf2dfa72fc722e4034d4146679cd` | 3 | yes | no | yes |
| `cap_chain` | 4/4 | 0 | 26.911 | `024ff4874f0030f0f054890a6edb29e4a9ba723dc0d5c72886469972311215a2` | 1 | no | no | — |
| `esp_prog` | 45/46 | 14 | 274.502 | `2af46792f43e7e1b599478d67b0254982ccab429274085b86cda5558aa73375c` | 1 | no | no | — |
| `fb_t2q_fresh` | 115/139 | 124 | 1038.252 | `5e640224a63fd10a7ebbf4a651b32a50f17447823ca31a939ed2f6b078093d81` | 2 | yes | yes | — |
| `fb_t2q_human` | 118/139 | 115 | 1033.195 | `f0aa971844284160bd9cf02d60dc3e23b6186e1d0bde45e0b66769ebab79a8f8` | 1 | yes | no | — |
| `fb_t2q_pairs` | 115/139 | 124 | 1038.252 | `89500748628d62e1b1bd109f2e3d4e151216dff6877850d75f01972c5803ff29` | 2 | yes | yes | — |
| `fb_t2q_pairs2` | 118/139 | 103 | 981.249 | `5c25823320491e6b679474251f72ec136157529ac364dfe3aedbfcd08596b3cd` | 1 | yes | yes | — |
| `flat_hierarchy` | 127/127 | 2 | 1813.623 | `c98734013d5dfea28ef4faf7f3471f1c71438538b37153248cae20c7bec38729` | 1 | yes | no | — |
| `glasgow_revC` | 807/879 | 266 | 3471.486 | `43b00beb142b84aec5b15c74154e1460c69a4c1fdd0a9c7f58a9b14d6f4c7ad0` | 2 | yes | yes | — |
| `haasoscope_pro_max_test` | 336/544 | 173 | 2985.391 | `ff710888e50cec55509869ceb05a91d4ac98cd5885fbc266e94577022d29b35f` | 3 | no | yes | — |
| `lvds_converter_dualclk` | 54/54 | 17 | 431.850 | `8f4493e169730e9d9627551d21bb52fb9d9a0e260dc21c524ce62c7498c8a15a` | 2 | yes | no | — |
| `orangecrab_ext_pll` | 547/740 | 124 | 1444.178 | `8a41b844722e01f4c08e53fc6dbdfa3778823b4db996770377979dbafac74422` | 3 | yes | yes | — |
| `qfn_csi_underpad_diff` | 4/4 | 3 | 74.174 | `83f91e23ce3360f2491a458134218423978f507b4e5ad52cccdea36f43354edc` | 1 | no | no | — |
| `qfn_diffpair_escape` | 1/1 | 0 | 0.300 | `fc071c4d42d217e474475a4ed256bc1246602557e92465888d8aed587e6a9489` | 1 | no | no | — |
| `qfn_interior_pads` | 3/3 | 0 | 1.431 | `8dc7bf63837fe4a92a35c8a8beb6b98e4aa031ab8f50d8e3d7cb527765e9d4b9` | 1 | no | no | — |
| `qfn_underpad_coupling` | 0/0 | 0 | 0.000 | `36097d1896f2e6a71f23eb783390a9502bae3cda5d6c2d2fecb8ae4bf4db1770` | 1 | no | no | — |
| `rp2350_fpga_eensy_prePlane` | 193/241 | 79 | 756.823 | `edec6f97ff12070bef98831f73b9ee48655aa22f377a7e38fd5c460e2ab41410` | 2 | yes | yes | — |
| `sonde_u` | 66/66 | 3 | 527.658 | `314c0e8d05f116f32c562cfd750d039b8a2e46aa558ea1aedb876acf60fa2a1c` | 2 | yes | no | — |
| `splitflap_driver` | 201/201 | 96 | 2530.359 | `b2b6f69af4c7db18c74f09c47514a8746a9b785edde4765ea2dcbe35e41ca438` | 3 | yes | no | — |
| `tigard` | 311/311 | 108 | 1614.741 | `44731192382d98601652b55e49cd2f7bfec791805bd91e08b2e3643e5f5f979c` | 3 | yes | no | — |
| `ulx3s` | 693/831 | 256 | 4229.524 | `151d6b499988643bae34ba44378c1beb72552dec11bc9376f2813cf5ecbaa479` | 3 | yes | yes | — |
| `watchy` | 178/192 | 73 | 688.060 | `178cec1a3b3d28434b67c1b082b2ced017f5a45ab5017620cef128b036f79a49` | 1 | yes | no | — |

### All retained members

A star marks the automatic selection. Default length above uses the CLI’s millimetres rounded to three decimals. Frontier lengths below use its integer nanometres.

| Board | Attempt | Routed | Vias | Length nm | Expansions | Δ routed | Δ vias | Δ routed vs auto | Δ vias vs auto | New DRC | SES SHA-256 |
|---|---:|---:|---:|---:|---:|---:|---:|---:|---:|---:|---|
| `ecc83-pp` | 0 ★ | 20/20 | 0 | 206036135 | 51955 | +0 | +0 | +0 | +0 | 0 | `5ac6e1e20abe486347c8f10d15136b868023756557adbb64b31f54026f116056` |
| `interf_u` | 0 ★ | 198/200 | 86 | 4698266308 | 32889047 | +0 | +0 | +0 | +0 | 0 | `4eac340394912ca1fc47462b57f376296cb0957b4af1f48e257ad20cc7c6f6ff` |
| `interf_u` | 2 | 197/200 | 66 | 4826752674 | 40398623 | -1 | -20 | -1 | -20 | 0 | `b4231ad47574c9dd90426cbd72617273dc9645e8dabe98cfba5e80112d1d0c5c` |
| `interf_u` | 3 | 197/200 | 68 | 4802645108 | 28116791 | -1 | -18 | -1 | -18 | 0 | `3a56223194b4ef585db374c1b02bc4004b529f09c321d5349262706eb2c9e18d` |
| `pic_programmer` | 2 ★ | 125/125 | 1 | 1833686636 | 3103714 | +0 | -3 | +0 | +0 | 0 | `452bd87a4e60484519dec0855e7c2775787cf3cd9238bb239f12f64565b274af` |
| `pic_programmer` | 3 | 125/125 | 2 | 1801808994 | 6247232 | +0 | -2 | +0 | +1 | 0 | `988adb626c8c883a46662149c324e4caebda320b11c6d0f33e42e7bd7e8c26b2` |
| `pic_programmer` | 0 | 125/125 | 4 | 1781501078 | 3247439 | +0 | +0 | +0 | +3 | 0 | `b322b8dbcba09e189d7fa123f7670eb469cb0aea5f526942b3150e0c61993107` |
| `StickHub` | 3 ★ | 223/226 | 44 | 532394128 | 3739212 | +1 | -6 | +0 | +0 | 0 | `a207f98a086ee5585be34182e9cce23705895e4774cae2ff8bff009a0cab05e9` |
| `StickHub` | 0 | 222/226 | 50 | 520746327 | 8840897 | +0 | +0 | -1 | +6 | 0 | `49109c462cdea6b306a6fde37a4fd788804256530d4a1bc13c5497bfe17396b8` |
| `multichannel_mixer-unrouted` | 2 ★ | 160/160 | 36 | 1633744473 | 4402832 | +0 | -2 | +0 | +0 | 0 | `f46a35fb0586513d52c691512e3f252960b2a0c23fc728e602744489d3b25fdc` |
| `complex_hierarchy` | 3 ★ | 112/112 | 0 | 1191136109 | 1025011 | +0 | -1 | +0 | +0 | 0 | `588de533973640ae7eb8cc0a093ff9d5e1ecedd6156633e1b44c9eff53e19c35` |
| `complex_hierarchy` | 0 | 112/112 | 1 | 1172676783 | 1029658 | +0 | +0 | +0 | +1 | 0 | `14f6a629341c598c650bf44321674a20bbf0477847afe02422dd66e49c9abf12` |
| `kit-dev-coldfire-xilinx_5213` | 0 ★ | 534/534 | 359 | 8702804786 | 251654514 | +0 | +0 | +0 | +0 | 0 | `17f4e0bcff0ebc8f937d745b8807561e220ea5644ef366f02c1aaf47ff121390` |
| `kit-dev-coldfire-xilinx_5213` | 3 | 534/534 | 368 | 8606828689 | 171219596 | +0 | +9 | +0 | +9 | 0 | `aefed508936a324591a5fddc36e859473242ac63c26c8a0e0592b2726f03146a` |
| `kit-dev-coldfire-xilinx_5213` | 2 | 532/534 | 348 | 8456881907 | 292419262 | -2 | -11 | -2 | -11 | 0 | `8b6c0787516e0d2207dbf9bcd3da9e96dad489829146d387957bfa099824caca` |
| `kit-dev-coldfire-xilinx_5213` | 1 | 531/534 | 237 | 8066335641 | 178431065 | -3 | -122 | -3 | -122 | 0 | `98d150414ae3f7774066ee81bc99ba5f11ec0c766ba4d17f2a78e868f0491a64` |
| `video` | 0 ★ | 1434/1458 | 927 | 33488623703 | 1003230893 | +0 | +0 | +0 | +0 | 0 | `355cc5450a1dc9926e320e912fff4fad2b31cf2dfa72fc722e4034d4146679cd` |
| `video` | 3 | 1426/1458 | 900 | 33117580678 | 812130757 | -8 | -27 | -8 | -27 | 0 | `69cc98e75b3b544ec79585eb13026296fdd29b9d731522d25ae03b0283c4252e` |
| `video` | 1 | 1420/1458 | 914 | 32001277122 | 875300682 | -14 | -13 | -14 | -13 | 0 | `8ef5c84a6829fcd27156270e514cc95cb5b6960ab4d9f0b514f0ee15fe1067ae` |
| `cap_chain` | 0 ★ | 4/4 | 0 | 26911270 | 3252 | +0 | +0 | +0 | +0 | 0 | `024ff4874f0030f0f054890a6edb29e4a9ba723dc0d5c72886469972311215a2` |
| `esp_prog` | 3 ★ | 45/46 | 14 | 251233427 | 881619 | +0 | +0 | +0 | +0 | 0 | `1e6dc4d2a0b3e93359f93a6f97e7cb3352cc66fb0e721438fd7a908d48b9bb96` |
| `fb_t2q_fresh` | 3 ★ | 121/139 | 124 | 1038892442 | 146260031 | +6 | +0 | +0 | +0 | 0 | `98b606c2e45471151ecad16525dcd46c7c5ae651ba7d1cc5d9ef9572ad42a422` |
| `fb_t2q_fresh` | 2 | 117/139 | 123 | 1002442709 | 168314155 | +2 | -1 | -4 | -1 | 0 | `5871892479a93b80369cb8d1cb0a3a26d013c592a4480b515a0dac4fa0501279` |
| `fb_t2q_human` | 3 ★ | 118/139 | 100 | 893902146 | 157968905 | +0 | -15 | +0 | +0 | 0 | `841e98094d6ca323a99f4d4439c79381e45a3d7f556b0bb340b5669d5ed26036` |
| `fb_t2q_pairs` | 3 ★ | 121/139 | 124 | 1038892442 | 146260031 | +6 | +0 | +0 | +0 | 0 | `cb62e82ae1c45d6b67ba37b83111c771fd04671ced971f6b67be3187198c66cf` |
| `fb_t2q_pairs` | 2 | 117/139 | 123 | 1002442709 | 168314155 | +2 | -1 | -4 | -1 | 0 | `5c2743d0d02b65554063550cbf16d371edfc89e85920bde79e137f5791da1590` |
| `fb_t2q_pairs2` | 3 ★ | 119/139 | 97 | 978184780 | 141859070 | +1 | -6 | +0 | +0 | 0 | `8d94850650735dabcb4e3b0f4dfa97f801255f3f03116cec17012a57b973eebd` |
| `flat_hierarchy` | 3 ★ | 127/127 | 1 | 1717386081 | 5596203 | +0 | -1 | +0 | +0 | 0 | `9114a8317f65ddfce5fb6e78bc19a154c88eb6db58c60e9aa6970ac9cdae5012` |
| `glasgow_revC` | 3 ★ | 809/879 | 263 | 3545322936 | 352593213 | +2 | -3 | +0 | +0 | 0 | `e84eabe8232e99e29dcca1b445251dba8a69bd1b8ce9dd0732dc9d4e77530ce9` |
| `glasgow_revC` | 0 | 807/879 | 266 | 3471486374 | 233218779 | +0 | +0 | -2 | +3 | 0 | `43b00beb142b84aec5b15c74154e1460c69a4c1fdd0a9c7f58a9b14d6f4c7ad0` |
| `haasoscope_pro_max_test` | 3 ★ | 346/544 | 187 | 2943068449 | 831289797 | +10 | +14 | +0 | +0 | 0 | `e946ae74f584feac926b5cd225361e7e208375170a9e17d2692f93bce63701ab` |
| `haasoscope_pro_max_test` | 2 | 337/544 | 177 | 2813281963 | 1830701704 | +1 | +4 | -9 | -10 | 0 | `1dff8463e03fb5dc27a3577c6c940979281d6bda177b9aa881c5abf54993cda7` |
| `haasoscope_pro_max_test` | 0 | 336/544 | 173 | 2985390692 | 2046280318 | +0 | +0 | -10 | -14 | 0 | `ff710888e50cec55509869ceb05a91d4ac98cd5885fbc266e94577022d29b35f` |
| `lvds_converter_dualclk` | 3 ★ | 54/54 | 12 | 472012630 | 1533800 | +0 | -5 | +0 | +0 | 0 | `9ab63eb1f062810fa000bc8f42e35a132fd1f0fbb538ad63c52e6631ad812764` |
| `lvds_converter_dualclk` | 0 | 54/54 | 17 | 431850393 | 1547820 | +0 | +0 | +0 | +5 | 0 | `8f4493e169730e9d9627551d21bb52fb9d9a0e260dc21c524ce62c7498c8a15a` |
| `orangecrab_ext_pll` | 3 ★ | 552/740 | 143 | 1464913580 | 177726663 | +5 | +19 | +0 | +0 | 0 | `41d6ede8b98a25c103cadf8060174efcb961f182f56582e055d5534079275668` |
| `orangecrab_ext_pll` | 0 | 547/740 | 124 | 1444177530 | 220780953 | +0 | +0 | -5 | -19 | 0 | `8a41b844722e01f4c08e53fc6dbdfa3778823b4db996770377979dbafac74422` |
| `orangecrab_ext_pll` | 2 | 539/740 | 123 | 1360602887 | 223959175 | -8 | -1 | -13 | -20 | 0 | `bcbd6eec46a32429deff7fa7c93dff7bed3e078505f6e727cd6d8b05b9458fab` |
| `qfn_csi_underpad_diff` | 0 ★ | 4/4 | 3 | 74174221 | 1511886 | +0 | +0 | +0 | +0 | 0 | `83f91e23ce3360f2491a458134218423978f507b4e5ad52cccdea36f43354edc` |
| `qfn_diffpair_escape` | 0 ★ | 1/1 | 0 | 300000 | 4 | +0 | +0 | +0 | +0 | 0 | `fc071c4d42d217e474475a4ed256bc1246602557e92465888d8aed587e6a9489` |
| `qfn_interior_pads` | 0 ★ | 3/3 | 0 | 1431371 | 38 | +0 | +0 | +0 | +0 | 0 | `8dc7bf63837fe4a92a35c8a8beb6b98e4aa031ab8f50d8e3d7cb527765e9d4b9` |
| `qfn_underpad_coupling` | 0 ★ | 0/0 | 0 | 0 | 0 | +0 | +0 | +0 | +0 | 0 | `36097d1896f2e6a71f23eb783390a9502bae3cda5d6c2d2fecb8ae4bf4db1770` |
| `rp2350_fpga_eensy_prePlane` | 2 ★ | 197/241 | 80 | 795308728 | 94622635 | +4 | +1 | +0 | +0 | 0 | `12ffb4dd48ab72ff4e40b533724ff733ab7318216e544f16a0b31c78d34dada9` |
| `rp2350_fpga_eensy_prePlane` | 3 | 196/241 | 72 | 747691216 | 84864501 | +3 | -7 | -1 | -8 | 0 | `e68296703e1865d3bccf0dd87f25eb83dc17d1e14511ec7d130ade558210b801` |
| `sonde_u` | 2 ★ | 66/66 | 2 | 529062419 | 1226124 | +0 | -1 | +0 | +0 | 0 | `7dd4c344549f326ae69aff58a918fb941e4eb972780bb825092b0c39afea1571` |
| `sonde_u` | 3 | 66/66 | 3 | 516892044 | 1178302 | +0 | +0 | +0 | +1 | 0 | `8d3f279ce3a5c17a08861f7aa524e3c52158bc8adc8f6200fdfa1122bb9d6b9c` |
| `splitflap_driver` | 2 ★ | 201/201 | 87 | 2613296348 | 13482726 | +0 | -9 | +0 | +0 | 0 | `1b19b7c0d0953483e196577035119965af5a5f0644958f49b3c09b64b27ce5c2` |
| `splitflap_driver` | 0 | 201/201 | 96 | 2530359426 | 9764432 | +0 | +0 | +0 | +9 | 0 | `b2b6f69af4c7db18c74f09c47514a8746a9b785edde4765ea2dcbe35e41ca438` |
| `splitflap_driver` | 3 | 201/201 | 107 | 2479544324 | 8992001 | +0 | +11 | +0 | +20 | 0 | `e5df7a3d952102ec8ec99656b286e62a2391e15e27bb81af023de8fe0dfdf925` |
| `tigard` | 2 ★ | 311/311 | 95 | 1797503119 | 28143231 | +0 | -13 | +0 | +0 | 0 | `d4ccdc5bf55f9ecc472c3d56e95b0814b56e1b9583d81bffdfb1792166dc2730` |
| `tigard` | 3 | 311/311 | 96 | 1741402849 | 18919801 | +0 | -12 | +0 | +1 | 0 | `24f8e00b46292a9bda95067cb708daff13aa4e08b94b24d54b965f70efd4996f` |
| `tigard` | 0 | 311/311 | 108 | 1614741370 | 16395620 | +0 | +0 | +0 | +13 | 0 | `44731192382d98601652b55e49cd2f7bfec791805bd91e08b2e3643e5f5f979c` |
| `ulx3s` | 3 ★ | 707/831 | 264 | 4584451807 | 376483703 | +14 | +8 | +0 | +0 | 0 | `3ed6699353096d92a7d202499872fa3f8bdd7806681cff3d9d53011210ab5c60` |
| `ulx3s` | 2 | 694/831 | 249 | 4343816342 | 630213874 | +1 | -7 | -13 | -15 | 0 | `9da7b6dd375ff7d56d51f0583522c7bc6c3a3c3b9fbb96e239f278aa4b6b0731` |
| `ulx3s` | 0 | 693/831 | 256 | 4229524237 | 502891487 | +0 | +0 | -14 | -8 | 0 | `151d6b499988643bae34ba44378c1beb72552dec11bc9376f2813cf5ecbaa479` |
| `watchy` | 3 ★ | 178/192 | 71 | 681441752 | 5925670 | +0 | -2 | +0 | +0 | 0 | `280930f83dc4624a999f6c88578543a603bd1a673ebfa58dce36a67444b34019` |

## 279 · Live display and file writes

The live action was `hr_core.run` for `route_unrouted` with `LiveBoard`, preview enabled, a real PCB Editor under Xvfb and the wxPython conflict dialog. Use stripped copies, `--max-iterations 1 --repair-rounds 0 --no-cleanup --grid-um 250` and the first reported open net with a marked path. These deliberately bounded routes exercise open connections. They do not measure default completion. The synthetic case uses ordinary routing defaults on a 20 × 10 mm two-layer board, net A between 1.6 mm through pads at (2, −3) and (18, −3) mm, with a 2.4 mm square track and via keepout centred on A2 on both layers.

| Board | Net | Endpoints | Marks | Preview 1t = 4t SHA-256 | Normal SES | Strict SES | Apply | Undo |
|---|---|---|---:|---|---|---|---|---|
| `kit-dev-coldfire-xilinx_5213` | `/ALLPST` | `ALLPST101-1` to `U102-86` | 3 | `a4229a769b53625807895e9d9822a15585db06f18597732f49f8ed7cf4e9a142` | written | absent | refused | intact |
| `interf_u` | `/BIT0` | `P1-2` to `U9-D12` | 2 | `f5193eee564e7a159fd12d8af3b5f86045c5749cac4729b3c83ebad7f66d0c45` | written | absent | refused | intact |
| `StickHub` | `+5V` | `J7-1` to `C18-1` | 1 | `a106f3ce97e7b5b823507418f1e2b1e4f7a66ce94c103d372a3310198e24434f` | written | absent | refused | intact |
| `video` | `+5V` | `BUS1-A5` to `U10-57` | 37 | `12946328950a0e1c69c9409001cd03103010466620ace4e7c073467cc3ea3b65` | written | absent | refused | intact |
| `stop` | `A` | `A2-1` to `A1-1` | 1 | `e7303f99ec570a20a294b255128486dd3d8485fe14374d4ac5130941a365cfb1` | written | absent | refused | intact |

The five cases produced 44 markers. Each marker lies on a segment of its draft or at a layer transition. The one-thread plugin and four-thread CLI used the same exported DSN. Compare the exact bytes of the `conflict_preview` JSON object, excluding report timings and file names. The draft’s ordered vertices and markers use DSN micrometres with Y increasing upwards. The JSON includes the object and a second digest of its compact, sorted-key Python JSON representation. The measurements array follows marker order.

The stock preview function checks the increase in `verify_routes` findings per unordered net pair against marker counts. Markers give the verifier witness on the proposed path. An outside-outline marker uses a segment endpoint and a signed distance. The CLI omits distances. For the separate measurement replay, compile a temporary copy of `conflict_path_preview.cpp` with the same Release flags, linking its object before the unchanged core archive. In `Checks::count`, log only emitted witnesses. For static hits take `ClearanceHit.distance` and `required`. For routed copper use shape distance and the larger routed clearance, or for a bore use point-to-shape distance less drill radius and the hole clearance. Keep the final search iteration and subtract actual from required in marker order. The replay had to match the stock preview bytes and SES exactly. A zero distance denotes contact. The reported deficit includes the verifier margin.

Before preview, create two opposite 1 µm moves of the same footprint using `tools/ipc_headless_check.py`. Record its live fingerprint after each. After the dialog, the second fingerprint must still match. One Undo must reach the first and one Redo must recover the second. Compare the open file’s SHA-256 before and after as well. The dialog contained only Close. Supplying its scene to `RoutePreviewController` raised the read-only refusal.

**File boundary.** `--preview-conflicts NET` requires a report and an output path. The plugin checks for a session before dispatching the read-only scene. The ordinary session matched the no-preview control byte for byte. Each imported with zero new KiCad violations. A file trace on the strict synthetic case showed only a report creation. On these incomplete routes, adding `--require-complete` preserved the draft and left no output session (exit 2). Omitting the report was rejected (exit 64) without creating a session. A complete route can still write a session with that flag.

## 291 · Wide-batch passes

Generate `video-4x` with `tools/tiled_video.py` from the installed video demo. The PCB and project match its pinned hashes. Run `--wide-batch --profile-nets` at one and four threads with and without `--profile-corridors`. For each board the four sessions compared byte for byte, so the one-thread enabled import checks all four. The four-thread enabled video-4x session was also imported independently.

| Board | Routed | Expansions | Covered per enabled run | New DRC | All four SES SHA-256 |
|---|---:|---:|---:|---:|---|
| `video-4x` | 5650/5832 | 5638682057 | 20/20 | 0 | `fcf437fbbcb545c77a0421f5f833e90080aae83e62dac63cf3d54949f2e1578a` |
| `kit-dev-coldfire-xilinx_5213` | 534/534 | 251654514 | 20/20 | 0 | `17f4e0bcff0ebc8f937d745b8807561e220ea5644ef366f02c1aaf47ff121390` |

Read each consecutive `negotiate N` phase. The search and expansion partitions must sum to their totals, and corridor expansions across all three domains must equal phase expansions. Compare the full ordered `waves` arrays in all four runs and the full `corridors` objects in both enabled runs. Per-pass hashes use compact sorted-key JSON, preserving array order. Run hashes cover the ordered array of those hashes. The CLI exposes aggregate corridor statistics and ordered wave entries. Individual footprint records are internal. Their merge by pass order, attempt phase and sequence was checked in `GridRouter::merge_corridor_batch` in `src/router_negotiate.cpp`.

Run the offline checks with `pytest tests/python/test_items_280_279_291_records.py`.
