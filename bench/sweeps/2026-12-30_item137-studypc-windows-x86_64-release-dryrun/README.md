# Items 137 and 20. Unsigned Windows x86-64 dry run, 30 December 2026

The router, three ZIPs and eight JSON files matched byte for byte across two
build paths. All 12 extracted CLI and PCM runs matched PC 0038. **Standalone
`--prompt` failed in both archives on both paths.**

## Build and checks

Source `ea3fdcd7a5bbe9025348bd0de59318fc67143e77` from `origin/merge-train-29`.
StudyPC was **in use**. These are functional checks with no speed claim.
Both builds ran offline on one Windows 11 Pro host (10.0.26300), using
separate source exports (`src-a` and `src-b/nested`), build and staging
directories. Neither build signed, tagged or published anything.

- MSVC x64 19.52.37032.0, CMake 4.5.2, Ninja 1.13.2, Python 3.12.10 for
  packaging and separate cached copies of Catch2 3.7.1. FetchContent stayed
  disconnected. The workflow's Windows Release build used `cl`, parallelism 4,
  `KR_REPRODUCIBLE_BUILD=ON`, the full SHA as `KR_BUILD_COMMIT`,
  `ZERO_AR_DATE=1` and `SOURCE_DATE_EPOCH=1798654482`.
- Both builds passed the three `test_golden.cpp` cases (164 assertions each,
  zero hash mismatches) and the wider `[golden]` filter (29 cases, 1,762 assertions).
- Both initial CTest jobs used the same system temporary directory. I stopped
  them after test 577 failed on both paths and 638 failed on B. Both tests
  reuse fixed directory names. They passed on both paths with separate
  `TEMP` and `TMP` directories.
- `ctest --parallel 8 -E python` ran 5,414 cases on each isolated path.
  A passed 5,381, failed 6 and skipped 27. B passed 5,382, failed 5 and
  skipped 27.
  The failures involved CLI output, checkpoint, Save As, SPICE isolation,
  model management and pack installation. Six reported access denied on
  rename. All six A and five B failures passed serially by name with the
  default system temp directory. An initial numeric retry on A selected
  different tests and is excluded. Investigate the parallel failures before
  shipping. The retries changed both concurrency and the temp location.
- Python 3.15.3 and pytest 9.2.0 ran the release tests on each path. All
  `test_*release*.py` modules, the version, build commit and ZIP checks, brand
  assets, GUI icon checks and plugin tabs packaging test gave 150 passes and
  three skips. The rest of `test_checks.py` added 47 passes. Total per path
  was 197 passed, 0 failed, 3 skipped, plus 464 passing subtests. The skips
  require Linux strace or shell scripts as a substitute executable or Git.
  The first selection had eight PCM failures per path when I cleared the
  epoch in exports without Git metadata. Restoring the workflow epoch fixed
  all eight. The workflow's separate Python 3.12 PCM run passed 11 of 11.
- `package_release.py` built the CLI and manual plugin ZIPs.
  `check_release_zip.py --run` checked both. `build_pcm_package.py` built and
  checked the PCM ZIP and its download metadata. `build_release_attestation.py`
  wrote the unsigned manifest, CycloneDX SBOMs and in-toto statements.
  Its `process(..., verify=True)` verified the Windows files on both paths.
  The CLI's `--verify` requires the complete three-platform set. The statements
  name the default Actions builder even though these builds ran locally.

## SHA-256

`check_reproducible.py` matched all 11 staged files. A direct byte comparison
included the executable. The link used `/Brepro`, `/NOCOFFGRPINFO` and
`/PDBALTPATH:hyperroute.pdb` with deterministic compilation and `/pathmap`.
Both PE headers carried the same reproducible stamp `A730D19A`.

| File | Path A | Path B |
| --- | --- | --- |
| `hyperroute.exe` | `c9068f533a7b03239219e9b5fb83300f921372e882bf41e843efe6e06b7e6478` | `c9068f533a7b03239219e9b5fb83300f921372e882bf41e843efe6e06b7e6478` |
| `hyperroute-kicad-pcm-v0.1.0-windows-x86_64.metadata.json` | `7a98da8bd1309d7713d51fb9e16019a29ddaf031bf56f544b25b357799337576` | `7a98da8bd1309d7713d51fb9e16019a29ddaf031bf56f544b25b357799337576` |
| `hyperroute-kicad-pcm-v0.1.0-windows-x86_64.provenance.json` | `e8d8cfd162e58a39146fe32e1b451137f2a738eaa5efa0a815edbe0874dfbf78` | `e8d8cfd162e58a39146fe32e1b451137f2a738eaa5efa0a815edbe0874dfbf78` |
| `hyperroute-kicad-pcm-v0.1.0-windows-x86_64.sbom.json` | `f9f6ffc03112f5f7fae3b93f7f5831607c8287e3de948f7ea4a98d7ccd2a819f` | `f9f6ffc03112f5f7fae3b93f7f5831607c8287e3de948f7ea4a98d7ccd2a819f` |
| `hyperroute-kicad-pcm-v0.1.0-windows-x86_64.zip` | `df7aeafef3ba22ba8c47b4225b399effc726e31930f3d80dda2f6dcd96c0ddf5` | `df7aeafef3ba22ba8c47b4225b399effc726e31930f3d80dda2f6dcd96c0ddf5` |
| `hyperroute-kicad-plugin-v0.1.0-windows-x86_64.provenance.json` | `9606c825d19a1b0b848c9063631f22cc37cc605b6cc0bdbb9735744990bdf8aa` | `9606c825d19a1b0b848c9063631f22cc37cc605b6cc0bdbb9735744990bdf8aa` |
| `hyperroute-kicad-plugin-v0.1.0-windows-x86_64.sbom.json` | `7b5812f3218e7c15bd883bf5ee1964a9b084e7ac3dcf8394ac3e316487948e0d` | `7b5812f3218e7c15bd883bf5ee1964a9b084e7ac3dcf8394ac3e316487948e0d` |
| `hyperroute-kicad-plugin-v0.1.0-windows-x86_64.zip` | `2a46e6fb5696462c43f297d71b946b9909efb7489a4fb3bf065d6ec30b40b219` | `2a46e6fb5696462c43f297d71b946b9909efb7489a4fb3bf065d6ec30b40b219` |
| `hyperroute-v0.1.0-windows-x86_64.provenance.json` | `c6f28d5be1cd6ed453dc305493e6ad0fc1e895de35d2797391777fcc48b8d845` | `c6f28d5be1cd6ed453dc305493e6ad0fc1e895de35d2797391777fcc48b8d845` |
| `hyperroute-v0.1.0-windows-x86_64.sbom.json` | `cbe4fdc897a451c61425f8ef2f6916375ef14be8272e279bcb22385cf2091c7f` | `cbe4fdc897a451c61425f8ef2f6916375ef14be8272e279bcb22385cf2091c7f` |
| `hyperroute-v0.1.0-windows-x86_64.zip` | `25a0314e76dfe02c2ea99a08b7c723a4618753846b7873f96c20cb7b1448d048` | `25a0314e76dfe02c2ea99a08b7c723a4618753846b7873f96c20cb7b1448d048` |
| `windows-x86_64.manifest.json` | `a025c15a79933f229439f99d0ba77f59f8d4d3cbb9f12b216b704d86320df3d1` | `a025c15a79933f229439f99d0ba77f59f8d4d3cbb9f12b216b704d86320df3d1` |

## PE and DLL audit

`dumpbin /headers` and `dumpbin /dependents` covered every EXE and DLL in
all six ZIPs. Each of the eight EXEs matched the router above. No ZIP
contained a DLL. No image had a delay import directory.

| Archive | Member on A and B | Machine | Direct imports |
| --- | --- | --- | ---: |
| CLI | `hyperroute.exe` | x64 (8664) | 20 |
| Manual | `hyperroute/bin/hyperroute.exe` | x64 (8664) | 20 |
| Manual | `hyperroute_ipc/bin/hyperroute.exe` | x64 (8664) | 20 |
| PCM | `plugins/bin/hyperroute.exe` | x64 (8664) | 20 |

All eight copies imported the same DLLs.

| Provider | DLLs |
| --- | --- |
| Windows | `ADVAPI32.dll`, `KERNEL32.dll`, `SETUPAPI.dll`, `SHELL32.dll`, `USERENV.dll`, `WS2_32.dll` |
| Universal CRT | `api-ms-win-crt-convert-l1-1-0.dll`, `api-ms-win-crt-environment-l1-1-0.dll`, `api-ms-win-crt-filesystem-l1-1-0.dll`, `api-ms-win-crt-heap-l1-1-0.dll`, `api-ms-win-crt-locale-l1-1-0.dll`, `api-ms-win-crt-math-l1-1-0.dll`, `api-ms-win-crt-runtime-l1-1-0.dll`, `api-ms-win-crt-stdio-l1-1-0.dll`, `api-ms-win-crt-string-l1-1-0.dll` |
| Visual C++ Redistributable (x64) | `MSVCP140.dll`, `MSVCP140_2.dll`, `MSVCP140_ATOMIC_WAIT.dll`, `VCRUNTIME140.dll`, `VCRUNTIME140_1.dll` |

No debug, developer-only or unexpected direct dependency appeared. The
archives rely on the x64 Visual C++ Redistributable. StudyPC had all five
runtime DLLs in System32 at 14.52.37029.0. Document that prerequisite and
check installation on a clean Windows system before shipping.

## Extracted PCM and CLI

KiCad's Python 3.11.18 loaded each extracted PCM's `kicad_roundtrip.py` in
isolated Python mode. Both `pcbnew.GetBuildVersion()` and `kicad-cli version`
returned 10.0.9. Each path exported the installed demos with `KR_NO_SWIG=0`,
pours stripped and project rules applied. The routers used `--input`, `--output`, `--report`
and the flags from `project_rules()`. Each extracted CLI and PCM router
ran separately with `--threads 16` and ordinary pages in a capability-free
AppContainer. `ecc83-pp` used nine workers and the others used 16.
Reads of the checkout and the corresponding source export were denied.
The router search path contained only Windows and System32. KiCad CLI
exited with `0xC0000005` in the container, so KiCad export, import and
DRC ran on the host from the extraction directory. No UI installation was tested.

Each row covers PCM A, PCM B, CLI A and CLI B. The four session files per
board matched byte for byte. Counts, expansions and session hashes matched
[PC 0038](../../../bench/history/pc/0038_2026-12-26_item-296-repeatable-pc-results-for-kicad-demos_7684f17.json) and the macOS record at `bd73c09fe`. The Linux
report at `97ff8fbbc` also recorded PC 0038 parity. Its raw bundle was not
checked here. The installed boards and projects match PC 0038 after CRLF
normalisation. The canonical DSN hashes match across Windows paths but differ
from PC 0038. The session hashes below are over the original bytes.

| Demo | Routed | Expansions | New DRC errors | Opens | Session SHA-256 |
| --- | ---: | ---: | ---: | ---: | --- |
| ecc83-pp | 20/20 | 51,955 | 0 | 0 | `5ac6e1e20abe486347c8f10d15136b868023756557adbb64b31f54026f116056` |
| pic_programmer | 125/125 | 3,247,439 | 0 | 0 | `b322b8dbcba09e189d7fa123f7670eb469cb0aea5f526942b3150e0c61993107` |
| complex_hierarchy | 112/112 | 1,029,658 | 0 | 0 | `14f6a629341c598c650bf44321674a20bbf0477847afe02422dd66e49c9abf12` |

The only baseline error was the C102/C302 silkscreen clearance on
`complex_hierarchy`. It remained unchanged. [results.json](results.json)
records each run, including the separate KiCad open counts.

## Standalone prompt failure

All four probes with `--prompt "40x30 mm board with a 5 V status LED"` exited
1 with `error: install tools/prompt_to_pcb.py and its tools directory beside hyperroute`.
Neither archive included the helper. Check the separate Linux packaging fix
(`cbdd08ff5`) on Windows before shipping. It was absent from the tested commit.
