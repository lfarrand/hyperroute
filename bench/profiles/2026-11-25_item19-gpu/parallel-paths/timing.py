# SPDX-License-Identifier: AGPL-3.0-or-later
"""Time the same 30 frozen requests on StudyPC; the two solvers may choose different paths."""
import argparse
import json
from pathlib import Path
import subprocess
from time import perf_counter

from wavefront import Window, Solver

p=argparse.ArgumentParser()
p.add_argument("inputs",type=Path);p.add_argument("cpu",type=Path);p.add_argument("output",type=Path)
args=p.parse_args()
paths=sorted(args.inputs.glob("forward-*.bin"))
if not paths:raise ValueError("no forward captures")
start=perf_counter();gpu=Solver()
result=dict(adapter=dict(gpu.dev.adapter.info),setup_ms=(perf_counter()-start)*1000,samples=[])
bands={"wide":float("inf"),"band4":4}
jobs={m:[Window(f,b) for f in paths] for m,b in bands.items()}
gold=[w.reference_minimum() for w in jobs["wide"]]
with subprocess.Popen([args.cpu.resolve(),*paths],stdin=subprocess.PIPE,stdout=subprocess.PIPE,text=True) as cpu:
    if cpu.stdout.readline().strip()!="ready":raise RuntimeError("CPU load failed")
    modes=["cpu","wide","band4"]
    for rnd in range(6):
        row=dict(round=rnd,order=modes[rnd%3:]+modes[:rnd%3])
        for mode in row["order"]:
            if mode=="cpu":
                cpu.stdin.write("run\n");cpu.stdin.flush()
                row[mode]=float(cpu.stdout.readline())
                continue
            start=perf_counter()
            answers=[gpu.run(w) for w in jobs[mode]]
            row[mode]=1000*(perf_counter()-start)
            for w,answer,cost in zip(jobs[mode],answers,gold):
                actual,spaced=w.audit(answer[0])
                if actual!=answer[1] or actual!=cost or not spaced:raise ValueError("GPU cost or spacing mismatch")
        result["samples"].append(row);print(row,flush=True)
    cpu.stdin.close()
    if cpu.wait():raise RuntimeError("CPU check failed")
args.output.write_text(json.dumps(result,indent=2)+'\n')
