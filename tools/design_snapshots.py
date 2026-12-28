#!/usr/bin/env python3
# SPDX-License-Identifier: AGPL-3.0-or-later
# Copyright (C) 2026 Lee Farrand
"""Save and restore local KiCad designs (item 438).

Save all changes and close the editor first. This tool reads files on disk.
Use "create --include rules.json --include route.plan" to declare local inputs.
Use "preview REVISION", then "restore REVISION --approve TOKEN" for that preview.
Each revision has a manifest and a files folder. Keep the history folder local.
"""
import argparse
from contextlib import ExitStack
import hashlib
import json
import os
from pathlib import Path, PureWindowsPath
import re
import tempfile
import time

from kicad_noswig import parse_sexpr


# Never copy a directory or a project backup. Check each declared input.
_PRIVATE = re.compile(
    r"credential|password|passwd|secret|token|api[-_ .]?key|private[-_ .]?key|"
    r"(?:^|[_.-])auth(?:[_.-]|$)|authorization|supplier|distributor|cache|response|digikey|mouser|octopart|"
    r"^\.(?:env|git|ssh|aws)(?:\.|$)", re.I)
_SENSITIVE = re.compile(
    r"(?:credentials?|password|passwd|secret|(?:supplier|distributor)s?|(?:api|access|refresh|auth|private)"
    r"[-_ ]?(?:key|token)|token|authorization|(?:supplier|distributor)[-_ ]?(?:response|cache)s?)"
    r"""["']?\s*(?:[:=]|\s+["'])|-----BEGIN [\w ]*PRIVATE KEY|"""
    r"\bBearer\s+\S+|://[^/\s]+:[^/\s]+@|\b(?:gh[pousr]_|github_pat_|sk-)[\w-]{16,}", re.I)
_EXTRA = {".json", ".yaml", ".yml", ".toml", ".rules", ".plan", ".kicad_dru", ".txt", ".md"}


def _digest(data):
    return hashlib.sha256(data).hexdigest()


def _encode(value):
    return json.dumps(value, sort_keys=True).encode("ascii")


def _local(root, name):
    """Reject paths that can leave the design or refer to a file by an alias."""
    path = root
    if not name or PureWindowsPath(name).anchor or any(c in name for c in "\\:$\0"):
        raise ValueError(f"Invalid local file name {name!r}.")
    for part in name.split("/"):
        if part in ("", ".", "..") or part.endswith((" ", ".")) or _PRIVATE.search(part):
            raise ValueError(f"Invalid or private input {name!r}.")
        path /= part
        if path.is_symlink() or path.resolve() != path:
            raise ValueError(f"Indirect path {name!r}.")
    return path


def _read(path):
    if not path.is_file() or path.stat().st_nlink != 1:
        raise ValueError(f"Missing file or file with links {path.name}.")
    data = path.read_bytes()
    text = data.decode("utf-8-sig")
    if path.suffix.lower() in (".json", ".kicad_pro"):
        # Check escaped JSON keys as well as the exact file text.
        text += "\n" + re.sub(r"\\u([\da-fA-F]{4})", lambda m: chr(int(m[1], 16)), text)
    if "\0" in text or _SENSITIVE.search(text):
        raise ValueError(f"Remove private data from {path.name} first.")
    return data


def _children(name, data):
    roots = parse_sexpr(data.decode("utf-8-sig"))
    if len(roots) != 1 or roots[0].head != "kicad_sch":
        raise ValueError(f"Invalid schematic {name}.")
    for sheet in roots[0].find_all("sheet"):
        refs = [prop.atom(2) for prop in sheet.find_all("property")
                if prop.atom(1).lower() in ("sheetfile", "sheet file")]
        if len(refs) != 1 or not refs[0].endswith(".kicad_sch"):
            raise ValueError(f"Invalid sheet reference in {name}.")
        ref = refs[0]
        prefix = "${KIPRJMOD}/"
        if ref.startswith(prefix):
            ref = ref[len(prefix):]
        elif not PureWindowsPath(ref).anchor:
            base = Path(name).parent
            while ref.startswith("../") and base != Path("."):
                ref = ref[3:]
                base = base.parent
            ref = (base / ref).as_posix()
        yield ref


def _move_revision(src, dst):
    # Windows can keep a new directory open for a short time after a write.
    for attempt in range(5):
        try:
            os.replace(src, dst)
            return
        except PermissionError as exc:
            if getattr(exc, "winerror", None) not in (5, 32, 33) or attempt == 4:
                raise
            time.sleep(0.025 * (attempt + 1))


def _digests(files):
    return {key: _digest(data) for key, data in sorted(files.items())}


class SnapshotStore:
    """Keep one history for the project. Read operations do not create files."""

    def __init__(self, project):
        project = Path(project)
        if project.suffix != ".kicad_pro":
            raise ValueError("Select a KiCad project.")
        self.root = project.parent.resolve()
        self.project = project.name
        self.store = self.root / ("." + project.stem + ".snapshots")

    def history(self):
        """Return the revision IDs in creation order."""
        if self.store.is_symlink() or self.store.resolve() != self.store:
            raise ValueError("Indirect history path.")
        if not self.store.exists():
            return []
        ids = sorted(path.name for path in self.store.iterdir())
        for number, rev in enumerate(ids, 1):
            if not re.fullmatch(f"{number:08d}-[0-9a-f]{{64}}", rev):
                raise ValueError("The history is incomplete.")
        return ids

    def inspect(self, revision):
        ids = self.history()
        if revision not in ids:
            raise ValueError("Unknown revision.")
        index = ids.index(revision)
        raw = _local(self.store, revision + "/manifest.json").read_bytes()
        if _digest(raw) != revision.split("-")[1]:
            raise ValueError("The snapshot manifest changed.")
        record = json.loads(raw)
        if record["parent"] != (ids[index - 1] if index else None) or record["project"] != self.project:
            raise ValueError("Incorrect project or parent.")
        return record

    def _current(self, declared, tracked=()):
        """Read the design and any local file that the restore can replace."""
        base = Path(self.project)
        files = {}
        pending = [self.project, base.with_suffix(".kicad_pcb").name,
                   base.with_suffix(".kicad_sch").name]
        for name in declared:
            if Path(name).suffix.lower() not in _EXTRA:
                raise ValueError(f"Invalid rule or plan file {name}.")
            pending.append(name)
        for name in set(tracked) | {base.with_suffix(".kicad_dru").name}:
            if _local(self.root, name).exists():
                pending.append(name)
        seen = set()
        while pending:
            name = pending.pop()
            if name in files:
                continue
            if name.casefold() in seen or name.split("/")[0].casefold() == self.store.name.casefold():
                raise ValueError(f"Ambiguous input {name}.")
            seen.add(name.casefold())
            files[name] = _read(_local(self.root, name))
            if name.endswith(".kicad_sch"):
                pending.extend(_children(name, files[name]))
        return files

    def create(self, declared=None):
        """Save the design on request. Keep the last declarations unless supplied."""
        with ExitStack() as cleanup:
            stage, ids = self._start(cleanup)
            if declared is None:
                declared = self.inspect(ids[-1])["declared"] if ids else []
            declared = sorted(set(declared))
            files = self._current(declared)
            revision = self._stage(stage, ids, files, declared)
            if self._current(declared) != files:
                raise ValueError("The design changed. Save it again.")
            if not self.store.exists():
                first = stage / "history"
                first.mkdir()
                _move_revision(stage / revision, first / revision)
                _move_revision(first, self.store)
            else:
                _move_revision(stage / revision, self.store / revision)
            return revision

    def _start(self, cleanup):
        lock = self.store.with_suffix(".snapshots-lock")
        lock.mkdir()
        cleanup.callback(lock.rmdir)
        ids = self.history()
        stage = cleanup.enter_context(tempfile.TemporaryDirectory(dir=self.root))
        return Path(stage), ids

    def _stage(self, stage, ids, files, declared, source=None):
        record = {"project": self.project, "parent": ids[-1] if ids else None,
                  "restored_from": source, "declared": declared, "files": _digests(files),
                  "checks_valid": False, "approvals_inherited": False}
        raw = _encode(record)
        revision = f"{len(ids) + 1:08d}-{_digest(raw)}"
        folder = stage / revision
        folder.mkdir()
        (folder / "manifest.json").write_bytes(raw)
        for name, data in files.items():
            dest = folder / "files" / name
            dest.parent.mkdir(parents=True, exist_ok=True)
            dest.write_bytes(data)
        ids.append(revision)
        return revision

    def _verified_files(self, revision, record, errors):
        saved = {}
        for name, digest in record["files"].items():
            try:
                path = _local(self.store, f"{revision}/files/{name}")
                saved[name] = _read(path)
                if _digest(saved[name]) != digest:
                    errors.append(f"Incorrect digest for {name} in {revision}.")
            except (OSError, ValueError) as exc:
                errors.append(f"{revision}/{name} ({exc})")
        return saved

    def _compare(self, revision):
        target = self.inspect(revision)
        head = self.history()[-1]
        previous = self.inspect(head)
        tracked = target["files"].keys() | previous["files"].keys()
        current = self._current(previous["declared"], tracked)
        before, after = _digests(current), target["files"]
        errors, changes = [], {}
        saved = self._verified_files(revision, target, errors)
        # A matching manifest alone cannot prove that the current files have a backup.
        if head != revision:
            self._verified_files(head, previous, errors)
        for name in sorted(before.keys() | after.keys()):
            if name not in before:
                changes[name] = "added"
            elif name not in after:
                changes[name] = "removed"
            else:
                changes[name] = "unchanged" if before[name] == after[name] else "modified"
        report = {"revision": revision, "head": head, "changes": changes,
                  "current": before, "target": after, "errors": errors,
                  "external_edits": before != previous["files"]}
        if not errors:
            report["token"] = _digest(_encode(report))
        return report, current, saved, previous, target

    def preview(self, revision):
        """Show the changes to the files. Only a complete preview has a token."""
        try:
            return self._compare(revision)[0]
        except (OSError, ValueError) as exc:
            return {"revision": revision, "errors": [str(exc)]}

    def restore(self, revision, *, approved=False, token=None):
        """Apply one approved preview. Save external edits before the new revision."""
        if approved is not True:
            raise ValueError("Approve the restore first.")
        with ExitStack() as cleanup:
            stage, ids = self._start(cleanup)
            report, current, saved, previous, target = self._compare(revision)
            if report["errors"]:
                raise ValueError("\n".join(report["errors"]))
            if token != report["token"]:
                raise ValueError("Get a new preview before approval.")
            start = len(ids)
            if report["external_edits"]:
                self._stage(stage, ids, current, previous["declared"])
            result = self._stage(stage, ids, saved, target["declared"], revision)
            pending = {}
            for name, change in report["changes"].items():
                if change == "unchanged":
                    continue
                pending[name] = _local(self.root, name)
                if name in saved:
                    new = stage / "new" / name
                    new.parent.mkdir(parents=True, exist_ok=True)
                    new.write_bytes(saved[name])
            if self.preview(revision).get("token") != token:
                raise ValueError("The design changed during restore.")
            with ExitStack() as undo:
                for name, path in pending.items():
                    if name in current:
                        old = stage / "old" / name
                        old.parent.mkdir(parents=True, exist_ok=True)
                        if name in saved:
                            os.link(path, old)
                            if old.read_bytes() != current[name]:
                                raise ValueError(f"External edit in {name}.")
                            os.replace(stage / "new" / name, path)
                        else:
                            os.replace(path, old)
                        undo.callback(os.replace, old, path)
                        if old.read_bytes() != current[name]:
                            raise ValueError(f"External edit in {name}.")
                    else:
                        for parent in reversed(path.parents):
                            if not parent.exists():
                                parent.mkdir()
                                undo.callback(parent.rmdir)
                        # A link cannot overwrite a file that appeared after the preview.
                        os.link(stage / "new" / name, path)
                        undo.callback(path.unlink)
                for name, data in saved.items():
                    if (self.root / name).read_bytes() != data:
                        raise ValueError(f"Incorrect restored file {name}.")
                for rev in ids[start:]:
                    _move_revision(stage / rev, self.store / rev)
                    undo.callback(_move_revision, self.store / rev, stage / rev)
                undo.pop_all()
            return result


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("project")
    commands = parser.add_subparsers(dest="command", required=True)
    commands.add_parser("create").add_argument("--include", action="append")
    commands.add_parser("history")
    commands.add_parser("preview").add_argument("revision")
    restore = commands.add_parser("restore")
    restore.add_argument("revision")
    restore.add_argument("--approve", required=True, metavar="TOKEN")
    args = parser.parse_args()
    try:
        store = SnapshotStore(args.project)
        if args.command == "create":
            result = store.create(args.include)
        elif args.command == "history":
            result = [store.inspect(rev) | {"revision": rev} for rev in store.history()]
        elif args.command == "preview":
            result = store.preview(args.revision)
        else:
            result = store.restore(args.revision, approved=True, token=args.approve)
    except (OSError, ValueError) as exc:
        parser.error(str(exc))
    print(json.dumps(result, indent=2))
    return int(args.command == "preview" and bool(result["errors"]))


if __name__ == "__main__":
    raise SystemExit(main())
