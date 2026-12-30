"""Assemble a portable Windows toolchain at packaging time, without a disc."""
import hashlib
from pathlib import Path
import shutil
import tempfile
from urllib.request import Request, urlopen
import zipfile

from setup_tools import SATURN_COMMIT, SDL_HASH, SDL_URL

PY_HASH = "4acbed6dd1c744b0376e3b1cf57ce906f9dc9e95e68824584c8099a63025a3c3"
KIT_HASH = "4d4d79e481305915b2d7b9ba45c95fcdcf868128ae47f6eea54cb0e93a56e55d"
CC_HASH = "47f829f7b6d53bc029217cf6b45ed4b3cb1b6bfc093c7e2ef19254c27a7d9261"
BUNDLED = {"python312.zip": PY_HASH, "saturnkit.zip": KIT_HASH,
           "SDL3.zip": SDL_HASH, "compiler.zip": CC_HASH}
ARCHIVES = {
    "python312.zip": ("https://www.python.org/ftp/python/3.12.10/python-3.12.10-embed-amd64.zip", PY_HASH),
    "saturnkit.zip": (f"https://codeload.github.com/vs-sr-dev/saturnkit/zip/{SATURN_COMMIT}", KIT_HASH),
    "SDL3.zip": (SDL_URL, SDL_HASH),
    "llvm.zip": ("https://github.com/mstorsjo/llvm-mingw/releases/download/20261215/"
                 "llvm-mingw-20261215-ucrt-x86_64.zip",
                 "3a8a99a53ba23f48e8f9c41214e3170a97aeb1b0b7d9dd2eb4e2c514669a2797"),
}
COMPILER_PREFIX = "llvm-mingw-20261215-ucrt-x86_64/"
COMPILER_BIN = {
    "gcc.exe", "g++.exe", "clang.exe", "clang++.exe", "clang-23.exe", "ld.lld.exe",
    "libLLVM-23.dll", "libclang-cpp.dll", "libc++.dll", "libunwind.dll", "libwinpthread-1.dll"
}


def compiler_package(original, target):
    # Only the Windows x64 C/C++ driver, linker, runtime, headers and libraries.
    # Store without inner compression for a reproducible digest across zlib versions.
    with zipfile.ZipFile(original) as source, zipfile.ZipFile(target, "w") as out:
        for item in sorted(source.namelist()):
            name = item.removeprefix(COMPILER_PREFIX)
            if item.endswith("/") or item == name:
                continue
            if name.startswith(("include/", "lib/clang/", "x86_64-w64-mingw32/lib/")) or \
                    (name.startswith("bin/") and name[4:] in COMPILER_BIN) or name == "LICENSE.TXT":
                entry = zipfile.ZipInfo(name)
                entry.create_system = 0
                out.writestr(entry, source.read(item))


def digest(file):
    with file.open("rb") as stream:
        return hashlib.file_digest(stream, "sha256").hexdigest()


def prepare(cache):
    cache.mkdir(exist_ok=True, parents=True)
    with tempfile.TemporaryDirectory(dir=cache) as folder:
        for name, (url, expected) in ARCHIVES.items():
            dest = cache / name
            if dest.is_file() and digest(dest) == expected:
                continue
            print("Fetching", name, flush=True)
            part = Path(folder) / name
            request = Request(url, headers={"User-Agent": "DarkSavior-Parallels-build"})
            with urlopen(request, timeout=120) as source, part.open("wb") as out:
                shutil.copyfileobj(source, out, 1024 * 1024)
            if digest(part) != expected:
                raise RuntimeError(f"Unexpected download for {name}")
            part.replace(dest)
        compiler = cache / "compiler.zip"
        if not compiler.is_file() or digest(compiler) != CC_HASH:
            part = Path(folder) / "compiler.zip"
            compiler_package(cache / "llvm.zip", part)
            if digest(part) != CC_HASH:
                raise RuntimeError("Unexpected compiler payload")
            part.replace(compiler)
    return {f"tools/{name}": cache / name for name in BUNDLED}
