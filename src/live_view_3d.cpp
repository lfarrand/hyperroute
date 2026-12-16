// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
//
// Embedded zero-dependency WebGL2 GLSL 3D ray-traced illuminated PCB viewer module
// for LiveViewServer (plan item 85, Step P5).
// Clean-room implementation: hardware-accelerated fragment-shader ray tracing with
// progressive multi-sample accumulation (1..64 spp), Cook-Torrance GGX PBR BRDF,
// ENIG gold pads/fingers, glossy solder-mask clearcoat, FR-4 slab sidewalls, drilled
// plated barrels, ray-traced soft area-light shadows, RTAO, 1-bounce reflections,
// and translucent X-Ray inner copper layers.

#include <string>

namespace kr::detail {

const char* live_view_3d_js() {
    // Split into chunks well under MSVC's 16,380-byte single string literal limit (C2026).
    static const std::string js = []() {
        std::string s;
        s.reserve(28000);

        s += R"HR_3D(
window.__createHR3D = function(cfg) {
  const canvas = cfg.canvas;
  const gl = canvas.getContext('webgl2', { antialias: false, alpha: false, preserveDrawingBuffer: false });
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

vec3 acesFilm(vec3 x) {
  const float a = 2.51;
  const float b = 0.03;
  const float c = 2.43;
  const float d = 0.59;
  const float e = 0.14;
  return clamp((x * (a * x + b)) / (x * (c * x + d) + e), 0.0, 1.0);
}

void main() {
  vec3 col = texture(uAccum, vUv).rgb;
  if (uLinearAccum == 1) {
    col = acesFilm(max(col, vec3(0.0)));
    col = pow(col, vec3(1.0 / 2.2));
  }
  fragColor = vec4(col, 1.0);
}`;

  const FS_TRACE = `#version 300 es
precision highp float;

uniform sampler2D uPrev;
uniform sampler2D uMaskTex;
uniform sampler2D uTopTex;
uniform sampler2D uBotTex;
uniform sampler2D uInnerTex;

uniform vec2 uRes;
uniform vec2 uTexSize;
uniform vec2 uHalfXY;
uniform float uHalfH;
uniform float uGroundZ;
uniform vec3 uCamPos;
uniform vec3 uCamRight;
uniform vec3 uCamUp;
uniform vec3 uCamFwd;
uniform float uFovTan;
uniform int uSample;
uniform int uMaskPreset;
uniform float uXray;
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

vec4 sampleMask(vec2 p) {
  vec2 uv = worldToUv(p);
  if (!inUv(uv)) return vec4(0.0);
  return texture(uMaskTex, uv);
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
  float s = 0.24;
  vec3 n = normalize(vec3((hL - hR) * s, (hD - hU) * s, topFace ? 1.0 : -1.0));
  return n;
}

vec3 sideNormal(vec2 p) {
  vec2 stepW = (2.0 * uHalfXY) / max(uTexSize, vec2(64.0)) * 1.8;
  float mL = sampleMask(p - vec2(stepW.x, 0.0)).r;
  float mR = sampleMask(p + vec2(stepW.x, 0.0)).r;
  float mD = sampleMask(p - vec2(0.0, stepW.y)).r;
  float mU = sampleMask(p + vec2(0.0, stepW.y)).r;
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
  int kind;     // 0=sky, 1=top, 2=bot, 3=fr4_side, 4=via_barrel, 5=ground
  vec3 matVal;  // outer tex rgb or inner info
};

Hit traceScene(vec3 ro, vec3 rd, bool allowGround) {
  Hit h;
  h.hit = false;
  h.t = 1e20;
  h.kind = 0;
  h.matVal = vec3(0.0);

  vec3 bmin = vec3(-uHalfXY, -uHalfH);
  vec3 bmax = vec3(uHalfXY, uHalfH);
  float t0, t1;
  if (intersectBox(ro, rd, bmin, bmax, t0, t1)) {
    float ts = max(t0, 0.0005);
    if (ts < t1) {
      vec3 pe = ro + rd * ts;
      bool onTop = (pe.z >= uHalfH - 1.5e-4 && rd.z < 0.0);
      bool onBot = (pe.z <= -uHalfH + 1.5e-4 && rd.z > 0.0);
      if (onTop || onBot) {
        vec4 m = sampleMask(pe.xy);
        if (m.r > 0.5) {
          h.hit = true;
          h.t = ts;
          h.pos = pe;
          h.kind = onTop ? 1 : 2;
          h.n = reliefNormal(pe.xy, onTop);
          h.matVal = sampleOuter(pe.xy, onTop);
        }
      }
      if (!h.hit) {
        const int STEPS = 44;
        float dt = (t1 - ts) / float(STEPS);
        float prevT = ts;
        vec4 prevM = sampleMask(pe.xy);
        bool prevIn = prevM.r > 0.5;
        if (prevIn) {
          h.hit = true;
          h.t = ts;
          h.pos = pe;
          h.kind = (prevM.g > 0.35) ? 4 : 3;
          h.n = sideNormal(pe.xy);
        } else {
          for (int i = 1; i <= STEPS; i++) {
            float tc = ts + dt * float(i);
            vec3 pc = ro + rd * tc;
            vec4 mc = sampleMask(pc.xy);
            if (mc.r > 0.5) {
              float lo = prevT;
              float hi = tc;
              for (int k = 0; k < 5; k++) {
                float mid = 0.5 * (lo + hi);
                vec3 pm = ro + rd * mid;
                if (sampleMask(pm.xy).r > 0.5) hi = mid; else lo = mid;
              }
              h.hit = true;
              h.t = hi;
              h.pos = ro + rd * hi;
              vec4 mf = sampleMask(h.pos.xy);
              h.kind = (mf.g > 0.35) ? 4 : 3;
              h.n = sideNormal(h.pos.xy);
              if (dot(h.n, rd) > 0.0) h.n = -h.n;
              break;
            }
            prevT = tc;
          }
        }
      }
    }
  }

  if (allowGround && rd.z < -1e-5) {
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
    if (sampleMask(p.xy).r > 0.5) {
      return mix(0.0, 0.42, uXray);
    }
  }
  return 1.0;
}

vec3 envStudio(vec3 d) {
  float z = clamp(d.z, -1.0, 1.0);
  vec3 sky = mix(vec3(0.055, 0.068, 0.090), vec3(0.16, 0.21, 0.29), smoothstep(-0.2, 0.85, z));
  if (z < 0.0) {
    sky = mix(vec3(0.06, 0.072, 0.095), vec3(0.028, 0.032, 0.042), smoothstep(0.0, -0.7, z));
  }
  // Overhead key softbox panel
  vec3 kDir = normalize(vec3(-0.46, 0.42, 0.78));
  float kSpot = pow(max(dot(d, kDir), 0.0), 18.0);
  float kCore = smoothstep(0.89, 0.94, dot(d, kDir));
  sky += vec3(1.0, 0.96, 0.90) * (0.9 * kSpot + 3.2 * kCore);
  // Cool rim softbox strip
  vec3 rDir = normalize(vec3(0.55, -0.45, 0.70));
  float rSpot = pow(max(dot(d, rDir), 0.0), 14.0);
  float rCore = smoothstep(0.87, 0.93, dot(d, rDir));
  sky += vec3(0.75, 0.88, 1.0) * (0.65 * rSpot + 2.1 * rCore);
  // Subtle under-studio bounce card for inspecting B.Cu
  vec3 uDir = normalize(vec3(0.25, 0.35, -0.90));
  float uSpot = pow(max(dot(d, uDir), 0.0), 10.0);
  sky += vec3(0.70, 0.78, 0.92) * (0.55 * uSpot);
  return sky;
}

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

    vec3 maskBase, maskCu;
    float mRough, mCoat, mCoatR;
    if (uMaskPreset == 1) {
      // Matte Black
      maskBase = vec3(0.028, 0.031, 0.036);
      maskCu = vec3(0.085, 0.095, 0.108);
      mRough = 0.44; mCoat = 0.35; mCoatR = 0.26;
    } else if (uMaskPreset == 2) {
      // Royal Blue
      maskBase = vec3(0.018, 0.075, 0.26);
      maskCu = vec3(0.055, 0.195, 0.50);
      mRough = 0.32; mCoat = 0.78; mCoatR = 0.12;
    } else if (uMaskPreset == 3) {
      // Bare FR-4 + exposed bright copper
      float weave = 0.94 + 0.06 * sin(h.pos.x * 260.0) * sin(h.pos.y * 260.0);
      maskBase = vec3(0.28, 0.24, 0.12) * weave;
      maskCu = vec3(0.95, 0.56, 0.38);
      mRough = 0.48; mCoat = 0.22; mCoatR = 0.24;
    } else {
      // Emerald Green (default)
      maskBase = vec3(0.018, 0.165, 0.072);
      maskCu = vec3(0.055, 0.34, 0.155);
      mRough = 0.30; mCoat = 0.80; mCoatR = 0.11;
    }

    if (gold > 0.35) {
      // ENIG Gold pads & PCI gold fingers
      float brush = 0.96 + 0.04 * sin(h.pos.y * 420.0 + h.pos.x * 40.0);
      albedo = vec3(1.0, 0.78, 0.34) * brush;
      metallic = 0.96;
      rough = 0.16;
      coat = 0.0;
    } else if (trace > 0.35 && uMaskPreset == 3) {
      albedo = maskCu;
      metallic = 0.92;
      rough = 0.22;
      coat = 0.0;
    } else {
      float tMix = smoothstep(0.15, 0.65, trace);
      albedo = mix(maskBase, maskCu, tMix);
      metallic = 0.04;
      rough = mix(mRough, mRough * 0.85, tMix);
      coat = mCoat;
      coatRough = mCoatR;
    }

    if (hi > 0.45) {
      emissive = vec3(0.22, 0.75, 1.0) * 1.15;
    }
  } else if (h.kind == 4) {
    // Plated copper via drill barrel
    albedo = vec3(0.94, 0.54, 0.36);
    metallic = 0.92;
    rough = 0.24;
  } else if (h.kind == 3) {
    // FR-4 fiberglass woven edge
    float layers = 0.90 + 0.10 * sin(h.pos.z * 900.0);
    float weave = 0.93 + 0.07 * sin((h.pos.x + h.pos.y) * 320.0);
    albedo = vec3(0.30, 0.27, 0.14) * layers * weave;
    metallic = 0.02;
    rough = 0.58;
  } else {
    // Satin dark studio workbench
    float grid = 0.97 + 0.03 * smoothstep(0.95, 1.0, abs(sin(h.pos.x * 16.0)) * abs(sin(h.pos.y * 16.0)));
    float rad = smoothstep(4.5, 0.0, length(h.pos.xy));
    albedo = vec3(0.055, 0.062, 0.076) * grid * mix(0.65, 1.0, rad);
    metallic = 0.05;
    rough = 0.34;
    coat = 0.18;
    coatRough = 0.22;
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
  if (uXray <= 0.01 || abs(rd.z) < 1e-4) return vec3(0.0);
  vec3 acc = vec3(0.0);
  vec3 absorb = (uMaskPreset == 2) ? vec3(2.4, 1.3, 0.6) : vec3(1.9, 0.75, 1.45);
  int count = max(uInnerCount, 1);
  // Trace through up to 3 packed inner copper channels + opposite outer surface
  for (int i = 0; i < 3; i++) {
    if (i >= uInnerCount) break;
    float frac = (float(i) + 1.0) / float(count + 1);
    float zSlice = mix(uHalfH * 0.72, -uHalfH * 0.72, frac);
    float t = (zSlice - entryPos.z) / rd.z;
    if (t <= 0.0005) continue;
    vec3 p = entryPos + rd * t;
    vec2 uv = worldToUv(p.xy);
    if (!inUv(uv)) continue;
    if (sampleMask(p.xy).r < 0.5) continue;
    vec3 inCol = texture(uInnerTex, uv).rgb;
    float cov = (i == 0) ? inCol.r : ((i == 1) ? inCol.g : inCol.b);
    if (cov > 0.2) {
      vec3 tint = (i == 0) ? vec3(0.96, 0.56, 0.28) : ((i == 1) ? vec3(0.35, 0.85, 0.95) : vec3(0.85, 0.55, 0.95));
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
    float cov = max(opp.r, opp.g);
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
  vec3 ambEnv = envStudio(N) * mix(0.28, 1.0, aoVis);
  col += albedo * (1.0 - metallic) * ambEnv * 0.42;

  // 1-bounce ray-traced specular reflection
  vec3 R = reflect(-V, N);
  vec3 rPerturb = sampleHemisphereCosine(R, vec2(rand01(rng), rand01(rng)));
  vec3 reflDir = normalize(mix(R, rPerturb, rough * rough * 0.65));
  if (dot(reflDir, N) < 0.02) reflDir = R;

  vec3 reflRad = envStudio(reflDir);
  Hit rh = traceScene(h.pos + N * 0.0025, reflDir, true);
  if (rh.hit) {
    vec3 rAlb, rEm;
    float rMet, rRgh, rCoat, rCR;
    getPcbMaterial(rh, rAlb, rMet, rRgh, rCoat, rCR, rEm);
    reflRad = rEm + rAlb * envStudio(rh.n) * (rMet > 0.5 ? 1.15 : 0.65);
  }
  vec3 F0 = mix(vec3(0.04), albedo, metallic);
  vec3 Frefl = fresnelSchlick(max(dot(N, V), 0.0), F0);
  col += reflRad * (Frefl * mix(1.0, 0.35, rough) + vec3(coat * 0.25 * (1.0 - coatRough)));

  // Translucent X-Ray FR-4 showing inner copper layers in true 3D depth
  if ((h.kind == 1 || h.kind == 2) && uXray > 0.01 && h.matVal.r < 0.35) {
    vec3 innerCol = evalInnerXray(h.pos, -V);
    float maskAlpha = (h.matVal.g > 0.35) ? (uXray * 0.45) : uXray;
    col = mix(col, col * 0.35 + innerCol, clamp(maskAlpha, 0.0, 0.88));
  }
  return col;
}

vec3 acesInline(vec3 x) {
  const float a = 2.51, b = 0.03, c = 2.43, d = 0.59, e = 0.14;
  return clamp((x * (a * x + b)) / (x * (c * x + d) + e), 0.0, 1.0);
}

void main() {
  uvec2 px = uvec2(gl_FragCoord.xy);
  uint rng = hashU32(px.x + 1973u * px.y + 9277u * uint(uSample + 1) + 26699u);

  vec2 jitter = (uSample == 0) ? vec2(0.0) : (r2Seq(uSample) - 0.5);
  vec2 ndc = ((gl_FragCoord.xy + jitter) / uRes) * 2.0 - 1.0;
  float aspect = uRes.x / max(uRes.y, 1.0);
  vec3 rd = normalize(uCamFwd + ndc.x * aspect * uFovTan * uCamRight + ndc.y * uFovTan * uCamUp);

  Hit h = traceScene(uCamPos, rd, true);
  vec3 col = h.hit ? shadeHit(h, -rd, rng) : envStudio(rd);
  if (uLinearAccum == 0) {
    col = pow(acesInline(max(col, vec3(0.0))), vec3(1.0 / 2.2));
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
  const innerTex = makeDataTex();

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
  let halfH = 0.022;
  let innerCount = 0;
  let active = false;
  let rafId = 0;
  let sampleIdx = 0;
  const MAX_SPP = 64;
  let maskPreset = 0;
  let xray = 0.0;
  let lastSyncKey = '';

  const cam = { yaw: -0.58, pitch: 0.78, dist: 2.55, tx: 0.0, ty: 0.0 };

  function resetAccum() {
    sampleIdx = 0;
    if (active && !rafId) scheduleFrame();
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
    const scale = maxTexSize / longest;
    texW = Math.max(64, Math.min(maxTexSize, Math.round(tw * scale)));
    texH = Math.max(64, Math.min(maxTexSize, Math.round(th * scale)));
    offCanvas.width = texW;
    offCanvas.height = texH;

    const wScale = 2.0 / longest;
    halfXY = [0.5 * tw * wScale, 0.5 * th * wScale];
    // Physical 1.6 mm (1600 um) PCB thickness scaled proportionally (clamped for crisp sidewall visibility)
    halfH = Math.max(0.015, Math.min(0.085, 0.5 * 1600.0 * wScale));

    const sx = texW / tw;
    const sy = texH / th;
    const pxScale = 0.5 * (sx + sy);
    const mapX = x => (x - ux0) * sx;
    const mapY = y => texH - (y - uy0) * sy;

    const nLayers = state.layers ? state.layers.length : 1;
    const topIdx = 0;
    const botIdx = nLayers > 1 ? (nLayers - 1) : -1;
    innerCount = Math.max(0, Math.min(3, nLayers - 2));

    // 1. Substrate & drill-hole mask texture (R=substrate, G=via barrel copper)
    offCtx.globalCompositeOperation = 'source-over';
    offCtx.fillStyle = '#000000';
    offCtx.fillRect(0, 0, texW, texH);
    offCtx.beginPath();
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
    if (ui.showVias && state.vias) {
      // Mark plated barrel rim in G before punching the open center drill tunnel
      offCtx.globalCompositeOperation = 'lighter';
      for (const v of state.vias) {
        const [, vx, vy, dia] = v;
        const barrelR = Math.max(1.5, 0.36 * dia * pxScale);
        offCtx.beginPath();
        offCtx.arc(mapX(vx), mapY(vy), barrelR, 0, Math.PI * 2);
        offCtx.fillStyle = '#00ff00';
        offCtx.fill();
      }
      offCtx.globalCompositeOperation = 'source-over';
      for (const v of state.vias) {
        const [, vx, vy, dia] = v;
        const drillR = Math.max(1.0, 0.24 * dia * pxScale);
        offCtx.beginPath();
        offCtx.arc(mapX(vx), mapY(vy), drillR, 0, Math.PI * 2);
        offCtx.fillStyle = '#000000';
        offCtx.fill();
      }
    }
    uploadCanvas(maskTex);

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
          const [net, vx, vy, dia, lf, lt] = v;
          const lo = (lf !== undefined && lf >= 0) ? lf : 0;
          const hi = (lt !== undefined && lt >= 0) ? lt : (nLayers - 1);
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
          const isHi = !!(ui.hi && ui.hi.has(p.net));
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

    // 4. Inner copper layers packed into R (layer 1), G (layer 2), B (layers 3..N-2)
    offCtx.globalCompositeOperation = 'source-over';
    offCtx.fillStyle = '#000000';
    offCtx.fillRect(0, 0, texW, texH);
    if (innerCount > 0) {
      offCtx.globalCompositeOperation = 'lighter';
      const chanCol = ['#ff0000', '#00ff00', '#0000ff'];
      offCtx.lineCap = 'round';
      for (const seg of state.segments) {
        const [, layer, width, x0, y0, x1, y1] = seg;
        if (layer <= 0 || layer >= nLayers - 1) continue;
        if (ui.layerVis[layer] === false) continue;
        const ci = Math.min(2, layer - 1);
        offCtx.beginPath();
        offCtx.moveTo(mapX(x0), mapY(y0));
        offCtx.lineTo(mapX(x1), mapY(y1));
        offCtx.strokeStyle = chanCol[ci];
        offCtx.lineWidth = Math.max(1.5, width * pxScale);
        offCtx.stroke();
      }
      if (ui.showPads && state.pads) {
        for (const p of state.pads) {
          if (!p.shapes) continue;
          for (const sh of p.shapes) {
            if (sh.l <= 0 || sh.l >= nLayers - 1) continue;
            if (ui.layerVis[sh.l] === false) continue;
            drawShapeToOff(offCtx, sh, mapX, mapY, pxScale, chanCol[Math.min(2, sh.l - 1)]);
          }
        }
      }
    }
    uploadCanvas(innerTex);
    resetAccum();
  }
)HR_3D";

        s += R"HR_3D(
  function renderStep() {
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

    const sp = Math.sin(cam.pitch), cp = Math.cos(cam.pitch);
    const sy = Math.sin(cam.yaw), cy = Math.cos(cam.yaw);
    const tgt = [cam.tx, cam.ty, 0.0];
    const pos = [tgt[0] + cam.dist * sp * sy, tgt[1] - cam.dist * sp * cy, tgt[2] + cam.dist * cp];
    let fx = tgt[0] - pos[0], fy = tgt[1] - pos[1], fz = tgt[2] - pos[2];
    const fl = Math.hypot(fx, fy, fz) || 1.0;
    fx /= fl; fy /= fl; fz /= fl;

    // Smooth tangent frame even near zenith (Top) and nadir (Bottom)
    let rx = cy, ry = sy, rz = 0.0;
    let ux = ry * fz - rz * fy;
    let uy = rz * fx - rx * fz;
    let uz = rx * fy - ry * fx;
    const ul = Math.hypot(ux, uy, uz) || 1.0;
    ux /= ul; uy /= ul; uz /= ul;

    const dst = 1 - ping;
    gl.bindVertexArray(vao);
    gl.viewport(0, 0, accumW, accumH);

    // Pass 1: Progressive ray-tracing sample into ping-pong FBO
    gl.bindFramebuffer(gl.FRAMEBUFFER, accumFbo[dst]);
    gl.useProgram(traceProg);
    gl.activeTexture(gl.TEXTURE0); gl.bindTexture(gl.TEXTURE_2D, accumTex[ping]);
    gl.uniform1i(gl.getUniformLocation(traceProg, 'uPrev'), 0);
    gl.activeTexture(gl.TEXTURE1); gl.bindTexture(gl.TEXTURE_2D, maskTex);
    gl.uniform1i(gl.getUniformLocation(traceProg, 'uMaskTex'), 1);
    gl.activeTexture(gl.TEXTURE2); gl.bindTexture(gl.TEXTURE_2D, topTex);
    gl.uniform1i(gl.getUniformLocation(traceProg, 'uTopTex'), 2);
    gl.activeTexture(gl.TEXTURE3); gl.bindTexture(gl.TEXTURE_2D, botTex);
    gl.uniform1i(gl.getUniformLocation(traceProg, 'uBotTex'), 3);
    gl.activeTexture(gl.TEXTURE4); gl.bindTexture(gl.TEXTURE_2D, innerTex);
    gl.uniform1i(gl.getUniformLocation(traceProg, 'uInnerTex'), 4);

    gl.uniform2f(gl.getUniformLocation(traceProg, 'uRes'), accumW, accumH);
    gl.uniform2f(gl.getUniformLocation(traceProg, 'uTexSize'), texW, texH);
    gl.uniform2f(gl.getUniformLocation(traceProg, 'uHalfXY'), halfXY[0], halfXY[1]);
    gl.uniform1f(gl.getUniformLocation(traceProg, 'uHalfH'), halfH);
    gl.uniform1f(gl.getUniformLocation(traceProg, 'uGroundZ'), -halfH * 3.4);
    gl.uniform3f(gl.getUniformLocation(traceProg, 'uCamPos'), pos[0], pos[1], pos[2]);
    gl.uniform3f(gl.getUniformLocation(traceProg, 'uCamRight'), rx, ry, rz);
    gl.uniform3f(gl.getUniformLocation(traceProg, 'uCamUp'), ux, uy, uz);
    gl.uniform3f(gl.getUniformLocation(traceProg, 'uCamFwd'), fx, fy, fz);
    gl.uniform1f(gl.getUniformLocation(traceProg, 'uFovTan'), 0.44);
    gl.uniform1i(gl.getUniformLocation(traceProg, 'uSample'), sampleIdx);
    gl.uniform1i(gl.getUniformLocation(traceProg, 'uMaskPreset'), maskPreset);
    gl.uniform1f(gl.getUniformLocation(traceProg, 'uXray'), xray);
    gl.uniform1i(gl.getUniformLocation(traceProg, 'uInnerCount'), innerCount);
    gl.uniform1i(gl.getUniformLocation(traceProg, 'uLinearAccum'), hasHalfFloat ? 1 : 0);
    gl.drawArrays(gl.TRIANGLES, 0, 3);

    // Pass 2: Tone-map & present to screen
    gl.bindFramebuffer(gl.FRAMEBUFFER, null);
    gl.useProgram(dispProg);
    gl.activeTexture(gl.TEXTURE0); gl.bindTexture(gl.TEXTURE_2D, accumTex[dst]);
    gl.uniform1i(gl.getUniformLocation(dispProg, 'uAccum'), 0);
    gl.uniform1i(gl.getUniformLocation(dispProg, 'uLinearAccum'), hasHalfFloat ? 1 : 0);
    gl.drawArrays(gl.TRIANGLES, 0, 3);

    ping = dst;
    sampleIdx++;
    if (cfg.onSpp) cfg.onSpp(sampleIdx, MAX_SPP);
    if (sampleIdx < MAX_SPP) scheduleFrame();
  }

  function scheduleFrame() {
    if (!rafId && active) rafId = requestAnimationFrame(renderStep);
  }

  // Smooth 3D turntable orbit, pan, and wheel zoom
  let mode = 0, lx = 0, ly = 0;
  canvas.addEventListener('contextmenu', e => e.preventDefault());
  canvas.addEventListener('mousedown', e => {
    mode = (e.button === 2 || e.shiftKey) ? 2 : 1;
    lx = e.clientX; ly = e.clientY;
    canvas.classList.add('dragging');
  });
  window.addEventListener('mouseup', () => {
    if (mode) { mode = 0; canvas.classList.remove('dragging'); }
  });
  window.addEventListener('mousemove', e => {
    if (!active || !mode) return;
    const dx = e.clientX - lx, dy = e.clientY - ly;
    lx = e.clientX; ly = e.clientY;
    if (mode === 1) {
      cam.yaw -= dx * 0.007;
      cam.pitch = Math.max(0.03, Math.min(Math.PI - 0.03, cam.pitch - dy * 0.007));
    } else {
      const panScale = cam.dist * 0.0014;
      const cy = Math.cos(cam.yaw), sy = Math.sin(cam.yaw);
      const sgn = Math.cos(cam.pitch) >= 0 ? 1.0 : -1.0;
      cam.tx += (-dx * cy - dy * sy * sgn) * panScale;
      cam.ty += (-dx * sy + dy * cy * sgn) * panScale;
    }
    resetAccum();
  });
  canvas.addEventListener('wheel', e => {
    if (!active) return;
    e.preventDefault();
    const f = e.deltaY < 0 ? 0.88 : 1.136;
    cam.dist = Math.max(0.45, Math.min(8.0, cam.dist * f));
    resetAccum();
  }, { passive: false });

  return {
    setActive(on) {
      active = !!on;
      if (active) resetAccum();
      else if (rafId) { cancelAnimationFrame(rafId); rafId = 0; }
    },
    setView(name) {
      if (name === 'top') { cam.yaw = 0.0; cam.pitch = 0.03; cam.dist = 2.55; cam.tx = 0; cam.ty = 0; }
      else if (name === 'bottom') { cam.yaw = 0.0; cam.pitch = Math.PI - 0.03; cam.dist = 2.55; cam.tx = 0; cam.ty = 0; }
      else { cam.yaw = -0.58; cam.pitch = 0.78; cam.dist = 2.55; cam.tx = 0; cam.ty = 0; }
      resetAccum();
    },
    setMaskPreset(idx) {
      maskPreset = idx | 0;
      resetAccum();
    },
    setXray(v) {
      xray = Math.max(0.0, Math.min(0.85, Number(v) || 0.0));
      resetAccum();
    },
    resize() {
      if (active) resetAccum();
    },
    syncState(state, ui, force) {
      if (!state) return;
      const hiKey = ui.hi ? Array.from(ui.hi).sort((a, b) => a - b).join(',') : '';
      const lvKey = Object.keys(ui.layerVis).sort().map(k => k + ':' + (ui.layerVis[k] ? 1 : 0)).join(',');
      const key = [state.phase, state.pass, state.segments.length, state.vias.length, state.done ? 1 : 0,
                   ui.showPads ? 1 : 0, ui.showVias ? 1 : 0, hiKey, lvKey].join('|');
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
