# Item 171 · Native route and pour Undo on ub-1

The [replay](../../../tests/python/test_item171_live_zone_undo.py) passed all 16 seeds
with both the offline adapter and the KiCad PCB editor on Xvfb. The [run record](results.json)
gives the pinned base, measured versions, readback hash and line coverage.

Each seed shuffles four requests and changes the proposed right edge of the GND pour.
Each request starts with a fresh preview. The editor checks use the production controller,
native segment and zone diffs, two refilled comparison copies and a private project.
The test drives KiCad through its local IPC API, including Board Setup and Undo.
It does not exercise mouse clicks in the dialogs.

* Cancel and Discard block Apply. Editing the Default net class clearance from 0.20 to
  0.26 mm through the running editor also blocks Apply. The rejection must explicitly
  identify changed Board Setup rules. Restoring the clearance leaves that request stale.
* A fresh Apply removes the old zone and creates two tracks and a wider zone between
  one begin and one push. Spies forward the real board calls and check their order and
  item types. A second Apply must leave the applied board byte-identical.
* A single editor Undo restores the initial SHA-256 and live fingerprint, including the
  existing track and original zone. The hash covers a fresh editor export, including
  item IDs. KiCad can generate different IDs in another session. The source board
  stays byte-identical throughout.
* KiCad CLI refills zones on separate readbacks before Apply, after Apply and after Undo.
  All 48 reports contain zero violations, with warnings enabled. The three intentional
  opens on SIG, AUX and GND close on Apply and return on Undo.

## Reproduce from the repository root

Run the offline case without site packages. The editor test reports a named skip.

```sh
env -u KR_REQUIRE_LIVE python3 -B -S tests/python/test_item171_live_zone_undo.py -v
```

The live run needs KiCad including pcbnew, its Python module and CLI, kicad-python,
coverage.py, jsonschema, Xvfb, xauth, dbus-run-session, strace and Linux user and network
namespaces. The repository's Editor helper starts a dedicated X display and enables
the IPC server in a temporary configuration. Run each group in a separate process.

```sh
set -eu
work=$(mktemp -d)
export KR_BUILD_DIR="$work/build" KR_ROUTER="$work/build/hyperroute"
export PYTHONDONTWRITEBYTECODE=1 PYTHONPATH=tests/python KR_REQUIRE_LIVE=1
export GIO_USE_VFS=local GTK_USE_PORTAL=0 NO_AT_BRIDGE=1
cmake -S . -B "$KR_BUILD_DIR" -G Ninja -DKR_BUILD_TESTS=OFF -DCMAKE_BUILD_TYPE=Release
cmake --build "$KR_BUILD_DIR" --target hyperroute -j 10

run_group() {
    group=$1
    shift
    export KICAD_CONFIG_HOME="$work/config-$group" COVERAGE_FILE="$work/.$group"
    unshare -Ucn xvfb-run -a dbus-run-session -- \
        strace -f -qq --seccomp-bpf -e trace=connect,sendto,sendmsg,sendmmsg -o "$work/$group.net" \
        python3 -m coverage run --include='*/test_item171_live_zone_undo.py,*/route_preview.py,*/hr_kicad.py' "$@"
}
run_group baseline tests/python/test_route_preview.py -v
run_group live tests/python/test_item171_live_zone_undo.py -fv
run_group extra -m unittest -v test_plugin.Item92IpcOrchestrationTests test_ipc_plugin \
    test_reload_provenance test_pad_explain test_guide_path test_via_protection test_checks
export COVERAGE_FILE="$work/.coverage"
python3 -m coverage combine --keep "$work/.baseline" "$work/.live" "$work/.extra"
python3 -m coverage report --precision=2 --fail-under=95
grep -H AF_INET "$work"/*.net || true
```

Coverage includes the entire two plugin modules across the three groups. The baseline
and Item 171 traces had no IP destinations. The additional tests attempted two loopback
connections, both unreachable in the isolated namespace. No external traffic was needed.
