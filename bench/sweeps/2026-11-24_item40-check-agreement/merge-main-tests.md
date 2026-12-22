# Item 40 on main 54018ae: three tests that moved

Merge commit `0782394` (this branch at `1c65ef9` plus `main` at `54018ae`). Hosted run
45603896425 failed the same three tests on every build job; the PC gave the same result.
All runs here are on Lee's PC, Release, one thread, in hidden consoles. No timing is claimed.
The scripts are in [merge-main-tests/](merge-main-tests/).

## The three failures

| Test | Assertion | Expected | Merged head |
|---|---|---|---|
| router: a rejected seed launches the whole-net fallback | `test_router.cpp:657` `REQUIRE(pair.whole.has_value())` | true | false: the seed is kept |
| cli: a rejected seed emits both calls and its numeric launch interval | `test_cli.cpp:630` report regex with `"kept": "whole"` | match | the report says `"kept": "seeded"`, `"whole": null` |
| item 14 fixture: StickHub +1V8/+3.3V QFP corner ... | `test_region_fixtures.cpp:492-493` | 5 routed, +3V3_SYN incomplete | 6 routed, +3V3_SYN complete |

On `main` 54018ae the same three tests pass (18, 6 and 29 assertions). On the merged head they
fail as above. Only this branch's change separates the two builds.

## Rejected seed: the old refusal was false

`tests/fixtures/rejected-seed.dsn`, W's class clearance 720 µm, smallest T-to-W copper gap
measured on the session (`gaps.py`):

| Build | Endgame | Routed | T-to-W gap | Rule |
|---|---|---:|---:|---:|
| main | seed refused, whole net kept | 5/5 | 775.3 µm | 720 µm |
| merged head | seed kept | 5/5 | 750.0 µm | 720 µm |

The seed main refused is 30 µm clear of the rule. Main refused it on the padded rim, the
disagreement item 40 removes. Neither build has a net dropped by the verifier.

Clearance sweep (`clearance-sweep.cmd`, W's clearance changed, nothing else):

| W clearance | main | merged head |
|---:|---|---|
| 740 µm | 4/5, whole net kept, gap 850 | 5/5, seed kept, gap 750 |
| 760 µm | 4/5, whole net kept, gap 900 | 5/5, no clean seed, whole net, gap 800 |
| 780 µm | 4/5, whole net kept, gap 900 | 5/5, no clean seed, whole net, gap 800 |

### No fixture found that both builds refuse for a true reason

`search.py` generated boards from `template.dsn` (one layer: T's three pads, W's two inner pads,
W's clearance 600 to 900 µm and T's width 150 to 250 µm all at random) and `template2.dsn` (the
same on two layers with a via of 400 to 800 µm). It kept a board only when both builds tried a
seed, refused it, kept the whole net and routed every connection.

| Set | Boards | main refused a seed | merged head refused a seed | Kept |
|---|---:|---:|---:|---:|
| one layer | 8,551 | 115 | 0 | 0 |
| two layers with vias | 3,709 | 16 | 0 | 0 |

A reading of the code agrees. The endgame searches in hard mode, so its search refuses every
cell the conflict count would count. `settle_conflicts` refuses the seeded result only when
`introduced_conflicts` finds a conflict, and with this branch the search and that check agree.
A hard search that finds no path leaves the pad open with no conflict, so the seed is kept, not
refused. On this branch the whole-net fallback after a seed is therefore reached only where the
two checks still disagree. No test hook was added.

## StickHub corner: the exact rim check alone removes the stall

Scratch build of the merged head with each part of this branch switched back by an environment
variable (`scratch-toggles.patch.gz`; not applied on this branch): `KR_X_PAD` restores main's +2m padding of the
no-sharing map, `KR_X_RIM` lets every padded-disk hit stand as a conflict (no exact check),
`KR_X_DIAG` drops the diagonal mid-step check. Step 3 of the test (blocked board, reroute
`+1V8_SYN` and `+3V3_SYN`, default `stall_iterations`):

| Build | Routed | +3V3_SYN | Passes | Expansions | Sound |
|---|---:|---|---:|---:|---|
| main | 5/6 | open | 7 | 1,114,844 | yes |
| merged head | 6/6 | complete, 1 via | 5 | 36,919 | yes |
| head, padding back | 6/6 | complete | 5 | 36,919 | no (padding without the exact check) |
| head, rim check off | 5/6 | open | 7 | 1,127,292 | yes |
| head, diagonal check off | 6/6 | complete | 5 | 36,943 | yes |
| head, rim and diagonal off | 5/6 | open | 7 | 1,114,844 | yes |

The exact rim check is the cause: with it off the stall returns, and with rim and diagonal off the
expansions equal main's. The 6/6 result's smallest gap between nets is 167.4 µm (a +3V3_SYN pad
against a +1V8_SYN track) against the 150 µm rule; main's 5/6 result has 175.0 µm.

### No other stall in item 14's fixtures

Each fixture with its reroute set and with every net, at the default `stall_iterations` and at 0:

| Fixture | main default / 0 | merged head default / 0 |
|---|---|---|
| interf_u DONE (3 nets / all) | 4/4, 4/4 / 3/4, 3/4 | same |
| interf_u MA10 (3 nets / all) | 4/4, 4/4 / 3/4, 3/4 | same |
| StickHub blocked, 2 nets | **5/6**, 6/6 | 6/6, 6/6 |
| StickHub seeded, 2 nets | **5/6**, 6/6 | 6/6, 6/6 |
| StickHub free, all nets | **5/6**, 6/6 | 6/6, 6/6 |
| StickHub blocked or seeded, all nets | 4/6, 4/6 | same |
| rollback impossible | 2/3, 2/3 | same |

Every stall main shows is at the StickHub corner, and the merged head has none. The real-board
case the control mirrors (`e_tests.json` `plus3v3`) needs the board HyperRoute routed in that
study, which is not in the repository; it was not run.

## The rejected-seed tests on this branch (needs Lee)

The old router test "a rejected seed launches the whole-net fallback" and its CLI twin needed the
endgame to refuse a legal seed. On this branch they are replaced by two cases on the fixture with
only W's class clearance changed, values measured in the sweep above:

| Case | W clearance | Asserted |
|---|---:|---|
| a legal seed is kept | 740 µm | seed tried and kept, no whole-net call, no launch interval, phase expansions equal the seed's, 5/5, T and W copper-connected, `verify_routes` empty |
| with no clean seed, the whole net is routed | 760 µm | no seed, the whole net routed and kept, phase expansions equal the whole net's, 5/5, T and W copper-connected, `verify_routes` empty |

760 µm is the first value of the sweep above the 750 µm gap, so the same first connection breaks
the rule; 780 µm gives the same result. The CLI test asserts the same two choices in the report,
5/5 routed and no net dropped by the verifier, and that `--profile-endgame` leaves the session
unchanged. On this fixture the report can no longer show both calls with a launch interval
(`seed_to_fallback_ns`); the code that writes them stays. Both cases were measured with the
command line on `0782394`; the tests themselves were not run on the PC (it is reserved), only by
hosted CI.

**The refused-seed branch.** `settle_conflicts` (`src/router_endgame.cpp`, the `attempt` lambda
at line 66 and the whole-net call at line 79) undoes a seeded result when `introduced_conflicts`
finds a conflict, then routes the whole net. In the endgame the search is hard, and on this branch
it refuses every cell that check would count, so the reading above says the branch is not reached;
a failed reroute leaves a pad open instead. This is not proved. The cheapest evidence: a counter
of the times a seeded attempt is undone, written to the report and read once over the 29 boards
during the PC record run. Proposed, not implemented.
