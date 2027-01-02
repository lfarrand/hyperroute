// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
//
// Embedded zero-dependency WebGL2 GLSL 3D ray-traced illuminated PCB viewer module
// for LiveViewServer (plan item 85, Step P5).
// Clean-room implementation: hardware-accelerated fragment-shader ray tracing with
// progressive multi-sample accumulation (1..64 spp), Cook-Torrance GGX PBR BRDF,
// ENIG gold pads/fingers, glossy solder-mask clearcoat, layered FR-4 slab sidewalls,
// drilled plated barrels, ray-traced soft area-light shadows, RTAO, 1-bounce
// reflections, translucent X-Ray inner copper layers, and all 14 graphical projections.

#include <string>

namespace kr::detail {

const char* live_view_3d_js() {
    // Split into chunks well under MSVC's 16,380-byte single string literal limit (C2026).
    static const std::string js = []() {
        std::string s;
        s.reserve(65536);

        s += R"HR_3D(
// A single package has no board. Use its own bounds for the camera.
function packageFrame(lo,hi,bounds,top) {
  for (let k=0;k<3;k++) {
    if (!Number.isFinite(bounds[k]) || !(top[k]>bounds[k])) throw Error('Invalid package dimensions.');
    lo[k]=bounds[k];
    hi[k]=top[k];
  }
}
// Both viewers use the same linear daylight model. Each panel has a bright center and a soft edge.
const studioLight = `
float panelLight(vec3 ray,vec3 axis,vec2 size,float blur){
  vec3 t=normalize(cross(axis,vec3(0,0,1)));
  float z=dot(ray,axis);
  vec2 p=abs(vec2(dot(ray,t),dot(ray,cross(axis,t))))-size*max(z,0.);
  return smoothstep(0.,.2,z)*(1.-smoothstep(-blur,blur,max(p.x,p.y)));
}
vec3 daylight(vec3 ray,float rough,float stage){
  float w=.035+rough*rough*.94;
  float dome=smoothstep(-.28,.92,ray.z);
  float bounce=stage>1.5?.036:stage>.5?.38:.13;
  vec3 room=mix(vec3(bounce),vec3(.21,.225,.245),dome);
  // A black flag separates the side panels from the floor reflection.
  room*=.18+.82*smoothstep(.02,.30,abs(ray.z+.04));
  float key=panelLight(ray,normalize(vec3(-.74,.34,.73)),vec2(.55,.78),w);
  float strip=panelLight(ray,normalize(vec3(.82,.48,.34)),vec2(.17,.95),w);
  float rim=panelLight(ray,normalize(vec3(-.15,-.88,.42)),vec2(.86,.14),w);
  float roof=panelLight(ray,normalize(vec3(.18,.22,1)),vec2(.72,.38),w+.08);
  vec3 panels=vec3(1.,.976,.93)*(key*3.1+roof*.95)+vec3(.90,.96,1.)*(strip*4.8+rim*3.2);
  return mix(room+panels,vec3(.57,.58,.59),smoothstep(.24,.96,rough));
}
vec3 irradiance(vec3 n,float stage){
  float fill=stage>1.5?.065:stage>.5?.32:.155;
  return mix(vec3(fill,fill*.96,fill*.91),vec3(.29,.32,.36),.5+.5*n.z)
        +vec3(.14,.14,.15)*max(0.,dot(n,normalize(vec3(.8,.45,.32))));
}
`;

const studioFilm = `
// Compress the brightest reflections before the display transform.
vec3 aces(vec3 x){
  x=max(x,vec3(0.));
  float peak=max(x.r,max(x.g,x.b));
  x=mix(x,vec3(dot(x,vec3(.2126,.7152,.0722))),.22*smoothstep(1.2,5.,peak));
  return pow(clamp((x*(2.51*x+.03))/(x*(2.43*x+.59)+.14),0.,1.),vec3(1./2.2));
}
vec3 bloom(highp sampler2D img,vec2 uv){
  vec2 stepUV=1./vec2(textureSize(img,0));
  vec3 glow=vec3(0.);
  vec2 dir=vec2(1.,0.);
  for(int j=0;j<12;j++){
    vec3 tap=texture(img,uv+dir*stepUV*(1.+.38*float(j))).rgb;
    glow+=min(max(tap-1.05,vec3(0.)),vec3(3.));
    dir=mat2(-.73737,.67549,-.67549,-.73737)*dir;
  }
  return glow*(.048/12.);
}
`;

// The encoder needs the first frame before it can send the start event.
function recordStudioFrames(rec,draw,stop,report){
  function fail(message){
    if(rec.discard)return;
    stop(true);
    console.error(message);
    report(message);
  }
  function advance(){
    if(rec.recorder.state==='inactive'||rec.discard)return;
    if(rec.frame>=rec.total){
      rec.timer=setTimeout(()=>stop(false),200);
      return;
    }
    draw();
    if(rec.vTrack.requestFrame)rec.vTrack.requestFrame();
    rec.frame++;
    if(rec.frame>1)rec.timer=setTimeout(advance,33);
  }
  rec.recorder.onstart=()=>{
    if(rec.discard||rec.recorder.state==='inactive')return;
    clearTimeout(rec.timer);
    rec.timer=setTimeout(advance,33);
  };
  rec.recorder.onerror=e=>fail(e.error?.message||'The video encoder stopped.');
  try {
    rec.recorder.start(200);
  } catch(error) {
    fail(error.message);
    return;
  }
  rec.timer=setTimeout(()=>fail('The video encoder did not start.'),15000);
  advance();
}

// Focus is a fraction of the distance to the target. The aperture diameter is in millimeters.
function studioLens(host,change){
  const controls=document.createElement('span');
  controls.style.cssText='display:inline-flex;flex-wrap:wrap;align-items:center;gap:6px';
  controls.innerHTML=`<button type="button" aria-pressed="false" title="Depth of field for perspective views">Depth of field</button>
    <label>Focus <input type="range" min="70" max="130" value="100" title="Focus distance (% of target)"></label>
    <label>Aperture <input type="range" min=".1" max="4" step=".1" value="1" title="Lens diameter (mm)"></label>`;
  host.append(controls);
  const button=controls.querySelector('button');
  const [focus,aperture]=controls.querySelectorAll('input');
  let enabled=false;
  function refresh(){
    button.setAttribute('aria-pressed',String(enabled&&!button.disabled));
    focus.disabled=aperture.disabled=button.disabled||!enabled;
    focus.title=focus.value+'% of target distance';
    aperture.title=aperture.value+' mm';
  }
  button.onclick=()=>{ enabled=!enabled; refresh(); change(); };
  controls.oninput=()=>{ refresh(); change(); };
  refresh();
  return {
    setPerspective(on){
      if(button.disabled===on){button.disabled=!on; refresh();}
    },
    resetFocus(){focus.value='100'; refresh();},
    get focus(){return Number(focus.value)/100;},
    get diameter(){return enabled?Number(aperture.value):0;}
  };
}
)HR_3D";

        s += R"HR_3D(
// Red and green store the part reference on each face. Blue and alpha store the lead contacts.
function makeContactMap({gl,span,boardThick,parts,partBounds,program,target,use,scalar,drawRange,boardEnd,ni}){
  const size=2048;
  const marks=document.createElement('canvas');
  marks.width=marks.height=size;
  const ctx=marks.getContext('2d');
  ctx.textAlign='center';
  ctx.textBaseline='middle';
  for(const p of parts){
    if(!/^(U|IC)\d/i.test(p.ref))continue;
    const b=partBounds.get(p.ref);
    const width=(p.maxX-p.minX)*size/span;
    const height=(p.maxY-p.minY)*size/span;
    ctx.save();
    ctx.translate(size*(.5+b.cx/span),size*(.5+b.cy/span));
    ctx.scale(1,-p.side);
    ctx.fillStyle=p.side>0?'#ff0000':'#00ff00';
    ctx.font=Math.max(1,Math.min(.23*height,.8*size/span))+'px monospace';
    ctx.fillText(p.ref,0,0,width*.52);
    ctx.restore();
  }
  const map=target(size,size,gl.RGBA8,false);
  // Keep the coverage of the text. Reserve alpha for the bottom leads.
  const pixels=ctx.getImageData(0,0,size,size).data;
  for(let i=0;i<pixels.length;i+=4){
    pixels[i]*=pixels[i+3]/255;
    pixels[i+1]*=pixels[i+3]/255;
    pixels[i+3]=0;
  }
  gl.bindTexture(gl.TEXTURE_2D,map.rgb);
  gl.texSubImage2D(gl.TEXTURE_2D,0,0,0,size,size,gl.RGBA,gl.UNSIGNED_BYTE,pixels);
  const contacts=program(`#version 300 es
layout(location=0) in vec3 point;
layout(location=2) in vec4 data;
uniform float span;
out float z;
void main(){
  z=point.z;
  gl_Position=vec4(point.xy*2./span,int(data.w)%8==7?0.:2.,1.);
}`,`#version 300 es
precision highp float;
in float z;
uniform float face;
out vec4 color;
void main(){
  if(abs(abs(z)-face)>.25) discard;
  color=vec4(0.,0.,z>0.?1.:0.,z<0.?1.:0.);
}`);
  map.bind();
  use(contacts);
  scalar('span',span);
  scalar('face',.5*boardThick);
  gl.enable(gl.BLEND);
  gl.blendEquation(gl.MAX);
  drawRange(boardEnd,ni-boardEnd);
  gl.disable(gl.BLEND);
  gl.deleteProgram(contacts);
  return map;
}

const studioSurface = `
${studioLight}
uniform sampler2D contacts;
uniform float populated,stageMode;
float lead(vec2 uv){
  vec2 sides=texture(contacts,uv).ba;
  return P.z>0.?sides.x:sides.y;
}
// Approximate the solder meniscus on a pad from the distance to the nearest metal lead.
float fillet(inout vec3 n){
  vec2 uv=P.xy/span+.5;
  float wet=lead(uv);
  vec2 slope=vec2(0.);
  vec2 d=vec2(1.,0.);
  for(int j=0;j<8;j++){
    float a=lead(uv+d*(.075/span));
    float b=lead(uv+d*(.18/span));
    slope+=d*(a+.42*b);
    wet=max(wet,max(a,b*.78));
    d=mat2(.707107,.707107,-.707107,.707107)*d;
  }
  n=normalize(n-vec3(slope*.36*populated,0.));
  return wet*populated;
}
float visibility(vec3 q){
  vec2 d=vec2(.72,0.)/vec2(textureSize(depthMap,0));
  return .4*texture(depthMap,q)+.15*(texture(depthMap,q+vec3(d,0))+
    texture(depthMap,q-vec3(d,0))+texture(depthMap,q+vec3(d.yx,0))+texture(depthMap,q-vec3(d.yx,0)));
}
vec3 illuminate(vec3 n,vec3 V,vec3 base,float rough,float metal,float coat,float lit){
  float nv=clamp(dot(n,V),0.,1.);
  float grazing=pow(1.-nv,5.);
  vec3 ray=reflect(-V,n);
  ray.z*=side;
  ray=normalize(ray+vec3(P.xy/span*.84,0));
  vec3 dome=irradiance(n*vec3(1,1,side),stageMode);
  vec3 direct=vec3(.91,.88,.84)*max(0.,dot(n,key))*lit;
  // A part can block both the key light and the diffuse light inside a connector.
  if(paint.w>=8.)dome*=.50+.50*lit;
  vec3 diffuse=base*(dome+direct)*(1.-metal);
  vec3 f0=mix(vec3(.009),base,metal);
  vec3 F=mix(f0,vec3(1.-.52*rough),grazing);
  vec3 broad=daylight(ray,rough,stageMode)*F;
  float Fc=coat*(1.+14.*grazing);
  vec3 clear=daylight(ray,.58*rough+.06,stageMode)*Fc;
  return (1.-Fc)*(diffuse*(1.-F)+broad*(.29+.71*lit))+clear*(.42+.58*lit);
}
`;

window.__createHR3D = function(cfg) {
  const canvas = cfg.canvas;
  const gl = canvas.getContext('webgl2', { antialias: false, alpha: false, preserveDrawingBuffer: true });
  if (!gl) return null;

  const hasHalfFloat = !!gl.getExtension('EXT_color_buffer_float');
  const maxTexSize = Math.min(2048, gl.getParameter(gl.MAX_TEXTURE_SIZE) || 1024);

  const VS_QUAD = `#version 300 es
precision highp float;
const vec2 POS[3] = vec2[3](vec2(-1.0, -1.0), vec2(3.0, -1.0), vec2(-1.0, 3.0));
out vec2 vUv;
void main() {
  vec2 p = POS[gl_VertexID];
  vUv = 0.5 * p + 0.5;
  gl_Position = vec4(p, 0.0, 1.0);
}`;

  const FS_DISPLAY = `#version 300 es
precision highp float;
uniform sampler2D uAccum;
uniform int uLinearAccum;
in vec2 vUv;
out vec4 fragColor;

${studioFilm}
void main() {
  vec3 col = texture(uAccum, vUv).rgb;
  if (uLinearAccum == 1) {
    col = aces(col + bloom(uAccum,vUv));
  }
  fragColor = vec4(col, 1.0);
}`;

  const FS_TRACE = `#version 300 es
precision highp float;

uniform sampler2D uPrev;
uniform sampler2D uMaskTex;
uniform sampler2D uTopTex;
uniform sampler2D uBotTex;
uniform highp sampler2DArray uStack;
uniform sampler2D uCompTex;

uniform vec2 uRes;
uniform vec2 uTexSize;
uniform vec2 uHalfXY;
uniform float uHalfH;
uniform float uGroundZ;
uniform vec3 uCamPos;
uniform vec3 uCamRight;
uniform vec3 uCamUp;
uniform vec3 uCamFwd;
uniform vec3 uTarget;
uniform float uFovTan;
uniform float uOrthoHalf;
uniform float uCurve;
uniform vec2 uOptics;
uniform float uMM;
uniform vec2 uShear;
uniform vec2 uLensShift;
uniform int uProjMode;
uniform int uSample;
uniform int uMaskPreset;
uniform int uStageMode;
uniform float uXray;
uniform float uExplode;
uniform float uFly;
uniform int uInnerCount;
uniform int uLinearAccum;

in vec2 vUv;
out vec4 fragColor;

const float PI = 3.14159265359;

uint hashU32(uint x) {
  x ^= x >> 16u;
  x *= 0x7feb352du;
  x ^= x >> 15u;
  x *= 0x846ca68bu;
  x ^= x >> 16u;
  return x;
}

float rand01(inout uint rng) {
  rng = hashU32(rng);
  return float(rng & 0x00ffffffu) / 16777216.0;
}

vec2 r2Seq(int n) {
  const float g = 1.32471795724;
  const float a1 = 1.0 / g;
  const float a2 = 1.0 / (g * g);
  return fract(vec2(0.5) + float(n + 1) * vec2(a1, a2));
}

vec2 worldToUv(vec2 p) {
  return (p + uHalfXY) / (2.0 * uHalfXY);
}

bool inUv(vec2 uv) {
  return uv.x >= 0.0 && uv.x <= 1.0 && uv.y >= 0.0 && uv.y <= 1.0;
}

// A slice contains copper at its upper face and the via spans down to the next face.
vec4 sampleMask(vec3 p) {
  vec2 uv = worldToUv(p.xy);
  if (!inUv(uv)) return vec4(0.0);
  float depth = (1.0 - p.z / uHalfH) * 0.5;
  float slab = clamp(floor(depth * float(uInnerCount + 1)), 0.0, float(uInnerCount));
  vec3 layer = texture(uStack, vec3(uv, slab)).rgb;
  float body = texture(uMaskTex, uv).r;
  return vec4(body * (1.0 - layer.b), layer.g, layer.b, slab);
}

vec3 sampleOuter(vec2 p, bool topFace) {
  vec2 uv = worldToUv(p);
  if (!inUv(uv)) return vec3(0.0);
  return topFace ? texture(uTopTex, uv).rgb : texture(uBotTex, uv).rgb;
}

float copperHeight(vec2 p, bool topFace) {
  vec3 c = sampleOuter(p, topFace);
  return clamp(max(c.r * 1.15, c.g), 0.0, 1.0);
}

vec3 reliefNormal(vec2 p, bool topFace) {
  vec2 stepW = (2.0 * uHalfXY) / max(uTexSize, vec2(64.0)) * 1.4;
  float hL = copperHeight(p - vec2(stepW.x, 0.0), topFace);
  float hR = copperHeight(p + vec2(stepW.x, 0.0), topFace);
  float hD = copperHeight(p - vec2(0.0, stepW.y), topFace);
  float hU = copperHeight(p + vec2(0.0, stepW.y), topFace);
  float s = clamp(.0175*uMM/stepW.x,.12,.54);
  vec3 n = normalize(vec3((hL - hR) * s, (hD - hU) * s, topFace ? 1.0 : -1.0));
  return n;
}

vec3 sideNormal(vec3 p) {
  vec2 stepW = (2.0 * uHalfXY) / max(uTexSize, vec2(64.0)) * 1.8;
  float mL = sampleMask(p - vec3(stepW.x, 0.0, 0.0)).r;
  float mR = sampleMask(p + vec3(stepW.x, 0.0, 0.0)).r;
  float mD = sampleMask(p - vec3(0.0, stepW.y, 0.0)).r;
  float mU = sampleMask(p + vec3(0.0, stepW.y, 0.0)).r;
  vec2 g = vec2(mL - mR, mD - mU);
  float len = length(g);
  if (len < 1e-4) return vec3(1.0, 0.0, 0.0);
  return vec3(g / len, 0.0);
}

bool intersectBox(vec3 ro, vec3 rd, vec3 bmin, vec3 bmax, out float t0, out float t1) {
  vec3 invD = 1.0 / mix(rd, vec3(1e-6), lessThan(abs(rd), vec3(1e-6)));
  vec3 a = (bmin - ro) * invD;
  vec3 b = (bmax - ro) * invD;
  vec3 tmin = min(a, b);
  vec3 tmax = max(a, b);
  t0 = max(max(tmin.x, tmin.y), tmin.z);
  t1 = min(min(tmax.x, tmax.y), tmax.z);
  return t1 >= max(t0, 0.0);
}
)HR_3D";

        s += R"HR_3D(
struct Hit {
  bool hit;
  float t;
  vec3 pos;
  vec3 n;
  int kind;     // 0=sky, 1=top, 2=bot, 3=fr4_side, 4=via_barrel, 5=ground, 6=component
  vec3 matVal;  // outer tex rgb or comp info
};

vec4 sampleComp(vec2 p) {
  vec2 uv = worldToUv(p);
  if (!inUv(uv)) return vec4(0.0);
  return texture(uCompTex, uv);
}

bool compBoundsAt(vec2 p, out float zLo, out float zHi, out float matKind) {
  vec4 c = sampleComp(p);
  if (c.r < 0.04 || uFly < 0.66) return false;
  float t0 = 0.66 + c.g * 0.135;
  float local = clamp((uFly - t0) / 0.065, 0.0, 1.0);
  if (local <= 0.0) return false;
  float ease = 1.0 - pow(1.0 - local, 3.0);
  float drop = 0.42 * (1.0 - ease);
  float h = c.r * 0.16;
  zLo = uHalfH + drop;
  zHi = zLo + h;
  matKind = c.b;
  return true;
}

Hit traceScene(vec3 ro, vec3 rd, bool allowGround) {
  Hit h;
  h.hit = false;
  h.t = 1e20;
  h.kind = 0;
  h.matVal = vec3(0.0);

  // During fly-through placement phase, ray-march procedural 3D component packages dropping onto pads.
  if (uFly >= 0.66) {
    vec3 cmin = vec3(-uHalfXY, uHalfH);
    vec3 cmax = vec3(uHalfXY, uHalfH + (uFly>=.86?.16:.60));
    float ct0, ct1;
    if (intersectBox(ro, rd, cmin, cmax, ct0, ct1)) {
      float cts = max(ct0, 0.0005);
      if (cts < ct1) {
        const int CSTEPS = 64;
        float cdt = (ct1 - cts) / float(CSTEPS);
        for (int ci = 0; ci <= CSTEPS; ci++) {
          float tc = cts + cdt * float(ci);
          vec3 pc = ro + rd * tc;
          float zLo, zHi, mk;
          if (compBoundsAt(pc.xy, zLo, zHi, mk) && pc.z >= zLo && pc.z <= zHi) {
            float lo=max(cts,tc-cdt),hi=tc;
            for(int j=0;j<5;j++){
              float mid=.5*(lo+hi);
              vec3 p=ro+rd*mid;
              float bottom,top,material;
              if(compBoundsAt(p.xy,bottom,top,material)&&p.z>=bottom&&p.z<=top) hi=mid;
              else lo=mid;
            }
            pc=ro+rd*hi;
            h.hit = true;
            h.t = hi;
            h.pos = pc;
            h.kind = 6;
            h.matVal = vec3(mk, 0.0, 0.0);
            vec2 d=2.*uHalfXY/uTexSize;
            vec2 g=vec2(sampleComp(pc.xy-vec2(d.x,0)).r-sampleComp(pc.xy+vec2(d.x,0)).r,
                        sampleComp(pc.xy-vec2(0,d.y)).r-sampleComp(pc.xy+vec2(0,d.y)).r);
            h.n=normalize(vec3(g,abs(pc.z-zHi)<cdt*.08?.72:.001));
            break;
          }
        }
      }
    }
  }

  vec3 bmin = vec3(-uHalfXY, -uHalfH);
  vec3 bmax = vec3(uHalfXY, uHalfH);
  float t0, t1;
  if (intersectBox(ro, rd, bmin, bmax, t0, t1)) {
    float ts = max(t0, 0.0005);
    if (ts < t1 && ts < h.t) {
      vec3 pe = ro + rd * ts;
      bool onTop = (pe.z >= uHalfH - 1.5e-4 && rd.z < 0.0);
      bool onBot = (pe.z <= -uHalfH + 1.5e-4 && rd.z > 0.0);
      if (onTop || onBot) {
        vec4 m = sampleMask(pe);
        if (m.r > 0.5) {
          h.hit = true;
          h.t = ts;
          h.pos = pe;
          h.kind = onTop ? 1 : 2;
          h.n = reliefNormal(pe.xy, onTop);
          h.matVal = sampleOuter(pe.xy, onTop);
        }
      }
      if (!h.hit || h.t > ts + 1e-4) {
        const int STEPS = 44;
        float dt = (min(t1, h.t) - ts) / float(STEPS);
        float prevT = ts;
        vec4 prevM = sampleMask(pe);
        bool prevIn = prevM.r > 0.5;
        if (!h.hit && prevIn) {
          h.hit = true;
          h.t = ts;
          h.pos = pe;
          h.kind = (prevM.g > 0.35) ? 4 : 3;
          h.n = sideNormal(pe);
        } else if (!h.hit) {
          for (int i = 1; i <= STEPS; i++) {
            float tc = ts + dt * float(i);
            vec3 pc = ro + rd * tc;
            vec4 mc = sampleMask(pc);
            if (mc.r > 0.5) {
              float lo = prevT;
              float hi = tc;
              for (int k = 0; k < 5; k++) {
                float mid = 0.5 * (lo + hi);
                vec3 pm = ro + rd * mid;
                if (sampleMask(pm).r > 0.5) hi = mid; else lo = mid;
              }
              h.hit = true;
              h.t = hi;
              h.pos = ro + rd * hi;
              vec4 mf = sampleMask(h.pos);
              // The end of a blind drill is a copper floor, perpendicular to the barrel.
              vec4 before = sampleMask(ro + rd * lo);
              bool cap = before.b > 0.5 && before.a != mf.a;
              h.kind = (cap || mf.g > 0.35) ? 4 : 3;
              h.n = cap ? vec3(0., 0., -sign(rd.z)) : sideNormal(h.pos);
              if (dot(h.n, rd) > 0.0) h.n = -h.n;
              break;
            }
            prevT = tc;
          }
        }
      }
    }
  }

  if (allowGround && rd.z < -0.04) {
    float tg = (uGroundZ - ro.z) / rd.z;
    if (tg > 0.0005 && tg < h.t) {
      vec3 pg = ro + rd * tg;
      if (length(pg.xy) < 12.0) {
        h.hit = true;
        h.t = tg;
        h.pos = pg;
        h.n = vec3(0.0, 0.0, 1.0);
        h.kind = 5;
      }
    }
  }
  return h;
}

float traceShadow(vec3 ro, vec3 rd, float maxT) {
  if(uFly>=.66 && rd.z>0. && ro.z>=uHalfH){
    float reach=min(maxT,(uHalfH+(uFly>=.86?.16:.60)-ro.z)/rd.z);
    for(int i=1;i<=16;i++){
      float f=float(i)/16.;
      vec3 p=ro+rd*(reach*f*f);
      float bottom,top,m;
      if(reach>0. && compBoundsAt(p.xy,bottom,top,m) && p.z>=bottom && p.z<top) return 0.;
    }
  }
  vec3 bmin = vec3(-uHalfXY, -uHalfH);
  vec3 bmax = vec3(uHalfXY, uHalfH);
  float t0, t1;
  if (!intersectBox(ro, rd, bmin, bmax, t0, t1)) return 1.0;
  float ts = max(t0, 0.0015);
  float te = min(t1, maxT);
  if (ts >= te) return 1.0;
  const int SSTEPS = 14;
  float dt = (te - ts) / float(SSTEPS);
  for (int i = 0; i <= SSTEPS; i++) {
    vec3 p = ro + rd * (ts + dt * float(i));
    if (sampleMask(p).r > 0.5) {
      return mix(0.0, 0.42, uXray);
    }
  }
  return 1.0;
}

vec3 studioBackdrop(vec2 uv) {
  vec2 g = (uv - vec2(0.32, 0.72)) * vec2(1.12, 1.0);
  float glow = exp(-1.7 * dot(g, g));
  vec2 c = (uv - 0.5) * vec2(1.12, 1.0);
  float vig = clamp(1.0 - 0.58 * dot(c, c), 0.48, 1.0);
  if (uFly >= 0.0 && uFly < 0.66) {
    float dvig = clamp(1.0 - 0.78 * dot(c, c), 0.25, 1.0);
    return mix(vec3(0.005, 0.008, 0.014), vec3(0.028, 0.042, 0.064), glow) * dvig;
  }
  if (uStageMode == 1) {
    return mix(vec3(0.64, 0.64, 0.615), vec3(0.88, 0.88, 0.855), glow) * mix(0.86, 1.0, vig);
  }
  if (uStageMode == 2) {
    float dvig = clamp(1.0 - 0.78 * dot(c, c), 0.25, 1.0);
    return mix(vec3(0.005, 0.008, 0.014), vec3(0.028, 0.042, 0.064), glow) * dvig;
  }
  return mix(vec3(0.115, 0.113, 0.108), vec3(0.235, 0.231, 0.222), glow) * vig;
}

${studioLight}

vec3 fresnelSchlick(float cosT, vec3 F0) {
  return F0 + (1.0 - F0) * pow(clamp(1.0 - cosT, 0.0, 1.0), 5.0);
}

float distGGX(float NdotH, float rough) {
  float a = rough * rough;
  float a2 = a * a;
  float d = (NdotH * NdotH) * (a2 - 1.0) + 1.0;
  return a2 / max(PI * d * d, 1e-6);
}

float geomSmith(float NdotV, float NdotL, float rough) {
  float r = rough + 1.0;
  float k = (r * r) / 8.0;
  float gv = NdotV / (NdotV * (1.0 - k) + k);
  float gl = NdotL / (NdotL * (1.0 - k) + k);
  return gv * gl;
}

vec3 evalBRDF(vec3 N, vec3 V, vec3 L, vec3 albedo, float metallic, float rough, float coat, float coatRough) {
  float NdotL = max(dot(N, L), 0.0);
  float NdotV = max(dot(N, V), 1e-4);
  if (NdotL <= 0.0) return vec3(0.0);
  vec3 H = normalize(V + L);
  float NdotH = max(dot(N, H), 0.0);
  float HdotV = max(dot(H, V), 0.0);

  vec3 F0 = mix(vec3(0.04), albedo, metallic);
  vec3 F = fresnelSchlick(HdotV, F0);
  float D = distGGX(NdotH, rough);
  float G = geomSmith(NdotV, NdotL, rough);
  vec3 spec = (D * G * F) / max(4.0 * NdotV * NdotL, 1e-4);
  vec3 kD = (vec3(1.0) - F) * (1.0 - metallic);
  vec3 diff = kD * albedo / PI;

  vec3 cc = vec3(0.0);
  if (coat > 0.01) {
    float Dc = distGGX(NdotH, coatRough);
    float Gc = geomSmith(NdotV, NdotL, coatRough);
    float Fc = 0.04 + 0.96 * pow(clamp(1.0 - HdotV, 0.0, 1.0), 5.0);
    cc = vec3(coat * Dc * Gc * Fc / max(4.0 * NdotV * NdotL, 1e-4));
  }
  return (diff + spec + cc) * NdotL;
}
)HR_3D";

        s += R"HR_3D(
void getPcbMaterial(Hit h, out vec3 albedo, out float metallic, out float rough, out float coat, out float coatRough, out vec3 emissive) {
  emissive = vec3(0.0);
  coat = 0.0;
  coatRough = 0.14;
  if (h.kind == 1 || h.kind == 2) {
    float gold = h.matVal.r;
    float trace = h.matVal.g;
    float hi = h.matVal.b;
    vec2 mm=h.pos.xy/uMM;
    float grain=fract(sin(dot(floor(mm*85.),vec2(12.9898,78.233)))*43758.5453)-.5;

    vec3 maskBase, maskCu;
    float mRough, mCoat, mCoatR;
    if (uMaskPreset == 1) {
      // Satin Matte Black
      maskBase = vec3(.006,.007,.009);
      maskCu = vec3(.022,.023,.025);
      mRough = 0.38; mCoat = 0.38; mCoatR = 0.24;
    } else if (uMaskPreset == 2) {
      // Royal Blue
      maskBase = vec3(0.014, 0.068, 0.26);
      maskCu = vec3(0.050, 0.195, 0.52);
      mRough = 0.28; mCoat = 0.78; mCoatR = 0.12;
    } else if (uMaskPreset == 3) {
      // Bare FR-4 + exposed bright copper
      float weave = 0.94 + 0.06 * sin(h.pos.x * 260.0) * sin(h.pos.y * 260.0);
      maskBase = vec3(0.32, 0.24, 0.10) * weave;
      maskCu = vec3(0.95, 0.54, 0.34);
      mRough = 0.46; mCoat = 0.20; mCoatR = 0.24;
    } else if (uMaskPreset == 4) {
      // Studio Red translucent solder mask
      maskBase = vec3(0.28, 0.015, 0.015);
      maskCu = vec3(0.54, 0.045, 0.032);
      mRough = 0.26; mCoat = 0.80; mCoatR = 0.12;
    } else {
      // Emerald Green (default)
      maskBase = vec3(0.015, 0.155, 0.066);
      maskCu = vec3(0.048, 0.33, 0.145);
      mRough = 0.28; mCoat = 0.80; mCoatR = 0.11;
    }

    if (gold > 0.35) {
      // Brushed ENIG Gold pads & gold fingers
      float brush=.95+.05*sin(mm.y*181.+mm.x*3.2+grain*1.5);
      albedo = vec3(.97,.65,.23) * brush;
      metallic = 0.94;
      rough = .25+.08*grain;
      coat = 0.0;
    } else if (trace > 0.35 && uMaskPreset == 3) {
      albedo = maskCu;
      metallic = 0.90;
      rough = 0.22;
      coat = 0.0;
    } else {
      float tMix = smoothstep(0.15, 0.65, trace);
      albedo = mix(maskBase, maskCu, tMix);
      metallic = 0.04;
      rough = mix(mRough,mRough*.88,tMix)+.068*grain;
      coat = mCoat;
      coatRough = mCoatR;
    }

    if (hi > 0.45) {
      emissive = vec3(0.22, 0.75, 1.0) * 1.15;
    }
  } else if (h.kind == 4) {
    // Plated copper via drill barrel
    albedo = vec3(0.95, 0.54, 0.32);
    metallic = 0.92;
    rough = 0.22;
  } else if (h.kind == 6) {
    bool isMetal=h.matVal.r>.70;
    bool ceramic=h.matVal.r>.30&&!isMetal;
    albedo=isMetal?vec3(.76,.79,.82):ceramic?vec3(.46,.235,.081):vec3(.012,.013,.016);
    metallic = isMetal ? 0.88 : 0.04;
    rough = isMetal ? 0.24 : 0.42;
    coat = isMetal ? 0.0 : 0.22;
    coatRough = 0.28;
  } else if (h.kind == 3) {
    // Layered FR-4 glass-epoxy edge plies across board thickness
    float zNorm = h.pos.z / max(uHalfH, 1e-4);
    float plies = 0.78 + 0.18 * sin(zNorm * 14.0) + 0.08 * sin(zNorm * 34.0 + 1.1);
    float weave = 0.94 + 0.06 * sin((h.pos.x + h.pos.y) * 280.0);
    float exposed=0.;
    for(int i=1;i<=uInnerCount;i++){
      float z=1.-2.*float(i)/float(uInnerCount+1);
      float copper=texture(uStack,vec3(worldToUv(h.pos.xy),float(i))).r;
      exposed=max(exposed,copper*(1.-smoothstep(.012,.036,abs(zNorm-z))));
    }
    albedo=mix(vec3(.39,.19,.057)*plies*weave,vec3(.95,.47,.21),exposed);
    metallic=mix(.02,.94,exposed);
    rough=mix(.52,.23,exposed);
    coat = 0.16;
    coatRough = 0.32;
  } else {
    // Seamless studio stage floor (Studio Gray / Lightbox White / Studio Dark)
    float rad = 1.-smoothstep(0.,4.8,length(h.pos.xy));
    if (uStageMode == 1 && !(uFly >= 0.0 && uFly < 0.66)) {
      albedo = mix(vec3(0.64, 0.64, 0.615), vec3(0.86, 0.86, 0.84), rad);
    } else if (uStageMode == 2 || (uFly >= 0.0 && uFly < 0.66)) {
      albedo = mix(vec3(0.010, 0.015, 0.024), vec3(0.032, 0.046, 0.068), rad);
    } else {
      albedo = mix(vec3(0.115, 0.113, 0.108), vec3(0.225, 0.222, 0.214), rad);
    }
    metallic = 0.02;
    rough = 0.52;
    coat = 0.04;
    coatRough = 0.40;
  }
}

vec3 sampleHemisphereCosine(vec3 N, vec2 u) {
  float phi = 2.0 * PI * u.x;
  float cosT = sqrt(1.0 - u.y);
  float sinT = sqrt(u.y);
  vec3 up = abs(N.z) < 0.999 ? vec3(0.0, 0.0, 1.0) : vec3(1.0, 0.0, 0.0);
  vec3 T = normalize(cross(up, N));
  vec3 B = cross(N, T);
  return normalize(T * (cos(phi) * sinT) + B * (sin(phi) * sinT) + N * cosT);
}

vec3 evalInnerXray(vec3 entryPos, vec3 rd) {
  if ((uXray <= 0.01 && uFly < 0.0) || abs(rd.z) < 1e-4) return vec3(0.0);
  vec3 acc = vec3(0.0);
  vec3 absorb = (uMaskPreset == 2) ? vec3(2.4, 1.3, 0.6) : vec3(1.9, 0.75, 1.45);
  for (int i = 1; i <= uInnerCount; i++) {
    float frac = float(i) / float(uInnerCount + 1);
    float zSlice = mix(uHalfH, -uHalfH, frac);
    float t = (zSlice - entryPos.z) / rd.z;
    if (t <= 0.0005) continue;
    vec3 p = entryPos + rd * t;
    vec2 uv = worldToUv(p.xy);
    if (!inUv(uv)) continue;
    vec3 layer = texture(uStack, vec3(uv, float(i))).rgb;
    float cov = layer.r * (1.0 - layer.b) * texture(uMaskTex, uv).r;
    if (cov > 0.2) {
      vec3 tint = (i % 3 == 1) ? vec3(0.96, 0.56, 0.28) : ((i % 3 == 2) ? vec3(0.35, 0.85, 0.95) : vec3(0.85, 0.55, 0.95));
      float depth = t / max(2.0 * uHalfH, 0.01);
      acc += tint * cov * exp(-absorb * depth * 0.75) * 0.95;
    }
  }
  // Opposite outer surface faintly visible through X-Ray FR-4
  float oppZ = (entryPos.z > 0.0) ? -uHalfH : uHalfH;
  float tOpp = (oppZ - entryPos.z) / rd.z;
  if (tOpp > 0.001) {
    vec3 pOpp = entryPos + rd * tOpp;
    vec3 opp = sampleOuter(pOpp.xy, oppZ > 0.0);
    float cov = max(opp.r, opp.g) * sampleMask(pOpp).r;
    if (cov > 0.25) {
      vec3 cOpp = (opp.r > 0.35) ? vec3(0.95, 0.76, 0.35) : vec3(0.35, 0.75, 0.48);
      acc += cOpp * cov * exp(-absorb * 1.1) * 0.45;
    }
  }
  return acc;
}

vec3 shadeHit(Hit h, vec3 V, inout uint rng) {
  vec3 albedo, emissive;
  float metallic, rough, coat, coatRough;
  getPcbMaterial(h, albedo, metallic, rough, coat, coatRough, emissive);

  vec3 N = h.n;
  if (dot(N, V) < 0.0) N = -N;
  vec3 col = emissive;

  // Two studio overhead area softboxes + subtle underside bounce softbox
  vec3 lPos[3];
  vec3 lRad[3];
  float lRadArea[3];
  lPos[0] = vec3(-1.35, 1.15, 2.25);  lRad[0] = vec3(1.0, 0.96, 0.90) * 3.6;  lRadArea[0] = 0.60;
  lPos[1] = vec3(1.55, -1.20, 1.85);  lRad[1] = vec3(0.76, 0.88, 1.0) * 2.4;  lRadArea[1] = 0.72;
  lPos[2] = vec3(0.45, 0.75, -2.10);  lRad[2] = vec3(0.84, 0.90, 1.0) * 1.6;  lRadArea[2] = 0.80;

  for (int li = 0; li < 3; li++) {
    vec2 diskU = vec2(rand01(rng), rand01(rng));
    float ang = 2.0 * PI * diskU.x;
    float rad = lRadArea[li] * sqrt(diskU.y);
    vec3 jitter = vec3(cos(ang) * rad, sin(ang) * rad, 0.0);
    vec3 toL = (lPos[li] + jitter) - h.pos;
    float dist = length(toL);
    vec3 L = toL / max(dist, 1e-4);
    float NdotL = dot(N, L);
    if (NdotL > 0.0) {
      float vis = traceShadow(h.pos + N * 0.002, L, dist);
      if (vis > 0.001) {
        float atten = 1.0 / (1.0 + 0.12 * dist * dist);
        col += evalBRDF(N, V, L, albedo, metallic, rough, coat, coatRough) * lRad[li] * (vis * atten);
      }
    }
  }

  // Ray-traced ambient occlusion (RTAO) hemisphere sample
  vec3 aoDir = sampleHemisphereCosine(N, vec2(rand01(rng), rand01(rng)));
  float aoVis = traceShadow(h.pos + N * 0.002, aoDir, 0.45);
  if (h.kind != 5 && aoDir.z < -0.05) {
    float tg = (uGroundZ - h.pos.z) / aoDir.z;
    if (tg > 0.0 && tg < 0.35) aoVis *= 0.65;
  }
  vec3 ambEnv = irradiance(N,float(uStageMode)) * mix(0.24, 1.0, aoVis);
  col += albedo * (1.0 - metallic) * ambEnv * 0.44;

  // 1-bounce ray-traced specular reflection
  vec3 R = reflect(-V, N);
  vec3 rPerturb = sampleHemisphereCosine(R, vec2(rand01(rng), rand01(rng)));
  vec3 reflDir = normalize(mix(R, rPerturb, rough * rough * 0.65));
  if (dot(reflDir, N) < 0.02) reflDir = R;

  vec3 reflRad = daylight(reflDir,rough,float(uStageMode));
  Hit rh = traceScene(h.pos + N * 0.0025, reflDir, true);
  if (rh.hit) {
    vec3 rAlb, rEm;
    float rMet, rRgh, rCoat, rCR;
    getPcbMaterial(rh, rAlb, rMet, rRgh, rCoat, rCR, rEm);
    reflRad = rEm + rAlb * irradiance(rh.n,float(uStageMode)) * (rMet > 0.5 ? 1.15 : 0.65);
  }
  vec3 F0 = mix(vec3(0.04), albedo, metallic);
  vec3 Frefl = fresnelSchlick(max(dot(N, V), 0.0), F0);
  col += reflRad * (Frefl * mix(1.0, 0.35, rough) + coat*fresnelSchlick(max(dot(N,V),0.),vec3(.033))*(1.-coatRough));

  // Translucent X-Ray FR-4 showing inner copper layers in true 3D depth (and bottom-up fly-through reveal)
  float effXray = uXray;
  if (uFly >= 0.0 && uFly < 0.66 && (h.kind == 1 || h.kind == 2)) {
    float maskSettle = smoothstep(0.56, 0.66, uFly);
    effXray = max(effXray, 0.84 * (1.0 - maskSettle));
    float sweepCoord = (worldToUv(h.pos.xy).x * 0.72 + worldToUv(h.pos.xy).y * 0.28);
    // Layer buildup bottom-to-top: B.Cu (0.12..0.28) -> Inner (0.24..0.44) -> F.Cu (0.38..0.54)
    float botProg = smoothstep(0.12, 0.28, uFly);
    float topProg = smoothstep(0.38, 0.54, uFly);
    vec3 glassCol = vec3(0.018, 0.022, 0.029) + daylight(reflect(-V,N),.22,2.) * 0.14;
    vec3 layerCol = vec3(0.0);
    // Bottom copper visible through translucent substrate
    vec3 botC = sampleOuter(h.pos.xy, false);
    if (botProg > 0.01 && sweepCoord <= mix(-0.1, 1.25, botProg) && max(botC.r, botC.g) > 0.25) {
      layerCol += vec3(0.95, 0.55, 0.24) * max(botC.r, botC.g) * 0.72;
    }
    // Inner copper layers
    float inProg = smoothstep(0.24, 0.44, uFly);
    if (inProg > 0.01 && uInnerCount > 0 && sweepCoord <= mix(-0.1, 1.25, inProg)) {
      layerCol += evalInnerXray(h.pos, -V) * 1.15;
    }
    // Top copper & pads gleaming bright metallic copper
    if (topProg > 0.01 && sweepCoord <= mix(-0.1, 1.25, topProg) && max(h.matVal.r, h.matVal.g) > 0.25) {
      layerCol += vec3(1.0, 0.70, 0.34) * max(h.matVal.r, h.matVal.g) * 1.15;
    }
    col = mix(glassCol + layerCol, col, maskSettle);
  } else if ((h.kind == 1 || h.kind == 2) && effXray > 0.01 && h.matVal.r < 0.35) {
    vec3 innerCol = evalInnerXray(h.pos, -V);
    float maskAlpha = (h.matVal.g > 0.35) ? (effXray * 0.45) : effXray;
    col = mix(col, col * 0.35 + innerCol, clamp(maskAlpha, 0.0, 0.88));
  }
  return col;
}

${studioFilm}
)HR_3D";
        s += R"HR_3D(
float explodedLayerZ(int i, int totalLayers) {
  float denom = max(1.0, float(totalLayers - 1));
  float assembled = mix(uHalfH, -uHalfH, float(i) / denom);
  float gap = uExplode * (0.64 / denom);
  float centerIdx = 0.5 * float(totalLayers - 1);
  return assembled + (centerIdx - float(i)) * gap;
}

vec3 explodedLayerTint(int i, int totalLayers) {
  if (i == 0) return vec3(0.91, 0.32, 0.29);
  if (i == totalLayers - 1) return vec3(0.26, 0.60, 0.96);
  int m = (i - 1) % 6;
  if (m == 0) return vec3(0.25, 0.81, 0.53);
  if (m == 1) return vec3(0.94, 0.72, 0.22);
  if (m == 2) return vec3(0.71, 0.46, 0.95);
  if (m == 3) return vec3(0.22, 0.81, 0.84);
  if (m == 4) return vec3(0.96, 0.52, 0.28);
  return vec3(0.93, 0.40, 0.68);
}

vec3 traceExplodedStack(vec3 ro, vec3 rd, vec3 bg) {
  int totalLayers = clamp(uInnerCount + 2, 2, 16);
  vec3 acc = vec3(0.0);
  float trans = 1.0;
  bool topFirst = (rd.z <= 0.0);
  int startIdx = topFirst ? 0 : (totalLayers - 1);
  int stepIdx = topFirst ? 1 : -1;

  for (int step = 0; step < 16; step++) {
    if (step >= totalLayers || trans < 0.02) break;
    int li = startIdx + step * stepIdx;
    float zPlane = explodedLayerZ(li, totalLayers);
    if (abs(rd.z) > 1e-4) {
      float t = (zPlane - ro.z) / rd.z;
      if (t > 0.001) {
        vec3 p = ro + rd * t;
        vec2 uv = worldToUv(p.xy);
        if (inUv(uv)) {
          float body = texture(uMaskTex, uv).r;
          if (body > 0.45) {
            vec3 tint = explodedLayerTint(li, totalLayers);
            float cu = 0.0;
            float pad = 0.0;
            if (li == 0) {
              vec3 c = texture(uTopTex, uv).rgb;
              pad = c.r;
              cu = max(c.r, c.g);
            } else if (li == totalLayers - 1) {
              vec3 c = texture(uBotTex, uv).rgb;
              pad = c.r;
              cu = max(c.r, c.g);
            } else {
              vec3 sl = texture(uStack, vec3(uv, float(li))).rgb;
              cu = sl.r * (1.0 - sl.b);
            }
            float edge = step(0.45, body) * (1.0 - smoothstep(0.0, 0.03, min(min(uv.x, 1.0 - uv.x), min(uv.y, 1.0 - uv.y))));
            vec3 planeCol = mix(tint * 0.48, tint * 1.15, cu);
            planeCol = mix(planeCol, vec3(0.96, 0.80, 0.42), pad * 0.85);
            planeCol += tint * edge * 0.45;
            float alpha = clamp(0.18 + 0.62 * cu + 0.22 * pad + 0.25 * edge, 0.16, 0.90);
            acc += trans * planeCol * alpha;
            trans *= (1.0 - alpha);
          }
        }
      }
    }
    // March spanning via barrels across the Z-gap between adjacent layers.
    int nextLi = li + stepIdx;
    if (step + 1 < totalLayers && trans > 0.02) {
      int slabIdx = min(li, nextLi);
      float zA = explodedLayerZ(li, totalLayers);
      float zB = explodedLayerZ(nextLi, totalLayers);
      float zLo = min(zA, zB);
      float zHi = max(zA, zB);
      float t0, t1;
      if (intersectBox(ro, rd, vec3(-uHalfXY, zLo), vec3(uHalfXY, zHi), t0, t1)) {
        float ts = max(t0, 0.001);
        if (ts < t1) {
          const int GSTEPS = 12;
          float dt = (t1 - ts) / float(GSTEPS);
          for (int g = 0; g < GSTEPS; g++) {
            vec3 pg = ro + rd * (ts + (float(g) + 0.5) * dt);
            vec2 guv = worldToUv(pg.xy);
            if (!inUv(guv)) continue;
            vec3 sl = texture(uStack, vec3(guv, float(slabIdx))).rgb;
            if (sl.g > 0.35 || sl.b > 0.5) {
              vec3 barrelCol = vec3(0.95, 0.78, 0.40);
              float ba = 0.78;
              acc += trans * barrelCol * ba;
              trans *= (1.0 - ba);
              break;
            }
          }
        }
      }
    }
  }
  return acc + trans * bg;
}

void main() {
  uvec2 px = uvec2(gl_FragCoord.xy);
  uint rng = hashU32(px.x + 1973u * px.y + 9277u * uint(uSample + 1) + 26699u);

  vec2 jitter = (uSample == 0) ? vec2(0.0) : (r2Seq(uSample) - 0.5);
  vec2 uv = (gl_FragCoord.xy + jitter) / uRes;
  vec2 ndc = uv * 2.0 - 1.0;
  float aspect = uRes.x / max(uRes.y, 1.0);

  vec3 ro = uCamPos;
  vec3 rd = uCamFwd;
  bool traceActive = true;
  bool divider = false;
  vec2 bgUv = uv;

  if (uProjMode == 4 || uProjMode == 5) {
    vec2 distMid = abs(uv - 0.5) * uRes;
    if (min(distMid.x, distMid.y) < 1.0) divider = true;
    bool rightHalf = uv.x >= 0.5;
    bool topHalf = uv.y >= 0.5;
    vec2 luv = fract(uv * 2.0);
    bgUv = luv;
    vec2 lndc = luv * 2.0 - 1.0;
    vec3 pr, pu, pf;
    if (uProjMode == 4) {
      // ISO First-angle: Top-L=Right, Top-R=Front, Bot-R=Plan
      if (!rightHalf && topHalf)      { pr = vec3(0.0, 1.0, 0.0); pu = vec3(0.0, 0.0, 1.0); pf = vec3(-1.0, 0.0, 0.0); }
      else if (rightHalf && topHalf)  { pr = vec3(1.0, 0.0, 0.0); pu = vec3(0.0, 0.0, 1.0); pf = vec3(0.0, 1.0, 0.0); }
      else if (rightHalf && !topHalf) { pr = vec3(1.0, 0.0, 0.0); pu = vec3(0.0, 1.0, 0.0); pf = vec3(0.0, 0.0, -1.0); }
      else { traceActive = false; }
    } else {
      // ASME Third-angle: Top-L=Plan, Bot-L=Front, Bot-R=Right
      if (!rightHalf && topHalf)      { pr = vec3(1.0, 0.0, 0.0); pu = vec3(0.0, 1.0, 0.0); pf = vec3(0.0, 0.0, -1.0); }
      else if (!rightHalf && !topHalf){ pr = vec3(1.0, 0.0, 0.0); pu = vec3(0.0, 0.0, 1.0); pf = vec3(0.0, 1.0, 0.0); }
      else if (rightHalf && !topHalf) { pr = vec3(0.0, 1.0, 0.0); pu = vec3(0.0, 0.0, 1.0); pf = vec3(-1.0, 0.0, 0.0); }
      else { traceActive = false; }
    }
    if (traceActive) {
      ro = uTarget - pf * 5.0 + lndc.x * aspect * uOrthoHalf * pr + lndc.y * uOrthoHalf * pu;
      rd = pf;
    }
  } else if (uProjMode == 1) {
    // Orthographic parallel rays
    ro = uTarget - uCamFwd * 5.0 + ndc.x * aspect * uOrthoHalf * uCamRight + ndc.y * uOrthoHalf * uCamUp;
    rd = uCamFwd;
  } else if (uProjMode == 2) {
    // Oblique parallel shear rays (Cabinet, Cavalier, Military)
    vec3 p0 = uTarget + ndc.x * aspect * uOrthoHalf * uCamRight + ndc.y * uOrthoHalf * uCamUp;
    rd = normalize(uCamFwd - uShear.x * uCamRight - uShear.y * uCamUp);
    ro = p0 - rd * 5.0;
  } else if (uProjMode == 3) {
    // True spherical equidistant curvilinear fisheye ray
    vec2 q = ndc * vec2(aspect, 1.0);
    float r = length(q);
    float maxR = length(vec2(aspect, 1.0));
    float theta = (r / maxR) * uCurve;
    vec2 d2 = (r > 1e-5) ? (q / r) : vec2(1.0, 0.0);
    rd = normalize(cos(theta) * uCamFwd + sin(theta) * (d2.x * uCamRight + d2.y * uCamUp));
    ro = uCamPos;
  } else {
    // Perspective (1-point, 2-point with architectural lensShift, 3-point hero)
    vec2 s = ndc - uLensShift;
    rd = normalize(uCamFwd + s.x * aspect * uFovTan * uCamRight + s.y * uFovTan * uCamUp);
    if(uOptics.y>0.){
      vec2 lens=r2Seq(uSample+11);
      float a=2.*PI*lens.x;
      vec3 focus=ro+rd*(uOptics.x/dot(rd,uCamFwd));
      ro+=.5*uOptics.y*sqrt(lens.y)*(cos(a)*uCamRight+sin(a)*uCamUp);
      rd=normalize(focus-ro);
    }
  }

  vec3 col = studioBackdrop(bgUv);
  if (traceActive) {
    if (uExplode > 0.001) {
      col = traceExplodedStack(ro, rd, col);
    } else {
      Hit h = traceScene(ro, rd, true);
      if (h.hit) col = shadeHit(h, -rd, rng);
    }
  }
  if (divider) col = mix(col, vec3(0.08, 0.11, 0.16), 0.8);
  if (uLinearAccum == 0) {
    col = aces(col);
  }

  if (uSample == 0) {
    fragColor = vec4(col, 1.0);
  } else {
    vec3 prev = texture(uPrev, vUv).rgb;
    float w = 1.0 / float(uSample + 1);
    fragColor = vec4(mix(prev, col, w), 1.0);
  }
}`;
)HR_3D";

        s += R"HR_3D(
  function compileShader(type, src) {
    const sh = gl.createShader(type);
    gl.shaderSource(sh, src);
    gl.compileShader(sh);
    if (!gl.getShaderParameter(sh, gl.COMPILE_STATUS)) {
      console.error('HyperRoute 3D shader error:', gl.getShaderInfoLog(sh));
      gl.deleteShader(sh);
      return null;
    }
    return sh;
  }

  function linkProg(vsSrc, fsSrc) {
    const vs = compileShader(gl.VERTEX_SHADER, vsSrc);
    const fs = compileShader(gl.FRAGMENT_SHADER, fsSrc);
    if (!vs || !fs) return null;
    const p = gl.createProgram();
    gl.attachShader(p, vs);
    gl.attachShader(p, fs);
    gl.linkProgram(p);
    gl.deleteShader(vs);
    gl.deleteShader(fs);
    if (!gl.getProgramParameter(p, gl.LINK_STATUS)) {
      console.error('HyperRoute 3D link error:', gl.getProgramInfoLog(p));
      gl.deleteProgram(p);
      return null;
    }
    return p;
  }

  const traceProg = linkProg(VS_QUAD, FS_TRACE);
  const dispProg = linkProg(VS_QUAD, FS_DISPLAY);
  if (!traceProg || !dispProg) return null;
  const vao = gl.createVertexArray();

  function makeDataTex() {
    const t = gl.createTexture();
    gl.bindTexture(gl.TEXTURE_2D, t);
    gl.texParameteri(gl.TEXTURE_2D, gl.TEXTURE_MIN_FILTER, gl.LINEAR);
    gl.texParameteri(gl.TEXTURE_2D, gl.TEXTURE_MAG_FILTER, gl.LINEAR);
    gl.texParameteri(gl.TEXTURE_2D, gl.TEXTURE_WRAP_S, gl.CLAMP_TO_EDGE);
    gl.texParameteri(gl.TEXTURE_2D, gl.TEXTURE_WRAP_T, gl.CLAMP_TO_EDGE);
    gl.texImage2D(gl.TEXTURE_2D, 0, gl.RGBA, 1, 1, 0, gl.RGBA, gl.UNSIGNED_BYTE, new Uint8Array([0, 0, 0, 255]));
    return t;
  }

  const maskTex = makeDataTex();
  const topTex = makeDataTex();
  const botTex = makeDataTex();
  const stackTex = gl.createTexture();
  gl.bindTexture(gl.TEXTURE_2D_ARRAY, stackTex);
  gl.texParameteri(gl.TEXTURE_2D_ARRAY, gl.TEXTURE_MIN_FILTER, gl.LINEAR);
  gl.texParameteri(gl.TEXTURE_2D_ARRAY, gl.TEXTURE_MAG_FILTER, gl.LINEAR);
  gl.texParameteri(gl.TEXTURE_2D_ARRAY, gl.TEXTURE_WRAP_S, gl.CLAMP_TO_EDGE);
  gl.texParameteri(gl.TEXTURE_2D_ARRAY, gl.TEXTURE_WRAP_T, gl.CLAMP_TO_EDGE);
  gl.texImage3D(gl.TEXTURE_2D_ARRAY, 0, gl.RGBA8, 1, 1, 1, 0, gl.RGBA, gl.UNSIGNED_BYTE, null);
  const compTex = makeDataTex();

  let accumTex = [null, null];
  let accumFbo = [null, null];
  let accumW = 0, accumH = 0;
  let ping = 0;

  function ensureAccum(w, h) {
    if (w === accumW && h === accumH && accumFbo[0]) return;
    accumW = Math.max(1, w);
    accumH = Math.max(1, h);
    const intFmt = hasHalfFloat ? gl.RGBA16F : gl.RGBA8;
    const texType = hasHalfFloat ? gl.HALF_FLOAT : gl.UNSIGNED_BYTE;
    for (let i = 0; i < 2; i++) {
      if (accumTex[i]) gl.deleteTexture(accumTex[i]);
      if (accumFbo[i]) gl.deleteFramebuffer(accumFbo[i]);
      const t = gl.createTexture();
      gl.bindTexture(gl.TEXTURE_2D, t);
      gl.texParameteri(gl.TEXTURE_2D, gl.TEXTURE_MIN_FILTER, gl.NEAREST);
      gl.texParameteri(gl.TEXTURE_2D, gl.TEXTURE_MAG_FILTER, gl.NEAREST);
      gl.texParameteri(gl.TEXTURE_2D, gl.TEXTURE_WRAP_S, gl.CLAMP_TO_EDGE);
      gl.texParameteri(gl.TEXTURE_2D, gl.TEXTURE_WRAP_T, gl.CLAMP_TO_EDGE);
      gl.texImage2D(gl.TEXTURE_2D, 0, intFmt, accumW, accumH, 0, gl.RGBA, texType, null);
      const fb = gl.createFramebuffer();
      gl.bindFramebuffer(gl.FRAMEBUFFER, fb);
      gl.framebufferTexture2D(gl.FRAMEBUFFER, gl.COLOR_ATTACHMENT0, gl.TEXTURE_2D, t, 0);
      accumTex[i] = t;
      accumFbo[i] = fb;
    }
    gl.bindFramebuffer(gl.FRAMEBUFFER, null);
    sampleIdx = 0;
  }

  const offCanvas = document.createElement('canvas');
  const offCtx = offCanvas.getContext('2d');

  let texW = 512, texH = 512;
  let halfXY = [1.0, 1.0];
  let halfH = 0.022, mmScale=.02;
  const optics=studioLens(document.getElementById('bar3d'),resetAccum);
  let innerCount = 0;
  let active = false;
  let rafId = 0;
  let sampleIdx = 0;
  const MAX_SPP = 64;
  let maskPreset = 0;
  let stageMode = 0;
  let xray = 0.0;
  let explodeVal = 0.0;
  let turntablePlaying = false;
  let explodeCycle = false;
  let turntableRpm = 6.0;
  let showLayerLabels = true;
  let userReducedMotion = !!reducedMotion.matches;
  let explodeAnimRaf = 0;
  let explodeAnimLast = 0;
  let explodeCycleTime = 0;
  let layerMeta = [];
  const overlayCanvas = cfg.overlay || null;
  const overlayCtx = overlayCanvas ? overlayCanvas.getContext('2d') : null;
  let lastSyncKey = '';
  let recording = null;
  let flyPlay = null;
  let flyProgress = -1.0;

  const cam = {
    yaw: -0.58, pitch: 0.78, dist: 2.55, tx: 0.0, ty: 0.0,
    proj: '3-point', projMode: 0, orthoHalf: 1.25, fovTan: 0.44,
    curve: 0.0, shear: [0.0, 0.0], lensShift: [0.0, 0.0], lift: 0.0
  };

  function resetAccum() {
    sampleIdx = 0;
    if (active && !rafId && !recording) scheduleFrame();
  }

  function uploadCanvas(tex) {
    gl.bindTexture(gl.TEXTURE_2D, tex);
    gl.pixelStorei(gl.UNPACK_FLIP_Y_WEBGL, true);
    gl.texImage2D(gl.TEXTURE_2D, 0, gl.RGBA, gl.RGBA, gl.UNSIGNED_BYTE, offCanvas);
  }

  function drawShapeToOff(ctx2, sh, mapX, mapY, scale, color) {
    if (sh.k === 'poly' && sh.pts && sh.pts.length >= 3) {
      ctx2.beginPath();
      for (let i = 0; i < sh.pts.length; i++) {
        const px = mapX(sh.pts[i][0]), py = mapY(sh.pts[i][1]);
        if (i === 0) ctx2.moveTo(px, py); else ctx2.lineTo(px, py);
      }
      ctx2.closePath();
      if (sh.holes && sh.holes.length) {
        for (const hole of sh.holes) {
          if (hole.length < 3) continue;
          for (let i = 0; i < hole.length; i++) {
            const px = mapX(hole[i][0]), py = mapY(hole[i][1]);
            if (i === 0) ctx2.moveTo(px, py); else ctx2.lineTo(px, py);
          }
          ctx2.closePath();
        }
      }
      ctx2.fillStyle = color;
      ctx2.fill('evenodd');
    } else if (sh.k === 'capsule') {
      ctx2.lineCap = 'round';
      ctx2.beginPath();
      ctx2.moveTo(mapX(sh.x0), mapY(sh.y0));
      ctx2.lineTo(mapX(sh.x1), mapY(sh.y1));
      ctx2.strokeStyle = color;
      ctx2.lineWidth = Math.max(1.5, 2.0 * sh.r * scale);
      ctx2.stroke();
    } else if (sh.k === 'circle') {
      ctx2.beginPath();
      ctx2.arc(mapX(sh.x), mapY(sh.y), Math.max(1.2, sh.r * scale), 0, Math.PI * 2);
      ctx2.fillStyle = color;
      ctx2.fill();
    }
  }
)HR_3D";

        s += R"HR_3D(
  function buildTextures(state, ui) {
    if (!state || !state.board) return;
    const b = state.board.bbox;
    const bw = Math.max(1000, b[2] - b[0]);
    const bh = Math.max(1000, b[3] - b[1]);
    const pad = Math.max(600, 0.025 * Math.max(bw, bh));
    const ux0 = b[0] - pad, uy0 = b[1] - pad;
    const tw = bw + 2.0 * pad, th = bh + 2.0 * pad;
    const longest = Math.max(tw, th);
    const nLayers = Math.max(2, state.layers.length);
    layerMeta = state.layers.map((l, idx) => ({
      index: idx,
      name: l.name || (idx === 0 ? 'F.Cu' : idx === nLayers - 1 ? 'B.Cu' : ('In' + idx + '.Cu')),
      label: l.label || (idx === 0 ? 'Front Copper' : idx === nLayers - 1 ? 'Back Copper' : ('Inner ' + idx))
    }));
    // Keep the stack texture near or below 64 MiB on boards with many layers.
    const scale = Math.min(maxTexSize / longest, Math.sqrt(16777216 / ((nLayers - 1) * tw * th)));
    texW = Math.max(64, Math.min(maxTexSize, Math.round(tw * scale)));
    texH = Math.max(64, Math.min(maxTexSize, Math.round(th * scale)));
    offCanvas.width = texW;
    offCanvas.height = texH;

    const wScale = 2.0 / longest;
    mmScale=1000*wScale;
    halfXY = [0.5 * tw * wScale, 0.5 * th * wScale];
    // Physical 1.6 mm (1600 um) PCB thickness scaled proportionally (clamped for crisp sidewall visibility)
    halfH = Math.max(0.015, Math.min(0.085, 0.5 * 1600.0 * wScale));

    const sx = texW / tw;
    const sy = texH / th;
    const pxScale = 0.5 * (sx + sy);
    const mapX = x => (x - ux0) * sx;
    const mapY = y => texH - (y - uy0) * sy;

    const topIdx = 0;
    const botIdx = state.layers.length > 1 ? nLayers - 1 : -1;
    innerCount = nLayers - 2;

    // 1. Substrate and physical through holes.
    offCtx.globalCompositeOperation = 'source-over';
    offCtx.fillStyle = '#000000';
    offCtx.fillRect(0, 0, texW, texH);
    offCtx.beginPath();
    if (!state.board.outline.some(poly => poly.length >= 3)) {
      offCtx.rect(mapX(b[0]), mapY(b[3]), (b[2] - b[0]) * sx, (b[3] - b[1]) * sy);
    }
    for (const poly of state.board.outline) {
      if (poly.length < 3) continue;
      for (let i = 0; i < poly.length; i++) {
        const px = mapX(poly[i][0]), py = mapY(poly[i][1]);
        if (i === 0) offCtx.moveTo(px, py); else offCtx.lineTo(px, py);
      }
      offCtx.closePath();
    }
    offCtx.fillStyle = '#ff0000';
    offCtx.fill('evenodd');

    if (state.board.cutouts) {
      for (const c of state.board.cutouts) drawShapeToOff(offCtx, c, mapX, mapY, pxScale, '#000000');
    }
    if (state.board.holes) {
      for (const hole of state.board.holes) drawShapeToOff(offCtx, hole, mapX, mapY, pxScale, '#000000');
    }
    uploadCanvas(maskTex);

    const span = v => {
      const a = v[4] >= 0 ? v[4] : 0, b = v[5] >= 0 ? v[5] : nLayers - 1;
      return [Math.min(a, b), Math.max(a, b)];
    };
    function drawPlanes(layer, inner) {
      if (!ui.showPlanes) return;
      for (const {net, shape} of state.allPlanes) {
        if (shape.l >= 0 && shape.l !== layer) continue;
        const color = inner ? '#ff0000' : (ui.hi && ui.hi.has(net) ? '#00ffff' : '#00ff00');
        drawShapeToOff(offCtx, shape, mapX, mapY, pxScale, color);
      }
    }

    // Helper: rasterize one outer copper face (R=ENIG gold pads, G=copper traces+vias, B=highlight)
    function renderOuterFace(layerIdx, dstTex) {
      offCtx.globalCompositeOperation = 'source-over';
      offCtx.fillStyle = '#000000';
      offCtx.fillRect(0, 0, texW, texH);
      if (layerIdx < 0 || ui.layerVis[layerIdx] === false) {
        uploadCanvas(dstTex);
        return;
      }
      offCtx.globalCompositeOperation = 'lighter';

      drawPlanes(layerIdx, false);
      // Copper traces on this outer layer -> G (and B if highlighted)
      offCtx.lineCap = 'round';
      for (const seg of state.segments) {
        const [net, layer, width, x0, y0, x1, y1] = seg;
        if (layer !== layerIdx) continue;
        const isHi = !!(ui.hi && ui.hi.has(net));
        offCtx.beginPath();
        offCtx.moveTo(mapX(x0), mapY(y0));
        offCtx.lineTo(mapX(x1), mapY(y1));
        offCtx.strokeStyle = isHi ? '#00ffff' : '#00ff00';
        offCtx.lineWidth = Math.max(1.5, width * pxScale);
        offCtx.stroke();
      }

      // Via annular rings intersecting this outer layer -> G (and B if highlighted)
      if (ui.showVias && state.vias) {
        for (const v of state.vias) {
          const [net, vx, vy, dia] = v;
          const [lo, hi] = span(v);
          if (layerIdx < lo || layerIdx > hi) continue;
          const isHi = !!(ui.hi && ui.hi.has(net));
          offCtx.beginPath();
          offCtx.arc(mapX(vx), mapY(vy), Math.max(1.5, 0.5 * dia * pxScale), 0, Math.PI * 2);
          offCtx.fillStyle = isHi ? '#00ffff' : '#00ff00';
          offCtx.fill();
        }
      }

      // Exact ENIG gold pad copper shapes on this outer layer -> R (and B if highlighted)
      if (ui.showPads && state.pads) {
        for (const p of state.pads) {
          const isHi = !!((ui.hi && ui.hi.has(p.net)) || (ui.selRefs && p.ref && ui.selRefs.has(p.ref)));
          const col = isHi ? '#ff00ff' : '#ff0000';
          if (p.shapes && p.shapes.length) {
            for (const sh of p.shapes) {
              if (sh.l >= 0 && sh.l !== layerIdx) continue;
              drawShapeToOff(offCtx, sh, mapX, mapY, pxScale, col);
            }
          } else if (!p.layers.length || p.layers.includes(layerIdx)) {
            offCtx.beginPath();
            offCtx.arc(mapX(p.x), mapY(p.y), Math.max(1.5, p.r * pxScale), 0, Math.PI * 2);
            offCtx.fillStyle = col;
            offCtx.fill();
          }
        }
      }
      uploadCanvas(dstTex);
    }

    renderOuterFace(topIdx, topTex);
    renderOuterFace(botIdx, botTex);

    // 4. One texture slice per dielectric interval. R = inner copper, G = barrel, B = bore.
    const traces = Array.from({length: nLayers}, () => []);
    for (const seg of state.segments) {
      if (seg[1] > 0 && seg[1] < nLayers - 1) traces[seg[1]].push(seg);
    }
    gl.bindTexture(gl.TEXTURE_2D_ARRAY, stackTex);
    gl.texImage3D(gl.TEXTURE_2D_ARRAY, 0, gl.RGBA8, texW, texH, nLayers - 1, 0, gl.RGBA, gl.UNSIGNED_BYTE, null);
    for (let layer = 0; layer < nLayers - 1; ++layer) {
      offCtx.globalCompositeOperation = 'source-over';
      offCtx.fillStyle = '#000000';
      offCtx.fillRect(0, 0, texW, texH);
      offCtx.globalCompositeOperation = 'lighter';
      const visible = layer > 0 && ui.layerVis[layer] !== false;
      if (visible) {
        drawPlanes(layer, true);
        offCtx.lineCap = 'round';
        for (const [, , width, x0, y0, x1, y1] of traces[layer]) {
          offCtx.beginPath();
          offCtx.moveTo(mapX(x0), mapY(y0));
          offCtx.lineTo(mapX(x1), mapY(y1));
          offCtx.strokeStyle = '#ff0000';
          offCtx.lineWidth = Math.max(1.5, width * pxScale);
          offCtx.stroke();
        }
        if (ui.showPads) {
          for (const pad of state.pads) {
            for (const sh of pad.shapes) {
              if (sh.l < 0 || sh.l === layer) drawShapeToOff(offCtx, sh, mapX, mapY, pxScale, '#ff0000');
            }
          }
        }
      }
      if (ui.showVias) {
        for (const v of state.vias) {
          const [lo, hi] = span(v);
          if (layer < lo || layer > hi) continue;
          const [, vx, vy, dia] = v;
          const disk = (ratio, color) => {
            offCtx.beginPath();
            offCtx.arc(mapX(vx), mapY(vy), Math.max(1, ratio * dia * pxScale), 0, Math.PI * 2);
            offCtx.fillStyle = color;
            offCtx.fill();
          };
          if (visible) disk(0.5, '#ff0000');
          if (layer < hi) {
            disk(0.36, '#00ff00');
            disk(0.24, '#0000ff');
          }
        }
      }
      gl.texSubImage3D(gl.TEXTURE_2D_ARRAY, 0, 0, 0, layer, texW, texH, 1, gl.RGBA, gl.UNSIGNED_BYTE, offCanvas);
    }

    // 5. Procedural 3D component package footprints (R=height, G=drop order, B=metal hint)
    offCtx.globalCompositeOperation = 'source-over';
    offCtx.fillStyle = '#000000';
    offCtx.fillRect(0, 0, texW, texH);
    if (state.pads && state.pads.length) {
      const omitted=new Set((state.parts||[]).filter(p=>p.dnp).map(p=>p.ref));
      const refBoxes = new Map();
      for (const p of state.pads) {
        if (!p.ref||omitted.has(p.ref)) continue;
        let box = refBoxes.get(p.ref);
        if (!box) { box = { ref: p.ref, x0: p.x, y0: p.y, x1: p.x, y1: p.y, pads: [] }; refBoxes.set(p.ref, box); }
        box.x0 = Math.min(box.x0, p.x - (p.r || 300));
        box.y0 = Math.min(box.y0, p.y - (p.r || 300));
        box.x1 = Math.max(box.x1, p.x + (p.r || 300));
        box.y1 = Math.max(box.y1, p.y + (p.r || 300));
        box.pads.push(p);
      }
      const list = Array.from(refBoxes.values()).map(b => ({
        ...b, area: Math.max(1, (b.x1 - b.x0) * (b.y1 - b.y0))
      })).sort((a, b) => b.area - a.area);
      for (let idx = 0; idx < list.length; idx++) {
        const b = list[idx];
        const x0 = mapX(b.x0), x1 = mapX(b.x1), y0 = mapY(b.y1), y1 = mapY(b.y0);
        const wPx = Math.max(3, Math.abs(x1 - x0)), hPx = Math.max(3, Math.abs(y1 - y0));
        const ordVal = Math.round((list.length > 1 ? idx / (list.length - 1) : 0) * 255);
        const passive=b.pads.length===2&&/^[CRL]\d/i.test(b.ref);
        const ceramic=passive&&/^C/i.test(b.ref);
        const shield=/^(J|P|CN|USB|CON)/i.test(b.ref)&&b.pads.length>=4;
        const height=mm=>Math.min(255,Math.max(14,Math.round(mm*mmScale*255/.16)));
        const draw=(x,y,w,h,z,mat)=>{
          offCtx.fillStyle=`rgb(${height(z)},${ordVal},${mat})`;
          offCtx.beginPath();
          offCtx.roundRect(x,y,w,h,Math.min(w,h)*.12);
          offCtx.fill();
        };
        for(const pin of b.pads){
          const radius=Math.max(1.5,(pin.r||300)*pxScale*.82);
          draw(mapX(pin.x)-radius,mapY(pin.y)-radius,radius*2,radius*2,.24,255);
        }
        const insetX=wPx*(passive?.11:.13),insetY=hPx*(passive?.11:.13);
        const x=x0+insetX,y=y0+insetY,w=wPx-2*insetX,h=hPx-2*insetY;
        const z=passive?.62:shield?2.7:1.35;
        draw(x,y,w,h,z,ceramic?128:shield?255:0);
        if(passive){
          const cw=w>h?w*.18:w,ch=w>h?h:h*.18;
          draw(x,y,cw,ch,z+.02,255);
          draw(x+w-cw,y+h-ch,cw,ch,z+.02,255);
        }
      }
    }
    uploadCanvas(compTex);
    resetAccum();
  }
)HR_3D";

        s += R"HR_3D(
  function renderStep(minSamples=1) {
    rafId = 0;
    if (!active) return;

    const r = canvas.parentElement.getBoundingClientRect();
    const dpr = Math.min(window.devicePixelRatio || 1, 2);
    const w = Math.max(1, Math.floor(r.width * dpr));
    const h = Math.max(1, Math.floor(r.height * dpr));
    if (canvas.width !== w || canvas.height !== h) {
      canvas.width = w;
      canvas.height = h;
    }
    ensureAccum(w, h);

    if (recording) {
      const idx = Math.min(recording.frame, recording.total - 1);
      if (recording.kind === 'flythrough') {
        const t = recording.total > 1 ? idx / (recording.total - 1) : 1.0;
        applyFlyCamera(t);
      } else {
        cam.yaw = recording.startYaw + (idx / recording.total) * Math.PI * 2.0;
      }
      sampleIdx = 0;
    }

    const sp = Math.sin(cam.pitch), cp = Math.cos(cam.pitch);
    const sy = Math.sin(cam.yaw), cy = Math.cos(cam.yaw);
    const tgt = [cam.tx, cam.ty, 0.0];
    const pos = [tgt[0] + cam.dist * sp * sy, tgt[1] - cam.dist * sp * cy, tgt[2] + cam.dist * cp + cam.lift];
    let fx = -sp * sy, fy = sp * cy, fz = -cp;
    const fl = Math.hypot(fx, fy, fz) || 1.0;
    fx /= fl; fy /= fl; fz /= fl;

    // Smooth tangent frame even near zenith (Plan) and nadir (Bottom)
    let rx = cy, ry = sy, rz = 0.0;
    let ux = ry * fz - rz * fy;
    let uy = rz * fx - rx * fz;
    let uz = rx * fy - ry * fx;
    const ul = Math.hypot(ux, uy, uz) || 1.0;
    ux /= ul; uy /= ul; uz /= ul;

    const perspective=cam.projMode===0&&cam.proj!=='bottom';
    optics.setPerspective(perspective);
    gl.bindVertexArray(vao);
    gl.viewport(0, 0, accumW, accumH);

    // Pass 1: Progressive ray-tracing sample into ping-pong FBO
    gl.useProgram(traceProg);
    gl.uniform1i(gl.getUniformLocation(traceProg, 'uPrev'), 0);
    gl.activeTexture(gl.TEXTURE1); gl.bindTexture(gl.TEXTURE_2D, maskTex);
    gl.uniform1i(gl.getUniformLocation(traceProg, 'uMaskTex'), 1);
    gl.activeTexture(gl.TEXTURE2); gl.bindTexture(gl.TEXTURE_2D, topTex);
    gl.uniform1i(gl.getUniformLocation(traceProg, 'uTopTex'), 2);
    gl.activeTexture(gl.TEXTURE3); gl.bindTexture(gl.TEXTURE_2D, botTex);
    gl.uniform1i(gl.getUniformLocation(traceProg, 'uBotTex'), 3);
    gl.activeTexture(gl.TEXTURE4); gl.bindTexture(gl.TEXTURE_2D_ARRAY, stackTex);
    gl.uniform1i(gl.getUniformLocation(traceProg, 'uStack'), 4);
    gl.activeTexture(gl.TEXTURE5); gl.bindTexture(gl.TEXTURE_2D, compTex);
    gl.uniform1i(gl.getUniformLocation(traceProg, 'uCompTex'), 5);

    gl.uniform2f(gl.getUniformLocation(traceProg, 'uRes'), accumW, accumH);
    gl.uniform2f(gl.getUniformLocation(traceProg, 'uTexSize'), texW, texH);
    gl.uniform2f(gl.getUniformLocation(traceProg, 'uHalfXY'), halfXY[0], halfXY[1]);
    gl.uniform1f(gl.getUniformLocation(traceProg, 'uHalfH'), halfH);
    gl.uniform1f(gl.getUniformLocation(traceProg, 'uGroundZ'), -halfH * 3.4);
    gl.uniform3f(gl.getUniformLocation(traceProg, 'uCamPos'), pos[0], pos[1], pos[2]);
    gl.uniform3f(gl.getUniformLocation(traceProg, 'uCamRight'), rx, ry, rz);
    gl.uniform3f(gl.getUniformLocation(traceProg, 'uCamUp'), ux, uy, uz);
    gl.uniform3f(gl.getUniformLocation(traceProg, 'uCamFwd'), fx, fy, fz);
    gl.uniform3f(gl.getUniformLocation(traceProg, 'uTarget'), tgt[0], tgt[1], tgt[2]);
    gl.uniform1f(gl.getUniformLocation(traceProg, 'uFovTan'), cam.fovTan);
    gl.uniform1f(gl.getUniformLocation(traceProg, 'uOrthoHalf'), cam.orthoHalf);
    gl.uniform1f(gl.getUniformLocation(traceProg, 'uCurve'), cam.curve);
    gl.uniform1f(gl.getUniformLocation(traceProg, 'uMM'),mmScale);
    gl.uniform2f(gl.getUniformLocation(traceProg, 'uOptics'),cam.dist*optics.focus,
                 perspective?mmScale*optics.diameter:0);
    gl.uniform2f(gl.getUniformLocation(traceProg, 'uShear'), cam.shear[0], cam.shear[1]);
    gl.uniform2f(gl.getUniformLocation(traceProg, 'uLensShift'), cam.lensShift[0], cam.lensShift[1]);
    gl.uniform1i(gl.getUniformLocation(traceProg, 'uProjMode'), cam.projMode);
    gl.uniform1i(gl.getUniformLocation(traceProg, 'uMaskPreset'), maskPreset);
    gl.uniform1i(gl.getUniformLocation(traceProg, 'uStageMode'), stageMode);
    gl.uniform1f(gl.getUniformLocation(traceProg, 'uXray'), xray);
    gl.uniform1f(gl.getUniformLocation(traceProg, 'uExplode'), explodeVal);
    gl.uniform1f(gl.getUniformLocation(traceProg, 'uFly'), flyProgress);
    gl.uniform1i(gl.getUniformLocation(traceProg, 'uInnerCount'), innerCount);
    gl.uniform1i(gl.getUniformLocation(traceProg, 'uLinearAccum'), hasHalfFloat ? 1 : 0);
    const samples=recording ? 4 : Math.max(1,minSamples-sampleIdx);
    gl.activeTexture(gl.TEXTURE0);
    for(let j=0;j<samples;j++){
      gl.bindFramebuffer(gl.FRAMEBUFFER,accumFbo[1-ping]);
      gl.bindTexture(gl.TEXTURE_2D,accumTex[ping]);
      gl.uniform1i(gl.getUniformLocation(traceProg,'uSample'),sampleIdx++);
      gl.drawArrays(gl.TRIANGLES,0,3);
      ping=1-ping;
    }

    // Pass 2: Tone-map & present to screen
    gl.bindFramebuffer(gl.FRAMEBUFFER, null);
    gl.useProgram(dispProg);
    gl.activeTexture(gl.TEXTURE0); gl.bindTexture(gl.TEXTURE_2D, accumTex[ping]);
    gl.uniform1i(gl.getUniformLocation(dispProg, 'uAccum'), 0);
    gl.uniform1i(gl.getUniformLocation(dispProg, 'uLinearAccum'), hasHalfFloat ? 1 : 0);
    gl.drawArrays(gl.TRIANGLES, 0, 3);
    drawExplodeOverlay(pos, [rx, ry, rz], [ux, uy, uz], [fx, fy, fz], accumW, accumH);
    if (recording) return;
    if (cfg.onSpp) cfg.onSpp(sampleIdx, MAX_SPP);
    if (!flyPlay&&!transAnim&&!explodeAnimRaf&&sampleIdx<MAX_SPP) scheduleFrame();
  }

  function notifyExplode() {
    if (cfg.onExplode) {
      cfg.onExplode({
        explode: explodeVal,
        playing: turntablePlaying,
        cycle: explodeCycle,
        rpm: turntableRpm,
        labels: showLayerLabels,
        reducedMotion: userReducedMotion
      });
    }
  }

  function layerBadgeColor(i, total) {
    if (i === 0) return '#e8524a';
    if (i === total - 1) return '#4298f5';
    const pal = ['#40ce86', '#f0b838', '#b676f2', '#38ced6', '#f48448', '#ec66ae'];
    return pal[(i - 1) % pal.length];
  }

  function drawExplodeOverlay(camPos, right, up, fwd, w, h) {
    if (!overlayCanvas || !overlayCtx) return;
    if (overlayCanvas.width !== w || overlayCanvas.height !== h) {
      overlayCanvas.width = w;
      overlayCanvas.height = h;
    }
    overlayCtx.clearRect(0, 0, w, h);
    if (!active || !showLayerLabels || explodeVal <= 0.01 || !layerMeta.length) return;
    const total = Math.max(2, layerMeta.length);
    const denom = Math.max(1, total - 1);
    const gap = explodeVal * (0.64 / denom);
    const aspect = w / Math.max(1, h);
    const projPt = (wx, wy, wz) => {
      const dx = wx - camPos[0], dy = wy - camPos[1], dz = wz - camPos[2];
      const cx = dx * right[0] + dy * right[1] + dz * right[2];
      const cy = dx * up[0] + dy * up[1] + dz * up[2];
      const cz = dx * fwd[0] + dy * fwd[1] + dz * fwd[2];
      if (cz <= 0.05) return null;
      const sx = (0.5 + 0.5 * (cx / (cz * aspect * cam.fovTan))) * w;
      const sy = (0.5 - 0.5 * (cy / (cz * cam.fovTan))) * h;
      return { x: sx, y: sy };
    };
    const items = [];
    for (let i = 0; i < total; i++) {
      const assembled = halfH - (i / denom) * (2.0 * halfH);
      const z = assembled + (0.5 * (total - 1) - i) * gap;
      let best = null;
      for (const [ex, ey] of [[halfXY[0], -halfXY[1]], [halfXY[0], halfXY[1]], [-halfXY[0], halfXY[1]], [-halfXY[0], -halfXY[1]]]) {
        const p = projPt(ex, ey, z);
        if (p && (!best || p.x > best.x)) best = p;
      }
      if (!best) continue;
      const meta = layerMeta[i] || { name: 'L' + i, label: 'Layer ' + i };
      items.push({ i, ax: best.x, ay: best.y, ly: Math.max(22, Math.min(h - 22, best.y)),
                   text: meta.label + ' (' + meta.name + ')', col: layerBadgeColor(i, total) });
    }
    items.sort((a, b) => a.ly - b.ly);
    const minSep = Math.max(20, Math.min(28, h / Math.max(10, total + 3)));
    for (let k = 1; k < items.length; k++) {
      if (items[k].ly < items[k - 1].ly + minSep) items[k].ly = items[k - 1].ly + minSep;
    }
    const dpr = Math.min(window.devicePixelRatio || 1, 2);
    overlayCtx.font = '600 ' + Math.round(11 * dpr) + 'px system-ui,sans-serif';
    for (const it of items) {
      const tw = overlayCtx.measureText(it.text).width;
      const pad = 7 * dpr;
      const bw = tw + pad * 2 + 8 * dpr;
      const bh = 20 * dpr;
      const bx = Math.max(8 * dpr, Math.min(w - bw - 8 * dpr, it.ax + 24 * dpr));
      const by = Math.max(8 * dpr, Math.min(h - bh - 8 * dpr, it.ly - bh * 0.5));
      overlayCtx.strokeStyle = it.col;
      overlayCtx.lineWidth = 1.4 * dpr;
      overlayCtx.beginPath();
      overlayCtx.moveTo(it.ax, it.ay);
      overlayCtx.lineTo(bx, by + bh * 0.5);
      overlayCtx.stroke();
      overlayCtx.fillStyle = it.col;
      overlayCtx.beginPath();
      overlayCtx.arc(it.ax, it.ay, 3 * dpr, 0, Math.PI * 2);
      overlayCtx.fill();
      overlayCtx.fillStyle = 'rgba(16,21,30,0.88)';
      overlayCtx.fillRect(bx, by, bw, bh);
      overlayCtx.strokeRect(bx, by, bw, bh);
      overlayCtx.fillStyle = it.col;
      overlayCtx.fillRect(bx + 3 * dpr, by + 3 * dpr, 4 * dpr, bh - 6 * dpr);
      overlayCtx.fillStyle = '#ecf2fa';
      overlayCtx.fillText(it.text, bx + pad + 6 * dpr, by + bh * 0.68);
    }
  }

  function stopExplodeAnim() {
    if (explodeAnimRaf) { cancelAnimationFrame(explodeAnimRaf); explodeAnimRaf = 0; }
    explodeAnimLast = 0;
  }

  function ensureExplodeAnim() {
    if (!active || userReducedMotion || (!turntablePlaying && !explodeCycle)) {
      stopExplodeAnim();
      return;
    }
    if (explodeAnimRaf) return;
    explodeAnimLast = performance.now();
    function tick(now) {
      if (!active || userReducedMotion || (!turntablePlaying && !explodeCycle)) {
        stopExplodeAnim();
        return;
      }
      const dt = Math.min(0.1, Math.max(0.0, (now - explodeAnimLast) * 0.001));
      explodeAnimLast = now;
      if (turntablePlaying) {
        cam.yaw += (turntableRpm / 60.0) * Math.PI * 2.0 * dt;
      }
      if (explodeCycle) {
        explodeCycleTime += dt;
        const period = 8.0;
        const phase = (explodeCycleTime % period) / period;
        const tri = phase < 0.5 ? phase * 2.0 : (1.0 - phase) * 2.0;
        explodeVal = tri * tri * (3.0 - 2.0 * tri);
      }
      sampleIdx = 0;
      renderStep();
      notifyExplode();
      explodeAnimRaf = requestAnimationFrame(tick);
    }
    explodeAnimRaf = requestAnimationFrame(tick);
  }

  function scheduleFrame() {
    if (!rafId && active) rafId = requestAnimationFrame(()=>renderStep());
  }

  function triggerDownload(blob, filename) {
    const a = document.createElement('a');
    a.href = URL.createObjectURL(blob);
    a.download = filename;
    a.click();
    setTimeout(() => URL.revokeObjectURL(a.href), 30000);
  }

  function savePng() {
    if (!active) return;
    if(!recording&&sampleIdx<8){
      if(rafId){cancelAnimationFrame(rafId);rafId=0;}
      renderStep(8);
    }
    canvas.toBlob(blob => { if (blob) triggerDownload(blob, 'HyperRoute-3D.png'); }, 'image/png');
  }

  function smooth01(a, b, x) {
    const t = Math.max(0.0, Math.min(1.0, (x - a) / Math.max(1e-6, b - a)));
    return t * t * (3.0 - 2.0 * t);
  }

  function applyFlyCamera(t) {
    const u = Math.max(0.0, Math.min(1.0, Number(t) || 0.0));
    flyProgress = u;
    const p1 = smooth01(0.0, 0.14, u), p2 = smooth01(0.14, 0.58, u),
          p3 = smooth01(0.58, 0.86, u), p4 = smooth01(0.88, 1.0, u);
    cam.proj = '3-point'; cam.projMode = 0; cam.shear = [0.0, 0.0]; cam.lensShift = [0.0, 0.0];
    cam.lift = 0.0; cam.fovTan = 0.44; cam.curve = 0.0;
    cam.yaw = -0.90 + 0.40 * p1 + 0.45 * p2 - 0.53 * p3 + 0.58 * p4;
    cam.pitch = 1.24 - 0.14 * p1 - 0.18 * p2 - 0.14 * p3 - 0.77 * p4;
    cam.dist = 2.05 - 0.45 * p1 + 0.25 * p2 + 0.70 * p3;
    cam.tx = -0.22 * (1.0 - p2) + 0.14 * p2 * (1.0 - p3);
    cam.ty = -0.14 * (1.0 - p2) + 0.10 * p2 * (1.0 - p3);
  }

  function stopFlythrough(restore) {
)HR_3D";
        s += R"HR_3D(
    if (!flyPlay) return;
    const fp = flyPlay;
    flyPlay = null;
    if (fp.raf) cancelAnimationFrame(fp.raf);
    flyProgress = -1.0;
    if (restore && fp.saved) Object.assign(cam, fp.saved);
    if (cfg.onFly) cfg.onFly(0, false);
    resetAccum();
  }

  function toggleFlythrough() {
    if (!active) return false;
    if (recording) stopVideo(true);
    if (flyPlay) { stopFlythrough(true); return false; }
    const saved = {...cam};
    const fp = { start: performance.now(), duration: 12000, saved, raf: 0 };
    flyPlay = fp;
    if (cfg.onFly) cfg.onFly(0, true);
    function tick(now) {
      if (flyPlay !== fp || !active) return;
      const u = reducedMotion.matches ? 1 : Math.min(1.0, (now - fp.start) / fp.duration);
      applyFlyCamera(u);
      sampleIdx = 0;
      renderStep();
      if (cfg.onFly) cfg.onFly(Math.round(u * 100), true);
      if (u >= 1.0) { stopFlythrough(false); return; }
      fp.raf = requestAnimationFrame(tick);
    }
    if (reducedMotion.matches) tick(fp.start);
    else fp.raf = requestAnimationFrame(tick);
    return !!flyPlay;
  }

  function stopVideo(discard) {
    if (!recording) return;
    const rec = recording;
    recording = null;
    canvas.classList.remove('recording');
    flyProgress = -1.0;
    cam.yaw = rec.startYaw;
    if (rec.saved) Object.assign(cam, rec.saved);
    if (discard) rec.discard = true;
    if (rec.timer) { clearTimeout(rec.timer); rec.timer = 0; }
    rec.recorder.onerror=null;
    if (rec.recorder && rec.recorder.state !== 'inactive') {
      rec.recorder.stop();
    } else if (rec.stream) {
      for (const t of rec.stream.getTracks()) t.stop();
    }
    if (cfg.onVideo) cfg.onVideo(0, rec.total, false, rec.kind);
    if (!discard) resetAccum();
  }

  function toggleVideo(kind) {
    const recKind = kind === 'flythrough' ? 'flythrough' : 'turntable';
    if (!active) return false;
    if (flyPlay) stopFlythrough(true);
    if (recording) {
      const same = recording.kind === recKind;
      stopVideo(!same);
      if (same) return false;
    }
    if (typeof canvas.captureStream !== 'function' || typeof MediaRecorder !== 'function') return false;
    const mimes = ['video/webm;codecs=vp9', 'video/webm;codecs=vp8', 'video/webm', 'video/mp4'];
    const mime = mimes.find(m => !MediaRecorder.isTypeSupported || MediaRecorder.isTypeSupported(m)) || '';
    const stream = canvas.captureStream(30);
    const vTrack = stream.getVideoTracks()[0];
    const chunks = [];
    const recorder = mime ? new MediaRecorder(stream, { mimeType: mime, videoBitsPerSecond: 6000000 })
                          : new MediaRecorder(stream, { videoBitsPerSecond: 6000000 });
    const ext = mime.includes('mp4') ? 'mp4' : 'webm';
    const total = recKind === 'flythrough' ? 240 : 120;
    const filename = recKind === 'flythrough' ? ('HyperRoute-3D-flythrough.' + ext) : ('HyperRoute-3D.' + ext);
    const saved = {...cam};
    const rec = { kind: recKind, recorder, stream, vTrack, chunks, ext, filename,
                  frame: 0, total, startYaw: cam.yaw, saved, discard: false, timer: 0 };
    recorder.ondataavailable = e => { if (e.data && e.data.size) chunks.push(e.data); };
    recorder.onstop = () => {
      if (rec.stream) for (const t of rec.stream.getTracks()) t.stop();
      if (!rec.discard && chunks.length) {
        triggerDownload(new Blob(chunks, { type: mime || 'video/webm' }), rec.filename);
      }
    };
    recording = rec;
    canvas.classList.add('recording');
    recordStudioFrames(rec,()=>{
      renderStep();
      if (cfg.onVideo) cfg.onVideo(rec.frame+1,rec.total,true,recKind);
    },stopVideo,message=>{document.getElementById('spp-badge').textContent=message;});
    return true;
  }

  function setProjection(name) {
    const alias = { hero: '3-point', top: 'plan' };
    const id = alias[name] || name;
    cam.tx = 0.0; cam.ty = 0.0;
    cam.shear = [0.0, 0.0];
    cam.lensShift = [0.0, 0.0];
    cam.lift = 0.0;
    cam.fovTan = 0.44;
    cam.curve = 0.0;
    cam.orthoHalf = Math.max(halfXY[0], halfXY[1]) * 1.25;
    cam.proj = id;
    if (id === 'bottom') {
      cam.projMode = 0; cam.yaw = 0.0; cam.pitch = Math.PI - 0.03; cam.dist = 2.55;
    } else if (id === 'plan') {
      cam.projMode = 1; cam.yaw = 0.0; cam.pitch = 0.001; cam.dist = 2.55;
    } else if (id === 'elevation') {
      cam.projMode = 1; cam.yaw = 0.0; cam.pitch = Math.PI * 0.5; cam.dist = 2.55;
    } else if (id === 'first-angle') {
      cam.projMode = 4; cam.yaw = 0.0; cam.pitch = 0.001; cam.orthoHalf = Math.max(halfXY[0], halfXY[1]) * 1.35;
    } else if (id === 'third-angle') {
      cam.projMode = 5; cam.yaw = 0.0; cam.pitch = 0.001; cam.orthoHalf = Math.max(halfXY[0], halfXY[1]) * 1.35;
    } else if (id === 'isometric') {
      cam.projMode = 1; cam.yaw = -Math.PI * 0.25; cam.pitch = Math.PI * 0.5 - Math.asin(Math.tan(Math.PI / 6.0));
    } else if (id === 'dimetric') {
      cam.projMode = 1; cam.yaw = -Math.PI * 0.25; cam.pitch = (90.0 - 22.0) * Math.PI / 180.0;
    } else if (id === 'trimetric') {
      cam.projMode = 1; cam.yaw = -28.0 * Math.PI / 180.0; cam.pitch = (90.0 - 31.0) * Math.PI / 180.0;
    } else if (id === 'cabinet') {
      cam.projMode = 2; cam.yaw = 0.0; cam.pitch = Math.PI * 0.5; cam.shear = [0.35355, 0.35355];
      cam.orthoHalf = Math.max(halfXY[0], halfXY[1]) * 1.45;
    } else if (id === 'cavalier') {
      cam.projMode = 2; cam.yaw = 0.0; cam.pitch = Math.PI * 0.5; cam.shear = [0.70711, 0.70711];
      cam.orthoHalf = Math.max(halfXY[0], halfXY[1]) * 1.65;
    } else if (id === 'military') {
      cam.projMode = 2; cam.yaw = -Math.PI * 0.25; cam.pitch = 0.001; cam.shear = [0.0, -0.95];
      cam.orthoHalf = Math.max(halfXY[0], halfXY[1]) * 1.55;
    } else if (id === '1-point') {
      cam.projMode = 0; cam.yaw = 0.0; cam.pitch = Math.PI * 0.5; cam.dist = 2.75;
      cam.lift = 1.05; cam.lensShift = [0.0, (cam.lift / (cam.fovTan * cam.dist)) * 0.85];
    } else if (id === '2-point') {
      cam.projMode = 0; cam.yaw = -0.58; cam.pitch = Math.PI * 0.5; cam.dist = 2.85;
      cam.lift = 1.15; cam.lensShift = [0.0, (cam.lift / (cam.fovTan * cam.dist)) * 0.88];
    } else if (id === 'curvilinear') {
      cam.projMode = 3; cam.yaw = -0.52; cam.pitch = 0.80; cam.dist = 1.25; cam.curve = 1.24;
    } else {
      cam.proj = '3-point'; cam.projMode = 0; cam.yaw = -0.58; cam.pitch = 0.78; cam.dist = 2.55;
    }
    resetAccum();
  }

  // Smooth 3D turntable orbit, pan, and wheel zoom
  let mode = 0, lx = 0, ly = 0, transAnim = null;
  function stopTransition() {
    if (transAnim && transAnim.raf) cancelAnimationFrame(transAnim.raf);
    transAnim = null;
  }
  function animateTransition(toPlan, onDone) {
    stopTransition();
    stopFlythrough(false);
    const from = { yaw: cam.yaw, pitch: cam.pitch, dist: cam.dist, tx: cam.tx, ty: cam.ty };
    const to = toPlan
      ? { yaw: 0.0, pitch: 0.001, dist: 2.55, tx: 0.0, ty: 0.0 }
      : { yaw: -0.58, pitch: 0.78, dist: 2.55, tx: 0.0, ty: 0.0 };
    if (!toPlan) {
      cam.proj = '3-point'; cam.projMode = 0; cam.shear = [0.0, 0.0]; cam.lensShift = [0.0, 0.0];
      cam.lift = 0.0; cam.fovTan = 0.44; cam.curve = 0.0;
      cam.yaw = 0.0; cam.pitch = 0.001; cam.dist = 2.55; cam.tx = 0.0; cam.ty = 0.0;
      from.yaw = 0.0; from.pitch = 0.001; from.dist = 2.55; from.tx = 0.0; from.ty = 0.0;
    } else {
      cam.projMode = 0; cam.shear = [0.0, 0.0]; cam.lensShift = [0.0, 0.0]; cam.lift = 0.0; cam.curve = 0.0;
    }
    const anim = { start: performance.now(), duration: 360, raf: 0 };
    transAnim = anim;
    function step(now) {
      if (transAnim !== anim || !active) return;
      const raw = reducedMotion.matches ? 1 : Math.min(1.0, (now - anim.start) / anim.duration);
      const t = raw < 0.5 ? 4 * raw * raw * raw : 1 - Math.pow(-2 * raw + 2, 3) / 2;
      cam.yaw = from.yaw + (to.yaw - from.yaw) * t;
      cam.pitch = from.pitch + (to.pitch - from.pitch) * t;
      cam.dist = from.dist + (to.dist - from.dist) * t;
      cam.tx = from.tx + (to.tx - from.tx) * t;
      cam.ty = from.ty + (to.ty - from.ty) * t;
      sampleIdx = 0;
      renderStep();
      if (raw >= 1.0) {
        transAnim = null;
        if (toPlan) { cam.proj = 'plan'; cam.projMode = 1; }
        resetAccum();
        if (onDone) onDone();
        return;
      }
      anim.raf = requestAnimationFrame(step);
    }
    if (reducedMotion.matches) step(anim.start);
    else anim.raf = requestAnimationFrame(step);
  }
  canvas.addEventListener('contextmenu', e => e.preventDefault());
  canvas.addEventListener('mousedown', e => {
    if (recording) return;
    stopTransition();
    if (turntablePlaying) {
      turntablePlaying = false;
      ensureExplodeAnim();
      notifyExplode();
    }
    mode = (e.button === 2 || e.shiftKey) ? 2 : 1;
    lx = e.clientX; ly = e.clientY;
    canvas.classList.add('dragging');
  });
  window.addEventListener('mouseup', () => {
    if (mode) { mode = 0; canvas.classList.remove('dragging'); }
  });
  window.addEventListener('mousemove', e => {
    if (!active || !mode || recording) return;
    const dx = e.clientX - lx, dy = e.clientY - ly;
    lx = e.clientX; ly = e.clientY;
    moveCamera(dx, dy, mode === 2);
  });
  function moveCamera(dx, dy, pan) {
    if (!pan) {
      if (cam.projMode === 4 || cam.projMode === 5) cam.projMode = 0;
      cam.yaw -= dx * 0.007;
      cam.pitch = Math.max(0.005, Math.min(Math.PI - 0.005, cam.pitch - dy * 0.007));
    } else {
      const panScale = (cam.projMode === 1 || cam.projMode === 2 ? cam.orthoHalf * 1.4 : cam.dist) * 0.0014;
      const cy = Math.cos(cam.yaw), sy = Math.sin(cam.yaw);
      const sgn = Math.cos(cam.pitch) >= 0 ? 1.0 : -1.0;
      cam.tx += (-dx * cy - dy * sy * sgn) * panScale;
      cam.ty += (-dx * sy + dy * cy * sgn) * panScale;
    }
    resetAccum();
  }
  canvas.addEventListener('wheel', e => {
    if (!active || recording) return;
    e.preventDefault();
    zoomCamera(e.deltaY < 0);
  }, { passive: false });
  function zoomCamera(inward) {
    const f = inward ? 0.88 : 1.136;
    cam.dist = Math.max(0.45, Math.min(8.0, cam.dist * f));
    cam.orthoHalf = Math.max(0.25, Math.min(5.0, cam.orthoHalf * f));
    resetAccum();
  }

  return {
    navigate(dx, dy, pan, zoom) {
      if (!active || recording) return;
      stopTransition();
      stopFlythrough(false);
      if (zoom) zoomCamera(zoom > 0);
      else moveCamera(dx * 24, dy * 24, pan);
    },
    setActive(on) {
      active = !!on;
      if (active) { resetAccum(); ensureExplodeAnim(); notifyExplode(); }
      else {
        stopTransition();
        stopFlythrough(true);
        stopVideo(true);
        stopExplodeAnim();
        if (overlayCtx && overlayCanvas) overlayCtx.clearRect(0, 0, overlayCanvas.width, overlayCanvas.height);
        if (rafId) { cancelAnimationFrame(rafId); rafId = 0; }
      }
    },
    setView(name) { stopTransition(); stopFlythrough(false); setProjection(name); },
    setProjection(name) { stopTransition(); stopFlythrough(false); setProjection(name); },
    getProjection() { return cam.proj; },
    animateTransition(toPlan, onDone) { animateTransition(toPlan, onDone); },
    focusWorldBox(state, x0, y0, x1, y1) {
      if (!state || !state.board) return;
      const b = state.board.bbox;
      const bw = Math.max(1000, b[2] - b[0]), bh = Math.max(1000, b[3] - b[1]);
      const pad = Math.max(600, 0.025 * Math.max(bw, bh));
      const longest = Math.max(bw + 2.0 * pad, bh + 2.0 * pad);
      const wScale = 2.0 / longest;
      const cx = 0.5 * (b[0] + b[2]), cy = 0.5 * (b[1] + b[3]);
      cam.tx = (0.5 * (x0 + x1) - cx) * wScale;
      cam.ty = (0.5 * (y0 + y1) - cy) * wScale;
      resetAccum();
    },
    savePng() { savePng(); },
    toggleVideo() { return toggleVideo('turntable'); },
    toggleFlythrough() { return toggleFlythrough(); },
    toggleFlythroughVideo() { return toggleVideo('flythrough'); },
    setFlythrough(t) {
      if (t === null || t === undefined) { flyProgress = -1.0; resetAccum(); return; }
      applyFlyCamera(t);
      resetAccum();
    },
    setMaskPreset(idx) {
      maskPreset = idx | 0;
      resetAccum();
    },
    setStageMode(idx) {
      stageMode = idx | 0;
      resetAccum();
    },
    setXray(v) {
      xray = Math.max(0.0, Math.min(0.85, Number(v) || 0.0));
      resetAccum();
    },
    setExplode(v) {
      explodeCycle = false;
      explodeVal = Math.max(0.0, Math.min(1.0, Number(v) || 0.0));
      ensureExplodeAnim();
      notifyExplode();
      resetAccum();
    },
    toggleTurntable() {
      if (userReducedMotion) { turntablePlaying = false; notifyExplode(); return false; }
      turntablePlaying = !turntablePlaying;
      ensureExplodeAnim();
      notifyExplode();
      return turntablePlaying;
    },
    toggleExplodeCycle() {
      explodeCycle = !explodeCycle;
      if (userReducedMotion) {
        explodeVal = explodeCycle ? 0.75 : 0.0;
        resetAccum();
      } else {
        ensureExplodeAnim();
      }
      notifyExplode();
      return explodeCycle;
    },
    setTurntableRpm(rpm) {
      turntableRpm = Math.max(0.5, Math.min(60.0, Number(rpm) || 6.0));
      notifyExplode();
    },
    toggleLayerLabels() {
      showLayerLabels = !showLayerLabels;
      notifyExplode();
      resetAccum();
      return showLayerLabels;
    },
    toggleReducedMotion() {
      userReducedMotion = !userReducedMotion;
      if (userReducedMotion) {
        turntablePlaying = false;
        stopExplodeAnim();
        if (explodeCycle) explodeVal = 0.75;
      } else {
        ensureExplodeAnim();
      }
      notifyExplode();
      resetAccum();
      return userReducedMotion;
    },
    getExplodeState() {
      return { explode: explodeVal, playing: turntablePlaying, cycle: explodeCycle,
               rpm: turntableRpm, labels: showLayerLabels, reducedMotion: userReducedMotion };
    },
    resize() {
      if (active) resetAccum();
    },
    syncState(state, ui, force) {
      if (!state) return;
      const hiKey = ui.hi ? Array.from(ui.hi).sort((a, b) => a - b).join(',') : '';
      const selKey = ui.selRefs ? Array.from(ui.selRefs).sort().join(',') : '';
      const lvKey = Object.keys(ui.layerVis).sort().map(k => k + ':' + (ui.layerVis[k] ? 1 : 0)).join(',');
      const key = [state.revision, ui.showPlanes, state.phase, state.pass, state.segments.length, state.vias.length, state.done ? 1 : 0,
                   ui.showPads ? 1 : 0, ui.showVias ? 1 : 0, hiKey, selKey, lvKey].join('|');
      if (!force && key === lastSyncKey) return;
      lastSyncKey = key;
      buildTextures(state, ui);
    }
  };
};
)HR_3D";
        return s;
    }();
    return js.c_str();
}

}  // namespace kr::detail
