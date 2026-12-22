# Replaying the 29-board Waffle comparison

The input set is the eight installed KiCad demos selected by `tools/bench.py` and the 21 entries in the KRT corpus manifest. Each engine gets a fresh copy of the same stripped placement, with tracks, vias and pours removed. Routing keepouts and companion project rules follow the board. KiCad 10.0.8 judges connectivity and new error-severity DRC violations. All three routing calls run sequentially with the repository benchmark's 1,200-second outer cap per board and engine.

## Inputs

- HyperRoute Release binary built from `e53a43c856e7f8e1dd733252dddd7ff86797f5ca`.
- Clean Waffle checkout at `802b78717001aceebf57bb218be16cc035b008c9`, Node 22.16.0 and the Waffle fixed-placement benchmark's logical clock. The adapter supplies reproducible UUID entropy for this revision. [Waffle routing code](https://github.com/YutingXu/waffle-eda/blob/802b78717001aceebf57bb218be16cc035b008c9/app/pcb/autorouter-v2.js)
- KiCad 10.0.8 with its demos, Python module and `kicad-cli` on PATH. The study ran on Windows with the Ryzen 9 5950X and LLVM-MinGW 20251118. No figure in the comparison measures speed.

From the HyperRoute checkout, with KiCad’s Python interpreter selected, run the following as one command. On Windows use the repository’s hidden-console wrapper as shown. All paths after the options refer to the local installations.

```text
python tools/hidden.py python bench/sweeps/2026-11-27_waffle-routing-quality/all29/run.py --demos PATH_TO_KICAD_DEMOS --waffle PATH_TO_WAFFLE_CHECKOUT --node PATH_TO_NODE_EXECUTABLE --router PATH_TO_HYPERROUTE_EXECUTABLE --out FRESH_OUTPUT_DIRECTORY
```

Use `--boards cap_chain interf_u` to replay particular inputs. The replay writes the stripped board and DSN, Waffle proposals or HyperRoute session, native routed boards, DRC reports and per-engine scores into the output directory.

## Reading the scores

For the four diagnostic reruns, use a fresh output directory and set one option in `waffle.cjs` immediately before `classic.prepare`, for engine `v2` only. Set `options.router = {viaMinimize: false}` on flat_hierarchy and qfn_csi_underpad_diff, or `options.shove = false` on interf_u and orangecrab_ext_pll. The ordinary v2 run on each board supplies the enabled score. [Recorded control scores](controls.json)

- **Demand** counts independent pad connections on the stripped KiCad board. KiCad excludes off-board pads from both sides of the comparison. It retains all four `fb_t2q_*` manifest entries, including the two with identical source board bytes.
- **Connected** is demand minus the open connections on the final native board. Short circuits and clearance violations can coexist with a high connected count. **Clean completion** requires zero opens and zero new DRC errors. A board with no routing demand is listed as a control.
- **New DRC** counts error-severity violations by type and native object identity relative to the stripped board, including multiplicity. Pre-existing errors are recorded separately. Vias and planar track length are read from the native copper. Geometry comparisons in the findings identify where completion and DRC are equal.
- The Waffle adapter imports the stripped board and any accompanying KiCad project and custom rules, supplies board layers and base sizes, and lets Waffle resolve imported net-class overrides. KiCad 10 is newer than the importer's stated support. These scores cover the importer, rule translation, route selection and returned proposal together. A board's own new violations and its imported rule differences remain visible.
- Waffle v1 uses its fixed-placement harness's two-layer or multilayer strategy and multilayer BGA fanout. V2 uses its shipped route API. We transfer the returned KiCad-layer track vertices and through vias onto the original stripped board. The adapter rejects unsupported edit types. We apply neither Waffle's optional research cleanup of failing nets nor manual fixes. Each complete output is scored even if its own router reported a different connection count.
- A timeout or engine error without a usable output earns zero connected in the full-suite yield and counts as a missing result. DRC, via count and length are unknown for such a row. Import or scoring failures have their own status so they can be investigated separately.
