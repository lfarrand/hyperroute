# HyperRoute first-run tutorial

This tutorial shows how to route three small boards with HyperRoute and check each result in KiCad 10.0.9.
It covers the full workflow: open the board, check the rules, select a net or a region, route, see the difference, run DRC, and undo.

For guided practice in the desktop app, see [Offline practice projects](USER_GUIDE.md#offline-practice-projects).

## Before you start

Install HyperRoute and KiCad 10.0.9. See [USER_GUIDE.md](USER_GUIDE.md#install) for build and plugin setup.

1. Check the HyperRoute binary:

```bash
hyperroute --doctor
```

Confirm that the memory check returns `ok` and exit code `0`.

2. Check the KiCad version:

```bash
kicad-cli version
```

Confirm that the version is `10.0.9`.

3. Run all commands below from the repository root. Use a separate output folder such as `out/` so the example project files stay unchanged.

## The three example projects

Each example under `examples/tutorial/` is self-contained.
It includes its KiCad 10 board (`.kicad_pcb`), its project rules (`.kicad_pro`), any custom rules (`.kicad_dru`), and its Specctra design file (`.dsn`).

| Example | Directory | Project files | Connections | Expected open connections | Expected `.ses` SHA-256 |
| --- | --- | --- | --- | --- | --- |
| Simple board | `examples/tutorial/01_simple_board` | `simple_board.kicad_pcb`, `simple_board.kicad_pro`, `simple_board.dsn` | `7` | `0` | `fbbf89ff7799f8fca3b40c38c3185504a4721d20ac6e9d70180771a6daf22127` |
| Two-layer bus | `examples/tutorial/02_two_layer_bus` | `two_layer_bus.kicad_pcb`, `two_layer_bus.kicad_pro`, `two_layer_bus.kicad_dru`, `two_layer_bus.dsn` | `10` | `0` | `2c29119afbbd495e93f63ee51582f48ec782bcb40cdf75acb4fb2012a771bec8` |
| Array escape | `examples/tutorial/03_array_escape` | `array_escape.kicad_pcb`, `array_escape.kicad_pro`, `array_escape.dsn` | `9` | `1` | `99a6567b443e71b22c7276653d376e1e45244b226dc58e6d3cf860a3fcd3cc84` |

These `.ses` SHA-256 hashes apply to HyperRoute `0.1.0` (the version in `CMakeLists.txt`).
CI routes all three examples in `tests/python/test_tutorial.py` and compares the hashes, open counts, and explanation text with this page.

---

## Example 1: Simple board

This two-layer board has five parts (`J1`, `R1`, `R2`, `C1`, `D1`), four nets (`VCC`, `GND`, `SIG`, `LED_DRV`), and seven connections.
All seven connections route with zero open connections and zero new DRC violations.

### Step 1: Open the board

Open `examples/tutorial/01_simple_board/simple_board.kicad_pcb` in the KiCad 10.0.9 PCB Editor.
You see one through-hole header (`J1`) on the left and four 0805 surface-mount parts (`R1`, `R2`, `C1`, `D1`) on the right.
No tracks or vias are present yet.

### Step 2: Check the rules

Run preflight on the board before you route:

```bash
hyperroute --preflight --input examples/tutorial/01_simple_board/simple_board.kicad_pcb
```

Confirm that the command exits with code `0` and reports an empty `faults` list.
Open `examples/tutorial/01_simple_board/simple_board.kicad_pro` to inspect the rules:

- `Default` class (`SIG`, `LED_DRV`): `0.25 mm` track width, `0.20 mm` clearance, `0.80 mm` via diameter, `0.40 mm` via drill.
- `Power` class (`VCC`, `GND`): `0.40 mm` track width, `0.20 mm` clearance.
- Board minimums: `0.50 mm` edge clearance, `0.20 mm` minimum clearance, `0.25 mm` hole clearance, `0.25 mm` hole-to-hole clearance.

### Step 3: Select one net

Test a single net first so you can inspect one change before you route the full board.

- **In the KiCad IPC plugin:** Select any pad on `LED_DRV` (`R1-2`, `R2-2`, or `D1-1`). Click **Route selected nets**.
- **On the command line:** Pass `--only-nets LED_DRV`:

```bash
mkdir -p out/01_simple_board
hyperroute \
  --input examples/tutorial/01_simple_board/simple_board.dsn \
  --output out/01_simple_board/led_drv.ses \
  --report out/01_simple_board/led_drv.json \
  --only-nets LED_DRV \
  --edge-clearance-um 500 --min-clearance-um 200 --hole-clearance-um 250 --hole-to-hole-um 250
```

Read `out/01_simple_board/led_drv.json`. Confirm that `nets_to_route` is `1`, `nets_complete` is `1`, and `nets_not_selected` is `3`.

### Step 4: Route the full board

Now route all four nets.

- **In the KiCad IPC plugin:** Click **Route unrouted**.
- **On the command line:**

```bash
hyperroute \
  --input examples/tutorial/01_simple_board/simple_board.dsn \
  --output out/01_simple_board/simple_board.ses \
  --report out/01_simple_board/simple_board.route.json \
  --edge-clearance-um 500 --min-clearance-um 200 --hole-clearance-um 250 --hole-to-hole-um 250
```

Confirm these results:

- Exit code is `0`.
- `connections` is `7` and `connections_routed` is `7` (`0` open connections).
- The SHA-256 hash of `out/01_simple_board/simple_board.ses` matches `fbbf89ff7799f8fca3b40c38c3185504a4721d20ac6e9d70180771a6daf22127` in the table above:

```bash
sha256sum out/01_simple_board/simple_board.ses
```

On Windows PowerShell, run `Get-FileHash -Algorithm SHA256 out\01_simple_board\simple_board.ses`.

### Step 5: See the difference

Compare the copper before and after routing before you accept the change.

- **In the KiCad IPC plugin:** Inspect the preview dialog. It shows the proposed copper changes, open counts, and DRC findings. Click **Apply** only when no new DRC errors appear.
- **On the command line:** Import the session into a copy of the board and create a before-and-after HTML report:

```bash
python3 tools/kicad_roundtrip.py import \
  examples/tutorial/01_simple_board/simple_board.kicad_pcb \
  out/01_simple_board/simple_board.ses \
  out/01_simple_board/simple_board.routed.kicad_pcb

python3 tools/visual_report.py \
  --pcb out/01_simple_board/simple_board.routed.kicad_pcb \
  --before examples/tutorial/01_simple_board/simple_board.kicad_pcb \
  --out out/01_simple_board/review.html
```

Open `out/01_simple_board/review.html` in a browser to compare the unrouted and routed copper side by side.

### Step 6: Run DRC in KiCad 10.0.9

Check the routed board against the original project rules in KiCad 10.0.9.

- **In KiCad PCB Editor:** Use **File > Import > Specctra Session...** and choose `out/01_simple_board/simple_board.ses`. Then select **Inspect > Design Rules Checker** and click **Run DRC**.
- **On the command line:**

```bash
kicad-cli pcb drc --severity-all --format json \
  --output out/01_simple_board/simple_board.drc.json \
  out/01_simple_board/simple_board.routed.kicad_pcb
```

Confirm that `violations` has `0` new errors and `unconnected_items` is empty (`0` open connections).

### Step 7: Undo

Revert the route to return to the unrouted board.

- **In the KiCad IPC plugin:** Press **Ctrl+Z** (**Edit > Undo**) once. All added tracks and vias revert in one undo step.
- **After manual session import:** Close the board without saving, or choose **File > Revert...** to reload `simple_board.kicad_pcb`. On the command line, delete `out/01_simple_board/` while the original folder stays unchanged.

---

## Example 2: Two-layer bus

This two-layer board connects two 10-pin surface-mount strips (`U1` and `U2`) across ten nets: an 8-bit bus (`D0` to `D7`), `CLK`, and `GND`.
The pin order reverses across the board, so the router must use both `F.Cu` and `B.Cu` with vias.
The board also carries custom KiCad design rules in `two_layer_bus.kicad_dru`.

### Open the board and check the rules

1. Open `examples/tutorial/02_two_layer_bus/two_layer_bus.kicad_pcb` in KiCad 10.0.9.
2. Open `examples/tutorial/02_two_layer_bus/two_layer_bus.kicad_dru`. It adds two custom rules on `CLK`:
   - `clock_clearance`: minimum clearance `0.35 mm`.
   - `clock_width`: minimum track width `0.30 mm`.
3. Run preflight:

```bash
hyperroute --preflight --input examples/tutorial/02_two_layer_bus/two_layer_bus.kicad_pcb
```

Confirm that preflight returns exit code `0` and `faults` is empty.
Check `rule_coverage` in the JSON output to verify that `Bus` matches all eight `D*` nets and both custom rules match `CLK`.

### Route with the custom rules

KiCad's Specctra DSN export omits `.kicad_dru` custom rules.
The KiCad plugins and `tools/kicad_roundtrip.py` read `.kicad_dru` and pass the matching options automatically.
On the command line, pass `--net-clearance-um CLK=350 --net-width-um CLK=300` explicitly:

```bash
mkdir -p out/02_two_layer_bus
hyperroute \
  --input examples/tutorial/02_two_layer_bus/two_layer_bus.dsn \
  --output out/02_two_layer_bus/two_layer_bus.ses \
  --report out/02_two_layer_bus/two_layer_bus.route.json \
  --edge-clearance-um 500 --min-clearance-um 200 --hole-clearance-um 250 --hole-to-hole-um 250 \
  --net-clearance-um CLK=350 --net-width-um CLK=300
```

Confirm these results:

- Exit code is `0`.
- `connections` is `10` and `connections_routed` is `10` (`0` open connections).
- The SHA-256 hash of `out/02_two_layer_bus/two_layer_bus.ses` matches `2c29119afbbd495e93f63ee51582f48ec782bcb40cdf75acb4fb2012a771bec8`.

### Select a net or a region

You can route one net alone (for example, `--only-nets CLK`) or re-route one region of an already routed board.
To re-route net `D0` only inside the center channel (`x` from `115 mm` to `137 mm`, KiCad `y` from `104 mm` to `128 mm`):

1. Import `two_layer_bus.ses` into a working copy and export a DSN that keeps existing tracks (`out/02_two_layer_bus/routed_inc.dsn`).
2. Run HyperRoute with `--reroute-box` (DSN Y coordinates are negated relative to KiCad Y):

```bash
hyperroute \
  --input out/02_two_layer_bus/routed_inc.dsn \
  --output out/02_two_layer_bus/two_layer_bus_box.ses \
  --report out/02_two_layer_bus/two_layer_bus_box.json \
  --reroute-box "D0@115000,-128000,137000,-104000" \
  --edge-clearance-um 500 --min-clearance-um 200 --hole-clearance-um 250 --hole-to-hole-um 250 \
  --net-clearance-um CLK=350 --net-width-um CLK=300
```

The router removes only the copper of `D0` inside the box, keeps all other nets fixed, and reconnects `D0`.

### See the difference, run DRC, and undo

1. Import `out/02_two_layer_bus/two_layer_bus.ses` into a copy of `two_layer_bus.kicad_pcb` and run `tools/visual_report.py` with `--before examples/tutorial/02_two_layer_bus/two_layer_bus.kicad_pcb`.
2. Run KiCad 10.0.9 DRC:

```bash
python3 tools/kicad_roundtrip.py import \
  examples/tutorial/02_two_layer_bus/two_layer_bus.kicad_pcb \
  out/02_two_layer_bus/two_layer_bus.ses \
  out/02_two_layer_bus/two_layer_bus.routed.kicad_pcb

kicad-cli pcb drc --severity-all --format json \
  --output out/02_two_layer_bus/two_layer_bus.drc.json \
  out/02_two_layer_bus/two_layer_bus.routed.kicad_pcb
```

Confirm `0` new DRC violations (including `clock_clearance` and `clock_width`) and `0` unconnected items.
3. Undo with **Ctrl+Z** in KiCad (one undo step in the IPC plugin) or discard the temporary copy.

---

## Example 3: Array escape with one open connection

This two-layer board breaks out a 3 by 3 surface-mount ball grid array (`U1`, `0.80 mm` pitch, `0.45 mm` circular pads on `F.Cu`) to a 9-pin through-hole header (`J1`).
The project rules set `0.25 mm` track width, `0.25 mm` clearance, and `0.80 mm` through-vias (`0.40 mm` drill).

The eight outer pads (`A1`, `A2`, `A3`, `B1`, `B3`, `C1`, `C2`, `C3`) escape cleanly on `F.Cu`.
The center pad (`B2`) stays open because the geometry and rules leave no legal escape path:

- Orthogonal gap between adjacent pads: `0.80 - 0.45 = 0.35 mm`.
- Diagonal gap between corner pads: `0.80 * 1.414 - 0.45 = 0.681 mm`.
- Required channel for one `0.25 mm` track with `0.25 mm` clearance on both sides: `0.25 + 2 * 0.25 = 0.75 mm`.
- Required space for one `0.80 mm` through-via with `0.25 mm` clearance: `1.30 mm`.

Because `0.75 mm > 0.681 mm`, no track or through-via can legally leave `U1-B2` under these rules.

### Open the board, check the rules, and route with `--explain-unrouted`

1. Open `examples/tutorial/03_array_escape/array_escape.kicad_pcb` in KiCad 10.0.9.
2. Check the rules with preflight:

```bash
hyperroute --preflight --input examples/tutorial/03_array_escape/array_escape.kicad_pcb
```

Confirm exit code `0` and an empty `faults` list. (The `0.35 mm` pad-to-pad gap is larger than the `0.25 mm` clearance rule, so the unrouted board is legal.)

3. Route the board with `--explain-unrouted`:

```bash
mkdir -p out/03_array_escape
hyperroute \
  --input examples/tutorial/03_array_escape/array_escape.dsn \
  --output out/03_array_escape/array_escape.ses \
  --report out/03_array_escape/array_escape.route.json \
  --explain-unrouted \
  --edge-clearance-um 500 --min-clearance-um 250 --hole-clearance-um 250 --hole-to-hole-um 250
```

Confirm these results:

- Exit code is `2` (the session was written, and one connection remains open).
- `connections` is `9` and `connections_routed` is `8` (`1` open connection).
- The SHA-256 hash of `out/03_array_escape/array_escape.ses` matches `99a6567b443e71b22c7276653d376e1e45244b226dc58e6d3cf860a3fcd3cc84`.

### Read the open connection cause

HyperRoute prints this exact explanation on standard error:

```text
unrouted nets: B2
unrouted connections, explained:
  B2 J1-5 at (132.000, -115.000) mm: static; lost: boxed in: no path even ignoring other nets' routing; scope: no path on the bare board (obstacle-only search proved zero legal path); obstacles: U1-B3 (same_part_pad)
```

Read each part of the explanation:

- `unrouted nets: B2` names the incomplete net.
- `B2 J1-5 at (132.000, -115.000) mm` names the unreached terminal of net `B2` (`J1-5` on the breakout header) and its coordinates in millimetres (DSN Y-up). The search starts from `U1-B2` inside the array and cannot leave `U1` to reach `J1-5`.
- `static` and `boxed in: no path even ignoring other nets' routing` mean no legal path exists even when all other routed tracks are ignored: fixed pads, keepouts, the board edge, or the design rules seal the connection off.
- `scope: no path on the bare board (obstacle-only search proved zero legal path)` confirms that the bare-board check proved zero legal path exists under the active rules.
- In `out/03_array_escape/array_escape.route.json`, the `unrouted_details` array records the same pad, cause, and coordinates for automated tools and the IPC plugin's **Explain unrouted** action.

To close `B2` on a real design, change the physical constraints instead of retrying the same route: reduce track width and clearance to fit the fabricator's fine-pitch process (for example `0.10 mm` track and `0.10 mm` clearance), or move to a 4-layer stackup with microvias or filled-and-capped via-in-pad.

### See the difference, run DRC, and undo

1. Import `out/03_array_escape/array_escape.ses` into a copy of `array_escape.kicad_pcb`:

```bash
python3 tools/kicad_roundtrip.py import \
  examples/tutorial/03_array_escape/array_escape.kicad_pcb \
  out/03_array_escape/array_escape.ses \
  out/03_array_escape/array_escape.routed.kicad_pcb
```

2. Run `tools/visual_report.py` with `--before examples/tutorial/03_array_escape/array_escape.kicad_pcb` to inspect the eight escaped nets and the sealed center pad `U1-B2`.
3. Run KiCad 10.0.9 DRC:

```bash
kicad-cli pcb drc --severity-all --format json \
  --output out/03_array_escape/array_escape.drc.json \
  out/03_array_escape/array_escape.routed.kicad_pcb
```

Confirm `0` new DRC violations and `1` expected unconnected item (`B2`).
4. Undo with **Ctrl+Z** in KiCad (or discard the temporary copy) before changing the stackup or rules.

## Next steps

- Read [USER_GUIDE.md](USER_GUIDE.md) for plugin setup, custom rules, power planes, placement, and audits.
- Use `tools/kicad_roundtrip.py run BOARD.kicad_pcb out/ hyperroute` to automate export, routing, import, and KiCad 10.0.9 DRC in one command.
