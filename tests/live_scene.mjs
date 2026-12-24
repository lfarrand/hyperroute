// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
// Start tests/python/test_live_scene.py --serve with KR_ROUTER set.
// Run node tests/live_scene.mjs <printed URL> <Chrome executable> with Node 22+.
import {keepFrames,motionFrames,checkShadows,checkCameraInputs} from './live_scene_motion.mjs';
import assert from 'node:assert/strict';
import {spawn} from 'node:child_process';
import {existsSync, mkdtempSync, readFileSync, rmSync} from 'node:fs';
import {tmpdir} from 'node:os';
import {join} from 'node:path';
import {setTimeout as pause} from 'node:timers/promises';

const [, , url, chrome] = process.argv;
assert.match(url, /^http:\/\/127\.0\.0\.1:\d+\/$/);
assert.ok(existsSync(chrome));
const profile = mkdtempSync(join(tmpdir(), 'hr-scene-'));
const browser = spawn(chrome, [
  '--headless=new', '--no-first-run', '--no-default-browser-check', '--disable-background-networking',
  '--remote-debugging-address=127.0.0.1', '--remote-debugging-port=0', '--enable-gpu',
  '--user-data-dir=' + profile, 'about:blank'
], {windowsHide:true, stdio:'ignore'});

async function until(condition) {
  for (let i=0; i<400; ++i) {
    if (await condition()) return;
    await pause(75);
  }
  throw Error('Timed out. Check ' + condition);
}

async function test() {
  const file=join(profile,'DevToolsActivePort');
  await until(()=>existsSync(file));
  const port=readFileSync(file,'utf8').split('\n')[0].trim();
  const [tab]=await (await fetch('http://127.0.0.1:'+port+'/json/list')).json();
  const socket=new WebSocket(tab.webSocketDebuggerUrl);
  await new Promise((resolve,reject)=>{socket.onopen=resolve; socket.onerror=reject;});
  const queue=new Map();
  let seq=0;
  socket.onmessage=e=>{
    const {id,result,error}=JSON.parse(e.data);
    if (id) {
      const {resolve,reject}=queue.get(id);
      queue.delete(id);
      if (error) reject(Error(error.message));
      else resolve(result);
    }
  };
  function send(method,params={}) {
    return new Promise((resolve,reject)=>{
      queue.set(++seq,{resolve,reject});
      socket.send(JSON.stringify({id:seq,method,params}));
    });
  }
  async function evaluate(expression) {
    const reply=await send('Runtime.evaluate',{expression,awaitPromise:true,returnByValue:true});
    if (reply.exceptionDetails) throw Error(reply.exceptionDetails.exception.description);
    return reply.result.value;
  }
  const click=selector=>evaluate("document.querySelector('"+selector+"').click()");
  const ready=()=>until(()=>evaluate("document.querySelector('#scene-viewer output')?.value==='Ready'"));
  async function mouse(type,x,y) {
    await send('Input.dispatchMouseEvent',{type,x,y,button:'left',buttons:type==='mouseReleased'?0:1,clickCount:1});
  }
  await send('Page.enable');
  await send('Emulation.setDeviceMetricsOverride',{width:1920,height:1080,deviceScaleFactor:1,mobile:false});
  await send('Browser.setDownloadBehavior',{behavior:'allow',downloadPath:profile});
  await keepFrames(send);
  await send('Page.navigate',{url});
  await ready();
  assert.equal(await evaluate("document.querySelector('#scene-viewer select').value"),'Purple');
  assert.match(await evaluate("document.querySelector('#scene-notes').textContent"),/could not find a model.*R3/);
  const pixels=async encoded=>evaluate(`(async()=>{
    const img=new Image();
    img.src='data:image/png;base64,'+'${encoded}';
    await img.decode();
    const ctx=new OffscreenCanvas(img.width,img.height).getContext('2d');
    ctx.drawImage(img,0,0);
    function mean(x,y) {
      const data=ctx.getImageData(x-8,y-8,16,16).data;
      const rgb=[0,0,0];
      for(let i=0;i<data.length;i+=4)
        for(let c=0;c<3;c++) rgb[c]+=data[i+c]/256;
      return rgb.map(Math.round);
    }
    return [[img.width,img.height],mean(720,535),mean(1120,435),mean(1200,550),mean(945,560),
            mean(970,785),mean(1300,475)];
  })()`);
  const capture=async()=>pixels((await send('Page.captureScreenshot',{format:'png'})).data);
  const image=await capture();
  const [size,part,silk,gold,opening,edge,mask]=image;
  assert.deepEqual(size,[1920,1080]);
  assert.ok(Math.max(...part)<70 && Math.min(...part)>14,'dark part');
  assert.ok(Math.min(...silk)>170,'white silkscreen');
  assert.ok(gold[0]>gold[1] && gold[1]>gold[2]+20,'gold pad');
  assert.ok(Math.max(...opening)<20,'cutout');
  assert.ok(edge[0]>edge[1]+20 && edge[1]>edge[2]+10,'board edge');
  assert.ok(mask[2]>mask[1]+15,'mask');
  await click('#scene-save');
  const png=join(profile,'HyperRoute.png');
  await until(()=>existsSync(png));
  assert.deepEqual(await pixels(readFileSync(png).toString('base64')),image);
  await mouse('mousePressed',720,535);
  await mouse('mouseReleased',720,535);
  assert.equal(await evaluate("document.querySelector('#scene-ref').textContent"),'U1');
  await click('#scene-parts');
  await until(()=>evaluate("document.querySelector('#scene-parts').ariaPressed==='false'"));
  await ready();
  assert.notDeepEqual((await capture())[1],part);
  await click('#scene-parts');
  await click('[data-view=bottom]');
  await mouse('mousePressed',620,540);
  await mouse('mouseReleased',620,540);
  assert.equal(await evaluate("document.querySelector('#scene-ref').textContent"),'C2');
  await mouse('mousePressed',900,500);
  await mouse('mouseMoved',1040,650);
  await mouse('mouseReleased',1040,650);
  await send('Input.dispatchMouseEvent',{type:'mouseWheel',x:960,y:540,deltaX:0,deltaY:-100});
  await ready();
  assert.notDeepEqual(await capture(),image);
  await click('#scene-close');
  await click('#btn-mode-3d');
  assert.ok(await evaluate("!document.querySelector('#scene-viewer').open"));
  await send('Page.reload',{ignoreCache:true});
  await until(()=>evaluate("document.querySelector('#scene-viewer')?.open"));
  await ready();
  assert.deepEqual(await capture(),image);
  checkShadows(await motionFrames(send,evaluate));
  await checkCameraInputs(send,evaluate);
  await ready();
  await send('Page.addScriptToEvaluateOnNewDocument',{source:`
    window.noWebGLTest=true;
    const context=HTMLCanvasElement.prototype.getContext;
    HTMLCanvasElement.prototype.getContext=function(type,...args) {
      return type==='webgl2'?null:context.call(this,type,...args);
    };`});
  await send('Page.reload',{ignoreCache:true});
  await until(()=>evaluate("window.noWebGLTest && !!document.querySelector('#scene-error')"));
  assert.match(await evaluate("document.querySelector('#scene-error')?.textContent"),/WebGL2/);
  assert.ok(await evaluate("!document.querySelector('#scene-viewer').open"));
  await until(()=>evaluate("!document.getElementById('btn-stop').disabled"));
  assert.ok(await evaluate("document.getElementById('board').clientWidth>0"));
  assert.ok(await evaluate("document.getElementById('layers').childElementCount>0"));
  await click('#btn-stop');
  socket.close();
  console.log('Scene, PNG, part selection, camera and reload passed.',image);
}

try {
  await test();
} finally {
  browser.kill();
  await pause(300);
  rmSync(profile,{recursive:true,force:true,maxRetries:10,retryDelay:200});
}
