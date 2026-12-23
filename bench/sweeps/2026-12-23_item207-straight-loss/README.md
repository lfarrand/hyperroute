# Item 207. Connections that the `straight` rule loses

PC in use (functional/count verification only, zero wall-clock speed claims).

`straight` routes 6,734 of 7,523 connections on the 29 boards, and `main` routes 6,745.
This record answers three questions: is the loss of 11 true, what causes it, and can one rule correct it?

## Answers

1. **The total loss of 11 is inside the usual variation.** Five other tie orders of the default search give 6,722 to 6,765 connections.
2. **Two boards have a true loss, and the budgets cause it.** `kit-dev-coldfire-xilinx_5213` loses 7 and `glasgow_revC` loses 6.
   No tie order loses that many there. The contract charged a path by its price, so the budget was empty before the repair phase.
3. **One rule corrects it: charge a path by its length.** `straight` then routes 6,788 connections (+43), with 0 new DRC violations.
4. **The correction also makes the router search more.** It expands 2.1 times the cells of `main` on the 29 boards.
   A control with the search of `main` and the same charge gets +30 with 1.4 times the cells.
   So the larger part of the gain does not need the contract.
5. **The size of the gain is not certain.** With the same correction and the same work, the `index` rule gets only +5.
   The correction itself helps both rules: `straight` goes from -11 to +43, and `index` from -34 to +5.
   These runs do not show that the contract is better than the search of `main`.

The default search, the baselines, the item statuses and the bar do not change.

## Step 1. The usual variation

The default search takes the smaller cell index when two cells have the same key.
Five other fixed orders replace that index: all bits reversed (1), XOR with `0x55555555` (2) and `0xAAAAAAAA` (3),
and multiplication with `0x9E3779B1` (4) and `0x85EBCA77` (5). Nothing else changes.
The table gives the change from `main` for each board that changes. The last two columns belong to step 4.

| Board | order 1 | order 2 | order 3 | order 4 | order 5 | correction | control |
|---|---:|---:|---:|---:|---:|---:|---:|
| interf_u | -1 | 0 | +1 | -2 | +1 | 0 | 0 |
| StickHub | -1 | 0 | -1 | +1 | -2 | +1 | 0 |
| kit-dev-coldfire-xilinx_5213 | -1 | 0 | 0 | 0 | 0 | -1 | 0 |
| video | -11 | -9 | -12 | -6 | -1 | -6 | 0 |
| fb_t2q_fresh | +6 | +4 | +4 | +5 | +7 | +5 | -1 |
| fb_t2q_human | +4 | 0 | -2 | +3 | +2 | +2 | +4 |
| fb_t2q_pairs | +6 | +4 | +4 | +5 | +7 | +5 | -1 |
| fb_t2q_pairs2 | +2 | +4 | +1 | +2 | -1 | +2 | +2 |
| glasgow_revC | -1 | -4 | -1 | -1 | -2 | +1 | +1 |
| haasoscope_pro_max_test | +7 | +8 | -2 | +4 | +1 | +11 | +11 |
| orangecrab_ext_pll | -8 | -3 | -6 | +8 | -8 | +7 | +10 |
| rp2350_fpga_eensy_prePlane | +1 | +1 | 0 | +1 | -2 | +1 | 0 |
| ulx3s | +7 | -3 | -9 | 0 | -8 | +15 | +4 |
| **Total** | **+10** | **+2** | **-23** | **+20** | **-6** | **+43** | **+30** |

- The six totals (`main` and the five orders) have a mean of 6,745.5, a standard deviation of 14.6 and a range of 43.
- Order 1 has one new `solder_mask_bridge` violation on `ulx3s`. All other runs in the table have 0 new violations.

## Step 2. The causes

The contract changes three things: the choice of the path (P), the limits on cost (L) and the budgets (B).
Each row turns them on (1) or off (0). The change is the sum on the 12 boards that change with `straight`.

| P | L | B | Change from `main` |
|---:|---:|---:|---:|
| 0 | 0 | 0 | 0 |
| 0 | 1 | 0 | -5 |
| 0 | 0 | 1 | -30 |
| 0 | 1 | 1 | -29 |
| 1 | 0 | 0 | +8 |
| 1 | 1 | 0 | +7 |
| 1 | 0 | 1 | -12 |
| 1 | 1 | 1 (`straight`) | -11 |

- The budgets cost 18 to 30 connections in each pair of rows.
- The limits cost 5 connections or fewer, and the choice of the path does not lose connections. Both are inside the variation.
- The weights of the default search are not the cause: `main` without weights gives -6, and `straight` with them gives -12.
- The budgets alone lose 6 on `kit-dev-coldfire-xilinx_5213` and 8 on `glasgow_revC`.
- The loss of 9 on `video` and of 8 on `orangecrab_ext_pll` is inside the range of the tie orders.

## Step 3. The lost connections

The old charge was the length of the path and the square of its detour, both from the price.
One shared cell costs 1,000 cells in the second chance, so the charge of nearly every search there was its full window.

The repair phase starts only if the second chance leaves a part of the budget.

| Board | Budget, `main` | Used after the second chance, `main` | Budget, `straight` | Used after the second chance, `straight` |
|---|---:|---:|---:|---:|
| kit-dev-coldfire-xilinx_5213 | 65.0M | 21.0M | 65.0M | 129.5M |
| video | 71.7M | 105.1M | 234.0M | 295.3M |

- On `kit-dev-coldfire-xilinx_5213`, the repair phase did no work with `straight`.
- On `glasgow_revC`, the second chance was charged 72.7M cells, against 11.1M on `main`. The repair phase did no work.
  On `main` it closes 9 connections.
- On `video`, the repair phase did no work in either run. `straight` loses 25 connections there and gets 16 others.

"First difference" is the first phase after which `main` has the connection and `straight` does not.
"Budget" is the step that did not occur for that net because the budget was empty.

| Board | Net | Connections | First difference | `main` closes it in | Budget |
|---|---|---:|---|---|---|
| kit-dev-coldfire-xilinx_5213 | `/AN0` | 1 | repair | repair | no repair |
| kit-dev-coldfire-xilinx_5213 | `/DDAT2` | 1 | endgame | endgame | no repair |
| kit-dev-coldfire-xilinx_5213 | `/DDAT3` | 1 | endgame | endgame | no repair |
| kit-dev-coldfire-xilinx_5213 | `/GPT3` | 1 | endgame | endgame | no repair |
| kit-dev-coldfire-xilinx_5213 | `/PWM1` | 1 | endgame | endgame | no repair |
| kit-dev-coldfire-xilinx_5213 | `/PWM5` | 1 | second chance | second chance | no repair |
| kit-dev-coldfire-xilinx_5213 | `/QSPI_CS1` | 1 | endgame | endgame | no repair |
| video | `+5V` | 1 | second chance | second chance | no penalised pass |
| video | `/BT812_RD-` | 1 | endgame | endgame | no penalised pass |
| video | `/CLKCDA` | 1 | post-via recovery | post-via recovery | no repair |
| video | `/DQ20` | 1 | endgame | endgame | no repair |
| video | `/DQ21` | 1 | endgame | endgame | no repair |
| video | `/DQ6` | 1 | endgame | endgame | no penalised pass |
| video | `/DQ7` | 1 | endgame | endgame | no penalised pass |
| video | `/PCA0` | 1 | second chance | second chance | no repair |
| video | `/PCA1` | 2 | endgame | endgame | no penalised pass |
| video | `/PTADR-` | 2 | endgame | endgame | no repair |
| video | `/PTBE-0` | 2 | endgame | endgame | no penalised pass |
| video | `/PTBE-2` | 1 | endgame | endgame | no repair |
| video | `/TVB6` | 1 | endgame | endgame | no repair |
| video | `/TVB7` | 2 | endgame | endgame | no penalised pass |
| video | `/TVG5` | 1 | endgame | endgame | no repair |
| video | `/TVR7` | 1 | endgame | endgame | no repair |
| video | `/VD_PAL-` | 1 | endgame | endgame | no penalised pass |
| video | `/WRFIFDO-` | 1 | endgame | endgame | no repair |
| video | `/buspci.sch/EA5` | 1 | second chance | second chance | no penalised pass |
| video | `/graphic/CLK10MHz` | 1 | second chance | second chance | no repair |
| video | `/graphic/CSIO-` | 1 | second chance | second chance | no penalised pass |

## Step 4. The correction

The rule and its expected effect were written before the run on the 29 boards:

> A path of L cells is charged L + L * L / 4 cells: the area of a square with a side of L / 2.
> The limit stays the number of cells in the window. The charge of a failure and the limits on cost do not change.

The factor 1/4 comes from the work of `main` on `kit-dev-coldfire-xilinx_5213`, not from a count of connections.
The traced negotiation searches of `main` expand 34.6M cells there, and the sum of L * L / 4 is 34.3M.

| Board | Expected | Result |
|---|---|---|
| kit-dev-coldfire-xilinx_5213 | loss of 2 or less | -1 |
| glasgow_revC | loss of 2 or less | +1 |
| orangecrab_ext_pll | 0 to -6 | +7, better than expected |
| video | no clear gain | -6 |
| haasoscope_pro_max_test, ulx3s | the gain stays | +11, +15 |
| Total | about 0, with an uncertainty of 12 | +43, better than expected |

The expected effect was wrong for the total. The rule did not predict that the budgets would also permit much more search.

### 29 boards, final program

| Board | `main` | `straight` of #430 | `straight`, corrected | `index`, corrected |
|---|---:|---:|---:|---:|
| interf_u | 198 | 0 | 0 | -4 |
| StickHub | 222 | +1 | +1 | -3 |
| kit-dev-coldfire-xilinx_5213 | 534 | -7 | -1 | -3 |
| video | 1434 | -9 | -6 | -10 |
| fb_t2q_fresh | 115 | +2 | +5 | +2 |
| fb_t2q_human | 118 | -1 | +2 | +3 |
| fb_t2q_pairs | 115 | +2 | +5 | +2 |
| fb_t2q_pairs2 | 118 | +2 | +2 | +3 |
| glasgow_revC | 745 | -6 | +1 | -1 |
| haasoscope_pro_max_test | 336 | +8 | +11 | +10 |
| orangecrab_ext_pll | 548 | -8 | +7 | 0 |
| rp2350_fpga_eensy_prePlane | 181 | +1 | +1 | +1 |
| ulx3s | 691 | +4 | +15 | +5 |
| **Total** | **6,745** | **-11** | **+43** | **+5** |

All these runs have 0 new DRC violations and 0 violations of the verifier of the router.

### Search work

| Variant | Cells expanded, 29 boards | Against `main` |
|---|---:|---:|
| `main` | 5,109M | 1.0 times |
| `straight` of #430 | 3,931M | 0.8 times |
| `straight`, corrected | 10,644M | 2.1 times |
| `index`, corrected | 10,956M | 2.1 times |
| control: search of `main`, corrected charge (first base) | 7,000M | 1.4 times |

In a penalised search, the charge is now smaller than the number of cells that the contract expands.
The lower bound of the contract stops at 4,096 cells there, but one shared cell costs 1,000. So the bound guides the search little.

### Large boards

These boards were not used for the analysis. Each run had 8 passes and 4 threads.

| Board | Connections | `main` | Tie orders 1, 2, 3 | `straight` of #430 | `straight`, corrected | Cells, `main` | Cells, corrected |
|---|---:|---:|---|---:|---:|---:|---:|
| lpddr4-test-board | 1,331 | 1,327 | 1,328, 1,323, 1,326 | 1,321 | 1,326 | 274M | 233M |
| polarfire-som | 1,667 | 1,568 | 1,587, 1,568, 1,575 | 1,559 | 1,569 | 999M | 4,859M |

The correction loses 1 connection on `lpddr4-test-board`. That is inside the variation, but the bar says "no loss on the other boards".
KiCad reports new violations on the large boards with `main` too, because these runs did not use the special settings of `tools/bench.py`.
So this record makes no DRC statement for them.

## The contract stays deterministic

The sessions of the final program were compared with the run at 4 threads.

| Change | Boards | Different sessions |
|---|---:|---:|
| 1 thread | 29 | 0 |
| 16 threads | 29 | 0 |
| The heap takes equal cells in the reverse order | 29 | 0 |
| No lower bound, so the search expands more cells in a different order | 6 small boards | 0 |

The six small boards are interf_u, pic_programmer, StickHub, fb_t2q_fresh, tigard, watchy.

With the option off, all 29 sessions of the final program are byte-identical to those of the head of #430.

## The bar

The bar to open item 207 again is 6,745 connections on the 29 boards, 0 new DRC violations and no loss on the other boards.
The correction meets the first two parts. It does not meet the third part, by 1 connection.

One run at 6,745 is a weak bar, because the tie order alone moves the total by 43. A proposal for a decision by the project owner:

1. Run `main` with its own order and with the five fixed orders of step 1.
2. The candidate must route at least the mean of these six runs (6,746).
3. On each board, also on the large boards, the candidate must not route fewer connections than the worst of these runs.
4. 0 new DRC violations.
5. The candidate must expand no more cells than `main`. If it does, compare it with a `main` that has the same work.

This proposal was written after the results of the correction were known, so it is not an independent test of the correction.
On the 29 boards, the corrected `straight` meets points 2, 3 and 4. It does not meet point 5.
On the two large boards it meets point 3 against four runs (`main` and three orders). Point 4 was not examined there.

## Files

- `results.json`: each run, with the connections, the violations, the first digits of the session hash and the cells; and each lost connection.
- `experiment.patch`: the environment switches of steps 1 to 4, for commit `b4f6f6d8`. It is not part of the router.
  The runs with the reversed heap and without the bound used the test options `contract_reverse_heap` and `contract_no_bound` of the router.

The runs of steps 1 to 3, the control and the large boards have the base `5dc17ae`.
The final program has the base `30abf17`. On both bases, `main` routes 6,745 connections and `straight` of #430 routes 6,734.

## Not run

- Windows and macOS. The boards were routed in WSL Ubuntu only.
- Time. The PC was in use.
- The other four large boards, and region copies of the large boards.
- `glasgow_revC` with the trace of each net. The table of step 3 gives only its totals.
- A second correction, for example a lower bound without the stop at 4,096 cells.
- The control and the tie orders on the new base.
