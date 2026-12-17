# Sculta (asked for as "forma"): what a 3D modelling engine has that HyperRoute could copy

Read on 2026-12-16 against `main` = `d59a3ce9`. Lee asked for it: "research these two tools for any
functionality that we can copy for Hyper Route".

- **Source:** `wrong-nebula/forma` now redirects to `wrong-nebula/sculta`. Read at commit
  `bdf85539a2b458ba50e2acd92ec8a15d3bbc048b`, 460 files, Rust. Its files call it Sculta: "a ~1.7 MB
  native / ~0.8 MB WASM pure-Rust headless 3D polyhedral modeling engine built for AI agents"
  (`README.md:3`).
- **Licence:** `GPL-3.0-or-later` (`Cargo.toml:24`; `README.md:332`). The items in the plan take
  ideas only and write their own code.
- **How it was read:** a read-only session read the clone as text. Nothing in it was run, built or
  installed. Paths below that start with `S/` are in the clone; all others are in this repository.
- **Nothing in it is about circuit boards.** The only mentions are two comments that name a PCB as
  a flat sheet (`S/crates/sculta-core/src/invariants.rs:546,587`). No 3D feature is worth copying:
  KiCad exports the 3D model of the board that HyperRoute writes. What carries over is engineering
  practice.
- **Its speed, size, fuzz and determinism figures are its own statements.** None was reproduced.
- **Checked by hand afterwards, in this repository:** an unknown option prints the whole usage text
  (`src/cli.cpp:2076`); `std::unordered_` is on 56 lines in 15 files of `src` and `include`, and no
  test or build option varies the hash; 19 tracked files outside `bench/corpus` hold a user-home
  path; the audit's finding names (`src/board_audit.cpp:44-55`) are in no file under `docs` nor in
  `README.md`; the drill audit has a minimum and a maximum only (`include/kr/teardrops.hpp:185-188`)
  while the board's thickness is read (`include/kr/kicad_pcb.hpp:110`); every caller of
  `verify_routes` checks the whole board. **In the clone:** the licence line, the local-path
  script, the finding-code test, the machining checks and the hash-seed comment quoted below.

[docs/PLAN.md](../../PLAN.md), section 1 ("2026-12-16 (night)") says what became items 158 to 161 and
what did not.

## Feature by feature

| Feature or technique | Where in Sculta | What HyperRoute has | Verdict |
|---|---|---|---|
| STEP, GLB, 3MF and STL export; extrusion of a profile with holes | `S/crates/sculta-core/src/export.rs:800,1880,2082,2568`; `curves.rs:393` | Nothing; it writes `.kicad_pcb` | Out of scope |
| STEP import with an assembly tree | `S/crates/sculta-cad/src/step_import.rs:1-12` | No part height or 3D-model field | Out of scope |
| 3D clearance and contact classes | `S/crates/sculta-core/src/spatial.rs:542,598,731` | 2D courtyard overlap with a touch tolerance, `src/placement_io.cpp:748` | Out of scope: a height check would be a 2D overlap plus a comparison of heights, and no height is held |
| A software PNG renderer and an SVG blueprint | `S/crates/sculta-core/src/render.rs:1-6,1523,2148` | An inline-SVG report (`tools/visual_report.py`) and a WebGL viewer (`src/live_view_3d.cpp`) | Already built |
| Mesh booleans, triangulation, repair | `S/crates/sculta-core/src/boolean.rs:1-21`; `cdt.rs:1-5` | Not applicable | Out of scope |
| Robustness by plain `f64`, tolerances, a fixed table of nudges and a ladder of fallbacks | `boolean.rs:33,1080-1083,6042-6048`; `cdt.rs:14-27` | A stated tolerance policy, `include/kr/geometry.hpp:19-26` | Already built |
| The same operand order every time, for bit-identical results | `boolean.rs:1062-1078` | `segments_intersect` depends on the order of its arguments, `src/geometry.cpp:92-116` | Gap on item 97 |
| A certificate keyed by a fingerprint of the geometry, so that only new pairs are checked | `boolean.rs:7307-7318`; `mesh.rs:594-605,748-764` | The whole board is verified on every call, `src/verify.cpp:554` | Kept for later |
| An exact integer oracle inside a fuzz test | `S/crates/sculta-core/tests/box_boolean_fuzz.rs:1-14` | Planned | Already planned (item 143) |
| Differential fuzzing against a baseline binary; byte-identical exports | `S/bench/csg_fuzz.py:1-22`; `csg_parity.py:1-14` | `tools/determinism.py` and the A/B benchmark tools | Already built |
| Hash-order leaks shown by a fresh hash seed per map | `S/crates/sculta-core/tests/fuzz_invariants.rs:615-617` | A stated rule only (`include/kr/dru_rules.hpp:12-13`); no test | Gap on item 144 |
| A table of finding codes tested against the source | `S/crates/sculta-core/tests/lint_codes_doc.rs:1-46`; `S/docs/reference/cli.md:80-102` | Options only, `tools/check_options.py`; the finding names are in no document | New: item 159 |
| "Did you mean" and one-line usage errors | `S/crates/sculta-lang/src/pipeline.rs:548-595`; `export.rs:2802-2822`; `S/crates/sculta-cli/src/main.rs:558` | The whole usage text is printed, `src/cli.cpp:2076`; no suggestion | New: item 160 |
| Documented and tested exit codes | `S/docs/reference/cli.md:71-78` | `src/cli.cpp:291-293` | Already built |
| One JSON object even on failure | `S/crates/sculta-cli/tests/cli_exit_codes.rs:43-48` | A failure is text on standard error; "1 error (nothing written)" | Gap on item 104, Lee's decision |
| A CI guard against tracked home paths | `S/scripts/check_local_paths.py:1-46`; `S/.github/workflows/ci.yml:48-54` | None; 19 tracked files hold one | New: item 161 |
| Depth-to-diameter and inside-corner-radius checks | `S/crates/sculta-cad/src/cnc_dfm.rs:6-7,184-262` | A minimum and maximum drill only | New: item 158 |
| Snapshots, automatic rollback, undo | `S/crates/sculta-core/src/scene.rs:1249-1333` | `src/checkpoint.cpp`; items 129 and 139 | Already built |
| Schema versions and provenance in exports | `S/crates/sculta-core/src/export_opts.rs:147-171` | `schema_version` in each JSON | Already built |
| A small binary: thin LTO, strip, opt-in crates | `S/Cargo.toml:13-18,53-57` | `KR_LTO` in `CMakeLists.txt`; no size goal | Out of scope |
| An MCP server, a grammar, LLM benchmarks, retrieval | `S/crates/sculta-mcp`, `S/bench/eval_*.py`, `S/research/` | Not applicable | Out of scope |

## Not read, or not determined

- In the clone: `sculta-print` beyond its profile structs; the bodies of `ops.rs`, `features.rs`,
  `uv*.rs`, `deform.rs`, `remesh.rs` and `step_brep.rs`; the MCP, server and WASM crates; most of
  `tests/*.tear.ts`; the benchmark scripts beyond their headers.
- Whether the order of any unordered container in HyperRoute reaches its output. Item 144's added
  test is what would find out.
- How much of a run the whole-board verifier takes. It runs a few times per run in the default
  path; the callers that loop over it (`src/gpu_mis.cpp`, `src/conflict_sat.cpp`) are libraries that
  no routing phase calls yet (items 82 and 83).
