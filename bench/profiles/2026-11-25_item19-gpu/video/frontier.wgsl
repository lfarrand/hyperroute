// SPDX-License-Identifier: AGPL-3.0-or-later
// Label-correcting backward distances. Each successful decrease puts its
// destination on the next frontier once, irrespective of arrival order.
struct Site { cost:u32, via:u32, mask:u32 }
struct Node { d:atomic<u32>, gen:atomic<u32>, edge:array<u32,3> }
struct State { generation:u32, count:u32, added:atomic<u32> }
@group(0) @binding(0) var<storage,read> p:array<u32>;
@group(0) @binding(1) var<storage,read> s:array<Site>;
@group(0) @binding(2) var<storage,read_write> a:array<Node>;
@group(0) @binding(3) var<storage,read_write> queues:array<u32>;
@group(0) @binding(4) var<storage,read_write> st:State;
@group(0) @binding(5) var<storage,read_write> field:array<u32>;
const inf=0x7f800000u;
const directions=array<vec2<i32>,8>(vec2(1,0),vec2(1,1),vec2(0,1),vec2(-1,1),
                                    vec2(-1,0),vec2(-1,-1),vec2(0,-1),vec2(1,-1));
@compute @workgroup_size(64)
fn init(@builtin(global_invocation_id) gid:vec3<u32>) {
    let u=gid.x;
    if u>=arrayLength(&s) { return; }
    atomicStore(&a[u].d,select(inf,0u,(s[u].mask&512u)!=0u));
    atomicStore(&a[u].gen,0u);
    if s[u].cost!=inf {
        let base=8u+8u*(u/(p[0]*p[1]));
        for(var k=0u;k<3u;k++) {
            a[u].edge[k]=bitcast<u32>(bitcast<f32>(s[u].cost)*bitcast<f32>(p[base+k]));
        }
    }
    if u<p[3] { queues[u]=p[8u+8u*p[2]+u]; }
    if u==0u { st.generation=0u; st.count=p[3]; atomicStore(&st.added,0u); }
}
fn relax(u:u32,d:f32,weight:u32,offset:u32,generation:u32) {
    if s[u].cost==inf && (s[u].mask&256u)==0u { return; }
    let candidate=bitcast<u32>(d+bitcast<f32>(weight));
    if candidate<atomicMin(&a[u].d,candidate) {
        if atomicExchange(&a[u].gen,generation)!=generation {
            queues[offset+atomicAdd(&st.added,1u)]=u;
        }
    }
}
@compute @workgroup_size(64)
fn frontier(@builtin(global_invocation_id) gid:vec3<u32>, @builtin(num_workgroups) groups:vec3<u32>) {
    let n=arrayLength(&s);
    let plane=p[0]*p[1];
    let current=n*(st.generation&1u);
    let next=n-current;
    for(var i=gid.x;i<st.count;i+=64u*groups.x) {
        let v=queues[current+i];
        let dv=bitcast<f32>(atomicLoad(&a[v].d));
        for(var d=0u;d<8u;d++) {
            if (s[v].mask & (1u<<d))!=0u {
                let off=directions[d];
                let u=u32(i32(v)+off.y*i32(p[0])+off.x);
                let k=select(d%4u,1u,(d&1u)!=0u);
                relax(u,dv,a[v].edge[k],next,st.generation+1u);
            }
        }
        if s[v].via!=inf {
            for(var l=0u;l<p[2];l++) {
                let u=l*plane+v%plane;
                if u!=v { relax(u,dv,s[v].via,next,st.generation+1u); }
            }
        }
    }
}
@compute @workgroup_size(1)
fn advance() {
    if st.count!=0u {
        st.generation++;
        st.count=atomicExchange(&st.added,0u);
    }
}
@compute @workgroup_size(64)
fn export_field(@builtin(global_invocation_id) gid:vec3<u32>) {
    if gid.x<arrayLength(&s) { field[gid.x]=atomicLoad(&a[gid.x].d); }
}
