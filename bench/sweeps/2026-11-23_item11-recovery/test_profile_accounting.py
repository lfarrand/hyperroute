"""Regression for explained export work in item 11 CI run 45243961347."""
import io
import json
import tempfile
import unittest
import zipfile
from contextlib import redirect_stdout
from pathlib import Path

from compare import main as accept
from first_pass_controls import check, routing_expansions

HERE = Path(__file__).resolve().parent
HISTORY = next((HERE.parents[1] / "history/pc").glob("0002_*.json"))


class ProfileAccountingTest(unittest.TestCase):
    def test_four_archived_arms_pass_controls_and_fail_acceptance(self):
        with tempfile.TemporaryDirectory() as dest:
            root = Path(dest)
            for archive in (HERE / "screen-45243961347").glob("item11-*.zip"):
                with zipfile.ZipFile(archive) as z:
                    z.extractall(root / archive.stem)
            with redirect_stdout(io.StringIO()):
                check(root, HERE / "screen-45231121920")
                with self.assertRaisesRegex(SystemExit, "interf_u, kit-dev-coldfire-xilinx_5213, video"):
                    accept(root, HISTORY)

    def test_moving_explainer_work_to_negotiation_fails_even_with_same_total(self):
        with zipfile.ZipFile(HERE / "screen-45243961347/item11-reference-default.zip") as z:
            rows = json.loads(z.read("rows.json"))
            replay = json.loads(z.read("interf-profile.json"))[0]["router"]
        plain = next(r["router"] for r in rows if r["board"] == "interf_u")
        phases = {p["phase"]: p for p in replay["phases"]}
        phases["export"]["expansions"] -= 1
        phases["negotiate 1"]["expansions"] += 1
        with self.assertRaisesRegex(ValueError, "changed routing expansions"):
            routing_expansions(plain, replay)


if __name__ == "__main__":
    unittest.main()
