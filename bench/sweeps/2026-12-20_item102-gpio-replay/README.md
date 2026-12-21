# Item 102. Replay comparison after the GPIO bootstrap fix

20 December 2026. This check compares `66fa0fdc71aba109b53a87fb3d98d3ad4f41e977`
against its parent `6a20e8466b5fc1e630486871b2e0f075d423c531`.
No label or threshold changed.
Keep item 102 in progress until independent classifier calibration is complete.

## Environment and inputs

- KiCad CLI version: `10.0.9`.
- KiCad `pcbnew` version: `10.0.9`.
- Native Windows x64 Release readers linked `kr_core` with `src/region_infer.cpp`
  from `6a20e846` (`before.exe`, SHA-256 `fe6fe2cc046b1996dd92d5f9d4b2b45997162fb42b1fb841037024487c6768ff`)
  and `66fa0fdc` (`after.exe`, SHA-256 `a24d78531065a79268797b7e1acf5e40db7487209b4b9b57031261d0ae86f7ec`).
- Both linker maps confirmed that `discover_functional_regions` came from
  `before.obj` and `after.obj`.
- Every board and synthetic control ran twice per reader to confirm identical JSON output.

## Comparison results

| Check | Scope | Result (`66fa0fdc` vs `6a20e846`) |
|---|---|---|
| [Public Antmicro pairs](../2026-12-19_item102-positive/README.md) | 6 boards (15 direct, 6 PHASE, 2 series) | `15/15` direct matches unchanged; `0` relations on the other 8 circuits; `6/6` JSON reports match byte for byte |
| [Bootstrap negative controls](../2026-12-19_item102-bootstrap/README.md) | 22 controls on 8 of 29 boards | `22/22` negative controls pass (`11` capacitors, `10` switches, `1` button); `0` bootstrap relations on all 29 boards; stdout matches byte for byte |
| [Synthetic PHASE/series/DNP controls](../2026-12-19_item102-phase/README.md) | 20 synthetic boards | `19/20` JSON reports match byte for byte; only `strap_phase` changed, removing the false positive (`[C1, U1, MODE, MOTOR_PHASE]` to `[]`) while `MOTOR_PHASE` keeps `switching_node` (`switching-node net name`) |
| [Frozen item 175 labels](../2026-12-19_item102-labels/README.md) | 29 corpus boards | `29/29` JSON reports match byte for byte; both `results.md` files match the committed report byte for byte |

Against the circuit intent on the 20 synthetic controls, `66fa0fdc` gives
`5` matches, `6` misses, `0` false positives (down from `1`), and `9` correct
negatives (up from `8`).

On the frozen item 175 labels, all counts stay unchanged:

- Item 47 sample verification (`fb_t2q_human`, `glasgow_revC`, `ulx3s`):
  `13/13` parts, `7/7` regions, `11/11` nets (`3/3` converter switches, `8/8` non-switch nets).
- Item 47 sample calibration (`esp_prog`, `splitflap_driver`):
  `2/19` parts, `1/7` regions, `31/56` nets (`24/24` motor outputs, `8/32` non-switch nets;
  `24` `/MOTOR_*_PHASE_*` logic inputs still classify as `switching_node`).
- All 29 boards calibration: `34/58` parts, `8/24` regions, `48/78` nets (`1/5` converter switches).
- All 29 boards verification: `49/66` parts, `23/35` regions, `49/54` nets (`5/5` converter switches).

## Native Linux build and tests

I extracted `66fa0fdc` into native WSL Ubuntu ext4 storage and built with
Clang `18.1.3`, Ninja (`-j 4`), `Release`, and `-DKR_WERROR=ON`.
All `146/146` targets compiled with zero warnings and zero errors.

- Catch2 placement, region-inference, board-audit, net-bounds, and golden tests:
  `119` test cases (`5,446` assertions) passed.
- `tools/check_options.py`: `138` options match the usage text and `README.md`.
- `tests/python/test_briefs.py`: `46/46` tests passed.

No full-board routing, timing benchmark, or live KiCad DRC gate ran in this task.

## Documented model limits and remaining scope

The read-only C++ placement-intent audit (`hot_loop_area`, `chain_order`,
`chain_detour`, `crystal_edge`, `radio_edge`, `foreign_block_intrusion`),
exact-or-skipped loop search, topological unnamed buck switch detection, and
direct bootstrap detection are implemented and tested.
Item 102 stays `in progress` for these documented limits:

1. **Item 47 and 29-board calibration disagreements.** On `splitflap_driver`,
   `24` motor control inputs (`/MOTOR_*_PHASE_*`) still classify as switching
   nodes and all `16` parts have mixed domains. On `esp_prog`, regulator `U2`
   still classifies as digital. On `pic_programmer` (`Vsw_8`) and
   `orangecrab_ext_pll` (`FAN53541`), `4` converter switches are still missed.
2. **Bootstrap path and token limits.** The detector requires an exact
   `BOOT`, `BST`, `VBST`, or `VBOOT` token and a direct net connection.
   It misses numbered `BOOT_23`/`CH_BOOT` names (`6` Jetson PHASE returns) and
   a fitted series resistor (`R35` to `C35` on RDIMM DDR4).
   A DNP inductor still supplies pad evidence for the switch role.
3. **Design limits and geometry approximations.** Callers supply placement
   limits in C++; the frozen labels contain no placement limits.
   Loop area measures pad-centre polygons rather than routed copper return paths.
   Curved board outlines use the placement polygon approximation.
