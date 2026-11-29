// SPDX-License-Identifier: AGPL-3.0-or-later
// Each lane owns a search with a private part of the storage buffers.
struct Node { g:u32, parent:u32, goal:u32 }
struct Key { f:u32, node:u32 }
struct Job {
    x0:u32,y0:u32,x1:u32,y1:u32, lx:u32,ly:u32,lw:u32,lh:u32,
    gx0:u32,gy0:u32,gx1:u32,gy1:u32, via:u32,via_bits:u32,
    seeds:u32,nseeds:u32,goals:u32,ngoals:u32, base:u32,heap:u32,cap:u32,padding:u32
}
@group(0) @binding(0) var<storage,read> board:array<u32>;
@group(0) @binding(1) var<storage,read> jobs:array<Job>;
@group(0) @binding(2) var<storage,read> lists:array<u32>;
@group(0) @binding(3) var<storage,read_write> nodes:array<Node>;
@group(0) @binding(4) var<storage,read_write> heap:array<Key>;
@group(0) @binding(5) var<storage,read_write> results:array<u32>;
const dirs=array<vec2<i32>,8>(vec2(1,0),vec2(1,1),vec2(0,1),vec2(-1,1),
                             vec2(-1,0),vec2(-1,-1),vec2(0,-1),vec2(1,-1));
const inf=0x7f800000u;
const none=0xffffffffu;
const path_limit=1024u;
fn before(a:Key,b:Key)->bool { return a.f<b.f || (a.f==b.f && a.node<b.node); }
fn push(j:Job,size:ptr<function,u32>,k:Key) {
    var i=*size;
    *size=i+1;
    loop {
        if i==0u { break; }
        let p=(i-1u)/2u;
        if !before(k,heap[j.heap+p]) { break; }
        heap[j.heap+i]=heap[j.heap+p];
        i=p;
    }
    heap[j.heap+i]=k;
}
fn pop(j:Job,size:ptr<function,u32>)->Key {
    let best=heap[j.heap];
    *size=*size-1u;
    let end=heap[j.heap+*size];
    var i=0u;
    loop {
        var c=2u*i+1u;
        if c>=*size { break; }
        if c+1u<*size && before(heap[j.heap+c+1u],heap[j.heap+c]) { c++; }
        if !before(heap[j.heap+c],end) { break; }
        heap[j.heap+i]=heap[j.heap+c];
        i=c;
    }
    heap[j.heap+i]=end;
    return best;
}
fn index_of(j:Job,c:u32)->u32 {
    let w=board[0]; let h=board[1];
    return j.base+(c/(w*h)*j.lh+c/w%h-j.ly)*j.lw+c%w-j.lx;
}
fn heuristic(j:Job,x:u32,y:u32)->f32 {
    let dx=max(max(j.gx0,x)-x,max(j.gx1,x)-j.gx1);
    let dy=max(max(j.gy0,y)-y,max(j.gy1,y)-j.gy1);
    return bitcast<f32>(board[3u+board[0]*board[1]*board[2]+dy*board[0]+dx]);
}
fn relax(j:Job,size:ptr<function,u32>,source:u32,dest:u32,x:u32,y:u32,g:f32) {
    let i=index_of(j,dest);
    if (board[3u+dest]==0u && nodes[i].goal==0u) || bitcast<u32>(g)>=nodes[i].g { return; }
    nodes[i].g=bitcast<u32>(g);
    nodes[i].parent=source;
    push(j,size,Key(bitcast<u32>(g+heuristic(j,x,y)),dest));
}
@compute @workgroup_size(32)
fn init(@builtin(global_invocation_id) id:vec3<u32>) {
    if id.x<arrayLength(&nodes) { nodes[id.x]=Node(inf,none,0u); }
}
@compute @workgroup_size(32)
fn search(@builtin(global_invocation_id) id:vec3<u32>) {
    if id.x>=arrayLength(&jobs) { return; }
    let j=jobs[id.x];let w=board[0];let h=board[1];let nl=board[2];let plane=w*h;
    let out=id.x*(path_limit+4u);
    for(var k=0u;k<j.ngoals;k++) { nodes[index_of(j,lists[j.goals+k])].goal=1u; }
    var size=0u;
    for(var k=0u;k<j.nseeds;k++) {
        let c=lists[j.seeds+k];let i=index_of(j,c);
        if nodes[i].g!=inf { continue; }
        nodes[i].g=0u;
        push(j,&size,Key(bitcast<u32>(heuristic(j,c%w,c/w%h)),c));
    }
    var trace=2166136261u;var expanded=0u;var found=none;
    while size>0u {
        if size+8u+nl>j.cap { results[out]=1u;return; }
        let k=pop(j,&size);let c=k.node;let i=index_of(j,c);let g=bitcast<f32>(nodes[i].g);
        let x=c%w;let y=c/w%h;let layer=c/plane;
        if bitcast<f32>(k.f)>g+heuristic(j,x,y)+1e-4f { continue; }
        expanded++;trace=(trace^c)*16777619u;
        if nodes[i].goal!=0u { found=c;break; }
        for(var d=0u;d<8u;d++) {
            let xy=vec2<i32>(i32(x),i32(y))+dirs[d];
            if xy.x<i32(j.x0) || xy.y<i32(j.y0) || xy.x>i32(j.x1) || xy.y>i32(j.y1) { continue; }
            let nc=(layer*h+u32(xy.y))*w+u32(xy.x);
            relax(j,&size,c,nc,u32(xy.x),u32(xy.y),g+select(1.0f,1.4142135623730951f,(d&1u)!=0u));
        }
        if j.via!=0u && board[3u+c]!=0u {
            for(var l=0u;l<nl;l++) {
                if l!=layer { relax(j,&size,c,l*plane+c%plane,x,y,g+bitcast<f32>(j.via_bits)); }
            }
        }
    }
    var count=0u;
    while found!=none {
        if count==path_limit { results[out]=2u;return; }
        results[out+4u+count]=found;count++;
        found=nodes[index_of(j,found)].parent;
    }
    results[out]=0u;results[out+1u]=expanded;results[out+2u]=trace;results[out+3u]=count;
}
