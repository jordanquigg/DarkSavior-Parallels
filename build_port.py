"""Build Dark Savior from the player's local US disc."""
import argparse
import os
from pathlib import Path
import shutil
import subprocess
import sys

HOME = Path(__file__).resolve().parent


def choose_image():
    from tkinter import Tk, filedialog
    window = Tk()
    window.withdraw()
    image = filedialog.askopenfilename(
        title="Dark Savior (USA) - choose the CUE for CD audio",
        filetypes=[("Saturn disc", "*.cue *.iso *.bin")])
    window.destroy()
    return image


def build_player(image, jobs, output=None, report=None):
    """Run the same translation and checks for the command line and portable builder."""
    import compile_pc
    from translate import translate
    if output is not None:
        compile_pc.PC = Path(output)
    print("Identifying the disc and translating code from", image.name, flush=True)
    modules = translate(image)
    game = [m for m in modules if m.name != "OPTEST"]
    print(f"{len(game)} game modules, {sum(len(m.entries) for m in game)} function entries.")

    def progress(done, count):
        report(0.48 + 0.40 * done / count, f"Compiling the player   {done} / {count}")

    if report:
        report(0.48, "Compiling the renderer and game")
    compile_pc.build(jobs, progress=progress if report else None)
    if report:
        report(0.90, "Checking the compiled player against your disc")
    subprocess.run([compile_pc.PC / "DarkSavior.exe", "--check", image], check=True)
    test = ["build/selftest.exe", "build/generated/selftest/optest.txt"]
    subprocess.run(test, env={k: v for k, v in os.environ.items() if k != "DS_TEST_FALLBACK"}, check=True)
    subprocess.run(test, env=dict(os.environ, DS_TEST_FALLBACK="1"), check=True)


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("image", nargs="?", help="CUE with BIN tracks, or data ISO/BIN")
    parser.add_argument("-j", "--jobs", type=int, default=min(os.cpu_count() or 4, 10))
    parser.add_argument("--verify", action="store_true", help="also play through the first cabin headlessly")
    args = parser.parse_args()
    if args.jobs < 1:
        parser.error("jobs must be positive")
    image = args.image or choose_image()
    if not image:
        return 1
    image = Path(image).resolve()
    if not image.is_file():
        parser.error(f"Disc image not found at {image}")
    os.chdir(HOME)
    if (not (HOME / "saturnkit/recomp/__main__.py").exists() or
            not (HOME / "deps/SDL3-3.4.22/x86_64-w64-mingw32/bin/SDL3.dll").is_file()):
        from setup_tools import main as prepare_tools
        prepare_tools()
    from compile_pc import SDL, PC
    if not (SDL / "bin/SDL3.dll").is_file():
        raise SystemExit("Missing SDL3. Run python setup_tools.py first.")
    if not all(shutil.which(cmd) for cmd in ("g++", "gcc")):
        raise SystemExit("Install MinGW-w64 with C++20 and add its bin folder to PATH.")
    try:
        build_player(image, args.jobs)
    except (ValueError, KeyError, IndexError) as e:
        raise SystemExit(f"Could not read the US game image. {e}") from e
    if args.verify:
        subprocess.run([sys.executable, "verify.py", image], check=True)
    (PC / "disc.txt").write_text(str(image) + "\n", encoding="utf-8")
    print("Ready to play. Open", (PC / "DarkSavior.exe").resolve())
    return 0


if __name__ == "__main__":
    sys.exit(main())
