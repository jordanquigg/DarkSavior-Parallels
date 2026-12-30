"""Build source and Windows archives from explicit lists. Never package PC/ or build/."""
import argparse
import os
from pathlib import Path
import re
import subprocess
import tempfile
from zipfile import ZipFile, ZipInfo, ZIP_DEFLATED

FILES = """
README.md docs/parallels.svg CONTRIBUTING.md GUIDE.md ROADMAP.md Controls.txt TexturePacks.txt
Build.cmd .gitignore .gitattributes setup_tools.py bundle_tools.py build_port.py portable.py
builder/Parallels.cs builder/Window.cs recomplauncher.json LICENSE START-HERE.txt verify_builder.py
translate.py fixture_lights.py compile_pc.py decoder.py runtime_port.py verify.py package_builder.py
launcher.cpp dispatch.cpp display.inc fallback.cpp decompiled.cpp test_expand.cpp
settings.h settings.cpp settings_draw.cpp startup.inc bindings.h bindings.cpp menu_host.inc checkpoint.h checkpoint.cpp
snapshot.h state_devices.py resume.h resume.cpp resume_machine.inc test_resume.cpp m68k_data.c
actions.cpp actions.h stair_camera.cpp stair_camera.h
gpu_crossing.inc gpu_lights.inc gpu_held.inc verify_maps.py verify_depth.py verify_wide.py verify_textures.py build_shaders.cpp colour.h texture_pack.h texture_guide.inc
dialogue.cpp dialogue.h dialogue_glyphs.inc generate_font.py licenses/MFB-Oldstyle.txt
gpu.h gpu.cpp hd2d.h hd2d_shader.inc gpu_shader.inc gpu_scene.h gpu_scene.cpp gpu_visibility.h gpu_layers.inc world_view.h test_gpu.cpp verify_gpu.py
test_menu.cpp test_raster.cpp verify_menu.py verify_startup.py verify_checkpoints.py verify_actions.py verify_stairs.py
licenses/saturnkit.txt licenses/saturn-recomp.txt licenses/llvm-mingw.txt licenses/mingw-w64.txt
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
    for name in sorted(FILES):
        if name.endswith((".py", ".h", ".cpp", ".c", ".inc", ".txt")) and not (
                name.startswith("verify_") or name in ("START-HERE.txt", "package_builder.py", "generate_font.py",
                                                        "licenses/llvm-mingw.txt", "licenses/mingw-w64.txt")):
            yield name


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
