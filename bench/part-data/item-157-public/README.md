# Item 157. Local PDF check, 19 December 2026

**The reader returned 0 of 22 verified ratings.** Eight data sheets matched the
manufacturer part number (MPN), package, document and revision. All 22 ratings
were absent. The cache auditor counts missing entries as mismatches. It reported
22 mismatches, all missing, and failed the check with a limit of two.

The reader supplied no incorrect value and no typical value as a maximum.
It supplied no citations either. With no output, we cannot measure accuracy or
citation quality. The 50 synthetic values test the supported table format.
This smaller check does not qualify the reader against 50 manufacturer values.

## Inputs and method

- Reader at `b93263b5f76149f24c30b441538266141dcf2f29`. Native Windows,
  Python 3.15.3 and pypdf 7.4.0.
- Frozen [manual audit](https://github.com/lfarrand/hyperroute/tree/fb45f31f60f8ad117e4e908ff69181d28e8dcba9/bench/part-data/2026-12-19).
  Select the ten distinct keys for `t_j_max_c`, `theta_ja_c_per_w`,
  `theta_jc_c_per_w` and `theta_jb_c_per_w` in `audit.json`. Keep each key
  and package hint unchanged. Use `checked.json` for the sources and conditions.
  These fields account for 29 of 50 ratings. The other 21 are outside the reader's scope.
- Check the PDF revision, ordering table, package, column and limit type.
  Exclude the seven ratings in the last two rows below from the scored set.
  Use the PDF hashes below to detect a change at a manufacturer URL.
- Run `tools/part_data_fetch.py` with `--offline --datasheet-dir FOLDER`,
  `--queries queries.json --cache fresh.json --json` and a new cache path for
  each run. Block Python socket calls. Check the resulting cache with
  `--offline --cache fresh.json --audit strict.json --json`, where
  `strict.json` contains the 22 selected audit rows.

| Check | Observed result |
| --- | --- |
| Original PDF names | No name matched a complete MPN. The reader opened no sheet. |
| Byte-identical copies named after the MPN | Nine names were valid on Windows. The reader returned no ratings. This accounts for 18 verified fields. The slash in `DS90LV032ATMTCX/NOPB` prevented a match for the other four. |
| Direct call to `LocalDatasheets._read(path, package_hint)` | The same parser read all 10 originals, including the part with a slash. It returned no fields from 390 pages. This check bypasses file selection only. |

Both CLI runs returned 1 with ten offline cache misses and zero provider calls.
pypdf warned that rotated text could be incomplete. The target values were
visible in the page text. The reader expects a single header that starts with
`Parameter`, `Symbol` or `Metric`. It expects one symbol, the cells and a unit
on each row. The sheets use other layouts, including multi-line package
headers, descriptions between symbols and values, and shared units.
For example, SCES515N puts DCK in the second of five columns. SBVS320D gives
both an absolute limit of 150 °C and an operating limit of 125 °C. Check the
package and the limit type before accepting any new table format.

## Manual comparison

Page numbers start at 1 in the PDF. The MPN page identifies the ordering code.
Temperatures are junction limits in °C. Resistances are nominal values in °C/W,
in the order junction to ambient, junction to case (top), junction to board.
A dash means the manual audit did not request that field.

| MPN and PDF | Document | Package | MPN page | Limit (page) | Resistances (page) | Missing / verified |
| --- | --- | --- | ---: | --- | --- | --- |
| [D5V0H1B2LP-7B](https://www.diodes.com/datasheet/download/D5V0H1B2LP.pdf) | DS38722 Rev. 2-2 | X1-DFN1006-2 | 1 | 150 operating (2) | - | 1 / 1 |
| [DS90LV032ATMTCX/NOPB](https://www.ti.com/lit/ds/symlink/ds90lv032a.pdf) | SNLS011D | PW TSSOP-16 | 17 | 150 absolute (3) | 110 / 47 / 55 (4) | 4 / 4 |
| [INA233AIDGSR](https://www.ti.com/lit/ds/symlink/ina233.pdf) | SBOS790A | DGS VSSOP-10 | 46 | 150 absolute (4) | 171.4 / 42.9 / 91.8 (4) | 4 / 4 |
| [SN74LVC1T45DCKR](https://www.ti.com/lit/ds/symlink/sn74lvc1t45.pdf) | SCES515N | DCK SC70-6 | 21 | 150 absolute (4) | 210.9 / 139.2 / 72 (5) | 4 / 4 |
| [SN74LVC74ADBR](https://www.ti.com/lit/ds/symlink/sn74lvc74a.pdf) | SCAS287W | DB SSOP-14 | 16 | - | 140.4 / 59.2 / 54.6 (5) | 3 / 3 |
| [TLV75533PDRVR](https://www.ti.com/lit/ds/symlink/tlv755p.pdf) | SBVS320D | DRV WSON-6 JEDEC | 29 | 125 operating (4) | 100.2 / 108.5 / 64.3 (5) | 4 / 4 |
| [TPS73101DBVR](https://www.ti.com/lit/ds/symlink/tps731.pdf) | SBVS034P | DBV SOT-23-5 | 24 | 125 operating (4) | - | 1 / 1 |
| [XR22417CV48TR-F](https://www.maxlinear.com/ds/xr22417.pdf) | XR22417 Rev. 1A | LQFP-48 | 17 | 125 absolute (2) | - | 1 / 1 |
| [TL072CD](https://www.ti.com/lit/ds/symlink/tl072.pdf) | SLOS080W | D SOIC-8 dual | 38 | - | 147.8 / 88.2 / 91.4 (11) | Excluded |
| [TPD3S014DBVR](https://www.ti.com/lit/ds/symlink/tpd3s014.pdf) | SLVSCP4B | DBV SOT-23-6 | 24 | 125 operating (4) | 185.8 / 124.7 / 32 (5) | Excluded |

For TL072CD the dual-channel table agrees with the three reference values.
Page 38 lists TL072CDR. The exact TL072CD order code was absent.
For TPD3S014DBVR the [cited TI viewer](https://www.ti.com/document-viewer/TPD3S014/datasheet/specifications)
linked to SLVSCP4B during this check. Sections 7.3 and 7.4 agree with all four
values. The frozen citation does not specify a revision.

## PDF identities

The PDFs stay on the local machine.

| PDF | SHA-256 |
| --- | --- |
| D5V0H1B2LP.pdf | `09df08ad15e0ae2ba96522ba1d7f55e9ece8c11b3ab420ef23a38763c4389e95` |
| ds90lv032a.pdf | `741f449a8e82d93544c7c574775b2c38ebaca5492a1e42ff913cbd570e76319f` |
| ina233.pdf | `33ccbb5b59f20c2907a64c0a23881cd6baeac434c9482b2e16572b89a5ca0845` |
| sn74lvc1t45.pdf | `e6fbd8400161399554fe905326e73236e74bb3af0b546ea1942deed14310536e` |
| sn74lvc74a.pdf | `5ebad76badd3a17be3544fac926cdf3d78082a6b8b33aa9b824266fabe6d8eb3` |
| tl072.pdf | `fe3d275e497ff4d08cb4f3e5e32f762ae8bd12fd6065e085ad69916265a58f9a` |
| tlv755p.pdf | `45404def9a9117803716726ee36e84a4d53d93bc1e430b5c26859c97bc323438` |
| tpd3s014.pdf | `f089f3aa2c4449f9395f0e71315a32b0ed1f858849d4f5b9376ea8759bd858e4` |
| tps731.pdf | `b1e63111fa3c1bb1de65ce4872f484dc96f4a2d280ae225d8484313404db19fb` |
| xr22417.pdf | `9f9a37ac3e2fcaf6c255ef77d35bd4fb1b2ee84ba10b7669ae6dd96584bb322f` |
