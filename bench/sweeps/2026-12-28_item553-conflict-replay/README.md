# Item 553. Conflict replay, 2026-12-28

All 29 benchmark boards and the dense 12-layer case gave byte-identical sessions
and equal expansion counts with capture off and on. The offline reader reproduced
each complete pass. It identified each incomplete pass and reported no comparison
across a gap. KiCad found zero new DRC violations on the 29 boards.

| Cases | Passes | Complete | Truncated | Peak RSS off (KiB) | Peak RSS on (KiB) | Largest record (bytes) |
| --- | ---: | ---: | ---: | ---: | ---: | ---: |
| 8 demos and 21 KRT boards | 303 | 196 | 107 | 5,523,444 | 5,525,632 | 1,732,334 |
| Dense 12-layer fixture | 20 | 9 | 11 | 196,460 | 197,224 | 1,532,652 |

The recorder reserved 1,671,426 bytes in each run with capture on. Its arrays
hold at most 65,536 cells in total and 4,096 passes. The CLI reads
`ConflictReplay::storage_bytes()` after the last pass. Both arrays reserve their
full capacity before the first pass. The value includes the object and the two
digest strings. It excludes the output stream and the router. GNU time's
`%M` gives peak RSS for the entire process. The difference between two RSS
values includes changes in the router and allocator working sets.

Nine benchmark boards reached the cell limit. The largest benchmark record came from `video`. Its first pass used all available
cells. None of its 20 passes has a complete count. The highest RSS in each mode
came from `haasoscope_pro_max_test`. The board `qfn_underpad_coupling` had no
negotiation passes.

[The dense fixture](dense12.dsn) connects two 8 by 12 pad arrays in reverse order.
All 96 nets had conflicts in pass 1. The record has cells on all 12 layers.
The reader recovered nine full passes and 2,321 cells from pass 10. Passes
10 to 20 have unknown totals. Both runs routed 85 of 96 connections in
86,265,431 expansions. The CPU verifier found no violation. The synthetic DSN
has no KiCad project for a DRC check.

## Method

- Base commit `ec8eef28b48055fbd795a6c3ec07cb67cabd82e4` with the Item 553 changes.
  The 29 pairs ran on native WSL ext4 with GCC 13.3.0. The dense pair ran on
  `ub-1` with GCC 13.4.0. Both builds used Release, `-O3 -Werror -ffp-contract=off`.
  Both hosts were in use. Ordinary pages, eight threads, one pair per input.
  These are functional and memory checks. They give no speed comparison.
- The WSL binary had SHA-256 `e94cf1a8a44b8f33c9b09238ff25ac07afe9bf9bb0b3c62b93ad9bd624f2732f`.
  After this build, the CLI kept the validated output path for reuse, avoided
  a shadowed variable and listed the record in the completed outputs on failure.
  The routing and capture code stayed the same. The dense run used the revised
  CLI on `ub-1` with SHA-256 `82b2c533e30fa1ae526fd8cc94919be2048a6ec629aaa3836b00eae50898422e`.
- The 29 pairs used the KiCad 10.0.9 DSN exports on `ub-1`. Each input matched
  the SHA-256 in its export manifest. The 21 KRT source boards matched this checkout.
  [The results](results.json) give the DSN hash, rule flags, rules hash and both
  session hashes. Each pair used the same DSN and session file names.
- Run `hyperroute --threads 8 --progress --input NAME.dsn --output NAME.ses --report off.route.json`
  with the row's `rule_options`. Keep the session bytes. Repeat with
  `--report on.route.json` and `--conflict-replay capture.json`. Compare all
  session bytes and the reports' expansion counts. Exit 2 means a partial route.
- Run `python3 tools/conflict_replay.py capture.json --board-sha256 BOARD --rules-sha256 RULES --json review.json`
  with the row's hashes. Check pass numbers against the progress stream. For each
  complete pass, compare the distinct net count with the router. Compare every
  cell, type, competitor count and change with the two source snapshots.
  Require unknown counts for incomplete passes and unknown changes across each gap.
- Import the identical session once per benchmark board. Use
  `tools/kicad_roundtrip.py` to compare the KiCad 10.0.9 DRC results before and
  after import with the original project rules and refill settings.

In the results, `pass_cells` gives the number of saved rows in pass order from
pass 1. The keys in `omissions` identify incomplete passes. A zero in
`pass_cells` for an incomplete pass means no stored rows. Only a complete
pass with zero cells proves that no conflict remains.
