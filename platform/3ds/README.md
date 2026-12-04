# n-gon on New Nintendo 3DS XL

This experimental homebrew port runs the existing n-gon JavaScript and Matter.js in QuickJS. The game view is rendered at 320 × 192 and scaled to the 400 × 240 top screen. The bottom screen shows the HUD and menus at its native resolution. The game scripts and runtime are packaged into the `.3dsx` so it can run offline.

Copy `n-gon.3dsx` to `/3ds/n-gon/n-gon.3dsx` on the SD card and open it from the Homebrew Launcher. The port stores saves in `/3ds/n-gon/save.json`.

| Control | Action |
| --- | --- |
| A, X, Y on the title screen | New run, tutorial, continue |
| Circle Pad or D-Pad | Move |
| C Stick | Aim |
| A / B | Jump / crouch |
| ZR / ZL | Fire / field |
| L / R | Previous / next weapon |
| Start | Pause or resume |
| D-Pad and A in a draft | Move and confirm |
| Touchscreen | Tap a title or draft option |
| Start + Select | Exit |

## Build

From this directory in a devkitPro shell with `3ds-dev` installed, run `make -j4`. The first build downloads the pinned QuickJS and PlutoVG sources and the Abel font. The output is `n-gon.3dsx` in this directory.

On Windows with Docker Desktop, run this in PowerShell from the n-gon checkout root.

```powershell
$ngonSource = (Get-Location).Path
docker run --rm --mount "type=bind,source=$ngonSource,target=/work" --workdir /work/platform/3ds devkitpro/devkitarm:latest make -j4
```

The desktop smoke tests run with `node platform/3ds/smoke.mjs` and `node platform/3ds/smoke.mjs --tutorial` from the same checkout root. They cover boot, movement, and pause with the original game scripts, and check that three seconds of normal gameplay produces 180 simulation ticks and 90 draws.

## Performance

Normal gameplay uses the original Matter.js step of 1/60 second. The top screen draws every second simulation tick for a 30 FPS target. The bottom screen displays the measured tick and presentation rates. A stalled frame can process up to three simulation ticks before returning to display and input.

The port filters off-screen drawing, reuses packed paths and gradients, and uses flat fills for moving blocks. Both screens use RGB565. The runtime uploads a screen only when its pixels change. Native kernels batch body integration, reject collision masks before generating contacts, and accelerate the position and velocity solvers while retaining the bundled Matter.js simulation. Ray queries skip temporary body construction when every object is outside the ray's bounds. Weapon HUD updates use indexed element IDs.

### Azahar

Use New 3DS mode and set **CPU Clock Speed** to **300%** when testing with Azahar 2127.1. That release ignores the homebrew CPU speedup request. The setting approximates the New 3DS CPU clock and leaves the emulated game speed limit at 100%. Compare the game's bottom-screen TPS and FPS with the emulator's speed percentage.

## Current scope

This build has a compact title menu, native controls, and software-rendered vector gameplay. Image drawing, Web Audio, the desktop menus, and the level editor still need platform support. Some later levels and effects depend on additional browser behavior. Sustained 60 TPS and 30 FPS in busy levels still need measurement on a physical New Nintendo 3DS XL.
