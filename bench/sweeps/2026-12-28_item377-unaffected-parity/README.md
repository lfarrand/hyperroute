# Item 377. Output on boards without the three outline shapes

On 28 December 2026, all 232 pairs of files were byte-identical across the two commits.
The scan found 165 graphics on `Edge.Cuts` on the 8 KiCad demos and 21 KRT boards.

No rectangle had a `radius` field. No polygon contained an arc. There were no Bézier curves.
The scan included board graphics, footprint graphics and cutouts. A separate arc counts as a graphic.

| Output | Identical pairs |
| --- | ---: |
| Route session (SES) | 29/29 |
| Board from `--place all --place-only` | 29/29 |
| Placement JSON | 29/29 |
| Board audit JSON and HTML | 58/58 |
| Visual report HTML and JSON summary | 58/58 |
| SWIG-free DSN | 29/29 |

[parity.csv](parity.csv) gives one row per board and commit, parent first.
Each row gives the SHA-256 of the original board, the KiCad DSN and each of the eight outputs.
We compared the bytes directly. We did not change paths, timestamps or other bytes before the comparison.
The two KiCad exports also matched on all 29 boards.

## Scope and verdicts

| Use | Commit |
| --- | --- |
| Parent | `dcdaee337b8e3b334f3b63e53910e72016c430d3` |
| Item 377 | `46cb73cd0da58cfbabe6d4334c0936860bda6560` |
| Live tests only | `fe4ce790fdc35dd92f214d650bdd09d8368fbd4c` |

Both versions gave the same exit codes, counts and expansion totals on each board.
The router returned 0 on 15 boards and 2 on 14 boards with open connections.
Neither run stopped early, missed a pin or left a connection untried.
The router found zero connections to route on `qfn_underpad_coupling`.
The CSV gives router counts. We did not import the 29 sessions or run a new KiCad DRC on them.

The board audit used the original boards. It gave 6 `complete-clean`, 19 `incomplete` and 4 `drc-failed` verdicts per commit.
All visual reports returned 0. The placement command returned 0 on 18 boards.
The other 11 boards gave exit code 3 in both versions.

| Board | Placement result in both versions |
| --- | --- |
| `interf_u`, `video` | A pad of BUS1 was outside the outline. |
| `flat_hierarchy` | The courtyards of HOLE1 through HOLE6 extended outside the outline. |
| `StickHub` | The placer found no legal position for J8. |
| `rp2350_fpga_eensy_prePlane` | The placer left all 60 movable parts unplaced. |
| `esp_prog` | A part had no reference. |
| `glasgow_revC`, `orangecrab_ext_pll`, `ulx3s`, `watchy` | The references `REF**`, `G***`, `EMARD` and `TP4` occurred more than once, respectively. |
| `cap_chain` | C1 and C2 have the same UUID. Both versions returned the original board. |

On `cap_chain`, the placer JSON gives `ok=true` for the four parts.
A direct call to `run_place_only` in each version confirmed that the board writer rejected the move for C1.
The UUID identified C2. The CSV keeps both `place_json_ok` and the command exit code.

## How to repeat the comparison

**PC in use.** This check makes no speed claim. All runs used ordinary pages.
We used KiCad CLI 10.0.9 and Python 3.14.4 on `ub-1`.
Both `pcbnew.GetBuildVersion()` and the DSN header gave `10.0.9-10.0.9~ubuntu26.04.1`.

We built both source archives on `ub-1` with GCC 15.2.0.
That host ran all exports, placements and reports. It also ran 20 route pairs.

We copied the same executables to `ub-5` for seven route pairs.
WSL2 on the PC ran the other two pairs with GCC 13.3.0 on Ubuntu 24.04.
The CSV identifies each route host. Each pair used one host and one compiler version.

1. Extract each historical commit with `git archive` into a separate directory.
2. Build each program outside its source directory.

```sh
cmake -G Ninja -S "$src" -B "$build" -DCMAKE_BUILD_TYPE=Release -DKR_BUILD_TESTS=OFF
cmake --build "$build" --target hyperroute -j 12
```

3. Use the installed demos from `bench.demo_boards()` and the parent archive's `bench/corpus/krt` manifest.
4. Set `pcb` to the absolute path of the original board. Keep its project files beside it.
5. Export `PYTHONPATH` with the absolute path of `tools`. Use a separate output directory for each board and commit.
6. Run this scan and export for each board from the output directory.

```sh
KR_NO_SWIG=0 python3 - "$pcb" <<'PY'
from pathlib import Path
import sys
import pcbnew
import kicad_noswig as ns
import kicad_roundtrip as rt

def graphics(node):
    layer = node.find("layer")
    if node.head.startswith(("gr_", "fp_")) and layer and layer.atom(1) == "Edge.Cuts":
        yield node
    for child in node.items:
        if child.is_list:
            yield from graphics(child)

board = Path(sys.argv[1])
assert pcbnew.GetBuildVersion() == "10.0.9-10.0.9~ubuntu26.04.1"
root, = ns.parse_sexpr(board.read_text())
edges = list(graphics(root))
assert edges
for item in edges:
    if item.head.endswith("_rect"):
        assert item.find("radius") is None
    if item.head.endswith("_poly"):
        assert not any(pts.find("arc") for pts in item.find_all("pts"))
    assert not item.head.endswith("_curve")
_, dsn = rt.prepare(str(board), "inputs/" + board.stem)
print(len(edges), dsn, *rt.project_rules(str(board)))
PY
```

7. Check the DSN hash against `kicad_dsn_sha256`. Use the parent DSN for both routes.
8. Set `router` to the absolute executable path. Set `rules` to the CSV field `route_flags`.
9. Run these commands in Bash. Record all exit codes. Continue after codes 2 and 3.

```sh
name=$(basename "$pcb" .kicad_pcb)
read -ra flags <<< "$rules"
"$router" --input "inputs/$name/$name.dsn" --output "$name.ses" --report route.json "${flags[@]}" --threads 12
"$router" --pcb-in "$pcb" --place all --place-only --pcb-out placed.kicad_pcb --place-report place.json
"$router" --pcb-in "$pcb" --audit-board --audit-json audit.json --report-html audit.html
python3 "$PYTHONPATH/visual_report.py" --pcb "$pcb" --out visual.html --json-summary visual.json
KR_NO_SWIG=1 python3 -c 'import sys, kicad_roundtrip as rt; rt.prepare(sys.argv[1], "noswig")' "$pcb"
sha256sum "$pcb" "inputs/$name/$name.dsn" "$name.ses" placed.kicad_pcb place.json \
    audit.json audit.html visual.html visual.json "noswig/$name.dsn"
```

10. Compare each pair with `cmp`. Check the SHA-256 values against the CSV.

The DSN header contains the relative output path. Keep the names `inputs/$name/$name.dsn` and `noswig/$name.dsn`.
The route log `route.json` supplies the counts and contains run times. It is outside the eight file comparisons.

## Live checks on the 28 December source

We used the third commit in the table on `ub-1` with KiCad 10.0.9 and Catch2 3.7.1.
The 15 cases in [test_outline_shapes.cpp](../../../tests/test_outline_shapes.cpp) passed all 38,255 assertions.
With the [CLI case](../../../tests/test_cli.cpp), all 16 cases passed all 38,279 assertions.
All 7 cases in [test_outline_shapes.py](../../../tests/python/test_outline_shapes.py) passed without a skip.
KiCad gave a `DeprecationWarning` for the SWIG interface.

The live tests compared the boundary and cutouts with the KiCad export.
KiCad found no open connection or copper edge clearance violation on the small route cases.

We linked only the two C++ test files with the tag `[outline_shapes]`.
We used the Catch2 source from a local copy.

Use a fresh archive of the third commit with its `docs/troubleshooting` directory.
Set `catch_src` to the absolute path of the Catch2 3.7.1 source.
Run these commands from the root of the archive with an absolute build path.

```sh
cmake -G Ninja -S . -B "$build" -DCMAKE_BUILD_TYPE=Release -DKR_BUILD_TESTS=ON \
    -DFETCHCONTENT_SOURCE_DIR_CATCH2="$catch_src"
obj=tests/CMakeFiles/kr_tests.dir
cmake --build "$build" -j 12 --target hyperroute Catch2WithMain \
    "$obj/test_outline_shapes.cpp.o" "$obj/test_cli.cpp.o"
(
    cd "$build" || exit 1
    c++ -O3 -DNDEBUG "$obj/test_outline_shapes.cpp.o" "$obj/test_cli.cpp.o" libkr_core.a \
        _deps/catch2-build/src/libCatch2Main.a _deps/catch2-build/src/libCatch2.a -o tests/outline_cli_tests
)
"$build/tests/outline_cli_tests" '[outline_shapes]'
KR_REQUIRE_LIVE=1 KR_ROUTER="$build/hyperroute" /usr/bin/python3 tests/python/test_outline_shapes.py -v
```
