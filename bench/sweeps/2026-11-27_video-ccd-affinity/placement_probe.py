"""Sample the CPU inside A* in two extra runs; keep all timings from the clean executable."""
from collections import Counter
import csv
import io
import json
from pathlib import Path
import subprocess as sp
import sys
import zipfile
import run

PROBE = run.BUILD / "placement-probe"
SOURCE = PROBE / "source"
BINARY = PROBE / "build"
OUT = run.OUT

# No scheduler changes. Each thread writes its own buffered file. A record marks a
# call to GetCurrentProcessorNumber from a thread expanding a fine-grid node.
SAMPLE = r'''
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#include <cstdio>
#include <cstdlib>
namespace {
void record_search_cpu() {
    static thread_local unsigned int count = 0;
    if ((count++ & 65535u) != 0) return;
    static thread_local FILE* sample_file = []() {
        char name[64]{};
        std::snprintf(name, sizeof(name), "search-cpu-%lu.csv", GetCurrentThreadId());
        FILE* result = nullptr;
        if (fopen_s(&result, name, "w") != 0 || !result) std::abort();
        return result;
    }();
    std::fprintf(sample_file, "%llu,%lu\n", GetTickCount64(), GetCurrentProcessorNumber());
}
}
'''


def build_probe():
    SOURCE.mkdir(parents=True, exist_ok=True)
    files = sp.check_output(["git","archive","--format=zip",run.REV,"CMakeLists.txt","src","include"], cwd=run.ROOT,
                            creationflags=sp.CREATE_NO_WINDOW)
    with zipfile.ZipFile(io.BytesIO(files)) as z:
        z.extractall(SOURCE)
    search = SOURCE / "src" / "router_search.cpp"
    source = search.read_text(encoding="utf-8")
    marker = '#include "router_internal.hpp"'
    hook = "        ++cx.expansions;"
    assert source.count(marker) == source.count(hook) == 1
    search.write_text(source.replace(marker, marker + "\n" + SAMPLE).replace(hook,hook+"\n        record_search_cpu();"),
                      encoding="utf-8")
    with (PROBE / "build.log").open("a") as log:
        cmds = [["cmake","-S",str(SOURCE),"-B",str(BINARY),"-G","Visual Studio 18 2026","-A","x64","-DKR_BUILD_TESTS=OFF"],
                ["cmake","--build",str(BINARY),"--config","Release","--target","hyperroute","--parallel","8"]]
        for cmd in cmds:
            sp.run(cmd,stdout=log,stderr=sp.STDOUT,check=True,creationflags=sp.CREATE_NO_WINDOW)
    return BINARY / "Release" / "hyperroute.exe"


def main():
    clean = json.loads((OUT / "measurements.json").read_text())
    assert len(clean) == 12 and json.loads((OUT / "drc.json").read_text())["new_violations"] == 0
    run.quiet()
    exe = build_probe()
    layout = {r["lp"]: r["llc"] for r in run.topology()}
    result = dict(executable_sha256=run.sha(exe), source_revision=run.REV, interval_fine_expansions=65536, arms={})
    for arm in ["split","free"]:
        for attempt in range(1,5):
            dest = OUT / f"probe_{arm}_{attempt}"
            if (dest / "measurement.json").exists():
                row = json.loads((dest / "measurement.json").read_text())
            elif dest.exists():
                continue
            else:
                run.quiet()
                dest.mkdir()
                row = run.route(exe,arm,dest)
            if row and row["pages"] == clean[0]["pages"]:
                break
        else:
            raise RuntimeError("no diagnostic run with full matching large-page coverage")
        # These runs locate active threads. The clean timing series has its own
        # stricter check for identical large-page coverage in all twelve trials.
        same_work = ("workers", "connections", "connections_routed", "expansions", "searches", "ses_sha256")
        assert all(row[key] == clean[0][key] for key in same_work)
        threads = {}
        for path in sorted(dest.glob("search-cpu-*.csv")):
            with path.open() as data:
                samples = [int(cpu) for _,cpu in csv.reader(data)]
            assert samples and (not run.MASKS[arm] or all(run.MASKS[arm] & (1 << c) for c in samples))
            ccds = [layout[c] for c in samples]
            threads[path.stem.rsplit("-",1)[-1]] = dict(samples=len(samples), cpus=dict(Counter(samples)),
                 llc=dict(Counter(ccds)), observed_crossings=sum(a!=b for a,b in zip(ccds,ccds[1:])))
        assert threads
        result["arms"][arm] = dict(directory=dest.name, threads=threads, pages=row["pages"])
        run.save(OUT / "placement.json",result)


if __name__ == "__main__":
    main()
