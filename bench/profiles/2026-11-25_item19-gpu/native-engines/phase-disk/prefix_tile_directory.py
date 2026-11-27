# SPDX-License-Identifier: AGPL-3.0-or-later
"""Give a compact live patch a direct tile lookup. Larger rectangles keep binary search."""
from pathlib import Path


def with_directory(kernel):
    def replace(source, before, after):
        if source.count(before) != 1:
            raise ValueError(f"unexpected kernel at {before}")
        return source.replace(before, after)

    header = Path(__file__).with_suffix(".hpp").read_text()
    kernel = replace(kernel, "struct Search {", header + "\nstruct Search {\n    PrefixTileDirectory* directory;")
    kernel = replace(kernel, "        int lo=0,hi=p->ox;", """        if (directory->width) {
            const int index = directory->lookup(x, y);
            if (index >= 0) return nullptr;
            const uint layers = p->margin && !p->hard ? p->nl : 1;
            return halo_data + (-index-1) * (1+64*layers);
        }
        int lo=0,hi=p->ox;""")
    kernel = replace(kernel, "        int lo=0,hi=p->height/8;", """        if (directory->width) {
            const int index = directory->lookup(x, y);
            return index > 0 ? (index-1)*64+(y%8)*8+x%8 : -1;
        }
        int lo=0,hi=p->height/8;""")
    return replace(kernel, "    uint completed=0;", """    __shared__ PrefixTileDirectory directory;
    directory.build(s.tiles, p->height/8, s.halo_ids, p->ox, p->nx);
    s.directory = &directory;
    uint completed=0;""")
