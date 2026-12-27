# SPDX-License-Identifier: AGPL-3.0-or-later
# Copyright (C) 2026 Lee Farrand
"""Integrity, licence, KiCad 10 format, Git LFS, and via-drill tests for bench/corpus/complex."""

import hashlib
import json
from pathlib import Path
import re
import sys
import unittest

ROOT = Path(__file__).resolve().parents[2]
sys.path.insert(0, str(ROOT / "tools"))
import corpus  # noqa: E402

COMPLEX = ROOT / "bench/corpus/complex"
LFS_HEADER = b"version https://git-lfs.github.com/spec/v1\n"


def _sha256(path: Path) -> str:
    digest = hashlib.sha256()
    with path.open("rb") as stream:
        for block in iter(lambda: stream.read(1024 * 1024), b""):
            digest.update(block)
    return digest.hexdigest()


def parse_lfs_pointer(data: bytes):
    """Return (sha256_hex, size_bytes) if `data` is a Git LFS v1 pointer, else None."""
    if not data.startswith(LFS_HEADER) or len(data) > 512:
        return None
    text = data.decode("ascii")
    oid = re.search(r"(?m)^oid sha256:([0-9a-f]{64})$", text)
    size = re.search(r"(?m)^size (\d+)$", text)
    if not oid or not size:
        raise ValueError("malformed Git LFS pointer")
    return oid.group(1), int(size.group(1))


class ComplexCorpusTest(unittest.TestCase):
    def test_inventory_checksums_drills_and_readme(self):
        manifest = corpus.load(COMPLEX)
        self.assertIsNotNone(manifest)
        self.assertFalse(manifest["synthetic"])
        files = corpus.find_boards(COMPLEX)
        self.assertEqual(len(files), 19)
        self.assertEqual(files, [b["file"] for b in manifest["boards"]])

        sources = json.loads((COMPLEX / "sources.json").read_text(encoding="utf-8"))
        self.assertEqual(sorted(sources), files)
        readme = (COMPLEX / "README.md").read_text(encoding="utf-8")

        expected_files = {"README.md", "sources.json", "corpus.json"}
        for b in manifest["boards"]:
            rel = b["file"]
            row = sources[rel]
            folder = Path(rel).parent
            folder_dir = COMPLEX / folder
            pcb = COMPLEX / rel

            self.assertRegex(row["commit"], r"^[0-9a-f]{40}$")
            self.assertRegex(row["net_classes_sha256"], r"^[0-9a-f]{64}$")
            self.assertTrue(row["source"].startswith("https://"))
            self.assertTrue(row["licence"].strip())
            self.assertTrue(row["copyright"].strip())
            self.assertTrue(row["licence_basis"].strip())
            self.assertEqual(row["kicad_version"], "20260206")
            self.assertEqual(b["layers"], row["layers"])
            self.assertGreaterEqual(b["layers"], 4)
            self.assertFalse(b["keep_pours"])
            self.assertGreater(row["kicad_connections"], 0)
            self.assertGreater(row["probe_connections"], 0)
            self.assertEqual(row["dsn_class_mismatches"], 0)
            self.assertEqual(row["via_issues"], [])

            pro_path = pcb.with_suffix(".kicad_pro")
            self.assertTrue(pro_path.is_file(), rel)
            self.assertFalse(pcb.with_suffix(".pro").exists(), rel)

            # Verify every .kicad_pro class via meets its project via/drill/annular minima
            pro = json.loads(pro_path.read_text(encoding="utf-8"))
            rules = pro["board"]["design_settings"]["rules"]
            min_dia = rules.get("min_via_diameter", 0.0) or 0.0
            min_drill = rules.get("min_through_hole_diameter", 0.0) or 0.0
            min_ann = rules.get("min_via_annular_width", 0.0) or 0.0
            for cls in pro.get("net_settings", {}).get("classes", []):
                vd = cls.get("via_diameter")
                vdr = cls.get("via_drill")
                if vd is not None:
                    self.assertGreaterEqual(vd + 1e-9, min_dia, f"{rel} class {cls.get('name')} via_diameter")
                if vdr is not None:
                    self.assertGreaterEqual(vdr + 1e-9, min_drill, f"{rel} class {cls.get('name')} via_drill")
                if vd is not None and vdr is not None:
                    self.assertGreaterEqual((vd - vdr) / 2.0 + 1e-9, min_ann,
                                            f"{rel} class {cls.get('name')} annular ring")

            # Verify every recorded file matches SHA-256 (and size for LFS pointer or materialized .kicad_pcb)
            self.assertIn(pcb.name, row["sha256"])
            self.assertIn(pro_path.name, row["sha256"])
            sizes = row.get("size_bytes", {})
            for name, digest in row["sha256"].items():
                item = folder_dir / name
                self.assertTrue(item.is_file(), f"missing {item}")
                if name.endswith(".kicad_pcb"):
                    head_bytes = item.read_bytes()[:512]
                    ptr = parse_lfs_pointer(head_bytes)
                    if ptr is not None:
                        ptr_sha, ptr_size = ptr
                        self.assertEqual(ptr_sha, digest, f"LFS pointer sha256 mismatch for {item}")
                        self.assertEqual(ptr_size, sizes[name], f"LFS pointer size mismatch for {item}")
                    else:
                        self.assertEqual(_sha256(item), digest, f"sha256 mismatch for {item}")
                        self.assertEqual(item.stat().st_size, sizes[name], f"size mismatch for {item}")
                        self.assertIn("(version 20260206)", head_bytes.decode("utf-8", errors="replace"), rel)
                else:
                    self.assertEqual(_sha256(item), digest, f"sha256 mismatch for {item}")
                expected_files.add((folder / name).as_posix())

            # Verify README references every board's commit, licence, and screening numbers
            self.assertIn(row["commit"], readme)
            self.assertIn(row["licence"], readme)
            cols, rows_n = row["grid_columns"], row["grid_rows"]
            self.assertEqual(row["grid_cells"], cols * rows_n * b["layers"])
            self.assertIn(f"| `{folder.name}` | {b['layers']} | ", readme)
            self.assertIn(f"| {row['kicad_connections']:,} | {row['probe_connections']:,} |", readme)
            self.assertIn(f"| {cols:,} × {rows_n:,} |", readme)
            self.assertIn(f"| {row['grid_cells']:,} |", readme)

        actual_files = {f.relative_to(COMPLEX).as_posix() for f in COMPLEX.rglob("*") if f.is_file()}
        self.assertEqual(expected_files, actual_files)

    def test_manifest_lists_every_board_uniquely(self):
        stored = corpus.load(COMPLEX)
        names = [b["board"] for b in stored["boards"]]
        self.assertEqual(len(names), len(set(names)))
        self.assertEqual([b["file"] for b in stored["boards"]], corpus.find_boards(COMPLEX))

    def test_gitattributes_tracks_complex_boards_in_lfs_and_preserves_binary(self):
        lines = [
            line.split()
            for line in (ROOT / ".gitattributes").read_text(encoding="utf-8").splitlines()
            if line.strip() and not line.startswith("#")
        ]
        self.assertIn(["bench/corpus/**", "-text"], lines)
        self.assertGreater(
            lines.index(["bench/corpus/**", "-text"]),
            lines.index(["*", "text=auto", "eol=lf"]),
        )
        lfs_rule = ["bench/corpus/complex/**/*.kicad_pcb", "filter=lfs", "diff=lfs", "merge=lfs", "-text"]
        self.assertIn(lfs_rule, lines)
        self.assertGreater(lines.index(lfs_rule), lines.index(["bench/corpus/**", "-text"]))

    def test_lfs_pointer_parser(self):
        sample = (
            b"version https://git-lfs.github.com/spec/v1\n"
            b"oid sha256:" + b"a" * 64 + b"\n"
            b"size 123456\n"
        )
        self.assertEqual(parse_lfs_pointer(sample), ("a" * 64, 123456))
        self.assertIsNone(parse_lfs_pointer(b"(kicad_pcb (version 20260206))\n"))
        with self.assertRaises(ValueError):
            parse_lfs_pointer(b"version https://git-lfs.github.com/spec/v1\noid sha256:bad\n")


if __name__ == "__main__":
    unittest.main()
