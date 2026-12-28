// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand

#include <string>

namespace kr::detail {

// Keep each piece below the MSVC limit for one string literal.
const std::string& live_scene_js() {
    static const std::string script = [] {
        std::string js;
        js.reserve(88000);
        js += R"SCENE(// Board coordinates are in millimeters. +Z is the front, and +Y points up in top view.
function createScene(canvas, bytes, optics) {
  const gl = canvas.getContext('webgl2', {alpha:false, antialias:false});
  if (!gl) throw Error('This view needs WebGL2.');
  gl.disable(gl.DITHER);
  // Studio controls. Colors are linear RGB. Dimensions are in millimeters.
  const look={
    tinRoughness:.30, tinReflection:.24, padReflection:.32, contact:.32,
    key:[-.42,.41], lightWidth:.96, aperture:1, grid:0,
    masks:{Green:[.012,.145,.058], Purple:[.058,.010,.165], Black:[.011,.011,.010],
           Blue:[.010,.058,.27], Red:[.38,.016,.016], White:[.82,.83,.82], Yellow:[.65,.40,.010]}
  };
  const add = (a,b,k=1) => a.map((x,i) => x+k*b[i]);
  const scale = (a,k) => a.map(x => x*k);
  const unit = a => scale(a,1/Math.hypot(...a));
  const cross = ([x,y,z],[u,v,w]) => [y*w-z*v,z*u-x*w,x*v-y*u];
  const clamp01 = x => Math.max(0,Math.min(1,x));
  const smooth = (a,b,x) => { const t=clamp01((x-a)/Math.max(1e-6,b-a)); return t*t*(3-2*t); };
  const lerp = (a,b,t) => a+(b-a)*t;
  function program(vs,fs) {
    const p = gl.createProgram();
    for (const [kind,source] of [[gl.VERTEX_SHADER,vs],[gl.FRAGMENT_SHADER,fs]]) {
      const shader = gl.createShader(kind);
      gl.shaderSource(shader,source);
      gl.compileShader(shader);
      if (!gl.getShaderParameter(shader,gl.COMPILE_STATUS)) throw Error(gl.getShaderInfoLog(shader));
      gl.attachShader(p,shader);
      gl.deleteShader(shader);
    }
    gl.linkProgram(p);
    if (!gl.getProgramParameter(p,gl.LINK_STATUS)) throw Error(gl.getProgramInfoLog(p));
    return p;
  }

  function target(w,h,color,depth) {
    const f = gl.createFramebuffer();
    gl.bindFramebuffer(gl.FRAMEBUFFER,f);
    function attachment(format,point) {
      const t = gl.createTexture();
      gl.bindTexture(gl.TEXTURE_2D,t);
      gl.texStorage2D(gl.TEXTURE_2D,1,format,w,h);
      const filter = point === gl.DEPTH_ATTACHMENT ? gl.NEAREST : gl.LINEAR;
      gl.texParameteri(gl.TEXTURE_2D,gl.TEXTURE_MAG_FILTER,filter);
      gl.texParameteri(gl.TEXTURE_2D,gl.TEXTURE_MIN_FILTER,filter);
      for (const dir of [gl.TEXTURE_WRAP_S,gl.TEXTURE_WRAP_T])
        gl.texParameteri(gl.TEXTURE_2D,dir,gl.CLAMP_TO_EDGE);
      gl.framebufferTexture2D(gl.FRAMEBUFFER,point,gl.TEXTURE_2D,t,0);
      return t;
    }
    const rgb = color && attachment(color,gl.COLOR_ATTACHMENT0);
    if (!rgb) { gl.drawBuffers([gl.NONE]); gl.readBuffer(gl.NONE); }
    // Use the interpolated surface normal even at a silhouette. Differences
    // between adjacent depth pixels cross unrelated faces in a 2 by 2 quad.
    const normals = color && depth && attachment(gl.RGBA16F,gl.COLOR_ATTACHMENT1);
    if (normals) gl.drawBuffers([gl.COLOR_ATTACHMENT0,gl.COLOR_ATTACHMENT1]);
    const z = depth && attachment(gl.DEPTH_COMPONENT24,gl.DEPTH_ATTACHMENT);
    if (gl.checkFramebufferStatus(gl.FRAMEBUFFER) !== gl.FRAMEBUFFER_COMPLETE)
      throw Error('WebGL cannot allocate a picture of this size.');
    return {rgb,z,normals, bind() {
      gl.bindFramebuffer(gl.FRAMEBUFFER,f);
      gl.viewport(0,0,w,h);
    }, dispose() {
      if (rgb) gl.deleteTexture(rgb);
      if (z) gl.deleteTexture(z);
      if (normals) gl.deleteTexture(normals);
      gl.deleteFramebuffer(f);
    }};
  }

  let current;
  function use(p) { current=p; gl.useProgram(p); }
  const loc = name => gl.getUniformLocation(current,name);
  const scalar = (name,x) => { const l=loc(name); if (l!==null) gl.uniform1f(l,x); };
  const vec2u = (name,x,y) => { const l=loc(name); if (l!==null) gl.uniform2f(l,x,y); };
  const vector = (name,v) => { const l=loc(name); if (l!==null) gl.uniform3fv(l,v); };
  function texture(name,id,t) {
    gl.activeTexture(gl.TEXTURE0+id);
    gl.bindTexture(gl.TEXTURE_2D,t);
    const l=loc(name);
    if (l!==null) gl.uniform1i(l,id);
  }

  // KiCad 10 GLB uses tightly packed float3 arrays, local indices and rigid
  // transforms. Flatten these once. Some exports have over 10,000 primitives.
  const header = new DataView(bytes);
  const size = header.getUint32(12,true);
  const doc = JSON.parse(new TextDecoder().decode(new Uint8Array(bytes,20,size)));
  const singlePackage=doc.extras?.package===true;
  function array(id) {
    const a=doc.accessors[id], b=doc.bufferViews[a.bufferView];
    const start=28+size+(b.byteOffset||0)+(a.byteOffset||0);
    const step=a.type==='VEC3'?12:a.componentType===5123?2:4;
    check(start>=28+size && a.count>0 && (a.byteOffset||0)+a.count*step<=b.byteLength &&
          (!b.byteStride || b.byteStride===step));
    if (a.componentType===5126 && a.type==='VEC3') return new Float32Array(bytes,start,3*a.count);
    if (a.componentType===5123 && a.type==='SCALAR') return new Uint16Array(bytes,start,a.count);
    if (a.componentType===5125 && a.type==='SCALAR') return new Uint32Array(bytes,start,a.count);
    throw Error('Unsupported KiCad mesh data.');
  }
  const stride=10, solids=[], parts=[], refs=[''], visited=new Set();
  function check(valid) {
    if (!valid) throw Error('Invalid or oversized KiCad mesh data.');
  }
  let nv=0, ni=0;
  function collect(id,origin,basis,ref,level=0) {
    check(level<64 && !visited.has(id));
    visited.add(id);
    const node=doc.nodes[id];
    const t=node.translation||[0,0,0], q=node.rotation||[0,0,0,1];
    const rotate=v => add(add(scale(basis[0],v[0]),basis[1],v[1]),basis[2],v[2]);
    const pos=add(origin,rotate(t),1000);
    const axes=[[1,0,0],[0,1,0],[0,0,1]].map(v =>
      rotate(add(v,cross(q,add(cross(q,v),v,q[3])),2)));
    if (node.mesh!==undefined) {
      const mesh=doc.meshes[node.mesh];
      const layer=ref ? 0 : ['','PCB','copper','via','pad','soldermask','silkscreen']
        .indexOf(mesh.name.split('_').pop());
      (layer>0 ? solids : parts).push({pos,axes,mesh,layer,ref});
      for (const p of mesh.primitives) {
        nv+=doc.accessors[p.attributes.POSITION].count;
        ni+=doc.accessors[p.indices].count;
      }
    }
    for (const child of node.children||[]) collect(child,pos,axes,ref||node.name,level+1);
  }
  for (const id of doc.scenes[doc.scene].nodes)
    collect(id,[0,0,0],[[1,0,0],[0,0,1],[0,-1,0]],singlePackage?'Package':'');
  solids.sort((a,b)=>a.layer-b.layer);
  if (!singlePackage && (!solids.length || solids[0].layer!==1)) throw Error('KiCad did not export a board body.');
  check(Number.isSafeInteger(nv)&&Number.isSafeInteger(ni)&&nv>0&&ni>0&&nv<=8000000&&ni<=24000000);
  const vertices=new Float32Array(nv*stride), indices=new Uint32Array(ni);
  const lo=[Infinity,Infinity,Infinity], hi=lo.map(x=>-x);
  const bounds=[...lo], top=[...hi];
  let iv=0, low=0, high=0;
  // Collect triangle index chunks by layer/part so fly-through can animate layers bottom-up & drop parts.
  const pcbChunks=[], viaChunks=[], maskChunks=[], silkChunks=[], copperPrims=[], partMap=new Map(), refToPartId=new Map();
  for (const {pos,axes:[x,y,z],mesh,layer,ref} of solids.concat(parts)) {
    let part=0;
    if (ref) {
      part=refToPartId.get(ref)||0;
      if (!part) { part=refs.push(ref)-1; refToPartId.set(ref,part); }
    }
    let pInfo=null;
    if (part>0) {
      pInfo=partMap.get(ref);
      if (!pInfo) {
        pInfo={ref, chunks:[], minX:Infinity, maxX:-Infinity, minY:Infinity, maxY:-Infinity, minZ:Infinity, maxZ:-Infinity};
        partMap.set(ref,pInfo);
      }
    }
    for (const p of mesh.primitives) {
      const positions=array(p.attributes.POSITION), normals=array(p.attributes.NORMAL);
      // glTF specifies white if the primitive has no material or base color.
      const materialInfo=p.material===undefined ? {} : doc.materials[p.material];
      check(materialInfo);
      const color=materialInfo.pbrMetallicRoughness?.baseColorFactor??[1,1,1,1];
      // Some connector models use a warm tint for the stamped metal leads.
      const neutralMetal=color[0]>.38 && color[0]<.96 && color[2]>.22 &&
        Math.abs(color[0]-color[2])<.22 && Math.abs(color[1]-color[2])<.18;
      const goldMetal=color[0]>.62 && color[1]>.42 && color[2]<.35 && (color[0]-color[2])>.32 && (color[1]-color[2])>.16;
      const ceramic=/^C\d/i.test(ref)&&color[0]>color[1]*1.22&&color[1]>color[2]*1.35&&color[2]<.25
        && color[0]<.8 && color[1]<.5;
      const material=singlePackage ? ((materialInfo.pbrMetallicRoughness?.metallicFactor??0)>.5 ? 7 : 0)
        : layer>0 ? layer : !ceramic&&(neutralMetal||goldMetal) ? 7 : 0;
      const pigment=ceramic ? [.49,.255,.088] : color;
      check(positions.length===normals.length);
      const triangles=array(p.indices);
      check(triangles.length%3===0);
      const baseV=iv/stride;
      const chunk=new Uint32Array(triangles.length);
      for (let ti=0;ti<triangles.length;++ti) {
        const idx=triangles[ti];
        check(idx<positions.length/3);
        chunk[ti]=baseV+idx;
      }
      let pMinZ=Infinity, pMaxZ=-Infinity;
      for (let j=0;j<positions.length;j+=3) {
        for (let k=0;k<3;k++) {
          const v=pos[k]+1000*(positions[j]*x[k]+positions[j+1]*y[k]+positions[j+2]*z[k]);
          check(Number.isFinite(v));
          vertices[iv+k]=v;
          vertices[iv+k+3]=normals[j]*x[k]+normals[j+1]*y[k]+normals[j+2]*z[k];
          vertices[iv+k+6]=pigment[k];
          if (layer===1) { lo[k]=Math.min(lo[k],v); hi[k]=Math.max(hi[k],v); }
          bounds[k]=Math.min(bounds[k],v);
          top[k]=Math.max(top[k],v);
          if (k===2) { low=Math.min(low,v); high=Math.max(high,v); pMinZ=Math.min(pMinZ,v); pMaxZ=Math.max(pMaxZ,v); }
        }
        if (pInfo) {
          pInfo.minX=Math.min(pInfo.minX,vertices[iv]); pInfo.maxX=Math.max(pInfo.maxX,vertices[iv]);
          pInfo.minY=Math.min(pInfo.minY,vertices[iv+1]); pInfo.maxY=Math.max(pInfo.maxY,vertices[iv+1]);
          pInfo.minZ=Math.min(pInfo.minZ,vertices[iv+2]); pInfo.maxZ=Math.max(pInfo.maxZ,vertices[iv+2]);
        }
        vertices[iv+9]=material+8*part;
        iv+=stride;
      }
      if (layer===1) pcbChunks.push(chunk);
      else if (layer===2 || layer===4) copperPrims.push({chunk, zMin:pMinZ, zMax:pMaxZ, zMid:.5*(pMinZ+pMaxZ), layer});
      else if (layer===3) viaChunks.push(chunk);
      else if (layer===5) maskChunks.push(chunk);
      else if (layer===6) silkChunks.push(chunk);
      else if (pInfo) pInfo.chunks.push(chunk);
      else viaChunks.push(chunk);
    }
  }
  if (singlePackage) packageFrame(lo,hi,bounds,top);
  const center=scale(add(lo,hi),.5), extent=add(hi,lo,-1);
  const span=singlePackage ? Math.max(...extent) : Math.max(extent[0],extent[1]);
  const asmExtent=add(top,bounds,-1);
  const asmSpan=Math.max(span,asmExtent[0],asmExtent[1],asmExtent[2]);
  low-=center[2]; high-=center[2];
  for (let i=0;i<vertices.length;i+=stride)
    for (let k=0;k<3;k++) vertices[i+k]-=center[k];

  // Cluster planar copper/pad primitives by Z height bottom-to-top; full-thickness barrels join vias.
  const boardThick=Math.max(.4, extent[2]);
  const planarCopper=[];
  for (const cp of copperPrims) {
    if (cp.zMax-cp.zMin > boardThick*.55) viaChunks.push(cp.chunk);
    else planarCopper.push(cp);
  }
  planarCopper.sort((a,b)=>a.zMid-b.zMid);
  const layerBuckets=[];
  for (const cp of planarCopper) {
    const zRel=cp.zMid-center[2];
    const last=layerBuckets[layerBuckets.length-1];
    if (last && Math.abs(zRel-last.zMid)<.12) {
      last.chunks.push(cp.chunk);
    } else {
      layerBuckets.push({zMid:zRel, chunks:[cp.chunk]});
    }
  }
  const nCuLayers=layerBuckets.length;
  for (let li=0;li<nCuLayers;++li) {
    if (nCuLayers===1) layerBuckets[li].label='F.Cu';
    else if (li===0) layerBuckets[li].label='B.Cu';
    else if (li===nCuLayers-1) layerBuckets[li].label='F.Cu';
    else layerBuckets[li].label='In'+(nCuLayers-1-li)+'.Cu';
  }
  // Pack index buffer cleanly: PCB, bottom-to-top copper layers, vias, soldermask, silkscreen | parts.
  let ii=0;
  function packChunks(list) {
    const start=ii;
    for (const c of list) { indices.set(c,ii); ii+=c.length; }
    return {start, count:ii-start};
  }
  const ranges={
    pcb:packChunks(pcbChunks),
    copperLayers:layerBuckets.map(b=>({label:b.label, zMid:b.zMid, ...packChunks(b.chunks)})),
    vias:packChunks(viaChunks),
    mask:packChunks(maskChunks),
    silk:packChunks(silkChunks),
    parts:[]
  };
  const boardEnd=ii;
  const sortedParts=Array.from(partMap.values()).map(p=>{
    const side=(.5*(p.minZ+p.maxZ)>=center[2])?1:-1;
    const area=Math.max(.1,(p.maxX-p.minX)*(p.maxY-p.minY));
    return {...p, side, area};
  }).sort((a,b)=>(a.side-b.side)||(b.area-a.area));
  const partBounds=new Map();
  for (const p of sortedParts) {
    ranges.parts.push({ref:p.ref, side:p.side, area:p.area, ...packChunks(p.chunks)});
    const cx=.5*(p.minX+p.maxX)-center[0], cy=.5*(p.minY+p.maxY)-center[1], cz=.5*(p.minZ+p.maxZ)-center[2];
    const radius=Math.max(1.5, .5*Math.hypot(p.maxX-p.minX, p.maxY-p.minY, p.maxZ-p.minZ));
    partBounds.set(p.ref, {id:refToPartId.get(p.ref)||0, cx, cy, cz, radius, side:p.side});
  }
  check(ii===ni);

  gl.bindBuffer(gl.ARRAY_BUFFER,gl.createBuffer());
  gl.bufferData(gl.ARRAY_BUFFER,vertices,gl.STATIC_DRAW);
  gl.bindBuffer(gl.ELEMENT_ARRAY_BUFFER,gl.createBuffer());
  gl.bufferData(gl.ELEMENT_ARRAY_BUFFER,indices,gl.STATIC_DRAW);
  for (let i=0;i<3;i++) {
    gl.enableVertexAttribArray(i);
    gl.vertexAttribPointer(i,i===2?4:3,gl.FLOAT,false,stride*4,i*12);
  }
  const drawRange = (start,count) => { if (count>0) gl.drawElements(gl.TRIANGLES,count,gl.UNSIGNED_INT,start*4); };
  const draw = (count=cam.parts?ni:boardEnd) => gl.drawElements(gl.TRIANGLES,count,gl.UNSIGNED_INT,0);
)SCENE";

        js += R"SCENE(  // Canonical graphical projection catalog matching all 14 engineering projections.
  const PROJECTIONS = {
    'plan':        {mode:'ortho',       label:'Plan',        group:'Multiview'},
    'elevation':   {mode:'ortho',       label:'Elevation',   group:'Multiview'},
    'first-angle': {mode:'multiview',   label:'First-angle', group:'Multiview'},
    'third-angle': {mode:'multiview',   label:'Third-angle', group:'Multiview'},
    'isometric':   {mode:'ortho',       label:'Isometric',   group:'Axonometric'},
    'dimetric':    {mode:'ortho',       label:'Dimetric',    group:'Axonometric'},
    'trimetric':   {mode:'ortho',       label:'Trimetric',   group:'Axonometric'},
    'cabinet':     {mode:'oblique',     label:'Cabinet',     group:'Oblique'},
    'cavalier':    {mode:'oblique',     label:'Cavalier',    group:'Oblique'},
    'military':    {mode:'oblique',     label:'Military',    group:'Oblique'},
    '1-point':     {mode:'persp',       label:'1-point',     group:'Perspective'},
    '2-point':     {mode:'persp',       label:'2-point',     group:'Perspective'},
    '3-point':     {mode:'persp',       label:'3-point',     group:'Perspective'},
    'curvilinear': {mode:'curvilinear', label:'Curvilinear', group:'Perspective'}
  };
  const cam={
    blur:look.aperture, mask:look.masks.Green, parts:true, grid:false, stage:0,
    selectedPart:0, selectedRef:'',
    proj:'3-point', mode:'persp', shear:[0,0], lensShift:[0,0],
    fov:.27, orthoHalf:span*.6, curve:0, lift:0,
    target:[0,0,0], yaw:0, pitch:.70, distance:span*2
  };
  let flyState=null;
  function basisFor(yaw,pitch) {
    const c=Math.cos(yaw), s=Math.sin(yaw), a=Math.cos(pitch);
    const right=[c,s,0], back=[s*a,-c*a,Math.sin(pitch)], up=cross(back,right);
    return {right,up,back,axes:right.concat(up,back)};
  }
  function fitOrtho(right,up,back,shear,aspect,margin=1.16) {
    let minX=Infinity,maxX=-Infinity,minY=Infinity,maxY=-Infinity;
    for (let i=0;i<8;i++) {
      const v=top.map((_,k)=>((i>>k)&1?top:bounds)[k]-center[k]-cam.target[k]);
      const vx=right.reduce((s,x,k)=>s+x*v[k],0);
      const vy=up.reduce((s,x,k)=>s+x*v[k],0);
      const vz=back.reduce((s,x,k)=>s+x*v[k],0);
      const px=vx-shear[0]*vz, py=vy-shear[1]*vz;
      minX=Math.min(minX,px); maxX=Math.max(maxX,px);
      minY=Math.min(minY,py); maxY=Math.max(maxY,py);
    }
    const halfX=.5*(maxX-minX), halfY=.5*(maxY-minY);
    return Math.max(halfY, halfX*aspect)*margin;
  }
  function fitPersp(right,up,back,fov,aspect,margin=.82,liftRatio=0) {
    let dist=0;
    for (let i=0;i<8;i++) {
      const v=top.map((_,k)=>((i>>k)&1?top:bounds)[k]-center[k]-cam.target[k]);
      const vx=right.reduce((s,x,k)=>s+x*v[k],0);
      const vy=up.reduce((s,x,k)=>s+x*v[k],0);
      const vz=back.reduce((s,x,k)=>s+x*v[k],0);
      const half=Math.max(Math.abs(vx)*aspect, Math.abs(vy));
      dist=Math.max(dist, vz + half/(fov*margin));
    }
    if (liftRatio>0) dist*=1.12;
    return Math.max(dist, span*.65);
  }
  function preset(view) {
    flyState=null;
    const alias={hero:'3-point', top:'plan'};
    const id=alias[view]||view;
    const tall=extent[1]>extent[0];
    const aspect=canvas.height/Math.max(1,canvas.width);
    cam.target=add(scale(add(bounds,top),.5),center,-1);
    cam.shear=[0,0];
    cam.lensShift=[0,0];
    cam.fov=.27;
    cam.curve=0;
    cam.lift=0;
    if (id==='bottom') {
      cam.proj='bottom';
      cam.mode='persp';
      cam.target[2]=0;
      cam.yaw=0;
      cam.pitch=-Math.PI/2;
      const {right,up,back}=basisFor(cam.yaw,cam.pitch);
      cam.distance=fitPersp(right,up,back,cam.fov,aspect,.22/.27);
      return;
    }
    cam.proj=PROJECTIONS[id] ? id : '3-point';
    cam.mode=PROJECTIONS[cam.proj].mode;
    if (cam.proj==='3-point') {
      cam.target[2]=extent[2]*.5;
      cam.yaw=tall?1.17:-.35;
      cam.pitch=.70;
      const {right,up,back}=basisFor(cam.yaw,cam.pitch);
      cam.distance=fitPersp(right,up,back,cam.fov,aspect,.22/.27);
    } else if (cam.proj==='1-point') {
      cam.target[2]=extent[2]*.35;
      cam.yaw=tall?Math.PI/2:0;
      cam.pitch=0;
      cam.fov=.34;
      const {right,up,back}=basisFor(cam.yaw,cam.pitch);
      cam.distance=fitPersp(right,up,back,cam.fov,aspect,.76,.46);
      cam.lift=cam.distance*.44;
      cam.lensShift=[0, (cam.lift/(cam.fov*cam.distance))*.88];
    } else if (cam.proj==='2-point') {
      cam.target[2]=extent[2]*.35;
      cam.yaw=tall?1.02:-.58;
      cam.pitch=0;
      cam.fov=.33;
      const {right,up,back}=basisFor(cam.yaw,cam.pitch);
      cam.distance=fitPersp(right,up,back,cam.fov,aspect,.74,.48);
      cam.lift=cam.distance*.48;
      cam.lensShift=[0, (cam.lift/(cam.fov*cam.distance))*.90];
    } else if (cam.proj==='curvilinear') {
      cam.target[2]=extent[2]*.35;
      cam.yaw=tall?1.14:-.42;
      cam.pitch=.66;
      cam.fov=Math.tan(1.24);
      cam.curve=1.24;
      const {right,up,back}=basisFor(cam.yaw,cam.pitch);
      cam.distance=fitPersp(right,up,back,1.18,aspect,.88);
    } else if (cam.proj==='plan') {
      cam.target[2]=0;
      cam.yaw=0;
      cam.pitch=Math.PI/2;
      const {right,up,back}=basisFor(cam.yaw,cam.pitch);
      cam.orthoHalf=fitOrtho(right,up,back,cam.shear,aspect,1.18);
      cam.distance=cam.orthoHalf/.27;
    } else if (cam.proj==='elevation') {
      cam.target[2]=.5*(bounds[2]+top[2])-center[2];
      cam.yaw=tall?Math.PI/2:0;
      cam.pitch=0;
      const {right,up,back}=basisFor(cam.yaw,cam.pitch);
      cam.orthoHalf=fitOrtho(right,up,back,cam.shear,aspect,1.22);
      cam.distance=cam.orthoHalf/.27;
    } else if (cam.proj==='first-angle' || cam.proj==='third-angle') {
      cam.target[2]=.5*(bounds[2]+top[2])-center[2];
      cam.yaw=0;
      cam.pitch=Math.PI/2;
      const views=[[0,Math.PI/2],[0,0],[Math.PI/2,0]];
      let sharedHalf=0;
      for (const [vy,vp] of views) {
        const b=basisFor(vy,vp);
        sharedHalf=Math.max(sharedHalf, fitOrtho(b.right,b.up,b.back,[0,0],aspect,1.26));
      }
      cam.orthoHalf=sharedHalf;
      cam.distance=cam.orthoHalf/.27;
    } else if (cam.proj==='isometric') {
      cam.target[2]=extent[2]*.35;
      cam.yaw=-Math.PI/4;
      cam.pitch=Math.asin(Math.tan(Math.PI/6));
      const {right,up,back}=basisFor(cam.yaw,cam.pitch);
      cam.orthoHalf=fitOrtho(right,up,back,cam.shear,aspect,1.18);
      cam.distance=cam.orthoHalf/.27;
    } else if (cam.proj==='dimetric') {
      cam.target[2]=extent[2]*.35;
      cam.yaw=-Math.PI/4;
      cam.pitch=22*Math.PI/180;
      const {right,up,back}=basisFor(cam.yaw,cam.pitch);
      cam.orthoHalf=fitOrtho(right,up,back,cam.shear,aspect,1.18);
      cam.distance=cam.orthoHalf/.27;
    } else if (cam.proj==='trimetric') {
      cam.target[2]=extent[2]*.35;
      cam.yaw=-28*Math.PI/180;
      cam.pitch=31*Math.PI/180;
      const {right,up,back}=basisFor(cam.yaw,cam.pitch);
      cam.orthoHalf=fitOrtho(right,up,back,cam.shear,aspect,1.18);
      cam.distance=cam.orthoHalf/.27;
    } else if (cam.proj==='cabinet') {
      cam.target[2]=extent[2]*.3;
      cam.yaw=tall?Math.PI/2:0;
      cam.pitch=0;
      const f=.5*Math.SQRT1_2;
      cam.shear=[f,f];
      const {right,up,back}=basisFor(cam.yaw,cam.pitch);
      cam.orthoHalf=fitOrtho(right,up,back,cam.shear,aspect,1.22);
      cam.distance=cam.orthoHalf/.27;
    } else if (cam.proj==='cavalier') {
      cam.target[2]=extent[2]*.3;
      cam.yaw=tall?Math.PI/2:0;
      cam.pitch=0;
      const f=1.0*Math.SQRT1_2;
      cam.shear=[f,f];
      const {right,up,back}=basisFor(cam.yaw,cam.pitch);
      cam.orthoHalf=fitOrtho(right,up,back,cam.shear,aspect,1.22);
      cam.distance=cam.orthoHalf/.27;
    } else if (cam.proj==='military') {
      cam.target[2]=extent[2]*.3;
      cam.yaw=-Math.PI/4;
      cam.pitch=Math.PI/2;
      cam.shear=[0,-.95];
      const {right,up,back}=basisFor(cam.yaw,cam.pitch);
      cam.orthoHalf=fitOrtho(right,up,back,cam.shear,aspect,1.20);
      cam.distance=cam.orthoHalf/.27;
    }
  }
  function setFlythrough(t) {
    if (t===null || t===undefined) { flyState=null; return null; }
    const u=clamp01(Number(t));
    const tall=extent[1]>extent[0];
    const aspect=canvas.height/Math.max(1,canvas.width);
    const baseTarget=add(scale(add(bounds,top),.5),center,-1);
    const heroYaw=tall?1.17:-.35;
    cam.proj='3-point'; cam.mode='persp'; cam.shear=[0,0]; cam.lensShift=[0,0];
    cam.fov=.27; cam.curve=0; cam.lift=0; cam.parts=true;
    cam.target=[...baseTarget]; cam.target[2]=extent[2]*.5;
    const hb=basisFor(heroYaw,.70);
    const heroDist=fitPersp(hb.right,hb.up,hb.back,.27,aspect,.22/.27);
    const pb=basisFor(0,Math.PI/2);
    const planDist=fitPersp(pb.right,pb.up,pb.back,.27,aspect,.22/.27);
    // Smooth 5-phase cinematic camera sweep:
    // 0.00-0.12 bare substrate | 0.12-0.56 bottom-up copper & vias macro sweep
    // 0.56-0.66 mask & silkscreen settle | 0.66-0.86 components drop | 0.86-1.00 hero -> plan
    const p1=smooth(0,.12,u), p2=smooth(.12,.56,u), p3=smooth(.56,.66,u),
          p4=smooth(.66,.86,u), p5=smooth(.86,.94,u), p6=smooth(.93,1,u);
    let yaw=lerp(heroYaw-.36, heroYaw-.18, p1);
    yaw=lerp(yaw, heroYaw+.16, p2);
    yaw=lerp(yaw, heroYaw-.06, p3);
    yaw=lerp(yaw, heroYaw, p4);
    yaw=lerp(yaw, 0, p6);
    let pitch=lerp(.34, .25, p1);
    pitch=lerp(pitch, .43, p2);
    pitch=lerp(pitch, .56, p3);
    pitch=lerp(pitch, .68, p4);
    pitch=lerp(pitch, .72, p5);
    pitch=lerp(pitch, Math.PI/2-.001, p6);
    let dist=lerp(heroDist*.86, heroDist*.60, p1);
    dist=lerp(dist, heroDist*.68, p2);
    dist=lerp(dist, heroDist*.94, p3);
    dist=lerp(dist, heroDist*1.02, p4);
    dist=lerp(dist, heroDist*.98, p5);
    dist=lerp(dist, planDist, p6);
    const driftX=extent[0]*lerp(-.14, .10, p2)*(1-p3);
    const driftY=extent[1]*lerp(-.10, .08, p2)*(1-p3);
    cam.target=[baseTarget[0]+driftX, baseTarget[1]+driftY, lerp(0, extent[2]*.5, p3)*(1-p6)];
    cam.yaw=yaw; cam.pitch=pitch; cam.distance=dist;
    cam.blur=lerp(.35, 1.15, p1)*(1-p3) + lerp(0, .55, p3)*(1-p5);
    // Compute layer reveal (bottom-up), via growth, mask/silk fade, and component drop states.
    const nL=Math.max(1, ranges.copperLayers.length);
    const layerStates=ranges.copperLayers.map((L,idx)=>{
      const slot=.40/nL;
      const start=.12+idx*slot;
      const end=Math.min(.55, start+slot*1.25);
      const prog=smooth(start, end, u);
      return {label:L.label, prog, sweep:lerp(-.18, 1.38, prog)};
    });
    const viaProg=smooth(.34, .56, u);
    const viaMaxZ=lerp(lo[2]-center[2]-.1, hi[2]-center[2]+.2, viaProg);
    const maskAlpha=smooth(.56, .63, u);
    const silkAlpha=smooth(.60, .66, u);
    const nP=ranges.parts.length;
    const dropH=Math.max(span*.28, 18);
    let placedParts=0;
    const botParts=ranges.parts.filter(p=>p.side<0);
    const topParts=ranges.parts.filter(p=>p.side>=0);
    let bi=0, ti=0;
    const partStates=ranges.parts.map(p=>{
      let t0, t1;
      if (p.side<0) {
        const f=botParts.length>1 ? (bi++)/(botParts.length-1) : 0;
        t0=.66+f*.055; t1=t0+.055;
      } else {
        const f=topParts.length>1 ? (ti++)/(topParts.length-1) : 0;
        t0=.68+f*.125; t1=t0+.065;
      }
      const local=clamp01((u-t0)/Math.max(1e-5, t1-t0));
      const ease=1-Math.pow(1-local, 3);
      if (local>0) placedParts++;
      return {visible:local>0, dz:p.side*dropH*(1-ease), alpha:smooth(0, .25, local)};
    });
    const activeLayers=layerStates.filter(s=>s.prog>0).length;
    let label='Fly-through';
    if (u<.12) label='Fly-through · Bare substrate';
    else if (u<.56) {
      const cur=layerStates[Math.max(0, activeLayers-1)];
      label='Fly-through · Layer '+activeLayers+'/'+nL+(cur?' ('+cur.label+')':'')+(viaProg>.05?' + Vias':'');
    } else if (u<.66) label='Fly-through · Solder mask & silkscreen';
    else if (u<.86) label='Fly-through · Placing parts ('+placedParts+'/'+nP+')';
    else if (u<.94) label='Fly-through · 3/4 Studio Hero';
    else label='Fly-through · Plan view';
    flyState={u, layerStates, viaProg, viaMaxZ, maskAlpha, silkAlpha, partStates,
              activeLayers, totalLayers:nL, placedParts, totalParts:nP, label};
    return flyState;
  }
  function frame(overrideYaw,overridePitch) {
    const yaw=overrideYaw!==undefined?overrideYaw:cam.yaw;
    const pitch=overridePitch!==undefined?overridePitch:cam.pitch;
    const {right,up,back,axes}=basisFor(yaw,pitch);
    const eye=add(add(cam.target,back,cam.distance),up,overrideYaw!==undefined?0:cam.lift);
    return {eye,axes,right,up,back};
  }

  preset('3-point');

  // Make a relief map for the coating from outer copper faces only (never inner layers).
  const relief=target(4096,4096,gl.RGBA8,false);
  const bake=program(`#version 300 es
layout(location=0) in vec3 point;
layout(location=2) in vec4 data;
uniform float span,outerZ;
uniform vec2 inkShift;
out vec4 face;
void main(){
  vec2 side=point.z>0.?vec2(1,0):vec2(0,1);
  bool isOuter=abs(point.z)>=outerZ || data.w>=5.;
  face=data.w==5.?vec4(0.,0.,side):vec4(side,0.,0.);
  if(data.w==6.) face*=.25;
  gl_Position=vec4(point.xy*2./span+inkShift,(isOuter&&data.w>=2.)?0.:2.,1.);
}`,`#version 300 es
precision highp float;
in vec4 face;
out vec4 color;
void main(){color=face;}`);
  use(bake);
  scalar('span',span);
  scalar('outerZ',Math.max(0, .5*extent[2]-.14));
  relief.bind();
  gl.enable(gl.BLEND);
  gl.blendEquation(gl.MAX);
  draw(ranges.silk.start);
  // Sample each stroke four times. Red stores front ink and green stores back ink.
  // The mesh still defines the outline, even for strokes narrower than one texel.
  const inkSize=ranges.silk.count?4096:1;
  const inkMap=target(inkSize,inkSize,gl.RG8,false);
  if (ranges.silk.count) {
    gl.blendEquation(gl.FUNC_ADD);
    gl.blendFunc(gl.ONE,gl.ONE);
    for (const x of [-.5,.5]) for (const y of [-.5,.5]) {
      vec2u('inkShift',x/inkSize,y/inkSize);
      drawRange(ranges.silk.start,ranges.silk.count);
    }
  }
  gl.disable(gl.BLEND);

  const contacts=makeContactMap({gl,span,boardThick,parts:sortedParts,partBounds,program,target,use,scalar,
                                 drawRange,boardEnd,ni});
  // The fly-through uses alpha blending after the contact map uses MAX.
  gl.blendEquation(gl.FUNC_ADD);
  const shadow=target(2048,2048,null,true);
  gl.bindTexture(gl.TEXTURE_2D,shadow.z);
  gl.texParameteri(gl.TEXTURE_2D,gl.TEXTURE_COMPARE_MODE,gl.COMPARE_REF_TO_TEXTURE);
  gl.texParameteri(gl.TEXTURE_2D,gl.TEXTURE_MIN_FILTER,gl.LINEAR);
  gl.texParameteri(gl.TEXTURE_2D,gl.TEXTURE_MAG_FILTER,gl.LINEAR);
  const lightPass=program(`#version 300 es
layout(location=0) in vec3 point;
uniform mat3 light;
uniform vec3 partOffset;
void main(){ gl_Position=vec4(light*(point+partOffset),1.); }`,`#version 300 es
precision highp float;
void main(){}`);
)SCENE";

        js += R"SCENE(  const surface=program(`#version 300 es
layout(location=0) in vec3 point;
layout(location=1) in vec3 normal;
layout(location=2) in vec4 data;
uniform mat3 axes;
uniform vec3 eye,targetPos,partOffset;
uniform vec2 shift,zoom,shear;
uniform float clip,isOrtho,orthoDepth;
out vec3 P,N;
flat out vec4 paint;
void main(){
  vec3 wp=point+partOffset;
  if (isOrtho>.5) {
    vec3 v=(wp-targetPos)*axes;
    vec2 p=v.xy-shear*v.z;
    gl_Position=vec4(p*zoom+shift,-v.z/orthoDepth,1.);
  } else {
    vec3 v=(wp-eye)*axes;
    gl_Position=vec4(v.xy*zoom-shift*v.z,-v.z-2.*clip,-v.z);
  }
  P=wp; N=normal; paint=data;
}`,`#version 300 es
precision highp float;
uniform highp sampler2DShadow depthMap;
uniform sampler2D relief;
uniform sampler2D inkMap;
uniform float inkAlpha;
uniform mat3 light;
uniform vec3 eye,key,mask,layerTint;
uniform vec2 shear;
uniform float span,side,picking,isOrtho,flyGlass,sweepPos,viaMaxZ,bareCopper,selectedPart;
uniform mat3 axes;
in vec3 P,N;
flat in vec4 paint;
layout(location=0) out vec4 color;
layout(location=1) out vec4 surfaceNormal;

float hash(vec3 p){
  p=fract(p*vec3(.1031,.11369,.13787));
  p+=dot(p,p.yzx+19.19);
  return fract((p.x+p.y)*p.z);
}
float vnoise(vec3 p){
  vec3 i=floor(p), f=fract(p);
  f=f*f*(3.-2.*f);
  float n000=hash(i), n100=hash(i+vec3(1,0,0)), n010=hash(i+vec3(0,1,0)), n110=hash(i+vec3(1,1,0));
  float n001=hash(i+vec3(0,0,1)), n101=hash(i+vec3(1,0,1)), n011=hash(i+vec3(0,1,1)), n111=hash(i+vec3(1,1,1));
  return mix(mix(mix(n000,n100,f.x),mix(n010,n110,f.x),f.y),
             mix(mix(n001,n101,f.x),mix(n011,n111,f.x),f.y),f.z);
}
float fbm(vec3 p){
  return .55*vnoise(p)+.30*vnoise(p*2.13+7.1)+.15*vnoise(p*4.41+13.7);
}
float copper(vec2 uv) {
  vec2 c=texture(relief,uv).rg;
  return P.z>0.?c.x:c.y;
}
float ink(vec2 uv){
  vec2 c=texture(inkMap,uv).rg;
  return P.z>0.?c.r:c.g;
}
// KiCad puts the ink surface 0.025 mm above the mask.
const float inkHeight=.025;
vec2 inkGradient(vec2 uv,vec2 d){
  return vec2(ink(uv-d)-ink(uv+d),ink(uv-d.yx)-ink(uv+d.yx));
}
vec2 inkSlope(vec2 uv){
  // Use two radii to round the shoulder where the stroke meets its flat top.
  float radius=max(inkHeight,span/float(textureSize(inkMap,0).x));
  vec2 d=vec2(radius/span,0.);
  return (.46*inkGradient(uv,.55*d)+.32*inkGradient(uv,1.22*d))*(inkHeight/radius);
}
${studioSurface}
void main(){
  int kind=int(paint.w)%8;
  float edgeGlow=0.;
  if (sweepPos<1.35) {
    float coord=(P.x/max(span,1.)+.5)*.72+(P.y/max(span,1.)+.5)*.28;
    if (coord>sweepPos) discard;
    edgeGlow=smoothstep(sweepPos-.065,sweepPos,coord);
  }
  if ((kind==3 || (kind==4 && bareCopper>.5)) && P.z>viaMaxZ) discard;
  vec3 V=isOrtho>.5 ? normalize(axes*vec3(shear,1.)) : normalize(eye-P);
  vec3 n=normalize(N);
  if(dot(n,V)<0.)n=-n;
  vec3 base=paint.rgb;
  float rough=.44,metal=0.,coat=.024;
  float grain=hash(floor(P*148.))-.5;
  float speck=hash(floor(P*60.))-.5;
  float smudge=fbm(P*.38)-.5;
  float bias=span*.00045;
  vec3 q=light*(P+bias*n)*.5+.5;
  float lit=bareCopper>.5 ? 1. : visibility(vec3(q.xy,q.z-.00013));
  float contact=1.;
  float pixel=max(length(dFdx(P)),length(dFdy(P)));
  if(kind==5){
    vec2 uv=P.xy/span+.5;
    if(inkAlpha>0.){
      vec2 towardLight=key.xy*(inkHeight/(span*abs(key.z)));
      contact-=inkAlpha*(.27*ink(uv)+.50*ink(uv+towardLight));
    }
    float cu=copper(uv);
    vec2 dx=vec2(max(.020/span,1./4096.),0.);
    vec2 slope=vec2(copper(uv-dx)-copper(uv+dx),copper(uv-dx.yx)-copper(uv+dx.yx));
    n=normalize(n+vec3(slope*clamp(.0175/(dx.x*span),.18,.74),0));
    float darkMask=step(max(max(mask.r,mask.g),mask.b),.04);
    vec3 substrate=mask*mix(.32,.52,darkMask);
    vec3 covered=mix(mask*vec3(1.22,.96,.81),vec3(.018,.018,.017),darkMask);
    float transmission=exp(-.19/max(.16,dot(n,V)));
    base=mix(substrate,covered,cu*transmission);
    rough=clamp(mix(.34,.48,darkMask)+smudge*.13+grain*.065-.055*cu,.19,.60);
    coat=mix(.015,.009,darkMask);
  }else if(kind==6){
    // Keep the grain fixed to the board. Fade it when a pixel covers several grains.
    float detail=1.-smoothstep(.007,.035,pixel);
    vec3 p=P*72.;
    vec2 grainSlope=vec2(vnoise(p),vnoise(p+12.7))-.5;
    float grainHeight=detail*(vnoise(p-5.1)-.5);
    vec2 slope=inkSlope(P.xy/span+.5);
    n=normalize(n+vec3(slope+.38*detail*grainSlope,0.));
    base=vec3(.86,.85,.79)*(1.+.13*grainHeight);
    rough=.55+.18*grainHeight-.13*length(slope);
    coat=.012;
  }else if(kind==1){
    if (flyGlass>.5) {
      base=vec3(.011,.013,.017);
      rough=.24;
      coat=.045;
    } else {
      float ply=.84+.09*sin(20.*P.z)+.055*sin(54.*P.z+1.1);
      float weave=sin(32.*(P.x+P.y))*sin(42.*P.z);
      base=vec3(.39,.19,.057)*ply*(1.+.11*weave+.22*grain);
      rough=.58;
      coat=.009;
    }
  }else if(kind==4||kind==2||kind==3){
    float scratches=vnoise(vec3(P.x*1.6,P.y*145.,P.z*3.))-.5;
    float brush=.96+.14*scratches+.05*grain;
    vec3 finish=kind==4?vec3(.98,.64,.205):vec3(.94,.47,.215);
    base=(bareCopper>.5?vec3(.86,.42,.18)*layerTint:finish)*brush;
    rough=clamp(.27+smudge*.10+scratches*.13,.15,.44);
    metal=.94;
    coat=0.;
    if(kind==4&&populated>0.&&bareCopper<.5&&abs(n.z)>.8){
      float solder=fillet(n);
      base=mix(base,vec3(.69,.73,.76),solder);
      rough=mix(rough,.23+.08*speck,solder);
    }
  }else if(kind==7){
    // Brushed/cloudy micro-roughness on metal cans, heatsink tabs, shields, and connectors.
    float isGold=step(.30,base.r-base.b)*step(.40,base.g);
    float microBrush=fbm(vec3(P.x*3.1,P.y*.55,P.z*.9))-.5;
    float brush=.96+.04*sin((P.x+P.y)*140.+P.z*90.+grain*1.8);
    base=mix(vec3(.87,.87,.86),vec3(.96,.77,.37),isGold)*brush;
    rough=clamp(mix(${look.tinRoughness},.20,isGold)+smudge*.22+microBrush*.10,.09,.48);
    metal=mix(.93,.95,isGold);
    coat=0.;
  }else{
    float black=1.-smoothstep(.025,.09,max(max(base.r,base.g),base.b));
    vec2 ink=texture(contacts,P.xy/span+.5).rg;
    float mark=(P.z>0.?ink.r:ink.g)*smoothstep(.86,.98,abs(n.z));
    base=mix(base,vec3(.009,.010,.012)+base*.25+vec3(.12*mark),black);
    rough=clamp(.52+smudge*.10+grain*.08+.08*black,.32,.75);
    coat=.004;
  }
  float bump=kind==1?.10:kind==5?.022:kind==7?.033:.03;
  if(kind!=6)n=normalize(n+bump*vec3(grain,speck,grain*speck));
  float cone=min(.4,.26*length(fwidth(n)));
  vec3 result=contact*illuminate(n,V,base,min(1.,rough+cone),metal,coat,lit);
  if(kind==1 && flyGlass<.5) result*=mix(1.,.34,abs(n.z));
  if(kind==2 && bareCopper<.5 && abs(n.z)>.5){
    vec2 coating=texture(relief,P.xy/span+.5).ba;
    float covered=P.z>0.?coating.x:coating.y;
    result=mix(result,.22*mask,smoothstep(.04,.25,covered));
  }
  if (edgeGlow>.01) result+=vec3(.95,.50,.18)*edgeGlow*.45;
  if (flyGlass<.5 && kind!=6) result*=1.+grain*(kind==5?.07:.13)+speck*(kind==1?.16:.03);
  float id=floor(paint.w/8.);
  if (selectedPart>.5 && abs(id-selectedPart)<.5) {
    float selRim=pow(1.-clamp(dot(n,V),0.,1.),1.8);
    result=mix(result,vec3(1.0,.76,.18),.34+.46*selRim)+vec3(.24,.14,.02);
  }
  color=vec4(result,kind==7?${look.tinReflection}:metal>.5?${look.padReflection}:kind==5?.11:.022);
  surfaceNormal=picking>0.?vec4(mod(id,256.),floor(id/256.),0,0):vec4(n*axes,0);
}`);
)SCENE";

        js += R"SCENE(  const quad=`#version 300 es
out vec2 uv;
void main(){
  uv=vec2(gl_VertexID==1?2.:0.,gl_VertexID==2?2.:0.);
  gl_Position=vec4(uv*2.-1.,1.,1.);
}`;
  // The moving camera sees the same area light on every frame. Filter its
  // center shadow in board space once per side, independent of screen zoom.
  const shadows=[target(768,768,gl.R8,false),target(768,768,gl.R8,false)];
  const soften=program(quad,`#version 300 es
precision highp float;
uniform highp sampler2DShadow depthMap;
uniform mat3 light;
uniform float span,plane;
in vec2 uv;
out vec4 color;
void main(){
  vec3 p=vec3((uv-.5)*span*1.6,plane);
  vec2 dir=vec2(1.,0.);
  float sum=0.;
  float radius=(abs(plane)+.8)*${look.lightWidth}*.55;
  for(int i=0;i<64;i++){
    vec2 d=dir*radius*sqrt((float(i)+.5)/64.);
    vec3 q=light*(p+vec3(d,0))*.5+.5;
    sum+=texture(depthMap,q);
    dir=mat2(-.73737,.67549,-.67549,-.73737)*dir;
  }
  color=vec4(sum/64.,0.,0.,1.);
}`);
  const mat=program(quad,`#version 300 es
precision highp float;
uniform highp sampler2DShadow depthMap;
uniform vec3 eye,targetPos;
uniform mat3 axes,light;
uniform vec2 zoom,shift,shear;
uniform float plane,span,moving,isOrtho,gridOn,stageMode;
uniform highp sampler2D softShadow;
in vec2 uv;
layout(location=0) out vec4 color;
layout(location=1) out vec4 surfaceNormal;
float grid(vec2 p,float width){
  vec2 d=abs(fract(p-.5)-.5);
  vec2 a=max(fwidth(p),vec2(.00001));
  vec2 line=1.-smoothstep(vec2(0.),a, d-width+a*.5);
  return max(line.x,line.y);
}
vec3 studioBackdrop(vec2 localUv){
  vec2 g=(localUv-vec2(.32,.72))*vec2(1.12,1.0);
  float glow=exp(-1.7*dot(g,g));
  vec2 c=(localUv-.5)*vec2(1.12,1.0);
  float vig=clamp(1.-.58*dot(c,c),.48,1.);
  if (stageMode>.5 && stageMode<1.5) {
    // Lightbox White: soft off-white photography tent (#ededeb -> #d8d8d4).
    return mix(vec3(.64,.64,.615),vec3(.88,.88,.855),glow)*mix(.86,1.,vig);
  }
  if (stageMode>=1.5) {
    // Studio Dark: deep dark slate studio cyclorama (also used during copper fly-through).
    float dvig=clamp(1.-.78*dot(c,c),.25,1.);
    return mix(vec3(.0042,.0065,.011),vec3(.024,.036,.054),glow)*dvig;
  }
  // Studio Gray (default): clean neutral warm-gray cyclorama (#7a7976 -> #52514e).
  return mix(vec3(.115,.113,.108),vec3(.235,.231,.222),glow)*vig;
}
void main(){
  vec2 localUv=uv;
  vec3 bg=studioBackdrop(localUv);
  vec3 p;
  float hitFloor=0.;
  if (isOrtho>.5) {
    vec2 pObl=(2.*localUv-1.-shift)/zoom;
    vec3 ro=targetPos+axes*vec3(pObl,0.);
    vec3 rd=axes*vec3(shear,1.);
    if (abs(rd.z)>.05) {
      float t=(plane-ro.z)/rd.z;
      p=ro+t*rd;
      hitFloor=1.;
    }
  } else {
    vec3 ray=axes*vec3((2.*localUv-1.-shift)/zoom,-1.);
    if (abs(ray.z)>1e-4) {
      float t=(plane-eye.z)/ray.z;
      if (t>0.) { p=eye+t*ray; hitFloor=1.; }
    }
  }
  vec3 col=bg;
  if (hitFloor>.5) {
    vec2 m=p.xy/span;
    float floorReach=exp(-.42*dot(m,m));
    vec3 q=light*p*.5+.5;
    float shadow=texture(depthMap,q);
    if(moving>0.) shadow=texture(softShadow,m/1.6+.5).r;
    if(max(abs(q.x-.5),abs(q.y-.5))>.5) shadow=1.;
    // Grounded soft studio contact shadow: deep AO core directly under the board feathering cleanly into backdrop.
    float contactCurve=smoothstep(.02,.92,shadow);
    float darkFloor=(stageMode>.5 && stageMode<1.5) ? .24 : (stageMode>=1.5 ? .06 : .0045);
    float contactDark=mix(darkFloor,1.,contactCurve);
    col=bg*mix(1.,contactDark,smoothstep(.02,.35,floorReach));
    if (gridOn>.5) {
      float shade=exp(-1.1*dot(m,m));
      vec2 cell=p.xy/(span>86.?10.:5.);
      float major=grid(cell,.009),minor=grid(cell*2.,.008);
      vec2 tick=abs(fract(cell)-.5);
      float line=max(major,.16*minor*step(.22,max(tick.x,tick.y)));
      vec3 gCol=(stageMode>.5 && stageMode<1.5) ? vec3(-.16,-.16,-.16) : vec3(.22,.24,.26);
      col+=gCol*(line*.20)*(.18+.82*shadow)*shade;
    }
  }
  surfaceNormal=vec4(0.);
  color=vec4(col,0.);
}`);

  const combine=program(quad,`#version 300 es
precision highp float;
uniform highp sampler2D picture,prior,normals;
uniform highp sampler2D depth;
uniform float clip,phase,preview,focusDistance,isOrtho,orthoDepth,multiMode;
uniform vec2 zoom,shift,shear;
vec2 paneUv(vec2 p,out vec2 lo,out vec2 hi){
  if (multiMode<.5) { lo=vec2(0.); hi=vec2(1.); return p; }
  lo=step(vec2(.5),p)*.5;
  hi=lo+.5;
  return (p-lo)*2.;
}
vec3 point(vec2 p){
  vec2 lo,hi;
  vec2 lp=paneUv(p,lo,hi);
  float rawD=texture(depth,p).r;
  if (isOrtho>.5) {
    float vz=-(2.*rawD-1.)*orthoDepth;
    vec2 xy=(2.*lp-1.-shift)/zoom+shear*vz;
    return vec3(xy,vz);
  }
  float d=clip/max(1.e-7,1.-rawD);
  return vec3((2.*lp-1.-shift)/zoom,-1.)*d;
}
vec3 finish(vec2 p,vec4 pixel){
  vec2 lo,hi;
  paneUv(p,lo,hi);
  float rawD=texture(depth,p).r;
  if (rawD>=.99999) return pixel.rgb;
  vec3 center=point(p);
  vec3 normal=texture(normals,p).xyz;
  if (isOrtho<.5 && center.z < -clip*500.) return pixel.rgb;
  if (dot(normal,normal)<.01) return pixel.rgb;
  vec3 seed=fract(vec3(gl_FragCoord.xyx)*vec3(.1031,.1030,.0973));
  seed+=dot(seed,seed.yzx+33.33);
  float t=6.2831853*fract((seed.x+seed.y)*seed.z+phase);
  vec2 dir=vec2(cos(t),sin(t));
  float sum=0.;
  float bevel=0.;
  vec2 paneScale=multiMode>.5?vec2(.5):vec2(1.);
  for(int i=0;i<12;i++){
    float u=(float(i)+.5)/12.;
    vec2 stepUv=isOrtho>.5
      ? dir*(.032+1.25*u*u)*zoom*paneScale
      : -dir*(.036+1.4*u*u)*zoom/center.z;
    vec2 tap=clamp(p+stepUv,lo+.001,hi-.001);
    vec3 d=point(tap)-center;
    float r=length(d);
    // A nearby face with a different normal catches a narrow highlight on a convex edge.
    if(i<3 && r<.22 && dot(d,normal)<-.004){
      vec3 other=texture(normals,tap).xyz;
      float turn=clamp(1.-dot(normal,other),0.,1.);
      bevel+=turn*max(0.,dot(other,normalize(vec3(-.45,.7,.55))))*(1.-smoothstep(.04,.22,r));
    }
    float horizon=max(0.,(dot(d,normal)-.009)/max(.01,r)-.045);
    sum+=horizon*(1.-smoothstep(.25,3.6,r))*(1.+.5*(1.-smoothstep(.04,.32,r)));
    dir=mat2(-.73737,.67549,-.67549,-.73737)*dir;
  }
  vec3 rgb=pixel.rgb+vec3(.96,.98,1.)*(.11*bevel);
  vec3 viewDir=isOrtho>.5 ? normalize(vec3(-shear,-1.)) : normalize(center);
  vec3 ray=reflect(viewDir,normal);
  ray.xy+=dir*(pixel.a>.20?.14:.32);
  if(pixel.a>.05 && ray.z<.93){
    for(int i=1;i<=16;i++){
      float stepLength=.014*pow(float(i)+fract(phase*13.)-.5,2.);
      vec3 pos=center+ray*stepLength;
      vec2 atLocal=isOrtho>.5
        ? .5+.5*((pos.xy-shear*pos.z)*zoom+shift)
        : .5+.5*shift-.5*zoom*pos.xy/pos.z;
      if(any(greaterThan(abs(atLocal-.5),vec2(.5))))break;
      vec2 at=lo+atLocal*(hi-lo);
      float behind=point(at).z-pos.z;
      if(behind>.01 && behind<.06+stepLength*.27){
        float f=pixel.a*(1.-smoothstep(1.,3.6,stepLength));
        vec3 reflection=texture(picture,at).rgb;
        rgb=mix(rgb,min(reflection,vec3(.75)),f);
        break;
      }
    }
  }
  if(preview>0. && isOrtho<.5){
    float radius=min(.014,preview*abs(1./center.z+1./focusDistance));
    if(radius>.00035){
      for(int i=0;i<8;i++){
        rgb+=texture(picture,p+dir*zoom*radius*sqrt((float(i)+.5)/8.)).rgb;
        dir=mat2(-.73737,.67549,-.67549,-.73737)*dir;
      }
      rgb/=9.;
    }
  }
  return rgb*max(.06,exp(-sum*${look.contact}*1.55));
}
uniform float weight;
in vec2 uv;
out vec4 color;
void main(){
  vec3 v=finish(uv,texture(picture,uv));
  color=vec4(mix(texture(prior,uv).rgb,v,weight),1.);
}`);
)SCENE";

        js += R"SCENE(  const film=program(quad,`#version 300 es
precision highp float;
uniform highp sampler2D image,motionImage;
uniform float exposure,curve,aspect,multiMode;
uniform vec2 res;
in vec2 uv;
out vec4 color;
${studioFilm}
vec2 sampleUv(vec2 p){
  if (curve<=.01) return p;
  vec2 q=(p*2.-1.)*vec2(aspect,1.);
  float r=length(q);
  if (r<1e-5) return vec2(.5);
  float maxR=length(vec2(aspect,1.));
  float theta=(r/maxR)*curve;
  float rRect=(tan(theta)/tan(curve))*maxR;
  vec2 qRect=q*(rRect/r);
  return .5+.5*qRect/vec2(aspect,1.);
}
void main(){
  vec2 suv=sampleUv(uv);
  vec3 x=texture(image,suv).rgb;
  if(exposure<1.)x=mix(texture(motionImage,suv).rgb,x,exposure);
  x*=1.-.18*dot(uv-.5,uv-.5);
  if(multiMode<.5){
    vec3 glow=bloom(image,suv);
    if(exposure<1.)glow=mix(bloom(motionImage,suv),glow,exposure);
    x+=glow;
  }
  x=aces(x);
  if (multiMode>.5) {
    vec2 px=abs(uv-.5)*res;
    if (min(px.x,px.y)<1.0) x=mix(x,vec3(.30,.37,.48),.75);
  }
  color=vec4(x,1.);
}`);
  if(!gl.getExtension('EXT_color_buffer_float'))throw Error('The 3D scene needs floating-point color buffers.');
  const probe=target(1,1,gl.RGBA32F,false);
  const distancePass=program(quad,`#version 300 es
precision highp float;
uniform highp sampler2D depth;
uniform highp sampler2D normals;
uniform vec2 cursor;
uniform float clip,isOrtho,orthoDepth;
out vec4 color;
void main(){
  float d=texture(depth,cursor).r;
  ivec2 size=textureSize(normals,0);
  vec2 id=texelFetch(normals,clamp(ivec2(cursor*vec2(size)),ivec2(0),size-1),0).rg;
  float dist=isOrtho>.5 ? (d<1.?-(2.*d-1.)*orthoDepth:0.) : (d<1.?clip/(1.-d):0.);
  color=vec4(dist,dot(id,vec2(1,256)),0.,0.);
}`);
  let shot,prior,next,motion,width,height;
  function mapCurvilinearCursor(cursor) {
    if (cam.curve<=.01) return cursor;
    const aspect=canvas.width/Math.max(1,canvas.height);
    const qx=(cursor[0]*2-1)*aspect, qy=cursor[1]*2-1;
    const r=Math.hypot(qx,qy);
    if (r<1e-5) return [.5,.5];
    const maxR=Math.hypot(aspect,1);
    const theta=(r/maxR)*cam.curve;
    const rRect=(Math.tan(theta)/Math.tan(cam.curve))*maxR;
    return [.5+.5*(qx*rRect/r)/aspect, .5+.5*(qy*rRect/r)];
  }
  function setBlendAlpha(alpha) {
    if (alpha>=.995) { gl.disable(gl.BLEND); return; }
    gl.enable(gl.BLEND);
    gl.blendColor(0,0,0,alpha);
    gl.blendFuncSeparate(gl.CONSTANT_ALPHA,gl.ONE_MINUS_CONSTANT_ALPHA,gl.ZERO,gl.ONE);
  }
  function drawFlyLight(fly) {
    vector('partOffset',[0,0,0]);
    drawRange(ranges.pcb.start, ranges.pcb.count);
    for (let li=0;li<ranges.copperLayers.length;++li) {
      if (fly.layerStates[li].prog>0) drawRange(ranges.copperLayers[li].start, ranges.copperLayers[li].count);
    }
    if (fly.viaProg>0) drawRange(ranges.vias.start, ranges.vias.count);
    if (fly.maskAlpha>.05) drawRange(ranges.mask.start, ranges.mask.count);
    if (fly.silkAlpha>.05) drawRange(ranges.silk.start, ranges.silk.count);
    for (let pi=0;pi<ranges.parts.length;++pi) {
      const ps=fly.partStates[pi];
      if (!ps.visible) continue;
      vector('partOffset',[0,0,ps.dz]);
      drawRange(ranges.parts[pi].start, ranges.parts[pi].count);
    }
    vector('partOffset',[0,0,0]);
  }
  function drawFlySurface(fly, camFn, lens, axes, zx, zy, shX, shY, side, plane, key, penumbra, i) {
    const isGlass=fly.maskAlpha<.98;
    const tints=[[1.0,.62,.36],[.95,.78,.36],[.92,.58,.48],[1.0,.76,.42]];
    if (isGlass) {
      // Draw studio floor first so translucent smoked substrate & gleaming copper layers sit over the grounded shadow.
      gl.disable(gl.DEPTH_TEST);
      gl.depthMask(false);
      camFn(mat,lens,axes,zx,zy,shX,shY,cam.shear);
      scalar('plane',plane);
      scalar('moving',!i?1:0);
      texture('softShadow',1,penumbra.rgb);
      gl.drawArrays(gl.TRIANGLES,0,3);
      gl.enable(gl.DEPTH_TEST);
      gl.depthMask(true);
      gl.depthFunc(gl.LESS);
      camFn(surface,lens,axes,zx,zy,shX,shY,cam.shear);
      scalar('clip',cam.distance*.03);
      scalar('side',side);
      scalar('picking',0);
      scalar('selectedPart',0);
      vector('key',key);
      vector('mask',cam.mask);
      vector('partOffset',[0,0,0]);
      texture('relief',1,relief.rgb);
      // 1. Subtle smoked-glass substrate silhouette (depth write off so inner/bottom copper remains visible).
      gl.depthMask(false);
      scalar('flyGlass',1);
      scalar('bareCopper',0);
      scalar('sweepPos',2);
      scalar('viaMaxZ',1e6);
      vector('layerTint',[1,1,1]);
      setBlendAlpha(.26);
      drawRange(ranges.pcb.start, ranges.pcb.count);
      gl.disable(gl.BLEND);
      gl.depthMask(true);
      // 2. Bottom-to-top copper layers (B.Cu -> In*.Cu -> F.Cu) sweeping in as gleaming metallic copper.
      scalar('flyGlass',0);
      scalar('bareCopper',1);
      for (let li=0;li<ranges.copperLayers.length;++li) {
        const ls=fly.layerStates[li];
        if (ls.prog<=0) continue;
        scalar('sweepPos', ls.sweep);
        scalar('viaMaxZ', 1e6);
        vector('layerTint', tints[li%tints.length]);
        drawRange(ranges.copperLayers[li].start, ranges.copperLayers[li].count);
      }
      // 3. Plated via barrels rising vertically through the stackup.
      if (fly.viaProg>0) {
        scalar('sweepPos', 2);
        scalar('viaMaxZ', fly.viaMaxZ);
        vector('layerTint', [1.0,.80,.44]);
        drawRange(ranges.vias.start, ranges.vias.count);
      }
      // 4. Glossy smoked-glass substrate top coat + fading solid FR-4, solder mask and silkscreen.
      gl.depthMask(false);
      scalar('sweepPos', 2);
      scalar('viaMaxZ', 1e6);
      scalar('bareCopper', 0);
      vector('layerTint', [1,1,1]);
      scalar('flyGlass', 1);
      setBlendAlpha(.18*(1-fly.maskAlpha));
      drawRange(ranges.pcb.start, ranges.pcb.count);
      if (fly.maskAlpha>.01) {
        scalar('flyGlass', 0);
        setBlendAlpha(fly.maskAlpha);
        drawRange(ranges.pcb.start, ranges.pcb.count);
        drawRange(ranges.mask.start, ranges.mask.count);
      }
      if (fly.silkAlpha>.01) {
        setBlendAlpha(fly.silkAlpha);
        drawRange(ranges.silk.start, ranges.silk.count);
      }
      gl.disable(gl.BLEND);
      gl.depthMask(true);
      return;
    }
    // Opaque studio board + animated component placement drops.
    gl.depthFunc(gl.LESS);
    camFn(surface,lens,axes,zx,zy,shX,shY,cam.shear);
    scalar('clip',cam.distance*.03);
    scalar('side',side);
    scalar('picking',0);
    scalar('selectedPart',0);
    scalar('flyGlass',0);
    scalar('bareCopper',0);
    scalar('sweepPos',2);
    scalar('viaMaxZ',1e6);
    vector('layerTint',[1,1,1]);
    vector('partOffset',[0,0,0]);
    vector('key',key);
    vector('mask',cam.mask);
    texture('relief',1,relief.rgb);
    // The ink and its contact shadow finish the fade after the mask is opaque.
    draw(ranges.silk.start);
    setBlendAlpha(fly.silkAlpha);
    drawRange(ranges.silk.start,ranges.silk.count);
    for (let pi=0;pi<ranges.parts.length;++pi) {
      const ps=fly.partStates[pi];
      if (!ps.visible) continue;
      vector('partOffset',[0,0,ps.dz]);
      setBlendAlpha(ps.alpha);
      drawRange(ranges.parts[pi].start, ranges.parts[pi].count);
    }
    gl.disable(gl.BLEND);
    vector('partOffset',[0,0,0]);
    gl.depthFunc(gl.LEQUAL);
    camFn(mat,lens,axes,zx,zy,shX,shY,cam.shear);
    scalar('plane',plane);
    scalar('moving',!i?1:0);
    texture('softShadow',1,penumbra.rgb);
    gl.drawArrays(gl.TRIANGLES,0,3);
  }
)SCENE";

        js += R"SCENE(  function render(i,cursor,opposite=false,video=false) {
    const w=canvas.width,h=canvas.height;
    if (width!==w||height!==h) {
      if (shot) for(const f of [shot,prior,next,motion]) f.dispose();
      shot=target(w,h,gl.RGBA16F,true);
      prior=target(w,h,gl.RGBA16F,false);
      next=target(w,h,gl.RGBA16F,false);
      motion=target(w,h,gl.RGBA16F,false);
      width=w; height=h;
    }
    const isMulti=cam.mode==='multiview' && !flyState;
    const isOrtho=(cam.mode==='ortho'||cam.mode==='oblique'||isMulti) && !flyState;
    const orthoDepth=Math.max(asmSpan*3.5, 160);
    const {eye,axes,right,up,back}=frame();
    const blend=!i && !cursor && !opposite && !isMulti && !flyState && Math.abs(back[2])<.08;
    if (blend) render(0,null,true);
    const side=(back[2]>=0?1:-1)*(opposite?-1:1);
    const plane=side>0?low-.35:high+.35;
    const u=i ? i*.754877666%1-.5 : 0, v=i ? i*.569840296%1-.5 : 0;
    const key=unit([look.key[0]+u*look.lightWidth,look.key[1]+v*look.lightWidth,side]);
    const x=unit(cross([0,0,1],key)),y=cross(key,x);
    const light=scale([x[0],y[0],-key[0],x[1],y[1],-key[1],x[2],y[2],-key[2]],1.25/span);
    shadow.bind();
    gl.enable(gl.DEPTH_TEST);
    gl.depthFunc(gl.LESS);
    gl.clear(gl.DEPTH_BUFFER_BIT);
    use(lightPass);
    gl.uniformMatrix3fv(loc('light'),false,light);
    if (flyState) drawFlyLight(flyState);
    else { vector('partOffset',[0,0,0]); draw(); }

    // The four samples of a video frame cover the four quarters of a pixel.
    const jx=video ? ((i-1)%2-.5)*.5 : i ? i*.414213562%1-.5 : 0;
    const jy=video ? (Math.floor((i-1)/2)-.5)*.5 : i ? i*.732050808%1-.5 : 0;
    const perspective=!isOrtho&&cam.curve<.01&&cam.proj!=='bottom';
    const dofBlur=perspective?Math.min(cam.distance*.075,cam.blur*optics.diameter):0;
    const focusDistance=cam.distance*(dofBlur?optics.focus:1);
    const sample=(i*37)%97;
    const angle=sample*2.39996323,r=dofBlur*Math.sqrt(sample/96)*.5;
    const dx=Math.cos(angle)*r,dy=Math.sin(angle)*r;
    const lens=add(add(eye,right,dx),up,dy);
    const aspect=w/Math.max(1,h);
    const zx=isOrtho ? 1/(cam.orthoHalf*aspect) : h/(cam.fov*w);
    const zy=isOrtho ? 1/cam.orthoHalf : 1/cam.fov;
    const shX=isOrtho ? 2*jx/w : (dx*zx/focusDistance+2*jx/w+cam.lensShift[0]);
    const shY=isOrtho ? 2*jy/h : (dy*zy/focusDistance+2*jy/h+cam.lensShift[1]);

    function camera(p,fEye,fAxes,fZoomX,fZoomY,fShX,fShY,fShear) {
      use(p);
      vector('eye',fEye);
      vector('targetPos',cam.target);
      gl.uniformMatrix3fv(loc('axes'),false,fAxes);
      vec2u('zoom',fZoomX,fZoomY);
      vec2u('shift',fShX,fShY);
      vec2u('shear',fShear[0],fShear[1]);
      scalar('isOrtho',isOrtho?1:0);
      scalar('orthoDepth',orthoDepth);
      scalar('span',span);
      scalar('gridOn',cam.grid?1:0);
      scalar('stageMode',(flyState && flyState.maskAlpha<.98) ? 2 : cam.stage);
      gl.uniformMatrix3fv(loc('light'),false,light);
      texture('depthMap',0,shadow.z);
      if(p===surface){
        texture('contacts',2,contacts.rgb);
        texture('inkMap',3,inkMap.rgb);
        scalar('inkAlpha',ranges.silk.count?(flyState?.silkAlpha??1):0);
        scalar('populated',flyState?smooth(.75,.86,flyState.u):Number(cam.parts));
      }
    }
    const penumbra=shadows[side>0?0:1];
    if (!i && !cursor && (penumbra.parts!==cam.parts || flyState)) {
      penumbra.bind();
      gl.disable(gl.DEPTH_TEST);
      camera(soften,lens,axes,zx,zy,shX,shY,cam.shear);
      scalar('plane',plane);
      gl.drawArrays(gl.TRIANGLES,0,3);
      gl.enable(gl.DEPTH_TEST);
      penumbra.parts=flyState?null:cam.parts;
    }
    shot.bind();
    const bgClear=(flyState && flyState.maskAlpha<.98)||cam.stage>=1.5 ? [.006,.009,.015]
                  : (cam.stage>.5 ? [.70,.70,.68] : [.14,.14,.135]);
    gl.clearColor(bgClear[0],bgClear[1],bgClear[2],1);
    gl.clear(gl.COLOR_BUFFER_BIT|gl.DEPTH_BUFFER_BIT);
    if (flyState) {
      drawFlySurface(flyState, camera, lens, axes, zx, zy, shX, shY, side, plane, key, penumbra, i);
    } else if (isMulti) {
      const hw=Math.floor(w/2), hh=Math.floor(h/2);
      const panes=cam.proj==='first-angle'
        ? [[0,hh,hw,h-hh,Math.PI/2,0],[hw,hh,w-hw,h-hh,0,0],[hw,0,w-hw,hh,0,Math.PI/2]]
        : [[0,hh,hw,h-hh,0,Math.PI/2],[0,0,hw,hh,0,0],[hw,0,w-hw,hh,Math.PI/2,0]];
      gl.enable(gl.SCISSOR_TEST);
      for (const [px,py,pw,ph,pyaw,ppitch] of panes) {
        gl.viewport(px,py,pw,ph);
        gl.scissor(px,py,pw,ph);
        gl.clear(gl.DEPTH_BUFFER_BIT);
        const pf=frame(pyaw,ppitch);
        const pAsp=pw/Math.max(1,ph);
        const pzx=1/(cam.orthoHalf*pAsp), pzy=1/cam.orthoHalf;
        gl.depthFunc(gl.LESS);
        camera(surface,pf.eye,pf.axes,pzx,pzy,2*jx/pw,2*jy/ph,[0,0]);
        scalar('clip',cam.distance*.03);
        scalar('side',1);
        scalar('picking',cursor?1:0);
        scalar('selectedPart',cam.selectedPart||0);
        scalar('flyGlass',0); scalar('bareCopper',0); scalar('sweepPos',2); scalar('viaMaxZ',1e6);
        vector('layerTint',[1,1,1]); vector('partOffset',[0,0,0]);
        vector('key',key);
        vector('mask',cam.mask);
        texture('relief',1,relief.rgb);
        draw();
        gl.depthFunc(gl.LEQUAL);
        camera(mat,pf.eye,pf.axes,pzx,pzy,2*jx/pw,2*jy/ph,[0,0]);
        scalar('plane',plane);
        scalar('moving',!i ? 1 : 0);
        texture('softShadow',1,penumbra.rgb);
        gl.drawArrays(gl.TRIANGLES,0,3);
      }
      gl.disable(gl.SCISSOR_TEST);
      gl.viewport(0,0,w,h);
    } else {
      gl.depthFunc(gl.LESS);
      camera(surface,lens,axes,zx,zy,shX,shY,cam.shear);
      scalar('clip',cam.distance*.03);
      scalar('side',side);
      scalar('picking',cursor?1:0);
      scalar('selectedPart',cam.selectedPart||0);
      scalar('flyGlass',0); scalar('bareCopper',0); scalar('sweepPos',2); scalar('viaMaxZ',1e6);
      vector('layerTint',[1,1,1]); vector('partOffset',[0,0,0]);
      vector('key',key);
      vector('mask',cam.mask);
      texture('relief',1,relief.rgb);
      draw();
      gl.depthFunc(gl.LEQUAL);
      camera(mat,lens,axes,zx,zy,shX,shY,cam.shear);
      scalar('plane',plane);
      scalar('moving',!i ? 1 : 0);
      texture('softShadow',1,penumbra.rgb);
      gl.drawArrays(gl.TRIANGLES,0,3);
    }
    gl.disable(gl.DEPTH_TEST);
    if (cursor) {
      const pickUv=mapCurvilinearCursor(cursor);
      probe.bind();
      use(distancePass);
      scalar('clip',cam.distance*.03);
      scalar('isOrtho',isOrtho?1:0);
      scalar('orthoDepth',orthoDepth);
      gl.uniform2fv(loc('cursor'),pickUv);
      texture('depth',0,shot.z);
      texture('normals',1,shot.normals);
      gl.drawArrays(gl.TRIANGLES,0,3);
      const d=new Float32Array(4);
      gl.readPixels(0,0,1,1,gl.RGBA,gl.FLOAT,d);
      if (!isOrtho && !isMulti && d[0]>0) {
        optics.resetFocus();
        cam.target=add(eye,back,-d[0]);
        cam.distance=d[0];
      }
      return refs[d[1]]||'';
    }
    const output=i || opposite ? next : motion;
    output.bind();
    use(combine);
    vec2u('shift',shX,shY);
    vec2u('shear',cam.shear[0],cam.shear[1]);
    scalar('isOrtho',isOrtho?1:0);
    scalar('orthoDepth',orthoDepth);
    scalar('multiMode',isMulti?1:0);
    const edge=Math.min(1,Math.abs(back[2])/.08);
    scalar('weight',blend ? .5+.5*edge*edge*(3-2*edge) : 1/Math.max(1,i));
    texture('picture',0,shot.rgb);
    texture('depth',2,shot.z);
    texture('normals',3,shot.normals);
    vec2u('zoom',zx,zy);
    scalar('clip',cam.distance*.03);
    scalar('phase',i*.618033989%1);
    scalar('focusDistance',focusDistance);
    scalar('preview',i===0?dofBlur*.25:0);
    texture('prior',1,prior.rgb);
    gl.drawArrays(gl.TRIANGLES,0,3);
    if (output===next) [prior,next]=[next,prior];
    if (opposite || (video&&i<4)) return;
    gl.bindFramebuffer(gl.FRAMEBUFFER,null);
    use(film);
    texture('image',0,output.rgb);
    texture('motionImage',1,motion.rgb);
    scalar('exposure',video?1:smooth(4,64,i));
    scalar('curve',cam.curve);
    scalar('aspect',aspect);
    scalar('multiMode',isMulti?1:0);
    vec2u('res',w,h);
    gl.drawArrays(gl.TRIANGLES,0,3);
  }
  function pan(dx,dy) {
    const {right,up}=frame();
    const isOrtho=cam.mode==='ortho'||cam.mode==='oblique'||cam.mode==='multiview';
    const mm=isOrtho ? (2*cam.orthoHalf/Math.max(1,canvas.clientHeight)) : (2*cam.fov*cam.distance/Math.max(1,canvas.clientHeight));
    cam.target=add(add(cam.target,right,-dx*mm),up,dy*mm);
  }
  function zoom(amount) {
    const f=Math.exp(amount);
    cam.distance=Math.max(.8,Math.min(span*12,cam.distance*f));
    cam.orthoHalf=Math.max(.5,Math.min(span*6,cam.orthoHalf*f));
  }
  function setSelectedPart(refName) {
    const r=String(refName||'').trim();
    const id=r ? (refToPartId.get(r)||0) : 0;
    cam.selectedPart=id;
    cam.selectedRef=r;
    return {ref:r, id, found:id>0, bounds:partBounds.get(r)||null};
  }
  function focusPart(refName) {
    const info=setSelectedPart(refName);
    if (!info.bounds) return info;
    const b=info.bounds;
    optics.resetFocus();
    cam.target=[b.cx, b.cy, b.cz];
    if (cam.mode==='multiview') { cam.proj='3-point'; cam.mode='persp'; cam.shear=[0,0]; cam.lensShift=[0,0]; cam.curve=0; cam.lift=0; }
    if (b.side<0 && cam.pitch>=0) cam.pitch=-Math.max(.55, Math.abs(cam.pitch)||.7);
    else if (b.side>=0 && cam.pitch<0) cam.pitch=Math.max(.55, Math.abs(cam.pitch)||.7);
    const desired=Math.max(b.radius*5.5, span*.24);
    cam.distance=Math.min(cam.distance, Math.max(desired, span*.22));
    return info;
  }
  function getPlanPose() {
    const aspect=canvas.height/Math.max(1,canvas.width);
    const tgt=add(scale(add(bounds,top),.5),center,-1);
    tgt[2]=0;
    const pb=basisFor(0, Math.PI/2);
    const orthoHalf=fitOrtho(pb.right, pb.up, pb.back, [0,0], aspect, 1.18);
    return {yaw:0, pitch:Math.PI/2-.001, target:tgt, distance:orthoHalf/.27, orthoHalf, blur:0};
  }
  function getHeroPose() {
    const tall=extent[1]>extent[0];
    const aspect=canvas.height/Math.max(1,canvas.width);
    const tgt=add(scale(add(bounds,top),.5),center,-1);
    tgt[2]=extent[2]*.5;
    const yaw=tall?1.17:-.35, pitch=.70;
    const hb=basisFor(yaw, pitch);
    return {yaw, pitch, target:tgt, distance:fitPersp(hb.right,hb.up,hb.back,.27,aspect,.22/.27), orthoHalf:span*.6, blur:look.aperture};
  }
  return {cam,render,pan,zoom,preset,setFlythrough,setSelectedPart,focusPart,getPlanPose,getHeroPose,
          masks:look.masks,projections:PROJECTIONS,
          layers:ranges.copperLayers.map(l=>l.label),partCount:ranges.parts.length,info:doc.extras||{}};
}
)SCENE";

        js += R"SCENE(
function openSceneViewer(token) {
  const panel=document.createElement('dialog');
  panel.id='scene-viewer';
  panel.innerHTML=`
    <style>
      #scene-viewer{box-sizing:border-box;position:fixed;inset:0;width:100%;height:100%;
        max-width:none;max-height:none;padding:0;border:0;margin:0;background:var(--bg);color:var(--text)}
      #scene-viewer canvas{display:block;width:100%;height:100%;touch-action:none;cursor:grab}
      #scene-viewer canvas:active{cursor:grabbing}
      #scene-viewer nav{position:absolute;left:50%;bottom:14px;transform:translateX(-50%);
        width:max-content;max-width:97vw;max-height:46vh;overflow:auto;display:flex;flex-direction:column;align-items:center;
        gap:6px;padding:7px 10px;background:var(--panel);backdrop-filter:blur(8px);border:1px solid var(--border);
        border-radius:12px;font:12px system-ui;box-shadow:0 8px 28px #0009}
      #scene-viewer nav[hidden]{display:none}
      #scene-viewer .scene-row{display:flex;align-items:center;justify-content:center;flex-wrap:wrap;gap:5px}
      #scene-viewer .proj-group{display:inline-flex;align-items:center;gap:3px;padding:2px 4px;
        background:var(--control);border:1px solid var(--border);border-radius:7px}
      #scene-viewer .proj-label{font-size:12px;text-transform:uppercase;letter-spacing:.45px;
        color:var(--muted);padding:0 4px 0 3px;user-select:none}
      #scene-viewer select{background:var(--control);color:inherit;border:1px solid var(--border);border-radius:5px;padding:4px 6px}
      #scene-viewer label{display:flex;align-items:center;gap:5px;color:var(--text)}
      #scene-viewer input{width:76px;accent-color:#b99af8}
      #scene-viewer button{padding:4px 8px;border-radius:5px;font-size:12px}
      #scene-viewer [aria-pressed=true]{background:#42365a;border-color:#9678c8;color:#fff}
      #scene-viewer #scene-save{background:#ccb2fa;color:#191028;border-color:#ccb2fa;font-weight:600}
      #scene-viewer #scene-video,#scene-viewer #scene-flythrough-video{background:#2c4d6e;color:#e8f3ff;border-color:#4c7bb0;font-weight:600}
      #scene-viewer #scene-flythrough{background:#244b3c;color:#defced;border-color:#3f8a6e;font-weight:600}
      #scene-viewer #scene-video[aria-pressed=true],#scene-viewer #scene-flythrough-video[aria-pressed=true],
      #scene-viewer #scene-flythrough[aria-pressed=true]{background:#7a2630;border-color:#c9505e;color:#fff}
      #scene-viewer #scene-warning{color:var(--warn)}
      #scene-viewer #scene-notes{flex-basis:100%;padding:6px;max-height:22vh;overflow:auto;line-height:1.5}
      #scene-viewer #scene-ref{position:absolute;top:16px;left:16px;background:var(--panel);padding:7px 13px;
        border:1px solid var(--border);border-radius:8px;font:600 15px system-ui}
      #scene-viewer #scene-ref:empty{display:none}
      #scene-viewer #scene-proj-badge{position:absolute;top:16px;right:16px;background:var(--panel);padding:5px 11px;
        border:1px solid var(--border);border-radius:8px;font:12px system-ui;color:var(--muted);pointer-events:none}
      #scene-viewer #scene-proj-badge:empty{display:none}
      #scene-viewer #scene-inspector{position:absolute;top:14px;right:14px;bottom:calc(28px + var(--nav-height, 180px));width:336px;max-width:92vw;
        background:var(--panel);backdrop-filter:blur(8px);border:1px solid var(--border);border-radius:10px;
        display:flex;flex-direction:column;overflow:hidden;font:12px/1.4 system-ui;color:var(--text);z-index:6;
        box-shadow:0 8px 28px #000a}
      #scene-viewer #scene-inspector[hidden]{display:none}
      #scene-inspector .si-head{display:flex;align-items:center;justify-content:space-between;padding:8px 11px;
        border-bottom:1px solid var(--border);font-weight:700;font-size:12px;letter-spacing:.3px}
      #scene-inspector .si-details{display:grid;grid-template-columns:1fr 1fr;gap:6px;padding:8px 11px;
        border-bottom:1px solid var(--border);background:var(--field)}
      #scene-inspector .si-kv{font-size:12px;color:var(--muted)}
      #scene-inspector .si-kv b{display:block;color:var(--text);font-size:12px;font-weight:600}
      #scene-inspector .si-bom-bar{display:flex;flex-direction:column;gap:5px;padding:8px 10px;border-bottom:1px solid var(--border)}
      #scene-inspector .si-bom-bar input{width:100%;background:var(--field);color:var(--text);border:1px solid var(--border);
        border-radius:5px;padding:4px 8px;font:inherit}
      #scene-inspector .si-cats{display:flex;flex-wrap:wrap;gap:4px}
      #scene-inspector .si-cats button{padding:2px 7px;font-size:12px;border-radius:999px;background:var(--control);
        color:var(--text);border:1px solid var(--border)}
      #scene-inspector .si-cats button[aria-pressed=true]{background:#42365a;border-color:#9678c8;color:#fff}
      #scene-inspector .si-list{flex:1;overflow:auto;padding:6px 8px}
      #scene-inspector .si-grp{font-size:12px;text-transform:uppercase;letter-spacing:.5px;color:var(--muted);margin:6px 2px 3px;font-weight:700}
      #scene-inspector .si-row{border:1px solid var(--border);border-radius:6px;margin-bottom:5px;background:var(--panel);overflow:hidden}
      #scene-inspector .si-row.selected{border-color:#f5b841;box-shadow:0 0 0 1px #f5b841}
      #scene-inspector .si-row-btn{width:100%;text-align:left;background:transparent;border:none;color:inherit;
        padding:5px 7px;cursor:pointer;display:flex;flex-direction:column;gap:2px;font:inherit}
      #scene-inspector .si-row-top{display:flex;justify-content:space-between;gap:6px;font-weight:600}
      #scene-inspector .si-row-sub{font-size:12px;color:var(--muted);word-break:break-word}
      #scene-inspector .si-refs{display:flex;flex-wrap:wrap;gap:4px;padding:4px 7px 6px;border-top:1px solid var(--border);background:var(--field)}
      #scene-inspector .si-refs[hidden]{display:none}
      #scene-inspector .si-ref-chip{padding:1px 6px;font-size:12px;border-radius:4px;background:var(--control);color:var(--text);border:1px solid var(--border)}
      #scene-inspector .si-ref-chip.selected{background:#5c4514;border-color:#f5b841;color:#fff}
      #scene-error{position:fixed;left:16px;bottom:40px;padding:12px 16px;border:1px solid #78694f;
        background:#28231e;color:#ffe1ad;border-radius:8px;max-width:min(90vw,600px);max-height:40vh;overflow:auto}
      #scene-viewer output{font-variant-numeric:tabular-nums;min-width:68px;color:var(--muted);text-align:center}
      #scene-viewer :focus-visible{outline:3px solid var(--ring);outline-offset:-3px}
      #scene-viewer canvas:focus-visible{outline-color:#ffdc70;outline-offset:-5px}
      #scene-viewer button[aria-pressed=true]:focus-visible{outline-color:white}
      #scene-viewer #scene-video:focus-visible,#scene-viewer #scene-flythrough:focus-visible,
      #scene-viewer #scene-flythrough-video:focus-visible{outline-color:white}
      #scene-viewer .si-row-btn[aria-pressed=true]:focus-visible{outline-color:var(--ring)}
      #scene-viewer #scene-save:focus-visible{outline-color:#191028}
      #scene-viewer .si-list{min-height:96px}
      #scene-viewer #scene-inspector{overflow:auto}
      #scene-viewer #scene-bom-search{width:100%}
      #scene-viewer .proj-group{flex-wrap:wrap;max-width:100%}
      @media (prefers-contrast: more){#scene-viewer nav,#scene-viewer #scene-inspector{box-shadow:none}}
      @media (forced-colors: active){
        #scene-inspector .si-row.selected{border:2px solid Highlight}
        #scene-viewer canvas:focus-visible{outline-color:Highlight}
      }
      @media (prefers-reduced-motion: reduce){#scene-viewer{transition:none}}
    </style>
    <canvas tabindex="0" aria-label="3D board. Arrows orbit, Shift and arrows pan, plus and minus zoom, F or 0 fits, Escape clears selection. Press H for the controls."></canvas>
    <span id="scene-ref" aria-live="polite"></span>
    <span id="scene-proj-badge" aria-live="polite"></span>
    <aside id="scene-inspector" hidden aria-label="Board details and grouped BOM">
      <div class="si-head"><span>Board Details &amp; BOM</span><button id="scene-bom-close" type="button">Close</button></div>
      <div class="si-details" id="scene-details-grid"></div>
      <div class="si-bom-bar">
        <input id="scene-bom-search" aria-label="Filter scene parts" type="text" placeholder="Filter ref, value, footprint, MPN...">
        <div id="scene-filter-status" aria-live="polite"></div>
        <div class="si-cats" id="scene-bom-cats"></div>
      </div>
      <div class="si-list" id="scene-bom-list"></div>
    </aside>
    <nav aria-label="Scene controls">
      <div class="scene-row"><span id="scene-actions" class="camera-actions"></span><button id="scene-fit">Fit (F)</button></div>
      <div class="scene-row" role="group" aria-label="Graphical projections">
        <span class="proj-group"><span class="proj-label">Multiview</span>
          <button data-proj="plan" data-view="top" title="Top-down orthographic plan view">Plan</button>
          <button data-proj="elevation" title="Front orthographic elevation view">Elevation</button>
          <button data-proj="first-angle" title="ISO first-angle orthographic multiview (Right, Front, Plan)">First-angle</button>
          <button data-proj="third-angle" title="ASME third-angle orthographic multiview (Plan, Front, Right)">Third-angle</button>
        </span>
        <span class="proj-group"><span class="proj-label">Axonometric</span>
          <button data-proj="isometric" title="Orthographic isometric projection (35.26 deg)">Isometric</button>
          <button data-proj="dimetric" title="Orthographic dimetric projection">Dimetric</button>
          <button data-proj="trimetric" title="Orthographic trimetric projection">Trimetric</button>
        </span>
        <span class="proj-group"><span class="proj-label">Oblique</span>
          <button data-proj="cabinet" title="Cabinet oblique parallel shear (0.5 depth at 45 deg)">Cabinet</button>
          <button data-proj="cavalier" title="Cavalier oblique parallel shear (1.0 depth at 45 deg)">Cavalier</button>
          <button data-proj="military" title="Military oblique (true-scale 45 deg rotated plan + vertical axis)">Military</button>
        </span>
        <span class="proj-group"><span class="proj-label">Perspective</span>
          <button data-proj="1-point" title="Central 1-point perspective">1-point</button>
          <button data-proj="2-point" title="Central 2-point perspective (level horizon, parallel verticals)">2-point</button>
          <button data-proj="3-point" data-view="hero" aria-pressed="true" title="Central 3-point hero perspective">3-point</button>
          <button data-proj="curvilinear" title="Curvilinear fisheye perspective">Curvilinear</button>
        </span>
        <button data-view="bottom" title="Bottom side (B.Cu)">Bottom</button>
      </div>
      <div class="scene-row">
        <label>Mask <select id="scene-mask"><option>Green</option><option>Purple</option><option>Black</option>
          <option>Blue</option><option>Red</option><option>White</option><option>Yellow</option></select></label>
        <label>Stage <select id="scene-stage"><option value="0">Studio Gray</option>
          <option value="1">Lightbox White</option><option value="2">Studio Dark</option></select></label>
        <span id="scene-lens"></span>
        <button id="scene-parts" aria-pressed="true">Parts</button>
        <button id="scene-grid" aria-pressed="false" title="Show or hide cutting mat grid">Grid</button>
        <select id="scene-size" aria-label="PNG size">
          <option value="0">Screen size</option><option value="1920">1920 px</option><option value="3840">3840 px</option>
        </select>
        <button id="scene-save">Save PNG</button>
        <button id="scene-video" aria-pressed="false" title="Record offline 360 degree studio turntable video">Save Video</button>
        <button id="scene-flythrough" aria-pressed="false" title="Play bottom-up layer and component assembly fly-through">Fly-through</button>
        <button id="scene-flythrough-video" aria-pressed="false" title="Record offline bottom-up layer and component fly-through video">Fly-through Video</button>
        <output aria-live="polite">Load…</output><button id="scene-hide" title="Press H to show the controls">Hide (H)</button>
        <button id="scene-bom-btn" aria-pressed="false" title="Show board details and grouped BOM">BOM &amp; Details</button>
        <button id="scene-to-2d" title="Smooth transition to 2D layout view">2D Layout</button>
        <button id="scene-close">Layers / X-ray</button>
        <button id="scene-stop">Stop</button>
      </div>
    </nav>`;
)SCENE";
        js += R"SCENE(  document.body.append(panel);
  const canvas=panel.querySelector('canvas'), nav=panel.querySelector('nav');
  new ResizeObserver(()=>panel.style.setProperty('--nav-height',nav.offsetHeight+'px')).observe(nav);
  const status=panel.querySelector('output'), select=panel.querySelector('#scene-mask');
  const stageSel=panel.querySelector('#scene-stage');
  const ref=panel.querySelector('#scene-ref'), parts=panel.querySelector('#scene-parts');
  const gridBtn=panel.querySelector('#scene-grid'), badge=panel.querySelector('#scene-proj-badge');
  const save=panel.querySelector('#scene-save'), size=panel.querySelector('#scene-size');
  const videoBtn=panel.querySelector('#scene-video');
  const flyBtn=panel.querySelector('#scene-flythrough');
  const flyVideoBtn=panel.querySelector('#scene-flythrough-video');
  const bomBtn=panel.querySelector('#scene-bom-btn');
  const to2dBtn=panel.querySelector('#scene-to-2d');
  const inspector=panel.querySelector('#scene-inspector');
  const detailsGrid=panel.querySelector('#scene-details-grid');
  const bomSearch=panel.querySelector('#scene-bom-search');
  const bomCatsEl=panel.querySelector('#scene-bom-cats');
  const bomListEl=panel.querySelector('#scene-bom-list');
  const projButtons=Array.from(nav.querySelectorAll('[data-proj],[data-view]'));
  const button=document.createElement('button');
  button.textContent='Preparing 3D…';
  button.disabled=true;
  document.getElementById('mode-toggle').append(button);
  let scene, samples=0, pending=0, drag, saving=false, recording=null, flyPlay=null, handoff=null, loadedOnce=false;
  let sceneBomCat='All';
  const sceneExpanded=new Set();
  panel.dataset.transition='idle';
  function stopHandoff() {
    if (handoff && handoff.raf) cancelAnimationFrame(handoff.raf);
    handoff=null;
    panel.style.opacity='';
    panel.dataset.transition='idle';
  }
  function failed(message) {
    stopHandoff();
    stopFlythrough(true);
    stopVideo(true);
    panel.close();
    const note=document.createElement('div');
    note.id='scene-error';
    note.role='alert';
    note.textContent=message;
    button.textContent='3D unavailable';
    button.disabled=true;
    document.body.append(note);
  }
  canvas.addEventListener('webglcontextlost',()=>failed('The graphics context is lost. Reload the page.'));
  function updateProjUi() {
    if (!scene) return;
    const active=scene.cam.proj;
    optics.setPerspective(scene.cam.mode==='persp'&&active!=='bottom');
    for (const btn of projButtons) {
      const id=btn.dataset.proj||btn.dataset.view;
      btn.setAttribute('aria-pressed',String(id===active));
    }
    if (active==='first-angle') badge.textContent='First-angle (ISO): Top-L Right · Top-R Front · Bot-R Plan';
    else if (active==='third-angle') badge.textContent='Third-angle (ASME): Top-L Plan · Bot-L Front · Bot-R Right';
    else badge.textContent='';
  }
  function snapshotCam() {
    return {
      yaw:scene.cam.yaw, pitch:scene.cam.pitch, mode:scene.cam.mode, proj:scene.cam.proj,
      shear:[...scene.cam.shear], lensShift:[...scene.cam.lensShift], fov:scene.cam.fov,
      curve:scene.cam.curve, lift:scene.cam.lift, distance:scene.cam.distance,
      orthoHalf:scene.cam.orthoHalf, target:[...scene.cam.target], blur:scene.cam.blur, parts:scene.cam.parts
    };
  }
  function restoreCam(saved) {
    if (!scene || !saved) return;
    scene.setFlythrough(null);
    scene.cam.yaw=saved.yaw; scene.cam.pitch=saved.pitch; scene.cam.mode=saved.mode; scene.cam.proj=saved.proj;
    scene.cam.shear=[...saved.shear]; scene.cam.lensShift=[...saved.lensShift]; scene.cam.fov=saved.fov;
    scene.cam.curve=saved.curve; scene.cam.lift=saved.lift; scene.cam.distance=saved.distance;
    scene.cam.orthoHalf=saved.orthoHalf; scene.cam.target=[...saved.target];
    scene.cam.blur=saved.blur; scene.cam.parts=saved.parts;
    updateProjUi();
  }
  function triggerDownload(blob, filename) {
    const a=document.createElement('a');
    a.href=URL.createObjectURL(blob);
    a.download=filename;
    a.click();
    setTimeout(()=>URL.revokeObjectURL(a.href),30000);
  }
  function download(blob) {
    saving=false;
    save.disabled=false;
    if (!blob) { failed('Cannot write the PNG file.'); return; }
    triggerDownload(blob,'HyperRoute.png');
    resize();
  }
  save.onclick=()=>{
    if (recording || flyPlay) return;
    saving=true;
    save.disabled=true;
    resize();
  };
)SCENE";

        js += R"SCENE(  function stopFlythrough(restore=false) {
    if (!flyPlay) return;
    const fp=flyPlay;
    flyPlay=null;
    if (fp.raf) cancelAnimationFrame(fp.raf);
    flyBtn.setAttribute('aria-pressed','false');
    flyBtn.textContent='Fly-through';
    save.disabled=false;
    if (restore && fp.savedCam) {
      restoreCam(fp.savedCam);
    } else if (scene) {
      scene.setFlythrough(null);
      scene.cam.blur=fp.savedCam ? fp.savedCam.blur : 1;
      updateProjUi();
    }
    change();
  }
  function toggleFlythrough() {
    if (!scene || saving) return;
    if (recording) stopVideo(true);
    if (flyPlay) { stopFlythrough(true); return; }
    const savedCam=snapshotCam();
    const fp={start:performance.now(), duration:12000, savedCam, raf:0};
    flyPlay=fp;
    flyBtn.setAttribute('aria-pressed','true');
    flyBtn.textContent='Stop Fly-through';
    save.disabled=true;
    function tick(now) {
      if (flyPlay!==fp || !panel.open) return;
      const u=reducedMotion.matches ? 1 : Math.min(1, (now-fp.start)/fp.duration);
      const st=scene.setFlythrough(u);
      scene.render(0);
      badge.textContent=st.label;
      status.value='Fly '+Math.round(u*100)+'%';
      if (u>=1) { stopFlythrough(false); return; }
      fp.raf=requestAnimationFrame(tick);
    }
    if (reducedMotion.matches) tick(fp.start);
    else fp.raf=requestAnimationFrame(tick);
  }
  flyBtn.onclick=toggleFlythrough;
  function stopVideo(discard=false) {
    if (!recording) return;
    const rec=recording;
    recording=null;
    canvas.classList.remove('recording');
    videoBtn.setAttribute('aria-pressed','false');
    videoBtn.textContent='Save Video';
    flyVideoBtn.setAttribute('aria-pressed','false');
    flyVideoBtn.textContent='Fly-through Video';
    save.disabled=false;
    if (scene && rec.savedCam) restoreCam(rec.savedCam);
    if (discard) rec.discard=true;
    if (rec.timer) { clearTimeout(rec.timer); rec.timer=0; }
    rec.recorder.onerror=null;
    if (rec.recorder && rec.recorder.state!=='inactive') {
      rec.recorder.stop();
    } else if (rec.stream) {
      for (const t of rec.stream.getTracks()) t.stop();
    }
    if (!discard) change();
  }
  function startVideo(kind='turntable') {
    if (!scene || saving) return;
    if (flyPlay) stopFlythrough(true);
    if (recording) {
      const same=recording.kind===kind;
      stopVideo(!same);
      if (same) return;
    }
    if (typeof canvas.captureStream!=='function' || typeof MediaRecorder!=='function') {
      status.value='No video API';
      return;
    }
    const candidates=['video/webm;codecs=vp9','video/webm;codecs=vp8','video/webm','video/mp4'];
    const mime=candidates.find(m=>!MediaRecorder.isTypeSupported || MediaRecorder.isTypeSupported(m))||'';
    const stream=canvas.captureStream(30);
    const vTrack=stream.getVideoTracks()[0];
    const chunks=[];
    const recorder=mime ? new MediaRecorder(stream,{mimeType:mime,videoBitsPerSecond:8000000})
                        : new MediaRecorder(stream,{videoBitsPerSecond:8000000});
    const ext=mime.includes('mp4')?'mp4':'webm';
    const savedCam=snapshotCam();
    const isFly=kind==='flythrough';
    const totalFrames=isFly ? (Number(flyVideoBtn.dataset.frames)||300) : 120;
    const filename=isFly ? ('HyperRoute-flythrough.'+ext) : ('HyperRoute.'+ext);
    const rec={kind,recorder,stream,vTrack,chunks,ext,filename,frame:0,total:totalFrames,savedCam,discard:false,timer:0};
    recorder.ondataavailable=e=>{ if (e.data && e.data.size) chunks.push(e.data); };
    recorder.onstop=()=>{
      if (rec.stream) for (const t of rec.stream.getTracks()) t.stop();
      if (!rec.discard && chunks.length) {
        triggerDownload(new Blob(chunks,{type:mime||'video/webm'}),rec.filename);
      }
    };
    recording=rec;
    canvas.classList.add('recording');
    if (isFly) {
      flyVideoBtn.setAttribute('aria-pressed','true');
      flyVideoBtn.textContent='Stop Fly-through';
    } else {
      videoBtn.setAttribute('aria-pressed','true');
      videoBtn.textContent='Stop Video';
    }
    save.disabled=true;
    recordStudioFrames(rec,()=>{
      const idx=rec.frame;
      const t=rec.total>1 ? idx/(rec.total-1) : 1;
      if (isFly) {
        const st=scene.setFlythrough(t);
        badge.textContent=st.label;
        status.value='Fly '+(idx+1)+'/'+rec.total;
      } else {
        if(rec.savedCam.mode!=='multiview')scene.cam.yaw=rec.savedCam.yaw + (idx/rec.total)*Math.PI*2;
        status.value='Video '+(idx+1)+'/'+rec.total;
      }
      // Start a new exposure for each pose. Present only the last sample to the recorder.
      for(let sample=1;sample<=4;sample++)scene.render(sample,null,false,true);
    },stopVideo,message=>{status.value=message;});
  }
  videoBtn.onclick=()=>startVideo('turntable');
  flyVideoBtn.onclick=()=>startVideo('flythrough');
  parts.onclick=()=>{
    if (flyPlay) stopFlythrough(true);
    scene.cam.parts=!scene.cam.parts;
    parts.setAttribute('aria-pressed',String(scene.cam.parts));
    ref.textContent='';
    scene.setSelectedPart('');
    change();
  };
  gridBtn.onclick=()=>{
    scene.cam.grid=!scene.cam.grid;
    gridBtn.setAttribute('aria-pressed',String(scene.cam.grid));
    change();
  };
  panel.querySelector('#scene-stop').onclick=()=>{
    stopFlythrough(true);
    stopVideo(true);
    panel.close();
    document.getElementById('btn-stop').click();
  };
  panel.onclose=()=>{ stopHandoff(); stopFlythrough(true); stopVideo(true); saving=false; save.disabled=false; };
  let movingUntil=0;
  function paint() {
    pending=0;
    if (!scene || !panel.open || recording || flyPlay || handoff) return;
    if (samples && !saving && (drag?.moved || performance.now()<movingUntil)) {
      if (!drag?.moved) pending=requestAnimationFrame(paint);
      return;
    }
    try {
      scene.render(samples);
    } catch (error) {
      failed(error.message);
      return;
    }
    status.value=samples===96?'Ready':samples+'/96';
    if (samples===96) status.setAttribute('aria-busy','false');
    if (samples++<96) pending=requestAnimationFrame(paint);
    else if (saving) canvas.toBlob(download,'image/png');
  }
  function change() {
)SCENE";
        js += R"SCENE(    if (recording || flyPlay || handoff) return;
    status.setAttribute('aria-busy','true');
    status.value='0/96';
    samples=0;
    if (!pending) pending=requestAnimationFrame(paint);
  }
  function renderSceneInspector() {
    const bridge=window.__hrViewerBridge;
    if (!bridge) return;
    const focused=inspector.contains(document.activeElement) ? document.activeElement.dataset : {};
    const d=bridge.getDetails();
    detailsGrid.innerHTML='';
    if (d) {
      const cells=[
        ['Dimensions', d.width_mm.toFixed(2)+' x '+d.height_mm.toFixed(2)+' mm'],
        ['Copper layers', String(d.copper_layers)],
        ['Thickness', d.thickness_mm!==null&&d.thickness_mm!==undefined ? d.thickness_mm.toFixed(2)+' mm' : 'Not specified'],
        ['Footprints', String(d.footprint_count)]
      ];
      for (const [k,v] of cells) {
        const el=document.createElement('div');
        el.className='si-kv';
        el.append(document.createTextNode(k));
        const b=document.createElement('b');
        b.textContent=v;
        el.append(b);
        detailsGrid.append(el);
      }
    }
    const grouped=bridge.getGroupedBom(bomSearch.value);
    const filterStatus=panel.querySelector('#scene-filter-status');
    const count=sceneBomCat==='All' ? grouped.totalParts : grouped.counts[sceneBomCat];
    const message=count ? sceneBomCat+': '+count+' parts' : 'No matching parts.';
    if (filterStatus.textContent!==message) filterStatus.textContent=message;
    const selRefs=bridge.getSelectedRefs();
    bomCatsEl.innerHTML='';
    for (const cat of ['All','ICs','Passives','Connectors','Other']) {
      const cnt=cat==='All' ? grouped.totalParts : (grouped.counts[cat]||0);
      const b=document.createElement('button');
      b.type='button';
      b.dataset.sceneBomCat=cat;
      b.setAttribute('aria-pressed', String(sceneBomCat===cat));
      b.textContent=cat+' ('+cnt+')';
      b.onclick=()=>{ sceneBomCat=cat; renderSceneInspector(); };
      bomCatsEl.append(b);
    }
    bomListEl.innerHTML='';
    const cats=sceneBomCat==='All' ? ['ICs','Passives','Connectors','Other'] : [sceneBomCat];
    for (const cat of cats) {
      const groups=grouped.byCategory[cat]||[];
      if (!groups.length) continue;
      const gh=document.createElement('div');
      gh.className='si-grp';
      gh.textContent=cat+' ('+groups.reduce((s,g)=>s+g.qty,0)+')';
      bomListEl.append(gh);
      for (const g of groups) {
        const row=document.createElement('div');
        row.className='si-row';
        const anySel=g.refs.some(r=>selRefs.has(r));
        if (anySel) row.classList.add('selected');
        const btn=document.createElement('button');
        btn.type='button';
        btn.className='si-row-btn';
        btn.dataset.bomGroupKey=g.key;
        btn.setAttribute('aria-pressed',String(anySel));
        if (g.refs.length>1) btn.setAttribute('aria-expanded',String(sceneExpanded.has(g.key)));
        const topRow=document.createElement('div');
        topRow.className='si-row-top';
        const refSpan=document.createElement('span');
        refSpan.textContent=g.refs.length>1 ? (g.refs[0]+' +'+(g.refs.length-1)) : (g.refs[0]||'-');
        const qtySpan=document.createElement('span');
        qtySpan.textContent='Qty '+g.qty+(g.dnp?' · DNP':'');
        topRow.append(refSpan, qtySpan);
        const sub=document.createElement('div');
        sub.className='si-row-sub';
        sub.textContent=[g.value||'-', g.footprint||'-', g.mpn?('MPN: '+g.mpn):''].filter(Boolean).join(' · ');
        btn.append(topRow, sub);
        btn.onclick=()=>{
          if (g.refs.length>1) {
            if (sceneExpanded.has(g.key)) sceneExpanded.delete(g.key);
            else sceneExpanded.add(g.key);
          }
          bridge.selectRefs(g.refs, 'scene-bom');
          if (scene && g.refs.length) {
            scene.focusPart(g.refs[0]);
            ref.textContent=g.refs[0];
            change();
          }
          renderSceneInspector();
        };
        row.append(btn);
        if (g.refs.length>1) {
          const refsBox=document.createElement('div');
          refsBox.className='si-refs';
          refsBox.hidden=!sceneExpanded.has(g.key);
          for (const r of g.refs) {
            const chip=document.createElement('button');
            chip.type='button';
            chip.className='si-ref-chip'+(selRefs.has(r)?' selected':'');
            chip.dataset.bomRef=r;
            chip.setAttribute('aria-pressed',String(selRefs.has(r)));
            chip.textContent=r;
            chip.onclick=ev=>{
              ev.stopPropagation();
              bridge.selectRefs([r], 'scene-bom');
              if (scene) {
                scene.focusPart(r);
                ref.textContent=r;
                change();
              }
              renderSceneInspector();
            };
            refsBox.append(chip);
          }
          row.append(refsBox);
        }
        bomListEl.append(row);
      }
    }
    for (const key of ['sceneBomCat','bomGroupKey','bomRef']) {
      if (focused[key]!==undefined) {
        Array.from(inspector.querySelectorAll('button')).find(b=>b.dataset[key]===focused[key])?.focus();
      }
    }
  }
  function toggleInspector(force) {
    const show=(force!==undefined) ? !!force : inspector.hidden;
    inspector.hidden=!show;
    bomBtn.setAttribute('aria-pressed', String(show));
    if (show) {
      renderSceneInspector();
      bomSearch.focus();
    } else bomBtn.focus();
  }
  bomBtn.onclick=()=>toggleInspector();
  panel.querySelector('#scene-bom-close').onclick=()=>toggleInspector(false);
  bomSearch.oninput=()=>renderSceneInspector();
)SCENE";
        js += R"SCENE(  function transitionTo2D(durationMs) {
    if (!scene || !panel.open) {
      if (window.__hrViewerBridge) window.__hrViewerBridge.show2D();
      return Promise.resolve();
    }
    stopHandoff();
    stopFlythrough(false);
    stopVideo(true);
    if (window.__hrViewerBridge) window.__hrViewerBridge.show2D();
    const from={
      yaw:scene.cam.yaw, pitch:scene.cam.pitch, distance:scene.cam.distance,
      target:[...scene.cam.target], blur:scene.cam.blur
    };
    const goal=scene.getPlanPose();
    scene.cam.proj='3-point'; scene.cam.mode='persp';
    scene.cam.shear=[0,0]; scene.cam.lensShift=[0,0]; scene.cam.curve=0; scene.cam.lift=0;
    const dur=Math.max(60, Number(durationMs)||420);
    panel.dataset.transition='to-2d';
    return new Promise(resolve=>{
      const h={start:performance.now(), duration:dur, raf:0};
      handoff=h;
      function tick(now) {
        if (handoff!==h || !panel.open) { resolve(); return; }
        const raw=reducedMotion.matches ? 1 : Math.min(1, (now-h.start)/h.duration);
        const t=raw<.5 ? 4*raw*raw*raw : 1-Math.pow(-2*raw+2, 3)/2;
        scene.cam.yaw=from.yaw+(goal.yaw-from.yaw)*t;
        scene.cam.pitch=from.pitch+(goal.pitch-from.pitch)*t;
        scene.cam.distance=from.distance+(goal.distance-from.distance)*t;
        scene.cam.target=[
          from.target[0]+(goal.target[0]-from.target[0])*t,
          from.target[1]+(goal.target[1]-from.target[1])*t,
          from.target[2]+(goal.target[2]-from.target[2])*t
        ];
        scene.cam.blur=from.blur*(1-t);
        scene.render(0);
        if (raw>.65) panel.style.opacity=String(Math.max(0, 1-(raw-.65)/.35));
        if (raw>=1) {
          handoff=null;
          panel.style.opacity='';
          panel.dataset.transition='idle';
          panel.close();
          if (window.__hrViewerBridge) window.__hrViewerBridge.afterTransitionTo2D();
          resolve();
          return;
        }
        h.raf=requestAnimationFrame(tick);
      }
      if (reducedMotion.matches) tick(h.start);
      else h.raf=requestAnimationFrame(tick);
    });
  }
  function transitionTo3D(durationMs) {
    if (!scene) return Promise.resolve();
    stopHandoff();
    nav.hidden=false;
    if (!panel.open) panel.showModal();
    resize();
    const startPose=scene.getPlanPose();
    const goal=scene.getHeroPose();
    scene.cam.proj='3-point'; scene.cam.mode='persp';
    scene.cam.shear=[0,0]; scene.cam.lensShift=[0,0]; scene.cam.curve=0; scene.cam.lift=0;
    const dur=Math.max(60, Number(durationMs)||420);
    panel.dataset.transition='to-3d';
    panel.style.opacity='0';
    return new Promise(resolve=>{
      const h={start:performance.now(), duration:dur, raf:0};
      handoff=h;
      function tick(now) {
        if (handoff!==h || !panel.open) { resolve(); return; }
        const raw=reducedMotion.matches ? 1 : Math.min(1, (now-h.start)/h.duration);
        const t=raw<.5 ? 4*raw*raw*raw : 1-Math.pow(-2*raw+2, 3)/2;
        scene.cam.yaw=startPose.yaw+(goal.yaw-startPose.yaw)*t;
        scene.cam.pitch=startPose.pitch+(goal.pitch-startPose.pitch)*t;
        scene.cam.distance=startPose.distance+(goal.distance-startPose.distance)*t;
        scene.cam.target=[
          startPose.target[0]+(goal.target[0]-startPose.target[0])*t,
          startPose.target[1]+(goal.target[1]-startPose.target[1])*t,
          startPose.target[2]+(goal.target[2]-startPose.target[2])*t
        ];
        scene.cam.blur=goal.blur*t;
        panel.style.opacity=String(Math.min(1, raw/.35));
        scene.render(0);
        if (raw>=1) {
          handoff=null;
          panel.style.opacity='';
          panel.dataset.transition='idle';
          updateProjUi();
          change();
          resolve();
          return;
        }
        h.raf=requestAnimationFrame(tick);
      }
      if (reducedMotion.matches) tick(h.start);
      else h.raf=requestAnimationFrame(tick);
    });
  }
  to2dBtn.onclick=()=>{ transitionTo2D(); };
  function resize() {
    if (!panel.open) return;
    const w=canvas.clientWidth,h=canvas.clientHeight;
    const edge=saving && Number(size.value);
    const scale=Math.min(4096/Math.max(w,h),Math.sqrt(10000000/(w*h)),
                         edge?edge/Math.max(w,h):devicePixelRatio);
    canvas.width=Math.max(1,Math.round(w*scale));
    canvas.height=Math.max(1,Math.round(h*scale));
    change();
  }
  window.addEventListener('resize',resize);
  function hide() {
    nav.hidden=!nav.hidden;
    if (nav.hidden && nav.contains(document.activeElement)) canvas.focus();
  }
  panel.querySelector('#scene-hide').onclick=hide;
  panel.querySelector('#scene-close').onclick=()=>panel.close();
  for (const btn of projButtons)
    btn.onclick=()=>{
      if (!scene) return;
      if (flyPlay) stopFlythrough(false);
      if (recording) stopVideo(true);
      scene.preset(btn.dataset.proj||btn.dataset.view);
      updateProjUi();
      change();
    };
  select.onchange=()=>{ scene.cam.mask=scene.masks[select.value]; change(); };
  stageSel.onchange=()=>{ scene.cam.stage=Number(stageSel.value); change(); };
  const optics=studioLens(panel.querySelector('#scene-lens'),change);
  canvas.oncontextmenu=e=>e.preventDefault();
  canvas.onpointerdown=e=>{
    if (!scene||drag||recording||flyPlay) return;
    canvas.setPointerCapture(e.pointerId);
    drag={id:e.pointerId,x:e.clientX,y:e.clientY,pan:e.shiftKey||e.button!==0,moved:false};
  };
  canvas.onpointermove=e=>{
    if (!drag||drag.id!==e.pointerId) return;
    const dx=e.clientX-drag.x, dy=e.clientY-drag.y;
    if (!drag.moved && Math.hypot(dx,dy)<3) return;
    drag.moved=true;
    drag.x=e.clientX; drag.y=e.clientY;
    if (drag.pan) scene.pan(dx,dy);
    else {
      if (scene.cam.mode==='multiview') { scene.preset('3-point'); updateProjUi(); }
      scene.cam.yaw-=dx*.006; scene.cam.pitch+=dy*.006;
    }
    change();
  };
  canvas.onpointerup=e=>{
    if (!drag||drag.id!==e.pointerId) return;
    if (!drag.moved&&!drag.pan) {
      const picked=scene.render(0,[e.clientX/canvas.clientWidth,1-e.clientY/canvas.clientHeight]);
      ref.textContent=picked;
      scene.setSelectedPart(picked);
      if (window.__hrViewerBridge) window.__hrViewerBridge.onScenePartPicked(picked);
      if (!inspector.hidden) renderSceneInspector();
      change();
    }
    endDrag();
  };
  function endDrag() {
    const moved=drag?.moved;
    drag=null;
    if (moved && !pending) pending=requestAnimationFrame(paint);
  }
  canvas.onlostpointercapture=endDrag;
  canvas.addEventListener('wheel',e=>{
    e.preventDefault();
    if (!scene||recording||flyPlay) return;
    movingUntil=performance.now()+150;
    const unit=e.deltaMode===1?16:e.deltaMode===2?canvas.clientHeight:1;
    if (e.shiftKey) scene.pan(-e.deltaX*unit,-e.deltaY*unit);
    else scene.zoom(e.deltaY*unit*(e.ctrlKey ? .008 : .0013));
    change();
  },{passive:false});
  function sceneAction(key,shift) {
    if (!scene||recording||flyPlay||handoff) return false;
    const x=Number(key==='ArrowRight')-Number(key==='ArrowLeft');
    const y=Number(key==='ArrowDown')-Number(key==='ArrowUp');
    if (x||y) {
      if (shift) scene.pan(30*x,30*y);
      else {
        if (scene.cam.mode==='multiview') { scene.preset('3-point'); updateProjUi(); }
        scene.cam.yaw-=.06*x; scene.cam.pitch+=.06*y;
      }
    } else if (['+','=','-'].includes(key)) scene.zoom(key==='-' ? .1 : -.1);
    else if (key==='0'||key.toLowerCase()==='f') {
      scene.preset('3-point');
      updateProjUi();
    } else if (key==='Escape') {
      if (!scene.cam.selectedRef && !window.__hrViewerBridge?.getSelectedRefs().size) return false;
      window.__hrSceneBridge.clearSelection();
      window.__hrViewerBridge?.onScenePartPicked('');
    } else return false;
    movingUntil=performance.now()+150;
    change();
    return true;
  }
  cameraButtons(panel.querySelector('#scene-actions'),sceneAction,true);
  panel.querySelector('#scene-fit').onclick=()=>sceneAction('f');
  panel.onkeydown=e=>{
    if (editing(e)) return;
    if (e.key.toLowerCase()==='h') {
      if (!e.repeat) hide();
      e.preventDefault();
    } else if (sceneAction(e.key,e.shiftKey)) e.preventDefault();
  };

  button.onclick=()=>{
    if (loadedOnce && scene && !panel.open) {
      transitionTo3D();
      return;
    }
    nav.hidden=false;
    panel.showModal();
    resize();
  };
  window.__hrSceneBridge={
    focusRefs(refs) {
      if (!scene) return false;
      const first=(refs && refs.length) ? refs[0] : '';
      const info=first ? scene.focusPart(first) : scene.setSelectedPart('');
      ref.textContent=first||'';
      if (!inspector.hidden) renderSceneInspector();
      if (panel.open) change();
      return !!info.found;
    },
    clearSelection() {
      if (!scene) return;
      scene.setSelectedPart('');
      ref.textContent='';
      if (!inspector.hidden) renderSceneInspector();
      if (panel.open) change();
    },
    transitionTo2D,
    transitionTo3D,
    toggleInspector,
    refreshInspector() { if (!inspector.hidden) renderSceneInspector(); },
    isOpen: () => panel.open,
    getSelectedPart: () => scene ? scene.cam.selectedRef : '',
  };
  async function load() {
    try {
      const response=await fetch('/api/scene',{headers:{'X-HyperRoute-Token':token}});
      if (response.status===202) { setTimeout(load,500); return; }
      if (!response.ok) throw Error(response.status===422 ? await response.text() :
                                     'Cannot read the board scene. HTTP '+response.status);
      const bytes=await response.arrayBuffer();
      button.textContent='3D Scene';
      button.disabled=false;
      button.click();
      loadedOnce=true;
      scene=createScene(canvas,bytes,optics);
      panel.__scene=scene;
      const mask=scene.info.mask||'';
      if (/^#[0-9a-f]{6}([0-9a-f]{2})?$/i.test(mask)) {
        select.add(new Option(mask,mask));
        scene.masks[mask]=[1,3,5].map(i=>Math.pow(parseInt(mask.slice(i,i+2),16)/255,2.2));
      }
      const selected=Array.from(select.options).find(o=>o.text.toLowerCase()===mask.toLowerCase());
      if (selected) {
        select.value=selected.value;
        scene.cam.mask=scene.masks[select.value];
      }
      updateProjUi();
      const missing=scene.info.missing||[], code=scene.info.exitCode;
      if (missing.length || code) {
        const note=document.createElement('button');
        note.id='scene-warning';
        note.setAttribute('aria-live','polite');
        note.setAttribute('aria-controls','scene-notes');
        nav.append(note);
        note.textContent=(code?'KiCad returned '+code+'. ':'')+missing.length+' without a model';
        const list=document.createElement('div');
        list.id='scene-notes';
        list.textContent=(code?scene.info.message+' Check the terminal. ':'')+
                         (missing.length?'No model for '+missing.join(', ')+'.':'');
        list.hidden=!code;
        note.setAttribute('aria-expanded',String(!list.hidden));
        note.onclick=()=>{
          list.hidden=!list.hidden;
          note.setAttribute('aria-expanded',String(!list.hidden));
        };
        nav.append(list);
      }
      change();
    } catch (error) {
      failed(error.message);
    }
  }
  load();
}
)SCENE";
        return js;
    }();
    return script;
}

}  // namespace kr::detail
