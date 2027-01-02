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

from bundle_tools import BUNDLED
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
                    *[name for name in FILES if name.startswith("licenses/")]]
        tools = {"tools/" + name: digest for name, digest in BUNDLED.items()}
        require(sorted(z.namelist()) == sorted(expected + list(tools)), "Unexpected Windows ZIP contents")
        for name, digest in tools.items():
            with z.open(name) as file:
                require(hashlib.file_digest(file, "sha256").hexdigest() == digest, f"Invalid {name}")
        for name in expected[1:]:
            require(z.read(name) == (ROOT / name).read_bytes(), f"Stale {name}")
        exe = z.read("Parallels.exe")
        require(exe.startswith(b"MZ") and len(exe) < 2_000_000, "Unexpected builder binary")
        # The single embedded resource is itself a ZIP. Check the exact sources
        # carried inside the release rather than trusting the adjacent files.
        with ZipFile(io.BytesIO(exe)) as payload:
            require(not any(n.startswith("verify_") or n in {"test_gpu.cpp", "test_menu.cpp", "generate_font.py"}
                            for n in payload.namelist()), "Developer-only files in player compiler")
            require(not {"texture_pack.h", "texture_hd.h", "texture_guide.inc", "TexturePacks.txt"}.intersection(payload.namelist()),
                    "Texture preview files in release compiler")
            require({"verify.py", "test_expand.cpp", "test_raster.cpp", "test_resume.cpp"} <= set(payload.namelist()),
                    "Missing mandatory build checks")
            require(payload.namelist() == list(worker_sources()) and payload.testzip() is None, "Unexpected resources")
            for name in payload.namelist():
                require(payload.read(name) == (ROOT / name).read_text(encoding="utf-8").encode(), f"Stale input {name}")
            require(not any("achieve" in name.lower() or name == "recomplauncher.json" for name in payload.namelist()),
                    "Unexpected achievement dependency in the build worker")
        profile = json.loads(z.read("recomplauncher.json"))
        require("achievements" not in profile, "Unexpected event list in the launcher profile")
    if schema:
        import jsonschema
        jsonschema.Draft7Validator(json.loads(schema.read_bytes())).validate(profile)
    require(profile["format"] == 1 and profile["inputs"][0]["id"] == "game", "Unexpected launcher input")
    # The launcher passes Track 1 alone unless the *label* names the sheet.
    require(".cue" in profile["inputs"][0]["label"].lower(), "CUE sheet would lose CD audio")
    require(profile["inputs"][0]["check"] == {"iso9660": "0BOOT.BIN"}, "Wrong game check")
    keys = [key for setting in profile["settings"] for key in setting["defaults"]]
    require("Video/texture_pack" not in keys and "mods" not in profile["folders"] and
            all(a["id"] != "textures" for a in profile["actions"]), "Texture preview exposed by launcher")
    require(len(keys) == len(set(keys)) and {"Video/motion_rate", "Audio/cd_volume"} <= set(keys),
            "Missing or overlapping launcher controls")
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
        data = install / "recompdata"
        data.mkdir(parents=True)
        scratch = install / ".recomplauncher-tmp"
        scratch.mkdir()
        with ZipFile(archive) as z:
            z.extractall(install)
        env = dict(os.environ, RECOMPLAUNCHER="1", RECOMPLAUNCHER_DATA=str(data),
                   RECOMPLAUNCHER_MODE="desktop", TEMP=str(scratch), TMP=str(scratch), TMPDIR=str(scratch),
                   PATH=os.pathsep.join((os.environ["SystemRoot"] + r"\System32", os.environ["SystemRoot"])))

        def run(mode, disc, status, extra=()):
            action = profile[mode]
            require(action["program"] == ["Parallels.exe"], "Unexpected executable")
            cmd = [install / "Parallels.exe", *(a.replace("{input:game}", str(disc)) for a in action["args"]), *extra]
            result = subprocess.run(cmd, cwd=install, env=env, stdin=subprocess.DEVNULL, stdout=subprocess.PIPE,
                                    stderr=subprocess.STDOUT, timeout=3600, creationflags=subprocess.CREATE_NO_WINDOW)
            output = result.stdout.decode("utf-8", errors="replace")
            if result.returncode != status:
                log = data / "cache/.parallels/build.log"
                if log.exists():
                    print(log.read_text(encoding="utf-8", errors="replace")[-1600:])
                raise RuntimeError(f"{mode} failed ({result.returncode})\n{output[-500:]}")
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
        output = run("prepare", image, 0)
        if image.suffix.lower() == ".cue":
            require("verified with CD audio" in output, "CUE did not keep both tracks")
        for item in profile["prepare"]["done"]:
            require(Path(item.replace("{data}", str(data))).is_file(), f"Missing {item}")
        require(not (install / "PC").exists() and not (install / ".parallels").exists(), "Data in the installation")
        pc = data / "PC"
        player=(pc / "DarkSavior.exe").read_bytes()
        for label in ("Frame rate", "Step smoothing", "When unfocused", "PC shortcuts", "Capture"):
            require(label.encode("utf-16le") in player, f"Missing menu item {label}")
        for marker in ("Use texture pack", "texture_pack", "Parallels HD", "DSART4X1"):
            require(all(marker.encode(enc) not in player for enc in ("utf-8","utf-16le")),
                    "Development assets or settings found in the player")
        require(not (pc / "Textures").exists(), "Fresh release created a texture pack folder")
        require("Use texture pack" not in (pc / "Controls.txt").read_text(encoding="utf-8"),
                "Release controls mention private settings")
        require(Path((pc / "disc.txt").read_text(encoding="utf-8").strip()) == image, "Wrong disc selected")
        run("start", image, 0, ["--headless", "--vblanks", "4"])
        (pc / "settings.ini").write_text("[Video]\nfullscreen=0\naspect=5\ntexture_pack=1\n[Audio]\ncd_volume=65\n")
        # Old installations can contain artwork and player-written notes.
        (pc / "Textures").mkdir()
        notes = pc / "Textures/Readme.txt"
        notes.write_bytes(b"keep my notes")
        (pc / "saves/state-1.dss").write_bytes(b"private test fixture")
        for item in profile["saves"][:-1]:
            file = Path(item.replace("{data}", str(data)))
            file.parent.mkdir(exist_ok=True)
            file.write_bytes(b"save test fixture")
        def fingerprints():
            files = [pc / n for n in ("disc.txt", "DarkSavior.exe", "SDL3.dll", "settings.ini", "parallels.json")]
            return {p: hashlib.sha256(p.read_bytes()).digest() for p in files + [notes] + list((pc / "saves").rglob("*")) if p.is_file()}
        original = fingerprints()
        run("prepare", broken, 2)
        repeat = run("prepare", image, 0)
        require("progress 1 Already built" in repeat, "Did not reuse the validated game")
        require(len({line.split()[1] for line in repeat.splitlines()
                     if line.startswith("progress ") and float(line.split()[1]) < 1}) <= 1, "Unexpected build window")
        require(fingerprints() == original, "Existing player or save changed")
        print("PASS. Build, boot, malformed image, repeat preparation and preservation.", flush=True)


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--zip", type=Path, help="Windows ZIP, defaults to the newest local package")
    parser.add_argument("--schema", type=Path, help="Local copy of the official schema, requires jsonschema")
    parser.add_argument("--image", type=Path, help="Run a fresh offline build using your own US disc")
    args = parser.parse_args()
    archive = args.zip or max((ROOT/"dist").glob("*-Windows-x64.zip"), key=lambda f: f.stat().st_mtime, default=None)
    if not archive:
        parser.error("Run python package_builder.py --windows 0.1.0-preview.1 first.")
    if args.image and not args.image.is_file():
        parser.error("Choose an existing image.")
    profile = inspect(archive, args.schema)
    if sys.platform == "win32":
        exercise(archive, profile, args.image.absolute() if args.image else None)
