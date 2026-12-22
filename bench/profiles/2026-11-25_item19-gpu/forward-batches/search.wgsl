// SPDX-License-Identifier: AGPL-3.0-or-later
struct Node { g:u32, parent:u32, dir:u32, since:u32, expanded:u32 }
struct Key { f:u32, node:u32 }
struct Job { w:u32,h:u32,nl:u32,vc:u32,steps:u32,max_near:i32,bend:u32,step:u32,
             seeds:u32,nseeds:u32,graph:u32,base:u32,heap:u32,cap:u32 }
@group(0) @binding(0) var<storage,read> input:array<u32>;
@group(0) @binding(1) var<storage,read> jobs:array<Job>;
@group(0) @binding(2) var<storage,read_write> nodes:array<Node>;
@group(0) @binding(3) var<storage,read_write> heap:array<Key>;
@group(0) @binding(4) var<storage,read_write> results:array<u32>;
const inf=0x7f800000u;
const none=0xffffffffu;
const dirs=array<vec2<i32>,8>(vec2(1,0),vec2(1,1),vec2(0,1),vec2(-1,1),
                             vec2(-1,0),vec2(-1,-1),vec2(0,-1),vec2(1,-1));
const path_limit=1024u;
// HEAP_FUNCTIONS
fn update(j:Job,size:ptr<function,u32>,valid:ptr<function,bool>,c:u32,dest:u32,g:f32,dir:u32,since:u32) {
    let i=j.base+dest;
    if bitcast<u32>(g)>=nodes[i].g { return; }
    if nodes[i].expanded!=0u {
        if since<nodes[i].since { *valid=false; }
        nodes[i].expanded=0u;
    } else { nodes[i].since=since; }
    nodes[i].g=bitcast<u32>(g);nodes[i].parent=c;nodes[i].dir=dir;
    push(j,size,Key(bitcast<u32>(g+bitcast<f32>(input[j.graph+2u*dest+1u])),dest));
}
fn near_via(j:Job,node:u32)->bool {
    let x=i32(node%j.w);let y=i32(node/j.w%j.h);
    var c=node;
    for(var k=0u;k<j.steps && c!=none;k++) {
        let dx=i32(c%j.w)-x;let dy=i32(c/j.w%j.h)-y;
        if nodes[j.base+c].dir==8u && dx*dx+dy*dy<=j.max_near { return true; }
        c=nodes[j.base+c].parent;
    }
    return false;
}
@compute @workgroup_size(64)
fn init(@builtin(global_invocation_id) id:vec3<u32>) {
    if id.x<arrayLength(&nodes) { nodes[id.x]=Node(inf,none,9u,255u,0u); }
}
@compute @workgroup_size(32)
fn search(@builtin(global_invocation_id) id:vec3<u32>) {
    if id.x>=arrayLength(&jobs) { return; }
    let j=jobs[id.x];let out=id.x*(5u+path_limit);
    var size=0u; var taken=0u; var trace=2166136261u;var touched=0u;var found=none;
    var valid=true;
    for(var k=0u;k<j.nseeds;k++) {
        let c=input[j.seeds+k];nodes[j.base+c].g=0u;
        push(j,&size,Key(input[j.graph+2u*c+1u],c));
    }
    let plane=j.w*j.h;
    while size>0u {
        if size+8u+j.nl>j.cap { results[out]=1u;return; }
        let key=pop(j,&size);let c=key.node;let rec=nodes[j.base+c];
        if rec.expanded!=0u { continue; }
        let x=c%j.w;let y=c/j.w%j.h;let layer=c/plane;
        taken++;trace=((trace^c)*16777619u^key.f)*16777619u;
        if x==0u || x+1u==j.w || y==0u || y+1u==j.h { touched=1u; }
        let bits=input[j.graph+2u*c];
        if (bits&256u)!=0u { found=c;break; }
        nodes[j.base+c].expanded=1u;
        let g=bitcast<f32>(rec.g);
        for(var d=0u;d<8u;d++) {
            if (bits&(1u<<d))==0u { continue; }
            let off=dirs[d];let dest=u32(i32(c)+off.y*i32(j.w)+off.x);
            let step=bitcast<f32>(input[j.step+layer*8u+d]);
            let bend=bitcast<f32>(input[j.bend+min(rec.dir,8u)*8u+d]);
            update(j,&size,&valid,c,dest,g+(step+bend),d,min(rec.since+1u,255u));
        }
        if rec.dir!=8u && (bits&1024u)!=0u {
            if !(valid && rec.since>=j.steps) && near_via(j,c) { continue; }
            let ng=g+bitcast<f32>(j.vc);
            for(var l=0u;l<j.nl;l++) {
                let dest=l*plane+c%plane;
                if l!=layer && (input[j.graph+2u*dest]&512u)!=0u { update(j,&size,&valid,c,dest,ng,8u,0u); }
            }
        }
    }
    var len=0u;
    while found!=none {
        if len==path_limit { results[out]=2u;return; }
        results[out+5u+len]=found;len++;found=nodes[j.base+found].parent;
    }
    results[out]=0u;results[out+1u]=taken;results[out+2u]=trace;results[out+3u]=touched;results[out+4u]=len;
}
