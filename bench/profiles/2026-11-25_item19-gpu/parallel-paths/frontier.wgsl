// SPDX-License-Identifier: AGPL-3.0-or-later
// One GPU lane per expanding (cell, incoming direction). Costs have nonnegative binary32 bits.
struct Label { cost:atomic<u32>, queued:atomic<u32> }
struct State { generation:u32, count:atomic<u32>, added:atomic<u32>, best:atomic<u32>, limit:u32, peak:u32, visits:u32, minimum:atomic<u32>, band_end:u32, expanding:atomic<u32>, active_peak:u32, expanded:u32, waiting:atomic<u32>, resume_wait:u32 }
@group(0) @binding(0) var<storage,read> params:array<u32>;
@group(0) @binding(1) var<storage,read> graph:array<u32>;
@group(0) @binding(2) var<storage,read_write> labels:array<Label>;
@group(0) @binding(3) var<storage,read_write> queues:array<u32>;
@group(0) @binding(4) var<storage,read_write> st:State;
@group(0) @binding(5) var<storage,read_write> frozen:array<u32>;
override use_dominance:bool=false;
override park_deferred:bool=false;
const inf=0x7f800000u;
const steps=array<vec2<i32>,8>(vec2(1,0),vec2(1,1),vec2(0,1),vec2(-1,1),vec2(-1,0),vec2(-1,-1),vec2(0,-1),vec2(1,-1));

fn weighted()->bool {return params[9u+72u*params[2]]!=0u;}
fn track_edge(dest:u32,old:u32,d:u32)->u32 {
    var base=4u+72u*(dest/(params[0]*params[1]));
    if weighted(){base=graph[2u*(arrayLength(&labels)/10u)+dest];}
    return params[base+8u*min(8u,old)+d];
}
fn via_edge(dest:u32)->u32 {
    if weighted(){return graph[3u*(arrayLength(&labels)/10u)+dest];}
    return params[3];
}
@compute @workgroup_size(64)
fn init(@builtin(global_invocation_id) idx:vec3<u32>){
    let i=idx.x;
    if i>=arrayLength(&labels) {return;}
    let bits=graph[i/10u];
    let seed=i%10u==9u && (bits&2048u)!=0u;
    var g=0u;
    if seed && weighted(){g=graph[4u*(arrayLength(&labels)/10u)+i/10u];}
    atomicStore(&labels[i].cost,select(inf,g,seed));
    atomicStore(&labels[i].queued,0u);
    if park_deferred {frozen[3u*arrayLength(&labels)+i]=inf;}
    if seed { queues[atomicAdd(&st.count,1u)]=i; }
    if i==0u { st.generation=0u; st.limit=inf; atomicStore(&st.best,inf); atomicStore(&st.minimum,inf); }
}
// Labels are stable throughout freeze. Compare the rounded price of every legal exit
// before skipping an arrival. Strict (cost, direction) order prevents mutual suppression.
fn dominated(id:u32, cost:u32)->bool {
    let node=id/10u;
    let dir=id%10u;
    let flags=graph[node];
    if (flags&256u)!=0u {return false;}
    var rival=dir;
    var cheapest=cost;
    for(var old=0u;old<10u;old++){
        if old==8u && dir!=8u && (flags&1024u)!=0u {continue;}
        let other=atomicLoad(&labels[10u*node+old].cost);
        if other<cheapest || (other==cheapest && old<rival) {cheapest=other;rival=old;}
    }
    if rival==dir {return false;}
    // A via has the same destination price for each eligible arrival.
    for(var d=0u;d<8u;d++){
        if (flags&(1u<<d))==0u {continue;}
        let dest=u32(i32(node)+steps[d].y*i32(params[0])+steps[d].x);
        let ours=bitcast<f32>(cost)+bitcast<f32>(track_edge(dest,dir,d));
        let theirs=bitcast<f32>(cheapest)+bitcast<f32>(track_edge(dest,rival,d));
        if theirs>ours {return false;}
    }
    return true;
}
@compute @workgroup_size(64)
fn freeze(@builtin(global_invocation_id) idx:vec3<u32>, @builtin(num_workgroups) groups:vec3<u32>){
    let size=arrayLength(&labels);
    let base=(st.generation&1u)*size;
    for(var j=idx.x;j<atomicLoad(&st.count);j+=64u*groups.x) {
        var id:u32;
        if park_deferred && st.resume_wait!=0u {
            id=frozen[2u*size+j];
            frozen[size+id]=0u;
            queues[base+j]=id;
        } else {id=queues[base+j];}
        let g=atomicLoad(&labels[id].cost);
        if park_deferred && frozen[3u*size+id]<=g {frozen[j]=inf;continue;}
        if use_dominance && dominated(id,g) {frozen[j]=inf;continue;}
        frozen[j]=g;
        if park_deferred && st.generation!=0u && st.resume_wait==0u {continue;}
        let h=bitcast<f32>(graph[arrayLength(&labels)/10u+id/10u]);
        atomicMin(&st.minimum,bitcast<u32>(bitcast<f32>(g)+h));
    }
}
@compute @workgroup_size(1)
fn select_band() {
    if park_deferred && st.generation!=0u && st.resume_wait==0u {return;}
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
        if frozen[j]==inf {continue;}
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
            if bitcast<u32>(g+h)>st.band_end {
                if park_deferred {
                    // Each source appears once in this generation. Keep one waiting slot
                    // per label even if an improvement queues it again in a later round.
                    if frozen[states+id]==0u {
                        frozen[states+id]=1u;
                        frozen[2u*states+atomicAdd(&st.waiting,1u)]=id;
                    }
                } else {enqueue(id,states-base,st.generation+1u);}
                continue;
            }
        }
        if park_deferred {frozen[3u*states+id]=frozen[j];}
        atomicAdd(&st.expanding,1u);
        let layer=node/plane;
        for(var d=0u;d<8u;d++){
            if (bits&(1u<<d))==0u {continue;}
            let dest=u32(i32(node)+steps[d].y*i32(params[0])+steps[d].x);
            offer(10u*dest+d,g,track_edge(dest,dir,d),states-base,st.generation+1u);
        }
        if dir!=8u && (bits&1024u)!=0u {
            for(var l=0u;l<params[2];l++){
                let dest=l*plane+node%plane;
                if l!=layer && (graph[dest]&512u)!=0u {
                    offer(10u*dest+8u,g,via_edge(dest),states-base,st.generation+1u);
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
        var count_next=atomicExchange(&st.added,0u);
        if park_deferred {
            st.resume_wait=0u;
            if count_next==0u {
                count_next=atomicExchange(&st.waiting,0u);
                st.resume_wait=select(0u,1u,count_next!=0u);
            }
        }
        atomicStore(&st.count,count_next);
    }
}

// After convergence select the least (goal cell, direction) attaining the optimum.
@compute @workgroup_size(64)
fn select_goal(@builtin(global_invocation_id) idx:vec3<u32>) {
    let start=10u+72u*params[2];
    if idx.x>=10u*params[start] || st.limit==inf {return;}
    let id=10u*params[start+1u+idx.x/10u]+idx.x%10u;
    if atomicLoad(&labels[id].cost)==st.limit {atomicMin(&st.minimum,id);}
}
fn predecessor(parent:u32,old:u32,want:u32,edge:u32)->bool {
    let g=atomicLoad(&labels[10u*parent+old].cost);
    return g<want && bitcast<u32>(bitcast<f32>(g)+bitcast<f32>(edge))==want;
}
@compute @workgroup_size(1)
fn recover_path() {
    queues[0]=0u;
    if st.limit==inf {return;}
    let plane=params[0]*params[1];
    var id=atomicLoad(&st.minimum);
    var length=0u;
    loop {
        if id>=arrayLength(&labels) || length>=arrayLength(&labels) {break;}
        let node=id/10u; let dir=id%10u; let layer=node/plane;
        length++; queues[length]=node;
        if dir==9u && (graph[node]&2048u)!=0u {queues[0]=length;return;}
        let want=atomicLoad(&labels[id].cost);
        var best=0xffffffffu;
        if dir<8u {
            let xy=vec2<i32>(i32(node%params[0]),i32((node%plane)/params[0]))-steps[dir];
            if all(xy>=vec2<i32>(0)) && xy.x<i32(params[0]) && xy.y<i32(params[1]) {
                let parent=layer*plane+u32(xy.y)*params[0]+u32(xy.x);
                if (graph[parent]&(1u<<dir))!=0u {
                    for(var old=0u;old<10u;old++){
                        let edge=track_edge(node,old,dir);
                        if predecessor(parent,old,want,edge) {best=10u*parent+old;break;}
                    }
                }
            }
        } else if dir==8u && (graph[node]&512u)!=0u {
            for(var l=0u;l<params[2];l++){
                let parent=l*plane+node%plane;
                if l==layer || (graph[parent]&1024u)==0u {continue;}
                for(var old=0u;old<10u;old++){
                    if old!=8u && predecessor(parent,old,want,via_edge(node)) {
                        best=min(best,10u*parent+old);break;
                    }
                }
            }
        }
        id=best;
    }
    queues[0]=0xffffffffu;
}
