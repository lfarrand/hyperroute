from pathlib import Path
import hashlib
import json
import subprocess
import sys

VARIANTS = {
    "historical": "7d3f5ab8ead945a843446f4f0c0ee53bc6a5b35e",
    "before_offboard": "58d705427f1964879f349034ea6372f66e262596",
    "after_offboard": "d765692bcd5d0ef819123aa26e722ce987b7660d",
    "matched_control": "95574227d20cfbbda0810b9f8bbf12538c22bdce",
    "binding_fix": "7ac7d97192425543feafdfe900be69dd2f4d2d92"
}
BOARD = "rp2350_fpga_eensy_prePlane"
root = Path.cwd()
evidence = root / "evidence"
evidence.mkdir()

def call(*args):
    subprocess.run(args, check=True)

def digest(path):
    return hashlib.sha256(path.read_bytes()).hexdigest()

for name, commit in VARIANTS.items():
    source = root / (name + "-src")
    if not source.exists():
        call("git", "worktree", "add", "--detach", str(source), commit)
    actual = subprocess.check_output(["git", "-C", str(source), "rev-parse", "HEAD"], text=True).strip()
    if actual != commit:
        raise RuntimeError(f"{name}: checked out {actual} instead of {commit}")
    call("cmake", "-S", name + "-src", "-B", name + "-build",
         "-DCMAKE_BUILD_TYPE=Release", "-DKR_BUILD_TESTS=OFF", "-DCMAKE_EXPORT_COMPILE_COMMANDS=ON")
    call("cmake", "--build", name + "-build", "--target", "hyperroute", "--parallel", "2")

control = root / "matched_control-src"
sys.path.insert(0, str(control / "tools"))
import kicad_roundtrip as rt

board = control / "bench" / "corpus" / "krt" / (BOARD + ".kicad_pcb")
project = board.with_suffix(".kicad_pro")
for name, commit in VARIANTS.items():
    binary = root / (name + "-build") / "hyperroute"
    for threads in (2, 32):
        output = evidence / (name + "-" + str(threads))
        args = ["--large-pages", "--threads", str(threads)]
        result = rt.run(str(board), str(output), str(binary), args, route_timeout=1200)
        if result.get("error") or result.get("timed_out") or result.get("router_exit") not in (0, 2):
            raise RuntimeError((name, threads, result.get("error"), result.get("router_stderr")))
        report = result["router"]
        row = dict(commit=commit, threads=threads, binary_sha256=digest(binary),
                   board_sha256=digest(board), project_sha256=digest(project) if project.exists() else None,
                   dsn_sha256=digest(output / (BOARD + ".dsn")), ses_sha256=digest(output / (BOARD + ".ses")),
                   native=result["score"], new_drc=len(result["new_violations"]),
                   router_routed=report["connections_routed"], router_total=report["connections"],
                   grid_um=report["grid_um"], expansions=report["expansions"],
                   off_board=report.get("connections_off_board"),
                   phase_expansions={p["phase"]: p["expansions"] for p in report["phases"]})
        (output / "comparison.json").write_text(json.dumps(row, indent=2) + "\n")
        print(json.dumps(row), flush=True)
