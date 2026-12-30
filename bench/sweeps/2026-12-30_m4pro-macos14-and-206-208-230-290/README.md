# macOS 14 decimal parsing and four CPU router checks

**Measured on Apple M4 Pro (`macos-arm64`) — deterministic counts, census tables, bounds, and KiCad 10.0.9 DRC only (no PC speed claim; exclusive StudyPC timing stays open for StudyPC).**

The [record](results.json) uses Merge Train 29 at
`ea3fdcd7a5bbe9025348bd0de59318fc67143e77`. No benchmark baseline or
production option changed. The router checks used the stock parser on macOS
27.3.1. The separate deployment experiment below used the portable parser.

## 137. Building for macOS 14

The new [header](../../../include/kr/portable_from_chars.hpp),
[implementation](../../../src/portable_from_chars.cpp) and
[Catch2 suite](../../../tests/test_portable_from_chars.cpp) are standalone.
Merge Train 30 needs the following integration steps.

1. Add `src/portable_from_chars.cpp` to `kr_worker_io`. Both the router and
   the independent AI workers consume the JSON reader. Add
   `tests/test_portable_from_chars.cpp` to `kr_tests`.
2. Include `kr/portable_from_chars.hpp` at the sites below. Change calls
   with a double destination to `kr::from_chars_double`. Keep the format
   argument, especially the three uses of `fixed`. No current call needs
   `kr::from_chars_float`.
3. At the five generic sites, dispatch double through the new function
   with `if constexpr` and leave integral instantiations on
   `std::from_chars`. For example, use this helper in those files.

```cpp
#include <type_traits>

template<class T>
static auto portable_numeric(const char* first, const char* last, T& value) {
    if constexpr (std::is_same_v<T, double>)
        return kr::from_chars_double(first, last, value);
    else
        return std::from_chars(first, last, value);
}
```

### Exact inventory at the base commit

Apple Clang's deployment diagnostics identified 41 production expressions
and one test expression. Repeated diagnostics for the same included header
count once. A separate source scan covered the optional GUI and archived
benchmark code. The destination at `src/gui_main.cpp:137` is `int&`.
The test at line 69 reads both double coordinates and integer triangle indices.

| File | Lines | Format or dispatch |
|---|---|---|
| `src/ai_prompt_refiner.cpp` | 187 | fixed |
| `src/board_search.cpp` | 144 | fixed |
| `src/cli.cpp` | 861 | general |
| `src/copper_overlap.cpp` | 169 | general |
| `src/cross_format.cpp` | 123 | explicit general |
| `src/eagle_reader.cpp` | 157 | generic, general |
| `src/easyeda_project_converter.cpp` | 83 | general |
| `src/easyeda_reader.cpp` | 89 | explicit general |
| `src/eco_reqif_governance.cpp` | 1031 | general |
| `src/ecxml_thermal_cfd.cpp` | 126 | generic, general |
| `src/enclosure_code_mode.cpp` | 246 | general |
| `src/external_spice_adapter.cpp` | 288 | generic, general |
| `src/gerber_reader.cpp` | 167 | general |
| `src/gerber_x3.cpp` | 32 | fixed |
| `src/gui_options.cpp` | 72 | general |
| `src/hr_format.cpp` | 288 | general |
| `src/ibis.cpp` | 53 | general |
| `src/insulation.cpp` | 291 | general |
| `src/insulation_surface.cpp` | 361 | general |
| `src/kicad_pcb.cpp` | 3247 | general |
| `src/native_pdf_datasheet.cpp` | 145 | generic, general |
| `src/operating_power.cpp` | 63 | explicit general |
| `src/part_data.cpp` | 822, 1101, 1138, 1156, 1186 | general |
| `src/part_heights.cpp` | 51 | general |
| `src/pdn_cavity.cpp` | 517 | general |
| `src/pdn_impedance.cpp` | 1160 | general |
| `src/physics_revision_diff.cpp` | 70 | general |
| `src/protection_audit.cpp` | 65 | general |
| `src/serdes_com.cpp` | 384 | general |
| `src/spice_sim.cpp` | 79 | general |
| `src/strict_json.hpp` | 318 | general |
| `src/supplier_dfm_loop.cpp` | 55 | general |
| `src/supplier_placement.cpp` | 59 | general |
| `src/switching_stress.cpp` | 82 | general |
| `src/test_program_gen.cpp` | 471 | general |
| `src/workbench_palette_drawer.cpp` | 208, 239 | general |
| `tests/test_enclosure_code_mode.cpp` | 69 | generic, general |

### Checks and limits

The scanner accepts a decimal prefix and ASCII infinity and NaN spellings.
A leading space or plus fails. In general format `0x1p2` consumes only
`0`, and `1e+` consumes only `1`. Failure preserves the destination.
NaNs use a quiet NaN with the parsed sign. Their payload bits are implementation
defined. The scanner retains up to 800 significant digits and one sticky
digit, enough to distinguish binary64 midpoints even at zero. It converts
through the C locale at the destination precision and restores the caller's
floating-point environment. Explicit hexadecimal format is unsupported.

The standalone CMake target linked local Catch2 3.7.1 with C++20,
`-DCMAKE_OSX_DEPLOYMENT_TARGET=14.0`, `-O3 -Wall -Wextra -Werror -ffp-contract=off`.
No warnings were emitted. The release binary's undefined symbols include
`strtod_l` and `strtof_l` and no floating-point `from_chars`.

| Check | Result |
|---|---|
| Apple Clang 21 release, minos 14.0 | 5 cases, 102,401 assertions passed |
| Homebrew LLVM 23.1.8, ASan and UBSan together, minos 14.0 | 5 cases, 102,401 assertions passed |
| LLVM source coverage, minos 14.0 | 120/120 executable lines in the implementation |
| Apple Clang 21, minos 26.0, with native comparison | 6 cases, 192,401 assertions passed |

The suite draws 24,000 binary patterns, including deliberately generated
subnormals. It also checks signed zero, exact halfway decimals, distant
nonzero tails, overflow, underflow, non-terminated views, malformed prefixes,
three rounding modes and the installed `de_DE.UTF-8` locale. The newer-target
build adds 30,000 native comparisons. For fixed format the oracle receives
only the prefix before `e` or `E`. On this SDK, the fixed parser returned
the pointer at `e` but reported overflow for the finite float prefix of
`-7636763831018152878.14555500784366180435e148!`. The tests check that
prefix independently. On errors only the native pointer and status are
used as the oracle. The tests require the portable output to stay unchanged.

A Clang virtual filesystem overlay with the above substitutions and a
deferred CMake source addition to `kr_worker_io` built `hyperroute`,
`hyperroute-ai`, `hyperroute-ai-worker` and `kr_easyeda_to_kicad` with
`KR_WERROR=ON`. All four showed `minos 14.0` in `otool -l`, with no
unresolved floating parser symbol. The 36 affected C++ translation
units also passed separate syntax checks with the overlay, deployment
target 14.0 and warnings as errors. The overlay and standalone builds were
outside the checkout. Run the integrated suite on an actual macOS 14 host,
Linux and Windows before shipping.

## Board method

KiCad's bundled Python reported `pcbnew.GetBuildVersion() == "10.0.9"`
and `kicad-cli version` reported the same release. After `git lfs pull`,
all 21 KRT boards began with `(kicad_pcb`. The eight demo paths come from
`bench.DEMOS` under the installed demos directory. The KRT paths come from
`bench.corpus_boards`. Each input has board and project hashes and separate
canonical DSN hashes for the stripped and retained-pour exports.

Use `kicad_roundtrip.prepare` with SWIG and `project_rules` once per input
variant. Each route uses the same basenames for the DSN and session.
Archive the session before the next route. Compare raw bytes, SHA-256 and
the report's expansion count. Exit 2 means the router left opens. The
`workers` field reports the actual pool size, which may be smaller than the
thread request. No run reported here used a time limit.

For the stripped four-thread default, baseline, distance and original
table-on sessions, `kicad_stripped` records additional KiCad imports and
error checks without zone refill. The KiCad connection denominator always
covers the whole board, even for a two-net screen. All 55 of these imports
had zero new errors. The separate retained-pour check below found twelve.

Of the four diagnostic switches, only the item 208 pair are CLI flags. For items 230
and 290 a temporary copy of the CLI translation unit was compiled with
the Release flags and linked ahead of the unmodified core archive and
with the stock main object. At the ordinary `route_board(board, route_opt)`
call in `src/cli.cpp:10514` use these separate configurations.

- For item 230, run the stock program for off. For on, set only
  `route_opt.bga_power_reserve = true`. Read `board.planes.size()` and
  `bga_power_pads(board, route_opt).size()` before routing.
  The spelling `--bga-power-reserve` has no CLI handler at this commit.
- For item 290, create a fresh `DruEngineConfig` per run. Set
  `precompute_pair_clearance` to the arm's boolean and `clearance_metrics`
  to a new shared `DruClearanceMetrics`. Compile from the original PCB
  with `DruRuleEngine::compile_from_files` and require `engine.ok()`.
  Record `clearance_table_info()`, zero the counters, copy the router
  options, set `options.dru_engine = &engine` and call `route_board`.
  Read the counters immediately on return. Both arms use the stripped
  DSN geometry and the compiled board rules.

## 206. Public fallback census

The plan names six large boards and four private boards. The private
inputs were outside this assignment. This is the requested fallback of
eight demos plus Glasgow and ULX3S, the largest KRT files by byte count.
It cannot close the ten-board study. The two thread counts agreed on
all 597 waves, 93,309 negotiation searches and 1,469,325,037 negotiation
expansions. All ten default sessions had zero new errors after import
into their stripped boards.

Run at default settings with `--profile-nets --profile-searches 100`
and `--threads 1` or `--threads 4`. A wave is one dispatch. The JSON
contains each negotiation pass, every wave's net, search and expansion
counts, and the ordered slots with columns in `item206_wave_columns`.
The net value is the board net index. Totals include serial retries.
The longest fine searches include window sizes. The two census hashes
are in thread request order and cover the passes and top searches using
sorted compact JSON with ASCII escapes. Worker timing and task stealing
are excluded. The last column checks wave slots, top searches, session
bytes and total expansions together.

| Board | Workers (1, 4) | Waves | Singletons | Negotiation searches | Negotiation expansions | All searches | All expansions | Equal |
|---|---:|---:|---:|---:|---:|---:|---:|---:|
| StickHub | 1, 4 | 140 | 120 | 2,878 | 4,314,302 | 3,906 | 8,840,897 | yes |
| complex_hierarchy | 1, 4 | 25 | 13 | 454 | 821,867 | 551 | 1,029,658 | yes |
| ecc83-pp | 1, 4 | 7 | 6 | 35 | 51,955 | 35 | 51,955 | yes |
| interf_u | 1, 4 | 61 | 0 | 3,090 | 17,615,135 | 6,062 | 32,889,047 | yes |
| coldfire | 1, 4 | 77 | 0 | 12,282 | 158,039,943 | 15,586 | 251,654,514 | yes |
| multichannel_mixer | 1, 4 | 37 | 24 | 983 | 3,497,767 | 1,202 | 4,342,918 | yes |
| pic_programmer | 1, 4 | 35 | 26 | 897 | 2,775,958 | 1,047 | 3,247,439 | yes |
| video | 1, 4 | 77 | 0 | 38,496 | 733,268,361 | 46,694 | 1,003,230,893 | yes |
| glasgow_revC | 1, 4 | 77 | 0 | 17,573 | 134,955,184 | 33,259 | 233,218,779 | yes |
| ulx3s | 1, 4 | 61 | 0 | 16,621 | 413,984,565 | 21,824 | 502,891,487 | yes |

## 208. Occupancy and distance bounds

`--wave-occupancy-bound` reads frozen class tables.
`--static-distance-bound` changes the heuristic and can change paths. Compare thread
counts within each arm separately from comparing that arm to its baseline.
The JSON records all options, expansion counts, layer-cell payloads,
lookups, own-copper corrections and byte comparisons. Occupancy matched
the baseline on all four boards. A zero peak means
there was no padded class to tabulate.

The first comparison uses all nets at default settings. The last column
compares occupancy against the default session and expansion count.

| Board | Default expansions | Occupancy expansions | Peak bytes | Lookups | 1t = 4t | Default equal |
|---|---:|---:|---:|---:|---:|---:|
| coldfire | 251,654,514 | 251,654,514 | 48,564,600 | 61,251,444 | yes | yes |
| video | 1,003,230,893 | 1,003,230,893 | 97,645,080 | 1,557,828 | yes | yes |
| glasgow_revC | 233,218,779 | 233,218,779 | 0 | 0 | yes | yes |
| ulx3s | 502,891,487 | 502,891,487 | 0 | 0 | yes | yes |

Reverse Dijkstra builds a full-grid table before each search. The second
comparison uses two screens. The native-grid screen selects two named nets
per board with `--only-nets`. The all-net screen uses `--grid-um 800` and
`--max-iterations 1`. Compare only against a baseline with the same scope.
Two-net runs used two actual workers when four were requested. Distance
guidance changed three of those four sessions. The expansion columns
cover negotiation only. The last column compares
the distance session to its matched baseline.

All four all-net screens used four actual workers on the larger thread
request. The occupancy runs reproduced the baseline sessions and
expansion totals. Static distance changed all four sessions. The router
reported 403 connections on ColdFire in both arms. With distance enabled,
Video went from 1,027 to 893, Glasgow from 239 to 214 and ULX3S from
395 to 355. These coarse-grid results cannot predict default-grid
completion. Full default-grid distance runs remain open.

| Board | Scope | Baseline | Distance | Tables | Bytes each | 1t = 4t | Same session |
|---|---:|---:|---:|---:|---:|---:|---:|
| coldfire | two nets | 76,359 | 10,660 | 3 | 64,752,800 | yes | no |
| coldfire | all nets | 421,197 | 93,444 | 522 | 775,680 | yes | no |
| video | two nets | 78,078 | 25,753 | 2 | 112,332,800 | yes | yes |
| video | all nets | 1,536,744 | 242,093 | 1,451 | 1,761,408 | yes | no |
| glasgow_revC | two nets | 1,208,323 | 251,801 | 114 | 12,751,200 | yes | no |
| glasgow_revC | all nets | 1,496,660 | 12,134 | 784 | 225,120 | yes | no |
| ulx3s | two nets | 5,748 | 311 | 8 | 14,781,504 | yes | no |
| ulx3s | all nets | 780,144 | 34,226 | 811 | 271,584 | yes | no |

## 230. BGA reserve with retained pours

Run `prepare(..., keep_pours=True)`, passing each pour net as
`--skip-net` in both arms. Import off and on separately with
`import_ses`. Run `kicad-cli pcb drc --severity-error --refill-zones`
on each stripped and imported board. The new count compares error
signatures with multiplicity via `new_violations`. DRC counts exclude
unconnected items. Routed and total use `scored` with both refill
arguments true and off-board pads excluded. Vias come from
`copper_stats` after import. The JSON also gives the router's counts.

Of 29 boards, 27 had zero new errors against the stripped board. There were 12 new errors in total.

Off and on matched on session bytes and expansions on 29 boards. The router found 0 eligible pads across 18 planes. The option stays off.

The same twelve `starved_thermal` signatures appeared in each arm.
All twelve involve a bottom-copper GND zone. On `interf_u` they affect
JP1.1, JP1.15, U2.10, P1.18, U9.C4, U9.G2 and U9.K11. On
`flat_hierarchy` they affect P2.8, P2.19, U2.10, U2.13 and U5.5.
That board also had two pre-existing clearance errors. Reserve introduced
no additional error relative to off. **The zero-new-error gate failed.**
Investigate the thermal spokes with retained pours and test on an array
with an eligible plane before considering a default change.

A dash means there was no one-thread repeat. The 12 repeats include
Haasoscope, OrangeCrab and RP2350. Every imported off/on pair also
matched in routed count, via count and error signatures.

| Board | Routed of total | Vias | Expansions | Before | After | New off | New on | On 1t = 4t |
|---|---:|---:|---:|---:|---:|---:|---:|---:|
| StickHub | 100/128 | 36 | 933,487 | 0 | 0 | 0 | 0 | — |
| complex_hierarchy | 87/87 | 0 | 620,312 | 1 | 1 | 0 | 0 | — |
| ecc83-pp | 14/14 | 0 | 14,939 | 0 | 0 | 0 | 0 | yes |
| interf_u | 146/164 | 79 | 26,901,305 | 0 | 7 | 7 | 7 | — |
| coldfire | 453/478 | 446 | 144,451,753 | 0 | 0 | 0 | 0 | — |
| multichannel_mixer | 132/136 | 31 | 2,198,751 | 0 | 0 | 0 | 0 | — |
| pic_programmer | 84/86 | 2 | 2,306,792 | 0 | 0 | 0 | 0 | — |
| video | 1,204/1,345 | 1,069 | 786,314,647 | 0 | 0 | 0 | 0 | — |
| cap_chain | 4/4 | 0 | 3,252 | 0 | 0 | 0 | 0 | yes |
| esp_prog | 45/46 | 14 | 882,569 | 1 | 1 | 0 | 0 | yes |
| fb_t2q_fresh | 115/139 | 124 | 155,665,937 | 0 | 0 | 0 | 0 | — |
| fb_t2q_human | 118/139 | 115 | 127,439,869 | 0 | 0 | 0 | 0 | — |
| fb_t2q_pairs | 115/139 | 124 | 155,665,937 | 0 | 0 | 0 | 0 | — |
| fb_t2q_pairs2 | 118/139 | 103 | 117,590,150 | 0 | 0 | 0 | 0 | yes |
| flat_hierarchy | 85/87 | 1 | 3,379,758 | 2 | 7 | 5 | 5 | — |
| glasgow_revC | 739/811 | 266 | 233,218,779 | 74 | 74 | 0 | 0 | — |
| haasoscope_pro_max_test | 336/544 | 173 | 2,046,280,318 | 0 | 0 | 0 | 0 | yes |
| lvds_converter_dualclk | 54/54 | 17 | 1,547,820 | 0 | 0 | 0 | 0 | yes |
| orangecrab_ext_pll | 542/735 | 124 | 220,780,953 | 205 | 205 | 0 | 0 | yes |
| qfn_csi_underpad_diff | 4/4 | 3 | 1,511,886 | 0 | 0 | 0 | 0 | yes |
| qfn_diffpair_escape | 1/1 | 0 | 4 | 0 | 0 | 0 | 0 | yes |
| qfn_interior_pads | 3/3 | 0 | 38 | 0 | 0 | 0 | 0 | yes |
| qfn_underpad_coupling | 0/0 | 0 | 0 | 0 | 0 | 0 | 0 | yes |
| rp2350_fpga_eensy_prePlane | 179/227 | 79 | 98,788,999 | 104 | 104 | 0 | 0 | yes |
| sonde_u | 45/48 | 5 | 724,077 | 36 | 36 | 0 | 0 | — |
| splitflap_driver | 201/201 | 96 | 9,764,432 | 5 | 5 | 0 | 0 | — |
| tigard | 290/290 | 108 | 16,395,620 | 48 | 48 | 0 | 0 | — |
| ulx3s | 689/827 | 256 | 502,891,487 | 283 | 283 | 0 | 0 | — |
| watchy | 178/192 | 73 | 7,190,299 | 219 | 219 | 0 | 0 | — |

## 290. Pair clearance calls

None of these inputs has a companion `.kicad_dru` file. The original
boards test the fallback path. Pair checks precede the net mask. Queries
reach the resolver. Neither count represents every design rule check.
Static and dynamic tests count rule matcher calls during routing and
verification. Precomputation is counted separately.

A second, **synthetic** control adds the single same-class clearance rule
in `item290_synthetic_rule` to temporary copies. Its results say nothing
about the benefit on a real custom rule deck. The table is off by default.

### Original boards

All 29 session pairs matched byte for byte and in expansion count.
Eight boards used default routing settings and 21 used the all-net
screen below. Both arms made 6,630,453,789 resolver queries and zero
table lookups. The verifier removed 76 nets across 17 boards in each
arm before export. Session equality includes these removals.

| Board | Settings | Expansions | Pair checks | Queries | Static tests off | Static tests on | Lookups on | Equal |
|---|---:|---:|---:|---:|---:|---:|---:|---:|
| StickHub | screen | 181,296 | 32,757,644 | 383,043 | 0 | 0 | 0 | yes |
| complex_hierarchy | screen | 54,162 | 3,501,657 | 0 | 0 | 0 | 0 | yes |
| ecc83-pp | default | 51,820 | 888,085 | 0 | 0 | 0 | 0 | yes |
| interf_u | screen | 3,428,169 | 664,831,617 | 56,222,168 | 0 | 0 | 0 | yes |
| coldfire | screen | 3,898,013 | 2,267,283,778 | 71,271,341 | 0 | 0 | 0 | yes |
| multichannel_mixer | screen | 277,158 | 373,818 | 105,291 | 0 | 0 | 0 | yes |
| pic_programmer | screen | 186,617 | 12,786,206 | 409,902 | 0 | 0 | 0 | yes |
| video | screen | 52,693,231 | 73,376,311,825 | 5,876,584,583 | 0 | 0 | 0 | yes |
| cap_chain | default | 3,252 | 390 | 0 | 0 | 0 | 0 | yes |
| esp_prog | default | 999,956 | 3,037,914 | 203,132 | 0 | 0 | 0 | yes |
| fb_t2q_fresh | screen | 537,189 | 179,302,562 | 137,018,333 | 0 | 0 | 0 | yes |
| fb_t2q_human | screen | 628,174 | 209,560,624 | 159,571,783 | 0 | 0 | 0 | yes |
| fb_t2q_pairs | screen | 537,189 | 179,302,562 | 137,018,333 | 0 | 0 | 0 | yes |
| fb_t2q_pairs2 | screen | 484,174 | 151,719,614 | 114,915,309 | 0 | 0 | 0 | yes |
| flat_hierarchy | screen | 181,639 | 15,757,920 | 1,590,025 | 0 | 0 | 0 | yes |
| glasgow_revC | screen | 5,355,404 | 2,215,943,786 | 72,525,327 | 0 | 0 | 0 | yes |
| haasoscope_pro_max_test | screen | 4,555,406 | 2,529,973 | 0 | 0 | 0 | 0 | yes |
| lvds_converter_dualclk | default | 1,724,756 | 1,279,237 | 0 | 0 | 0 | 0 | yes |
| orangecrab_ext_pll | screen | 2,114,453 | 14,750,211 | 611,969 | 0 | 0 | 0 | yes |
| qfn_csi_underpad_diff | default | 1,193,100 | 328,589 | 148,961 | 0 | 0 | 0 | yes |
| qfn_diffpair_escape | default | 4 | 854 | 854 | 0 | 0 | 0 | yes |
| qfn_interior_pads | default | 38 | 3,867 | 2,770 | 0 | 0 | 0 | yes |
| qfn_underpad_coupling | default | 0 | 0 | 0 | 0 | 0 | 0 | yes |
| rp2350_fpga_eensy_prePlane | screen | 531,543 | 4,642,868 | 273,260 | 0 | 0 | 0 | yes |
| sonde_u | screen | 15,508 | 45,434 | 0 | 0 | 0 | 0 | yes |
| splitflap_driver | screen | 1,216,518 | 2,678,462 | 100,869 | 0 | 0 | 0 | yes |
| tigard | screen | 1,480,306 | 5,869,483 | 511,233 | 0 | 0 | 0 | yes |
| ulx3s | screen | 11,687,101 | 40,862,609 | 717,040 | 0 | 0 | 0 | yes |
| watchy | screen | 691,246 | 1,484,482 | 268,263 | 0 | 0 | 0 | yes |

### Synthetic rule control

All 29 synthetic pairs matched byte for byte and in expansion count.
The enabled table served 28,695,701 lookups on 28 boards.
`qfn_underpad_coupling` made no searches or pair checks.

| Board | Settings | Expansions | Pair checks | Queries | Static tests off | Static tests on | Lookups on | Equal |
|---|---:|---:|---:|---:|---:|---:|---:|---:|
| StickHub | screen | 273 | 53,831 | 53,831 | 53,831 | 0 | 53,831 | yes |
| complex_hierarchy | screen | 377 | 35,434 | 2,801 | 2,801 | 0 | 2,801 | yes |
| ecc83-pp | default | 54,411 | 978,904 | 978,904 | 978,904 | 0 | 978,904 | yes |
| interf_u | screen | 559 | 93,731 | 25,550 | 25,550 | 0 | 25,550 | yes |
| coldfire | screen | 15,014 | 5,425,669 | 1,765,990 | 1,765,990 | 0 | 1,765,990 | yes |
| multichannel_mixer | screen | 1,585 | 1,998 | 1,998 | 1,998 | 0 | 1,998 | yes |
| pic_programmer | screen | 2,402 | 381,697 | 65,962 | 65,962 | 0 | 65,962 | yes |
| video | screen | 24,545 | 15,619,159 | 15,582,413 | 15,582,413 | 0 | 15,582,413 | yes |
| cap_chain | default | 3,252 | 390 | 390 | 390 | 0 | 390 | yes |
| esp_prog | default | 1,075,959 | 3,754,577 | 3,754,577 | 3,754,577 | 0 | 3,754,577 | yes |
| fb_t2q_fresh | screen | 78 | 117,303 | 96,617 | 96,617 | 0 | 96,617 | yes |
| fb_t2q_human | screen | 6,052 | 1,610,950 | 1,412,691 | 1,412,691 | 0 | 1,412,691 | yes |
| fb_t2q_pairs | screen | 78 | 117,303 | 96,617 | 96,617 | 0 | 96,617 | yes |
| fb_t2q_pairs2 | screen | 78 | 117,341 | 96,655 | 96,655 | 0 | 96,655 | yes |
| flat_hierarchy | screen | 143 | 19,122 | 17,771 | 17,771 | 0 | 17,771 | yes |
| glasgow_revC | screen | 3,330 | 1,550,187 | 1,550,187 | 1,550,187 | 0 | 1,550,187 | yes |
| haasoscope_pro_max_test | screen | 6,254 | 64,888 | 64,888 | 64,888 | 0 | 64,888 | yes |
| lvds_converter_dualclk | default | 2,191,583 | 2,297,384 | 2,297,384 | 2,297,384 | 0 | 2,297,384 | yes |
| orangecrab_ext_pll | screen | 4,527 | 57,851 | 57,851 | 57,851 | 0 | 57,851 | yes |
| qfn_csi_underpad_diff | default | 1,170,526 | 532,490 | 532,490 | 532,490 | 0 | 532,490 | yes |
| qfn_diffpair_escape | default | 4 | 854 | 854 | 854 | 0 | 854 | yes |
| qfn_interior_pads | default | 57 | 3,835 | 3,835 | 3,835 | 0 | 3,835 | yes |
| qfn_underpad_coupling | default | 0 | 0 | 0 | 0 | 0 | 0 | yes |
| rp2350_fpga_eensy_prePlane | screen | 13,722 | 151,859 | 151,859 | 151,859 | 0 | 151,859 | yes |
| sonde_u | screen | 105 | 955 | 955 | 955 | 0 | 955 | yes |
| splitflap_driver | screen | 42 | 783 | 783 | 783 | 0 | 783 | yes |
| tigard | screen | 15 | 9,188 | 9,188 | 9,188 | 0 | 9,188 | yes |
| ulx3s | screen | 21,201 | 58,778 | 58,778 | 58,778 | 0 | 58,778 | yes |
| watchy | screen | 73 | 13,882 | 13,882 | 13,882 | 0 | 13,882 | yes |

Default rows used the automatic grid and normal routing settings.
Screen rows used `--grid-um 600 --max-iterations 1 --repair-rounds 0 --no-cleanup`.
The original boards used all nets. The separate synthetic controls on
screen rows selected the first four two-pin nets in DSN order with
`--only-nets`. Their exact net names are in the JSON.
The grid and pass limits bound the work of the exact per-edge checks.
Both arms used identical settings on each board and requested four threads.
The JSON gives each arm's session SHA-256 and every measured counter.
These screens leave default-setting qualification and exclusive StudyPC
measurements open.
