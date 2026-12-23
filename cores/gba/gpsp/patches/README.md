# gba/patches

Our changes to gpSP, as `*.patch` files applied in name order with `patch -p1` on the pinned tree
(`build/build-core.sh`). The frontend (`retro/`) does the rest.

| Patch | What |
|---|---|
| `0001-link-mode-of-a-game-code.patch` | `gamepak_code_serial_mode(code)` in `gba_memory.c` (declared in `gba_memory.h`): the serial mode `gpsp_serial=auto` gives a cartridge with a 4-character game code, from `gba_over.h`'s `FLAGS_SERIAL` entries and the Pokemon family rule. It reads the table only. `retro/src/link_gba.c` answers `pixelado-core-gpsp --link-query` with it |
