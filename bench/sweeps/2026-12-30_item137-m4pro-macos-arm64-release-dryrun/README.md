# Items 137 and 20. Unsigned macOS arm64 dry run, 30 December 2026

Both paths produced the same router, three ZIPs and eight external JSON files.
All 12 extracted CLI and PCM runs matched PC record 0038. The standalone
`--prompt` command failed in both archives on both paths.

## Build and verification

Source `ea3fdcd7a5bbe9025348bd0de59318fc67143e77` from `origin/merge-train-29`.
Two independent exports (`src-a` and `src-b/nested`), build trees and staging
directories on one Apple M4 Pro running macOS 27.3.1 (26C91). All work ran offline
apart from Git transfer. No tag, publishing, Developer ID signing or notarisation.

- Apple Clang 21.0.0 (clang-2100.5.3.3), CMake 4.5.2, Ninja 1.13.2,
  Python 3.12.16, pytest 9.2.0 and cached Catch2 3.7.1.
- Release `-O3 -DNDEBUG -arch arm64 -ffp-contract=off -Werror`,
  `KR_REPRODUCIBLE_BUILD=ON`, full source SHA as `KR_BUILD_COMMIT`,
  `ZERO_AR_DATE=1` and `SOURCE_DATE_EPOCH=1798654482`. GLFW was unavailable
  offline, so the separate GUI build and app icon installation check were omitted.
- Each build passed all three cases in `test_golden.cpp` (164 assertions,
  zero hash mismatches), linked separately against its core and Catch2.
- Each final Python run passed 152 tests, failed 0 and skipped 1 (Linux
  `strace` only), plus 150 passing subtests. The selection covered
  `test_*release*.py`, brand assets, version parsing, build commits, release
  ZIPs, GUI icons and the plugin tabs packaging test. See [results.json](results.json)
  for counts by module. Initially seven fixture commits failed on A because
  the sandbox blocked the Git signing agent. A per-command override left six
  failures on each path. Both complete reruns used `GIT_CONFIG_GLOBAL=/dev/null`
  for the test processes only.
- On each path, `package_release.py` built CLI and manual plugin archives.
  `check_release_zip.py --run` checked both. `build_pcm_package.py` built and
  checked the PCM ZIP and download metadata. `build_release_attestation.py`
  wrote the unsigned manifest, CycloneDX 1.5 SBOMs and in-toto statements.
  Its `process(..., verify=True)` verified macOS alone. The CLI's `--verify`
  expects all three platforms. The statements use the tool's default Actions
  builder ID even for this local run. They provide no signed proof of origin.

## SHA-256

`check_reproducible.py` matched all 11 staged files. Direct byte comparisons
also matched the router and all staged files, including ZIP timestamps and
the linker's ad-hoc signature.

| File | Path A | Path B |
| --- | --- | --- |
| `hyperroute` | `b75adae877b5e4cadeb9091be8d1af91a63eb088804ab985a66249ff5c8132fc` | `b75adae877b5e4cadeb9091be8d1af91a63eb088804ab985a66249ff5c8132fc` |
| `hyperroute-kicad-pcm-v0.1.0-macos-arm64.metadata.json` | `bcb213f0fef03ac8f459152935204193906a1b01fa54fe6f82a38cfd08d7e48f` | `bcb213f0fef03ac8f459152935204193906a1b01fa54fe6f82a38cfd08d7e48f` |
| `hyperroute-kicad-pcm-v0.1.0-macos-arm64.provenance.json` | `193a22b66f9b295658691ae53213185509faf8f789e869f1641870be8fec8eeb` | `193a22b66f9b295658691ae53213185509faf8f789e869f1641870be8fec8eeb` |
| `hyperroute-kicad-pcm-v0.1.0-macos-arm64.sbom.json` | `dcef8a27e6ac0b5769b154b39093e7d0ed785dbce4a931934133d7f1e982b084` | `dcef8a27e6ac0b5769b154b39093e7d0ed785dbce4a931934133d7f1e982b084` |
| `hyperroute-kicad-pcm-v0.1.0-macos-arm64.zip` | `51dc1096839236e33d9ab9464166d882152c926a5bdcb1f533713d9ec35f3635` | `51dc1096839236e33d9ab9464166d882152c926a5bdcb1f533713d9ec35f3635` |
| `hyperroute-kicad-plugin-v0.1.0-macos-arm64.provenance.json` | `7e1c07f0870ead823381acdbbdc93dfabbce9a2040b26836f73ef74797983a12` | `7e1c07f0870ead823381acdbbdc93dfabbce9a2040b26836f73ef74797983a12` |
| `hyperroute-kicad-plugin-v0.1.0-macos-arm64.sbom.json` | `8cf566d926aae0f40f3e0b71e37156d530d61815c55d3462691fbc465d99067a` | `8cf566d926aae0f40f3e0b71e37156d530d61815c55d3462691fbc465d99067a` |
| `hyperroute-kicad-plugin-v0.1.0-macos-arm64.zip` | `0b0f5d74d96603de2cb4e70fccf9ff450eadaaefc122ec5fbd50cfac19167163` | `0b0f5d74d96603de2cb4e70fccf9ff450eadaaefc122ec5fbd50cfac19167163` |
| `hyperroute-v0.1.0-macos-arm64.provenance.json` | `e6a550a26871f47b0e8f10d5218fa7f961790781de7537d48dff7e6099b0fa1a` | `e6a550a26871f47b0e8f10d5218fa7f961790781de7537d48dff7e6099b0fa1a` |
| `hyperroute-v0.1.0-macos-arm64.sbom.json` | `9e7d5ce0c439cbcb33fdf82cca8ad1706026c5d8c69028670622fceb7c911904` | `9e7d5ce0c439cbcb33fdf82cca8ad1706026c5d8c69028670622fceb7c911904` |
| `hyperroute-v0.1.0-macos-arm64.zip` | `198415fe62d45228fffdaa880633dcbf4458b238967b4009c3cfea746f61ea58` | `198415fe62d45228fffdaa880633dcbf4458b238967b4009c3cfea746f61ea58` |
| `macos-arm64.manifest.json` | `a009a3230443ff09e0f61ee9c58e11a20ea91a87761ffb55e65db518ef9c3d3d` | `a009a3230443ff09e0f61ee9c58e11a20ea91a87761ffb55e65db518ef9c3d3d` |

## Extracted Mach-O files

`file`, `otool -L`, `otool -l` and `codesign --verify --verbose=2` covered
every executable on both paths. No archive contained a dylib. All eight
copies had UUID `D09C4DBB-1BF5-30B9-9DA1-323E93D5C8F5` and the router hash above.

| Archive and member (A and B) | Architecture | otool -L | LC_RPATH | Ad-hoc signature |
| --- | --- | --- | --- | --- |
| CLI `hyperroute` | arm64 | 4 system | none | valid |
| Manual `hyperroute/bin/hyperroute` | arm64 | 4 system | none | valid |
| Manual `hyperroute_ipc/bin/hyperroute` | arm64 | 4 system | none | valid |
| PCM `plugins/bin/hyperroute` | arm64 | 4 system | none | valid |

Metal and Foundation came from the system frameworks. Both `libc++.1.dylib`
and `libSystem.B.dylib` came from `/usr/lib`. No dependency pointed to a
developer installation. All copies recorded macOS 27.3 as both minimum OS and
SDK in `LC_BUILD_VERSION`. Set and test the intended deployment target before
claiming support for older systems.

## Live extracted PCM and CLI checks

KiCad's Python 3.9.13 loaded the round-trip harness from each extracted PCM.
Both `pcbnew.GetBuildVersion()` and `kicad-cli version` returned 10.0.9.
The sandbox denied network and checkout access, including both source exports.
Each extracted router ran separately with project rules, pours stripped,
`KR_NO_SWIG=0` and `--threads 16`. KiCad imported each session and checked
errors against the stripped board. The headless binding logged a wxApp
diagnostic on startup. All exports, imports and DRC checks completed.

Each row applies to PCM A, PCM B, CLI A and CLI B. All four sessions matched
byte for byte. Routed counts, expansions and hashes also match
[PC 0038](../../../bench/history/pc/0038_2026-12-26_item-296-repeatable-pc-results-for-kicad-demos_7684f17.json) at `7684f177a282f2f922fde1975689eb695a9dfd5d`.

| Demo | Routed | Expansions | New DRC errors | Opens | Session SHA-256 |
| --- | ---: | ---: | ---: | ---: | --- |
| ecc83-pp | 20/20 | 51,955 | 0 | 0 | `5ac6e1e20abe486347c8f10d15136b868023756557adbb64b31f54026f116056` |
| pic_programmer | 125/125 | 3,247,439 | 0 | 0 | `b322b8dbcba09e189d7fa123f7670eb469cb0aea5f526942b3150e0c61993107` |
| complex_hierarchy | 112/112 | 1,029,658 | 0 | 0 | `14f6a629341c598c650bf44321674a20bbf0477847afe02422dd66e49c9abf12` |

`complex_hierarchy` retained the same C102/C302 silkscreen clearance error
before and after routing. The other two boards had zero errors throughout.
These runs exercised the extracted router and harness. They did not install
the plugin into KiCad's UI.

## Standalone prompt failure

All four probes with `--prompt "40x30 mm board with a 5 V status LED"`
exited 1 with `error: install tools/prompt_to_pcb.py and its tools directory beside hyperroute`.
The helper is absent from the archives. This reproduces the Linux packaging
gap on macOS. Ship the helper and its dependencies at the expected location
and test the extracted command before advertising standalone prompt support.
