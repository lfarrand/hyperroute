# Item 156. Heat paths and thermal edits on the item 49 boards

On 21 December 2026, we ran [the replay](verify_gate.cpp) with item 156 and
`main` at `f2ce6a21` (PR #364). We used Ubuntu on WSL, an ext4 file system,
Clang 18.1.3 and KiCad 10.0.9. This check measures no speed.

All temperatures are simulated. The reports give the decision 39 warning
`simulation, not validated against a measurement`. The demo loads are synthetic.
They do not describe the operation of the boards.

## Results

[The JSON record](results.json) gives the heat paths and the four edits for each case.
The last column gives the largest absolute difference between the sum of the heat paths and the part power.

| Case | Grid per layer | Parts | Heat in (W) | Heat out (W) | Maximum error (W) |
|---|---|---:|---:|---:|---:|
| `+5V_PWR` | 80 × 48 | 2 | 0.639789638781 | 0.639789638763 | 9.77e-13 |
| `pic_programmer` | 64 × 40 | 3 | 0.35 | 0.349999999998 | 8.37e-14 |
| `multichannel_mixer` | 44 × 44 | 3 | 0.1875 | 0.1875 | 5.06e-14 |
| `multichannel_mixer-unrouted` | 44 × 44 | 3 | 0.1875 | 0.187500000006 | 9.66e-15 |

Each edit starts with the original board. We checked the part references, power,
finite changes in temperature, heat balance and report contents.
For each case, we removed the optional analysis from the result.
The JSON then matched the default report byte for byte.
The two loop cases gave identical JSON at one and four threads.

### Power fixture

The item 44 fixture has two layers and a 40 × 24 mm outline.
The current on `+5V_PWR` is 2.5 A. J1 supplies 0.10 W of heat and R1 supplies 0.50 W.
The loop converged in 2 rounds. The copper checks passed.
The route verifier found no violations. Joule heat was 0.039789639 W.
The PCB text matched the base result at both thread counts.

| Independent edit | Change in mean rise at R1 (°C) | Change in peak rise at R1 (°C) |
|---|---:|---:|
| `four_vias_R1` | -2.6949 | -2.8394 |
| `front_fill` | -42.8139 | -53.3123 |
| `copper_2oz` | -9.4846 | -9.8762 |
| `half_load_R1` | -39.9403 | -46.1744 |

### Saved copper and missing parts

- `pic_programmer` has 63 footprints, 370 tracks and 6 vias.
  The loads are 0.25 W at U4 and 0.10 W at U5. U1 is a zero-watt probe.
- `multichannel_mixer` has 114 footprints, 576 tracks and 29 vias.
  The loads are 0.125 W at IC1 and 0.0625 W at R1. IC5 is a zero-watt probe.

For both boards, the second solve gave identical JSON.
We also applied each edit to a separate copy and solved it without the analysis.
The differences from the base result matched every mean and peak change exactly.

The unrouted mixer uses the same loads in `missing` mode.
The classifier identified 19 movable parts outside the board.
The loop routed 200 of 200 connections with 0 route verifier violations.
The one-round verdict was `uncorrectable`. The thermal tables do not certify placement or KiCad DRC.

## KiCad 10.0.9 inputs

| Demo file | SHA-256 |
|---|---|
| `pic_programmer.kicad_pcb` | `1ca70b620506818eb0227e2863bbd573d1fec1672072dc43d0dbe8475e69c8fb` |
| `multichannel_mixer.kicad_pcb` | `44b7c119a0d05c98e9f294659879184038a5f6c30073c04d9536990429ca413e` |
| `multichannel_mixer-unrouted.kicad_pcb` | `149b2dce16e0f59adb78f87068f4137b7dafca0e991a0b21fdd967c873fd5ee9` |

## Repeat the check

Use an ext4 copy of the source tree. Set `d` to the KiCad 10.0.9 demo directory.
Check the version and the file hashes before the run.

```bash
kicad-cli version
d=/usr/share/kicad/demos
cmake -S . -B build -G Ninja -DCMAKE_CXX_COMPILER=clang++-18 -DCMAKE_BUILD_TYPE=Release \
  -DKR_WERROR=ON -DCMAKE_CXX_FLAGS_RELEASE="-O3 -DNDEBUG -Werror -Wshadow -fprofile-instr-generate -fcoverage-mapping"
ninja -C build -j 3 kr_core
clang++-18 -std=c++20 -O3 -ffp-contract=off -Wall -Wextra -Wpedantic -Werror -Wshadow \
  -fprofile-instr-generate -fcoverage-mapping -Iinclude -Ibuild/generated \
  bench/sweeps/2026-12-20_item156-verify/verify_gate.cpp build/libkr_core.a \
  -pthread -o build/verify_gate
build/verify_gate "$d/pic_programmer/pic_programmer.kicad_pcb" \
  "$d/multichannel/multichannel_mixer.kicad_pcb" \
  "$d/multichannel/multichannel_mixer-unrouted.kicad_pcb" > gate.raw
python3 -m json.tool --indent 2 gate.raw > results.json
```
