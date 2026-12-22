"""Check saved warm-up evidence, and emit one new JSON report. Use Python -B."""
import collections
import ctypes
import hashlib
import json
import sys
import re
from datetime import datetime, timedelta, timezone
from pathlib import Path

raw, dest = map(Path, sys.argv[1:])
here = Path(__file__).resolve().parent
pr = json.loads((here.parent / "video_async_affinity_protocol_v2.json").read_bytes())

def read(name):
    return json.loads((raw / name).read_bytes())

def check(result, reason):
    if not result:
        raise RuntimeError(reason)

def utc(filetime):
    t = datetime(1601,1,1,tzinfo=timezone.utc) + timedelta(microseconds=filetime//10)
    return t.isoformat()

def trace_rows(log):
    keys = "request completion array bytes rounded error thread start end sampled memory_ok available commit limit".split()
    rows = []
    for line in log.splitlines():
        if line.startswith("PAGE_TRACE "):
            _, kind, *values = line.split()
            check(len(values) == len(keys), "incomplete allocator trace")
            rows.append({"kind":kind, **{k:(v if k == "array" else int(v)) for k,v in zip(keys,values)}})
    return rows


log = (raw / "video.log").read_text()
report = read("video.json")
async_row = re.findall(r"^rt_async (.+)$",log,re.M)
check(len(async_row) == 1, "async log")
inputs = {k:Path(v) for k,v in pr["input_paths"].items()}
hashes = {k:hashlib.sha256(v.read_bytes()).hexdigest() for k,v in inputs.items()}
check(hashes == pr["input_sha256"], "saved input fingerprint")
p = {"searches":report["searches"],"expansions":report["expansions"],"rt_async":{k:int(v) for k,v in re.findall(r"(\w+)=(\d+)",async_row[0])},"exe_sha256":read("reused-build.json")["exe_sha256"] if (raw/"reused-build.json").exists() else hashlib.sha256((raw/"build/Release/hyperroute.exe").read_bytes()).hexdigest(),"input_sha256":hashes}
guard = read("video-guard.json")
stats = read("video.json")["large_pages"]
trace = trace_rows(log)
check(guard["accepted"] and not guard["foreign_pids"], "exclusive router guard")
s = (raw / "video.ses").read_bytes()
ref = Path(pr["input_paths"]["reference"]).read_bytes()
check(s == ref and len(s) == pr["reference_bytes"], "direct SES comparison")
check(p["searches"] == pr["searches"] and p["expansions"] == pr["expansions"], "work mismatch")
check(p["rt_async"]["queued"] > 0 and p["rt_async"]["conflicts"] == p["rt_async"]["failed"] == 0, "async mismatch")
by_type = collections.Counter(r["kind"] for r in trace)
check(by_type["injected"] == 0, "unexpected injection")
calls = [r for r in trace if r["kind"] in ("mapped","failed")]
n = len(calls)
page = stats["page_bytes"]
for field in ("request","completion"):
    check(sorted(r[field] for r in calls) == list(range(1,n+1)), field)
for r in calls:
    check(r["rounded"] == (r["bytes"]+page-1)//page*page, "rounded request")
    check((r["error"] != 0) == (r["kind"] == "failed"), "Windows error")
    check(r["memory_ok"] and r["start"] <= r["end"] <= r["sampled"], "memory sample")
failed = [r for r in calls if r["kind"] == "failed"]
counts = collections.Counter(r["array"] for r in failed)
check(counts == collections.Counter({a["name"]:a["refused"] for a in stats["arrays"]}), "refusal totals")
check(sum(a["bytes"] for a in stats["arrays"]) == stats["bytes"], "bytes")
check(sum(a["large_bytes"] for a in stats["arrays"]) == stats["large_bytes"], "backing")
first = None
if failed:
    first = dict(min(failed, key=lambda r:r["completion"]))
    code = first["error"]
    first["windows_message"] = ctypes.FormatError(code).strip()
    first["end_utc"] = utc(first["end"])
    first["sample_delay_us"] = (first["sampled"] - first["end"]) / 10
    first["commit_headroom"] = first["limit"] - first["commit"]
    first["first_failed_request_order"] = min(r["request"] for r in failed)
p.update(direct_byte_equal=True, bytes=len(s), sha256=hashlib.sha256(s).hexdigest())
audit = {"trace":trace, "raw_directory":str(raw),"guard":guard,"passed":p,"slot":read("slot.json"),
         "small_equivalence":read("small-equivalence.json"),"boundary":read("boundary-validation.json"),
         "allocation_types":by_type,"first_failure_by_completion":first,
         "errors":dict(collections.Counter(r["error"] for r in failed)),
         "refusals_by_array":dict(counts),"setup_errors":[r for r in trace if r["kind"]=="setup"],
         "backing":stats,"source_manifest_sha256":hashlib.sha256((raw/"src/source-sha256.json").read_bytes()).hexdigest()}
with dest.open("x") as f:
    json.dump(audit, f, indent=2)
