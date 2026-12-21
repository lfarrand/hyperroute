# Item 102. Check bootstrap connections on the 29 boards

19 December 2026. **Keep item 102 open.** The reader reported no bootstrap
relation on any board. All 22 negative controls on eight boards passed.
No confirmed positive pair was available. A reader that always returns an
empty list would also pass these controls. Do not infer sensitivity, precision
or a board-wide false positive rate from this check.

## How to read the controls

A bootstrap capacitor connects the floating supply of a driver to its
switch node. I used KiCad 10.0.9 pad functions, net membership and the two
device pin tables below. I recorded [the expected connections](expected.tsv)
in commit `11061d0fcf284041af6e273ee47045e6ff809d3e` before I checked the
predictions. The predictions already existed in the earlier work. This is
a separate electrical check on the same boards, not a new blind split.
I did not change the classifier or the item 175 data.

- For a switch or button, the row gives one pad and **all** other pad
  numbers on its net. Repeated occurrences of one pad number count once
  on that net. No capacitor connects to any of these 11 nets. Reject a
  bootstrap relation if it uses the net at either end.
- For a capacitor, the two groups give selected peers of pads 1 and 2, in
  that order. A plus sign joins peers on the same net. Reject a bootstrap
  relation that names this capacitor. Other capacitors and nets remain
  unknown. The 22 rows overlap in circuit coverage.

## Connection evidence

| Board | Evidence for the negative control | Switch roles reported correctly |
|---|---|---|
| pic_programmer | LT1373 U4.8 (`Vsw_8`) connects only to L1.1 and the anode of D10. | 0/1 |
| flat_hierarchy | Same programmer circuit. U4.8 has the function `Vsw`. | 1/1 |
| orangecrab_ext_pll | [onsemi FAN53541 pin descriptions](https://www.onsemi.com/download/data-sheet/pdf/fan53541-d.pdf) identify D3, D4, E3 and E4 as SW. Each group connects only to its inductor. | 0/3 |
| rp2350_fpga_eensy_prePlane | U6.48 (`VREG_LX_48`) and U7.7 (`SW_7`) each connect only to one inductor pad. | 2/2 |
| ulx3s | [TI TLV62569, DBV pin functions](https://www.ti.com/lit/ds/symlink/tlv62569.pdf) identify pin 3 as SW and pin 5 as FB. C2, C10 and C6 connect the output side of L1, L2 and L3 to FB. None touches SW. | 3/3 |
| complex_hierarchy | C105 connects CAP+ to CAP- on the ICL7660 charge pump. | n/a |
| kit-dev-coldfire-xilinx_5213 | Six capacitors connect C1+ to C1- or C2+ to C2- on three MAX202 charge pumps. | n/a |
| watchy | C21 connects the Q3 drain, L2 and D5 node to the junction of D3 and D4. The junction has no driver supply pin. U4.5 (`GPIO0/BOOT`) connects to the BTN3 button circuit. | n/a |

Only six of the ten converter nets had the reported role `switching_node`.
The other four had the role `digital_signal`. They could not enter the
bootstrap search as switch nodes. These are the [previous switch
misses](../2026-12-19_item102-labels/README.md), not four new defects.
The three ULX3S switches were already in development tests.

The pad scan counted 12,572 numbered pad occurrences. Of these, 5,733
had no function text. The [check](check.py) looks for BOOT, BST or BOOST
in function and net text and for short BS, VB and HB names. It found
`GPIO0/BOOT` and the `DBSTR+` and `DBSTR-` functions on IC1.J9 and IC1.J10
of `haasoscope_pro_max_test`. The latter two use an LVDS pair. A name
search can miss other names and discrete drivers. The other 21 boards
have no scored control. No placement limits were available for loop area,
chain order or detour, crystal or radio edge distance, or block intrusion.
Obtain a confirmed capacitor and driver pair and specified design limits
before acceptance. This check gives no physical or routing qualification.

## Repeat the check

Use the [item 102 reader](../2026-12-19_item102-labels/infer.cpp) from
`9cc466fe544862c575000eb442e55665c40f0d88`. I used the existing Windows
x64 Release reader from the previous check. The source and core code
are unchanged from that check. Both the CLI and Python reported KiCad
10.0.9. Use the reader build command in the previous record. No item 175
files are necessary.

From the repository root, set the path to the reader and run the check.

```powershell
$reader = 'D:/check102/infer.exe'
$kicad = 'C:/Program Files/KiCad/10.0'
& "$kicad/bin/python.exe" -B bench/sweeps/2026-12-19_item102-bootstrap/check.py $reader "$kicad/share/kicad/demos"
```

The script checks the input hashes and the recorded pads before it starts
the reader. It requires two identical JSON reports per board. The reader
receives only the board path. A missing control net or an unexpected
bootstrap relation on a control stops the check. Review the printed switch
roles separately. A change to an unlabelled connection needs new evidence.
