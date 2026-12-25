# Offline test dependencies

The offline job generates this list on Ubuntu 24.04. See the job summary for each run.
The list covers the CPU runtime, the C++ test library, KiCad and the active Python
dependencies of both plugins. It excludes build tools, optional backends and the
internal dependencies of the operating system and KiCad.

| Component | Version | Licence |
| --- | --- | --- |
| libc6 | 2.39-0ubuntu8.13 | LGPL-2.1-or-later |
| libgcc-s1 | 14.2.0-4ubuntu2~24.04.2 | GPL-3.0-or-later WITH GCC-exception-3.1 |
| libstdc++6 | 14.2.0-4ubuntu2~24.04.2 | GPL-3.0-or-later WITH GCC-exception-3.1 |
| catch2 | 3.4.0-1build1 | BSL-1.0 |
| KiCad CLI and pcbnew | 10.0.9 | GPL-3.0-or-later |
| CPython | 3.12.3 | PSF-2.0 |
| attrs | 23.2.0 | MIT |
| cffi | 2.1.1 | MIT-0 |
| jsonschema | 4.26.0 | MIT |
| jsonschema-specifications | 2025.9.1 | MIT |
| kicad-python | 0.9.3 | MIT |
| protobuf | 5.29.6 | BSD-3-Clause |
| pycparser | 3.12 | BSD-3-Clause |
| pynng | 0.9.0 | MIT |
| referencing | 0.37.0 | MIT |
| rpds-py | 2026.9.1 | MIT |
| sniffio | 1.3.1 | MIT OR Apache-2.0 |
| typing-extensions | 4.16.0 | PSF-2.0 |
| wxpython | 4.2.1 | wxWindows |
| zstandard | 0.25.0 | BSD-3-Clause |
