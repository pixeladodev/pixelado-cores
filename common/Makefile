# What the cores share with Pixelado Party, as a small C library (C99, POSIX). The cores build these sources into
# themselves (retro/ does); this Makefile only runs the tests on a computer:
#   make -C common test
CC ?= cc
CFLAGS ?= -O2 -g
CFLAGS += -std=c99 -D_POSIX_C_SOURCE=200809L -D_DEFAULT_SOURCE -D_DARWIN_C_SOURCE -Wall -Wextra -Wno-unused-parameter -Iinclude
SRC := src/line.c src/fdq.c src/partyctl.c src/roomctl.c src/toast.c src/panel.c
OUT ?= build
LDLIBS ?= -lpthread

.PHONY: test clean hud-font
test: $(OUT)/test_partyctl $(OUT)/test_hud $(OUT)/test_toast $(OUT)/test_panel
	$(OUT)/test_partyctl
	$(OUT)/test_hud $(HUD_OUT)
	$(OUT)/test_toast
	$(OUT)/test_panel
	sh tests/vendored.sh $(VENDORED)

$(OUT)/test_partyctl: tests/test_partyctl.c $(SRC) include/pixelado/*.h
	@mkdir -p $(OUT)
	$(CC) $(CFLAGS) -o $@ tests/test_partyctl.c $(SRC) $(LDLIBS)

# the HUD's pictures (PPM) go to HUD_OUT when given (make test HUD_OUT=dir); the check alone otherwise
HUD_OUT ?= -
HUD_SRC := src/hud.c

$(OUT)/test_hud: tests/test_hud.c $(HUD_SRC) src/hud_font.h include/pixelado/hud.h
	@mkdir -p $(OUT)
	$(CC) $(CFLAGS) -o $@ tests/test_hud.c $(HUD_SRC)

$(OUT)/test_toast: tests/test_toast.c $(SRC) include/pixelado/*.h
	@mkdir -p $(OUT)
	$(CC) $(CFLAGS) -o $@ tests/test_toast.c $(SRC) $(LDLIBS)

$(OUT)/test_panel: tests/test_panel.c $(SRC) include/pixelado/*.h
	@mkdir -p $(OUT)
	$(CC) $(CFLAGS) -o $@ tests/test_panel.c $(SRC) $(LDLIBS)

# the HUD's font baked again from Pixelify Sans Medium (needs freetype: freetype-config); the table is committed.
# The font is not in this repository: make hud-font FONT=/path/to/PixelifySans-Medium.ttf
FONT ?=
hud-font:
	sh tools/gen_hud_font.sh $(FONT)

clean:
	rm -rf $(OUT)
