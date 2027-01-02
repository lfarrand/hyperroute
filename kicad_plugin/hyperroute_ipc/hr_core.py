# SPDX-License-Identifier: AGPL-3.0-or-later
# Copyright (C) 2026 Lee Farrand
"""The KiCad IPC plugin actions (KiCad 9 and later; see plugin.json).

  routing_settings        edit the plan, compare routes or inspect the selected pair
  route_unrouted          route every connection the board lacks
  route_guided_net        preview the corridor and route the selected net along a User.* guide
  route_selected_nets     route only the nets of the selection (--only-nets)
  reroute_selected_parts  after moving parts: drop their dangling tracks and route their nets
                          (--only-parts, --drop-dangling)
  explain_unrouted        route nothing on the board; list what would stay unrouted and what
                          is in the way (--explain-unrouted); choosing a row locates the connection

Each one: asks KiCad to save a copy of the board as it stands in the editor (the user's file is
not written), exports a DSN from the copy (hr_bridge.py, with native I/O if needed:
KiCad 10's API cannot export), runs hyperroute with a progress window, and applies the
difference between the session and the DSN to the open board as one commit, which is one undo
step. Cancel stops the router and keeps what it had routed.

Environment: HYPERROUTE (the router binary), HYPERROUTE_ARGS (extra router options),
HYPERROUTE_KICAD_PYTHON (the bridge interpreter), HYPERROUTE_UI=none (no windows),
HYPERROUTE_PREVIEW=1|0 (open route preview before applying; default on for interactive UIs),
HYPERROUTE_KEEP=1 (keep the working folder), HYPERROUTE_WORKDIR (use this folder and keep it).
"""
import hashlib
import json
import os
import shutil
import subprocess
import sys
import tempfile
import threading
import time

HERE = os.path.dirname(os.path.realpath(__file__))  # realpath: works when the folder is a symlink
for _cand in (HERE, os.path.join(HERE, "..", "..", "tools")):
    if os.path.exists(os.path.join(_cand, "kicad_roundtrip.py")):
        sys.path.insert(0, os.path.abspath(_cand))
        break

import kicad_roundtrip as rt  # noqa: E402
import session_copper  # noqa: E402

import guide_path  # noqa: E402
import hr_bridge  # noqa: E402
import hr_kicad  # noqa: E402
import hr_ui  # noqa: E402
import open_connection_locator as connections  # noqa: E402
import pad_explain  # noqa: E402
import plugin_tabs  # noqa: E402
import route_preview  # noqa: E402


ACTIONS = {
    "route_unrouted": "Route unrouted",
    "route_selected_nets": "Route selected nets",
    "reroute_selected_parts": "Re-route selected parts",
    "explain_unrouted": "Explain unrouted",
    "route_guided_net": "Route guided net",
    "routing_settings": "Routing settings",
    "open_copilot": "Open Copilot",
}
DEFAULT_TIME_LIMIT_S = "300"
EXPLAIN_COLUMNS = connections.COLUMNS


class Problem(Exception):
    """Something the user is told in a message box; the board is left as it was."""


# --- the bridge interpreter -----------------------------------------------------

def python_candidates(env, kicad_cli=None, platform=None, executable=None, base_executable=None):
    """Interpreters that may be able to import KiCad's `pcbnew`, most likely first, without
    duplicates:
      1. $HYPERROUTE_KICAD_PYTHON, when set;
      2. the interpreter the plugin's virtual environment was made from: KiCad's own Python on
         Windows and macOS, the system's on Linux;
      3. this interpreter;
      4. the Python that ships beside KiCad's programs (found through kicad-cli's path);
      5. the usual places: /usr/bin/python3, KiCad's install folder on Windows and macOS."""
    platform = sys.platform if platform is None else platform
    executable = sys.executable if executable is None else executable
    base_executable = getattr(sys, "_base_executable", None) if base_executable is None else base_executable
    cands = [env.get("HYPERROUTE_KICAD_PYTHON", ""), base_executable or "", executable or ""]
    if kicad_cli:
        folder = os.path.dirname(kicad_cli)
        if platform == "win32":
            cands.append(os.path.join(folder, "python.exe"))
        elif platform == "darwin":
            # KiCad.app/Contents/MacOS/kicad-cli -> KiCad.app/Contents/Frameworks/Python.framework
            cands.append(os.path.join(os.path.dirname(folder), "Frameworks", "Python.framework", "Versions",
                                      "Current", "bin", "python3"))
        else:
            cands.append(os.path.join(folder, "python3"))
    if platform == "win32":
        program_files = env.get("ProgramFiles", r"C:\Program Files")
        cands += [os.path.join(program_files, "KiCad", v, "bin", "python.exe") for v in ("10.0", "9.0")]
    elif platform == "darwin":
        cands.append("/Applications/KiCad/KiCad.app/Contents/Frameworks/Python.framework/Versions/Current/bin/python3")
    else:
        cands.append("/usr/bin/python3")
    out = []
    for c in cands:
        if c and c not in out:
            out.append(c)
    return out


def _run_cancellable_export(cmd, cancel_event, timeout=600, popen=None):
    """Drain both pipes while the worker checks for Cancel."""
    cancel_event = cancel_event or threading.Event()
    flags = subprocess.CREATE_NO_WINDOW if os.name == "nt" else 0
    proc = (popen or subprocess.Popen)(
        cmd, stdout=subprocess.PIPE, stderr=subprocess.PIPE, text=True, creationflags=flags
    )
    deadline = time.monotonic() + timeout
    try:
        while not cancel_event.is_set():
            remaining = deadline - time.monotonic()
            if remaining <= 0:
                raise subprocess.TimeoutExpired(cmd, timeout)
            try:
                out, err = proc.communicate(timeout=min(0.05, remaining))
            except subprocess.TimeoutExpired:
                continue
            return subprocess.CompletedProcess(cmd, proc.returncode, out, err)
        raise Problem("Cancelled while exporting the board: nothing was changed.")
    finally:
        if proc.returncode is None:
            proc.kill()
            proc.communicate()


def export_dsn(board_copy, dsn, candidates, runner=None, bridge=None, cancel_event=None, popen=None):
    """Export with the first available interpreter. Report all failures."""
    use_cancellable_popen = runner is None and cancel_event is not None
    runner = rt.run_hidden if runner is None else runner
    bridge = os.path.join(HERE, "hr_bridge.py") if bridge is None else bridge
    tried = []
    for python in candidates:
        if cancel_event is not None and cancel_event.is_set():
            raise Problem("Cancelled while exporting the board: nothing was changed.")
        cmd = [python, bridge, "export", board_copy, dsn]
        try:
            if use_cancellable_popen:
                done = _run_cancellable_export(cmd, cancel_event, popen=popen)
            else:
                done = runner(cmd, capture_output=True, text=True, timeout=600)
        except Problem:
            raise
        except (OSError, subprocess.SubprocessError) as e:
            tried.append("%s: %s" % (python, e))
            continue
        if cancel_event is not None and cancel_event.is_set():
            raise Problem("Cancelled while exporting the board: nothing was changed.")
        if done.returncode == 0:
            try:
                return json.loads(done.stdout.strip().splitlines()[-1])["pour_nets"], python
            except (ValueError, IndexError, KeyError, TypeError):
                raise Problem("The DSN export printed something unexpected:\n%s" % done.stdout[-500:])
        if done.returncode != hr_bridge.NO_PCBNEW:
            raise Problem("Exporting the board failed (%s):\n%s" % (python, (done.stderr or "")[-1500:]))
        tried.append("%s: no pcbnew module" % python)
    raise Problem("No Python interpreter could run the export bridge."
                  "\nSet HYPERROUTE_KICAD_PYTHON to KiCad's own "
                  "Python. Tried:\n  " + "\n  ".join(tried or ["nothing"]))


def export_dsn_async(board_copy, dsn, candidates, progress, *, runner=None, bridge=None, poll_s=0.05, popen=None):
    """Run DSN export on a background worker thread while pumping the progress dialog on the
    main (wx) thread so repaints and Cancel stay responsive on large boards."""
    cancel_event = threading.Event()
    done_event = threading.Event()
    outcome = {"result": None, "error": None}

    def _worker():
        try:
            outcome["result"] = export_dsn(
                board_copy,
                dsn,
                candidates,
                runner=runner,
                bridge=bridge,
                cancel_event=cancel_event,
                popen=popen,
            )
        except BaseException as exc:
            outcome["error"] = exc
        finally:
            done_event.set()

    worker = threading.Thread(target=_worker, name="hyperroute-dsn-export", daemon=True)
    worker.start()
    wait_s = max(0.005, float(poll_s)) if poll_s and poll_s > 0 else 0.005
    try:
        while True:
            if not progress.pump():
                cancel_event.set()
            if done_event.wait(timeout=wait_s):
                break
    finally:
        if not done_event.is_set():
            cancel_event.set()
        worker.join()
    if cancel_event.is_set():
        raise Problem("Cancelled while exporting the board: nothing was changed.")
    if outcome["error"] is not None:
        raise outcome["error"]
    return outcome["result"]


# --- pure helpers ------------------------------------------------------------------------

def _strip_guide_flags(extra):
    """Remove --guide-layer and --guide-mode from extra args when the guided action supplies them."""
    out = []
    items = list(extra or ())
    i = 0
    while i < len(items):
        tok = items[i]
        if tok in ("--guide-layer", "--guide-mode"):
            i += 2
            continue
        if tok.startswith("--guide-layer=") or tok.startswith("--guide-mode="):
            i += 1
            continue
        out.append(tok)
        i += 1
    return out


def router_args(action, nets, refs, workdir, extra, *, guide_pcb=None, guide_layer=None, guide_mode="soft", autoroute=False, plan_path=None, plan_report=None):
    """The router options of an action. Net and part names go through @files, one name per
    line, so a name with a comma in it stays one name."""
    args = []
    tail = list(extra)
    if action == "route_selected_nets":
        args += ["--only-nets", "@" + _write_list(os.path.join(workdir, "nets.txt"), nets)]
    elif action == "route_guided_net":
        args += ["--only-nets", "@" + _write_list(os.path.join(workdir, "nets.txt"), nets)]
        if guide_pcb:
            args += ["--pcb-in", guide_pcb]
        if guide_layer:
            args += ["--guide-layer", guide_layer, "--guide-mode", guide_mode]
        tail = _strip_guide_flags(tail)
    elif action == "reroute_selected_parts":
        args += ["--only-parts", "@" + _write_list(os.path.join(workdir, "parts.txt"), refs), "--drop-dangling"]
    elif action == "explain_unrouted":
        args += ["--explain-unrouted"]
    if plan_path:
        args += ["--plan", plan_path]
    elif autoroute:
        args.append("--autoroute")
    if plan_report and (plan_path or autoroute):
        args += ["--plan-report", plan_report]
    if "--time-limit-s" not in tail:
        args += ["--time-limit-s", DEFAULT_TIME_LIMIT_S]
    return args + tail


def _write_list(path, names):
    with open(path, "w", encoding="utf-8") as f:
        f.write("".join(n + "\n" for n in sorted(names)))
    return path


def progress_text(p):
    """One line for the progress window: the phase, and during negotiation the pass and the
    number of nets still in conflict."""
    if p.get("pass"):
        return "Negotiation pass %d: %d nets in conflict" % (p["pass"], p.get("nets_in_conflict", 0))
    return "Phase: %s" % p.get("progress", "")


def result_text(report, created, removed, notes, has_pours):
    lines = [rt.summary(report), "", "Added %d tracks and vias, removed %d." % (created, removed)]
    if created or removed:  # nothing changed makes no undo step: an Undo would take the user's last edit
        lines.append("One Undo takes all of it back.")
    if has_pours and (created or removed):
        lines.append("Press B to refill the copper pours (a refill is its own undo step, so it is left to you).")
    if report.get("existing_violations"):
        lines.append("%d existing tracks break a clearance rule (see the user guide, existing_violations)."
                     % len(report["existing_violations"]))
    if report.get("guide_departure_report"):
        lines += ["", guide_path.format_departure_report_text(report["guide_departure_report"])]
    if notes:
        lines += ["", "Notes:"] + ["  " + n for n in notes[:10]]
        if len(notes) > 10:
            lines.append("  ... and %d more" % (len(notes) - 10))
    return "\n".join(lines)


def bring_rules(original, copy):
    """Put the project's rule files next to the saved copy: KiCad's "save a copy" writes the
    project file but not the custom rules (.kicad_dru)."""
    if not original:
        return
    src, dst = os.path.splitext(original)[0], os.path.splitext(copy)[0]
    for ext, always in ((".kicad_dru", True), (".kicad_pro", False)):
        if os.path.exists(src + ext) and (always or not os.path.exists(dst + ext)):
            shutil.copyfile(src + ext, dst + ext)


def should_preview(ui, env):
    """Whether routing actions inspect a preview before applying copper to the live board.

    Interactive UIs (supports_preview=True, e.g. WxUi) preview by default; non-interactive UIs
    (LogUi / HYPERROUTE_UI=none) apply directly unless HYPERROUTE_PREVIEW=1 is set explicitly.
    """
    flag = (env.get("HYPERROUTE_PREVIEW") or "").strip().lower()
    if flag in ("0", "false", "no", "off"):
        return False
    if flag in ("1", "true", "yes", "on"):
        return True
    return bool(getattr(ui, "supports_preview", False))


# --- the flow ----------------------------------------------------------------------------

def _merge_native_zone_changes(before_pcb_path, after_pcb_path, changes):
    """Append native copper zone additions/removals from `--pcb-out` into `changes`."""
    if not after_pcb_path:
        return changes
    if not os.path.isfile(after_pcb_path):
        raise Problem("The router did not write the requested board file %s." % after_pcb_path)
    with open(before_pcb_path, encoding="utf-8") as f:
        before_text = f.read()
    with open(after_pcb_path, encoding="utf-8") as f:
        after_text = f.read()
    zdiff = hr_kicad.diff_native_zones(before_text, after_text)
    if zdiff["add"] or zdiff["remove"]:
        merged = dict(changes)
        merged["add"] = list(changes.get("add") or ()) + list(zdiff["add"])
        merged["remove"] = list(changes.get("remove") or ()) + list(zdiff["remove"])
        return merged
    return changes


def _action_selection(action, live, extra=()):
    nets, refs = set(), set()
    guide = None
    if action in ("route_selected_nets", "reroute_selected_parts"):
        nets, refs = live.selection()
        if action == "route_selected_nets" and not nets:
            raise Problem("Select pads, tracks or parts first: their nets are routed.")
        if action == "reroute_selected_parts" and not refs:
            raise Problem("Select the parts you moved first.")
    elif action == "route_guided_net":
        nets, refs = live.selection()
        graphics = live.selected_graphics() if callable(getattr(live, "selected_graphics", None)) else []
        try:
            gmode = guide_path.guide_mode_from_extra(extra)
            guide = guide_path.validate_guide_selection(nets, graphics, mode=gmode)
        except guide_path.GuideSelectionError as e:
            raise Problem(str(e))
    return nets, refs, guide


_worker_client = None


def _run_with_cancel(cmd, progress, cancel_file, poll_s, env, kind):
    def cancel_unless(keep_going):
        if not keep_going and not os.path.exists(cancel_file):
            open(cancel_file, "w").close()

    if env.get("HYPERROUTE_WORKER") == "1" and kind == "hyperroute":
        from worker_client import WorkerClient, WorkerError

        global _worker_client
        try:
            if _worker_client is None or _worker_client.executable != cmd[0]:
                if _worker_client is not None:
                    _worker_client.shutdown()
                _worker_client = WorkerClient(cmd[0])
            client = _worker_client
            client.start()

            def pump():
                cancel_unless(progress.pump())
                if os.path.exists(cancel_file):
                    client.cancel()

            # Keep the full CLI report, project rules and plugin options. The
            # document API supplies a smaller report for editor previews.
            result = client.run_job(cmd[1:] + ["--cancel-file", cancel_file],
                                    progress=lambda event: pump(), tick=pump)
            return result["exit_code"], result.get("error") or client.stderr_tail.decode("utf-8", "replace")
        except (WorkerError, OSError, subprocess.SubprocessError, ValueError) as exc:
            raise Problem("HyperRoute worker failed. Check the output files before you retry.\n" + str(exc)) from exc

    return rt.run_router(cmd + ["--cancel-file", cancel_file],
                         lambda p: cancel_unless(progress.update(progress_text(p))),
                         tick=lambda: cancel_unless(progress.pump()), poll_s=poll_s)


def _portfolio_sessions(report):
    """Pair each session with its own figures. Never attribute the winner's diagnostics to a variant."""
    rows = report.get("portfolio_pareto", {}).get("frontier", [])
    if not rows or report.get("ok") is False:
        raise Problem("No verified portfolio sessions are available. The board is unchanged.")
    for row in rows:
        text = row["ses"]
        if hashlib.sha256(text.encode("utf-8")).hexdigest() != row["ses_sha256"]:
            raise Problem("A portfolio session does not match its digest. The board is unchanged.")
        label = "#%d%s · %d open · %d vias · %d nm" % (
            row["attempt_index"], " (automatic)" if row["is_default_selection"] else "",
            row["open_connections"], row["via_count"], row["total_length_nm"],
        )
        summary = {k: report[k] for k in ("seconds", "rule_notes", "off_board_pads",
                                           "connections_off_board", "pins_not_found") if k in report}
        summary.update({k: v for k, v in row.items() if k != "ses"})
        summary["connections_routed"] = row["connections"] - row["open_connections"]
        yield label, text, summary


def run(
    action,
    live,
    ui,
    env,
    workdir,
    runner=None,
    poll_s=0.1,
    preview_builder=None,
    *,
    settings=None,
    autoroute=False,
    plan_path=None,
    popen=None,
):
    """One action on the open board. Returns the router's exit code (0 or 2). Raises Problem
    for anything the user has to be told; the board is then unchanged."""
    router = rt.find_router(HERE, env)
    if not router:
        raise Problem("hyperroute was not found. Put it in the plugin's bin/ folder, on the PATH, or set "
                      "HYPERROUTE to its path.")
    extra = rt.split_command(env.get("HYPERROUTE_ARGS", ""))
    nets, refs, guide = (set(), set(), None) if settings is not None else _action_selection(action, live, extra)
    original = live.path()
    name = os.path.splitext(os.path.basename(original))[0] if original else "board"
    if original and rt.same_file(os.path.dirname(original) or ".", workdir):
        # The copy would be the user's own file, and the working files would replace theirs.
        raise Problem("The working folder (HYPERROUTE_WORKDIR) is the board's own folder: the copy would "
                      "overwrite your board. Give a folder of its own.")
    if guide is not None:
        corridor_preview = guide_path.build_corridor_preview(guide, board_name=name)
        corridor_ctrl = guide_path.GuideCorridorPreviewController(corridor_preview)
        if callable(getattr(ui, "corridor_preview", None)):
            ui.corridor_preview(corridor_ctrl)
        else:
            corridor_ctrl.start()
        if corridor_ctrl.status != "start":
            return 2
    use_preview = action != "explain_unrouted" and should_preview(ui, env)
    if use_preview:
        # Two plugin processes can use the same work folder.
        workdir = tempfile.mkdtemp(prefix="preview-", dir=workdir)
    copy = os.path.join(workdir, name + ".kicad_pcb")
    dsn, ses, report_path = (os.path.join(workdir, name + ext) for ext in (".dsn", ".ses", ".route.json"))
    guide_pcb = os.path.join(workdir, name + ".guide.kicad_pcb") if guide is not None else None
    cancel_file = os.path.join(workdir, "cancel")
    for stale in [dsn, ses, report_path, cancel_file] + ([guide_pcb] if guide_pcb else []):
        if os.path.exists(stale):
            os.remove(stale)

    initial_state = controller = None
    pareto_candidates = []
    eff_autoroute = bool(autoroute or (env.get("HYPERROUTE_AUTOROUTE") or "").strip().lower() in ("1", "true", "yes"))
    eff_plan_path = plan_path or (env.get("HYPERROUTE_PLAN") or "").strip() or None
    pcb_out = None
    progress = ui.progress("HyperRoute: " + ACTIONS[action])

    def step(text):
        if not progress.update(text):
            raise Problem("Cancelled before routing started: nothing was changed.")

    def inputs():
        args = rt.split_command(env.get("HYPERROUTE_ARGS", ""))
        if eff_plan_path:
            args += ["--plan", os.fspath(eff_plan_path)]
        return route_preview.routing_inputs(args, [action, sorted(nets), sorted(refs), eff_autoroute])

    try:
        step("Saving a copy of the board")
        if settings is not None:
            effective = plugin_tabs.PluginTabSettings.from_dict(settings.to_dict())
            if eff_plan_path and not effective.log_plan.plan_path:
                effective.log_plan.plan_path = eff_plan_path
            if eff_autoroute and not effective.log_plan.plan_path:
                effective.auto.single_verdict = True
            request = plugin_tabs.build_preview_request(
                effective, original, action=action, live=live, workdir=workdir, copy_path=copy,
            )
            initial_state = request["initial_state"]
            before = initial_state["board_fingerprint"]
            pcb_out = request["pcb_out"]
            if pcb_out and os.path.lexists(pcb_out):
                os.remove(pcb_out)
        else:
            generation = route_preview.edit_generation(live) if use_preview else None
            before = live.fingerprint()
            live.save_copy(copy)
            if use_preview:
                initial_state = route_preview.begin_preview(
                    live, inputs=inputs, original_path=original, copy_path=copy,
                    board_fingerprint=before, initial_generation=generation,
                )
            bring_rules(original, copy)
            if guide is not None:
                guide_path.write_guide_pcb(copy, guide_pcb, guide)
        step("Exporting the board")
        kicad_cli = live.kicad_binary("kicad-cli")
        candidates = python_candidates(env, kicad_cli)
        pour_nets, kicad_python = export_dsn_async(
            copy, dsn, candidates, progress, runner=runner, poll_s=poll_s, popen=popen
        )
        if settings is not None:
            # The request already includes the selection, project rules and a copy of the plan.
            # router_command supplies the first four arguments and the report path.
            tab_args = request["cli_args"][4:]
            if effective.log_plan.report_path:
                report_path = effective.log_plan.report_path
                idx = tab_args.index("--report")
                del tab_args[idx:idx + 2]
            if "--plan" in tab_args or "--autoroute" in tab_args:
                tab_args += ["--plan-report", os.path.join(workdir, name + ".plan.report.json")]
            rule_notes = request["rule_notes"]
            rules = []
            act_args = router_args("route_unrouted", set(), set(), workdir, tab_args + extra)
        else:
            rule_notes = []
            rules = rt.project_rules(copy, rule_notes)
            plan_report = (
                os.path.join(workdir, name + ".plan.report.json")
                if (eff_autoroute or eff_plan_path)
                else None
            )
            act_args = router_args(
                action,
                nets,
                refs,
                workdir,
                extra,
                guide_pcb=guide_pcb,
                guide_layer=guide["layer"] if guide is not None else None,
                guide_mode=guide["mode"] if guide is not None else "soft",
                autoroute=eff_autoroute,
                plan_path=eff_plan_path,
                plan_report=plan_report,
            )
        rules += [a for net in pour_nets for a in ("--skip-net", net)]
        pareto = "--portfolio-pareto" in act_args
        if pareto and (not use_preview or pcb_out):
            raise Problem("Portfolio sessions need a DSN route with preview enabled and no native board output.")
        kind, cmd = rt.router_command(router, dsn, ses, report_path, rules, act_args + ["--progress"])
        if not progress.update("Routing"):
            open(cancel_file, "w").close()
        code, err = _run_with_cancel(cmd, progress, cancel_file, poll_s, env, kind)
        if code not in (0, 2) or not os.path.exists(ses):
            raise Problem("hyperroute exited with code %d.\n\n%s" % (code, err[-1500:]))
        with open(report_path, encoding="utf-8") as f:
            report = json.load(f)
        report["rule_notes"] = rule_notes
        # Stop before session conversion, including when ordinary previews are disabled.
        if "--preview-conflicts" in act_args or route_preview.is_conflict_preview(report):
            progress.close()
            progress = None
            draft = report.get("conflict_preview")
            if not isinstance(draft, dict):
                raise Problem("The router returned no conflict preview. The board is unchanged.")
            if "reason" in draft:
                ui.info(draft["reason"])
            else:
                ui.conflict_preview(route_preview.conflict_scene(draft))
            return code
        if action == "explain_unrouted":
            progress.close()
            progress = None
            if not report.get("unrouted_details"):
                ui.info("Nothing would be left unrouted.\n\n" + rt.summary(report))
            else:
                locator = connections.EditorLocator(report, copy)
                ui.table("HyperRoute: what would stay unrouted (%d rows; nothing was changed)" % len(locator.rows),
                         EXPLAIN_COLUMNS, locator.table_rows(), lambda i: locator.focus(i, live))
            return code
        with open(dsn, encoding="utf-8") as f:
            dsn_text = f.read()
        with open(ses, encoding="utf-8") as f:
            ses_text = f.read()

        def session_changes(ses_text, report):
            changes = session_copper.changes(dsn_text, ses_text)
            if guide is not None:
                report["guide_departure_report"] = guide_path.extract_guide_departure_report(
                    report, guide, changes=changes
                )
            return _merge_native_zone_changes(copy, pcb_out, changes)

        def build_controller(ses_text, report, preview_dir):
            changes = session_changes(ses_text, report)
            try:
                if preview_builder is not None:
                    artifacts = preview_builder(copy, changes, preview_dir, kicad_python, kicad_cli)
                else:
                    artifacts = route_preview.prepare_preview_via_bridge(
                        copy, changes, preview_dir, kicad_python, kicad_cli=kicad_cli, runner=runner
                    )
            except Exception as e:
                raise Problem("Could not prepare route preview; the board is unchanged.\n%s: %s"
                              % (type(e).__name__, e))
            if not stopped and not progress.pump():
                return None
            preview = route_preview.build_route_preview(
                name,
                action,
                artifacts["before_snapshot"],
                artifacts["after_snapshot"],
                before_drc=artifacts.get("before_drc"),
                after_drc=artifacts.get("after_drc"),
                reviewed_changes=changes,
                board_revision=initial_state["board_revision"],
                route_report=report,
                dsn_text=dsn_text,
                ses_text=ses_text,
                verification_errors=artifacts.get("verification_errors") or (),
                zones_refilled=artifacts.get("zones_refilled", True),
                zone_count_before=artifacts.get("zone_count_before", 0),
                zone_count_after=artifacts.get("zone_count_after", 0),
                pour_count=artifacts.get("pour_count", 0),
                before_board_path=artifacts.get("before_board_path"),
                after_board_path=artifacts.get("after_board_path"),
            )
            return route_preview.RoutePreviewController(
                preview,
                live=live,
                action=action,
                action_label=ACTIONS[action],
                initial_state=initial_state,
                reviewed_changes=changes,
                original_path=original,
                workdir=workdir,
                report=report,
            )

        if use_preview:
            stopped = os.path.exists(cancel_file)
            if not progress.update("Preparing route preview (refilling zones and running DRC)") and not stopped:
                return 2
            if pareto:
                default = 0
                for index, (label, session, summary) in enumerate(_portfolio_sessions(report)):
                    if summary["is_default_selection"]:
                        default = index
                    candidate = build_controller(session, summary, os.path.join(workdir, "preview-%d" % index))
                    if candidate is None:
                        return 2
                    pareto_candidates.append({"label": label, "controller": candidate})
                controller = route_preview.MultiCandidatePreviewController(pareto_candidates)
                controller.select_candidate(default)
            else:
                controller = build_controller(ses_text, report, os.path.join(workdir, "preview"))
                if controller is None:
                    return 2
            progress.close()
            progress = None
            ui.preview(controller)
            if controller.status == "applied" and controller.apply_result:
                if pareto:
                    report = controller.active_controller.report
                    code = 2 if report["open_connections"] else 0
                res = controller.apply_result
                ui.info(result_text(report, res["created"], res["removed"], res["notes"], live.has_pours()))
                return code
            return 2
        changes = session_changes(ses_text, report)
        progress.update("Adding the result to the board")
        if live.fingerprint() != before:
            raise Problem("The board was changed in KiCad while HyperRoute was routing, so the result "
                          "no longer fits it and was not added; the board is as you left it. Run the "
                          "action again on the board as it is now.")
        try:
            create, remove, notes = live.plan(changes)
            created, removed = live.apply(create, remove, "HyperRoute: " + ACTIONS[action])
        except Exception as e:
            undone = getattr(e, "rollback_error", None)
            if undone is not None:  # KiCad did not confirm the half-made commit was dropped
                raise Problem("The result could not be added to the board, and KiCad did not confirm that "
                              "what was already changed was taken back. Check the board (Edit > Undo may "
                              "be needed).\n%s: %s\nWhile taking it back: %s: %s"
                              % (type(e).__name__, e, type(undone).__name__, undone))
            raise Problem("The result could not be added to the board; it is unchanged.\n%s: %s"
                          % (type(e).__name__, e))
        progress.close()
        progress = None
        ui.info(result_text(report, created, removed, notes, live.has_pours()))
        return code
    finally:
        if controller is not None:
            if controller.status == "open":
                controller.discard()
        else:
            for entry in pareto_candidates:
                entry["controller"].discard()
        if initial_state is not None:
            route_preview.cancel_preview(live, initial_state)
        if progress is not None:
            progress.close()


def run_with_settings_tabs(live, ui, env, workdir, *, settings=None, runner=None, poll_s=0.1, preview_builder=None):
    """Open the interactive 8-tab settings dialog and invoke --autoroute, --plan, or preview."""
    original = live.path()
    init_settings = settings
    if init_settings is None:
        init_settings = plugin_tabs.load_project_settings(original) if original else plugin_tabs.PluginTabSettings()
    ctrl = plugin_tabs.PluginTabsController(init_settings, board_path=original)
    choice = ui.settings_tabs(ctrl)
    if choice == "cancelled":
        return 2
    action = plugin_tabs._SCOPE_TO_ACTION[ctrl.settings.route.incremental_scope]
    if choice == "pair":
        result = inspect_and_tune_selected_pair(live, ui, env, workdir, runner=runner)
        return 0 if result.status == "applied" else 2
    if choice == "compare":
        return run_multi_candidate_preview(
            action, live, ui, env, workdir,
            [{"label": "Default"}, {"label": "Autoroute", "autoroute": True}],
            runner=runner, poll_s=poll_s, preview_builder=preview_builder,
        )
    plan_file = None
    autoroute = choice == "autoroute"
    if choice == "plan":
        plan_file = ctrl.settings.log_plan.plan_path
        if not plan_file:
            plan_file = os.path.join(workdir, "active.plan.json")
            ctrl.save_routing_plan(plan_file)
    elif autoroute:
        ctrl.settings.log_plan.plan_path = ""
    env = dict(env, HYPERROUTE_PREVIEW="1", HYPERROUTE_PLAN="", HYPERROUTE_AUTOROUTE="")
    return run(
        action,
        live,
        ui,
        env,
        workdir,
        runner=runner,
        poll_s=poll_s,
        preview_builder=preview_builder,
        settings=ctrl.settings,
        autoroute=autoroute,
        plan_path=plan_file,
    )


def run_multi_candidate_preview(
    action,
    live,
    ui,
    env,
    workdir,
    candidate_specs,
    *,
    runner=None,
    poll_s=0.1,
    preview_builder=None,
    popen=None,
):
    """Route multiple named candidate configurations on one board copy and compare them side by
    side in a single preview session before applying at most one candidate in one undo step."""
    if "--preview-conflicts" in rt.split_command(env.get("HYPERROUTE_ARGS", "")):
        raise Problem("Run the read-only conflict preview separately from candidate comparison.")
    if not candidate_specs:
        raise Problem("At least one routing candidate is required for comparison.")
    router = rt.find_router(HERE, env)
    if not router:
        raise Problem("hyperroute was not found.")
    nets, refs, _guide = _action_selection(action, live)
    original = live.path()
    name = os.path.splitext(os.path.basename(original))[0] if original else "board"
    os.makedirs(workdir, exist_ok=True)
    workdir = tempfile.mkdtemp(prefix="compare-", dir=workdir)
    copy_path = os.path.join(workdir, name + ".kicad_pcb")
    dsn = os.path.join(workdir, name + ".dsn")

    def inputs():
        digests = []
        for spec in candidate_specs:
            args = list(spec.get("extra_args") or ())
            if spec.get("plan_path"):
                args += ["--plan", os.fspath(spec["plan_path"])]
            digests.append(route_preview.routing_inputs(args, [spec.get("label"), bool(spec.get("autoroute"))]))
        return route_preview.preview_inputs(settings=[action, sorted(nets), sorted(refs), digests])

    initial_state = None
    built = []
    multi = None
    progress = ui.progress("HyperRoute: Multi-Candidate Preview")
    try:
        if not progress.update("Saving a copy of the board"):
            raise Problem("Cancelled before routing started: nothing was changed.")
        generation = route_preview.edit_generation(live)
        before = live.fingerprint()
        live.save_copy(copy_path)
        initial_state = route_preview.begin_preview(
            live,
            original_path=original,
            copy_path=copy_path,
            board_fingerprint=before,
            inputs=inputs,
            initial_generation=generation,
        )
        bring_rules(original, copy_path)
        if not progress.update("Exporting the board"):
            raise Problem("Cancelled before routing started: nothing was changed.")
        kicad_cli = live.kicad_binary("kicad-cli")
        pour_nets, kicad_python = export_dsn_async(
            copy_path, dsn, python_candidates(env, kicad_cli), progress, runner=runner, poll_s=poll_s, popen=popen
        )
        with open(dsn, encoding="utf-8") as f:
            dsn_text = f.read()
        rule_notes = []
        rules = rt.project_rules(copy_path, rule_notes) + [a for net in pour_nets for a in ("--skip-net", net)]
        for idx, spec in enumerate(candidate_specs):
            label = str(spec.get("label") or ("Candidate %d" % (idx + 1)))
            cdir = os.path.join(workdir, "cand_%d" % idx)
            os.makedirs(cdir, exist_ok=True)
            ses = os.path.join(cdir, name + ".ses")
            report_path = os.path.join(cdir, name + ".route.json")
            extra = list(spec.get("extra_args") or ())
            act_args = router_args(
                action,
                nets,
                refs,
                cdir,
                extra,
                autoroute=bool(spec.get("autoroute", False)),
                plan_path=spec.get("plan_path"),
            )
            kind, cmd = rt.router_command(router, dsn, ses, report_path, rules, act_args + ["--progress"])
            if not progress.update("Routing candidate %d/%d: %s" % (idx + 1, len(candidate_specs), label)):
                raise Problem("Cancelled during candidate routing: nothing was changed.")
            cancel_file = os.path.join(cdir, "cancel")
            for stale in (ses, report_path, cancel_file):
                if os.path.exists(stale):
                    os.remove(stale)
            code, err = _run_with_cancel(cmd, progress, cancel_file, poll_s, env, kind)
            if os.path.exists(cancel_file):
                raise Problem("Cancelled during candidate routing. The board is unchanged.")
            if code not in (0, 2) or not os.path.exists(ses):
                raise Problem("Candidate %s failed with code %d.\n\n%s" % (label, code, err[-1000:]))
            with open(report_path, encoding="utf-8") as f:
                report = json.load(f)
            if "--preview-conflicts" in act_args or route_preview.is_conflict_preview(report):
                raise Problem("A read-only conflict preview cannot be a routing candidate.")
            with open(ses, encoding="utf-8") as f:
                ses_text = f.read()
            changes = session_copper.changes(dsn_text, ses_text)
            pdir = os.path.join(cdir, "preview")
            if preview_builder is not None:
                artifacts = preview_builder(copy_path, changes, pdir, kicad_python, kicad_cli)
            else:
                artifacts = route_preview.prepare_preview_via_bridge(
                    copy_path, changes, pdir, kicad_python, kicad_cli=kicad_cli, runner=runner
                )
            prev = route_preview.build_route_preview(
                name,
                action,
                artifacts["before_snapshot"],
                artifacts["after_snapshot"],
                before_drc=artifacts.get("before_drc"),
                after_drc=artifacts.get("after_drc"),
                reviewed_changes=changes,
                board_revision=initial_state["board_revision"],
                route_report=report,
                dsn_text=dsn_text,
                ses_text=ses_text,
                verification_errors=artifacts.get("verification_errors") or (),
                zones_refilled=artifacts.get("zones_refilled", True),
                zone_count_before=artifacts.get("zone_count_before", 0),
                zone_count_after=artifacts.get("zone_count_after", 0),
                pour_count=artifacts.get("pour_count", 0),
                before_board_path=artifacts.get("before_board_path"),
                after_board_path=artifacts.get("after_board_path"),
            )
            ctrl = route_preview.RoutePreviewController(
                prev,
                live=live,
                action=action,
                action_label=ACTIONS[action],
                initial_state=initial_state,
                reviewed_changes=changes,
                original_path=original,
                workdir=cdir,
                report=report,
            )
            built.append({"label": label, "controller": ctrl, "report": report})
            if not progress.pump():
                raise Problem("Cancelled during preview. The board is unchanged.")
        multi = route_preview.MultiCandidatePreviewController(
            [{"label": b["label"], "controller": b["controller"]} for b in built]
        )
        progress.close()
        progress = None
        ui.preview(multi)
        if multi.status == "applied" and multi.apply_result:
            res = multi.apply_result
            active_report = built[multi.active_index]["report"]
            ui.info(result_text(active_report, res["created"], res["removed"], res["notes"], live.has_pours()))
            return 0
        return 2
    finally:
        if multi is None:
            for entry in built:
                entry["controller"].discard()
        elif multi.status == "open":
            multi.discard()
        if initial_state is not None:
            route_preview.cancel_preview(live, initial_state)
        if progress is not None:
            progress.close()


def inspect_and_tune_selected_pair(live, ui, env, workdir, *, pair_name=None, runner=None):
    """Run Item 58 differential-pair inspection and Item 60 skew tuning on a board copy,
    preview before Apply, and support Discard and single-step Undo."""
    router = rt.find_router(HERE, env)
    if not router:
        raise Problem("hyperroute was not found.")
    chosen_pair = pair_name
    if not chosen_pair:
        sel_nets, _ = live.selection()
        chosen_pair = route_preview.infer_pair_name_from_nets(sel_nets)
    if not chosen_pair:
        raise Problem("Select tracks or pads of a differential pair first (or specify pair_name).")
    original = live.path()
    name = os.path.splitext(os.path.basename(original))[0] if original else "board"
    os.makedirs(workdir, exist_ok=True)
    # On refusal the tuner leaves its output untouched. Never reuse an earlier proposal.
    workdir = tempfile.mkdtemp(prefix="pair-", dir=workdir)
    copy_path = os.path.join(workdir, name + ".kicad_pcb")
    before = live.fingerprint()
    live.save_copy(copy_path)
    initial_state = route_preview.capture_board_state(
        live, original_path=original, copy_path=copy_path, board_fingerprint=before
    )
    bring_rules(original, copy_path)

    run_fn = rt.run_hidden if runner is None else runner
    inspect_json = os.path.join(workdir, "pair_inspect.json")
    tune_json = os.path.join(workdir, "pair_tune.json")
    tuned_pcb = os.path.join(workdir, name + ".tuned.kicad_pcb")

    insp_done = run_fn(
        [router, "--input", copy_path, "--inspect-diff-pair", chosen_pair, "--report", inspect_json],
        capture_output=True,
        text=True,
        timeout=300,
    )
    if insp_done.returncode != 0 or not os.path.isfile(inspect_json):
        raise Problem("Differential pair inspection failed for %s (exit %d):\n%s"
                      % (chosen_pair, insp_done.returncode, (insp_done.stderr or insp_done.stdout or "")[-1000:]))
    with open(inspect_json, encoding="utf-8") as f:
        inspect_report = json.load(f)

    tune_done = run_fn(
        [router, "--input", copy_path, "--tune-diff-pair", chosen_pair, "--output", tuned_pcb, "--report", tune_json],
        capture_output=True,
        text=True,
        timeout=300,
    )
    if tune_done.returncode not in (0, 2) or not os.path.isfile(tune_json):
        raise Problem("Differential pair tuning failed for %s (exit %d):\n%s"
                      % (chosen_pair, tune_done.returncode, (tune_done.stderr or tune_done.stdout or "")[-1000:]))
    with open(tune_json, encoding="utf-8") as f:
        tune_report = json.load(f)

    with open(copy_path, encoding="utf-8") as f:
        before_text = f.read()
    if tune_done.returncode == 0 and tune_report.get("ok", True) and os.path.isfile(tuned_pcb):
        with open(tuned_pcb, encoding="utf-8") as f:
            after_text = f.read()
        changes = hr_kicad.diff_native_segments(before_text, after_text)
    else:
        changes = {"add": [], "remove": [], "skipped": []}

    new_drc = []
    if changes["add"] or changes["remove"]:
        # Check the exact segment delta that IPC can commit, including the project rules.
        try:
            artifacts = route_preview.prepare_preview_via_bridge(
                copy_path, changes, os.path.join(workdir, "preview"), sys.executable,
                kicad_cli=live.kicad_binary("kicad-cli"), runner=runner,
            )
        except (OSError, ValueError, RuntimeError) as e:
            raise Problem("KiCad could not check the pair proposal: %s" % e) from e
        if artifacts["verification_errors"]:
            raise Problem("Pair verification failed: " + "; ".join(artifacts["verification_errors"]))
        new_drc = route_preview.classify_drc_findings(artifacts["before_drc"], artifacts["after_drc"])["new"]

    ctrl = route_preview.DiffPairTunePreviewController(
        chosen_pair,
        inspect_report,
        tune_report,
        changes,
        live=live,
        initial_state=initial_state,
        original_path=original,
        workdir=workdir,
        new_drc_findings=new_drc,
    )
    if callable(getattr(ui, "pair_tuner_preview", None)):
        ui.pair_tuner_preview(ctrl)
    else:
        ui.info(ctrl.format_summary())
        ctrl.discard()
    return ctrl


def why_pad_open(
    live,
    ui,
    *,
    report=None,
    report_path=None,
    preview=None,
    diff_report=None,
    gap_report=None,
    drc_report=None,
    board_snapshot=None,
    board_state=None,
    original_path=None,
    copy_path=None,
    selected_pad=None,
    save_finding_path=None,
):
    """Answer "Why is this open?" for one selected pad using the existing unrouted report."""
    if report is None and report_path:
        with open(report_path, encoding="utf-8") as f:
            report = json.load(f)
    if report is None and isinstance(preview, dict):
        report = preview.get("route_report")

    pad_query = selected_pad
    if pad_query is None:
        selected = pad_explain.selected_pads_from_live(live, board_snapshot=board_snapshot, preview=preview)
        if not selected:
            raise Problem("Select an open pad in KiCad first to ask 'Why is this open?'.")
        if len(selected) > 1:
            raise Problem("Select a single open pad to explain (%d pads are currently selected)." % len(selected))
        pad_query = selected[0]

    orig = live.path() if (original_path is None and live is not None) else original_path
    state = (
        pad_explain.capture_portable_board_state(existing_state=board_state)
        if board_state is not None
        else pad_explain.capture_portable_board_state(
            live=live,
            original_path=orig,
            copy_path=copy_path,
            board_snapshot=board_snapshot,
        )
    )
    board_name = (
        (preview or {}).get("board")
        or (board_snapshot or {}).get("board")
        or (os.path.splitext(os.path.basename(orig))[0] if orig else "board")
    )
    finding = pad_explain.explain_selected_pad(
        pad_query,
        board_name=board_name,
        route_report=report,
        preview=preview,
        diff_report=diff_report,
        gap_report=gap_report,
        board_snapshot=board_snapshot,
        drc_report=drc_report,
        board_state=state,
    )
    if save_finding_path:
        pad_explain.save_shared_finding(finding, save_finding_path)
    if callable(getattr(ui, "pad_finding", None)):
        def _save_to(path):
            if path:
                return pad_explain.save_shared_finding(finding, path)
            return None

        on_save = _save_to if save_finding_path is None else None
        ui.pad_finding(finding, on_save=on_save)
    else:
        ui.info(pad_explain.format_finding_text(finding))
    return finding


def open_shared_finding(
    finding_or_path,
    live,
    ui,
    *,
    board_snapshot=None,
    current_state=None,
    original_path=None,
    copy_path=None,
    highlight=True,
    index=0,
    pad_id=None,
    label=None,
):
    """Reopen a saved finding on the current board, detecting stale board revisions before highlighting."""
    result = pad_explain.reopen_shared_finding(
        finding_or_path,
        live=live,
        board_snapshot=board_snapshot,
        current_state=current_state,
        original_path=original_path,
        copy_path=copy_path,
        highlight=highlight,
        index=index,
        pad_id=pad_id,
        label=label,
    )
    if not result["ok"]:
        ui.error(pad_explain.format_reopen_result_text(result))
    elif callable(getattr(ui, "pad_finding", None)):
        ui.pad_finding(result["finding"])
    else:
        ui.info(pad_explain.format_reopen_result_text(result))
    return result


def main(action, env=None, connect=None, make_ui=hr_ui.make_ui, make_live=None):
    """Entry point of an action script. Exit status: 0 routed in full, 2 routed in part (or
    cancelled), 1 nothing done."""
    env = os.environ if env is None else env
    if action not in ACTIONS:
        print("unknown action %r; one of: %s" % (action, ", ".join(sorted(ACTIONS))), file=sys.stderr)
        return 64
    ui = make_ui(env)
    try:
        import hr_kicad
        kicad = (connect or hr_kicad.connect)()
        live = (make_live or hr_kicad.LiveBoard)(kicad)
    except Exception as e:
        ui.error("Could not reach the board in KiCad's PCB editor.\nIs the API server on (Preferences > "
                 "Plugins > Enable KiCad API) and a board open?\n\n%s: %s" % (type(e).__name__, e))
        return 1
    if action == "open_copilot":
        try:
            import ai_copilot
            ai_copilot.show_copilot(live=live)
            return 0
        except Exception as exc:
            ui.error("Could not open Local AI Copilot. %s" % exc)
            return 1
    keep = env.get("HYPERROUTE_KEEP") == "1"
    if env.get("HYPERROUTE_WORKDIR"):  # a folder of the caller's: used and left as it is
        workdir, keep = env["HYPERROUTE_WORKDIR"], True
        os.makedirs(workdir, exist_ok=True)
    else:
        workdir = tempfile.mkdtemp(prefix="hyperroute-")
    try:
        if action == "routing_settings":
            return run_with_settings_tabs(live, ui, env, workdir)
        return run(action, live, ui, env, workdir)
    except Problem as e:
        ui.error(str(e))
        return 1
    except Exception as e:  # report, never die silently: the user sees no console
        keep = True
        ui.error("HyperRoute failed: %s: %s\nThe working files are kept in %s" % (type(e).__name__, e, workdir))
        return 1
    finally:
        if not keep:
            shutil.rmtree(workdir, ignore_errors=True)
