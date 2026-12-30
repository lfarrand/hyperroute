# Item 316. Two macOS arm64 release builds, 29 December 2026

Two independent clones of `e6d74da55402b1a2655c0951fb0c7c6290cd2105` built on one
Apple M1 Max. The release executables and all three ZIPs matched byte for byte.
[results.json](results.json) gives both digests and sizes for each comparison,
the UTC timestamps, build inputs, Mach-O load commands and check outputs.

This is a local pre-signing check. The linker supplied the normal ad-hoc signatures.
No Developer ID signing or notarization ran. Item 316 still needs a release dry run
on separate macOS runners.

## What changed

At the starting commit `2aabd609fec1310cdcc5c96ef9829025c93110ea`, both CLI
executables linked and all three archives matched. Both GUI builds stopped under
`-Werror` at the SDK deprecations for `glReadPixels`, `glViewport`, `glClearColor` and
`glClear`. The macOS GLFW backend now opts into the SDK's `GL_SILENCE_DEPRECATION`
before including GLFW. Other deprecation diagnostics remain enabled. The release
workflow checks macOS builds with `KR_WERROR`, and the live packaging test now
compares the PCM ZIP and its download metadata too.

The checks below use fresh clones and empty build directories after the fix.
Compare A with B at the same revision. Each revision embeds its own commit ID
and uses its own Git commit time.

The first run of the fixed commit used the Homebrew GLFW 3.5.1 bottle. Its
dylib targets macOS 27.0, so ld warned three times per build about linking
it into targets for 26.2. All comparisons still matched within that run.
For the warning-free run, both builds used the same static GLFW 3.5.1
built from the verified formula source for 26.2. This changed the GUI link.
The CLI and all three ZIPs also match the Homebrew run.

## Inputs

- macOS 27.3.1 (26C91), arm64, SDK 26.2, Apple Clang 17.0.0 (clang-1700.6.3.2), ld-1230.1.
- CMake 4.5.2, Ninja 1.13.2, GLFW 3.5.1, Catch2 v3.7.1, Python 3.12.14, zlib 1.2.12.
- `SOURCE_DATE_EPOCH=1798552349`, `ZERO_AR_DATE=1`. The ZIP timestamp rounds down
  to 2026-12-29 13:52:28 UTC. The two builds overlapped and used four jobs each.

| Attempt | Source | Build | Build start (UTC) |
| --- | --- | --- | --- |
| A | `/tmp/hr-repro-a/src` | `/tmp/hr-repro-a/build-a` | 14:03:17 |
| B | `/tmp/hr-repro-b-longer-path/source-tree` | `/tmp/hr-repro-b-longer-path/build-b-independent` | 14:03:25 |

## Results

| File | Bytes | SHA-256 in both attempts |
| --- | ---: | --- |
| `hyperroute` | 30487064 | `3f9c3b32c6f2687548c3fccd3470141f5be51a17baa616d3372eadce923f7757` |
| `hyperroute-gui` | 29488000 | `781c5ee96fbade7edc4b6e42d7efc104cc83faed838ba2a36e76e57e2f3c69ea` |
| `kr_drc_refill_repair` | 27299064 | `aeccec3f34d9bc4fac911a2378b9ffd157794e8c93f28134e95a692b9aa12fe3` |
| `hyperroute-kicad-pcm-v0.1.0-macos-arm64.zip` | 14320239 | `182e0b0fca3d423b4e8a75ee95cf135527fe2f4a144a3dc13cfe6ff63893b11f` |
| `hyperroute-kicad-plugin-v0.1.0-macos-arm64.zip` | 28363231 | `984299f610b571fcb8e3bbece2c3aebe885d8403893ff1a99e2013f89b28e78b` |
| `hyperroute-v0.1.0-macos-arm64.zip` | 14060384 | `86df35f73caf25d2cca956c0ef254fa6e7d5b1b4ae1589d4c66bcca843ab3d48` |

Both builds finished with zero warnings. Packaging began after each CLI linked,
while the test targets were compiling. The checker reported 19 matches and
no differences, with no exceptions allowed. They cover the three executables,
two static libraries, three installed app files, three ZIPs and eight release
records. The test runners use absolute fixture paths and are outside the release set.

- The Mach-O UUIDs, build versions and ad-hoc signatures matched. No executable
  contained a scratch path, DWARF segment or run path. Strict signature verification
  passed on the standalone executables. The unsigned app bundle has no resource seal.
- Both installed apps passed the plist, icon and version checks. The archive checks
  ran the CLI and manual plugin routers, imported the IPC modules and validated
  the PCM package, download metadata and release records. All four archived copies
  in each attempt matched that build's router.
- Both attempts passed 15 reproducibility tests with the live router, 11 PCM tests and two golden
  cases with 32 assertions. The briefs suite passed 47 tests, CI Python passed 13,
  and GUI options passed five. The additional release-manifest suite passed 37
  and skipped its live editor check because `kicad-cli` was unavailable.
- The option check found 315 documented options. The version source check reported
  `0.1.0`. The local path check and `git diff --check` passed.

## Parallel release tests

The first `ctest --parallel 8 -E python` run in each clone had one failure among
3,865 cases. In A the scene cache fixture could not create its directory. In B
the PCB view fixture failed at the same operation. Both failures passed when
run alone. Both fixtures claimed a name derived only from the current clock tick.

The test-only patch in `2e0cbfe646237004781ce14d50864a462b51936d` retries
an occupied name with a suffix. A regression test requests the same name twice
and checks that the two directories are distinct. Both clones received that
patch after the release comparisons. The build commit and epoch stayed fixed.
All 19 file pairs retained the recorded hashes after rebuilding the tests.

The two affected suites passed 39 cases (3,839 assertions) per build. The full
non-Python CTest reruns each passed 3,846 cases and skipped 20, with no failures.
The skips need the editor, a demo or board fixture, or the optional circuit simulator.

## Repeat the check

Use two fresh clones at the tested commit and run this from each clone's parent
directory with the corresponding source and build directory names in `src` and
`build`. Start the second build at a different wall-clock time. Use Python 3.12
with Ninja. To reproduce the local GLFW build, unpack the GLFW 3.5.1 source
archive (SHA-256 in the results), then run the following in its parent directory.

```sh
export glfw_prefix="$PWD/glfw"
cmake -S glfw-3.5.1 -B glfw-build -G Ninja -DCMAKE_BUILD_TYPE=Release \
  -DCMAKE_INSTALL_PREFIX="$glfw_prefix" -DBUILD_SHARED_LIBS=OFF -DGLFW_BUILD_TESTS=OFF \
  -DGLFW_BUILD_EXAMPLES=OFF -DGLFW_BUILD_DOCS=OFF -DCMAKE_OSX_DEPLOYMENT_TARGET=26.2
cmake --build glfw-build --parallel 4
cmake --install glfw-build
```

Run these commands in each clone's parent directory.

```sh
set -eu
commit=$(git -C "$src" rev-parse HEAD)
export ZERO_AR_DATE=1
export SOURCE_DATE_EPOCH=$(git -C "$src" log -1 --format=%ct)
tag=v$(python3 "$src/tools/check_version.py")
python3 "$src/tools/check_version.py" --tag "$tag" --sources
cmake -S "$src" -B "$build" -G Ninja -Dglfw3_DIR="$glfw_prefix/lib/cmake/glfw3" -DCMAKE_BUILD_TYPE=Release \
  -DKR_REPRODUCIBLE_BUILD=ON -DKR_WERROR=ON -DKR_BUILD_GUI=ON -DKR_BUILD_COMMIT="$commit"
cmake --build "$build" --parallel 4
cmake --install "$build" --component GUI --prefix "$PWD/stage"
"$build/tests/kr_tests" '[golden]'
python3 "$src/tools/package_release.py" --binary "$build/hyperroute" --tag "$tag" \
  --platform macos-arm64 --out-dir dist --source-date-epoch "$SOURCE_DATE_EPOCH" --root "$src"
python3 "$src/tools/check_release_zip.py" --run dist/*.zip
python3 "$src/tools/build_pcm_package.py" macos-arm64 --binary "$build/hyperroute"
python3 "$src/tools/build_pcm_package.py" macos-arm64 --check
python3 "$src/tools/build_release_attestation.py" --platform macos-arm64 --build "$build" --commit "$commit"
```

From a checkout of the tested commit, compare the outputs without exceptions.

```sh
set -eu
a=/tmp/hr-repro-a
b=/tmp/hr-repro-b-longer-path
for file in hyperroute hyperroute-gui.app/Contents/MacOS/hyperroute-gui \
            kr_drc_refill_repair libkr_core.a libkr_imgui.a
do
  python3 tools/check_reproducible.py "$a/build-a/$file" "$b/build-b-independent/$file"
done
python3 tools/check_reproducible.py "$a/stage" "$b/stage"
python3 tools/check_reproducible.py "$a/dist" "$b/dist"
```
