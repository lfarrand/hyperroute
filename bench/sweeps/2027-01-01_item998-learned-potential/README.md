# Item 998. A verified local potential for the integer search

All 29 pairs gave identical session bytes. The router reported zero verifier violations.
The path charge was 2,671,258,828 in each run across the two suites.

The ordinary contract expanded 4,632,858,256 cells. The verified potential expanded 4,581,929,783 cells.
The model reduced the count by 50,928,473 cells (1.10%).
The gate accepted 224,749 searches. No search used the fallback.

The board `qfn_underpad_coupling` had zero connections. Neither run did a search on this board.
Its session bytes still enter the comparison.

StudyPC was **in use**. Other tasks ran on the PC. These are functional counts.
The exclusive Step M2 trial remains open. It must include setup and inference.
This record makes no speed claim.

## Method

The base was `023bd899b653df63927c60b30bf3db96ee97d0b5` on `merge-train-31`.
Both runs used the same executable from the source of `3f73d7358c9f882606f9bcc907eac3c65d0b18fe`.
The executable SHA-256 was `1302c9fbb4661862e4760a9b91347b509a24db25443e252c9246592e8351812d`.
StudyPC used Windows 11, an AMD Ryzen 9 9950X3D2 and ordinary pages.
MSVC 19.52.37032 built the Release targets with `/O2 /W4 /WX`.

KiCad 10.0.9 and its Python module exported each board once.
The inputs came from `bench.demo_boards()` and `bench.corpus_boards("bench/corpus/krt")`.
The script used `tools/ab_bench.py` functions `collect_boards` and `run_once`.
Each pair used the same DSN and project rules. One router ran at a time.
The order alternated between AB and BA.

- A used `--threads 4 --search-contract straight`.
- B added `--learned-potential`.
- The script compared all bytes and calculated SHA-256 on each complete file.
  It kept the session and base design headers.

The A and B columns give `work.contract_nodes`. This count includes backward and corridor work.
The charge column gives `expansions`. The contract uses this value for its budget.
The evaluation count excludes the four corners and the goal checks at setup.
The potential gave a stronger bound in 762,982,909 of 6,955,839,529 evaluations.

## Board results

| Board | A cells | B cells | Charge, both | B evaluations | SHA-256, both sessions |
|---|---:|---:|---:|---:|---|
| `ecc83-pp` | 55,196 | 47,295 | 26,215 | 101,578 | `bab1bd538cb870d47a55f3564a3d64bf5206e9d25cea019647fcce9459196a70` |
| `interf_u` | 43,393,161 | 43,129,027 | 34,728,180 | 64,626,016 | `53af293ab398f2571473597e73ff0f260505de23e801b002b784f88ae387316b` |
| `pic_programmer` | 5,341,874 | 4,936,290 | 3,403,680 | 9,095,585 | `484ba02d85fef52a75041a64f91f3d3917a5f2f6ffd7f0ad444d7668c0eb2b47` |
| `StickHub` | 3,462,309 | 3,110,843 | 1,698,031 | 5,776,748 | `b8dd58b8912a425de6a26ae2c654b3e96f5b9adb996e475e9e8c81562cc36790` |
| `multichannel_mixer-unrouted` | 5,939,556 | 5,740,350 | 8,037,620 | 9,676,939 | `093b6a544d3ffb1c4a22d18d4dd28ed0d3bdeab8fba4eb83bf82ca5864f4899a` |
| `complex_hierarchy` | 1,184,457 | 1,049,909 | 940,550 | 1,996,383 | `37009d7affce8fadea44364ebe1719a322a4a4be3b7491fdb5a8010826806028` |
| `kit-dev-coldfire-xilinx_5213` | 329,395,067 | 319,827,736 | 149,883,655 | 597,080,107 | `b052a59bfb1851645fc7cbead3e8d2cf51d3161bd3619f13e4c0877081cb30c6` |
| `video` | 1,171,423,902 | 1,161,365,183 | 1,577,201,220 | 2,216,715,974 | `09c9f21aa7bab32b3455f16b3f144a9464d1bed6316a9c2641acb8ee3b609f91` |
| `cap_chain` | 1,760 | 1,728 | 4,620 | 6,365 | `024ff4874f0030f0f054890a6edb29e4a9ba723dc0d5c72886469972311215a2` |
| `esp_prog` | 650,708 | 575,816 | 332,352 | 1,200,436 | `56a95cee577c1330f52d5854f34b85c9ef9b6b3f3cb40821836828e019423f3a` |
| `fb_t2q_fresh` | 179,261,648 | 179,006,959 | 93,835,678 | 224,766,010 | `93facb3f3e39e8f7d2183d186d4aec14739f7ed0ff81bd4cd8aa21065e3b8315` |
| `fb_t2q_human` | 213,888,463 | 212,842,560 | 109,023,108 | 268,919,185 | `5018865ff156f36b7c1c1e097abe829e5dd58094c0c6d4122b8adf3d3687ef18` |
| `fb_t2q_pairs` | 179,261,648 | 179,006,959 | 93,835,678 | 224,766,010 | `69fd77fdc859d660e17d919e19da75c8136e73020d965defd986c79ac8b66776` |
| `fb_t2q_pairs2` | 136,067,241 | 135,624,887 | 66,071,925 | 166,116,890 | `9976c301b47146d0fe95d961b465245579c2997e8fbd38682822d00b4b0e8301` |
| `flat_hierarchy` | 6,852,615 | 6,489,355 | 7,678,865 | 12,162,083 | `86e541e7bfdaa138dac62de1722b62110ebdf93673a4b9f425d44198918237f8` |
| `glasgow_revC` | 196,957,345 | 193,772,040 | 44,164,972 | 294,049,434 | `add3b6dcae6a34f49240ca3d327c67a8bb5e98e8d2e08c3557efee646cb4c5a6` |
| `haasoscope_pro_max_test` | 1,030,774,557 | 1,027,654,268 | 185,656,143 | 1,424,959,799 | `70e192604e33e1cd3cc39b6bbfe02c4b37bdb82c7c893d876e3879daa29bae0e` |
| `lvds_converter_dualclk` | 1,454,975 | 1,253,742 | 606,026 | 2,739,454 | `224eb3cecb422d7530ffe63e158d47c559ea025050c391cabfe03150d501ada4` |
| `orangecrab_ext_pll` | 466,539,201 | 456,933,510 | 87,887,142 | 501,012,762 | `77cb56fbd2ba0ae815b4495704a8fc37c02891b86a4f0ee2262dc11bb19ee2a1` |
| `qfn_csi_underpad_diff` | 528,793 | 528,793 | 134,103 | 1,354,265 | `0bb5187869d0a19e5d7af7d4294e7d9c7851d8e35477f868896bd35a50b93e56` |
| `qfn_diffpair_escape` | 28 | 28 | 8 | 99 | `fc071c4d42d217e474475a4ed256bc1246602557e92465888d8aed587e6a9489` |
| `qfn_interior_pads` | 59 | 35 | 30 | 190 | `8dc7bf63837fe4a92a35c8a8beb6b98e4aa031ab8f50d8e3d7cb527765e9d4b9` |
| `qfn_underpad_coupling` | 0 | 0 | 0 | 0 | `36097d1896f2e6a71f23eb783390a9502bae3cda5d6c2d2fecb8ae4bf4db1770` |
| `rp2350_fpga_eensy_prePlane` | 86,700,832 | 82,851,251 | 14,228,016 | 125,361,633 | `59ccccaef638fdadd567be7b1b3dc4b70f23ff210797c311ebc11e294f4b4cc7` |
| `sonde_u` | 1,326,559 | 1,078,336 | 544,934 | 2,272,059 | `8c3239b6f9d51b8802f117bccae697ea2255dede97ae74225285578223eac02b` |
| `splitflap_driver` | 9,326,896 | 8,688,509 | 11,390,623 | 18,295,230 | `52868b22bb592b73e29ead7688b669737f9c355dc0f9ea1382330cedd2aa6401` |
| `tigard` | 14,181,037 | 11,976,097 | 3,286,400 | 25,782,632 | `d9cb576822ad565198c5c1df004bc1d1471d1dca4664f174da1c81f51eba1d5d` |
| `ulx3s` | 544,443,320 | 540,430,429 | 175,869,020 | 749,118,120 | `a3134d01187ba87c91ae992636f8f3ea1999d2b83cbbd1c4d7ce88636833b10a` |
| `watchy` | 4,445,049 | 4,007,848 | 790,034 | 7,887,543 | `9c9dceb768dfbe85949ee3a17055e921d8cb496ceff99158af2018a046a2f62f` |
| Total | 4,632,858,256 | 4,581,929,783 | 2,671,258,828 | 6,955,839,529 | |

## Correctness

The small graph test covers 4,096 directed graphs, 15 nonempty goal sets and four starts.
It checks the ordinary search, the verified model and a rejected model against all simple paths.
All 245,760 cases gave the same cost and the same path as the oracle.
Item 207 fixtures check both tie rules, one and four threads, and flat and paged memory.

KiCad imported each session into a separate copy of the same stripped board.
It filled the zones before each DRC check. The physical comparison of A and B
found zero new violations on all 29 boards.

A separate comparison used the stripped inputs. KiCad stopped at 499 open items
on six inputs. These comparisons remain incomplete for `kit-dev-coldfire-xilinx_5213`,
`video`, `glasgow_revC`, `haasoscope_pro_max_test`, `orangecrab_ext_pll` and `ulx3s`.
This limit did not affect the direct comparison of A and B.

The native test run passed 113 cases with 89,625 assertions.
LLVM covered 101 of 101 changed executable lines in `src` and `include`.
The count uses the intersection of the changed lines and the LLVM line records.
