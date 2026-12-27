# Item 144. Cross-machine route-identity matrix evidence (20 December 2026)

This record stores the verified CI matrix results for item 144 from GitHub Actions run
[50555563374](https://github.com/lfarrand/hyperroute/actions/runs/50555563374) on pull request
[#325](https://github.com/lfarrand/hyperroute/pull/325) (head `1a01531bd79e199eb1f9957a5caa472ebc068057`,
GitHub merge commit `aeef4470594aaccf56f918e95dfdc04d2c4df4fd` into
`45cd6f567db40713e75d40b4d59ea4ed312948ec`). All 15 jobs passed: the eight required checks,
the six optional `route-identity` jobs and the optional `compare-routes` job
([156058992510](https://github.com/lfarrand/hyperroute/actions/runs/50555563374/job/156058992510)).

## Builds and runners

Each `route-identity` job built `hyperroute` in Release mode with `-DKR_BUILD_TESTS=OFF`
and `-DKR_TEST_HASH_SALT=1` or `2`. Every job used the same exported DSN, `.kicad_pro` and
`.kicad_dru` files from `kicad-roundtrip`. Each run used one thread, `--stage-hashes` and
`--explain-unrouted`.

| Build | Job ID | Runner image | Architecture | Compiler | Salt | Artifact SHA-256 |
| --- | --- | --- | --- | --- | ---: | --- |
| `Linux-1` | `156045641415` | `ubuntu-26.04` | x86_64 | GNU 15.2.0 (`libstdc++`) | 1 | `c17556c85fd7986157ba448aac524807e9d5371c0170c6f36875a20033613e56` |
| `Linux-2` | `156045641411` | `ubuntu-26.04` | x86_64 | GNU 15.2.0 (`libstdc++`) | 2 | `06922363e02be1eff13aba164925feca69140097f4fc1178addb86888178b143` |
| `Windows-1` | `156045641419` | `windows-2025-vs2026` | x86_64 | MSVC 19.52.37032.0 | 1 | `98b37a86cb8c00979849c216034e133381a2a81813b1479d8efb85e821e21c27` |
| `Windows-2` | `156045641426` | `windows-2025-vs2026` | x86_64 | MSVC 19.52.37032.0 | 2 | `5f931d823a0c8290bb79ab309e48722973c0b08c23ab57838f1a45bb387fbef9` |
| `macOS-1` | `156045641392` | `macos-26-arm64` | ARM64 | AppleClang 21.0.0.21000101 (`libc++`) | 1 | `88a67bfd9c77fe6fa455b9e377b9c5430b0ab3a65407b54b9b26e157b4f262c6` |
| `macOS-2` | `156045641400` | `macos-26-arm64` | ARM64 | AppleClang 21.0.0.21000101 (`libc++`) | 2 | `f348f4f3ef1f829fe402dc4d6a66b9e4857b67fdfc566fdc566d32b2a062f5cf` |

## Per-board comparison results

All six artifacts matched on every board, every pair, every stage hash and every stable
diagnostic field. There were 120 pair comparisons (8 boards × 15 pairs across the 6 builds)
and 139 stage boundaries in total. Zero differences occurred.

| Board | Routed | Expansions | Passes | Stages | Pairs | Session SHA-256 |
| --- | ---: | ---: | ---: | ---: | ---: | --- |
| `ecc83-pp` | 20/20 | 51,955 | 2 | 8 | 15/15 agree | `5ac6e1e20abe486347c8f10d15136b868023756557adbb64b31f54026f116056` |
| `complex_hierarchy` | 112/112 | 1,029,658 | 5 | 11 | 15/15 agree | `14f6a629341c598c650bf44321674a20bbf0477847afe02422dd66e49c9abf12` |
| `pic_programmer` | 125/125 | 3,247,439 | 7 | 13 | 15/15 agree | `345190042fa4d77b45ff681b85cda00bf90a39ec5bc523bfa543c538407d2733` |
| `StickHub` | 222/226 | 8,980,890 | 20 | 26 | 15/15 agree | `f8c04f4f5d41801b7f97befa82d56eb0fc3ead3e77fca68db3276e8ad8aeb365` |
| `interf_u` | 198/200 | 33,986,714 | 16 | 23 | 15/15 agree | `acfec6d2b7447ee7eec0afc693abca068ea70e0c1b4ac123f5441219284c36d6` |
| `pic_programmer-rules` | 125/125 | 5,326,201 | 14 | 20 | 15/15 agree | `8df55b210375a63a2b22f7dbde564f71b55ff933776d30484a3b9e4bb60f8289` |
| `complex_hierarchy-rules` | 112/112 | 1,095,336 | 5 | 11 | 15/15 agree | `715b170fc31e3c19d047e1130ccd54b83c2654e483392d1c0f2b89b0e5613ee6` |
| `StickHub-rules` | 217/226 | 7,679,600 | 20 | 27 | 15/15 agree | `da9104cc298000d4909999d7d165eb6d8666addfd9aee80302fd4488a5390ae5` |

### Boundary stage hashes and input digests

Every intermediate stage hash matched across all six artifacts. The table below records
the input DSN SHA-256 and the opening (`escape[0]`) and closing (`done[N]`) FNV-1a hashes
for copper and live airlines.

| Board | DSN SHA-256 | `escape[0]` copper | `escape[0]` airlines | `done[N]` copper | `done[N]` airlines |
| --- | --- | --- | --- | --- | --- |
| `ecc83-pp` | `7baba7d19e15876a93f3204939b894ee0e6821524943b2ebff8a08a63045fd95` | `9295149103300305489` | `9156485019829896645` | `3067042201990732778` | `12161962213042174405` |
| `complex_hierarchy` | `058742c4414dd10f0e6e0008ca5018d3553ead2ca47484bf2af8d06e26682080` | `16954767966989341749` | `14285428283154403481` | `13237027526908942464` | `12161962213042174405` |
| `pic_programmer` | `697ed22c0aabc41604812120b936f02c04d6dfe427cbc9227b781f904abe07ac` | `18110531382348682680` | `10292365460037260844` | `16992615189504795888` | `12161962213042174405` |
| `StickHub` | `d7dc6a2ce0a9d717a9aaf13d2e19c591423bd32e605a47636a0655a149c6e2f2` | `17588865194442525863` | `6225095450879463515` | `17349558045667369431` | `16650598695990400454` |
| `interf_u` | `558b8e3d1033781560aeff93c0034b6c37413a6182d46baa4a790ead94e0c3f0` | `7572248927994904461` | `6263944612096691365` | `3027724050261100325` | `12590183237436371632` |
| `pic_programmer-rules` | `2c7150cd3b5ad67d28aed38ece51609fba07ba3dec11c78dcab2054f909ae997` | `18110531382348682680` | `10292365460037260844` | `8511475617927133742` | `12161962213042174405` |
| `complex_hierarchy-rules` | `be2cdef744d6efd480296e78c5df8761c4f35176243ce0fac3c0cd664f733f31` | `16954767966989341749` | `14285428283154403481` | `5599010952760639348` | `12161962213042174405` |
| `StickHub-rules` | `01aa52de2437c0176c5197e4f4286226fdb66e8a49be4b7bb5b81831e894c18d` | `4622106498198867727` | `6225095450879463515` | `17510101987671752188` | `9631001789786742517` |

## Offline replay and local WSL verification

Download the six `identity-*` artifacts from run `50555563374` into one folder and run:

```bash
python3 tools/route_identity.py compare FOLDER
```

The command printed 120 lines, all ending in `agree`, and exited with status `0`.

In native WSL Ubuntu `ext4` with `clang++-18` (18.1.3), Release mode and `-DKR_WERROR=ON`,
all three builds (`default`, `-DKR_TEST_HASH_SALT=1` and `-DKR_TEST_HASH_SALT=2`) compiled
without warnings and passed:

- `./build-*/tests/kr_tests "[live_view]"` — 599 assertions in 16 test cases (includes
  `[live_view][identity]` and the CLI `--stage-hashes` round-trip check).
- `./build-*/tests/kr_tests "[golden]"` — 32 assertions in 2 test cases.
- `python3 -m unittest -v tests/python/test_route_identity.py` — 10 tests OK.
- `python3 -m unittest -v tests/python/test_tools.py` — 272 tests OK (5 skipped: Windows-only
  and `KR_ROUTER`-only cases).

CI coverage in run `50555563374` measured 95.29% line coverage across `src` and `include`
(`134,262/140,894`, with `src/router.cpp` at 96.43% and `src/cli.cpp` at 93.58%) and 94%
across `tools` and `kicad_plugin` (`tools/route_identity.py` at 99%, `150/152` statements).

## Main push on 22 December 2026

The push of [`107efbb9bebcaf6d54651d30525855e01b24b853`](https://github.com/lfarrand/hyperroute/commit/107efbb9bebcaf6d54651d30525855e01b24b853)
to `main` after PR #325 started [CI run 51197771449](https://github.com/lfarrand/hyperroute/actions/runs/51197771449).
The [workflow](https://github.com/lfarrand/hyperroute/blob/107efbb9bebcaf6d54651d30525855e01b24b853/.github/workflows/ci.yml)
starts `route-identity` after [`kicad-roundtrip`](https://github.com/lfarrand/hyperroute/actions/runs/51197771449/job/158132822028) passes.
All six jobs used the same KiCad 10.0.9 export from artifact `17607925252`.

| Platform | Salt | Successful job | Artifact | Artifact ID |
| --- | ---: | --- | --- | --- |
| Linux | 1 | [158141212493](https://github.com/lfarrand/hyperroute/actions/runs/51197771449/job/158141212493) | `identity-Linux-1` | `17608235859` |
| Linux | 2 | [158141212562](https://github.com/lfarrand/hyperroute/actions/runs/51197771449/job/158141212562) | `identity-Linux-2` | `17607667474` |
| Windows | 1 | [158141212570](https://github.com/lfarrand/hyperroute/actions/runs/51197771449/job/158141212570) | `identity-Windows-1` | `17609295822` |
| Windows | 2 | [158141212558](https://github.com/lfarrand/hyperroute/actions/runs/51197771449/job/158141212558) | `identity-Windows-2` | `17609080214` |
| macOS | 1 | [158141212471](https://github.com/lfarrand/hyperroute/actions/runs/51197771449/job/158141212471) | `identity-macOS-1` | `17607693692` |
| macOS | 2 | [158141212395](https://github.com/lfarrand/hyperroute/actions/runs/51197771449/job/158141212395) | `identity-macOS-2` | `17606549147` |

The [`compare-routes` job](https://github.com/lfarrand/hyperroute/actions/runs/51197771449/job/158150530523)
uses `always() && !cancelled()`, so it can run after a matrix failure.
The job passed. Its log shows all six artifacts and 15 different pairs for each of the [eight boards](#per-board-comparison-results).
All 120 pairs agree on session SHA-256, copper and airline hashes at each stage, and stable diagnostics.
The individual hashes above apply to the pull request run only.

To repeat the comparison, extract the six `identity-*` artifacts from run `51197771449` into one folder.
Use the tool at `107efbb9b`.

```bash
python3 tools/route_identity.py compare FOLDER
```

Expect 120 lines with `agree` and exit code 0.
