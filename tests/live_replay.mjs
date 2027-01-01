// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2027 Lee Farrand
// Run the embedded controls with a separate document for each tab.
import assert from 'node:assert/strict';
import {readFileSync} from 'node:fs';
import {runInNewContext} from 'node:vm';

const source = readFileSync(new URL('../src/live_view.cpp', import.meta.url), 'utf8');
const begin = source.indexOf('  const eventEl =');
const script = source.slice(begin, source.indexOf(')HR_HTML"', begin));
function tab() {
  const elements = {};
  const element = id => elements[id] ??= {};
  const draws = [];
  const context = {
    document: {getElementById: id => element(id.slice(6))},
    renderBoard() {}, toScreen: (x,y) => [x,y],
    ctx: {beginPath() {}, stroke() {}, lineTo(...args) { draws.push(args); },
          arc(...args) { draws.push(args); }, fillRect(...args) { draws.push(args); }}
  };
  runInNewContext(script, context);
  element('count').value = '2';
  return {element, draws, ...context};
}
const event = (seq, kind, outcome = 0, path = []) =>
  ({seq, kind, net: 2, attempt: 12, pass: 1, expansions: 20, path, heat: [], outcome, cause: 0});
const events = [
  {...event(1, 'PassSnapshot', 0, [[0,0,0],[3000,2000,0]]), heat:[1,1,10,1]},
  event(2, 'Verdict', 1), event(3, 'Verdict', 3), event(4, 'Verdict', 1),
  event(5, 'RejectedPath', 0, [[0,0,0],[1000,2000,0]]),
  event(6, 'BlockerSite', 0, [[1000,2000,0]]), event(7, 'Verdict', 1),
  event(8, 'Verdict', 4), event(9, 'End')
];
const live = tab();
for (const e of events) live.receiveEvent(e, 256);
live.showEvent();
const status = () => live.element('status').textContent;
assert.match(status(), /Frozen #7 Verdict failed.*unknown.*1000,2000,0/);
live.element('heat').value = 'history';
live.drawEvents();
assert.deepEqual(live.draws.slice(0,3), [[0,0,3,2],[0,0],[1,2]]);
live.element('step').onclick();
assert.match(status(), /Frozen #8/);
live.element('seq').value = '5';
live.element('seek').onclick();
assert.match(status(), /Frozen #5/);
live.element('catch').onclick();
assert.match(status(), /^#9 End/);

const gap = tab();
gap.receiveEvent(event(1, 'AttemptStart'), 200);
gap.seekEvent(1);
for (let i = 2; i <= 4100; ++i) gap.receiveEvent(event(i, 'Verdict', 4), 200);
gap.element('step').onclick();
assert.match(gap.element('warning').textContent, /Missing frames through #4/);
gap.receiveEvent(event(4110, 'OverflowResync'), 200);
gap.element('catch').onclick();
assert.match(gap.element('warning').textContent, /Missing frames through #4110/);

const text = events.map(e => JSON.stringify(e) + '\n').join('');
for (const input of [text, text.slice(0,-1), text.slice(0,text.lastIndexOf('{"seq":9')), '', 'bad\n']) {
  const replay = tab();
  const file = replay.element('file');
  file.files = [{size: input.length, text: async () => input}];
  await file.onchange();
  if (input === text) assert.match(replay.element('status').textContent, /Frozen #1/);
  else assert.match(replay.element('warning').textContent, /Incomplete playback/);
}
