// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand

namespace kr::detail {

const char* scene_2d_js() {
    return R"HR2D(
globalThis.HR2D = (() => {
  'use strict';
  function check(ok, message) {
    if (!ok) throw new Error(message);
  }

  function decode(bytes) {
    check(bytes instanceof Uint8Array && bytes.buffer instanceof ArrayBuffer &&
          bytes.length >= 56 && bytes.length <= 64 * 1024 * 1024, 'Invalid scene length');
    const view = new DataView(bytes.buffer, bytes.byteOffset, bytes.length);
    const word = i => view.getUint32(4 * i, true);
    const none = 0xffffffff;
    check(word(0) === 0x44325248 && word(1) === 1 && word(2) <= 1 && word(3) === 1 && word(6),
          'Invalid scene header');
    const ni = word(7), no = word(8), nl = word(9), np = word(10);
    const nc = word(11), nt = word(12), nb = word(13);
    check(ni <= 4096 && no <= 262144 && nl && nl <= 1024 && np <= 262144 &&
          nc <= 8388608 && nt <= 8388608 && nb <= 33554432, 'Invalid scene counts');
    const objectsAt = 14 + 2 * ni, layersAt = objectsAt + 3 * no;
    const primitivesAt = layersAt + 7 * nl, coordsAt = primitivesAt + 5 * np;
    const textAt = 4 * (coordsAt + nc), pixelsAt = textAt + nt;
    check(pixelsAt + nb === bytes.length && (word(2) === 1) === (ni !== 0), 'Invalid scene layout');

    // Validate all ranges and links before allocating the result arrays.
    let text = textAt, pixels = pixelsAt, coord = 0, index = 0;
    function span(n) {
      check(n && n <= 65536 && text + n <= pixelsAt, 'Invalid scene text');
      text += n;
    }
    for (let i = 0; i < ni; ++i) {
      span(word(14 + i * 2));
      const parent = word(15 + i * 2);
      check(i ? parent < i : parent === none, 'Invalid sheet parent');
    }
    for (let i = 0; i < no; ++i) {
      const at = objectsAt + 3 * i;
      span(word(at));
      const instance = word(at + 1), parent = word(at + 2);
      check(ni ? instance < ni : instance === none, 'Invalid sheet instance');
      check(parent === none || (parent < i && word(objectsAt + parent * 3 + 1) === instance),
            'Invalid object parent');
    }
    for (let i = 0; i < nl; ++i) span(word(layersAt + 7 * i));
    const value = k => view.getInt32(4 * (coordsAt + coord + k), true);
    for (let i = 0; i < nl; ++i) {
      const at = layersAt + 7 * i;
      check(word(at + 1) <= 255, 'Invalid layer opacity');
      for (let pass = 0; pass < 5; ++pass) {
        const end = word(at + 2 + pass);
        check(index <= end && end <= np, 'Invalid layer range');
        for (; index < end; ++index) {
          const row = primitivesAt + 5 * index;
          const shape = word(row + 1), n = word(row + 3), len = word(row + 4);
          check(word(row) < no && word(row + 2) === coord && n <= nc - coord, 'Invalid primitive reference');
          if (pass === 3) {
            check(shape === 5 && n === 4 && value(2) > 0, 'Invalid label');
            span(len);
          } else if (pass === 4) {
            check(shape === 6 && n === 6 && value(2) > 0 && value(3) > 0 && value(4) > 0 &&
                  value(5) > 0 && pixels + len <= bytes.length && 4 * value(4) * value(5) === len,
                  'Invalid image');
            pixels += len;
          } else {
            check(!len && (pass === 1 || shape === 0 || (pass === 2 && shape === 1)), 'Invalid layer shape');
            check((shape === 0 && n >= 6 && n % 2 === 0) ||
                  (shape === 1 && n === 3 && value(2) > 0) ||
                  (shape === 2 && n === 6 && value(2) > 0 && value(3) > 0 &&
                   value(4) >= 0 && value(4) <= Math.min(value(2), value(3)) / 2) ||
                  (shape === 3 && n === 5 && value(4) > 0) ||
                  (shape === 4 && n === 7 && value(6) > 0), 'Invalid scene geometry');
          }
          coord += n;
        }
      }
    }
    check(index === np && coord === nc && text === pixelsAt && pixels === bytes.length, 'Unused scene data');

    text = textAt;
    pixels = pixelsAt;
    const utf8 = new TextDecoder('utf-8', {fatal:true, ignoreBOM:true});
    function string(n) {
      const s = utf8.decode(bytes.subarray(text, text + n));
      check(!s.includes('\0'), 'Invalid scene text');
      text += n;
      return s;
    }
    const instances = [], objects = [], layers = [], primitives = [];
    const ids = new Set();
    function identity(at, scope) {
      const id = string(word(at));
      const key = scope + ':' + id;
      check(!ids.has(key), 'Duplicate scene identity');
      ids.add(key);
      return id;
    }
    for (let at = 14; at < objectsAt; at += 2)
      instances.push({id:identity(at, 'sheet'), parent:word(at + 1)});
    for (let at = objectsAt; at < layersAt; at += 3)
      objects.push({id:identity(at, word(at + 1)), instance:word(at + 1), parent:word(at + 2)});
    for (let at = layersAt; at < primitivesAt; at += 7)
      layers.push({id:identity(at, 'layer'), opacity:word(at + 1),
                   ends:[word(at + 2), word(at + 3), word(at + 4), word(at + 5), word(at + 6)]});
    for (let at = primitivesAt; at < coordsAt; at += 5) {
      const shape = word(at + 1), n = word(at + 4);
      const primitive = {object:word(at), shape, first:word(at + 2), count:word(at + 3)};
      if (shape === 5) primitive.label = string(n);
      if (shape === 6) {
        primitive.rgba = new Uint8Array(bytes.subarray(pixels, pixels + n));
        pixels += n;
      }
      primitives.push(primitive);
    }
    const coordinates = new Int32Array(nc);
    for (let i = 0; i < nc; ++i) coordinates[i] = view.getInt32(4 * (coordsAt + i), true);
    return {view:word(2), revision:view.getBigUint64(16, true), tolerance_nm:word(6),
            instances, objects, layers, primitives, coordinates};
  }

  // Paint all primitives at full opacity on a transparent surface. Blend the layer once.
  function paint(bytes, target, drawLayer) {
    const scene = decode(bytes);
    const surface = document.createElement('canvas');
    surface.width = target.canvas.width;
    surface.height = target.canvas.height;
    const ctx = surface.getContext('2d');
    let first = 0;
    for (const layer of scene.layers) {
      ctx.clearRect(0, 0, surface.width, surface.height);
      ctx.beginPath();  // save and restore do not include the current path
      ctx.save();
      drawLayer(ctx, scene, layer, first);
      ctx.restore();
      target.save();
      target.resetTransform();
      target.globalAlpha = layer.opacity / 255;
      target.drawImage(surface, 0, 0);
      target.restore();
      first = layer.ends[4];
    }
  }
  return Object.freeze({decode, paint});
})();
)HR2D";
}

}  // namespace kr::detail
