# SPDX-License-Identifier: AGPL-3.0-or-later
"""Solve captured first-pass video windows with a parallel directional frontier and audit its paths."""
import argparse
import heapq
import hashlib
import json
from pathlib import Path
import struct
import subprocess
import sys

import numpy as np
import wgpu
from wgpu.utils import get_default_device

here=Path(__file__).resolve().parent
sys.path.insert(0,str(here.parent/"forward-batches"))
from replay import Capture

coords=((1,0),(1,1),(0,1),(-1,1),(-1,0),(-1,-1),(0,-1),(1,-1))
inf=0x7f800000
f32=lambda x:struct.unpack("<f",struct.pack("<f",x))[0]
bits=lambda x:struct.unpack("<I",struct.pack("<f",x))[0]
asfloat=lambda x:struct.unpack("<f",struct.pack("<I",x))[0]


class Window:
    def __init__(self,path,band):
        self.job=j=Capture(path,allow_weighted=True)
        graph=j.graph.reshape(j.n,-1)
        self.flags=graph[:,0].copy()
        self.flags[j.seeds]|=2048
        self.plane=j.w*j.h
        self.seeds={int(n):asfloat(g) for n,g in zip(j.seeds,j.seed_costs)}
        self.goals=np.flatnonzero(self.flags&256)
        self.offsets=[dy*j.w+dx for dx,dy in coords]
        self.edges=(j.costs.view("<f4").reshape(j.nl,1,8)+j.bends.view("<f4").reshape(1,9,8))
        if min(j.costs.view("<f4"))<1 or min(j.bends.view("<f4"))<0 or asfloat(j.vc)<=0:
            raise ValueError("window costs do not support the geometric pruning bound")
        packed=[self.flags,graph[:,1]]
        xs=self.goals%j.w; ys=(self.goals%self.plane)//j.w
        bbox=np.array([min(xs),min(ys),max(xs),max(ys),bits(band)],dtype="<u4")
        meta=[np.array([j.w,j.h,j.nl,j.vc],dtype="<u4"),self.edges.view("<u4").ravel(),bbox,
              np.array([j.weighted,len(self.goals)],dtype="<u4"),self.goals.astype("<u4")]
        if j.weighted:
            table_base=sum(map(len,meta))
            bases=np.empty(j.n,dtype="<u4")
            for layer in range(j.nl):
                section=slice(layer*self.plane,(layer+1)*self.plane)
                factors,indices=np.unique(graph[section,2],return_inverse=True)
                if np.any(factors.view("<f4")<1):raise ValueError("unsupported weighted track factor")
                multiplied=factors.view("<f4")[:,None]*j.costs.view("<f4").reshape(j.nl,8)[layer]
                tables=multiplied[:,None,:]+j.bends.view("<f4").reshape(1,9,8)
                bases[section]=table_base+72*indices.ravel()
                words=tables.view("<u4").ravel()
                meta.append(words);table_base+=len(words)
            via=graph[:,3].view("<f4")*np.float32(asfloat(j.vc))
            seeds=np.zeros(j.n,dtype="<u4");seeds[j.seeds]=j.seed_costs
            packed.extend([bases,via.view("<u4"),seeds])
        self.meta=np.concatenate(meta);self.packed=np.concatenate(packed)
        self.graph=graph

    def edge(self,dest,old,d):
        j=self.job
        if d==8:
            return f32(asfloat(j.vc)*asfloat(self.graph[dest,3])) if j.weighted else asfloat(j.vc)
        layer=dest//self.plane
        if not j.weighted:return float(self.edges[layer,min(old,8),d])
        step=asfloat(j.costs[layer*8+d])
        return f32(f32(step*asfloat(self.graph[dest,2]))+asfloat(j.bends[8*min(old,8)+d]))

    def step(self,source,dest,previous):
        j=self.job
        layer=source//self.plane
        if layer!=dest//self.plane:
            if source%self.plane!=dest%self.plane or previous==8:
                raise ValueError("illegal layer change")
            if not (self.flags[source]&1024 and self.flags[dest]&512):
                raise ValueError("via blocked in captured window")
            return 8,self.edge(dest,previous,8)
        delta=(dest%j.w-source%j.w,(dest%self.plane)//j.w-(source%self.plane)//j.w)
        direction=coords.index(delta)
        if not self.flags[source]&(1<<direction):raise ValueError("blocked planar step")
        return direction,self.edge(dest,previous,direction)

    def audit(self,path):
        if not path or path[0] not in self.seeds or path[-1] not in self.goals:
            raise ValueError("candidate endpoints outside the source or goal set")
        if min(path)<0 or max(path)>=self.job.n:raise ValueError("candidate cell outside window")
        g,previous=self.seeds[path[0]],9
        arrivals=[9]
        spaced=True
        for k,(source,dest) in enumerate(zip(path,path[1:])):
            direction,cost=self.step(source,dest,previous)
            if direction==8 and self.job.near!=0xffffffff:
                for i in range(k,max(-1,k-self.job.steps),-1):
                    if arrivals[i]!=8: continue
                    dx=source%self.job.w-path[i]%self.job.w
                    dy=(source%self.plane)//self.job.w-(path[i]%self.plane)//self.job.w
                    if dx*dx+dy*dy<=self.job.near:spaced=False
            g=f32(g+cost);previous=direction;arrivals.append(direction)
        return bits(g),spaced

    def reference_minimum(self):
        # Independent heap on the directional state graph, without via-spacing history.
        heap=[(g,n,9) for n,g in self.seeds.items()];heapq.heapify(heap)
        dist={(n,9):g for n,g in self.seeds.items()}
        flags=list(map(int,self.flags));edges=self.edges.tolist()
        j=self.job; plane=self.plane; via=asfloat(j.vc)
        while heap:
            g,node,old=heapq.heappop(heap)
            if dist[node,old]!=g:continue
            if flags[node]&256:return bits(g)
            layer=node//plane
            def update(dest,d,edge):
                cost=f32(g+edge)
                if cost<dist.get((dest,d),float("inf")):
                    dist[dest,d]=cost;heapq.heappush(heap,(cost,dest,d))
            for d,off in enumerate(self.offsets):
                if flags[node]&(1<<d):
                    dest=node+off
                    update(dest,d,self.edge(dest,old,d) if j.weighted else edges[layer][min(old,8)][d])
            if old!=8 and flags[node]&1024:
                for l in range(j.nl):
                    dest=l*plane+node%plane
                    if l!=layer and flags[dest]&512:update(dest,8,self.edge(dest,old,8) if j.weighted else via)
        return inf

    def reconstruct(self,dist,best):
        goals=[(int(n),int(d)) for n,d in zip(*np.where(dist[self.goals]==best))]
        if not goals: raise ValueError("missing lowest-cost goal")
        row,d=min(goals);node=int(self.goals[row]);path=[node]
        while d!=9:
            target=int(dist[node,d]);layer=node//self.plane
            if d==8:
                sources=[l*self.plane+node%self.plane for l in range(self.job.nl) if l!=layer]
            else:
                sources=[node-self.offsets[d]]
            winners=[]
            for parent in sources:
                if d==8 and not(self.flags[parent]&1024 and self.flags[node]&512):continue
                if d<8 and not self.flags[parent]&(1<<d):continue
                for old in range(10):
                    g=int(dist[parent,old])
                    if g>=target or (d==8 and old==8):continue
                    edge=self.edge(node,old,d)
                    if bits(asfloat(g)+float(edge))==target:winners.append((parent,old))
            if not winners:raise ValueError("missing winning predecessor")
            node,d=min(winners);path.append(node)
        return path[::-1]


class Solver:
    def __init__(self, dominance=False, parked=False):
        self.parked=parked
        self.dev=get_default_device()
        if self.dev.adapter.info["adapter_type"] not in ("IntegratedGPU","DiscreteGPU"):raise ValueError("hardware GPU required")
        module=self.dev.create_shader_module(code=(here/"frontier.wgsl").read_text())
        self.layout=self.dev.create_bind_group_layout(entries=[dict(binding=i,visibility=wgpu.ShaderStage.COMPUTE,
            buffer=dict(type="read-only-storage" if i<2 else "storage")) for i in range(6)])
        layout=self.dev.create_pipeline_layout(bind_group_layouts=[self.layout])
        self.pipelines = {}
        for name in ("init", "freeze", "select_band", "relax", "advance", "select_goal", "recover_path"):
            constants = {}
            if name in ("init", "freeze", "select_band", "relax", "advance"):
                constants["park_deferred"] = float(parked)
            if name == "freeze":
                constants["use_dominance"] = float(dominance)
            self.pipelines[name] = self.dev.create_compute_pipeline(
                layout=layout, compute=dict(module=module, entry_point=name, constants=constants))


    def run(self,w,compact=False):
        dev=self.dev;u=wgpu.BufferUsage;n=w.job.n*10
        b=[dev.create_buffer_with_data(data=v,usage=u.STORAGE) for v in (w.meta,w.packed)]
        b.extend(dev.create_buffer(size=size,usage=u.STORAGE|u.COPY_SRC) for size in (8*n,8*n,56,(16 if self.parked else 4)*n))
        bind=dev.create_bind_group(layout=self.layout,entries=[dict(binding=i,resource=dict(buffer=x,size=x.size)) for i,x in enumerate(b)])
        start=True
        while True:
            enc=dev.create_command_encoder();step=enc.begin_compute_pass();step.set_bind_group(0,bind)
            def run(which,groups):
                step.set_pipeline(self.pipelines[which]);step.dispatch_workgroups(groups)
            if start:run("init",(n+63)//64);start=False
            for _ in range(16):
                run("freeze",min((n+63)//64,128));run("select_band",1);run("relax",min((n+63)//64,128));run("advance",1)
            step.end();dev.queue.submit([enc.finish()])
            rounds,count,_,best,_,peak,visits,_,_,_,active_peak,expanded=map(int,np.frombuffer(dev.queue.read_buffer(b[4],0,48),dtype="<u4"))
            if not count:break
            if rounds>=n:raise ValueError("positive-cost search did not converge")
        if compact:
            enc=dev.create_command_encoder();step=enc.begin_compute_pass();step.set_bind_group(0,bind)
            run("select_goal",max(1,(len(w.goals)*10+63)//64))
            run("recover_path",1)
            step.end();dev.queue.submit([enc.finish()])
            length=int(np.frombuffer(dev.queue.read_buffer(b[3],0,4),dtype="<u4")[0])
            if length>n or (length==0)!=(best==inf):
                raise ValueError("GPU path recovery failed")
            path=(np.frombuffer(dev.queue.read_buffer(b[3],4,4*length),dtype="<u4")[::-1].tolist()
                  if length else [])
        else:
            dist=np.frombuffer(dev.queue.read_buffer(b[2]),dtype="<u4").reshape(n,2)[:,0].reshape(-1,10)
            path=w.reconstruct(dist,best) if best!=inf else []
        for x in b:x.destroy()
        return path,best,rounds,peak,visits,active_peak,expanded


def main():
    p=argparse.ArgumentParser()
    p.add_argument("input",type=Path);p.add_argument("output",type=Path)
    p.add_argument("--band",type=float,default=float("inf"))
    oracle=p.add_mutually_exclusive_group()
    oracle.add_argument("--oracle",action="store_true")
    oracle.add_argument("--oracle-exe",type=Path)
    p.add_argument("--compact",action="store_true")
    p.add_argument("--dominance",action="store_true",help="skip an arrival when a cheaper rival covers every exit")
    p.add_argument("--parked",action="store_true",help="keep deferred states on the device until the active band drains")
    args=p.parse_args();gpu=Solver(args.dominance,args.parked);rows=[]
    if not args.band>0:p.error("band must be positive")
    files=sorted([*args.input.glob('forward-*.bin'),*args.input.glob('w-*.bin')])
    costs=[]
    if args.oracle_exe:
        proc=subprocess.run([args.oracle_exe.resolve(),*files],capture_output=True,text=True,check=True)
        costs=list(map(int,proc.stdout.split()))
        if len(costs)!=len(files):raise ValueError("missing oracle costs")
    for i,file in enumerate(files):
        w=Window(file,args.band);j=w.job
        path,cost,rounds,peak,visits,active_peak,expanded=gpu.run(w,args.compact)
        if (args.oracle and w.reference_minimum()!=cost) or (costs and costs[i]!=cost):raise ValueError(f"CPU directional optimum differs: {file}")
        reference=list(map(int,j.path));cpu_cost,cpu_spaced=w.audit(reference)
        gpu_cost,gpu_spaced=w.audit(path)
        if gpu_cost!=cost or cpu_cost<gpu_cost:raise ValueError(f"wrong cost on {file}")
        rows.append(dict(file=file.name,sha256=hashlib.sha256(file.read_bytes()).hexdigest(),cells=j.n,
                         path_nodes=len(path),result_bytes=(4+4*len(path) if args.compact else 80*j.n),
                         generations=rounds,peak_frontier=peak,frontier_visits=visits,peak_expanded=active_peak,expanded=expanded,
                         cpu_cost_bits=cpu_cost,gpu_cost_bits=cost,cpu_spacing=cpu_spaced,gpu_spacing=gpu_spaced,
                         same_path=path==reference,via_count=sum(a//w.plane!=b//w.plane for a,b in zip(path,path[1:])),
                         path_sha256=hashlib.sha256(np.array(path,dtype="<u4").tobytes()).hexdigest()))
    if not rows:raise ValueError("no input windows")
    args.output.write_text(json.dumps(dict(adapter=dict(gpu.dev.adapter.info),band=None if np.isinf(args.band) else args.band,oracle=bool(args.oracle or args.oracle_exe),compact=args.compact,dominance=args.dominance,parked=args.parked,rows=rows),indent=2)+'\n')
    print(len(rows),'windows;',sum(r['same_path'] for r in rows),'identical paths;',sum(r['gpu_spacing'] for r in rows),'spacing checks passed')
if __name__=='__main__':main()
