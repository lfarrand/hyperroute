// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand

#include <string>

namespace kr::detail {

// Keep each piece below the MSVC limit for one string literal.
const std::string& live_scene_js() {
    static const std::string script = [] {
        std::string js;
        js += R"SCENE(// Board coordinates are in millimeters. +Z is the front, and +Y points up in top view.
function createScene(canvas, bytes) {
  const gl = canvas.getContext('webgl2', {alpha:false, antialias:false});
  if (!gl) throw Error('This view needs WebGL2.');
  gl.disable(gl.DITHER);
  // Studio controls. Colors are linear RGB. Dimensions are in millimeters.
  const look={
    tinRoughness:.24, tinReflection:.19, padReflection:.43, contact:.39,
    key:[-.42,.41], lightWidth:.96, aperture:1, grid:.062,
    masks:{Green:[.008,.13,.054], Purple:[.046,.006,.134], Black:[.007,.008,.012],
           Blue:[.008,.046,.23], Red:[.32,.009,.012], White:[.84,.85,.85], Yellow:[.65,.39,.006]}
  };
  const add = (a,b,k=1) => a.map((x,i) => x+k*b[i]);
  const scale = (a,k) => a.map(x => x*k);
  const unit = a => scale(a,1/Math.hypot(...a));
  const cross = ([x,y,z],[u,v,w]) => [y*w-z*v,z*u-x*w,x*v-y*u];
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
  const scalar = (name,x) => gl.uniform1f(loc(name),x);
  const vector = (name,v) => gl.uniform3fv(loc(name),v);
  function texture(name,id,t) {
    gl.activeTexture(gl.TEXTURE0+id);
    gl.bindTexture(gl.TEXTURE_2D,t);
    gl.uniform1i(loc(name),id);
  }

  // KiCad 10 GLB uses tightly packed float3 arrays, local indices and rigid
  // transforms. Flatten these once. Some exports have over 10,000 primitives.
  const header = new DataView(bytes);
  const size = header.getUint32(12,true);
  const doc = JSON.parse(new TextDecoder().decode(new Uint8Array(bytes,20,size)));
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
    collect(id,[0,0,0],[[1,0,0],[0,0,1],[0,-1,0]],'');
  solids.sort((a,b)=>a.layer-b.layer);
  if (!solids.length || solids[0].layer!==1) throw Error('KiCad did not export a board body.');
  check(Number.isSafeInteger(nv)&&Number.isSafeInteger(ni)&&nv>0&&ni>0&&nv<=8000000&&ni<=24000000);
  const vertices=new Float32Array(nv*stride), indices=new Uint32Array(ni);
  const lo=[Infinity,Infinity,Infinity], hi=lo.map(x=>-x);
  const bounds=[...lo], top=[...hi];
  let iv=0, ii=0, boardEnd=0, low=0, high=0;
  for (const {pos,axes:[x,y,z],mesh,layer,ref} of solids.concat(parts)) {
    const part=ref ? refs.push(ref)-1 : 0;
    for (const p of mesh.primitives) {
      const positions=array(p.attributes.POSITION), normals=array(p.attributes.NORMAL);
      const color=doc.materials[p.material].pbrMetallicRoughness.baseColorFactor;
      // STEP carries colors, but does not distinguish pin and plastic finishes.
      const metal=color[0]>.4 && color[0]<.95 && color[2]>.29 && color[0]-color[2]<.24;
      const material=layer>0 ? layer : metal ? 7 : 0;
      check(positions.length===normals.length);
      const triangles=array(p.indices);
      check(triangles.length%3===0);
      for (const i of triangles) {
        check(i<positions.length/3);
        indices[ii++]=iv/stride+i;
      }
      for (let j=0;j<positions.length;j+=3) {
        for (let k=0;k<3;k++) {
          const v=pos[k]+1000*(positions[j]*x[k]+positions[j+1]*y[k]+positions[j+2]*z[k]);
          check(Number.isFinite(v));
          vertices[iv+k]=v;
          vertices[iv+k+3]=normals[j]*x[k]+normals[j+1]*y[k]+normals[j+2]*z[k];
          vertices[iv+k+6]=color[k];
          if (layer===1) { lo[k]=Math.min(lo[k],v); hi[k]=Math.max(hi[k],v); }
          bounds[k]=Math.min(bounds[k],v);
          top[k]=Math.max(top[k],v);
          if (k===2) { low=Math.min(low,v); high=Math.max(high,v); }
        }
        vertices[iv+9]=material+8*part;
        iv+=stride;
      }
    }
    if (layer>0) boardEnd=ii;
  }
  const center=scale(add(lo,hi),.5), extent=add(hi,lo,-1);
  const span=Math.max(extent[0],extent[1]);
  low-=center[2]; high-=center[2];
  for (let i=0;i<vertices.length;i+=stride)
    for (let k=0;k<3;k++) vertices[i+k]-=center[k];

  gl.bindBuffer(gl.ARRAY_BUFFER,gl.createBuffer());
  gl.bufferData(gl.ARRAY_BUFFER,vertices,gl.STATIC_DRAW);
  gl.bindBuffer(gl.ELEMENT_ARRAY_BUFFER,gl.createBuffer());
  gl.bufferData(gl.ELEMENT_ARRAY_BUFFER,indices,gl.STATIC_DRAW);
  for (let i=0;i<3;i++) {
    gl.enableVertexAttribArray(i);
    gl.vertexAttribPointer(i,i===2?4:3,gl.FLOAT,false,stride*4,i*12);
  }
  const draw = (count=cam.parts?ni:boardEnd) => gl.drawElements(gl.TRIANGLES,count,gl.UNSIGNED_INT,0);
  const cam={blur:look.aperture,mask:look.masks.Green,parts:true};
  function preset(view) {
    const tall=extent[1]>extent[0];
    cam.target=add(scale(add(bounds,top),.5),center,-1);
    const hero=view==='hero';
    cam.target[2]=hero?extent[2]*.5:0;
    cam.yaw=hero?(tall?1.17:-.35):0;
    cam.pitch=hero ? .70 : view==='bottom'?-Math.PI/2:Math.PI/2;
    cam.distance=0;
    const {right,up,back}=frame();
    const aspect=canvas.height/canvas.width;
    // Fit all eight corners of the assembly, including overhanging parts.
    for (let i=0;i<8;i++) {
      const v=top.map((_,k)=>((i>>k)&1?top:bounds)[k]-center[k]-cam.target[k]);
      const project=axis=>axis.reduce((s,x,k)=>s+x*v[k],0);
      const half=Math.max(Math.abs(project(right))*aspect,Math.abs(project(up)));
      cam.distance=Math.max(cam.distance,project(back)+half/.22);
    }
  }
  function frame() {
    const {target,yaw,pitch,distance}=cam;
    const c=Math.cos(yaw), s=Math.sin(yaw), a=Math.cos(pitch);
    const right=[c,s,0], back=[s*a,-c*a,Math.sin(pitch)], up=cross(back,right);
    const eye=add(target,back,distance);
    return {eye,axes:right.concat(up,back),right,up,back};
  }


  preset('hero');

  // Make a relief map for the coating from the copper faces of each side.
  // Max blending keeps the union, even where a pad and a track overlap.
  const relief=target(4096,4096,gl.RGBA8,false);
  const bake=program(`#version 300 es
layout(location=0) in vec3 point;
layout(location=2) in vec4 data;
uniform float span;
out vec4 face;
void main(){
  vec2 side=point.z>0.?vec2(1,0):vec2(0,1);
  face=data.w==5.?vec4(0.,0.,side):vec4(side,0.,0.);
  gl_Position=vec4(point.xy*2./span,data.w>=2.&&data.w<=5.?0.:2.,1.);
}`,`#version 300 es
precision highp float;
in vec4 face;
out vec4 color;
void main(){color=face;}`);
  use(bake);
  scalar('span',span);
  relief.bind();
  gl.enable(gl.BLEND);
  gl.blendEquation(gl.MAX);
  draw(boardEnd);
  gl.disable(gl.BLEND);

  const shadow=target(2048,2048,null,true);
  gl.bindTexture(gl.TEXTURE_2D,shadow.z);
  gl.texParameteri(gl.TEXTURE_2D,gl.TEXTURE_COMPARE_MODE,gl.COMPARE_REF_TO_TEXTURE);
  gl.texParameteri(gl.TEXTURE_2D,gl.TEXTURE_MIN_FILTER,gl.LINEAR);
  gl.texParameteri(gl.TEXTURE_2D,gl.TEXTURE_MAG_FILTER,gl.LINEAR);
  const lightPass=program(`#version 300 es
layout(location=0) in vec3 point;
uniform mat3 light;
void main(){ gl_Position=vec4(light*point,1.); }`,`#version 300 es
precision highp float;
void main(){}`);

  const surface=program(`#version 300 es
layout(location=0) in vec3 point;
)SCENE";
        js += R"SCENE(layout(location=1) in vec3 normal;
layout(location=2) in vec4 data;
uniform mat3 axes;
uniform vec3 eye;
uniform vec2 shift,zoom;
uniform float clip;
out vec3 P,N;
flat out vec4 paint;
void main(){
  vec3 v=(point-eye)*axes;
  gl_Position=vec4(v.xy*zoom-shift*v.z,-v.z-2.*clip,-v.z);
  P=point; N=normal; paint=data;
}`,`#version 300 es
precision highp float;
uniform highp sampler2DShadow depthMap;
uniform sampler2D relief;
uniform mat3 light;
uniform vec3 eye,key,mask;
uniform float span,side,picking;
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
float copper(vec2 uv) {
  vec2 c=texture(relief,uv).rg;
  return P.z>0.?c.x:c.y;
}
// The studio has two strip lights and a broad diffuser. Reflections use the
// direction to the light from the surface, so they move across a flat pad.
float box(vec3 r,vec3 axis,vec2 size,float blur){
  vec3 t=normalize(cross(axis,vec3(0,0,1)));
  vec2 p=abs(vec2(dot(r,t),dot(r,cross(axis,t))))-size;
  return (1.-smoothstep(-blur,blur,max(p.x,p.y)))*step(0.,dot(axis,r));
}
vec3 studio(vec3 r,float blur){
  r.z*=side;
  r=normalize(r+vec3(P.xy/span*.61,0));
  float sky=.009+.115*max(r.z,0.)+.025*abs(r.x);
  float a=box(r,normalize(vec3(-.72,.35,.72)),vec2(.19,.62),blur);
  float b=box(r,normalize(vec3(.64,.64,.34)),vec2(.51,.095),blur);
  float c=box(r,normalize(vec3(.0,-1.,.04)),vec2(.66,.09),blur);
  float d=box(r,normalize(vec3(.82,-.22,.65)),vec2(.075,.56),blur);
  return vec3(sky)+vec3(1.42,1.52,1.66)*d+a*vec3(2.4,2.25,2.1)+b*vec3(1.7,1.88,2.3)+c*vec3(1.45,1.43,1.4);
}
void main(){
  vec3 V=normalize(eye-P),n=normalize(N);
  if(dot(n,V)<0.)n=-n;
  vec3 base=paint.rgb;
  int kind=int(paint.w)%8;
  float rough=.46,metal=0.,coat=.025;
  float grain=hash(floor(P*148.))-.5;
  float speck=hash(floor(P*60.))-.5;
  float bias=span*.00045;
  vec3 q=light*(P+bias*n)*.5+.5;
  float lit=texture(depthMap,vec3(q.xy,q.z-.00013));
  if(kind==5){
    vec2 uv=P.xy/span+.5;
    float cu=copper(uv);
    vec2 dx=vec2(max(.021/span,1./4096.),0.);
    vec2 slope=vec2(copper(uv-dx)-copper(uv+dx),copper(uv-dx.yx)-copper(uv+dx.yx));
    n=normalize(n+vec3(.44*slope,0));
    base=mask*(.33+.67*cu);
    rough=.25;
    coat=.017;
  }else if(kind==6){
    base=vec3(.91,.89,.82);
    coat=.008;
  }else if(kind==1){
    base=vec3(.52,.177,.029)*(.95+.05*sin(152.*P.z)+.16*grain);
    coat=.006;
  }else if(kind==4||kind==2||kind==3){
    base=kind==4?vec3(1.,.64,.21):vec3(.92,.44,.18);
    rough=.28;
    metal=.79;
  }else if(kind==7){
    base=vec3(.89,.88,.87);
    rough=${look.tinRoughness};
    metal=.83;
  }else{
    if(base.x>base.y*1.7&&base.x<.3) base*=vec3(2.1,1.44,1.);
    if(max(max(base.x,base.y),base.z)<.04)base=vec3(.002,.0025,.004)+base*.17;
    rough=.55;
    coat=.014;
  }
  float incidence=max(0.,dot(n,key));
  float fresnel=pow(1.-clamp(dot(n,V),0.,1.),5.);
  float ambient=.052+.16*max(n.z*side,0.);
  vec3 fill=vec3(.9,.95,1.07)*ambient;
  vec3 sun=vec3(.94,.90,.86)*incidence*lit;
  float bump=kind==1?.14:kind==5?.022:kind==7?.029:.046;
  float cone=min(.45,.36*length(fwidth(n)));
  vec3 room=studio(reflect(-V,normalize(n+bump*vec3(grain,speck,grain*speck))),rough+cone);
  room=mix(room,vec3(.23),smoothstep(.08,.45,cone));
  vec3 spec=mix(vec3(coat+.22*fresnel),mix(base,vec3(1.),fresnel),metal);
  vec3 result=(1.-metal)*base*(fill+sun)+spec*room*(.15+.85*lit);
  if(kind==1)result=(result+.15*base)*mix(1.,.32,abs(n.z));
  // KiCad leaves a gap between the mask sheet and the foil. The copper
  // under the coating can be visible through this gap at the board edge.
  if(kind==2){
    vec2 coating=texture(relief,P.xy/span+.5).ba;
    float covered=P.z>0.?coating.x:coating.y;
    result=mix(result,.18*mask,smoothstep(.04,.25,covered));
  }
  result*=1.+grain*(kind==5?.12:.2)+speck*(kind==1?.25:.05);
  color=vec4(result,kind==7?${look.tinReflection}:metal>.5?${look.padReflection}:kind==5?.09:.015);
  // A half float represents every byte exactly, even on a large assembly.
  float id=floor(paint.w/8.);
  surfaceNormal=picking>0.?vec4(mod(id,256.),floor(id/256.),0,0):vec4(n*axes,0);
}`);

  const quad=`#version 300 es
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
uniform vec3 eye;
uniform mat3 axes,light;
uniform vec2 zoom,shift;
uniform float plane,span,moving;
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
void main(){
  vec3 ray=axes*vec3((2.*uv-1.-shift)/zoom,-1.);
  float t=(plane-eye.z)/ray.z;
  vec3 p=eye+t*ray;
  vec2 m=p.xy/span;
  float shade=exp(-1.2*dot(m,m));
  vec2 cell=p.xy/(span>86.?10.:5.);
  float major=grid(cell,.009),minor=grid(cell*2.,.008);
  vec2 tick=abs(fract(cell)-.5);
  float line=max(major,.16*minor*step(.22,max(tick.x,tick.y)));
  vec3 q=light*p*.5+.5;
  float shadow=texture(depthMap,q);
  if(moving>0.)shadow=texture(softShadow,m/1.6+.5).r;
  if(max(abs(q.x-.5),abs(q.y-.5))>.5)shadow=1.;
  float brightness=(.002+line*${look.grid})*(.045+.955*shadow)*shade;
  if(t<0.)brightness=0.;
  surfaceNormal=vec4(0.);
  color=vec4(vec3(.85,.92,1.)*brightness,0.);
}`);

  const combine=program(quad,`#version 300 es
precision highp float;
uniform highp sampler2D picture,prior,normals;
uniform highp sampler2D depth;
uniform float clip,phase,preview;
uniform vec2 zoom,shift;
vec3 point(vec2 p){
  float d=clip/max(1.e-7,1.-texture(depth,p).r);
  return vec3((2.*p-1.-shift)/zoom,-1.)*d;
}
// Estimate the fraction of the visible hemisphere blocked by nearby surfaces.
// Rotate the taps with the aperture samples to remove the sampling pattern.
vec3 finish(vec2 p,vec4 pixel){
  vec3 center=point(p);
  vec3 normal=texture(normals,p).xyz;
  if(center.z < -clip*500.)return pixel.rgb;
  vec3 seed=fract(vec3(gl_FragCoord.xyx)*vec3(.1031,.1030,.0973));
  seed+=dot(seed,seed.yzx+33.33);
  float t=6.2831853*fract((seed.x+seed.y)*seed.z+phase);
  vec2 dir=vec2(cos(t),sin(t));
  float sum=0.;
  for(int i=0;i<12;i++){
    float u=(float(i)+.5)/12.;
    vec2 tap=p-dir*(.036+1.4*u*u)*zoom/center.z;
    vec3 d=point(tap)-center;
    float r=length(d);
    sum+=max(0.,(dot(d,normal)-.012)/max(.01,r)-.04)*(1.-smoothstep(.35,2.8,r));
    dir=mat2(-.73737,.67549,-.67549,-.73737)*dir;
  }
  vec3 rgb=pixel.rgb;
  // Trace the short reflections of nearby pins and packages in the depth buffer.
  // Leave the studio reflection in place for off-screen or hidden surfaces.
  vec3 ray=reflect(normalize(center),normal);
  ray.xy+=dir*(pixel.a>.35?.14:.32);
  if(pixel.a>.05 && ray.z<.93){
    for(int i=1;i<=16;i++){
      float stepLength=.014*pow(float(i)+fract(phase*13.)-.5,2.);
      vec3 pos=center+ray*stepLength;
      vec2 at=.5+.5*shift-.5*zoom*pos.xy/pos.z;
      if(any(greaterThan(abs(at-.5),vec2(.5))))break;
      float behind=point(at).z-pos.z;
      if(behind>.01 && behind<.06+stepLength*.27){
        float f=pixel.a*(1.-smoothstep(1.,3.6,stepLength));
        vec3 reflection=texture(picture,at).rgb;
        rgb=mix(rgb,min(reflection,vec3(.7)),f);
        break;
      }
    }
  }
  // Show a fast blur during camera motion. At rest the lens samples replace it.
  if(preview>0.){
    float radius=min(.014,preview*abs(1./center.z+1./(clip/.03)));
    if(radius>.00035){
      for(int i=0;i<8;i++){
        rgb+=texture(picture,p+dir*zoom*radius*sqrt((float(i)+.5)/8.)).rgb;
        dir=mat2(-.73737,.67549,-.67549,-.73737)*dir;
      }
      rgb/=9.;
    }
  }
  return rgb*max(.04,1.-sum*${look.contact});
}
uniform float weight;
in vec2 uv;
out vec4 color;
void main(){
  vec3 v=finish(uv,texture(picture,uv));
  color=vec4(mix(texture(prior,uv).rgb,v,weight),1.);
}`);
  const film=program(quad,`#version 300 es
precision highp float;
uniform highp sampler2D image,motionImage;
uniform float samples;
in vec2 uv;
out vec4 color;
void main(){
  vec3 x=texture(image,uv).rgb;
  if(samples<64.)x=mix(texture(motionImage,uv).rgb,x,smoothstep(4.,64.,samples));
  x*=1.-.49*dot(uv-.5,uv-.5);
  x=x*(1.+.31*x)/(1.+.79*x);
  color=vec4(pow(x,vec3(.455)),1.);
}`);
  if(!gl.getExtension('EXT_color_buffer_float'))throw Error('The 3D scene needs floating-point color buffers.');
  // Read one distance at the click. The browser cannot read a depth attachment
  // directly. Use the center of the aperture to exclude parallax from picking.
  const probe=target(1,1,gl.RGBA32F,false);
  const distancePass=program(quad,`#version 300 es
precision highp float;
uniform highp sampler2D depth;
uniform highp sampler2D normals;
uniform vec2 cursor;
uniform float clip;
out vec4 color;
void main(){
  float d=texture(depth,cursor).r;
  ivec2 size=textureSize(normals,0);
  vec2 id=texelFetch(normals,clamp(ivec2(cursor*vec2(size)),ivec2(0),size-1),0).rg;
  color=vec4(d<1.?clip/(1.-d):0.,dot(id,vec2(1,256)),0.,0.);
}`);
  let shot,prior,next,motion,width,height;
  function render(i,cursor,opposite=false) {
    const w=canvas.width,h=canvas.height;
    if (width!==w||height!==h) {
      if (shot) for(const f of [shot,prior,next,motion]) f.dispose();
      shot=target(w,h,gl.RGBA16F,true);
      prior=target(w,h,gl.RGBA16F,false);
      next=target(w,h,gl.RGBA16F,false);
      motion=target(w,h,gl.RGBA16F,false);
      width=w; height=h;
    }
    const {eye,axes,right,up,back}=frame();
    // At grazing angles both sides can be visible. Cross-fade their
    // lighting and mats over the last few degrees of the orbit.
    const blend=!i && !cursor && !opposite && Math.abs(back[2])<.08;
    if (blend) render(0,null,true);
    const side=(back[2]>=0?1:-1)*(opposite?-1:1);
    const plane=side>0?low-.35:high+.35;
    const u=i ? i*.754877666%1-.5 : 0, v=i ? i*.569840296%1-.5 : 0;
)SCENE";
        js += R"SCENE(    const key=unit([look.key[0]+u*look.lightWidth,look.key[1]+v*look.lightWidth,side]);
    const x=unit(cross([0,0,1],key)),y=cross(key,x);
    const light=scale([x[0],y[0],-key[0],x[1],y[1],-key[1],x[2],y[2],-key[2]],1.25/span);
    shadow.bind();
    gl.enable(gl.DEPTH_TEST);
    gl.depthFunc(gl.LESS);
    gl.clear(gl.DEPTH_BUFFER_BIT);
    use(lightPass);
    gl.uniformMatrix3fv(loc('light'),false,light);
    draw();

    // A point on the focal plane stays at the same pixel as the lens moves.
    const sample=(i*37)%97;
    const angle=sample*2.39996323,r=Math.min(cam.distance*.075,cam.blur)*Math.sqrt(sample/96)*.5;
    const dx=Math.cos(angle)*r,dy=Math.sin(angle)*r;
    const lens=add(add(eye,right,dx),up,dy);
    // Decouple pixel coverage from the direction of the area light.
    const jx=i?i*.414213562%1-.5:0, jy=i?i*.732050808%1-.5:0;
    const zx=h/(.27*w),zy=1/.27;
    function camera(p) {
      use(p);
      vector('eye',lens);
      gl.uniformMatrix3fv(loc('axes'),false,axes);
      gl.uniform2f(loc('zoom'),zx,zy);
      gl.uniform2f(loc('shift'),dx*zx/cam.distance+2*jx/w,dy*zy/cam.distance+2*jy/h);
      scalar('span',span);
      gl.uniformMatrix3fv(loc('light'),false,light);
      texture('depthMap',0,shadow.z);
    }
    const penumbra=shadows[side>0?0:1];
    if (!i && !cursor && penumbra.parts!==cam.parts) {
      penumbra.bind();
      gl.disable(gl.DEPTH_TEST);
      camera(soften);
      scalar('plane',plane);
      gl.drawArrays(gl.TRIANGLES,0,3);
      gl.enable(gl.DEPTH_TEST);
      penumbra.parts=cam.parts;
    }
    shot.bind();
    gl.clear(gl.DEPTH_BUFFER_BIT);
    camera(surface);
    scalar('clip',cam.distance*.03);
    scalar('side',side);
    scalar('picking',cursor?1:0);
    vector('key',key);
    vector('mask',cam.mask);
    texture('relief',1,relief.rgb);
    draw();
    gl.depthFunc(gl.LEQUAL);
    camera(mat);
    scalar('plane',plane);
    scalar('moving',!i ? 1 : 0);
    texture('softShadow',1,penumbra.rgb);
    gl.drawArrays(gl.TRIANGLES,0,3);
    gl.disable(gl.DEPTH_TEST);
    if (cursor) {
      probe.bind();
      use(distancePass);
      scalar('clip',cam.distance*.03);
      gl.uniform2fv(loc('cursor'),cursor);
      texture('depth',0,shot.z);
      texture('normals',1,shot.normals);
      gl.drawArrays(gl.TRIANGLES,0,3);
      const d=new Float32Array(4);
      gl.readPixels(0,0,1,1,gl.RGBA,gl.FLOAT,d);
      if (d[0]>0) {
        cam.target=add(eye,back,-d[0]);
        cam.distance=d[0];
      }
      return refs[d[1]]||'';
    }
    // Keep the preview separate from the original 96-sample exposure.
    const output=i || opposite ? next : motion;
    output.bind();
    use(combine);
    gl.uniform2f(loc("shift"),dx*zx/cam.distance+2*jx/w,dy*zy/cam.distance+2*jy/h);
    const edge=Math.min(1,Math.abs(back[2])/.08);
    scalar('weight',blend ? .5+.5*edge*edge*(3-2*edge) : 1/Math.max(1,i));
    texture('picture',0,shot.rgb);
    texture('depth',2,shot.z);
    texture('normals',3,shot.normals);
    gl.uniform2f(loc('zoom'),zx,zy);
    scalar('clip',cam.distance*.03);
    scalar('phase',i*.618033989%1);
    scalar('preview',i===0?cam.blur*.25:0);
    texture('prior',1,prior.rgb);
    gl.drawArrays(gl.TRIANGLES,0,3);
    if (output===next) [prior,next]=[next,prior];
    if (opposite) return;
    gl.bindFramebuffer(gl.FRAMEBUFFER,null);
    use(film);
    texture('image',0,output.rgb);
    texture('motionImage',1,motion.rgb);
    scalar('samples',i);
    gl.drawArrays(gl.TRIANGLES,0,3);
  }
  function pan(dx,dy) {
    const {right,up}=frame();
    const mm=.54*cam.distance/canvas.clientHeight;
    cam.target=add(add(cam.target,right,-dx*mm),up,dy*mm);
  }
  function zoom(amount) {
    cam.distance=Math.max(.8,Math.min(span*12,cam.distance*Math.exp(amount)));
  }
  return {cam,render,pan,zoom,preset,masks:look.masks,info:doc.extras||{}};
}

function openSceneViewer(token) {
  const panel=document.createElement('dialog');
  panel.id='scene-viewer';
  panel.innerHTML=`
    <style>
      #scene-viewer{box-sizing:border-box;position:fixed;inset:0;width:100%;height:100%;
        max-width:none;max-height:none;padding:0;border:0;margin:0;background:#090a0d;color:#eef0f5}
      #scene-viewer canvas{display:block;width:100%;height:100%;touch-action:none;cursor:grab}
      #scene-viewer canvas:active{cursor:grabbing}
      #scene-viewer nav{position:absolute;left:50%;bottom:18px;transform:translateX(-50%);
        width:max-content;max-width:96%;display:flex;align-items:center;justify-content:center;flex-wrap:wrap;
        gap:8px;padding:8px 10px;background:#141720eb;border:1px solid #444753;border-radius:12px;
        font:13px system-ui;box-shadow:0 6px 24px #0007}
      #scene-viewer nav[hidden]{display:none}
      #scene-viewer select{background:#242730;color:inherit;border:1px solid #454853;border-radius:5px;padding:5px}
      #scene-viewer label{display:flex;align-items:center;gap:6px;color:#cdd0d8}
      #scene-viewer input{width:90px;accent-color:#b99af8}
      #scene-viewer button{padding:5px 9px}
      #scene-viewer [aria-pressed=true]{background:#42365a;border-color:#9678c8}
      #scene-viewer #scene-save{background:#ccb2fa;color:#191028;border-color:#ccb2fa}
      #scene-viewer #scene-warning{color:#ffd191}
      #scene-viewer #scene-notes{flex-basis:100%;padding:6px;max-height:24vh;overflow:auto;line-height:1.55}
      #scene-viewer #scene-ref{position:absolute;top:18px;left:18px;background:#141720eb;padding:8px 14px;
        border:1px solid #444753;border-radius:8px;font:600 16px system-ui}
      #scene-viewer #scene-ref:empty{display:none}
      #scene-error{position:fixed;left:16px;bottom:40px;padding:12px 16px;border:1px solid #78694f;
        background:#28231e;color:#ffe1ad;border-radius:8px;max-width:min(90vw,600px);max-height:40vh;overflow:auto}
      #scene-viewer output{font-variant-numeric:tabular-nums;min-width:52px;color:#b9bbcc}
    </style>
    <canvas aria-label="3D board. Drag to turn. Shift-drag to move. Click to focus. Press H for the controls."></canvas>
    <span id="scene-ref" aria-live="polite"></span>
    <nav aria-label="Scene controls">
      <button data-view="hero">3/4</button><button data-view="top">Top</button><button data-view="bottom">Bottom</button>
      <label>Mask <select><option>Green</option><option>Purple</option><option>Black</option>
        <option>Blue</option><option>Red</option><option>White</option><option>Yellow</option></select></label>
      <label>Blur <input type="range" min="0" max="3" step=".05" value="1"></label>
      <button id="scene-parts" aria-pressed="true">Parts</button>
      <select id="scene-size" aria-label="PNG size">
        <option value="0">Screen size</option><option value="1920">1920 px</option><option value="3840">3840 px</option>
      </select>
      <button id="scene-save">Save PNG</button>
      <output>Load…</output><button id="scene-hide" title="Press H to show the controls">Hide (H)</button>
      <button id="scene-close">Layers / X-ray</button>
      <button id="scene-stop">Stop</button>
    </nav>`;
  document.body.append(panel);
  const canvas=panel.querySelector('canvas'), nav=panel.querySelector('nav');
  const status=panel.querySelector('output'), select=panel.querySelector('select');
  const ref=panel.querySelector('#scene-ref'), parts=panel.querySelector('#scene-parts');
  const save=panel.querySelector('#scene-save'), size=panel.querySelector('#scene-size');
  const button=document.createElement('button');
  button.textContent='Preparing 3D…';
  button.disabled=true;
  document.getElementById('mode-toggle').append(button);
  let scene, samples=0, pending=0, drag, saving=false;
  function failed(message) {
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
  function download(blob) {
    saving=false;
    save.disabled=false;
    if (!blob) { failed('Cannot write the PNG file.'); return; }
    const a=document.createElement('a');
    a.href=URL.createObjectURL(blob);
    a.download='HyperRoute.png';
    a.click();
    setTimeout(()=>URL.revokeObjectURL(a.href),30000);
    resize();
  }
  save.onclick=()=>{
    saving=true;
    save.disabled=true;
    resize();
  };
  parts.onclick=()=>{
    scene.cam.parts=!scene.cam.parts;
    parts.setAttribute('aria-pressed',String(scene.cam.parts));
    ref.textContent='';
    change();
  };
  panel.querySelector('#scene-stop').onclick=()=>{
    panel.close();
    document.getElementById('btn-stop').click();
  };
  panel.onclose=()=>{ saving=false; save.disabled=false; };
  let movingUntil=0;
  function paint() {
    pending=0;
    if (!scene || !panel.open) return;
    // Do not advance the lens or light between pointer events. Wheel
    // events have no release, so allow a short gap in a touch pad gesture.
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
    if (samples++<96) pending=requestAnimationFrame(paint);
    else if (saving) canvas.toBlob(download,'image/png');
  }
  function change() {
    status.value='0/96';
    samples=0;
    if (!pending) pending=requestAnimationFrame(paint);
  }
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
  function hide() { nav.hidden=!nav.hidden; }
  panel.querySelector('#scene-hide').onclick=hide;
  panel.querySelector('#scene-close').onclick=()=>panel.close();
  for (const button of nav.querySelectorAll('[data-view]'))
    button.onclick=()=>{ scene.preset(button.dataset.view); change(); };
  select.onchange=()=>{ scene.cam.mask=scene.masks[select.value]; change(); };
  panel.querySelector('input').oninput=e=>{ scene.cam.blur=Number(e.target.value); change(); };
  canvas.oncontextmenu=e=>e.preventDefault();
  canvas.onpointerdown=e=>{
    if (!scene||drag) return;
    canvas.setPointerCapture(e.pointerId);
    drag={id:e.pointerId,x:e.clientX,y:e.clientY,pan:e.shiftKey||e.button!==0,moved:false};
  };
  canvas.onpointermove=e=>{
    if (!drag||drag.id!==e.pointerId) return;
    const dx=e.clientX-drag.x, dy=e.clientY-drag.y;
    if (!drag.moved && Math.hypot(dx,dy)<3) return;
    drag.moved=true;
)SCENE";
        js += R"SCENE(    drag.x=e.clientX; drag.y=e.clientY;
    if (drag.pan) scene.pan(dx,dy);
    else { scene.cam.yaw-=dx*.006; scene.cam.pitch+=dy*.006; }
    change();
  };
  canvas.onpointerup=e=>{
    if (!drag||drag.id!==e.pointerId) return;
    if (!drag.moved&&!drag.pan) {
      ref.textContent=scene.render(0,[e.clientX/canvas.clientWidth,1-e.clientY/canvas.clientHeight]);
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
    if (!scene) return;
    movingUntil=performance.now()+150;
    const unit=e.deltaMode===1?16:e.deltaMode===2?canvas.clientHeight:1;
    if (e.shiftKey) scene.pan(-e.deltaX*unit,-e.deltaY*unit);
    else scene.zoom(e.deltaY*unit*(e.ctrlKey ? .008 : .0013));
    change();
  },{passive:false});
  panel.onkeydown=e=>{
    if (e.key.toLowerCase()==='h') { hide(); return; }
    if (!scene||e.target.matches('input,select')||e.ctrlKey||e.metaKey) return;
    const x=Number(e.key==='ArrowRight')-Number(e.key==='ArrowLeft');
    const y=Number(e.key==='ArrowDown')-Number(e.key==='ArrowUp');
    if (x||y) {
      if (e.shiftKey) scene.pan(30*x,30*y);
      else { scene.cam.yaw-=.06*x; scene.cam.pitch+=.06*y; }
    } else if (['+','=','-'].includes(e.key)) scene.zoom(e.key==='-' ? .1 : -.1);
    else return;
    movingUntil=performance.now()+150;
    e.preventDefault();
    change();
  };

  button.onclick=()=>{
    nav.hidden=false;
    panel.showModal();
    resize();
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
      scene=createScene(canvas,bytes);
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
      const missing=scene.info.missing||[], code=scene.info.exitCode;
      if (missing.length || code) {
        const note=document.createElement('button');
        note.id='scene-warning';
        note.textContent=(code?'KiCad returned '+code+'. ':'')+missing.length+' without a model';
        const list=document.createElement('div');
        list.id='scene-notes';
        list.textContent=(code?scene.info.message+' Check the terminal. ':'')+
                         (missing.length?'No model for '+missing.join(', ')+'.':'');
        list.hidden=!code;
        note.onclick=()=>{ list.hidden=!list.hidden; };
        nav.append(note,list);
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
