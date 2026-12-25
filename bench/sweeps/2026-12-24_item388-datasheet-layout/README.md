# Item 388. IC layouts from datasheets

These are functional checks on Ubuntu with KiCad 10.0.9. The machine was in use. No times are compared.
The control for default behaviour is the Clang 18 Release build of `c1cbf41b`.

## Repeat the offline check

Use the public Texas Instruments PDF files below. Save them under the listed part numbers with the extension
`.pdf`. Check the digest first. A different revision can have a different pin table or layout.
No PDF or board is included in this record.

| Part | Document | Layout | SHA-256 of PDF |
|---|---|---|---|
| [TLV75533PDRVR](https://www.ti.com/lit/ds/symlink/tlv755p.pdf) | SBVS320D | p. 21, Fig. 7-8 | `2ff562354571b17bc53c5699f42c369e32980b6bc21ac26765c5be2618a9483e` |
| [TPS54302DDCR](https://www.ti.com/lit/ds/symlink/tps54302.pdf) | SLVSDG6C | p. 22, Fig. 7-16 | `d81679ba6ba0a366e372ff8184c4e4b6c20383bdad41c90d636b75d097ae51b8` |
| [TPS62162DSGR](https://www.ti.com/lit/ds/symlink/tps62162.pdf) | SLVSAM2E | p. 26, Fig. 42 | `35d0028a5860bb3f513ba3cf4c14c5eea490dc344239dda77a046d2cd78d9f0f` |

From the repository root, set `ROUTER` to the executable, `PDF_PYTHON` to Python with pypdf,
`SHEETS` to the folder of PDFs and `WORK` to an empty folder outside the repository.
Use Python with pcbnew for the boards and install the KiCad footprint libraries.

```bash
E=bench/sweeps/2026-12-24_item388-datasheet-layout
"$PDF_PYTHON" tools/part_data_fetch.py --offline --queries "$E/queries.json" --datasheet-dir "$SHEETS" --layout-cache "$WORK/layouts.json"
"$PDF_PYTHON" tools/part_data_fetch.py --offline --queries "$E/queries.json" --layout-cache "$WORK/layouts.json"
python3 "$E/make_boards.py" "$WORK/boards" bench/corpus/krt
python3 "$E/run.py" "$ROUTER" "$WORK/layouts.json" "$WORK/boards" "$WORK/results"
```

The boards are synthetic. Each IC stays fixed. Its supporting parts start outside the outline.
The four poses are front and back at 0 and 90 degrees. The figures give directions and near-pin
rules. They do not specify absolute positions. The tests of dimensioned layouts use synthetic templates.

The two additional cases use copies of public boards with the tracks removed. The generator renames
duplicate footprint references and puts the nearest supporting parts outside the outline.
These are placement trials on changed inputs. They do not replace the checks on the original corpus.

Each arm runs `--place missing --place-rounds 1` with 1 and 4 threads. The second arm adds
`--layout-templates`. Compare board and report bytes within an arm. The same saved input must be
used for both runs because KiCad assigns UUIDs when it creates a board. Check DRC after zone refill
with the project's rules and all severities. Match each finding only once and at the same severity.
For library mismatches, compare the footprint UUID and description. For other findings, compare
the type, items and positions with the incremental check. Compare open counts separately.
For this sweep, only `silk_overlap` and `silk_over_copper` warnings that involve a reference field
are advisory, as agreed with Lee. An error at the position of an earlier warning fails the check.
Exit code 3 means the loop did not converge. An unchanged output with that code is evidence
of equivalence only.

## Unchanged outputs

The default comparison uses the same inputs and options for the two executables. The board
and report must be byte-identical. The test of session files writes both runs to the same name,
because the session header includes that name.

- Placement only uses `--place all --place-only --threads 2` on ten boards, first with the default
  decoupling setting and then with `--place-decoupling on`.
- The loop uses `--place missing --place-rounds 1 --threads 2` on four KRT boards and the six
  synthetic boards at 0 degrees.
- The DSN checks use seven fixtures and `--threads 2`.

The benchmark comparison uses the eight KiCad demos and the 21 KRT files as supplied.
It compares `--place missing --place-only --threads 2` with and without the templates.
For cap_chain, sonde_u and splitflap_driver it also runs one closed-loop round.
For those three boards the record gives the closed-loop result. For the other 26 it gives
the placement result. This is a check for unintended changes. It is not a 29-board test
of new routes, and it makes no claim about routing speed.

The two arms wrote identical board files for all 29 cases. KiCad checked those files with
the same project settings. The number of open items and each count by severity and type
agreed. Fifteen boards returned 3 in both arms. Two boards have so many existing findings
that the list of reported items differed even on these identical inputs. On orangecrab_ext_pll,
six findings did not match by location and severity. On rp2350_fpga_eensy_prePlane,
three findings did not match.
Both reports for each board contain 499 clearance and 199 hole-clearance findings.
The byte comparison establishes that the option introduced no change to these boards.
The DRC counts alone cannot establish that.

## Results of the three datasheets

Two fresh extractions made the same cache, SHA-256
`4894587bcaf7f1e580cceeb3ef2989e4b34a284a34236eec5ed21ffbd5fb85f1`.
The offline run without the PDFs kept all three entries and changed no byte.
The package codes were DRV, DDC and DSG respectively.

| IC | Circuit match | Connections per pose, both arms | Local copper kept per pose |
|---|---|---:|---|
| TLV75533PDRVR | Both capacitors | 10/10 | Two ground vias |
| TPS54302DDCR | All six supporting parts | 16/16 | Seven paths and three ground vias |
| TPS62162DSGR | Three parts, no divider | 14/14 | Three paths |

All 12 boards returned 0 in both arms. KiCad found no open connection and no new
electrical, clearance or mechanical finding. Each board and each report had the same
bytes at 1 and 4 threads. The reference fields moved with the parts. By location there
were 56 new silk-over-copper warnings and 22 new silk-overlap warnings, all involving
reference fields. Review the text positions before manufacture.

For TPS62162, the trial sense path lost the connection at U1 pin 7 on each pose.
The router rejected the trial. The example refers to a divider that the fixed-output
circuit does not have. The report lists the two unmatched resistors. A pour without a
source outline was not drawn. This test checks the replicated geometry and the router's
decisions. It does not measure thermal or electrical performance.

## Checks

Clang 18, GCC 13 and GCC 14 built Release with warnings as errors. All three passed
the 58 focused and golden cases, 1,539 assertions each. All changed production and test
translation units passed Clang with `-Wshadow -Wshorten-64-to-32 -Werror`.
The 56 focused cases covered 2,112 of 2,163 changed executable lines in the C++ sources
(97.6%, llvm-cov), including 95 of 98 lines changed in `a5d25d8b` (96.9%).
The four full Clang shards passed 2,081 cases and 7,394,372 assertions on `a5d25d8b`.
CTest passed 96 Python and check entries before the final changes. The final run repeated
the three affected Python suites (including the live KiCad 10.0.9 incremental round trip)
and the repository checks.

## Public board trials

Both cases returned 3 with and without templates. Neither supports a claim of an
adopted reference layout on a finished public board.

- **glasgow_revC.** U8 matched C26 and C28. The first comparison by totals hid a
  clearance and a solder-mask error on a different track at FID8. Its own clearance
  is 0.25 mm. The layout loop now applies each pad's clearance, including on pads with
  no net. With that fix, the two capacitors were 1.65 to 1.81 mm from the relevant pins.
  No new violation appeared, but that trial routed 812 of 879 connections. The control
  routed 825. KiCad counted 68 open items instead of 56. This is the rejected trial in
  the record. The final loop compared the placements and returned the control byte for
  byte, with 56 open items. The report retains the rejected distances and the two counts.
- **rp2350_fpga_eensy_prePlane.** U7 matched C26, L2 and C27. No legal position was
  available for any of the three. Both arms routed 194 of 235 connections, with 47 open
  items in KiCad. The identical board bytes check the fallback. They do not show successful
  placement or copper replication.

The [machine-readable results](results.json) give the input document hashes, the output
hashes, the IC matches, the distances, the retained and rejected copper and the DRC counts.
The final default comparisons matched all 20 placements, 10 loop outputs and seven session files byte for byte.
Eight placement cases and one loop case (esp_prog) returned 3 in both builds.
The two DRC checks per benchmark case ran on the `a5d25d8b` outputs and used the same
board bytes as the final comparison, verified by SHA-256.

The Python tool tests passed 27 layout cases, 38 part-data cases and 17 incremental-check
cases (including the live `pic_programmer` round trip and checkpoint resume with KiCad 10.0.9).
Coverage.py counted 909 of 948 changed executable Python lines (95.9%), including 9 of 9
changed lines in `tools/incremental_check.py`. All 23 targeted Python mutations were
detected. Tests include missing, ambiguous and incorrect documents, repeated queries,
unknown copper dimensions, severity-matched DRC comparisons and preservation of reviewed templates.

The [mutation record](mutations.json) lists 90 C++ and 23 Python substitutions. Each
entry gives the source, the string to replace, its occurrence starting at 1, and the
replacement. Apply one at a time. These were targeted tests during development.
Survivors were rerun with the additional assertions or the missing test group.
All 113 substitutions failed tests in their last run. This is not an exhaustive mutation score.

- C++ used Clang 18 with the changed object linked ahead of the core library. Each
  process had its own temporary directory. The Catch2 filters were `[datasheet_layout]`
  and `[layout_copper]`, plus `[bypass_reserve]` for the shared checks.
- Python used isolated copies of the two tools and `test_layout_template.py`.
- The two early C++ survivors covered equal pin-frame fits and a repeated search for an
  already legal position. The two additional guards for a stopped trial and locked copper
  needed the bypass tests. The Python survivors concerned duplicate queries and missing
  copper dimensions. The later C++ mutations cover the decision to return the control, the release flag,
  the reported reason, integer via counts, rail-evidence matching and omitted thermal-via reporting.
