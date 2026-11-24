import argparse
import json
from pathlib import Path
from orangecrab_horizon_diag import (BOARD_NAME, BOARD_REL, EXPECTED_PCB_SHA256,
    EXPECTED_CTRL_DSN_BODY, EXPECTED_CAND_DSN_BODY, EXPECTED_CTRL_SES_SHA, EXPECTED_CAND_SES_SHA,
    sha256_file, dsn_body_sha256, load_module, extract_native_pad_components, drc_multiset_diff, run_arm)

def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("--work", required=True)
    ap.add_argument("--evidence", required=True)
    ap.add_argument("--archived", required=True)
    ap.add_argument("--threads", type=int, default=2)
    ap.add_argument("--timeout", type=int, default=1800)
    args = ap.parse_args()

    ws = Path.cwd().resolve()
    work = Path(args.work).resolve()
    ev = Path(args.evidence).resolve()
    arch = Path(args.archived).resolve()
    work.mkdir(parents=True, exist_ok=True)
    ev.mkdir(parents=True, exist_ok=True)

    src_100 = ws / "src-pr100"
    bin_100 = ws / "build-pr100" / "hyperroute"
    pcb_src = src_100 / BOARD_REL
    if sha256_file(pcb_src) != EXPECTED_PCB_SHA256:
        raise RuntimeError("Corpus PCB SHA-256 mismatch")

    ctrl_dsn_arch = arch / "arm_a_control_9557422" / f"{BOARD_NAME}.dsn"
    cand_dsn_arch = arch / "arm_c_pr100_3cc3823" / f"{BOARD_NAME}.dsn"
    unrouted_drc_arch = arch / "arm_c_pr100_3cc3823" / f"{BOARD_NAME}.unrouted.drc.json"
    if dsn_body_sha256(ctrl_dsn_arch) != EXPECTED_CTRL_DSN_BODY:
        raise RuntimeError(f"Archived control DSN mismatch: {dsn_body_sha256(ctrl_dsn_arch)}")
    if dsn_body_sha256(cand_dsn_arch) != EXPECTED_CAND_DSN_BODY:
        raise RuntimeError(f"Archived candidate DSN mismatch: {dsn_body_sha256(cand_dsn_arch)}")

    # Prepare one clean stripped PCB matching the corpus board (for SES import & native scoring)
    kr = load_module("kr_pr100", src_100 / "tools" / "kicad_roundtrip.py")
    import pcbnew
    prep_dir = work / "prep"
    prep_dir.mkdir(parents=True, exist_ok=True)
    stripped_pcb = prep_dir / f"{BOARD_NAME}.kicad_pcb"
    board = pcbnew.LoadBoard(str(pcb_src))
    kr.strip_for_routing(pcbnew, board, keep_pours=False, keep_tracks=False)
    if not pcbnew.SaveBoard(str(stripped_pcb), board):
        raise RuntimeError("SaveBoard failed for stripped PCB")
    stripped_check = extract_native_pad_components(stripped_pcb)
    if stripped_check["unconnected_count"] != 735:
        raise RuntimeError(f"Unexpected stripped unconnected count: {stripped_check['unconnected_count']}")
    fresh_unrouted_drc = prep_dir / f"{BOARD_NAME}.unrouted.drc.json"
    kr.drc(str(stripped_pcb), report=str(fresh_unrouted_drc), refill=False)
    if drc_multiset_diff(unrouted_drc_arch, fresh_unrouted_drc)["new_count"] != 0 or drc_multiset_diff(unrouted_drc_arch, fresh_unrouted_drc)["gone_count"] != 0:
        raise RuntimeError("Fresh stripped board unrouted DRC differs from archived run 45345672034")

    floors = cand_dsn_arch.read_bytes().splitlines(keepends=True)
    fid1 = b"HR_PAD_V1_448985f5-8c7f-449c-8c42-b3fbafd36487"
    definitions = [line for line in floors if b"(constant HR_PAD_V1_" in line]
    if len(definitions) != 6 or sum(fid1 in line for line in definitions) != 1:
        raise RuntimeError("Unexpected fiducial records")
    if b"".join(line for line in floors if line not in definitions).splitlines()[1:] != ctrl_dsn_arch.read_bytes().splitlines()[1:]:
        raise RuntimeError("Archived input bodies differ outside pad floor records")
    isolated = work / "fid1-only.dsn"
    others = work / "all-except-fid1.dsn"
    isolated.write_bytes(b"".join(line for line in floors if line not in definitions or fid1 in line))
    others.write_bytes(b"".join(line for line in floors if fid1 not in line))

    cases = (
        ("none", ctrl_dsn_arch, []),
        ("all", cand_dsn_arch, []),
        ("fid1_only", isolated, []),
        ("others_only", others, []),
        ("all_no_repair", cand_dsn_arch, ["--repair-rounds", "0"]),
        ("all_13_passes", cand_dsn_arch, ["--max-iterations", "13"]),
    )
    results = {}
    for name, dsn, options in cases:
        report, arm = run_arm(name, bin_100, kr, dsn, stripped_pcb, fresh_unrouted_drc,
                              work / name, ev / name, ["--profile-nets", *options],
                              args.threads, args.timeout)
        expected = {"none": EXPECTED_CTRL_SES_SHA, "all": EXPECTED_CAND_SES_SHA}.get(name)
        if expected is not None and arm["ses"]["raw_sha256"] != expected:
            raise RuntimeError(f"{name} archived control SES drift")
        trace = [[phase["phase"], next((row for row in phase["conflicts"] if row[1] == "ECP5_VREF"), None)]
                 for phase in report["phases"] if phase["phase"].startswith("negotiate ")]
        results[name] = {"arm": arm, "ecp5_vref_conflicts": trace}
        (ev / "fid1-summary.json").write_text(json.dumps(results, indent=2) + "\n")
        print(name, arm["native"]["routed"], arm["native"]["ecp5_vref_opens"], flush=True)
    summary = ["# OrangeCrab FID1 isolation", "", "| Arm | KiCad routed | ECP5_VREF opens |",
               "|---|---:|---:|"]
    for name, data in results.items():
        native = data["arm"]["native"]
        summary.append(f"| {name} | {native['routed']} | {native['ecp5_vref_opens']} |")
    (ev / "fid1-summary.md").write_text("\n".join(summary) + "\n")

if __name__ == "__main__":
    main()
