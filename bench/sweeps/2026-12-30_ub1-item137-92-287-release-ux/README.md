# ub-1 release and editor checks, 30 December 2026

Linux x86-64, GCC 14.3 Release, base `2829a362f608ff4308aba81e9cd347aa33ee9af8`.
The [measurements](results.json) include the tutorial command transcripts, both prompt test
logs, archive hashes, generated routing arguments and widget coordinates.

## 137 — standalone prompt support

The native CLI searches for `tools/prompt_to_pcb.py` beside the executable and then
tries a build-source fallback. The original CLI and PCM ZIPs omit that helper.
The staging tool adds an explicit Python manifest beside each executable, rooted at
the CLI ZIP root or PCM's `plugins/bin/`. It also ships the tutorial, all ten project
files and both tutorial scripts with the CLI. The ordinary plugin ZIP stays unchanged.

Both augmented ZIPs matched byte for byte across two separate input and output
paths using the same executable and epoch. The PCM checks include install size,
internal metadata and the download digest. Both original checkers passed on the
original packages. **The original exact manifests reject the augmented ZIPs.**
The staging tool runs copies of the real scripts with only the proposed manifest
edits and imports in a temporary tree. These passed, including `--run` and PCM
`--check`. The steward still needs to integrate those edits and the workflow
steps in the module docstring before the normal release job ships this fix.

The two suites ran from each extraction with 29 passes, no skips. Only the unchanged
test drivers were copied in after extraction. Each process saw the extracted
runtime, system libraries and programs, a fresh temporary home and a private
network namespace. Bubblewrap hid the checkout, including its tools and the
build tree. The environment omitted PYTHONPATH. As a negative control, hiding
the extracted helper caused the native install diagnostic and exit 1 in each
room. Restoring it enabled the full suite. The loopback studio ran locally.
Following child processes with strace found zero external network calls.

## 92 — KiCad 10.0.9 and wxPython 4.2.4

The probe opened the installed coldfire demo in pcbnew using a private
configuration and a copy with 2,934 tracks, 253 vias and three zones.
It connected through kicad-python 0.9.3 and drove `hr_ui.WxUi.settings_tabs`
through `hr_core.run_with_settings_tabs`. Each action visited all eight pages,
checked 146 page widgets including 82 editable controls and all seven dialog
buttons, set worker threads to two, and pressed the actual button. A timer
ran during each real asynchronous bridge export. The test captured the
command immediately before process launch. It did not run a dense reroute.
Zone safety was checked separately on the live board.

Xvfb ran at 1920 × 1080 with Xft DPI set to match each server. GTK reported
content scale 1 throughout. The measured width of “Measure” confirms the
effective text scale. Each pair of measurements below is autoroute then plan.

| DPI | Text width | Notebook | Export ms | Timer events | Longest gap ms |
| --- | ---: | --- | --- | --- | --- |
| 96 | 54 | 964 × 548 | 1088 / 1091 | 40 / 40 | 40 / 40 |
| 144 | 81 | 964 × 540 | 1049 / 1072 | 39 / 39 | 41 / 41 |
| 192 | 108 | 964 × 404 | 1106 / 1102 | 41 / 41 | 40 / 40 |

**200% has a real initial visibility problem.** The dialog stayed 980 × 680.
Six pages required horizontal scrolling in a 962 × 358 viewport. These are
the description rectangles at entry in page-relative pixels, in x, y, width,
height order. The other two scales had no horizontal overflow.

| Page | Initial rectangle |
| --- | --- |
| Route | 6, 6, 1010, 37 |
| Rules/Advanced | 6, 6, 1059, 37 |
| Differential | 6, 6, 1012, 37 |
| Planes | 6, 6, 1082, 37 |
| Matching/Audit | 6, 6, 1120, 37 |
| Log/Plan | −170, 6, 1130, 37 |

Log/Plan opened shifted right by 176 pixels. “Input routing plan JSON” began
at (−170, 55) with size 304 × 37. Scrolling back exposed the missing prefix.
GTK also warned about a negative toggle height and a check-button allocation
during layout at 192 DPI. Settled controls met their best sizes and text
extents. No overlaps, unreachable rows or off-screen action buttons were found.
The Close button wrapped to (12, 621, 102, 47). Wrapping long descriptions and
revisiting initial focus would help at 200%.

At every scale the plugin planned and committed a replacement of the inner
GND zone with the same outline and a changed name. One undo restored the
original zone IDs. KiCad DRC with zone refill and all severities found 160
existing findings before, 160 after and 160 after undo, zero new by identity
and multiplicity, and zero opens. The editor trace showed only loopback IPv4
bindings and local socket queries.

## 287 — CLI tutorial

All fenced Bash commands ran from the extracted CLI root. The guide says to
use the repository root, which a release user does not have. The augmented
archive supplies that layout. Step output, including stderr and exit status,
is in the JSON. The CLI path used KiCad session import, generated HTML with
SVG copper views and ran all-severity DRC against the copied project rules.
Discarding each output directory left the shipped files byte-identical.
KiCad also writes local project state files. No manual browser or toolbar
inspection was part of this CLI run.

| Shipped board | Routed | Route exit | Findings before / after | New | Opens |
| --- | --- | ---: | --- | ---: | ---: |
| Simple | 7/7 | 0 | 5 / 5 | 0 | 0 |
| Two-layer bus | 10/10 | 0 | 2 / 2 | 0 | 0 |
| Array escape | 8/9 | 2 | 2 / 2 | 0 | 1 |

All three session hashes and the exact B2 explanation matched the guide.
All other documented commands exited zero. Preflight returned empty fault
lists. LED_DRV completed alone and the D0 box reroute reconnected its one
connection. Example 2 leaves the track-preserving export command unspecified.
After importing the full session, the following fills that gap.

```bash
python3 -c "from tools.kicad_roundtrip import export_for_routing; export_for_routing('out/02_two_layer_bus/two_layer_bus.routed.kicad_pcb', 'out/02_two_layer_bus/routed_inc.dsn')"
```

The last two examples describe the HTML command in prose. They use the
Example 1 flags with their own paths. **Zero opens on the shipped third
example conflicts with its design.** The center pad has no legal escape under
the shipped rules. A separate copy using the suggested 0.10 mm width and
clearance in the project, DSN and CLI routed 9/9 with exit 0, zero opens and
zero new findings. This changes fabrication requirements.

## Reproduction

Run on Linux with the installed KiCad demos, pcbnew, kicad-cli, wxPython,
kicad-python, ngspice, Bubblewrap, strace, Xvfb, xauth, xrdb and coverage.py.
Use a Release binary built at the pinned base for the recorded hashes.
The two test files use an explicit opt-in for the live dependencies.

```bash
export B="$(mktemp -d)"
cmake -S . -B "$B" -G Ninja -DCMAKE_BUILD_TYPE=Release -DKR_BUILD_TESTS=OFF \
  -DCMAKE_CXX_COMPILER=g++-14 -DKR_REPRODUCIBLE_BUILD=ON \
  -DKR_BUILD_COMMIT=2829a362f608ff4308aba81e9cd347aa33ee9af8
cmake --build "$B" --target hyperroute -j 10
export KR_RELEASE_UX=1 KR_ROUTER="$B/hyperroute" KR_UX_RECORD="$B/record"
mkdir "$KR_UX_RECORD"
python3 tools/release_prompt_bundle.py --out "$B/dist" --binary "$KR_ROUTER" --source-date-epoch 1798626354 --run
python3 tools/release_prompt_bundle.py --out "$B/dist" --check --run
export COVERAGE_FILE="$B/.coverage"
python3 -m coverage run --include='*/release_prompt_bundle.py' tests/python/test_item137_prompt_bundle_and_tutorial.py
python3 -m coverage report -m
bwrap --unshare-net --ro-bind / / --dev-bind /dev /dev --proc /proc --tmpfs /tmp --bind "$B" "$B" \
  --setenv XDG_CACHE_HOME /tmp/cache --setenv XDG_CONFIG_HOME /tmp/config -- \
  strace -f -qq -s 100 -e trace=network -o "$B/wx.net" python3 tests/python/test_item92_live_hidpi_tabs.py
```
