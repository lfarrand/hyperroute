// Stand-in for Waffle's fixed-placement runtime. The board file supplies the plan.
const assert = require("node:assert/strict");
let clockReset = false;
global.Atrium = {project: name => ({name})};
global.AtriumImportFormats = {readSet(files) {
  const board = JSON.parse(Buffer.from(files[0].bytes).toString());
  board.notes = files.map(file => file.name);
  return [{documents: [board]}, {library: ["part"]}];
}};
global.AtriumImportLink = {reconcile(project, documents) {
  assert.equal(project.name, "tiny");
  assert.deepEqual(project.library, ["part"]);
  assert.equal(project.documents, documents);
}};
exports.definitions = project => project.library;
global.AtriumImportRules = {apply(board) { board.notes.push("rules applied"); }};
exports.resetClock = () => { clockReset = true; };

function route(engine, board, definitions, {project, ...options}) {
  assert.equal(project.documents[0], board);
  assert.equal(definitions, project.library);
  assert.ok(clockReset);
  return {...board.plan, report: {engine, options}};
}
global.AtriumAutorouter = {
  prepare: () => ({netNames: ["GND", "VCC"], job: {
    nets: [{width: 0.1}, {width: 0.3}], terms: [1, 2, 3], conns: [1]
  }}),
  STRATEGIES: [{router: "single"}, {router: "multi"}],
  routeBoard: (...args) => route("v1", ...args)
};
global.AtriumAutorouterV2 = {routeBoard: (...args) => route("v2", ...args)};
