// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
// Use the Copperhead build at the revision in docs/OTHER_ROUTERS.md.
import assert from 'node:assert/strict';
import { createRequire } from 'node:module';
import { existsSync, mkdtempSync, readdirSync, readFileSync, writeFileSync } from 'node:fs';
import { tmpdir } from 'node:os';
import { execFileSync, spawnSync } from 'node:child_process';
import { join } from 'node:path';
import { fileURLToPath, pathToFileURL } from 'node:url';

const root = process.env.COPPERHEAD_ROOT;
const load = name => import(pathToFileURL(join(root, 'dist/pcb', name + '.js')));
const Ajv = createRequire(join(root, 'package.json'))('ajv');
const { EngineRegistry, eligible, available } = await load('engines/registry');
const registry = new EngineRegistry();
const tools = fileURLToPath(new URL('../tools/', import.meta.url));
const { rejected } = await registry.discover([tools]);
assert.deepEqual(rejected, []);
const engine = registry.get('router-hyperroute');
const manifest = await engine.plugin.manifest();
const schema = JSON.parse(readFileSync(join(root, 'schemas/pcb/EngineManifest.schema.json')));
const validate = new Ajv().compile(schema);
assert.ok(validate(manifest), JSON.stringify(validate.errors));
assert.equal(manifest.license, 'AGPL-3.0-or-later');
assert.equal(manifest.executionMode, 'process');
assert.equal(manifest.determinism, 'deterministic');
assert.equal(manifest.capabilities.minLayers, 2);
assert.equal(manifest.capabilities.maxLayers, 6);
assert.equal(manifest.capabilities.blindBuriedVias, false);
assert.equal(manifest.networkRequirement, 'none');
const jobSchema = new Ajv().compile(JSON.parse(readFileSync(join(root, 'schemas/pcb/RoutingJob.schema.json'))));
function accepts(copperLayers, needs = {}) {
  return eligible(engine, { kind: 'router', copperLayers, needs, hardConstraintKinds: [] }).ok;
}
for (const n of [2, 4, 6]) assert.ok(accepts(n));
for (const n of [1, 7]) assert.ok(!accepts(n));
for (const key of ['blindBuriedVias', 'partialRouting', 'preserveExistingRoutes', 'copperZones']) {
  assert.ok(!accepts(2, { [key]: true }));
}
console.log('Copperhead discovery, schema and eligibility passed.');

const { importBoard } = await load('ir/kicad/import');
const { makeSnapshot } = await load('ir/snapshot');
const { applyCandidate } = await load('ir/kicad/export');
const { verifyDesign } = await load('verify/index');
const fixture = join(tools, '../bench/corpus/copperhead/test/fixtures/microboards/completion/board');
const boardPath = fixture + '.kicad_pcb';
const text = readFileSync(boardPath, 'utf8');
const projectText = readFileSync(fixture + '.kicad_pro', 'utf8');
const designOf = boardText => importBoard({ boardPath, boardText, projectText }).design;
const design = designOf(text);
const scope = { netIds: null, region: null, preserveExistingRoutes: false };
const job = {
  runId: 'completion', snapshot: makeSnapshot(design, { kind: 'routing', ...scope }),
  scope, strategy: {}, hardConstraints: [], objectives: [], seed: 1,
  limits: { wallSeconds: 120, engineSeconds: 120, memoryMb: 1024 },
};

assert.ok(jobSchema(job), JSON.stringify(jobSchema.errors));
const connections = verifyDesign({ design }).metrics.unrouted_count;
assert.equal(connections, 14);
const workDir = mkdtempSync(join(tmpdir(), 'hr completion '));
const run = join(tools, 'copperhead/run');
const header = ['// SPDX-License-Identifier: AGPL-3.0-or-later', '// Copyright (C) 2026 Lee Farrand'];
assert.deepEqual(readFileSync(run, 'utf8').split(/\r?\n/, 3), ['#!/usr/bin/env node', ...header]);
assert.deepEqual(readFileSync(new URL(import.meta.url), 'utf8').split(/\r?\n/, 2), header);

for (const [option, other] of [['--job', '--out'], ['--out', '--job']]) {
  for (const args of [[], [option + '=']]) {
    const child = spawnSync(process.execPath, [run, other, 'absent.json', ...args], {
      cwd: workDir, windowsHide: true, encoding: 'utf8',
    });
    assert.equal(child.status, 1, child.stderr);
    assert.equal(child.stderr.trim(), 'Supply a file path for ' + option + '.');
  }
}

const { missingNets } = createRequire(import.meta.url)(run);
const report = {
  connections, connections_routed: connections, unrouted_nets: [], pins_not_found: [], off_board_pads: [],
};
assert.deepEqual(missingNets(report), new Set());
const invalidReport = { name: 'Error', message: 'Invalid HyperRoute report.' };
assert.throws(() => missingNets(null), invalidReport);
for (const field of ['pins_not_found', 'off_board_pads']) {
  const net = design.nets[0].name;
  assert.deepEqual(missingNets({ ...report, [field]: [{ net }] }), new Set([net]));
  const incomplete = { ...report };
  delete incomplete[field];
  for (const invalid of [incomplete, { ...report, [field]: {} }, { ...report, [field]: '' }]) {
    assert.throws(() => missingNets(invalid), invalidReport);
  }
}
console.log('Copperhead adapter headers, file paths and report fields passed.');

const ctx = { workDir, boardPath, log: console.log };
const route = input => engine.plugin.route(input, ctx);
const installed = process.env.COPPERHEAD_HYPERROUTE;
process.env.COPPERHEAD_HYPERROUTE = join(workDir, 'missing-engine');
await assert.rejects(route({ ...job, scope: { ...scope, netIds: [] } }), /full board/);
await assert.rejects(route({ ...job, scope: { ...scope, region: {} } }), /full board/);
await assert.rejects(route({ ...job, scope: { ...scope, preserveExistingRoutes: true } }), /full board/);
const preserved = structuredClone(job);
preserved.snapshot.preserved.netIds.push(design.nets[0].id);
await assert.rejects(route(preserved), /full board/);
await assert.rejects(route({ ...job, strategy: { layers: {} } }), /default board rules/);
await assert.rejects(route({ ...job, hardConstraints: [{}] }), /default board rules/);
const classes = structuredClone(job);
classes.snapshot.design.board.rules.netClasses.custom = {};
await assert.rejects(route(classes), /default board rules/);
for (const key of ['keepouts', 'cutouts']) {
  const blocked = structuredClone(job);
  blocked.snapshot.design.board[key].push({});
  await assert.rejects(route(blocked), /keepouts or cutouts/);
}
const blind = structuredClone(job);
blind.snapshot.design.routing.vias.push({ layers: ['F.Cu', 'In1.Cu'] });
await assert.rejects(route(blind), /through vias only/);
const one = structuredClone(job);
one.snapshot.design.board.layers = design.board.layers.filter(l => l.id !== 'B.Cu');
await assert.rejects(route(one), /standard copper stack/);
const duplicate = structuredClone(job);
const layers = duplicate.snapshot.design.board.layers;
layers.push(layers.find(l => l.id === 'F.Cu'));
assert.ok(jobSchema(duplicate), JSON.stringify(jobSchema.errors));
await assert.rejects(route(duplicate), /standard copper stack/);
const zone = structuredClone(job);
zone.snapshot.design.routing.zones.push({});
await assert.rejects(route(zone), /zones/);
// The DSN writer rounds to whole micrometres. Check the sizes it will emit.
for (const [size, minimum] of [
  ['trackWidthNm', 'minTrackWidthNm'],
  ['viaDiameterNm', 'minViaDiameterNm'],
  ['viaDrillNm', 'minViaDrillNm'],
]) {
  const below = structuredClone(job);
  const rules = below.snapshot.design.board.rules;
  rules[minimum] = rules[size] + 1000;
  assert.ok(jobSchema(below), JSON.stringify(jobSchema.errors));
  await assert.rejects(route(below), /project minimum/);
}
const rounded = structuredClone(job);
const sizes = rounded.snapshot.design.board.rules;
sizes.minTrackWidthNm = sizes.trackWidthNm = 250400;
await assert.rejects(route(rounded), /project minimum/);
await assert.rejects(route(job), /missing-engine.*ENOENT/);
console.log('ExternalPlugin rejected unsupported jobs and a missing executable.');

function verifyCompletion(routing) {
  assert.ok(routing.segments.length > 0);
  for (const via of routing.vias) assert.deepEqual(via.layers, ['F.Cu', 'B.Cu']);
  const routed = applyCandidate(text, design, { routing }).text;
  const verified = verifyDesign({ design: designOf(routed) });
  assert.equal(verified.metrics.routed_nets, 6);
  assert.equal(verified.metrics.unrouted_count, 0);
  assert.equal(verified.metrics.shorts, 0);
  assert.deepEqual(verified.diagnostics.filter(d => d.severity === 'error'), []);
  assert.ok(verified.gates.routing.passed);
  return routed;
}

// Parse the saved session with the IDs from this import. The design ID depends on the board path.
const { parseSes } = await load('engines/routers/freerouting/ses');
const saved = new URL('../bench/sweeps/2026-12-19_item111-engine/board.ses', import.meta.url);
const copper = parseSes(readFileSync(saved, 'utf8'), {
  copperLayers: ['F.Cu', 'B.Cu'], rules: design.board.rules,
  netIdByName: new Map(design.nets.map(n => [n.name, n.id])),
  namespace: design.designId + '/' + job.runId,
});
assert.equal(copper.segments.length, 46);
assert.equal(copper.vias.length, 1);
verifyCompletion(copper);
// Both orders of the outer layers describe a through via. Equality with each minimum is legal.
const through = structuredClone(job);
through.snapshot.design.routing.vias.push({ ...copper.vias[0], layers: ['B.Cu', 'F.Cu'] });
const rules = through.snapshot.design.board.rules;
rules.minTrackWidthNm = rules.trackWidthNm;
rules.minViaDiameterNm = rules.viaDiameterNm;
rules.minViaDrillNm = rules.viaDrillNm;
assert.ok(jobSchema(through), JSON.stringify(jobSchema.errors));
await assert.rejects(route(through), /missing-engine.*ENOENT/);
const attempts = readdirSync(workDir).filter(name => name.startsWith('hyperroute-'));
assert.equal(attempts.length, 2);
const inputs = attempts.map(name => readFileSync(join(workDir, name, 'board.dsn')));
assert.deepEqual(inputs[0], inputs[1]);
console.log('Copperhead verified the saved completion session.');

const check = new Ajv().compile(JSON.parse(readFileSync(join(root, 'schemas/pcb/RoutingResult.schema.json'))));
if (process.argv.includes('--live')) {
  assert.ok(installed, 'Set COPPERHEAD_HYPERROUTE for the live test.');
  process.env.COPPERHEAD_HYPERROUTE = installed;
  assert.deepEqual(await available(engine), { ok: true, missing: [] });
  const cli = (...args) => execFileSync('kicad-cli', args, { cwd: workDir, windowsHide: true, encoding: 'utf8' });
  assert.equal(cli('version').trim(), '10.0.9');
  console.log('Completion artifacts', workDir);
  const result = await route(job);
  assert.ok(check(result), JSON.stringify(check.errors));
  assert.equal(result.status, 'complete');
  assert.equal(result.provenance.exitCode, 0);
  assert.equal(result.provenance.engineId, manifest.id);
  assert.equal(result.provenance.adapterVersion, manifest.adapterVersion);
  assert.deepEqual(result.unroutedNetIds, []);
  const repeat = await route(job);
  assert.ok(check(repeat), JSON.stringify(check.errors));
  assert.equal(repeat.provenance.exitCode, 0);
  for (const key of ['status', 'segments', 'arcs', 'vias', 'unroutedNetIds']) {
    assert.deepEqual(repeat[key], result[key]);
  }
  const sessions = readdirSync(workDir).filter(name => name.startsWith('hyperroute-'))
    .map(name => join(workDir, name, 'board.ses')).filter(file => existsSync(file));
  assert.equal(sessions.length, 2);
  assert.deepEqual(readFileSync(sessions[0]), readFileSync(sessions[1]));
  const routed = verifyCompletion(result);
  writeFileSync(join(workDir, 'board.kicad_pcb'), routed);
  writeFileSync(join(workDir, 'board.kicad_pro'), projectText);
  cli('pcb', 'drc', '--format', 'json', '-o', 'drc.json', 'board.kicad_pcb');
  const drc = JSON.parse(readFileSync(join(workDir, 'drc.json')));
  assert.deepEqual(drc.unconnected_items, []);
  assert.deepEqual(drc.violations, []);
  console.log('Two equal routes. Copperhead and KiCad passed.', workDir);
}
