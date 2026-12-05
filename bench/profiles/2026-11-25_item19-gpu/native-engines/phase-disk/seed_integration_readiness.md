# First-seed integration readiness · 28 November 2026

The item 34 sparse return, item 36 coupled seed policy and item 37 empty-queue handback build together. All **384** offline trials reproduced the original ledger byte for byte. They cover 24 distinct first commands from video, with 48 trials for each of the eight switch combinations. Experiment 38 still owns the feature selection. This image is a preselection build.

## Reproduce

From this directory, use Python 3.10+, CMake 3.20+, Clang with ASan and UBSan, and POSIX `patch`. Supply a new directory for the build. The default command reopens the pins and ledger. The second extracts the source, applies the overlay with zero fuzz, checks the complete 110-file tree, builds the Release router and linked fixture, then executes the offline fixtures and compares every CSV byte.

```sh
python3 -B seed_integration_readiness.py
python3 -B seed_integration_readiness.py --replay "$(mktemp -d)/replay"
```

The inputs come from commit `169076c1f23b5cd71bcf4c11661abb7af370483f`. The patch applies to `source/` inside `seed_request_packing.zip`. It includes the tested C++ fixture and its build target. The two original Mac builds produced the same source hashes and ledger. One original Release executable had SHA-256 `cc1a931d30c9fd28a03009620f9745c5f9d6306a4a497381cc174426b2e9fd27`. The portable reproduction checks the source and outputs. The tested Mac environment used Apple Clang 21.0.0, CMake 4.5.1 and Python 3.15.2. [Input and output pins](seed_integration_readiness_pins.json) · [Composed source hashes](seed_integration_readiness_source.json) · [Overlay and fixture](seed_integration_readiness.patch) · [Replay driver](seed_integration_readiness.py) · [Original ledger](seed_integration_readiness.csv)

## What the controls exercise

Each fixture process reads `HR_PACKED_RETURN`, `HR_COUPLED_SEED_POLICY` and `HR_HOST_HANDBACK` independently. The value `1` enables a switch. The replay uses explicit `0` for each disabled switch. For each window, the ledger's `full` rows cover all eight settings. With coupling enabled on that arm, only selected tiles available in the original capture can be supplied. The `ring` rows use the original policy. The `selected81` rows supply the complete selected directory captured by the earlier item 36 route. Each additional directory has both codec and handback settings.

- Switching codecs changes the returned packet. The host decodes the same proposal and preserves the audit and retired host state.
- With one visible key and an external floor, the same synthetic input returns one pop and a zero request mask under every setting. The original kernel reports empty when the local heap drains. The coupled kernel reports the external minimum. A separate compiled selector reproduces the selected keys and directory for each of the 24 captured entries.
- Window 20,316 distinguishes handback on the original full directory. Both arms retire 348 rows. Enabling handback retires the empty queue without replaying offers. With all 81 selected tiles the command stops after 334 rows and resumes scalar work. The fixture uses the guarded row helpers for partial replay in both handback settings. Its switch controls the fast empty exit. The separate legacy and guarded branches in the live search caller have build coverage here.

## Focused coverage for experiment 41

| Case | Witness in this build |
|---|---|
| Queue ties | Equal priority with distinct node IDs, equal combined keys at the external floor, and the archived 75/76-key capacity boundary in window 13,982. |
| Empty masks | A one-pop synthetic command returns mask zero under all eight settings. The sparse codec fixture also round-trips zero rows and zero mask bytes among 480 maximum-width rows. |
| Denials | Window 4,956 retires 222 of 480 rows under the full directory. Both codecs reproduce the cut, surviving queue and committed host state. The host guard separately rejects a zero-accepted complete exit. Synthetic first- and last-request denials from the [rollback study](test_seed_rollback.py) belong to its Python certificate verifier. |
| Invalidation | Changing the window, net, map epoch, stage or other captured world fields blocks retirement before side effects. The native blocker-cache fixture stays cold after a stale return. The older coarse rekey capture retains 2 of 343 rows and rejects the next old-stage row. That fixture loads the captured proposal directly. |
| Stale generation | The kernel stops on a queued node with a stale generation or unavailable parent generation after one valid row. The host also rejects a reply after a generation change. |
| Early exits | The original directory proves an empty exit at 20,316. Clipping interrupts a partially written row and discards its writes. The selected directory at 16,982 stops before the goal after 269 rows. Successful path return remains with the scalar caller. |

**Prerequisite for closing 41.** Item 38 must select the experiment against the complete-process and phase evidence from 30, 32 and 33. Item 39 must then pin the selected image and its independent controls, including the decision on item 35 retained state. Replay the focused cases against that exact composition. If retained state enters the image, its integrated cache also needs net/generation/occupancy changes, eviction and rejected-prefix checks. If successful goal handback enters, exercise returned path and counter effects on the selected image. The archived image implements the empty exit.

The 384 rows execute the portable packet adapter and host fixture. Coverage ends at those command boundaries. Item 40 owns the full combined-image video route and scalar comparison, and item 42 owns its fresh KiCad import. The earlier item 36 route checked all 22,410 ordered video windows and supplied the 81-tile inputs for these 24 commands. [Experiment dependencies](../../WORK_PLAN.md) · [Item 36 route](seed_coupled_route.md)
