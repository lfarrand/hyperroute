# SPDX-License-Identifier: AGPL-3.0-or-later
"""Interleave verified CPU and Vulkan replays on the same complete captured windows."""
import argparse
import hashlib
import json
from pathlib import Path
import subprocess
from time import perf_counter

import numpy as np
import wgpu
from wgpu.utils import get_default_device

STAGES = ("init", "finish_h", "seed", "search", "scale", "lookup")


class Gpu:
    def __init__(self):
        start = perf_counter()
        self.device = get_default_device()
        adapter = self.device.adapter.info
        if adapter["adapter_type"] not in ("DiscreteGPU", "IntegratedGPU"):
            raise RuntimeError(f"Expected hardware GPU: {adapter}")
        self.adapter = dict(adapter)
        self.queue = self.device.queue
        entries = [dict(binding=i, visibility=wgpu.ShaderStage.COMPUTE,
                        buffer=dict(type="read-only-storage" if i < 2 else "storage"))
                   for i in range(6)]
        self.layout = self.device.create_bind_group_layout(entries=entries)
        layout = self.device.create_pipeline_layout(bind_group_layouts=[self.layout])
        shader = self.device.create_shader_module(code=Path(__file__).with_name("replay.wgsl").read_text())
        self.pipelines = {s: self.device.create_compute_pipeline(layout=layout, compute=dict(module=shader, entry_point=s))
                          for s in STAGES}
        self.setup_ms = (perf_counter()-start)*1000

    def run(self, params, sites, expected, header):
        start = perf_counter()
        n = len(sites)
        usage = wgpu.BufferUsage
        sizes = [params.nbytes, sites.nbytes, n*32, ((n+63)//64)*64*4, 72*4, n*4]
        buffers = [self.device.create_buffer(size=size, usage=usage.STORAGE | usage.COPY_SRC | usage.COPY_DST)
                   for size in sizes]
        self.queue.write_buffer(buffers[0], 0, params)
        self.queue.write_buffer(buffers[1], 0, sites)
        group = self.device.create_bind_group(layout=self.layout,
                    entries=[dict(binding=i,resource=dict(buffer=b, size=b.size)) for i,b in enumerate(buffers)])

        def submit(stages):
            enc = self.device.create_command_encoder()
            step = enc.begin_compute_pass()
            step.set_bind_group(0, group)
            for stage, count in stages:
                step.set_pipeline(self.pipelines[stage])
                step.dispatch_workgroups(count)
            step.end()
            self.queue.submit([enc.finish()])

        groups = (n+63)//64
        submit([("init", groups), ("finish_h", groups), ("seed", 1)])
        # Poll the GPU's own decision. Each dispatch yields after 256 ordered steps.
        # Keep separate submissions short enough for the Windows driver watchdog.
        for _ in range(125):
            submit([("search", 1)]*8)
            state = np.frombuffer(self.queue.read_buffer(buffers[4], 0, 32), dtype=np.uint32)
            if state[0]:
                break
        else:
            raise RuntimeError("GPU did not return a terminal state within the budget")
        submit([("scale", groups), ("lookup", groups)])
        values = np.frombuffer(self.queue.read_buffer(buffers[5]), dtype=np.uint32)
        end = perf_counter()
        # Live CPU header holds count, success, exhaustion, ordered trace hash and stopping key.
        np.testing.assert_array_equal(state[[1,2,3,5,4]], header[5:10])
        np.testing.assert_array_equal(values, expected)
        for b in buffers:
            b.destroy()
        return (end-start)*1000


def run_board(gpu, window, cpu):
    raw = window.read_bytes()
    words = np.frombuffer(raw, dtype="<u4")
    header = words[:10]
    w,h,layers = map(int, header[:3])
    off = 10+8*layers
    rows = words[off:].reshape(w*h*layers,4)
    sites = rows[:, :3].copy()
    sources = np.flatnonzero(sites[:,2] & 256)
    goals = np.flatnonzero(sites[:,2] & 512)
    xs,ys = sources%w,(sources//w)%h
    params = np.array([w,h,layers,len(goals),xs.min(),ys.min(),xs.max(),ys.max(),
                       *words[10:off],*goals], dtype=np.uint32)
    # Shader precomputes the three unique track costs of each layer.
    for row in words[10:off].reshape(-1,8):
        np.testing.assert_array_equal(row,row[[0,1,2,1,0,1,2,1]])
    samples = []
    with subprocess.Popen([cpu,window], stdin=subprocess.PIPE, stdout=subprocess.PIPE, text=True) as proc:
        if proc.stdout.readline().strip() != "ready":
            raise RuntimeError("CPU did not load capture")
        try:
            for rnd in range(6):
                order = ["cpu","gpu"] if rnd%2==0 else ["gpu","cpu"]
                sample = dict(round=rnd, order=order)
                for arm in order:
                    if arm=="cpu":
                        proc.stdin.write("run\n")
                        proc.stdin.flush()
                        build,total = map(float, proc.stdout.readline().split())
                        sample.update(cpu_build_ms=build,cpu_ms=total)
                    else:
                        sample["gpu_ms"] = gpu.run(params, sites, rows[:,3], header)
                samples.append(sample)
                print(window.name, sample, flush=True)
        finally:
            proc.stdin.close()
        if proc.wait()!=0:
            raise RuntimeError("CPU replay failed")
    return dict(window=window.stem, sha256=hashlib.sha256(raw).hexdigest(), shape=[w,h,layers],
                expansions=int(header[5]), trace_hash=int(header[8]), transfer_in=params.nbytes+sites.nbytes,
                field_out=4*len(sites), samples=samples)


if __name__ == "__main__":
    parser = argparse.ArgumentParser()
    parser.add_argument("cpu", type=Path)
    parser.add_argument("output", type=Path)
    parser.add_argument("windows", nargs="+", type=Path)
    args = parser.parse_args()
    gpu = Gpu()
    result = dict(adapter=gpu.adapter, setup_ms=gpu.setup_ms, windows=[])
    for window in args.windows:
        result["windows"].append(run_board(gpu,window,args.cpu.resolve()))
        args.output.write_text(json.dumps(result,indent=2)+"\n")
