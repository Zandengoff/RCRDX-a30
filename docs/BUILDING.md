# Building Retro City Rampage DX for the Miyoo A30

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
[`../port/miyooa30/README.md`](../port/miyooa30/README.md)

`check-imports.sh` and `load-only.sh` need your own `libRCRDX.so` from an
`armeabi-v7a` Retro City Rampage DX APK; the other commands and the build
itself only need the toolchain image.
