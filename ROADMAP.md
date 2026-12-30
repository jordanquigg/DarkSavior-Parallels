# Dark Savior PC development priorities

## US baseline

The supported disc is Dark Savior (USA), MK-81304 V1.000. The video clock runs at 59.94 Hz. During a US ship walk, the GPU received 330 new scene submissions in 660 refreshes. F-Bilan also updated roughly every second refresh. These measurements describe the 3D scene. Individual sprite poses, text and the HUD can change at different rates.

The GPU 60 FPS mode now renders a second pose for compatible two-field scenes. It uses the prepared drawing buffer and the NTSC field count. The simulation and sprite cel clock remain independent of rendering. Modern Layout routes pickups and carrying to X, with A for conversation, doors and jumping.

True transparency in F1 → Video blends Saturn mesh effects on the GPU. The ship's glass and deck lights have pixel checks at 1x and 4x. Turning it off restores the original mesh.

The water in J.Port, the sea behind the ship's crates and the glass walkway, and the mist below the tower bridges follow GPU camera distance and motion. The sea and mist tests now show eight distinct background positions over eight moving refreshes at 60 FPS, up from four. The tower test also covers the horizon as the camera tilts up. The bird bridge regression covers the point where the building's origin enters the original view. The renderer now projects visible faces of static models discarded at that check.

F1 → Controls keeps separate Modern and Original edits for each device. The menu tests exercise binding conflicts, migration, resetting one preset, keyboard and controller input, and scrolling long lists.

Attack reveals dialogue up to the next prompt. Original uses Saturn Y so its combined action keeps the usual Talk behaviour. The ship tests cover Jack's Yes/No offer, the captain's speech and the transition into combat.

The player uses original character and environment textures unless a pack replaces them. The smoothing experiments remain available in the private GPU test host. J.Port tests cover the four combinations, including a live preview, the bird bridge, the pier and the brick building as the camera moves.

HD-2D adds optional scene lighting in F1 → Video. Depth of field softens distant scenery across 3D scenes, including interiors and combat. Custom has ten sliders. The port, café, street fight and ship dialogue tests check depth of field, preset switching, recovery of the unlit image and protection of the HUD and dialogue panel.

The builder matches the indexed artwork, dimensions and palette of selected fixtures across 100 scenery banks. It calculates where the light belongs on each model. The GPU projects nearby lights from live placements, including scenery visible across connected exits. The US disc audit found 4,062 static lights across 235 of 812 map entries. These counts describe matching assets. They do not establish that each placement is visible, correct or reachable. New fixture types need artwork rules in [fixture_lights.py](fixture_lights.py).

HD dialogue font is an independent F1 → Video option. MFB Oldstyle Regular replaces recognised lettering in the standard dialogue panel, including choices. Tests cover the crew, Jack's offer, the captain and Kaiser's report. Short and tall choice arrows keep their native animation while the text stays in HD. Inventory screens, specialised panels and HUD artwork retain their original appearance.

GPU draw-order tests cover the floor at the gate, the café counter, the basin, the wall cabinet, a jump in front of a large arch and the street fight through knockout. Recovered faces retain their place in the original command order. The renderer checks overlapping actors, nearby furniture and exterior walls using their world positions. Narrow posts give way to fighters during battle. A separate moving platform test checks for water showing through joints between stacked sections and along the top rim.

The wider camera respects the deliberate cutaway on lift shafts. Three scenery banks share that geometry across six rooms. A ride through the bunk room checks the moving floor and the landing. Big Drizzit’s head has an interior surface that follows the crest and neck. For saved cutscenes that hold a finished picture, the renderer can recover the 3D commands when the saved pixels and projected faces agree. Other saves keep the original picture until the next draw.

The GPU recognises moving ladders from their flat geometry and the gaps between rungs. It uses the model bounds when comparing the ladder with nearby characters and gives the rungs priority over a flush wall. The Copper Castle test covers the descent against the pillar and the climb from the drained pool into the statue hall.

Furniture that travels on a platform uses the same visibility checks as fixed furniture when its model and collision bounds agree on which side the character occupies. Single-panel gates and narrow framed gates use the side of the bars facing the camera. The private depth survey scans all US map entries for shared surfaces and checks captured views for characters that scenery might cut through. Its review list includes intentional overlaps.

The GPU reads both seamless exit tables. It matches shared objects in the two resident placement lists, including height offsets, before drawing neighbouring scenery. The disc audit found 36 such pairs across the US release. Ordinary doors still load the next room. Swamp water uses the same coordinates as the scenery across each group of five maps. The stair camera now handles half steps on uneven planks.

The bridge matcher also recognises a stationary platform when a neighbouring room stores the same surface as scenery. It matches the full footprint and walking height. Controlled approaches crossed all 36 connected pairs, including all 18 swamp links in both directions. Two fenced exits blocked a return in this scenario.

The renderer recognises repeating background tiles from the live map. Continuous water covers 27 linked pairs, including three ship crossings where the sea also moves horizontally. Camera height comes from the same draw as the terrain, so an early change to the waterline cannot move the surface underneath the player. Smooth backgrounds handles other repeating planes.

At 4× with 60 FPS motion, all 70 tested crossings showed an intermediate pose. Shared scenery uses the placement records from both sides. The renderer confirms reciprocal neighbours and consistent camera positions before carrying motion across a change of room. The tests check 54 water crossings for aligned coordinates, height and motion. Doors and camera cuts retain their original behaviour.

F9 and F1 restore snapshots inside the running player. The same window, controller, audio stream, disc and graphics device stay open. F1 offers an optional pause on load and one undo per successful load. The menu tests compare complete machine snapshots after switching slots, rejecting damaged files and recovering from a failed restore.

Connected scenery remains optional in F1 → Video. Water alignment and depth corrections are automatic. The GPU uses per-pixel depth for opaque scenery, joins matching terrain edges and checks actor positions at corners. Dense 4× views can use more than 65,535 spans without switching to the native image. A test visit can check a camera angle, but does not establish that the player can reach it through normal story progression.

The optional Parallels startup style uses live title artwork, remapped controls and the game's own file summaries. Original restores the original presentation. Five named profiles keep independent in-game files, save states and backups. Switching at the title prevents a running game from writing into a different profile.

Ultrawide 21:9 and 32:9 extend the 3D viewport. The HUD and speech panel stay centred. All 36 linked pairs ran at 32:9 with the same crossing times and identical 16:9 centre pixels across 900 captures. The optional Warm, Cool, Vivid and Soft presets have software and GPU checks. Original leaves colours unchanged.

Optional custom PNGs cover compatible character sprites and 3D surfaces. F1 shows the loaded PNG count and opens the pack folder. Shift+F12 creates an offline filename guide. The test player uses synthetic swatches for animation, palette and mirror checks. Off keeps the original artwork.

## Next work

1. **Transparency coverage.** The broad survey found mesh commands in 143 lit views. Independent solid and hidden renders matched the blend in all 25 of 29 selected rooms with enough visible mesh for comparison. The other four views had little or no visible mesh. The yellow light in the older J.Port pier screenshot has yet to appear on the US route. Checkerboards painted into textures keep their original appearance.
2. **Motion coverage.** Controlled camera checks cover 30 room entries, including a scripted switch on the ship. Check more story-specific scenes and the two fenced returns with the gates open. Keep capture tests separate from paced input tests. Higher refresh choices would require a separate presentation clock. Keep simulation, controls and sprite timing on the US clock.

## Later investigations

- A landing aid could start with a small ground marker directly below the player during a jump. Only predict the landing surface if ledges, moving platforms and midair steering can be accounted for. Keep it optional.
- Free camera and rewind can wait until the controls and save workflow are solid. A rewind prototype should restore captured state directly.
- Dark Savior has [100 RetroAchievements](https://retroachievements.org/game/5376) and a single [supported US release](https://retroachievements.org/game/5376/hashes). Investigate integration requirements, memory mapping and save-state rules before offering sign-in or unlocks. The US build alone does not enable achievements.
- Leave fast-forward and dialogue history out of the current plan.
