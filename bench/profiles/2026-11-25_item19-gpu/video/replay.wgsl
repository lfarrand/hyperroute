// SPDX-License-Identifier: AGPL-3.0-or-later
// Each lane owns the indexed heap for node IDs congruent to its lane mod 64.
// Node IDs are (layer, y, x) in the full, unclipped-to-workgroup window.
struct Site { cost: u32, via: u32, mask: u32 }
struct Node { d: u32, f: u32, pos: u32, closed: u32, h: f32, ew: array<u32,3> }
struct State { done:u32, expanded:u32, ok:u32, exhausted:u32, stop:u32, hash:u32,
               cap:u32, reached:u32, sizes:array<u32,64> }
@group(0) @binding(0) var<storage,read> p:array<u32>; // w,h,layers,goal count,bbox,8 steps/layer,goal IDs
@group(0) @binding(1) var<storage,read> s:array<Site>;
@group(0) @binding(2) var<storage,read_write> a:array<Node>;
@group(0) @binding(3) var<storage,read_write> heap:array<u32>;
@group(0) @binding(4) var<storage,read_write> state:State;
@group(0) @binding(5) var<storage,read_write> result:array<u32>;
const inf=0x7f800000u;
const none=0xffffffffu;
var<workgroup> best_f:atomic<u32>;
var<workgroup> best_id:atomic<u32>;
var<workgroup> selected:u32;
const directions=array<vec2<i32>,8>(vec2(1,0),vec2(1,1),vec2(0,1),vec2(-1,1),
                                    vec2(-1,0),vec2(-1,-1),vec2(0,-1),vec2(1,-1));

fn gaps(u:u32)->vec2<u32> {
    let xy=vec2(u%p[0],u/p[0]%p[1]);
    return max(vec2(p[4],p[5]),xy)-min(vec2(p[6],p[7]),xy);
}
@compute @workgroup_size(64)
fn init(@builtin(global_invocation_id) gid:vec3<u32>) {
    let u=gid.x;
    if u>=arrayLength(&s) { return; }
    let gap=gaps(u);
    a[u].h=f32(min(gap.x,gap.y))*1.4142135623730951f;
    a[u].d=inf; a[u].pos=none; a[u].closed=0u;
    let base=8u+8u*(u/(p[0]*p[1]));
    if s[u].cost!=inf {
        for(var k=0u;k<3u;k++){
            a[u].ew[k]=bitcast<u32>(bitcast<f32>(s[u].cost)*bitcast<f32>(p[base+k]));
        }
    }
}
@compute @workgroup_size(64)
fn finish_h(@builtin(global_invocation_id) gid:vec3<u32>) {
    let u=gid.x;
    if u>=arrayLength(&s) { return; }
    let gap=gaps(u);
    a[u].h+=f32(max(gap.x,gap.y)-min(gap.x,gap.y));
}
fn earlier(x:u32,y:u32)->bool {
    return a[x].f<a[y].f || (a[x].f==a[y].f && x<y);
}
fn place(lane:u32, pos:u32, u:u32) {
    heap[pos*64u+lane]=u; a[u].pos=pos;
}
// Insert or decrease a key. The caller owns u and the corresponding heap.
fn offer(lane:u32,u:u32,d:f32,size:ptr<function,u32>) {
    if bitcast<u32>(d)>=a[u].d { return; }
    a[u].d=bitcast<u32>(d); a[u].f=bitcast<u32>(d+a[u].h); a[u].closed=0u;
    var pos=a[u].pos;
    if pos==none { pos=*size; *size=pos+1u; }
    while pos>0u {
        let parent=(pos-1u)/2u;
        let old=heap[parent*64u+lane];
        if !earlier(u,old) { break; }
        place(lane,pos,old); pos=parent;
    }
    place(lane,pos,u);
}
fn pop(lane:u32,v:u32,size:ptr<function,u32>) {
    *size=*size-1u;
    a[v].pos=none; a[v].closed=1u;
    if *size==0u { return; }
    let last=heap[*size*64u+lane];
    var pos=0u;
    loop {
        var child=2u*pos+1u;
        if child>=*size { break; }
        if child+1u<*size && earlier(heap[(child+1u)*64u+lane],heap[child*64u+lane]) { child++; }
        let old=heap[child*64u+lane];
        if !earlier(old,last) { break; }
        place(lane,pos,old); pos=child;
    }
    place(lane,pos,last);
}
@compute @workgroup_size(64)
fn seed(@builtin(local_invocation_index) lane:u32) {
    var size=0u;
    for(var i=0u;i<p[3];i++){
        let u=p[8u+8u*p[2]+i];
        if u%64u==lane { offer(lane,u,0.0,&size); }
    }
    state.sizes[lane]=size;
    if lane==0u {
        state.done=0u; state.expanded=0u; state.cap=inf;
        state.reached=0u; state.hash=2166136261u;
    }
}
@compute @workgroup_size(64)
fn search(@builtin(local_invocation_index) lane:u32) {
    if lane==0u { selected=state.done; }
    if workgroupUniformLoad(&selected)!=0u { return; }
    var size=state.sizes[lane];
    let plane=p[0]*p[1];
    for(var step=0u;step<256u;step++) {
        if lane==0u { atomicStore(&best_f,inf); atomicStore(&best_id,none); }
        workgroupBarrier();
        var id=none;
        var f=inf;
        if size>0u { id=heap[lane]; f=a[id].f; }
        atomicMin(&best_f,f);
        workgroupBarrier();
        let key=atomicLoad(&best_f);
        if f==key { atomicMin(&best_id,id); }
        workgroupBarrier();
        if lane==0u {
            selected=atomicLoad(&best_id);
            if selected==none || key>=state.cap || state.expanded>=250000u {
                state.done=1u; state.stop=key; state.exhausted=u32(selected==none);
                state.ok=u32(selected!=none || state.reached!=0u); selected=none;
            } else {
                state.expanded++;
                state.hash=((state.hash^selected)*16777619u^key)*16777619u;
                if state.reached==0u && (s[selected].mask & 256u)!=0u {
                    state.reached=1u; state.cap=bitcast<u32>(bitcast<f32>(key)+16.0);
                }
            }
        }
        let v=workgroupUniformLoad(&selected);
        if v==none { break; }
        if v%64u==lane { pop(lane,v,&size); }
        let dv=bitcast<f32>(a[v].d);
        let mask=s[v].mask;
        for(var d=0u;d<8u;d++) {
            if (mask & (1u<<d))==0u { continue; }
            let off=directions[d];
            let u=u32(i32(v)+off.y*i32(p[0])+off.x);
            if u%64u!=lane || (s[u].cost==inf && (s[u].mask&256u)==0u) { continue; }
            let k=select(d%4u,1u,(d&1u)!=0u);
            offer(lane,u,dv+bitcast<f32>(a[v].ew[k]),&size);
        }
        if s[v].via!=inf {
            for(var l=0u;l<p[2];l++) {
                let u=l*plane+v%plane;
                if u!=v && u%64u==lane && (s[u].cost!=inf || (s[u].mask&256u)!=0u) {
                    offer(lane,u,dv+bitcast<f32>(s[v].via),&size);
                }
            }
        }
        storageBarrier();
    }
    state.sizes[lane]=size;
}
@compute @workgroup_size(64)
fn scale(@builtin(global_invocation_id) gid:vec3<u32>) {
    let u=gid.x;
    if u>=arrayLength(&s) { return; }
    if a[u].closed==0u && state.exhausted!=0u { result[u]=inf; return; }
    var lb=bitcast<f32>(a[u].d);
    if a[u].closed==0u { lb=bitcast<f32>(state.stop)-a[u].h; }
    result[u]=bitcast<u32>(lb*0.9999f);
}
@compute @workgroup_size(64)
fn lookup(@builtin(global_invocation_id) gid:vec3<u32>) {
    let u=gid.x;
    if u<arrayLength(&s) && result[u]!=inf {
        result[u]=bitcast<u32>(max(0.0f,bitcast<f32>(result[u])-0.01f));
    }
}
