# pixelado-core-gpsp at run time

## The package

`pixelado-core-gpsp-<version>.zip`, everything under `pixelado-core-gpsp/`:

| File | What |
|---|---|
| `pixelado-core-gpsp` | the engine: aarch64, glibc, libdrm and alsa-lib from the system (BananaOS has them) |
| `manifest` | `version=`, `binary_sha=`, `binary_sha_muos=` |
| `LICENSE`, `NOTICE` | GPL-3; the credits (gpSP GPL-2.0-or-later, libretro.h MIT) |
| `SOURCE` | the version and where its source is (tag `gpsp-v<version>`: `cores/gba/gpsp/`, `retro/`, `common/`) |

No BIOS is needed: gpSP has its own. A `gba_bios.bin` in `--system-dir` (BananaOS: `/data/bios`; muOS:
`/mnt/mmc/bios`, where Party points it) is used when it is there.

## muOS (H700: RG34XXSP, RG40XXH)

The same core built with `PIXELADO_CORE_TARGET=muos` (`dist/pixelado-core-gpsp-muos`, sha in `binary_sha_muos`),
shipped inside Pixelado Party's `.muxapp` as `cores/gba/pixelado-core-gpsp`. Party starts it as its child
(`PIXELADO_PARTY_FD`), passing
`--save-dir <app>/gba-saves`, `--system-dir /mnt/mmc/bios`, `--log <app>/logs/core-gpsp.log` and
`PIXELADO_CORE_CONFIG=<app>/gba-data`; the settings, saves and logs live in the app folder on the card.
The screen is `/dev/fb0` (XRGB8888, one panel, `PIXELADO_CORE_FB` overrides it), double buffered with
`FBIOPAN_DISPLAY` when the driver has a spare page; the mode and the frame as found go back on close.
There is no DRM/KMS master: while Party has the screen the core presents nothing. ALSA's `default` PCM is
PipeWire's plugin, so `XDG_RUNTIME_DIR` and `PIPEWIRE_RUNTIME_DIR` default to `/run`. The pad is muOS-Keys in Xbox
order (A south, B east); Home is `BTN_MODE` and L3 is not Home.

## HUD and toasts

Pixelado's HUD (the system and frame rate chips) replaces the FPS counter when Party's HUD option is on: across the
top of the game picture on KMS, or in the panel's top-right corner on muOS fbdev. The choice is kept as `hud=on|off`
in the settings file. Party's floating notices arrive as `TOAST_IMG` images on the channel, stack up to three and are
drawn bottom-left over the picture (`common/README.md`).

## What it reads and writes

| What | Where |
|---|---|
| the ROM | the last argument (a `.gba`; a `.zip` is unpacked by the launcher, Party's fbdev frontend included) |
| the save | `<save-dir>/<save-name>.srm`: BananaOS keeps every GBA core's saves in `/data/saves/gba/<game>.srm` (RetroArch, BananaFront), so the same save goes on in any of them; on muOS Party keeps them in `<app>/gba-saves/<game>.srm`. Without `--save-dir`, beside the ROM |
| the settings | `/data/pixelado-cores/cores/gba/gpsp.conf` (`PIXELADO_CORE_CONFIG`: the folder; on muOS `<app>/gba-data`): `screen.scale=fit\|integer\|stretch`, `hud=on\|off`, set from Party's menu |
| the log | `--log FILE`, else stderr |
| the screen | BananaOS: DRM master on `/dev/dri/card0` (`PIXELADO_CORE_DRI`), the two panels; muOS: `/dev/fb0` (`PIXELADO_CORE_FB`), the one panel |
| the sound | ALSA `default` (`PIXELADO_CORE_ALSA`) |
| the buttons | `/dev/input/event*`, read, never grabbed |
| the volume, the brightness | BananaOS: `/usr/libexec/banana/volume`, `/sys/class/backlight/backlight{0,1}`, `/data/banana/backlight`; muOS: the ALSA mixer (`digital volume`) and dispdbg, saved in `/opt/muos/config/settings/general/brightness` (only from Party's menu) |
| the link | TCP 7067 (`--room-port`): the host listens, the guests connect |

## Buttons

| Button | What |
|---|---|
| A, B, L, R, Start, Select, d-pad (or the left stick) | the GBA's (on muOS: A is the south button, B east: Xbox order) |
| F alone, HOME, F2 or L3 (when let go) | the menu: Party's with Party, else the pause card on the second panel (BananaOS; on muOS with Party, and no second panel, F alone opens the menu; L3 is not Home) |
| F + Start | quit |

## `--link-query`

`pixelado-core-gpsp --link-query CODE [CODE ...]` prints, on stdout and without starting anything, the link mode a
cartridge with each 4-character game code gets (`gpsp_serial=auto`), one `LINK code=… mode=…` line per code and
`LINK_END n=`; the contract is `common/README.md`. The mode is the code's `gba_over.h` entry with `FLAGS_SERIAL` (a GBA
Player entry is `none`), else the Pokemon family by its 3-letter code (`AXV`/`AXP` the cable, `BPE`/`BPR`/`BPG` the
Wireless Adapter). It is gpSP's `gamepak_code_serial_mode` (patch `patches/0001-link-mode-of-a-game-code.patch`), which
reads the table and changes no state. `tests/in-container.sh` checks it on both builds against the table.

## Exit codes

| Code | |
|---|---|
| 0 | the player quit |
| 10 | the room ended the game (`END`) |
| 11 | no session: the host didn't answer in 15 s, or refused (another core version, full) |
| 2 | an error (no display, the ROM didn't load) |

A lost link doesn't end the game: the game shows its own communication error, and the room says what to do.
