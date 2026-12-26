# Placement from the schematic and checks on the layout

26 December 2026

## Observations

The example shows an integrated circuit layout. The dimensions are in micrometers.
The values below describe the example. Use the project rules for a PCB.

- **0 to 2.0 s.** The schematic and layout appear side by side. One symbol turns magenta.
  A white outline with device data follows the cursor. Thin lines connect its terminals to the other terminals.

- **2.0 to 4.9 s.** After the first click, the next symbol turns magenta. The next outline appears at the cursor.
  A yellow line joins two marked centers. The second click leaves both devices in a row.

- **4.9 to 7.7 s.** A line shows the axis to a terminal. Clicks set the corners of a trace.
  Gray bands show the area near other shapes. A yellow arrow shows a gap of 1.4.

- **7.7 to 11.3 s.** The user moves a trace segment. Red marks appear at two gaps.
  A box at the cursor lists both errors. The minimum is 1.4. The actual gaps are 1.031 and 0.55.

- **11.3 to 13.6 s.** The user moves a device. Its original position stays visible.
  Two circles mark the centers on one axis. Arrows show the gap between the edges.

- **13.6 to 16.0 s.** The user makes a 45-degree bend. The gap indicator turns with the edge.
  It shows 1.41 at the bend and 1.4 on the straight segment.

- **16.0 to 18.8 s.** The user presses `V` to insert a via. The trace crosses another trace on a different layer.
  A second via returns the trace to the first layer. The width display changes from 2 to 3 and back to 2.

- **18.8 to 23.9 s.** Separate lists show design rule errors and layout versus schematic errors.
  The display shows two clearance rows and a separate count of four. The reason for the difference is unknown.
  A click on a row enlarges the gap and shows 1.1 against a minimum of 1.4.
  A click on the short marks the bridge and identifies both nets by name and color.

## Scope for a PCB

The first view starts with the cursor on the layout. It does not show how the user chose the sequence.
The two clicks give no evidence of automatic placement from symbol coordinates or of a force between terminals.
The example shows no group selection or copy of a repeated sheet.
HyperRoute already supports layout reuse and ordered channels in items 101 and 195.

The table uses the item numbers of each phase. The first column of item numbers refers to the code at `b99eefc9`.
Phase BE supplies the desktop commands. Phase BG adds the actions in the last column.

| Action | Existing code | Phase BE | Phase BG |
|---|---|---|---|
| Link a symbol to a device | 198 and 400 check and synchronize the schematic and PCB. | 416, 419 and 421 show both views and link selections. | Use the same links. |
| Place successive devices | 42 and 352 identify and move parts. Item 85 shows open connections. | 428 moves functional blocks. | 467 advances one footprint per click and updates the lines at its pads. |
| Move a device into alignment | 332 and 346 check placement rules. | 427 measures a gap on request. | 468 aligns pad centers and shows the edge gap during the move. |
| Draw or move a trace | 108 measures clearance. Item 122 checks manual copper. | 423 previews obstacles and rules. Item 436 moves a segment. | 470 marks the gaps and lists all errors at one point. |
| Turn a corner and change layers | 66 and 119 check via spans and sites. | 423 checks a trace. Item 424 snaps zone edges. | 469 adds a 45-degree trace bend and the `V` command with both widths. |
| Inspect a gap or a short | 170 and 382 locate faults. Item 310 compares copper with the netlist. | 421 identifies nets. Items 437 and 440 show markers and counts. | 470 shows the dimensions or the bridge with both net names. |
