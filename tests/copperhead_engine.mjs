// Use the Copperhead build at the revision in docs/OTHER_ROUTERS.md.
import assert from 'node:assert/strict';
import { createRequire } from 'node:module';
import { readFileSync } from 'node:fs';
import { join } from 'node:path';
import { fileURLToPath, pathToFileURL } from 'node:url';

const root = process.env.COPPERHEAD_ROOT;
const load = name => import(pathToFileURL(join(root, 'dist/pcb', name + '.js')));
const Ajv = createRequire(join(root, 'package.json'))('ajv');
const { EngineRegistry, eligible } = await load('engines/registry');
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
assert.equal(manifest.networkRequirement, 'none');
function accepts(copperLayers, needs = {}) {
  return eligible(engine, { kind: 'router', copperLayers, needs, hardConstraintKinds: [] }).ok;
}
for (const n of [2, 4, 6]) assert.ok(accepts(n));
for (const n of [1, 7]) assert.ok(!accepts(n));
for (const key of ['blindBuriedVias', 'partialRouting', 'preserveExistingRoutes', 'copperZones']) {
  assert.ok(!accepts(2, { [key]: true }));
}
console.log('Copperhead discovery, schema and eligibility passed.');
