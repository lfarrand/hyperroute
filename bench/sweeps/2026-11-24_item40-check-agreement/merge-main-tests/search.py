"""Usage: HR_MAIN=... HR_HEAD=... [TPL=template2.dsn] python search.py SEED MAX_BOARDS SECONDS

Random geometry search for a rejected-seed fixture that both builds refuse.

Runs hyperroute.exe (main and head) on generated DSN boards and keeps boards where, on BOTH builds,
the endgame tried a seed, refused it, routed the whole net, and every connection routed with no
net dropped by the verifier.
"""
import json, os, random, subprocess, sys, time

T = os.path.dirname(os.path.abspath(__file__))
EXE = {"main": os.environ["HR_MAIN"], "head": os.environ["HR_HEAD"]}  # the two builds' hyperroute executables
TEMPLATE = open(os.path.join(T, os.environ.get("TPL", "template.dsn"))).read()
NOWIN = 0x08000000


def board(p):
    s = TEMPLATE
    for k, v in p.items():
        s = s.replace("{" + k + "}", str(v))
    return s


def run(build, dsn, tag):
    out = os.path.join(T, "runs", f"{tag}-{build}")
    cmd = [EXE[build], "--input", dsn, "--output", out + ".ses", "--report", out + ".json", "--edge-clearance-um", "300",
           "--grid-um", "50", "--max-iterations", "1", "--repair-rounds", "0", "--threads", "1", "--profile-endgame"]
    r = subprocess.run(cmd, capture_output=True, timeout=60, creationflags=NOWIN)
    if r.returncode != 0:
        return None
    d = json.load(open(out + ".json"))
    att = [a for ph in d.get("phases", []) for a in (ph.get("endgame_attempts") or [])]
    return {"routed": d["connections_routed"], "conns": d["connections"], "dropped": d["nets_dropped_by_verifier"],
            "att": [(a["has_seed"], a["seeded"] is not None, a["whole"] is not None, a["kept"]) for a in att]}


def good(r):
    return (r and r["routed"] == r["conns"] and r["dropped"] == 0 and len(r["att"]) == 1
            and r["att"][0] == (True, True, True, "whole"))


def main():
    os.makedirs(os.path.join(T, "runs"), exist_ok=True)
    rng = random.Random(int(sys.argv[1]))
    n = int(sys.argv[2])
    deadline = time.time() + float(sys.argv[3])
    found = []
    stats = {"tried": 0, "head_good": 0, "main_good": 0}
    for i in range(n):
        if time.time() > deadline:
            break
        p = {
            "T1X": rng.randrange(2000, 14000, 50), "T1Y": rng.randrange(6200, 9000, 50),
            "T2X": rng.randrange(2000, 14000, 50), "T2Y": rng.randrange(6200, 9000, 50),
            "T3X": rng.randrange(2000, 14000, 50), "T3Y": rng.choice([rng.randrange(1000, 5500, 50), rng.randrange(6200, 13000, 50)]),
            "WY": 6000, "W2X": rng.randrange(1000, 7000, 50), "W3X": rng.randrange(8000, 15000, 50),
            "WC": rng.choice([600, 650, 700, 720, 750, 800, 900]),
            "TW": rng.choice([150, 200, 250]),
            "VD": rng.choice([400, 600, 800]), "VH": 300,
        }
        tag = f"{os.environ.get('TPL','t1')[:9]}s{sys.argv[1]}b{i}"
        dsn = os.path.join(T, "runs", tag + ".dsn")
        open(dsn, "w").write(board(p))
        stats["tried"] += 1
        h = run("head", dsn, tag)
        if h and any(a[1] and a[3] != "seeded" for a in h["att"]):
            stats["head_refused"] = stats.get("head_refused", 0) + 1
            found.append({"i": i, "p": p, "head": h, "kind": "head_refused"})
        m = run("main", dsn, tag)
        if m and any(a[1] and a[3] != "seeded" for a in m["att"]):
            stats["main_refused"] = stats.get("main_refused", 0) + 1
        if not good(h):
            continue
        found.pop()
        stats["head_good"] += 1
        if good(m):
            stats["main_good"] += 1
            found.append({"i": i, "p": p, "head": h, "main": m})
    json.dump({"stats": stats, "found": found}, open(os.path.join(T, f"result-{os.environ.get('TPL','t1')}-{sys.argv[1]}.json"), "w"), indent=1)
    print(stats, len(found))


main()
