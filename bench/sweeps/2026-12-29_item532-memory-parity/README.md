# Item 532. Memory and routing checks

The reference is `2aabd609fec1310cdcc5c96ef9829025c93110ea`.
The candidate is `c155854c34c59c869fbedbdb209c8b85b8088bc9`.
The reference already allocated class answers on demand and limited the number
of static buckets by item count. This comparison includes the change to the
shared index, the release of unused space when an index is rebuilt and the
allocation of cleanup buckets on demand.

## Synthetic boards

The two versions wrote the same session bytes at each thread setting.
The three settings also gave the same bytes and expansion count within each version.
The table gives one result per board. The router limits the worker count to the
number of nets it can route.

| Board | Threads requested | Workers used | Connections | Expansions | Session SHA-256 |
| --- | --- | --- | ---: | ---: | --- |
| Twelve width overrides | 1, 4, 16 | 1, 4, 16 | 16/16 | 1,008 | `d7d445da19fbcbcc5790c31716e41bb79b652673ad66a211866ce385c6cccd71` |
| Three pads and a remote track | 1, 4, 16 | 1, 1, 1 | 1/1 | 113 | `3b0d51435e98e4a7c252ab02783212123e9f7cc51beb557124e2dbdd62a68518` |

The first fixture has 1,205 by 605 cells on each of two layers. The page
allocator reported these byte counts at all three thread settings.

| Allocation | Reference bytes | Candidate bytes |
| --- | ---: | ---: |
| Shared edge index | 5,832,200 | 364,520 |
| Edge directories | 71,712 | 71,712 |
| Edge answers | 61,440 | 61,440 |
| Disk directories | 68,352 | 68,352 |
| Disk answers | 225,280 | 225,280 |
| Total | 6,258,984 | 791,304 |

These counts cover the five named arrays. They exclude allocation overhead,
worker scratch and other router memory. The fixture requests large pages to
enable the allocation report. The test limit for the five arrays is 1 MiB.

The second fixture has 11 static items. After a rebuild from 4,096 items the
index had 64 buckets. Its arrays used 656 bytes before the first query and
708 bytes with query scratch. The limit is 2 KiB. A separate test of the
cleanup grid spans 25.003 m in both directions. The empty directory used
76,448 bytes. A query of the whole area allocated no lists. Three insertions
across a page boundary brought storage to 94,896 bytes. The limit is 160 KiB.

Run `build-gcc/tests/kr_tests '[item532]' -s` for the allocation checks.
For the comparison, use the same two board definitions from
`tests/test_class_tests.cpp` with both libraries. Set `large_pages` to true
for the allocation report. Write each full session with `write_ses` using
`c` and `c.dsn` as the session and board names. Include the fixed wire.

## Default routes

On 29 December 2026 all 8 KiCad demos and all 21 KRT boards gave identical
session bytes and expansion counts. Each version routed 6,841 of 7,635
connections and made 5,007,410,822 expansions. The router returned 0 for
15 boards and 2 for the 14 boards with open connections. No run stopped early.
The router verifier reported no violations.

KiCad 10.0.9 found zero new DRC violations on each board. It reported 977
errors in the stripped inputs and 977 after import. The check compared each
error by type and item identity, including repeated errors.
[parity.csv](parity.csv) gives the source and DSN hashes, project rules,
worker counts, session hashes, expansions and DRC counts for each board.
A single column gives each value that the two versions shared for the exit
code, worker count and connection counts.

## Repeat the comparison

Use GCC 15.2.0 on Linux with a Release build, `-O3 -Werror` and the project's
`-ffp-contract=off`. Use KiCad 10.0.9 for both `pcbnew` and `kicad-cli`.
The Ubuntu package reported `10.0.9-10.0.9~ubuntu26.04.1` in the DSN.

1. List the boards with `bench.demo_boards()` and
   `bench.corpus_boards("bench/corpus/krt")` from the Python tools.
2. Call `kicad_roundtrip.prepare` once per board with the absolute source path
   and the relative directory `build-gcc/parity/<board>`. Use the file stem
   for `<board>`. The DSN includes its path. Keep the project files and check
   them with `same_project_rules`.
3. Use that DSN for both programs. Pass `--input`, `--output`, `--report` and
   the options from `project_rules` for the source board. Keep the board stem
   for each session name. Use separate output directories and the default
   thread and page settings.
4. Compare the full session bytes directly. Read the JSON reports and check
   the expansion and connection counts, worker counts and stop flags.
5. Use `import_ses` on the stripped board with the candidate session. Check
   the project rules again. Run `drc` on the stripped and imported boards
   without zone refill. Use `new_violations` to compare their signatures.

These are functional checks on shared hardware. The exclusive StudyPC M2
comparison of time and memory on a large board with width overrides and all
29 benchmark boards remains open.
