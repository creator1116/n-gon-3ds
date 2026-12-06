ifeq ($(strip $(DEVKITPRO)),)
$(error DEVKITPRO is missing. Use the devkitPro environment or see README.md)
endif

DEVKITARM ?= $(DEVKITPRO)/devkitARM
CC := $(DEVKITARM)/bin/arm-none-eabi-gcc
BUILD := .build
QUICKJS := $(BUILD)/deps/quickjs
PLUTOVG := $(BUILD)/deps/plutovg
VG_PORT := $(BUILD)/plutovg-src
FONT := $(BUILD)/deps/font
ROMFS := $(BUILD)/romfs
CTRU := $(DEVKITPRO)/libctru
TOOLS := $(DEVKITPRO)/tools/bin

ARCH := -march=armv6k -mtune=mpcore -mfloat-abi=hard -mtp=soft
LTO := -flto=2
CFLAGS := $(ARCH) -std=gnu11 -O2 -ffunction-sections -fdata-sections -MMD -MP
CPPFLAGS := -D__3DS__ -I$(CTRU)/include -I$(QUICKJS) -I$(PLUTOVG)/include
QJS_SRC := quickjs dtoa libregexp libunicode
VG_SRC := plutovg-blend plutovg-canvas plutovg-font plutovg-matrix plutovg-paint plutovg-path \
          plutovg-rasterize plutovg-surface plutovg-ft-math plutovg-ft-raster plutovg-ft-stroker
HOST_OBJECTS := $(BUILD)/main.o $(BUILD)/renderer.o $(BUILD)/physics.o
OBJECTS := $(HOST_OBJECTS) $(addprefix $(BUILD)/,$(addsuffix .o,$(QJS_SRC) $(VG_SRC)))
RENDER_OBJECTS := $(BUILD)/renderer.o $(addprefix $(BUILD)/,$(addsuffix .o,$(VG_SRC)))

.PHONY: all deps smoke FORCE
all: n-gon.3dsx

deps: $(QUICKJS)/quickjs.h $(PLUTOVG)/include/plutovg.h $(FONT)/Abel-Regular.ttf $(FONT)/OFL.txt

$(QUICKJS)/quickjs.h:
	mkdir -p $(BUILD)/deps
	git -c advice.detachedHead=false clone --depth 1 --branch v0.18.0 https://github.com/quickjs-ng/quickjs.git $(QUICKJS)

$(PLUTOVG)/include/plutovg.h:
	mkdir -p $(BUILD)/deps
	git -c advice.detachedHead=false clone --depth 1 --branch v1.3.3 https://github.com/sammycage/plutovg.git $(PLUTOVG)

$(FONT)/Abel-Regular.ttf $(FONT)/OFL.txt:
	mkdir -p $(FONT)
	curl --fail --silent --show-error --location https://raw.githubusercontent.com/google/fonts/3b99d83d2625944fc0b8bd328d793fa819b92381/ofl/abel/$(@F) --output $@.tmp
	mv $@.tmp $@

$(BUILD)/physics.o $(BUILD)/quickjs.o: CFLAGS += $(LTO) -O3
$(BUILD)/physics.o: CFLAGS += -fno-math-errno
$(RENDER_OBJECTS): CFLAGS += $(LTO) -fno-math-errno

$(HOST_OBJECTS): $(BUILD)/%.o: source/%.c Makefile | deps
	$(CC) $(CPPFLAGS) $(CFLAGS) -Wall -Wextra -c $< -o $@

$(BUILD)/quickjs.o: source/quickjs_points.c Makefile | deps
	$(CC) $(CPPFLAGS) $(CFLAGS) -DNDEBUG -D__STDC_NO_ATOMICS__=1 -c $< -o $@

$(addprefix $(BUILD)/,$(addsuffix .o,$(filter-out quickjs,$(QJS_SRC)))): $(BUILD)/%.o: | deps
	$(CC) $(CPPFLAGS) $(CFLAGS) -DNDEBUG -D__STDC_NO_ATOMICS__=1 -c $(QUICKJS)/$*.c -o $@

# devkitARM's newlib defines uint32_t as unsigned long. Match the
# renderer's declarations to the 32-bit pixel buffers before compiling.
$(VG_PORT)/.ready: Makefile | deps
	mkdir -p $(VG_PORT)
	cp -R $(PLUTOVG)/source/. $(VG_PORT)/
	sed -i -e 's/unsigned int\* dest, int length, unsigned int value/uint32_t* dest, int length, uint32_t value/' \
	       -e 's/unsigned int buffer\[BUFFER_SIZE\]/uint32_t buffer[BUFFER_SIZE]/' \
	       $(VG_PORT)/plutovg-blend.c $(VG_PORT)/plutovg-private.h
	sed -i '/^#include "plutovg.h"/a #include <stdint.h>' $(VG_PORT)/plutovg-private.h
	touch $@

$(addprefix $(BUILD)/,$(addsuffix .o,$(VG_SRC))): $(BUILD)/%.o: $(VG_PORT)/.ready
	$(CC) $(CPPFLAGS) $(CFLAGS) -DNDEBUG -DPLUTOVG_BUILD_STATIC -DPLUTOVG_DISABLE_FONT_FACE_CACHE_LOAD -c $(VG_PORT)/$*.c -o $@

$(BUILD)/n-gon.elf: $(OBJECTS)
	$(CC) $(ARCH) -O3 $(LTO) -specs=3dsx.specs -Wl,--gc-sections $^ -L$(CTRU)/lib -lctru -lm -o $@

$(ROMFS)/.ready: FORCE | deps
	mkdir -p $(ROMFS)/licenses
	cp ../../index.html $(ROMFS)/
	cp -R ../../js ../../lib runtime $(ROMFS)/
	cp ../../LICENSE $(ROMFS)/licenses/n-gon.txt
	cp $(QUICKJS)/LICENSE $(ROMFS)/licenses/quickjs.txt
	cp $(PLUTOVG)/LICENSE $(ROMFS)/licenses/plutovg.txt
	cp $(FONT)/OFL.txt $(ROMFS)/licenses/abel.txt
	cp $(FONT)/Abel-Regular.ttf $(ROMFS)/
	touch $@

$(BUILD)/n-gon.smdh: $(CTRU)/default_icon.png Makefile | deps
	$(TOOLS)/smdhtool --create "n-gon" "n-gon for New Nintendo 3DS" "landgreen" $< $@

n-gon.3dsx: $(BUILD)/n-gon.elf $(BUILD)/n-gon.smdh $(ROMFS)/.ready
	$(TOOLS)/3dsxtool $< $@ --smdh=$(BUILD)/n-gon.smdh --romfs=$(ROMFS)

smoke:
	node smoke.mjs
	node smoke.mjs --tutorial

-include $(OBJECTS:.o=.d)
