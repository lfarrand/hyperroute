// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
// Reuse this check with a demo board or the synthetic scene.
import assert from 'node:assert/strict';

export async function keepFrames(send) {
  // A display frame can repeat without a draw. Keep the last picture readable.
  await send('Page.addScriptToEvaluateOnNewDocument',{source:`
    const getContext=HTMLCanvasElement.prototype.getContext;
    HTMLCanvasElement.prototype.getContext=function(type,opts) {
      if (type==='webgl2' && this.closest('#scene-viewer')) opts={...opts,preserveDrawingBuffer:true};
      return getContext.call(this,type,opts);
    };`});
}

async function sampleMotion() {
  const panel=document.querySelector('#scene-viewer');
  const canvas=panel.querySelector('canvas'), gl=canvas.getContext('webgl2');
  const w=Math.floor(canvas.width*.5), h=Math.floor(canvas.height*.24);
  const bytes=new Uint8Array(4*w*h);
  const frames=[];
  const frame=()=>new Promise(requestAnimationFrame);
  function measure(phase) {
    // The center strip below the board contains the shadow on the mat.
    // Bright grid lines and the board contribute no weight.
    gl.readPixels(Math.floor(canvas.width*.25),Math.floor(canvas.height*.2),w,h,gl.RGBA,gl.UNSIGNED_BYTE,bytes);
    let sum=0,x=0,y=0;
    for (let i=0;i<w*h;++i) {
      const darkness=Math.max(0,Math.min(1,(11-bytes[4*i+1])/8));
      sum+=darkness;
      x+=(i%w)*darkness;
      y+=Math.floor(i/w)*darkness;
    }
    frames.push({phase,x:x/sum,y:y/sum,darkness:sum/(w*h)});
  }
  let x=300;
  function pointer(type) {
    canvas.dispatchEvent(new PointerEvent(type,{pointerId:window.dragId,buttons:type==='pointerup'?0:1,
                                               clientX:x,clientY:180,bubbles:true}));
  }
  // Start at a low angle. A real mouse press has captured the pointer.
  for (const gap of [0,1,2,3,0,1,2,3]) {
    x++;
    pointer('pointermove');
    await frame();
    measure('move');
    for(let i=0;i<gap;i++) {
      await frame();
      measure('hold');
    }
  }
  pointer('pointerup');
  for(let i=0;i<160;i++) {
    await frame();
    measure('rest');
    if (panel.querySelector('output').value==='Ready') return frames;
  }
  throw Error('The still picture did not finish.');
}

export async function motionFrames(send,evaluate) {
  await evaluate(`document.querySelector('#scene-viewer canvas').addEventListener('pointerdown',
    e=>{window.dragId=e.pointerId},{once:true})`);
  await send('Input.dispatchMouseEvent',{type:'mousePressed',x:300,y:255,button:'left',buttons:1,clickCount:1});
  const frames=await evaluate('('+sampleMotion.toString()+')()');
  await send('Input.dispatchMouseEvent',{type:'mouseReleased',x:308,y:180,button:'left',buttons:0,clickCount:1});
  return frames;
}

export function checkShadows(frames) {
  assert.ok(frames.every(f=>f.darkness>.005),'The test must see the shadow.');
  for(let i=1;i<frames.length;++i) {
    const a=frames[i-1], b=frames[i];
    const distance=Math.hypot(b.x-a.x,b.y-a.y);
    const delta=Math.abs(b.darkness-a.darkness);
    const detail=JSON.stringify({i,a,b});
    if (b.phase==='hold') assert.deepEqual([b.x,b.y,b.darkness],[a.x,a.y,a.darkness],detail);
    assert.ok(distance<3 && delta<.01,detail);
  }
}
