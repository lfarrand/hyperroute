# Item 137 · Linux x86-64 unsigned release dry-run

On 2026-12-30, two builds of `2829a362f608ff4308aba81e9cd347aa33ee9af8` on ub-1 produced identical
routers, release archives and release records. Both extracted PCM routers
matched PC record [0038](../../history/pc/0038_2026-12-26_item-296-repeatable-pc-results-for-kicad-demos_7684f17.json)
on routing counts, expansion counts and session hashes for all three demos.
Full CTest exposed failures, including a missing helper for `--prompt`.
This checks the Linux portion of items 137 and 20.
Signing, publication and other platforms remain outside this run.

## Builds

I used separate clean source trees and out-of-tree build directories under
`path-a` and `path-b` on the same host. Both used GNU 14.3.0,
CMake 4.2.3, Ninja 1.13.2, local Catch2 3.7.1,
Python 3.14.4 and zlib 1.3.1. The workflow requests Python 3.12.
These hashes cover the local toolchain.

| Path | Source | Build | CTest passed | Skipped | Failed |
| --- | --- | --- | ---: | ---: | ---: |
| A | `src-a` | `build-a` | 5626 | 26 | 8 |
| B | `src-b/nested` | `deeper/build-b` | 5628 | 26 | 6 |

Following [release.yml](../../../.github/workflows/release.yml), I set
`SOURCE_DATE_EPOCH=1798626354` from the commit time, `ZERO_AR_DATE=1`
and `KR_BUILD_COMMIT` to the full commit above. The Ninja Release configuration
enabled `KR_REPRODUCIBLE_BUILD` and disabled `KR_BUILD_GUI` and `KR_WERROR`.
CMake supplied `-ffile-prefix-map` for both roots, mapping them to `src` and
`build`, and disabled the linker build ID. I used eight build jobs per tree,
disabled dependency downloads and ran full CTest with eight jobs, including
the Python tests excluded by the release job. Counts refer to CTest entries.

The first concurrent CTest attempt shared a temporary root. Cases 580 and 582
used fixed directory names in `tests/test_dru_router.cpp` and interfered
across builds. I stopped that attempt and restarted both full suites with
separate `TMPDIR` and `KR_BUILD_DIR` values, `OMP_NUM_THREADS=1` and
`OPENBLAS_NUM_THREADS=1`. Both cases passed on both paths without changing
the builds. The table reports the isolated runs.

Full CTest failed on both builds. I retried every failed entry serially
with the default temporary directory. A dash marks a first-run pass.

| CTest entry | A retry | B retry |
| --- | --- | --- |
| `A full input pipe cannot block diagnostics or early exit` | passed | — |
| `KiCad plots rotated artwork and detects changes on a partly covered back stencil` | failed | failed |
| `python_check_diff_pairs` | passed | — |
| `python_guide_path` | passed | passed |
| `python_placement_eval` | — | passed |
| `python_placement_rules_332` | passed | — |
| `python_prompt_end_to_end` | failed | failed |
| `python_prompt_to_pcb` | failed | failed |
| `python_route_preview` | passed | passed |

The aperture test expects `KiCad,Pcbnew,10.0.9*` in Gerber headers.
KiCad produced `KiCad,Pcbnew,10.0.9-10.0.9~ubuntu26.04.1*` here.
In `tests/test_non_pad_aperture_verify.cpp`, the version guard at line 225
calls `SKIP` inside the assertion at line 283. Catch2 reports an unexpected
exception. This C++ case is included by the release workflow's test filter.

Two prompt tests could not locate `tools/prompt_to_pcb.py`. The lookup in
`src/cli.cpp` tries the tools directory beside the binary, then requires an
absolute path derived from `__FILE__`. Prefix mapping makes that fallback
relative. Both CLI and PCM archives lack the helper beside the router.
I reproduced exit 1 with `--prompt` on both extracted CLI and both extracted
PCM executables. In a separate diagnostic, I linked each source tree's
`tools` directory beside a copy of the corresponding extracted CLI. All
29 tests in the two prompt modules passed for each staged copy. The ZIPs
and CTest results above remain unchanged.

The guide and preview checks looked for the KiCad editor socket in the
default temporary root while KiCad used the isolated roots. The extension
pipe, differential-pair and placement evaluation checks timed out under
concurrent load. The placement rules check saw `kicad-cli` exit with signal 9.
The kernel logged an out-of-memory kill of `kicad-cli` during the run.

## Byte comparison

Each row gives the common size and SHA-256 for A and B. `hyperroute` is the
standalone executable and also the file extracted from `plugins/bin/hyperroute`
in each PCM ZIP. `PCM/metadata.json` is inside the archive. The separate
download metadata covers the finished ZIP.

| File | Bytes | SHA-256 on both paths |
| --- | ---: | --- |
| `hyperroute` | 40510864 | `531f9f8263e97310609fa11d8cda5c9e0309e7befc3f70462de81dd96e70b47c` |
| `hyperroute-kicad-pcm-v0.1.0-linux-x86_64.metadata.json` | 1100 | `44b3ac5e794f39ce5033c66f35f55f85e790bd4ee4f3b955ee688277965db9c4` |
| `hyperroute-kicad-pcm-v0.1.0-linux-x86_64.provenance.json` | 1037 | `65b9cf37983630dc0126111430452056e1c1350b4310f44f8a585f66fa88a466` |
| `hyperroute-kicad-pcm-v0.1.0-linux-x86_64.sbom.json` | 11557 | `303a7c0f22ba45a2d800105147bc9c7ba2767f3b7671690cd1cb22f1b2fea57d` |
| `hyperroute-kicad-pcm-v0.1.0-linux-x86_64.zip` | 18352113 | `e0b7d498dc15559755cbb85f99acd6280681c930757df1f3efe3827abfd664b7` |
| `hyperroute-kicad-plugin-v0.1.0-linux-x86_64.provenance.json` | 1040 | `d758072626e4a260aa0e4640520b3039f07ddd02621c4ed3f5260529f8b8db50` |
| `hyperroute-kicad-plugin-v0.1.0-linux-x86_64.sbom.json` | 12319 | `8aff228b2aee60869024141b463b87a92753f944696a05e8d1d1da68d56179de` |
| `hyperroute-kicad-plugin-v0.1.0-linux-x86_64.zip` | 36387647 | `899e8b931a00fa77711ed7d6d9dc5318d5de4d366f57c52f3dbbf9d2010a3197` |
| `hyperroute-v0.1.0-linux-x86_64.provenance.json` | 1027 | `14ea7dba276a68fd002dc8aaea85002218193a2d6299302e0da65ff46389b779` |
| `hyperroute-v0.1.0-linux-x86_64.sbom.json` | 1855 | `159637ee23c81c5209dcb7c0e16cf499e376ff4d65e11b2361e22cd77bbbbfdf` |
| `hyperroute-v0.1.0-linux-x86_64.zip` | 18062125 | `793bf5b38e45878571ec34ba20e4d3eda55ad4a59c3fe4c63ced607ad9f30ad7` |
| `linux-x86_64.manifest.json` | 515 | `97a6ef0cef3a0fde21cee6dfed721227a7d33a9edb1781a7ada25ae25050d94d` |
| `PCM/metadata.json` | 840 | `e628e1aa0d52459dafe431f2315dee6ecaa85e4fbd6340f61887c64b11d2b87c` |

I derived the tag with `tools/check_version.py`, ran `tools/package_release.py`
and checked both CLI and manual plugin archives with `tools/check_release_zip.py --run`.
I built the PCM ZIP with `tools/build_pcm_package.py` and ran its `--check` mode.
The Linux manifest binds the three archives to the commit and compiler.

`tools/build_release_attestation.py` writes a CycloneDX 1.5 SBOM and an in-toto
statement with SLSA v1 provenance for each ZIP. The statements are the unsigned
attestations. I called its Linux `process(..., verify=True)` with the compiler
read from each build because the CLI's `--verify` expects all three platforms.
I checked each SBOM file digest and statement subject against the archives.
The tool emits the workflow's standard builder ID even in a local run.
These records provide no authenticated builder identity.
`tools/check_reproducible.py` compared both distribution directories and the
two executables without exclusions.

## Extracted PCM round trips

I unpacked each PCM archive into a fresh directory outside the build trees,
checked the extracted executable's version and commit, then passed its full
path to `tools/kicad_roundtrip.py run`. The runs used KiCad 10.0.9 with
`KR_NO_SWIG=0`, project rules, stripped pours and `--threads 16`.
Board and project hashes matched 0038. The harness ran
`kicad-cli pcb drc --severity-error` on the stripped and routed boards and
compared violations by identity and multiplicity. All counts and session
hashes below are common to A and B. KiCad and the router agreed on routed
connections. The expansion counts and session hashes also matched 0038.

| Demo | Routed | Expansions | Baseline errors | Routed errors | New errors | Opens | SES bytes | SES SHA-256 |
| --- | ---: | ---: | ---: | ---: | ---: | ---: | ---: | --- |
| `ecc83-pp` | 20/20 | 51955 | 0 | 0 | 0 | 0 | 2194 | `5ac6e1e20abe486347c8f10d15136b868023756557adbb64b31f54026f116056` |
| `pic_programmer` | 125/125 | 3247439 | 0 | 0 | 0 | 0 | 14597 | `b322b8dbcba09e189d7fa123f7670eb469cb0aea5f526942b3150e0c61993107` |
| `complex_hierarchy` | 112/112 | 1029658 | 1 | 1 | 0 | 0 | 13624 | `14f6a629341c598c650bf44321674a20bbf0477847afe02422dd66e49c9abf12` |

`complex_hierarchy` had the same `silk_overlap` on the same two objects
before and after routing. Both runs left zero new errors and zero opens.

### Why the DSN hashes differ from 0038

The raw DSN header includes the output directory. The harness removes that
prefix when calculating `canonical_dsn_sha256`. These hashes agree between A
and B. KiCad also embeds its package suffix in `host_version`. Substituting
`ubuntu24.04.1` for `ubuntu26.04.1` in memory reproduced the 0038 hashes for
`ecc83-pp` and `complex_hierarchy`. For `pic_programmer`, the pinned exporter
also emits one `HR_OUTLINE_V1_` constant for a concave pad, introduced in
`11a6c508a`. Omitting just that extra line as well reproduced its 0038 hash.
These diagnostic substitutions were made after routing. All SES and
distribution hashes cover original, unmodified bytes.

## Python checks

I ran these unittest selections separately with `KR_ROUTER` set to the path A
executable. The two dotted selectors cover the release workflow and
packaging assertions in broader test modules. These counts overlap CTest.
No selected test failed or skipped.

| Module or selector in `tests/python` | Passed |
| --- | ---: |
| `test_ai_e2e_hardware_qa` | 13 |
| `test_ai_release_dossier` | 13 |
| `test_checks` | 93 |
| `test_gui_options.GuiAppIconSync.test_release_checks_the_installed_macos_icon` | 1 |
| `test_pcm_release` | 11 |
| `test_plugin_tabs.ControllerLogUiAndPackagingTest.test_release_zip_packaging_and_ci_coverage_include_plugin_tabs` | 1 |
| `test_release_jobset` | 20 |
| `test_release_manifest` | 38 |
| `test_reproducible_release` | 15 |
| Total | 205 |

The [machine-readable record](results.json) has SHA-256
`977229e3b942d14f9e1620e1a4719960e570b880cb24001cd2110f0035da2aea`.
Run `python3 -m unittest tests/python/test_item137_linux_release_record.py`
from the repository root to check the evidence offline.
