"""Build source and Windows archives from explicit lists. Never package PC/ or build/."""
import argparse
import os
from pathlib import Path
import re
import subprocess
import tempfile
from zipfile import ZipFile, ZipInfo, ZIP_DEFLATED

# Only files read by the offline build, its mandatory checks or the player
# installer belong in the embedded worker. Its bytes determine the rebuild key.
WORKER = """
portable.py setup_tools.py bundle_tools.py build_port.py translate.py fixture_lights.py
compile_pc.py decoder.py runtime_port.py state_devices.py verify.py build_shaders.cpp
launcher.cpp dispatch.cpp display.inc fallback.cpp decompiled.cpp m68k_data.c
settings.h settings.cpp settings_draw.cpp startup.inc bindings.h bindings.cpp menu_host.inc
recording.h recording.cpp
achievements.cpp achievements.h achievement_hooks.h achievement_rules.h recomplauncher.json
licenses/recomp-achievements.txt licenses/cjson.txt licenses/rcheevos.txt
third_party/recomp_achievements/sources.txt third_party/recomp_achievements/README.md
checkpoint.h checkpoint.cpp snapshot.h resume.h resume.cpp resume_machine.inc
actions.cpp actions.h stair_camera.cpp stair_camera.h
gpu.h gpu.cpp gpu_crossing.inc gpu_lights.inc gpu_held.inc gpu_layers.inc world_view.h
gpu_scene.h gpu_scene.cpp gpu_visibility.h hd2d.h hd2d_shader.inc gpu_shader.inc colour.h
dialogue.cpp dialogue.h dialogue_glyphs.inc
test_expand.cpp test_raster.cpp test_resume.cpp
Controls.txt licenses/MFB-Oldstyle.txt licenses/saturn-recomp.txt
""".split()

SDK = "third_party/recomp_achievements/"
for relative in (Path(__file__).resolve().parent / SDK / "sources.txt").read_text().splitlines():
    if not re.fullmatch(r"(?:[A-Za-z0-9_]+/)+[A-Za-z0-9_]+\.[ch]", relative):
        raise ValueError(f"Invalid SDK source name {relative!r}")
    WORKER.append(SDK + relative)

# Keep the source archive reproducible without embedding development tools
# or duplicating notices already supplied by the pinned saturnkit archive.
FILES = WORKER + """
.gitattributes .gitignore README.md docs/parallels.svg CONTRIBUTING.md GUIDE.md
Build.cmd generate_font.py package_builder.py builder/Parallels.cs builder/Window.cs
START-HERE.txt LICENSE licenses/saturnkit.txt licenses/llvm-mingw.txt licenses/mingw-w64.txt
test_achievements.cpp verify_achievements.py
test_gpu.cpp test_menu.cpp verify_builder.py verify_actions.py verify_checkpoints.py
verify_depth.py verify_gpu.py verify_maps.py verify_menu.py verify_models.py verify_stairs.py
verify_startup.py verify_wide.py verify_recording.py
""".split()


def validate(root):
    if len(FILES) != len(set(FILES)):
        raise ValueError("Duplicate source entry")
    for name in FILES:
        file = root / name
        if not file.is_file() or file.is_symlink() or file.resolve() != file:
            raise FileNotFoundError(file)
        if file.suffix.lower() not in ("", ".py", ".cpp", ".c", ".h", ".inc", ".cmd", ".txt", ".md", ".cs", ".json", ".svg"):
            raise ValueError(name)
        if "\x00" in file.read_text(encoding="utf-8"):
            raise ValueError(f"Unexpected binary in {name}")


def package():
    root = Path(__file__).resolve().parent
    out = root / "DarkSavior-Builder.zip"
    validate(root)
    with ZipFile(out, "w", ZIP_DEFLATED, compresslevel=9) as z:
        for name in FILES:
            z.write(root / name, "DarkSavior/" + name)
    with ZipFile(out) as z:
        if z.testzip() or z.namelist() != ["DarkSavior/" + name for name in FILES]:
            raise RuntimeError("Builder archive integrity check failed")
    print(f"{out} contains {len(FILES)} source and documentation files.")


def worker_sources():
    return sorted(WORKER)


def build_windows(directory, root=None):
    root = root or Path(__file__).resolve().parent
    validate(root)
    compiler = Path(os.environ["SystemRoot"]) / "Microsoft.NET/Framework64/v4.0.30319/csc.exe"
    payload = directory / "builder.zip"
    exe = directory / "Parallels.exe"
    # Stable order, timestamps and line endings. A guide or UI edit shouldn't
    # force a player with a verified executable to recompile their entire disc.
    with ZipFile(payload, "w") as z:
        for name in worker_sources():
            z.writestr(ZipInfo(name), (root/name).read_text(encoding="utf-8").encode("utf-8"), ZIP_DEFLATED)
    subprocess.run([compiler, "/nologo", "/optimize+", "/target:winexe", "/platform:x64",
                    "/r:System.IO.Compression.dll", "/r:System.Windows.Forms.dll", "/r:System.Drawing.dll",
                    "/r:System.Web.Extensions.dll", "/codepage:65001",
                    "/resource:" + str(payload) + ",builder.zip", "/out:" + str(exe),
                    root/"builder/Parallels.cs", root/"builder/Window.cs"], check=True)
    return exe


def windows(version):
    if not re.fullmatch(r"\d+\.\d+\.\d+(?:-[a-z0-9.-]+)?", version):
        raise ValueError("Expected a version such as 0.1.0-preview.1")
    root = Path(__file__).resolve().parent
    from bundle_tools import prepare
    tools = prepare(root / "build/release-tools")
    folder = root / "dist"
    folder.mkdir(exist_ok=True)
    archive = folder / f"DarkSavior-Parallels-v{version}-Windows-x64.zip"
    with tempfile.TemporaryDirectory(dir=folder) as tmp:
        candidate = Path(tmp) / archive.name
        exe = build_windows(Path(tmp), root)
        with ZipFile(candidate, "w", ZIP_DEFLATED) as z:
            z.write(exe, exe.name)
            for name in ["recomplauncher.json", "START-HERE.txt", "LICENSE", *[n for n in FILES if n.startswith("licenses/")]]:
                z.write(root / name, name)
            for name, source in tools.items():
                z.write(source, name)
        with ZipFile(candidate) as z:
            if z.testzip():
                raise RuntimeError("Corrupt Windows package")
        candidate.replace(archive)
    print("Windows builder", archive)
    return archive


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--windows", metavar="VERSION", help="Package the portable Windows builder")
    args = parser.parse_args()
    if args.windows:
        windows(args.windows)
    else:
        package()
