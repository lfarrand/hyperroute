# SPDX-License-Identifier: AGPL-3.0-or-later
# Copyright (C) 2026 Lee Farrand
"""Trace one net or sheet on the first-parent path between two local commits.

Give the path of the board or root schematic from the repository root.
The byte limit counts the design files at each revision, also on a cache hit.
The JSON report goes to stdout. To see a comparison, give --view-dir and
--pair N. Pair 1 ends at the second commit. Repeat --pair for more views.
Only a requested sheet view needs the local KiCad CLI.
"""
import argparse
import base64
import hashlib
import html
import json
import os
from pathlib import Path, PurePosixPath
import subprocess
import sys
import tempfile
import xml.etree.ElementTree as ET

if __name__ == "__main__":
    sys.dont_write_bytecode = True

import review_anchors as anchors
import sheet_plot_compare as plots
import visual_report as vr


def digest(data):
    return hashlib.sha256(data).hexdigest()


VERSION = anchors._hash([digest(Path(m.__file__).read_bytes())
                         for m in (sys.modules[__name__], anchors, plots, plots.kicad_noswig, vr)])
ERRORS = (OSError, ValueError, KeyError, IndexError, TypeError, ArithmeticError,
          RecursionError, vr.VisualReportError)


def git(repo, *args):
    # Forbid all transports, also with Git versions that ignore GIT_NO_LAZY_FETCH.
    env = {k: v for k, v in os.environ.items() if not k.startswith("GIT_")}
    env.update(GIT_ALLOW_PROTOCOL="", GIT_NO_LAZY_FETCH="1", GIT_OPTIONAL_LOCKS="0",
               GIT_NO_REPLACE_OBJECTS="1", GIT_TERMINAL_PROMPT="0",
               GIT_CONFIG_NOSYSTEM="1", GIT_CONFIG_GLOBAL=os.devnull, LC_ALL="C")
    proc = subprocess.run(["git", "--literal-pathspecs", "-c", "core.fsmonitor=false",
                           "-c", "core.hooksPath=" + os.devnull, *args],
                          cwd=repo, env=env, capture_output=True)
    if proc.returncode:
        raise ValueError(proc.stderr.decode(errors="replace").strip() or "Git read error")
    return proc.stdout


def dirty(repo):
    # A status check can invoke a clean filter from the local configuration.
    options = []
    for name in git(repo, "config", "-z", "--name-only", "--list").decode().split("\0"):
        if name.startswith("filter.") and name.endswith((".process", ".clean", ".required")):
            options.extend(["-c", name + ("=false" if name.endswith(".required") else "=")])
    return git(repo, *options, "status", "--porcelain", "--ignore-submodules=dirty",
               "--untracked-files=normal")


def history(repo, start, end, limit):
    first, last = (git(repo, "rev-parse", "--verify", "--end-of-options",
                       rev + "^{commit}").decode().strip() for rev in (start, end))
    # Exclude the start and its ancestors. Check the boundary before we add it.
    rows = git(repo, "rev-list", "--first-parent", "--parents", "--max-count=" + str(limit),
               last, "^" + first).decode().splitlines()
    if len(rows) >= limit:
        raise ValueError("Revision limit reached")
    commits = []
    expected = last
    for row in rows:
        sha, *parents = row.split()
        if sha != expected or not parents:
            raise ValueError("Missing parent or start outside the first-parent path")
        commits.append((sha, parents))
        expected = parents[0]
    if expected != first:
        raise ValueError("Start outside the first-parent path")
    header = git(repo, "cat-file", "commit", first).split(b"\n\n", 1)[0]
    commits.append((first, [line[7:].decode() for line in header.splitlines()
                            if line.startswith(b"parent ")]))
    return [dict(commit=sha, parents=parents, merge=len(parents) > 1,
                 followed=parents[0] if sha != first else None)
            for sha, parents in reversed(commits)]


def safe_path(name):
    path = PurePosixPath(name)
    if (path.is_absolute() or str(path) != name or not path.parts or "\\" in name
            or ":" in name or any(part.lower() in ("..", ".git") for part in path.parts)):
        raise ValueError("Invalid design path " + name)
    return path


class Inputs:
    """Read only regular blobs. Check the size before each read."""

    def __init__(self, repo, record, report, limit):
        self.repo, self.record, self.report, self.limit = repo, record, report, limit
        self.data = {}
        self.paths = []
        self.record["inputs"] = {}

    def load(self, paths):
        names = [str(path) for path in paths if str(path) not in self.data]
        if not names:
            return
        tree = git(self.repo, "ls-tree", "-z", self.record["commit"], "--", *names)
        for entry in tree.split(b"\0"):
            if not entry:
                continue
            info, raw = entry.split(b"\t", 1)
            name = raw.decode()
            mode, kind, oid = info.decode().split()
            if kind != "blob" or mode not in ("100644", "100755"):
                raise ValueError("Invalid file type " + name)
            try:
                size = int(git(self.repo, "cat-file", "-s", oid))
            except ValueError as exc:
                raise ValueError(f"Cannot read {name} ({oid}) {exc}") from exc
            if self.report["bytes"] + size > self.limit:
                raise ValueError("Byte limit reached at " + name)
            data = git(self.repo, "cat-file", "blob", oid)
            self.report["bytes"] += len(data)
            check = hashlib.new("sha1" if len(oid) == 40 else "sha256")
            check.update(f"blob {size}\0".encode())
            check.update(data)
            if len(data) != size or check.hexdigest() != oid:
                raise ValueError("Incorrect Git object " + oid)
            self.record["inputs"][name] = digest(data)
            if data.lstrip().startswith(b"version https://git-lfs.github.com/spec/"):
                raise ValueError("Unresolved Git LFS pointer in " + name)
            self.data[name] = data

    def text(self, path):
        self.load([path])
        if str(path) not in self.data:
            parent = self.record["followed"]
            if parent:
                # Match exact moves by object ID. Do not read other file contents.
                diff = git(self.repo, "diff-tree", "-r", "--raw", "--no-abbrev", "--no-renames",
                           "-z", parent, self.record["commit"]).split(b"\0")
                entries = [(info.split(), name.decode(errors="replace"))
                           for info, name in zip(diff[::2], diff[1::2])]
                removed = {row[2] for row, name in entries if row[-1] == b"D" and name == str(path)}
                moved = [name for row, name in entries if row[-1] == b"A" and row[3] in removed]
                if moved:
                    raise ValueError(f"File renamed from {path} to {', '.join(moved)}")
            raise ValueError("Missing or renamed file " + str(path))
        return self.data[str(path)].decode("utf-8-sig")


class Sheet:
    """Give the hierarchy reader access to committed files only."""

    def __init__(self, inputs, path):
        self.inputs, self.path = inputs, path

    def resolve(self):
        return self.path

    @property
    def parent(self):
        return Sheet(self.inputs, self.path.parent)

    def __truediv__(self, name):
        return Sheet(self.inputs, self.path / safe_path(name))

    def read_text(self, encoding):
        self.inputs.paths.append(self.path)
        return self.inputs.text(self.path)


def instance_data(node, path):
    """Keep the reference, unit and page for this instance only."""
    if not isinstance(node, list):
        return node
    if node and node[0] == "instances":
        rows = [r for project in vr._children(node, "project")
                for r in vr._children(project, "path") if r[1].lower() == path]
        if len(rows) != 1:
            raise ValueError("Missing or ambiguous instance " + path)
        return rows[0]
    return [instance_data(child, path) for child in node]


def snapshot(inputs, design, net, sheet):
    board, root = (design.with_suffix(ext) for ext in (".kicad_pcb", ".kicad_sch"))
    inputs.load([board, root, design.with_suffix(".kicad_pro"), design.with_suffix(".kicad_dru")])
    inputs.text(design)
    sheets = []
    if str(root) in inputs.data:
        for item in plots.hierarchy(Sheet(inputs, root)):
            if len(sheets) >= 10000:
                raise ValueError("Sheet instance limit reached")
            sheets.append(item)
    if net:
        pcb = vr.parse_kicad_pcb(inputs.text(board))
        objects, _ = anchors._pcb(pcb, str(board))
        nets = [obj for obj in objects if obj["kind"] == "net"]
        matches = [obj for obj in nets if obj["net"] == net]
        if len(matches) != 1:
            raise ValueError("Missing or ambiguous net " + net)
        records = vr._comparison_records(pcb)[0].get(net, {})
        state = {kind: sorted(counts.items(), key=anchors._json) for kind, counts in records.items()}
        frame = [pcb.copper_layers, pcb.outline_paths, pcb.outline_circles]
        inputs.pcb, inputs.anchor, inputs.nets = pcb, matches[0], nets
    else:
        matches = [(s, path) for s, path in zip(sheets, inputs.paths) if s["path"] == sheet]
        if len(matches) != 1:
            raise ValueError("Missing or ambiguous sheet " + sheet)
        item, path = matches[0]
        plots.lookup(sheets, item, "sheet")
        if not item["size_mm"] or not item["page"].strip() or "," in item["page"]:
            raise ValueError("Missing sheet frame or page")
        inputs.page = item["page"]
        inputs.record["file"] = str(path)
        inputs.record["page"] = inputs.page
        node, = vr.parse_sexpr(inputs.text(path))
        parent, _, uid = sheet.rpartition("/")
        state = [inputs.page, instance_data(node, sheet)]
        if parent:
            parent_path, = [f for s, f in zip(sheets, inputs.paths) if s["path"] == parent]
            parent_node, = vr.parse_sexpr(inputs.text(parent_path))
            symbol, = [s for s in vr._children(parent_node, "sheet")
                       if anchors._field(s, "uuid").lower() == uid]
            state.append(instance_data(symbol, parent))
            inputs.record["parent_file"] = str(parent_path)
        inputs.size = frame = item["size_mm"]
    inputs.record.update(state=anchors._hash(state), frame=anchors._hash(frame))
    return inputs


def compare(before, after, net):
    old, new = before.record, after.record
    changes, gaps = [], []
    if net:
        for left, right in ((before, after), (after, before)):
            _, reason = anchors._match(left.anchor, right.nets)
            if reason:
                gaps.append("Ambiguous net identity " + reason)
                break
        _, totals = vr.compute_board_diff(before.pcb, after.pcb, diff_nets=[net])
        changes = totals["net_changes"].get(net, [])
        if "setup" in totals["other_board_data"]:
            gaps.append("Board rules changed")
    elif old["state"] != new["state"]:
        changes = ["sheet instance"]
    if old.get("file") != new.get("file"):
        gaps.append("Sheet file changed or renamed")
    for name in sorted(old["inputs"].keys() | new["inputs"].keys()):
        a, b = old["inputs"].get(name), new["inputs"].get(name)
        if a == b:
            continue
        if not a or not b:
            gaps.append("Added, missing or renamed file " + name)
        elif name.endswith((".kicad_pro", ".kicad_dru")):
            gaps.append("Project rules changed in " + name)
        elif name.endswith(".kicad_sch") and name not in (new.get("file"), new.get("parent_file")):
            gaps.append("Schematic changed in " + name)
    return dict(changes=changes, gaps=gaps, frame_changed=old["frame"] != new["frame"])


def cached(folder, selection, before, after):
    if folder is None:
        return compare(before, after, selection["net"])
    key = anchors._hash([VERSION, selection, before.record["inputs"], after.record["inputs"]])
    path = folder / (key + ".json")
    if path.is_file():
        try:
            entry = json.loads(path.read_bytes())
            value = entry["result"]
            if (entry["checksum"] == anchors._hash([key, value])
                    and set(value) == {"changes", "gaps", "frame_changed"}
                    and isinstance(value["frame_changed"], bool)
                    and all(isinstance(value[k], list) and all(isinstance(s, str) for s in value[k])
                            for k in ("gaps", "changes"))):
                return value
        except (KeyError, TypeError, ValueError):
            # An interrupted or invalid entry cannot supply a result.
            pass
    value = compare(before, after, selection["net"])
    entry = dict(result=value, checksum=anchors._hash([key, value]))
    atomic_write(path, anchors._json(entry))
    return value


def atomic_write(path, text):
    # Replace the directory entry. Do not follow an existing output link.
    tmp = tempfile.NamedTemporaryFile(dir=path.parent, delete=False)
    try:
        with tmp:
            tmp.write(text.encode())
            tmp.flush()
            os.fsync(tmp.fileno())
        os.replace(tmp.name, path)
    finally:
        Path(tmp.name).unlink(missing_ok=True)


def sheet_picture(inputs, design, folder):
    # Only the schematic files go to the plotter. Never copy project settings.
    with tempfile.TemporaryDirectory(dir=folder) as tmp:
        for path in set(inputs.paths):
            out = Path(tmp) / path
            out.parent.mkdir(parents=True, exist_ok=True)
            out.write_bytes(inputs.data[str(path)])
        svg = plots.export("kicad-cli", Path(tmp) / design, inputs.page)
    return "data:image/svg+xml;base64," + base64.b64encode(ET.tostring(svg)).decode()


# Use the camera and controls in the offline view. Transfer the camera through
# the link so that the browser does not need storage access for local files.
NAVIGATION = """
  for (const a of document.querySelectorAll('nav a')) {
    a.onclick = () => {
      a.hash = encodeURIComponent(JSON.stringify([D.frame, cam, layerCbs.map(c => c.checked)]));
    };
  }
  if (D.frame && location.hash) {
    const [frame, saved, layers] = JSON.parse(decodeURIComponent(location.hash.slice(1)));
    if (frame === D.frame) {
      cam.cx = saved.cx;
      cam.cy = saved.cy;
      cam.scale = saved.scale;
      layerCbs.forEach((c, i) => { c.checked = layers[i]; c.onchange(); });
      render();
    }
  }
"""

PICTURES = """
  const pictures = (D.pictures || []).map(src => {
    const img = new Image();
    img.onload = render;
    img.onerror = () => { infoEl.textContent = 'Cannot read the sheet picture.'; };
    img.src = src;
    return img;
  });
"""

DRAW = """
    if (pictures.length) {
      ctx.fillStyle = 'white';
      ctx.fillRect(0, 0, w, h);
      const [x, y] = toScreen(0, 0);
      pictures.forEach((img, i) => {
        if (!img.naturalWidth || !statusVisible(i+1)) return;
        ctx.globalAlpha = viewMode === 'overlay' ? 0.65 : 1;
        ctx.drawImage(img, x, y, D.bbox[2]*cam.scale, D.bbox[3]*cam.scale);
      });
      ctx.globalAlpha = 1;
      return;
    }
"""


def view(folder, numbers, index, pair, selection, before, after):
    title = html.escape(selection["net"] or selection["sheet"])
    links = " ".join(f'<a href="{i}.html">Pair {i}</a>' for i in numbers if i != index)
    notes = pair["gaps"] + pair["changes"]
    if pair["frame_changed"]:
        notes = notes + ["The frame changed. Check the frames before alignment."]
    page = ('<!doctype html><meta charset="utf-8"><meta http-equiv="Content-Security-Policy" '
            'content="default-src \'none\'; img-src data:; style-src \'unsafe-inline\'; '
            'script-src \'unsafe-inline\'"><title>' + title + '</title>'
            f'<style>{vr._INTERACTIVE_DIFF_CSS}</style><nav>{links}</nav>'
            f'<h1>{title} | Pair {index} | {pair["status"]}</h1>'
            f'<p>{pair["before"]} to {pair["after"]}</p><p>{html.escape(", ".join(notes))}</p>')
    if before and after and pair["frame_changed"]:
        # Show the two originals separately. Never stretch one to fit the other.
        for label, item in (("Before", before), ("After", after)):
            page += f"<h2>{label}</h2>"
            if selection["net"]:
                data = vr.compute_interactive_diff(item.pcb, item.pcb)
                single = f"<style>{vr._INTERACTIVE_DIFF_CSS}</style>" + vr._render_interactive_diff_panel(data)
                page += f'<iframe title="{label}" width="100%" height="700" srcdoc="{html.escape(single)}"></iframe>'
            else:
                page += f'<img alt="{label}" src="{sheet_picture(item, selection["design"], folder)}">'
    elif before and after:
        if selection["net"]:
            data = vr.compute_interactive_diff(before.pcb, after.pcb)
        else:
            pictures = [sheet_picture(s, selection["design"], folder) for s in (before, after)]
            data = dict(bbox=[0, 0, *after.size], pictures=pictures, layers=[], edge_layer_idx=0,
                        changes=[], category_counts={}, segs=[], arcs=[], vias=[], pads=[], parts=[],
                        graphics=[], outline_paths=[], outline_circles=[], zones=[])
            page += ('<style>.idiff-side,.idiff-layers,.legend,.panel-sub,.panel h2{display:none}'
                     '.idiff-wrap{grid-template-columns:1fr}</style>')
        data["frame"] = None if pair["gaps"] else after.record["frame"]
        panel = vr._render_interactive_diff_panel(data)
        panel = panel.replace("  fitAll();\n})();", "  fitAll();\n" + NAVIGATION + "})();")
        if selection["sheet"]:
            panel = panel.replace("  function render() {", PICTURES + "  function render() {")
            panel = panel.replace("    // Pass 0:", DRAW + "    // Pass 0:")
        page += panel
    atomic_write(folder / f"{index}.html", page)


def output_folder(repo, path):
    if path is None:
        return None
    folder = Path(path).resolve()
    common = Path(git(repo, "rev-parse", "--path-format=absolute", "--git-common-dir").decode().strip())
    if any(folder.is_relative_to(base) for base in (repo, common.resolve())):
        raise ValueError("Use an output folder outside the source repository")
    folder.mkdir(parents=True, exist_ok=True)
    return folder


def trace(repo, start, end, design, *, net=None, sheet=None, max_revisions=100,
          max_bytes=512 * 1024 * 1024, cache=None, view_dir=None, pairs=()):
    """Compare adjacent commits. A gap ends the chain of known states."""
    repo = Path(repo).resolve()
    design = safe_path(str(design))
    if (bool(net) == bool(sheet) or design.suffix != (".kicad_pcb" if net else ".kicad_sch")
            or sheet and (not sheet.startswith("/") or "" in sheet.split("/")[1:])):
        raise ValueError("Select one board net or one full sheet path")
    if sheet:
        sheet = sheet.lower()
    selection = dict(design=str(design), net=net, sheet=sheet)
    result = dict(selection=selection, commits=[], pairs=[], gaps=[], first_change=None,
                  bytes=0, comparisons=0, version=VERSION)
    try:
        if max_revisions < 1 or max_bytes < 1:
            raise ValueError("Invalid revision or byte limit")
        if git(repo, "rev-parse", "--show-prefix").strip():
            raise ValueError("Specify the root of the repository")
        result["commits"] = history(repo, start, end, max_revisions)
        if dirty(repo):
            result["gaps"].append("Dirty working tree. Only commits are in the report.")
    except ERRORS as exc:
        result["gaps"].append(str(exc))
        return result
    if any(i < 1 or i >= len(result["commits"]) for i in pairs) or bool(pairs) != bool(view_dir):
        raise ValueError("Specify a view folder and valid pair numbers together")
    cache = output_folder(repo, cache)
    folder = output_folder(repo, view_dir)
    known = not result["gaps"]
    seen = set()
    previous = None
    for index, record in enumerate(result["commits"]):
        try:
            current = snapshot(Inputs(repo, record, result, max_bytes), design, net, sheet)
        except ERRORS as exc:
            current = None
            record["gap"] = str(exc)
            result["gaps"].append(record["commit"] + " " + str(exc))
        if index:
            old = result["commits"][index - 1]
            pair = dict(before=old["commit"], after=record["commit"], changes=[], frame_changed=False,
                        gaps=[r["gap"] for r in (old, record) if "gap" in r])
            if previous and current:
                result["comparisons"] += 1
                try:
                    pair.update(cached(cache, selection, previous, current))
                except ERRORS as exc:
                    pair["gaps"].append(str(exc))
                result["gaps"].extend(record["commit"] + " " + g for g in pair["gaps"])
            if pair["frame_changed"]:
                pair["gaps"].append("Frame changed")
                result["gaps"].append(record["commit"] + " Frame changed")
            if pair["gaps"]:
                pair["status"] = "gap"
                known = False
                seen.clear()
            elif pair["changes"]:
                pair["status"] = "reversal" if record["state"] in seen else "changed"
                if known and result["first_change"] is None:
                    result["first_change"] = record["commit"]
            else:
                pair["status"] = "unchanged"
            result["pairs"].append(pair)
            if index in pairs:
                view(folder, pairs, index, pair, selection, previous, current)
        if current:
            seen.add(record["state"])
        previous = current
    return result


def main(argv=None):
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("repo")
    parser.add_argument("start")
    parser.add_argument("end")
    parser.add_argument("design")
    group = parser.add_mutually_exclusive_group(required=True)
    group.add_argument("--net")
    group.add_argument("--sheet")
    parser.add_argument("--max-revisions", type=int, default=100)
    parser.add_argument("--max-bytes", type=int, default=512 * 1024 * 1024)
    parser.add_argument("--cache")
    parser.add_argument("--view-dir")
    parser.add_argument("--pair", dest="pairs", action="append", type=int, default=[])
    try:
        result = trace(**vars(parser.parse_args(argv)))
    except ERRORS + (subprocess.CalledProcessError,) as exc:
        parser.error(str(exc))
    print(json.dumps(result, indent=2))
    return int(bool(result["gaps"]))


if __name__ == "__main__":
    sys.exit(main())
