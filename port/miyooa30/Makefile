# Retro City Rampage DX -- Miyoo A30 host
#
# Built inside the shared a30-toolchain:latest image (see ../../README.md).
# All outputs stay in this port tree.
# Run from port/miyooa30 or use A30_BUILD_DIR via build.sh.
A30_CC      ?= arm-linux-gnueabihf-gcc
A30_SYSROOT ?= /opt/a30sysroot
A30_ROOTFS  ?= /workspace/miyooa30
A30_SDL_INC ?= /workspace/SDL2-2.26.1/include
OUT         ?= build/a30
TARGET      ?= $(OUT)/rcr_a30
SETUP_TARGET ?= $(OUT)/rcrsetup

COMMON := -march=armv7-a -mtune=cortex-a7 -mfpu=neon-vfpv4 -mfloat-abi=hard \
          -O2 -g -fno-omit-frame-pointer -ffunction-sections -fdata-sections \
          -D_GNU_SOURCE -D_FILE_OFFSET_BITS=32 -D_TIME_BITS=32 \
          -Wall -Wextra -Wno-unused-parameter -Wno-missing-field-initializers \
          -Werror=implicit-function-declaration -Werror=implicit-int \
          -Werror=int-conversion -Werror=incompatible-pointer-types \
          -Werror=return-type \
          --sysroot=$(A30_SYSROOT) \
          -Isrc -Ithird_party-include -I$(A30_SDL_INC)

CFLAGS  ?= $(COMMON)
LDFLAGS := --sysroot=$(A30_SYSROOT) \
           -L$(A30_ROOTFS)/usr/lib -L$(A30_ROOTFS)/usr/miyoo/lib \
           -Wl,--gc-sections \
           -Wl,-rpath-link,$(A30_ROOTFS)/usr/lib \
           -Wl,-rpath-link,$(A30_ROOTFS)/usr/miyoo/lib \
           -Wl,--allow-shlib-undefined -static-libgcc

LIBS    := -lSDL2 -Wl,-l:libGLESv2.so.2 -lz -ldl -lpthread -lm

SRC_C := \
  src/main.c \
  src/log.c \
  src/config.c \
  src/so_util.c \
  src/a30_present.c \
  src/bionic_a30.c \
  src/gl_thunks.c \
  src/a30_shims.c \
  src/imports_a30.c \
  src/jni_core.c \
  src/rcr_java.c \
  src/rcr_gl.c \
  src/rcr_bridge.c \
  src/rcr_render.c \
  src/rcr_audio.c \
  src/rcr_input.c \
  src/rcr_icon.c

SRC_S := src/bionic_setjmp.S
OBJ   := $(patsubst src/%.c,$(OUT)/%.o,$(SRC_C)) $(patsubst src/%.S,$(OUT)/%.o,$(SRC_S))

SETUP_SRC_C := \
  src/rcrsetup.c \
  src/rcr_setup_platform.c \
  src/rcr_setup_ui.c \
  src/rcr_png.c \
  src/rcr_zip.c \
  src/log.c
SETUP_OBJ := $(patsubst src/%.c,$(OUT)/setup-%.o,$(SETUP_SRC_C))

.PHONY: all clean
all: $(TARGET) $(SETUP_TARGET)

$(TARGET): $(OBJ)
	@mkdir -p $(dir $@)
	$(A30_CC) $(CFLAGS) -o $@ $(OBJ) $(LDFLAGS) $(LIBS)
	@echo "built $@"

$(SETUP_TARGET): $(SETUP_OBJ)
	@mkdir -p $(dir $@)
	$(A30_CC) $(CFLAGS) -o $@ $(SETUP_OBJ) $(LDFLAGS) $(LIBS)
	@echo "built $@"

$(OUT)/%.o: src/%.c
	@mkdir -p $(dir $@)
	$(A30_CC) $(CFLAGS) -MMD -MP -c -o $@ $<

$(OUT)/setup-%.o: src/%.c
	@mkdir -p $(dir $@)
	$(A30_CC) $(CFLAGS) -MMD -MP -c -o $@ $<

$(OUT)/%.o: src/%.S
	@mkdir -p $(dir $@)
	$(A30_CC) $(CFLAGS) -c -o $@ $<

clean:
	rm -rf $(OUT)

-include $(OBJ:.o=.d) $(SETUP_OBJ:.o=.d)