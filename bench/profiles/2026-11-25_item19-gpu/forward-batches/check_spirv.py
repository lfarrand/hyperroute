# SPDX-License-Identifier: AGPL-3.0-or-later
"""Feed frozen live input words to the native SPIR-V and compare each complete result."""
import argparse
import hashlib
import json
from pathlib import Path
import struct

import numpy as np
import wgpu
from wgpu.backends.wgpu_native import extras
from wgpu.backends.wgpu_native._ffi import ffi,lib

parser=argparse.ArgumentParser()
parser.add_argument("shader",type=Path)
parser.add_argument("inputs",type=Path)
parser.add_argument("output",type=Path)
parser.add_argument("--record-mismatches",action="store_true")
args=parser.parse_args()
adapter=wgpu.gpu.request_adapter_sync()
if adapter.info["adapter_type"] not in ("IntegratedGPU","DiscreteGPU"): raise RuntimeError(adapter.info)
device=adapter.request_device_sync(required_features=["push-constants"],required_limits={"max-push-constant-size":24})
vis=wgpu.ShaderStage.COMPUTE;usage=wgpu.BufferUsage
layout=device.create_bind_group_layout(entries=[dict(binding=0,visibility=vis,buffer=dict(type="storage"))])
pl=extras.create_pipeline_layout(device,bind_group_layouts=[layout],push_constant_layouts=[dict(visibility=vis,start=0,end=24)])
module=device.create_shader_module(code=args.shader.read_bytes())
pipeline=device.create_compute_pipeline(layout=pl,compute=dict(module=module,entry_point="main"))
rows=[]
for path in sorted(args.inputs.glob("*.bin")):
    raw=path.read_bytes();v=np.frombuffer(raw,dtype="<u4")
    magic,w,h,nl=map(int,v[:4])
    if magic not in (0x46574431,0x46574432): raise ValueError(path)
    n=w*h*nl;seeds=int(v[81+8*nl])
    stride=2 if magic==0x46574431 else 4
    base=82+8*nl+seeds*(stride//2)+stride*n
    cap=2*n+seeds+nl+8;heap=base+5*n;result=heap+2*cap
    buf=device.create_buffer(size=4*(result+5+n),usage=usage.STORAGE|usage.COPY_SRC|usage.COPY_DST)
    device.queue.write_buffer(buf,0,v[:base])
    bind=device.create_bind_group(layout=layout,entries=[dict(binding=0,resource=dict(buffer=buf,size=buf.size))])
    enc=device.create_command_encoder();step=enc.begin_compute_pass();step.set_pipeline(pipeline);step.set_bind_group(0,bind)
    push=struct.pack("<6I",base,heap,result,n,cap,8192)
    # wgpu-native 0.31 uses four arguments for compute push constants; the Python extra
    # in wgpu 0.31.1 passes an additional render-stage mask.
    lib.wgpuComputePassEncoderSetPushConstants(step._internal,0,len(push),ffi.from_buffer(push))
    step.dispatch_workgroups(1);step.end();device.queue.submit([enc.finish()])
    ans=np.frombuffer(device.queue.read_buffer(buf,4*result,4*(5+n)),dtype="<u4")
    code=int(ans[0])
    if code not in (0,1): raise ValueError(f"GPU failed: {path} ({code})")
    row=dict(file=path.name,sha256=hashlib.sha256(raw).hexdigest(),fallback=code==1)
    if code==0:
        row.update(state_equal=bool(np.array_equal(ans[1:5],v[base:base+4])),
                   path_equal=bool(np.array_equal(ans[5:5+int(ans[4])][::-1],v[base+4:])))
    rows.append(row);buf.destroy()
if not rows: raise ValueError("No inputs")
mismatches=sum(not r["fallback"] and not (r["path_equal"] and r["state_equal"]) for r in rows)
data=dict(adapter=dict(adapter.info),wgpu_version=wgpu.__version__,shader_sha256=hashlib.sha256(args.shader.read_bytes()).hexdigest(),
          tested=len(rows),fallbacks=sum(r["fallback"] for r in rows),mismatches=mismatches,rows=rows)
args.output.write_text(json.dumps(data,indent=2)+"\n")
print(f"{len(rows)} windows, {data['fallbacks']} fallbacks, {mismatches} mismatches")
if mismatches and not args.record_mismatches:raise SystemExit(1)
