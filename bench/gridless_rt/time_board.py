"""Run cold, whole-board CPU/RT pairs and compare the session bytes."""
import argparse
import hashlib
import json
import os
from pathlib import Path
import re
import sys
import subprocess
import time

sys.path.insert(0, str(Path(__file__).resolve().parents[2] / "tools"))
from ab_bench import project_rules, run_once
from kicad_roundtrip import windows_job_process


def digest(path):
    return hashlib.sha256(path.read_bytes()).hexdigest()


def backend_counters(tail):
    counters = {}
    match = re.search(r"persistent_rt builds=(\d+) batches=(\d+) probes=(\d+) free_edges=(\d+)", tail)
    if match:
        counters.update(zip(("builds", "batches", "probes", "free_edges"), map(int, match.groups())))
    worker = re.search(r"rt_async queued=(\d+) dropped=(\d+) late=(\d+) conflicts=(\d+) failed=(\d+)", tail)
    if worker:
        counters.update(zip(("queued", "dropped", "late", "conflicts", "failed"), map(int, worker.groups())))
    return counters


def check_backend(mode, counters, folder):
    # The RT path emits its summary even for an empty scene (builds=0).
    # A worker can also receive no work. Test for the summaries, not nonzero work.
    if (mode != "cpu") != ("builds" in counters):
        raise RuntimeError(f"unexpected RT activity in {folder}")
    if (mode == "async") != ("queued" in counters):
        raise RuntimeError(f"invalid async worker counters in {folder}")
    if counters.get("failed") or counters.get("conflicts"):
        raise RuntimeError(f"async worker error in {folder}")


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    for key in ("exe", "shader", "dsn", "out"):
        parser.add_argument("--" + key, required=True, type=Path)
    parser.add_argument("--include-async", action="store_true", help="run all three modes in a balanced order")
    parser.add_argument("--exclusive", action="store_true", help="retry if any other HyperRoute process is observed")
    parser.add_argument("--reverse-order", action="store_true", help="reverse backend order within each round")
    parser.add_argument("--input-manifest", type=Path, help="use the saved DSN hash and project rules for this board")
    parser.add_argument("--resume", action="store_true", help="continue from a verified prefix of completed measurements")
    args = parser.parse_args()
    if args.exclusive:
        from router_guard import await_quiet, observe
    args.out.mkdir(exist_ok=True, parents=True)
    if args.input_manifest:
        board = json.loads(args.input_manifest.read_text())["boards"][args.dsn.stem]
        if digest(args.dsn) != board["dsn_sha256"]:
            raise ValueError(f"DSN hash differs from the manifest for {args.dsn.stem}")
        rules = board["project_rules"]
    else:
        rules = project_rules(str(args.dsn))
    flags = ["--threads", "32", "--large-pages"]
    data = {"dsn_sha256": digest(args.dsn), "exe_sha256": digest(args.exe),
            "shader_sha256": digest(args.shader), "flags": rules + flags, "runs": []}
    if args.input_manifest:
        data["manifest_sha256"] = digest(args.input_manifest)
    reference = None
    rounds = [("rt", "cpu"), ("cpu", "rt"), ("rt", "cpu")]
    if args.include_async:
        rounds = [("cpu", "async", "rt"), ("async", "rt", "cpu"), ("rt", "cpu", "async")]
    if args.reverse_order:
        rounds = [tuple(reversed(modes)) for modes in rounds]
    completed = set()
    saved = args.out / "results.json"
    if args.resume and saved.exists():
        previous = json.loads(saved.read_text())
        if previous.get("manifest_sha256") != data.get("manifest_sha256") or any(
                previous.get(k) != v for k, v in data.items() if k != "runs"):
            raise ValueError("resume inputs or flags differ")
        expected = [(i + 1, mode) for i, modes in enumerate(rounds) for mode in modes]
        rows = previous["runs"]
        if [(row["round"], row["variant"]) for row in rows] != expected[:len(rows)]:
            raise ValueError("resume round order differs")
        for row in rows:
            key = row["round"], row["variant"]
            old_session = args.out / f"r{key[0]}_{key[1]}" / args.dsn.with_suffix(".ses").name
            session = old_session.read_bytes()
            if hashlib.sha256(session).hexdigest() != row["raw_sha256"]:
                raise ValueError(f"resume session changed: {old_session}")
            completed.add(key)
            if reference is None:
                reference = session
            elif reference != session:
                raise RuntimeError(f"session bytes differ in {old_session.parent}")
            check_backend(key[1], row, old_session.parent)
        data["runs"] = rows
    for idx, modes in enumerate(rounds):
        for mode in modes:
            if (idx+1, mode) in completed:
                continue
            counters = {}
            def timed(cmd, timeout):
                folder = args.out / f"r{idx+1}_{mode}"
                attempts = []
                while True:
                    quiet_s = 0
                    if args.exclusive:
                        quiet_s = await_quiet(1 if args.input_manifest and not attempts else 10)
                    with (folder / "stderr.log").open("wb") as log:
                        start = time.perf_counter()
                        with windows_job_process(cmd, stdout=subprocess.DEVNULL, stderr=log) as (child, stop):
                            if args.exclusive:
                                audit = observe(child, stop, timeout, start)
                            try:
                                rc = child.wait(timeout)
                            except subprocess.TimeoutExpired:
                                stop()
                                raise
                        wall = time.perf_counter() - start
                    if not args.exclusive:
                        break
                    audit.update(wait_s=quiet_s, wall_s=round(wall, 4))
                    attempts.append(audit)
                    with (folder / "process-audit.jsonl").open("a") as journal:
                        journal.write(json.dumps(audit) + "\n")
                    if audit["accepted"]:
                        counters["process_audit"] = attempts
                        break
                    print("Retrying", folder.name, audit, flush=True)
                cpu = None
                tail = (folder / "stderr.log").read_text(encoding="utf-8", errors="replace")
                counters.update(backend_counters(tail))
                return rc, wall, cpu, tail
            os.environ.pop("HYPERROUTE_RT_SHADER", None)
            os.environ.pop("HYPERROUTE_RT_ASYNC", None)
            if mode == "async":
                os.environ["HYPERROUTE_RT_ASYNC"] = "1"
            if mode in ("async", "rt"):
                os.environ["HYPERROUTE_RT_SHADER"] = str(args.shader.resolve())
            row = run_once(mode, str(args.exe), flags, args.dsn.stem, str(args.dsn),
                           rules, str(args.out), idx, timeout=3600, runner=timed)
            if "error" in row:
                raise RuntimeError(row["error"])
            folder = args.out / f"r{idx+1}_{mode}"
            check_backend(mode, counters, folder)
            session = (folder / args.dsn.with_suffix(".ses").name).read_bytes()
            if reference is None:
                reference = session
            row["identical_to_first"] = reference == session
            if not row["identical_to_first"]:
                raise RuntimeError(f"session bytes differ in {folder}")
            report = json.loads((folder / args.dsn.with_suffix(".json").name).read_text())
            for key in ("work", "phases"):
                row.pop(key, None)
            row.update(counters)
            row["raw_sha256"] = hashlib.sha256(session).hexdigest()
            row["ses_bytes"] = len(session)
            row["edge_misses"] = report["work"].get("edge_cache_misses")
            row["large_pages"] = report["large_pages"]
            data["runs"].append(row)
            (args.out / "results.json").write_text(json.dumps(data, indent=2) + "\n")
            print(idx + 1, mode, row["wall_s"], row["raw_sha256"], counters, flush=True)


if __name__ == "__main__":
    main()
