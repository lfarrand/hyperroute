# Working data of plan item 24's study (unfinished, not for merging)

Kept on this scratch branch so the work is not lost: the session that ran the study stopped on
2026-11-19 at about 21:10 UTC, before it wrote anything up. Nothing here has been reviewed.

- Produced on the 2-core cloud VM, 2026-11-19, with the router of `main` `f8c6c7b`
  (`/tmp/hr-build/hyperroute`) and pcb-routing built by `tools/other_routers.py`, under the
  machine lock described in that evening's notes. Timings are not benchmark figures.
- `interf.md`, `coldfire.md`: output of `tools/compare_routes.py` (on the branch
  `item-24-differential-study`) for the two boards. `*.cmp.json`, `*.routes.json`: its data.
- `hr-*.json`, `dev-hr-*.json`, `hr-*.err`: HyperRoute's runs (interf_u, coldfire, video), with
  `--explain-unrouted` where the name says so.
- `e-*`, `t1-*` named files and `scripts/`: the session's own experiments (re-routing single
  connections, margin checks). What each was meant to show was not recorded: read the script
  before relying on its output.
- The routed boards themselves are not here (they stay out of the repository).

Do not cite a figure from this folder without re-deriving it.
