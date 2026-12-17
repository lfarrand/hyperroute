# Original board rules and disclosed fab tiers (item 173)

The [PR #263 screen](../2026-12-16_open-connection-ledger/README.md) used the
11 incomplete KRT boards. Six failed the original KiCad checks in each arm.

| Tier | Clearance | Track width | Solder-mask bridge | New error entries |
|---|---:|---:|---:|---:|
| standard | 1,450 | 1,194 | 34 | 2,678 |
| advanced | 1,783 | 1,194 | 43 | 3,020 |

Each entry counts even when the affected net appears in the disclosure.
The strict baseline is the stripped board with its original project and
custom rules. Compare the errors after the session import into a copy.
Use the dimensions on the **selected** nets only. A candidate in a discarded
pass does not explain a change on the board. A missing report, an interrupted
check or an unexplained error cannot establish a clean result.

The original HDI screen stopped after six boards. This table excludes that
partial run.

## Additional checks on 17 December 2026

The [results](checks.json) cover 29 boards at four settings. The
[error list](findings.jsonl) gives the KiCad description and the affected nets
for each new error entry.

### How to read the counts

The counts include repeated KiCad entries. A signature contains the error
type and the sorted item UUIDs. The benchmark compares signatures only within
one board and one tier. Each baseline entry cancels one entry with the same
signature in the new report. The benchmark keeps every additional occurrence.

The reports contain 10,767 new entries with 9,710 distinct signatures.
KiCad repeated 243 clearance signatures. Those signatures account for
1,300 entries, of which 1,057 repeat an earlier entry.
Neither count gives the number of distinct physical defects.

KiCad limits its reports. Some reports stop at 199 track width entries or
499 clearance entries. The counts apply only to the entries that KiCad reported.
A repeated entry or a report limit cannot change a failure to a pass.

| Tier | New entries | Distinct signatures | Repeated entries | New entries on `video` | Distinct signatures on `video` |
|---|---:|---:|---:|---:|---:|
| Strict | 0 | 0 | 0 | 0 | 0 |
| Standard | 3,002 | 2,672 | 330 | 250 | 241 |
| Advanced | 3,348 | 2,992 | 356 | 264 | 262 |
| HDI | 4,417 | 4,046 | 371 | 266 | 257 |

### Results under the original rules

The strict run gave 15 complete boards and 14 incomplete boards. KiCad found
no new errors on the 29 boards. On `video`, the standard tier connected
1,458 of 1,458 connections. KiCad reported 199 track width entries and
51 clearance entries on that result.

Three standard results and four advanced results failed the separate class
width check on the `fb_t2q_*` boards. KiCad gave no new DRC errors on those
seven results. The project gate rejects them.

| Tier | Boards | Complete and clean | Incomplete | Failed | New KiCad error entries |
|---|---:|---:|---:|---:|---:|
| Strict | 29 | 15 | 14 | 0 | 0 |
| Standard | 29 | 15 | 2 | 12 | 3,002 |
| Advanced | 29 | 15 | 1 | 13 | 3,348 |
| HDI | 29 | 15 | 2 | 12 | 4,417 |

A failure takes priority over an incomplete route.
The 15 complete boards gave identical session bytes under all four settings.
No tier gave another complete board that passed the original rules.

The 116 checks gave 60 complete results, 19 incomplete results and 37 failures.
Every new KiCad entry involved at least one selected net.
The selected dimensions match 5,427 clearance entries and 5,150 track width entries.
The other 190 entries identify solder mask bridges. Each bridge breaks a rule.

On `video`, the advanced tier connected 1,456 of 1,458 connections.
KiCad reported 264 new entries. HDI connected 1,457 of 1,458 connections.
KiCad reported 67 clearance entries and 199 width entries. Each tier selected 24 nets.

The retained [PR #263 files](../2026-12-16_open-connection-ledger/README.md#replay)
supply the strict sessions and the first 28 tier results. I used the same
Release executable for the additional runs on incomplete boards.
I used KiCad 10.0.9 on Lee's PC with ordinary pages and the default worker count.
The PC was in use. These results give no speed comparison.

I used the PR #263 executable at `d59a3ce9449e472ba4c964393054fc19edf65c19`.
I checked its SHA-256 before and after the HDI run on `ulx3s`.
Both checks gave `a124f84cdc1f2f05e0b1dccc68297504675db61af1de6063f849e6d82c452122`.
Another worker ran the CTest case `python_power_planes` on `coldfire` in a
separate directory during this run. I discarded all times.

The HDI run on `ulx3s` used the same DSN data as the strict run.
It finished without a timeout after 9,990,622,689 expansions. It connected 752
of 827 connections. KiCad reported 401 clearance entries and 199 track width entries.
All 600 entries match dimensions on the 75 selected nets. The result fails.

The HDI run on `haasoscope_pro_max_test` connected 483 of 544 connections.
KiCad reported 499 clearance entries, 199 track width entries and 53 solder mask
bridges. Another worker ran a synthetic DRC check in a separate directory
during this run. I discarded all times. The source and session checks passed.
The result fails the original rules.

During the HDI search on `video`, another worker ran a visual report test
with KiCad DRC. That test used a separate temporary directory.
The router process used the verified PR #263 executable.
The DSN hash and the project files matched the original inputs.
KiCad checked `video` after the other test finished. I discarded all times.

I repeated [both DRC checks](video-repeat.json) on separate copies under the
exclusive lock at commit `b1b7e1ff`. The KiCad CLI and Python module both
reported 10.0.9. The input files kept their SHA-256 values. Each check gave
the same signatures and counts as the first check. The result still fails
with 266 new entries and one open connection.

The [replay script](replay.py) checks the source rule files and DSN data.
It checks each new KiCad error against the dimensions for the selected nets.
It uses the original DRC results for a complete board only if the new
session has the same SHA-256.

## CLI and KiCad controls

I checked the [controls](controls.json) separately with the Release build at
`63cf6085`. The SHA-256 of the executable was
`57eb7fe72c597748416779472817dbe17cae4f98dba18902d6fb54e58d8a4c56`.
Both `kicad-cli version` and `pcbnew.GetBuildVersion()` gave 10.0.9.
The Python module came from KiCad's Python 3.11.18 installation.

| Board | Option | CLI exit | Original KiCad DRC | Benchmark exit |
|---|---|---:|---|---:|
| ecc83-pp | `--strict-sizes` | 0 | passed | 0 |
| watchy | `--fab-tier hdi` | 3 | failed | 3 |

The internal check on `watchy` found 271 errors under the original rules and
zero under the disclosed rules. The CLI marked native DRC as unchecked.
The benchmark kept the session after exit 3. It found 346 new KiCad error entries.
The first HDI run gave 349. The two runs gave the same session SHA-256,
94,005,579 expansions and 14 selected nets.

The two imports gave the same 613 track and via records by net, type, layer,
width, endpoints and drill diameter. KiCad gave different error lists.
The first report contains 90 clearance entries and 60 solder mask bridges.
The repeat contains 85 clearance entries and 62 bridges. Both reports contain
199 track width entries. Both results fail.

## Local regression checks

The [gate results](gate.json) cover five demos and three synthetic boards
from `tools/rule_corpus.py`. I used the Release build at `74e8d1ea` with
AMD Clang 24.0.0git. The executable SHA-256 was
`06639e45ab807ebb45968daca8129df95b9f42c430ee409c8c873e3c8242dd71`.
Both the CLI and the Python module reported KiCad 10.0.9.

`tools/ci_regression.py` passed all eight cases. KiCad found no new errors.
`tools/determinism.py --project-rules` compared two runs with 32 threads
and one run with one thread. All three runs gave the same session bytes,
expansions and searches for each board. The benchmark sessions also matched
the recorded SHA-256 values.

## Replay

Run this command from the repository root to check the recorded results.
It needs neither KiCad nor the original work directories.

```powershell
python bench/sweeps/2026-12-17_fab-tier-checks/replay.py --verify
```

Use the [PR #263 procedure](../2026-12-16_open-connection-ledger/README.md#replay)
to prepare the strict runs and the original KRT tier groups.
Keep the original `out-demos`, `out-krt` and `krt-screen-fab-<tier>` directories together.
Set `$O` to their parent directory.
Set `$W` to a separate work directory.
Set `$R` to the item 173 executable.
Use PowerShell from the repository root.

```powershell
$KP = 'C:/Program Files/KiCad/10.0/bin/python.exe'
$E = 'bench/sweeps/2026-12-17_fab-tier-checks'
$D = 'C:/Program Files/KiCad/10.0/share/kicad/demos'
$K = 'bench/corpus/krt'
$common = @('--explain-unrouted', '--route-timeout', '3600')
python tools/hidden.py 'C:/Program Files/KiCad/10.0/bin/kicad-cli.exe' version
python tools/hidden.py $KP -c 'import pcbnew; print(pcbnew.GetBuildVersion())'
```

Check that both versions are 10.0.9.
Run one group at a time under the shared PC lock.
Use each of `standard`, `advanced` and `hdi` for `$tier`.
The first command checks the 15 complete boards.
The second command checks the three incomplete demos.

```powershell
python tools/hidden.py $KP "$E/replay.py" $O $W --tier $tier --router $R
$out = "$W/$tier-demos"
$boards = @("$D/stickhub/StickHub.kicad_pcb", "$D/interf_u/interf_u.kicad_pcb", "$D/video/video.kicad_pcb")
python tools/hidden.py $KP tools/bench.py --router "$O/build/hyperroute.exe" @common --out $out --json "$out/bench.json" @boards -- --fab-tier $tier
```

Run the same benchmark with these values for the five additional KRT boards.
For smaller groups, use a unique suffix after `hdi-` in the output path.

```powershell
$tier = 'hdi'
$out = "$W/hdi-krt"
$boards = 'watchy','rp2350_fpga_eensy_prePlane','orangecrab_ext_pll','ulx3s','haasoscope_pro_max_test' | ForEach-Object { "$K/$_.kicad_pcb" }
python tools/hidden.py $KP tools/bench.py --router "$O/build/hyperroute.exe" @common --out $out --json "$out/bench.json" @boards -- --fab-tier $tier
```

Use the item 173 executable for the two controls.
Keep both exit codes.

```powershell
$out = "$W/smoke-watchy"
python tools/hidden.py $KP tools/bench.py --router $R @common --out $out --json "$out/bench.json" "$K/watchy.kicad_pcb" -- --fab-tier hdi
$LASTEXITCODE | Set-Content "$out/bench.exit"
$out = "$W/smoke-ecc83-pp"
python tools/hidden.py $KP tools/bench.py --router $R @common --out $out --json "$out/bench.json" "$D/ecc83/ecc83-pp.kicad_pcb" -- --strict-sizes
$LASTEXITCODE | Set-Content "$out/bench.exit"
python "$E/replay.py" $O $W --dest "$W/results"
```
