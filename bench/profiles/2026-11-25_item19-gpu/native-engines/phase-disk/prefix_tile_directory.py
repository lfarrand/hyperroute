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


def synchronized_runner(source):
    """Measure each kernel through stream completion with the host's monotonic clock."""
    after_decode = "        checked(hipEventRecord(state.events[1], nullptr));"
    after_search = "        checked(hipEventRecord(state.events[2], nullptr));"
    after_header = "        times[2] = elapsed(start);"
    for anchor in (after_decode, after_search, after_header):
        if source.count(anchor) != 1:
            raise ValueError("unexpected HIP timing boundary")
    source = source.replace(after_decode, after_decode + """
        checked(hipStreamSynchronize(nullptr));
        const auto decode_done = Clock::now();
        const double decode_us = std::chrono::duration<double, std::micro>(decode_done - start).count();""")
    source = source.replace(after_search, after_search + """
        checked(hipStreamSynchronize(nullptr));
        const auto search_done = Clock::now();
        const double search_us = std::chrono::duration<double, std::micro>(search_done - decode_done).count();""")
    return source.replace(after_header, after_header + """
        const double header_us = times[2] - decode_us - search_us;
        std::fprintf(stderr, "hr_prefix_sync %zu %u %.3f %.3f %.3f\\n",
                     bytes, output[0], decode_us, search_us, header_us);""")
