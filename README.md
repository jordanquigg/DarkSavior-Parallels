# Dark Savior: Parallels

A Windows x64 recompilation of **Dark Savior** for Sega Saturn. Build a native player from your own US disc, keep the original presentation or turn on widescreen, higher resolution and smoother camera movement.

**Experimental preview** · [Player guide](GUIDE.md) · [Controls](Controls.txt) · [Development status](ROADMAP.md) · [Texture packs](TexturePacks.txt)

> You supply the game. This repository contains the builder, runtime adaptations, renderer and tests. No game image, translated game modules, music, BIOS or prebuilt game executable is included. A full playthrough of every route remains unverified.

## Play on Windows

1. Extract the **Windows-x64** ZIP from [Releases](../../releases) to a writable folder. If you have a source checkout instead, [build the ZIP locally](#build-the-windows-zip).
2. Open **Parallels.exe**. Drop your **Dark Savior (USA)** CUE into the window or use **Browse**.
3. Select **Build game**. The builder downloads portable tools, checks your disc, recompiles the game and tests the result. Allow several minutes on the first run.
4. Select **Play game**. Next time, open `PC\DarkSavior.exe` directly. Keep your disc files available.

Use **Windows 10 or 11 x64**, .NET Framework 4.8 and **2 GB free** in addition to your disc. The first build downloads about 293 MB. It keeps the tools in the build folder. There is no system compiler installation or administrator step. The enhanced renderer requires Direct3D 11 feature level 11.0. Software rendering is available.

### Which disc works?

| Your copy | Result |
| --- | --- |
| US **MK-81304 V1.000** CUE with both original BIN tracks | Recommended. Includes CD audio. |
| Original US data ISO or raw Mode 1 data BIN | Plays without the separate CD audio track. |
| EU, Japanese, CHD or an ISO rebuilt from loose files | Unsupported. |

Only the builder's tools are downloaded. It reads and verifies the disc locally. If a track is missing, check the filenames in the CUE. If you move the image later, use **Change disc** or drop the CUE onto the game executable.

### RecompLauncher

The Windows ZIP includes an [Easy Setup profile](recomplauncher.json). In a local developer build, add the extracted folder in RecompLauncher, select your CUE and run setup. **Play** starts the game directly. This integration is experimental. Inclusion in the public catalogue requires separate review.

### Getting started

Press **Enter** to start, **Z** to confirm and **F1** for settings. With a controller, **Start** begins play and **Back/View** opens settings. The Modern layout uses **A** to talk or jump, **X** to pick up or attack, and **Y** for the notebook. Choose **Original** for the Saturn mapping.

- **Video** supports software or GPU rendering up to 4×, 16:9, 21:9 and 32:9, optional 60 FPS motion, true transparency, HD filters and custom textures.
- **Game** offers the redesigned or original startup screens and five save profiles. **Controls** has separate keyboard and controller bindings.
- **F5** saves a snapshot, **F6** changes slot and **F9 twice** restores it. Keep using in-game saves for long-term progress. Snapshots depend on the build and disc layout.

Before updating, close the game and back up `PC/saves` and `PC/settings.ini`. Extract a newer ZIP into the same folder and run **Parallels.exe** again. RecompLauncher keeps its own player and saves under its data folder.

## Build the Windows ZIP

On Windows with Python 3.12 and the .NET Framework C# compiler, run this from the repository root. This step needs no disc.

```powershell
python package_builder.py --windows 0.1.0-preview.1
python verify_builder.py
```

The file in `dist/` contains the graphical builder, its project sources embedded as a resource, launcher metadata and notices. Only the local build step generates `PC/DarkSavior.exe`. To work directly with Git, Python and MinGW-w64, follow the [source build guide](GUIDE.md#build-from-your-own-disc).

The portable build uses [embedded Python](https://www.python.org/downloads/release/python-31210/), [saturnkit](https://github.com/vs-sr-dev/saturnkit/tree/3e03fb9f838b229d959f9f15f31b49fafbce4c04), [SDL3](https://github.com/libsdl-org/SDL/releases/tag/release-3.4.22) and [WinLibs GCC](https://github.com/brechtsanders/winlibs_mingw/releases/tag/16.2.0posix-23.1.3-14.0.0-ucrt-r3). Download URLs and SHA-256 checks are in [the bootstrap](builder/Parallels.cs), [the worker](portable.py) and [dependency setup](setup_tools.py).

## How it works

[The translator](translate.py) identifies 33 SH-2 modules from the US release. The build generates C++ from the player's disc and links it with the adapted Saturn runtime. Unmapped SH-2 entries have an interpreter fallback. Rendering, sound and other Saturn hardware services still run through the runtime. See [verification and limits](GUIDE.md#verification-and-limits) for the distinction between regression tests and full game coverage.

## Reporting problems

Include the build version, area, steps to reproduce, renderer and relevant F1 settings. For setup, the local log is `.parallels/build.log` or `cache/.parallels/build.log` under RecompLauncher. Remove private paths before quoting an error. Keep disc images, generated C++, player binaries, snapshots, configuration files and full logs off public issue threads.

## Credits and licence

[MIT](LICENSE) covers this project's original code. [Third-party notices](licenses) apply to the respective components, including saturnkit, saturn-recomp and MFB Oldstyle. Generated builds include additional notices under `PC/licenses`. This independent project is unaffiliated with Sega and Climax Entertainment. The original game and its assets remain the property of their respective owners.
