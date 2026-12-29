# Retro City Rampage DX on the Miyoo A30

Native ARMv7 Linux host for the game's Android `libRCRDX.so`. Target hardware:
Miyoo A30 (Allwinner A33, Mali-400 MP, 480×640 panel, Linux 3.4, glibc 2.23,
BusyBox + spruceOS).

The port does not emulate Android and does not include the game library or any
game assets; the user supplies an `armeabi-v7a` APK, which the first-run setup
screen extracts on device.

## Layout

| Path | Purpose |
| --- | --- |
| `Makefile` | A30 build rules for the host (`rcr_a30`) and first-run extractor (`rcrsetup`) |
| `build.sh` | Builds both targets inside the `a30-toolchain:latest` Docker image |
| `launcher/Retro City Rampage DX.sh` | A30PORTS launcher: first-run extraction, logging, environment, exit handling |
| `scripts/check-a30.sh` | Binary gate: ARM ELF32, glibc floor ≤ 2.23, no host `libstdc++`, clean `DT_NEEDED` |
| `scripts/check-imports.sh` | Checks `src/imports_a30.c` against a supplied `libRCRDX.so`'s UND symbols |
| `scripts/load-only.sh` | Host-side loader smoke test under `qemu-arm` |
| `scripts/package-a30.sh` | Builds the A30PORTS release folder and `dist/Retro-City-Rampage-DX-A30.zip` |
| `src/` | Host sources (loader, bionic/JNI shims, GL/render/audio/input bridge, setup UI) |
| `third_party-include/` | Vendored Khronos EGL/GLES2/GLES3/KHR headers and the SDL2 header shim |
| `build/`, `dist/` | Generated build and release outputs (git-ignored) |

## 1. Get the toolchain image

The build runs in `a30-toolchain:latest`, a GCC 13.3 ARM hard-float cross
compiler targeting the A30's glibc 2.23 / kernel 3.4. It expects these inputs
inside the image (all third-party system files, not distributed in this
repository):

```text
/opt/a30sysroot                 # Debian buster armhf sysroot (glibc 2.28, linker libs)
/workspace/miyooa30             # A30 target root filesystem (SDL2 + Mali GLES/EGL libs)
/workspace/SDL2-2.26.1/include  # SDL2 2.26.1 headers
```

If you already have the shared image, skip this step. Otherwise build it from
the shared A30 toolchain image definition (it needs the A30 root filesystem,
SDL2 headers and buster sysroot as build inputs) and tag it
`a30-toolchain:latest`.

## 2. Build

```sh
sh port/miyooa30/build.sh
```

The script runs `make` in the image and writes `port/miyooa30/build/a30/rcr_a30`
and `port/miyooa30/build/a30/rcrsetup`. Overrides: `A30_IMAGE`,
`A30_BUILD_DIR`.

## 3. Host-side gates

Run from the repository root:

```sh
sh port/miyooa30/scripts/check-a30.sh
sh port/miyooa30/scripts/check-imports.sh /path/to/libRCRDX.so
sh port/miyooa30/scripts/load-only.sh /path/to/folder-with-libRCRDX.so
```

`check-a30.sh` verifies the binary ABI constraints; `check-imports.sh`
compares the 226-symbol UND set with `src/imports_a30.c`; `load-only.sh` boots
the host's loader and JNI bridge in `qemu-arm` with `RCR_LOAD_ONLY=1` (no
`SDL_main`), checking 0 unresolved imports, bridge hooks, constructors and
`JNI_OnLoad`.

## 4. Package and install

```sh
sh port/miyooa30/scripts/package-a30.sh
```

This writes `port/miyooa30/dist/Retro City Rampage DX/` (`rcr_a30`,
`rcrsetup`, `README.md`, `NOTICE.md`), the launcher
`dist/Retro City Rampage DX.sh`, and
`dist/Retro-City-Rampage-DX-A30.zip`. Extract the zip into
`/mnt/SDCARD/Roms/A30PORTS/`:

```text
A30PORTS/
  Retro City Rampage DX.sh
  Retro City Rampage DX/
    rcr_a30
    rcrsetup
    yourown.apk           # supplied by you, deleted after verified setup
```

First launch runs `rcrsetup`, which extracts `lib/armeabi-v7a/libRCRDX.so`,
`assets/` (`gamedata_ios.bfp`, `audio_music_W32.bap`, `audio_sfx_W32.bap`),
`classes.txt` and the banner art from the APK, verifies the result and deletes
the APK. The launcher then starts `rcr_a30`. `RCR_KEEP_APK=1` keeps the APK
after setup; `RCR_LOG` overrides the log path (default `/tmp/rcr.log`).

## Runtime notes

- The engine renders 640×480 GLES2 and is rotated into the 480×640 panel
  (`A30_ROTATE=90` by default). `A30_DEPTH24=1` requests a 24-bit depth buffer.
- Input comes from the A30 pad through the host SDL2 in three tiers:
  game-controller, raw joystick, then keyboard scancodes. Set `A30_PAD_PROBE=1`
  to log raw button/axis numbers for your firmware.
- Runtime patches applied after the game library is loaded: Android-only menu
  rows removed (Google Play sign-in, touch-button size/spacing/position), the
  touch-screen overlay suppressed, the title theme looped, and radio music
  kept looping while a `GameFreeze` prompt (such as the first-time driving
  controls prompt) is active.

See [`../../docs/A30.md`](../../docs/A30.md) for the full technical notes and
[`../../README.md`](../../README.md) for install, controls and credits.
