"""Build and replay the two pinned arms sequentially on one hosted runner."""
from pathlib import Path
import gzip
import hashlib
import json
import os
import subprocess
import sys

root = Path.cwd()
tools = Path(__file__).resolve().parent
evidence = root / "evidence"
expected_file = tools / "expected.json"
expected = json.loads(expected_file.read_text(encoding="utf-8"))


def call(*args, **kwargs):
    subprocess.run(args, check=True, **kwargs)


for arm, data in expected.items():
    out = evidence / arm
    out.mkdir()
    src, build = root / (arm + "-src"), root / (arm + "-build")
    call("git", "worktree", "add", "--detach", str(src), data["source"])
    actual = subprocess.check_output(["git", "-C", str(src), "rev-parse", "HEAD"], text=True).strip()
    if actual != data["source"]:
        raise RuntimeError(f"{arm}: unexpected source {actual}")
    dsn = gzip.decompress((tools / (arm + ".dsn.gz")).read_bytes())
    if hashlib.sha256(dsn).hexdigest() != data["dsn_sha256"]:
        raise RuntimeError(f"{arm}: saved input SHA-256 mismatch")
    (out / "ulx3s.dsn").write_bytes(dsn)
    call(sys.executable, str(tools / "instrument.py"), str(src))
    patch = subprocess.check_output(["git", "-C", str(src), "diff"])
    (out / "instrumentation.patch").write_bytes(patch)
    call("cmake", "-S", str(src), "-B", str(build), "-DCMAKE_BUILD_TYPE=Release",
         "-DKR_BUILD_TESTS=OFF", "-DKR_WERROR=ON", "-DCMAKE_EXPORT_COMPILE_COMMANDS=ON")
    call("cmake", "--build", str(build), "--target", "hyperroute", "--parallel", "2")
    binary = build / "hyperroute"
    args = [str(binary), "--input", "ulx3s.dsn", "--output", "ulx3s.ses", "--report", "report.json",
            "--large-pages", "--threads", "32", "--profile-nets"]
    (out / "receipt.json").write_text(json.dumps(dict(source=actual, input_sha256=data["dsn_sha256"],
        binary_sha256=hashlib.sha256(binary.read_bytes()).hexdigest(), argv=args,
        run_id=os.environ.get("GITHUB_RUN_ID"), driver=os.environ.get("GITHUB_SHA")), indent=2)
        + "\n", encoding="utf-8")
    with (out / "router.log").open("w", encoding="utf-8") as log:
        routed = subprocess.run(args, cwd=out, stdout=log, stderr=subprocess.STDOUT,
                                 timeout=1600, env={**os.environ, "KR_ULX_TRACE": "trace.tsv"})
    if routed.returncode not in (0, 2) or not (out / "trace.tsv").is_file():
        raise RuntimeError(f"{arm}: routing failed with exit code {routed.returncode}")

call(sys.executable, str(tools / "analyze.py"), str(evidence), str(expected_file))
call(sys.executable, str(tools / "transactions.py"), str(evidence))
if destination := os.environ.get("GITHUB_STEP_SUMMARY"):
    with open(destination, "a", encoding="utf-8") as output:
        output.write((evidence / "summary.md").read_text(encoding="utf-8"))
