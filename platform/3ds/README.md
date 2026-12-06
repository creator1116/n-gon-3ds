# n-gon on New Nintendo 3DS XL

This experimental homebrew port runs the existing n-gon JavaScript and Matter.js in QuickJS. The top screen is 400 × 240. Settings offers three graphics modes. Balanced starts at native resolution and can reduce it to 320 × 192 or 240 × 144 under load. Sharp keeps the native resolution. Speed starts at 320 × 192 and can reduce it to 160 × 96. The bottom screen shows the HUD and menus at its native resolution. The game scripts and runtime are packaged into the `.3dsx` so it can run offline.

Copy `n-gon.3dsx` to `/3ds/n-gon/n-gon.3dsx` on the SD card and open it from the Homebrew Launcher. The port stores saves in `/3ds/n-gon/save.json`.

| Control | Action |
| --- | --- |
| A, X, Y on the title screen | New run, tutorial, continue |
| Circle Pad or D-Pad | Move |
| C Stick | Aim. Pressure also sets the Wormhole distance |
| X / Y with Wormhole | Increase / decrease its distance. Hold both to return to C Stick pressure |
| A / B | Jump / crouch |
| ZR / ZL | Fire / field |
| L / R | Previous / next weapon |
| Start | Pause or resume |
| D-Pad and A in menus | Move and select |
| L / R or D-Pad left / right | Page through long menus |
| B in menus | Go back or cancel when available |
| X in menus | Read the full description of a highlighted option, then use L / R or the D-Pad to turn pages |
| Start in the difficulty menu | Apply the selected difficulty options |
| Touchscreen | Tap a visible menu option |
| Start + Select | Exit |

The bottom screen shows the difficulty options, upgrade drafts, and tutorial prompts using the 3DS controls. From Pause you can inspect equipment, tech, difficulty, and the run log. From the title screen you can choose a community level, edit the progression pool, inspect a seed, or set up an experiment.

The pause menu can export a run checkpoint once one exists. It writes `/3ds/n-gon/checkpoint.json`, which the title settings can import. The community picker can import a level-data JSON file from `/3ds/n-gon/level.json`. Imported level data uses the map geometry and element settings.

## Build

From this directory in a devkitPro shell with `3ds-dev` installed, run `make -j4`. The first build downloads the pinned QuickJS and PlutoVG sources and the Abel font. The output is `n-gon.3dsx` in this directory.

On Windows with Docker Desktop, run this in PowerShell from the n-gon checkout root.

```powershell
$ngonSource = (Get-Location).Path
docker run --rm --mount "type=bind,source=$ngonSource,target=/work" --workdir /work/platform/3ds devkitpro/devkitarm:latest make -j4
```

The desktop smoke tests run with `node platform/3ds/smoke.mjs` and `node platform/3ds/smoke.mjs --tutorial` from the same checkout root. They cover boot, movement, pause, the difficulty pickup, draft and tutorial choices, title menus, and SD import/export with the original game scripts. They also check that three seconds of normal gameplay produces 180 simulation ticks and 90 draws.

## Performance

Normal gameplay uses the original Matter.js step of 1/60 second. The top screen draws every second simulation tick for a 30 FPS target. The bottom screen displays the measured tick and presentation rates. A stalled frame can process up to three simulation ticks before returning to display and input.

Settings shows the current CPU clock and L2 cache state when the firmware exposes those readings. This helps diagnose slowdowns on the handheld.

The port filters off-screen drawing, packs projectile paths in native code, reuses packed terrain paths and gradients, and uses flat fills for moving blocks. Both screens use RGB565. The runtime uploads a screen only when its pixels change. Native kernels batch body integration, force clearing, and constraint warm-up, and accelerate the position and velocity solvers while retaining the bundled Matter.js simulation. The velocity solver reuses its contact data for warm-up impulses. The collision sweep skips fixed-body pairs and reads collision filters only after bounds overlap. The native detector resolves overlapping polygons and their contact points in one call. Native visibility rays avoid creating temporary bodies when the result is unambiguous. Weapon HUD updates use indexed element IDs.

### Azahar

Use New 3DS mode and set **CPU Clock Speed** to **300%** when testing with Azahar 2127.1. That release ignores the homebrew CPU speedup request. The setting approximates the New 3DS CPU clock and leaves the emulated game speed limit at 100%. Compare the game's bottom-screen TPS and FPS with the emulator's speed percentage.

The idle headroom test schedules 72 ticks per guest second and keeps the display target at 30 FPS. The playable build retains its 60 TPS cap and 1/60-second physics step.

## Current scope

This build has native controls, bottom-screen menus, and software-rendered vector gameplay. The desktop level editor, browser file and clipboard dialogs, image drawing, and Web Audio still need platform support. Some later levels and effects depend on additional browser behavior. Sustained 60 TPS and 30 FPS in busy levels still need measurement on a physical New Nintendo 3DS XL.
