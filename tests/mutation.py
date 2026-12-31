# SPDX-License-Identifier: AGPL-3.0-or-later
"""Measure a fixed sample of faults with HyperRoute Catch2 tests."""

from pathlib import Path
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


def measure(source, build):
    def rebuild():
        subprocess.run(["cmake", "--build", build, "--target", "kr_tests", "--parallel", "2"], check=True)

    rebuild()
    baseline = {}
    for case in dict.fromkeys(m[3] for m in MUTATIONS):
        result, sections = check(build, case)
        if result != "passed":
            raise RuntimeError(f"Unchanged test failed: {case}")
        baseline[case] = sections
    if SCALAR_SECTION not in baseline[VIA]:
        raise RuntimeError("The baseline did not run the scalar via check")

    killed = survived = skipped = 0
    for name, old, new, case, cpu in MUTATIONS:
        path = source / "src" / name
        saved = path.read_bytes()
        original = saved.decode("utf-8").replace("\r\n", "\n")
        if original.count(old) != 1:
            raise RuntimeError(f"Expected one mutation site in {name}: {old}")
        if cpu and cpu not in baseline[case]:
            print(f"{name}: not tested ({cpu} unavailable)")
            skipped += 1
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
        else:
            survived += 1
            print(f"{name}: {new} survived {case}")
    print(f"Detected {killed}/{killed + survived} faults. Survived: {survived}. Not tested: {skipped}.")
    return survived


def main():
    root = Path(__file__).resolve().parents[1]
    with tempfile.TemporaryDirectory() as work:
        source, build = Path(work) / "source", Path(work) / "build"
        source.mkdir()
        shutil.copyfile(root / "CMakeLists.txt", source / "CMakeLists.txt")
        # CMake generates version and troubleshooting headers and also configures
        # fuzz and pin-permutation targets when building only kr_tests.
        for folder in ("cmake", "docs/troubleshooting", "experiments", "fuzz", "include", "src", "tests", "tools"):
            shutil.copytree(root / folder, source / folder)
        subprocess.run(["cmake", "-S", source, "-B", build, "-G", "Ninja",
                        "-DCMAKE_BUILD_TYPE=Release"], check=True)
        return bool(measure(source, build))


if __name__ == "__main__":
    raise SystemExit(main())
