# SPDX-License-Identifier: AGPL-3.0-or-later
"""Build the live HIP backward audit from the verified ranked Metal source."""
from pathlib import Path
import re
from zipfile import ZipFile

from backward_prefetch import ROOT
from corner_page_batch import replace


def kernels(mm):
    shader = mm.split('R"METAL(',1)[1].split(')METAL"',1)[0]
    begin = shader.index("bool earlier(")
    shader = shader[begin:]
    shader = re.sub(r" \[\[buffer\(\d+\)\]\]", "", shader)
    shader = re.sub(r"\b(device|thread) ", "", shader)
    shader = shader.replace("constant Config& c","Config c").replace("constant int2& shape","int2 shape")
    shader = re.sub(r"^(bool earlier|void enqueue|void retire|void offer|float via_price)\(", r"__device__ \1(", shader, flags=re.M)
    shader = shader.replace("kernel void","__global__ void")
    shader = shader.replace("uint4& result,","uint4* result,").replace("result=uint4(", "*result=make_uint4(")
    shader = shader.replace("uint2* heap,uint& size, uint* journal","uint2* heap,uint* size_ptr, uint* journal")
    shader = replace(shader,"    int stride=c.grid_w","    uint& size=*size_ptr;\n    int stride=c.grid_w")
    shader = shader.replace("uint2(target.id,target.key)","make_uint2(target.id,target.key)")
    shader = shader.replace("as_type<uint>", "__float_as_uint").replace("as_type<float>","__uint_as_float")
    shader = shader.replace("popcount(", "__popc(").replace("fma(", "fmaf(")
    shader = replace(shader, "Config c,\n                      uint lane [[thread_index_in_threadgroup]],uint group [[threadgroup_position_in_grid]]) {",
                     "Config c) {\n    uint lane=threadIdx.x, group=blockIdx.x;")
    return shader


def prepare(source):
    src = source/"src"
    with ZipFile(ROOT/"m4-backward-prefetch.zip") as prior:
        for name in ("backward_patch.mm","heuristic.hpp","backward_patch.hpp","resident_regions.hpp","packed_region_rows.hpp"):
            if (src/name).read_bytes()!=prior.read("audit/source/src/"+name):
                raise ValueError("original ranked backward source differs")
    mm=(src/"backward_patch.mm").read_text()
    (src/"backward_kernels.hpp").write_text(kernels(mm))
    region=(src/"resident_regions.hpp").read_text()
    region=region.replace("    id<MTLBuffer> buffer=nil, valid=nil;\n","")
    a=region.index("    void allocate")
    b=region.index("    template<class T>",a)
    (src/"backward_regions.hpp").write_text(region[:a]+"""    void allocate(int w,int h,int depth) {
        pitch=w; height=h; layers=depth; loaded.assign(std::size_t(w)*h,0);
    }

"""+region[b:])
    a=mm.index("        std::size_t at=0;")
    b=mm.index("        auto read=Clock::now();",a)
    (src/"backward_apply.hpp").write_text(mm[a:b])
    (src/"radeon_backward.hip").write_bytes((ROOT/"radeon_backward.hip").read_bytes())
    (src/"live_queue_trace.hpp").write_bytes((ROOT/"chance_windows_trace.hpp").read_bytes())
    cm=source/"CMakeLists.txt"
    cm.write_text(replace(cm.read_text(),"elseif(HR_OWNER_HIP)\n",'''elseif(HR_OWNER_HIP)
  set(backward_obj "${CMAKE_BINARY_DIR}/backward-hip.obj")
  add_custom_command(OUTPUT "${backward_obj}"
    COMMAND "${HR_HIP_COMPILER}" -x hip "--rocm-path=${HR_ROCM_PREFIX}" --offload-arch=gfx1201
      -O3 -ffp-contract=off -std=c++17 -fms-runtime-lib=dll -DNDEBUG -c
      "${CMAKE_SOURCE_DIR}/src/radeon_backward.hip" -o "${backward_obj}"
    DEPENDS src/radeon_backward.hip src/backward_kernels.hpp src/backward_regions.hpp
      src/backward_apply.hpp src/backward_patch.hpp src/packed_region_rows.hpp VERBATIM)
  target_sources(kr_core PRIVATE "${backward_obj}")
  target_link_libraries(kr_core PUBLIC bcrypt "${HR_ROCM_PREFIX}/lib/amdhip64.lib")
'''))
