# Cadence OrCAD X & Allegro X Clean-Room Gap Audit Synthesis (2026-12-30)

Two independent clean-room Parallel CLI deep-research audits (Antigravity Neon 4 High: `18` Parallel CLI executions, `116` unique URLs, `48` capabilities, `12` net-new proposals; Codex Faradyne Astra 6.3 High: `60` advanced searches + `22` extraction batches, `132` cited URLs, `122` capabilities, `17` net-new proposals) audited **Cadence OrCAD X & Allegro X (24.1 / 25.1 / Presto, Constraint Manager, High-Speed HDI/AiDT/Dynamic Shapes, PSpice A/D & AA, Sigrity Aurora/Clarity, DesignTrue DFx, Padstack Editor, SKILL, and Concurrent Layout / Symphony)** against HyperRoute `merge-train-29` (`fa63b816d`, `409` headers) and `docs/PLAN.md` (`370bc4542`, items `1` to `869`, plus Phase CU `870`–`874` checked separately).

No licensed Cadence software was executed and zero proprietary code, SKILL scripts, binary `.brd` internals, or rule decks were copied. Cloud-only services, telemetry, and proprietary vendor bindings stay excluded under Item `286`.

## Deduplication Map (Neon `12` + Codex `17` -> Phase CV `15` Items: `875`–`889`)

| Plan Item | Priority | Consolidated Clean-Room Scope | Source Proposals |
|---:|---|---|---|
| **875** | `P0` | Hierarchical reusable Constraint Sets (`ECSet`/`PCSet`/`SCSet`) & approved multi-channel passive-device XNet discovery | Codex `CSET`, `PASS` |
| **876** | `P0` | Rolling-window dynamic differential phase tolerance & real-time in-canvas timing/phase routing HUD | Neon `CAD-GAP-01`, Codex `HUD` |
| **877** | `P0` | Interactive multi-net auto-interactive delay/phase tuning studio (`AiDT`/`AiPT`) & coordinated BGA pin-escape diff-pair neck-down | Neon `CAD-GAP-02`, Codex `NECK` |
| **878** | `P0` | Multi-threaded `< 16 ms` deterministic incremental dynamic copper shape healing during live edits & per-instance voiding overrides | Neon `CAD-GAP-06`, Codex `FILL` |
| **879** | `P0` | Editable 2D/3D 4-way orientation DFA package-class spacing matrix & live drag-time DFA clearance halos | Neon `CAD-GAP-08`, Codex `DFA` |
| **880** | `P0` | Continuous in-routing live DFx engine (acid traps, copper/solder-mask slivers, silkscreen-over-pad, starved thermals & ICT probe clearance) | Codex `DFLIVE` |
| **881** | `P0` | Clean-room programmable CAD extension platform (typed PCB/schematic DOM API, user-registered custom live DRC hooks, declarative scripted UI forms/wizards & `.hrscr` command record/replay) | Neon `CAD-GAP-03`, Codex `EXT` |
| **882** | `P1` | Interactive reusable multi-layer HDI via-structure templates (stacked/staggered microvia, VIPPO, return vias) & dynamic layer-pair switching constraints | Neon `CAD-GAP-04`, Codex `VIA` |
| **883** | `P1` | Interactive freehand scribble, contour-hug & multi-trace trunk/bus bundle routing studio between escape fronts | Neon `CAD-GAP-05`, Codex `PATH` |
| **884** | `P1` | Deterministic SPICE worst-case sensitivity, Extreme-Value/RSS corner analyzer, model-stepping what-if & multi-objective E-series parametric optimizer | Neon `CAD-GAP-07`, Codex `WCA`, `OPT` |
| **885** | `P1` | In-canvas continuous color-coded `Z0` impedance, NEXT/FEXT crosstalk & return-path discontinuity heatmap overlays with selected-route 3D cross-probing | Neon `CAD-GAP-12`, Codex `MAP` |
| **886** | `P1` | Standalone first-class reusable padstack library (`.hrpad`) & interactive GUI padstack editor with embedded keepouts & cross-footprint diff propagation | Neon `CAD-GAP-09`, Codex `PAD` |
| **887** | `P1` | Opt-in local-LAN / self-hosted real-time simultaneous multi-user co-routing & dynamic copper convergence engine (`0` sockets by default per Item `286`) | Neon `CAD-GAP-10`, Codex `POUR` |
| **888** | `P2` | Precision CAD command-line console (`x/y/ix/iy/iangle/pick`), user-bindable `funckey`/alias macros & configurable 2D mouse-stroke gestures | Neon `CAD-GAP-11`, Codex `CMD` |
| **889** | `P2` | Context-sensitive persistent properties inspector dock bound to active interactive tool and selection | Codex `UX` |
