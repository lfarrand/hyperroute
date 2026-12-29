# Item 211, part 1. CPU explanation checks

29 December 2026. All 29 boards matched in four runs per board. The 14 incomplete
boards gave 794 pad explanations from 596 net tasks per run. The other 15 boards
had no open connections and no explanation tasks.

[results.json](results.json) gives one set of common values per board. Each row
lists the actual worker counts in run order. The router caps the worker count on
small boards. Seven complete boards used fewer than 16 workers with
`--threads 16`. All 14 incomplete boards used the full 16 workers.

## What ran

- The reference was `0f631677a` with one thread. That commit already includes the
  CPU pool from `065f29ca5`. The reference used the default batch size of 32.
- The candidate was `6a92c281d` with 1, 4 and 16 requested threads. It changes the
  tests only. We rebuilt the router and explanation pool translation units and
  linked them with the unchanged GCC 15.2 release objects from the reference.
- KiCad 10.0.9 on Linux exported the eight demos and 21 KRT boards once with
  `pcbnew` and `tools/kicad_roundtrip.py`. Each run used the same DSN bytes,
  project rule flags, ordinary pages and default routing options with
  `--explain-unrouted`. No deadline or expansion cap was set.
- Both hosts were in use. The reference ran on `ub-1`. The candidate ran on
  `ub-5` except for the 16-thread run of `haasoscope_pro_max_test`. The kernel
  on `ub-5` stopped that process during negotiation when memory ran out. We
  excluded that attempt and ran the same binary and inputs on `ub-1`.

## What matched

We compared the bytes before recording the SHA-256 values. Text starts at
`unrouted connections, explained:` on stderr and runs to the end of the stream.
With no open connections this is the empty string. JSON starts at
`"unrouted_details":` and ends just before `"connections_not_attempted":`.
This includes the reasons and all the explanation data in the original order
and formatting. Timers, watchdog messages and worker statistics outside these
sections vary between runs.

The full SES files, return codes, connection counts, pad counts, pool task
counts and expansion counts also matched. The record gives total expansions
and the expansions in the explain phase separately. We did not import the
sessions into KiCad or run DRC for this comparison.

## Worker isolation

Each worker uses its own `Ctx` for terminal, target, via and own-copper marks.
It writes to one net's job. The routing thread commits the search tables after
the pool returns. It then processes witnesses in net and pad order. Only that
thread changes the copper maps for reverse checks and scoped searches.
The serial path still handles deadlines, expansion limits and surface routing.

The Catch2 tests use a strictly serial reference with `batch_size = 1`. They
check two nets with one blocker and 17 nets with two open pads each, including
a final batch of one net. The tests compare the explanation text, JSON and
session bytes at 1, 4 and 16 threads. Clang 21 ThreadSanitizer reported no
races in the five pool tests (539 assertions).

## Open work

StudyPC timing needs an exclusive slot. This record makes no speed claim.
Large-board qualification and part 2, GPU batching, remain open.
