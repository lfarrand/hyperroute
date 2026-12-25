# Return paths at signal layer changes

## Saved copper, 19 December 2026

The audit read copies of the eight KiCad demos and 21 KRT boards on Windows.
It used KiCad 10.0.9 and MinGW GCC 16.2.0. It did not route a board or fill a zone.

The audit reported 1,310 transitions. The nearest return was within 2.5 mm for 17
and beyond 2.5 mm for 438. The other 855 have status `unknown`.

- **Stack** means that the board has no complete copper stackup (132).
- **Missing** means that at least one side has no reference fill at the probe points
  (720). Copper can exist elsewhere on this layer.
- **Ambiguous** means that the probes found more than one possible reference (3).
  This takes priority over missing fill on the other side.

The via count includes reference nets. The other columns count changes between
consecutive signal contacts on a via stack or a plated pin. The audit omits a shared
continuous reference. Zero rows do not give a board a pass. See the
[user guide](USER_GUIDE.md#check-the-return-path-at-a-signal-via).

| Suite | Board | Stackup present | Vias | Pass | Fail | Stack | Missing | Ambiguous |
| --- | --- | --- | ---: | ---: | ---: | ---: | ---: | ---: |
| demo | ecc83-pp | yes | 0 | 0 | 0 | 0 | 0 | 0 |
| demo | interf_u | yes | 84 | 0 | 0 | 0 | 81 | 0 |
| demo | pic_programmer | yes | 6 | 0 | 0 | 0 | 11 | 0 |
| demo | StickHub | yes | 87 | 11 | 1 | 0 | 15 | 0 |
| demo | multichannel_mixer-unrouted | no | 19 | 0 | 0 | 0 | 0 | 0 |
| demo | complex_hierarchy | yes | 0 | 0 | 0 | 0 | 0 | 0 |
| demo | kit-dev-coldfire-xilinx_5213 | yes | 253 | 2 | 45 | 0 | 119 | 3 |
| demo | video | yes | 808 | 4 | 392 | 0 | 301 | 0 |
| KRT | cap_chain | no | 0 | 0 | 0 | 0 | 0 | 0 |
| KRT | esp_prog | no | 0 | 0 | 0 | 0 | 0 | 0 |
| KRT | fb_t2q_fresh | yes | 9 | 0 | 0 | 0 | 9 | 0 |
| KRT | fb_t2q_human | yes | 119 | 0 | 0 | 0 | 97 | 0 |
| KRT | fb_t2q_pairs | yes | 9 | 0 | 0 | 0 | 9 | 0 |
| KRT | fb_t2q_pairs2 | yes | 11 | 0 | 0 | 0 | 11 | 0 |
| KRT | flat_hierarchy | yes | 0 | 0 | 0 | 0 | 0 | 0 |
| KRT | glasgow_revC | yes | 0 | 0 | 0 | 0 | 0 | 0 |
| KRT | haasoscope_pro_max_test | yes | 4 | 0 | 0 | 0 | 0 | 0 |
| KRT | lvds_converter_dualclk | yes | 0 | 0 | 0 | 0 | 0 | 0 |
| KRT | orangecrab_ext_pll | no | 136 | 0 | 0 | 132 | 0 | 0 |
| KRT | qfn_csi_underpad_diff | no | 0 | 0 | 0 | 0 | 0 | 0 |
| KRT | qfn_diffpair_escape | no | 0 | 0 | 0 | 0 | 0 | 0 |
| KRT | qfn_interior_pads | no | 0 | 0 | 0 | 0 | 0 | 0 |
| KRT | qfn_underpad_coupling | no | 0 | 0 | 0 | 0 | 0 | 0 |
| KRT | rp2350_fpga_eensy_prePlane | yes | 70 | 0 | 0 | 0 | 67 | 0 |
| KRT | sonde_u | yes | 0 | 0 | 0 | 0 | 0 | 0 |
| KRT | splitflap_driver | no | 0 | 0 | 0 | 0 | 0 | 0 |
| KRT | tigard | no | 0 | 0 | 0 | 0 | 0 | 0 |
| KRT | ulx3s | yes | 0 | 0 | 0 | 0 | 0 | 0 |
| KRT | watchy | yes | 0 | 0 | 0 | 0 | 0 | 0 |

## Check against KiCad

The [replay](return_via_check/check.py) reads the saved copper with `pcbnew`.
It gets the layer order from KiCad and checks the stackup flag. It uses KiCad
contact tests, the nearest point on each straight segment and the saved filled
polygon outlines. It does not infer a plane from the nearest patch of copper.

The check covered 1,256 signal via transitions. It found 408 with distinct
references, 660 with missing fill, 132 without a stackup and 3 with ambiguous
references. Both sides of the other 53 used the same filled outline.
The corrected audit agreed in all 1,256 cases.

### Arc and pin contacts

On StickHub, 11 of the 1,256 transitions have an arc contact. KiCad checked
the copper shapes for contact. The check used the arc centre, radius and
signed angle from KiCad to follow the track from the nearest point. The
11 transitions have 14 arc contacts. Thirteen probes reached an arc end.
One stopped on the curve. Four transitions have two references. Seven still
lack fill at one or both probes.

At `9159e5c9`, the advisory stopped at the ends of short chords. It missed
GND on three of the four transitions. The probes now follow the original
arc to the distance limit or its end. All three returns are within 2.5 mm.

| Signal | Via centre (mm) | Nearest return (mm) |
| --- | --- | ---: |
| `/D+` | 146.947546, 102.650703 | 1.720965 |
| `/U6D+` | 143.71, 98.84 | 0.707493 |
| `Net-(D19-1)` | 143.75, 86.25 | 1.031746 |

The check compared the contact layers and local fill for all 107 reported
pin rows. It used the pad and track copper shapes on each layer. It did
not search for omitted pin rows. On `rp2350_fpga_eensy_prePlane`, the two
overlapping pads of U8 pin 13 on `/T8F49I2X/PIN.11` form one group.
Their drill centres are at (139.61, 118.975) and (140.88, 118.975) mm.
The row gives their midpoint (140.245, 118.975) mm. The tracks touch
on In1.Cu and In2.Cu. Neither side has reference fill at the probes.
The result stays `unknown`.

### Return distances

For the 443 capacitor distances, the check used the reported part, the two pad
nets and the midpoint of the pads. For the 12 StickHub distances, it used the
closest barrel on the same net. All distances agreed within 0.000001 mm.
This checks the coordinates and the limit. It does not independently establish
all copper connections or exclude a closer connected capacitor.

### Differences from the handoff

At `b17330f2` the audit reported 14 passes, 416 failures and 884 unknowns.
A probe could start at the via centre and run parallel to a track that touched
the side of the via. It could also accept the first island or omit a transition
before it checked all possible references.

- On `video`, the audit reported failures at `/DQ18` (153.797, 121.666) mm and
  `/TVI1` (190.119, 97.155) mm. At `/DQ18` the old probe hit `+5V` at
  (152.658, 121.666) mm. The B.Cu track is at Y = 121.285 mm. KiCad shows no
  In2.Cu fill at the new probe (152.277, 121.285) mm. Both rows are now unknown.
- On `coldfire`, `/DTIN0` at (130.048, 95.25) mm now has GND on In1.Cu and
  +3.3V on In2.Cu. The audit reports C112 at 3.812116 mm. In total, 22 vias
  and two pins changed from unknown to beyond the limit.
- Six previous unknowns used one shared outline. The audit now omits them.
  Two omitted changes on `coldfire`, `/xilinx/XIL_D11` and `/xilinx/XIL_D30`,
  now show ambiguous references. The third ambiguous row is `/xilinx/XIL_D32`.

### Repeat the check

Use PowerShell at the repository root with MinGW GCC and Ninja on the path.
Set `$out` to an empty folder outside the repository. The
[reader](return_via_check/saved.cpp) calls the SI audit for all signal nets
with no project rules. The replay makes temporary copies and checks their
hashes after use. Compare its output with the [record](return_via_check/results.jsonl).
Each line gives the board name, input SHA-256, counts and differences.

```powershell
$bin = "C:/Program Files/KiCad/10.0/bin"
& "$bin/kicad-cli.exe" version
& "$bin/python.exe" -c "import pcbnew; print(pcbnew.GetBuildVersion())"
cmake -S . -B $out -G Ninja -DCMAKE_CXX_COMPILER=c++ -DCMAKE_BUILD_TYPE=Release `
  "-DCMAKE_CXX_FLAGS_RELEASE=-O0 -DNDEBUG" -DKR_BUILD_TESTS=OFF -DKR_WERROR=ON
cmake --build $out --target kr_core --parallel 2
c++ -std=c++20 -ffp-contract=off -Iinclude "-I$out/generated" docs/return_via_check/saved.cpp "$out/libkr_core.a" -lws2_32 -o "$out/saved.exe"
& "$bin/python.exe" docs/return_via_check/check.py "$out/saved.exe" "$bin/../share/kicad/demos"
```

The audit now uses exact circular arc and circle/shape geometry for signal and reference copper contacts and checks stitching capacitor reactance at frequency (item 308, 25 December 2026; [29-board record](../bench/sweeps/2026-12-25_item308-return-path-arcs-caps/README.md)). Across all 29 boards with KiCad `10.0.9`, `0` of `1,310` transitions changed (`0` differences in `check.py`), and all `443` stitching capacitors (`100 nF`, `4.7 uF`, and `220 uF`) have reactance `<= 0.159 ohm` at `10 MHz`.
This is a geometry and capacitive reactance check. It does not validate parasitic inductance or return current on hardware.
This advisory audit touches no router search files. Release builds (`clang++-18`, `-DKR_WERROR=ON`)
confirmed byte-identical `1t == 4t` audit JSON and HTML outputs, unchanged `[golden]` hashes,
and byte-identical default `.ses` sessions on 8 synthetic DSN fixtures against `origin/main` (`e59f0390`).
