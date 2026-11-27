# SPDX-License-Identifier: AGPL-3.0-or-later
"""Port the archived 1,024-key live frontier to HIP, retaining its word layout and audit."""
from argparse import ArgumentParser
from pathlib import Path
import re
import shutil

from instrument import change


def kernel_source(header, decoder):
    text = header.split('R"PATCH(', 1)[1].removesuffix(')PATCH";\n')
    text = text.replace("#include <metal_stdlib>\nusing namespace metal;", "using PrefixKey = unsigned long long;")
    text = re.sub(r"\bulong\b", "PrefixKey", text)
    text = re.sub(r"\b(device|thread) ", "", text)
    text = re.sub(r" \[\[buffer\(\d+\)\]\]", "", text)
    text = text.replace("kernel void", "__global__ void")
    text = text.replace("as_type<uint>", "__float_as_uint").replace("as_type<float>", "__uint_as_float")
    devices = ("occupancy_tile", "area", "slot", "dx", "dy", "layer", "track_ok", "push", "pop", "offer", "via", "expand")
    for name in devices:
        text, count = re.subn(r"^    ([a-zA-Z][\w* ]+ "+name+r"\()", r"    __device__ \1", text, flags=re.MULTILINE)
        if count != 1:
            raise ValueError(f"unexpected definition for {name}")
    # Standalone packets have no references to an earlier snapshot.
    decode_body = decoder.split("    const device uint* d=", 1)[1].split('\n}', 1)[0]
    decode_body = decode_body.replace("device ", "").replace("group.x", "blockIdx.x").replace(" else if (mode==3) v=previous[v+i*stride];", "")
    return text + """
__global__ void decode_planes(const uint* packet, uint* snapshot) {
    uint i=threadIdx.x;
    const uint* d=""" + decode_body + "\n}\n"


def prepare(source):
    here = Path(__file__).resolve().parent
    src = source/"src"
    (src/"prefix_search.hip.hpp").write_text(kernel_source((src/"patch_kernel.hpp").read_text(),
                                                            (src/"patch_plane_decode.hpp").read_text()))
    for name in ("radeon_prefix_run.hip", "radeon_prefix_host.cpp"):
        shutil.copyfile(here/name, src/name)
    shutil.copyfile(here/"chance_windows_trace.hpp", src/"live_queue_trace.hpp")
    cmake = source/"CMakeLists.txt"
    change(cmake, "elseif(HR_OWNER_HIP)\n", """elseif(HR_OWNER_HIP)
  target_sources(kr_core PRIVATE src/radeon_prefix_host.cpp)
  target_link_libraries(kr_core PUBLIC bcrypt)
""")
    search = src/"router_search.cpp"
    change(search, '#include "patch_live.hpp"', '#include "patch_live.hpp"\n#include <chrono>')
    change(search, "    size_t cursor=0;", """    size_t cursor=0;
    using PrefixClock = std::chrono::steady_clock;
    PrefixClock::time_point handoff_start, gather_done;
    double gather_us=0;""")
    change(search, "            std::vector<uint32_t> input;", """            handoff_start=PrefixClock::now();
            std::vector<uint32_t> input;""")
    change(search, '            write(stem+".bin",input);', '''            gather_done=PrefixClock::now();
            gather_us=std::chrono::duration<double,std::micro>(gather_done-handoff_start).count();
            write(stem+".bin",input);''')
    change(search, "row[2],row[4],pop.probes[0]);", """row[2],row[4],pop.probes[0]);
            if (cursor==device.pops.size()) {
                const double total=std::chrono::duration<double,std::micro>(PrefixClock::now()-handoff_start).count();
                std::fprintf(stderr,"hr_prefix_integration %u %d %.3f %.3f\\n",ordinal,part,gather_us,total);
            }""")


if __name__ == "__main__":
    parser = ArgumentParser(description=__doc__)
    parser.add_argument("source", type=Path)
    prepare(parser.parse_args().source)
