// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
// node tests/scene_2d.mjs <kr_tests> [offline.html]
import {execFileSync} from 'node:child_process';
import {writeFileSync} from 'node:fs';

const output = execFileSync(process.argv[2], ['[scene_2d]'], {
  encoding:'utf8', env:{...process.env, KR_EMIT_2D:'1'}
});
const script = output.split('// BEGIN HR2D')[1]?.split('// END HR2D')[0];
if (!script || !output.includes('// END HR2D')) throw Error('Missing 2D scene fixtures');

function run() {
  let valid = 0, rejected = 0;
  function equal(actual, expected) {
    if (JSON.stringify(actual) !== JSON.stringify(expected))
      throw Error(JSON.stringify({actual, expected}));
  }
  function verify(ok, raw) {
    // Use an unaligned subarray. Neither reader can depend on pointer alignment.
    const bytes = Uint8Array.from([0, ...raw, 0]).subarray(1, raw.length + 1);
    const target = typeof document === 'undefined' ? null : document.createElement('canvas').getContext('2d');
    if (!ok) {
      let displayed = false;
      try {
        if (target) HR2D.paint(bytes, target, () => { displayed = true; });
        else HR2D.decode(bytes);
      } catch (error) {
        if (displayed || error instanceof RangeError) throw error;
        ++rejected;
        return;
      }
      throw Error('Invalid scene accepted at index ' + rejected);
    }
    const scene = HR2D.decode(bytes);
    ++valid;
    if (valid === 3) {
      equal(scene.layers, [{id:'empty',opacity:255,ends:[0,0,0,0,0]}]);
      equal([scene.objects.length, scene.primitives.length, scene.coordinates.length], [0,0,0]);
      return;
    }
    const sheet = valid === 2, none = 0xffffffff;
    equal([scene.view, String(scene.revision), scene.tolerance_nm], [Number(sheet), '18364758544493064720', 500]);
    equal(scene.instances.map(i => [i.id, i.parent]), sheet ? [['/',none],['/a',0],['/b',0]] : []);
    equal(scene.objects.map(o => [o.id,o.instance,o.parent]),
          sheet ? [['U1',1,none],['P1',1,0],['U1',2,none]] : [['U1',none,none],['P1',none,0],['Z1',none,none]]);
    equal(scene.layers, [{id:sheet?'wires':'B.Cu',opacity:128,ends:[1,2,3,3,3]},
                         {id:sheet?'notes':'F.Cu',opacity:255,ends:[3,6,7,8,9]}]);
    equal(scene.primitives.map(p => [p.object,p.shape,p.first,p.count]),
          [[2,0,0,8],[1,2,8,6],[2,0,14,8],[1,1,22,3],[0,3,25,5],[1,4,30,7],[1,1,37,3],[0,5,40,4],[0,6,44,6]]);
    equal([...scene.coordinates], [-10,-10,10,-10,10,10,-10,10, 0,0,10,6,3,45000, -3,-3,3,-3,3,3,-3,3,
                                 0,0,5, 0,0,3,4,1, 1,1,2,3,4,1,2, 0,0,2, 5,5,8,-90000, 10,20,300,150,2,1]);
    equal(scene.primitives[7].label, '1 \u03a9');
    equal([...scene.primitives[8].rgba], [255,0,3,255,7,0,128,0]);
    if (target) {
      const starts = [];
      HR2D.paint(bytes, target, (ctx, data, layer, start) => {
        starts.push(start);
        if (layer === data.layers[0]) {
          ctx.rect(0,0,2,1);
          ctx.fill();
          ctx.fillRect(1,0,1,1);
        } else {
          ctx.fill(); // An empty second layer must not reuse the previous path.
        }
      });
      equal(starts, [0,3]);
      equal([...target.getImageData(0,0,2,1).data], [0,0,0,128,0,0,0,128]);
      equal(target.globalAlpha, 1);
    }
    bytes.fill(0);
    equal([...scene.primitives[8].rgba], [255,0,3,255,7,0,128,0]);
  }
  // FIXTURES
  if (valid !== 3 || rejected < 50) throw Error('Incomplete fixture set');
  return 'PASS ' + valid + ' valid, ' + rejected + ' rejected';
}

const source = '(' + run.toString().replace('// FIXTURES', () => script) + ')()';
console.log(Function('return ' + source)());
if (process.argv[3]) {
  writeFileSync(process.argv[3], '<!doctype html><meta charset="utf-8"><body>FAIL<script>' +
    'document.body.textContent = ' + source + '</script>');
}
