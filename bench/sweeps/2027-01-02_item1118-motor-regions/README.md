# Plan Item 1118: Production Motor-Driver Region and Net-Role Classification

- **Date:** 2027-01-02
- **Base commit (`origin/main`):** `cc7cdce8fad4ddb34684054ab7da03299c839f65`
- **Branch:** `item-1118-motor-regions`
- **Scope:** Generalize production `src/region_infer.cpp` for motor-driver region discovery and net-role classification using netlist topology, part values, footprints, and pin functions only (zero board-specific hacks, zero hardcoded refdes, zero hardcoded board names), while preserving the frozen Item 175 / Item 301 29-board corpus baseline with zero regression.
- **Timing note:** Functional/classification accuracy, determinism, and coverage evidence only (no wall-clock speed claims).

## Summary of Production Changes (`src/region_infer.cpp`)

1. **Digital hall-switch sensor lines vs. genuine analog sensor front-ends:**
   - Split `is_analog_or_rf_name()` into `is_strong_analog_or_rf_name()` and `is_sensor_net_name()`.
   - Nets matching only `"SENSOR"` / `"/SENSOR/"` stay `DigitalSignal` when connected to a pure digital logic IC (`is_pure_digital_logic_ic()`: 74HC/74HCT/74LVC/74AHC/74LS/SN74/CD40/MCP23/PCA95/PCF85 shift registers, Schmitt triggers, logic buffers, and I/O expanders) with zero analog/RF parts and zero analog pin functions (`AIN`/`ADC`/`IN+`/`IN-`/`VREF`/`AREF`).
   - Genuine analog sensor front-ends (op-amps, ADCs, thermistors, analog passive networks, and mixed-signal MCUs with internal ADCs) remain `AnalogOrRf`.
2. **Motor control tokens and UART false-positive removal:**
   - Removed `"_TX"` and `"_RX"` from `has_control_signal_suffix()` (keeping `"TX"`/`"RX"` in `has_non_rail_signal_token()` so rail-prefixed names such as `5V_TX` stay non-rails) so general digital `UART_TX`/`UART_RX` signals classify as `DigitalSignal` rather than `ControlOrEnable`.
   - Added `"PWM"`, `"DIR"`, and `"STEP"` (plus numbered variants `PWM0`, `DIR0`, `STEP0`, and channelized forms such as `PWM_U`, `step_0`, `dir_0`) to `is_control_or_enable_name()` and `has_non_rail_signal_token()`.
   - Added topological `is_motor_driver_control_net()` recognizing motor-driver control/gate-drive pin functions (`STEP`, `DIR`, `PWM`, `AIN1`/`AIN2`/`BIN1`/`BIN2`, `A1HS`/`A1LS`/`B1HS`/`B1LS`, `GH`/`GL`, etc.) and driver-to-MOSFET-gate nets.
3. **Inductor-free H-bridge and MOSFET motor-phase outputs (`SwitchingNode`):**
   - Expanded `is_power_fet()` for power MOSFET and dual half-bridge power-block packages/families (`CSD*`, `DMTH*`, `DMN*`, `DMP*`, `SON-8`, `DFN5X6`, `PQFN`, `506BT`, etc.) plus part-number-agnostic dual-MOSFET pin-function detection (`G1`/`G2` with `D1`/`S1`/`D2`/`S2`).
   - Added `is_motor_driver_ic()` (included in `is_power_regulator_ic()`) and `is_motor_or_bridge_switching_node()` covering:
     - Dual-MOSFET half-bridge midpoints (a fitted `Q*`/`M*` sharing both a source and drain terminal on the output net, with gate pin(s) on other nets, driving a connector or motor driver IC).
     - Power-block MOSFET stages bridging a supply rail and ground/low-ohm current-sense shunt (`<= 1 ohm`) with a motor driver IC and connector.
     - Discrete two-MOSFET half-bridges (high-side + low-side FETs) driving a connector or motor driver IC.
     - Integrated motor-driver ICs directly driving a motor connector or motor-output pin (`AOUT*`/`BOUT*`/`OUT_*`).
4. **Cohesive multi-channel motor-stage and hierarchical sub-sheet grouping:**
   - **Tier 4:** Attenuated pull-up/pull-down leaf resistor fanout distortion (`d_eff`), kept cross-domain `ControlOrEnable` interfaces between power-stage ICs/FETs and digital ICs from gluing distinct domains into one Louvain component, merged pure power-stage clusters directly bridged by a `SwitchingNode` net (preserving coupled multi-channel motor stages such as `motorABC` and `motorDEF`), and kept daisy-chained identical synchronous digital ICs sharing a `ClockOrHighSpeed` net together.
   - **Tier 3:** Folded tiny leaf helper child sub-sheets (`<= 3` parts, no power-stage / switching / analog-RF evidence, strict child of an existing ancestor sheet path) into their deepest ancestor sheet (merging single-gate 3.3V-to-5V buffer sub-sheets into their parent `Microprocessor` / `Peripherals` sheet without touching multi-part child sheets or power/analog sub-sheets).

## Before / After Results

### Motor-Driver Target Boards

| Board | Split / Source | Metric | Before (`cc7cdce8`) | After (`item-1118-motor-regions`) | Delta |
|---|---|---|---:|---:|---:|
| `splitflap_driver` | Calibration (`bench/corpus/krt`) | Parts | 14/16 | **16/16** | +2 |
| `splitflap_driver` | Calibration (`bench/corpus/krt`) | Regions | 1/5 | **5/5** | +4 |
| `splitflap_driver` | Calibration (`bench/corpus/krt`) | Nets | 53/53 | **53/53** | 0 |
| `motor_hbridge` | Verification fixture (`bench/region_labels`) | Parts | 13/13 | **13/13** | 0 |
| `motor_hbridge` | Verification fixture (`bench/region_labels`) | Regions | 3/3 | **3/3** | 0 |
| `motor_hbridge` | Verification fixture (`bench/region_labels`) | Nets | 8/14 | **14/14** | +6 |
| `BuildboticsController` | Independent Zap25 motor board (`buildbotics.json`) | Parts | 33/33 | **33/33** | 0 |
| `BuildboticsController` | Independent Zap25 motor board (`buildbotics.json`) | Regions | 4/5 | **5/5** | +1 |
| `BuildboticsController` | Independent Zap25 motor board (`buildbotics.json`) | Nets (total) | 4/28 | **28/28** | +24 |
| `BuildboticsController` | Independent Zap25 motor board (`buildbotics.json`) | Nets (control) | 4/12 | **12/12** | +8 |
| `BuildboticsController` | Independent Zap25 motor board (`buildbotics.json`) | Nets (motor outputs) | 0/16 | **16/16** | +16 |

Notes:
- Frozen `bench/region_labels/motor_hbridge.svg` SHA-256 (`4959bb60b66e2443ec57a0c4b99b17a9b8b1b84662ac0e1910115afba99c3a33`) is byte-identical.
- `BuildboticsController.kicad_pcb` verified against frozen SHA-256 `ebb04cd1dbe209d47549058fcfb60bf4d0a0e031e51e54984329804ec1b61733` (`bench/region_labels/buildbotics.json`), including its four duplicate `REF**` mounting holes.

### Frozen 29-Board Corpus (Item 175 / Item 301)

| Split | Metric | Floor | Before (`cc7cdce8`) | After (`item-1118-motor-regions`) | Delta |
|---|---|---:|---:|---:|---:|
| Verification (21 boards) | Parts | >= 65/66 | 65/66 | **65/66** | 0 |
| Verification (21 boards) | Regions | >= 28/35 | 28/35 | **28/35** | 0 |
| Verification (21 boards) | Nets | — | 49/54 | **49/54** | 0 |
| Calibration (8 boards) | Parts | >= 54/58 | 54/58 | **56/58** | +2 |
| Calibration (8 boards) | Regions | — | 12/24 | **16/24** | +4 |
| Calibration (8 boards) | Nets | — | 77/78 | **77/78** | 0 |

Every individual board in the 29-board verification and calibration splits either stayed identical or improved (`splitflap_driver`: parts `14/16 -> 16/16`, regions `1/5 -> 5/5`); zero regressions on any board.

## Determinism, Coverage, and Gates

- **Compiler warnings:** `hyperroute` and `kr_tests` built with AppleClang `-Wall -Wextra -Wpedantic -Werror` (`--parallel 4`) — 0 warnings.
- **`1t == 4t` determinism (CLI `--threads 1` vs `--threads 4`):**
  - `splitflap_driver`: byte-identical SVG (`c28f2eeabf63f28a...`) and JSON (`612bc3af9607b1f6...`).
  - `motor_hbridge`: byte-identical SVG (`4959bb60b66e2443...`) and JSON (`9918a55745874885...`).
  - `BuildboticsController`: byte-identical SVG (`e7fd459647b0c640...`) and JSON (`14a166056ae49a46...`).
- **Input-order permutation determinism:** Verified byte-identical `to_json()` under reversed part/net ordering (`permute_board`) across `splitflap_driver`, `motor_hbridge`, the Buildbotics-topology + duplicate-`REF**` suite, and the UART/SPI/I2C + analog-sensor negative controls.
- **Test suites:**
  - `kr_tests "[region_infer]"`: 21 test cases, 2272 assertions passed.
  - `kr_tests "[region]"`: 5 test cases, 441 assertions passed.
  - `kr_tests "[golden]"`: 29 test cases, 1762 assertions passed.
  - `tests/python/test_region_agreement.py`: 6/6 tests passed (with `KR_ROUTER` set).
  - `tests/python/test_briefs.py`: 47/47 tests passed.
  - `tools/check_local_paths.py` and `tools/check_version.py --sources`: passed.
- **Changed-line C++ coverage (`llvm-cov`):** 513/529 changed executable lines in `src/region_infer.cpp` (**96.98%**, gate `>= 90%`).

## Replay Commands

```bash
cmake -G Ninja -S . -B <BUILD_DIR> -DCMAKE_BUILD_TYPE=Release -DKR_WERROR=ON \
  -DCMAKE_CXX_FLAGS="-Wall -Wextra -Wpedantic -Werror"
cmake --build <BUILD_DIR> --target hyperroute kr_tests --parallel 4

# 29-board frozen corpus
python3 tools/region_agreement.py --router <BUILD_DIR>/hyperroute \
  --demos <KICAD_DEMOS_DIR> --out <OUT_DIR>

# C++ and Python gates
<BUILD_DIR>/tests/kr_tests "[region_infer]"
<BUILD_DIR>/tests/kr_tests "[region]"
<BUILD_DIR>/tests/kr_tests "[golden]"
KR_ROUTER=<BUILD_DIR>/hyperroute python3 -m unittest discover -s tests/python -p "test_region_agreement.py" -v
python3 -m unittest discover -s tests/python -p "test_briefs.py" -v
python3 tools/check_local_paths.py
python3 tools/check_version.py --sources
```
