# ![Dark Savior — Parallels](docs/parallels.svg)

<p align="center">
  <strong><a href="https://github.com/jordanquigg/DarkSavior-Parallels/releases">Download the Windows builder</a></strong>
  &nbsp; ◆ &nbsp; <a href="GUIDE.md">Player guide</a>
  &nbsp; ◆ &nbsp; <a href="Controls.txt">Controls</a>
  &nbsp; ◆ &nbsp; <a href="CONTRIBUTING.md">Source guide</a>
</p>

**Dark Savior: Parallels** brings the US Sega Saturn game to Windows x64. Give the builder your own disc image and it compiles a native player on your PC. You can keep the original framing or pull the camera back, see more of the world in widescreen and play with modern controls.

**Experimental preview.** The game is playable through the opening ship section, F-Bilan and into Jailer’s Island. Testing continues across the different routes. A complete playthrough of every route remains unverified.

> **[Download Preview 18 for Windows x64](https://github.com/jordanquigg/DarkSavior-Parallels/releases/tag/v0.1.0-preview.18)**. This build fixes gaps in Drizzit during camera turns and scenery showing through movies. RecompAchievements remains available on the [achievements branch](https://github.com/jordanquigg/DarkSavior-Parallels/tree/achievements) and is absent from the Windows download.

## Play on Windows

1. Download the **Windows-x64.zip** asset from [Releases](https://github.com/jordanquigg/DarkSavior-Parallels/releases) and extract the entire archive to a writable folder. Keep `tools` beside `Parallels.exe`.
2. Open **Parallels.exe**. Drop in your **Dark Savior (USA)** CUE or choose **Browse**.
3. Select **Build game**. The builder checks the disc, translates the game code and tests the player offline. Allow several minutes.
4. Choose **Play game**. For later sessions, open `PC\DarkSavior.exe` directly. Keep the disc files where the player can read them.

Press **Enter** or **Start** at the title, then **Z** or the bottom face button to confirm. **F1** or **Back/View** opens settings.

**First launch.** On a Direct3D 11 PC, new installs start fullscreen at 16:9 with GPU 4×, 60 FPS, blended transparency, Full HD-2D, HD dialogue and a +15% exploration camera. Press **F11** for a window. Try **2×** internal resolution on slower PCs. Updates keep your choices. To restore defaults, use **Reset tab** on each settings page.

### Requirements

| | What you need |
| --- | --- |
| Game | **Dark Savior (USA), MK-81304 V1.000** for Sega Saturn |
| Recommended image | Original CUE with both BIN tracks beside it, including CD audio |
| Data-only image | Original US ISO or raw Mode 1 BIN. The separate CD audio track will be absent. |
| PC | Windows 10 or 11 x64, .NET Framework 4.8, 2 GB free after extraction, in addition to your disc |
| Graphics | Direct3D 11 feature level 11.0 for enhancements. Software 1× is available. |
| First build | The Windows ZIP includes Python, the compiler, SDL3 and saturnkit. No separate BIOS or tool installation is needed. |

The builder checks the image locally. European and Japanese releases, CHD files and ISOs rebuilt from loose files are unsupported. If the player loses track of your disc, drag the CUE onto `DarkSavior.exe`.

## Features

- **Widescreen and ultrawide.** Render 3D scenery up to 4× at 16:9, 21:9 or 32:9. Dialogue and the HUD stay centred. Adjust camera distance separately and soften stair movement while keeping jumps responsive.
- **[Frame rate](GUIDE.md#frame-rate).** Choose Original or 60 FPS for compatible 3D scenes.
- **[HD-2D](GUIDE.md#hd-2d).** Choose Off, Light, Full or Custom. Soften shadows under characters, light the walls around torches and neon signs, or gently blur distant scenery in any 3D scene. Hold **Space** or **Y** in Video and tap left or right to compare the same frame.
- **[Artwork and text](GUIDE.md#hd-dialogue-font).** Blend checkerboard transparency and choose HD or original dialogue lettering.
- **Modern or Original controls.** Remap keyboard and controller independently. Reveal the rest of the current line without advancing it or choosing an answer.
- **[Save states](GUIDE.md#save-states).** Five separate profiles, each with **three slots**. Each slot keeps a thumbnail, timestamp and previous version. Load in the same window, optionally pause, or undo the last load.

## Controls

The **Modern** preset uses the following defaults. Change either device in **F1 → Controls**. The [full reference](Controls.txt) includes the Original layout, binding conflicts and PC shortcuts.

| Action | Keyboard | Controller |
| --- | --- | --- |
| Move | Arrow keys | D-pad or left stick |
| Talk, use a door, jump or confirm | Z | A |
| Attack, pick up or reveal text | X | X |
| Open the notebook | A | Y |
| Jump without interacting or cancel | S | B |
| Run with a direction | C | RB |
| Camera with a direction | Q / W | LT / RT |
| Start or pause | Enter | Start |
| Open settings | F1 | Back / View |

**F5** saves immediately. **F6** cycles slots 1–3. Press **F9 twice** to load. **F1 → Save / Load → Undo load** returns to the moment before the last load. **F11** toggles fullscreen and **F12** takes a screenshot.

**F8** starts or stops a [1080p gameplay recording](GUIDE.md#capture). Use **F1 → Game → Capture → Open recordings** to find your clips.

Keep in-game saves for long-term progress. Snapshots can depend on the build and disc layout. Before updating, close the game and back up `PC/saves` and `PC/settings.ini`. Extract a newer builder into the same folder and build again.

## Build the current source

The project includes the Windows builder, translator, runtime adaptations, renderer, input and save systems, tests and packaging scripts. The builder generates the game-specific C++ and fixture tables from your disc. The repository and release ZIP contain no game image, translated game modules, music, BIOS or playable game binary.

### Make the graphical builder

On Windows with Python 3.12 and the .NET Framework C# compiler, run these commands from a checkout or extracted [source ZIP](https://github.com/jordanquigg/DarkSavior-Parallels/archive/refs/heads/main.zip). Packaging requires no disc. The first run downloads the tools into `build/release-tools` and checks their SHA-256 hashes against [bundle_tools.py](bundle_tools.py). Later runs reuse the verified cache.

```powershell
python package_builder.py --windows 0.1.0-local
python verify_builder.py --zip dist/DarkSavior-Parallels-v0.1.0-local-Windows-x64.zip
```

Extract the resulting ZIP from `dist` and follow [Play on Windows](#play-on-windows).

### Build a player directly

With Git, Python 3.12 and 64-bit MinGW-w64 GCC with C++20 on your PATH, drag your CUE onto **Build.cmd** or run the following from PowerShell with your own path.

```powershell
python setup_tools.py
python build_port.py "D:\Games\Dark Savior (USA).cue" --verify
.\PC\DarkSavior.exe
```

See the [source guide](CONTRIBUTING.md) for a map of the code, dependency pins and checks. The [technical guide](GUIDE.md#what-gets-recovered) covers translation and the interpreter fallback for unmapped code.

### RecompLauncher

The Windows ZIP contains an [Easy Setup profile](recomplauncher.json). Select your **US .cue** with both tracks beside it, run setup and choose **Play**. Keep the original files in place. A data-only image leaves out the CD audio track. The launcher has 14 settings. Press **F1** in the game for the full set of options.

The launcher keeps its own installation in `recompdata`. The profile lists the five in-game save banks and `PC/settings.ini` for backup. Save states stay local. You can also use the [standalone builder](#play-on-windows).

## Report a problem

[Open an issue](https://github.com/jordanquigg/DarkSavior-Parallels/issues/new) with your build or commit, the route and location, exact steps and relevant F1 settings. For graphical issues, include the renderer, aspect ratio, internal resolution and whether the problem persists with HD-2D off.

For setup problems, check `.parallels/build.log` or `cache/.parallels/build.log` under RecompLauncher. Quote the relevant error after removing personal paths. Keep disc files, translated code, player binaries, snapshots, settings and full logs private.

## Credits and licence

Built with [saturnkit](https://github.com/vs-sr-dev/saturnkit/tree/3e03fb9f838b229d959f9f15f31b49fafbce4c04), saturn-recomp and [SDL3](https://github.com/libsdl-org/SDL/releases/tag/release-3.4.22). The optional dialogue typeface is [MFB Oldstyle Regular](licenses/MFB-Oldstyle.txt).

The [MIT licence](LICENSE) covers this project’s original code. See the [third-party notices](licenses) and `PC/licenses` in a local build. This independent project is unaffiliated with Sega and Climax Entertainment. Dark Savior and its assets belong to their respective owners.
