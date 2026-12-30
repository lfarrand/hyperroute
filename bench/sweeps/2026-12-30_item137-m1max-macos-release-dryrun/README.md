# Item 137 · Unsigned macOS arm64 dry run, 30 December 2026

Two clean builds of `2829a362f608ff4308aba81e9cd347aa33ee9af8` ran on one M1 Max.
The project version at this commit is `0.1.0`. The filename version `v0.1.0` came from
the dry-run version check. No tag, publisher signature, notarization or publication
took place. Publisher signing stays deferred to item 20 (`v0.2.0`).

## Results

All three ZIPs and their eight JSON files matched byte for byte with no exclusions.
The [ledger](results.json) gives both sets of hashes and the release tools' output.

| Archive | SHA-256 in both builds |
| --- | --- |
| `hyperroute-kicad-pcm-v0.1.0-macos-arm64.zip` | `17713471121e1c142ca89eb9eb90b18b9b37acc92a16032348a52bc7c529a2a0` |
| `hyperroute-kicad-plugin-v0.1.0-macos-arm64.zip` | `8340417f36131897e10c9444c510e72c77bdcf49fe3706632142b6fb4592fb3d` |
| `hyperroute-v0.1.0-macos-arm64.zip` | `7fe42e26c660aef808c36ca8774cb275b2a15b820246fc316b549f55b6fed343` |

- Both Release builds used `-O3 -ffp-contract=off`. Each passed the installed app and icon
  checks. CTest reported 5,485 passes, 32 skips and zero failures per build.
- `check_release_zip.py --run` passed for the CLI and manual plugin, including isolated
  IPC imports. `build_pcm_package.py` passed the PCM v1 schema, payload and download checks.
- `build_release_attestation.py` wrote and verified the unsigned manifest, three CycloneDX
  1.5 SBOMs and three in-toto statements with SLSA v1 provenance. All four copies of the
  router in each set matched. Apple’s linker supplied only an ad hoc signature with no team ID.
- Each fresh PCM extraction routed 20/20 connections on `ecc83-pp` using KiCad 10.0.9
  for export, import and DRC. Both stripped and routed boards had zero violations.
  Both sessions matched PC record 0038 exactly, SHA-256
  `5ac6e1e20abe486347c8f10d15136b868023756557adbb64b31f54026f116056`.
  KiCad printed a headless `create wxApp` diagnostic and completed both round trips.

The release tools passed all 119 tests with the live router. The three other release
suites passed 70 and skipped one Linux-only tracing test. CMake selected Python 3.15.3
for its own build helpers. The release tools ran under Python 3.12.14.

## Limits and follow-up

The workflow's `--verify` loop requires all three platforms. This run called its macOS
verifier directly. The provenance generator always names GitHub Actions as the builder,
even for these local builds. Make the builder ID configurable before using local records
as proof of origin. The GUI and tests linked against Homebrew libraries targeting macOS
27.0 while the build targeted 26.2. The archived router links only to system libraries.

## Reproduction

Use Python 3.12 for packaging, Ninja and GLFW. Start in a clean checkout at the commit above.
Set `DEMO` to the directory containing the original `ecc83-pp.kicad_pcb` and its project.
Use an absolute directory name. The ledger pins both input hashes to PC record 0038.
Start with empty output and build directories.

```bash
set -euo pipefail
export ZERO_AR_DATE=1
commit=$(git rev-parse HEAD)
export SOURCE_DATE_EPOCH=$(git log -1 --format=%ct)
root=$PWD
K=/Applications/KiCad/KiCad.app/Contents
export PATH="$K/MacOS:$PATH"
kp="$K/Frameworks/Python.framework/Versions/Current/bin/python3"
mkdir -p /tmp/hr137-out/{a,b,tmp,src-b}
cd /tmp/hr137-out
export TMPDIR="$PWD/tmp"
for n in 1 2; do
  if [ "$n" = 1 ]; then src=$PWD/src-a; out=a
  else src=$PWD/src-b/nested; out=b; sleep 2
  fi
  git clone --local --no-checkout "$root" "$src"
  git -C "$src" checkout --detach "$commit"
  build=/tmp/hr137-build-$n
  t=$src/tools
  tag=v$(python "$t/check_version.py")
  python "$t/check_version.py" --tag "$tag" --sources
  cmake -S "$src" -B "$build" -G Ninja -DCMAKE_BUILD_TYPE=Release \
    -DKR_REPRODUCIBLE_BUILD=ON -DKR_BUILD_GUI=ON -DKR_WERROR=true -DKR_BUILD_COMMIT="$commit"
  cmake --build "$build" --parallel 4
  ctest --test-dir "$build" --output-on-failure --parallel 8 -E python
  (
    cd "$out"
    cmake --install "$build" --component GUI --prefix "$PWD/stage"
    app=stage/hyperroute-gui.app/Contents
    plutil -lint "$app/Info.plist"
    test "$(plutil -extract CFBundleIconFile raw -o - "$app/Info.plist")" = HyperRoute.icns
    test "$(plutil -extract CFBundleExecutable raw -o - "$app/Info.plist")" = hyperroute-gui
    "$app/MacOS/hyperroute-gui" --version
    cmp "$build/HyperRoute.icns" "$app/Resources/HyperRoute.icns"
    iconutil -c iconset -o check.iconset "$app/Resources/HyperRoute.icns"
    for png in "$build"/HyperRoute.iconset/*.png; do test -s "check.iconset/$(basename "$png")"; done
    python "$t/package_release.py" --binary "$build/hyperroute" --tag "$tag" \
      --platform macos-arm64 --out-dir dist --source-date-epoch "$SOURCE_DATE_EPOCH" --root "$src"
    python "$t/check_release_zip.py" --run dist/*.zip
    python "$src/tests/python/test_pcm_release.py"
    python "$t/build_pcm_package.py" macos-arm64 --binary "$build/hyperroute"
    python "$t/build_release_attestation.py" --platform macos-arm64 --build "$build" --commit "$commit"
    python "$t/check_release_zip.py" dist/hyperroute-v*.zip dist/hyperroute-kicad-plugin-*.zip
    PYTHONPATH="$t" python - "$commit" "$build" <<'PY'
from pathlib import Path
import sys
import build_release_attestation as a
print(a.process(Path("dist"), "macos-arm64", sys.argv[1],
                a.compiler(Path(sys.argv[2])), "unsigned", verify=True))
PY
    python "$t/check_release_zip.py" --run dist/hyperroute-v*.zip dist/hyperroute-kicad-plugin-*.zip
    python "$t/build_pcm_package.py" macos-arm64 --check
    unzip -q dist/hyperroute-kicad-pcm-*.zip -d fresh
    KR_NO_SWIG=0 "$kp" "$t/kicad_roundtrip.py" run "$DEMO/ecc83-pp.kicad_pcb" live \
      "$PWD/fresh/plugins/bin/hyperroute" --route-timeout 3600.0 --threads 16 > route.json
    shasum -a 256 live/ecc83-pp.ses
  )
done
python src-a/tools/check_reproducible.py a/dist b/dist --json reproducibility-report.json
cmp a/live/ecc83-pp.ses b/live/ecc83-pp.ses
cd src-a
export KR_ROUTER=/tmp/hr137-build-1/hyperroute KR_REQUIRE_LIVE=1
python -m unittest tests/python/test_{checks,pcm_release,reproducible_release}.py
python -m unittest tests/python/test_{ai_release_dossier,release_jobset,release_manifest}.py
```
