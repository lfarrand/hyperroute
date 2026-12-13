# Pass 3, `Net-(D1-Pad4)`: why the candidate leaves the control's path

Board: `orangecrab_ext_pll` (KRT corpus). Control: the archived control DSN of hosted run
45345672034 (no pad floors). Candidate: that run's PR #100 DSN (six `HR_PAD_V1` floors of
375 um, one per fiducial). Both routed by one binary: source `3cc3823` plus the `const`
read-only hooks of `tools/pass3_diag_patch.py` (`diag-instrumentation.patch`), Clang 23.1.6,
`-ffp-contract=off`, `--large-pages --threads 2`, on Lee's PC, 2026-11-24. KiCad was not used.
No timing is claimed.

## Finding

**The candidate is right to refuse the control's path.** In pass 3 the control routes
`Net-(D1-Pad4)` with a through via at (137450, -98450) um (grid cell 32, 162, F.Cu to In1.Cu).
The via's 600 um ring is on every layer, B.Cu too. FID1 is a 750 um pad on B.Cu at
(137427, -97425) um, with a local clearance of 0.375 mm in the board file.

- Centre to centre: 1025.258 um. Copper gap: 1025.258 - 300 - 375 = **350.258 um**.
- FID1's own floor is **375 um** (the router asks 385 um, with its 10 um margin).
  The via is 24.7 um inside KiCad's rule. Hole gap: 500.258 um (no problem).
- It is the only element of the control's 26-node path within 385 um of any of the six
  floored pads; the next nearest is the other via, 1244 um from FID1.
- At pass-3 entry the two runs hold the same state along that path (0 differences in
  count, history and occupancy); passes 1 and 2 of this net are the same. The via is the
  one new refusal (0 edges).

The control's final session does not keep that via (its two `Net-(D1-Pad4)` vias are
1608 and 1244 um from FID1), so the control has no FID1 violation at the end either. The
refusal is the per-pad floor doing its job; it only changes the negotiation's path from
pass 3 on.

## `trace_ok=False` is a false alarm

The driver compares the route reports with the archived hosted ones. Expansions,
searches, iterations, routed counts and every `work` counter match exactly
(256,191,093 control, 202,475,449 candidate), and the session hashes match. What differs:
seconds, per-worker busy seconds, file paths, and `pool_stolen` in 2 to 4 phases.
`pool_stolen` counts tasks one worker took from another's queue; it depends on thread
timing, and only the report reads it (`router.cpp`, `scheduler.hpp`). The driver's
`strip_volatile` drops keys holding "second" or "miss" but not `pool_stolen`, so it flags
the phases. Nothing that depends on the route differs. No re-run was needed.

## What is still unknown

- Why this one refusal ends with 10 fewer routed connections (508 vs 518 of 760) and 15
  `ECP5_VREF` opens instead of 4. That is the negotiation's later course, not a clearance
  error; this diagnostic does not trace it.
- Whether a different via site for this net, legal under the floor, was within reach of a
  better search: not tested.

## Files

- `verify.txt`: output of `tools/orangecrab_pass3_d1pad4_verify.py`, an independent check
  that reads the board, the DSN and the saved outputs and shares no code with the driver.
- `pass3-d1pad4-summary.{md,json}`, `diag.log`: the driver's own output.
- `*_d1pad4_passes1to3.ndjson`, `*_eval_ctrl_pass3.json`, `ctrl_pass3_nodes.txt`: the hooks' dumps.
- `*.command.json`, `*.router.stdout.txt`: the three router runs.
- `outputs.sha256`: sessions, route reports, binary, patch and driver section. The sessions
  and reports themselves stay in `D:\hr-analysis\orangecrab-815c83b\pass3-win\out`.
- `provenance.txt`, `build.log`, `diag-instrumentation.patch`: how the binary was built.
  The hashes in `provenance.txt` and `outputs.sha256` are of the files on disk, with CRLF line
  ends. Git stores text with LF, so the committed patch hashes to
  `5e0e0daacc53601fa70825caaa2ad63b40f50d57112c760bd9ddc796468d8a03`: the same bytes as
  `git diff` in the `3cc3823` checkout the binary was built from.
