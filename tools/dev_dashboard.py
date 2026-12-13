# SPDX-License-Identifier: AGPL-3.0-or-later
# Copyright (C) 2026 Lee Farrand
"""Publish a read-only HyperRoute dashboard to a private local directory."""

import argparse
import datetime as dt
import json
import os
import re
import subprocess
import tempfile
import time
from pathlib import Path
from urllib.parse import quote

ROOT = Path(__file__).resolve().parents[1]
TEMPLATE = ROOT / "tools" / "dashboard" / "index.html"
REPO = "lfarrand/hyperroute"


def command(args):
    proc = subprocess.run(
        args,
        check=False,
        cwd=ROOT,
        capture_output=True,
        timeout=35,
        creationflags=getattr(subprocess, "CREATE_NO_WINDOW", 0),
    )
    if proc.returncode:
        raise RuntimeError(
            f"{args[0]} could not read {args[1]} (exit {proc.returncode})"
        )
    return proc.stdout.decode("utf-8", errors="replace")


def git(*args):
    return command(["git", *args])


def api(path):
    return json.loads(command(["gh", "api", f"repos/{REPO}/{path}"]))


def utc():
    return dt.datetime.now(dt.timezone.utc).isoformat(timespec="seconds")


def text_at(sha, path):
    try:
        return git("show", f"{sha}:{path}")
    except RuntimeError:
        return command(
            [
                "gh",
                "api",
                "-H",
                "Accept: application/vnd.github.raw+json",
                f"repos/{REPO}/contents/{path}?ref={quote(sha, safe='')}",
            ]
        )


def plan_items(markdown):
    table = markdown.split("## 4. The items", 1)[1].split("### Order of work", 1)[0]
    headings = list(re.finditer(r"^### (\d+)\. (.+)$", markdown, re.MULTILINE))
    details = {}
    for i, match in enumerate(headings):
        section = markdown[
            match.end() : headings[i + 1].start()
            if i + 1 < len(headings)
            else len(markdown)
        ]
        done = re.search(r"\*\*Done when[.:]?\*\*\s*([^\n]+)", section)
        details[int(match[1])] = done[1].strip() if done else ""
    items = []
    for line in table.splitlines():
        c = [v.strip() for v in line.strip("|").split("|")]
        if len(c) != 6 or not c[0].isdigit():
            continue
        n = int(c[0])
        items.append(
            {
                "id": n,
                "title": c[1],
                "lane": c[3],
                "deps": list(map(int, re.findall(r"\b\d+\b", c[4]))),
                "after": [],
                "status": "complete" if c[5].startswith("done") else c[5],
                "evidence": details.get(n, ""),
                "ref": "docs/PLAN.md",
            }
        )
    if not items:
        raise ValueError("Plan table contained no items")
    return items


def _is_done_status(status):
    return status == "complete" or status == "done" or status.startswith("done ")


def roadmap_items(html):
    # NEXT_STEPS.html embeds the reviewed lanes and steps as a JSON script block.
    match = re.search(
        r'<script\b[^>]*\bid=["\']plan["\'][^>]*>(.*?)</script>',
        html,
        re.DOTALL,
    )
    if not match:
        raise ValueError("Roadmap HTML is missing the plan JSON block")
    data = json.loads(match.group(1))
    if not isinstance(data, dict) or not isinstance(data.get("steps"), list) or not data["steps"]:
        raise ValueError("Roadmap plan block contained no steps")
    raw_lanes = data.get("lanes") or []
    if not isinstance(raw_lanes, list) or any(
        not isinstance(entry, list)
        or len(entry) != 2
        or not isinstance(entry[0], str)
        or not isinstance(entry[1], str)
        for entry in raw_lanes
    ):
        raise ValueError("Roadmap lanes must be [code, name] string pairs")
    lanes = {code.strip(): name.strip() for code, name in raw_lanes}
    steps = data["steps"]
    done_ids = {
        step["id"].strip()
        for step in steps
        if isinstance(step, dict)
        and isinstance(step.get("id"), str)
        and _is_done_status(str(step.get("status") or "").strip())
    }
    items = []
    seen_ids = set()
    for step in steps:
        if not isinstance(step, dict):
            raise ValueError("Each roadmap step must be a JSON object")
        raw_id = step.get("id")
        raw_title = step.get("title")
        step_id = raw_id.strip() if isinstance(raw_id, str) else ""
        title = raw_title.strip() if isinstance(raw_title, str) else ""
        needs = step.get("needs", [])
        after = step.get("after", [])
        if (
            not step_id
            or not title
            or not isinstance(needs, list)
            or not isinstance(after, list)
            or any(not isinstance(d, str) or not d.strip() for d in (*needs, *after))
        ):
            raise ValueError("Roadmap step has invalid id, title, or dependencies")
        if step_id in seen_ids:
            raise ValueError(f"Duplicate roadmap step id: {step_id}")
        seen_ids.add(step_id)
        lane_code = str(step.get("lane") or "").strip()
        lane = f"{lane_code} · {lanes[lane_code]}" if lane_code in lanes else lane_code
        deps = [d.strip() for d in needs]
        follow = [d.strip() for d in after]
        raw_status = str(step.get("status") or "").strip()
        if _is_done_status(raw_status):
            status = "complete"
        elif raw_status in ("in progress", "waiting for Lee", "conditional"):
            status = raw_status
        elif raw_status == "open":
            status = "ready" if all(d in done_ids for d in deps) else "waiting"
        else:
            status = raw_status
        items.append(
            {
                "id": step_id,
                "title": title,
                "lane": lane,
                "deps": deps,
                "after": follow,
                "status": status,
                "item": str(step.get("item") or "").strip(),
                "evidence": str(step.get("text") or "").strip(),
                "ref": "docs/NEXT_STEPS.md",
            }
        )
    return items


def atomic(path, text):
    with tempfile.NamedTemporaryFile(
        mode="w", encoding="utf-8", dir=path.parent, delete=False
    ) as tmp:
        tmp.write(text)
    os.replace(tmp.name, path)


def inspect_code(rev):
    # Only display committed source. Working-tree contents can include private material.
    log = git("log", "-1", "--format=%H%x09%s", rev, "--", "src", "include").strip()
    if not log:
        return None
    sha, title = log.split("\t", 1)
    patch = git(
        "show",
        "--format=",
        "--no-ext-diff",
        "--no-color",
        "-U1",
        sha,
        "--",
        "src",
        "include",
    )
    files = re.split(r"(?m)^diff --git ", patch)
    for diff in files[1:]:
        path = re.search(r"^\+\+\+ b/(.+)$", diff, re.MULTILINE)
        if path and "\n@@" in diff:
            hunk = diff[diff.index("\n@@") + 1 :].splitlines()
            return {"sha": sha, "title": title, "path": path[1], "lines": hunk[:9]}
    return None


def snapshot(previous, cache, pinned=None):
    data = dict(previous or {})
    errors = []

    def read(key, fn):
        try:
            value = fn()
            data[key] = value
            data.setdefault("observed", {})[key] = utc()
            return True
        except (
            OSError,
            RuntimeError,
            ValueError,
            KeyError,
            IndexError,
            subprocess.SubprocessError,
        ) as exc:
            errors.append(f"{key}: {exc}")
            return False

    data["observed"] = dict(data.get("observed", {}))

    def pulls():
        entries = []
        page = 1
        while True:
            batch = api(f"pulls?state=open&sort=created&per_page=100&page={page}")
            entries.extend(batch)
            if len(batch) < 100:
                break
            page += 1
        return [
            {
                "id": p["number"],
                "title": p["title"],
                "draft": p["draft"],
                "head": p["head"]["sha"],
                "branch": p["head"]["ref"],
                "updated": p["updated_at"],
            }
            for p in sorted(entries, key=lambda p: p["updated_at"], reverse=True)
        ]

    read("pulls", pulls)
    read(
        "activity",
        lambda: [
            {
                "sha": c["sha"],
                "title": c["commit"]["message"].splitlines()[0],
                "when": c["commit"]["committer"]["date"],
            }
            for c in api("commits?sha=main&per_page=8")
        ],
    )
    main = (data.get("activity") or [{}])[0].get("sha")
    if pinned:
        rev, branch = pinned
    else:
        rev = main or git("rev-parse", "HEAD").strip()
        branch = "main" if main else git("branch", "--show-current").strip()

    def plans():
        if cache.get("revision") != rev:
            plan = plan_items(text_at(rev, "docs/PLAN.md"))
            road = roadmap_items(text_at(rev, "docs/NEXT_STEPS.html"))
            cache.update(
                revision=rev,
                plans={"sha": rev, "branch": branch, "plan": plan, "roadmap": road},
            )
        return cache["plans"]

    read("plans", plans)

    def ci():
        runs = api("actions/workflows/ci.yml/runs?branch=main&event=push&per_page=1")[
            "workflow_runs"
        ]
        if not runs:
            return None
        run = runs[0]
        ident = (run["id"], run["run_attempt"])
        if run["status"] == "completed" and cache.get("ci_id") == ident:
            return cache["ci"]
        jobs = api(
            f"actions/runs/{run['id']}/attempts/{run['run_attempt']}/jobs?per_page=100"
        )["jobs"]
        result = {
            "sha": run["head_sha"],
            "url": run["html_url"],
            "status": run["status"],
            "when": run["updated_at"],
            "current": run["head_sha"] == main,
            "jobs": [
                {
                    "name": j["name"],
                    "status": j["conclusion"] or j["status"],
                    "url": j["html_url"],
                }
                for j in jobs
            ],
        }
        if run["status"] == "completed":
            cache.update(ci_id=ident, ci=result)
        return result

    read("ci", ci)
    if data.get("ci"):
        data["ci"]["current"] = data["ci"]["sha"] == main

    def local():
        head = git("rev-parse", "HEAD").strip()
        dirty = len(
            git("status", "--porcelain=v1", "--untracked-files=normal").splitlines()
        )
        if cache.get("local_head") != head:
            paths = git(
                "ls-tree", "-r", "--name-only", head, "--", "src", "include"
            ).splitlines()
            paths = [p for p in paths if p.endswith((".cpp", ".hpp", ".h", ".c"))]
            total = sum(len(git("show", f"{head}:{p}").splitlines()) for p in paths)
            cache.update(
                local_head=head, loc=total, files=len(paths), code=inspect_code(head)
            )
        return {
            "head": head,
            "branch": git("branch", "--show-current").strip(),
            "dirty": dirty,
            "loc": cache["loc"],
            "files": cache["files"],
            "code": cache["code"],
        }

    read("local", local)
    data.update(checked=utc(), errors=errors, repository=REPO)
    return data


def publish(dest, data, interval):
    payload = json.dumps(
        dict(data, interval=interval), ensure_ascii=True, separators=(",", ":")
    ).replace("<", "\\u003c")
    page = dest / "index.html"
    template = TEMPLATE.read_text(encoding="utf-8")
    html, count = re.subn(r"/\* INITIAL_DATA \*/\s*null", lambda _: payload, template)
    if count != 1:
        raise ValueError("Dashboard template requires one initial state marker")
    atomic(page, html)
    atomic(dest / "state.js", "window.receiveHyperRoute(" + payload + ");\n")


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--output", type=Path, required=True)
    parser.add_argument("--interval", type=int, default=120)
    parser.add_argument("--once", action="store_true")
    args = parser.parse_args()
    if args.interval < 30:
        parser.error("Use an interval of at least 30 seconds")
    dest = args.output.resolve()
    if dest == ROOT or ROOT in dest.parents:
        parser.error("Choose a private output directory outside the checkout")
    dest.mkdir(parents=True, exist_ok=True)
    page = dest / "index.html"
    if page.exists() and "data-hyperroute-dashboard" not in page.read_text(
        encoding="utf-8"
    ):
        parser.error("An unrelated index.html already exists in the output folder")
    # A process lock is automatically released even after an interrupted publisher.
    with (dest / ".publisher.lock").open("a+b") as lock:
        lock.seek(0)
        if os.name == "nt":
            import msvcrt

            msvcrt.locking(lock.fileno(), msvcrt.LK_NBLCK, 1)
        else:
            import fcntl

            fcntl.flock(lock, fcntl.LOCK_EX | fcntl.LOCK_NB)
        if (dest / "STOP").exists():
            parser.error("Remove the STOP file to restart this dashboard")
        data, cache = {}, {}
        sidecar = dest / "state.js"
        if sidecar.exists():
            try:
                old = sidecar.read_text(encoding="utf-8")
                data = json.loads(
                    old.removeprefix("window.receiveHyperRoute(").removesuffix(");\n")
                )
            except (ValueError, OSError):
                pass
        while True:
            data = snapshot(data, cache)
            publish(dest, data, args.interval)
            print(
                f"{data['checked']} {page} | {len(data['errors'])} source errors",
                flush=True,
            )
            if args.once:
                return
            for _ in range(args.interval):
                if (dest / "STOP").exists():
                    return
                time.sleep(1)


if __name__ == "__main__":
    main()
