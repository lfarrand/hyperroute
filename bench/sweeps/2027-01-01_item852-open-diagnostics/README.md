# Item 852. Open connection checks

On 2027-01-01, the local check used Ubuntu x86-64 and KiCad 10.0.9.
It used the project rules and one worker. The base was `cc7cdce8fad4ddb34684054ab7da03299c839f65`.
This check compares results only.

Export each board with `tools/kicad_roundtrip.py`. Route the DSN with `--report`.
Repeat with `--diagnose-opens`. Repeat both runs with `--explain-unrouted`.
Keep the same input and output file names in separate folders.
For each pair, the session bytes and the main expansion counts agree.
The explanation option can add expansions. Each diagnostic count below applies to one open.

The first three boards use the default settings. The last run uses the same
`esp_prog` input with `--grid-um 250 --max-iterations 1 --repair-rounds 0`.
This test leaves extra connections open for replay.

The old explanation refers to the pad in the pair that it names.
“Core” means the window had no solution among the candidates.
A removal that gives a path does not prove a repair. An enclosure applies only to the test grid.
The window edge and the work limit give inconclusive results.
Each depth is a verified upper bound for one independent repair.

## StickHub

| Net | Pad pair | Previous explanation | Diagnostic result | Expansions |
|---|---|---|---|---:|
| `+1V8` | U1-28 to U1-25 | blocked by other nets, no core | Path after distant removal | 2625 |
| `+1V8` | C13-1 to C4-1 | blocked by other nets, core | Window edge | 1633 |
| `/U3D-` | U1-13 to J4-2 | blocked by other nets, core | Window edge | 3366 |
| `/U7D-` | U1-37 to J8-2 | blocked by other nets, core | Path after near removal | 2555 |

## esp_prog

| Net | Pad pair | Previous explanation | Diagnostic result | Expansions |
|---|---|---|---|---:|
| `Net-(C1-Pad1)` | U2-2 to CON2-7 | no terminal, no core | Grid enclosure | 6 |

## watchy

| Net | Pad pair | Previous explanation | Diagnostic result | Expansions |
|---|---|---|---|---:|
| `+3V3` | U4-20 to U6-7 | no terminal, no core | Grid enclosure | 6 |
| `GND` | AE1-2 to C9-2 | no terminal, no core | Grid enclosure | 6 |
| `BUSY` | U4-41 to J3-9 | no terminal, no core | Grid enclosure | 6 |
| `DC` | U4-39 to J3-11 | no terminal, no core | Grid enclosure | 6 |
| `SCK` | U4-37 to J3-13 | no terminal, no core | Grid enclosure | 6 |
| `EN` | U4-4 to C2-1 | no terminal, no core | Grid enclosure | 6 |
| `BTN1` | U4-12 to SW2-1 | no terminal, no core | Grid enclosure | 6 |
| `/40M_N` | U4-53 to Y2-3 | no terminal, no core | Grid enclosure | 6 |
| `Net-(AE1-FEED)` | AE1-1 to L1-1 | no terminal, no core | Grid enclosure | 6 |
| `SCL` | U4-16 to U6-12 | no terminal, no core | Grid enclosure | 6 |
| `ACC_INT_2` | U6-6 to U4-18 | no terminal, no core | Window edge | 18516 |
| `/32K_N` | U4-22 to Y1-2 | no terminal, no core | Grid enclosure | 6 |
| `USB_D+` | U5-1 to U4-26 | no terminal, no core | Work limit | 20000 |
| `Net-(U4-U0RXD{slash}PROG{slash}GPIO44)` | U4-50 to TP2-1 | no terminal, no core | Grid enclosure | 6 |

## esp_prog with the test settings

| Net | Pad pair | Previous explanation | Diagnostic result | Expansions |
|---|---|---|---|---:|
| `Net-(C1-Pad1)` | U2-2 to CON2-7 | no terminal, no core | Grid enclosure | 6 |
| `/+3.3V` | C3-1 to U2-3 | blocked by other nets, no core | Depth 0 | 3331 |
| `/+3.3V` | CON1-5 to U2-3 | blocked by other nets, no core | Depth 1, restored `Net-(R3-Pad2)` | 7454 |
| `/+3.3V` | U1-5 to U1-19 | blocked by other nets, no core | Depth 1, restored `/D_P` | 5172 |
