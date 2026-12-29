// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
// Start tests/python/test_live_scene.py --serve with KR_ROUTER set.
// Run node tests/live_scene.mjs <printed URL> <Chrome executable> with Node 22+.
import {keepFrames,motionFrames,checkShadows,checkCameraInputs} from './live_scene_motion.mjs';
import {checkAccessibility,checkReport} from './live_scene_accessibility.mjs';
import assert from 'node:assert/strict';
import {spawn} from 'node:child_process';
import {existsSync, mkdtempSync, readFileSync, rmSync} from 'node:fs';
import {tmpdir} from 'node:os';
import {join} from 'node:path';
import {pathToFileURL} from 'node:url';
import {setTimeout as pause} from 'node:timers/promises';

const [, , source, chrome, report] = process.argv;
const url=source==='--report' ? pathToFileURL(report).href : source;
if (source!=='--report') assert.match(url, /^http:\/\/127\.0\.0\.1:\d+\/$/);
assert.ok(existsSync(chrome));
const profile = mkdtempSync(join(tmpdir(), 'hr-scene-'));
const forceSoftwareGL = process.env.KR_LIVE_SOFTWARE_GL === '1';
const softwareGL = Boolean((process.env.CI && process.platform === 'linux') || forceSoftwareGL);
const scale = softwareGL ? 0.25 : 1;
const started = Date.now();
const browser = spawn(chrome, [
  '--headless=new', '--no-first-run', '--no-default-browser-check', '--disable-background-networking',
  '--remote-debugging-address=127.0.0.1', '--remote-debugging-port=0', '--enable-gpu',
  // Linux CI has no hardware GPU. Use Chrome's software WebGL for this loopback fixture.
  ...(forceSoftwareGL ? ['--use-gl=angle', '--use-angle=swiftshader'] : []),
  ...(softwareGL ? ['--enable-unsafe-swiftshader'] : []),
  '--user-data-dir=' + profile, 'about:blank'
], {windowsHide:true, stdio:'ignore'});

async function until(condition) {
  // The PNG export renders 96 more samples. Software rendering can take minutes.
  const deadline=Date.now()+(softwareGL?300000:30000);
  while (Date.now()<deadline) {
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
  const problems=[];
  let seq=0;
  socket.onmessage=e=>{
    const {id,result,error,method,params}=JSON.parse(e.data);
    if (method==='Runtime.exceptionThrown') problems.push(params.exceptionDetails.text);
    if (method==='Log.entryAdded' && params.entry.level==='error') problems.push(params.entry.text);
    if (method==='Runtime.consoleAPICalled' && params.type==='error')
      problems.push(params.args.map(a=>a.value||a.description).join(' '));
    if (method==='Network.requestWillBeSent' && /^https?:/.test(params.request.url)
        && new URL(params.request.url).origin!==new URL(url).origin) problems.push(params.request.url);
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
  const click=selector=>{
    if (softwareGL) console.log(((Date.now()-started)/1000).toFixed(1)+'s Click',selector);
    return evaluate("document.querySelector('"+selector+"').click()");
  };
  const ready=()=>until(()=>evaluate("document.querySelector('#scene-viewer output')?.value==='Ready'"));
  async function mouse(type,x,y) {
    await send('Input.dispatchMouseEvent',{type,x,y,button:'left',buttons:type==='mouseReleased'?0:1,clickCount:1});
  }
  await send('Page.enable');
  await send('Log.enable');
  await send('Runtime.enable');
  await send('Network.enable');
  // Keep CSS layout at 1920x1080 so controls and pointer coordinates stay unchanged,
  // while scaling the backing framebuffer to 480x270 on Linux CI SwiftShader (16x fewer pixels).
  await send('Emulation.setDeviceMetricsOverride',{width:1920,height:1080,deviceScaleFactor:scale,mobile:false});
  await send('Browser.setDownloadBehavior',{behavior:'allow',downloadPath:profile});
  if (source==='--report') {
    await send('Page.navigate',{url});
    await until(()=>evaluate("document.readyState==='complete' && !!document.querySelector('canvas')"));
    await checkReport(send,evaluate);
    assert.deepEqual(problems,[],'No script errors or external requests.');
    socket.close();
    return;
  }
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
    const s=img.width/1920, r=Math.max(2,Math.round(8*s)), n=(2*r)*(2*r);
    function mean(x,y) {
      const data=ctx.getImageData(Math.round(x*s)-r,Math.round(y*s)-r,2*r,2*r).data;
      const rgb=[0,0,0];
      for(let i=0;i<data.length;i+=4)
        for(let c=0;c<3;c++) rgb[c]+=data[i+c]/n;
      return rgb.map(Math.round);
    }
    return [[img.width,img.height],mean(720,535),mean(1120,435),mean(1200,550),mean(945,560),
            mean(970,785),mean(1300,475)];
  })()`);
  const capture=async()=>pixels((await send('Page.captureScreenshot',{format:'png'})).data);
  const image=await capture();
  const [size,part,silk,gold,opening,edge,mask]=image;
  assert.deepEqual(size,[Math.round(1920*scale),Math.round(1080*scale)]);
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
  const lens='#scene-lens button';
  const lensState=()=>evaluate(`Array.from(document.querySelectorAll('#scene-lens input'),e=>e.disabled)`);
  assert.deepEqual(await lensState(),[true,true]);
  await click(lens);
  assert.deepEqual(await lensState(),[false,false]);
  await evaluate(`document.querySelectorAll('#scene-lens input').forEach((e,i)=>{
    e.value=i?'4':'70';
    e.dispatchEvent(new Event('input',{bubbles:true}));
  })`);
  await ready();
  assert.notDeepEqual(await capture(),image,'The lens changes the image.');
  await click('[data-proj="plan"]');
  assert.deepEqual(await lensState(),[true,true]);
  assert.ok(await evaluate("document.querySelector('#scene-lens button').disabled"));
  await click('[data-proj="3-point"]');
  assert.deepEqual(await lensState(),[false,false]);
  await click(lens);
  await ready();
  assert.deepEqual(await capture(),image,'The sharp view returns.');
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
  // Verify all 14 graphical projection buttons update active state and render cleanly.
  const allProjections=['plan','elevation','first-angle','third-angle','isometric','dimetric','trimetric',
                        'cabinet','cavalier','military','1-point','2-point','3-point','curvilinear'];
  for (const proj of allProjections) {
    await click(`[data-proj="${proj}"]`);
    assert.equal(await evaluate(`document.querySelector('#scene-viewer [data-proj="${proj}"]').getAttribute('aria-pressed')`),'true',proj);
  }
  await click('[data-proj="plan"]');
  await ready();
  const planImg=await capture();
  assert.notDeepEqual(planImg,image,'plan differs from 3-point');
  const [ink,bevel,shadow,clearMask]=await evaluate(`(()=>{
    const s=document.querySelector('#scene-viewer').__scene;
    const gl=document.querySelector('#scene-viewer canvas').getContext('webgl2');
    const saved={...s.cam};
    // The right edge of the test print is at x = 9 mm. Use 1 micrometer per pixel.
    const w=gl.drawingBufferWidth,h=gl.drawingBufferHeight;
    Object.assign(s.cam,{target:[9,3.5,.86],orthoHalf:h*.0005});
    s.render(0);
    function sample(offset) {
      const bytes=new Uint8Array(4*4*128);
      gl.readPixels(w/2+offset-2,h/2-64,4,128,gl.RGBA,gl.UNSIGNED_BYTE,bytes);
      let total=0;
      for(let i=0;i<bytes.length;i+=4) total+=bytes[i]+bytes[i+1]+bytes[i+2];
      return total/(4*128*3);
    }
    const levels=[-100,-7,7,100].map(sample);
    Object.assign(s.cam,saved);
    return levels;
  })()`);
  assert.ok(ink>bevel+12 && bevel>clearMask+40,'The print has a rounded white edge.');
  assert.ok(shadow<clearMask-8,'The print casts a short shadow on the mask.');
  await click('[data-proj="cabinet"]');
  await ready();
  const cabImg=await capture();
  assert.notDeepEqual(cabImg,planImg,'cabinet differs from plan');
  await click('[data-proj="curvilinear"]');
  await ready();
  assert.notDeepEqual(await capture(),cabImg,'curvilinear differs from cabinet');
  assert.ok(await evaluate("!!document.querySelector('#scene-video')"),'video export button present');
  assert.ok(await evaluate("!!document.querySelector('#scene-flythrough')"),'fly-through button present');
  assert.ok(await evaluate("!!document.querySelector('#scene-flythrough-video')"),'fly-through video button present');
  // Verify fly-through layer reveal (bottom-up), component drop progression, live toggle, and offline video recording.
  const flyBare=await evaluate(`(()=>{
    const p=document.querySelector('#scene-viewer'), s=p.__scene.setFlythrough(0.06);
    p.__scene.render(0); return {activeLayers:s.activeLayers,placedParts:s.placedParts,totalParts:s.totalParts};
  })()`);
  assert.equal(flyBare.activeLayers,0,'bare substrate hides copper layers');
  assert.equal(flyBare.placedParts,0,'bare substrate hides parts');
  const bareShot=await capture();
  const flyMid=await evaluate(`(()=>{
    const p=document.querySelector('#scene-viewer'), s=p.__scene.setFlythrough(0.50);
    p.__scene.render(0); return {activeLayers:s.activeLayers,placedParts:s.placedParts};
  })()`);
  assert.ok(flyMid.activeLayers>=1,'mid fly-through reveals copper layers');
  assert.equal(flyMid.placedParts,0,'parts wait until after layers and mask');
  const flyDrop=await evaluate(`(()=>{
    const p=document.querySelector('#scene-viewer'), s=p.__scene.setFlythrough(0.76);
    p.__scene.render(0); return {placedParts:s.placedParts,totalParts:s.totalParts};
  })()`);
  assert.ok(flyDrop.placedParts>=1,'component drop places parts');
  const flyEnd=await evaluate(`(()=>{
    const p=document.querySelector('#scene-viewer'), s=p.__scene.setFlythrough(0.98);
    p.__scene.render(0); return {placedParts:s.placedParts,totalParts:s.totalParts};
  })()`);
  assert.equal(flyEnd.placedParts,flyEnd.totalParts,'all parts land by end of fly-through');
  assert.notDeepEqual(await capture(),bareShot,'assembled fly-through differs from bare substrate');
  await evaluate("document.querySelector('#scene-viewer').__scene.setFlythrough(null)");
  await click('#scene-flythrough');
  assert.equal(await evaluate("document.querySelector('#scene-flythrough').getAttribute('aria-pressed')"),'true','fly-through plays');
  await pause(120);
  await click('#scene-flythrough');
  assert.equal(await evaluate("document.querySelector('#scene-flythrough').getAttribute('aria-pressed')"),'false','fly-through stops');
  // Verify stage backdrop switcher (Studio Gray, Lightbox White, Studio Dark).
  assert.equal(await evaluate("document.querySelector('#scene-stage').value"),'0','default stage is Studio Gray');
  await evaluate("{const s=document.querySelector('#scene-stage'); s.value='1'; s.dispatchEvent(new Event('change'));}");
  await ready();
  const whiteImg=await capture();
  assert.notDeepEqual(whiteImg,image,'Lightbox White differs from Studio Gray');
  await evaluate("{const s=document.querySelector('#scene-stage'); s.value='2'; s.dispatchEvent(new Event('change'));}");
  await ready();
  assert.notDeepEqual(await capture(),whiteImg,'Studio Dark differs from Lightbox White');
  await evaluate("{const s=document.querySelector('#scene-stage'); s.value='0'; s.dispatchEvent(new Event('change'));}");
  await click('[data-proj="3-point"]');
  await ready();
  await mouse('mousePressed',900,500);
  await mouse('mouseMoved',1040,650);
  await mouse('mouseReleased',1040,650);
  await send('Input.dispatchMouseEvent',{type:'mouseWheel',x:960,y:540,deltaX:0,deltaY:-100});
  await ready();
  assert.notDeepEqual(await capture(),image);
  await click('#scene-close');
  await click('#btn-mode-3d');
  assert.ok(await evaluate("!document.querySelector('#scene-viewer').open"));
  await until(()=>evaluate("parseInt(document.querySelector('#spp-badge').textContent)>=8"));
  await click('#bar3d [data-proj3d="plan"]');
  await until(()=>evaluate("document.querySelector('#bar3d button[title^=Depth]').disabled"));
  await click('#bar3d [data-proj3d="3-point"]');
  await until(()=>evaluate("!document.querySelector('#bar3d button[title^=Depth]').disabled"));
  await click('#btn-3d-png');
  const routePng=join(profile,'HyperRoute-3D.png');
  await until(()=>existsSync(routePng));
  assert.ok(readFileSync(routePng).length>1000,'The route view saves an image.');
  await send('Page.reload',{ignoreCache:true});
  await until(()=>evaluate("document.querySelector('#scene-viewer')?.open"));
  await ready();
  assert.deepEqual(await capture(),image);
  // Record and download offline fly-through video in a fresh document (first download on page).
  await evaluate(`document.querySelector('#scene-flythrough-video').dataset.frames='${softwareGL ? 24 : 48}'`);
  await click('#scene-flythrough-video');
  const flyVid=join(profile,'HyperRoute-flythrough.webm');
  await until(()=>existsSync(flyVid) || existsSync(join(profile,'HyperRoute-flythrough.mp4')));
  const vidPath=existsSync(flyVid)?flyVid:join(profile,'HyperRoute-flythrough.mp4');
  assert.ok(readFileSync(vidPath).length>1000,'fly-through video contains real frames');
  await ready();
  checkShadows(await motionFrames(send,evaluate));
  await checkCameraInputs(send,evaluate);
  await ready();
  await checkAccessibility(send,evaluate);
  await ready();
  // Verify Board Details, grouped BOM cross-probing, and smooth 3D-to-2D handoff (Item 413).
  await click('#scene-bom-btn');
  await until(()=>evaluate("!document.querySelector('#scene-inspector').hidden"));
  const sceneDetails=await evaluate("document.querySelector('#scene-details-grid').textContent");
  assert.match(sceneDetails,/32\.00 x 20\.00 mm/);
  assert.match(sceneDetails,/1\.60 mm/);
  assert.match(sceneDetails,/Footprints3/);
  await evaluate("document.querySelector('#scene-bom-list .si-row-btn').click()");
  const pickedFromBom=await evaluate("window.__hrSceneBridge.getSelectedPart()");
  assert.ok(['U1','C2','R3'].includes(pickedFromBom),'BOM click highlights part in 3D: '+pickedFromBom);
  await evaluate("window.__hrSceneBridge.transitionTo2D(120)");
  await until(()=>evaluate("!document.querySelector('#scene-viewer').open"));
  assert.equal(await evaluate("window.__hrViewerBridge.getViewMode()"),'2d');
  assert.ok(await evaluate("window.__hrViewerBridge.getSelectedRefs().has('"+pickedFromBom+"')"),'2D keeps selected ref');
  await click('#tab-bom');
  await until(()=>evaluate("!document.getElementById('pane-bom').hidden"));
  assert.match(await evaluate("document.getElementById('bom-scroll').textContent"),/STM32-TEST/);
  await click('#tab-inspector');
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
  assert.deepEqual(problems,[],'No script errors or external requests.');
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
