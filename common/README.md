# common: what the cores share with Pixelado Party

Every core runs inside Pixelado Party the same way: Party starts it as a child process, already in the room's game,
hands it a channel, and draws the in-game menu itself. This folder is that contract, and the C code that implements
the core's side of it.

| File | What |
|---|---|
| `include/pixelado/partyctl.h`, `src/partyctl.c` | the channel with Party and the screen handover (PXF1 frames in a memfd) |
| `include/pixelado/roomctl.h`, `src/roomctl.c` | the room's local socket: `SESSION`, `GAME`, `END` |
| `include/pixelado/line.h`, `src/line.c` | the lines both speak (`VERB key=value`, `%XX` escapes) |
| `include/pixelado/fdq.h`, `src/fdq.c` | the fds that ride on the channel's lines (SCM_RIGHTS): received close-on-exec, each taken with its line |
| `include/pixelado/toast.h`, `src/toast.c` | Party's floating notices: the image from an fd, the stack, expiry, the geometry and the drawing (PA-NOTICE-007) |
| `include/pixelado/panel.h`, `src/panel.c` | Party's picture for a core's second panel: the image from an fd, the one picture held, its validation (PA-GAME-031) |
| `include/pixelado/hud.h`, `src/hud.c`, `src/hud_font.h` | Pixelado's HUD: the system and frame rate chips (`pxhud_*`) |
| `tests/test_partyctl.c` | a scripted Party and room against the code above: `make -C common test` |
| `tests/test_hud.c` | the HUD's chips, scales and geometry |
| `tests/test_toast.c` | the toast queue (every rejection of the image contract, geometry, blend, fd leaks) and the channel's TOAST_IMG path over a socketpair |
| `tests/test_panel.c` | the second panel's picture (every rejection, replace, clear, fd leaks) and the channel's PANEL_IMG/LINKST path over a socketpair |
| `tests/vendored.sh` | the DS core's byte copies of `toast.{c,h}`, `fdq.{c,h}`, `hud.{c,h}` are identical to these (`make -C common test VENDORED=<DS src/pixelado>`) |

C99 and POSIX, no other dependency. `retro/` (the GBA core, later SNES) builds these sources into its program. The DS
core keeps its own C++ copy for now (`cores/nds/bananads/patches/bananads/0008-…`: `partyctl.{h,cpp}`, and `0006-…`: `roomctl.cpp`):
the same lines and timings, written into BananaDS's frontend before this folder existed. Moving it onto `common/`
means a new layer on BananaDS and a new DS release, so it waits for the next DS change. Its HUD, toast and fd modules
are the byte copies of `hud.{c,h}`, `toast.{c,h}`, `fdq.{c,h}` (patches `0017-…` and `0036-…`), which
`tests/vendored.sh` keeps identical.

## How Party runs a core

```
pixelado-core-<sys> [--room host --room-players N | --room join --room-addr IP] [--room-port P] [--player N]
                    [--nickname NAME] [--party-fd FD] [--room-ctl SOCK] [--room-game GID] [core options] ROM
```

- **A process of its own**, never loaded into Party (no `dlopen`, no linking): Party and the cores are separate
  programs that talk through the lines below, so each keeps its own licence.
- **Already in the game:** the room has picked the game, the host and the seats. The host's core listens, the guests'
  cores connect to it; the core says so on the room's socket (`SESSION state=listening|connected|failed|lost`).
- **The channel** is one end of a `socketpair(AF_UNIX, SOCK_STREAM)` on a file descriptor Party names (`--party-fd 3`,
  `--set party.fd=3` for the DS core, or `PIXELADO_PARTY_FD=3`). Without it the core plays as a standalone emulator,
  with its own menu (the DS core) or its own pause card (the retro cores).
- **The screen:** Party lets go of DRM master before starting the core; the core takes it at once.
- **Exit codes:** 0 the player quit, 10 the room ended the game (`END`), 11 no session (couldn't join), 12 the session
  was lost, anything else an error.

## The channel with Party

Lines of `VERB key=value ...`, one per `\n`, values with the bytes under 0x21, `%`, `=` and 0x7F as `%XX`.

| Message | Direction | What |
|---|---|---|
| `HELLO role=engine engine=<sys> proto=1 pid= caps=pause-own,screen,live-menu[,toast-image] resume= gid= title=` | core → Party | who it is, the game's name (an old core has no `live-menu` cap; `toast-image` only where the core can show the notices) |
| `OPT key=volume\|brightness type=int value= min= max=`, `OPT key=fps type=bool value=`, `OPT key=screen.scale type=enum value=0\|1\|2 choices=integer,fit,stretch` (the retro cores; the value is the index), `OPTS_END` | core → Party | the settings Party's menu shows |
| `LAN have= mode= state= np= max= lock= addr= msg= ...`, `LANP name= host= me= ping= hold=`, `LAN_END` | core → Party | the multiplayer session, for the menu's card and its multiplayer page |
| `HOLD n= names=` | core → Party | who holds the group's pause (names separated by `\n`) |
| `SCREEN state=released reason=menu\|hold [live=1] seq=` (+ the frame's fd) | core → Party | the screen let go of; `live=1` (with `reason=menu`) is the live menu below |
| `SCREEN state=taken\|failed\|give\|want` | both | the handover (below) |
| `CMD op=set key= value=`, `CMD op=lan mode= players= addr=`, `CMD op=quit`, `CMD op=resume` | Party → core | what the player chose; answered `OK op=…` or `ERR op=… msg=…` |
| `HOLD state=on\|off` | Party → core | the player opened (or closed) Party's menu while Party already had the screen (never in a live menu) |
| `SOUND id=move\|select\|back` | Party → core | the menu's sounds, on the core's audio device |
| `PING t=` / `PONG t=` | both | every 2 s while Party has the screen |
| `TOAST_IMG seq= w= h= ttl_ms=` (+ an fd on its first byte) | Party → core | a floating notice as an image (below); no answer |
| `TOAST_CLEAR` | Party → core | every notice goes at once |
| `PANEL w= h=` | core → Party | the second panel's size, right after the HELLO (and again when it changes); only with the `panel-image` cap (below) |
| `PANEL_IMG seq= w= h=` (+ an fd on its first byte) | Party → core | Party's picture for the second panel, at the PANEL size (below); no answer |
| `PANEL_CLEAR` | Party → core | back to the core's own card on the second panel |
| `LINKST state=connecting\|waiting\|linked\|lost\|failed players=` | core → Party | the link's state for Party's second panel, once at the start (with a link) and at every change; distinct from autodiscovery's `LINK` |

## Floating notices (PA-NOTICE-007, PA-NOTICE-006)

Party draws each notice with its own UI kit and sends it as an image. The fd is a memfd (an unlinked file on macOS)
holding a 32-byte little-endian header and then the pixels: `0 "PXT1"`, `4` header size (32), `8` seq, `12` w, `16` h,
`20` stride (w·4), `24` fourcc `AR24`, `28` 0; then h rows of w 32-bit ARGB8888 pixels, **premultiplied**, opaque where
the notice is. `seq` must match in the line and in the header; that is how an fd is known to belong to its line.

The core reads it with `pread()` into its own heap memory and closes the fd at once (it never maps Party's memory).
Limits, and anything else is dropped with one log line (the game goes on): `1 <= w <= 1024`, `1 <= h <= 128`, both not
larger than the panel, `stride == w*4`, fourcc `AR24`, header size 32, every byte present, a regular file (not a pipe),
r, g, b at most a (clamped, not rejected). `ttl_ms` is clamped to 500..12000; 0 or missing is 4000. An fd on a line that
is not an image, a second fd for a line, or more than four fds waiting: closed. The fds are taken with the line they
arrived with (`pxfdq`), and every fd is closed when the channel closes.

The stack holds three: the newest at the bottom, a fourth hides the oldest at once, each leaves at its own time on the
core's monotonic clock. Party hanging or the channel closing changes nothing: the notices up leave on their time. Place:
bottom-left of the panel that shows them (margin 6 px, gap 4 px, both doubled from 960 px wide), an image at its own
size, clipped on the right. `pxtoast_draw` / `pxtoast_draw_overlay` draw it; `pxtoast_rows` is the height the stack
needs (the rgb565 path); `pxtoast_changes` moves when the stack changes (a redraw is due). The queue has its own mutex:
the channel's reader and the presenter's draw may run on different threads. A queue is never copied.

Measurement: each presented frame calls `pxtoast_frame()`. When the stack empties after a notice, one line is logged:
`[toast] with: frames= interval_us avg= max= draw_us avg= max=; without: frames= interval_us avg= max=` (the "without" stretch
is the last up to 600 frames before the notice). Nothing is logged if no notice ever came.

## The second panel (PA-GAME-031)

On a two-screen handheld a GBA game takes one panel and Party draws the other with its own kit, handing the
picture to the core as it does a toast. A core offers it only where it has a second panel to show (KMS with two
panels; never fbdev/muOS or one panel): it calls `px_party_set_panel(1, w, h)` before `px_party_open`, HELLO then
carries `caps=panel-image` and a `PANEL w= h=` line follows (again when the size changes). A core that offers
nothing (the default) sends no cap and no PANEL line and behaves exactly as before. The fd holds a 32-byte
little-endian header and then the pixels: `0 "PXP1"`, `4` header size (32), `8` seq, `12` w, `16` h, `20` stride
(w·4), `24` fourcc `XR24`, `28` 0; then h rows of w 32-bit XRGB8888 pixels — the PANEL size exactly, the header's
seq matching the line's. The core reads it with `pread()` into its own heap and closes the fd at once (never
mapping Party's memory); anything else is dropped with one log line and the previous picture stays. One picture
is held (a newer replaces it; `PANEL_CLEAR` takes it away); there is no answer and no time to live.

The core presents it from its presenter thread, so the game's frame never waits for the read or the copy to the
scanout buffer. The core's own card still shows until the first picture, after `PANEL_CLEAR`, when the channel
closes or Party has gone (the picture goes with the channel), with no Party, and while the core shows its own
pause without Party; when Party gives the screen back the last picture is put up again. While a picture is up
the card stops drawing its FPS counter. `LINKST` (above) tells Party the link state the picture's card may show;
autodiscovery's `LINK state=on|off name=` is unchanged.

## The screen handover (Linux, KMS)

1. The player opens the menu, or another player's menu pauses the group. The core stops at the end of the frame,
   writes both panels into a sealed `memfd` (`PXF1`: header of 128 bytes, the number of screens, then each one's
   output, width, height, stride, `XR24` format and offset; little endian), lets go of DRM master and sends
   `SCREEN state=released` with the memfd (`SCM_RIGHTS`) the first time and whenever its size changes.
2. Party takes DRM master, copies the frame, answers `SCREEN state=taken`, draws its menu or its "X is in the menu"
   screen over it and reads the input.
3. To give the screen back Party lets go of master and sends `SCREEN state=give`; the core takes master, repaints,
   answers `SCREEN state=taken` and resumes.
4. While another player holds the group the core keeps the screen with Party; when nobody holds it any more it sends
   `SCREEN state=want` and Party gives it back.
5. No `taken` within 1 s, Party silent for 6 s, or the channel closed: the core takes the screen back and opens its
   own menu. A menu button held 3 s while Party has the screen quits the game (Party may have hung with it).

On Android there is no DRM: the core draws into a `Surface` Party lends it, from a process of its own, with the same
lines over a socket.

## The live menu (PA-GAME-016)

In an active room session (the room's host/guest link is up, or the DS core's local wireless session is on) the
player's own menu does not pause the game. The core offers `caps=live-menu`, writes the frame and sends
`SCREEN state=released reason=menu live=1` **without** a `HOLD` line; Party takes the screen and draws its menu as
usual. The core keeps emulating at its own rate with neutral input (the game sees no buttons) and its audio ducked,
and its network link keeps running. `px_party_live_poll()` (or the C++ `party_live_poll()`) is called once a frame
and never blocks: Party's `CMD`/`SOUND`/`PING` are done as in the paused menu. When Party closes the menu it sends
`SCREEN state=give`; the core takes the screen back, repaints, answers `SCREEN state=taken`, and restores input and
audio. A quit from Party's menu is `CMD op=quit`; `SCREEN failed` or a silent Party falls back to the core's own
paused menu. A core without `caps=live-menu` (or a solo game) keeps the paused handover and the group's pause above.
`px_party_poll()` reads the channel without blocking between handovers, so `SOUND`, `PING` and future lines are
never left unread while a game runs.

## The group's pause

Every core pauses the whole group itself (`caps=pause-own`): Party only draws. The DS core does it with melonDS's
local wireless (`Cmd_Hold`); the retro cores with a `HOLD` message on their own link between the handhelds
(`retro/README.md`), so the link never times out while one side is paused: no frame runs anywhere until every menu is
closed.

## The room's socket

`--room-ctl SOCK` (`--set room.ctl=` for the DS core): the core connects to `party-room`'s socket and says
`HELLO role=engine engine=<sys> proto=1 gid= caps=pause-own`, then `SESSION state=listening` (the host, once it
listens), `SESSION state=connected` (a guest, once in the host's session), `SESSION state=failed|lost reason=`, and
`GAME state=ended reason=quit|end|error` as it exits. `END` from the room ends the game (exit code 10).

## Autodiscovery (PA-EMU-026)

A core with autodiscovery sends `LINK state=on name=<peer>` when its link starts being used (plugged, with a
peer, and the game using it) and `LINK state=off name=` when that stops, once per change, so Party can say who
linked and who left. `name` carries the line escapes above. The discovery itself (UDP beacons, who hosts) is
the core's own business (`retro/src/autolink.c`); the DS core's is its LAN sessions.

## Pixelado's HUD

`pxhud_*` draws the frame rate chip and, when chosen, the CPU, GPU and battery chips in the brand's baked font
(`src/hud_font.h`): across the top of the game picture on KMS (`pxhud_draw_band`), or in the panel's top-right corner
on fbdev (`pxhud_draw_corner`). The cores send `OPT key=hud type=bool` and accept `CMD op=set key=hud value=0|1`; the
choice is saved as `hud=on|off` in the core's settings file. It replaces the old FPS counter while it is on.

A core that can draw the extra chips adds `hud-items` to its HELLO's `caps=` (with `px_party_set_hud_items(1)` in the
retro cores, `party_set_hud_items` in the DS core). Party then sends these `CMD op=set key=<k> value=<int>` lines —
only to a core that said so, right after the HELLO and whenever they change, through the same `opt_set` as every other
setting, dots in the key and negative values included:

| Key | Value | What |
|---|---|---|
| `hud.items` | bits: 1 FPS, 2 CPU, 4 GPU, 8 battery | which chips are shown; until it arrives, `1` (FPS alone, the HUD of before) |
| `hud.column` | 0\|1 | 0 a row, 1 a column; until it arrives, 0 |
| `hud.cpu`, `hud.gpu`, `hud.bat` | whole units (degrees C), or `-1` unknown | sent every 2 s by Party, only when they change, and only while the HUD is on and that item is chosen |

The core never reads sensors and never saves any of these keys: Party keeps them and sends `hud.items` and
`hud.column` right after the HELLO. A chip whose value is unknown (`-1`, or never received) is not drawn — except the
frame rate, which keeps its "— FPS" dash, so `hud.items=1` is the picture of before, byte for byte.

Drawing (`pxhud_draw_band` / `pxhud_draw_corner`, chips as before: plate, 13 px font, 4 px apart at 1x): a row, right
aligned, left to right CPU GPU BAT FPS (the FPS stays where it always was; a chip that does not fit at the left is
dropped, the CPU reached last, fitting from the right: FPS, BAT, GPU, CPU). A column, right aligned, from the top:
FPS CPU GPU BAT; without the FPS the next chip takes the top. Text: `CPU 62°`, `GPU 57°`, `BAT 31°`, `60 FPS`. Ink of a
temperature: CPU and GPU muted below 70, a warning from 70, bad from 80; the battery muted below 42, a warning from
42, bad from 48 (`pxhud_temp_tone`, `pxhud_bat_tone`). `pxhud_band_rows(panel_w, h, items, column)` tells the rows the
chosen items need (a row: one chip; a column: one per item, with the gaps), which the callers use to size the overlay
plane or the dirty band.

## `--link-query`: the link mode of a game code

Party asks a core, before it starts a game, what link mode a cartridge with a game code gets (for the GBA, the mode
`gpsp_serial=auto` gives it), so that a room can tell which members can link. It is the core's first argument only,
and the core does nothing else:

```
pixelado-core-<sys> --link-query CODE [CODE ...]     1 to 256 codes
```

```
LINKQ proto=1 core=gpsp version=<the core's version>
LINK code=BPRE mode=rfu
LINK code=A%20B mode=none
LINK_END n=2
```

- **Stdout only**, exit 0: no display, sound, input, file or network is touched, and nothing is printed to stderr.
- One `LINK` line per code, in the order asked. The code and the version are written with the line escapes above.
  `mode` is `none`, `rfu`, `mul_poke`, `mul_aw1`, `mul_aw2`, or (GBA only) `cable2`/`cable4`: the real-time link
  cable (patch 0002) for a small list of games gpSP has no mode of its own for, by their first 3 code letters,
  taking 2 consoles (`cable2`) or up to 4 (`cable4`); `gpsp_serial=auto` is unchanged (the cable is forced by the
  room with `gpsp_serial=cable`). A Party that does not know `cable2`/`cable4` rejects the answer as unanswered:
  the game gets no tag and is not disabled (PA-ROOM-026), which is the compatible behaviour for an unknown mode.
  A code that is not 4 characters of `[A-Z0-9]` is `none`.
- Exit 2 with nothing on stdout for a usage error (no code, more than 256 codes, or the option not first).
- A core without it answers `unknown option` and exits non-zero: Party treats that as **unknown**, never as `none`.

The frontend (`retro/src/main.c`) does the parsing and the output; the mode comes from the core's `px_link_mode`
(`retro/src/px.h`), in `retro/src/link_<sys>.c` for each system (the GBA's: gpSP's `gamepak_code_serial_mode`, our patch
`cores/gba/gpsp/patches/0001-…`). The fake core (`retro/tests/fake_core.c`) answers `TSTR` rfu and `TSTP` mul_poke.

## The GBA core in Pixelado Party (integration)

What Party needs to run `pixelado-core-gpsp` (`cores/gba/gpsp/`), the same way it runs the DS core. Party-side changes,
nothing in the core:

**1. The package (`build/fetch-cores.sh`, `manifest`).** A second core in the app's package, as the DS one:

```
cores/gba/pixelado-core-gpsp   the engine (0755)
cores/gba/manifest            version=, binary_sha=, binary_sha_muos=
cores/gba/LICENSE, NOTICE     GPL-3 and the credits (gpSP is GPL-2.0-or-later)
cores/gba/SOURCE              "pixelado-core-gpsp <ver>" and the tree: .../pixelado-cores/tree/gpsp-v<ver>
```

Party's `manifest`: `core_gpsp_repo=pixeladodev/pixelado-cores`, `core_gpsp_version=<version>`,
`core_gpsp_sha=<cores/gba/gpsp/manifest's binary_sha>`. `fetch-cores.sh` copies `../pixelado-cores/cores/gba/gpsp/dist/pixelado-core-gpsp`
when it is there (with `cores/gba/gpsp/manifest`, `LICENSE`, `NOTICE`, and writes `SOURCE`), else downloads the release asset
`pixelado-core-gpsp-<ver>.zip` (tag `gpsp-v<ver>`) and checks the binary against `core_gpsp_sha`. No scripts go with it:
`run-engine.sh` runs the binary itself. `common.sh`: `CORE_GBA=$APP/cores/gba/pixelado-core-gpsp`.

**2. Settings > Emuladores and the library.** GBA is "included" when `cores/gba/pixelado-core-gpsp` is in the package,
on by default; off, it leaves the L2/R2 cycle as DS does. The room's `HELLO`/`MEMBER` say `emu=nds,gba` and
`eng.gba=<version>`. The GBA catalogue: `.gba` files and `.zip` files with a `.gba` inside, from BananaOS's GBA ROM
folder; keys `gba:<CRC32 of the ROM>` (ROOM-PROTOCOL §10.1; the `gba:?<file>` placeholder keys go). A GBA room seats
2 to 4 (`max=4`); no Download Play or multicart modes.

**3. The room (`party-room`).** `PICK`/`ROOM`/`BEACON` carry `sys=gba`. `LAUNCH` for a GBA game: `gp=7067` (the GBA
link's port, ROOM-PROTOCOL §4: 7067–7069 are retro/'s), `player=` each seat's index in the game (0 the host, then
1, 2, 3 in seat order: the core asks the host for that index as its link id), `nplayers=`. The host's core says
`SESSION state=listening` as soon as it listens (no waiting for guests); a guest's core tries the host for 15 s, then
says `connected` or `failed` (and exits 11). `launch.env` gains `PLAYER` (already written) and `ROOM_PORT=7067`.
`launch.env` also gains `GBA_SERIAL=` (empty, `mul_poke` for a Ruby/Sapphire cable session, `cable` for a
real-time cable session), passed to every member as `--option gpsp_serial=<value>` when set (it must be the same
on all), to force a link mode (e.g. FireRed with Ruby over the cable protocol).

**4. `run-engine.sh` for `SYS=gba`** (and a `.gba`/`.zip` played alone from the library):

```sh
EMU=$CORE_GBA SAVES=/data/saves/gba            # BananaOS's one GBA save folder (RetroArch, BananaFront: <game>.srm)
[ -x /usr/libexec/banana/saves-flat ] && /usr/libexec/banana/saves-flat   # (a card's per-core folders, as BananaFront)
set -- --save-dir "$SAVES" --system-dir /data/bios --log "$LOGF"         # (gba_bios.bin there is used; else gpSP's own)
[ "$ROLE" = host ] && set -- "$@" --room host --room-players "$NPLAYERS" --room-port "${PORT:-7067}"
[ "$ROLE" = join ] && set -- "$@" --room join --room-addr "$ADDR" --room-port "${PORT:-7067}" --player "$PLAYER"
[ -n "$NICK" ] && set -- "$@" --nickname "$NICK"
[ -n "$CTL" ] && set -- "$@" --room-ctl "$CTL" --room-game "$GID"
case ${PIXELADO_PARTY_FD:-} in [0-9]*) set -- "$@" --party-fd "$PIXELADO_PARTY_FD" ;; esac
# a .zip: unpacked to a temporary folder as for DS (the .gba inside), and the save keeps the archive's name:
set -- "$@" --save-name "$(basename "${ORIG_ROM%.*}")" --title "<the library's title>"
export BANANADS_TOP=${BANANA_TOP:-DSI-2}       # the top panel's connector: the game goes there, the card below
"$EMU" "$@" "$ROM" &                           # then the same pid, game.pid, engine.pid and exit code handling
```

The DS-only parts stay DS-only: `nds-saves`, `core-ds.env`, the `BANANADS_*` settings, `mp_lan_set`, `@firmware`.
`banana-perf` with `[gba]`'s `perf` from `systems.conf` (BananaOS's own GBA profile) instead of `superdrastic`.

**5. During the game.** Nothing new: `HELLO engine=gba caps=pause-own,screen`, the same handover, `OPT` volume,
brightness and FPS (the FPS goes on the card, the second panel). The `LAN` lines describe the link (`mode=1` host,
`mode=2` guest, `state=2` ready, the players with their pings and who holds the pause) with `lock=1`: the
multiplayer page shows the session and offers no changes (`CMD op=lan` is answered `ERR … msg=unsupported`).
`SOUND` plays Party's menu sounds on the core's ALSA device. When the host quits, the guests' link drops (their game
shows its own link error) and the room sends `END` as for DS.

**6. On a computer** (Party's preview, tests): `--video null --audio null --input none` runs the core headless.
