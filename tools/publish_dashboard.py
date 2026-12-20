# SPDX-License-Identifier: AGPL-3.0-or-later
# Copyright (C) 2026 Lee Farrand
"""Build the dashboard assets for the Cloudflare Worker."""

import argparse
import json
import os
import re
from pathlib import Path

from dev_dashboard import git, publish, snapshot


def hosted_data(data):
    """Publish plan labels and counts. Free text and local diffs stay on the PC."""
    if data["errors"]:
        raise ValueError(
            "Incomplete snapshot: " + ", ".join(e.split(":")[0] for e in data["errors"])
        )
    plans = data["plans"]
    local = data["local"]
    code = local.get("code")

    def activity_title(commit):
        match = re.search(r"\(#(\d+)\)$", commit["title"])
        return f"Merged PR #{match[1]}" if match else "Main branch commit"

    return {
        "repository": data["repository"],
        "checked": data["checked"],
        "hosted": True,
        "errors": [],
        "plans": dict(
            branch=plans["branch"],
            sha=plans["sha"],
            **{
                kind: [
                    {
                        k: row[k]
                        for k in ("id", "title", "lane", "deps", "after", "status", "item")
                        if k in row
                    }
                    for row in plans[kind]
                ]
                for kind in ("plan", "roadmap")
            },
        ),
        "local": {
            "head": local["head"],
            "branch": plans["branch"],
            "loc": local["loc"],
            "files": local["files"],
            "code": {"sha": code["sha"], "title": "Latest router source change"}
            if code
            else None,
        },
        "ci": data["ci"],
        "pulls": [
            {"id": p["id"], "draft": p["draft"], "title": ""} for p in data["pulls"]
        ],
        "activity": [
            {"sha": c["sha"], "when": c["when"], "title": activity_title(c)}
            for c in data["activity"]
        ],
    }


def build(output, slug):
    if not re.fullmatch(r"[a-z0-9]{24,64}", slug):
        raise ValueError(
            "HYPERROUTE_DASHBOARD_PATH requires 24 to 64 lowercase letters or digits"
        )
    # Never upload an existing directory with unrelated or stale files in it.
    output.mkdir(parents=True, exist_ok=True)
    if any(output.iterdir()):
        raise ValueError("Choose a fresh, empty build directory")
    site = output / "assets"
    dest = site / slug
    dest.mkdir(parents=True)
    revision = git("rev-parse", "HEAD").strip()
    branch = (
        os.environ.get("GITHUB_REF_NAME")
        or git("branch", "--show-current").strip()
        or revision[:8]
    )
    data = hosted_data(snapshot({}, {}, pinned=(revision, branch)))
    publish(dest, data, 30)
    (site / "404.html").write_text(
        "<!doctype html><title>Page unavailable</title><h1>Page unavailable</h1>",
        encoding="utf-8",
    )
    (site / "robots.txt").write_text("User-agent: *\nDisallow: /\n", encoding="utf-8")
    (site / "_headers").write_text(
        "/*\n  X-Robots-Tag: noindex, nofollow, noarchive\n  Cache-Control: no-store\n  Referrer-Policy: no-referrer\n  X-Content-Type-Options: nosniff\n",
        encoding="utf-8",
    )
    config = {
        "name": "faradyne-hyperroute",
        "compatibility_date": "2025-09-01",
        "workers_dev": True,
        "preview_urls": False,
        "assets": {"directory": "./assets", "not_found_handling": "404-page"},
    }
    (output / "wrangler.json").write_text(
        json.dumps(config, indent=2), encoding="utf-8"
    )
    print(
        f"Built {len(data['plans']['plan'])} plan items and {len(data['plans']['roadmap'])} roadmap steps at {revision[:8]}"
    )


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--output", required=True, type=Path)
    build(
        parser.parse_args().output.resolve(),
        os.environ.get("HYPERROUTE_DASHBOARD_PATH", ""),
    )
