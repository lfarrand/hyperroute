# Item 289. HyperRoute and Freerouting 2.6.0 on December 26, 2026

KiCad 10.0.9 found 848 complete and clean PCBench boards for HyperRoute and 614 for Freerouting.
Both routers passed 579 boards. HyperRoute alone passed 269. Freerouting alone passed 35. Neither passed 299.

The different timeout counts affect this comparison. On the 881 boards with two valid results, HyperRoute passed 768 and Freerouting passed 613.

| Set | Router | Boards | Complete | Clean | Complete and clean | Complete with zero errors | Timeouts |
| --- | --- | ---: | ---: | ---: | ---: | ---: | ---: |
| KiCad demos | HyperRoute | 8 | 5 | 8 | 5 | 4 | 0 |
| KiCad demos | Freerouting | 8 | 5 | 3 | 3 | 2 | 3 |
| KRT | HyperRoute | 21 | 9 | 21 | 9 | 5 | 0 |
| KRT | Freerouting | 21 | 10 | 8 | 7 | 5 | 10 |
| PCBench | HyperRoute | 1,182 | 902 | 1,053 | 848 | 331 | 45 |
| PCBench | Freerouting | 1,182 | 856 | 624 | 614 | 277 | 292 |

- The [development CSV](development.csv) and [PCBench CSV](pcbench.csv) give the counts and status for each board.
  `hr` means HyperRoute. `fr` means Freerouting. A clean board can have open connections.
- The [development JSON](development.json) and [PCBench JSON](pcbench.json) also give the input hashes, session hashes, and new errors by type.
  The PCBench file includes the source and license information for each design.

## Development boards

HyperRoute passed 14 of 29 boards. KiCad found no new errors on the 29 boards.
Freerouting passed 10 of 29 boards. It reached the limit on 13 boards.
Of the other 16, 15 were complete. Five complete boards had new errors.

| Board | New errors after Freerouting |
| --- | --- |
| `pic_programmer` | 20 track width, 6 clearance |
| `StickHub` | 8 track width, 5 solder mask bridge |
| `esp_prog` | 7 clearance, 5 track width, 4 copper edge clearance, 2 solder mask bridge, 1 short circuit |
| `flat_hierarchy` | 2 clearance, 2 short circuit |
| `tigard` | 8 track width |

Only Freerouting passed `interf_u`. HyperRoute left two connections open on this board.
Neither router had an eligible connection on `qfn_underpad_coupling`.
The score excludes 40 connections to pads outside the outline on `multichannel_mixer-unrouted`.

During one Freerouting import, KiCad reported four skipped session items. The parallel log does not identify the board.
The counts always use the result after import.

## PCBench exceptions

Each router had 1,174 attempts. The other eight entries are held-out designs.
Neither router ran on those designs. The pass totals use all 1,182 entries.

Each fraction below gives the number of boards with new DRC errors divided by the number of boards with a DRC result.
The last column includes all sessions that KiCad checked after a timeout.

| Router | Scored before the limit | Timeout with a DRC result | All sessions with a DRC result |
| --- | ---: | ---: | ---: |
| HyperRoute | 69/1,126 | 4/44 | 73/1,170 |
| Freerouting | 257/882 | 1/1 | 258/883 |

One HyperRoute timeout and 291 Freerouting timeouts had no DRC result.
The three HyperRoute input failures also had no DRC result.
A missing result does not mean zero errors.

The error lists reached the KiCad limit on seven HyperRoute rows and five Freerouting rows.
Treat the error counts on those rows as lower limits.

KiCad also gave warnings about malformed outlines and pads with zero dimensions.
The adapter kept these boards. The board `kitspace_Oak` had no eligible connection.

HyperRoute rejected three DSN files. Each local pad clearance referred to an unknown net.

| Board | Net |
| --- | --- |
| `navelino_navelino` | `Net-(M2-Pad1)` |
| `rvi_v2x_hardware_V2X` | `Net-(P7-Pad1)` |
| `sensorboard_DiffIR` | `Net-(W1-Pad1)` |

HyperRoute supplied a session for 44 of its 45 timeouts. Freerouting supplied one session in 292 timeouts.
The adapter kept the counts from these sessions. The timeout excludes each result from the complete and clean columns.
The adapter field `not_complete` checks connectivity alone. Each router had one timeout with no open connection.

Two entries duplicate other tasks. On the 1,180 unique entries, HyperRoute passed 846 and Freerouting passed 614.
The adapter also found three possible overlaps with development boards.
After removal of these three entries, the counts were 845 and 614 of 1,177.

## Input checks

The source board, project rules, and stripped board matched for each pair.
The DSN body hash excludes the first line because KiCad puts the export path there.
All 29 development pairs and 1,170 of 1,174 PCBench exports had identical DSN bodies.
The other four pairs used different pad stack names.

- `WordClock_v2.0_WordClock_v2`
- `ice40_stm32_fsmc_test_pcb_fsmc_ice40`
- `kitspace_Mixtape_Barebone`
- `kitspace_minisumo_v3`

For the check only, we replaced `[TB]` with `[A]` in these names and removed identical duplicate pad stack definitions.
The four bodies then matched byte for byte. The original hashes for both routers remain in the JSON file.
Neither router received an edited DSN.

## Board list and licenses

The [PCBench archive](https://github.com/PCBench/PCBench/tree/dec3be75cbdef74787625f9043c7391cd473bb64)
has 1,182 directories under `PCBs`. Each directory has one `processed.kicad_pcb` file.
The README gives 164 designs. The master file lists 1,194 designs. Twelve names in that file have no directory.

The record uses all 1,182 directories in name order. The adapter refuses the eight exact paths in the held-out set of item 134.
These rows stay in the totals. Other designs from the same source repository have their own paths.

The MIT license for PCBench does not establish the terms for each design.
The record gives the source and the license field from each design. For 624 designs, the field is empty or absent.
Some other fields give only a general license name or `NOASSERTION`. Check the original terms before use.

The record contains no board files. See also the [KRT licenses](../../corpus/krt/README.md).

The [Freerouting release notes](https://github.com/freerouting/freerouting/releases/tag/v2.6.0)
give 90.2% for 1,142 boards with planes. The older figure of 872 out of 1,157 uses version 2.5.0.
This test removes copper pours. The board list, rules for a pass, and limits differ.
Do not use this test to verify either percentage.

## Test conditions

- PC in use. AMD Ryzen 9 9950X3D2, 16 cores, 32 logical processors, Windows 11 Pro, Ubuntu 24.04.3 LTS in WSL.
  All Linux files were on ext4. Other work can affect the timeout counts. These results give no speed comparison.

- HyperRoute source `6bd19235e006f51c1bff3105d4d5e0fe771ade0e`. Release build with Clang 18.1.3, ordinary pages, CPU only.

- The release check on December 26, 2026 gave Freerouting 2.6.0 (GPL-3.0).
  The jar gives revision `aa7d6c0a0dc8b2e861fe20a501839ac5a6a79519`. OpenJDK 25.0.5.1 ran the jar without a GUI or analytics.

- KiCad CLI 10.0.9 and `pcbnew` 10.0.9-10.0.9~ubuntu24.04.1 made the checks.
  Each router had two threads per board. The JVM had two active processors and a maximum heap of 3 GiB.

- One attempt per eligible board and router. The limit was 600 s for each development board and 60 s for each PCBench board.
  Each limit includes process start. It excludes export, import, and DRC.
  The development batch had up to eight boards at a time. The PCBench batch had up to twelve.

The two routers ran in separate batches. Within each batch, several processes shared the CPU and memory.
This parallel run did not follow the one-router rule. Resource use can change which boards reach the time limit.

The counts describe this run only. They do not predict the results of a serial run or establish a speed difference.
Freerouting can give different results on a repeat.

| File | SHA-256 |
| --- | --- |
| HyperRoute | `0d9e2af910358aa5085229a81715bd5df4462bb83b722063c78a4d862d9db1c6` |
| Freerouting jar | `a2929fe37767a71d119f52ac99a1615a9aa2b0538742fa514ddafd72a7785729` |
| PCBench ZIP | `be3bf739597739fcef88729d4a6b329be4de039e5631f84a49800ed62b669d7b` |
| Master metadata | `8ef92caa3efbe7e70da58771ee498f8c782fc04abfc19a54572485396b751333` |
| External adapter | `9df55ac5f8b46f24842d8f78013afa101386a5e52e59090461a486133674a20e` |

## Rules and counts

The adapter of item 133 uses the setup and net classes from each legacy PCBench board to make a KiCad project.
The adapter uses the conversion of item 54. Each development board keeps its project rules.

The adapter removes the tracks, vias, and pours before export. Both routers get a DSN from the same board.
HyperRoute also reads the project limits through its command options. Freerouting gets the rules that the DSN can carry.
KiCad applies the same project rules to both results. The test uses no private data.

A complete board has at least one connection between pads on the board and no open connection after import.
The count excludes pads outside the outline. The CSV files give the number of excluded connections.
KiCad checks the stripped board and the result with `--severity-error`. The adapter compares error types and item identities, with multiplicity.

A clean board has no new error and no cut error list. KiCad can stop at 199 errors of one type.
A pass requires a complete, clean board. The stricter column requires a complete board with no error, even if the error was present before routing.

A timeout or a failed attempt earns no pass. A blank count means that there is no measurement.
The totals include duplicate boards. The PCBench JSON also gives the adapter totals without duplicates.

## Repeat the test in sequence

Run one router process at a time. The two threads belong to one process.
The commands use the same limits as the original test. They do not reproduce its parallel workload.

Use the adapter from commit `77ed5bcc` and the HyperRoute executable from `6bd19235` for the original inputs.

Use the KiCad Python interpreter. Set `HR` to the HyperRoute executable and `WORK` to a new directory outside the repository.
Check the version of the jar after the update. Use a separate scratch directory for each router.

```sh
kicad-cli version
python3 -c 'import pcbnew; print(pcbnew.GetBuildVersion())'
export KR_JAVA=/usr/lib/jvm/java-25-openjdk-amd64/bin/java
export JAVA_TOOL_OPTIONS="-XX:ActiveProcessorCount=2 -Xmx3g"
python3 tools/other_routers.py update "$WORK/routers" --only freerouting
FR="$WORK/routers/freerouting-2.6.0.jar"
python3 tools/external_bench.py pcbench --scratch "$WORK/hr" --router "$HR" --cap 60 --threads 2 --jobs 1
python3 tools/external_bench.py pcbench --scratch "$WORK/fr" --router "$FR" --cap 60 --threads 2 --jobs 1
```

The adapter writes `results.json` after the last row. Exit code 1 indicates one or more rows without a score.
Check the row count and each error. A partial file cannot supply the final counts.

Use this procedure for the development boards. Keep the same environment variables.
Run the command from the repository root on Linux.

```sh
export HR FR WORK
python3 - <<'PY'
import json
import os
import sys
from pathlib import Path

sys.path.insert(0, "tools")
import bench
import corpus
import kicad_roundtrip as rt

def run(board, entry, label, args):
    dest = Path(os.environ["WORK"]).resolve() / "development" / Path(board).stem / label
    dest.mkdir(parents=True)
    with corpus.bench_input(board, entry) as source:
        row = rt.run(str(Path(source).resolve()), str(dest), os.environ[label], args,
                     route_timeout=600, reader=rt.BoardReader(no_swig=False))
    (dest / "row.json").write_text(json.dumps(row))

_, krt = bench.corpus_boards("bench/corpus/krt")
boards = [(b, None) for b in bench.demo_boards()] + krt
assert len(boards) == 29
for label, args in [("HR", ["--threads", "2"]), ("FR", ["--router.max_threads=2"])]:
    for board, entry in boards:
        run(board, entry, label, args)
PY
```
