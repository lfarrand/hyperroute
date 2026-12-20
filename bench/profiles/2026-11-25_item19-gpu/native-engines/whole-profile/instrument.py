# SPDX-License-Identifier: AGPL-3.0-or-later
"""Add process stages, all-launch HIP events and optional CPU function hooks to an isolated tree."""
import argparse
from pathlib import Path
import shutil


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("source", type=Path)
    args = parser.parse_args()
    root = args.source
    def replace(name, before, after):
        path = root/name
        s = path.read_text()
        if s.count(before) != 1:
            raise ValueError(f"source mismatch in {name}: {before}")
        path.write_text(s.replace(before, after))

    shutil.copyfile(Path(__file__).with_name("hooks.cpp"), root/"hooks.cpp")
    build = root/"CMakeLists.txt"
    with build.open("a") as out:
        out.write("""
# Diagnostic build on StudyPC. Release floating point and optimization stay enabled.
add_library(hr_timing_hooks STATIC hooks.cpp)
target_link_libraries(kr_core PUBLIC hr_timing_hooks dbghelp)
target_link_libraries(hr_gpu_host PUBLIC hr_timing_hooks dbghelp)
option(HR_PROFILE_CALLS "Time every emitted routing function call" ON)
foreach(t kr_core hr_gpu_host)
  target_compile_options(${t} PRIVATE -g -gcodeview)
  if(HR_PROFILE_CALLS)
    target_compile_options(${t} PRIVATE -finstrument-functions-after-inlining)
  endif()
endforeach()
target_link_options(hyperroute PRIVATE -Xlinker /DEBUG:FULL)
""")
    replace("src/main.cpp", 'int main(int argc, char** argv) {',
            'extern "C" void hr_start();\nextern "C" void hr_stop();\nint main(int argc, char** argv) {\n    hr_start();')
    replace("src/main.cpp", '    return kr::run_cli(args, std::cout, std::cerr);',
            '    const int code = kr::run_cli(args, std::cout, std::cerr);\n    hr_stop();\n    return code;')
    for name in ("src/cli.cpp","src/router.cpp"):
        path=root/name
        path.write_text('extern "C" void hr_mark(const char*);\n'+path.read_text())
    replace("src/cli.cpp","        board = read_dsn(read_file(input));",'''        hr_mark("read DSN file");
        const auto source = read_file(input);
        hr_mark("parse DSN into board");
        board = read_dsn(source);
        hr_mark("apply rules and options");''')
    for before,label in [('        res = route_board(board, opt);','router construction'),
                         ('    std::ostringstream ses;\n    try {','serialize SES'),
                         ('    const std::string text = ses.str();','write and rename SES'),
                         ('    int unrouted = res.connections','format summary'),
                         ('    if (!report.empty()) {\n        std::ofstream r(report);','write JSON report'),
                         ('    // A pin that was not found leaves the board short','release CLI resources')]:
        replace("src/cli.cpp",before,'    hr_mark("'+label+'");\n'+before)
    replace("src/router.cpp",'void GridRouter::phase(const std::string& next) {',
            'void GridRouter::phase(const std::string& next) {\n    hr_mark(next.empty() ? "router finalization" : next.c_str());')
    replace("experiments/native_gpu/stream_kernels.cu","const bool sample = launches++ % 32 == 0;",
            "++launches;\n        const bool sample = true;")
if __name__ == "__main__":
    main()
