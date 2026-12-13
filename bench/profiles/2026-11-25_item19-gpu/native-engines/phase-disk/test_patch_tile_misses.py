# SPDX-License-Identifier: AGPL-3.0-or-later
import json
from pathlib import Path
import subprocess
import sys
from tempfile import TemporaryDirectory
import unittest
from zipfile import ZipFile

from patch_tile_misses import collect


ROOT = Path(__file__).resolve().parent


class TileMisses(unittest.TestCase):
    def test_reconstruct_first_missing_inputs(self):
        self.assertEqual(collect(ROOT), json.loads((ROOT / "m4-priority-tile-misses.json").read_text()))

    @unittest.skipUnless(sys.platform == "darwin", "requires native Metal")
    def test_kernel_reports_each_missing_address(self):
        # Record the coordinates at the failing lookup in the original sparse
        # kernel and compare its entire committed output with the live route.
        with TemporaryDirectory() as tmp, ZipFile(ROOT / "m4-priority-patch-tiles.zip") as sparse:
            directory = Path(tmp)
            kernel = sparse.read("audit/source/src/patch_kernel.hpp").decode()
            kernel = kernel.split('R"PATCH(', 1)[1].split(')PATCH";', 1)[0]
            kernel = kernel.replace("#define HR_PATCH_LIVE 1", "")
            kernel = kernel.replace("uint size, valid;", "uint size, valid; device uint* fault;")
            kernel = kernel.replace("s.p=p;", "s.fault=result+2+128*73; s.p=p;")
            kinds = [
                ("planar neighbour", "if (nk<0) return outside;", "nk", "xx", "yy", "outside"),
                ("via block occupancy", "if (k<0) return false;", "k", "8*bx", "8*by", "false"),
                ("via disk occupancy", "if (k<0) return false;", "k", "xx", "yy", "false"),
                ("parent", "if (t<0) return missing_parent;", "t", "px", "py", "missing_parent"),
            ]
            for i, (_, source, index, x, y, stop) in enumerate(kinds):
                self.assertIn(source, kernel)
                record = f"fault[0]={i}; fault[1]={x}; fault[2]={y};"
                kernel = kernel.replace(source, f"if ({index}<0) {{ {record} return {stop}; }}", 1)
            (directory / "kernel.metal").write_text(kernel)
            harness = (ROOT / "patch_frontier_check.mm").read_text()
            harness = harness.replace("words[0]!=1", "words[0]!=2").replace("words[15]>72", "words[15]>648")
            harness = harness.replace("area*(6+9*words[5])", "words[15]/8+area*(6+9*words[5])")
            harness = harness.replace("4*(2+128*73)", "4*(2+128*73+3)")
            harness = harness.replace("Words packed{n,stop};", """
                auto fault=output+2+128*73;
                std::cout<<fault[0]<<" "<<fault[1]<<" "<<fault[2]<<" ";
                Words packed{n,stop};""")
            (directory / "check.mm").write_text(harness)
            subprocess.run(["clang++", "-std=c++20", "-fobjc-arc", "-framework", "Metal", "-framework", "Foundation",
                            directory / "check.mm", "-o", directory / "check"], check=True)
            rows = collect(ROOT)["first_misses"]
            inputs = []
            for row in rows:
                name = f"tiles-{row['ordinal']}-{row['part']}"
                path = directory / (name + ".bin")
                path.write_bytes(sparse.read(path.name))
                saved = sparse.read(name + ".device")
                path.with_suffix(".oracle").write_bytes(saved[8:])
                inputs.append(path)
            output = subprocess.run([directory / "check", directory / "kernel.metal", directory, *inputs],
                                    check=True, capture_output=True, text=True)
            self.assertEqual(len(output.stdout.splitlines()), len(inputs))
            for line, row, path in zip(output.stdout.splitlines(), rows, inputs):
                kind, xx, yy, stem, *_ = line.split()
                self.assertEqual((kinds[int(kind)][0], int(xx), int(yy), stem),
                                 (row["kind"], row["missing_x"], row["missing_y"], path.stem))
                self.assertEqual(path.with_suffix(".device").read_bytes(), sparse.read(path.stem + ".device"))
