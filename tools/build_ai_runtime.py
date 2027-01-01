# SPDX-License-Identifier: AGPL-3.0-or-later
"""Build the release SDK in a new directory. Use CMake, Ninja and the native compiler."""
import argparse
import hashlib
import json
from pathlib import Path
import platform
import shutil
import subprocess
import urllib.request

REPO = "https://github.com/lfarrand/llama.cpp"
COMMIT = "17b3658aaf7df0821b551bedb5a940e4df0a51c5"
ORT = "1.23.2"
# Microsoft release asset digests. Check before extraction.
ASSETS = {
    ("Darwin", "arm64"): ("osx-arm64", "b4d513ab2b26f088c66891dbbc1408166708773d7cc4163de7bdca0e9bbb7856"),
    ("Linux", "x86_64"): ("linux-x64", "1fa4dcaef22f6f7d5cd81b28c2800414350c10116f5fdd46a2160082551c5f9b"),
    ("Windows", "amd64"): ("win-x64", "0b38df9af21834e41e73d602d90db5cb06dbd1ca618948b8f1d66d607ac9f3cd"),
}
TOOLS = ("llama-cli", "llama-quantize")


def sha(path):
    return hashlib.sha256(path.read_bytes()).hexdigest()


def configure(source, build, system):
    options = ["-DCMAKE_BUILD_TYPE=Release", "-DBUILD_SHARED_LIBS=ON", "-DGGML_NATIVE=OFF",
               "-DGGML_CCACHE=OFF", "-DGGML_OPENMP=OFF", "-DLLAMA_OPENSSL=OFF",
               "-DLLAMA_BUILD_TESTS=OFF", "-DLLAMA_BUILD_EXAMPLES=OFF", "-DLLAMA_BUILD_APP=OFF",
               "-DLLAMA_BUILD_UI=OFF", "-DLLAMA_USE_PREBUILT_UI=OFF", "-DLLAMA_BUILD_COMMIT=" + COMMIT,
               "-DCMAKE_ARCHIVE_OUTPUT_DIRECTORY=" + str(build/"lib")]
    if system == "Windows":
        flags = f'/experimental:deterministic "/pathmap:{source}=llama" "/pathmap:{build}=build"'
        # Keep the MSVC platform defaults, including C++ exception handling.
        options += ["-DCMAKE_C_FLAGS_INIT=" + flags, "-DCMAKE_CXX_FLAGS_INIT=" + flags,
                    "-DCMAKE_SHARED_LINKER_FLAGS=/Brepro", "-DCMAKE_EXE_LINKER_FLAGS=/Brepro"]
    else:
        flags = f'"-ffile-prefix-map={source}=llama" "-ffile-prefix-map={build}=build"'
        options += ["-DCMAKE_BUILD_WITH_INSTALL_RPATH=ON",
                    "-DCMAKE_INSTALL_RPATH=" + ("@loader_path" if system == "Darwin" else "$ORIGIN")]
        options += ["-DCMAKE_C_FLAGS=" + flags, "-DCMAKE_CXX_FLAGS=" + flags]
    if system == "Linux":
        # Search $ORIGIN before LD_LIBRARY_PATH for direct and indirect dependencies.
        options += ["-DCMAKE_EXE_LINKER_FLAGS=-Wl,--disable-new-dtags",
                    "-DCMAKE_SHARED_LINKER_FLAGS=-Wl,--disable-new-dtags"]
    options += (["-DGGML_METAL=ON", "-DGGML_METAL_EMBED_LIBRARY=ON"] if system == "Darwin"
                else ["-DGGML_VULKAN=ON"])
    return ["cmake", "-S", source, "-B", build, "-G", "Ninja", *options]


def stage_binaries(root, build, system):
    (root/"bin").mkdir()
    for path in (build/"bin").iterdir():
        if system == "Windows" and path.suffix != ".dll" and path.name not in {t + ".exe" for t in TOOLS}:
            continue
        if system == "Linux" and path.name == "ggml-vulkan-test-shaderc":
            continue
        tool = path.name in TOOLS
        dest = "bin" if system == "Windows" or (tool and system != "Linux") else "lib"
        shutil.copy2(path, root/dest/path.name, follow_symlinks=False)
        if system == "Linux" and tool:
            # The ELF loader resolves $ORIGIN from the real executable path.
            (root/"bin"/path.name).symlink_to(Path("../lib")/path.name)


def build_sdk(root, jobs):
    system = platform.system()
    target, expected = ASSETS[system, platform.machine().lower()]
    root.mkdir(parents=True)  # Never reuse an SDK, a CMake cache or a plugin directory.
    source, build = root/"source", root/"build"
    subprocess.run(["git", "init", source], check=True)
    git = ["git", "-C", source]
    subprocess.run([*git, "fetch", "--depth=1", REPO, COMMIT], check=True)
    subprocess.run([*git, "checkout", "--detach", "FETCH_HEAD"], check=True)
    if subprocess.check_output([*git, "rev-parse", "HEAD"], text=True).strip() != COMMIT:
        raise ValueError("unexpected llama.cpp checkout")
    name = f"onnxruntime-{target}-{ORT}"
    asset = name + (".zip" if system == "Windows" else ".tgz")
    url = f"https://github.com/microsoft/onnxruntime/releases/download/v{ORT}/{asset}"
    urllib.request.urlretrieve(url, root/asset)
    if sha(root/asset) != expected:
        raise ValueError("incorrect ONNX Runtime archive SHA-256")
    shutil.unpack_archive(root/asset, root)
    ort = root/name
    subprocess.run(configure(source, build, system), check=True)
    subprocess.run(["cmake", "--build", build, "--parallel", str(jobs), "--target", *TOOLS, "mtmd"], check=True)

    # Keep the loader's soname links. Copy only targets from this clean build.
    (root/"include").mkdir()
    for folder in (source/"include", source/"ggml/include", source/"tools/mtmd", ort/"include"):
        for header in folder.glob("*.h"):
            shutil.copy2(header, root/"include")
    shutil.copytree(ort/"lib", root/"lib", symlinks=True)
    stage_binaries(root, build, system)
    if system == "Windows":
        for path in (build/"lib").glob("*.lib"):
            # Omit private static archives. They contain build timestamps.
            if (root/"bin"/path.with_suffix(".dll").name).is_file():
                shutil.copy2(path, root/"lib")
    notices = [source/"LICENSE", *sorted((source/"licenses").glob("LICENSE-*")),
               *sorted((source/"vendor").rglob("LICENSE*"))]
    for component, paths in (("llama_cpp", notices), ("onnxruntime", [ort/"LICENSE", ort/"ThirdPartyNotices.txt"])):
        (root/(component + ".LICENSE.txt")).write_bytes(b"\n\n".join(p.read_bytes() for p in paths))
    files = [*root.glob("*.LICENSE.txt"), *root.glob("bin/*"), *root.glob("lib/*")]
    data = dict(repo=REPO, commit=COMMIT, sha256={p.name: sha(p) for p in files if p.is_file()})
    (root/".kr_llama_provenance.json").write_text(json.dumps(data, sort_keys=True), encoding="utf-8")


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("directory", type=Path)
    parser.add_argument("--jobs", type=int, default=4)
    args = parser.parse_args()
    build_sdk(args.directory.resolve(), args.jobs)
