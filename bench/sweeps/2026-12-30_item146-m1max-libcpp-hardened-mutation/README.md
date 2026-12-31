# Item 146. Extensive libc++ hardening on Apple M1 Max

30 December 2026, `macos-arm64`, macOS 27.3.1, in use.
Base `2829a362f608ff4308aba81e9cd347aa33ee9af8`.
This record covers functional hardening, determinism and mutation-kill
verification. It makes no wall-clock speed claim.

**No libc++ hardening assertion tripped.** One opt-in ngspice 47 check failed
twice. Four cases skipped. The [record](results.json) lists each first-run
failure or skip by CTest ID and name, with its final outcome.

## Full suite

These totals count each registered entry once, using the rerun result where
available. The second row is a subset of the first.

| Suite | Passed | Failed | Skipped | Total |
| --- | ---: | ---: | ---: | ---: |
| `ctest` | 5651 | 1 | 4 | 5656 |
| `kr_tests` | 5417 | 1 | 4 | 5422 |

The unfiltered parallel run had 5634 passes, 17 failures and 5 skips.
Within it, `kr_tests` had 5404 passes, 13 failures and 5 skips.
CTest also ran the separate asset executable as one entry. Its eight
Catch2 cases passed individually, giving 5425 passes, one failure and
four skips across both Catch2 executables after reruns.

- I ran all 17 failures serially on the same binaries without the extra
  macOS network sandbox. Sixteen passed. Fifteen involved workers, local
  actions or solver processes that use their own sandbox. The other, 5338,
  failed to create a clock-named temporary directory in parallel.
- **3924, `ngspice preserves S port order, roots and the selected harmonic`**,
  still failed at `tests/test_spice_sim.cpp:326`. The two-port probe reported
  `Missing ngspice vector: v(S_1_1)`. A separate 50-ohm two-port run confirmed
  that ngspice 47 wrote `S_1_1` with type `s-param`. The reader in
  `src/spice_sim.cpp:1243` requires `v(S_1_1)`. Check both raw formats in a
  follow-up before accepting this solver version.
- 2521 passed with KiCad's bundled Python providing `pcbnew`. Cases 722,
  4364 and 4853 skipped because `tests/kicad_drc.hpp` checks fixed Unix
  locations and misses the application bundle even with the CLI on PATH.
  Case 776 skipped because the SatNOGS COMMS board was an LFS pointer.

## Golden sessions

All three cases in `tests/test_golden.cpp` passed (164 assertions).
The wider `[golden]` selection also passed all 29 cases directly.
The crossing search rules reproduced identical session bytes for each
rule at 1, 4 and 16 threads. All five FNV-1a hashes matched the base.

| Session | Hash |
| --- | --- |
| Crossing, default and Off | `0x654bfb51ba711c29` |
| Four-layer SMD | `0x26d319b74fa4269b` |
| Reverse conflict | `0xd1f50581d2f7b657` |
| Crossing, Index | `0x99773c42681b04a5` |
| Crossing, Straight | `0xe59ed9d83da54697` |

## Targeted mutations

**7/7 killed (100%)** on arm64. Of nine defined mutants, the three geometry
changes, three verifier changes and scalar via boundary change all caused
Catch2 assertion failures. The via baseline exposed only `reference`.
Mutants 8 and 9 require AVX2 and AVX-512. They remain untested here.
The [Linux GCC 15 record](../2026-12-28_item146-mutation-quality/README.md)
exercised all nine. The percentage agrees, with different coverage.

```text
Detected 7/7 faults. Survived: 0. Not tested: 2.
```

All 13 runner tests passed. I called `tests/mutation.py`'s `measure()`
directly in a disposable clone to reuse the disconnected hardened build.
The runner checked six cases before mutation. All five source SHA-256
hashes matched after restoration. I rebuilt and all six cases passed again.

## Build and checks

The Homebrew Catch2 package was absent. I used a local archive of the clean
Catch2 v3.7.1 tag (`fa43b77429ba76c462b1898d6cd2f2d7a9416b14`), the version
pinned in CMake. The build compiled Catch2 with the same hardening as the
router. No packages or LFS objects were downloaded.

To repeat the build, use a disposable checkout of the base, set `CATCH_SRC`
to that unpacked tag and `BUILD` to an empty directory outside the checkout.

```sh
flag=-D_LIBCPP_HARDENING_MODE=_LIBCPP_HARDENING_MODE_EXTENSIVE
cmake -S . -B "$BUILD" -G Ninja -DCMAKE_BUILD_TYPE=Release \
  -DFETCHCONTENT_FULLY_DISCONNECTED=ON -DFETCHCONTENT_SOURCE_DIR_CATCH2="$CATCH_SRC" \
  -DCMAKE_CXX_FLAGS="$flag" -DCMAKE_OBJCXX_FLAGS="$flag" -DCMAKE_EXPORT_COMPILE_COMMANDS=ON
cmake --build "$BUILD" --parallel 9
"$BUILD/tests/kr_tests" 'golden:*' -s
ctest --test-dir "$BUILD" -C Release --parallel 7 --output-on-failure
python3 -m unittest tests/python/test_mutation.py
PYTHONPATH=tests python3 -c 'from pathlib import Path
import mutation, sys
sys.exit(bool(mutation.measure(Path.cwd(), Path(sys.argv[1]))))' "$BUILD"
```

Apple Clang 17.0.0 compiled a C++20 probe with `-O3 -DNDEBUG` and the flag
above. After including `<vector>`, it required the extensive mode macro to
exist and checked `static_assert(_LIBCPP_HARDENING_MODE == _LIBCPP_HARDENING_MODE_EXTENSIVE)`.
The preprocessor reported libc++ 200100 and extensive mode `(1 << 4)`.
All 1057 compile commands carried the flag, including the Objective-C++
source. The linker warned about a duplicate core library and an OpenSSL
library built for macOS 27.0 with a 26.2 deployment target. Both executables
ran on macOS 27.3.1. This run does not verify deployment on 26.2.

The full run used Python 3.15.3, KiCad 10.0.9 on PATH and ngspice 47.
I set `KR_TEST_NGSPICE`, `KR_TEST_ZONE_REFILL`, `KR_TEST_IDX`,
`KR_TEST_LOCAL_CLEARANCE`, `KR_TEST_SILK_REFDES` and `KR_POUR_BRIDGE_KICAD`
to 1. I pointed `KR_HR_DEMOS` and `KR_ASSET_DEMOS` at a local copy of the
demos and `KR_ITEM420_LIVE_DIR` at an empty directory. I staged the
StickHub demo at the relative lookup path under the test working directory.
The first pass blocked external IP connections and allowed loopback.
All reruns used local fixtures. The workflow run on main remains open.
