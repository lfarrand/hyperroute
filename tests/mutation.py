# SPDX-License-Identifier: AGPL-3.0-or-later
"""Measure a fixed sample of faults with HyperRoute Catch2 tests."""

import argparse
import json
from pathlib import Path
import re
import shutil
import subprocess
import tempfile
import xml.etree.ElementTree as ET


VIA = "Via scans include the squared distance limit"
# The via test labels the scalar oracle separately from the active SIMD backend.
SCALAR_SECTION = "reference"
MARGIN = "routed copper keeps the routed margin from routed copper, the full margin from pads"
ZERO_GAP = "verifier rejects touching copper even at zero clearance"
SEG_INTERSECT = "segments_intersect agrees in all eight orders and rejects disjoint boxes"
VIA_PREFIX = "qy0 - ay) : 0);\n            box_d2 = gx * gx + gy * gy;\n            "
# File in src, unique expression, replacement, Catch2 case, required CPU section.
MUTATIONS = (
    ("geometry.cpp", "return norm(p - (a + ab * t));",
     "return norm(p - (a - ab * t));", "point and segment distances", None),
    ("geometry.cpp", "if (o1 != o2 && o3 != o4) return true;",
     "if (o1 != o2 || o3 != o4) return true;", SEG_INTERSECT, None),
    ("geometry.cpp", "if (p.x < x) inside = !inside;",
     "if (p.x < x) inside = true;", "polygon containment", None),
    ("verify.cpp", "d < need - tol || d <= kZeroGap",
     "d > need - tol || d <= kZeroGap", MARGIN, None),
    # Ignore the tolerance without leaving an unused parameter under -Werror.
    ("verify.cpp", "d < need - tol || d <= kZeroGap",
     "(static_cast<void>(tol), d < need) || d <= kZeroGap", MARGIN, None),
    ("verify.cpp", "d < need - tol || d <= kZeroGap",
     "d < need - tol", ZERO_GAP, None),
    ("exact_copper_simd.cpp", VIA_PREFIX + "if (box_d2 > q.hi_box_d2)",
     VIA_PREFIX + "if (box_d2 >= q.hi_box_d2)", VIA, SCALAR_SECTION),
    ("exact_copper_simd_avx2.cpp", "_mm256_cmpgt_epi32(d2, _mm256_set1_epi32(q.hi_box_d2_32))",
     "_mm256_cmpgt_epi32(d2, _mm256_set1_epi32(q.hi_box_d2_32 - 1))", VIA, "avx2"),
    ("exact_copper_simd_avx512.cpp", "T::cmp_le(m, d2, T::set1(q.hi_box_d2_32))",
     "T::cmp_le(m, d2, T::set1(q.hi_box_d2_32 - 1))", VIA, "avx512"),
)

# CMake generates version and troubleshooting headers and also configures
# fuzz and pin-permutation targets when building only kr_tests.
BUILD_COPY_FILES = ("CMakeLists.txt",)
BUILD_COPY_DIRS = (
    "cmake",
    "docs/troubleshooting",
    "experiments",
    "fuzz",
    "include",
    "src",
    "tests",
    "tools",
)
REQUIRED_BUILD_FILES = (
    "CMakeLists.txt",
    "cmake/build_commit.cmake",
    "cmake/HyperRouteAiRuntime.cmake",
    "experiments/gpu_bga/connections.hpp",
    "fuzz/fuzz_dsn.cpp",
    "include/kr/version.hpp.in",
    "tests/CMakeLists.txt",
    "tools/pin_permutation.cpp",
)

SUMMARY_RE = re.compile(
    r"Detected (?P<detected>\d+)/(?P<tested>\d+) faults\. "
    r"Survived: (?P<missed>\d+)\. Not tested: (?P<not_tested>\d+)\."
)
UNAVAILABLE_RE = re.compile(r": not tested \((?P<path>[A-Za-z0-9_.-]+) unavailable\)")
SETUP_FAILURE_MARKERS = (
    "CMake Error",
    "Traceback (most recent call last):",
    "Unchanged test failed:",
    "No faults were tested",
)


def outcome(code, xml, case):
    """Count only a Catch2 assertion failure. A crash or missing case invalidates the run."""
    root = ET.fromstring(xml)
    tests = root.findall("TestCase")
    if len(tests) != 1 or tests[0].get("name") != case:
        raise RuntimeError(f"Expected one test named {case}")
    counts = root.find("OverallResults").attrib
    sections = {s.get("name") for s in tests[0].findall("Section")}
    if int(counts["skips"]) or root.find(".//Exception") is not None or root.find(".//FatalErrorCondition") is not None:
        raise RuntimeError(f"Incomplete test for {case}: {xml}")
    failures = int(counts["failures"])
    if code == 0 and int(counts["successes"]) and not failures:
        return "passed", sections
    # Catch2 3.5+ returns 42 on a failed assertion; older Catch2 3.x returns min(failures, 255).
    if failures and code in (42, min(failures, 255)) and tests[0].find(".//Expression[@success='false']") is not None:
        return "killed", sections
    raise RuntimeError(f"Invalid test result for {case} (exit {code}): {xml}")


def check(build, case):
    # A comma separates Catch2 filters unless it is escaped.
    selector = case.replace(",", r"\,")
    result = subprocess.run([build / "tests" / "kr_tests", selector, "--reporter", "xml"],
                            stdout=subprocess.PIPE, text=True, timeout=120)
    return outcome(result.returncode, result.stdout, case)


def copy_build_tree(root, source):
    """Copy the minimal source tree needed to configure and build kr_tests, verifying required inputs."""
    root = Path(root)
    source = Path(source)
    source.mkdir(parents=True, exist_ok=True)
    for rel in BUILD_COPY_FILES:
        src_file = root / rel
        if not src_file.is_file():
            raise RuntimeError(f"Missing required build file: {rel}")
        shutil.copyfile(src_file, source / rel)
    for folder in BUILD_COPY_DIRS:
        src_dir = root / folder
        if not src_dir.is_dir():
            raise RuntimeError(f"Missing required build folder: {folder}")
        shutil.copytree(src_dir, source / folder)
    cmake_files = sorted(
        p.relative_to(root).as_posix() for p in (root / "cmake").rglob("*.cmake")
    )
    for rel in dict.fromkeys((*REQUIRED_BUILD_FILES, *cmake_files)):
        if not (source / rel).is_file():
            raise RuntimeError(f"Missing required build input in copy: {rel}")
    for name in dict.fromkeys(m[0] for m in MUTATIONS):
        if not (source / "src" / name).is_file():
            raise RuntimeError(f"Missing mutation source in copy: src/{name}")
    return cmake_files


def measure_report(source, build):
    """Verify unchanged controls, run every mutation one at a time, and return a structured report."""
    def rebuild():
        subprocess.run(["cmake", "--build", build, "--target", "kr_tests", "--parallel", "2"], check=True)

    rebuild()
    controls = list(dict.fromkeys(m[3] for m in MUTATIONS))
    baseline = {}
    for case in controls:
        result, sections = check(build, case)
        if result != "passed":
            raise RuntimeError(f"Unchanged test failed: {case}")
        baseline[case] = sections
    if SCALAR_SECTION not in baseline[VIA]:
        raise RuntimeError("The baseline did not run the scalar via check")

    # Verify every mutation site is uniquely present before mutating any source file.
    for name, old, *_ in MUTATIONS:
        original = (source / "src" / name).read_bytes().decode("utf-8").replace("\r\n", "\n")
        if original.count(old) != 1:
            raise RuntimeError(f"Expected one mutation site in {name}: {old}")

    killed = survived = skipped = 0
    unavailable_paths = []
    faults = []
    for index, (name, old, new, case, cpu) in enumerate(MUTATIONS, 1):
        path = source / "src" / name
        saved = path.read_bytes()
        original = saved.decode("utf-8").replace("\r\n", "\n")
        if cpu and cpu not in baseline[case]:
            print(f"{name}: not tested ({cpu} unavailable)")
            if cpu not in unavailable_paths:
                unavailable_paths.append(cpu)
            skipped += 1
            faults.append({
                "id": index,
                "file": f"src/{name}",
                "case": case,
                "required_cpu": cpu,
                "status": "not_tested",
                "reason": f"{cpu} unavailable",
            })
            continue
        try:
            path.write_text(original.replace(old, new), encoding="utf-8")
            rebuild()
            result, sections = check(build, case)
            if sections != baseline[case]:
                raise RuntimeError(f"Test sections changed for {name}")
        finally:
            path.write_bytes(saved)
        if result == "killed":
            killed += 1
            print(f"{name}: {new} killed by {case}")
            faults.append({
                "id": index,
                "file": f"src/{name}",
                "case": case,
                "required_cpu": cpu,
                "status": "detected",
                "reason": "killed_by_assertion",
            })
        else:
            survived += 1
            print(f"{name}: {new} survived {case}")
            faults.append({
                "id": index,
                "file": f"src/{name}",
                "case": case,
                "required_cpu": cpu,
                "status": "missed",
                "reason": "survived",
            })

    tested = killed + survived
    if tested == 0:
        raise RuntimeError("No faults were tested; cannot count zero tested faults as a pass")

    unavailable_sorted = sorted(unavailable_paths)
    unavail_text = ", ".join(unavailable_sorted) if unavailable_sorted else "none"
    print(
        f"Detected {killed}/{tested} faults. Survived: {survived}. Not tested: {skipped}. "
        f"Unavailable processor paths: {unavail_text}."
    )
    return {
        "status": "passed" if survived == 0 else "failed",
        "passed": survived == 0,
        "controls_checked": controls,
        "controls_passed": True,
        "defined": len(MUTATIONS),
        "tested": tested,
        "detected": killed,
        "missed": survived,
        "not_tested": skipped,
        "unavailable_paths": unavailable_sorted,
        "faults": faults,
    }


def measure(source, build):
    return measure_report(source, build)["missed"]


def evaluate_hosted_mutation_job(job_conclusion, log_text=""):
    """Classify a hosted CI mutation job. Skipped jobs and setup failures never count as detections or passes."""
    conclusion = (job_conclusion or "").strip().lower()
    if conclusion == "skipped":
        return {
            "passed": False,
            "status": "skipped",
            "tested": 0,
            "detected": 0,
            "missed": 0,
            "not_tested": len(MUTATIONS),
            "unavailable_paths": [],
            "reason": "hosted mutation job was skipped",
        }
    if conclusion != "success":
        return {
            "passed": False,
            "status": "setup_or_execution_failed",
            "tested": 0,
            "detected": 0,
            "missed": 0,
            "not_tested": len(MUTATIONS),
            "unavailable_paths": [],
            "reason": f"hosted mutation job conclusion was {conclusion or 'missing'}",
        }
    for marker in SETUP_FAILURE_MARKERS:
        if marker in log_text:
            return {
                "passed": False,
                "status": "setup_or_execution_failed",
                "tested": 0,
                "detected": 0,
                "missed": 0,
                "not_tested": len(MUTATIONS),
                "unavailable_paths": [],
                "reason": f"hosted log contains failure marker: {marker}",
            }
    match = SUMMARY_RE.search(log_text)
    if match is None:
        return {
            "passed": False,
            "status": "incomplete_report",
            "tested": 0,
            "detected": 0,
            "missed": 0,
            "not_tested": len(MUTATIONS),
            "unavailable_paths": [],
            "reason": "hosted log missing mutation summary line",
        }
    detected = int(match.group("detected"))
    tested = int(match.group("tested"))
    missed = int(match.group("missed"))
    not_tested = int(match.group("not_tested"))
    unavailable_paths = sorted({m.group("path") for m in UNAVAILABLE_RE.finditer(log_text)})
    if tested == 0 or detected + missed != tested:
        return {
            "passed": False,
            "status": "incomplete_report",
            "tested": 0,
            "detected": 0,
            "missed": 0,
            "not_tested": not_tested,
            "unavailable_paths": unavailable_paths,
            "reason": "invalid or zero tested fault total",
        }
    return {
        "passed": missed == 0,
        "status": "passed" if missed == 0 else "failed",
        "tested": tested,
        "detected": detected,
        "missed": missed,
        "not_tested": not_tested,
        "unavailable_paths": unavailable_paths,
        "reason": "all tested faults detected" if missed == 0 else f"{missed} fault(s) survived",
    }


def _write_json(path, payload):
    out = Path(path)
    out.parent.mkdir(parents=True, exist_ok=True)
    out.write_text(json.dumps(payload, indent=2) + "\n", encoding="utf-8")


def main(argv=None):
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--json-out", help="Write a structured JSON mutation report to this path.")
    args = parser.parse_args(argv)
    root = Path(__file__).resolve().parents[1]
    with tempfile.TemporaryDirectory() as work:
        source, build = Path(work) / "source", Path(work) / "build"
        try:
            cmake_files = copy_build_tree(root, source)
            subprocess.run(["cmake", "-S", source, "-B", build, "-G", "Ninja",
                            "-DCMAKE_BUILD_TYPE=Release"], check=True)
            report = measure_report(source, build)
            report["cmake_files"] = cmake_files
        except (OSError, RuntimeError, subprocess.CalledProcessError) as exc:
            if args.json_out:
                _write_json(args.json_out, {
                    "status": "setup_or_control_failed",
                    "passed": False,
                    "controls_passed": False,
                    "defined": len(MUTATIONS),
                    "tested": 0,
                    "detected": 0,
                    "missed": 0,
                    "not_tested": len(MUTATIONS),
                    "unavailable_paths": [],
                    "error": str(exc),
                })
            raise
        if args.json_out:
            _write_json(args.json_out, report)
        return not report["passed"]


if __name__ == "__main__":
    raise SystemExit(main())
