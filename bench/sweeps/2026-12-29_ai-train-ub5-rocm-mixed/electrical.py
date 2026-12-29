"""Compare complete units, keeping schema formatting separate from physical correctness."""
from decimal import Decimal
import re

PREFIX = {"": 0, "p": -12, "n": -9, "u": -6, "m": -3, "k": 3, "M": 6}


def quantity(text):
    raw = re.sub(r"\s*\[[A-Z]\]$", "", text.strip())
    raw = raw.replace("μ", "u").replace("µ", "u").replace("Ω", "ohm")
    m = re.fullmatch(r"(\d+(?:\.\d+)?(?:[eE][+-]?\d+)?)\s*([pnumkM]?)\s*(ohms?|F|H)", raw)
    if m is None:
        return None
    return Decimal(m[1]).scaleb(PREFIX[m[2]]), m[3].removesuffix("s")


def electrical(row, pred):
    if row["unknown"]:
        return False
    expected = quantity(row["chosen"])
    assert expected is not None
    return quantity(pred["text"]) == expected


if __name__ == "__main__":
    assert quantity("2.2 kohm [A]") == quantity("2200 Ω [B]")
    assert quantity("0.47 uF") == quantity("470nF") == quantity("4.7e-7 F")
    assert quantity("470 p") is None and quantity("470 nF") != quantity("470 nH")
    assert quantity("1 mH") != quantity("1 MH")
