"""Private build worker for Parallels.exe. A build never consumes the player's saves."""
import contextlib
import hashlib
import json
import os
from pathlib import Path
import shutil
import subprocess
import sys
import tempfile
import traceback
from urllib.request import Request, urlopen
from zipfile import ZipFile

from setup_tools import SATURN_COMMIT, SDL_HASH, SDL_URL, sdl

HERE = Path(__file__).resolve().parent
KIT_URL = f"https://codeload.github.com/vs-sr-dev/saturnkit/zip/{SATURN_COMMIT}"
KIT_HASH = "4d4d79e481305915b2d7b9ba45c95fcdcf868128ae47f6eea54cb0e93a56e55d"
CC_URL = ("https://github.com/brechtsanders/winlibs_mingw/releases/download/"
          "16.2.0posix-23.1.3-14.0.0-ucrt-r3/"
          "winlibs-x86_64-posix-seh-gcc-16.2.0-mingw-w64ucrt-14.0.0-r3.zip")
CC_HASH = "3c69305081e4a647144339a936244fcf7d3d9e558319e1ad7be2cd2886d4b6a1"
CC = Path("gcc-" + CC_HASH[:10])
STAGE = Path("build/validated")
STAMP = "parallels.json"
PROGRAMS = ("DarkSavior.exe", "SDL3.dll")


def report(fraction, message):
    if fraction < 1 and (HERE.parent / "cancel").exists():
        raise RuntimeError("Build cancelled. Your saved games are unchanged.")
    print(f"progress {fraction:.4f} {message}", file=sys.__stdout__, flush=True)


def digest(path):
    with path.open("rb") as f:
        return hashlib.file_digest(f, "sha256").hexdigest()


def obtain(name, url, expected, path, start, span, limit):
    if path.is_file() and digest(path) == expected:
        return
    path.parent.mkdir(parents=True, exist_ok=True)
    report(start, "Downloading " + name)
    try:
        with tempfile.TemporaryDirectory(dir=path.parent) as temp:
            part = Path(temp) / "download"
            size = 0
            with urlopen(Request(url, headers={"User-Agent": "DarkSavior-Parallels"}), timeout=90) as src, \
                    part.open("wb") as dest:
                while block := src.read(1024 * 1024):
                    size += len(block)
                    if size > limit:
                        raise ValueError("Unexpected download size")
                    dest.write(block)
                    if span:
                        report(start + span * size / limit, f"Downloading {name}   {size // 1000000} MB")
            if digest(part) != expected:
                raise RuntimeError(f"The {name} download failed its integrity check. Please retry.")
            part.replace(path)
    except (OSError, ValueError) as err:
        raise RuntimeError(f"Could not download {name}. Check your connection, free space and write access.") from err


def unpack(archive, root, prefix="", status=None):
    # Only called on an archive with a verified SHA-256. Do not follow an
    # existing directory link out of the private tools directory.
    root.mkdir(exist_ok=True, parents=True)
    target = root.resolve()
    if not target.is_relative_to(HERE):
        raise ValueError("Unexpected tools directory")
    with ZipFile(archive) as z:
        files = z.infolist()
        for i, entry in enumerate(files):
            if entry.is_dir():
                continue
            if not entry.filename.startswith(prefix):
                raise ValueError("Unexpected archive layout")
            dest = target / entry.filename[len(prefix):]
            if not dest.resolve().is_relative_to(target):
                raise ValueError("Unexpected archive path")
            dest.parent.mkdir(exist_ok=True, parents=True)
            with z.open(entry) as src, dest.open("wb") as out:
                shutil.copyfileobj(src, out, 1024 * 256)
            if status and i % 250 == 0:
                status(i / len(files))


def read_image(image):
    if image.suffix.lower() not in (".cue", ".iso", ".bin") or not image.is_file():
        raise ValueError("Select the US CUE with both tracks, a data ISO or the first BIN.")
    from translate import open_image
    try:
        disc = open_image(image)
        try:
            return len(disc.tracks)
        finally:
            for handle in disc._fh.values():
                handle.close()
    except FileNotFoundError as e:
        raise ValueError("A track is missing. Keep both BIN files beside the CUE with their original names.") from e
    except (OSError, StopIteration, KeyError, IndexError, AttributeError, TypeError, ZeroDivisionError) as e:
        raise ValueError("The disc could not be read. Check the CUE and all referenced tracks.") from e


def ready(pc, revision):
    try:
        entry = json.loads((pc / STAMP).read_text(encoding="utf-8"))
        return (entry["build"] == revision and
                all(entry["files"][name] == digest(pc / name) for name in PROGRAMS))
    except (OSError, ValueError, KeyError, TypeError):
        return False


def install(pc, image, revision):
    """Validate elsewhere and replace just our files. The build stamp goes last."""
    from compile_pc import update_texture_guide
    pc.mkdir(parents=True, exist_ok=True)
    (pc / "saves").mkdir(exist_ok=True)
    (pc / "Textures").mkdir(exist_ok=True)
    files = [*PROGRAMS, "Controls.txt", *("licenses/" + p.name for p in (STAGE / "licenses").glob("*") if p.is_file())]
    if update_texture_guide(pc / "Textures/Readme.txt"):
        files.append("Textures/Readme.txt")
    manifest = dict(build=revision, files={n: digest(STAGE / n) for n in PROGRAMS})
    with tempfile.TemporaryDirectory(dir=pc) as directory:
        tmp = Path(directory)
        for name in files:
            (tmp / name).parent.mkdir(parents=True, exist_ok=True)
            shutil.copy2(STAGE / name, tmp / name)
        (tmp / "disc.txt").write_text(str(image) + "\n", encoding="utf-8")
        (tmp / STAMP).write_text(json.dumps(manifest), encoding="utf-8")
        previous = []
        try:
            for name in files + ["disc.txt", STAMP]:
                target = pc / name
                target.parent.mkdir(parents=True, exist_ok=True)
                backup = tmp / ("old-" + str(len(previous))) if target.exists() else None
                if backup:
                    shutil.copy2(target, backup)
                (tmp / name).replace(target)
                previous.append((target, backup))
        except OSError:
            for target, backup in reversed(previous):
                if backup:
                    backup.replace(target)
                else:
                    target.unlink(missing_ok=True)
            raise


def prepare(image, pc, revision):
    report(0.045, "Checking the US disc and tracks")
    kit = Path("deps/saturnkit.zip")
    obtain("Saturn tools", KIT_URL, KIT_HASH, kit, .045, 0, 2_000_000)
    unpack(kit, Path("saturnkit"), "saturnkit-" + SATURN_COMMIT + "/")
    try:
        tracks = read_image(image)
    except ValueError as e:
        text = " ".join(str(e).splitlines())[:300]
        print("wrong-input game " + text, file=sys.__stdout__, flush=True)
        return 2
    if ready(pc, revision):
        with tempfile.TemporaryDirectory(dir=pc) as temp:
            path = Path(temp) / "disc.txt"
            path.write_text(str(image) + "\n", encoding="utf-8")
            path.replace(pc / "disc.txt")
        report(1, "Already built")
        return 0

    report(.06, "Disc verified with CD audio" if tracks == 2 else "Disc verified without CD audio")
    if shutil.disk_usage(".").free < (550_000_000 if (CC / "complete").exists() else 2_000_000_000):
        raise RuntimeError("Free 2 GB on the build drive, then try again.")
    obtain("SDL", SDL_URL, SDL_HASH, Path("deps/SDL3.zip"), .06, .01, 8_000_000)
    sdl()
    compiler = CC / "mingw64/bin"
    marker = CC / "complete"
    if not (marker.is_file() and marker.read_text() == CC_HASH and (compiler / "g++.exe").is_file()):
        marker.unlink(missing_ok=True)
        archive = Path("deps/winlibs.zip")
        obtain("WinLibs", CC_URL, CC_HASH, archive, .08, .21, 280_000_000)
        report(.29, "Unpacking the compiler")
        unpack(archive, CC, status=lambda f: report(.29 + f * .11, "Unpacking the compiler"))
        marker.write_text(CC_HASH)
    system = Path(os.environ["SystemRoot"])
    os.environ["PATH"] = os.pathsep.join(map(str, [compiler.resolve(), system / "System32", system]))
    for key in ("GCC_EXEC_PREFIX", "LIBRARY_PATH", "COMPILER_PATH", "CPATH",
                "CPLUS_INCLUDE_PATH", "C_INCLUDE_PATH", "DS_TEST_FALLBACK"):
        os.environ.pop(key, None)
    import compile_pc
    from build_port import build_player
    compile_pc.COMPILER_FLAGS = [f"-B{CC.as_posix()}/mingw64/x86_64-w64-mingw32/lib/"]
    report(.40, "Translating the Saturn programs")
    build_player(image, min(6, os.cpu_count() or 2), STAGE, report)
    report(.94, "Testing the opening and save system")
    import verify
    verify.PLAYER = STAGE.resolve() / "DarkSavior.exe"
    verify.verify(image)
    report(.99, "Installing the verified player")
    install(pc, image, revision)
    report(1, "Ready to play" if tracks == 2 else "Ready to play without CD audio")
    return 0


def main():
    if len(sys.argv) != 4 or HERE.name != "src" or HERE.parent.name != ".parallels":
        raise SystemExit("Launch Parallels.exe to set up the game.")
    image = Path(sys.argv[1]).absolute()
    os.chdir(HERE)
    pc = Path(sys.argv[3])
    if pc.name != "PC" or pc.parent not in (HERE.parents[1], HERE.parents[2]):
        raise SystemExit("The player folder must be next to the private cache.")
    with (HERE.parent / "build.log").open("w", encoding="utf-8", buffering=1) as log, \
            contextlib.redirect_stdout(log), contextlib.redirect_stderr(log):
        # Send native compiler diagnostics to the local log, not the launcher's short error.
        sys.__stdout__ = os.fdopen(os.dup(1), "w", encoding="utf-8", buffering=1)
        os.dup2(log.fileno(), 1)
        os.dup2(log.fileno(), 2)
        try:
            return prepare(image, pc, sys.argv[2])
        except Exception as exc:
            traceback.print_exc()
            if isinstance(exc, PermissionError):
                message = "Close the game and check that your folder is writable, then retry."
            elif isinstance(exc, RuntimeError):
                message = str(exc)
            elif isinstance(exc, OSError) and exc.errno == 28:
                message = "Free 2 GB on the build drive, then retry."
            else:
                message = "The build stopped. Check the local build.log in " + str(HERE.parent)
            print("setup-error " + message, file=sys.__stdout__, flush=True)
            return 1


if __name__ == "__main__":
    sys.exit(main())
