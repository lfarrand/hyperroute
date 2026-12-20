# Item 176. Public part data, 19 December 2026

Windows, KiCad 10.0.9 (CLI and pcbnew), base `45cd6f56`. The inputs were the
eight installed demos and the 21 unchanged KRT boards. No router or solver ran.

## Count before lookup

The [census](census.csv) has one row for each board. A key combines the part
number, manufacturer, value, footprint and package hint. Counts are per board.
The native reader merges repeated references. It does not infer a manufacturer
number from a value. A sheet is an HTTP or HTTPS link. Neither means no number
and no link. A populated field can contain a generic description or an error.

| Suite | Footprints | Keys | Missing number | Sheet | Neither | Initial cache hits | Checked hits | Thermal references |
| --- | ---: | ---: | ---: | ---: | ---: | ---: | ---: | ---: |
| Demos | 728 | 258 | 230 | 0 | 230 | 0 | 11 | 8 |
| KRT | 1198 | 449 | 361 | 10 | 360 | 0 | 7 | 26 |
| Total | 1926 | 707 | 591 | 10 | 590 | 0 | 18 | 34 |

All 29 initial caches were empty. The last two columns of the CSV show the
result with [checked.json](checked.json). A match needs the full key and a
positive record. A thermal reference has a temperature limit, thermal resistance
to ambient or positive power in the placement inputs. Electrical data alone
does not qualify. Only StickHub and the mixer had manufacturer numbers among
the demos. The other six demo caches remain empty. A miss is not a negative
provider answer.

## Terms checked before lookup

- [PCB Parts terms](https://pcbparts.dev/terms.html) allow free personal and
  commercial design use without an account. Do not crawl the service or bypass
  limits. Third parties retain their rights. The [API guide](https://pcbparts.dev/llms.txt)
  permits up to 50 identifiers per JLC batch. Mouser and DigiKey have shared
  daily quotas and limits of 25 and 100 requests per minute respectively.
  The usual address limit is 300 combined lookups per UTC day. Stop on quota errors.
- [Zenode terms](https://zenode.ai/legal/terms) permit internal use and limited
  integration. They prohibit bulk extraction and standalone redistribution.
  Storage beyond 24 hours needs written permission. Positive records here do
  not expire. Do not use Zenode for this cache without that permission.
  [REST](https://platform.zenode.ai/docs/rate-limits) needs a key and normally
  allows 60 requests per 60 seconds per key, plus a monthly cap.
  [Matching is free](https://platform.zenode.ai/docs/api/concepts/billing).
  Full records and AI tokens consume paid allowances.

## Calls and selection

The public PCB Parts MCP snapshot was dated 2026-12-19 12:03:16 UTC. One
`jlc_get_parts` call sent 16 public demo part numbers. It returned nine found,
one gone, six absent and no errors. Four `jlc_get_part` calls checked the JST,
Murata, Diodes and TI candidates below. Total cost for these five calls was
zero. There were no Zenode, Mouser or DigiKey requests. Manufacturer research
used public pages through Parallel. No board, reference list or credential
went to a part service. No catalogue response or data sheet is redistributed.

- StickHub uses `0402WGF1003TCE` for one resistor key and four capacitor keys.
  Do not propagate a rating by number alone. Two mixer descriptions say
  `GENERIC`. Neither is a manufacturer number.
- Two makers supply `TL072CD`. The mixer specifies TI. Use the D package
  column for the dual amplifier. For TPS731, omit thermal resistances because
  the board does not identify the silicon revision.
- The [cache](checked.json) contains selected manufacturer facts. It is not
  a complete bill of materials. Each entry gives the URL, document or section,
  package, conditions, units and rating type. The manufacturer did not review
  this cache. Do not use an absolute maximum as a design target.

## Manual check of 50 values

I compared the transcribed fields with the manufacturer tables. There were
50 distinct part-number and field pairs, zero numerical discrepancies and
zero typical values used as maxima. Seven JST keys share one rating. The 56
stored fields therefore give 50 checks. The values below are a transcription
check. They do not measure extraction accuracy on independent provider results.

Supply ranges in V count as two fields. Temperatures are upper limits in °C.
TA means ambient and TJ means junction. Thermal triplets in °C/W are junction
to ambient, case top and board, in that order. They are nominal package data.
They do not measure the thermal resistance of these boards.

| Part and source | Package and conditions | Values checked | Count |
| --- | --- | --- | ---: |
| [SM04B-SRSS-TB(LF)(SN)](https://www.jst-mfg.com/product/pdf/eng/eSH.pdf) | SH side entry, 4 contacts, AWG 28 | 1 A AC/DC | 1 |
| [GRM188R61A226ME15D](https://pim.murata.com/en-us/pim/details?partNum=GRM188R61A226ME15D) | 0603, X5R, 10 V, ±20% | nominal 22 µF | 1 |
| [D5V0H1B2LP-7B](https://www.diodes.com/datasheet/download/D5V0H1B2LP.pdf) | X1-DFN1006-2, operating | TJ 150 | 1 |
| [XR22417CV48TR-F](https://www.maxlinear.com/ds/xr22417.pdf) | LQFP-48, VCC5 | 4.4 to 5.5, TA 70, absolute TJ 125 | 4 |
| [TL072CD](https://www.ti.com/lit/ds/symlink/tl072.pdf) | D, SOIC-8, C grade | TA 70, 147.8 / 88.2 / 91.4 | 4 |
| [INA233AIDGSR](https://www.ti.com/lit/ds/symlink/ina233.pdf) | DGS, VSSOP-10, VS | 2.7 to 5.5, TA 125, absolute TJ 150, 171.4 / 42.9 / 91.8 | 7 |
| [TPD3S014DBVR](https://www.ti.com/document-viewer/TPD3S014/datasheet/specifications) | DBV, SOT-23-6, IN | 4.5 to 5.5, operating TJ 125, 185.8 / 124.7 / 32 | 6 |
| [TPS73101DBVR](https://www.ti.com/lit/ds/symlink/tps731.pdf) | DBV, SOT-23-5, allow for dropout | 1.7 to 5.5, operating TJ 125, 150 mA output | 4 |
| [SN74LVC1T45DCKR](https://www.ti.com/lit/ds/symlink/sn74lvc1t45.pdf) | DCK, SC70-6 | TA 85, absolute TJ 150, 210.9 / 139.2 / 72 | 5 |
| [SN74LVC74ADBR](https://www.ti.com/lit/ds/symlink/sn74lvc74a.pdf) | DB, SSOP-14 | TA 125, 140.4 / 59.2 / 54.6 | 4 |
| [DS90LV032ATMTCX/NOPB](https://www.ti.com/lit/ds/symlink/ds90lv032a.pdf) | PW, TSSOP-16, VCC | 3 to 3.6, TA 85, absolute TJ 150, 110 / 47 / 55 | 7 |
| [TLV75533PDRVR](https://www.ti.com/lit/ds/symlink/tlv755p.pdf) | DRV, WSON-6, JEDEC, allow for dropout | family 1.45 to 5.5, operating TJ 125, 100.2 / 108.5 / 64.3 | 6 |

The [reference file](audit.json) records the second reading in cache units.
The audit uses zero tolerance for these transcribed numbers. Run
`python tools/part_data_fetch.py --cache bench/part-data/2026-12-19/checked.json --audit bench/part-data/2026-12-19/audit.json --json`
from the source root. The unit test also checks that the sample covers 50
different fields by part number.

## Offline replay

Set `$build` to the external build directory. Build `hyperroute` and link [census.cpp](census.cpp) with the same C++20
compiler and `kr_core`. Set `$boards` and `$board` as specified below.
On Windows, run these commands from the source root.

```powershell
$evidence = "bench/part-data/2026-12-19"
g++ -std=c++20 -ffp-contract=off -Iinclude "-I$build/generated" "$evidence/census.cpp" "$build/libkr_core.a" -lws2_32 -o "$build/census.exe"
& "$build/census.exe" "$evidence/checked.json" @boards
& "$build/hyperroute.exe" --input $board --part-data "$evidence/checked.json" --report "$build/first.json"
```

Use the eight paths from `tools/bench.py` in DEMOS order, then the KRT
board paths in lexical order. Pass them as the array `$boards`. Set `$board`
to each path in turn. Use a fresh output directory. Save the report's
`cache` object as UTF-8 JSON. Repeat the last command with that file as
the cache and a different report path. Compare the two reports byte for byte.
All 29 matched. Neither pass made a provider call. The native census also
gave identical output twice. It uses the same thermal input function as the
placement loop, without inference, overrides, routing or a placement solve.

## Python interface check, 20 December 2026

I compared the installed PCB Parts tool definitions with the
[public API guide](https://pcbparts.dev/llms.txt). The endpoint is
`https://pcbparts.dev/mcp`. The old client used `search_jlcpcb_parts` and
expected one `part`. The installed tools do not include that name.

The client now sends only the manufacturer part number to `jlc_get_part`.
It checks the number against `model` in the `results` list. It uses the
manufacturer and package from the board to select one exact match.
It rejects a packing variant or a choice between two remaining matches.
A missing part in the snapshot does not prove that the part is unavailable.
Only the DigiKey option permits a second request with `digikey_get_part`.
The client uses the [MCP transport](https://modelcontextprotocol.io/specification/2025-03-26/basic/transports)
for JSON replies and event streams.

A live check against `https://pcbparts.dev/mcp` (server `pcbparts 0.11.2`,
snapshot `2026-12-19T12:03:16Z`) sent seven public identifiers with zero cost
and zero DigiKey or Zenode calls. It confirmed the `text/event-stream` replies
and found two parser gaps. First, inductors use the category
`Inductors, Coils, Chokes` instead of `Inductors`. Second, board keys store
values such as `300R`, `10UF` and `22UF 10V`, while the catalogue returns
`300Ω`, `10uF` and `22uF`. The parser now accepts both inductor category names
and compares normalized passive values, while still rejecting unit conflicts
such as `0.1UF` against `100kΩ`. It also uses decimal exponents so `10uF` and
`3.3uH` store exact float values.

In that live check, the client cached nominal values for `0201WMF3000TEE`
(`300 ohm`), `CL05A106MQ5NUNC` (`1e-5 F`), `AOTA-B201610S3R3-101-T`
(`3.3e-6 H`) and `GRM188R61A226ME15D` (`2.2e-5 F`). It rejected the mislabeled
capacitor key `0402WGF1003TCE` (`0.1UF`), the amplifier `TL072CD` (no
qualified limits in the catalogue), and a missing part
(`unknown_outside_snapshot`). The client records only nominal passive values
from the catalogue. The citation gives the tool, catalogue number,
manufacturer, part number, package if available, and source field. This
citation identifies a catalogue entry. It does not identify a manufacturer
data sheet. The client does not infer limits from catalogue fields. The
offline tests replay these recorded response shapes and verify that a PCB
Parts error alone makes no change to the cache.

## Open evidence

The live Python check verified the PCB Parts wire format and nominal passive
parsing on seven public identifiers. However, `pcbparts.dev` supplies
catalogue entries without manufacturer-qualified thermal or maximum limits,
and Zenode prohibits storage beyond 24 hours without written permission. The
50 audited multi-type ratings in [checked.json](checked.json) came from manual
manufacturer data sheet checks, not from an automated live client run. Keep
item 176 in progress until an automated data sheet source (Zenode with
written retention permission or item 157's local PDF reader) passes the
independent 50-field audit across part types.
