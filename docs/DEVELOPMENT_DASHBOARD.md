# Development dashboard

The dashboard shows live project metrics, both dependency graphs, main CI jobs and recent activity. The numbered plan comes from `docs/PLAN.md`. The roadmap steps come from the reviewed data in `docs/NEXT_STEPS.html`, the queue of work that [the next steps](NEXT_STEPS.md) lists. Select a node to see its prerequisites and successors, or choose **Show full graph**. Dashed edges show scheduling order. A plan status changes when the underlying plan changes.

## On the PC

From the repository, run the publisher with Python 3.10 or later, Git, and GitHub CLI signed in with read access to HyperRoute.

```powershell
python tools/dev_dashboard.py --output D:/hr-analysis/hyperroute-dashboard --interval 120
```

Open `index.html` from that output directory. The publisher checks GitHub every two minutes and the page reads the local snapshot every 30 seconds. It shows the plan and the roadmap steps as they are at the newest commit of `main`, the local checkout's branch and committed source, and the latest main CI result with its revision. On a failed poll it retains the last successful observation and identifies the stale source. To stop a background publisher, create an empty `STOP` file in the output directory. Remove that file before restarting.

## On Cloudflare

The **Publish development dashboard** GitHub Action rebuilds from current `main` after each merge, after main CI completes and twice an hour. A manual run on `main` also publishes. The deployed snapshot shows its revision and publication time. Open pages poll for a new publication every 30 seconds. The hosted view includes plan titles, status, dependencies, CI, PR numbers and source counts. Source diffs, PR descriptions, commit messages and workstation files stay local.

Production uses the dedicated `faradyne-hyperroute` Cloudflare Worker with static assets. Access the opaque path shared by the coordinator. Anyone holding the URL can read it. The dashboard sends search-engine exclusion headers and the site root returns 404.

GitHub repository secrets are `CLOUDFLARE_ACCOUNT_ID`, `CLOUDFLARE_API_TOKEN` (Workers Scripts edit for the target account), and `HYPERROUTE_DASHBOARD_PATH` (24–64 lowercase letters or digits). A fresh directory under the runner temp directory holds each build. Credentials never enter the assets.
