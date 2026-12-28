# Item 408. Default routing on 29 boards

27 December 2026. We compared Item 408 with `main` at `3fbd1cfd2fd2b0a3483b3704f2202c62dcefa51d`.
The candidate `src` tree hash is `0c3dcdb85b030940ed1394d01e604fc7e22c362a`.
The candidate `include` tree hash is `450b54ad45f3d189b66c05f95456d593f7a82bc5`.
Both builds used `g++-13 (Ubuntu 13.3.0-6ubuntu2~24.04.2) 13.3.0` with `-O3 -DNDEBUG -Werror -ffp-contract=off` on WSL2 (`AMD Ryzen 9 9950X3D2`).
The PC was in use. This check makes no speed claim.

- Base binary SHA-256: `bf3b37852879dd3469d6d82dfcecca98886e6649075b5d529fe1dc2a6a2c6db7`
- Item 408 binary SHA-256: `bf377c41430c90f278bab8eca5623489a1367c00f69f5d0c8a3b9d5fe0143e5d`

KiCad `10.0.9` (`pcbnew` `10.0.9-10.0.9~ubuntu24.04.1`) exported one DSN file for each board.
Both builds used the same DSN file, project rules, ordinary pages and default thread count.
Each build wrote `<board>.ses` to its own directory with no xSignal definitions.
We compared every byte of each session file.
We imported each Item 408 session into the stripped board and compared KiCad DRC violations before and after import.

The session bytes, exit codes, connection counts, search counts and expansion counts agree on all 29 boards.
Both builds used `5,000,294,914` total expansions. KiCad `10.0.9` found `0` new DRC violations on all 29 boards.
Each row gives the common result for both builds and the DRC change for Item 408.
The connection counts come from the router.

| Suite | Board | Routed / total | Expansions | New DRC errors | Session SHA-256 |
| --- | --- | ---: | ---: | ---: | --- |
| demo | `ecc83-pp` | 20/20 | 51955 | 0 | `5ac6e1e20abe486347c8f10d15136b868023756557adbb64b31f54026f116056` |
| demo | `interf_u` | 198/200 | 32889047 | 0 | `4eac340394912ca1fc47462b57f376296cb0957b4af1f48e257ad20cc7c6f6ff` |
| demo | `pic_programmer` | 125/125 | 3247439 | 0 | `b322b8dbcba09e189d7fa123f7670eb469cb0aea5f526942b3150e0c61993107` |
| demo | `StickHub` | 222/226 | 8840897 | 0 | `49109c462cdea6b306a6fde37a4fd788804256530d4a1bc13c5497bfe17396b8` |
| demo | `multichannel_mixer-unrouted` | 160/160 | 4342918 | 0 | `624e8084bcdd8b091622f73e219ab0f8a8d9d0f4e342071849d03ab1663ed485` |
| demo | `complex_hierarchy` | 112/112 | 1029658 | 0 | `14f6a629341c598c650bf44321674a20bbf0477847afe02422dd66e49c9abf12` |
| demo | `kit-dev-coldfire-xilinx_5213` | 534/534 | 251654514 | 0 | `17f4e0bcff0ebc8f937d745b8807561e220ea5644ef366f02c1aaf47ff121390` |
| demo | `video` | 1434/1458 | 1003230893 | 0 | `355cc5450a1dc9926e320e912fff4fad2b31cf2dfa72fc722e4034d4146679cd` |
| krt | `cap_chain` | 4/4 | 3252 | 0 | `024ff4874f0030f0f054890a6edb29e4a9ba723dc0d5c72886469972311215a2` |
| krt | `esp_prog` | 45/46 | 882569 | 0 | `2af46792f43e7e1b599478d67b0254982ccab429274085b86cda5558aa73375c` |
| krt | `fb_t2q_fresh` | 115/139 | 155665937 | 0 | `5e640224a63fd10a7ebbf4a651b32a50f17447823ca31a939ed2f6b078093d81` |
| krt | `fb_t2q_human` | 118/139 | 127439869 | 0 | `f0aa971844284160bd9cf02d60dc3e23b6186e1d0bde45e0b66769ebab79a8f8` |
| krt | `fb_t2q_pairs` | 115/139 | 155665937 | 0 | `89500748628d62e1b1bd109f2e3d4e151216dff6877850d75f01972c5803ff29` |
| krt | `fb_t2q_pairs2` | 118/139 | 117590150 | 0 | `5c25823320491e6b679474251f72ec136157529ac364dfe3aedbfcd08596b3cd` |
| krt | `flat_hierarchy` | 127/127 | 5283367 | 0 | `c98734013d5dfea28ef4faf7f3471f1c71438538b37153248cae20c7bec38729` |
| krt | `glasgow_revC` | 807/879 | 229017623 | 0 | `43b00beb142b84aec5b15c74154e1460c69a4c1fdd0a9c7f58a9b14d6f4c7ad0` |
| krt | `haasoscope_pro_max_test` | 336/544 | 2043978323 | 0 | `ff710888e50cec55509869ceb05a91d4ac98cd5885fbc266e94577022d29b35f` |
| krt | `lvds_converter_dualclk` | 54/54 | 1547820 | 0 | `8f4493e169730e9d9627551d21bb52fb9d9a0e260dc21c524ce62c7498c8a15a` |
| krt | `orangecrab_ext_pll` | 547/740 | 220168196 | 0 | `8a41b844722e01f4c08e53fc6dbdfa3778823b4db996770377979dbafac74422` |
| krt | `qfn_csi_underpad_diff` | 4/4 | 1511886 | 0 | `83f91e23ce3360f2491a458134218423978f507b4e5ad52cccdea36f43354edc` |
| krt | `qfn_diffpair_escape` | 1/1 | 4 | 0 | `fc071c4d42d217e474475a4ed256bc1246602557e92465888d8aed587e6a9489` |
| krt | `qfn_interior_pads` | 3/3 | 38 | 0 | `8dc7bf63837fe4a92a35c8a8beb6b98e4aa031ab8f50d8e3d7cb527765e9d4b9` |
| krt | `qfn_underpad_coupling` | 0/0 | 0 | 0 | `36097d1896f2e6a71f23eb783390a9502bae3cda5d6c2d2fecb8ae4bf4db1770` |
| krt | `rp2350_fpga_eensy_prePlane` | 193/241 | 98788999 | 0 | `edec6f97ff12070bef98831f73b9ee48655aa22f377a7e38fd5c460e2ab41410` |
| krt | `sonde_u` | 66/66 | 1221785 | 0 | `314c0e8d05f116f32c562cfd750d039b8a2e46aa558ea1aedb876acf60fa2a1c` |
| krt | `splitflap_driver` | 201/201 | 9764432 | 0 | `b2b6f69af4c7db18c74f09c47514a8746a9b785edde4765ea2dcbe35e41ca438` |
| krt | `tigard` | 311/311 | 16395620 | 0 | `44731192382d98601652b55e49cd2f7bfec791805bd91e08b2e3643e5f5f979c` |
| krt | `ulx3s` | 693/831 | 502891487 | 0 | `151d6b499988643bae34ba44378c1beb72552dec11bc9376f2813cf5ecbaa479` |
| krt | `watchy` | 178/192 | 7190299 | 0 | `178cec1a3b3d28434b67c1b082b2ced017f5a45ab5017620cef128b036f79a49` |

## Gate checks

The same Item 408 binary passed all three gate scripts under KiCad `10.0.9`:

- `tools/ci_regression.py`: passed on all 8 boards (`ecc83-pp`, `complex_hierarchy`, `pic_programmer`, `StickHub`, `interf_u`, and the three rule-corpus boards); `1131/1146` connections routed, `0` new DRC violations.
- `tools/determinism.py`: passed on all 8 boards with `0` failures and matching SHA-256 session digests.
- `tools/incremental_check.py`: passed on `pic_programmer` (`Q1` moved `+3.0 mm` in Y; `7,163` expansions; `0` unrouted connections; `0` new DRC violations; `0` untouched nets changed).
