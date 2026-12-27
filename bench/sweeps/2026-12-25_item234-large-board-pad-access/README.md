# Item 234. Pad access on the six large boards

**26 December 2026. Keep item 128 closed.** The counts apply only to replacement sessions on the six boards.
The historical sessions were unavailable, so the audit could not identify their open connections.
The audit found one `grid-only` pad with the stricter limits of record `0002`.
It found none with the original limits of record `0003`.
The limit to open item 128 again is 20 pads.
Neither set had a pair of stubs that caused a conflict.

KiCad 10.0.9 counted 6098 open connections with the stricter limits and 5574 with the original limits.
Each set had 14444 connections. All ten routing runs stopped early.
KiCad found zero new DRC violations on each board.
The audit did not change the session hashes.
A second check with the optimized probe gave identical CSV and JSON files.

## Pad counts

The [stricter ledger](strict.csv) and the [original ledger](original.csv) give the pad, net, layer and exit coordinates.
The [results](results.json) give the counts by board, net and pad type, the rule limits and the file hashes.
Each ledger has 300 extra pads without a grid terminal on nets with open connections.
All 300 have a wall. These pads do not add connections to the KiCad count.

### Stricter limits

| Board | KiCad open | Pads | No terminal | Grid-only | Walled | Neck-down | Other |
| --- | ---: | ---: | ---: | ---: | ---: | ---: | ---: |
| Jetson | 1399 | 1690 | 1040 | 1 | 1038 | 0 | 651 |
| Kintex | 2003 | 2004 | 78 | 0 | 78 | 13 | 1913 |
| LPDDR4 | 76 | 76 | 0 | 0 | 0 | 0 | 76 |
| PolarFire | 835 | 835 | 0 | 0 | 0 | 0 | 835 |
| RDIMM DDR4 | 900 | 907 | 29 | 0 | 29 | 0 | 878 |
| RDIMM DDR5 | 885 | 885 | 39 | 0 | 39 | 0 | 846 |
| **Total** | **6098** | **6397** | **1186** | **1** | **1184** | **13** | **5199** |

The 6098 numbered rows include one `grid-only` pad, 884 walls, 13 neck-downs, 5199 other pads and one isolated track.
Of the 6397 pads, 6327 are surface-mount pads, 48 are through-hole pads and 22 are connector pads.

### Original limits

| Board | KiCad open | Pads | No terminal | Grid-only | Walled | Neck-down | Other |
| --- | ---: | ---: | ---: | ---: | ---: | ---: | ---: |
| Jetson | 1741 | 2033 | 1035 | 0 | 1034 | 0 | 999 |
| Kintex | 1369 | 1370 | 78 | 0 | 78 | 1 | 1291 |
| LPDDR4 | 11 | 11 | 0 | 0 | 0 | 0 | 11 |
| PolarFire | 668 | 668 | 0 | 0 | 0 | 0 | 668 |
| RDIMM DDR4 | 900 | 907 | 29 | 0 | 29 | 0 | 878 |
| RDIMM DDR5 | 885 | 885 | 39 | 0 | 39 | 0 | 846 |
| **Total** | **5574** | **5874** | **1181** | **0** | **1180** | **1** | **4693** |

The 5574 numbered rows include 880 walls, one neck-down and 4693 other pads.
Of the 5874 pads, 5809 are surface-mount pads, 42 are through-hole pads and 23 are connector pads.
In both sets, each through-hole pad and connector pad is in the `other` class.

### Local exits

Jetson pad `U8-19` on `/DCDC/CARRIER_PWR_ON` is the only `grid-only` pad.
See connection 364 in the stricter ledger.
A 100 µm stub on `F.Cu` goes from (182025, −141060) to (182025, −140647.489) µm.
The clearance with the margin is 230 µm.
This exit does not prove that a complete path to `Q40-1` exists.

Kintex has all the neck-downs. The 400 µm track cannot exit at full width.
A 100 µm stub can exit within the permitted distance.
Only `U25-7` on `+1V8` needs a neck-down in both sets.

On Jetson, pad `C117-1` on `+3V3` has no terminal in either set.
The probe found no exit and no proof of a wall. The pad stays in `other`.
With the stricter limits, 20 pads have an exit on the bare board only, 10 reach the rim and 5 remain unresolved.
With the original limits, 5 pads have an exit on the bare board only and 2 remain unresolved.

## Sessions and limits

**PC in use.** These results give functional counts only. They give no speed comparison.
The PC has an AMD Ryzen 9 9950X3D2 with 16 cores and 32 threads.
The runs used Windows 11 Pro, WSL 2, Ubuntu 24.04.3, ext4 and ordinary pages.
The router build used Clang 18 and commit `8df7a18c029d0bd886575861a9a650a1a0d997fe`.
The probe build used GCC 13.3.0.

The [second record](../../history/large-boards/0002_2026-12-21_item-132-stricter-copper-floors_e6fda26.json)
and the [third record](../../history/large-boards/0003_2026-12-22_item-231-corrected-large-board-sessions_02dfa1a.json)
give the checksums of the historical sessions.
The session files were unavailable.
The audit used new sessions with the same project options as each record.

Each run requested 16 threads and a 15-second limit. The external limit was 120 seconds.
These limits can change the results. For all 12 comparisons, the DSN hash, session hash and open connection count differed from the historical record.
The project rule arguments matched in all 12 comparisons.

The audit used the [six source projects](../../corpus/large/README.md).
It removed the original tracks, vias and pours. It did not refill zones.

A temporary copy of the PolarFire project used a drill diameter of 150 µm.
Jetson kept the 1 mm class limit on all differential nets that match `*diff*`.
KiCad used DejaVu Sans in place of the missing Lato font.

The stricter limits use the hole clearance as the minimum copper clearance on four boards.
The values in micrometers are 220 for Jetson, 200 for Kintex, 250 for LPDDR4 and 190 for PolarFire.
The two RDIMM boards use the same rules in both records.
Each RDIMM session supplies both ledgers. Do not add the totals of the two ledgers.

| Board | Open in 0002 | Open with stricter limits | Open in 0003 | Open with original limits |
| --- | ---: | ---: | ---: | ---: |
| Jetson | 1402 | 1399 | 1749 | 1741 |
| Kintex | 2004 | 2003 | 1494 | 1369 |
| LPDDR4 | 73 | 76 | 24 | 11 |
| PolarFire | 832 | 835 | 749 | 668 |
| RDIMM DDR4 | 879 | 900 | 939 | 900 |
| RDIMM DDR5 | 1259 | 885 | 979 | 885 |

### One isolated track

With the stricter limits, Jetson has 1398 open connections between pad groups and one isolated track.
The `VCC_IN` track on `F.Cu` extends from (217.7777, 69.9753) to (217.7777, 71.3246) mm in KiCad coordinates.
The track width is 0.1 mm.
The ledger gives its UUID in `evidence`.
The `non-pad` row counts as one open connection. It adds no pad to the decision for item 128.

## Method

The [item 127 probe](../2026-12-19_item127-pad-access/probe.cpp) checks one pad at a time.
The [large board probe](probe.cpp) applies the project limits first.
The router adds no tracks during this check.
The probe keeps all session wires and vias as fixed copper.
It closes mask openings that a net can claim.
It uses the exact clearance check with a 10 µm margin.

The probe tries the pin origin and up to 81 points on the pad.
It checks 64 directions per point on each applicable layer.
The coordinates in the ledgers use DSN micrometers. Positive Y points up.

- A `grid-only` pad has no legal grid terminal. A full-width stub clears the pad with its complete end disk.
- A `walled` pad has no legal exit at full width on any pad layer.
  The proof excludes the session copper and permits access to mask openings that a net can claim.
  Each possible boundary point must fail the clearance check.
- A `neck-down` pad has a full-width wall. A narrower stub obeys the net width limit and the length limit.
- The `other` class includes full-width exits on pads with terminals.
  It also includes exits on the bare board only, partial exits across the rim and unresolved cases.
  A search failure alone gives no proof of a wall.

KiCad can stop the DRC list at 499 open connections.
The audit uses `GetConnectedItems` on the imported board to find the separate pad groups of each net.
A net with *n* groups needs *n* minus one connections.
KiCad also counts isolated copper without a pad.
The sum of both counts must agree with `GetUnconnectedCount(False)` and the score after import.

The DRC list cannot exceed the count on any net.
The audit compares error types and item identities with the stripped board.

The largest group supplies the reference pad in `anchor`.
For equal sizes, the audit prefers a group with terminals on all pads.
Then it prefers a group with a pad that has no reported fault.

The audit selects one pad from each other group.
It gives priority to a pad without a grid terminal, then to a pad with a router reason.
The pad name resolves a tie.
The `edge` column identifies these connections in the ledger. The numbers do not specify the order of the DRC list.

The audit also checks each remaining pad without a terminal on these nets.
An empty `edge` field identifies such a pad. It adds no connection to the KiCad count.
Each pad counts once per board and set of rules.
The check for conflicts compares the first legal stubs of `grid-only` pads on the same component and layer.
For different nets, it uses the larger clearance and half the sum of the two widths.

## Repeat the checks

Run the commands from the repository root. Use Python 3.12, KiCad 10.0.9 and its Python module for the live check.
The offline check needs only Python.

```sh
s=bench/sweeps/2026-12-25_item234-large-board-pad-access
python3 "$s/audit.py" --check "$s/results.json"
python3 tests/python/test_pad_access_ledger.py
```

Use a build directory outside the repository. Set `b` to its absolute path.
Use native Linux storage under WSL. Use the shared locks on Lee's PC.

```sh
kicad-cli version
python3 -c 'import pcbnew; print(pcbnew.GetBuildVersion())'
~/hr-work/briefs/heavy.sh cmake -S . -B "$b" -G Ninja -DCMAKE_BUILD_TYPE=Release -DKR_WERROR=ON \
  -DKR_BUILD_TESTS=OFF -DCMAKE_CXX_COMPILER=clang++-18
~/hr-work/briefs/heavy.sh cmake --build "$b" --target hyperroute
for f in probe fixtures; do
  ~/hr-work/briefs/heavy.sh g++-13 -std=c++20 -O3 -Wall -Wextra -Wpedantic -Werror -ffp-contract=off \
    -Isrc -Iinclude -I"$b/generated" "$s/$f.cpp" "$b/libkr_core.a" -o "$b/$f"
done
~/hr-work/briefs/heavy.sh "$b/fixtures"
flock /tmp/hr-functional29.lock flock /tmp/hr-heavy-train.lock \
  ~/hr-work/briefs/heavy.sh python3 "$s/audit.py" --run \
  --router "$b/hyperroute" --probe "$b/probe" --work-dir "$b" \
  --commit "$(git rev-parse HEAD)" --out-dir "$b/results"
python3 "$s/audit.py" --check "$b/results/results.json"
```

To repeat the audit on the same sessions, omit `--router` from the live command.
Keep the same work directory and commit.
Use a separate output directory. Compare the two CSV files and the JSON file byte for byte.
