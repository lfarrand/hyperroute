# Original board rules and disclosed fab tiers (item 173)

The [PR #263 screen](../2026-12-16_open-connection-ledger/README.md) used the
11 incomplete KRT boards. Six failed the original KiCad checks in each arm.

| Tier | Clearance | Track width | Solder-mask bridge | Total new errors |
|---|---:|---:|---:|---:|
| standard | 1,450 | 1,194 | 34 | 2,678 |
| advanced | 1,783 | 1,194 | 43 | 3,020 |

Those errors count even when the affected net appears in the disclosure.
The strict baseline is the stripped board with its original project and
custom rules. Compare findings after importing the session into a copy.
Use the dimensions on the **selected** nets only. A candidate in a discarded
pass does not explain a change on the board. A missing report, an interrupted
check or an unexplained error cannot establish a clean result.

The original HDI screen stopped after six boards. This table excludes that
partial run.
