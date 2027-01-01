#!/usr/bin/env python3
# SPDX-License-Identifier: AGPL-3.0-or-later
# Copyright (C) 2026 Lee Farrand
"""Run a pinned local release or verify it without running the jobs. See docs/RELEASE_JOBSET.md."""
from __future__ import annotations

import argparse
import hashlib
import io
import json
import os
from pathlib import Path
import re
import shutil
import subprocess
import sys
import tempfile
import zipfile

import gerber_freshness as freshness
import hrjob_assembly_3d as studio
import variant_fab_export as assembly
import verify_gerber_netlist
from kicad_noswig import parse_sexpr

GATES = {"erc", "drc", "resources", "audit"}
ASSEMBLY = {"bom", "cpl", "drawings"}
VARIANT = ASSEMBLY | studio.NATIVE | {"ipc2581", "odbpp"}
PLOTS = {"gerber", "drill"}
KINDS = GATES | VARIANT | PLOTS | {"step", "netlist_cert", "verify", "external", "archive_zip"}
MANIFEST = "jobset-manifest.json"
SUMS = "SHA256SUMS"
EPOCH = "1980-01-01T00:00:00"


def require(condition, reason):
    if not condition:
        raise ValueError(reason)


def digest(data):
    return hashlib.sha256(data).hexdigest()


def encode(value):
    return (json.dumps(value, sort_keys=True, allow_nan=False, separators=(",", ":")) + "\n").encode()


def decode(data):
    def unique(pairs):
        obj = dict(pairs)
        require(len(obj) == len(pairs), "duplicate JSON key")
        return obj

    def invalid(token):
        raise ValueError(f"invalid JSON number {token}")

    return json.loads(data.decode("utf-8"), object_pairs_hook=unique, parse_constant=invalid)


def fields(obj, keys, where):
    require(isinstance(obj, dict) and obj.keys() == set(keys.split()), f"{where}: expected {keys}")


def names(items, where):
    require(isinstance(items, list) and all(isinstance(s, str) and s for s in items)
            and len(set(items)) == len(items), f"{where}: expected unique names")
    return set(items)


def local(name, single=False):
    """Accept one spelling on all release platforms, including Windows."""
    require(isinstance(name, str), "expected a file name")
    parts = name.split("/")
    require((not single or len(parts) == 1) and all(
        re.fullmatch(r"[A-Za-z0-9_][A-Za-z0-9_.+~-]*", part) and not part.endswith(".")
        and not re.match(r"(?i)(con|prn|aux|nul|com[1-9]|lpt[1-9])(\.|$)", part)
        for part in parts), f"unsafe name {name!r}")
    return name


def plan(spec, allow_external, *, pipeline=False):
    fields(spec, "schema_version release_id project inputs profile variants jobs", "jobset")
    require(type(spec["schema_version"]) is int and spec["schema_version"] == 1, "unknown schema version")
    local(spec["release_id"], True)
    project = local(spec["project"], True)
    variants = names(spec["variants"], "variants")
    require(variants, "no assembly variants")
    for variant in variants:
        local(variant, True)
    profile = spec["profile"]
    fields(profile, "name required_jobs resources active_waivers optional_audits", "profile")
    names(profile["optional_audits"], "optional_audits")
    local(profile["name"], True)
    required = names(profile["required_jobs"], "required_jobs")
    pinned = spec["inputs"]
    require(isinstance(pinned, dict) and len({p.lower() for p in pinned}) == len(pinned), "invalid inputs")
    for name, value in pinned.items():
        local(name)
        require(isinstance(value, str) and re.fullmatch("[0-9a-f]{64}", value), f"resources: bad digest {name}")
    inputs = {project + ext for ext in (".kicad_pcb", ".kicad_sch")}
    for key in ("resources", "active_waivers"):
        inputs.update(names(profile[key], key))

    jobs, targets, destinations = {}, {}, {MANIFEST.lower(), SUMS.lower()}
    require(isinstance(spec["jobs"], list), "expected a job list")
    for job in spec["jobs"]:
        require(isinstance(job, dict), "expected a job object")
        key = local(job.get("id"), True)
        kind = job.get("kind")
        require(isinstance(kind, str) and kind in KINDS, f"{key}: unknown job")
        require(pipeline or kind not in studio.NATIVE, "native output requires .hrjob")
        extra = " variant" if kind in VARIANT else " argv" if kind == "external" else ""
        fields(job, "id kind needs output" + extra, key)
        require(key not in jobs, f"{key}: duplicate job")
        names(job["needs"], key)
        if kind in VARIANT:
            require(isinstance(job["variant"], str) and job["variant"] in variants, f"{key}: unknown variant")
        if kind == "external":
            require(allow_external, f"{key}: external job requires --allow-external-job")
            argv = job["argv"]
            require(isinstance(argv, list) and argv and all(isinstance(a, str) and "\0" not in a for a in argv)
                    and argv[0], f"{key}: expected an argument list")
        else:
            target = (kind, job.get("variant"))
            require(target not in targets, f"{key}: duplicate target {kind}")
            targets[target] = key
        try:
            output = local(job["output"], kind == "archive_zip").lower()
        except ValueError as exc:
            raise ValueError(f"{key}: {exc}") from exc
        require(all(not (output + "/").startswith(d + "/") and not (d + "/").startswith(output + "/")
                    for d in destinations), f"{key}: duplicate destination {output}")
        destinations.add(output)
        jobs[key] = job

    kinds = {job["kind"] for job in jobs.values()}
    mandatory = GATES | {"archive_zip"} | required
    if kinds & (PLOTS | {"netlist_cert", "verify"}):
        mandatory.update(PLOTS | {"verify"})
    if "netlist_cert" in kinds:
        inputs.add(project + ".pins")
    require(inputs <= pinned.keys(), f"resources: missing pins {sorted(inputs - pinned.keys())}")
    require(mandatory <= kinds, f"missing required job {sorted(mandatory - kinds)}")
    for kind in sorted((required if pipeline else kinds) & VARIANT):
        for variant in sorted(variants):
            require((kind, variant) in targets, f"missing {kind} job for {variant}")

    # Pick the first ready job by ID. Keep the transitive closure for the gate checks.
    ordered, ancestors = [], {}
    for key, job in jobs.items():
        missing = set(job["needs"]) - jobs.keys()
        require(not missing, f"{key}: missing predecessor {sorted(missing)}")
    while len(ordered) < len(jobs):
        pending = sorted(jobs.keys() - ancestors.keys())
        key = next((k for k in pending if set(jobs[k]["needs"]) <= ancestors.keys()), None)
        require(key, f"dependency cycle blocks {pending}")
        job = jobs[key]
        deps = set(job["needs"])
        ancestors[key] = deps.union(*(ancestors[p] for p in deps))
        kind = job["kind"]
        if kind == "archive_zip":
            omitted = jobs.keys() - ancestors[key] - {key}
            require(not omitted, f"{key}: skipped jobs {sorted(omitted)}")
            require(job["output"].endswith(".zip"), f"{key}: expected a ZIP name")
        if kind in {"verify", "netlist_cert"}:
            for plot in sorted(PLOTS):
                require(targets[plot, None] in ancestors[key], f"{key}: missing {plot} dependency")
        if kind in ASSEMBLY | studio.NATIVE:
            require(targets["audit", None] in ancestors[key], f"{key}: missing audit dependency")
        ordered.append(job)
    return ordered


def read_inputs(root, spec):
    pins = spec["inputs"]
    for suffix in (".kicad_pro", ".kicad_dru", ".kr_waivers.json", ".kr_cset.json"):
        name = spec["project"] + suffix
        require(name in pins or not (root / name).exists(), f"resources: unpinned {name}")
    data = {}
    for name, sha in sorted(pins.items()):
        path = root / name
        require(path.resolve() == path and path.is_file(), f"resources: missing or linked {name}")
        data[name] = path.read_bytes()
        require(data[name] and digest(data[name]) == sha, f"resources: stale input {name}")
    return data


def check_resources(data):
    """Do not let a sheet or a model select a file outside the snapshot."""
    for name, content in data.items():
        if name.endswith(".kicad_pro"):
            project = decode(content)
            require(isinstance(project, dict), f"resources: invalid project {name}")
            for section in ("schematic", "pcbnew"):
                settings = project.get(section, {})
                require(isinstance(settings, dict), f"resources: invalid {section} settings")
                template = settings.get("page_layout_descr_file")
                require(isinstance(template, (str, type(None))), f"resources: invalid template in {name}")
                if template:
                    path = local(template.removeprefix("${KIPRJMOD}/"))
                    require(path in data, f"resources: {name}: unpinned template {path}")
        if not name.endswith((".kicad_sch", ".kicad_pcb")):
            continue
        roots = parse_sexpr(content.decode("utf-8-sig"))
        require(len(roots) == 1, f"invalid design {name}")
        for sheet in roots[0].find_all("sheet"):
            for prop in sheet.find_all("property"):
                if prop.atom(1).lower() == "sheetfile":
                    path = (Path(name).parent / local(prop.atom(2))).as_posix()
                    require(path.endswith(".kicad_sch") and path in data, f"resources: {name}: unpinned sheet {path}")
        for part in roots[0].find_all("footprint"):
            for model in part.find_all("model"):
                path = local(model.atom(1).removeprefix("${KIPRJMOD}/"))
                require(path in data, f"resources: {name}: unpinned model {path}")


def command(cwd, *args):
    proc = subprocess.run(args, cwd=cwd, capture_output=True, stdin=subprocess.DEVNULL,
                          env={**os.environ, "LC_ALL": "C", "TZ": "UTC"})
    require(proc.returncode == 0, f"{args[0]} failed ({proc.returncode}): "
            + (proc.stderr or proc.stdout).decode(errors="replace")[:500])
    return proc.stdout


def check_report(kind, data, source):
    report = decode(data)
    require(report["source"] == source and report["kicad_version"] == freshness.VERSION
            and report["included_severities"] == ["error"], "incorrect check version, source or severity")
    if kind == "erc":
        require(report["sheets"] and all(s["violations"] == [] for s in report["sheets"]), "ERC failed")
    else:
        require(all(report[key] == [] for key in ("violations", "unconnected_items", "schematic_parity")),
                "DRC failed")
    report.pop("date", None)
    return encode(report)


def check_audit(spec, raw):
    report = decode(raw)
    verdict = report["verdict"]
    require(report["input_board_sha256"] == spec["inputs"][spec["project"] + ".kicad_pcb"]
            and report["report_meta"]["fab_profile"] == spec["profile"]["name"], "stale board audit")
    require(verdict["exit_code"] == 0 and verdict["verdict"] == "complete-clean", "board audit failed")
    skipped = set(verdict["checks_not_run"]) - set(spec["profile"]["optional_audits"])
    require(not skipped, f"required audits skipped {sorted(skipped)}")
    return encode(report)


def normalize(path):
    """Change generator metadata only. Keep user dates and all coordinates."""
    text = path.read_text(encoding="utf-8")
    if path.suffix == ".gbrjob":
        job = decode(text.encode())
        job["Header"]["CreationDate"] = EPOCH + "+00:00"
        return encode(job)
    if path.suffix in {".gbr", ".drl"}:
        text = re.sub(r"(?m)^((?:%|; #@! )TF\.CreationDate,)[^*\n]*", rf"\g<1>{EPOCH}+00:00", text)
        text = re.sub(r"(?m)^(G04 Created by KiCad .* date )[^*\n]*", rf"\g<1>{EPOCH.replace('T', ' ')}", text)
        text = re.sub(r"(?m)^(; DRILL file KiCad .* date ).*", rf"\g<1>{EPOCH}", text)
    elif path.suffix == ".xml":
        text = re.sub(r'((?:origination|lastChange|datetime)=")[^"]*"', rf'\g<1>{EPOCH}"', text)
    elif path.suffix == ".step":
        text = re.sub(r"(?m)^(FILE_NAME\('[^']*',')[^']*'", rf"\g<1>{EPOCH}'", text)
    elif path.name == "info":
        text = re.sub(r"(?m)^((?:CREATION|SAVE)_DATE=).*", r"\g<1>19800101.000000", text)
    elif path.name == "data":
        text = re.sub(r"^# \d{4}-\d\d-\d\dT[0-9:]+\n", f"# {EPOCH}\n", text)
    return text.encode()


def _cert_manifest(folder, board):
    layers, _, _ = freshness._settings(board)
    plots = freshness._read(folder, freshness._through(layers))
    require(not plots.errors and not plots.unknown, "invalid plots")
    lines = []
    for layer in layers:
        if layer.endswith(".Cu"):
            require(len(plots.layers[layer]) == 1, f"missing or duplicate {layer}")
            lines.append("layer " + plots.layers[layer][0][0])
    for (span, plating), files in sorted(plots.drills.items()):
        require(span == freshness._through(layers) and plating in {"PTH", "NPTH"}, "unsupported drill span")
        for name in files:
            # Item 506 reads metric absolute format 2. Remove only the format declaration.
            copy = folder / (name + ".cert")
            copy.write_bytes((folder / name).read_bytes().replace(b"\nFMAT,2\n", b"\n"))
            lines.append(plating.lower() + " " + copy.name)
    return lines


def certify(router, folder, board, pins):
    """Use only this run's plots. The pinned oracle supplies no file names."""
    lines = _cert_manifest(folder, board)
    oracle = pins.decode().splitlines()
    require(all(line.startswith(("pin ", "tie ")) for line in oracle), "expected only pin or tie rows")
    (folder / "pins.txt").write_bytes(("\n".join(lines + oracle) + "\n").encode())
    result = decode(command(folder, router, "--certify-gerber-netlist", "pins.txt"))
    require(verify_gerber_netlist.verify(result, folder / "pins.txt") == "certified", "netlist failed")
    return encode(result)


def export(cli, board, kind, dest, variant):
    options = ["--variant", variant] if variant and variant != "base" else []
    if kind == "gerber":
        layers, _, _ = freshness._settings(board)
        args = ["gerbers", "--layers", ",".join(layers), "--no-protel-ext"]
    elif kind == "drill":
        args = ["drill", "--excellon-separate-th", "--excellon-units", "mm",
                "--excellon-zeros-format", "decimal"]
    elif kind == "ipc2581":
        args = ["ipc2581", "--version", "C"]
        dest = dest / "board.xml"
    elif kind == "odbpp":
        args = ["odb", "--compression", "none"]
    else:
        args = ["step", "--board-only"]
        dest = dest / "board.step"
    command(board.parent, cli, "pcb", "export", *args, *options, "-o", dest, board.name)


def assembly_files(kind, variant, parts):
    generated = assembly._assembly(variant, parts["" if variant == "base" else variant])
    return {name: raw.replace(b"\r\n", b"\n") for name, raw in generated.items()
            if name == kind + ".csv" or (kind == "drawings" and name.endswith(".svg"))}


def check_export(kind, files):
    """An exit code alone cannot identify an empty or partial export."""
    if kind == "ipc2581":
        xml = files["board.xml"]
        require(b'<IPC-2581 revision="C"' in xml and xml.rstrip().endswith(b"</IPC-2581>"), "incomplete IPC-2581")
    elif kind == "odbpp":
        require(files["matrix/matrix"] and files["misc/info"] and files["steps/pcb/eda/data"], "incomplete ODB++")
    elif kind == "step":
        step = files["board.step"]
        require(step.startswith(b"ISO-10303-21;") and step.rstrip().endswith(b"END-ISO-10303-21;"), "incomplete STEP")
    elif kind == "gerber":
        index, = [p for p in files if p.endswith(".gbrjob")]
        layers = {row["Path"] for row in decode(files[index])["FilesAttributes"]}
        require(layers and layers == files.keys() - {index}
                and all(files[p].rstrip().endswith(b"M02*") for p in layers), "incomplete Gerber set")
    elif kind == "drill":
        require(files and all(p.endswith(".drl") and raw.startswith(b"M48") and raw.rstrip().endswith(b"M30")
                              for p, raw in files.items()), "incomplete drill set")


def execute(spec, jobs, data, work, cli, router, renderer="kr_hrjob"):
    native = work / "native"
    hashes = None
    project = spec["project"]
    source = work / "source"
    for name, content in data.items():
        path = source / name
        path.parent.mkdir(parents=True, exist_ok=True)
        path.write_bytes(content)
    board = source / (project + ".kicad_pcb")
    sheet = board.with_suffix(".kicad_sch")
    variants = ["" if v == "base" else v for v in spec["variants"]]
    versions = {"kicad": command(work, cli, "version").decode().strip(),
                "hyperroute": command(work, router, "--version").decode().strip(), "runner": 1}
    require(versions["kicad"] == freshness.VERSION, f"need KiCad {freshness.VERSION}")
    outputs, plots, parts = {}, {}, {}
    for index, job in enumerate(jobs[:-1]):
        kind, variant = job["kind"], job.get("variant")
        dest = work / str(index)
        dest.mkdir()
        try:
            if kind == "resources":
                files = {"inputs.json": encode(spec["inputs"])}
            elif kind == "audit":
                parts = assembly.compare_variants(board, sheet, variants)
                for rows in parts.values():
                    assembly._validate(rows)
                audit = dest / "audit.json"
                command(source, router, "--pcb-in", board.name, "--fab-profile", spec["profile"]["name"],
                        "--audit-json", audit)
                files = {"parts.json": encode(parts), audit.name: check_audit(spec, audit.read_bytes())}
            elif kind in {"erc", "drc"}:
                design = sheet if kind == "erc" else board
                result = dest / (kind + ".json")
                flags = ["--schematic-parity"] if kind == "drc" else []
                command(source, cli, "sch" if kind == "erc" else "pcb", kind, *flags, "--format", "json",
                        "--severity-error", "--exit-code-violations", "-o", result, design.name)
                files = {result.name: check_report(kind, result.read_bytes(), design.name)}
            elif kind in studio.NATIVE:
                if hashes is None:
                    hashes = studio.render(command, renderer, board, native, decode)
                files = studio.collect(job, native, hashes)
                studio.check(job, files, spec, decode)
            elif kind in ASSEMBLY:
                files = assembly_files(kind, variant, parts)
            elif kind == "external":
                exe = shutil.which(job["argv"][0])
                require(exe, "external program not found")
                exe = os.path.abspath(exe)
                sha = digest(Path(exe).read_bytes())
                stdout = command(dest, exe, *job["argv"][1:])
                files = {"external.json": encode(dict(exit_code=0, executable_sha256=sha,
                                                       stdout=stdout.decode().replace("\r\n", "\n")))}
            elif kind in {"verify", "netlist_cert"}:
                for name, raw in plots.items():
                    (dest / name).write_bytes(raw)
                if kind == "verify":
                    report = freshness.check(board, dest, cli)
                    require(report["status"] == "fresh", f"stale gerber or drill: {freshness.summary(report)}")
                    files = {"freshness.json": encode(report)}
                else:
                    files = {"certificate.json": certify(router, dest, board, data[project + ".pins"])}
            else:
                export(cli, board, kind, dest, variant)
                files = {local(path.relative_to(dest).as_posix()): normalize(path)
                         for path in sorted(dest.rglob("*")) if path.is_file()}
                check_export(kind, files)
                if kind in PLOTS:
                    require(not (files.keys() & plots.keys()), "duplicate plot")
                    plots.update(files)
            require(files and any(files.values()), "no output")
            require(not any(os.fsencode(work) in raw for raw in files.values()), "temporary path in output")
            outputs[job["id"]] = files
        except (OSError, ValueError, KeyError, TypeError, RuntimeError) as exc:
            raise ValueError(f"{job['id']}: {exc}") from exc
    require(read_inputs(source, spec) == data, "changed job inputs")
    return outputs, versions


def archive(entries):
    stream = io.BytesIO()
    with zipfile.ZipFile(stream, "w", compression=zipfile.ZIP_STORED) as z:
        for name, content in sorted(entries.items()):
            info = zipfile.ZipInfo(name, (1980, 1, 1, 0, 0, 0))
            info.create_system = 3
            info.external_attr = 0o100644 << 16
            z.writestr(info, content)
    return stream.getvalue()


def recipient_archive(files, job, trusted):
    """Pack only the files that the local disclosure verifier approved."""
    require(isinstance(files, dict) and isinstance(job, bytes) and job.strip(), "invalid recipient job")
    entries = dict(files)
    require(MANIFEST in entries and all(type(data) is bytes for data in entries.values()),
            "missing disclosure certificate or invalid file")
    raw = entries.pop(MANIFEST)
    require(digest(raw) == trusted, "unapproved disclosure certificate")
    proof = decode(raw)
    fields(proof, "schema_version policy_sha256 input_sha256 job_sha256 files zero_leakage_verified",
           "disclosure certificate")
    require(type(proof["schema_version"]) is int and proof["schema_version"] == 1
            and proof["zero_leakage_verified"] is True
            and proof["job_sha256"] == digest(job), "failed or stale disclosure check")
    for field in ("policy_sha256", "input_sha256"):
        require(isinstance(proof[field], str) and re.fullmatch("[0-9a-f]{64}", proof[field]),
                "missing disclosure digest")
    allowed = {"outline.step", "outline.idx", "thermal.ecxml", "board.xml", "bom.csv", "metadata.json"}
    require(entries and entries.keys() <= allowed
            and proof["files"] == {name: digest(data) for name, data in entries.items()},
            "recipient inventory changed")
    return archive({**entries, MANIFEST: raw})


def bundle(spec, jobs, outputs, versions):
    """The outer digest covers the ZIP. The manifest inside covers each job."""
    context = {"jobset": spec, "tools": versions}
    binding = digest(encode(context))
    entries, records = {}, []
    for job in jobs:
        files = {}
        if job["kind"] != "archive_zip":
            for name, raw in outputs[job["id"]].items():
                path = job["output"] + "/" + local(name)
                entries[path] = raw
                files[path] = digest(raw)
        records.append(dict(id=job["id"], status="passed", context_sha256=binding, files=files))
    manifest = encode({**context, "jobs": records, "non_hermetic": any(j["kind"] == "external" for j in jobs)})
    name = jobs[-1]["output"]
    payload = archive({**entries, MANIFEST: manifest})
    sums = f"{digest(manifest)}  {MANIFEST}\n{digest(payload)}  {name}\n".encode()
    return {MANIFEST: manifest, name: payload, SUMS: sums}


def verify(folder, spec, jobs, trusted=None, board=None):
    """Read the exact inventory without extracting files or starting a tool."""
    name = jobs[-1]["output"]
    require(folder.is_dir() and not folder.is_symlink(), "missing or linked release")
    expected = {MANIFEST, SUMS, name}
    found = {p.name for p in folder.iterdir()}
    require(found == expected, f"missing or untracked files {sorted(found ^ expected)}")
    for path in folder.iterdir():
        require(path.is_file() and not path.is_symlink(), f"invalid artifact {path.name}")
    raw = (folder / MANIFEST).read_bytes()
    require(trusted is None or trusted == digest(raw), "manifest digest differs from approval")
    record = decode(raw)
    require(record["jobset"] == spec, "obsolete release ID or jobset")
    versions = record["tools"]
    fields(versions, "kicad hyperroute runner", "versions")
    require(versions["kicad"] == freshness.VERSION and type(versions["runner"]) is int
            and versions["runner"] == 1 and isinstance(versions["hyperroute"], str)
            and versions["hyperroute"], "stale tools")
    payload = (folder / name).read_bytes()
    outputs, plots, parts = {}, {}, {}
    with zipfile.ZipFile(io.BytesIO(payload)) as z:
        members = set(z.namelist())
        require(len(members) == len(z.infolist()), "duplicate archive member")
        require(all(item.compress_type == zipfile.ZIP_STORED for item in z.infolist()), "unexpected compression")
        require(isinstance(record["jobs"], list) and len(record["jobs"]) == len(jobs), "missing job result")
        for job, result in zip(jobs[:-1], record["jobs"]):
            key, kind = job["id"], job["kind"]
            prefix = job["output"] + "/"
            require(result["id"] == key and result["status"] == "passed"
                    and isinstance(result["files"], dict) and result["files"],
                    f"{key}: missing or failed job")
            files = {}
            for path, sha in result["files"].items():
                require(path.startswith(prefix), f"{key}: incorrect output destination")
                require(path in members, f"{key}: missing {path}")
                data = z.read(path)
                require(digest(data) == sha, f"{key}: changed {path}")
                files[path[len(prefix):]] = data
            if kind in {"erc", "drc"}:
                source = spec["project"] + (".kicad_sch" if kind == "erc" else ".kicad_pcb")
                check_report(kind, files[kind + ".json"], source)
            elif kind == "audit":
                check_audit(spec, files["audit.json"])
                parts = decode(files["parts.json"])
                if spec["project"] + ".hrjob" in spec["inputs"] and board is not None:
                    studio.verify_parts(board, spec, parts, assembly)
            elif kind in studio.NATIVE:
                studio.check(job, files, spec, decode)
            elif kind in ASSEMBLY:
                require(files == assembly_files(kind, job["variant"], parts), f"{key}: assembly mismatch")
            elif kind == "external":
                require(decode(files["external.json"])["exit_code"] == 0, f"{key}: external job failed")
            elif kind == "resources":
                require(files["inputs.json"] == encode(spec["inputs"]), f"{key}: stale resources")
            elif kind == "verify":
                require(decode(files["freshness.json"])["status"] == "fresh", f"{key}: obsolete plots")
            elif kind == "netlist_cert":
                cert = decode(files["certificate.json"])
                with tempfile.TemporaryDirectory(prefix="kr-cert-") as temp:
                    work = Path(temp)
                    for plot_name, plot_raw in plots.items():
                        (work / plot_name).write_bytes(plot_raw)
                    manifest = None
                    if board is not None and plots:
                        manifest = work / "pins.txt"
                        manifest.write_bytes(("\n".join(_cert_manifest(work, board)) + "\n").encode())
                    require(verify_gerber_netlist.verify(cert, manifest) == "certified",
                            f"{key}: invalid certificate")
            else:
                check_export(kind, files)
                if kind in PLOTS:
                    require(not (files.keys() & plots.keys()), f"{key}: duplicate plot")
                    plots.update(files)
            outputs[key] = files
    # Rebuild the canonical bytes to check entry order, duplicate names, metadata and trailing data.
    for artifact, content in bundle(spec, jobs, outputs, versions).items():
        require((folder / artifact).read_bytes() == content, f"changed or untracked content in {artifact}")
    return digest(raw)


def release(file, output, *, verify_only=False, allow_external=False, trusted=None,
            cli="kicad-cli", router="hyperroute", renderer="kr_hrjob", review_dir=None):
    file = Path(file).resolve()
    raw = file.read_bytes()
    pipeline = file.suffix == ".hrjob"
    spec = studio.expand(file, raw, decode, local) if pipeline else decode(raw)
    jobs = plan(spec, allow_external or verify_only, pipeline=pipeline)
    data = read_inputs(file.parent, spec)
    check_resources(data)
    root = Path(output).resolve()
    folder = root / spec["release_id"]
    board = file.parent / (spec["project"] + ".kicad_pcb")
    if verify_only:
        return verify(folder, spec, jobs, trusted, board=board)
    if review_dir:
        studio.check_destination(folder, review_dir)
    root.mkdir(parents=True, exist_ok=True)
    if folder.exists() or folder.is_symlink():
        verify(folder, spec, jobs, trusted, board=board)
    with tempfile.TemporaryDirectory(dir=root, prefix=".jobset-") as temp:
        work = Path(temp)
        outputs, versions = execute(spec, jobs, data, work, cli, router, renderer)
        stage = work / "publish"
        stage.mkdir()
        try:
            for name, content in bundle(spec, jobs, outputs, versions).items():
                (stage / name).write_bytes(content)
            sha = verify(stage, spec, jobs, trusted, board=board)
            require(file.read_bytes() == raw and read_inputs(file.parent, spec) == data, "obsolete inputs")
            if folder.exists():
                require(verify(folder, spec, jobs, board=board) == sha, "conflicting contents for approved release ID")
            else:
                stage.rename(folder)
            if review_dir:
                studio.review(folder, jobs[-1]["output"], sha, review_dir, decode)
            return sha
        except (OSError, ValueError, zipfile.BadZipFile) as exc:
            raise ValueError(f"{jobs[-1]['id']}: {exc}") from exc


def main(argv=None):
    parser = argparse.ArgumentParser(description=__doc__, allow_abbrev=False)
    mode = parser.add_mutually_exclusive_group(required=True)
    mode.add_argument("--run-jobset", type=Path)
    mode.add_argument("--verify-jobset", type=Path)
    parser.add_argument("--output", type=Path, required=True, help="Parent directory for release IDs")
    parser.add_argument("--allow-external-job", action="store_true")
    parser.add_argument("--manifest-sha256", help="Require this approved manifest digest")
    parser.add_argument("--router", default=os.environ.get("KR_ROUTER", "hyperroute"))
    parser.add_argument("--renderer", default="kr_hrjob", help="Native .hrjob renderer")
    parser.add_argument("--review-dir", type=Path, help="New directory for the order approval panel")
    args = parser.parse_args(argv)
    try:
        router = args.router
        if args.run_jobset and os.path.dirname(router):
            router = os.path.abspath(router)
        print(release(args.run_jobset or args.verify_jobset, args.output,
                      verify_only=bool(args.verify_jobset), allow_external=args.allow_external_job,
                      trusted=args.manifest_sha256, router=router, review_dir=args.review_dir,
                      renderer=os.path.abspath(args.renderer) if os.path.dirname(args.renderer) else args.renderer))
        return 0
    except (OSError, ValueError, KeyError, TypeError, RuntimeError, zipfile.BadZipFile) as exc:
        print(f"release: {exc}", file=sys.stderr)
        return 1


if __name__ == "__main__":
    sys.exit(main())
