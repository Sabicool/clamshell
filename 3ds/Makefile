# 3DS build (devkitPro devkitARM + libctru). From the repo root:
#   make -C 3ds            -> 3ds/clamshell.3dsx (copy to sdmc:/3ds/)
#   make -C 3ds clean
#
# Library sources are compiled straight from ../third_party so nothing needs
# installing beyond devkitARM and libctru.
DEVKITPRO ?= /opt/devkitpro
DEVKITARM ?= $(DEVKITPRO)/devkitARM
PREFIX := $(DEVKITARM)/bin/arm-none-eabi-
CC := $(PREFIX)gcc
CXX := $(PREFIX)g++
TOOLS := $(DEVKITPRO)/tools/bin

ROOT := ..
TP := $(ROOT)/third_party
BUILD := build
TARGET := clamshell
APP_TITLE := Clamshell
VERSION := $(shell grep 'define ANKI3DS_VERSION ' ../core/version.h | cut -d'"' -f2)
# the numbers alone ("1.0.0" for "1.0.0-rc1"): a title version has no room for more
NUMVER := $(firstword $(subst -, ,$(VERSION)))
APP_DESC := Anki-compatible flashcards
APP_AUTHOR := Sabiqul

ARCH := -march=armv6k -mtune=mpcore -mfloat-abi=hard -mtp=soft
# -ffp-contract=off keeps float rounding identical to desktop Anki's scheduler.
COMMON := $(EXTRA_FLAGS) -MMD -MP -O2 -g -mword-relocations -ffunction-sections -fdata-sections -ffp-contract=off $(ARCH) -D__3DS__ \
	-I$(DEVKITPRO)/libctru/include -I$(ROOT)/app -I$(ROOT)/core -I$(ROOT)/core/render -I$(ROOT)/core/js -I$(TP)/quickjs -I$(TP)/libwebp/src -I$(TP)/libwebp -I$(TP) -I$(TP)/sqlite -I$(TP)/zstd \
	-I$(TP)/libjpeg -I$(TP)/spng -I$(TP)/zlib -DSPNG_STATIC \
	-I$(TP)/litehtml/include -I$(TP)/litehtml/include/litehtml \
	-I$(TP)/litehtml/src/gumbo/include -I$(TP)/litehtml/src/gumbo/include/gumbo \
	-I$(TP)/mbedtls/include -Isource \
	-DMBEDTLS_USER_CONFIG_FILE='"mbedtls_3ds_config.h"'
CFLAGS := $(COMMON) -std=gnu11
CXXFLAGS := $(COMMON) -std=gnu++17
SQLITE_FLAGS := -DSQLITE_OS_OTHER=1 -DSQLITE_THREADSAFE=0 -DSQLITE_OMIT_LOAD_EXTENSION -DSQLITE_OMIT_WAL \
	-DSQLITE_DEFAULT_MEMSTATUS=0 -DSQLITE_TEMP_STORE=3 -DSQLITE_OMIT_SHARED_CACHE -DSQLITE_DEFAULT_CACHE_SIZE=-4000
# -u pthread_cancel: libstdc++ only treats the program as threaded (real locks
# in std::mutex, atomic shared_ptr counts) if pthread_cancel is linked in, and
# nothing else pulls it in. Without it, every C++ lock silently does nothing.
LDFLAGS := -specs=3dsx.specs -g $(ARCH) -Wl,--gc-sections -L$(DEVKITPRO)/libctru/lib -Wl,--wrap=abort -Wl,-u,pthread_cancel
LIBS := -lctru -lm

APP_SRC := $(wildcard source/*.cpp) $(wildcard source/*.c)
CORE_SRC := $(wildcard $(ROOT)/core/*.cpp $(ROOT)/core/render/*.cpp $(ROOT)/core/js/*.cpp $(ROOT)/app/*.cpp)
LH_SRC := $(wildcard $(TP)/litehtml/src/*.cpp)
GUMBO_SRC := $(wildcard $(TP)/litehtml/src/gumbo/*.c)
QJS_SRC := $(wildcard $(TP)/quickjs/*.c)
WEBP_SRC := $(wildcard $(TP)/libwebp/src/dec/*.c $(TP)/libwebp/src/dsp/*.c $(TP)/libwebp/src/utils/*.c $(TP)/libwebp/src/demux/*.c)
# JPEG and PNG decoders that can shrink as they decode (core/render/card_view.cpp)
IMG_SRC := $(wildcard $(TP)/libjpeg/*.c $(TP)/spng/*.c $(TP)/zlib/*.c)
ZSTD_SRC := $(wildcard $(TP)/zstd/common/*.c $(TP)/zstd/compress/*.c $(TP)/zstd/decompress/*.c)
MBED_SRC := $(filter-out %/net_sockets.c %/timing.c,$(wildcard $(TP)/mbedtls/library/*.c))

obj = $(patsubst %,$(BUILD)/%.o,$(subst ../,,$(1)))
OBJS := $(call obj,$(APP_SRC)) $(call obj,$(CORE_SRC)) $(call obj,$(LH_SRC)) $(call obj,$(GUMBO_SRC)) \
	$(call obj,$(QJS_SRC)) $(call obj,$(WEBP_SRC)) $(call obj,$(IMG_SRC))
ifeq ($(BRIDGE),)
OBJS += $(call obj,$(ZSTD_SRC)) $(call obj,$(MBED_SRC)) $(BUILD)/third_party/sqlite/sqlite3.c.o
else
# On Anki's backend (BRIDGE = libclamshell_bridge.a from the Anki fork):
# SQLite, zstd, curl and mbedTLS come from the bridge, and the C library's time
# functions are wrapped so the 3DS's local-time clock reads as UTC.
# The bridge also carries copies of some libctru objects, hence
# --allow-multiple-definition. Its Rust code uses pthread-3ds under renamed
# rs_pthread_* symbols, so C and C++ code here keeps libctru's pthread.
# libcurl's headers, from the bridge's build (http_bridge.cpp uses its curl for updates)
CXXFLAGS += -I$(abspath $(dir $(BRIDGE))../https-prefix/include)
LIBS := $(BRIDGE) -Wl,--wrap=time -Wl,--wrap=clock_gettime -Wl,--allow-multiple-definition $(LIBS)
endif

all: $(TARGET).3dsx

# Self-test build for emulator runs: make -C 3ds selftest
selftest:
	$(MAKE) BUILD=build-selftest TARGET=clamshell-selftest EXTRA_FLAGS=-DANKI3DS_SELFTEST

# On Anki's own backend: make -C 3ds anki, after building the bridge in the
# anki submodule (see the README), or with BRIDGE=/path/to/libclamshell_bridge.a
ANKI_BRIDGE := $(or $(BRIDGE),../anki/out/3ds/clamshell-bridge/libclamshell_bridge.a)
anki-bridge-check:
	@test -f "$(ANKI_BRIDGE)" || { echo "No bridge at $(ANKI_BRIDGE): build it with anki/3ds/clamshell-bridge/build-3ds.sh, or pass BRIDGE=" >&2; exit 1; }
anki: anki-bridge-check
	$(MAKE) BUILD=build-anki TARGET=clamshell-anki APP_TITLE="Clamshell" EXTRA_FLAGS=-DCLAMSHELL_ANKI BRIDGE="$(ANKI_BRIDGE)"
anki-selftest: anki-bridge-check
	$(MAKE) BUILD=build-anki-selftest TARGET=clamshell-selftest EXTRA_FLAGS="-DCLAMSHELL_ANKI -DANKI3DS_SELFTEST" BRIDGE="$(ANKI_BRIDGE)"

# Installable title for the HOME Menu: make -C 3ds cia (BRIDGE= as for anki). Needs makerom
# (github.com/3DSGuy/Project_CTR) and bannertool on the PATH, plus art/banner.png (256x128),
# art/icon.png (48x48) and art/jingle.wav (up to 3 s) for the HOME Menu's banner and sound.
APP_UNIQUE_ID := 0xC1A55
cia: anki
	@$(MAKE) --no-print-directory cia-pack
# packs an already built clamshell-anki.elf (CI builds and packs on different machines)
cia-pack:
	@mkdir -p build-anki
	@command -v makerom >/dev/null && command -v bannertool >/dev/null || { echo "cia needs makerom and bannertool on the PATH" >&2; exit 1; }
	@bannertool makebanner -i art/banner.png -a art/jingle.wav -o build-anki/banner.bnr >/dev/null
	@bannertool makesmdh -s "$(APP_TITLE)" -l "$(APP_DESC)" -p "$(APP_AUTHOR)" -i art/icon.png -o build-anki/icon.icn >/dev/null
	@makerom -f cia -o clamshell.cia -target t -exefslogo -rsf cia.rsf -elf clamshell-anki.elf \
		-icon build-anki/icon.icn -banner build-anki/banner.bnr \
		-DAPP_ROMFS=romfs -DAPP_UNIQUE_ID=$(APP_UNIQUE_ID) \
		-major $(word 1,$(subst ., ,$(NUMVER))) -minor $(word 2,$(subst ., ,$(NUMVER))) -micro $(word 3,$(subst ., ,$(NUMVER)))
	@python3 ../tools/cia_version.py clamshell.cia $(NUMVER) >/dev/null  # makerom 0.19.0 drops -minor/-micro
	@echo built clamshell.cia

$(BUILD)/source/%.cpp.o: source/%.cpp
	@mkdir -p $(dir $@)
	@echo $<
	@$(CXX) $(CXXFLAGS) -c $< -o $@
$(BUILD)/source/%.c.o: source/%.c
	@mkdir -p $(dir $@)
	@echo $<
	@$(CC) $(CFLAGS) -c $< -o $@
$(BUILD)/app/%.cpp.o: $(ROOT)/app/%.cpp
	@mkdir -p $(dir $@)
	@echo $<
	@$(CXX) $(CXXFLAGS) -c $< -o $@
$(BUILD)/core/%.cpp.o: $(ROOT)/core/%.cpp
	@mkdir -p $(dir $@)
	@echo $<
	@$(CXX) $(CXXFLAGS) -c $< -o $@
$(BUILD)/third_party/litehtml/%.cpp.o: $(TP)/litehtml/%.cpp
	@mkdir -p $(dir $@)
	@echo $<
	@$(CXX) $(CXXFLAGS) -w -c $< -o $@
$(BUILD)/third_party/sqlite/sqlite3.c.o: $(TP)/sqlite/sqlite3.c
	@mkdir -p $(dir $@)
	@echo $<
	@$(CC) $(CFLAGS) $(SQLITE_FLAGS) -w -c $< -o $@
$(BUILD)/third_party/zstd/%.c.o: $(TP)/zstd/%.c
	@mkdir -p $(dir $@)
	@echo $<
	@$(CC) $(CFLAGS) -DZSTD_DISABLE_ASM -DZSTD_MULTITHREAD=0 -w -c $< -o $@
$(BUILD)/third_party/%.c.o: $(TP)/%.c
	@mkdir -p $(dir $@)
	@echo $<
	@$(CC) $(CFLAGS) -w -c $< -o $@

$(TARGET).elf: $(OBJS) $(BRIDGE)
	@echo linking $@
	@$(CXX) $(LDFLAGS) $(OBJS) $(LIBS) -o $@

$(TARGET).smdh: icon.png
	@$(TOOLS)/smdhtool --create "$(APP_TITLE)" "$(APP_DESC)" "$(APP_AUTHOR)" icon.png $@

$(TARGET).3dsx: $(TARGET).elf $(TARGET).smdh $(shell find romfs -type f)
	@$(TOOLS)/3dsxtool $(TARGET).elf $@ --smdh=$(TARGET).smdh --romfs=romfs
	@echo built $@

-include $(OBJS:.o=.d)

clean:
	rm -rf build build-selftest build-anki build-anki-selftest *.elf *.3dsx *.smdh *.cia

.PHONY: all clean selftest anki anki-selftest anki-bridge-check cia
