"""Generate a Windows-only diagnostic tree directly from the current sources. Refuse reuse."""
import hashlib
import json
import shutil
import sys
from pathlib import Path

repo, dst = map(Path, sys.argv[1:])
here = Path(__file__).resolve().parent
dst.mkdir()
manifest = {}

def original(rel):
    file = repo / rel
    data = file.read_bytes()
    manifest[str(rel)] = hashlib.sha256(data).hexdigest()
    return data

def write(rel, data):
    file = dst / rel
    file.parent.mkdir(parents=True, exist_ok=True)
    with file.open("xb") as stream:
        stream.write(data)

def replace(text, before, after):
    if text.count(before) != 1:
        raise ValueError(f"Source anchor changed: {before}")
    return text.replace(before, after)

for directory in ("src", "include", "bench/gridless_rt"):
    for file in (repo / directory).rglob("*") if directory != "bench/gridless_rt" else (repo / directory).glob("*"):
        if file.is_file() and file.suffix in {".cpp", ".hpp", ".h", ".in", ".comp"}:
            rel = file.relative_to(repo)
            if rel.as_posix() not in ("src/page_alloc.cpp", "src/page_alloc.hpp"):
                write(rel, original(rel))

sig = "map_large(std::size_t mapped)"
new_sig = "map_large(std::size_t mapped, const char* name, std::size_t bytes, bool inject)"
hpp = original("src/page_alloc.hpp").decode().replace("\r\n", "\n")
write("src/page_alloc.hpp", replace(hpp, sig, new_sig).encode())
cpp = original("src/page_alloc.cpp").decode().replace("\r\n", "\n")
cpp = replace(cpp, sig, new_sig)
cpp = replace(cpp, "#include <algorithm>", "#include <algorithm>\n#include <atomic>")
cpp = replace(cpp, "// Enable \"Lock pages", (here / "trace.inc").read_text() + '\n// Enable "Lock pages')
cpp = replace(cpp, "&token)) return false;", '&token)) {\n        const DWORD error = GetLastError();\n        setup_failure("OpenProcessToken", error);\n        return false;\n    }')
cpp = replace(cpp, "    if (ok) {\n        // AdjustToken", '    if (!ok) {\n        const DWORD error = GetLastError();\n        setup_failure("LookupPrivilegeValueW", error);\n    }\n    if (ok) {\n        // AdjustToken')
cpp = replace(cpp, "ok = AdjustTokenPrivileges(token, FALSE, &tp, 0, nullptr, nullptr) != 0 && GetLastError() == ERROR_SUCCESS;", """const BOOL adjusted = AdjustTokenPrivileges(token, FALSE, &tp, 0, nullptr, nullptr);
        const DWORD error = GetLastError();
        ok = adjusted && error == ERROR_SUCCESS;
        if (!ok) setup_failure("AdjustTokenPrivileges", error);""")
cpp = replace(cpp, "return static_cast<std::size_t>(GetLargePageMinimum());", """const SIZE_T page = GetLargePageMinimum();
    if (!page) setup_failure("GetLargePageMinimum_no_support", 0); // Zero means unsupported. No defined last error.
    return page;""")
cpp = replace(cpp, "if (want >= bytes && !refuse_) p = map_large(want);", "if (want >= bytes) p = map_large(want, name, bytes, refuse_);")
cpp = replace(cpp, "return VirtualAlloc(nullptr, mapped, MEM_RESERVE | MEM_COMMIT | MEM_LARGE_PAGES, PAGE_READWRITE);", """const auto start = timestamp();
    const auto request = ++next_request;
    void* ptr = nullptr;
    if (inject) {
        SetLastError(ERROR_COMMITMENT_LIMIT); // Test seam only. Never entered by the router.
    } else {
        ptr = VirtualAlloc(nullptr, mapped, MEM_RESERVE | MEM_COMMIT | MEM_LARGE_PAGES, PAGE_READWRITE);
    }
    const DWORD error = ptr ? ERROR_SUCCESS : GetLastError();
    const auto completion = ++next_return;
    const auto end = timestamp();
    trace(inject ? "injected" : ptr ? "mapped" : "failed", request, completion, name,
          bytes, mapped, error, start, end);
    return ptr;""")
write("src/page_alloc.cpp", cpp.encode())
write("src/boundary.cpp", (here / "boundary.cpp").read_bytes())
cmake = original("CMakeLists.txt") + b'\nadd_executable(page_boundary src/boundary.cpp)\ntarget_link_libraries(page_boundary PRIVATE kr_core)\n'
write("CMakeLists.txt", cmake)
write("source-sha256.json", json.dumps(manifest, indent=2).encode())
