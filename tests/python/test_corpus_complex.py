# SPDX-License-Identifier: AGPL-3.0-or-later
# Copyright (C) 2026 Lee Farrand
"""Integrity, licence, KiCad 10 format, Git LFS, and via-drill tests for bench/corpus/complex."""

import hashlib
import json
from pathlib import Path
import re
import sys
import tempfile
import unittest

ROOT = Path(__file__).resolve().parents[2]
sys.path.insert(0, str(ROOT / "tools"))
import corpus  # noqa: E402

COMPLEX = ROOT / "bench/corpus/complex"
LFS_HEADER_PREFIX = b"version https://git-lfs.github.com/spec/v1"
LFS_MAX_BYTES = 512
LFS_POINTER_RE = re.compile(
    rb"version https://git-lfs\.github\.com/spec/v1\n"
    rb"oid sha256:([0-9a-f]{64})\n"
    rb"size (0|[1-9][0-9]*)\n"
)


def _sha256(path: Path) -> str:
    digest = hashlib.sha256()
    with path.open("rb") as stream:
        for block in iter(lambda: stream.read(1024 * 1024), b""):
            digest.update(block)
    return digest.hexdigest()


def canonical_lfs_pointer(sha256_hex: str, size_bytes: int) -> bytes:
    """Return the exact canonical Git LFS v1 pointer bytes for a SHA-256 digest and byte size."""
    return (
        f"version https://git-lfs.github.com/spec/v1\n"
        f"oid sha256:{sha256_hex}\n"
        f"size {size_bytes}\n"
    ).encode("ascii")


def parse_lfs_pointer(data: bytes):
    """Return (sha256_hex, size_bytes) if `data` is a canonical Git LFS v1 pointer, else None.

    Raises ValueError if `data` begins with the Git LFS v1 header but is oversized (> 512 bytes)
    or differs in any byte from the canonical 3-line pointer format.
    """
    if not data.startswith(LFS_HEADER_PREFIX):
        return None
    if len(data) > LFS_MAX_BYTES:
        raise ValueError(f"Git LFS pointer exceeds {LFS_MAX_BYTES} bytes")
    match = LFS_POINTER_RE.fullmatch(data)
    if not match:
        raise ValueError("malformed Git LFS pointer")
    return match.group(1).decode("ascii"), int(match.group(2))


def verify_board_file(item: Path, expected_sha256: str, expected_size: int) -> str:
    """Verify a `.kicad_pcb` file whether materialised on disk or an un-fetched Git LFS pointer."""
    with item.open("rb") as stream:
        head_bytes = stream.read(LFS_MAX_BYTES + 1)
    ptr = parse_lfs_pointer(head_bytes)
    if ptr is not None:
        expected_ptr = canonical_lfs_pointer(expected_sha256, expected_size)
        if head_bytes != expected_ptr:
            raise ValueError(
                f"LFS pointer mismatch for {item}: got {ptr[0]} ({ptr[1]} B), "
                f"expected {expected_sha256} ({expected_size} B)"
            )
        return "lfs-pointer"
    if _sha256(item) != expected_sha256:
        raise ValueError(f"sha256 mismatch for {item}")
    if item.stat().st_size != expected_size:
        raise ValueError(f"size mismatch for {item}")
    if "(version 20260206)" not in head_bytes[:LFS_MAX_BYTES].decode("utf-8", errors="replace"):
        raise ValueError(f"missing KiCad 10 header in {item}")
    return "materialised"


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

            # Verify every recorded file matches SHA-256 (and exact canonical pointer or size for .kicad_pcb)
            self.assertIn(pcb.name, row["sha256"])
            self.assertIn(pro_path.name, row["sha256"])
            sizes = row.get("size_bytes", {})
            board_mode = None
            for name, digest in row["sha256"].items():
                item = folder_dir / name
                self.assertTrue(item.is_file(), f"missing {item}")
                if name.endswith(".kicad_pcb"):
                    board_mode = verify_board_file(item, digest, sizes[name])
                else:
                    self.assertEqual(_sha256(item), digest, f"sha256 mismatch for {item}")
                expected_files.add((folder / name).as_posix())

            # Verify prominent dated modification notices on every modified board and untouched upstream boards
            is_modified = any(
                row["upstream_sha256"].get(k) != v
                for k, v in row["sha256"].items()
                if k != "MODIFICATIONS.md"
            )
            mod_path = folder_dir / "MODIFICATIONS.md"
            text_vars = pro.get("text_variables", {})
            if is_modified:
                self.assertIsNotNone(row["converted_by"], rel)
                self.assertIn("MODIFICATIONS.md", row["sha256"], rel)
                self.assertTrue(mod_path.is_file(), rel)
                mod_text = mod_path.read_text(encoding="utf-8")
                for required in (
                    "2026-12-27",
                    "Lee Farrand",
                    "KiCad 10.0.9",
                    row["commit"],
                    pcb.name,
                    pro_path.name,
                    row["sha256"][pcb.name],
                    row["sha256"][pro_path.name],
                ):
                    self.assertIn(required, mod_text, f"{rel} MODIFICATIONS.md missing {required!r}")

                # Licence-specific notice clauses
                lic = row["licence"]
                if lic == "Apache-2.0":
                    self.assertIn("section 4(b)", mod_text, rel)
                elif lic == "CERN-OHL-1.2":
                    self.assertIn("3.4(a)-(c)", mod_text, rel)
                    self.assertIn("Documentation Location", mod_text, rel)
                elif lic == "CERN-OHL-P-2.0":
                    self.assertIn("3.3(a)-(b)", mod_text, rel)
                elif lic == "CERN-OHL-W-2.0":
                    self.assertIn("3.3(a)-(b)", mod_text, rel)
                    self.assertIn("Licensed under CERN OHL v.1.2", mod_text, rel)
                elif lic == "GPL-3.0":
                    self.assertIn("5(a)", mod_text, rel)
                    self.assertIn("NO WARRANTY", mod_text, rel)

                # In-file notice in .kicad_pro
                pro_notice = text_vars.get("MODIFICATION_NOTICE", "")
                for required in ("MODIFIED 2026-12-27", "Lee Farrand", "KiCad 10.0.9", "MODIFICATIONS.md"):
                    self.assertIn(required, pro_notice, f"{rel} .kicad_pro notice missing {required!r}")
                if row.get("via_drill_fix"):
                    self.assertIn("via_drill", pro_notice, rel)
                    self.assertIn("via_drill", mod_text, rel)

                # In-file notice and preserved upstream title-block notices in materialised .kicad_pcb
                if board_mode == "materialised":
                    with pcb.open("rb") as stream:
                        pcb_head = stream.read(4096).decode("utf-8", errors="replace")
                    for required in ("MODIFIED 2026-12-27", "Lee Farrand", "KiCad 10.0.9", "MODIFICATIONS.md"):
                        self.assertIn(required, pcb_head, f"{rel} .kicad_pcb header missing {required!r}")
                    if folder.name == "cern-fmc-nanofip":
                        self.assertIn("Licensed under CERN OHL v.1.2", pcb_head)
                        self.assertIn("European Organization for Nuclear Research", pcb_head)
                    elif folder.name == "berkeleylab-marble":
                        self.assertIn("Michał Gąska & Larry Doolittle", pcb_head)
                    elif folder.name == "olimex-imx8mp-som-evb":
                        self.assertIn("(c)2023", pcb_head)
                        self.assertIn("GPL-3.0", pcb_head)
            else:
                self.assertIsNone(row["converted_by"], rel)
                self.assertEqual(row["sha256"], row["upstream_sha256"], rel)
                self.assertFalse(mod_path.exists(), rel)
                self.assertNotIn("MODIFICATION_NOTICE", text_vars, rel)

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
        digest = "a" * 64
        sample = canonical_lfs_pointer(digest, 123456)
        self.assertEqual(parse_lfs_pointer(sample), (digest, 123456))
        self.assertEqual(parse_lfs_pointer(canonical_lfs_pointer(digest, 0)), (digest, 0))
        self.assertIsNone(parse_lfs_pointer(b"(kicad_pcb (version 20260206))\n"))

        bad_cases = [
            ("bad_oid", b"version https://git-lfs.github.com/spec/v1\noid sha256:bad\nsize 1\n"),
            ("extra_junk_line", sample + b"junk\n"),
            ("extra_blank_line", sample + b"\n"),
            ("duplicate_size", sample + b"size 42\n"),
            ("duplicate_oid", sample + b"oid sha256:" + b"b" * 64 + b"\n"),
            ("oversized_600x", sample + b"x" * 600 + b"\n"),
            ("oversized_513b", sample + b"x" * (513 - len(sample))),
            ("crlf", sample.replace(b"\n", b"\r\n")),
            ("missing_trailing_newline", sample[:-1]),
            ("leading_zero_size", b"version https://git-lfs.github.com/spec/v1\noid sha256:" + b"a" * 64 + b"\nsize 042\n"),
            ("swapped_order", b"version https://git-lfs.github.com/spec/v1\nsize 123456\noid sha256:" + b"a" * 64 + b"\n"),
        ]
        for label, payload in bad_cases:
            with self.subTest(case=label):
                with self.assertRaises(ValueError):
                    parse_lfs_pointer(payload)

    def test_verify_board_file_rejects_corrupt_lfs_pointers_and_bad_boards(self):
        digest = "a" * 64
        size = 123456
        valid_ptr = canonical_lfs_pointer(digest, size)
        board_bytes = b"(kicad_pcb (version 20260206))\n"
        board_sha = hashlib.sha256(board_bytes).hexdigest()

        with tempfile.TemporaryDirectory() as tmp:
            pcb = Path(tmp) / "board.kicad_pcb"

            # Valid canonical pointer
            pcb.write_bytes(valid_ptr)
            self.assertEqual(verify_board_file(pcb, digest, size), "lfs-pointer")

            # Corrupt pointers must fail even when > 512 bytes (513-byte read boundary)
            corrupt_pointers = [
                ("extra_junk_line", valid_ptr + b"junk\n"),
                ("duplicate_size", valid_ptr + b"size 42\n"),
                ("oversized_600x", valid_ptr + b"x" * 600 + b"\n"),
                ("wrong_oid", canonical_lfs_pointer("b" * 64, size)),
                ("wrong_size", canonical_lfs_pointer(digest, size + 1)),
            ]
            for label, payload in corrupt_pointers:
                with self.subTest(case=label):
                    pcb.write_bytes(payload)
                    with self.assertRaises(ValueError):
                        verify_board_file(pcb, digest, size)

            # Valid materialised board
            pcb.write_bytes(board_bytes)
            self.assertEqual(verify_board_file(pcb, board_sha, len(board_bytes)), "materialised")

            # Wrong SHA-256 on materialised board
            with self.assertRaises(ValueError):
                verify_board_file(pcb, digest, len(board_bytes))


if __name__ == "__main__":
    unittest.main()
