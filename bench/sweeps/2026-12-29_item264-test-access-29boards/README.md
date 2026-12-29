# Item 264. Physical test access on 29 boards

On 29 December 2026, the **HyperRoute ICT 100 mil** fixture selected 2,546 targets
on **1,239 of 3,524 nets**. It found no access on 2,285 nets. No net was excluded.
Ten boards had no selected target. This check measures physical access only.
It gives no fault coverage or approval for production.

| Suite | Boards | Nets | With access | No access | Targets |
| --- | ---: | ---: | ---: | ---: | ---: |
| KiCad demos | 8 | 1,343 | 868 | 475 | 1,904 |
| KRT | 21 | 2,181 | 371 | 1,810 | 642 |
| Total | 29 | 3,524 | 1,239 | 2,285 | 2,546 |

## Limits and interpretation

The fixture uses both faces. The minimum exposed diameter is 890 µm.
The minimum centre pitch is 2,540 µm across both faces and all nets.
The assumed gap from the probe centre to a part body is 500 µm.
Above 5.08 mm it is 2,540 µm. The [design notes](../../../docs/research/pcb-design-advice-2026-12-23/NOTES.md#6-values-for-open-items)
give the diameter, pitch and height threshold. Confirm both gaps with the supplier.

The audit selected 5 test pads, 2,541 through-hole pins and 0 vias.
For drilled lands, diameter refers to the exposed outer land. Check tip fit separately.
No candidate had unknown mask data. The audit rejected 188 faces on pitch.
This count includes the opposite face of an already selected pin when both faces qualify.
Nets with fewer choices go first. The audit then adds spare targets.
A different selection can reach a different set of nets.

The default build uses board fields without a STEP library or a separate height plan.
The audit reported 1,878 unknown heights. It applied the largest gap where a body
outline or courtyard was available. For 51 parts it had neither outline and could
not check the gap. Check these parts before use. Missing outlines and unknown heights
can apply to the same part.

## Board counts

The last three columns count rejected faces, unknown part heights and missing outlines.
See [results.json](results.json) for the input hashes and the target counts by kind.

| Suite | Board | Nets | With access | No access | Targets | Pitch conflicts | Unknown heights | Missing outlines |
| --- | --- | ---: | ---: | ---: | ---: | ---: | ---: | ---: |
| Demo | `ecc83-pp` | 13 | 13 | 0 | 33 | 0 | 15 | 0 |
| Demo | `interf_u` | 173 | 139 | 34 | 309 | 2 | 25 | 1 |
| Demo | `pic_programmer` | 111 | 111 | 0 | 226 | 17 | 63 | 0 |
| Demo | `StickHub` | 47 | 0 | 47 | 0 | 0 | 94 | 7 |
| Demo | `multichannel_mixer-unrouted` | 80 | 35 | 45 | 52 | 8 | 114 | 0 |
| Demo | `complex_hierarchy` | 53 | 53 | 0 | 154 | 15 | 68 | 0 |
| Demo | `kit-dev-coldfire-xilinx_5213` | 278 | 176 | 102 | 265 | 2 | 160 | 0 |
| Demo | `video` | 588 | 341 | 247 | 865 | 4 | 189 | 1 |
| KRT | `cap_chain` | 4 | 4 | 0 | 4 | 0 | 4 | 0 |
| KRT | `esp_prog` | 24 | 7 | 17 | 9 | 10 | 21 | 11 |
| KRT | `fb_t2q_fresh` | 81 | 0 | 81 | 0 | 0 | 20 | 0 |
| KRT | `fb_t2q_human` | 81 | 0 | 81 | 0 | 0 | 20 | 0 |
| KRT | `fb_t2q_pairs` | 81 | 0 | 81 | 0 | 0 | 20 | 0 |
| KRT | `fb_t2q_pairs2` | 81 | 0 | 81 | 0 | 0 | 20 | 0 |
| KRT | `flat_hierarchy` | 111 | 111 | 0 | 233 | 18 | 64 | 0 |
| KRT | `glasgow_revC` | 251 | 42 | 209 | 71 | 22 | 253 | 8 |
| KRT | `haasoscope_pro_max_test` | 526 | 0 | 526 | 0 | 0 | 7 | 0 |
| KRT | `lvds_converter_dualclk` | 22 | 12 | 10 | 16 | 0 | 10 | 0 |
| KRT | `orangecrab_ext_pll` | 169 | 19 | 150 | 19 | 0 | 157 | 5 |
| KRT | `qfn_csi_underpad_diff` | 4 | 4 | 0 | 4 | 0 | 2 | 0 |
| KRT | `qfn_diffpair_escape` | 5 | 0 | 5 | 0 | 0 | 1 | 0 |
| KRT | `qfn_interior_pads` | 8 | 0 | 8 | 0 | 0 | 1 | 0 |
| KRT | `qfn_underpad_coupling` | 9 | 0 | 9 | 0 | 0 | 1 | 0 |
| KRT | `rp2350_fpga_eensy_prePlane` | 101 | 30 | 71 | 33 | 72 | 56 | 0 |
| KRT | `sonde_u` | 42 | 28 | 14 | 74 | 2 | 25 | 0 |
| KRT | `splitflap_driver` | 83 | 29 | 54 | 58 | 12 | 65 | 2 |
| KRT | `tigard` | 85 | 20 | 65 | 31 | 4 | 92 | 3 |
| KRT | `ulx3s` | 329 | 65 | 264 | 90 | 0 | 234 | 9 |
| KRT | `watchy` | 84 | 0 | 84 | 0 | 0 | 77 | 4 |

## Repeat the audit

Use the item 264 changes on base `2aabd609fec1310cdcc5c96ef9829025c93110ea`.
The run used Linux, GCC 13.4 and the KiCad 10.0.9 demo package. From the repository root,
run the following commands.

```sh
cmake -S . -B build -G Ninja -DCMAKE_BUILD_TYPE=Release -DCMAKE_CXX_COMPILER=g++-13 \
  -DKR_WERROR=ON -DCMAKE_COMPILE_WARNING_AS_ERROR=ON -DKR_STEP_HEIGHTS=OFF
cmake --build build --target hyperroute -j 3
dir=bench/sweeps/2026-12-29_item264-test-access-29boards
python3 "$dir/run.py" build/hyperroute /usr/share/kicad/demos >build/item264.json
diff -u "$dir/results.json" build/item264.json
```

The script uses the eight demo paths from `tools/bench.py` and the 21 entries
in `bench/corpus/krt/corpus.json`. It reads the boards as supplied, with all existing
copper. It does not route, refill or edit a board. It runs each audit twice and checks
that the JSON bytes match and that the board hash stays the same. It also checks
the counts, diameter and pairwise pitch. This run makes no speed claim.

To read a full per-net report, save `{}` in `build/fixture.json` and run
`build/hyperroute --pcb-in bench/corpus/krt/tigard.kicad_pcb --test-access build/fixture.json`.
