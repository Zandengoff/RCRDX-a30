# Retro City Rampage DX — Miyoo A30

A native Miyoo A30 port of *Retro City Rampage DX* built around the game's own
Android ARMv7 library. The GameMaker-derived runtime runs directly on Linux
ARMv7 through the port's bionic/JNI/GL host boundary: this is not an Android
emulator and not a rewrite of the game.

This repository is the A30 port. It is an unofficial community port, not
affiliated with, endorsed by, or supported by Vblank Entertainment or any
platform holder.

> [!IMPORTANT]
> **AI Disclosure — this is a heavily AI-assisted port.**
>
> The A30 host, the loader/bionic/JNI/GL bridge, the audio and input
> integration, the first-run setup UI, the runtime patches, much of the
> port-specific C code, and this documentation were produced largely with AI
> coding agents under human direction, review, and hardware testing.
>
> AI-generated code can be incorrect, insecure, incomplete, or incompatible
> with your device or setup. Treat this port as experimental. The human
> maintainer is responsible for what is published here, but no warranty of any
> kind is provided. Review the code before relying on it.
>
> This port is **not** endorsed by, affiliated with, or supported by Vblank
> Entertainment. If you are not comfortable with AI-generated code, do not
> use this port.

> [!CAUTION]
> **No game code, APK or commercial assets are included in this repository.**
> You must supply your own legally obtained Retro City Rampage DX Android APK
> with an `armeabi-v7a` build (`com.vblank.RCRDX`). Read [NOTICE.md](NOTICE.md)
> before redistributing anything from it.

## What this is

- A standalone ARMv7 Linux host around the game's Android `libRCRDX.so`.
- Targets the **Miyoo A30** (Allwinner A33, Mali-400 MP, 480×640 panel,
  glibc 2.23 / Linux 3.4, BusyBox + spruceOS).
- Uses SDL2's `mali` backend for a 640×480 OpenGL ES 2.0 game framebuffer,
  rotated into the A30's portrait panel.
- Keeps the game's data on the SD card and creates no game assets of its own.
- Related work this port stands on: the PortMaster `retrocityrampagedx` port
  (x86_64/box64 — not usable on the A30; its control tables informed this
  port's mapping) and the NextOs universal `rcrdx` port (AArch64; its
  lifecycle notes — `JNI_OnLoad`, surface, `nativeInit`, `SDL_main` — were
  verified against this library by disassembly).

## A30 port features

- Native 32-bit ARM hard-float ELF host; the game's soft-float
  `armeabi-v7a` library is loaded by the `so_util` loader with a complete
  bionic ABI bridge (226 imports, verified 0 unresolved under QEMU and on
  device).
- The engine's static SDL2 window/GL/audio entry points are hooked onto the
  host window, context and rotated present; the engine renders 640×480 and
  `a30_present` rotates it into the 480×640 panel.
- 640×480 GLES2 on the Mali-400, including the ES1 fixed-function sprite path
  (`glOrthof`, `glVertexPointer`, `glDrawTexfOES`, ...) which the device
  driver exports natively.
- Audio: the engine's chiptune/tracker mixer reaches ALSA through the app
  Activity's `audioInit` / `audioWriteShortBuffer` JNI answers feeding a
  tightly paced SDL2 ring-buffer device (48 kHz, S16, mono).
- Input: A30 pad injected into the engine's static SDL through its exported
  `Android_OnPadDown/OnJoy/OnHat/OnKeyDown` event functions; game controller,
  raw joystick and keyboard-scancode tiers handle A30 firmware differences;
  `A30_PAD_PROBE=1` logs raw numbers to settle the mapping on a build.
- Correct A30 button labels: printed **A** (right) confirms/jumps/accelerates,
  printed **B** (bottom) cancels/brakes, printed **X/Y** match the in-game
  prompts; the rear triggers are analogue axes.
- Driving-controls fix: resting trigger axes are driven to `-1.0` every tick
  so the engine never sees phantom `A`/`B` presses; the first-time
  “SELECT YOUR DRIVING CONTROLS” prompt accepts Manual or Automatic and
  manual driving accelerates/brakes correctly.
- Music-loop fixes: the title theme loops instead of stopping after one
  play-through, and radio music keeps playing during the driving-controls
  freeze prompt.
- On-device first-run **setup screen** that extracts the APK (library +
  `assets/` + banner art + `classes.txt`) with progress; the APK is deleted
  after a verified install unless `RCR_KEEP_APK=1`.
- Runtime-generated spruceOS menu artwork (`Imgs/Retro City Rampage
  DX.png` and `.qoi`) cropped from the APK's `res/drawable-*/banner.png`.
- Android-only menu rows removed (Google Play sign-in, touch-button size /
  spacing / position); the touch-screen overlay is suppressed.
- **HOME / ESC** exits cleanly through `nativeQuit` back to the spruce menu.
- No SD-card debug logging beyond `/tmp/rcr.log`; FPS/diagnostic state stays
  in RAM.

Technical notes and verification results: [`docs/A30.md`](docs/A30.md)

## Install

### Game file requirements

| | |
| --- | --- |
| Game | Retro City Rampage DX (Android) |
| Package | `com.vblank.RCRDX` |
| ABI | **`armeabi-v7a`** (arm64-only builds are rejected with a message) |
| Game library | `lib/armeabi-v7a/libRCRDX.so` inside the APK |
| Device | Miyoo A30 / spruceOS (ARMv7, glibc 2.23, Mali-400) |
| Free space | About 200 MB at first-run setup |

Retro City Rampage DX ships everything inside the APK `assets/` folder; there
is no separate OBB. The port needs the `armeabi-v7a` build of the APK.

### Steps

1. Extract `Retro-City-Rampage-DX-A30.zip` from this repository's **Releases**
   page into `/mnt/SDCARD/Roms/A30PORTS/`. The package contains only the port
   and its launcher, no game files.
2. Put your own `*.apk` inside the `Retro City Rampage DX/` folder.
3. Launch **Retro City Rampage DX** from **Games → Ports**.

Expected layout before the first run:

```text
A30PORTS/
  Retro City Rampage DX.sh
  Retro City Rampage DX/
    rcr_a30
    rcrsetup
    yourown.apk                      # supplied by you, not included
```

On first run the launcher starts `rcrsetup`, which reads the APK with its own
ZIP reader, extracts `libRCRDX.so`, `assets/` (`gamedata_ios.bfp`, the
`audio_*.bap` packs), `classes.txt` and the banner art, verifies the result
and removes the APK. After setup, the game folder looks like:

```text
Retro City Rampage DX/
  rcr_a30
  rcrsetup
  libRCRDX.so
  assets/
    gamedata_ios.bfp
    audio_music_W32.bap
    audio_sfx_W32.bap
    ...
```

If you prefer to pre-extract on a PC, do that instead; the game then starts
directly when `libRCRDX.so` and `assets/gamedata_ios.bfp` are present.

## Controls

| A30 control | Action |
| --- | --- |
| Left stick | Move / steer |
| D-pad | Menu navigation / direction |
| Right (A) | Confirm / jump / accelerate |
| Bottom (B) | Cancel / back / brake-reverse |
| Top (X) | Attack / shoot / horn |
| Left (Y) | Enter vehicle / radio |
| L1 / L2 / R1 / R2 | Weapon select / weapons / radio / attack-drive |
| Start | Pause |
| Select | Map |
| HOME / Esc | Safe exit (`nativeQuit`) |

The A30 has one analog stick and no touch screen; the touch-control overlay
and touch-specific options are disabled. The PortMaster port's right-stick aim
has no A30 equivalent; button attacks cover it. Keyboard fallback keys follow
the JSR port's device-validated set.

## Build from source

The port builds inside the shared `a30-toolchain:latest` Docker image (GCC
13.3 ARM hard-float cross compiler targeting the A30's glibc 2.23 / kernel
3.4). No game files are needed to build.

```sh
sh port/miyooa30/build.sh
sh port/miyooa30/scripts/check-a30.sh
sh port/miyooa30/scripts/check-imports.sh /path/to/libRCRDX.so
sh port/miyooa30/scripts/load-only.sh /path/to/folder-with-libRCRDX.so
sh port/miyooa30/scripts/package-a30.sh
```

Outputs land in `port/miyooa30/build/a30/` (`rcr_a30`, `rcrsetup`) and the
release zip in `port/miyooa30/dist/Retro-City-Rampage-DX-A30.zip`. Both
`build/` and `dist/` are git-ignored.

Toolchain requirements, source layout and troubleshooting:
[`port/miyooa30/README.md`](port/miyooa30/README.md)

## Status and verification

Host-side gates passed (against the 5play 1.0.7 `armeabi-v7a` build):

- `check-imports.sh`: the import table matches the library's 226-symbol UND
  set in both directions.
- `check-a30.sh`: 32-bit ARM ELF, glibc floor ≤ 2.23, no host `libstdc++`,
  clean `DT_NEEDED` with no absolute build paths.
- `load-only.sh` under `qemu-arm`: **0 unresolved imports**, 32 bridge hooks
  installed, all engine entry points found, constructors ran, `JNI_OnLoad`
  returned `0x10004`.

Verified on A30 hardware:

- Boot through the launcher/setup screen, title screen, main menu, Story Mode
  menu, New Game; upright full-screen rendering on the 480×640 panel.
- Audio reaches ALSA through the ring buffer; title, menu and in-game music
  and SFX are audible.
- Real-pad and keyboard input drive menus and gameplay; the printed A/B/X/Y
  labels match the game's prompts.
- The first-time driving-controls prompt accepts Manual/Automatic and manual
  driving accelerates and brakes with the triggers resting cleanly.
- Title music keeps looping past its 2:24 track length.
- HOME exits cleanly (status 0) and the spruce menu reopens.
- First-run extraction produces a verified game folder and menu icon.

See [`docs/A30.md`](docs/A30.md) for the technical notes behind these results.

## Known limitations

- Only the 32-bit `armeabi-v7a` library is supported; arm64-only APKs are
  rejected with a clear message.
- The A30 has one analog stick; there is no right-stick aim.
- The touch-screen overlay and touch control options are intentionally
  disabled on this port.
- Keyboard-fallback scancodes differ between A30 firmware builds; use
  `A30_PAD_PROBE=1` to identify yours.
- This is a hobby port; verify behavior on your own device and keep backups
  of your saves.

## Upstream and credits

- **Vblank Entertainment** — Retro City Rampage DX and its Android library.
- **aks796/android32** (MIT) — the Android runtime/loader lineage the JNI
  shims derive from; the android32-lineage Vita ports supplied the bionic
  ctype-table binding pattern.
- **jet-set-radio-a30 / ctw-a30** — the A30 host pattern this port forks:
  loader, bionic bridge, rotated present, setup UI, launcher and packaging.
  See [NOTICE.md](NOTICE.md) for provenance and redistribution caveats.
- **PortMaster `retrocityrampagedx` (JohnKneeV)** — control tables and
  behavioral knowledge for the Steam Linux build.
- **NextOs-Ports `rcrdx`** — lifecycle documentation for the Android library.
- **ptitSeb** — box64/box86/gl4es (evaluated; not used on the A30).
- The Khronos EGL/GLES headers and SDL headers under
  `port/miyooa30/third_party-include/` retain their own notices.

## Licensing and provenance

No game code, APK or commercial asset is included. This repository preserves
existing notices and component licenses; it does not add a new license to the
port's own modifications. In particular, parts derived from `ctw-a30` have an
upstream with no license file and must not be redistributed without
permission. Read [NOTICE.md](NOTICE.md) before copying or publishing anything
from this repository.
