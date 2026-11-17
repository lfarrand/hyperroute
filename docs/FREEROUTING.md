# Comparing with Freerouting

`tools/bench.py` can run Freerouting on the same boards with the same scoring as kicad-router.
Each board is stripped of tracks and pours, exported to DSN, routed, imported back, and checked
with `kicad-cli pcb drc` against the unrouted copy. The comparison hasn't been run here: the
development VM is not allowed to run a downloaded jar. These are the steps to run it yourself.

## What you need

- KiCad 10 with its Python module (`pcbnew`) and `kicad-cli` on the path.
- The Java version the Freerouting release asks for (`java -version` to check).
- A Freerouting release jar from <https://github.com/freerouting/freerouting/releases>.
- A build of this router (`cmake --build build`).

## Run it

```bash
python3 tools/bench.py \
  --router build/kicad-router \
  --router ~/Downloads/freerouting-X.Y.Z.jar \
  --demos --timeout 1800 --json compare.json \
  -- --time-limit-s 600
```

- Any `--router` whose path ends in `.jar` runs as Freerouting: `java -jar JAR -de in.dsn -do out.ses`.
- Options after `--` go to kicad-router only. Freerouting runs with its own defaults.
- `--timeout` (seconds per board and router) kills a run that hangs, including Java's child
  processes, and records it as a failure. Freerouting can take a long time on the 4-layer
  boards, so give it more than kicad-router's `--time-limit-s`.
- Add `--keep-pours` to keep copper pours. Both routers get them in the DSN as `plane`s;
  kicad-router is also told `--skip-net` for their nets (and fans their pads out to the pour).
- To use your own boards, list them instead of `--demos`:
  `python3 tools/bench.py --router build/kicad-router --router freerouting.jar a.kicad_pcb b.kicad_pcb`.

The table on stdout has one row per board and router: connections routed, nets complete,
time, new DRC violations and unconnected items after routing. `compare.json` holds the full
detail: per-router reports, the DRC report paths, and the new violations themselves.

## Reading the results

- **New DRC violations** must be 0 for a result to count. A router that routes more but
  breaks DRC hasn't won.
- **Unconnected after** is KiCad's own count. It is the best single measure of completeness,
  since both routers are scored the same way.
- **Time** is the router alone, without export, import or DRC. Freerouting's time includes JVM
  start-up (a second or two).
- kicad-router's output is deterministic: the same build gives the same routes on every run
  and for any `--threads`, unless a time limit cuts the run short. Freerouting's optimiser
  isn't, so run it more than once on a board if a difference looks small.

## Sharing results

Commit `compare.json` and the table to `docs/BENCHMARKS.md` under a new heading with the date,
the KiCad version, the Freerouting version and the machine.
