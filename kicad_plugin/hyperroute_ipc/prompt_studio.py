# SPDX-License-Identifier: AGPL-3.0-or-later
# Copyright (C) 2026 Lee Farrand
"""Prompt studio bridge. No editor handle, board export, IPC commit or implicit import."""
import copy
import hashlib
import json
import os
from pathlib import Path
import re
import shutil
import subprocess
from concurrent.futures import CancelledError
import sys
import tempfile


_TEMPLATES = (
    ("USB-C 5V→3.3V 2A Buck", "USB-C 5 V input, 3.3 V 2 A buck converter with an output terminal."),
    ("1 kHz RC Filter + Op-Amp", "Build a 1 kHz RC low-pass filter with a unity-gain op-amp buffer."),
    ("MCU I2C Qwiic Breakout", "65 x 35 mm board. A 3.3 V MCU I2C breakout with Qwiic connectors and pull-ups."),
    ("Dual LED Indicator & Terminal", "Two LED indicators with current-limiting resistors and a 5 V terminal."),
    ("5V Relay Driver", "A 5 V relay driver with a transistor, flyback diode and low-voltage terminals."),
)


def launch_studio():
    """Start an independent, stoppable studio from the local HyperRoute checkout."""
    plugin = Path(__file__).resolve().parent
    default = plugin if (plugin / "tools" / "prompt_studio_ui.py").is_file() else plugin.parents[1]
    root = Path(os.environ.get("HYPERROUTE_SOURCE", default))
    script = root / "tools" / "prompt_studio_ui.py"
    if not script.is_absolute() or not script.is_file():
        raise FileNotFoundError("Set HYPERROUTE_SOURCE to the absolute path of your HyperRoute checkout.")
    env = os.environ.copy()
    binary = plugin / "bin" / ("hyperroute.exe" if os.name == "nt" else "hyperroute")
    router = env.get("HYPERROUTE", "")
    if router.strip():
        env.setdefault("KR_ROUTER", router)
    elif binary.is_file():
        env.setdefault("KR_ROUTER", str(binary))
    return subprocess.Popen([sys.executable, str(script), "--port", "0", "--browser"], cwd=root, env=env)


def _open(path):
    if sys.platform == "win32":
        os.startfile(path)
    else:
        command = "open" if sys.platform == "darwin" else "xdg-open"
        subprocess.Popen([command, str(path)])


def _run(prompt, output_dir, **kwargs):
    try:
        from tools.prompt_to_pcb import run_prompt_to_pcb
    except ModuleNotFoundError as exc:
        raise RuntimeError(f"Prompt-to-PCB is unavailable. Missing local module {exc.name}.") from exc
    return run_prompt_to_pcb(prompt, output_dir, **kwargs)


def _check_file(folder, path):
    # No links inside the revision folder, including intermediate directories or a replaced revision.
    root = folder.resolve()
    resolved = path.resolve()
    rel = path.relative_to(folder) if folder in path.parents else None
    if (rel is None or resolved != root.joinpath(*rel.parts) or root not in resolved.parents
            or path.is_symlink() or not resolved.is_file() or resolved.stat().st_nlink != 1):
        raise ValueError("Unsafe generated file")


def _collect(folder):
    files = []
    for path in sorted(folder.rglob("*")):
        if path.is_dir() and not path.is_symlink():
            continue
        _check_file(folder, path)
        if path.relative_to(folder).parts[0] == "history":
            continue
        files.append({"path": str(path), "sha256": hashlib.sha256(path.read_bytes()).hexdigest()})
    return files


def _verification_warnings(result, parts, files):
    """A summary label alone cannot substantiate a clean, fully routed board."""
    drc = result.get("drc_summary") or {}
    routing = result.get("routing_summary") or {}
    counts = [drc.get("violations"), drc.get("unconnected"), routing.get("routed"), routing.get("total")]
    if not (all(type(n) is int for n in counts)
            and counts[0] == counts[1] == 0 and counts[2] == counts[3] > 0
            and not any(routing.get(k) for k in ("verifier_violations", "not_attempted", "off_board"))):
        yield "Clean DRC and complete routing could not be confirmed."
    if not parts or any(p["verified"] is not True for p in parts) or result.get("bom_summary", {}).get("unverified"):
        yield "Catalog verification is missing for one or more parts."
    spice = result.get("spice") or {}
    passed = spice.get("status") in ("passed", "ok", "verified")
    if spice.get("status") == "not_applicable" and spice.get("checks") == []:
        # The schematic verifier emits this only when there are no analog checks.
        passed = True
    if (spice.get("errors") or spice.get("passed", passed) is not True
            or ("status" in spice and not passed)):
        yield "No passing SPICE simulation was reported."
    actual = {Path(f["path"]).name: f["sha256"] for f in files}
    for name, digest in result.get("sha256", {}).items():
        if actual.get(name) != digest:
            yield f"SHA-256 mismatch for {name}."


def _details(result, files):
    """Read generated JSON only from the revision's checked inventory."""
    paths = {Path(f["path"]).name: Path(f["path"]) for f in files}

    def read(name):
        return json.loads(paths[name].read_text(encoding="utf-8")) if name in paths else {}

    spec = result.get("spec") or read("spec.json")
    # The netlist has one row per reference and includes pins even when the BOM is grouped.
    parts = read("netlist.json").get("components") or result.get("bom") or read("bom.json")
    if isinstance(parts, dict):
        parts = parts.get("parts", parts.get("items", []))
    checks = read("schematic_report.json")
    catalog = set()
    netlist_hash = next((f["sha256"] for f in files if Path(f["path"]).name == "netlist.json"), None)
    if netlist_hash and checks.get("digests", {}).get("netlist.json") == netlist_hash:
        catalog = {p["part_id"] for p in checks.get("verified_parts", []) if p.get("sha256")}
    bom = [dict(p, pinout=p.get("pinout", p.get("pins")),
                verified=p.get("verified", p.get("catalog_verified", p.get("part_id") in catalog)) is True
                and not p.get("unverified_placeholder"))
           for p in parts]
    return dict(spec=spec, bom=bom, assumptions=result.get("assumptions", spec.get("assumptions", [])),
                questions=result.get("clarifying_questions", result.get("questions", spec.get("clarifying_questions", []))))


class PromptStudioController:
    """One local history, shared by the browser worker and headless plugin callers."""

    def __init__(self, output_dir, runner=None, opener=None):
        self.root = Path(output_dir).resolve()
        self.root.mkdir(parents=True, exist_ok=True)
        self.runner = runner or _run
        self.opener = opener or _open
        self._history = []

    @staticmethod
    def list_templates():
        return [{"title": title, "prompt": prompt} for title, prompt in _TEMPLATES]

    @property
    def current(self):
        return copy.deepcopy(self._history[-1]) if self._history else None

    def submit_prompt(self, prompt, progress=None):
        return self._submit(prompt, [], progress)

    def submit_edit(self, edit, progress=None, *, runner=None):
        previous = self.current
        if not previous or not previous["board"]:
            raise ValueError("Generate a board before refining it.")
        return self._submit(previous["prompt"], previous["edits"] + [edit], progress, runner=runner)

    @staticmethod
    def safety_blocked(request):
        return re.search(r"\b(mains|medical|life[- ]support|pacemaker|(?:110|120|220|230|240)\s*v(?:ac)?)\b",
                         request, re.I) is not None

    def refuse(self, prompt, edits, reason, progress=None):
        """Record a translator safety refusal without calling the board generator."""
        return self._submit(prompt, edits, progress, refusal=reason)

    def _submit(self, prompt, edits, progress, refusal=None, runner=None):
        if not all(isinstance(s, str) and s.strip() for s in [prompt, *edits]):
            raise ValueError("Describe the board or change first.")
        folder = Path(tempfile.mkdtemp(prefix="board-", dir=self.root))
        def report(*args):
            if progress:
                try:
                    progress(*args)
                except CancelledError:
                    shutil.rmtree(folder, ignore_errors=True)
                    raise
        report("spec", 0, "Checking design scope")
        request = edits[-1] if edits else prompt
        if refusal is not None or self.safety_blocked(request):
            reason = refusal or "Mains and medical designs require specialist review."
            result = {"status": "refused", "warnings": [reason]}
        else:
            source = Path(self._history[-1]["folder"]) if edits else None
            if source:
                # The root can have an alias. The revision must be its direct child.
                resolved = source.resolve()
                if (source.is_symlink() or resolved.parent != self.root.resolve()
                        or resolved.name != self._history[-1]["id"]):
                    folder.rmdir()
                    raise ValueError("Unsafe edit source")
            try:
                if source and not runner:
                    last = self._history[-1]
                    if last["result"].get("patch") or _collect(source) != last["files"]:
                        raise ValueError("This edit would rebuild the project. Review the manual diff first.")
                result = (runner or self.runner)(request, folder, edit_from=resolved if source else None,
                                                 progress_cb=report)
                if source and not runner and _collect(source) != last["files"]:
                    raise ValueError("The source changed during the edit. Check the files again.")
            except Exception:
                shutil.rmtree(folder, ignore_errors=True)
                raise
        # Preserve diagnostic boards for review, but never publish a failed edit
        # or a request that stopped before it could produce a board.
        if result.get("status") == "incomplete" and (edits or not any(folder.glob("*.kicad_pcb"))):
            shutil.rmtree(folder)
            raise ValueError(" ".join(result.get("warnings", [])) or "Could not generate this board.")
        # Freeze the JSON report now so later runner mutations cannot rewrite history.
        result = json.loads(json.dumps(result, allow_nan=False))
        status = result.get("status", "needs_review")
        safety = result.get("safety", {})
        if safety.get("status") == "refused":
            status = "refused"
        warnings = list(result.get("warnings", []))
        warnings.extend(w for w in safety.get("warnings", []) if w not in warnings)
        for stage in result.get("stages", []):
            warnings.extend(w for w in stage.get("warnings", []) if w not in warnings)
            if stage.get("status") in ("error", "failed", "incomplete", "needs_review", "refused"):
                warnings.append(f"{stage.get('stage', 'Pipeline')}: {stage['status']}")
        files = [] if status in ("refused", "error") else _collect(folder)
        details = _details(result, files)
        boards = [f["path"] for f in files if f["path"].endswith(".kicad_pcb")]
        board = boards[0] if len(boards) == 1 else None
        project = str(Path(board).with_suffix(".kicad_pro")) if board else None
        if project not in {f["path"] for f in files}:
            project = board
        if status not in ("refused", "error"):
            if not board:
                warnings.append("Expected one generated KiCad board.")
            if status == "verified":
                warnings.extend(_verification_warnings(result, details["bom"], files))
            if status != "verified" or warnings or safety.get("status", "ok") != "ok":
                status = "review"
        erc = result.get("erc") or {}
        needs_erc = erc or any(f["path"].endswith(".kicad_sch") for f in files)
        if edits and status != "refused" and (status != "verified" or
                (needs_erc and (erc.get("errors") != 0 or erc.get("status") != "passed"))):
            shutil.rmtree(folder)
            raise ValueError(" ".join(warnings) or "The edit failed verification.")
        snapshot = dict(id=folder.name, prompt=prompt, edits=edits, status=status, warnings=warnings,
                        result=result, details=details, files=files, folder=str(folder), board=board,
                        project=project, can_undo=bool(self._history))
        report("commit", 100, "Saving revision")
        self._history.append(snapshot)
        return self.current

    def schematic_text(self):
        """Return only the schematic checked for this revision, never a client-supplied path."""
        current = self.current
        sheets = [f for f in current["files"] if f["path"].endswith(".kicad_sch")]
        if len(sheets) != 1:
            return None
        path = Path(sheets[0]["path"])
        _check_file(Path(current["folder"]), path)
        data = path.read_bytes()
        if hashlib.sha256(data).hexdigest() != sheets[0]["sha256"]:
            raise ValueError("Generated schematic changed after verification.")
        return data.decode("utf-8")

    def board_text(self):
        current = self.current
        path = Path(current["board"])
        _check_file(Path(current["folder"]), path)
        return path.read_text(encoding="utf-8")

    def undo_last_edit(self):
        if len(self._history) < 2:
            raise ValueError("No earlier revision.")
        self._history.pop()
        return self.current

    def open_generated_project(self, *, folder=False):
        current = self.current
        if not current or not current["project"]:
            raise ValueError("No generated project to open.")
        directory = Path(current["folder"])
        project = Path(current["project"])
        _check_file(directory, project)
        _check_file(directory, Path(current["board"]))
        path = directory if folder else project
        self.opener(path)
        return path
