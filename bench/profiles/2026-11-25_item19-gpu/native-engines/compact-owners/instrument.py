# SPDX-License-Identifier: AGPL-3.0-or-later
"""Install the compact static via fields into an isolated owner-field experiment."""
import shutil
import sys
from pathlib import Path

from capture import replace


def instrument(tree):
    src = tree / "src"
    shutil.copyfile(Path(__file__).with_name("compact.hpp"), src / "compact.hpp")
    header = src / "router_internal.hpp"
    replace(header, "#pragma once", '#pragma once\n#include "compact.hpp"')
    replace(header, "std::vector<int32_t> owner_field;", "via_owners::CompactField owner_field;")
    build = "via_owners::build(layer_owner, centres, offsets, nx_, ny_)"
    replace(src / "router_grid.cpp", f"vc.owner_field = {build};",
            f"vc.owner_field = via_owners::CompactField::encode({build});")


if __name__ == "__main__":
    instrument(Path(sys.argv[1]))
