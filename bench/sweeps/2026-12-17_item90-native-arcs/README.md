# Item 90. Native copper arcs and differential pairs

## Synthetic board

The [input board](../../../tests/fixtures/arc-pair.kicad_pcb) has a semicircle on DP_P.
DP_N has two consecutive 5 mm tracks. The width is 0.3 mm.
The maximum amplitude is 1.2 mm. Each end margin is 0.55 mm.

The [tuner](tune.cpp) replaced both DP_N tracks. It kept the original DP_P arc.
The [report](tune.json) gives an initial mismatch of 2.2832 mm.
The final mismatch met the 1 µm limit. The peak local mismatch was 1.1416 mm.

KiCad 10.0.9 found zero violations and zero open connections on both boards.
See the [input report](before.json), [output board](tuned.kicad_pcb) and [output report](after.json).
The reports include errors and warnings. Each report lists the checks that KiCad ignored.

## Reproduction

Run these commands from the repository root with a MinGW build of `kr_core`.
Set `B` to the external build directory. Add `--coverage` to the link command for a coverage build.

```sh
E=bench/sweeps/2026-12-17_item90-native-arcs
F=tests/fixtures/arc-pair.kicad_pcb
g++ -std=c++20 -ffp-contract=off -Iinclude "$E/tune.cpp" "$B/libkr_core.a" -lws2_32 -o "$B/arc90.exe"
"$B/arc90.exe" "$F" "$B/tuned.kicad_pcb" > "$B/tune.json"
cp "$F" "$B/arc-pair.kicad_pcb"
kicad-cli pcb drc --format json -o "$B/before.json" "$B/arc-pair.kicad_pcb"
kicad-cli pcb drc --format json -o "$B/after.json" "$B/tuned.kicad_pcb"
```

## Checks on 17 December 2026

The PC was in use. The build used MinGW GCC 16.2.0, Ninja, Catch2 3.7.1 and `KR_WERROR=ON`.
The release flags were `-O1 -DNDEBUG -Wa,-mbig-obj`.
The seven changed C++ source files also used `--coverage -O0 -g`.

The native round-trip harness selected the KiCad 10.0 installation.
`kicad-cli version` and `pcbnew.GetBuildVersion()` both returned `10.0.9`.

- CTest passed 1017 of 1017 tests at `d6391b8c`. Some Python modules skipped optional cases.
  The native round-trip module ran all 29 tests.
  It checked byte preservation, KiCad DRC parity and DSN pad and net parity on 8 demos and 21 KRT boards.

- KiCad checked the synthetic board at `de93bca7`.
- At `22845a0d`, Catch2 passed 33,208 assertions in 84 cases with seed 90.
  The tests include the `CSI_CLK` pair on `qfn_csi_underpad_diff`.
  The filter was `[diff_pair],[diff_pair_inspector],[diff_pair_tuner],[kicad_pcb],[length_match],[board_audit],[audit_report],[golden]`.

- [gcov](coverage.json) recorded hits on 444 of 446 changed executable lines (99.55%).
  The count uses lines in `src` and `include` from `git diff -U0 8f44be78 22845a0d`.
  The compiler gave no line counts for the option fields in `diff_pair_router.hpp` and `diff_pair_inspector.hpp`.
  The count excludes lines without executable code. The coverage figure applies only to this change.

The contact tests include an arc endpoint, track, terminal pad and via on the interior of a curve.
A 0.5 mm centerline offset breaks the connection. A track on another layer needs a via.
The via test in the length matcher uses 235 µm of the 1565 µm barrel.

The pair tests compare the mask and via corrections with analytical values.
No hardware measurements support these models. This work changes the native C++ API.
The tests do not measure DSN routing performance.
