# pixelado-retro: the frontend, built into one program with one libretro core (a static archive).
#   make SYS=gba NAME=gpsp CORE_LIB=/path/to/gpsp_libretro.a VERSION=0.1.0   # -> build/pixelado-core-gpsp
#   make fake                                                          # the frontend with tests/fake_core.c
#   make test                                                          # the link's loopback test (two processes) and the rest (including the linked audio trace)
# SYS is the system (ds, gba, snes: it names the settings file and the Party's room); NAME is the
# core's own name (the program it builds: pixelado-core-<name>).
# On Linux the handheld's parts (KMS, ALSA, evdev) are in by default; elsewhere (a Mac) only the null ones:
#   KMS=0 ALSA=0 EVDEV=0 turn them off. DRM_CFLAGS/DRM_LIBS for a cross build (pkg-config otherwise).
# FBDEV=1 adds the raw framebuffer backend (muOS on the H700; look at gpsp's build/release-build.sh).
# MUOS=1 builds for muOS (muOS-Keys' button order, Home = BTN_MODE, L3 not Home, ALSA default under /run).
CC ?= cc
SYS ?= retro
NAME ?= $(SYS)
PX_CORE ?= $(NAME)
VERSION ?= 0.0.0
OUT ?= build
CORE_LIB ?=
DEFAULT_OPTIONS ?=
OPT ?= -O2
UNAME := $(shell uname -s)
ifeq ($(UNAME),Linux)
KMS ?= 1
ALSA ?= 1
EVDEV ?= 1
else
KMS ?= 0
ALSA ?= 0
EVDEV ?= 0
endif

# the core's px_link_mode (--link-query): src/link_<sys>.c, when there is one for the system (gba: gpSP's answer)
LINK_SRC := $(wildcard src/link_$(SYS).c)
SRC := src/main.c src/core.c src/video.c src/audio.c src/input.c src/link.c src/card.c src/system.c src/log.c \
       ../common/src/line.c ../common/src/fdq.c ../common/src/partyctl.c ../common/src/roomctl.c ../common/src/hud.c ../common/src/toast.c ../common/src/panel.c \
       src/states.c src/autolink.c src/ffsound.c src/cable_tune.c \
       $(LINK_SRC)
HDR := $(wildcard src/*.h include/*.h ../common/include/pixelado/*.h)
# (CFLAGS and LDFLAGS are the caller's, added after ours)
CFLAGS ?=
PXFLAGS = $(OPT) -std=c99 -D_POSIX_C_SOURCE=200809L -D_DEFAULT_SOURCE -D_DARWIN_C_SOURCE -Wall -Wextra \
          -Wno-unused-parameter -Wno-missing-field-initializers -Iinclude -I../common/include \
          -DPX_SYS='"$(SYS)"' -DPX_CORE='"$(PX_CORE)"' -DPX_VERSION='"$(VERSION)"' -DPX_DEFAULT_OPTIONS='"$(DEFAULT_OPTIONS)"' \
          -ffile-prefix-map=$(CURDIR)/=retro/ -ffile-prefix-map=$(abspath $(CURDIR)/..)/=
LDFLAGS ?=
ifeq ($(UNAME),Darwin)
# (a Mac, for the tests: the optional hooks of a core, declared weak, resolve to none at run time as on Linux)
LDFLAGS += -Wl,-undefined,dynamic_lookup
endif
LIBS := -lm -lpthread
ifeq ($(KMS),1)
DRM_CFLAGS ?= $(shell pkg-config --cflags libdrm 2>/dev/null)
DRM_LIBS ?= -ldrm
PXFLAGS += -DPX_HAVE_KMS $(DRM_CFLAGS)
LIBS += $(DRM_LIBS)
endif
ifeq ($(ALSA),1)
PXFLAGS += -DPX_HAVE_ALSA
LIBS += -lasound
endif
ifeq ($(EVDEV),1)
PXFLAGS += -DPX_HAVE_EVDEV
endif
FBDEV ?= 0
MUOS ?= 0
ifeq ($(FBDEV),1)
PXFLAGS += -DPX_HAVE_FBDEV
endif
ifeq ($(MUOS),1)
PXFLAGS += -DPX_MUOS
endif

.PHONY: all fake test clean
all: $(OUT)/pixelado-core-$(NAME)

$(OUT)/pixelado-core-$(NAME): $(SRC) $(HDR) $(CORE_LIB)
	@test -n "$(CORE_LIB)" || { echo "CORE_LIB: the libretro core's static archive" >&2; exit 1; }
	@mkdir -p $(OUT)
	$(CC) $(PXFLAGS) $(CFLAGS) $(LDFLAGS) -o $@ $(SRC) $(CORE_LIB) $(LIBS)

fake: $(OUT)/pixelado-core-fake
$(OUT)/pixelado-core-fake: SYS = fake
$(OUT)/pixelado-core-fake: NAME = fake
$(OUT)/pixelado-core-fake: $(SRC) $(HDR) tests/fake_core.c
	@mkdir -p $(OUT)
	$(CC) $(PXFLAGS) $(CFLAGS) $(LDFLAGS) -o $@ $(SRC) tests/fake_core.c $(LIBS)

test: $(OUT)/pixelado-core-fake $(OUT)/audio_test $(OUT)/states_test $(OUT)/autolink_test $(OUT)/ffsound_test $(OUT)/cable_tune_test
	$(OUT)/ffsound_test
	$(OUT)/cable_tune_test
	sh tests/loopback.sh $(OUT)/pixelado-core-fake
	sh tests/scale.sh $(OUT)/pixelado-core-fake
	sh tests/toast.sh $(OUT)/pixelado-core-fake
	sh tests/panel.sh $(OUT)/pixelado-core-fake
	sh tests/pace.sh $(OUT)/pixelado-core-fake
	sh tests/link_query.sh $(OUT)/pixelado-core-fake
	sh tests/ff.sh $(OUT)/pixelado-core-fake
	python3 tests/pixels.py $(OUT)/pixelado-core-fake
	$(OUT)/audio_test
	$(OUT)/states_test
	$(OUT)/autolink_test
	sh tests/auto.sh $(OUT)/pixelado-core-fake

$(OUT)/states_test: src/states.c tests/states_test.c $(HDR)
	@mkdir -p $(OUT)
	$(CC) $(PXFLAGS) $(CFLAGS) $(LDFLAGS) -Isrc -o $@ src/states.c tests/states_test.c $(LIBS)

$(OUT)/autolink_test: src/autolink.c tests/autolink_test.c $(HDR)
	@mkdir -p $(OUT)
	$(CC) $(PXFLAGS) $(CFLAGS) $(LDFLAGS) -Isrc -o $@ src/autolink.c tests/autolink_test.c $(LIBS)

$(OUT)/ffsound_test: src/ffsound.c tests/ffsound_test.c src/ffsound.h
	@mkdir -p $(OUT)
	$(CC) $(PXFLAGS) $(CFLAGS) $(LDFLAGS) -Isrc -o $@ src/ffsound.c tests/ffsound_test.c $(LIBS)

$(OUT)/cable_tune_test: src/cable_tune.c src/cable_tune.h tests/cable_tune_test.c
	@mkdir -p $(OUT)
	$(CC) $(PXFLAGS) -Isrc -o $@ src/cable_tune.c tests/cable_tune_test.c $(LIBS)

$(OUT)/audio_test: src/audio.c src/log.c tests/audio_test.c $(HDR)
	@mkdir -p $(OUT)
	$(CC) $(PXFLAGS) $(CFLAGS) $(LDFLAGS) -Isrc -o $@ src/audio.c src/log.c tests/audio_test.c $(LIBS)

clean:
	rm -rf $(OUT)
