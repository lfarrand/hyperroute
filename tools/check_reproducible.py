#!/usr/bin/env python3
# SPDX-License-Identifier: AGPL-3.0-or-later
# Copyright (C) 2026 Lee Farrand
"""Compare two builds for bit-identical reproducibility (plan item 316).

This tool compares two files (binaries or zip archives) or two directories of
release artifacts. When two files differ, it prints both SHA-256 digests, the
first differing byte offset, and the ELF, PE, Mach-O, or ZIP location of that
difference.

Usage:
  python3 tools/check_reproducible.py PATH_A PATH_B [--json REPORT] [--allow-diff GLOB ...]

Exit status:
  0  all compared artifacts match bit for bit (or every difference matches --allow-diff)
  1  at least one required artifact differs or is missing
  64 bad command line
"""
from __future__ import annotations

import argparse
import fnmatch
import hashlib
import io
import json
import os
import struct
import sys
import zipfile
from typing import Any


def sha256_bytes(data: bytes) -> str:
    return hashlib.sha256(data).hexdigest()


def first_diff_offset(data_a: bytes, data_b: bytes) -> int | None:
    """Return the first byte index where two byte strings differ, or None if equal."""
    if data_a == data_b:
        return None
    limit = min(len(data_a), len(data_b))
    chunk = 65536
    for start in range(0, limit, chunk):
        end = min(start + chunk, limit)
        if data_a[start:end] != data_b[start:end]:
            for idx in range(start, end):
                if data_a[idx] != data_b[idx]:
                    return idx
    return limit


def detect_format(data: bytes) -> str:
    """Identify the binary or archive container format from its magic bytes."""
    if data.startswith((b"PK\x03\x04", b"PK\x05\x06")):
        return "zip"
    if data.startswith(b"\x7fELF") and len(data) >= 52:
        return "elf"
    if data.startswith(b"MZ") and len(data) >= 0x40:
        pe_off = struct.unpack_from("<I", data, 0x3C)[0]
        if pe_off + 24 <= len(data) and data[pe_off:pe_off + 4] == b"PE\x00\x00":
            return "pe"
    if len(data) >= 28 and data[:4] in (
        b"\xfe\xed\xfa\xce",
        b"\xce\xfa\xed\xfe",
        b"\xfe\xed\xfa\xcf",
        b"\xcf\xfa\xed\xfe",
    ):
        return "macho"
    return "raw"


def _elf_sections(data: bytes) -> list[tuple[str, int, int]]:
    """Return (section_name, file_offset, size) for each non-NOBITS ELF section."""
    if len(data) < 52 or not data.startswith(b"\x7fELF"):
        return []
    ei_class = data[4]
    ei_data = data[5]
    endian = "<" if ei_data == 1 else ">" if ei_data == 2 else ""
    if not endian:
        return []
    if ei_class == 2 and len(data) >= 64:
        e_shoff = struct.unpack_from(endian + "Q", data, 40)[0]
        e_shentsize, e_shnum, e_shstrndx = struct.unpack_from(endian + "HHH", data, 58)
        sh_fmt = endian + "IIQQQQIIQQ"
        min_sh = 64
    elif ei_class == 1 and len(data) >= 52:
        e_shoff = struct.unpack_from(endian + "I", data, 32)[0]
        e_shentsize, e_shnum, e_shstrndx = struct.unpack_from(endian + "HHH", data, 46)
        sh_fmt = endian + "IIIIIIIIII"
        min_sh = 40
    else:
        return []
    if e_shoff == 0 or e_shnum == 0 or e_shentsize < min_sh:
        return []
    if e_shoff + e_shnum * e_shentsize > len(data):
        return []

    raw_sections = []
    for i in range(e_shnum):
        pos = e_shoff + i * e_shentsize
        fields = struct.unpack_from(sh_fmt, data, pos)
        raw_sections.append((fields[0], fields[1], fields[4], fields[5]))

    strtab = b""
    if e_shstrndx < len(raw_sections):
        _, _, str_off, str_size = raw_sections[e_shstrndx]
        if str_off + str_size <= len(data):
            strtab = data[str_off:str_off + str_size]

    out: list[tuple[str, int, int]] = []
    for sh_name, sh_type, sh_offset, sh_size in raw_sections:
        if sh_type == 8 or sh_size == 0:  # SHT_NOBITS occupies no bytes in file
            continue
        if sh_name < len(strtab):
            end = strtab.find(b"\x00", sh_name)
            name = strtab[sh_name:end if end != -1 else len(strtab)].decode("ascii", errors="replace")
        else:
            name = ""
        out.append((name or f"section_{len(out)}", sh_offset, sh_size))
    return out


def _describe_elf(data_a: bytes, data_b: bytes, offset: int) -> dict[str, Any]:
    secs_a = _elf_sections(data_a)
    secs_b = _elf_sections(data_b)
    location = "ELF header or metadata"
    for name, off, size in secs_a:
        if off <= offset < off + size:
            location = f"ELF section {name} (+0x{offset - off:x})"
            break
    map_a = {name: (off, size) for name, off, size in secs_a}
    map_b = {name: (off, size) for name, off, size in secs_b}
    diff_sections = []
    for name in sorted(set(map_a) | set(map_b)):
        if name not in map_a or name not in map_b:
            diff_sections.append(name)
            continue
        oa, sa = map_a[name]
        ob, sb = map_b[name]
        if sa != sb or data_a[oa:oa + sa] != data_b[ob:ob + sb]:
            diff_sections.append(name)
    return {"location": location, "diff_sections": diff_sections}


def _pe_regions(data: bytes) -> list[tuple[str, int, int]]:
    """Return labeled byte ranges (name, offset, size) for a PE/COFF image."""
    if len(data) < 0x40 or not data.startswith(b"MZ"):
        return []
    pe_off = struct.unpack_from("<I", data, 0x3C)[0]
    if pe_off + 24 > len(data) or data[pe_off:pe_off + 4] != b"PE\x00\x00":
        return []
    _, num_sections, _, _, _, opt_size, _ = struct.unpack_from("<HHIIIHH", data, pe_off + 4)
    regions: list[tuple[str, int, int]] = [
        ("COFF TimeDateStamp", pe_off + 8, 4),
    ]
    opt_off = pe_off + 24
    if opt_size >= 68 and opt_off + opt_size <= len(data):
        regions.append(("PE OptionalHeader.CheckSum", opt_off + 64, 4))
    sec_off = opt_off + opt_size
    max_end = sec_off + num_sections * 40
    for i in range(num_sections):
        pos = sec_off + i * 40
        if pos + 40 > len(data):
            break
        raw_name = data[pos:pos + 8].split(b"\x00", 1)[0].decode("ascii", errors="replace")
        raw_size, raw_ptr = struct.unpack_from("<II", data, pos + 16)
        if raw_size > 0 and raw_ptr > 0:
            regions.append((f"PE section {raw_name or f'sec_{i}'}", raw_ptr, raw_size))
            max_end = max(max_end, raw_ptr + raw_size)
    if max_end < len(data):
        regions.append(("PE overlay", max_end, len(data) - max_end))
    return regions


def _describe_pe(data_a: bytes, data_b: bytes, offset: int) -> dict[str, Any]:
    regs_a = _pe_regions(data_a)
    regs_b = _pe_regions(data_b)
    location = "PE header"
    for name, off, size in regs_a:
        if off <= offset < off + size:
            location = f"{name} (+0x{offset - off:x})"
            break
    map_a = {name: (off, size) for name, off, size in regs_a}
    map_b = {name: (off, size) for name, off, size in regs_b}
    diff_sections = []
    for name in sorted(set(map_a) | set(map_b)):
        if name not in map_a or name not in map_b:
            diff_sections.append(name)
            continue
        oa, sa = map_a[name]
        ob, sb = map_b[name]
        if sa != sb or data_a[oa:oa + sa] != data_b[ob:ob + sb]:
            diff_sections.append(name)
    return {"location": location, "diff_sections": diff_sections}


_MACHO_CMD_NAMES = {
    0x1: "LC_SEGMENT",
    0x2: "LC_SYMTAB",
    0xB: "LC_DYSYMTAB",
    0x19: "LC_SEGMENT_64",
    0x1B: "LC_UUID",
    0x1D: "LC_CODE_SIGNATURE",
    0x26: "LC_FUNCTION_STARTS",
    0x29: "LC_DATA_IN_CODE",
}


def _macho_regions(data: bytes) -> list[tuple[str, int, int]]:
    """Return labeled byte ranges (name, offset, size) for a Mach-O binary."""
    if len(data) < 28:
        return []
    magic = data[:4]
    if magic == b"\xcf\xfa\xed\xfe":
        endian, is64, hdr_size = "<", True, 32
    elif magic == b"\xfe\xed\xfa\xcf":
        endian, is64, hdr_size = ">", True, 32
    elif magic == b"\xce\xfa\xed\xfe":
        endian, is64, hdr_size = "<", False, 28
    elif magic == b"\xfe\xed\xfa\xce":
        endian, is64, hdr_size = ">", False, 28
    else:
        return []
    if len(data) < hdr_size:
        return []
    ncmds = struct.unpack_from(endian + "I", data, 16)[0]
    regions: list[tuple[str, int, int]] = []
    pos = hdr_size
    for _ in range(ncmds):
        if pos + 8 > len(data):
            break
        cmd, cmdsize = struct.unpack_from(endian + "II", data, pos)
        if cmdsize < 8 or pos + cmdsize > len(data):
            break
        cmd_name = _MACHO_CMD_NAMES.get(cmd, f"LC_0x{cmd:x}")
        if cmd == 0x1B:  # LC_UUID
            regions.append(("Mach-O LC_UUID", pos, cmdsize))
        elif cmd == 0x19 and is64 and cmdsize >= 72:  # LC_SEGMENT_64
            segname = data[pos + 8:pos + 24].split(b"\x00", 1)[0].decode("ascii", errors="replace")
            nsects = struct.unpack_from(endian + "I", data, pos + 64)[0]
            sec_pos = pos + 72
            for _ in range(nsects):
                if sec_pos + 80 > pos + cmdsize:
                    break
                sectname = data[sec_pos:sec_pos + 16].split(b"\x00", 1)[0].decode("ascii", errors="replace")
                size = struct.unpack_from(endian + "Q", data, sec_pos + 40)[0]
                fileoff = struct.unpack_from(endian + "I", data, sec_pos + 48)[0]
                if size > 0 and fileoff > 0:
                    regions.append((f"Mach-O {segname},{sectname}", fileoff, size))
                sec_pos += 80
        elif cmd == 0x2 and cmdsize >= 24:  # LC_SYMTAB
            symoff, nsyms, stroff, strsize = struct.unpack_from(endian + "IIII", data, pos + 8)
            sym_size = nsyms * (16 if is64 else 12)
            if sym_size > 0 and symoff > 0:
                regions.append(("Mach-O LC_SYMTAB symbols", symoff, sym_size))
            if strsize > 0 and stroff > 0:
                regions.append(("Mach-O LC_SYMTAB strings", stroff, strsize))
        elif cmd in (0x1D, 0x26, 0x29) and cmdsize >= 16:  # linkedit data commands
            dataoff, datasize = struct.unpack_from(endian + "II", data, pos + 8)
            if datasize > 0 and dataoff > 0:
                regions.append((f"Mach-O {cmd_name}", dataoff, datasize))
        pos += cmdsize
    return regions


def _describe_macho(data_a: bytes, data_b: bytes, offset: int) -> dict[str, Any]:
    regs_a = _macho_regions(data_a)
    regs_b = _macho_regions(data_b)
    location = "Mach-O header or load commands"
    for name, off, size in regs_a:
        if off <= offset < off + size:
            location = f"{name} (+0x{offset - off:x})"
            break
    map_a = {name: (off, size) for name, off, size in regs_a}
    map_b = {name: (off, size) for name, off, size in regs_b}
    diff_sections = []
    for name in sorted(set(map_a) | set(map_b)):
        if name not in map_a or name not in map_b:
            diff_sections.append(name)
            continue
        oa, sa = map_a[name]
        ob, sb = map_b[name]
        if sa != sb or data_a[oa:oa + sa] != data_b[ob:ob + sb]:
            diff_sections.append(name)
    return {"location": location, "diff_sections": diff_sections}


def _zip_info_meta(info: zipfile.ZipInfo) -> dict[str, Any]:
    return {
        "date_time": list(info.date_time),
        "compress_type": info.compress_type,
        "create_system": info.create_system,
        "flag_bits": info.flag_bits,
        "internal_attr": info.internal_attr,
        "external_attr": info.external_attr,
        "extra": info.extra.hex(),
        "comment": info.comment.hex(),
    }


def _describe_zip(data_a: bytes, data_b: bytes) -> dict[str, Any]:
    try:
        zf_a = zipfile.ZipFile(io.BytesIO(data_a))
        zf_b = zipfile.ZipFile(io.BytesIO(data_b))
    except zipfile.BadZipFile as exc:
        return {"location": f"invalid zip ({exc})", "zip_diffs": []}

    with zf_a, zf_b:
        names_a = zf_a.namelist()
        names_b = zf_b.namelist()
        diffs: list[dict[str, Any]] = []
        if names_a != names_b and set(names_a) == set(names_b):
            diffs.append({"kind": "order", "message": "archive entry order differs"})
        for name in sorted(set(names_a) - set(names_b)):
            diffs.append({"kind": "only_in_a", "member": name})
        for name in sorted(set(names_b) - set(names_a)):
            diffs.append({"kind": "only_in_b", "member": name})
        for name in sorted(set(names_a) & set(names_b)):
            meta_a = _zip_info_meta(zf_a.getinfo(name))
            meta_b = _zip_info_meta(zf_b.getinfo(name))
            if meta_a != meta_b:
                changed = [k for k in meta_a if meta_a[k] != meta_b[k]]
                diffs.append({"kind": "metadata", "member": name, "fields": changed,
                              "a": {k: meta_a[k] for k in changed}, "b": {k: meta_b[k] for k in changed}})
            raw_a = zf_a.read(name)
            raw_b = zf_b.read(name)
            if raw_a != raw_b:
                inner = compare_bytes(raw_a, raw_b)
                diffs.append({"kind": "content", "member": name, "detail": inner})
        if diffs:
            first = diffs[0]
            if first["kind"] == "content":
                loc = f"ZIP member {first['member']}: {first['detail']['location']}"
            elif first["kind"] == "metadata":
                loc = f"ZIP member {first['member']} metadata ({', '.join(first['fields'])})"
            elif first["kind"] == "order":
                loc = "ZIP entry order"
            else:
                loc = f"ZIP member {first['member']} ({first['kind']})"
        else:
            loc = "ZIP container stream or central directory bytes"
        return {"location": loc, "zip_diffs": diffs}


def compare_bytes(data_a: bytes, data_b: bytes) -> dict[str, Any]:
    """Compare two byte payloads and describe the first difference."""
    result: dict[str, Any] = {
        "equal": data_a == data_b,
        "sha256_a": sha256_bytes(data_a),
        "sha256_b": sha256_bytes(data_b),
        "size_a": len(data_a),
        "size_b": len(data_b),
    }
    if result["equal"]:
        return result
    off = first_diff_offset(data_a, data_b)
    assert off is not None
    fmt = detect_format(data_a)
    result["format"] = fmt
    result["first_diff_offset"] = off
    result["hex_a"] = data_a[off:off + 16].hex()
    result["hex_b"] = data_b[off:off + 16].hex()
    if fmt == "zip":
        result.update(_describe_zip(data_a, data_b))
    elif fmt == "elf":
        result.update(_describe_elf(data_a, data_b, off))
    elif fmt == "pe":
        result.update(_describe_pe(data_a, data_b, off))
    elif fmt == "macho":
        result.update(_describe_macho(data_a, data_b, off))
    else:
        result["location"] = f"raw byte offset 0x{off:x}"
    return result


def compare_files(path_a: str, path_b: str) -> dict[str, Any]:
    """Compare two files on disk."""
    with open(path_a, "rb") as fa:
        data_a = fa.read()
    with open(path_b, "rb") as fb:
        data_b = fb.read()
    res = compare_bytes(data_a, data_b)
    res["path_a"] = path_a
    res["path_b"] = path_b
    return res


def _collect_dir_files(directory: str) -> dict[str, str]:
    out: dict[str, str] = {}
    for root, dirs, files in os.walk(directory):
        dirs.sort()
        for name in sorted(files):
            full = os.path.join(root, name)
            rel = os.path.relpath(full, directory).replace(os.sep, "/")
            out[rel] = full
    return out


def compare_paths(path_a: str, path_b: str, allow_diff: list[str] | None = None) -> dict[str, Any]:
    """Compare either two files or two artifact directories."""
    patterns = list(allow_diff or ())
    if os.path.isfile(path_a) and os.path.isfile(path_b):
        name = os.path.basename(path_a)
        res = compare_files(path_a, path_b)
        allowed = (not res["equal"]) and any(fnmatch.fnmatch(name, pat) for pat in patterns)
        res["name"] = name
        res["status"] = "match" if res["equal"] else ("allowed_diff" if allowed else "diff")
        items = [res]
        ok = res["status"] != "diff"
        return {"ok": ok, "items": items}
    if os.path.isdir(path_a) and os.path.isdir(path_b):
        files_a = _collect_dir_files(path_a)
        files_b = _collect_dir_files(path_b)
        items = []
        ok = True
        for name in sorted(set(files_a) | set(files_b)):
            if name not in files_a:
                items.append({"name": name, "equal": False, "status": "only_in_b"})
                ok = False
                continue
            if name not in files_b:
                items.append({"name": name, "equal": False, "status": "only_in_a"})
                ok = False
                continue
            res = compare_files(files_a[name], files_b[name])
            allowed = (not res["equal"]) and any(fnmatch.fnmatch(name, pat) for pat in patterns)
            res["name"] = name
            res["status"] = "match" if res["equal"] else ("allowed_diff" if allowed else "diff")
            if res["status"] == "diff":
                ok = False
            items.append(res)
        if not items:
            raise ValueError("no files found to compare")
        return {"ok": ok, "items": items}
    raise ValueError("both arguments must be existing files or existing directories")


def _print_report(report: dict[str, Any]) -> None:
    for item in report["items"]:
        status = item["status"]
        name = item["name"]
        if status == "match":
            print(f"MATCH: {name} sha256={item['sha256_a']} ({item['size_a']} bytes)")
        elif status in ("only_in_a", "only_in_b"):
            print(f"FAIL: {name} is present {status.replace('_', ' ')}")
        else:
            tag = "ALLOWED_DIFF" if status == "allowed_diff" else "DIFF"
            print(
                f"{tag}: {name} sha256_a={item['sha256_a']} sha256_b={item['sha256_b']} "
                f"size_a={item['size_a']} size_b={item['size_b']} "
                f"first_diff=0x{item['first_diff_offset']:x} ({item['location']})"
            )
            if item.get("diff_sections"):
                print(f"  differing sections: {', '.join(item['diff_sections'])}")
            for zdiff in item.get("zip_diffs", ()):
                if zdiff["kind"] == "content":
                    inner = zdiff["detail"]
                    print(
                        f"  zip member {zdiff['member']}: sha256_a={inner['sha256_a']} "
                        f"sha256_b={inner['sha256_b']} first_diff=0x{inner['first_diff_offset']:x} "
                        f"({inner['location']})"
                    )
                elif zdiff["kind"] == "metadata":
                    print(f"  zip member {zdiff['member']}: metadata differs in {', '.join(zdiff['fields'])}")
                else:
                    print(f"  zip: {zdiff['kind']} {zdiff.get('member', zdiff.get('message', ''))}".strip())


def main(argv: list[str]) -> int:
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument("path_a", help="first file or artifact directory")
    ap.add_argument("path_b", help="second file or artifact directory")
    ap.add_argument("--json", dest="json_out", help="write JSON comparison report to this path")
    ap.add_argument("--allow-diff", action="append", default=[], metavar="GLOB",
                    help="allow differences on files matching this glob (reported as ALLOWED_DIFF)")
    try:
        args = ap.parse_args(argv)
    except SystemExit as exc:
        return 64 if exc.code else 0
    try:
        report = compare_paths(args.path_a, args.path_b, allow_diff=args.allow_diff)
    except (OSError, ValueError) as exc:
        print(f"FAIL: {exc}")
        return 1
    _print_report(report)
    if args.json_out:
        out_dir = os.path.dirname(os.path.abspath(args.json_out))
        if out_dir:
            os.makedirs(out_dir, exist_ok=True)
        with open(args.json_out, "w", encoding="utf-8") as f:
            json.dump(report, f, indent=2, sort_keys=True)
            f.write("\n")
    return 0 if report["ok"] else 1


if __name__ == "__main__":
    sys.exit(main(sys.argv[1:]))
