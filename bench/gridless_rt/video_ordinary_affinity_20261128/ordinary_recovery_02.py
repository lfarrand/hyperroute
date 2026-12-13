"""Run the saved ordinary-page video protocol (recovery-02). Preserves recovery-01 intact."""
import ctypes
import hashlib
import json
import os
import platform
import re
import statistics
import sys
import traceback
from contextlib import contextmanager
from datetime import datetime, timezone
from pathlib import Path
from ctypes import wintypes

here = Path(__file__).resolve().parent
worktree = here.parents[2]
os.chdir(worktree)
if str(here) not in sys.path:
    sys.path.insert(0, str(here))
import measure

protocol = measure.protocol
raw = Path(protocol["raw_directory"]) / "recovery-02"
raw.mkdir(exist_ok=False)
sequence = 0

PROVENANCE_NOTE = (
    "Single allowed ordinary-page recalibration + confirmation following lossless ETW/PMC diagnostics "
    "(ordinary-negotiation-etw-retry-2, ordinary-free-vs-cpu20-etw-20261128, "
    "ordinary-cpu20-vs-cpu4-etw-20261128). Note: the earlier recovery-01 ~239 s slowdown "
    "was not reproduced during tracing."
)


def save(path, data):
    with path.open("x", encoding="utf-8") as out:
        json.dump(data, out, indent=2)
        out.write("\n")
        out.flush()
        os.fsync(out.fileno())


def event(stage, **fields):
    global sequence
    sequence += 1
    payload = dict(utc=datetime.now(timezone.utc).isoformat(), stage=stage, **fields)
    save(raw / f"event-{sequence:03}.json", payload)
    summary_bits = [f"{k}={v}" for k, v in fields.items() if k in ("label", "attempt", "wall", "main_cpu", "median_absolute_percent", "status", "reason", "wins", "median_saving_percent", "adoption_gate_pass")]
    print(f"[{payload['utc']}] #{sequence:03} {stage} " + " ".join(summary_bits), flush=True)


def sha(path):
    return hashlib.sha256(Path(path).read_bytes()).hexdigest()


def preflight():
    hashes = {key: sha(path) for key, path in protocol["input_paths"].items()}
    if hashes != protocol["input_sha256"] or os.cpu_count() != 32 or not __debug__:
        raise RuntimeError("Input hash, host CPU count or Python assertion mismatch")
    return hashes


@contextmanager
def slot(label):
    create = measure.fn("CreateMutexW", wintypes.HANDLE, wintypes.LPVOID, wintypes.BOOL, wintypes.LPCWSTR)
    wait = measure.fn("WaitForSingleObject", wintypes.DWORD, wintypes.HANDLE, wintypes.DWORD)
    release = measure.fn("ReleaseMutex", wintypes.BOOL, wintypes.HANDLE)
    handle = measure.checked(create(None, False, protocol["exclusive_slot"]))
    try:
        rc = wait(handle, 0xFFFFFFFF)
        if rc not in (0, 0x80):
            raise ctypes.WinError(ctypes.get_last_error())
        try:
            event("locked", label=label, abandoned=rc == 0x80, hashes=preflight())
            yield
        finally:
            measure.checked(release(handle))
    finally:
        measure.close(handle)


def validated(dest, policy):
    row = measure.run(dest, policy)
    report = json.loads((dest / "video.json").read_bytes())
    pages = report["large_pages"]
    if pages["requested"] is not False or pages["large_bytes"] != 0 or any(a["large_bytes"] != 0 for a in pages["arrays"]):
        raise RuntimeError(f"Ordinary-page mismatch: {dest}")
    log = (dest / "stderr.log").read_text(errors="replace")
    counters = [dict((k, int(v)) for k, v in re.findall(r"(\w+)=(\d+)", line)) for line in log.splitlines() if "rt_async queued=" in line]
    if not counters or sum(x["queued"] for x in counters) <= 0 or any(x["conflicts"] or x["failed"] for x in counters):
        raise RuntimeError("Async work mismatch")
    row.update(
        large_pages=pages,
        async_counters=counters,
        negotiation_s={p["phase"]: p["seconds"] for p in report["phases"] if p["phase"].startswith("negotiate ")},
    )
    save(dest / "validated.json", row)
    if row["max_tick_gap_s"] > 1:
        raise measure.Interruption(f"Monitor gap {row['max_tick_gap_s']:.6f}s in {dest}")
    return row


def unit(label, order, first=False):
    for attempt in range(1, 4):
        parent = raw / f"{label}-try{attempt}"
        parent.mkdir()
        with slot(label):
            rows = []
            try:
                for index, policy in enumerate(order, 1):
                    quiet = measure.await_quiet(60 if first else 10)
                    dest = parent / f"{index}-{policy}"
                    event("begin", label=label, attempt=attempt, dest=str(dest), quiet_s=quiet)
                    row = validated(dest, policy)
                    rows.append(row)
                    event("validated", label=label, attempt=attempt, dest=str(dest), wall=round(row["wall"], 3), main_cpu=round(row["main_cpu"], 3))
                save(parent / "accepted.json", rows)
                return rows
            except measure.Interruption as error:
                event("invalid_attempt", label=label, attempt=attempt, reason=str(error))
                if attempt == 3:
                    raise


def change(first, second):
    return 100 * (first["wall"] - second["wall"]) / first["wall"]


def experiment():
    event(
        "launch",
        pid=os.getpid(),
        host=platform.node(),
        system=platform.platform(),
        protocol_sha256=sha(here / "protocol.json"),
        helper_sha256=sha(here / "measure.py"),
        driver_sha256=sha(__file__),
        raw=str(raw),
        note=PROVENANCE_NOTE,
    )
    warm = unit("warmup", ["free"], True)[0]
    calibration = []
    for i, order in enumerate(protocol["normal_calibration"]["orders"], 1):
        a, b = unit(f"cal-{i}", order)
        calibration.append(dict(pair=i, wall_s=[a["wall"], b["wall"]], signed_percent=change(a, b), absolute_percent=abs(change(a, b))))
    noise = statistics.median(x["absolute_percent"] for x in calibration)
    result = dict(
        raw=str(raw),
        note=PROVENANCE_NOTE,
        warmup_wall_s=warm["wall"],
        calibration=calibration,
        median_absolute_percent=noise,
        threshold_percent=3,
    )
    event("calibration_complete", **result)
    if noise >= 3:
        a, b = unit("diagnostic", ["free", "free"])
        result.update(
            status="calibration failed",
            diagnostic_wall_s=[a["wall"], b["wall"]],
            diagnostic_signed_percent=change(a, b),
            diagnostic_main_cpu_s=[a["main_cpu"], b["main_cpu"]],
            diagnostic_phases=[a["negotiation_s"], b["negotiation_s"]],
            confirmation_pairs=0,
        )
    else:
        wins = 0
        pairs = []
        session_medians = []
        by_order = {}
        for number, orders in enumerate(protocol["confirmation"]["scheduled_orders"], 1):
            for index, policy in enumerate(protocol["confirmation"]["warmup_orders"][number - 1], 1):
                unit(f"s{number}-warm{index}", [policy])
            values = []
            for index, order in enumerate(orders, 1):
                rows = unit(f"s{number}-pair{index}", order)
                modes = {r["policy"]: r for r in rows}
                delta = change(modes["free"], modes["CPU20"])
                values.append(delta)
                by_order.setdefault("/".join(order), []).append(delta)
                wins += int(delta > 0)
                pairs.append(dict(session=number, pair=index, order=order, walls=[r["wall"] for r in rows], saving_percent=delta))
            session_medians.append(statistics.median(values))
        deltas = [x["saving_percent"] for x in pairs]
        median = statistics.median(deltas)
        result.update(
            status="confirmation completed",
            confirmation_pairs=len(pairs),
            pairs=pairs,
            wins=wins,
            median_saving_percent=median,
            range_percent=[min(deltas), max(deltas)],
            order_medians={k: statistics.median(v) for k, v in by_order.items()},
            session_medians=session_medians,
            adoption_gate_pass=median >= 3 and wins >= 10 and min(session_medians) > 0,
        )
    save(raw / "result.json", result)
    save(here / "recovery-02-result.json", result)
    event("finished", status=result["status"], wins=result.get("wins"), median_saving_percent=result.get("median_saving_percent"), adoption_gate_pass=result.get("adoption_gate_pass"))


if __name__ == "__main__":
    try:
        experiment()
    except BaseException:
        event("halted", error=traceback.format_exc())
        raise
