# SPDX-License-Identifier: AGPL-3.0-or-later
"""Test whether ranking a converged parallel field reconstructs the CPU's cutoff."""
import argparse
import json
from pathlib import Path
from time import perf_counter

import numpy as np
import wgpu
from wgpu.utils import get_default_device

from bench import run_board


def classify(distances, params, flags):
    w,h,layers = map(int, params[:3])
    xmin,ymin,xmax,ymax = map(int, params[4:8])
    x,y = np.arange(w),np.arange(h)
    dx = np.maximum(xmin-x, np.maximum(0,x-xmax))[None,:]
    dy = np.maximum(ymin-y, np.maximum(0,y-ymax))[:,None]
    minor = np.minimum(dx,dy)
    hxy = (np.maximum(dx,dy)-minor).astype("f") + minor.astype("f")*np.float32(2**0.5)
    heuristic = np.tile(hxy.ravel(), layers)
    priorities = distances + heuristic
    # A stable sort of ascending node IDs resolves ties by their CPU node index.
    finite = np.flatnonzero(np.isfinite(distances))
    order = finite[np.argsort(priorities[finite],kind="stable")]
    source = (flags & 256)!=0
    first_source = np.min(priorities[source],initial=np.float32(np.inf))
    cap = first_source + np.float32(16)
    limit = min(250000, int(np.searchsorted(priorities[order],cap)))
    exhausted = limit==len(order)
    stop = np.float32(np.inf) if exhausted else priorities[order[limit]]
    if exhausted:
        values = distances.copy()
    else:
        values = stop-heuristic
        values[order[:limit]] = distances[order[:limit]]
    lookup = np.maximum(np.float32(0), values*np.float32(1-1e-4)-np.float32(0.01))
    ok = bool(source[order[:limit]].any()) or not exhausted
    return lookup.view("I"), [limit,int(ok),int(exhausted),int(stop.view("I"))]


class Frontier:
    def __init__(self):
        start=perf_counter()
        self.device=get_default_device()
        self.adapter=dict(self.device.adapter.info)
        if self.adapter["adapter_type"] not in ("DiscreteGPU","IntegratedGPU"):
            raise RuntimeError("Hardware GPU required")
        self.queue=self.device.queue
        entries=[dict(binding=i,visibility=wgpu.ShaderStage.COMPUTE,
                      buffer=dict(type="read-only-storage" if i<2 else "storage")) for i in range(6)]
        self.layout=self.device.create_bind_group_layout(entries=entries)
        layout=self.device.create_pipeline_layout(bind_group_layouts=[self.layout])
        shader=self.device.create_shader_module(code=Path(__file__).with_name("frontier.wgsl").read_text())
        self.pipelines={stage:self.device.create_compute_pipeline(layout=layout,
                        compute=dict(module=shader,entry_point=stage))
                        for stage in ("init","frontier","advance","export_field")}
        self.setup_ms=(perf_counter()-start)*1000
        self.details=[]

    def run(self,params,sites,expected,header):
        start=perf_counter()
        n=len(sites)
        usage=wgpu.BufferUsage
        sizes=[params.nbytes,sites.nbytes,20*n,8*n,12,4*n]
        bs=[self.device.create_buffer(size=size,usage=usage.STORAGE|usage.COPY_SRC|usage.COPY_DST)
            for size in sizes]
        self.queue.write_buffer(bs[0],0,params)
        self.queue.write_buffer(bs[1],0,sites)
        group=self.device.create_bind_group(layout=self.layout,entries=[
            dict(binding=i,resource=dict(buffer=b,size=b.size)) for i,b in enumerate(bs)])

        def submit(stages):
            enc=self.device.create_command_encoder()
            step=enc.begin_compute_pass()
            step.set_bind_group(0,group)
            for stage,count in stages:
                step.set_pipeline(self.pipelines[stage])
                step.dispatch_workgroups(count)
            step.end()
            self.queue.submit([enc.finish()])

        groups=(n+63)//64
        submit([("init",groups)])
        while True:
            submit([("frontier",128),("advance",1)]*32)
            generation,count,_=np.frombuffer(self.queue.read_buffer(bs[4]),dtype=np.uint32)
            if not count:
                break
            if generation>=n:
                raise RuntimeError("Parallel distance field did not converge")
        submit([("export_field",groups)])
        distances=np.frombuffer(self.queue.read_buffer(bs[5]),dtype=np.float32)
        returned=perf_counter()
        lookup,state=classify(distances,params,sites[:,2])
        end=perf_counter()
        mismatches=int(np.count_nonzero(lookup!=expected))
        self.details.append(dict(lookup_mismatches=mismatches, state=state,
                                 expected_state=list(map(int,header[[5,6,7,9]])), rounds=int(generation),
                                 gpu_and_copy_ms=(returned-start)*1000, classify_ms=(end-returned)*1000))
        for b in bs: b.destroy()
        return (end-start)*1000


if __name__=="__main__":
    parser=argparse.ArgumentParser()
    parser.add_argument("cpu",type=Path)
    parser.add_argument("output",type=Path)
    parser.add_argument("windows",nargs="+",type=Path)
    args=parser.parse_args()
    gpu=Frontier()
    report=dict(adapter=gpu.adapter,setup_ms=gpu.setup_ms,windows=[])
    for window in args.windows:
        gpu.details=[]
        result=run_board(gpu,window,args.cpu.resolve())
        for sample,detail in zip(result["samples"],gpu.details,strict=True):
            sample.update(detail)
        report["windows"].append(result)
        args.output.write_text(json.dumps(report,indent=2)+"\n")
