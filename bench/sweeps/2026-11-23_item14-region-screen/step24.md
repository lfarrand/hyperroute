# Step 24 regional rip-up on the four remaining demo edges

Both hosted candidates rolled back every trial. KiCad still counted 198/200 on interf_u and 224/226 on StickHub, with zero new DRC violations. Both candidate sessions were byte-identical to the step 18 controls at one and four workers. Item 14 stays open. The implementations and tests are archived below. The production router and its budget remain at the control version.

## What each trial could spend

The trials ran after ordinary repair and cleanup. The regional pass could spend the smaller of the remaining normal endgame allowance and one fifth of the routing expansions already spent. It reserved nothing from an earlier pass. It divided the remaining allowance among outstanding targets, with up to one third of each target’s share for finding its blocking nets. Fine and coarse searches checked their allowance before each expansion. Regional searches used the ordinary forward heuristic with no backward heuristic build. The implementation capped the trial set at eight target nets, six blockers per target, six trials per target and two million layer cells per box.

Both candidates kept a crossing connection whole as fixed tree copper. A member whose outside connections could not be represented by one tree was frozen. If that member was the target, the attempt stopped. A trial could commit only a strict target gain with no lost member connections, no disconnected previously joined member pads, and a conflict-free change. Rejected trials restored the original member states, occupancy and history.

- The first candidate took the box of the diagnosed paths, widened it by 16 or 96 cells and tried different blocker sets and orders. Its sharing trial allowed a costly crossing and then attempted a hard reroute.
- The second candidate also tried a box containing the existing copper of the selected blockers and target, plus 32 cells. It allowed up to eight local negotiation passes, with congestion history inside the box, before hard rerouting and evaluating the result.

## Hosted measurements

The table counts routing expansions through the regional phase. The additional searches requested by `--explain-unrouted` during export are recorded separately in each JSON file. These two boards are a functional screen. They supply no PC timing or 29-board performance qualification.

| Board | Native routed in all arms | Control work | First regional work | Second regional work | Second overhead | New DRC |
|---|---:|---:|---:|---:|---:|---:|
| interf_u | 198/200 | 57,178,706 | 2,354,192 | 6,739,372 | 11.79% | 0 |
| StickHub | 224/226 | 6,632,984 | 133,052 | 517,418 | 7.80% | 0 |

## What prevented acceptance

| Filed connection | Observation from the larger-region screen |
|---|---|
| interf_u `/DONE`, U8-20 to U9-L11 | All six trials left `/DONE` open. The last three reached a conflict-free state but also lost one of the two connections on `/PC-A2`. The earlier three-net incremental replay that reached 199/200 remains a separate positive control. |
| interf_u `/MA10`, U5-23 to U9-C9 | The sixth order joined `/MA10`, but left conflicts, dropped `/OE-` from 1/1 to 0/1 and dropped GND from 41 to 38 routed connections. |
| StickHub `+1V8`, U1-25 to U1-28 | The narrow corner box left disconnected outside seed copper. The expanded box allowed the target to reach 7/7 in the last order, with `+3.3V` falling from 16 routed connections to 7 and conflicts remaining. |
| StickHub `+1V8`, U1-28 to C13-1 | The same last order proposed completing the target. Both filed edges remained open after rollback. The clean expanded-box trials kept `+1V8` at 5/7 and `+3.3V` at 16/16. |

The native pad islands for 173 named nets on interf_u and 47 on StickHub preserved every previously connected pad group. Both real boards exercised rejection and exact restoration. The saved synthetic fixtures supply the positive controls for moving blockers while preserving outside copper. Neither real board supplied an accepted trial for validating the candidate’s post-export behavior on success.

## Evidence and replay

- [First hosted run](https://github.com/lfarrand/hyperroute/actions/runs/45289720614) at `8d582336f765278ab3766830097867350272a1d4`. [Source patch](screen-1.patch.gz), [original Actions artifact](screen-1.zip) and [verified result](screen-1.json).
- [Second hosted run](https://github.com/lfarrand/hyperroute/actions/runs/45290823918) at `509b6618a5ded2732d48fb1cab6c12088d0a48a3`. [Source patch](screen-2.patch.gz), [original Actions artifact](screen-2.zip) and [verified result](screen-2.json).
- The [workflow used for the screens](hosted-screen.yml) records the KiCad 10.0.8 installation, build, native pad-island extraction and one/four-worker runs. Both runs used the ordinary project rules. The synthetic oracle includes a one-expansion cutoff and an impossible crossing.
- The [step 18 control fingerprints](step18-control.json) came from [PR #106 at 82c76ae](https://github.com/lfarrand/hyperroute/tree/82c76aeb4a463690868d67206a28671db0d714b9/bench/sweeps/2026-11-23_item39-budget-audit/step18-primary). The audit checks the original SES bytes and DSN body. KiCad writes the output path in the DSN’s first line. The original control ZIP can be passed in place of the compact JSON to repeat the provenance check.
- Before promoting another policy, the remaining implementation gap on StickHub is reconnecting more than one outside tree. On interf_u a passing trial must retain `/PC-A2`, `/OE-` and GND connectivity after native import. A new positive candidate still needs native evidence for unchanged outside copper, all board gates and PC qualification.

From the repository root, replay the archived observations with ordinary Python 3.

```sh
D=bench/sweeps/2026-11-23_item14-region-screen
python3 "$D/check_screen.py" "$D/screen-1.zip" "$D/step18-control.json"
python3 "$D/check_screen.py" "$D/screen-2.zip" "$D/step18-control.json"
```

To rebuild either candidate, start in a clean checkout of the fixture code in this PR and apply just one of the source patches. The patch adds the CLI option and its regression. These commands reproduce the second candidate’s focused test on a hosted Linux worker.

```sh
D=bench/sweeps/2026-11-23_item14-region-screen
gzip -dc "$D/screen-2.patch.gz" | git apply -
cmake -S . -B ../step24-build -DCMAKE_BUILD_TYPE=Release
cmake --build ../step24-build --parallel 4
../step24-build/tests/kr_tests '[item14]'
```
