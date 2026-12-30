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
The current build still needs the following integration steps.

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
unresolved floating parser symbol. The overlay and standalone builds were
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

At this commit only the two item 208 switches are CLI flags. For items 230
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
