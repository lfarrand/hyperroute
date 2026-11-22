// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
// Runs tscircuit's autorouter on a SimpleRouteJson file (tools/tscircuit_bridge.py writes it and
// reads the answer). Usage: node tscircuit_run.mjs INSTALL_DIR srj.json out.json SECONDS
// INSTALL_DIR is a folder where `npm install @tscircuit/capacity-autorouter` was run.
import { readFileSync, writeFileSync } from "node:fs"
import { createRequire } from "node:module"
import { pathToFileURL } from "node:url"
import path from "node:path"

const [installDir, srjPath, outPath, seconds] = process.argv.slice(2)
const out = { solved: false, failed: false, error: null, seconds: 0, traces: [] }
const t0 = Date.now()
try {
  const require = createRequire(path.join(installDir, "package.json"))
  const entry = require.resolve("@tscircuit/capacity-autorouter")
  const { AutoroutingPipelineSolver } = await import(pathToFileURL(entry).href)
  const solver = new AutoroutingPipelineSolver(JSON.parse(readFileSync(srjPath, "utf8")))
  const limit = Number(seconds)
  const deadline = limit > 0 ? t0 + limit * 1000 : Infinity  // 0 or less: no limit
  let steps = 0
  // The clock is read every 64 steps: a step is short, and the limit is in seconds.
  while (!solver.solved && !solver.failed) {
    solver.step()
    if ((++steps & 63) === 0 && Date.now() > deadline) break
  }
  out.solved = Boolean(solver.solved)
  out.failed = Boolean(solver.failed)
  out.error = solver.error ? String(solver.error) : solver.solved || solver.failed ? null : "time limit"
  if (solver.solved) out.traces = solver.getOutputSimplifiedPcbTraces()
} catch (e) {
  out.failed = true
  out.error = String(e && e.message ? e.message : e)
}
out.seconds = (Date.now() - t0) / 1000
writeFileSync(outPath, JSON.stringify(out))
process.exit(out.solved ? 0 : 2)
