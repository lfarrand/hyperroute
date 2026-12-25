# SPDX-License-Identifier: AGPL-3.0-or-later
"""Write the Ubuntu CPU and plugin dependency list to standard output."""
import platform
import subprocess
from importlib.metadata import distribution
from pathlib import Path


def licence_of(meta, name, version):
    """Extract and validate one package licence string."""
    licence = meta.get("License-Expression") or meta.get("License", "").split("\n")[0]
    licence = {"The MIT License": "MIT", "3-Clause BSD License": "BSD-3-Clause",
               "wxWindows Library License": "wxWindows"}.get(licence.split(" (http")[0], licence)
    if not licence or licence == "UNKNOWN" or len(licence) > 80:
        raise ValueError(f"Check the licence for {name} {version}")
    return licence


def python_packages(requirements_path=Path("kicad_plugin/hyperroute_ipc/requirements.txt")):
    from packaging.requirements import Requirement
    from packaging.utils import canonicalize_name

    # KiCad supplies wxPython on Linux. The plugin installs it on other platforms.
    pending = [Requirement("wxPython")]
    for line in Path(requirements_path).read_text(encoding="utf-8").splitlines():
        if line.strip() and not line.startswith("#"):
            pending.append(Requirement(line))
    packages = {}
    while pending:
        req = pending.pop()
        if req.marker and not req.marker.evaluate():
            continue
        name = canonicalize_name(req.name)
        package = distribution(name)
        if package.version not in req.specifier:
            raise ValueError(f"{req} does not accept {package.version}")
        if name in packages:
            continue
        packages[name] = (package.version, licence_of(package.metadata, name, package.version))
        pending.extend(Requirement(text) for text in package.requires or ())
    return packages


def main():
    import pcbnew

    version = subprocess.check_output(["kicad-cli", "version"], text=True).strip()
    module = pcbnew.GetBuildVersion()
    if version != "10.0.9" or module.split("-")[0] != version:
        raise ValueError(f"Check KiCad versions. CLI {version}, pcbnew {module}")

    print("# Offline test dependencies\n")
    print("The offline job generates this list on Ubuntu 24.04. See the job summary for each run.")
    print("The list covers the CPU runtime, the C++ test library, KiCad and the active Python")
    print("dependencies of both plugins. It excludes build tools, optional backends and the")
    print("internal dependencies of the operating system and KiCad.\n")
    print("| Component | Version | Licence |")
    print("| --- | --- | --- |")
    for name, licence in (("libc6", "LGPL-2.1-or-later"),
                          ("libgcc-s1", "GPL-3.0-or-later WITH GCC-exception-3.1"),
                          ("libstdc++6", "GPL-3.0-or-later WITH GCC-exception-3.1"),
                          ("catch2", "BSL-1.0")):
        release = subprocess.check_output(["dpkg-query", "-W", "-f=${Version}", name], text=True)
        print(f"| {name} | {release} | {licence} |")
    print(f"| KiCad CLI and pcbnew | {version} | GPL-3.0-or-later |")
    print(f"| CPython | {platform.python_version()} | PSF-2.0 |")
    for name, (release, licence) in sorted(python_packages().items()):
        print(f"| {name} | {release} | {licence} |")


if __name__ == "__main__":
    main()
