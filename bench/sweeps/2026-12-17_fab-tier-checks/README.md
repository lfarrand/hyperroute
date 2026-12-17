# Original board rules and disclosed fab tiers (item 173)

The [PR #263 screen](../2026-12-16_open-connection-ledger/README.md) used the
11 incomplete KRT boards. Six failed the original KiCad checks in each arm.

| Tier | Clearance | Track width | Solder-mask bridge | Total new errors |
|---|---:|---:|---:|---:|
| standard | 1,450 | 1,194 | 34 | 2,678 |
| advanced | 1,783 | 1,194 | 43 | 3,020 |

Those errors count even when the affected net appears in the disclosure.
The strict baseline is the stripped board with its original project and
custom rules. Compare the errors after the session import into a copy.
Use the dimensions on the **selected** nets only. A candidate in a discarded
pass does not explain a change on the board. A missing report, an interrupted
check or an unexplained error cannot establish a clean result.

The original HDI screen stopped after six boards. This table excludes that
partial run.

## Additional checks on 17 December 2026

The [results](checks.json) now include 113 of 116 checks. The
[error list](findings.jsonl) gives the KiCad description and the affected nets
for each new error. Each row keeps the KiCad signature. Some reports stop at
199 track width errors or 499 clearance errors. The counts apply to the errors
that KiCad reported.

The strict run gave 15 complete boards and 14 incomplete boards. KiCad found
no new errors on the 29 boards. On `video`, the standard tier connected
1,458 of 1,458 connections. KiCad found 199 track width errors and 51 clearance
errors on that result.

Three standard results and four advanced results failed the separate class
width check on the `fb_t2q_*` boards. KiCad gave no new DRC errors on those
seven results. The project gate rejects them.

| Tier | Boards | Complete and clean | Incomplete | Failed | New KiCad errors |
|---|---:|---:|---:|---:|---:|
| Strict | 29 | 15 | 14 | 0 | 0 |
| Standard | 29 | 15 | 2 | 12 | 3,002 |
| Advanced | 29 | 15 | 1 | 13 | 3,348 |
| HDI | 26 | 15 | 2 | 9 | 2,800 |

The table excludes the HDI results for `ulx3s`, `haasoscope_pro_max_test` and
`video`. A failure takes priority over an incomplete route.
The 15 complete boards gave identical session bytes under all four settings.

The retained [PR #263 files](../2026-12-16_open-connection-ledger/README.md#replay)
supply the strict sessions and the first 28 tier results. I used the same
Release executable for the additional runs on incomplete boards.
I used KiCad 10.0.9 on Lee's PC with ordinary pages and the default worker count.
The PC was in use. These results give no speed comparison.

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
The benchmark kept the session after exit 3. It found 346 new KiCad errors.
The first HDI run gave 349. The two runs gave the same session SHA-256,
94,005,579 expansions and 14 selected nets.

The two imports gave the same 613 track and via records by net, type, layer,
width, endpoints and drill diameter. KiCad gave different error lists.
The first report contains 90 clearance errors and 60 solder mask bridges.
The repeat contains 85 clearance errors and 62 bridges. Both reports contain
199 track width errors. Both results fail.
