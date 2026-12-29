# Item 208 CPU table screen, 29 December 2026

The occupancy run reproduced every default session byte and every expansion count on
these seven inputs. Exact static distances cut negotiation expansions by at least
half on **ecc83-pp and StickHub only**. Both large synthetic grids stayed above half.
This screen leaves the large-board decision for item 213 open.

| Input | Default negotiation | Static distance | Ratio | Peak wave bytes | Bytes per distance table |
| --- | ---: | ---: | ---: | ---: | ---: |
| ecc83-pp | 51,955 | 10,798 | 0.208 | 0 | 899,584 |
| complex_hierarchy | 821,867 | 480,860 | 0.585 | 3,916,800 | 5,222,400 |
| pic_programmer | 2,775,958 | 1,824,786 | 0.657 | 7,646,124 | 10,194,832 |
| StickHub | 4,314,302 | 1,017,049 | 0.236 | 0 | 2,133,440 |
| complex_hierarchy-rules (synthetic) | 881,361 | 655,262 | 0.743 | 11,750,400 | 5,222,400 |
| grid50 (synthetic) | 1,103,530 | 662,016 | 0.600 | 8,088,300 | 10,784,400 |
| grid40 (synthetic) | 1,741,175 | 1,078,279 | 0.619 | 12,606,300 | 16,808,400 |

[results.json](results.json) records the input hashes, arguments, session hashes, routed
counts, fine A* counts, whole-run expansions, table counts and payloads. Each arm routed
all connections except on StickHub, where each routed 222/226. KiCad 10.0.9 found zero
new DRC errors after importing the default and distance sessions on all four demos and
the synthetic rules variant. The occupancy sessions have the same SHA-256 hashes as
the defaults. The tutorial grids are DSN-only. No run dropped a net in the router verifier.

## Reproduction

Use the Apple Clang 17 Release build or a build with the same floating-point settings.
The counts were collected on the M1 Max with four workers. Use the KiCad 10.0.9
Python module to export the stripped demo boards with the benchmark harness. These
runs reuse its DSNs and project rule arguments. The rules variant is a synthetic
class-clearance and width stress case. The two synthetic grids use the checked-in
two-layer bus tutorial at 50 and 40 micrometres, each with two negotiation passes.
For each input, use the options recorded for it and run once per arm, with the
same DSN and session name. Save the session bytes before the next arm.

```sh
hyperroute --input "$dsn" --output "$ses" --report "$report" --threads 4 "${options[@]}" "${arm[@]}"
```

The baseline uses the normal heuristic selection, including its existing backward
search triggers. For each report, sum `expansions` over phases named `negotiate N`.
The gate is twice the distance sum at most the baseline sum. Subtract
`coarse_expansions` for the separate fine A* count. No reverse table construction
is charged as a forward expansion. Distance guidance can change the path, subsequent
conflicts, the number of passes and the downstream repair budget.

## What the tables count

* `--wave-occupancy-bound` builds one shared table per padded class on the frozen
  maps before dispatch. Each layer cell holds a four-byte static blocker and a
  two-byte occupancy maximum with the rim clearance check applied. Single-cell
  classes already read these answers from the existing maps, so two demos need
  zero additional bytes. Positive answers for a stamped net go through the CPU's
  own-copper correction. Peak bytes are the largest simultaneous wave payload.
* `--static-distance-bound` runs reverse Dijkstra to all current goal cells, over
  all layers of the grid. It uses the directed static legality tests, layer and
  direction prices and legal via costs. A cell has no arrival direction or via
  history. Dropping bend penalties, path-dependent exclusions, congestion and
  history gives a lower bound on routed cost. The search checks every returned
  path suffix. The small-board test also compares every cell with forward search
  at zero heuristic weight, with and without a custom clearance rule.
* A distance table holds eight bytes per layer cell. Each live search owns one
  table and releases it on return. Retries rebuild the table for the current
  goals. Cumulative payload counts all builds, including retries. For example,
  pic_programmer built 844 tables of 10,194,832 bytes each. These figures
  exclude queue scratch, lookup metadata and allocator overhead.

## StudyPC gate still pending

Measure the **1.15× occupancy threshold on StudyPC** with the exclusive
[M2 PC timing protocol](../../../docs/BENCHMARKS.md#pc-timing-protocol) on the large
boards. Use ordinary pages, the power and sleep guard, a discarded warm-up and
at least three interleaved rounds. Require identical sessions. Compare the sum
of baseline negotiation seconds with the sum of `table_bounds.seconds_excluding_wave_build`
in the occupancy-only run. The latter subtracts serial table construction from
each pass. The report also gives `wave_build_seconds`. Distance builds run inside
worker searches. Their summed `distance_worker_seconds` can overlap and must
never be subtracted from elapsed time. No Mac timing enters this record.
