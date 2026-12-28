// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
import assert from 'node:assert/strict';

// Runs in the viewer page. Check the actual foreground and opaque ancestor background.
function contrast(selector) {
  const luminance = rgb => rgb.match(/\d+/g).slice(0,3).reduce((sum,channel,i) => {
    const x=Number(channel)/255;
    return sum+[.2126,.7152,.0722][i]*(x<=.04045 ? x/12.92 : ((x+.055)/1.055)**2.4);
  },0);
  const el=document.querySelector(selector);
  let parent=el;
  while (getComputedStyle(parent).backgroundColor==='rgba(0, 0, 0, 0)') parent=parent.parentElement;
  const a=luminance(getComputedStyle(el).color), b=luminance(getComputedStyle(parent).backgroundColor);
  return (Math.max(a,b)+.05)/(Math.min(a,b)+.05);
}

function cameraKeys(selector) {
  const canvas=document.querySelector(selector);
  canvas.focus();
  if (document.activeElement!==canvas || !canvas.ariaLabel) throw Error('Cannot focus '+selector);
  const scene=document.querySelector('#scene-viewer').__scene;
  canvas.classList.add('recording');
  if (getComputedStyle(canvas).filter==='none') throw Error('Moving video preview');
  canvas.classList.remove('recording');
  const send=(key,opts={})=>{
    const event=new KeyboardEvent('keydown',{key,bubbles:true,cancelable:true,...opts});
    canvas.dispatchEvent(event);
    return event.defaultPrevented;
  };
  const pose=()=>JSON.stringify([scene.cam.yaw,scene.cam.pitch,scene.cam.distance,scene.cam.target]);
  const arrows=['ArrowUp','ArrowDown','ArrowLeft','ArrowRight'];
  for (const key of [...arrows,'+','=','-','F','0','Escape']) {
    if (key==='Escape') window.__hrViewerBridge.selectRefs(['U1'],'bom');
    const old=pose();
    if (!send(key)) throw Error('Missing '+selector+' '+key);
    if (selector==='#scene-viewer canvas' && key!=='0' && key!=='Escape' && old===pose())
      throw Error('Camera did not move on '+key);
    if (key==='Escape' && (window.__hrViewerBridge.getSelectedRefs().size || scene.cam.selectedRef))
      throw Error('Escape did not clear cross-probe');
    if (arrows.includes(key) && selector!=='#board') {
      const target=JSON.stringify(scene.cam.target);
      if (!send(key,{shiftKey:true})) throw Error('Missing Shift+'+key);
      if (selector==='#scene-viewer canvas' && JSON.stringify(scene.cam.target)===target)
        throw Error('No pan on '+key);
    }
  }
  for (const opt of ['metaKey','ctrlKey','altKey','isComposing'])
    for (const key of ['h','F','0','+','ArrowRight','Escape'])
      if (send(key,{[opt]:true})) throw Error('Intercepted '+opt+' '+key);
  if (send('Tab')) throw Error('Trapped Tab');
}

export async function checkAccessibility(send,evaluate) {
  const media=features=>send('Emulation.setEmulatedMedia',{features:
    Object.entries(features).map(([name,value])=>({name,value}))});
  const checkKeys=selector=>evaluate('('+cameraKeys+')('+JSON.stringify(selector)+')');
  const button=async selector=>{
    await evaluate('document.querySelector('+JSON.stringify(selector)+').focus()');
    for (const type of ['keyDown','keyUp'])
      await send('Input.dispatchKeyEvent',{type,key:'Enter',code:'Enter',windowsVirtualKeyCode:13,text:type==='keyDown'?'\r':''});
  };
  const click=selector=>evaluate('document.querySelector('+JSON.stringify(selector)+').click()');
  await click('#scene-bom-btn');
  for (const selector of ['#scene-ref','#scene-proj-badge','#scene-viewer output','#scene-warning',
                           '#stage','#net-info','#bom-sel-info','#spp-badge','#scene-filter-status','#bom-filter-status'])
    assert.equal(await evaluate('document.querySelector('+JSON.stringify(selector)+').ariaLive'),'polite',selector);
  const backgrounds=new Set();
  for (const features of [{'prefers-color-scheme':'light'},{'prefers-color-scheme':'dark'},
                           {'prefers-contrast':'more'},{'forced-colors':'active'}]) {
    await media(features);
    const [name,value]=Object.entries(features)[0];
    assert.ok(await evaluate("matchMedia('("+name+": "+value+")').matches"));
    backgrounds.add(await evaluate("getComputedStyle(document.querySelector('#scene-inspector')).backgroundColor"));
    for (const selector of ['#scene-inspector .si-grp','.si-row-sub','#scene-viewer output','#scene-bom-search',
                            '#scene-warning','#stage','#net-info','#bom-sel-info','#btn-fit']) {
      const ratio=await evaluate('('+contrast+')('+JSON.stringify(selector)+')');
      assert.ok(ratio>=4.5,selector+' '+name+' '+value+' contrast '+ratio);
    }
  }
  assert.ok(backgrounds.size>1);
  await media({'prefers-reduced-motion':'reduce'});
  await evaluate("document.querySelector('#scene-bom-search').focus()");
  await send('Input.dispatchKeyEvent',{type:'keyDown',key:'h',code:'KeyH',text:'h'});
  await send('Input.dispatchKeyEvent',{type:'keyUp',key:'h',code:'KeyH'});
  assert.equal(await evaluate("document.querySelector('#scene-bom-search').value"),'h');
  assert.ok(await evaluate("!document.querySelector('#scene-viewer nav').hidden"));
  assert.ok(await evaluate(`(()=>{
    const panel=document.querySelector('#scene-viewer');
    const area=document.createElement('textarea');
    panel.append(area);
    for (const target of [area,panel.querySelector('select'),panel.querySelector('#scene-bom-search')])
      for (const key of ['h','H','ArrowLeft','+','-','f','0','Escape'])
        if (!target.dispatchEvent(new KeyboardEvent('keydown',{key,cancelable:true,bubbles:true}))) return false;
    area.remove();
    const search=panel.querySelector('#scene-bom-search');
    search.value='';
    search.dispatchEvent(new Event('input'));
    const nav=panel.querySelector('nav');
    for (const key of ['h','H']) {
      panel.querySelector('canvas').dispatchEvent(new KeyboardEvent('keydown',{key,bubbles:true}));
      if (nav.hidden!==(key==='h')) return false;
    }
    return true;
  })()`));
  for (const prefix of ['scene-','']) {
    await evaluate(`(()=>{
      const search=document.getElementById('${prefix}bom-search');
      const status=document.getElementById('${prefix}filter-status') || document.getElementById('bom-filter-status');
      for (const value of ['no-such-part-523','']) {
        search.value=value;
        search.dispatchEvent(new Event('input'));
        if ((status.textContent==='No matching parts.')!==!!value) throw Error('Filter status');
      }
    })()`);
  }
  await button('.si-row-btn');
  assert.ok(await evaluate("document.activeElement.matches('.si-row-btn[aria-pressed=true]')"));
  await checkKeys('#scene-viewer canvas');
  await click('#scene-flythrough');
  assert.equal(await evaluate("document.querySelector('#scene-flythrough').ariaPressed"),'false');
  await click('#scene-to-2d');
  assert.ok(await evaluate("!document.querySelector('#scene-viewer').open"));
  await evaluate("document.querySelector('#tab-inspector').focus()");
  for (const [key,expected] of [['ArrowRight','bom'],['ArrowLeft','inspector'],['End','bom']]) {
    const active=await evaluate(`(()=>{
      document.activeElement.dispatchEvent(new KeyboardEvent('keydown',{key:'${key}',bubbles:true}));
      return document.activeElement.id;
    })()`);
    assert.equal(active,'tab-'+expected);
  }
  await button('.bom-ref-btn');
  assert.ok(await evaluate("document.activeElement.matches('.bom-ref-btn[aria-pressed=true]')"));
  assert.ok(await evaluate("window.__hrViewerBridge.getSelectedRefs().has(window.__hrSceneBridge.getSelectedPart())"));
  assert.ok(await evaluate("document.activeElement.matches(':focus-visible') && parseFloat(getComputedStyle(document.activeElement).outlineWidth)>=3"));
  await checkKeys('#board');
  await click('#btn-mode-3d');
  await click('#bar3d [data-proj3d="plan"]');
  await checkKeys('#board3d');
  assert.equal(await evaluate("document.querySelector('[data-proj3d=\"3-point\"]').ariaPressed"),'true');
  await click('#btn-3d-flythrough');
  assert.equal(await evaluate("document.querySelector('#btn-3d-flythrough').ariaPressed"),'false');
  await click('#btn-mode-2d');
  assert.equal(await evaluate("window.__hrViewerBridge.getViewMode()"),'2d');
  await click('#tab-inspector');
  await evaluate('window.__hrSceneBridge.transitionTo3D()');
  assert.equal(await evaluate("document.querySelector('#scene-viewer').dataset.transition"),'idle');
  await click('#scene-bom-close');
  await media({});
}

function reportKeys() {
  const diff=window.__hrInteractiveDiff;
  const canvas=document.querySelector(diff?'#diff-canvas':'#board');
  const camera=()=>diff?diff.getState().cam:{cx:x,cy:y,scale};
  const key=(target,key,opts={})=>{
    const e=new KeyboardEvent('keydown',{key,bubbles:true,cancelable:true,...opts});
    target.dispatchEvent(e);
    return e.defaultPrevented;
  };
  const require=(ok,label)=>{ if (!ok) throw Error(label); };
  canvas.focus();
  require(document.activeElement===canvas && !!canvas.ariaLabel,'Canvas focus and label');
  const start=camera();
  for (const [k,axis] of [['ArrowLeft','cx'],['ArrowRight','cx'],['ArrowUp','cy'],['ArrowDown','cy']]) {
    const before=camera()[axis];
    require(key(canvas,k) && camera()[axis]!==before,k);
  }
  for (const k of ['+','=','-']) {
    const before=camera().scale;
    require(key(canvas,k) && (k==='-' ? camera().scale<before : camera().scale>before),k);
  }
  for (const k of ['f','F','0']) {
    key(canvas,'ArrowUp');
    require(key(canvas,k) && JSON.stringify(camera())===JSON.stringify(start),'Fit '+k);
  }
  for (const option of ['ctrlKey','metaKey','altKey','isComposing'])
    for (const k of ['ArrowLeft','+','F','0','Escape']) require(!key(canvas,k,{[option]:true}),option+k);
  for (const tag of ['input','select','textarea']) {
    const el=document.createElement(tag);
    document.body.append(el);
    for (const k of ['ArrowLeft','+','F','0','Escape']) require(!key(el,k),tag+k);
    el.remove();
  }
  require(!key(canvas,'Tab'),'Tab');
  if (diff) {
    const list=document.querySelector('#diff-change-list');
    const rows=[...list.querySelectorAll('[role=option]')];
    require(rows.length>1 && rows.filter(r=>r.tabIndex===0).length===1,'List tab stops');
    rows[0].focus();
    for (const [k,i] of [['ArrowDown',1],['ArrowUp',0],['ArrowRight',1],['ArrowLeft',0],
                         ['End',rows.length-1],['Home',0]]) {
      require(key(document.activeElement,k) && document.activeElement===rows[i],k);
      require(rows[i].ariaSelected==='true' && rows[i].tabIndex===0 &&
        diff.getState().selectedId===Number(rows[i].dataset.changeId),'Cross-probe '+k);
    }
    require(key(rows[0],'Escape') && diff.getState().selectedId===-1,'Clear change');
    diff.setCategory('Routing');
    require(document.querySelector('#diff-filter-status').textContent.startsWith('Routing:'),'Filter announcement');
    require([...list.querySelectorAll('.diff-row')].every(r=>r.dataset.category==='Routing'),'Filtered rows');
  } else {
    document.querySelector('#issues button').click();
    require(chosen && chosen.button.ariaPressed==='true','Selected marker');
    require(key(canvas,'Escape') && !chosen,'Clear marker');
    document.querySelector('#bottom').click();
    const before=camera().cx;
    require(key(canvas,'ArrowRight') && camera().cx>before,'Mirrored pan');
  }
}

export async function checkReport(send,evaluate) {
  const diff=await evaluate('!!window.__hrInteractiveDiff');
  const selectors=diff ? ['.panel-sub','.idiff-btn','.idiff-cat-btn','.diff-row-sub','#diff-selection-info']
                       : ['header b','aside label','#status','#banner','#fit'];
  for (const [name,value] of [['prefers-color-scheme','light'],['prefers-color-scheme','dark'],
                              ['prefers-contrast','more'],['forced-colors','active'],['prefers-reduced-motion','reduce']]) {
    await send('Emulation.setEmulatedMedia',{features:[{name,value}]});
    assert.ok(await evaluate("matchMedia('("+name+": "+value+")').matches"));
    for (const selector of selectors) {
      const ratio=await evaluate('('+contrast+')('+JSON.stringify(selector)+')');
      assert.ok(ratio>=4.5,selector+' '+name+' '+value+' contrast '+ratio);
    }
  }
  await evaluate('('+reportKeys+')()');
}
