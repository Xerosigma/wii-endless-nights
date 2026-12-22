# Wii 2D Game Repository Setup

Target: a simple top-down, pointer-driven Wii homebrew game.

Starting source/reference: [GRRLIB](https://github.com/GRRLIB/GRRLIB) and its included Wii 2D/3D examples.

Camera: shared while players are close; distant players receive temporary picture-in-picture views with separate split/rejoin thresholds.

## Gameplay loop

- Start: fire nearly exhausted; night transitions to day.
- Time-of-day: Dawn, Day, Dusk, Night; durations configurable.
- Trees and animals spawn.
- Trees yield wood; animals yield meat.
- Meat restores stamina.
- Resting near fire restores health.
- Wood fuels fire.
- Fire repels wolves.
- Wolves attack; Big Bad Wolf spawns at night.
- Cycle repeats.

## V1 must-haves

- Four-phase time-of-day lighting and hue establish Dawn, Day, Dusk, and Night tone.
- Fire emits local warm light with intensity/range driven by remaining fuel.

## V1 primitive visuals

- Players: colored capsules—cyan, yellow, magenta, black.
- Rabbits: small brown cubes.
- Wolves: grey rectangular prisms.
- Big Bad Wolf: larger dark-grey rectangular prism.
- Logs: brown cylinders.
- Meat: pink rectangular prisms.
- Trees: brown cylinder trunk with green sphere canopy.
- Fire: orange/red cone with stacked glowing spheres.
- Ground: flat green/brown plane.
- Pointer: white circle or ray marker.
- Destination: colored ground ring.
- Health: red bar.
- Stamina: yellow bar.
- Fire fuel: orange bar.
- Time phase: four-segment indicator.
- Tree stump: short brown cylinder.

## Controls

- IR pointer + A: move to location.
- B trigger: interact, attack, harvest, or pick up.
- 1/2: cycle inventory.
- D-pad Down: drop selected item.
- D-pad Up: use/eat selected item.
- Plus/Minus: rotate camera right/left in 45-degree steps.
- Home: system/quit menu.
- MotionPlus gestures: optional; never required.

## Repository layout

```text
game/
  source/          # C/C++ source
  assets/          # sprites, maps, audio
  include/         # project headers
  Makefile
  README.md
  .github/workflows/build.yml
```

## Toolchain

- devkitPro + devkitPPC
- libogc for Wii hardware and controller APIs
- GRRLIB as the open-source Wii 2D/3D rendering base
- GitHub Codespaces or a local editor
- GitHub Actions to build automatically
- Dolphin Emulator for local testing

## Minimal runtime stack

- GRRLIB: 2D/3D rendering, images, and fonts.
- libogc/WPAD: Wii hardware and controller input.
- libfat: SD/USB asset loading and save files.
- aesndlib: WAV sound effects and audio voices.
- Custom compact binaries: compiled meshes and baked animation frames.
- Simple text/binary files: settings, progress, and scores; no database or serialization framework.

## Scope and automation

- Existing libraries own rendering, hardware, input, file access, and audio.
- Project code owns gameplay, compact asset/save formats, debug overlay, logging, and assertions.
- Offline Python/Kotlin tooling converts SpriteKiln YAML, WAV, and textures; no runtime compilers or YAML parser.
- One Make configuration builds identically locally and in GitHub Actions.
- GitHub Actions builds, converts assets, runs headless Dolphin boot smoke tests, and packages the Homebrew ZIP.
- Manual Dolphin/real-Wii testing covers visuals, controller feel, timing, and hardware compatibility.

## Planned external API surface (65 calls)

1. `GRRLIB_Init` — graphics initialization.
2. `GRRLIB_Exit` — graphics shutdown.
3. `GRRLIB_Render` — finish/present frame.
4. `GRRLIB_SetBackgroundColour` — clear color.
5. `GRRLIB_Camera3dSettings` — camera setup.
6. `GRRLIB_3dMode` — enter 3D mode.
7. `GRRLIB_2dMode` — enter HUD mode.
8. `GRRLIB_ObjectView` — object transform.
9. `GRRLIB_SetTexture` — bind texture.
10. `GRRLIB_DrawImg` — draw HUD sprite.
11. `GRRLIB_LoadTexture` — decode embedded texture.
12. `GRRLIB_FreeTexture` — release texture.
13. `SYS_MainLoop` — run until system shutdown.
14. `gettime` — read performance timer.
15. `ticks_to_millisecs` — convert timer ticks.
16. `memalign` — allocate aligned GX/audio buffers.
17. `free` — release allocated buffers.
18. `GX_Begin` — begin mesh primitives.
19. `GX_Position3f32` — submit vertex position.
20. `GX_Normal3f32` — submit vertex normal.
21. `GX_Color4u8` — submit vertex color.
22. `GX_TexCoord2f32` — submit optional UV.
23. `GX_End` — finish mesh primitives.
24. `WPAD_Init` — initialize controllers.
25. `WPAD_SetDataFormat` — enable buttons/IR/expansion data.
26. `WPAD_SetVRes` — map IR to screen resolution.
27. `WPAD_ScanPads` — poll controllers.
28. `WPAD_Probe` — detect controller type/status.
29. `WPAD_ButtonsDown` — newly pressed buttons.
30. `WPAD_ButtonsHeld` — held buttons.
31. `WPAD_IR` — pointer position/validity.
32. `WPAD_Expansion` — Nunchuk/Classic Controller state.
33. `fatInitDefault` — mount SD/USB FAT storage.
34. `fopen` — open asset/save file.
35. `fread` — read file bytes.
36. `fwrite` — write save bytes.
37. `fseek` — seek file position.
38. `ftell` — query file position/size.
39. `fclose` — close file.
40. `mkdir` — create save directory.
41. `rename` — atomically replace save file.
42. `ASND_Init` — initialize audio.
43. `ASND_End` — shut down audio.
44. `ASND_GetFirstUnusedVoice` — allocate sound voice.
45. `ASND_SetVoice` — play PCM sound.
46. `ASND_StopVoice` — stop sound.
47. `ASND_StatusVoice` — query sound state.
48. `ASND_ChangeVolumeVoice` — change sound volume/pan.
49. `GX_BeginDispList` — record a baked mesh frame.
50. `GX_EndDispList` — finish and size the cached frame.
51. `GX_CallDispList` — replay the selected mesh frame.
52. `DCFlushRange` — synchronize cached commands for GX.
53. `GRRLIB_SetLightAmbient` — set base scene light.
54. `GRRLIB_SetLightDiff` — set diffuse point light.
55. `GRRLIB_SetLightSpec` — set specular directional light.
56. `GRRLIB_SetLightSpot` — set spotlight.
57. `GRRLIB_SetLightOff` — disable all lights.
58. `WPAD_SetMotionPlus` — enable/disable gyroscope data.
59. `WPAD_Orientation` — read controller orientation.
60. `WPAD_GForce` — read controller G-force.
61. `WPAD_Accel` — read accelerometer data.
62. `WPAD_ControlSpeaker` — enable/disable Wii Remote speaker.
63. `WPAD_IsSpeakerEnabled` — query speaker state.
64. `WPAD_EncodeData` — encode PCM for controller speaker.
65. `WPAD_SendStreamData` — send individual-player speaker audio.

Excluded until required: streaming music, networking, NAND access, and image effects.

## Core loop

1. Read Wii Remote input with `WPAD_*` APIs.
2. Use IR coordinates as the pointer.
3. Map A to click/select and B to cancel.
4. Update player, map, collision, and interaction state.
5. Render sprites/tilemaps.
6. Compile to `boot.dol`.

## Cloud iteration

1. Push source changes to GitHub.
2. GitHub Actions installs the Wii toolchain and runs `make`.
3. Download the generated `boot.dol` artifact.
4. Put it in `apps/YourGame/` on SD/USB and launch through Homebrew Channel.
5. Open Shop Channel distribution is optional; direct Homebrew Channel sideloading always works.

## Local testing

Dolphin can run the compiled `boot.dol` for quick testing. It can emulate Wii Remote input, including pointer controls, but real hardware testing is still needed for timing, controller feel, and compatibility.

## Asset conversion and mesh budgets

- High-definition WAV → RIFF WAV, signed 16-bit PCM, 48 kHz, mono or stereo.
- SpriteKiln YAML geometry → indexed Wii GX mesh binary: positions, normals, RGBA8 vertex colors, triangle indices, and optional UVs.
- SpriteKiln YAML animation → one baked GX mesh per existing animation frame; no skeletons, skinning, or new animation data.
- PNG texture → Wii GX/TPL texture, preferably RGB565 or RGB5A3; use RGBA8 only when necessary.
- Character or animal budget → ≤1,000 triangles per baked frame.
- Tree budget → ≤500 triangles; ordinary prop budget → ≤250 triangles.
- Scene budget → ≤25,000 visible triangles at 60 FPS initially; revise only after profiling real Wii hardware.

## Real Wii constraints

| Constraint | Practical target | Simple measurement |
| --- | --- | --- |
| Memory | Fit within 24 MB MEM1 + 64 MB MEM2; leave headroom | Log free heap at startup and during the busiest scene; fail the build below a chosen reserve. |
| Frame time | 60 FPS: 16.67 ms; 30 FPS: 33.33 ms | Time every update/render loop with libogc ticks and log the worst frame plus frames over budget. |
| Graphics | Design for 640×480 output; support 4:3 and anamorphic 16:9 | Capture both modes in Dolphin, then verify overscan and readability on a real TV. |
| Textures/assets | Keep decoded textures and audio small; source file size is not runtime size | Record each decoded asset's bytes and total loaded bytes; test the asset-heaviest map. |
| Storage/loading | SD/USB access is much slower and less predictable than RAM | Time asset and level loads on the actual SD card and USB device; avoid loading during gameplay. |
| Input | IR requires a visible sensor bar and varies with distance/aim | Log pointer-valid state and test selection at screen edges, at normal couch distance, on hardware. |
| Audio | Decoded audio consumes memory and streaming can stall | Log audio buffer usage and test maximum simultaneous sounds while watching frame overruns. |
| Build/package | Homebrew Channel needs `apps/YourGame/boot.dol` and supporting files | CI records `boot.dol` size and validates the release folder; boot every release candidate on hardware. |
| Compatibility | Dolphin is not proof of real-Wii behavior | Use Dolphin for every change and a physical Wii for milestone/release smoke tests. |

## Nice to Have

- Held `+` / `-` camera rotation for continuous yaw turning alongside step taps.
- Procedural chunk entity interaction (harvesting, hunting, and fire/drop state tied to chunk hashes).

Start with one debug overlay showing FPS, worst frame time, free memory, loaded-asset bytes, and pointer validity.

Do not commit ROMs, BIOS files, copyrighted game assets, or proprietary SDK files.
