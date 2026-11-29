# SPDX-License-Identifier: AGPL-3.0-or-later
"""Exercise the HIP translation's numeric operations on the five pinned device answers."""
import hashlib
import json
from pathlib import Path
import shutil
import subprocess
import tempfile
import unittest
from zipfile import ZipFile

from radeon_prefix import kernel_source, prepare
from radeon_prefix_evidence import check_cpu_prefixes, check_run, event_issue

ROOT = Path(__file__).resolve().parent


class RadeonTranslation(unittest.TestCase):
    def test_prepare_exact_live_source(self):
        with ZipFile(ROOT/"m4-queue-prefix.zip") as archive, tempfile.TemporaryDirectory() as tmp:
            tree = Path(tmp)
            for name in archive.namelist():
                if name.startswith("live/source/"):
                    dest = tree / name.removeprefix("live/source/")
                    dest.parent.mkdir(parents=True,exist_ok=True)
                    dest.write_bytes(archive.read(name))
            prepare(tree)
            src = tree/"src"
            self.assertEqual((src/"radeon_prefix_run.hip").read_bytes(),(ROOT/"radeon_prefix_run.hip").read_bytes())
            self.assertEqual((src/"live_queue_trace.hpp").read_bytes(),(ROOT/"chance_windows_trace.hpp").read_bytes())
            self.assertIn("hr_prefix_integration", (src/"router_search.cpp").read_text())
            self.assertIn("src/radeon_prefix_host.cpp", (tree/"CMakeLists.txt").read_text())

    @unittest.skipUnless(shutil.which("c++"), "requires C++20")
    def test_decode_and_expansion_against_live_answers(self):
        with ZipFile(ROOT/"m4-queue-prefix.zip") as archive, tempfile.TemporaryDirectory() as tmp:
            path = Path(tmp)
            source = "live/source/src/"
            header = kernel_source(archive.read(source+"patch_kernel.hpp").decode(),
                                   archive.read(source+"patch_plane_decode.hpp").decode())
            (path/"prefix.hpp").write_text(header)
            (path/"check.cpp").write_text(r'''#include <algorithm>
#include <bit>
#include <cassert>
#include <cmath>
#include <cstdint>
#include <fstream>
#include <vector>
using uint=uint32_t;
using std::isfinite;
using std::min;
using std::max;
#define __global__
#define __device__
uint __float_as_uint(float v) { return std::bit_cast<uint>(v); }
float __uint_as_float(uint v) { return std::bit_cast<float>(v); }
struct { uint x; } threadIdx, blockIdx;
#include "prefix.hpp"
std::vector<uint> read(const char* path) {
    std::ifstream in(path, std::ios::binary|std::ios::ate);
    assert(in && in.tellg()%4==0);
    std::vector<uint> words(static_cast<size_t>(in.tellg())/4);
    in.seekg(0);
    in.read(reinterpret_cast<char*>(words.data()), 4*words.size());
    assert(in);
    return words;
}
int main(int argc, char** argv) {
    assert(argc==4);
    auto packet=read(argv[1]), expected=read(argv[2]), answer=read(argv[3]);
    std::vector<uint> dense(expected.size(), 0xbadfeed);
    for (blockIdx.x=0;blockIdx.x<packet[0];++blockIdx.x)
        for (threadIdx.x=0;threadIdx.x<64;++threadIdx.x) decode_planes(packet.data(),dense.data());
    assert(dense==expected);
    std::vector<PrefixKey> heap(1024+1024*11);
    std::vector<uint> result(2+1024*(73+12));
    run_patch(dense.data(),heap.data(),result.data());
    std::vector<uint> rows{result[0],result[1]};
    assert(result[0]<=1024);
    for (unsigned i=0;i<result[0];++i) {
        auto row=result.data()+2+73*i;
        assert(row[2]<=11);
        rows.insert(rows.end(),row,row+7+6*row[2]);
    }
    assert(rows==answer);
}''')
            subprocess.run(["c++","-O2","-ffp-contract=off","-std=c++20",str(path/"check.cpp"),"-o",str(path/"check")],check=True)
            packets = [n for n in archive.namelist() if n.startswith("packet-")]
            self.assertEqual(len(packets),5)
            for packet in packets:
                stem = packet.removeprefix("packet-").removesuffix(".bin")
                names = (packet, "tiles-"+stem+".bin", "tiles-"+stem+".device")
                for name in names:
                    (path/name).write_bytes(archive.read(name))
                subprocess.run([str(path/"check"),*(str(path/n) for n in names)],check=True)


class RadeonLiveRoutes(unittest.TestCase):
    def test_inconsistent_device_event_splits(self):
        self.assertEqual(event_issue(15035.600, -56.600, 15865.700), "negative event duration")
        self.assertEqual(event_issue(1.000, 20774.420, 20645.900), "events exceed enclosing host interval")
        self.assertIsNone(event_issue(2.500, 7.501, 10.000))

    def test_native_prefixes_and_matched_cpu_intervals(self):
        with (ZipFile(ROOT / "studypc-live-queue-prefix.zip") as archive,
              ZipFile(ROOT / "m4-queue-prefix.zip") as reference):
            pins = json.loads(archive.read("archive-sha256.json"))
            self.assertEqual(set(archive.namelist()), set(pins) | {"archive-sha256.json"})
            for name, digest in pins.items():
                self.assertEqual(hashlib.sha256(archive.read(name)).hexdigest(), digest, name)

            def capture(name):
                # Both runs use the same dense tiles. The pinned M4 archive stores the dense input.
                if name.startswith("tiles-") and name.endswith(".bin"):
                    return reference.read(name)
                return archive.read(name)

            device_log = archive.read("checks/video-0-hip.log").decode()
            cpu_log = archive.read("cpu-checks/video-0-hip.log").decode()
            samples = check_run(capture, device_log)
            summary = json.loads(archive.read("summary.json"))
            self.assertEqual(samples, summary["samples"])
            self.assertEqual(check_cpu_prefixes(cpu_log, samples), summary["matched_prefixes"])
            for arm, folder, timer in (("device", "checks", "process.json"),
                                       ("cpu", "cpu-checks", "cpu-process.json")):
                report = json.loads(archive.read(f"{folder}/video-0-hip.json"))
                process = json.loads(archive.read(timer))
                self.assertIn(process["returncode"], (0, 2))
                negotiation = sum(p["seconds"] for p in report["phases"] if p["phase"].startswith("negotiate "))
                chance, = (p["seconds"] for p in report["phases"] if p["phase"] == "second chance")
                self.assertEqual(summary["routes"][arm], dict(
                    negotiation_s=negotiation, second_chance_s=chance, combined_s=negotiation + chance,
                    router_s=report["seconds"], whole_s=process["wall_ns"] / 1e9))

    def test_synchronized_directory_run(self):
        from prefix_tile_directory import synchronized_runner, with_directory
        from radeon_prefix_evidence import synchronized_intervals

        with (ZipFile(ROOT / "studypc-live-tile-directory.zip") as archive,
              ZipFile(ROOT / "studypc-live-queue-prefix.zip") as original,
              ZipFile(ROOT / "m4-queue-prefix.zip") as dense):
            for name, digest in json.loads(archive.read("archive-sha256.json")).items():
                self.assertEqual(hashlib.sha256(archive.read(name)).hexdigest(), digest, name)
            source = original.read("source/src/prefix_search.hip.hpp").decode()
            self.assertEqual(archive.read("prefix_search.hip.hpp").decode(), with_directory(source))
            runner = original.read("source/src/radeon_prefix_run.hip").decode()
            self.assertEqual(archive.read("radeon_prefix_run.hip").decode(), synchronized_runner(runner))

            def capture(name):
                if name.startswith("tiles-") and name.endswith(".bin"):
                    return dense.read(name)
                return archive.read(name)

            log = archive.read("checks/video-0-hip.log").decode()
            rows = check_run(capture, log)
            split = synchronized_intervals(log, rows)
            summary = json.loads(archive.read("summary.json"))
            self.assertEqual(rows, summary["samples"])
            self.assertEqual(split, summary["synchronized"])
            cpu_log = original.read("cpu-checks/video-0-hip.log").decode()
            self.assertEqual(check_cpu_prefixes(cpu_log, rows), summary["cpu"])
            distorted = [dict(row, launch_to_header_us=0) for row in rows]
            with self.assertRaisesRegex(ValueError, "reconcile"):
                synchronized_intervals(log, distorted)
