// SPDX-License-Identifier: AGPL-3.0-or-later
// One GPU lane per expanding (cell, incoming direction). Costs have nonnegative binary32 bits.
struct Label { cost:atomic<u32>, queued:atomic<u32> }
struct State { generation:u32, count:atomic<u32>, added:atomic<u32>, best:atomic<u32>, limit:u32, peak:u32, visits:u32, minimum:atomic<u32>, band_end:u32, expanding:atomic<u32>, active_peak:u32, expanded:u32 }
@group(0) @binding(0) var<storage,read> params:array<u32>;
@group(0) @binding(1) var<storage,read> graph:array<u32>;
@group(0) @binding(2) var<storage,read_write> labels:array<Label>;
@group(0) @binding(3) var<storage,read_write> queues:array<u32>;
@group(0) @binding(4) var<storage,read_write> st:State;
@group(0) @binding(5) var<storage,read_write> frozen:array<u32>;
const inf=0x7f800000u;
const steps=array<vec2<i32>,8>(vec2(1,0),vec2(1,1),vec2(0,1),vec2(-1,1),vec2(-1,0),vec2(-1,-1),vec2(0,-1),vec2(1,-1));

@compute @workgroup_size(64)
fn init(@builtin(global_invocation_id) idx:vec3<u32>){
    let i=idx.x;
    if i>=arrayLength(&labels) {return;}
    let bits=graph[i/10u];
    let seed=i%10u==9u && (bits&2048u)!=0u;
    atomicStore(&labels[i].cost,select(inf,0u,seed));
    atomicStore(&labels[i].queued,0u);
    if seed { queues[atomicAdd(&st.count,1u)]=i; }
    if i==0u { st.generation=0u; st.limit=inf; atomicStore(&st.best,inf); atomicStore(&st.minimum,inf); }
}
@compute @workgroup_size(64)
fn freeze(@builtin(global_invocation_id) idx:vec3<u32>, @builtin(num_workgroups) groups:vec3<u32>){
    let base=(st.generation&1u)*arrayLength(&labels);
    for(var j=idx.x;j<atomicLoad(&st.count);j+=64u*groups.x) {
        let id=queues[base+j];
        let g=atomicLoad(&labels[id].cost);
        frozen[j]=g;
        let h=bitcast<f32>(graph[arrayLength(&labels)/10u+id/10u]);
        atomicMin(&st.minimum,bitcast<u32>(bitcast<f32>(g)+h));
    }
}
@compute @workgroup_size(1)
fn select_band() {
    let width=params[8u+72u*params[2]];
    let lowest=bitcast<f32>(atomicExchange(&st.minimum,inf));
    st.band_end=select(bitcast<u32>(lowest+bitcast<f32>(width)),inf,width==inf);
}
fn enqueue(id:u32,next:u32,gen:u32) {
    if atomicExchange(&labels[id].queued,gen)!=gen {queues[next+atomicAdd(&st.added,1u)]=id;}
}
fn offer(id:u32,g:f32,edge:u32,next:u32,gen:u32){
    let cost=bitcast<u32>(g+bitcast<f32>(edge));
    if cost>st.limit {return;}
    if cost<atomicMin(&labels[id].cost,cost) {
        if(graph[id/10u]&256u)!=0u {atomicMin(&st.best,cost);}
        enqueue(id,next,gen);
    }
}
@compute @workgroup_size(64)
fn relax(@builtin(global_invocation_id) idx:vec3<u32>, @builtin(num_workgroups) groups:vec3<u32>){
    let states=arrayLength(&labels);
    let base=(st.generation&1u)*states;
    let plane=params[0]*params[1];
    for(var j=idx.x;j<atomicLoad(&st.count);j+=64u*groups.x){
        let id=queues[base+j]; let node=id/10u; let dir=id%10u;
        let g=bitcast<f32>(frozen[j]); let bits=graph[node];
        if (bits&256u)!=0u {atomicMin(&st.best,frozen[j]);continue;}
        if frozen[j]>=st.limit {continue;}
        let tail=4u+72u*params[2];
        if(params[tail+4u]!=inf){
            let x=i32(node%params[0]); let y=i32((node%plane)/params[0]);
            let dx=max(0,max(i32(params[tail])-x,x-i32(params[tail+2u])));
            let dy=max(0,max(i32(params[tail+1u])-y,y-i32(params[tail+3u])));
            if st.limit<0x4b000000u && floor(g)+f32(max(dx,dy))>bitcast<f32>(st.limit) {continue;}
            let h=bitcast<f32>(graph[states/10u+node]);
            if bitcast<u32>(g+h)>st.band_end {enqueue(id,states-base,st.generation+1u);continue;}
        }
        atomicAdd(&st.expanding,1u);
        let layer=node/plane;
        for(var d=0u;d<8u;d++){
            if (bits&(1u<<d))==0u {continue;}
            let dest=u32(i32(node)+steps[d].y*i32(params[0])+steps[d].x);
            offer(10u*dest+d,g,params[4u+72u*layer+8u*min(8u,dir)+d],states-base,st.generation+1u);
        }
        if dir!=8u && (bits&1024u)!=0u {
            for(var l=0u;l<params[2];l++){
                let dest=l*plane+node%plane;
                if l!=layer && (graph[dest]&512u)!=0u {
                    offer(10u*dest+8u,g,params[3],states-base,st.generation+1u);
                }
            }
        }
    }
}
@compute @workgroup_size(1)
fn advance(){
    let count=atomicLoad(&st.count);
    if count!=0u {
        let expanding=atomicExchange(&st.expanding,0u);
        st.active_peak=max(st.active_peak,expanding); st.expanded+=expanding;
        st.peak=max(st.peak,count); st.visits+=count;
        st.limit=atomicLoad(&st.best); st.generation++;
        atomicStore(&st.count,atomicExchange(&st.added,0u));
    }
}
