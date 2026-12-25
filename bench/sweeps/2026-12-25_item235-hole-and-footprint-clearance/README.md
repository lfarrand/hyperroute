# Item 235. Hole clearance and footprint clearance overrides on the DSN path

Date: 25 December 2026. KiCad version: 10.0.9.

## Summary of changes

- Native reader (`include/kr/kicad_pcb.hpp`, `src/kicad_pcb.cpp`): reads footprint-level `(clearance ...)` and pad-level `(clearance ...)`, oval drill sizes `(drill oval w h)`, and `roundrect_rratio`. `KiCadPad::effective_clearance_um()` applies KiCad 10.0.9 precedence: a positive pad clearance replaces the footprint clearance; an unset pad inherits its footprint clearance.
- Native `--pcb-in` obstacle merge (`src/obstacles.hpp`, `src/obstacles.cpp`, `src/cli.cpp`, `src/dru_rules.cpp`): `apply_native_pad_clearances()` adds footprint clearance overrides, pad clearance overrides, unplated holes (`np_thru_hole`), and thin-ring plated holes from `--pcb-in` into `Board::pad_clearances`. It merges by pad UUID so existing `HR_PAD_V1` records do not duplicate.
- DSN exporters (`tools/kicad_roundtrip.py`, `tools/kicad_noswig.py`): both exporters now inherit footprint-level `(clearance ...)` into `HR_PAD_V1` records and pad mask reach calculations.
- Pre-flight reporting (`include/kr/rule_coverage.hpp`, `src/rule_coverage.cpp`, `src/cli.cpp`, `src/finding_groups.cpp`, `docs/USER_GUIDE.md`, `docs/AUDIT_COVERAGE.md`): `--preflight` reports every footprint and pad local `(clearance ...)` override that a standard Specctra DSN cannot carry under `preflight.dsn-clearance-override` (warning in `rule_coverage.diagnostics`, structured entries in `rule_coverage.dsn_clearance_overrides`, and a warning line on stderr).

## KiCad 10.0.9 DRC verification

The PC was in use. This record makes no speed claim.

1. **GCC 13 `-O3 -DKR_WERROR=ON -DCMAKE_COMPILE_WARNING_AS_ERROR=ON` (WSL Ubuntu 24.04):**
   - Clean build of `hyperroute` and `kr_tests` with zero warnings.
   - Catch2 suites `[item235]`, `[dsn]`, `[obstacles]`, `[preflight]`, `[rule_coverage]`, `[golden]`, `[item220]`, `[cli]`, and `[large_regions]`: all 231 test cases passed (including 4 new `[item235]` test cases, 80 assertions).
2. **Live KiCad 10.0.9 DRC Python suites (`KR_REQUIRE_LIVE=1`, Windows KiCad 10.0.9 `pcbnew` + `kicad-cli`):**
   - `tests/python/test_large_board_regions.py` (10 tests, including `test_item235_footprint_clearance_and_npth_live_drc` and all 4 large-board hole/mask regions): 10 passed, 0 new DRC violations.
   - `tests/python/test_ulx3s_drc_repros.py` (18 tests): 18 passed, 0 new DRC violations.
3. **JP1 `pic-programmer` reproduction (KiCad 10.0.9 `pic_programmer` board with Koppar rules: `min_clearance = 0.15 mm`, `Default` class `0.15 mm`, `min_hole_clearance = 0.25 mm`, `JP1` footprint clearance `0.25 mm`):**
   - `--preflight`: reports `preflight.dsn-clearance-override` on `JP1` (`250 um`).
   - Updated exporter path (`tools/kicad_roundtrip.py` with `HR_PAD_V1`): 125/125 routed, 0 unconnected, 0 new KiCad 10.0.9 DRC violations.
   - Plain DSN (all `HR_PAD_V1` stripped) + `--pcb-in`: 125/125 routed, 0 unconnected, 0 new KiCad 10.0.9 DRC violations.
4. **KiCad 10.0.9 default CI demos (5 boards via `tools/bench.py`):**

| Board | Routed | Expansions | Baseline expansions | Diff | New DRC |
| --- | ---: | ---: | ---: | ---: | ---: |
| `ecc83-pp` | 20/20 | 51,955 | 51,955 | 0 | 0 |
| `complex_hierarchy` | 112/112 | 1,029,658 | 1,029,658 | 0 | 0 |
| `pic_programmer` | 125/125 | 3,247,439 | 3,247,439 | 0 | 0 |
| `StickHub` | 222/226 | 8,840,897 | 8,840,897 | 0 | 0 |
| `interf_u` | 198/200 | 32,889,047 | 32,889,047 | 0 | 0 |

5. **Audit of footprint clearance overrides across the benchmark boards and Koppar suite:**
   - Of the 21 boards in `bench/corpus/krt`, 0 have footprint-level `(clearance ...)`, so their DSN exports and routes are unchanged.
   - Of the 8 KiCad demos, only `pic_programmer` has a footprint-level `(clearance ...)` (`JP1`, `0.25 mm`), and it holds exact expansion parity (`3,247,439`, 125/125 routed, 0 new DRC).
   - Of the 8 cached Koppar boards in WSL, only `pic-programmer` (`JP1`, `0.25 mm`) had a footprint clearance override. The other 7 Koppar boards already had 0 new hole clearance errors in the [23 December 2026 run](../2026-12-23_item133-external-suites/README.md); WSL's ext4 root remounted read-only (`emergency_ro`, host drive `D:` at 0 GB free) before those 7 cached Koppar boards could be re-run in WSL, so live KiCad 10.0.9 DRC verification completed natively on Windows on the exact JP1 `pic-programmer` reproduction, the synthetic unplated-hole + footprint-clearance fixture, the 4 large-board hole/mask regions, the ULX3S pad-clearance repros, and the 5 default CI demos.
