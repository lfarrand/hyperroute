# Item 97. Geometry and test checks

I compared [f722457f](https://github.com/lfarrand/hyperroute/commit/f722457f4d274dc8c638fa7368cc831e1ce7109c)
with the [Glasgow records](../2026-12-17_glasgow-transition/results.json) on `main` at `b8630592`.
The default runs finished on 17 December 2026. The last checks finished on 18 December.

| Suite | KiCad connections | Complete boards | Vias | Expansions | New DRC errors |
| --- | ---: | ---: | ---: | ---: | ---: |
| [Demos](../../history/pc/0029_2026-12-17_pr-279-geometry-checks-on-windows_f722457.json) | 2,805/2,835 | 5/8 | 1,465 | 1,305,287,321 | 0 |
| [KRT](../../history/krt-boards/0022_2026-12-17_pr-279-geometry-checks-on-krt-boards_f722457.json) | 3,940/4,688 | 10/21 | 1,724 | 3,803,829,680 | 0 |

All 29 [session hashes](results.json) matched. The comparison also checked each DSN body,
KiCad score, router count, open net count, expansion count, search count, via count and track count.
The 977 existing violations were unchanged in total. No board gained a violation or a class width error.
The existing regression limits still apply.

## Reproduce the comparison

The [run details](run.json) give the compiler, binary digest, power settings and the seven other router versions. None of those versions changed
since the last check. The PC was in use. These runs support functional comparisons only.
The CLI and Python module both reported KiCad 10.0.9 before each group.
I used ordinary pages, the default 32 threads, stripped pours and a 3,600 s process cap.
The same board order and project rules apply to the saved [demo](demos.json.gz) and
[KRT](krt.json.gz) inputs to the history tool. Only local directory prefixes have been replaced.

From the repository root with the Release binary on the path, run each suite in turn.

```sh
python tools/bench.py --router hyperroute --demos --route-timeout 3600 --out demo-output --json demos.json
python tools/ci_regression.py --baselines full demos.json
python tools/bench.py --router hyperroute --boards bench/corpus/krt --route-timeout 3600 --out krt-output --json krt.json
```

## Checks

The [gate results](gates.json) include the five small demos, three synthetic rule cases and the
separate ColdFire planner check. The planner connected 534 of 534. All nine determinism checks
matched at 32, 32 and one thread. Moving Q1 on `pic_programmer` opened three connections.
Moving C105 on ColdFire opened two. Both moves finished with zero opens, no new DRC violations
and no changes to untouched nets.

The separate StickHub refill check remained partial. KiCad counted 100 of 128 connections and
the router counted 102 of 113. No previously connected GND pad pair was lost. This check kept
pours and is outside the default suites.

MSVC Release passed 995 offline C++ cases, both live via cases and the separate Glasgow import test.
The 51 Python groups ran 1,103 tests. I repeated the 18 skipped IPC tests with the IPC dependency
and the six POSIX tests on Ubuntu. The plugin check excluded editor registration during import
and restored it before the board calls.

[Changed-line coverage](coverage.json) compares `f722457f` with `b8630592`. GCC 16.2 with
gcov exercised all 228 changed executable C++ lines, including all 63 in the library.
Coverage.py exercised all 44 changed executable Python lines. The C++ selection included geometry,
class clearance and live view tests. The Python selection covered plan validation, template paths
with spaces and process timeouts.
