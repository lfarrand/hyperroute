"""Screen CPU cost per A* expansion with no cross-runner timing comparison."""
from collections import defaultdict
import gzip
import hashlib
import json
import os
from pathlib import Path
import resource
import shutil
import subprocess
import time

ROOT = Path.cwd()
WORK = ROOT / "screen-work"
DATA = Path(__file__).resolve().parent
EVIDENCE = ROOT / "evidence"
EVIDENCE.mkdir()
WORK.mkdir()
SOURCES = {
    "A": "fbb4031b7b74a57af3d8ea6e177da7beec8c9760",
    "B": "cbe3a5613b9e9f069634e9c2c6c8a456ddc10a57",
    "C": "db0662f300d13d776d374dc013be295060df4011",
}
NEWER = {"#106": "5b5fce3", "#90": "d9a879a", "#114": "fbb4031"}
INPUTS = {}
for name in ("interf_u", "pic_programmer"):
    path = WORK / (name + ".dsn")
    path.write_bytes(gzip.decompress((DATA / (name + ".dsn.gz")).read_bytes()))
    INPUTS[name] = path


def sha(path):
    return hashlib.sha256(path.read_bytes()).hexdigest()


def command(args, limit, cwd=ROOT, log=None, ok=(0,)):
    result = subprocess.run(args, cwd=cwd, timeout=limit, stdout=log, stderr=(
        subprocess.STDOUT if log else None))
    if result.returncode not in ok:
        raise subprocess.CalledProcessError(result.returncode, args)
    return result


def output(args, cwd=ROOT):
    return subprocess.check_output(args, cwd=cwd, timeout=30, text=True).strip()


def checkout(label, revision):
    src = WORK / ("source-" + label)
    command(["git", "worktree", "add", "--detach", str(src), revision], 120)
    if output(["git", "rev-parse", "HEAD"], cwd=src) != revision:
        raise RuntimeError(f"Unexpected HEAD for {label}")
    return src


def build(label, src, config):
    target = WORK / f"{label}-{config}"
    flags = ["-DKR_WERROR=ON"] if config == "Release" else ["-DKR_COVERAGE=ON"]
    command(["cmake", "-S", str(src), "-B", str(target), "-DCMAKE_BUILD_TYPE=" + config,
             "-DCMAKE_EXPORT_COMPILE_COMMANDS=ON", *flags], 400)
    command(["cmake", "--build", str(target), "--target", "hyperroute",
             "--config", config, "--parallel", "4"], 950)
    db = json.loads((target / "compile_commands.json").read_text())
    search = next(row["command"] for row in db if row["file"].endswith("/router_search.cpp"))
    if config == "Release" and ("-DNDEBUG" not in search or "-O3" not in search):
        raise RuntimeError(f"{label} missing Release compiler flags")
    if config == "Debug" and ("--coverage" not in search or "-g" not in search):
        raise RuntimeError(f"{label} missing Debug coverage flags")
    (EVIDENCE / f"flags-{label}-{config}.txt").write_text(search + "\n")
    return target / "hyperroute"


def args(binary, name, folder):
    return [str(binary), "--input", str(INPUTS[name]), "--output", str(folder / (name + ".ses")),
            "--report", str(folder / "router.json"), "--threads", "2", "--large-pages"]


rows = []


def measure(label, binary, config, name, round_no, slot, phase):
    folder = EVIDENCE / f"{phase}-{config}-{name}-{round_no}-{label}"
    folder.mkdir()
    with (folder / "router.log").open("w") as log:
        old = resource.getrusage(resource.RUSAGE_CHILDREN)
        start = time.perf_counter()
        command(args(binary, name, folder), 800, log=log, ok=(0, 2))
        wall = time.perf_counter() - start
        new = resource.getrusage(resource.RUSAGE_CHILDREN)
    report = json.loads((folder / "router.json").read_text())
    if report.get("stopped_early") or report["expansions"] <= 0:
        raise RuntimeError(f"Incomplete measure: {folder.name}")
    user = new.ru_utime - old.ru_utime
    system = new.ru_stime - old.ru_stime
    row = dict(phase=phase, config=config, board=name, round=round_no, slot=slot, arm=label,
               expansions=report["expansions"], routed=report["connections_routed"],
               total=report["connections"], user_seconds=user, system_seconds=system,
               cpu_seconds=user + system, wall_seconds=wall, input_sha256=sha(INPUTS[name]),
               ses_sha256=sha(folder / (name + ".ses")), binary_sha256=sha(binary))
    rows.append(row)
    (EVIDENCE / "measurements.json").write_text(json.dumps(rows, indent=2) + "\n")
    print(json.dumps(row), flush=True)


def rotate(labels, binaries, config, boards, phase):
    for round_no in range(1, 4):
        offset = round_no - 1
        for board in boards:
            for slot, label in enumerate(labels[offset:] + labels[:offset], 1):
                measure(label, binaries[label, config], config, board, round_no, slot, phase)


receipt = dict(sources=SOURCES, merge_base=output(["git", "merge-base", SOURCES["A"], SOURCES["B"]]),
               main_only=output(["git", "log", "--reverse", "--format=%H",
                                 "5ea5196.." + SOURCES["A"]]).splitlines(),
               system=output(["uname", "-a"]), compiler=output(["c++", "--version"]).splitlines()[0],
               available_cpus=sorted(os.sched_getaffinity(0)),
               input_sha256={n: sha(p) for n, p in INPUTS.items()})
(EVIDENCE / "receipt.json").write_text(json.dumps(receipt, indent=2) + "\n")

sources = {label: checkout(label, rev) for label, rev in SOURCES.items()}
binaries = {}
for config in ("Release", "Debug"):
    for label, source in sources.items():
        binaries[label, config] = build(label, source, config)
rotate(["A", "B", "C"], binaries, "Release", list(INPUTS), "screen")
rotate(["A", "B", "C"], binaries, "Debug", ["pic_programmer"], "screen")


def unit(row):
    return row["cpu_seconds"] / row["expansions"]


def groups(phase):
    result = defaultdict(dict)
    for row in rows:
        if row["phase"] == phase:
            result[row["config"], row["board"], row["round"]][row["arm"]] = row
    return result


screen = groups("screen")
matching = {}
ratios = {}
for key, group in screen.items():
    matching[key] = len({(r["ses_sha256"], r["expansions"], r["routed"], r["total"])
                         for r in group.values()}) == 1
    ratios[key] = {"C/A": unit(group["C"]) / unit(group["A"]),
                   "C/B": unit(group["C"]) / unit(group["B"])}
release = [key for key in screen if key[0] == "Release"]
slow_boards = [board for board in INPUTS
               if all(matching[key] and ratios[key]["C/A"] >= 1.15 for key in release if key[1] == board)]
if len(slow_boards) >= 2:
    verdict = "slower"
elif all(matching[key] and ratios[key]["C/A"] <= 1.05 for key in release):
    verdict = "not slower"
else:
    verdict = "not settled"
(EVIDENCE / "verdict.json").write_text(json.dumps(
    dict(verdict=verdict, ratios={"/".join(map(str, k)): v for k, v in ratios.items()},
         all_sessions_and_work_match=all(matching.values())), indent=2) + "\n")

isolation = {}
profile_notes = {}
if verdict == "slower":
    for label, revision in NEWER.items():
        short = label[1:]
        source = checkout(short, SOURCES["B"])
        try:
            with (EVIDENCE / f"isolate-{short}.log").open("w") as log:
                command(["git", "cherry-pick", "--no-commit", revision], 90, cwd=source, log=log)
            isolation[short] = {"applied": revision, "tree": output(["git", "write-tree"], cwd=source)}
            binaries[short, "Release"] = build(short, source, "Release")
        except (subprocess.CalledProcessError, subprocess.TimeoutExpired) as err:
            isolation[short] = {"applied": revision, "unavailable": str(err)}
    available = [label[1:] for label in NEWER if (label[1:], "Release") in binaries]
    rotate(["B", *available, "C"], binaries, "Release", slow_boards, "isolation")
    applicable = groups("isolation")
    reproducing = []
    for label in available:
        ratios_to_old = [unit(group[label]) / unit(group["B"]) for group in applicable.values()]
        isolation[label]["cpu_per_expansion_vs_old"] = ratios_to_old
        if all(r >= 1.15 for r in ratios_to_old):
            reproducing.append(label)
    if reproducing and shutil.which("perf"):
        for label in ["B", "C", *reproducing]:
            folder = EVIDENCE / ("profile-" + label)
            folder.mkdir()
            data = folder / "perf.data"
            with (folder / "perf.log").open("w") as log:
                try:
                    command(["perf", "record", "-F", "199", "--call-graph", "dwarf", "-o", str(data),
                             "--", *args(binaries[label, "Release"], slow_boards[0], folder)],
                            850, log=log, ok=(0, 2))
                    command(["perf", "report", "--stdio", "-i", str(data),
                             "--percent-limit", "1", "--no-children"], 90, log=log)
                    profile_notes[label] = "Available in perf.log"
                except (subprocess.CalledProcessError, subprocess.TimeoutExpired) as err:
                    profile_notes[label] = str(err)
    elif reproducing:
        profile_notes["unavailable"] = "perf is not installed"
    (EVIDENCE / "isolation.json").write_text(json.dumps(dict(arms=isolation, profiles=profile_notes),
                                                       indent=2) + "\n")

lines = ["# One-runner cost-per-expansion screen", "",
         f"Release verdict against main: **{verdict}**.",
         "CPU seconds are user plus system. All timings are a hosted screen only.", "",
         "| Build | Board | Round | Slot | Arm | Expansions | User s | System s | CPU s | Wall s | CPU ns/exp | SES vs first arm |",
         "| --- | --- | ---: | ---: | --- | ---: | ---: | ---: | ---: | ---: | ---: | --- |"]
for row in rows:
    key = row["config"], row["board"], row["round"]
    first = groups(row["phase"])[key]["A" if row["phase"] == "screen" else "B"]
    same = row["ses_sha256"] == first["ses_sha256"]
    lines.append(f"| {row['config']} | {row['board']} | {row['round']} | {row['slot']} | {row['arm']} | "
                 f"{row['expansions']:,} | {row['user_seconds']:.3f} | {row['system_seconds']:.3f} | "
                 f"{row['cpu_seconds']:.3f} | {row['wall_seconds']:.3f} | {unit(row)*1e9:.3f} | {same} |")
lines.extend(["", "| Build | Board | Round | Merge / main CPU per expansion | Merge / earlier #100 |",
              "| --- | --- | ---: | ---: | ---: |"])
for (config, board, round_no), ratio in ratios.items():
    lines.append(f"| {config} | {board} | {round_no} | {ratio['C/A']:.4f} | {ratio['C/B']:.4f} |")
if isolation:
    lines.extend(["", "Isolation receipt: isolation.json. Profiling logs, where collected, are included."])
report = "\n".join(lines) + "\n"
(EVIDENCE / "report.md").write_text(report)
with open(os.environ["GITHUB_STEP_SUMMARY"], "a") as summary:
    summary.write(report)
