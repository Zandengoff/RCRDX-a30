# Notice and provenance

This is an unofficial Retro City Rampage DX port for the Miyoo A30. No RCRDX
APK, game library or game asset is included; users must supply their own
legally obtained Android copy (an `armeabi-v7a` build of `com.vblank.RCRDX`).

Retro City Rampage DX is © Vblank Entertainment, Inc. All game code, data and
artwork belong to Vblank Entertainment.

## Third-party and derived code

- `so_util.c/h`, `a30_present.c/h` and the A30 build/launcher/setup patterns
  are derived from the local `jet-set-radio-a30` and `ctw-a30` projects.
  `ctw-a30`'s upstream (`mafradon/GTACTW-Port-R36s`) has no license file;
  treat that code as all-rights-reserved and do not redistribute it without
  permission.
- `jni_core.c` and the runtime shim lineage derive from the MIT-licensed
  `aks796/android32` runtime (and the Vita android32-lineage ports that
  supplied the bionic ctype-table binding pattern). Keep the original
  copyright and permission notices with those parts.
- The control tables and behavioral notes for the game derive from the
  PortMaster `retrocityrampagedx` port (porter JohnKneeV); its bundled
  components (box64 MIT, steam_api stub MIT, x86_64 GCC runtime libs
  GPL-3.0-with-runtime-exception) are NOT used by this port and are not
  redistributed here.
- The library lifecycle knowledge (`JNI_OnLoad` -> surface -> `nativeInit`
  -> `SDL_main`, AudioTrack audio, `nativePause`/`nativeQuit` exit) was
  verified by disassembly of the user-supplied library and cross-checked
  against the NextOs-Ports `rcrdx` documentation (docs only; no code taken).
- Khronos EGL/GLES headers vendored in `port/miyooa30/third_party-include/`
  retain their own Khronos/Apache-2.0 headers and notices.
- The SDL header shim in `port/miyooa30/third_party-include/SDL2/` and any
  other vendored headers retain their original notices.
- The shared `a30-toolchain` Docker image is described in
  [`port/miyooa30/README.md`](port/miyooa30/README.md); the root filesystem,
  sysroot and SDL include inputs are third-party build inputs and are not
  included in this repository.

## License status

This repository does not assign a new project-wide license to the port's own
modifications. Some derived components retain MIT or other notices; others
come from an upstream with no license file. Review the applicable rights and
obtain permission from the relevant authors before redistributing source or
binaries.