# Working on Parallels

[Build a player](README.md#build-the-current-source) · [Technical notes](GUIDE.md#what-gets-recovered) · [Licences](licenses)

The Windows builder and command-line build share [build_port.py](build_port.py). Both validate a local US disc, translate its SH-2 programs, compile the player and run checks. You can build and test the installer without owning a disc. Running the game and its scene tests requires your own copy.

## Where to make a change

| If you’re working on… | Start here |
| --- | --- |
| The Windows setup window | [Window.cs](builder/Window.cs) handles the interface. [Parallels.cs](builder/Parallels.cs) starts the private Python worker. |
| A disc detection or build failure | [portable.py](portable.py) handles tools and installation. [translate.py](translate.py) checks the image and identifies modules. [compile_pc.py](compile_pc.py) builds and links the player. |
| A crash or unsupported entry | [dispatch.cpp](dispatch.cpp) identifies the active overlay. [fallback.cpp](fallback.cpp) handles unmapped entries. [runtime_port.py](runtime_port.py) adapts upstream services. |
| Framing, mesh effects or depth | [gpu_scene.cpp](gpu_scene.cpp) records the camera and scene. [gpu_crossing.inc](gpu_crossing.inc) joins neighbouring maps. [gpu.cpp](gpu.cpp) dispatches the [Direct3D shaders](gpu_shader.inc). |
| A lamp, sign or light effect | [fixture_lights.py](fixture_lights.py) matches artwork during translation. [gpu_lights.inc](gpu_lights.inc) attaches lights to live placements. [hd2d_shader.inc](hd2d_shader.inc) applies them. [hd2d.h](hd2d.h) sets preset values. |
| Dialogue or controller behaviour | [dialogue.cpp](dialogue.cpp) matches glyphs and preserves native selectors. [actions.cpp](actions.cpp) separates gameplay actions. [bindings.cpp](bindings.cpp) maps physical inputs. |
| F1 and settings | [settings.cpp](settings.cpp) defines options and migration. [settings_draw.cpp](settings_draw.cpp) draws the menu. [menu_host.inc](menu_host.inc) connects it to the player. |
| Save states | [checkpoint.cpp](checkpoint.cpp) handles slots and backups. [resume.cpp](resume.cpp) restores execution. [state_devices.py](state_devices.py) provides device state support. |
| Packaging and launcher setup | [package_builder.py](package_builder.py) lists distributable sources. [recomplauncher.json](recomplauncher.json) describes the local setup and launch steps. |

Please edit the project files above. The next build regenerates `build/generated` and `build/runtime`. A change to disc translation or fixture matching needs a fresh `python build_port.py "D:\Games\Dark Savior (USA).cue"`. For changes confined to the C++ player or shaders, close the player and run `python compile_pc.py` after the first successful source build.

## Check your change

| What changed | Check from the repository root on Windows |
| --- | --- |
| Builder or packaging | Follow [Make the graphical builder](README.md#make-the-graphical-builder). Run `python package_builder.py` to check the separate source ZIP. |
| Translation, runtime or disc access | Use `--verify` on the [direct build](README.md#build-a-player-directly). Run `python verify.py --full` for additional opening routes. |
| Map geometry or fixture matching | `python verify_maps.py` audits the local disc and reports static lights, room references and connected exits. |
| F1, migration or restore | `python verify_menu.py --native --profiles --backup` and `python verify_menu.py --scale 2` exercise GPU and software paths. |
| A particular GPU scene | See [rendering tests](GUIDE.md#rendering-tests) and `python verify_gpu.py --help`. Reproduction states stay on the tester’s machine. |

For lighting changes, compare the same camera position with **Local lights** at zero and at the target value. Keep bloom and focus fixed. If a fixture recurs, verify it in another scenery bank. For dialogue changes, check both phases of the cursor blink over both choices and confirm the selector remains visible when it should.

## Dependencies

- [setup_tools.py](setup_tools.py) pins [saturnkit](https://github.com/vs-sr-dev/saturnkit/tree/3e03fb9f838b229d959f9f15f31b49fafbce4c04) and the [SDL3 MinGW distribution](https://github.com/libsdl-org/SDL/releases/tag/release-3.4.22). Local runtime changes belong in the project, so the upstream checkout can stay clean.
- The portable builder includes [embedded Python 3.12.10](https://www.python.org/downloads/release/python-31210/) and the x64 components of [LLVM-MinGW 20261215](https://github.com/mstorsjo/llvm-mingw/releases/tag/20261215). [bundle_tools.py](bundle_tools.py) pins the downloads and the compiler subset. [Parallels.cs](builder/Parallels.cs) verifies Python before starting the worker, which checks the other tools. The direct source build uses GCC.
- The optional typeface has a [CC0 notice](licenses/MFB-Oldstyle.txt). [generate_font.py](generate_font.py) documents how to regenerate the bundled glyph table.

## Before opening a pull request

1. Describe the symptom, the route or menu that exposes it, and how to reproduce it. Distinguish a normal playthrough from a test camera visit.
2. List the checks you ran and any areas you could not verify. Add a focused regression check when practical.
3. In [package_builder.py](package_builder.py), add files needed for offline compilation, installation or mandatory checks to `WORKER`. Put docs, packaging tools and optional tests in the additional `FILES` list. Changing a worker file triggers a rebuild for players. Check the Windows package with `python verify_builder.py`.
4. Review the staged diff. Keep disc images, extracted assets, translated modules, generated fixture tables, binaries, saves, screenshots and personal settings private. See [files to keep private](GUIDE.md#files-to-keep-private).
