# SPDX-License-Identifier: AGPL-3.0-or-later
"""Add phase markers to a private owner-field source tree and chronological samples to its profiler."""
import argparse
from pathlib import Path


def replace(text, old, new):
    if text.count(old) != 1:
        raise ValueError(f"unexpected source around {old!r}")
    return text.replace(old, new)


def prepare(source, sampler, output):
    router = source / "src/router.cpp"
    cmake = source / "CMakeLists.txt"
    marker = "void GridRouter::phase(const std::string& next) {"
    body = replace(router.read_text(), marker, marker + """
    LARGE_INTEGER tick{};
    QueryPerformanceCounter(&tick);
    std::fprintf(stderr, "hr_phase\\t%lld\\t%s\\n", tick.QuadPart, next.empty() ? "router finalization" : next.c_str());""")
    router.write_text("#ifndef NOMINMAX\n#define NOMINMAX\n#endif\n#include <windows.h>\n#include <cstdio>\n" + body)
    with cmake.open("a") as stream:
        stream.write("""
foreach(t kr_core hr_gpu_host hyperroute)
  target_compile_options(${t} PRIVATE -g -gcodeview)
endforeach()
target_link_options(hyperroute PRIVATE -Xlinker /DEBUG:FULL -Xlinker /OPT:REF -Xlinker /OPT:ICF)
""")
    code = sampler.read_text()
    code = replace(code, "    std::map<DWORD64,unsigned> hits;", "    std::vector<std::pair<LONGLONG,DWORD64>> hits;")
    code = replace(code, "        const DWORD resumed=", "        LARGE_INTEGER tick{};QueryPerformanceCounter(&tick);\n        const DWORD resumed=")
    code = replace(code, "else ++hits[context.Rip];", "else hits.emplace_back(tick.QuadPart, context.Rip);")
    code = replace(code, "for (const auto& [pc,n]:hits)", "for (const auto& [tick,pc]:hits)")
    code = replace(code, '"pc\\t%u\\t0x%llx\\n",n,', '"pc\\t%lld\\t0x%llx\\n",tick,')
    code = replace(code, '"external\\t%u\\n",n', '"external\\t%lld\\n",tick')
    output.write_text("#include <utility>\n#include <vector>\n" + code)


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    for name in ("source", "sampler", "output"):
        parser.add_argument(name, type=Path)
    args = parser.parse_args()
    prepare(args.source, args.sampler, args.output)
