"""Compare the four artifacts from the item 11 demo screen. Counts only."""
import json
import sys
from pathlib import Path

BOARDS = {
    "ecc83-pp", "interf_u", "pic_programmer", "StickHub", "complex_hierarchy",
    "multichannel_mixer-unrouted", "kit-dev-coldfire-xilinx_5213", "video",
}


def load(folder):
    rows = json.loads((folder / "rows.json").read_text())
    hashes = {}
    for line in (folder / "sessions.sha256").read_text().splitlines():
        digest, name = line.split(maxsplit=1)
        hashes[Path(name).stem] = digest
    if len(rows) != len(BOARDS) or set(hashes) != BOARDS:
        raise ValueError(f"Incomplete artifacts in {folder}")
    by_board = {}
    for row in rows:
        name = row["board"]
        route = row["router"]
        if (row["router_exit"] not in (0, 2) or row["timed_out"] or route["stopped_early"]
                or row["new_violations"] != [] or "error" in row):
            raise ValueError(f"Failed round trip for {folder.name}/{name}")
        by_board[name] = (row["score"]["routed"], route["connections_routed"], route["expansions"],
                          row["score"]["connections"], route["connections"], hashes[name])
    if set(by_board) != BOARDS:
        raise ValueError(f"Missing board in {folder}")
    return by_board


def main(root, history):
    reference, old, default, candidate = (
        load(root / f"item11-{build}-{mode}")
        for build in ("reference", "candidate") for mode in ("default", "guided")
    )
    record = json.loads(history.read_text())["routers"]["hyperroute"]
    item9 = {r["board"]: r for r in record}
    failed = []
    print("|Board|Main default¹|Main guided¹|Candidate guided¹|Expansions (main default / main guided / candidate guided)|Item 9 ceiling|Default session and counts match|")
    print("|---|---:|---:|---:|---:|---:|---|")
    for board in sorted(BOARDS):
        ref, guided, new = reference[board], old[board], candidate[board]
        same = ref == default[board]
        ceiling = None
        if board == "video":
            ceiling = item9[board]["expansions"] * 3 // 5
        elif board in {"interf_u", "StickHub", "pic_programmer"}:
            ceiling = item9[board]["expansions"]
        counts = [f"{v[0]}/{v[3]}, {v[1]}/{v[4]}" for v in (ref, guided, new)]
        print(f"|{board}|{'|'.join(counts)}|{ref[2]} / {guided[2]} / {new[2]}|{ceiling or '—'}|{'yes' if same else 'NO'}|")
        if (not same or new[0] < ref[0] or new[1] < ref[1] or ref[3:5] != new[3:5]
                or (ceiling is not None and (new[0] < item9[board]["routed"] or new[2] > ceiling))):
            failed.append(board)
    print("\n¹ KiCad routed/eligible, then router routed/eligible. All four runs have zero new DRC violations.")
    if failed:
        sys.exit("Recovery criteria missed on " + ", ".join(failed))


if __name__ == "__main__":
    main(Path(sys.argv[1]), Path(sys.argv[2]))
