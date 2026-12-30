"""Prepare only the two open-source dependencies. Does not access the disc."""
from hashlib import sha256
import os
from pathlib import Path
import shutil
import subprocess
import tempfile
from urllib.request import urlopen
from zipfile import ZipFile

ROOT = Path(__file__).resolve().parent
SATURN_URL = "https://github.com/vs-sr-dev/saturnkit.git"
SATURN_COMMIT = "3e03fb9f838b229d959f9f15f31b49fafbce4c04"
SDL_VERSION = "3.4.22"
SDL_URL = (f"https://github.com/libsdl-org/SDL/releases/download/release-{SDL_VERSION}/"
           f"SDL3-devel-{SDL_VERSION}-mingw.zip")
SDL_HASH = "18ae5d4d6fd5ee3d2f1b1333d317f849a3e0ac4dc1c607e2d8adc20a652ad24f"


def git(folder, *args):
    return subprocess.check_output(["git", "-C", folder, *args], text=True).strip()


def kit():
    path = Path("saturnkit")
    if not path.exists():
        print("Fetching saturnkit at", SATURN_COMMIT, flush=True)
        with tempfile.TemporaryDirectory(dir=".") as tmp:
            stage = Path(tmp) / "checkout"
            stage.mkdir()
            git(stage, "init", "-q")
            git(stage, "fetch", "--no-tags", "--depth=1", SATURN_URL, SATURN_COMMIT)
            git(stage, "checkout", "--detach", "-q", SATURN_COMMIT)
            stage.rename(path)
    if not (path / ".git").exists() or git(path, "rev-parse", "HEAD") != SATURN_COMMIT:
        raise SystemExit(f"saturnkit already exists. Expected a Git checkout of {SATURN_COMMIT}.")
    if git(path, "status", "--porcelain", "--untracked-files=no"):
        raise SystemExit("This saturnkit checkout has local changes. Use a clean builder directory.")
    print("saturnkit revision checked.")


def sdl():
    deps = Path("deps")
    deps.mkdir(exist_ok=True)
    archive = deps / "SDL3.zip"
    if not archive.exists():
        print("Fetching the SDL3 MinGW package", SDL_VERSION, flush=True)
        with tempfile.TemporaryDirectory(dir=deps) as tmp:
            file = Path(tmp) / "sdl.zip"
            with urlopen(SDL_URL, timeout=60) as response, file.open("wb") as dest:
                shutil.copyfileobj(response, dest)
            if sha256(file.read_bytes()).hexdigest() != SDL_HASH:
                raise SystemExit("SDL3 download checksum failed.")
            file.rename(archive)
    if sha256(archive.read_bytes()).hexdigest() != SDL_HASH:
        raise SystemExit("Unexpected deps/SDL3.zip. Its checksum does not match the pinned SDL release.")
    folder = f"SDL3-{SDL_VERSION}/"
    x64 = folder + "x86_64-w64-mingw32/"
    needed = {folder + "LICENSE.txt", x64 + "bin/SDL3.dll", x64 + "lib/libSDL3.dll.a"}
    with ZipFile(archive) as z:
        for item in z.infolist():
            if item.is_dir() or (item.filename not in needed and not item.filename.startswith(x64 + "include/")):
                continue
            dest = deps / item.filename
            if not dest.resolve().is_relative_to(deps.resolve()):
                raise SystemExit("Unexpected path in SDL3 package.")
            data = z.read(item)
            if dest.exists() and dest.read_bytes() == data:
                continue
            dest.parent.mkdir(parents=True, exist_ok=True)
            dest.write_bytes(data)
    print("SDL3 checksum, Windows x64 headers, import library and DLL checked.")


def main():
    os.chdir(ROOT)
    for tool in ["git", "gcc", "g++"]:
        if not shutil.which(tool):
            raise SystemExit(f"Missing {tool}. Install Git and 64-bit MinGW-w64 and add them to PATH.")
    target = subprocess.check_output(["g++", "-dumpmachine"], text=True).strip()
    if not target.startswith("x86_64") or "mingw" not in target:
        raise SystemExit(f"Expected a 64-bit Windows MinGW-w64 compiler. Detected {target}.")
    kit()
    sdl()
    print("Tools ready. Drop a US CUE or ISO onto Build.cmd.")


if __name__ == "__main__":
    main()
