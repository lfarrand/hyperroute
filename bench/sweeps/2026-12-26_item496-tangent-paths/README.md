# Item 496. Tangents around round pads

On `pic_programmer`, the tangent path pass reduced track length against the best legal control.
KiCad 10.0.9 found no new DRC violations and no open connections in all eight results.
All 125 connections stayed complete. All four vias kept their net and position.

| Passes | Native length (mm) | Session length (mm) | Vias | Largest chord error (µm) |
|---|---:|---:|---:|---:|
| Taut path (242) | 1710.903300 | 1710.903300 | 4 | No arcs |
| Fillets (243) | 1769.570564 | 1769.551654 | 4 | 0.491 |
| Taut path and fillets | 1709.166189 | 1709.160950 | 4 | 0.500 |
| Taut path, fillets and tangents (496) | 1709.102788 | 1709.097284 | 4 | 0.500 |

The difference from the third row was −63.401 µm for native arcs and −63.666 µm for session chords.
Six nets got shorter in both formats. The other nets kept their length.
The error column gives the largest sagitta before coordinate conversion, to three decimal places (item 315).
The session check also tested the actual chords after coordinate conversion (item 244).

## Method and limits

The base was `29207c0798c335591ca9136202fd8aab0cc4009b`.
The PC was in use (Ryzen 9 9950X3D2, WSL2 Ubuntu, Clang 18.1.3, ordinary pages).
The library build used `-O0 -DNDEBUG -ffp-contract=off`. The screen measured no speed.

The input was a copy of the saved DSN and session from the item 370 check.
That check used the KiCad 10.0.9 demo without pours and four threads.
The [record](screen.json) gives the input hashes, project rules, lengths, via positions and changes for each affected net.
The screen read the session into the router at its 0.1 µm resolution. It did not run a new search.
For this reason the earlier results from unrounded search coordinates can differ.

The screen ran each pass on the same input.
The prototype and the integrated code gave the same results after import.
The integrated code accepted 10 paths on six nets. The output included 71 arcs or 707 chords.
The exact verifier accepted each result.

The native writer wrote the arcs. KiCad imported the session chords into a separate copy of the board.
For each copy, `pcbnew` measured track lengths and `kicad-cli pcb drc` checked the board against the original project rules.
The reference for new violations was the board without tracks.

This screen tests the kill criterion only. The [full comparison](../2026-12-28_item496-tangent-paths/README.md) covers 8 demos and 21 KRT boards.
