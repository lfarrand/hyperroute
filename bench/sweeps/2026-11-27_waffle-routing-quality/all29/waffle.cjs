"use strict";

// Route a stripped KiCad board using the fixed-placement benchmark environment
// of Waffle 802b787. Paths are supplied by run.py; all distances are millimetres.
const fs = require("node:fs");
const path = require("node:path");
const [waffle, boardFile, settingsFile, engine, output] = process.argv.slice(2);
if (!["v1", "v2"].includes(engine)) throw Error("Select v1 or v2");

globalThis.__waffleUUIDSeed = "00000000000000000001";
const runtime = require(path.join(waffle, "tests/fixed-placement-routing/runtime.cjs"));
Date.now = () => 1800000000000 + Math.floor(performance.now());
const {appFile} = require(path.join(waffle, "tests/support/app-source-paths.cjs"));
for (const module of ["board-shape-sources", "import-kicad", "geometry"]) {
  require(appFile(module + ".js"));
}

const stem = boardFile.slice(0, -".kicad_pcb".length);
const files = [".kicad_pcb", ".kicad_pro", ".kicad_dru"]
  .map(suffix => stem + suffix)
  .filter(file => fs.existsSync(file))
  .map(file => ({name: path.basename(file), bytes: new Uint8Array(fs.readFileSync(file))}));
const imported = AtriumImportFormats.readSet(files);
const project = Atrium.project(path.basename(stem));
project.documents = imported.flatMap(result => result.documents || []);
project.library = imported.flatMap(result => result.library || []);
AtriumImportLink.reconcile(project, project.documents);
const board = project.documents[0];
const definitions = runtime.definitions(project);
if (board.sourceRules?.length) AtriumImportRules.apply(board, project, definitions);

const sizes = JSON.parse(fs.readFileSync(settingsFile, "utf8"));
const options = {project, ...sizes};
if (sizes.multipleClasses) {
  for (const key of ["width", "viaDiameter", "viaDrill"]) delete options[key];
}
const classic = AtriumAutorouter;
const prep = classic.prepare(board, definitions, options);
const audit = {
  layers: sizes.layers,
  nets: prep.netNames.map((net, i) => ({net, ...prep.job.nets[i]})),
  terminals: prep.job.terms.length,
  connections: prep.job.conns.length,
  notes: board.notes
};
runtime.resetClock();
const multilayer = sizes.layers.length > 2;
const plan = engine === "v2"
  ? AtriumAutorouterV2.routeBoard(board, definitions, options)
  : classic.routeBoard(board, definitions, {
      ...options,
      fanout: multilayer,
      fanoutOptions: {auto: "bga"},
      router: classic.STRATEGIES[multilayer ? 1 : 0].router
    });
if (plan.remove?.length || plan.modify?.length || plan.add.some(item => !["track", "via"].includes(item.kind))) {
  throw Error("The proposal contains edits other than new tracks or vias");
}
fs.writeFileSync(output, JSON.stringify({audit, report: plan.report, add: plan.add}));
