# Item 157. Local data-sheet tables, 20 December 2026

The reader now matches all 22 verified ratings with the original file names.
The second run still fails. Its folder lacks the PDF for the four missing ratings.
The 50-rating manufacturer check remains open.

## Checks on the same files

Use the [first check](../item-157-public/README.md) for the sources, SHA-256
hashes, revisions, packages, page numbers and exclusions. The first run used
the reader at `b93263b5`. Commit `36d3d6bb` recorded the failure. This run
uses the reader in Git blob `75dcb81d27d6bfdd9bed270210a44149c916832d`.
It used native Windows, Python 3.15.3 and pypdf 7.4.0.

| Folder | Before | Now | Gain | Missing | Wrong | Citation errors | Audit exit |
| --- | ---: | ---: | ---: | ---: | ---: | ---: | ---: |
| Original names, 10 PDFs | 0/22 | 22/22 | 22 | 0 | 0 | 0 | 0 |
| Complete MPN names, 9 PDFs | 0/22 | 18/22 | 18 | 4 | 0 | 0 | 1 |

Each run used the same ten queries and the same 22 reference rows as the
first check. All 19 file hashes matched. Each run started with a new cache.
A Python audit hook blocked socket calls. Both imports reported zero provider
calls and returned 1 because some queries had no result. The audit counts
each missing field as one mismatch and permits two. Neither run used a
typical value as a maximum.

| Part number | Original | MPN name | What the reader used |
| --- | ---: | ---: | --- |
| D5V0H1B2LP-7B | 1/1 | 1/1 | Upper end of the operating and storage range with both symbols |
| DS90LV032ATMTCX/NOPB | 4/4 | 0/4 | Absolute maximum and PW, TSSOP, 16 pins |
| INA233AIDGSR | 4/4 | 4/4 | Absolute maximum and DGS, VSSOP, 10 pins |
| SN74LVC1T45DCKR | 4/4 | 4/4 | Absolute maximum and DCK, SC70, 6 pins |
| SN74LVC74ADBR | 3/3 | 3/3 | DB, SSOP, 14 pins |
| TLV75533PDRVR | 4/4 | 4/4 | Operating maximum and DRV, WSON, 6 pins on the JEDEC board |
| TPS73101DBVR | 1/1 | 1/1 | Operating maximum only. The two silicon versions have the same package. |
| XR22417CV48TR-F | 1/1 | 1/1 | Absolute maximum in the text before the operating conditions |

The slash in `DS90LV032ATMTCX/NOPB` prevents a complete file name on Windows.
The second folder lacks that document. All four omissions are for this part.
The first folder has it under its family name. Both runs left `TL072CD`
unresolved. The ordering table has `TL072CDR`, a different order code.

## What changed

No original file name matched a full order code. The reader now uses the
family name to find candidates. It checks the complete order code in an
ordering table before it uses a manufacturer table. It checks the package
code, package name and pin count together. It rejects duplicate codes.
A column number alone cannot identify the package.

The old parser expected a single header and one symbol, values and a unit
on each row. The new parser checks the description, column count and units.
It accepts a shared unit only in the supported JEDEC group. It checks the
position of the maximum against the header when a nominal cell is empty.
For the dotted line in XR22417, layout extraction mixed the two columns.
Reading order gives the complete line between the section headings.
pypdf warned about rotated text in both runs.

A separate check compared the value, unit, qualification, file, rating page,
order page and quoted lines with the reference and extracted PDF text. It
also checked the source list, package and limit type. There were 23 outputs
with original names and 19 with MPN names. Each total includes one unscored
operating limit for `TPD3S014DBVR`. Its frozen citation does not specify a
revision. Its three resistance values were absent. The family label in the
thermal table contains a wildcard. All four ratings stay excluded, as do
the three for `TL072CD`. The other 21 fields in the 50-field manual audit
are outside this reader's scope.

## Open checks

The 50 synthetic ratings passed. They do not qualify the reader on 50
manufacturer ratings. Obtain 28 more independently verified ratings within
scope for that check. Keep the two folder results separate. They use the
same documents. The reader does not authenticate the document revision.
Check the source and revision before you use an imported rating.
