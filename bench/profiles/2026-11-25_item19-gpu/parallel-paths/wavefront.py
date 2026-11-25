# SPDX-License-Identifier: AGPL-3.0-or-later
"""Solve captured first-pass video windows with a parallel directional frontier and audit its paths."""
import argparse
import heapq
import hashlib
import json
from pathlib import Path
import struct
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
        self.job=j=Capture(path)
        self.flags=j.graph[::2].copy()
        self.flags[j.seeds]|=2048
        self.plane=j.w*j.h
        self.seeds=set(map(int,j.seeds))
        self.goals=np.flatnonzero(self.flags&256)
        self.offsets=[dy*j.w+dx for dx,dy in coords]
        self.edges=(j.costs.view("<f4").reshape(j.nl,1,8)+j.bends.view("<f4").reshape(1,9,8))
        if min(j.costs.view("<f4"))<1 or min(j.bends.view("<f4"))<0 or asfloat(j.vc)<0:
            raise ValueError("window costs do not support the geometric pruning bound")
        self.packed=np.concatenate((self.flags,j.graph[1::2]))
        xs=self.goals%j.w; ys=(self.goals%self.plane)//j.w
        bbox=np.array([min(xs),min(ys),max(xs),max(ys),bits(band)],dtype="<u4")
        self.meta=np.concatenate((np.array([j.w,j.h,j.nl,j.vc],dtype="<u4"),self.edges.view("<u4").ravel(),bbox))

    def step(self,source,dest,previous):
        j=self.job
        layer=source//self.plane
        if layer!=dest//self.plane:
            assert source%self.plane==dest%self.plane and previous!=8
            assert self.flags[source]&1024 and self.flags[dest]&512
            return 8,asfloat(j.vc)
        delta=(dest%j.w-source%j.w,(dest%self.plane)//j.w-(source%self.plane)//j.w)
        direction=coords.index(delta)
        assert self.flags[source]&(1<<direction)
        return direction,float(self.edges[layer,min(previous,8),direction])

    def audit(self,path):
        assert path and path[0] in self.seeds and path[-1] in self.goals
        g,previous=0.0,9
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
        heap=[(0.0,n,9) for n in self.seeds];heapq.heapify(heap)
        dist={(n,9):0.0 for n in self.seeds}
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
                if flags[node]&(1<<d):update(node+off,d,edges[layer][min(old,8)][d])
            if old!=8 and flags[node]&1024:
                for l in range(j.nl):
                    dest=l*plane+node%plane
                    if l!=layer and flags[dest]&512:update(dest,8,via)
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
                    edge=asfloat(self.job.vc) if d==8 else self.edges[layer,min(old,8),d]
                    if bits(asfloat(g)+float(edge))==target:winners.append((parent,old))
            if not winners:raise ValueError("missing winning predecessor")
            node,d=min(winners);path.append(node)
        return path[::-1]


class Solver:
    def __init__(self):
        self.dev=get_default_device()
        if self.dev.adapter.info["adapter_type"] not in ("IntegratedGPU","DiscreteGPU"):raise ValueError("hardware GPU required")
        module=self.dev.create_shader_module(code=(here/"frontier.wgsl").read_text())
        self.layout=self.dev.create_bind_group_layout(entries=[dict(binding=i,visibility=wgpu.ShaderStage.COMPUTE,
            buffer=dict(type="read-only-storage" if i<2 else "storage")) for i in range(6)])
        layout=self.dev.create_pipeline_layout(bind_group_layouts=[self.layout])
        self.pipelines={k:self.dev.create_compute_pipeline(layout=layout,compute=dict(module=module,entry_point=k))
                        for k in ("init","freeze","select_band","relax","advance")}

    def run(self,w):
        dev=self.dev;u=wgpu.BufferUsage;n=w.job.n*10
        b=[dev.create_buffer_with_data(data=v,usage=u.STORAGE) for v in (w.meta,w.packed)]
        b.extend(dev.create_buffer(size=size,usage=u.STORAGE|u.COPY_SRC) for size in (8*n,8*n,48,4*n))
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
            rounds,count,_,best,_,peak,visits,_,_,_,active_peak,expanded=map(int,np.frombuffer(dev.queue.read_buffer(b[4]),dtype="<u4"))
            if not count:break
            if rounds>=n:raise ValueError("positive-cost search did not converge")
        dist=np.frombuffer(dev.queue.read_buffer(b[2]),dtype="<u4").reshape(n,2)[:,0].reshape(-1,10)
        path=w.reconstruct(dist,best) if best!=inf else []
        for x in b:x.destroy()
        return path,best,rounds,peak,visits,active_peak,expanded


def main():
    p=argparse.ArgumentParser()
    p.add_argument("input",type=Path);p.add_argument("output",type=Path)
    p.add_argument("--band",type=float,default=float("inf"))
    p.add_argument("--oracle",action="store_true")
    args=p.parse_args();gpu=Solver();rows=[]
    if not args.band>0:p.error("band must be positive")
    for file in sorted(args.input.glob('forward-*.bin')):
        w=Window(file,args.band);j=w.job
        path,cost,rounds,peak,visits,active_peak,expanded=gpu.run(w)
        if args.oracle and w.reference_minimum()!=cost:raise ValueError(f"CPU directional optimum differs: {file}")
        reference=list(map(int,j.path));cpu_cost,cpu_spaced=w.audit(reference)
        gpu_cost,gpu_spaced=w.audit(path)
        if gpu_cost!=cost or cpu_cost<gpu_cost:raise ValueError(f"wrong cost on {file}")
        rows.append(dict(file=file.name,sha256=hashlib.sha256(file.read_bytes()).hexdigest(),cells=j.n,
                         generations=rounds,peak_frontier=peak,frontier_visits=visits,peak_expanded=active_peak,expanded=expanded,
                         cpu_cost_bits=cpu_cost,gpu_cost_bits=cost,cpu_spacing=cpu_spaced,gpu_spacing=gpu_spaced,
                         same_path=path==reference,via_count=sum(a//w.plane!=b//w.plane for a,b in zip(path,path[1:])),
                         path_sha256=hashlib.sha256(np.array(path,dtype="<u4").tobytes()).hexdigest()))
    if not rows:raise ValueError("no input windows")
    args.output.write_text(json.dumps(dict(adapter=dict(gpu.dev.adapter.info),band=None if np.isinf(args.band) else args.band,oracle=args.oracle,rows=rows),indent=2)+'\n')
    print(len(rows),'windows;',sum(r['same_path'] for r in rows),'identical paths;',sum(r['gpu_spacing'] for r in rows),'spacing checks passed')
if __name__=='__main__':main()
