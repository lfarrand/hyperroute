# Item 37 closeout on 2026-11-23

Seven default SES files match byte for byte across the reader fix. In the eighth, coldfire,
the only change is one wire on `Net-(BDM_PORT101-P22-Pad26)`. KiCad counted one more
connection routed with both default settings and the escape planner.

## Session comparison

The [archive](sessions-and-gate.zip) contains both original sets of eight SES files, PR #78’s
full-gate JSON, and its eight routed DRC reports. The [comparison](comparison.json) gives the
whole-file SHA-256 hashes, byte counts, expansions and open counts. Paired values are in
before/after order. No router was run for this closeout.

- **Before.** The `default` variant from round 1 of item 29, saved under
  `D:/hr-item29-2026-11-22/ab/r1_default/` at `54edc04`. Its `src/`, `include/` and
  CMakeLists.txt match the original item 37 control at `9ecbdb9`.
  [Build and command](../../2026-11-22_item29-planner-retest/README.md).
- **After.** The `base` variant from round 1 of the std::max experiment, saved under
  `D:/hr-stdmax/ab/r1_base/` at `e5ae357`, the squash merge of #78. Its `src/`, `include/`
  and CMakeLists.txt match the final #78 head at `2bc6921`. The build cache has mimalloc
  and PGO off. [Build and command](../../2026-11-23_dist-to-pad-max/README.md).

Both sets used Clang 23.1.6 on Windows with KiCad 10.0.8, 32 threads and large pages.
For each demo, the two DSNs differ only in the export path on the opening line. Everything
after that line matches, as do the project rule arguments. The original A/B harness
excluded the two SES filename headers from its hash. Recomputing that digest matched the
published record for each of the 16 files. The closeout compared the **entire files** and
hashed them with both headers intact. For video that whole-file SHA-256 is
`761edb859a2be6ebb4feb2c9aa25e20dea3a35a2d956152fe475c6d3b34f4569` on both sides.

To repeat the comparison, extract the archive, run `git diff --no-index 54edc04 e5ae357` in
the extracted directory, and compare each file’s SHA-256 with the manifest. The diff exits 1
and shows exactly the three added lines in coldfire. The [original session diff](../coldfire/session.diff)
records the same wire and coordinates.

## KiCad round trips

PR #78’s [full gate](https://github.com/lfarrand/hyperroute/actions/runs/45081185237)
passed at head `2bc6921` with KiCad 10.0.8. The rows below come from its `full-gate`
artifact (ID `14777139487`). Router open is total minus routed plus connections not
attempted. KiCad open is its connectivity score after import. DRC listed is the length of
the routed report’s `unconnected_items` array. All eight had zero connections not attempted,
zero new DRC violations and an empty `open_not_reported` list.

| Demo | Router routed | KiCad routed | Router open | KiCad open | DRC listed |
|---|---:|---:|---:|---:|---:|
| ecc83-pp | 20/20 | 20/20 | 0 | 0 | 0 |
| interf_u | 198/200 | 198/200 | 2 | 2 | 2 |
| pic_programmer | 125/125 | 125/125 | 0 | 0 | 0 |
| StickHub | 231/233 | 224/226 | 2 | 2 | 2 |
| multichannel_mixer-unrouted | 160/200 | 160/200 | 40 | 40 | 40 |
| complex_hierarchy | 112/112 | 112/112 | 0 | 0 | 0 |
| kit-dev-coldfire-xilinx_5213 | 526/543 | 517/534 | 17 | 17 | 17 |
| video | 1360/1471 | 1347/1458 | 111 | 111 | 111 |

The 40 opens on multichannel_mixer are the historical #78 result. Item 36 later excluded
those off-board pads. Its 160/160 result belongs to the later PC record.

Coldfire gained one KiCad connection in each mode. At default settings it went from 516 to
517 of 534, with 192,474,031 to 192,475,837 expansions (+0.00094%). With the planner it went
from 532 to 533 of 534, with 287,853,392 to 287,855,248 expansions (+0.00065%). Both increases
are within 2%. The planner left one connection open by both counts and added zero violations.
[Planner round trip](../coldfire/item37.escape-planner.bench.json) and
[pre-fix planner baseline](../../2026-11-22_item29-planner-retest/README.md).

Default PC record `pc/0005` first includes the corrected floor. It profiles #82, whose own
change preserved the output of `e5ae357`. Record `pc/0006` retains coldfire’s result and records
item 36’s change to multichannel_mixer. Neither later record supplies the before/after SES pair.
