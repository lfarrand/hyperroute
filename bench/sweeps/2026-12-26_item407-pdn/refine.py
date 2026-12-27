# SPDX-License-Identifier: AGPL-3.0-or-later
"""Run the same circuit with different ngspice integration controls."""
from pathlib import Path
import re
import subprocess
import sys
import tempfile

near = Path("../../../tests/fixtures/pdn_cavity/near.cir").read_text().split(".tran")[0]
standard = Path("default.inc").read_text()


def decks():
    for name, body, method, tol, stop, steps in [
        ("prior", near, "", "", 370, ["5e-13", "2.5e-13"]),
        ("gear", near, "gear", "1e-6", 370, [1, .5, .25, .125]),
        ("trap", near, "trap", "1e-6", 370, [.5, .25, .125, .0625, .03125, .015625]),
        ("default", standard, "trap", "1e-6", 370, [.25, .125, .0625, .03125, .015625]),
        ("guard", standard, "trap", "1e-6", 670, [.125, .0625, .03125]),
        ("tight", standard, "trap", "1e-8", 670, [.0625, .03125]),
    ]:
        for value in steps:
            dt = f"{value}p" if method else value
            text = body
            if method:
                order = 6 if method == "gear" else 2
                text += f".save v(p1)\n.options method={method} maxord={order} reltol={tol} trtol=1 numdgt=12\n"
            end = f"{stop}n" if method else "3.7e-7"
            text += (f".tran {dt} {end} 0 {dt}\n.measure tran low min v(p1)\n"
                     ".measure tran high max v(p1)\n")
            if stop == 670:
                text += (".measure tran tail_low min v(p1) from=370n to=670n\n"
                         ".measure tran tail_high max v(p1) from=370n to=670n\n")
            yield f"{name}-{value}", text + ".end\n"


def measures(output):
    # Keep the simulator measurements and their times. Omit progress, system
    # memory and wall time, which change from one run to the next.
    block = output.split("No. of Data Rows : ")[1].split("Total analysis time")[0]
    return "No. of Data Rows : " + block.strip() + "\n"


def references():
    text = Path("ngspice-refinement.txt").read_text()
    values = {}
    for key, _ in decks():
        block = text.split(f"== {key} ==\n")[1].split("==")[0]
        values[key] = [float(re.search(rf"^{name}\s+=\s+(\S+)", block, re.M)[1]) for name in ("low", "high")]
        if key.startswith(("guard-", "tight-")):
            tail_low, tail_high = [float(re.search(rf"^tail_{name}\s+=\s+(\S+)", block, re.M)[1])
                                   for name in ("low", "high")]
            assert tail_low < 3.135 and tail_high > 3.465
    # Require the three finest steps to agree within 1% of BOTH
    # excursions, then change the integration tolerance on the longer run.
    for name, steps in [("trap", [.0625, .03125, .015625]),
                        ("default", [.0625, .03125, .015625]),
                        ("guard", [.125, .0625, .03125])]:
        for column in (0, 1):
            peaks = [abs(values[f"{name}-{dt}"][column]-3.3) for dt in steps]
            limit = .01
            assert max(peaks)-min(peaks) <= limit*peaks[-1], (name, peaks)
    for dt in (.0625, .03125):
        for a, b in zip(values[f"guard-{dt}"], values[f"tight-{dt}"]):
            assert abs(a-b) <= .005*abs(3.3-a)
    return values


if __name__ == "__main__":
    with tempfile.TemporaryDirectory() as folder:
        path = Path(folder) / "pulse.cir"
        for i, (key, text) in enumerate(decks()):
            path.write_text(text)
            out = subprocess.check_output([sys.argv[1], "-b", path], text=True, stderr=subprocess.STDOUT)
            if i:
                print()
            print(f"== {key} ==")
            print(measures(out), end="", flush=True)
