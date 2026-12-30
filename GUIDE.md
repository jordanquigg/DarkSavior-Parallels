# Dark Savior: Parallels · Player and developer guide

[Project overview](README.md) · [Build instructions](#build-from-your-own-disc) · [Controls](Controls.txt) · [Testing](#verification-and-limits)

An experimental Windows x64 build of **Dark Savior (USA), MK-81304 V1.000**. It recompiles SH-2 programs from your own disc and reads the game data from that disc when you play. You do not need a separate emulator or Saturn BIOS. Completion of the game is unverified.

## Play the local build

1. After [building from your disc](#build-from-your-own-disc), open `PC/DarkSavior.exe`. Leave `SDL3.dll` beside it. A local build remembers the last validated disc in `PC/disc.txt`.
2. Press **Enter** during the Climax opening movie to skip it. After a few seconds of canyon scenery, press **Enter** at **Press Start**, then **Z** to select **Start Game**. Choose **Begin** if prompted, then select a file. With the Modern keyboard preset, use **arrows** to move, **Z** to jump or interact and **S** to jump without interacting.
3. Press **F1** or **Back/View** to pause and open settings. Use **F11** or **Alt+Enter** for fullscreen, **F10** to cycle filters, **F12** for a screenshot and **Esc** to close settings or quit while playing. See [Controls.txt](Controls.txt) for the gamepad layout.

To change discs, drag the new **CUE** onto the EXE or run `PC\DarkSavior.exe --choose`. If the configured file is missing, a Windows file picker opens. An explicit `--cue` or `--iso` path is for a single launch.

Keep the CUE and both original BIN files together. A CUE describes where the tracks are. A standalone 2048-byte-sector ISO or raw Mode 1 BIN can supply all game files, but it omits the separate CD audio track. A newly authored ISO made from a folder of files changes the layout and will fail the data check. The builder and player accept only the US release. A different release can have the same product number.

### Settings

**F1 → Game → Startup style** switches between **Parallels** and **Original**. Parallels frames the live title artwork at the window's aspect ratio and shows your bindings. Game Files displays the current route, location and play time. It follows the game's own selection and keeps the original Sound Test, movies and confirmation screens. Original restores the Saturn title and file selector. These changes affect the displayed picture only.

Use Tab, Shift+Tab, Q/E or the controller bumpers to change tabs. Move and adjust with arrows, D-pad or left stick. Confirm with Enter, Z or the bottom face button. The mouse can select tabs, change values and drag sliders. Reset tab asks for confirmation. Resume or close the menu to save changes to `PC/settings.ini`. Quick changes with F6, F10 and F11 also persist.

Long option lists scroll with the mouse wheel or draggable scrollbar. Use Page Up/Down to move a page, Home/End to jump to either end or hold Up/Down on the keyboard, D-pad or left stick. The focused row stays visible.

- **Game** includes startup style, movie skip, automatic pause, screenshot format, save profiles, quick slot and preparation for faster loads.
- **Video** includes windowed and fullscreen modes, original NTSC borders, 4:3, square pixels, integer scaling, stretch, 16:9, 21:9 and 32:9. Stretch changes proportions. Filters include Sharp, Smooth and Scale2x. Adjust brightness and scanlines, then hold Space or the upper face button to preview the picture. Scanlines require room for two display rows per source row. Vertical sync defaults to off. The US video clock runs at 59.94 Hz. The ship and F-Bilan normally update the 3D scene every other field, about 30 times per second.
- **Audio** has master and CD volume, stereo or mono output, mute and mute while inactive. The CD slider controls the separate disc track. The console mixes other music and effects together.
- **Controls** has independent keyboard and controller presets, two bindings per action and the controller stick dead zone.
- **Save / Load** shows all three slots, timestamps and backup previews.

**F1 → Video → Stair camera smoothing** has three levels. **Full** is the default and spreads the camera rise across the width of a step. **Normal** reaches the new height sooner. **Off** keeps the original camera. Jumps, falls, descending stairs and manual camera control keep their original response. The old On setting maps to Full. The player ignores the retired frame interpolation setting and drops it the next time it writes settings.

### HD characters and environments

**F1 → Video** has two independent texture filters. Both start off. Try **GPU 4x** with **Sharp**. Hold **Space** or the **top face button** in Video to see the paused scene, release to change one switch and preview it again. Enabling either filter selects at least GPU 2x. Selecting either 1x mode turns both off.

**HD characters** follows the original animation. It uses neighbouring colours from each character cel to smooth diagonal edges before lighting and compositing. It applies to compatible actor sprites in 3D scenes, including Garian, Jack and the guards in Jailer’s Port. Some very small details can appear rounder.

**HD environments** smooths the original textures on 3D surfaces, including the pier, the striped bridge railings and the brick building at Jailer’s Port. It tracks the angle of each surface to keep detail stable in motion. Distant and steeply angled textures can look softer. The animated water plane, shadows, mesh effects, HUD, portraits and dialogue keep their existing rendering. Both filters use the artwork from your disc and leave native screenshots and save states alone.

### HD dialogue font

**F1 → Video → HD dialogue font** starts off. Turn it on during a conversation and hold **Space** or **Y** on the controller to preview the text. It works with software and GPU rendering at any internal resolution. Choose **As displayed** for F12 screenshots that include the new typeface.

The player matches visible letters in the US dialogue panel to the font loaded from your disc. It redraws recognised letters and choices at the original positions, including partial lines as they appear. The game still handles timing, line breaks, the choice cursor and input. Other panels, unknown symbols, the HUD and save thumbnails keep their original graphics.

The build includes a small set of glyphs from [MFB Oldstyle Regular 2.3](https://ctan.org/pkg/mfb-oldstyle) under [CC0 1.0](licenses/MFB-Oldstyle.txt). No font installation is needed. Developers can regenerate the coverage table with `python generate_font.py path/to/MFBOldstyle-Regular.otf` and the FreeType versions listed in that script.

### 60 FPS motion

Choose **F1 → Video → 3D motion → 60 FPS** for smoother camera movement, characters and shadows. **Original** keeps the game's scene cadence. The first launch with existing GPU settings selects 60 FPS unless you already saved a choice. Selecting 60 FPS enables GPU rendering. Switching to Software 1x restores Original.

The US release usually prepares a 3D scene every two refreshes. On the second refresh the GPU draws a new pose at the halfway point, using the next scene already available in the other drawing buffer. It tracks each object, surface and shadow through changes in draw order. The game still decides when to change a sprite's artwork, play a sound or register a hit. It keeps the same jump arc, countdown and combat speed.

The extra poses are limited to compatible 3D draws. Movies, menus, text, cuts, newly visible objects and the first picture after a load can keep their original cadence. A stationary scene can look identical across several refreshes. F12 in **As displayed** mode captures the rendered picture. Save states retain the original game frame.

### Custom textures

**F1 → Video → Custom textures** starts **Off**. Select **Inspect** and press **F12** during gameplay. Open the new `PC/saves/textures-N.html` beside `display-N.png`. Click a character or surface to copy the replacement filename. Repeated clicks cycle through overlapping faces. Put matching PNGs in `PC/Textures` beside the player. Switch Off and back to **On** to reload the folder. See [the pack guide](TexturePacks.txt) for sizes, orientation, transparency and per-file filtering.

The renderer identifies compatible RGB palette sprites and 3D surfaces by class, size, unflipped texture bytes and the palette entries they use. Mirroring and relocation keep the same identifier. Animated frames and palette variants can have separate identifiers. The guide shows projected bounds and can include hidden surfaces. Movies, HUD, background planes and text use separate paths. No replacements are included.

### GPU rendering and widescreen

In **F1 → Video**, set **Aspect ratio** to **Widescreen 16:9** and **Internal resolution** to **GPU 4x**. This draws 3D scenes at 1712 × 960 before fitting them to the display. GPU 1x through 4x also work at the original width. Selecting widescreen from software mode enables GPU 1x. Switching back to Software 1x restores square pixels if widescreen was selected. To reduce load, try GPU 2x and the Sharp pixel filter. Leave vertical sync off for the shortest presentation queue.

For wider displays choose **Ultrawide 21:9** or **Ultrawide 32:9**. The 21:9 option fits common 2560 × 1080 and 3440 × 1440 panels. At 32:9, GPU 4x renders at 3424 × 960. The HUD and speech stay centred. Resume play after widening the view so the game can supply additional scenery. A cutaway room can have empty space beyond its walls. Choose **Original NTSC** to restore original framing.

**F1 → Video → Colour preset** starts at **Original**. Try **Warm**, **Cool**, **Vivid** or **Soft** with either renderer. Hold **Space** or the controller's upper face button to preview a change. The F1 interface, native screenshots and save thumbnails retain their own colours.

**F1 → Video → Camera distance** offers **Original**, **+10%**, **+15%**, **+20%** and **+25%**. Each percentage describes the extra width and height of the view during exploration. Try +15% for about a third more visible area. Hold **Space** or **Y** to preview it. Selecting a wider view enables GPU rendering. Switching to Software 1x resets distance to Original.

**F1 → Video → True transparency** blends glass and lights drawn with the Saturn mesh effect at 50% opacity. It starts on for GPU users with no saved preference. Turn it off to restore the original checkerboard. Hold **Space** or **Y** to preview the current scene. Enabling it from software mode selects GPU 1x. Switching to Software 1x turns it off. Patterns painted into textures stay intact.

**Smooth backgrounds** draws the water in Jailer’s Port, the sea behind the ship’s crates and glass walkway, and the mist under the tower bridges at the selected GPU resolution and camera distance. It also recognises compatible repeating tile patterns on other routes. At 60 FPS these backgrounds follow the camera on intermediate refreshes. Waves and mist keep their original animation timing. Looking up at the tower reveals a separate cloud layer above the mist. GPU 1x with Original motion and distance keeps the native samples outside linked water areas.

Widescreen adds 38 source pixels per side. Camera distance widens the field of view by projecting scenery, sprites and shadows at the selected scale. It also recovers surfaces above and below the original frame. When the game culls a static model by its centre, the renderer checks whether any of its faces are still visible. This keeps the building by the bird bridge in view at Jailer’s Port. The game retains its camera position, movement, timing and visibility checks. Combat keeps its original distance. The HUD and text stay at their normal size. A higher resolution cannot add detail to the source textures. Other rooms and moving objects may still show gaps or pop-in.

Four independent switches in **F1 → Video** start on. Resume play to see their effect. Software rendering keeps the original behaviour.

- **Connected scenery** aligns paired exits using common objects on both sides. At 60 FPS the renderer follows shared surfaces across the change in room coordinates. On the swamp bridge you can see the far bank, bird and logs before stepping off the current map. The bird borrows the companion's flying pose and the logs use their starting or last visible positions. Their animation can shift as the game takes over. Doors, collision and story events keep their usual timing.
- **Continuous water** keeps the water surface aligned at linked crossings, including the swamp and ship. This works even with Connected scenery off. Turn it off for the original water on those maps.
- **Smooth backgrounds** handles other compatible repeating planes. Turn it off to restore the original samples in those scenes.
- **Scenery depth fixes** checks opaque surfaces pixel by pixel and joins adjacent terrain. Equal depths retain the original ordering. The renderer checks the positions of characters and furniture separately. During combat, fighters remain visible through narrow posts. Irregular shapes and corners can still have sorting errors.

Moving platforms can consist of several stacked models. The GPU joins matching edges when two sections with the same footprint round one world unit apart. At higher resolutions it extends the upper wood texture underneath a cutout top to close small gaps at the rim. These adjustments leave platform physics, collision and the original saved picture unchanged.

The GPU path requires Direct3D 11 feature level 11. The builder uses the Windows D3D shader compiler to embed the four compute shaders in the player. Loading a state reuses this bytecode. The player uses the native picture for movies, unsupported frames and the initial picture after loading a state. After enabling GPU mode, resume play to let the game supply a new scene. Select **Game → F12 screenshots → As displayed** to capture the enhanced image. Original screenshots and slot previews keep the Saturn frame. If GPU setup fails, the player returns to software rendering. Check the current run log for the selected renderer and resolution.

### Save profiles

At **Press Start** or the **Start Game / Sound Test** menu, open **F1 → Game → Save profile** and use left or right. Switching is immediate there and locked during play. Press Enter or controller A, or click the name, to rename the current profile with the keyboard. Enter accepts and Esc cancels. Delete clears the name. A blank name restores the default label. Resetting the Game tab keeps the current profile and names.

Profile 1 uses the original `PC/saves` directory. Profiles 2–5 use separate folders such as `PC/saves/profile-2`. Each holds its own in-game files, three save states and automatic backups. Renaming a profile leaves the folder and files in place. The active profile appears on **Save / Load**. Controls, settings, the quick slot number and screenshots are shared.

### Save states

**F1 → Save / Load** shows three slots. Each card uses the original game frame and the file's last-write time in your local time zone. Left and right change cards. Up and down select **Load state**, **Save here** or **Load backup**. Mouse clicks also work. Enter or controller A confirms. Repeat to approve a load or overwrite. Esc or B cancels. A completed save or selected load sets the quick slot.

The first overwrite of a valid slot keeps the previous state in `PC/saves/state-N.bak.dss`. Every later overwrite rotates this one backup. Highlight **Load backup** to see its picture and timestamp. Opening a backup leaves both files untouched. Saving afterward replaces the current state and moves that current state into the backup. A damaged file cannot displace a good backup. The player refuses to save over an incompatible or unreadable file.

**F5** writes a snapshot to the selected slot, replacing its previous state. **F6** cycles through slots 1–3. Press **F9 twice** within 3.5 seconds to load. Esc cancels a pending load. After loading, press Space, Enter, the bottom face button or click to continue from the paused frame. F5 also works with the F1 menu open.

**F1 → Game → Prepare state loads** starts on. The first F9 or the first confirmation of **Load state** or **Load backup** prepares a hidden window and checks the disc while you decide. Only confirmation starts the snapshot restore. A quick double press works immediately. A slower confirmation can hide more of the setup time. Cancelling, switching slots or changing settings discards the preparation. It expires after 3.5 seconds. You can still confirm an older menu prompt through a fresh load. Disable this option to defer setup until you confirm.

Keep `PC/saves/state-1.dss` through `state-3.dss` private. They contain machine memory, including game data. A fresh process validates the file and disc, restores the hardware and resumes the translated functions directly. The running game stays open until the new player reaches the saved frame. Loading skips the boot program and all earlier gameplay. The old `quick-*.dss` files are input recordings and are ignored by this loader.

During a restore the player prepares the hidden window and graphics device while reading the disc in batches. It still checks all 49,985 data sectors before accepting the snapshot. The outgoing player logs the time from the confirmed request to the replacement player reaching the saved frame as `State handoff ready`. This excludes the time spent waiting for confirmation or paused at the resume prompt.

Save states require the same US disc layout and a compatible Windows x64 build. States from older regional builds are incompatible. The game's own save file is separate. This player reads snapshots from versions 2 through 5. It normally writes version 3 with the frame offset and current controller action. A save during an active stair correction uses version 5 to preserve the view of each surface. Earlier builds cannot read those mid-step saves. Loading keeps the current smoothing preference. An ISO without the audio track and a full CUE have different layouts. Snapshots require the normal virtual clock. In-game saves remain on disk independently. Loading a snapshot leaves them alone. A later in-game save can overwrite a slot as usual. Keep using the game's own saves for lasting progress, especially before updating the player.

### Saves and diagnostics

Use the game's save system. The regular player uses `PC/saves/backup.bin`. Back this up with the game closed, especially before testing new builds. A successful backup write replaces the previous file via a temporary file. The opening creates a slot before any progress has been saved. Reopening that slot has been tested. The local save state tests also reopen saves from Seabandits and J.Port. Saving and resuming every route still needs a playthrough.

For a problem, keep `PC/last-run.log` (`PC/last-restore.log` after loading a state) and `PC/saves/hw-log.txt` before relaunching. Note the last room and input. Press F12 before leaving a visual glitch. If a damaged backup is reported, preserve the file for recovery. The game needs write access to the PC directory.

## Build from your own disc

Clone the repository or extract the builder ZIP into a writable folder. The first build needs Git, Python 3.12 with Tk, and a 64-bit MinGW-w64 GCC with C++20 on PATH. The tested compiler is GCC 10.3.0. With these installed, drag the CUE or ISO onto **Build.cmd** or double-click the script and select your image.

The first build downloads pinned open-source tools from GitHub. It does not upload the disc. If the dependencies are already present, builds work offline. Close the game before rebuilding. The equivalent commands from the project folder are

```powershell
python setup_tools.py
python build_port.py "D:\Games\Dark Savior (USA).cue" --verify
python verify.py --full
```

Substitute your own path. For a standalone ISO put the ISO path in the same position. Add `-j 4` to reduce compiler memory use. The setup checks [saturnkit](https://github.com/vs-sr-dev/saturnkit/tree/3e03fb9f838b229d959f9f15f31b49fafbce4c04) at the pinned commit and the SHA-256 of the official [SDL3 MinGW package](https://github.com/libsdl-org/SDL/releases/tag/release-3.4.22). Local adaptations live in the project and in generated copies under `build/runtime`. The upstream checkout stays intact.

### What gets recovered

- [translate.py](translate.py) reads the ISO 9660 directory, checks the US header (`JTU`, 19961119) and data fingerprint, and verifies the first-read SHA-256. The first 49,985 data sectors through the last file have logical CRC32 `131030C6`. This is a revision check. CD audio bytes and trailing gaps are outside that fingerprint.
- `0BOOT.BIN` loads at `06010000`. The boot loader and traces identify resident programs and overlays in the `D_SAVIOR/PROGRAM.nnn` records. Different overlays reuse Saturn addresses. [dispatch.cpp](dispatch.cpp) matches modules in RAM by their contents, allowing for headers modified by the loader.
- The current build identifies **33 game modules and 6,434 function entries**. These are static translation entries, including wrappers and jump targets. They do not measure the percentage of the game recovered. `build/generated/report.txt` also counts 775 synthetic instruction tests. The tests are excluded from the player. Four conflicting discovery candidates are recorded in `build/generated/deferred.tsv`.
- [decompiled.cpp](decompiled.cpp) implements the graphics stream expander from `PROGRAM.002` at `0601B870` as readable C++. The table at `0601B924` dispatches copies of 3 to 18 bytes. The original generated listing is in `build/generated/original_expand.txt`. Other translated functions remain close to the SH-2 registers and instruction flow. Original variable names and full high-level source have not been recovered.
- [runtime_port.py](runtime_port.py) adapts the Saturn services for US region selection and NTSC timing, the high-resolution display, packed sprites, CD transfers and backup storage. SDL3 handles display, input and host audio. Saturn graphics, sound hardware and BIOS services are simulated. [fallback.cpp](fallback.cpp) interprets unmapped SH-2 entries and logs them for investigation. A missing overlay can still halt the program.

At boot address `060121D6`, the movie loop checks its exit flag. Pressing Start during a sector transfer previously let it close the reader with a pending request, leaving the canyon visible indefinitely. The build now keeps the skip pending until the original reader finishes. This also works on the next boot after a title demo, independent of elapsed time.

For a disassembly of the recovered example after building, run

```powershell
python -m saturnkit.sh2 build/modules/PROGRAM.002 --base 0600C000 --at 0601B870 --count 90
```

[compile_pc.py](compile_pc.py) can rebuild changes to the C++ files or runtime without re-extracting the disc. Rerun `build_port.py` after changes to function discovery, disc layout or the translation pass.

### Keyboard and controller bindings

Under **F1 → Controls**, select **Keyboard** or **Controller**. Use Left or Right on **Preset** to choose **Modern** or **Original**. New players start with Modern on both devices. Upgrading keeps the previous keyboard as Original, carries over the controller layout and converts any old A/B swap into actual assignments. Edited presets are marked **Edited**.

Select **Primary** or **Alternate** with Left or Right. Click a slot or press Enter or controller A, then press the desired key or button, pull a trigger or move a stick from centre. Use Esc or Back/View to cancel. If another slot uses the input, confirm the proposed swap or move. Use Delete, controller X or right-click to clear a slot. **Reset preset** restores only the selected device and preset after confirmation. The stick dead zone applies to both presets.

Both presets retain their edits when switching. Resume to save them to `PC/settings.ini`. F1, Back/View, Esc, the PC save and display shortcuts, and settings navigation stay fixed. The in-game controls follow your bindings. See [Controls.txt](Controls.txt) for both default layouts.

| Action | Modern Layout | What can be changed |
| --- | --- | --- |
| Jump | A in open space, B for an unconditional jump when movement permits | Separate from the sword. The original jump input works in the field and in battle. |
| Talk or use a door | A in reach | The game checks facing, height and nearby objects. A jumps past pickups, even when standing still. |
| Pick up or attack | X | The game tries the pickup or carry action first, even when moving. X slashes beside a crew member and uses the original attack input in combat. |
| Reveal dialogue | Attack (X) | Finish the current message up to the next pause or choice. Talk still advances and confirms. |
| Notebook and items | Y opens the book, A selects, B backs out | Opening the notebook is independent. The game still decides when the book is available and which buttons advance a prompt. |
| Walk and run | D-pad or left stick, hold RB to run | Speed uses Saturn C with movement. This can be bound separately. |
| Camera | LT or RT plus a direction | Saturn L and R use separate camera modes. You can rebind them separately. |
| Pause | Start | Independent of both the in-game notebook and the PC settings menu. |

The preset keeps other game-specific actions under the original rules. Dialogue accepts several face buttons. The carry and throw routines share the pickup button. Scripted rewards handled by a conversation still follow the dialogue controls. The game chooses attacks and follow-ups according to combat state. A combined action such as Jump / Talk moves as a unit when rebound.

Tap **Attack** to finish the current text, including wrapped rows. Holding it cannot select an answer, advance to the next page or swing when play resumes. Release and press again for another reveal. On **Original**, Saturn A combines Talk and attack, so reveal uses **Saturn Y** (top face button or keyboard **S**). Both layouts follow your custom bindings.

#### How the split works

In the US build, `PROGRAM.002` checks jumps at `060108EC` before the shared field action at `0600FF14`. [actions.cpp](actions.cpp) uses the game's read-only actor query at `06010224` with scratch registers. A checks talk targets (mask `0x80`) and terrain, then keeps its choice of talk or jump for the press. X skips those handlers and enters the original pickup routine at `060101E0` (mask `0x40`, held objects and objects underfoot). If that routine declines the action, the game calls its sword handler via `06024004`. Battle code in `PROGRAM.005` reads input earlier, so the preset translates combat buttons before the game adds their mask to its accumulator at `0600C858`.

`PROGRAM.004` handles a reveal in its existing glyph loop at `00293D1C`, after checking for confirmation and choices. The decoder still handles names and script controls. Only a soft row break can continue inside the enlarged glyph budget. The input layer consumes the press until release, including across a save and load.

Run `python verify_actions.py --ship-save PATH` with a copy of the specific Seabandits test save. It tests wrapped speech, Jack's Yes/No prompt, a page break in the captain's speech, held inputs through loading and combat entry, item handling, the cabin key and F-Bilan. A second check starts both control schemes from the same battle snapshot and compares 70 frames and every byte of the victory state. Earlier exploration inputs can change the fight's starting conditions. The preset does not predetermine its outcome.

### Stair camera

[stair_camera.cpp](stair_camera.cpp) checks for a grounded 16-unit rise during ordinary player movement. The hook at `06010DF4` reads the previous eye position before the next camera update. Changing that position in game memory also changes which objects the game draws and can change the outcome of later combat. The hooks at `060192D0` and `06019502` use each surface's depth and the game's projection matrix to calculate how far its vertices should move. The upload from `060E9700` to `05C00000` associates those corrections with the right command list. The rasterizer applies them to a private copy. Garian, his shadow and the countdown keep their original screen positions. Full follows the measured slope of 16 units up for 32 units of travel. Normal advances 50% faster, with both settings adapting to running speed.

Run `python verify_stairs.py --ship-save PATH` with the Seabandits test save. It checks both ship staircases, the player's position, running, stopping, going back down, jumping before and during a step, manual camera control and loading mid-step. It also compares the entire snapshot on deck and after F-Bilan with smoothing on and off. Add `--port-state PATH` with the J.Port pier test snapshot at field 1932 to measure how far the overhead walkway moves between updates while walking and running. All three levels must reach the same machine state on the landing. The headless flags `--no-stair-camera` and `--normal-stair-camera` select Off and Normal. Other routes and step heights still need playtesting.

### How direct loading works

[translate.py](translate.py) adds resume points at calls, branch polls and the slave processor's timer waits. [resume.h](resume.h) tracks guest module IDs, function entries, instructions and latched branch destinations. The file contains no native return addresses. [resume.cpp](resume.cpp) resolves each frame against the current translation, with [resume_machine.inc](resume_machine.inc) handling interrupt delivery and CPU scheduling. A suspended read resumes inside the chip so the bus charges it only once.

[state_devices.py](state_devices.py) writes device-specific serialization code into the build-local runtime. The player captures both CPUs, RAM, sound processor and mixer, video memory and current picture, disc buffers, interrupt controller, timers, active overlays and virtual clock. [checkpoint.cpp](checkpoint.cpp) checks the version, layout, length and checksum and commits through a temporary file. Host resources are recreated locally. The snapshot boundary is immediately after composing a field, before VBlank-IN delivery.

**Load timing.** Run `python verify_menu.py --native --profiles --cancel-first --confirm-ms 300`. Compare with the same command plus `--no-preparation`. Change the delay to measure quick confirmation or add `--backup` for the previous state. The handoff timer starts at confirmation and stops when the next player signals that its restored frame is ready. It excludes time spent deciding, waiting for the monitor, and pressing Resume.

## Rendering tests

Run `python verify_textures.py --port-state PATH` with the private J.Port field 1970 snapshot. This creates a separate player and synthetic test PNGs. It checks the F12 guide, fallback, mirroring, changing a tile in place, sprite animation, filtering and unchanged saves.

Run `python verify_startup.py` to compare the title, focus changes, handoff, empty file menu and Sound Test against the original screen. Add `--bank PC/saves/backup.bin` to include a private copy of a populated bank. Run `python verify_menu.py --native --profiles --backup` to switch profiles from the title, edit a Unicode name, check that the default profile stays untouched and load from the second profile. Omit `--backup` to test F9.

[gpu_scene.cpp](gpu_scene.cpp) observes projected faces and preserves each drawing buffer's texture data. [gpu_shader.inc](gpu_shader.inc) draws the spans in parallel and resolves overlap by command order. [gpu.cpp](gpu.cpp) uses the same Direct3D device as SDL. Background and snapshot workers complete within the current field. The regular display path has no GPU readback. Displayed screenshots request a readback explicitly.

Run `python verify_gpu.py` after building on a compatible Windows machine. A hidden player verifies the centre pixels, 4x rendering and distance preview. It checks the ship's glass and deck lights against independent renders with those surfaces solid and hidden, then verifies the original checkerboard and live toggle. On a moving ship scene it checks the intermediate vertex positions and distinct GPU images across seven refreshes, then compares complete snapshots after a jump.

Run `python verify_wide.py --states FOLDER --actions ACTIONS` with the private renderer snapshots and the output of `verify_actions.py`. It checks all three widescreen modes, the HUD, dialogue, dense 4x rendering and both colour paths. For a wider map test add `--walk-aspect 32:9` to the map walk command.

Separate paced runs compare software, GPU Original and GPU 60 FPS. They measure the interval from the pad read to the return of the presentation call and check GPU progress at the next read. These tests exclude screenshot readbacks from timing and cannot measure physical controller or monitor delay. Test files stay under `build`.

Run `python verify_gpu.py --dialogue-states PATH` with the output folder from `verify_actions.py` containing the crew and offer snapshots. It compares both font settings on the same paused frames, checks the blinking choice cursor and verifies that the original screenshots and new save states match across runs.

Run `python verify_gpu.py --port-state PATH` with a US J.Port snapshot at field 1970 from the pier route in `verify_checkpoints.py`. The test tracks water during a pan and while stationary. It checks all four combinations of the HD texture filters, compares live previews with separate runs and verifies identical saved states. It works on a temporary copy and writes side-by-side previews in the test's `characters`, `scenery` and `both` folders.

Use `python verify_gpu.py --bridge-state PATH` with the US J.Port field 1932 landing snapshot used by `verify_stairs.py` to check the building to the left of the bird bridge. This test follows the wall through the culling boundary, checks widescreen and camera distance, and measures brightness variation at matching points on the wall and pier during a camera pan at 4x.

The following optional `verify_gpu.py` checks take private US snapshots. They work on copies and can run together. Snapshots and captures are excluded from the builder.

| Option | Starting field | Check |
| --- | ---: | --- |
| `--gate-state PATH` | 22708 | Follow the gate floor across the original visibility boundary at both widths, then walk to the café and check the bartender against the counter. |
| `--street-state PATH` | 35367 | Keep the fighter visible in front of the post while standing and during knockout. |
| `--basin-state PATH` | 45525 | Keep the basin in front of Garian’s legs in the blue room. |
| `--bed-state PATH` | 52729 | Keep Garian in front of the wall cabinet while standing on the bed in the purple room. |
| `--arch-state PATH` | 55011 | Check the head and torso throughout a jump in front of a stone arch. |
| `--log-state PATH` | 59697 | Check both joins and the rim of a moving log above the water. |
| `--crossing-state PATH` | 69479 | Walk across the plank bridge and back. Check both map changes, the far bank, the red bird and the positions of the logs. |
| `--dma-state PATH` | 76585 | Resume the interrupted display list, watch the encounter and enter the Bios fight. |

Run `python verify_gpu.py --backgrounds` for the glass walkway, tower bridges and horizon in the title demo. Add `--deck-state PATH` with a US field 2600 snapshot from the battle route in `verify_checkpoints.py` for the sea behind the crates. These tests compare eight moving refreshes at 4x with Original motion and check that both modes produce identical game states. The background, port and bridge options can run together.

### Checking maps

Run `python verify_maps.py` after building to check the US disc's map directory, exit pairs and model references. The report stays in a new folder under `build`. The following optional checks use private copies of US states.

- `python verify_maps.py --state PATH` uses the field 69479 bridge state to visit rooms. Open `atlas.html` in the output folder. The survey retries dim or empty views from another position and can hold the test character above a missing platform. Scripted redirections and placeholder rooms may have no useful image. A camera visit does not establish story access or correct visibility from every angle.
- `python verify_maps.py --walks --state PATH` uses that same state, places the character near each seamless exit and walks across using controller input. Check `walks.json` for each direction. The two fenced approaches can block the return trip.
- `python verify_maps.py --walk-motion --walk-aspect 32:9 --state PATH` compares the ultrawide walk with a second run at 4× widescreen with 60 FPS motion. It checks the map change times, the extra pose on each crossing, water height and texture movement, and the original pictures where the shots overlap. Allow several GB of free space for the private captures.
- `python verify_maps.py --effects --state PATH` uses the same state to compare camera motion, repeating backgrounds and saved machine state on eight routes. It also checks the covered and uncovered pixels of six mesh effects, including overlaps with terrain seams.
- `python verify_maps.py --scenes FOLDER` checks plank movement, water alignment, floor seams and the dense 4x widescreen view. It expects `planks.dss`, `crossing.dss`, `floor.dss` and `edges.dss` at US fields 103032, 69479, 142672 and 164895 respectively. These private snapshots are not bundled.

## Verification and limits

Each build checks 9,300 synthetic CPU cases through both static translation and the interpreter. [test_expand.cpp](test_expand.cpp) compares 1,024 generated streams with the original SH-2 routine, including overlapping copies, register state and polling budget.

[verify.py](verify.py) creates fresh test directories under `build/check-*`. It rejects invalid media and tests the canyon transition by pressing Start on field 257 of the opening movie. It checks the title and save screens, then plays 11,500 NTSC fields from a normal boot, compares eight PNG hashes, checks for non-silent output and reopens the backup in another process. `--full` also checks one-field taps on fields 254 through 259, the corridor and cargo bay, Sound Test, three unattended title demo cycles and two damaged backups. The hashes are regression checks against earlier PC output. They do not establish accuracy against a real console.

Each build also runs [test_raster.cpp](test_raster.cpp) for scaled sprite end markers and diagonal gaps on sloping surfaces. Run `python verify_menu.py` to exercise menu scrolling, keyboard and virtual controller rebinds, conflict handling, preset resets, screenshots, settings reload and the save state handoff in isolation. Use `--native` for a hidden window with the system renderer. Add `--backup` to load a previous version through F1, or `--states PC/saves` to test thumbnails using copies of three existing valid slots. The reported input timing covers the gap from presentation to the game reading the pad. It excludes physical controller and screen latency.

Run `python verify_checkpoints.py` to test repeated saves and loads, continued play, damaged files and protection of existing saves. The test compares the entire resulting snapshot against an uninterrupted run with the same virtual clock. Optional `--ship-save` and `--port-save` arguments take copies of specific test saves from Seabandits and J.Port. They require matching starting positions, inventories and slots. The ship test loads at the start of the F-Bilan fight, again mid-fight and again after victory. It also opens the victory in a fresh process with no inputs or in-game save. The pier check samples 20 frames during a walk at J.Port and rejects water visible through the centre of the concrete. These files are private and excluded from the builder.

The opening and scripted routes represent limited coverage. Further work includes all parallel routes, extended colour calculation, line colour, mosaic and exact timing. Unmapped SH-2 area 4 reads use an all-ones value inferred from the opening. Sound Test can look dim. Audio counters alone cannot establish correct music or mixing. Automated controller events cannot measure how input feels on a physical pad.

For independent comparison use [Ymir](https://github.com/ymir-emu/Ymir) or [Mednafen](https://mednafen.github.io/) with the same personal disc. For manual recovery, import a single module into [Ghidra](https://github.com/NationalSecurityAgency/ghidra) as big-endian SH-2 at the address in `translate.py`. Compare the function with the generated listing and validate a replacement against the original instructions before enabling it.

## Files to keep private

The local executable contains translated game code. Keep `PC/`, `build/`, disc files, saves and captures private. Run `python package_builder.py` to produce **DarkSavior-Builder.zip** from an explicit list of project files. No generated code, copied tracks, BIOS, SDL binary or personal configuration goes into the archive.

Credits and notices are in [licenses](licenses) and the generated `PC/licenses`. The port uses saturnkit, SDL3 and Musashi. [saturn-recomp](https://github.com/callumjenkins/saturn-recomp/tree/a7dfd0329533ad20d6918a51d0ea52b1cca812e5) was a reference for the video and CD transfer work. These notices cover the tools and their respective code. The game belongs to its rights holders.
