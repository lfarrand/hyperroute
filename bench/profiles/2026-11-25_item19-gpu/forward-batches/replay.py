# SPDX-License-Identifier: AGPL-3.0-or-later
"""Replay first-pass fine A* windows and compare the settlement order, boundary flag and path."""
import argparse
from collections import defaultdict
import json
from pathlib import Path
import subprocess
from time import perf_counter
import numpy as np
import wgpu
from wgpu.utils import get_default_device

HERE=Path(__file__).resolve().parent


class Capture:
    def __init__(self,path,allow_weighted=False):
        v=np.fromfile(path,dtype="<u4")
        magic,self.w,self.h,self.nl,self.batch,self.net,self.vc,self.steps,self.near=map(int,v[:9])
        self.weighted=magic==0x46574432 and allow_weighted
        if not self.weighted and magic!=0x46574431: raise ValueError("invalid forward capture")
        self.bends=v[9:81]; i=81+8*self.nl;self.costs=v[81:i]
        n=int(v[i]);i+=1
        if self.weighted:
            start=v[i:i+2*n].reshape(n,2);i+=2*n
            self.seeds,self.seed_costs=start.T
        else:
            self.seeds=v[i:i+n];i+=n
            self.seed_costs=np.zeros(n,dtype="<u4")
        self.n=self.w*self.h*self.nl
        words=(4 if self.weighted else 2)*self.n
        self.graph=v[i:i+words];i+=words
        self.taken,self.trace,self.edge,n=map(int,v[i:i+4]);self.path=v[i+4:]
        if len(self.path)!=n:raise ValueError("wrong path length")


class GPU:
    def __init__(self):
        start=perf_counter()
        self.device=get_default_device();self.info=dict(self.device.adapter.info)
        if self.info["adapter_type"] not in ("IntegratedGPU","DiscreteGPU"): raise RuntimeError(self.info)
        heap=(HERE.parent/"corridor-batches/search.wgsl").read_text()
        heap=heap[heap.index("fn before("):heap.index("fn index_of(")]
        code=(HERE/"search.wgsl").read_text().replace("// HEAP_FUNCTIONS",heap)
        module=self.device.create_shader_module(code=code)
        self.layout=self.device.create_bind_group_layout(entries=[
            dict(binding=i,visibility=wgpu.ShaderStage.COMPUTE,buffer=dict(type="read-only-storage" if i<2 else "storage"))
            for i in range(5)])
        layout=self.device.create_pipeline_layout(bind_group_layouts=[self.layout])
        self.pipes=[self.device.create_compute_pipeline(layout=layout,compute=dict(module=module,entry_point=k))
                    for k in ["init","search"]]
        self.setup_ms=1000*(perf_counter()-start)

    def run(self,jobs):
        start=perf_counter()
        data=[];heads=[];pos=0;nodes=0;heap=0
        for j in jobs:
            offsets=[]
            for part in [j.bends,j.costs,j.seeds,j.graph]:
                offsets.append(pos);data.append(part);pos+=len(part)
            cap=2*j.n+len(j.seeds)+j.nl+8
            heads.append([j.w,j.h,j.nl,j.vc,j.steps,j.near,*offsets[:3],len(j.seeds),offsets[3],nodes,heap,cap])
            nodes+=j.n;heap+=cap
        dev=self.device;usage=wgpu.BufferUsage
        bufs=[dev.create_buffer_with_data(data=typed,usage=usage.STORAGE)
              for typed in (np.concatenate(data),np.array(heads,dtype="<u4"))]
        for size in (nodes*20,heap*8,len(jobs)*1029*4):
            bufs.append(dev.create_buffer(size=size,usage=usage.STORAGE|usage.COPY_SRC))
        bindings=dev.create_bind_group(layout=self.layout,entries=[
            dict(binding=i,resource=dict(buffer=b,size=b.size)) for i,b in enumerate(bufs)])
        encode=dev.create_command_encoder();step=encode.begin_compute_pass();step.set_bind_group(0,bindings)
        for pipe,count in zip(self.pipes,[(nodes+63)//64,(len(jobs)+31)//32]):
            step.set_pipeline(pipe);step.dispatch_workgroups(count)
        step.end();dev.queue.submit([encode.finish()])
        results=np.frombuffer(dev.queue.read_buffer(bufs[-1]),dtype="<u4").reshape(-1,1029)
        for b in bufs:b.destroy()
        elapsed=(perf_counter()-start)*1000
        for j,row in zip(jobs,results):
            gold=(0,j.taken,j.trace,j.edge,len(j.path))
            if tuple(row[:5])!=gold or not np.array_equal(row[5:5+len(j.path)],j.path[::-1]):
                raise RuntimeError(f"net {j.net}: GPU {tuple(row[:5])}, CPU {gold}")
        return elapsed


def main():
    p=argparse.ArgumentParser()
    p.add_argument("inputs",type=Path)
    p.add_argument("--cpu",type=Path)
    p.add_argument("--output",type=Path)
    args=p.parse_args()
    paths=sorted(args.inputs.glob("forward-*.bin"))
    if not paths: raise ValueError("Empty corpus")
    jobs=[Capture(f) for f in paths]
    gpu=GPU();batches=defaultdict(list)
    for j in jobs:batches[j.batch].append(j)
    if args.cpu is None:
        for batch in batches.values():gpu.run(batch)
        gpu.run(jobs);print(f"{len(jobs)} paths match in {len(batches)} live batch groups")
        return
    if not args.output:p.error("--output is required with --cpu")
    result=dict(adapter=gpu.info,setup_ms=gpu.setup_ms,queries=len(jobs),group_sizes=[len(b) for b in batches.values()],
                expansions=sum(j.taken for j in jobs),samples=[])
    with subprocess.Popen([args.cpu.resolve(), *paths], stdin=subprocess.PIPE,stdout=subprocess.PIPE,text=True) as proc:
        if proc.stdout.readline().strip()!="ready":raise RuntimeError("CPU failed to load capture")
        for rnd in range(6):
            modes=["cpu","original","aggregate"];order=modes[rnd%3:]+modes[:rnd%3]
            row=dict(round=rnd,order=order)
            for m in order:
                if m=="cpu":
                    proc.stdin.write("run\n");proc.stdin.flush();row[m]=float(proc.stdout.readline())
                else:
                    row[m]=gpu.run(jobs) if m=="aggregate" else sum(gpu.run(b) for b in batches.values())
            result["samples"].append(row);print(row,flush=True)
        proc.stdin.close()
        if proc.wait()!=0:raise RuntimeError("CPU failed verification")
    args.output.write_text(json.dumps(result,indent=2)+"\n")


if __name__=="__main__":main()
