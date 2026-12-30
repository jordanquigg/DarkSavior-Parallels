"""Check the portable ZIP and launcher's commands without touching a player's install."""
import argparse
import hashlib
import io
import json
import os
from pathlib import Path
import subprocess
import sys
import tempfile
from zipfile import ZipFile

from package_builder import FILES, validate, worker_sources

ROOT = Path(__file__).resolve().parent


def require(ok, reason):
    if not ok:
        raise RuntimeError(reason)


def inspect(archive, schema=None):
    validate(ROOT)
    for name in FILES:
        if name.endswith(".py"):
            compile((ROOT / name).read_bytes(), name, "exec")
    with ZipFile(archive) as z:
        expected = ["Parallels.exe", "recomplauncher.json", "START-HERE.txt", "LICENSE",
                    "licenses/MFB-Oldstyle.txt", "licenses/saturnkit.txt", "licenses/saturn-recomp.txt"]
        require(z.testzip() is None and sorted(z.namelist()) == sorted(expected), "Unexpected Windows ZIP contents")
        for name in expected[1:]:
            require(z.read(name) == (ROOT / name).read_bytes(), f"Stale {name}")
        exe = z.read("Parallels.exe")
        require(exe.startswith(b"MZ") and len(exe) < 2_000_000, "Unexpected builder binary")
        # The single embedded resource is itself a ZIP. Check the exact sources
        # carried inside the release rather than trusting the adjacent files.
        with ZipFile(io.BytesIO(exe)) as payload:
            require(payload.namelist() == list(worker_sources()) and payload.testzip() is None, "Unexpected resources")
            for name in payload.namelist():
                require(payload.read(name) == (ROOT / name).read_text(encoding="utf-8").encode(), f"Stale input {name}")
        profile = json.loads(z.read("recomplauncher.json"))
    if schema:
        import jsonschema
        jsonschema.Draft7Validator(json.loads(schema.read_bytes())).validate(profile)
    require(profile["format"] == 1 and profile["inputs"][0]["id"] == "game", "Unexpected launcher input")
    require(profile["start"]["opens"] == "game" and not profile["prepare"].get("keeps_copy"), "Incorrect setup semantics")
    require(set(profile["saves"]) == {"{data}/PC/settings.ini", "{data}/PC/saves/backup.bin",
            *("{data}/PC/saves/profile-%d/backup.bin" % i for i in range(2, 6))}, "Private files in backups")
    print("PASS. Windows ZIP, embedded sources, metadata and save paths.", flush=True)
    return profile


def exercise(archive, profile, image=None):
    (ROOT / "build").mkdir(exist_ok=True)
    with tempfile.TemporaryDirectory(prefix="Test setup ", dir=ROOT/"build") as temp:
        folder = Path(temp)
        install = folder / "App"
        data = folder / "Data"
        data.mkdir()
        with ZipFile(archive) as z:
            z.extractall(install)
        env = dict(os.environ, RECOMPLAUNCHER="1", RECOMPLAUNCHER_DATA=str(data),
                   PATH=os.pathsep.join((os.environ["SystemRoot"] + r"\System32", os.environ["SystemRoot"])))

        def run(mode, disc, status, extra=()):
            action = profile[mode]
            require(action["program"] == ["Parallels.exe"], "Unexpected executable")
            cmd = [install / "Parallels.exe", *(a.replace("{input:game}", str(disc)) for a in action["args"]), *extra]
            result = subprocess.run(cmd, cwd=folder, env=env, stdin=subprocess.DEVNULL, stdout=subprocess.PIPE,
                                    stderr=subprocess.STDOUT, timeout=3600, creationflags=subprocess.CREATE_NO_WINDOW)
            output = result.stdout.decode("utf-8", errors="replace")
            require(result.returncode == status, f"{mode} failed ({result.returncode})\n{output[-500:]}")
            if mode == "prepare":
                values = [float(line.split()[1]) for line in output.splitlines() if line.startswith("progress ")]
                require(values == sorted(values) and all(0 <= n <= 1 for n in values), "Invalid progress")
                if status == 0:
                    require(values and values[-1] == 1, "No completion signal")
                else:
                    require("wrong-input game " in output, "Missing launcher input error")
            return output

        run("prepare", folder / "absent.cue", 2)
        require(not (install / "PC").exists() and not (data / "PC").exists(), "Created a player for a missing disc")
        print("PASS. Launcher flags and missing-disc response.", flush=True)
        if not image:
            return
        broken = folder / "bad.iso"
        broken.write_bytes(bytes(2048))
        run("prepare", broken, 2)
        run("prepare", image, 0)
        for item in profile["prepare"]["done"]:
            require(Path(item.replace("{data}", str(data))).is_file(), f"Missing {item}")
        require(not (install / "PC").exists() and not (install / ".parallels").exists(), "Data in the installation")
        pc = data / "PC"
        require(Path((pc / "disc.txt").read_text(encoding="utf-8").strip()) == image, "Wrong disc selected")
        run("start", image, 0, ["--headless", "--vblanks", "4"])
        (pc / "settings.ini").write_text("[Video]\nfullscreen=0\n")
        (pc / "saves/state-1.dss").write_bytes(b"private test fixture")
        def fingerprints():
            return {f: hashlib.sha256((pc / f).read_bytes()).digest() for f in
                    ("disc.txt", "DarkSavior.exe", "SDL3.dll", "settings.ini", "saves/state-1.dss", "parallels.json")}
        original = fingerprints()
        run("prepare", broken, 2)
        require("Already built" in run("prepare", image, 0), "Did not reuse the validated game")
        require(fingerprints() == original, "Existing player or save changed")
        print("PASS. Build, boot, malformed image, repeat preparation and preservation.", flush=True)


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--zip", type=Path, help="Windows ZIP, defaults to the newest local package")
    parser.add_argument("--schema", type=Path, help="Local copy of the official schema, requires jsonschema")
    parser.add_argument("--image", type=Path, help="Run a fresh portable build with downloads and your own US disc")
    args = parser.parse_args()
    archive = args.zip or max((ROOT/"dist").glob("*-Windows-x64.zip"), key=lambda f: f.stat().st_mtime, default=None)
    if not archive:
        parser.error("Run python package_builder.py --windows 0.1.0-preview.1 first.")
    if args.image and not args.image.is_file():
        parser.error("Choose an existing image.")
    profile = inspect(archive, args.schema)
    if sys.platform == "win32":
        exercise(archive, profile, args.image.absolute() if args.image else None)
