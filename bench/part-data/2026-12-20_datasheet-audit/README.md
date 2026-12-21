# Item 176. Automated 50-Field Local Datasheet Audit, 20 December 2026

This report records the end-to-end qualification of the automated local PDF datasheet reader (`tools/part_data_fetch.py --offline --datasheet-dir`) into `PartDataCache` (`schema_version = 1`) and the C++ placement thermal input path (`kr::placement_part_thermal_specs`).

## Summary

- **Audited fields:** `50` distinct `(MPN, field_name)` rated fields across `15` parts present on the 8 KiCad demos and 21 KRT boards.
- **Part types covered (`8`):** LDO / linear regulators, switching buck converters, power MOSFETs, Schottky / rectifier diodes, power inductors, op-amps / comparators, logic / MCU ICs, and passives (resistors and capacitors).
- **Audit result:** `50/50` exact matches (`0` mismatches, gate `<= 2`), **`0` typical values stored or used in maximum rating fields**.
- **Determinism and offline replay:** Reversed query order produces byte-identical canonical JSON. Repeated offline cache replays make `0` provider calls and `15/15` cache hits. Zero private paths, user home paths, or credentials appear in the cache or JSON logs.
- **Prior 29-board census and provider terms:** The public 29-board part census, PCB Parts live MCP check, and provider terms summary stay recorded in [2026-12-19/README.md](../2026-12-19/README.md). No copyrighted manufacturer PDF files are committed to the repository.

## Independent 50-field audit table

Each fixture builds clean-room excerpted primary-source datasheet tables from the cited manufacturer specifications. Every table that supplies a maximum rating includes explicit `Typ` columns or `Typ`-only trap rows to verify that the parser never stores a typical value in a maximum field.

| # | Part type | Board | Manufacturer | MPN | Datasheet revision | Page and table | Package | Field | Expected value | Qualification | Conditions |
| ---: | --- | --- | --- | --- | --- | --- | --- | --- | --- | --- | --- |
| 1 | `ldo_regulator` | `glasgow_revC` | Texas Instruments | `TLV75533PDRVR` | `SBVS320D` | p. 4, Section 6.3 Recommended Operating Conditions | `DRV (WSON-6)` | `v_in_max_v` | `5.5 V` | `exact_max` | VIN=1.45V..5.5V, IOUT<=500mA |
| 2 | `ldo_regulator` | `glasgow_revC` | Texas Instruments | `TLV75533PDRVR` | `SBVS320D` | p. 4, Section 6.3 Recommended Operating Conditions | `DRV (WSON-6)` | `t_j_max_c` | `125 C` | `exact_max` | Operating TJ=-40C..125C |
| 3 | `ldo_regulator` | `glasgow_revC` | Texas Instruments | `TLV75533PDRVR` | `SBVS320D` | p. 5, Section 6.4 Thermal Information | `DRV (WSON-6)` | `theta_ja_c_per_w` | `100.2 C/W` | `nominal` | JEDEC high-K 2s2p board |
| 4 | `ldo_regulator` | `glasgow_revC` | Texas Instruments | `TLV75533PDRVR` | `SBVS320D` | p. 5, Section 6.4 Thermal Information | `DRV (WSON-6)` | `theta_jc_c_per_w` | `108.5 C/W` | `nominal` | JEDEC high-K top case |
| 5 | `ldo_regulator` | `glasgow_revC` | Texas Instruments | `TPS73101DBVR` | `SBVS034P` | p. 4, Section 6.3 Recommended Operating Conditions | `DBV (SOT-23-5)` | `v_in_min_v` | `1.7 V` | `min_guaranteed` | VIN=1.7V..5.5V |
| 6 | `ldo_regulator` | `glasgow_revC` | Texas Instruments | `TPS73101DBVR` | `SBVS034P` | p. 4, Section 6.3 Recommended Operating Conditions | `DBV (SOT-23-5)` | `max_current_a` | `0.15 A` | `exact_max` | IOUT continuous max=150mA |
| 7 | `ldo_regulator` | `glasgow_revC` | Texas Instruments | `TPS73101DBVR` | `SBVS034P` | p. 4, Section 6.3 Recommended Operating Conditions | `DBV (SOT-23-5)` | `t_j_max_c` | `125 C` | `exact_max` | Operating TJ=-40C..125C |
| 8 | `switching_regulator` | `rp2350_fpga_eensy_prePlane` | Texas Instruments | `TPS62162DSGR` | `SLVSAB7F` | p. 5, Section 6.3 Recommended Operating Conditions | `DSG (WSON-8)` | `v_in_min_v` | `3 V` | `min_guaranteed` | VIN=3.0V..17.0V |
| 9 | `switching_regulator` | `rp2350_fpga_eensy_prePlane` | Texas Instruments | `TPS62162DSGR` | `SLVSAB7F` | p. 5, Section 6.3 Recommended Operating Conditions | `DSG (WSON-8)` | `v_in_max_v` | `17 V` | `exact_max` | VIN=3.0V..17.0V |
| 10 | `switching_regulator` | `rp2350_fpga_eensy_prePlane` | Texas Instruments | `TPS62162DSGR` | `SLVSAB7F` | p. 5, Section 6.5 Electrical Characteristics | `DSG (WSON-8)` | `v_out_nominal_v` | `3.3 V` | `nominal` | Fixed 3.3V variant |
| 11 | `switching_regulator` | `rp2350_fpga_eensy_prePlane` | Texas Instruments | `TPS62162DSGR` | `SLVSAB7F` | p. 5, Section 6.3 Recommended Operating Conditions | `DSG (WSON-8)` | `max_current_a` | `1 A` | `exact_max` | IOUT continuous max=1.0A |
| 12 | `switching_regulator` | `rp2350_fpga_eensy_prePlane` | Texas Instruments | `TPS62162DSGR` | `SLVSAB7F` | p. 5, Section 6.3 Recommended Operating Conditions | `DSG (WSON-8)` | `t_j_max_c` | `125 C` | `exact_max` | Operating TJ=-40C..125C |
| 13 | `switching_regulator` | `rp2350_fpga_eensy_prePlane` | Texas Instruments | `TPS62162DSGR` | `SLVSAB7F` | p. 5, Section 6.4 Thermal Information | `DSG (WSON-8)` | `theta_ja_c_per_w` | `61.8 C/W` | `nominal` | JEDEC high-K soldered thermal pad |
| 14 | `power_mosfet` | `watchy` | Alpha & Omega Semiconductor | `AO3400A` | `AO3400A Rev. 8.0` | p. 1, Table 1 Absolute Maximum Ratings | `SOT-23-3` | `v_in_max_v` | `30 V` | `exact_max` | VDS max, TA=25C |
| 15 | `power_mosfet` | `watchy` | Alpha & Omega Semiconductor | `AO3400A` | `AO3400A Rev. 8.0` | p. 1, Table 1 Absolute Maximum Ratings | `SOT-23-3` | `max_current_a` | `5.7 A` | `exact_max` | ID continuous, TA=25C, VGS=10V |
| 16 | `power_mosfet` | `watchy` | Alpha & Omega Semiconductor | `AO3400A` | `AO3400A Rev. 8.0` | p. 2, Table 2 Electrical Characteristics | `SOT-23-3` | `rds_on_max_ohm` | `0.0265 ohm` | `exact_max` | VGS=10V, ID=5.7A, TJ=25C (Typ 18mOhm excluded) |
| 17 | `power_mosfet` | `watchy` | Alpha & Omega Semiconductor | `AO3400A` | `AO3400A Rev. 8.0` | p. 1, Table 1 Absolute Maximum Ratings | `SOT-23-3` | `max_power_w` | `1.4 W` | `exact_max` | PD total dissipation, TA=25C |
| 18 | `power_mosfet` | `watchy` | Alpha & Omega Semiconductor | `AO3400A` | `AO3400A Rev. 8.0` | p. 1, Table 1 Thermal Characteristics | `SOT-23-3` | `theta_ja_c_per_w` | `70 C/W` | `nominal` | Steady-state t<=10s mounted on 1in2 copper |
| 19 | `power_mosfet` | `watchy` | Alpha & Omega Semiconductor | `AO3400A` | `AO3400A Rev. 8.0` | p. 1, Table 1 Absolute Maximum Ratings | `SOT-23-3` | `t_j_max_c` | `150 C` | `exact_max` | Operating TJ=-55C..150C |
| 20 | `schottky_diode` | `watchy` | onsemi | `MBR0530` | `MBR0530T1/D Rev. 12` | p. 1, Table 1 Maximum Ratings | `SOD-123` | `v_in_max_v` | `30 V` | `exact_max` | VRRM peak repetitive reverse voltage |
| 21 | `schottky_diode` | `watchy` | onsemi | `MBR0530` | `MBR0530T1/D Rev. 12` | p. 1, Table 1 Maximum Ratings | `SOD-123` | `max_current_a` | `0.5 A` | `exact_max` | IF(AV) average rectified forward current |
| 22 | `schottky_diode` | `watchy` | onsemi | `MBR0530` | `MBR0530T1/D Rev. 12` | p. 2, Table 3 Electrical Characteristics | `SOD-123` | `dropout_v` | `0.43 V` | `exact_max` | VF max at IF=500mA, TJ=25C |
| 23 | `schottky_diode` | `watchy` | onsemi | `MBR0530` | `MBR0530T1/D Rev. 12` | p. 1, Table 2 Thermal Characteristics | `SOD-123` | `theta_ja_c_per_w` | `206 C/W` | `nominal` | FR-4 board, 1in2 copper pad |
| 24 | `schottky_diode` | `glasgow_revC` | Diodes Incorporated | `BAT54AW-7-F` | `DS30064 Rev. 26-2` | p. 2, Table 1 Maximum Ratings | `SOT-323` | `v_in_max_v` | `30 V` | `exact_max` | VRRM at TA=25C |
| 25 | `schottky_diode` | `glasgow_revC` | Diodes Incorporated | `BAT54AW-7-F` | `DS30064 Rev. 26-2` | p. 2, Table 2 Electrical Characteristics | `SOT-323` | `dropout_v` | `0.8 V` | `exact_max` | VF max at IF=100mA, TA=25C |
| 26 | `schottky_diode` | `glasgow_revC` | Diodes Incorporated | `BAT54AW-7-F` | `DS30064 Rev. 26-2` | p. 2, Table 1 Maximum Ratings | `SOT-323` | `t_j_max_c` | `125 C` | `exact_max` | Operating TJ=-65C..125C |
| 27 | `power_inductor` | `rp2350_fpga_eensy_prePlane` | Abracon LLC | `AOTA-B201610S3R3-101-T` | `AOTA-B201610S Rev. 04-2024` | p. 1, Table 1 Electrical Specifications | `201610` | `nominal_inductance_h` | `3.3e-06 H` | `nominal` | 1MHz, 1V, +/-20% |
| 28 | `power_inductor` | `rp2350_fpga_eensy_prePlane` | Abracon LLC | `AOTA-B201610S3R3-101-T` | `AOTA-B201610S Rev. 04-2024` | p. 1, Table 1 Electrical Specifications | `201610` | `saturation_current_a` | `2.4 A` | `exact_max` | Isat max (deltaL/L=-30%, Typ 2.8A excluded) |
| 29 | `power_inductor` | `rp2350_fpga_eensy_prePlane` | Abracon LLC | `AOTA-B201610S3R3-101-T` | `AOTA-B201610S Rev. 04-2024` | p. 1, Table 1 Electrical Specifications | `201610` | `rms_current_a` | `2.1 A` | `exact_max` | Irms max (deltaT=40C, Typ 2.3A excluded) |
| 30 | `power_inductor` | `rp2350_fpga_eensy_prePlane` | Abracon LLC | `AOTA-B201610S3R3-101-T` | `AOTA-B201610S Rev. 04-2024` | p. 1, Table 1 Electrical Specifications | `201610` | `dc_resistance_ohm` | `0.14 ohm` | `exact_max` | DCR max at 25C (Typ 115mOhm excluded) |
| 31 | `power_inductor` | `rp2350_fpga_eensy_prePlane` | INPAQ | `WIP201610P-2R2ML` | `WIP201610P Rev. B` | p. 2, Table 2 Electrical Specifications | `201610` | `nominal_inductance_h` | `2.2e-06 H` | `nominal` | 1MHz, 1V, +/-20% |
| 32 | `power_inductor` | `rp2350_fpga_eensy_prePlane` | INPAQ | `WIP201610P-2R2ML` | `WIP201610P Rev. B` | p. 2, Table 2 Electrical Specifications | `201610` | `saturation_current_a` | `1.71 A` | `exact_max` | Isat max (deltaL/L=-30%, Typ 1.9A excluded) |
| 33 | `power_inductor` | `rp2350_fpga_eensy_prePlane` | INPAQ | `WIP201610P-2R2ML` | `WIP201610P Rev. B` | p. 2, Table 2 Electrical Specifications | `201610` | `rms_current_a` | `1.5 A` | `exact_max` | Irms max (deltaT=40C, Typ 1.7A excluded) |
| 34 | `power_inductor` | `rp2350_fpga_eensy_prePlane` | INPAQ | `WIP201610P-2R2ML` | `WIP201610P Rev. B` | p. 2, Table 2 Electrical Specifications | `201610` | `dc_resistance_ohm` | `0.15 ohm` | `exact_max` | DCR max at 25C (Typ 135mOhm excluded) |
| 35 | `op_amp` | `multichannel_mixer-unrouted` | Texas Instruments | `TL072CD` | `SLOS080W` | p. 10, Section 6.3 Recommended Operating Conditions | `D (SOIC-8)` | `t_ambient_max_c` | `70 C` | `exact_max` | TL072C commercial TA=0C..70C |
| 36 | `op_amp` | `multichannel_mixer-unrouted` | Texas Instruments | `TL072CD` | `SLOS080W` | p. 11, Section 6.4 Thermal Information (Dual) | `D (SOIC-8)` | `theta_ja_c_per_w` | `147.8 C/W` | `nominal` | JEDEC high-K 2s2p |
| 37 | `op_amp` | `multichannel_mixer-unrouted` | Texas Instruments | `TL072CD` | `SLOS080W` | p. 11, Section 6.4 Thermal Information (Dual) | `D (SOIC-8)` | `theta_jc_c_per_w` | `88.2 C/W` | `nominal` | JEDEC high-K top case |
| 38 | `op_amp` | `glasgow_revC` | Texas Instruments | `INA233AIDGSR` | `SBOS790A` | p. 4, Section 6.3 Recommended Operating Conditions | `DGS (VSSOP-10)` | `v_in_max_v` | `5.5 V` | `exact_max` | VS=2.7V..5.5V |
| 39 | `op_amp` | `glasgow_revC` | Texas Instruments | `INA233AIDGSR` | `SBOS790A` | p. 4, Section 6.4 Thermal Information | `DGS (VSSOP-10)` | `theta_ja_c_per_w` | `171.4 C/W` | `nominal` | JEDEC high-K 2s2p |
| 40 | `logic_ic` | `glasgow_revC` | Texas Instruments | `SN74LVC1T45DCKR` | `SCES515N` | p. 4, Section 6.1 Absolute Maximum Ratings | `DCK (SC70-6)` | `t_j_max_c` | `150 C` | `exact_max` | Absolute max TJ=150C |
| 41 | `logic_ic` | `glasgow_revC` | Texas Instruments | `SN74LVC1T45DCKR` | `SCES515N` | p. 5, Section 6.4 Thermal Information | `DCK (SC70-6)` | `theta_ja_c_per_w` | `210.9 C/W` | `nominal` | JEDEC high-K 2s2p |
| 42 | `logic_ic` | `glasgow_revC` | Texas Instruments | `SN74LVC1T45DCKR` | `SCES515N` | p. 5, Section 6.4 Thermal Information | `DCK (SC70-6)` | `theta_jc_c_per_w` | `139.2 C/W` | `nominal` | JEDEC high-K top case |
| 43 | `logic_ic` | `StickHub` | MaxLinear | `XR22417CV48TR-F` | `XR22417 Rev. 1A` | p. 2, Section 2 Operating Conditions | `LQFP-48` | `v_in_max_v` | `5.5 V` | `exact_max` | VCC=4.4V..5.5V |
| 44 | `logic_ic` | `StickHub` | MaxLinear | `XR22417CV48TR-F` | `XR22417 Rev. 1A` | p. 2, Section 1 Absolute Maximum Ratings | `LQFP-48` | `t_j_max_c` | `125 C` | `exact_max` | Absolute max TJ=125C |
| 45 | `passive` | `glasgow_revC` | Ohmite | `KDV06FR150ET` | `KDV06 Rev. 2023` | p. 1, Table 1 Electrical Specifications | `0603` | `nominal_resistance_ohm` | `0.15 ohm` | `nominal` | 150mOhm +/-1%, TCR +/-50ppm/C |
| 46 | `passive` | `glasgow_revC` | Ohmite | `KDV06FR150ET` | `KDV06 Rev. 2023` | p. 1, Table 1 Electrical Specifications | `0603` | `max_power_w` | `0.2 W` | `exact_max` | Rated power 200mW at TA=70C |
| 47 | `passive` | `glasgow_revC` | Yageo | `RC0402FR-1310KL` | `PYu-RC_Group_51_RoHS_L_12` | p. 6, Table 4 Electrical Characteristics | `0402` | `nominal_resistance_ohm` | `10000 ohm` | `nominal` | 10kOhm +/-1% |
| 48 | `passive` | `glasgow_revC` | Yageo | `RC0402FR-1310KL` | `PYu-RC_Group_51_RoHS_L_12` | p. 6, Table 4 Electrical Characteristics | `0402` | `max_power_w` | `0.0625 W` | `exact_max` | Rated power 62.5mW at TA=70C |
| 49 | `passive` | `StickHub` | Murata Electronics | `GRM188R61A226ME15D` | `GRM188R61A226ME15D-01A` | p. 1, Table 1 Specifications | `0603` | `nominal_capacitance_f` | `2.2e-05 F` | `nominal` | 22uF +/-20%, X5R, 120Hz |
| 50 | `passive` | `StickHub` | Murata Electronics | `GRM188R61A226ME15D` | `GRM188R61A226ME15D-01A` | p. 1, Table 1 Specifications | `0603` | `v_in_max_v` | `10 V` | `exact_max` | Rated DC voltage 10V, TA<=85C |

## Negative and edge tests verified

Both C++ (`tests/test_part_data.cpp`, `[part_data][local_datasheets]`) and Python (`tests/python/test_part_data_fetch.py`) verify all five required edge cases:

1. **Corrected value override:** `user_corrected = true` preserves corrected ratings against `--refresh`, non-forced writes, and conflicting local PDFs without calling any provider.
2. **Missing citation refusal:** `datasheet_answer` records without `datasheet_ref` or `source_url` are rejected by both C++ and Python validators.
3. **Typical value in maximum field refusal:** Validators reject `typical_only` in maximum-bound fields (`max_current_a`, `max_power_w`, `rds_on_max_ohm`, `t_j_max_c`, `t_ambient_max_c`, `t_case_max_c`). The local PDF parser ignores `Typ`-only tables and missing `Max` (`-`) cells when a maximum rating is required.
4. **Unreachable provider graceful offline handling:** Unreachable or offline providers count attempts without caching fake misses or altering existing cache entries.
5. **Repeated placements with zero calls:** Complete caches and `PlacementMode::Off` runs make `0` provider calls and return identical `ThermalPartSpec` outputs and canonical JSON bytes.

## Replay instructions

Run the automated 50-field local PDF extraction, CLI audit gate against [audit_50_fields.json](audit_50_fields.json), byte-identical reversed-order check, and zero-call offline replay with `pypdf>=5` installed:

```bash
python3 -m unittest -v tests.python.test_part_data_fetch.TestLocalSheets.test_item176_fifty_field_multi_type_datasheet_audit
```

Run the C++ `PartDataCache` and `placement_part_thermal_specs` verification:

```bash
./kr_tests "[part_data],[local_datasheets]"
```

Run the standalone CLI audit gate on a generated cache file:

```bash
python3 tools/part_data_fetch.py --offline --cache parts.json --audit bench/part-data/2026-12-20_datasheet-audit/audit_50_fields.json --json
```
