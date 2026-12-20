# SPDX-License-Identifier: AGPL-3.0-or-later
"""Replay independent real corridor queries in their original batch groups and an optimistic aggregate."""
import argparse
from collections import defaultdict
from dataclasses import dataclass
import hashlib
import json
from pathlib import Path
import subprocess
from time import perf_counter

import numpy as np
import wgpu
from wgpu.utils import get_default_device


@dataclass
class Query:
    batch:int
    net:int
    clip:tuple
    via:int
    via_bits:int
    expansions:int
    trace:int
    peak:int
    seeds:np.ndarray
    goals:np.ndarray
    path:np.ndarray


def read_capture(path):
    words=np.fromfile(path, dtype="<u4")
    magic,w,h,nl,_=map(int,words[:5])
    if magic != 0x434f5231: raise ValueError("Bad capture")
    end=5+w*h*(nl+1)
    board=np.concatenate((np.array([w,h,nl],dtype="<u4"),words[5:end]))
    jobs=[]
    while end<len(words):
        batch,net,x0,y0,x1,y1,via,via_bits,exp,trace,peak=map(int,words[end:end+11])
        end+=11
        lists=[]
        for _ in range(3):
            count=int(words[end]); end+=1
            lists.append(words[end:end+count]);end+=count
        if end>len(words): raise ValueError("Truncated capture")
        jobs.append(Query(batch,net,(x0,y0,x1,y1),via,via_bits,exp,trace,peak,*lists))
    return board,jobs


class Replay:
    def __init__(self,board):
        self.w,self.h,self.layers=map(int,board[:3])
        start=perf_counter()
        self.dev=get_default_device()
        self.info=dict(self.dev.adapter.info)
        if self.info["adapter_type"] not in ("IntegratedGPU","DiscreteGPU"): raise RuntimeError(self.info)
        self.queue=self.dev.queue
        usage=wgpu.BufferUsage
        self.board=self.dev.create_buffer_with_data(data=board,usage=usage.STORAGE)
        layout=self.dev.create_bind_group_layout(entries=[
            dict(binding=i,visibility=wgpu.ShaderStage.COMPUTE,buffer=dict(type="read-only-storage" if i<3 else "storage"))
            for i in range(6)])
        pipe_layout=self.dev.create_pipeline_layout(bind_group_layouts=[layout])
        shader=self.dev.create_shader_module(code=Path(__file__).with_name("search.wgsl").read_text())
        self.pipes=[self.dev.create_compute_pipeline(layout=pipe_layout,compute=dict(module=shader,entry_point=name))
                    for name in ("init","search")]
        self.layout=layout
        self.setup_ms=1000*(perf_counter()-start)

    def run(self,jobs):
        start=perf_counter()
        meta=[]; lists=[];nnode=0;nheap=0
        for j in jobs:
            x0,y0,x1,y1=j.clip
            # Include seeds and goals outside the clipped search. Goal bounds in h use all goals.
            xs=j.goals%self.w;ys=j.goals//self.w%self.h
            gx0,gy0,gx1,gy1=map(int,(xs.min(),ys.min(),xs.max(),ys.max()))
            sx=j.seeds%self.w;sy=j.seeds//self.w%self.h
            lx=min(x0,gx0,int(sx.min()));ly=min(y0,gy0,int(sy.min()))
            lw=max(x1,gx1,int(sx.max()))-lx+1;lh=max(y1,gy1,int(sy.max()))-ly+1
            n=lw*lh*self.layers
            cap=max(64,2*n+len(j.seeds)+self.layers+8)
            s=len(lists); lists.extend(j.seeds);g=len(lists);lists.extend(j.goals)
            meta.append([*j.clip,lx,ly,lw,lh,gx0,gy0,gx1,gy1,j.via,j.via_bits,s,len(j.seeds),g,len(j.goals),nnode,nheap,cap,0])
            nnode+=n;nheap+=cap
        usage=wgpu.BufferUsage
        buffers=[self.board]
        for data in (np.array(meta,dtype="<u4"),np.array(lists,dtype="<u4")):
            buffers.append(self.dev.create_buffer_with_data(data=data,usage=usage.STORAGE))
        for size in [nnode*12,nheap*8,len(jobs)*1028*4]:
            buffers.append(self.dev.create_buffer(size=size,usage=usage.STORAGE|usage.COPY_SRC))
        group=self.dev.create_bind_group(layout=self.layout,entries=[
            dict(binding=i,resource=dict(buffer=b,size=b.size)) for i,b in enumerate(buffers)])
        enc=self.dev.create_command_encoder();step=enc.begin_compute_pass();step.set_bind_group(0,group)
        for pipeline,count in zip(self.pipes,[nnode,len(jobs)]):
            step.set_pipeline(pipeline);step.dispatch_workgroups((count+31)//32)
        step.end();self.queue.submit([enc.finish()])
        res=np.frombuffer(self.queue.read_buffer(buffers[-1]),dtype="<u4").reshape(-1,1028)
        for b in buffers[1:]: b.destroy()
        ms=1000*(perf_counter()-start)
        for j,row in zip(jobs,res):
            status,exp,trace,length=map(int,row[:4])
            if (status,exp,trace,length)!=(0,j.expansions,j.trace,len(j.path)) or not np.array_equal(j.path,row[4:4+length]):
                raise ValueError(f"batch {j.batch} net {j.net}: got {tuple(row[:4])}, expected {(0,j.expansions,j.trace,len(j.path))}")
        return ms


def main():
    parser=argparse.ArgumentParser()
    parser.add_argument("capture",type=Path)
    parser.add_argument("--cpu",type=Path)
    parser.add_argument("--output",type=Path)
    args=parser.parse_args()
    board,jobs=read_capture(args.capture)
    gpu=Replay(board)
    groups=defaultdict(list)
    for j in jobs: groups[j.batch].append(j)
    if args.cpu is None:
        for batch in groups.values(): gpu.run(batch)
        gpu.run(jobs)
        print(f"{len(jobs)} queries matched in {len(groups)} batches and one aggregate")
        return
    if args.output is None: parser.error("--output is required with --cpu")
    data=dict(adapter=gpu.info,setup_ms=gpu.setup_ms,capture_sha256=hashlib.sha256(args.capture.read_bytes()).hexdigest(),
              jobs=len(jobs),expansions=sum(j.expansions for j in jobs),group_sizes=[len(g) for g in groups.values()],rounds=[])
    with subprocess.Popen([args.cpu.resolve(),args.capture],stdin=subprocess.PIPE,stdout=subprocess.PIPE,text=True) as proc:
        if proc.stdout.readline().strip()!="ready": raise RuntimeError("CPU replay did not load")
        for rnd in range(6):
            modes=["cpu","original","aggregate"]
            order=modes[rnd%3:]+modes[:rnd%3]
            sample=dict(round=rnd,order=order)
            for mode in order:
                if mode=="cpu":
                    proc.stdin.write("run\n");proc.stdin.flush()
                    sample[mode]=float(proc.stdout.readline())
                elif mode=="original":
                    sample[mode]=sum(gpu.run(batch) for batch in groups.values())
                else:
                    sample[mode]=gpu.run(jobs)
            data["rounds"].append(sample)
            print(sample,flush=True)
        proc.stdin.close()
        if proc.wait()!=0: raise RuntimeError("CPU failed checks")
    args.output.write_text(json.dumps(data,indent=2)+"\n")


if __name__=="__main__": main()
