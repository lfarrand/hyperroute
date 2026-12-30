# SPDX-License-Identifier: AGPL-3.0-or-later
# Copyright (C) 2026 Lee Farrand
"""Release extraction gates. Set KR_RELEASE_UX=1 and KR_ROUTER for the Linux run."""
from concurrent.futures import ThreadPoolExecutor
import hashlib
import ipaddress
import json
import os
from pathlib import Path
import re
import shlex
import shutil
import subprocess
import sys
import tempfile
import unittest
import zipfile

ROOT = Path(__file__).resolve().parents[2]
sys.path.insert(0, str(ROOT / "tools"))
import release_prompt_bundle as bundle  # noqa: E402
from kicad_roundtrip import new_violations, violation_signature  # noqa: E402

PLATFORM = "linux-x86_64"
EPOCH = 1798626354


def digest(path):
    return hashlib.sha256(path.read_bytes()).hexdigest()


def external(trace):
    """Check destinations and binds, including IPv6 and UDP, not socket creation."""
    for line in trace.splitlines():
        if "sa_family=AF_INET" in line:
            ips = re.findall(r'(?:inet_addr\(|inet_pton\(AF_INET6, )"([^"]+)"', line)
            if not ips or any(not ipaddress.ip_address(ip).is_loopback for ip in ips):
                yield line


class Manifest(unittest.TestCase):
    def test_reject_wrong_bytes(self):
        with tempfile.TemporaryDirectory() as tmp:
            path = Path(tmp) / "bad.zip"
            with zipfile.ZipFile(path, "w") as z:
                z.writestr(bundle.prompt_files()[0], "wrong")
            with self.assertRaisesRegex(ValueError, "Incorrect release"):
                bundle.verify_helpers(path)
            with self.assertRaises(KeyError):
                bundle.verify_helpers(path, "plugins/bin/")
            with self.assertRaises(ValueError):
                bundle.cli_files(Path(tmp))
            with self.assertRaises(ValueError):
                bundle.stage(Path(tmp), "bogus")

    def test_network_filter(self):
        self.assertFalse(list(external('sa_family=AF_INET, sin_addr=inet_addr("127.0.0.1")')))
        for line in ('sa_family=AF_INET, sin_addr=inet_addr("192.0.2.1")',
                     'sa_family=AF_INET6, inet_pton(AF_INET6, "2001:db8::1", ...)',
                     'sa_family=AF_INET, ...'):
            self.assertEqual(list(external(line)), [line])

    def test_package_and_verify(self):
        with tempfile.TemporaryDirectory() as tmp:
            out = Path(tmp)
            binary = out / "fixture"
            binary.write_bytes(b"fixture")
            args = ["--out", tmp, "--source-date-epoch", str(EPOCH)]
            bundle.main([*args, "--binary", str(binary)])
            bundle.main([*args, "--check"])
            for path in out.glob("*.zip"):
                with zipfile.ZipFile(path) as archive:
                    self.assertFalse(any(name.startswith("tests/") for name in archive.namelist()))


def extract(archive, dest):
    with zipfile.ZipFile(archive) as z:
        z.extractall(dest)
        for info in z.infolist():
            if Path(info.filename).name == "hyperroute":
                (dest / info.filename).chmod((info.external_attr >> 16) & 0o777)


class Room:
    """No host checkout, home, environment or external interfaces in the namespace."""
    def __init__(self, root):
        self.root = root
        self.steps = []

    def run(self, args, code=0):
        args = list(map(str, args))
        cmd = ["bwrap", "--unshare-net", "--unshare-pid", "--die-with-parent",
               "--ro-bind", "/usr", "/usr", "--ro-bind", "/etc", "/etc",
               "--dev", "/dev", "--proc", "/proc", "--tmpfs", "/tmp",
               "--bind", str(self.root), "/work", "--chdir", "/work"]
        for name in ("bin", "lib", "lib64"):
            cmd.extend(["--symlink", "usr/" + name, "/" + name])
        cmd += ["--", "strace", "-f", "-qq", "-s", "256", "-e", "trace=network",
                "-o", "network.trace", *args]
        env = dict(HOME="/tmp", PATH="/work:" + os.defpath, LANG="C.UTF-8",
                   KR_ROUTER="/work/hyperroute", KR_REQUIRE_LIVE="1")
        done = subprocess.run(cmd, cwd=self.root, env=env, capture_output=True, text=True, timeout=600)
        trace = (self.root / "network.trace").read_text(errors="replace")
        outside = list(external(trace))
        if outside or done.returncode != code:
            raise AssertionError((args, done.returncode, done.stdout, done.stderr, outside[:5]))
        self.steps.append(dict(argv=args, exit=code, stdout=done.stdout, stderr=done.stderr,
                               network_lines=len(trace.splitlines()), external=len(outside)))
        return done

    def read(self, name):
        return json.loads((self.root / name).read_bytes())


def commands(section):
    for block in re.findall(r"```bash\n(.*?)```", section, re.S):
        for line in block.replace("\\\n", " ").splitlines():
            if line.strip():
                yield shlex.split(line)


def record(name, result):
    if folder := os.environ.get("KR_UX_RECORD"):
        Path(folder, name + ".json").write_text(json.dumps(result, indent=2) + "\n")


@unittest.skipUnless(os.getenv("KR_RELEASE_UX") == "1", "opt in to the Linux release run")
class Extracted(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        tmp = tempfile.TemporaryDirectory()
        cls.addClassCleanup(tmp.cleanup)
        cls.tmp = Path(tmp.name)
        binary = Path(os.environ["KR_ROUTER"]).resolve()
        cls.archives = bundle.stage(cls.tmp / "A", PLATFORM, binary, EPOCH, run=True)
        other = cls.tmp / "B/deeper"
        other.mkdir(parents=True)
        copied = other / "hyperroute"
        shutil.copy2(binary, copied)
        second = bundle.stage(other, PLATFORM, copied, EPOCH, run=True)
        hashes = {a.name: [digest(a), digest(b)] for a, b in zip(cls.archives, second)}
        if not all(a == b for a, b in hashes.values()):
            raise AssertionError(hashes)
        record("packages", dict(sha256=hashes, binary=digest(binary), epoch=EPOCH))

    def test_prompts(self):
        with ThreadPoolExecutor(max_workers=2) as pool:
            jobs = [pool.submit(self.check_prompt, archive, subdir)
                    for archive, subdir in zip(self.archives, (".", "plugins/bin"))]
            for job in jobs:
                job.result()

    def check_prompt(self, archive, subdir):
        dest = self.tmp / archive.stem
        extract(archive, dest)
        room = Room(dest / subdir)
        room.run(["hyperroute", "--version"])
        helper = room.root / "tools/prompt_to_pcb.py"
        hidden = helper.rename(helper.with_suffix(".disabled"))
        try:
            missing = room.run(["hyperroute", "--prompt", "test"], 1)
            self.assertIn("install tools/prompt_to_pcb.py", missing.stderr)
        finally:
            hidden.rename(helper)
        tests = room.root / "tests/python"
        tests.mkdir(parents=True)
        for name in ("test_prompt_end_to_end.py", "test_prompt_to_pcb.py"):
            shutil.copyfile(ROOT / "tests/python" / name, tests / name)
        done = room.run(["python3", "-I", "-m", "unittest", "discover",
                         "-v", "-s", "tests/python"])
        self.assertIn("Ran 29 tests", done.stderr)
        self.assertEqual(done.stderr.strip().splitlines()[-1], "OK")
        record("prompt-" + archive.stem, room.steps)

    def test_tutorial(self):
        dest = self.tmp / "first-run"
        extract(self.archives[0], dest)
        room = Room(dest)
        docs = (dest / "docs/TUTORIAL.md").read_text()
        intro, *sections = docs.split("## Example ")
        self.assertEqual(len(sections), 3)
        for cmd in commands(intro):
            result = room.run(cmd)
            self.assertIn("ok" if cmd[0] == "hyperroute" else "10.0.9", result.stdout)
        summary = {}
        for i, section in enumerate(sections, 1):
            project = next((dest / "examples/tutorial").glob(f"0{i}_*"))
            before = {p: digest(p) for p in project.iterdir()}
            name = project.name[3:]
            pcb = next(project.glob("*.kicad_pcb")).relative_to(dest)
            out = Path("out") / project.name
            routed = out / f"{name}.routed.kicad_pcb"
            steps = list(commands(section))
            drc = next(a for a in steps if a[0] == "kicad-cli")
            room.run([*drc[:-2], "baseline.json", pcb])
            for cmd in steps:
                if "--reroute-box" in cmd:
                    # The prose asks for a tracks-preserving export but omits the command.
                    room.run(next(a for a in steps if "import" in a))
                    room.run(["python3", "-c", "from tools.kicad_roundtrip import export_for_routing; "
                              f"export_for_routing('{routed}', '{out}/routed_inc.dsn')"])
                if cmd == drc and i > 1:
                    room.run(["python3", "tools/visual_report.py", "--pcb", routed,
                              "--before", pcb, "--out", out / "review.html"])
                result = room.run(cmd, 2 if "--explain-unrouted" in cmd else 0)
                if "--preflight" in cmd:
                    preflight = json.loads(result.stdout)
                    self.assertEqual(preflight["faults"], [])
                    if i == 2:
                        coverage = preflight["rule_coverage"]
                        bus = next(c for c in coverage["net_classes"] if c["name"] == "Bus")
                        self.assertEqual(sorted(bus["matched_nets"]), [f"D{n}" for n in range(8)])
                        self.assertEqual([r["matched_nets"] for r in coverage["dru_selectors"]],
                                         [["CLK"], ["CLK"]])
                if "--explain-unrouted" in cmd:
                    self.assertIn(section.split("```text\n")[1].split("```")[0].strip(), result.stderr)
                if "--only-nets" in cmd:
                    led = room.read(out / "led_drv.json")
                    self.assertEqual([led[k] for k in ("nets_to_route", "nets_complete", "nets_not_selected")],
                                     [1, 1, 3])
                if "--reroute-box" in cmd:
                    box = room.read(out / "two_layer_bus_box.json")
                    self.assertEqual(box["connections"], box["connections_routed"])
            self.assertIn("<svg", (dest / out / "review.html").read_text())
            for rules in (p for p in before if p.suffix in {".kicad_pro", ".kicad_dru"}):
                self.assertEqual(digest(rules), digest((dest / routed).with_suffix(rules.suffix)))
            report = room.read(out / f"{name}.route.json")
            sha = digest(dest / out / f"{name}.ses")
            self.assertIn(sha, next(line for line in intro.splitlines() if project.name in line))
            counts = [report["connections_routed"], report["connections"]]
            self.assertEqual(counts, [[7, 7], [10, 10], [8, 9]][i - 1])
            check = self.compare(room, drc[-2], int(i == 3))
            summary[name] = dict(routed_total=counts, sha256=sha, drc=check)
            if i == 3:
                summary["fine_pitch_variant"] = self.fine_pitch(room, pcb, steps, drc)
            shutil.rmtree(dest / out)
            summary[name]["output_discarded"] = not (dest / out).exists()
            self.assertEqual(before, {p: digest(p) for p in before})
        record("tutorial", dict(summary=summary, steps=room.steps))

    def compare(self, room, path, opens):
        baseline, after = room.read("baseline.json"), room.read(path)

        def signatures(data):
            return {"signatures": [violation_signature(v) for v in data["violations"]]}

        delta = new_violations(signatures(after), signatures(baseline))
        self.assertEqual(delta, [])
        self.assertEqual(len(after["unconnected_items"]), opens)
        if opens:
            self.assertIn("B2", str(after["unconnected_items"]))
        return dict(before=len(baseline["violations"]), after=len(after["violations"]),
                    new=delta, unconnected=opens)

    def fine_pitch(self, room, pcb, steps, drc):
        """Separate experiment suggested by Example 3, never replace the shipped evidence."""
        variant = Path("fine")
        shutil.copytree(room.root / pcb.parent, room.root / variant)
        project = room.root / variant / pcb.with_suffix(".kicad_pro").name
        data = json.loads(project.read_bytes())
        data["board"]["design_settings"]["rules"].update(min_clearance=0.1, min_track_width=0.1)
        data["net_settings"]["classes"][0].update(clearance=0.1, track_width=0.1)
        project.write_text(json.dumps(data))
        dsn = project.with_suffix(".dsn")
        dsn.write_text(dsn.read_text().replace("width 250)", "width 100)").replace("clearance 250)", "clearance 100)"))
        room.run([*drc[:-2], "baseline.json", variant / pcb.name])
        for cmd in steps:
            if "--output" in cmd or "import" in cmd:
                args = [a.replace(str(pcb.parent), "fine").replace("out/" + pcb.parent.name, "fine") for a in cmd]
                if "--min-clearance-um" in args:
                    args[args.index("--min-clearance-um") + 1] = "100"
                room.run(args)
        report = room.read("fine/array_escape.route.json")
        self.assertEqual(report["connections_routed"], 9)
        return dict(routed_total=[report["connections_routed"], report["connections"]],
                    drc=self.compare(room, "fine/array_escape.drc.json", 0))


if __name__ == "__main__":
    unittest.main()
