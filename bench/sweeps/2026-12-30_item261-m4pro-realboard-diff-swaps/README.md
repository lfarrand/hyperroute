# Item 261 differential-pair exchanges on the M4 Pro

On 2026-12-30 KiCad 10.0.9 found **zero new DRC violations** for the assignments below.
All ten nonempty Item 260 changes restored the input bytes. All five default sessions repeated.
**Two unmodified boards remain blocked.** The selector rejected Glasgow and ULX3S before
scoring. Their selector results use temporary copies. The copper checks, explicit changes,
inverse checks and default sessions use the original corpus inputs.

The Mac mini was **in use**. This is a correctness check with no timing or speed claim.
The build used Apple Clang Release at `2829a362f608ff4308aba81e9cd347aa33ee9af8`.
[results.json](results.json) carries the full hashes, pad maps, individual skews and DRC counts.
The [regression test](../../../tests/python/test_item261_m4pro_record.py) also runs the live replay.

## Results

Each score gives **open legs / total absolute skew in nm**. A failed pair contributes two
opens and no skew. A zero with four opens means no length measurement. Each proposal
competes separately with the original. Fewer opens win, then lower skew, with ties kept.

| Board | Original | Exchange both pairs | Winner | Reverse first pair with permission | Winner |
|---|---:|---:|---|---:|---|
| Glasgow, temporary selector copy | 2 / 107,320 | 2 / 48,100 | Exchange | 2 / 107,320 | Original |
| ULX3S, temporary selector copy | 0 / 1,685,130 | 0 / 1,092,588 | Exchange | 0 / 971,570 | Reversal |
| Haasoscope cut | 4 / 0 | 4 / 0 | Original | 4 / 0 | Original |
| Crossed, synthetic | 4 / 0 | 0 / 452,549 | Exchange | 4 / 0 | Original |
| Aligned, synthetic | 0 / 452,549 | 4 / 0 | Original | 0 / 2,311,150 | Original |

ULX3S closed all four connections with either assignment. The exchange reduced skew by
592,542 nm. On Glasgow only Z3 routed, with 59,220 nm less skew after exchange.
Haasoscope demonstrated a tie and reversible changes with no successful pair route.

The DRC count is the same on the input, all three copper outputs and both restored boards.
It includes warnings. KiCad lists at most 499 unconnected items on these real-board reports.
Whole-board opens below come from `GetUnconnectedCount(False)` on loaded boards with
all pads counted. The three routed columns follow the same order as the score table.

| Board | DRC entries (errors) | New | Input and restored opens | Original routed | Exchange routed | Reversal routed | Input and both inverse SHA-256 prefixes | Default SES prefix, twice |
|---|---:|---:|---:|---:|---:|---:|---|---|
| Glasgow | 283 (74) | 0 | 811 | 809 | 809 | 809 | `201d0f77b3e9` | `31f05b466e33` |
| ULX3S | 647 (283) | 0 | 827 | 823 | 823 | 823 | `93da51391b69` | `d0a4c36462a6` |
| Haasoscope cut | 12 (0) | 0 | 548 | 548 | 548 | 548 | `ddb3cffd6e8c` | `f294ef0192d3` |
| Crossed, synthetic | 2 (0) | 0 | 4 | 4 | 0 | 4 | `9531556fb1dd` | `1cce35862a2f` |
| Aligned, synthetic | 2 (0) | 0 | 4 | 0 | 4 | 0 | `84822bcbcd52` | `8647655a3fd4` |

## Inputs and limits

The [KRT corpus](../../corpus/krt/README.md) comes from KiCad Routing Tools commit
`61565f3`. Its [manifest](../../corpus/krt/PROVENANCE.json) identifies the files and licences.
These are three distinct designs. The test reads the nets directly from each board with
KiCad. Each leg has two pads. The contact order below is positive then negative.

| Source in the corpus | Group A | Group B | Other ends |
|---|---|---|---|
| `glasgow_revC.kicad_pcb`, GlasgowEmbedded/glasgow, with its project | Z2 on J5 35/33 | Z3 on J5 27/29 | U30 C2/C1 and E1/D1 |
| `ulx3s.kicad_pcb`, emard/ulx3s | SERDES RX01 on U1 Y7/Y8 | RX10 on U1 Y14/Y15 | C65.2/C66.1 and C69.2/C70.1 |
| `haasoscope_pro_max_test.kicad_pcb`, KRT's eight-part cut of the ADC board | LVDS RX1 lane 2 on U3 R23/P23 | lane 3 on U3 R18/R19 | IC1 R9/R10 and P9/P10 |

The test declares the two lanes interchangeable for this experiment. A designer must
verify hardware, firmware and schematic compatibility before using such a change.
No schematic back-annotation was attempted.

On both blocked inputs `--swap-pairs lanes` returned 1 with
`The pair swap failed the input integrity check.` and produced neither board nor record.
The input referee reported duplicate references and existing courtyard overlaps
(Glasgow 68, ULX3S 65). In the selector copies only, `selector_input` gives every
`REF**` on Glasgow and every `EMARD` on ULX3S a unique reference and moves courtyard
drawings to the same side's fabrication layer. These copies cannot establish that
the original placement passes the referee. The routing replay on the original geometry
matched all selector scores. Full raw-board closure still needs a decision on how the
referee should handle pre-existing defects.

The two synthetic controls use the separating keepout idea from
[the Catch2 fixture](../../../tests/test_swap_change_record.cpp). The test generates
30 by 16 mm boards with a 24 mm span, 0.8 mm pad pitch and a 0.2 mm keepout across both
copper layers. J1 pads 1/2 and 3/4 face U1. Only the J1 net order changes. Each board
has two missing test-library warnings.

## What the replay checks

1. The locked contract exchanges A+ with B+ and A− with B−. Moving just the positive
   legs returns `swap.pair_split` both with and without reversal permission. Reversing
   A alone returns `swap.polarity_reversed` under lock. All refusals return 2, with no
   output board and no forward or inverse moves. The identical reversal is accepted
   with `allow_polarity_reversal` set. KiCad reads back each four-pad map.
2. Both CLI comparisons use the joint router defaults, in A then B order, with 250,000
   expansions, four repair attempts and four lead/follow retries as limits. Two runs
   must give identical report hashes including the change record. The test checks both
   the selector's ECO and an explicit nonempty change on the original, even on a tie.
   Applying each record must reproduce its output, and reverting that pad-only output
   must recover every input byte and SHA-256.
3. The CLI output carries only pad changes. The small program below calls the same
   pair router on the original and both explicit ECO boards, holding the original net
   order fixed. It checks atomic copper, validates the trial and writes the routed
   board for `kicad-cli pcb drc --format json --severity-all --refill-zones`. The test
   compares multisets of severity, type and sorted item UUIDs, falling back to item
   descriptions. Warnings depend on the installed footprint libraries.
4. KiCad exports the original and inverse-restored designs as `board.dsn`.
   `hyperroute --input board.dsn --output default.ses --report default.json` uses no
   swap options. The two sessions must hash alike. This checks the pinned build across
   the round trip. It makes no comparison with a different revision.

## Additional checks on the Mac

For each proposal I also saved `select_pair_swap(...).routed_pcb_text` directly from
the selector API with the same contract, optional moves and project rules as the CLI.
KiCad read the winning pad map and confirmed its whole-board open count. Both winning
outputs and both restored selector inputs had zero new DRC entries against their own
selector input. The counts were 215 for the Glasgow copy, 584 for the ULX3S copy,
12 for Haasoscope and two each for the controls. The first two counts exclude the
courtyard defects described above. The table uses the original boards throughout.

All 349 Catch2 cases selected by the swap, differential-pair, concentric and channel
tags and names containing `swap` or `pair` passed (233,402 assertions).
The stock test helper searches two Unix paths for KiCad and missed the Mac app.
For the live checks a Clang virtual file overlay in the external build redirected the
second candidate in `tests/kicad_drc.hpp` to the app's CLI. The test run used
`KR_REQUIRE_LIVE=1` and `KR_TEST_LOCAL_CLEARANCE=1`. No tracked helper changed.

## Reproduce

From the repository root on the Mac, use the pinned source and keep this record and
test available. The offline checks run with `python3 tests/python/test_item261_m4pro_record.py`.
For a live run use a fresh external build directory. The commands extract the helper
below into that directory.

```sh
set -eu
build=$(mktemp -d)
record=bench/sweeps/2026-12-30_item261-m4pro-realboard-diff-swaps
app=/Applications/KiCad/KiCad.app/Contents
export PATH="$build:$app/MacOS:$PATH"
export PYTHONDONTWRITEBYTECODE=1
cmake -S . -B "$build" -G Ninja -DCMAKE_BUILD_TYPE=Release -DCMAKE_CXX_COMPILER=/usr/bin/clang++
cmake --build "$build" --target hyperroute kr_tests -j 10
awk '/^```cpp$/{p=1;next} /^```$/{p=0} p' "$record/README.md" > "$build/route261.cpp"
clang++ -std=c++20 -ffp-contract=off -Iinclude "$build/route261.cpp" \
  "$build/libkr_core.a" "$build/libkr_worker_io.a" -framework Metal -framework Foundation \
  -o "$build/route261"
KR_ITEM261_LIVE=1 "$app/Frameworks/Python.framework/Versions/Current/bin/python3" \
  tests/python/test_item261_m4pro_record.py -v
```

```cpp
#include "kr/swap_contract.hpp"
#include <cmath>
#include <fstream>
#include <iostream>

int main(int argc, char** argv) {
    using namespace kr;
    if (argc != 7) return 1;
    const auto pcb = read_kicad_pcb_file(argv[1]);
    std::vector<DiffPairIntent> pairs(2);
    for (int i = 0; i < 2; ++i) {
        pairs[i].name = i ? "B" : "A";
        pairs[i].net_p = argv[3 + 2*i];
        pairs[i].net_n = argv[4 + 2*i];
    }
    const auto route = route_diff_pairs(pcb, pairs, load_kicad_design_rules(argv[1]));
    detail::validate_pair_swap_trial(route, pairs);
    if (!check_pair_atomicity_invariant(read_kicad_pcb(route.routed_pcb_text), pairs)) return 2;
    for (const auto& p : route.pairs)
        std::cout << (p.routed ? std::llround(p.metrics.abs_skew_um * 1000) : -1) << '\n';
    std::ofstream out(argv[2]);
    out << route.routed_pcb_text;
    out.close();
    return !out;
}
```
