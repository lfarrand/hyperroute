"""Read Windows counters during the diagnostic pair only. This starts no router."""
import csv
import ctypes as ct
import json
import subprocess
import time
from datetime import datetime, timezone
from pathlib import Path

HERE = Path(__file__).resolve().parent
RAW = Path(json.loads((HERE / "protocol.json").read_text())["raw_directory"]) / "recovery-01"
FREQUENCY = r"\Processor Information(*)\% Processor Performance"
BUSY = r"\Processor Information(*)\% Processor Time"
STATE = r"\Thread(hyperroute/*)\Thread State"
THREAD_ID = r"\Thread(hyperroute/*)\ID Thread"

def latest():
    events = sorted(RAW.glob("event-*.json"))
    try:
        return json.loads(events[-1].read_text())
    except (ValueError, IndexError, OSError):
        return {}

def monitor(dest):
    log = dest / "diagnostic-counter-status.json"
    if log.exists():
        return
    data = dest / "diagnostic-counters.csv"
    messages = dest / "diagnostic-counter-output.log"
    start = datetime.now(timezone.utc).isoformat()
    # Wait for the router to create workers so typeperf can resolve thread instances.
    time.sleep(3)
    with messages.open("xb") as out:
        child = subprocess.Popen(["typeperf", FREQUENCY, BUSY, STATE, THREAD_ID,
                                  "-si","1","-f","CSV","-o",str(data)],
                                 stdout=out, stderr=subprocess.STDOUT,
                                 creationflags=subprocess.CREATE_NO_WINDOW)
        try:
            while child.poll() is None:
                if (dest / "measurement.json").exists() or latest().get("stage") in ("invalid_attempt", "halted", "finished"):
                    break
                time.sleep(1)
        finally:
            if child.poll() is None:
                child.terminate()
            child.wait()
    info = dict(start_utc=start, end_utc=datetime.now(timezone.utc).isoformat(),
                bytes=data.stat().st_size if data.exists() else 0, exit_code=child.returncode,
                counters=[FREQUENCY,BUSY,STATE,THREAD_ID], data=str(data), messages=str(messages))
    with log.open("x",encoding="utf-8") as out:
        json.dump(info,out,indent=2)

if __name__ == "__main__":
    launch = json.loads((RAW / "event-001.json").read_text())
    kernel = ct.WinDLL("kernel32", use_last_error=True)
    kernel.OpenProcess.argtypes = [ct.c_uint32,ct.c_int,ct.c_uint32]
    kernel.OpenProcess.restype = ct.c_void_p
    kernel.WaitForSingleObject.argtypes = [ct.c_void_p,ct.c_uint32]
    kernel.CloseHandle.argtypes = [ct.c_void_p]
    handle = kernel.OpenProcess(0x100000,False,launch["pid"])
    if not handle:
        raise ct.WinError(ct.get_last_error())
    try:
        while kernel.WaitForSingleObject(handle,0) == 0x102:
            event = latest()
            if event.get("stage") in ("halted","finished") or event.get("stage") == "calibration_complete" and event["median_absolute_percent"] < 3:
                break
            if event.get("stage") == "begin" and event["label"] == "diagnostic" and Path(event["dest"]).exists():
                monitor(Path(event["dest"]))
            time.sleep(2 if event.get("label") == "diagnostic" else 5)
    finally:
        kernel.CloseHandle(handle)
