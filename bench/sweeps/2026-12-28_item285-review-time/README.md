# Item 285. Time to accept a route

**28 December 2026. Before the review.** No person supplied a time, an edit or a preference.
The [board list](board_list.json) and the [blank form](review_form_template.json) fix the sample and the questions.
The [tool](../../../tools/review_time_study.py) prepares a separate form for each copy of the packet.

## Sample and checks

We selected six public KiCad 10.0.9 demo files with original tracks and complete routes on both sides.
The original copper is the designer reference. We do not know how the designer made it.
P01 and P05 are different layouts of one design. P03 uses the routed demo.
The KRT copy `sonde_u` has no tracks.

| ID | Demo | Default connections | Designer opens | Default opens | Designer errors | Default errors | New errors |
|---|---|---:|---:|---:|---:|---:|---:|
| P01 | ecc83-pp | 20/20 | 0 | 0 | 0 | 0 | 0 |
| P02 | complex_hierarchy | 112/112 | 0 | 0 | 1 | 1 | 0 |
| P03 | sonde xilinx | 66/66 | 0 | 0 | 0 | 0 | 0 |
| P04 | pic_programmer | 125/125 | 0 | 0 | 0 | 0 | 0 |
| P05 | ecc83-pp_v2 | 20/20 | 0 | 0 | 0 | 0 | 0 |
| P06 | kit-dev-coldfire-xilinx_5213 | 534/534 | 0 | 0 | 0 | 0 | 0 |

StudyPC was **in use**. These checks give no speed result.
We used Windows, KiCad CLI and pcbnew 10.0.9, and the MSVC Release CPU router at
`930db4da9ce4a39011fdd5e6e58258bc2a6ccea4`.
The router SHA-256 was `3c0ace62d3b177b132e00f3a7233ff3fe099acaf27116729c11e21c67d5e4547`.

KiCad checked the original boards with a zone refill. The saved originals also had zero open connections.
The default round trip strips pours and tracks and applies the project rules.
It compares error types and item UUIDs with the stripped board. It counts duplicate errors.

P02 has one original silkscreen overlap on both routes.
KiCad also checked all 12 anonymous boards with the same rules. All counts agreed.
Two packets with the same seed had identical files.

## Coordinator procedure

Use the Windows demo files and KiCad Python 10.0.9. Put `kicad-cli` on the search path.
Use the router from the commit above. Use fresh folders outside the repository.

For each relative `demo` path in the list, run the first command once. Use one common RUNS folder.
Then prepare and check the packet.

```text
python tools/kicad_roundtrip.py run "DEMOS/demo" RUNS ROUTER
python tools/review_time_study.py packet DEMOS RUNS OUT
python tools/review_time_study.py check OUT
```

The tool checks the exact bytes of each source board, project, session and default result against the list.
It saves both layouts in KiCad 10 format. It removes author fields, comments, UUIDs, generator data and file references.

It checks that all content outside tracks, arcs, vias and zones agrees.
Both candidates use the same project rules. Route style and pours can still suggest the source.

The tool draws a private 32-byte seed and records it as lowercase hex in `OUT/key.json`.
It sorts board IDs by SHA-256 of the JSON pair `[seed, board_id]` (two-space indent, LF and one final LF).
The first three IDs get the designer route as A. The other three get it as B.

For a repeat, add `--repeat-key OUT/key.json` to the packet command with a fresh destination.
Keep the first printed digest separately. Compare it with the check result before each handoff.

Keep the key, source files, board list and run records private until both forms are final.
Give each reviewer a separate copy of **only** `OUT/reviewer` and the instructions below.

Use two different people and assign different IDs. Confirm their identities separately.
The program can check IDs and file integrity. It cannot prove independence or authenticate a person.

Give reviewer 1 the order P01 to P06, A first. Give reviewer 2 the reverse order, B first.
Use the same KiCad version and display settings for both.

## Instructions for each reviewer

1. Work alone. Do not search for the original or discuss the candidates.
2. Copy `form.json`. Enter your assigned `reviewer_id` with 1 to 40 letters, digits, underscores or hyphens.
3. Keep the board IDs, labels, array order and packet digest unchanged. Follow your assigned review order.
4. Open one candidate at a time. Do not save changes to the board.
5. Start the clock when the layout is visible. Check paths, vias, widths, clearances, return paths and access.
6. Stop when you can accept the route as shown or subject to a specific list of edits.
   Include time to identify the edits. Exclude breaks, file load time, data entry and time to make changes.
   If you cannot reach a decision, stop the review. Tell the coordinator. Do not estimate a time.

7. Enter positive elapsed `seconds` and the UTC `completed_at` time in `YYYY-MM-DDTHH:MM:SSZ` format.
8. Set `edits` to `[]` for no edits. Otherwise enter one object per request with fields `category` and `text`.
   Use `path`, `via`, `width`, `clearance`, `return_path`, `access` or `other`.
   In the text, identify the location and the change.
9. After both candidates, enter one `preference` for that board. Use `A`, `B` or `tie`.
10. Return the final UTF-8 JSON file. Send its SHA-256 separately through a trusted channel.
    Use a file checksum utility or the receipt command below. Do not edit the file after this step.

```text
python tools/review_time_study.py receipt FORM
```

## Analysis and stop condition

Keep both original files and receipts. Use the receipts from the reviewers.
Do not compute new receipts from the files at analysis time.
After both reviews, run the command below and file the report.

```text
python tools/review_time_study.py score OUT/key.json FORM1 SHA1 FORM2 SHA2 > report.json
```

The report gives the two times, each edit, the timestamps and the preference for each reviewer and board.
It gives the median of 12 observations per source and counts all 12 paired votes. Ties count separately.
**n = 6 boards.** These observations support no claim about other boards or reviewers.

A category on two or more distinct boards for one source is frequent.
Each such category becomes one proposed item with its board IDs. Use the text in the table to specify the change.
Two requests on one board count once for this threshold.

If Lee cannot get a second reviewer, use the command below. File the archive and close the item under the kill criterion.
Keep the blank form for later use. Do not report a single review as a result.

```text
python tools/review_time_study.py archive --no-second-reviewer > archive.json
```
