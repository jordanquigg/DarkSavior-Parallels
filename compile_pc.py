"""Incremental MinGW build of the translated SH-2 modules and saturnkit runtime."""
import concurrent.futures
import hashlib
import json
import os
from pathlib import Path
import re
import shutil
import subprocess
import sys
from runtime_port import runtime_files

RT = Path("saturnkit/runtime")
GEN = Path("build/generated")
M68K = RT / "third_party/musashi"
SDL = Path("deps/SDL3-3.4.22/x86_64-w64-mingw32")
OBJ = Path("build/obj")
PC = Path("PC")
SDK = Path("third_party/recomp_achievements")
SDK_FILES = [SDK / f for f in (Path(__file__).resolve().parent / SDK / "sources.txt").read_text().splitlines()]
# The portable toolchain supplies its own relative search prefix. WinLibs
# otherwise splits default-manifest.o at spaces in its installation path.
COMPILER_FLAGS = []


def signature(paths, flags):
    h = hashlib.sha256(repr(flags).encode())
    for path in paths:
        h.update(path.read_bytes())
    return h.hexdigest()


def build_achievement_list():
    # The launcher manifest is also the offline test player's source of names.
    rows = json.loads(Path("recomplauncher.json").read_text(encoding="utf-8"))["achievements"]
    events = set()
    output = []
    for i, row in enumerate(sorted(rows, key=lambda r: r["id"]), 1):
        name = row["event"]
        if row["id"] != i or name in events or not re.fullmatch("[a-z0-9_]+", name):
            raise ValueError(f"Invalid achievement {i}")
        events.add(name)
        output.append(f'{{{json.dumps(name)}, L{json.dumps(row["title"])}}},\n')
    (OBJ / "achievement_list.inc").write_text("".join(output), encoding="utf-8")


def build_shaders():
    # Generate an include locally. Never take executable shader bytecode
    # from a save, the disc or a user-editable runtime cache.
    helper = Path("build_shaders.cpp")
    output = OBJ / "gpu_programs.inc"
    stamp = output.with_suffix(".stamp")
    flags = ["g++", *COMPILER_FLAGS, "-static", "-std=gnu++20", "-O2"]
    key = signature([helper, Path("gpu_shader.inc"), Path("hd2d_shader.inc")], flags)
    if output.is_file() and stamp.is_file() and stamp.read_text() == key:
        return
    print("Compiling Direct3D shaders", flush=True)
    tool = OBJ / "build_shaders.exe"
    subprocess.run([*flags, helper, "-o", tool], check=True)
    data = subprocess.check_output([tool])
    if not data or data.count(b"Code[]={") != 9:
        raise RuntimeError("Incomplete Direct3D shader output")
    output.write_bytes(data)
    stamp.write_text(key)


def compile_one(src):
    obj = OBJ / (src.name + ".o")
    stamp = obj.with_suffix(".stamp")
    if src in SDK_FILES:
        flags = ["gcc", "-std=gnu11", "-D_WIN32_WINNT=0x0601", "-DRC_DISABLE_LUA", f"-I{SDK}/include",
                 f"-I{SDK}/third_party/cjson", f"-I{SDK}/third_party/rcheevos/include",
                 f"-I{SDK}/third_party/rcheevos/src"]
        headers = [p for p in SDK_FILES if p.suffix == ".h"]
    elif src.suffix == ".c":
        flags = ["gcc", "-std=gnu11", "-w"]
        headers = list(sorted(M68K.rglob("*.h")))
    else:
        flags = ["g++", "-std=gnu++20", "-DNOMINMAX"]
        headers = [RT / "sh2.h"] if src.parent == GEN else sorted(RT.glob("*.h"))
        if src.parent == GEN:
            headers.append(Path("resume.h"))
            flags.append("-I.")
            header = GEN / (src.stem.rsplit("_", 1)[0] + "_funcs.h")
            if header.exists():
                headers.append(header)
    flags.extend([*COMPILER_FLAGS, "-O2", "-fno-strict-aliasing", f"-I{RT}", f"-I{M68K}", f"-I{SDL}/include"])
    if src.parent == Path("build/runtime") or src.name in (
            "test_menu.cpp","test_gpu.cpp","test_raster.cpp","resume.cpp","test_resume.cpp","stair_camera.cpp",
            "decompiled.cpp","fallback.cpp","checkpoint.cpp","gpu_scene.cpp","gpu.cpp"):
        headers.extend((Path("resume.h"),Path("snapshot.h")))
        flags.append("-I.")
    if src.name in ("test_menu.cpp","test_gpu.cpp"):
        headers.append(Path("build/runtime/host.cpp"))
    if src.name=="test_gpu.cpp":
        headers.extend(Path(n) for n in ("actions.h","stair_camera.h","settings.h","checkpoint.h","gpu.h"))
    if src.name == "test_raster.cpp":
        headers.append(Path("build/runtime/vdp1.cpp"))
    if src.name == "settings_draw.cpp":
        headers.append(Path("startup.inc"))
    if src.name in ("recording.cpp", "sound.cpp", "host.cpp", "settings_draw.cpp", "test_gpu.cpp", "test_menu.cpp"):
        headers.append(Path("recording.h"))
    if src.name in ("gpu.cpp","host.cpp","test_menu.cpp","test_gpu.cpp","dialogue.cpp"):
        headers.append(Path("colour.h"))
    if src.name in ("settings.cpp", "settings_draw.cpp", "host.cpp", "test_menu.cpp", "test_gpu.cpp", "sound.cpp", "cdblock.cpp",
                    "checkpoint.cpp", "resume.cpp", "launcher.cpp", "smpc.cpp", "video.cpp", "machine.cpp"):
        headers.extend((Path("settings.h"), Path("checkpoint.h"), Path("bindings.h")))
        flags.append("-I.")
    if src.name == "dispatch.cpp":
        headers.append(Path("build/runtime/probes.inc"))
        flags.append("-Ibuild/runtime")
    if src.name == "fallback.cpp":
        headers.append(Path("build/runtime/operations.inc"))
        flags.append("-Ibuild/runtime")
    if src.name == "player_modules.cpp":
        # The table includes all generated function headers. They in turn
        # use project headers for snapshot resume and field observers.
        flags.extend(["-I.", f"-I{GEN}"])
        headers.extend(sorted(GEN.glob("*_funcs.h")))
        headers.extend(Path(n) for n in ("resume.h", "actions.h", "stair_camera.h", "world_view.h"))
    if src.name=="actions.cpp":
        headers.extend((Path("resume.h"),Path("snapshot.h"),GEN/"p_p002_funcs.h"))
        flags.extend(["-I.",f"-I{GEN}"])
    if src.name=="bindings.cpp":
        headers.extend((Path("bindings.h"),Path("actions.h")))
    if src.stem.startswith(("p_p002","p_p004")) or src.name in ("actions.cpp","host.cpp","test_menu.cpp","smpc.cpp","checkpoint.cpp"):
        headers.append(Path("actions.h"))
    if src.stem.startswith("p_p002") or src.name in ("stair_camera.cpp","scu.cpp","vdp1.cpp","host.cpp",
            "test_menu.cpp","test_raster.cpp","launcher.cpp","checkpoint.cpp","settings.cpp"):
        headers.append(Path("stair_camera.h"))
    if src.stem.startswith("p_p002") or src.name in ("scu.cpp","gpu_scene.cpp","gpu.cpp","vdp1.cpp","vdp2.cpp","host.cpp","test_menu.cpp","test_gpu.cpp","test_raster.cpp"):
        headers.append(Path("world_view.h"))
    if src.name in ("gpu_scene.cpp","gpu.cpp","vdp1.cpp","vdp2.cpp","host.cpp","test_menu.cpp","test_gpu.cpp","test_raster.cpp"):
        headers.append(Path("gpu_scene.h"))
    if src.name in ("gpu_scene.cpp","test_raster.cpp"):
        headers.append(Path("gpu_visibility.h"))
    if src.name=="gpu_scene.cpp":
        headers.append(Path("stair_camera.h"))
        headers.append(Path("gpu_crossing.inc"))
        headers.append(Path("gpu_lights.inc"))
        headers.append(GEN / "fixtures.inc")
    if src.name in ("gpu.cpp","host.cpp","test_menu.cpp","settings_draw.cpp"):
        headers.append(Path("gpu.h"))
    if Path("settings.h") in headers or Path("gpu.h") in headers:
        headers.append(Path("hd2d.h"))
    if src.name=="gpu.cpp":
        headers.append(OBJ / "gpu_programs.inc")
        flags.append(f"-I{OBJ}")
    if src.name=="vdp2.cpp":
        headers.append(Path("gpu_layers.inc"))
    if src.name in ("vdp1.cpp","test_raster.cpp"):
        headers.append(Path("gpu_held.inc"))
    if src.name in ("dialogue.cpp","vdp2.cpp","gpu.cpp","host.cpp","test_menu.cpp","test_gpu.cpp"):
        headers.append(Path("dialogue.h"))
    if src.name=="dialogue.cpp":
        headers.append(Path("dialogue_glyphs.inc"))
    if src.name in ("launcher.cpp", "host.cpp", "checkpoint.cpp", "video.cpp",
                    "test_menu.cpp", "test_gpu.cpp", "achievements.cpp"):
        headers.append(Path("achievements.h"))
    if src.stem.startswith(("p_p002", "p_p003", "p_p004")) or src.name in ("achievements.cpp", "player_modules.cpp"):
        headers.append(Path("achievement_hooks.h"))
    if src.name in ("achievements.cpp", "test_achievements.cpp"):
        flags.extend([f"-I{SDK}/include", f"-I{OBJ}"])
        headers.extend([Path("achievements.h"), Path("achievement_hooks.h"), Path("achievement_rules.h"),
                        SDK/"include/rl_achievements.h", OBJ/"achievement_list.inc"])
    key = signature([src, *headers], flags)
    if not obj.exists() or not stamp.exists() or stamp.read_text() != key:
        print("Compiling", src.name, flush=True)
        subprocess.run([*flags, "-c", src, "-o", obj], check=True)
        stamp.write_text(key)
    return obj


def link(target, objects, libs=()):
    line = ["g++", *COMPILER_FLAGS, "-static", "-Wl,--stack,16777216", "-o", target, *objects, *libs]
    params = OBJ / (target.stem + ".rsp")
    params.write_text(subprocess.list2cmdline([str(x).replace("\\", "/") for x in line[1:]]))
    subprocess.run(["g++", "@" + str(params)], check=True)


def build(jobs=10, menu_test=False, gpu_test=False, progress=None):
    from translate import INPUTS, BOOT_HASH
    boot = INPUTS/"0BOOT.BIN"
    if not boot.is_file() or not (GEN/"fixtures.inc").is_file() or hashlib.sha256(boot.read_bytes()).hexdigest()!=BOOT_HASH:
        raise SystemExit("Translate the US disc with Build.cmd before compiling.")
    if not shutil.which("g++") or not shutil.which("gcc"):
        raise SystemExit("Install 64-bit MinGW-w64 with C++20 and put gcc and g++ on PATH.")
    if not (SDL / "bin/SDL3.dll").is_file():
        raise SystemExit("Missing SDL3. Run the project setup first.")
    OBJ.mkdir(exist_ok=True, parents=True)
    build_achievement_list()
    build_shaders()
    PC.mkdir(exist_ok=True)
    (PC / "saves").mkdir(exist_ok=True)
    gen = [GEN / name for name in re.findall(r"^    (\w+\.cpp)", (GEN / "CMakeLists.txt").read_text(), re.M)]
    # Keep the synthetic OPTEST module out of the player. Its base address
    # lies in the same RAM that overlays use during the game.
    player_table = Path("build/player_modules.cpp")
    registry = (GEN / "modules.cpp").read_text()
    items = [line for line in registry.splitlines() if "p_optest" not in line]
    count = sum("::module," in line for line in items)
    player_table.write_text(re.sub(r"g_sh2_nmodules = \d+", f"g_sh2_nmodules = {count}", "\n".join(items)))
    common = [p for p in gen if p.name != "modules.cpp" and "p_optest" not in p.name]
    overrides = {p.name: p for p in runtime_files()}
    if menu_test or gpu_test:
        if PC == Path("PC"):
            raise ValueError("Menu tests must use a separate output folder")
        overrides["host.cpp"] = Path("test_gpu.cpp" if gpu_test else "test_menu.cpp")
    common += [overrides["core.cpp"], Path("fallback.cpp"), Path("decompiled.cpp"), Path("actions.cpp"), Path("stair_camera.cpp")]
    common.append(Path("gpu_scene.cpp"))
    tests = [RT / "services_stub.cpp", Path("test_resume.cpp"), overrides["selftest.cpp"], *[p for p in gen if p not in common]]
    runtime = [overrides.get(p.name, p) for p in sorted(RT.glob("*.cpp"))
               if p.name not in ("core.cpp", "selftest.cpp", "services_stub.cpp")]
    runtime += [M68K / f for f in ("m68kops.c", "m68kcpu.c", "m68kdasm.c", "softfloat/softfloat.c")]
    runtime += [Path("achievements.cpp"), *[p for p in SDK_FILES if p.suffix == ".c"]]
    runtime += [Path("dispatch.cpp"), Path("launcher.cpp"), Path("settings.cpp"), Path("settings_draw.cpp"), Path("bindings.cpp"), Path("recording.cpp"),
                Path("checkpoint.cpp"), Path("resume.cpp"), Path("gpu.cpp"), Path("dialogue.cpp"), Path("m68k_data.c"), player_table]
    expansion_test = Path("test_expand.cpp")
    raster_test = Path("test_raster.cpp")
    sources = common + tests + runtime + [expansion_test, raster_test]
    with concurrent.futures.ThreadPoolExecutor(max_workers=jobs) as pool:
        obj = {}
        for src, compiled in zip(sources, pool.map(compile_one, sources)):
            obj[src] = compiled
            if progress:
                progress(len(obj), len(sources))
    link(PC / "DarkSavior.exe", [obj[s] for s in common + runtime],
         [SDL / "lib/libSDL3.dll.a", "-lcomdlg32", "-lshell32", "-lgdi32", "-lole32", "-lmfuuid", "-mwindows", "-s"])
    shutil.copy2(SDL / "bin/SDL3.dll", PC)
    licenses = PC / "licenses"
    licenses.mkdir(exist_ok=True)
    for src, name in [(SDL.parent / "LICENSE.txt", "SDL3.txt"),
                      (RT.parent / "LICENSE", "saturnkit.txt"),
                      (RT.parent / "THIRD_PARTY.md", "saturnkit-third-party.md"),
                      (Path("licenses/saturn-recomp.txt"), "saturn-recomp.txt"),
                      (Path("licenses/MFB-Oldstyle.txt"), "MFB-Oldstyle.txt"),
                      *((Path("licenses")/name, name) for name in
                        ("recomp-achievements.txt", "cjson.txt", "rcheevos.txt"))]:
        shutil.copy2(src, licenses / name)
    shutil.copy2("Controls.txt", PC)
    link(Path("build/selftest.exe"), [obj[s] for s in common + tests])
    link(Path("build/test_expand.exe"), [obj[s] for s in common + [RT / "services_stub.cpp", Path("test_resume.cpp"), player_table, expansion_test]])
    subprocess.run(["build/test_expand.exe"], check=True)
    link(Path("build/test_raster.exe"), [obj[raster_test]])
    subprocess.run(["build/test_raster.exe"], check=True)
    print("Built", PC / "DarkSavior.exe", flush=True)


if __name__ == "__main__":
    os.chdir(Path(__file__).resolve().parent)
    build(int(sys.argv[1]) if len(sys.argv) > 1 else 10)
