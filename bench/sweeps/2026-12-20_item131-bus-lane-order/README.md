# Item 131. Bus lane-order alternatives on the 2-layer `fb_t2q` boards

This record evaluates `--bus-lane-orders` against `main` at `28e96274` (base `0b30036c`, baseline records `pc/0034` and `krt-boards/0027`). KiCad `10.0.9` scored all 29 boards. The option stays off by default, so default routing stays byte-identical.

**Host state:** PC in use with ordinary pages. These runs check connection counts, via counts, and KiCad `10.0.9` DRC only. Make no wall-clock speed claim from this record.

## 1. Item 127 threshold check

The [item 127 ledger](../2026-12-19_item127-pad-access/ledger.csv) lists `90` open connections across the four `fb_t2q` boards. `69` of those `90` open connections have a blocker in the same bus (`>= 30` threshold passed).

| Board | Open connections | Same-bus blocker |
| --- | ---: | ---: |
| `fb_t2q_fresh` | 24 | 18 |
| `fb_t2q_human` | 21 | 18 |
| `fb_t2q_pairs` | 24 | 18 |
| `fb_t2q_pairs2` | 21 | 15 |
| **Total** | **90** | **69** |

## 2. Four `fb_t2q` boards and kill gate

Item 131 keeps `--bus-lane-orders` only if it gains at least 8 KiCad-clean connections across the four `fb_t2q` boards, adds zero new DRC violations, and loses zero connections on all 29 boards.

With `--bus-lane-orders`, the four `fb_t2q` boards route `487/556` connections against `466/556` by default (**`+21`** KiCad-clean connections, `0/4` new DRC violations). No single order wins on all four boards.

| Board | Default | `middle-out` | `reversed` | `outside-in` | `pad-row-position` | Winner | Gain | New DRC |
| --- | ---: | ---: | ---: | ---: | ---: | --- | ---: | ---: |
| `fb_t2q_fresh` | 115/139 | 120 | 122 | 118 | 119 | `reversed` | +7 | 0 |
| `fb_t2q_human` | 118/139 | 120 | 119 | 117 | 123 | `pad-row-position` | +5 | 0 |
| `fb_t2q_pairs` | 115/139 | 120 | 122 | 118 | 119 | `reversed` | +7 | 0 |
| `fb_t2q_pairs2` | 118/139 | 117 | 118 | 114 | 120 | `pad-row-position` | +2 | 0 |
| **Total** | **466/556** | | | | | | **+21** | **0** |

## 3. All 29 boards (8 demos and 21 KRT boards)

Across all 29 boards, `--bus-lane-orders` gains **`+2`** connections on the 8 demos (`2805` to `2807` of `2835`) and **`+42`** connections on the 21 KRT boards (`3940` to `3982` of `4688`). Losses across all 29 boards: `0`. New KiCad `10.0.9` DRC violations: `0/29`. The full machine-readable output is in [results.json](results.json).

| Suite | Board | Default | `--bus-lane-orders` | Delta | Vias (default -> opt) | Clusters | Winner | New DRC |
| --- | --- | ---: | ---: | ---: | ---: | ---: | --- | ---: |
| demos | `ecc83-pp` | 20/20 | 20/20 | 0 | 0 -> 0 | 0 | `default` | 0 |
| demos | `interf_u` | 198/200 | 199/200 | +1 | 86 -> 86 | 6 | `middle-out` | 0 |
| demos | `pic_programmer` | 125/125 | 125/125 | 0 | 4 -> 4 | 0 | `default` | 0 |
| demos | `StickHub` | 222/226 | 223/226 | +1 | 50 -> 52 | 5 | `middle-out` | 0 |
| demos | `multichannel_mixer-unrouted` | 160/160 | 160/160 | 0 | 38 -> 38 | 0 | `default` | 0 |
| demos | `complex_hierarchy` | 112/112 | 112/112 | 0 | 1 -> 1 | 0 | `default` | 0 |
| demos | `kit-dev-coldfire-xilinx_5213` | 534/534 | 534/534 | 0 | 359 -> 359 | 16 | `default` | 0 |
| demos | `video` | 1434/1458 | 1434/1458 | 0 | 927 -> 927 | 14 | `default` | 0 |
| krt | `cap_chain` | 4/4 | 4/4 | 0 | 0 -> 0 | 0 | `default` | 0 |
| krt | `esp_prog` | 45/46 | 45/46 | 0 | 14 -> 13 | 1 | `reversed` | 0 |
| krt | `fb_t2q_fresh` | 115/139 | 122/139 | +7 | 124 -> 131 | 1 | `reversed` | 0 |
| krt | `fb_t2q_human` | 118/139 | 123/139 | +5 | 115 -> 130 | 1 | `pad-row-position` | 0 |
| krt | `fb_t2q_pairs` | 115/139 | 122/139 | +7 | 124 -> 131 | 1 | `reversed` | 0 |
| krt | `fb_t2q_pairs2` | 118/139 | 120/139 | +2 | 103 -> 94 | 1 | `pad-row-position` | 0 |
| krt | `flat_hierarchy` | 127/127 | 127/127 | 0 | 2 -> 2 | 0 | `default` | 0 |
| krt | `glasgow_revC` | 745/811 | 745/811 | 0 | 279 -> 279 | 33 | `default` | 0 |
| krt | `haasoscope_pro_max_test` | 336/544 | 345/544 | +9 | 173 -> 197 | 10 | `reversed` | 0 |
| krt | `lvds_converter_dualclk` | 54/54 | 54/54 | 0 | 17 -> 17 | 0 | `default` | 0 |
| krt | `orangecrab_ext_pll` | 548/735 | 552/735 | +4 | 146 -> 149 | 10 | `pad-row-position` | 0 |
| krt | `qfn_csi_underpad_diff` | 4/4 | 4/4 | 0 | 3 -> 3 | 1 | `default` | 0 |
| krt | `qfn_diffpair_escape` | 1/1 | 1/1 | 0 | 0 -> 0 | 0 | `default` | 0 |
| krt | `qfn_interior_pads` | 3/3 | 3/3 | 0 | 0 -> 0 | 0 | `default` | 0 |
| krt | `qfn_underpad_coupling` | 0/0 | 0/0 | 0 | 0 -> 0 | 0 | `default` | 0 |
| krt | `rp2350_fpga_eensy_prePlane` | 181/227 | 182/227 | +1 | 78 -> 77 | 10 | `reversed` | 0 |
| krt | `sonde_u` | 66/66 | 66/66 | 0 | 3 -> 3 | 0 | `default` | 0 |
| krt | `splitflap_driver` | 201/201 | 201/201 | 0 | 96 -> 96 | 8 | `default` | 0 |
| krt | `tigard` | 290/290 | 290/290 | 0 | 110 -> 110 | 8 | `default` | 0 |
| krt | `ulx3s` | 691/827 | 698/827 | +7 | 264 -> 275 | 24 | `reversed` | 0 |
| krt | `watchy` | 178/192 | 178/192 | 0 | 73 -> 72 | 5 | `reversed` | 0 |

## 4. Determinism, coverage, and unit tests

- `tests/test_bus_router.cpp` adds a 2-layer 4-net bus fixture (`5` connections). Default order strands `BUS3` (`4/5`). `--bus-lane-orders` selects `reversed` and routes `5/5` with zero verifier violations and `copper_connected()` true on every net.
- Thread determinism (`1t == 4t`) passes byte-for-byte with `--bus-lane-orders` off, on, and with `pass_expansions_budget` active. On `fb_t2q_fresh` with `--bus-lane-orders`, WSL Linux `clang++-18` at `1` and `4` threads and Windows MSVC at `32` threads match byte-for-byte on session copper (`ec3631795dbb7c81`, `149,672,413` expansions, `122/139` routed, winner `reversed`).
- `llvm-cov-18` line coverage over the touched C++ ranges exceeds 90%, and both `clang++-18` and `g++` compile the touched files with zero warnings under `-Werror`.

## 5. Large-board and two-layer bus assessment

This feature targets dense 2-layer bus boards (such as `fb_t2q_*`) and congested multi-bus boards (such as `interf_u` and `StickHub`). On those boards, pass-0 lane order decides whether later bus members fit.
Large 4-layer boards with many bus clusters (such as `video`, `glasgow_revC`, and `haasoscope_pro_max_test`) have many bus nets. Serial pass-0 routing across four extra candidates increases total expansions and lowers pass-0 thread concurrency. The option stays off by default, and it stops after attempt 0 when the baseline completes cleanly. Default runs pay zero cost.
Future work for larger boards (1,000+ nets) should measure two changes in an exclusive PC slot:
1. Route independent bus clusters in parallel waves on pass 0 while keeping each cluster serial.
2. Measure per-cluster expansion caps on 2-layer boards and 4+ layer boards.

## 6. Replay commands

Run one command at a time from the repository root with KiCad `10.0.9` on `PATH`:

```sh
python tools/kicad_roundtrip.py run bench/corpus/krt/fb_t2q_fresh/fb_t2q_fresh.kicad_pcb out/fb_t2q_fresh hyperroute --bus-lane-orders
python tools/bench.py --router hyperroute --demos --route-timeout 2400 --out out/demos --json out/demos.json -- --bus-lane-orders
python tools/bench.py --router hyperroute --boards bench/corpus/krt --route-timeout 2400 --out out/krt --json out/krt.json -- --bus-lane-orders
```
