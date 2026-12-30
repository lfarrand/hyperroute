#!/usr/bin/env python3
# SPDX-License-Identifier: AGPL-3.0-or-later
# Copyright (C) 2026 Lee Farrand
"""Unit and contract tests for reproducible release builds and archives (plan item 316)."""
from __future__ import annotations

import io
import json
import os
import shutil
import struct
import subprocess
import sys
import tempfile
import unittest
import zipfile
from contextlib import redirect_stdout
from pathlib import Path

HERE = os.path.dirname(os.path.abspath(__file__))
ROOT = os.path.normpath(os.path.join(HERE, "..", ".."))
sys.path.insert(0, os.path.join(ROOT, "tools"))

import build_pcm_package as pcm  # noqa: E402
import check_release_zip as cz  # noqa: E402
import check_reproducible as cr  # noqa: E402
import check_version as cv  # noqa: E402
import package_release as pr  # noqa: E402


def _run_main(mod, argv, **kwargs):
    buf = io.StringIO()
    with redirect_stdout(buf):
        code = mod.main(argv, **kwargs)
    return code, buf.getvalue()


def _make_fake_elf64(note_bytes: bytes, text_bytes: bytes = b"\x90" * 16, endian: str = "<") -> bytes:
    """Build a minimal valid ELF64 binary with .text, .note.gnu.build-id, and .shstrtab."""
    strtab = b"\x00.text\x00.note.gnu.build-id\x00.shstrtab\x00"
    off_text = 64
    off_note = off_text + len(text_bytes)
    off_str = off_note + len(note_bytes)
    off_sh = off_str + len(strtab)

    ei_data = 1 if endian == "<" else 2
    ehdr = bytearray(64)
    ehdr[0:4] = b"\x7fELF"
    ehdr[4] = 2  # ELFCLASS64
    ehdr[5] = ei_data
    ehdr[6] = 1
    struct.pack_into(endian + "Q", ehdr, 40, off_sh)
    struct.pack_into(endian + "HHH", ehdr, 58, 64, 4, 3)

    sh_fmt = endian + "IIQQQQIIQQ"
    sh_null = struct.pack(sh_fmt, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0)
    sh_text = struct.pack(sh_fmt, 1, 1, 6, 0, off_text, len(text_bytes), 0, 0, 1, 0)
    sh_note = struct.pack(sh_fmt, 7, 7, 2, 0, off_note, len(note_bytes), 0, 0, 1, 0)
    sh_str = struct.pack(sh_fmt, 26, 3, 0, 0, off_str, len(strtab), 0, 0, 1, 0)
    return bytes(ehdr) + text_bytes + note_bytes + strtab + sh_null + sh_text + sh_note + sh_str


def _make_fake_elf32(text_bytes: bytes) -> bytes:
    """Build a minimal valid little-endian ELF32 binary with .text and .shstrtab."""
    strtab = b"\x00.text\x00.shstrtab\x00"
    off_text = 52
    off_str = off_text + len(text_bytes)
    off_sh = off_str + len(strtab)

    ehdr = bytearray(52)
    ehdr[0:4] = b"\x7fELF"
    ehdr[4] = 1  # ELFCLASS32
    ehdr[5] = 1  # ELFDATA2LSB
    ehdr[6] = 1
    struct.pack_into("<I", ehdr, 32, off_sh)
    struct.pack_into("<HHH", ehdr, 46, 40, 3, 2)

    sh_fmt = "<IIIIIIIIII"
    sh_null = struct.pack(sh_fmt, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0)
    sh_text = struct.pack(sh_fmt, 1, 1, 6, 0, off_text, len(text_bytes), 0, 0, 1, 0)
    sh_str = struct.pack(sh_fmt, 7, 3, 0, 0, off_str, len(strtab), 0, 0, 1, 0)
    return bytes(ehdr) + text_bytes + strtab + sh_null + sh_text + sh_str


def _make_fake_pe(timestamp: int, checksum: int, rdata: bytes, overlay: bytes = b"") -> bytes:
    """Build a minimal valid PE/COFF binary with one .rdata section and optional overlay."""
    pe_off = 0x80
    opt_size = 0x70
    sec_off = pe_off + 24 + opt_size
    raw_ptr = 0x200
    buf = bytearray(raw_ptr + len(rdata))
    buf[0:2] = b"MZ"
    struct.pack_into("<I", buf, 0x3C, pe_off)
    buf[pe_off:pe_off + 4] = b"PE\x00\x00"
    struct.pack_into("<HHIIIHH", buf, pe_off + 4, 0x8664, 1, timestamp, 0, 0, opt_size, 0x22)
    struct.pack_into("<H", buf, pe_off + 24, 0x20B)  # PE32+
    struct.pack_into("<I", buf, pe_off + 24 + 64, checksum)
    buf[sec_off:sec_off + 8] = b".rdata\x00\x00"
    struct.pack_into("<II", buf, sec_off + 16, len(rdata), raw_ptr)
    buf[raw_ptr:raw_ptr + len(rdata)] = rdata
    return bytes(buf) + overlay


def _make_fake_macho64(uuid_bytes: bytes, cstring_bytes: bytes, sig_bytes: bytes,
                       endian: str = "<") -> bytes:
    """Build a minimal Mach-O 64-bit binary with LC_UUID, LC_SEGMENT_64, LC_SYMTAB, LC_CODE_SIGNATURE."""
    magic = b"\xcf\xfa\xed\xfe" if endian == "<" else b"\xfe\xed\xfa\xcf"
    hdr_size = 32
    lc_uuid_size = 24
    lc_seg_size = 72 + 80
    lc_sym_size = 24
    lc_sig_size = 16
    cmds_size = lc_uuid_size + lc_seg_size + lc_sym_size + lc_sig_size

    off_cstring = hdr_size + cmds_size
    off_syms = off_cstring + len(cstring_bytes)
    syms = b"\x00" * 16
    off_strs = off_syms + len(syms)
    strs = b"\x00_main\x00"
    off_sig = off_strs + len(strs)

    hdr = bytearray(hdr_size)
    hdr[0:4] = magic
    struct.pack_into(endian + "II", hdr, 16, 4, cmds_size)

    lc_uuid = struct.pack(endian + "II", 0x1B, lc_uuid_size) + uuid_bytes[:16].ljust(16, b"\x00")
    lc_seg = bytearray(lc_seg_size)
    struct.pack_into(endian + "II", lc_seg, 0, 0x19, lc_seg_size)
    lc_seg[8:14] = b"__TEXT"
    struct.pack_into(endian + "I", lc_seg, 64, 1)
    lc_seg[72:81] = b"__cstring"
    struct.pack_into(endian + "Q", lc_seg, 72 + 40, len(cstring_bytes))
    struct.pack_into(endian + "I", lc_seg, 72 + 48, off_cstring)

    lc_sym = struct.pack(endian + "IIIIII", 0x2, lc_sym_size, off_syms, 1, off_strs, len(strs))
    lc_sig = struct.pack(endian + "IIII", 0x1D, lc_sig_size, off_sig, len(sig_bytes))
    return bytes(hdr) + lc_uuid + bytes(lc_seg) + lc_sym + lc_sig + cstring_bytes + syms + strs + sig_bytes


class PackageReleaseTests(unittest.TestCase):
    def _make_fake_repo(self, root: Path, version: str = "1.2.3") -> None:
        root.mkdir(parents=True, exist_ok=True)
        (root / "CMakeLists.txt").write_text(f"project(hyperroute VERSION {version})\n", encoding="utf-8")
        for name in ("README.md", "LICENSE", "NOTICE"):
            (root / name).write_text(f"{name} text\n", encoding="utf-8")
        (root / "tools").mkdir(parents=True, exist_ok=True)
        for mod in cz.IPC_SHARED:
            (root / "tools" / mod).write_text("# tool module\n", encoding="utf-8")
        from release_prompt_bundle import cli_files
        for rel in cli_files(Path(ROOT)):
            dst = root / rel
            dst.parent.mkdir(parents=True, exist_ok=True)
            dst.write_text("# fixture\n", encoding="utf-8")
        pdir = root / "kicad_plugin" / "hyperroute"
        pdir.mkdir(parents=True, exist_ok=True)
        (pdir / "__init__.py").write_text("# swig\n", encoding="utf-8")
        (pdir / "plugin.py").write_text("# swig plugin\n", encoding="utf-8")
        idir = root / "kicad_plugin" / "hyperroute_ipc"
        idir.mkdir(parents=True, exist_ok=True)
        (idir / "main.py").write_text("# ipc\n", encoding="utf-8")
        (idir / "plugin.json").write_text("{}\n", encoding="utf-8")
        (idir / "requirements.txt").write_text("\n", encoding="utf-8")
        (idir / "icon.png").write_bytes(b"\x89PNG\r\n\x1a\n")

    def test_epoch_parsing_and_clamping(self):
        self.assertEqual(pr.parse_epoch("1700000000"), 1700000000)
        self.assertEqual(pr.parse_epoch(0), 0)
        for bad in ("-1", "abc", "", True):
            with self.subTest(bad=bad):
                with self.assertRaises(ValueError):
                    pr.parse_epoch(bad)
        self.assertEqual(pr.zip_date_time(0), (1980, 1, 1, 0, 0, 0))
        self.assertEqual(pr.zip_date_time(1700000001), pr.zip_date_time(1700000000))
        self.assertEqual(pr.zip_date_time(9999999999)[0], 2107)

    def test_resolve_source_date_epoch_precedence(self):
        self.assertEqual(pr.resolve_source_date_epoch("1700000002", env={"SOURCE_DATE_EPOCH": "1600000000"}),
                         1700000002)
        self.assertEqual(pr.resolve_source_date_epoch(None, env={"SOURCE_DATE_EPOCH": "1600000000"}), 1600000000)
        with tempfile.TemporaryDirectory() as d:
            repo = Path(d) / "repo"
            repo.mkdir()
            with self.assertRaises(ValueError):
                pr.resolve_source_date_epoch(None, root=str(repo), env={})
            if shutil.which("git"):
                env = dict(os.environ, GIT_AUTHOR_NAME="Test", GIT_AUTHOR_EMAIL="t@example.com",
                           GIT_COMMITTER_NAME="Test", GIT_COMMITTER_EMAIL="t@example.com",
                           GIT_AUTHOR_DATE="1700000100 +0000", GIT_COMMITTER_DATE="1700000100 +0000")
                subprocess.run(["git", "-C", str(repo), "init"], check=True, capture_output=True)
                (repo / "a.txt").write_text("hi\n", encoding="utf-8")
                subprocess.run(["git", "-C", str(repo), "add", "a.txt"], check=True, capture_output=True)
                subprocess.run(["git", "-C", str(repo), "commit", "-m", "init"], check=True, capture_output=True, env=env)
                self.assertEqual(pr.resolve_source_date_epoch(None, root=str(repo), env={}), 1700000100)

    def test_deterministic_zip_ignores_order_paths_and_mtimes(self):
        with tempfile.TemporaryDirectory() as d:
            dir_a = Path(d) / "alpha"
            dir_b = Path(d) / "beta" / "nested"
            dir_a.mkdir(parents=True)
            dir_b.mkdir(parents=True)
            for folder, mtime in ((dir_a, 1700000010), (dir_b, 1750000090)):
                (folder / "hyperroute").write_bytes(b"#!/bin/sh\necho hi\n")
                (folder / "README.md").write_text("hello\n", encoding="utf-8")
                for p in folder.iterdir():
                    os.utime(p, (mtime, mtime))
            zip_a = str(Path(d) / "a.zip")
            zip_b = str(Path(d) / "b.zip")
            h_a = pr.write_deterministic_zip(zip_a, [
                ("README.md", str(dir_a / "README.md")),
                ("hyperroute", str(dir_a / "hyperroute")),
            ], epoch=1700000001)
            h_b = pr.write_deterministic_zip(zip_b, [
                ("hyperroute", str(dir_b / "hyperroute")),
                ("README.md", str(dir_b / "README.md")),
            ], epoch=1700000000)
            self.assertEqual(h_a, h_b)
            with zipfile.ZipFile(zip_a) as zf:
                self.assertEqual(zf.namelist(), ["README.md", "hyperroute"])
                for name, want_mode in (("README.md", pr.FILE_MODE_REGULAR), ("hyperroute", pr.FILE_MODE_EXECUTABLE)):
                    info = zf.getinfo(name)
                    self.assertEqual(info.create_system, 3)
                    self.assertEqual(info.extra, b"")
                    self.assertEqual(info.comment, b"")
                    self.assertEqual(info.external_attr, want_mode << 16)
                    self.assertEqual(info.date_time, pr.zip_date_time(1700000000))

    def test_invalid_archive_paths_and_duplicates_rejected(self):
        with tempfile.TemporaryDirectory() as d:
            f = Path(d) / "f.txt"
            f.write_text("x", encoding="utf-8")
            out = str(Path(d) / "out.zip")
            for bad in ("a\\b", "/abs", "dir/"):
                with self.assertRaises(ValueError):
                    pr.write_deterministic_zip(out, [(bad, str(f))], 1700000000)
            with self.assertRaises(ValueError):
                pr.write_deterministic_zip(out, [("dup.txt", str(f)), ("dup.txt", str(f))], 1700000000)

    def test_package_release_all_platforms_and_errors(self):
        with tempfile.TemporaryDirectory() as d:
            repo_a = Path(d) / "repo-a"
            repo_b = Path(d) / "repo-b" / "deep"
            self._make_fake_repo(repo_a)
            self._make_fake_repo(repo_b)
            for platform in ("linux-x86_64", "macos-arm64", "windows-x86_64"):
                exe = cz.exe_name(platform)
                bin_a = Path(d) / f"bin-a-{platform}" / exe
                bin_b = Path(d) / f"bin-b-{platform}" / exe
                bin_a.parent.mkdir()
                bin_b.parent.mkdir()
                bin_a.write_bytes(b"binary-bytes-" + platform.encode("ascii"))
                bin_b.write_bytes(b"binary-bytes-" + platform.encode("ascii"))
                os.utime(bin_a, (1700000100, 1700000100))
                os.utime(bin_b, (1760000900, 1760000900))
                out_a = str(Path(d) / f"out-a-{platform}")
                out_b = str(Path(d) / f"out-b-{platform}")
                code_a, txt_a = _run_main(pr, [
                    "--binary", str(bin_a), "--tag", "v1.2.3", "--platform", platform,
                    "--out-dir", out_a, "--source-date-epoch", "1700000000", "--root", str(repo_a),
                ])
                code_b, _ = _run_main(pr, [
                    "--binary", str(bin_b), "--tag", "v1.2.3", "--platform", platform,
                    "--out-dir", out_b, "--source-date-epoch", "1700000000", "--root", str(repo_b),
                ])
                self.assertEqual(code_a, 0, txt_a)
                self.assertEqual(code_b, 0)
                cmp_code, cmp_out = _run_main(cr, [out_a, out_b])
                self.assertEqual(cmp_code, 0, cmp_out)
                sources = cz.plugin_sources(str(repo_a))
                ipc = cz.ipc_sources(str(repo_a))
                tools = cz.tool_modules(str(repo_a))
                for zname in os.listdir(out_a):
                    self.assertEqual(cz.zip_problems(os.path.join(out_a, zname), "1.2.3", sources,
                                                     ipc=ipc, tools=tools), [])

            # Error paths
            code, out = _run_main(pr, ["--binary", str(Path(d) / "missing"), "--tag", "v1.2.3",
                                       "--platform", "linux-x86_64", "--out-dir", str(Path(d) / "err"),
                                       "--source-date-epoch", "1700000000", "--root", str(repo_a)])
            self.assertEqual(code, 1)
            self.assertIn("binary does not exist", out)
            code, out = _run_main(pr, ["--binary", str(bin_a), "--tag", "v9.9.9",
                                       "--platform", "linux-x86_64", "--out-dir", str(Path(d) / "err"),
                                       "--source-date-epoch", "1700000000", "--root", str(repo_a)])
            self.assertEqual(code, 1)
            self.assertIn("does not match", out)
            (repo_a / "CMakeLists.txt").write_text("project(hyperroute)\n", encoding="utf-8")
            code, out = _run_main(pr, ["--binary", str(bin_a), "--tag", "v1.2.3",
                                       "--platform", "linux-x86_64", "--out-dir", str(Path(d) / "err"),
                                       "--source-date-epoch", "1700000000", "--root", str(repo_a)])
            self.assertEqual(code, 1)
            self.assertIn("no project", out)
            with io.StringIO() as err_buf:
                old_err = sys.stderr
                sys.stderr = err_buf
                try:
                    self.assertEqual(_run_main(pr, ["--bad-flag"])[0], 64)
                    self.assertEqual(_run_main(pr, ["--help"])[0], 0)
                finally:
                    sys.stderr = old_err


class CheckReproducibleTests(unittest.TestCase):
    def test_raw_and_prefix_diffs(self):
        self.assertTrue(cr.compare_bytes(b"abc", b"abc")["equal"])
        diff = cr.compare_bytes(b"abcdef", b"abcXef")
        self.assertFalse(diff["equal"])
        self.assertEqual(diff["first_diff_offset"], 3)
        self.assertEqual(diff["format"], "raw")
        self.assertIn("0x3", diff["location"])

        prefix = cr.compare_bytes(b"abc", b"abcdef")
        self.assertEqual(prefix["first_diff_offset"], 3)

    def test_elf64_and_elf32_section_localization(self):
        for endian in ("<", ">"):
            a = _make_fake_elf64(b"\x01\x02\x03\x04", endian=endian)
            b = _make_fake_elf64(b"\x01\x02\xff\x04", endian=endian)
            res = cr.compare_bytes(a, b)
            self.assertEqual(res["format"], "elf")
            self.assertIn(".note.gnu.build-id", res["location"])
            self.assertEqual(res["diff_sections"], [".note.gnu.build-id"])
        e32_a = _make_fake_elf32(b"\x90\x90\x90\x90")
        e32_b = _make_fake_elf32(b"\x90\xcc\x90\x90")
        res32 = cr.compare_bytes(e32_a, e32_b)
        self.assertEqual(res32["format"], "elf")
        self.assertIn(".text", res32["location"])

    def test_pe_header_section_and_overlay_localization(self):
        a = _make_fake_pe(0x11111111, 0x0, b"same-data")
        b_ts = _make_fake_pe(0x22222222, 0x0, b"same-data")
        res_ts = cr.compare_bytes(a, b_ts)
        self.assertEqual(res_ts["format"], "pe")
        self.assertIn("COFF TimeDateStamp", res_ts["location"])

        b_chk = _make_fake_pe(0x11111111, 0x1234, b"same-data")
        self.assertIn("CheckSum", cr.compare_bytes(a, b_chk)["location"])

        b_sec = _make_fake_pe(0x11111111, 0x0, b"diff-data")
        res_sec = cr.compare_bytes(a, b_sec)
        self.assertIn("PE section .rdata", res_sec["location"])

        b_ov = _make_fake_pe(0x11111111, 0x0, b"same-data", overlay=b"SIG1")
        a_ov = _make_fake_pe(0x11111111, 0x0, b"same-data", overlay=b"SIG2")
        self.assertIn("PE overlay", cr.compare_bytes(a_ov, b_ov)["location"])

    def test_macho_uuid_section_and_signature_localization(self):
        for endian in ("<", ">"):
            a = _make_fake_macho64(b"\x11" * 16, b"hello\x00", b"sigA", endian=endian)
            b_uuid = _make_fake_macho64(b"\x22" * 16, b"hello\x00", b"sigA", endian=endian)
            res = cr.compare_bytes(a, b_uuid)
            self.assertEqual(res["format"], "macho")
            self.assertIn("LC_UUID", res["location"])

            b_cstr = _make_fake_macho64(b"\x11" * 16, b"world\x00", b"sigA", endian=endian)
            self.assertIn("__TEXT,__cstring", cr.compare_bytes(a, b_cstr)["location"])

            b_sig = _make_fake_macho64(b"\x11" * 16, b"hello\x00", b"sigB", endian=endian)
            self.assertIn("LC_CODE_SIGNATURE", cr.compare_bytes(a, b_sig)["location"])

    def test_zip_recursive_metadata_order_and_member_diffs(self):
        def make_zip(items, date_time=(2026, 1, 1, 0, 0, 0), extra=b""):
            buf = io.BytesIO()
            with zipfile.ZipFile(buf, "w", compression=zipfile.ZIP_DEFLATED) as zf:
                for name, data in items:
                    info = zipfile.ZipInfo(name, date_time=date_time)
                    info.extra = extra
                    zf.writestr(info, data)
            return buf.getvalue()

        elf_a = _make_fake_elf64(b"\xaa\xbb\xcc\xdd")
        elf_b = _make_fake_elf64(b"\xaa\x00\xcc\xdd")
        za = make_zip([("hyperroute", elf_a), ("LICENSE", b"agpl")])
        zb = make_zip([("hyperroute", elf_b), ("LICENSE", b"agpl")])
        res = cr.compare_bytes(za, zb)
        self.assertEqual(res["format"], "zip")
        self.assertIn("ZIP member hyperroute", res["location"])
        self.assertIn(".note.gnu.build-id", res["location"])

        # Metadata diff (timestamp)
        zm = make_zip([("hyperroute", elf_a), ("LICENSE", b"agpl")], date_time=(2026, 1, 2, 0, 0, 0))
        res_m = cr.compare_bytes(za, zm)
        self.assertIn("date_time", res_m["location"])

        # Entry order diff
        zo = make_zip([("LICENSE", b"agpl"), ("hyperroute", elf_a)])
        res_o = cr.compare_bytes(za, zo)
        self.assertIn("ZIP entry order", res_o["location"])

        # Missing/extra member
        ze = make_zip([("LICENSE", b"agpl")])
        res_e = cr.compare_bytes(za, ze)
        self.assertIn("only_in_a", res_e["location"])

        # Corrupt zip header
        bad_a = b"PK\x03\x04corruptA"
        bad_b = b"PK\x03\x04corruptB"
        self.assertIn("invalid zip", cr.compare_bytes(bad_a, bad_b)["location"])

    def test_cli_directories_json_allow_diff_and_errors(self):
        with tempfile.TemporaryDirectory() as d:
            da, db = Path(d) / "a", Path(d) / "b"
            da.mkdir()
            db.mkdir()
            # Empty directories fail
            code, out = _run_main(cr, [str(da), str(db)])
            self.assertEqual(code, 1)
            self.assertIn("no files found", out)

            (da / "linux.zip").write_bytes(b"same")
            (db / "linux.zip").write_bytes(b"same")
            (da / "win.zip").write_bytes(b"win-a")
            (db / "win.zip").write_bytes(b"win-b")
            report_path = str(Path(d) / "sub" / "report.json")
            code, out = _run_main(cr, [str(da), str(db), "--json", report_path])
            self.assertEqual(code, 1)
            self.assertIn("MATCH: linux.zip", out)
            self.assertIn("DIFF: win.zip", out)
            data = json.loads(Path(report_path).read_text(encoding="utf-8"))
            self.assertFalse(data["ok"])

            # --allow-diff accepts matching diff
            code, out = _run_main(cr, [str(da), str(db), "--allow-diff", "win*.zip"])
            self.assertEqual(code, 0, out)
            self.assertIn("ALLOWED_DIFF: win.zip", out)

            # Missing file in one directory fails
            (da / "extra.zip").write_bytes(b"x")
            code, out = _run_main(cr, [str(da), str(db), "--allow-diff", "win*.zip"])
            self.assertEqual(code, 1)
            self.assertIn("only in a", out)
            (da / "extra.zip").unlink()
            (db / "extra_b.zip").write_bytes(b"y")
            code, out = _run_main(cr, [str(da), str(db), "--allow-diff", "win*.zip"])
            self.assertEqual(code, 1)
            self.assertIn("only in b", out)
            (db / "extra_b.zip").unlink()

            # CLI report formatting for ELF section diffs and ZIP diffs
            elf_a = Path(d) / "a.elf"
            elf_b = Path(d) / "b.elf"
            elf_a.write_bytes(_make_fake_elf64(b"\x01\x02\x03\x04"))
            elf_b.write_bytes(_make_fake_elf64(b"\x01\xff\x03\x04"))
            code, out = _run_main(cr, [str(elf_a), str(elf_b)])
            self.assertEqual(code, 1)
            self.assertIn("differing sections: .note.gnu.build-id", out)

            zip_a = Path(d) / "za.zip"
            zip_b = Path(d) / "zb.zip"
            with zipfile.ZipFile(zip_a, "w") as zf:
                zf.writestr(zipfile.ZipInfo("hyperroute", (2026, 1, 1, 0, 0, 0)), elf_a.read_bytes())
                zf.writestr(zipfile.ZipInfo("README.md", (2026, 1, 1, 0, 0, 0)), b"a")
            with zipfile.ZipFile(zip_b, "w") as zf:
                zf.writestr(zipfile.ZipInfo("hyperroute", (2026, 1, 2, 0, 0, 0)), elf_b.read_bytes())
                zf.writestr(zipfile.ZipInfo("OTHER.md", (2026, 1, 1, 0, 0, 0)), b"b")
            code, out = _run_main(cr, [str(zip_a), str(zip_b)])
            self.assertEqual(code, 1)
            self.assertIn("zip member hyperroute: metadata differs", out)
            self.assertIn("zip member hyperroute: sha256_a=", out)
            self.assertIn("zip: only_in_a README.md", out)
            self.assertIn("zip: only_in_b OTHER.md", out)

            # Single-file comparison and file-vs-dir error
            code, out = _run_main(cr, [str(da / "linux.zip"), str(db / "linux.zip")])
            self.assertEqual(code, 0, out)
            code, out = _run_main(cr, [str(da / "linux.zip"), str(db)])
            self.assertEqual(code, 1)

            with io.StringIO() as err_buf:
                old_err = sys.stderr
                sys.stderr = err_buf
                try:
                    self.assertEqual(_run_main(cr, ["--nope"])[0], 64)
                    self.assertEqual(_run_main(cr, ["--help"])[0], 0)
                finally:
                    sys.stderr = old_err


class ReproducibleReleaseContractTests(unittest.TestCase):
    def test_cmake_reproducible_flags_and_sorted_glob(self):
        text = Path(ROOT, "CMakeLists.txt").read_text(encoding="utf-8")
        self.assertIn("option(KR_REPRODUCIBLE_BUILD", text)
        self.assertIn("list(SORT symptom_pages)", text)
        for token in (
            "-ffile-prefix-map=${CMAKE_CURRENT_SOURCE_DIR}=src",
            "-ffile-prefix-map=${CMAKE_CURRENT_BINARY_DIR}=build",
            "-Wl,--build-id=none",
            "-Wl,-oso_prefix,${CMAKE_CURRENT_BINARY_DIR}/",
            "ZERO_AR_DATE=1",
            "/experimental:deterministic",
            "/Brepro",
            "/NOCOFFGRPINFO",
            "/PDBALTPATH:$<TARGET_FILE_BASE_NAME:${_kr_target}>.pdb",
            "/pathmap:${_kr_bin_native}=build",
            "/pathmap:${_kr_src_native}=src",
        ):
            self.assertIn(token, text)
        # Modern macOS arm64 dyld rejects binaries without LC_UUID (SIGABRT / -6).
        self.assertNotIn("-Wl,-no_uuid", text)
        # Verify prefix-map order for GCC (src before bin) and MSVC (bin before src)
        self.assertLess(
            text.index("-ffile-prefix-map=${CMAKE_CURRENT_SOURCE_DIR}=src"),
            text.index("-ffile-prefix-map=${CMAKE_CURRENT_BINARY_DIR}=build"),
        )
        self.assertLess(
            text.index("/pathmap:${_kr_bin_native}=build"),
            text.index("/pathmap:${_kr_src_native}=src"),
        )

    def test_cpp_tests_do_not_use_file_macro_for_paths(self):
        # Reproducible builds remap __FILE__ via -ffile-prefix-map and /pathmap,
        # which breaks fixture lookups from out-of-tree build directories.
        offenders = []
        non_ascii_cases = []
        for cpp in sorted((Path(ROOT) / "tests").glob("*.cpp")):
            text = cpp.read_text(encoding="utf-8")
            if "__FILE__" in text:
                offenders.append(cpp.name)
            for lineno, line in enumerate(text.splitlines(), 1):
                if "TEST_CASE(" in line and any(ord(ch) > 127 for ch in line):
                    non_ascii_cases.append(f"{cpp.name}:{lineno}")
        self.assertEqual(offenders, [], "Use KR_SOURCE_DIR instead of __FILE__ in C++ tests")
        self.assertEqual(non_ascii_cases, [], "Use ASCII characters in Catch2 TEST_CASE names for Windows ctest")

    def test_release_workflow_two_builds_and_verify_gate(self):
        text = Path(ROOT, ".github", "workflows", "release.yml").read_text(encoding="utf-8")
        for token in (
            "attempt: a",
            "attempt: b",
            "src_dir: src-a",
            "src_dir: src-b/nested",
            "-DKR_REPRODUCIBLE_BUILD=ON",
            "-DKR_WERROR=\"${{ runner.os == 'macOS' }}\"",
            "ZERO_AR_DATE:",
            "tools/package_release.py",
            "tools/check_reproducible.py dist-a dist-b",
            "needs: verify",
        ):
            self.assertIn(token, text)

    def test_live_router_packages_deterministically_and_passes_release_check(self):
        router = os.environ.get("KR_ROUTER")
        if not router or not os.path.isfile(router):
            if os.environ.get("KR_REQUIRE_LIVE") == "1":
                self.fail("KR_ROUTER is required when KR_REQUIRE_LIVE=1")
            self.skipTest("Set KR_ROUTER to run the live release packaging check")
        version = cv.cmake_version(Path(ROOT, "CMakeLists.txt").read_text(encoding="utf-8"))
        tag = f"v{version}"
        platform = "windows-x86_64" if os.name == "nt" else ("macos-arm64" if sys.platform == "darwin" else "linux-x86_64")
        epoch = 1700000000
        with tempfile.TemporaryDirectory() as d:
            out_a, out_b = Path(d) / "dist-a", Path(d) / "nested" / "dist-b"
            for out in (out_a, out_b):
                code, msg = _run_main(pr, [
                    "--binary", router, "--tag", tag, "--platform", platform,
                    "--out-dir", str(out), "--source-date-epoch", str(epoch), "--root", ROOT,
                ])
                self.assertEqual(code, 0, msg)
                zips = sorted(str(path) for path in out.glob("*.zip"))
                chk_code, chk_out = _run_main(cz, ["--run", *zips])
                self.assertEqual(chk_code, 0, chk_out)
                # The PCM builder validates both the ZIP and its separate download metadata.
                package = pcm.build(out, platform, Path(router), epoch)
                with zipfile.ZipFile(package) as archive:
                    self.assertEqual(archive.read("plugins/bin/" + cz.exe_name(platform)), Path(router).read_bytes())
                    self.assertEqual({info.date_time for info in archive.infolist()}, {pr.zip_date_time(epoch)})
            cmp_code, cmp_out = _run_main(cr, [str(out_a), str(out_b)])
            self.assertEqual(cmp_code, 0, cmp_out)


if __name__ == "__main__":
    unittest.main()
