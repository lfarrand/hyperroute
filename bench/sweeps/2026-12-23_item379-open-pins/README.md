# Item 379. Input pins without a connection

**Result.** The check gives 162 findings on the 29 boards. The decision for each one is: true open input. Lee agreed on 23 December 2026.
All of them are on one board, `haasoscope_pro_max_test`. This result thus says little about the rate of false findings on complete designs.

- Program: branch `item-379-open-input-pins`, Release build, `--audit-board`.
- Boards: the 8 KiCad demos and the 21 boards of `bench/corpus/krt`.
- The verdict and the exit code are the same as before the change on each board. No other section of the audit changed.

The [results](results.json) have each finding and each note with its pin, position and decision.

## The boards that show the defect

These boards are not in the repository.

| Board | Open inputs | Notes | Remark |
| --- | ---: | ---: | --- |
| Bus Pirate 5 REV10 | 1 | 3 | Pin 3 (`-`) of the amplifier U506. Before the change, no finding gave this pin. |
| Bus Pirate 5 REV10A (corrected) | 0 | 3 | The pin has a connection. |
| Bus Pirate 5 REV8 | not run | not run | The board has no pin types. |
| ESP32-PoE-ISO N1 and O | 0 | 0 | The reader of item 381 reads the original files. The result is the same as the first result, which used copies without the word `unlocked`. |

The electrical rules check (ERC) of KiCad 10.0.9 gives 270 messages for REV10. Seven of them are errors for open pins, on six pins.
The review record puts them in six rows, and one row joins the two errors for U506 pin 3 with the finding of the board audit.
On REV10A, the ERC gives 268 messages and no error for U506.

## The 29 boards

| Suite | Board | Status | Pins checked | Pins without a type | Open inputs | Notes |
| --- | --- | --- | ---: | ---: | ---: | ---: |
| demos | `complex_hierarchy` | complete | 165 | 0 | 0 | 0 |
| demos | `ecc83-pp` | complete | 33 | 0 | 0 | 0 |
| demos | `interf_u` | partial | 373 | 5 | 0 | 0 |
| demos | `kit-dev-coldfire-xilinx_5213` | partial | 803 | 4 | 0 | 0 |
| demos | `multichannel_mixer-unrouted` | partial | 280 | 31 | 0 | 0 |
| demos | `pic_programmer` | partial | 236 | 1 | 0 | 0 |
| demos | `StickHub` | complete | 266 | 0 | 0 | 0 |
| demos | `video` | partial | 2033 | 47 | 0 | 0 |
| krt | `cap_chain` | not_run | 0 | 8 | 0 | 0 |
| krt | `esp_prog` | not_run | 0 | 69 | 0 | 0 |
| krt | `fb_t2q_fresh` | partial | 220 | 259 | 0 | 0 |
| krt | `fb_t2q_human` | partial | 220 | 259 | 0 | 0 |
| krt | `fb_t2q_pairs` | partial | 220 | 259 | 0 | 0 |
| krt | `fb_t2q_pairs2` | partial | 220 | 259 | 0 | 0 |
| krt | `flat_hierarchy` | partial | 238 | 1 | 0 | 0 |
| krt | `glasgow_revC` | partial | 1063 | 1 | 0 | 0 |
| krt | `haasoscope_pro_max_test` | complete | 1070 | 0 | 162 | 63 |
| krt | `lvds_converter_dualclk` | complete | 76 | 0 | 0 | 0 |
| krt | `orangecrab_ext_pll` | not_run | 0 | 896 | 0 | 0 |
| krt | `qfn_csi_underpad_diff` | not_run | 0 | 53 | 0 | 0 |
| krt | `qfn_diffpair_escape` | not_run | 0 | 33 | 0 | 0 |
| krt | `qfn_interior_pads` | not_run | 0 | 37 | 0 | 0 |
| krt | `qfn_underpad_coupling` | not_run | 0 | 33 | 0 | 0 |
| krt | `rp2350_fpga_eensy_prePlane` | partial | 271 | 2 | 0 | 0 |
| krt | `sonde_u` | complete | 108 | 0 | 0 | 0 |
| krt | `splitflap_driver` | not_run | 0 | 295 | 0 | 0 |
| krt | `tigard` | not_run | 0 | 407 | 0 | 0 |
| krt | `ulx3s` | not_run | 0 | 1128 | 0 | 0 |
| krt | `watchy` | partial | 266 | 3 | 0 | 0 |

Ten boards of `krt` have no pin types. The check gives `not_run` for them, and this is not a pass.

## The decisions

`haasoscope_pro_max_test` is a real design that its author cut to 8 parts. The other parts are absent, so many pins have no connection.

| Part | Open inputs | Pins | Decision |
| --- | ---: | --- | --- |
| IC1, converter | 16 | Two analog inputs, the clock, the trigger and reference inputs, the serial port and the power-down input | True |
| U2, USB bridge | 10 | Six supply pins, the crystal input, the reference resistor and the receive pair | True |
| U3, FPGA | 136 | 103 supply pins, and 33 clock, configuration, serial and signal inputs | True |

The basis of each decision:

1. The pin has the type `input` or `power_in` in the board file, and it has no no-connect mark.
2. The net of each pin has a name that starts with `unconnected-`. KiCad gives this name to a pin that has no connection in the schematic.
3. The list of the pins for each part agrees with a design that lost its supplies, its clock source and its connectors.

The 63 notes are 60 outputs, 2 bidirectional pins and 1 power output on the same three parts. The same basis applies.

**Who decided.** An agent made these decisions from the pin types and the net names. On 23 December 2026, Lee agreed that the 162 pins are true open inputs.

**Limit.** The agent did not read the data sheets, which can let some of these inputs stay open. A designer then adds a no-connect mark.
