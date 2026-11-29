# SPDX-License-Identifier: AGPL-3.0-or-later
"""Generate the all-square page variant from the verified single-square source."""
from pathlib import Path
from zipfile import ZipFile


def replace(text, old, new):
    if text.count(old) != 1:
        raise ValueError(f"unexpected page source at {old!r}")
    return text.replace(old, new)


def prepare(tree):
    root = Path(__file__).resolve().parent
    with ZipFile(root / "m4-corner-resident-pages.zip") as archive:
        for ext in ("hpp", "mm"):
            name = "corner_resident_page." + ext
            path = tree / "src" / name
            if path.read_bytes() != archive.read("audit/source/src/" + name):
                raise ValueError("resident page source pin differs")

    header = tree / "src/corner_resident_page.hpp"
    text = header.read_text()
    text = replace(text, "Word price_device(const Params&", "using Prices=std::array<Word,16>;\nvoid price_device(Prices&,const Params&")
    text = replace(text, "    Page page{};", "    Page page{};\n    Prices prices{};")
    text = replace(text, "Word answer=price_device(params,packet,sequence==1,times);", """if (!hit) price_device(s.prices,params,packet,sequence==1,times);
        Word answer=s.prices[(y%4)*4+x%4];""")
    text = replace(text, 'if (!hit) write(current.data(),sizeof(current));', '''if (!hit) {
            write(current.data(),sizeof(current));
            write(s.prices.data(),sizeof(s.prices));
        }''')
    header.write_text(text)
    metal = tree / "src/corner_resident_page.mm"
    text = metal.read_text()
    text = replace(text, "uint i [[thread_index_in_threadgroup]])", """uint i [[thread_index_in_threadgroup]],
                   uint3 group [[threadgroup_position_in_grid]])""")
    text = replace(text, "(p[4]*4+i/4)*16+p[3]*4+i%4", "(group.y*4+i/4)*16+group.x*4+i%4")
    text = replace(text, "answer[0]=as_type<uint>(best)", "answer[4*group.y+group.x]=as_type<uint>(best)")
    text = replace(text, "newBufferWithLength:4 options", "newBufferWithLength:16*sizeof(Word) options")
    text = replace(text, "Word price_device(const std::array", "void price_device(std::array<Word,16>& prices,const std::array")
    text = replace(text, "MTLSizeMake(1,1,1) threadsPerThreadgroup:MTLSizeMake(16,1,1)",
                   "MTLSizeMake(4,4,1) threadsPerThreadgroup:MTLSizeMake(16,1,1)")
    text = replace(text, "Word value=*static_cast<const Word*>(d.answer.contents);",
                   "std::memcpy(prices.data(),d.answer.contents,sizeof(prices));")
    metal.write_text(replace(text, "        return value;\n", ""))


if __name__ == "__main__":
    import sys
    prepare(Path(sys.argv[1]))
