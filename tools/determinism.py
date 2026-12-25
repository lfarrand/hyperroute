#!/usr/bin/env python3
# SPDX-License-Identifier: AGPL-3.0-or-later
# Copyright (C) 2026 Lee Farrand
"""Check that hyperroute is deterministic: the same session, byte for byte, and the same work
(A* expansions and searches), on two runs with N threads and one run with a single thread.

Usage:
  python3 tools/determinism.py --router build/hyperroute [--threads N] [--project-rules] [--json out.json] \
      BOARD.dsn... [-- ROUTER ARGS]

For a separate order test, add --permutations N --out-dir NEW_DIR [--seed S].
Use --emit-only to write inputs without a router. The default check is unchanged.

In the default check, each DSN is routed three times into a scratch directory. A board fails if any run errors, if
any run stopped early (a time limit or a cancel makes a run depend on timing, so don't pass
--time-limit-s), if a report lacks its work counts, or if the sessions or the work counts
differ. Exit status 1 on any failure.

--project-rules adds, per DSN, the options the round trip derives from the KiCad project next
to it (BOARD.kicad_pro and .kicad_dru, as tools/bench.py leaves them), so the replay routes the
same problem the gate measured. ROUTER ARGS may not set what this tool controls (threads,
input, output, report, time limit, cancel file).
"""
import argparse
import hashlib
import json
import math
import os
from pathlib import Path
import shutil
import struct
import sys
import tempfile

HERE = os.path.dirname(os.path.abspath(__file__))
sys.path.insert(0, HERE)
from session_copper import _tokens  # noqa: E402
from kicad_roundtrip import project_rules, run_tree  # noqa: E402

# Report fields that must match between runs, besides the session itself.
WORK_FIELDS = ("connections_routed", "expansions", "searches")
# Options this tool sets itself: forwarded arguments may not override them.
CONTROLLED = ("--threads", "--input", "--output", "--report", "--time-limit-s", "--cancel-file")
NATIVE_FORMATS = {".dsn": "dsn", ".kicad_pcb": "kicad", ".pcbdoc": "altium", ".brd": "allegro"}


def report_problems(report):
    """What is missing or malformed in one report (the work counts and the stop flag)."""
    out = []
    for f in WORK_FIELDS:
        v = report.get(f)
        if isinstance(v, bool) or not isinstance(v, int) or v < 0:
            out.append("%s is %r, not a count" % (f, v))
    if not isinstance(report.get("stopped_early"), bool):
        out.append("stopped_early is %r, not true or false" % (report.get("stopped_early"),))
    return out


def route_once(router, dsn, workdir, tag, threads, router_args, timeout=None, runner=run_tree):
    """Route `dsn` once; {"sha256", "report"} or {"error"}."""
    # Same file name for every run, each in its own directory: the session's header names it.
    stem = os.path.splitext(os.path.basename(dsn))[0]
    rundir = os.path.join(workdir, tag)
    os.makedirs(rundir, exist_ok=True)
    ses = os.path.join(rundir, stem + ".ses")
    rep = os.path.join(rundir, stem + ".json")
    cmd = [router, "--input", dsn, "--output", ses, "--report", rep, "--threads", str(threads)] + list(router_args)
    code, _, err = runner(cmd, timeout)
    if code not in (0, 2):  # 2 = some connections unrouted, still a result
        return {"error": "timeout" if code is None else f"router exited with {code}: {(err or '')[-300:]}"}
    try:
        with open(ses, "rb") as f:
            digest = hashlib.sha256(f.read()).hexdigest()
        with open(rep, encoding="utf-8") as f:
            report = json.load(f)
    except (OSError, ValueError) as e:
        return {"error": f"no usable output: {e}"}
    return {"sha256": digest, "report": report}


def compare(board, runs):
    """Failure messages for one board's runs ({label: route_once result})."""
    failures = []
    for label, r in runs.items():
        if "error" in r:
            failures.append(f"{board} ({label}): {r['error']}")
            continue
        problems = report_problems(r["report"])
        if problems:
            failures += [f"{board} ({label}): report {p}" for p in problems]
        elif r["report"]["stopped_early"]:
            failures.append(f"{board} ({label}): stopped early (time limit or cancel), so not reproducible")
    if failures:
        return failures
    labels = list(runs)
    ref = runs[labels[0]]
    for label in labels[1:]:
        r = runs[label]
        if r["sha256"] != ref["sha256"]:
            failures.append(f"{board}: session differs between {labels[0]} and {label}")
        for field in WORK_FIELDS:
            a, b = ref["report"].get(field), r["report"].get(field)
            if a != b:
                failures.append(f"{board}: {field} differs between {labels[0]} ({a}) and {label} ({b})")
    return failures


def check(router, dsns, threads, router_args=(), timeout=None, runner=run_tree, workdir=None, rules=None):
    """(rows, failures): per-board summaries and every failure message. `rules(dsn)` gives
    extra router options per board (the project's rules), if set."""
    rows, failures = [], []
    own = workdir is None
    workdir = workdir or tempfile.mkdtemp(prefix="hr-determinism-")
    try:
        for dsn in dsns:
            board = os.path.splitext(os.path.basename(dsn))[0]
            runs = {}
            args = (list(rules(dsn)) if rules else []) + list(router_args)
            for tag, n in ((f"{threads}t-a", threads), (f"{threads}t-b", threads), ("1t", 1)):
                runs[tag] = route_once(router, dsn, workdir, tag, n, args, timeout, runner)
            fails = compare(board, runs)
            first = next(iter(runs.values()))
            rows.append({"board": board, "ok": not fails, "sha256": first.get("sha256"),
                         **{f: first.get("report", {}).get(f) for f in WORK_FIELDS}})
            failures += fails
    finally:
        if own:
            shutil.rmtree(workdir, ignore_errors=True)
    return rows, failures


def declaration_spans(text):
    """Locate only direct declarations. Use KiCad's lexer so quoted pins cannot open lists."""
    groups = {"net": [], "component": []}
    parents = {"network": "net", "placement": "component"}
    stack = []
    sections = set()
    closed = False
    for kind, start, end, value in _tokens(text):
        if closed:
            raise ValueError("unexpected data after pcb")
        if kind == "(":
            if stack and stack[-1][0] is None:
                raise ValueError("expected a list name")
            stack.append((None, start))
        elif not stack:
            raise ValueError("expected a pcb list")
        elif kind == ")":
            head, opening = stack.pop()
            if not stack:
                if head not in ("pcb", "PCB"):
                    raise ValueError("expected a pcb list")
                closed = True
            elif len(stack) == 1 and head in parents:
                if head in sections:
                    raise ValueError(f"duplicate {head} section")
                sections.add(head)
            elif len(stack) == 2 and head and head == parents.get(stack[-1][0]):
                groups[head].append((opening, end))
        elif stack[-1][0] is None:
            stack[-1] = (value, stack[-1][1])
        elif stack[-1][0] == "string_quote" and value != '"':
            raise ValueError("only KiCad double quotes are supported")
    if not closed:
        raise ValueError("incomplete pcb list")
    return groups


def permute_dsn(text, groups, seed):
    """Reorder whole lists in their original slots. All other text stays byte-for-byte intact."""
    replacements = []
    for name, spans in groups.items():
        # Hash the slot index, not its contents. This order needs no library-specific shuffle.
        order = sorted(range(len(spans)), key=lambda i: hashlib.sha256(f"{seed}:{name}:{i}".encode()).digest())
        for (start, end), i in zip(spans, order):
            a, b = spans[i]
            replacements.append((start, end, text[a:b]))
    pieces = []
    pos = 0
    for start, end, declaration in sorted(replacements):
        pieces.extend((text[pos:start], declaration))
        pos = end
    pieces.append(text[pos:])
    return "".join(pieces)


def _seeded_order(count, seed, kind):
    return sorted(range(count), key=lambda i: hashlib.sha256(f"{seed}:{kind}:{i}".encode()).digest())


def _kicad_tokens(text):
    """Tokenise a KiCad S-expression, handling backslash escapes in quoted strings."""
    i, n = 0, len(text)
    while i < n:
        c = text[i]
        if c in " \t\r\n\f\v":
            i += 1
            continue
        if c in "()":
            yield c, i, i + 1, c
            i += 1
            continue
        start = i
        if c == '"':
            i += 1
            chars = []
            while i < n and text[i] != '"':
                if text[i] == "\\" and i + 1 < n:
                    chars.append(text[i + 1])
                    i += 2
                else:
                    chars.append(text[i])
                    i += 1
            if i >= n:
                raise ValueError("unterminated string in kicad_pcb")
            i += 1
            yield "string", start, i, "".join(chars)
            continue
        while i < n and text[i] not in ' \t\r\n\f\v()"':
            i += 1
        yield "atom", start, i, text[start:i]


def kicad_declaration_spans(text):
    """Locate direct net, footprint, segment, via, and per-footprint pad spans in a .kicad_pcb."""
    groups = {"net": [], "footprint": [], "segment": [], "via": []}
    fp_pads = []
    stack = []
    closed = False
    for kind, start, end, value in _kicad_tokens(text):
        if closed:
            raise ValueError("unexpected data after kicad_pcb")
        if kind == "(":
            if stack and stack[-1][0] is None:
                raise ValueError("expected a list name in kicad_pcb")
            stack.append([None, start, None, []])
        elif not stack:
            raise ValueError("expected a kicad_pcb list")
        elif kind == ")":
            head, opening, first_arg, pads = stack.pop()
            if not stack:
                if head != "kicad_pcb":
                    raise ValueError("expected a kicad_pcb list")
                closed = True
            elif len(stack) == 1:
                if head == "net":
                    if first_arg != "0":
                        groups["net"].append((opening, end))
                elif head == "footprint":
                    groups["footprint"].append((opening, end))
                    fp_pads.append(pads)
                elif head in ("segment", "via"):
                    groups[head].append((opening, end))
            elif len(stack) == 2 and head == "pad" and stack[-1][0] == "footprint":
                stack[-1][3].append((opening, end))
        elif stack[-1][0] is None:
            stack[-1][0] = value
        elif stack[-1][2] is None:
            stack[-1][2] = value
    if not closed:
        raise ValueError("incomplete kicad_pcb list")
    return groups, fp_pads


def _replace_spans(text, replacements):
    pieces = []
    pos = 0
    for start, end, body in sorted(replacements):
        pieces.extend((text[pos:start], body))
        pos = end
    pieces.append(text[pos:])
    return "".join(pieces)


def permute_kicad_pcb(text, seed):
    """Reorder KiCad .kicad_pcb nets, footprints, per-footprint pads, segments, and vias."""
    groups, fp_pads = kicad_declaration_spans(text)
    fp_texts = []
    for fp_i, ((fp_start, fp_end), pads) in enumerate(zip(groups["footprint"], fp_pads)):
        body = text[fp_start:fp_end]
        if len(pads) > 1:
            rel = [(a - fp_start, b - fp_start) for a, b in pads]
            order = _seeded_order(len(rel), seed, f"pad:{fp_i}")
            body = _replace_spans(body, [(dst[0], dst[1], body[rel[src][0]:rel[src][1]])
                                         for dst, src in zip(rel, order)])
        fp_texts.append(body)
    replacements = []
    for name in ("net", "segment", "via"):
        spans = groups[name]
        order = _seeded_order(len(spans), seed, name)
        for (start, end), i in zip(spans, order):
            a, b = spans[i]
            replacements.append((start, end, text[a:b]))
    fp_spans = groups["footprint"]
    fp_order = _seeded_order(len(fp_spans), seed, "component")
    for (start, end), i in zip(fp_spans, fp_order):
        replacements.append((start, end, fp_texts[i]))
    return _replace_spans(text, replacements)


_CFB_MAGIC = b"\xd0\xcf\x11\xe0\xa1\xb1\x1a\xe1"
_CFB_FREE = 0xFFFFFFFF
_CFB_END = 0xFFFFFFFE
_CFB_FAT = 0xFFFFFFFD
_CFB_NOSTREAM = 0xFFFFFFFF


def _read_cfb(data):
    """Read an MS-CFB v3 or v4 binary container into (major_version, {path: bytes})."""
    if len(data) < 512 or data[:8] != _CFB_MAGIC:
        raise ValueError("invalid MS-CFB header")
    major = struct.unpack_from("<H", data, 26)[0]
    sec_shift = struct.unpack_from("<H", data, 30)[0]
    mini_shift = struct.unpack_from("<H", data, 32)[0]
    sec_sz = 1 << sec_shift
    mini_sz = 1 << mini_shift
    total_sec = (len(data) - sec_sz) // sec_sz
    num_fat, first_dir = struct.unpack_from("<II", data, 44)
    mini_cutoff, first_minifat, num_minifat, first_difat = struct.unpack_from("<IIII", data, 56)

    def sec_slice(sec):
        off = sec_sz + sec * sec_sz
        return data[off:off + sec_sz]

    fat_secs = [s for s in struct.unpack_from("<109I", data, 76) if s not in (_CFB_FREE, _CFB_END)]
    cur_d = first_difat
    while cur_d not in (_CFB_FREE, _CFB_END):
        sl = sec_slice(cur_d)
        cnt = sec_sz // 4 - 1
        fat_secs.extend(s for s in struct.unpack_from(f"<{cnt}I", sl, 0) if s not in (_CFB_FREE, _CFB_END))
        cur_d = struct.unpack_from("<I", sl, cnt * 4)[0]
    if num_fat > 0:
        fat_secs = fat_secs[:num_fat]
    fat = []
    for s in fat_secs:
        fat.extend(struct.unpack_from(f"<{sec_sz // 4}I", sec_slice(s), 0))

    def read_chain(start, expected=None):
        if expected == 0:
            return b""
        chunks = []
        cur = start
        seen = set()
        while cur not in (_CFB_END, _CFB_FREE):
            if cur in seen or cur >= total_sec:
                raise ValueError("corrupt CFB FAT chain")
            seen.add(cur)
            chunks.append(sec_slice(cur))
            cur = fat[cur]
        raw = b"".join(chunks)
        return raw if expected is None else raw[:expected]

    dir_raw = read_chain(first_dir)
    dirs = []
    for off in range(0, len(dir_raw), 128):
        e = dir_raw[off:off + 128]
        nlen = struct.unpack_from("<H", e, 64)[0]
        otype = e[66]
        name = e[:max(0, min(nlen, 64) - 2)].decode("utf-16le", errors="strict") if otype else ""
        left, right, child = struct.unpack_from("<III", e, 68)
        start = struct.unpack_from("<I", e, 116)[0]
        size = struct.unpack_from("<I", e, 120)[0] if major == 3 else struct.unpack_from("<Q", e, 120)[0]
        dirs.append((name, otype, left, right, child, start, size))

    mini_stream = read_chain(dirs[0][5], dirs[0][6]) if dirs and dirs[0][6] > 0 else b""
    minifat = []
    if num_minifat > 0 and first_minifat not in (_CFB_END, _CFB_FREE):
        mf_raw = read_chain(first_minifat, num_minifat * sec_sz)
        minifat = list(struct.unpack_from(f"<{len(mf_raw) // 4}I", mf_raw, 0))

    def read_mini(start, size):
        chunks = []
        cur = start
        seen = set()
        while cur not in (_CFB_END, _CFB_FREE):
            if cur in seen:
                raise ValueError("corrupt CFB MiniFAT chain")
            seen.add(cur)
            chunks.append(mini_stream[cur * mini_sz:(cur + 1) * mini_sz])
            cur = minifat[cur]
        return b"".join(chunks)[:size]

    streams = {}

    def walk(nid, prefix):
        if nid == _CFB_NOSTREAM or nid >= len(dirs):
            return
        name, otype, left, right, child, start, size = dirs[nid]
        walk(left, prefix)
        full = f"{prefix}/{name}" if prefix else name
        if otype == 1:
            walk(child, full)
        elif otype == 2:
            if size == 0:
                streams[full] = b""
            elif size < mini_cutoff and minifat:
                streams[full] = read_mini(start, size)
            else:
                streams[full] = read_chain(start, size)
        walk(right, prefix)

    if dirs:
        walk(dirs[0][4], "")
    return major, streams


def _write_cfb(streams, major_version=3):
    """Write {path: bytes} into a deterministic MS-CFB v3 or v4 binary container."""
    sec_shift = 12 if major_version == 4 else 9
    sec_sz = 1 << sec_shift
    entries = [["Root Entry", 5, _CFB_NOSTREAM, _CFB_NOSTREAM, _CFB_NOSTREAM, _CFB_END, 0]]
    children = {0: {}}

    for path in sorted(streams):
        parts = path.split("/")
        parent = 0
        for part in parts[:-1]:
            if part not in children[parent]:
                idx = len(entries)
                entries.append([part, 1, _CFB_NOSTREAM, _CFB_NOSTREAM, _CFB_NOSTREAM, _CFB_END, 0])
                children[parent][part] = idx
                children[idx] = {}
            parent = children[parent][part]
        idx = len(entries)
        entries.append([parts[-1], 2, _CFB_NOSTREAM, _CFB_NOSTREAM, _CFB_NOSTREAM, _CFB_END, len(streams[path])])
        children[parent][parts[-1]] = idx

    def cfb_key(name):
        return (len(name), name.upper())

    def link_tree(ids):
        if not ids:
            return _CFB_NOSTREAM
        mid = len(ids) // 2
        nid = ids[mid]
        entries[nid][2] = link_tree(ids[:mid])
        entries[nid][3] = link_tree(ids[mid + 1:])
        return nid

    for parent, cmap in children.items():
        ordered = [cmap[k] for k in sorted(cmap, key=cfb_key)]
        entries[parent][4] = link_tree(ordered)

    sectors = []
    fat = []

    def alloc_chain(blob):
        if not blob:
            return _CFB_END
        start = len(sectors)
        for off in range(0, len(blob), sec_sz):
            chunk = blob[off:off + sec_sz]
            if len(chunk) < sec_sz:
                chunk += b"\x00" * (sec_sz - len(chunk))
            idx = len(sectors)
            sectors.append(chunk)
            fat.append(_CFB_END)
            if off > 0:
                fat[idx - 1] = idx
        return start

    for path in sorted(streams):
        parts = path.split("/")
        parent = 0
        for part in parts[:-1]:
            parent = children[parent][part]
        nid = children[parent][parts[-1]]
        entries[nid][5] = alloc_chain(streams[path])

    dir_chunks = []
    for name, otype, left, right, child, start, size in entries:
        raw_name = (name + "\x00").encode("utf-16le")
        e = bytearray(128)
        e[:len(raw_name)] = raw_name
        struct.pack_into("<HBB", e, 64, len(raw_name), otype, 1)
        struct.pack_into("<III", e, 68, left, right, child)
        struct.pack_into("<I", e, 116, start)
        if major_version == 3:
            struct.pack_into("<I", e, 120, size)
        else:
            struct.pack_into("<Q", e, 120, size)
        dir_chunks.append(bytes(e))
    first_dir = alloc_chain(b"".join(dir_chunks))

    per_fat = sec_sz // 4
    num_fat = 1
    while (len(fat) + num_fat) > num_fat * per_fat:
        num_fat += 1
    if num_fat > 109:
        raise ValueError(f"Altium CFB exceeds 109 FAT sectors ({num_fat})")
    fat_secs = []
    for _ in range(num_fat):
        fat_secs.append(len(sectors))
        sectors.append(b"\x00" * sec_sz)
        fat.append(_CFB_FAT)
    while len(fat) < num_fat * per_fat:
        fat.append(_CFB_FREE)
    for k, sidx in enumerate(fat_secs):
        sectors[sidx] = struct.pack(f"<{per_fat}I", *fat[k * per_fat:(k + 1) * per_fat])

    hdr = bytearray(sec_sz)
    hdr[:8] = _CFB_MAGIC
    struct.pack_into("<HHHHHH", hdr, 24, 0x003E, major_version, 0xFFFE, sec_shift, 6, 0)
    struct.pack_into("<II", hdr, 44, num_fat, first_dir)
    struct.pack_into("<IIIIII", hdr, 56, 0x1000, _CFB_END, 0, _CFB_END, 0, 0)
    difat = fat_secs + [_CFB_FREE] * (109 - len(fat_secs))
    struct.pack_into("<109I", hdr, 76, *difat[:109])
    return bytes(hdr) + b"".join(sectors)


def _split_pipe_records(raw):
    recs = []
    off = 0
    while off < len(raw):
        if off + 4 > len(raw):
            raise ValueError("truncated Altium pipe record")
        rlen = struct.unpack_from("<I", raw, off)[0]
        off += 4
        if off + rlen > len(raw):
            raise ValueError("Altium pipe record exceeds stream")
        recs.append(raw[off:off + rlen])
        off += rlen
    return recs


def _join_pipe_records(recs):
    return b"".join(struct.pack("<I", len(r)) + r for r in recs)


def _rewrite_pipe_int(rec, key_upper, remap):
    has_nul = rec.endswith(b"\x00")
    text = (rec[:-1] if has_nul else rec).decode("latin-1")
    parts = text.split("|")
    changed = False
    for idx, part in enumerate(parts):
        if "=" not in part:
            continue
        k, v = part.split("=", 1)
        if k.strip().upper() == key_upper:
            old = int(v.strip())
            if old in remap:
                parts[idx] = f"{k}={remap[old]}"
                changed = True
    if not changed:
        return rec
    return ("|".join(parts).encode("latin-1")) + (b"\x00" if has_nul else b"")


def _find_stream_key(streams, target):
    low = target.lower()
    for k in streams:
        if k.lower() == low:
            return k
    return None


def _permute_binary_stream(raw, obj_id, net_remap, seed=None, kind=None):
    recs = []
    off = 0
    while off < len(raw):
        if raw[off] != obj_id or off + 5 > len(raw):
            raise ValueError(f"invalid Altium binary record id {raw[off]} (expected {obj_id})")
        rlen = struct.unpack_from("<I", raw, off + 1)[0]
        off += 5
        if off + rlen > len(raw) or rlen < 5:
            raise ValueError("truncated Altium binary record")
        body = bytearray(raw[off:off + rlen])
        off += rlen
        old_net = struct.unpack_from("<h", body, 3)[0]
        if old_net in net_remap:
            struct.pack_into("<h", body, 3, net_remap[old_net])
        recs.append(bytes([obj_id]) + struct.pack("<I", len(body)) + bytes(body))
    remap = {i: i for i in range(len(recs))}
    if seed is not None and kind is not None and len(recs) > 1:
        order = _seeded_order(len(recs), seed, kind)
        recs = [recs[i] for i in order]
        remap = {old_i: new_i for new_i, old_i in enumerate(order)}
    return b"".join(recs), remap


def permute_altium_pcbdoc(data, seed):
    """Reorder Altium .PcbDoc nets, components, pads, tracks, vias, and UIDs in MS-CFB."""
    major, streams = _read_cfb(data)
    streams = dict(streams)

    net_remap = {}
    k_nets = _find_stream_key(streams, "Nets6/Data")
    if k_nets is not None:
        recs = _split_pipe_records(streams[k_nets])
        order = _seeded_order(len(recs), seed, "net")
        streams[k_nets] = _join_pipe_records([recs[i] for i in order])
        net_remap = {old_i: new_i for new_i, old_i in enumerate(order)}

    comp_remap = {}
    k_comps = _find_stream_key(streams, "Components6/Data")
    if k_comps is not None:
        recs = _split_pipe_records(streams[k_comps])
        order = _seeded_order(len(recs), seed, "component")
        streams[k_comps] = _join_pipe_records([recs[i] for i in order])
        comp_remap = {old_i: new_i for new_i, old_i in enumerate(order)}

    pad_remap = {}
    k_pads = _find_stream_key(streams, "Pads6/Data")
    if k_pads is not None:
        raw_pads = streams[k_pads]
        if len(raw_pads) >= 5 and raw_pads[4:5] == b"|":
            recs = _split_pipe_records(raw_pads)
            updated = [_rewrite_pipe_int(_rewrite_pipe_int(r, "NETINDEX", net_remap), "COMPONENT", comp_remap)
                       for r in recs]
            order = _seeded_order(len(updated), seed, "pad")
            streams[k_pads] = _join_pipe_records([updated[i] for i in order])
            pad_remap = {old_i: new_i for new_i, old_i in enumerate(order)}
        else:
            recs = []
            off = 0
            while off < len(raw_pads):
                if raw_pads[off] != 2:
                    raise ValueError("unexpected object id in Pads6/Data")
                off += 1
                subs = []
                for _ in range(6):
                    slen = struct.unpack_from("<I", raw_pads, off)[0]
                    off += 4
                    subs.append(raw_pads[off:off + slen])
                    off += slen
                body = bytearray(subs[4])
                old_net, _, old_comp = struct.unpack_from("<hhh", body, 3)
                if old_net in net_remap:
                    struct.pack_into("<h", body, 3, net_remap[old_net])
                if old_comp in comp_remap:
                    struct.pack_into("<h", body, 7, comp_remap[old_comp])
                subs[4] = bytes(body)
                recs.append(b"\x02" + b"".join(struct.pack("<I", len(s)) + s for s in subs))
            order = _seeded_order(len(recs), seed, "pad")
            streams[k_pads] = b"".join(recs[i] for i in order)
            pad_remap = {old_i: new_i for new_i, old_i in enumerate(order)}

    track_remap = {}
    k_tracks = _find_stream_key(streams, "Tracks6/Data")
    if k_tracks is not None:
        streams[k_tracks], track_remap = _permute_binary_stream(streams[k_tracks], 4, net_remap, seed, "track")

    k_arcs = _find_stream_key(streams, "Arcs6/Data")
    if k_arcs is not None:
        streams[k_arcs], _ = _permute_binary_stream(streams[k_arcs], 1, net_remap)

    via_remap = {}
    k_vias = _find_stream_key(streams, "Vias6/Data")
    if k_vias is not None:
        streams[k_vias], via_remap = _permute_binary_stream(streams[k_vias], 3, net_remap, seed, "via")

    k_regs = _find_stream_key(streams, "Regions6/Data")
    if k_regs is not None:
        streams[k_regs], _ = _permute_binary_stream(streams[k_regs], 11, net_remap)

    k_polys = _find_stream_key(streams, "Polygons6/Data")
    if k_polys is not None:
        recs = _split_pipe_records(streams[k_polys])
        streams[k_polys] = _join_pipe_records([_rewrite_pipe_int(r, "NETINDEX", net_remap) for r in recs])

    k_sbr = _find_stream_key(streams, "ShapeBasedRegions6/Data")
    if k_sbr is not None:
        recs = _split_pipe_records(streams[k_sbr])
        streams[k_sbr] = _join_pipe_records([_rewrite_pipe_int(r, "PADINDEX", pad_remap) for r in recs])

    k_uid = _find_stream_key(streams, "UniqueIDPrimitiveInformation/Data")
    if k_uid is not None:
        kind_maps = {"NET": net_remap, "COMPONENT": comp_remap, "PAD": pad_remap,
                     "TRACK": track_remap, "VIA": via_remap}
        updated = []
        for r in _split_pipe_records(streams[k_uid]):
            text = (r[:-1] if r.endswith(b"\x00") else r).decode("latin-1")
            obj_kind = ""
            for part in text.split("|"):
                if "=" in part:
                    k, v = part.split("=", 1)
                    if k.strip().upper() == "PRIMITIVEOBJECTID":
                        obj_kind = v.strip().upper()
                        break
            if obj_kind in kind_maps:
                r = _rewrite_pipe_int(r, "PRIMITIVEINDEX", kind_maps[obj_kind])
            updated.append(r)
        order = _seeded_order(len(updated), seed, "uid")
        streams[k_uid] = _join_pipe_records([updated[i] for i in order])

    return _write_cfb(streams, major_version=major)


_ALLEGRO_HEADER_BYTES = 112
_ALLEGRO_CONTAINER_SIG = 0x414C4752


def permute_allegro_brd(data, seed):
    """Reorder Cadence Allegro binary .brd net, component, pin, padstack, cline, and via lists."""
    if len(data) < _ALLEGRO_HEADER_BYTES:
        raise ValueError("truncated Allegro .brd header")
    le_magic, le_sig = struct.unpack_from("<II", data, 0)
    be_magic, be_sig = struct.unpack_from(">II", data, 0)
    if le_sig == _ALLEGRO_CONTAINER_SIG:
        end = "<"
    elif be_sig == _ALLEGRO_CONTAINER_SIG:
        end = ">"
    else:
        raise ValueError("not a native Allegro binary .brd file")

    str_off, str_sz, dir_off, dir_cnt, data_off, data_sz = struct.unpack_from(f"{end}6I", data, 40)
    heads = list(struct.unpack_from(f"{end}10I", data, 64))
    records = {}
    dir_entries = []
    for i in range(dir_cnt):
        oid, rtype, flags, poff, psz = struct.unpack_from(f"{end}IHHII", data, dir_off + i * 16)
        payload = bytearray(data[data_off + poff:data_off + poff + psz])
        records[oid] = [rtype, flags, payload]
        dir_entries.append(oid)

    def reorder_chain(head_id, kind):
        if head_id == 0:
            return 0, []
        chain = []
        seen = set()
        cur = head_id
        while cur != 0:
            if cur in seen or cur not in records:
                raise ValueError("corrupt Allegro linked list")
            seen.add(cur)
            chain.append(cur)
            cur = struct.unpack_from(f"{end}I", records[cur][2], 0)[0]
        if len(chain) <= 1:
            return head_id, chain
        order = _seeded_order(len(chain), seed, kind)
        reordered = [chain[i] for i in order]
        for idx, oid in enumerate(reordered):
            nxt = reordered[idx + 1] if idx + 1 < len(reordered) else 0
            struct.pack_into(f"{end}I", records[oid][2], 0, nxt)
        return reordered[0], reordered

    # heads: [0]stackup [1]padstack [2]comp_def [3]comp_inst [4]net [5]cset [6]shape [7]cline [8]via [9]prop
    heads[1], _ = reorder_chain(heads[1], "padstack")
    heads[4], _ = reorder_chain(heads[4], "net")
    heads[3], comps = reorder_chain(heads[3], "component")
    for comp_i, cid in enumerate(comps):
        first_pin = struct.unpack_from(f"{end}I", records[cid][2], 32)[0]
        new_first, _ = reorder_chain(first_pin, f"pad:{comp_i}")
        struct.pack_into(f"{end}I", records[cid][2], 32, new_first)
    heads[7], _ = reorder_chain(heads[7], "cline")
    heads[8], _ = reorder_chain(heads[8], "via")

    dir_order = _seeded_order(len(dir_entries), seed, "dir")
    ordered_ids = [dir_entries[i] for i in dir_order]
    new_dir = bytearray()
    new_data = bytearray()
    for oid in ordered_ids:
        rtype, flags, payload = records[oid]
        poff = len(new_data)
        new_data.extend(payload)
        new_dir.extend(struct.pack(f"{end}IHHII", oid, rtype, flags, poff, len(payload)))

    hdr = bytearray(data[:_ALLEGRO_HEADER_BYTES])
    new_str = data[str_off:str_off + str_sz]
    new_str_off = _ALLEGRO_HEADER_BYTES
    new_dir_off = new_str_off + len(new_str)
    new_data_off = new_dir_off + len(new_dir)
    total_sz = new_data_off + len(new_data)
    struct.pack_into(f"{end}6I", hdr, 40, new_str_off, len(new_str), new_dir_off, len(ordered_ids),
                     new_data_off, len(new_data))
    struct.pack_into(f"{end}10I", hdr, 64, *heads)
    struct.pack_into(f"{end}I", hdr, 104, total_sz)
    return bytes(hdr) + new_str + bytes(new_dir) + bytes(new_data)


def native_format(path):
    fmt = NATIVE_FORMATS.get(Path(path).suffix.lower())
    if fmt is None:
        raise ValueError(f"unsupported board format for order permutation: {path}")
    return fmt


def permute_board_bytes(raw, fmt, seed):
    if fmt == "dsn":
        text = raw.decode("utf-8")
        return permute_dsn(text, declaration_spans(text), seed).encode("utf-8")
    if fmt == "kicad":
        return permute_kicad_pcb(raw.decode("utf-8"), seed).encode("utf-8")
    if fmt == "altium":
        return permute_altium_pcbdoc(raw, seed)
    if fmt == "allegro":
        return permute_allegro_brd(raw, seed)
    raise ValueError(f"unsupported format: {fmt}")


METRICS = ("connections_routed", "vias", "track_mm")


def route_native_once(router, board_path, workdir, tag, threads, router_args, timeout=None, runner=run_tree):
    """Route a native board (.kicad_pcb, .PcbDoc, .brd) via --cross-format-report."""
    stem = os.path.splitext(os.path.basename(board_path))[0]
    rundir = os.path.join(workdir, tag)
    os.makedirs(rundir, exist_ok=True)
    ses = os.path.join(rundir, stem + ".ses")
    rep = os.path.join(rundir, stem + ".json")
    cmd = [router, "--input", board_path, "--cross-format-report", rep, "--output", ses,
           "--threads", str(threads)] + list(router_args)
    code, _, err = runner(cmd, timeout)
    if code not in (0, 2):
        return {"error": "timeout" if code is None else f"router exited with {code}: {(err or '')[-300:]}"}
    try:
        with open(ses, "rb") as f:
            digest = hashlib.sha256(f.read()).hexdigest()
        with open(rep, encoding="utf-8") as f:
            report = json.load(f)
    except (OSError, ValueError) as e:
        return {"error": f"no usable output: {e}"}
    return {"sha256": digest, "report": report}


def native_variance_metrics(result):
    """Extract item-114 variance metrics from a --cross-format-report routing run."""
    if "error" in result:
        raise ValueError(result["error"])
    report = result["report"]
    if not isinstance(report, dict):
        raise ValueError("invalid cross-format report")
    routing = report.get("routing")
    if not isinstance(routing, dict) or not routing.get("routed"):
        raise ValueError("native input was not routed")
    if routing.get("stopped_early") is not False:
        raise ValueError("stopped early or missing stopped_early")
    for f in WORK_FIELDS:
        v = routing.get(f)
        if isinstance(v, bool) or not isinstance(v, int) or v < 0:
            raise ValueError(f"{f} is {v!r}, not a count")
    vias, length = routing.get("vias"), routing.get("track_mm")
    if type(vias) is not int or vias < 0:
        raise ValueError("invalid via count")
    if not (type(length) is int or (type(length) is float and math.isfinite(length))) or length < 0:
        raise ValueError("invalid track length")
    viols = routing.get("verify_violations")
    if type(viols) is not int or viols != 0:
        raise ValueError(f"verifier reported {viols!r} violations")
    if routing.get("all_nets_connected") is not True:
        raise ValueError("not all multi-pad nets connected")
    return {
        "connections_routed": routing["connections_routed"],
        "vias": vias,
        "track_mm": length,
        "sha256": result["sha256"],
        "route_sha256": routing.get("route_sha256", ""),
        "expansions": routing["expansions"],
        "searches": routing["searches"],
        "verify_violations": viols,
        "all_nets_connected": True,
    }


def variance_metrics(result):
    """Require a complete run and the router's copper audit. A partial route is valid."""
    if "error" in result:
        raise ValueError(result["error"])
    report = result["report"]
    if not isinstance(report, dict):
        raise ValueError("invalid router report")
    problems = report_problems(report)
    if problems:
        raise ValueError(", ".join(problems))
    if report["stopped_early"]:
        raise ValueError("stopped early")
    audit = report.get("copper_audit")
    if not isinstance(audit, dict):
        raise ValueError("missing copper_audit")
    vias, length = audit.get("vias"), audit.get("track_mm")
    if type(vias) is not int or vias < 0:
        raise ValueError("invalid via count")
    if not (type(length) is int or (type(length) is float and math.isfinite(length))) or length < 0:
        raise ValueError("invalid track length")
    return {"connections_routed": report["connections_routed"], "vias": vias, "track_mm": length,
            "sha256": result["sha256"], "expansions": report["expansions"], "searches": report["searches"]}


def _board_keys(paths):
    stems = [p.stem.casefold() for p in paths]
    if len(set(stems)) == len(stems):
        return [p.stem for p in paths]
    keys = []
    for p in paths:
        fmt = NATIVE_FORMATS.get(p.suffix.lower(), p.suffix.lower().lstrip("."))
        keys.append(f"{p.stem}_{fmt}")
    return keys


def _copy_kicad_companions(src_path, dst_dir):
    for ext in (".kicad_pro", ".kicad_dru"):
        companion = src_path.with_suffix(ext)
        if companion.is_file():
            shutil.copy2(companion, dst_dir / companion.name)


def sweep(args, router_args, runner):
    """Use a new directory so an old report cannot count as a new measurement."""
    out = Path(args.out_dir)
    out.mkdir(parents=True)
    paths = [Path(p) for p in args.dsns]
    keys = _board_keys(paths)
    rows, failures = [], []
    for path, board_key in zip(paths, keys):
        fmt = native_format(path)
        flags = (project_rules(str(path)) if (args.project_rules and fmt == "dsn") else []) + router_args
        raw = path.read_bytes()
        groups = declaration_spans(raw.decode("utf-8")) if fmt == "dsn" else None
        row = {"board": board_key, "format": fmt, "source_sha256": hashlib.sha256(raw).hexdigest(),
               "threads": args.threads, "router_args": flags, "runs": []}
        rows.append(row)
        for seed in range(args.seed, args.seed + args.permutations):
            variant = out / board_key / str(seed) / path.name
            variant.parent.mkdir(parents=True)
            if fmt == "dsn":
                data = permute_dsn(raw.decode("utf-8"), groups, seed).encode("utf-8")
            else:
                data = permute_board_bytes(raw, fmt, seed)
                if fmt == "kicad":
                    _copy_kicad_companions(path, variant.parent)
            variant.write_bytes(data)
            hash_key = "dsn_sha256" if fmt == "dsn" else "input_sha256"
            run = {"seed": seed, hash_key: hashlib.sha256(data).hexdigest()}
            row["runs"].append(run)
            if args.emit_only:
                continue
            if fmt == "dsn":
                result = route_once(args.router, str(variant), variant.parent, "route", args.threads,
                                    flags, args.timeout, runner)
                extract = variance_metrics
            else:
                result = route_native_once(args.router, str(variant), variant.parent, "route", args.threads,
                                           flags, args.timeout, runner)
                extract = native_variance_metrics
            try:
                run.update(extract(result))
            except ValueError as exc:
                run["error"] = str(exc)
                failures.append(f"{board_key} seed {seed}: {exc}")
        if not args.emit_only and all("error" not in r for r in row["runs"]):
            ranges = {}
            for name in METRICS:
                values = [r[name] for r in row["runs"]]
                ranges[name] = [min(values), max(values)]
            row["ranges"] = ranges
            print(board_key, " ".join(f"{key} {lo}..{hi}" for key, (lo, hi) in ranges.items()), flush=True)
            if getattr(args, "require_identical", False):
                ref = row["runs"][0]
                for other in row["runs"][1:]:
                    for field in ("sha256", "connections_routed", "vias", "track_mm", "expansions", "searches"):
                        if other[field] != ref[field]:
                            failures.append(
                                f"{board_key}: {field} differs between seed {ref['seed']} ({ref[field]}) "
                                f"and seed {other['seed']} ({other[field]})")
    return rows, failures


def main(argv, runner=run_tree):
    router_args = []
    if "--" in argv:
        cut = argv.index("--")
        argv, router_args = argv[:cut], argv[cut + 1:]
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument("--router")
    ap.add_argument("--permutations", type=int, help="measure N input orders per board")
    ap.add_argument("--seed", type=int, help="first integer seed (default 0)")
    ap.add_argument("--out-dir", help="new directory for variants, reports and results.json")
    ap.add_argument("--emit-only", action="store_true", help="write the variants without routing")
    ap.add_argument("--require-identical", action="store_true",
                    help="fail unless every declaration order gives the same session and counts")
    ap.add_argument("--threads", type=int, default=max(2, os.cpu_count() or 2),
                    help="threads for the two multi-threaded runs (default: all cores, at least 2)")
    ap.add_argument("--timeout", type=float, default=None, help="cap per router run, seconds")
    ap.add_argument("--json", help="write the per-board summary here")
    ap.add_argument("--project-rules", action="store_true",
                    help="add each DSN's KiCad project rules, as the round trip does")
    ap.add_argument("dsns", nargs="+")
    args = ap.parse_args(argv)
    for a in router_args:
        if a.split("=", 1)[0] in CONTROLLED:
            ap.error("%s is set by this tool; leave it out of the router arguments" % a)
    if not args.router and not args.emit_only:
        ap.error("--router is required unless you use --emit-only")
    if args.permutations is None:
        if args.emit_only or args.out_dir or args.seed is not None or args.require_identical:
            ap.error("--emit-only, --out-dir, --seed and --require-identical require --permutations")
        rules = project_rules if args.project_rules else None
        rows, failures = check(args.router, args.dsns, args.threads, router_args, args.timeout, runner, rules=rules)
        for r in rows:
            print(f"{r['board']:<20} {'same' if r['ok'] else 'DIFFERENT'}: routed {r['connections_routed']}, "
                  f"{r['expansions']} expansions, {r['searches']} searches")
    else:
        if args.permutations < 1 or not args.out_dir or args.threads < 1:
            ap.error("use positive counts and a new --out-dir for permutations")
        paths = [Path(d) for d in args.dsns]
        keys = [k.casefold() for k in _board_keys(paths)]
        if set(keys) & {".", ".."} or len(set(keys)) != len(keys):
            ap.error("each board needs a distinct name")
        if args.json and Path(args.json).suffix.lower() in NATIVE_FORMATS:
            ap.error("the summary must not overwrite an input board")
        if args.seed is None:
            args.seed = 0
        try:
            rows, failures = sweep(args, router_args, runner)
        except (OSError, ValueError) as exc:
            ap.error(str(exc))
        args.json = args.json or os.path.join(args.out_dir, "results.json")
    for f in failures:
        print("FAIL:", f)
    if args.json:
        with open(args.json, "w", encoding="utf-8") as f:
            json.dump({"rows": rows, "failures": failures}, f, indent=2)
    return 1 if failures else 0


if __name__ == "__main__":
    sys.exit(main(sys.argv[1:]))
