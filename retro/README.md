# retro: pixelado-retro, the minimal libretro frontend

The frontend the retro cores are built on (`pixelado-core-gpsp` today, `-snes` later). Not RetroArch: one libretro core
linked in statically, the handheld's panels, sound and buttons, the link between the handhelds, and Pixelado Party's
channel (`common/`). About 3,000 lines of C99.

| File | What |
|---|---|
| `src/main.c` | the options, the loop at the core's own rate, the pause (Party's menu or our own card), the live menu in a room session (the game goes on behind Party's menu), the exit codes |
| `src/core.c` | the libretro host: environment, options (`SET_VARIABLES`), the save RAM in a `.srm` |
| `src/video.c` | KMS: the game on one panel, scaled to fit, by a whole number or stretched, and centred, with the HUD and the toasts over it; the card — or Party's picture for the second panel, put up by the presenter thread — on the other; fbdev (`PX_HAVE_FBDEV`, muOS): the same on `/dev/fb0`, double buffered with `FBIOPAN_DISPLAY` when the driver has the room; or `null` |
| `src/audio.c` | ALSA `default` at the core's rate (BananaOS's or muOS's plug converts), non-blocking: 64 ms of buffer solo, 128 ms and a 64 ms target in a link session with the rate control on the samples; or `null`; `fake` is the tests' sink with a virtual clock |
| `src/input.c` | evdev, mapped as BananaOS maps it (muOS-Keys under `PX_MUOS`); or a script (tests) |
| `src/link.c` | libretro's netpacket interface over TCP between the handhelds, with the group's pause |
| `src/card.c` | the card on the second panel, in a 5x7 pixel font |
| `src/system.c` | the volume, brightness and menu sounds, for Party's menu (BananaOS: `banana/volume`, the two backlights; muOS under `PX_MUOS`: the ALSA mixer, dispdbg and muOS's brightness setting); the core's own settings file |
| `include/libretro.h` | libretro's API header (MIT, the RetroArch team) |
| `tests/` | a fake core, the link's loopback test, the Party and room test, the pixel test (old and new output), and `audio_test.c` (the linked audio trace on the fake sink) |

## On the handhelds

- **Picture:** DRM master on the card with the two DSI panels (the top one is `BANANADS_TOP`'s connector, `DSI-2` on
  the RG DS, as BananaDS finds it). The game goes on the top panel (`--screen bottom` for the other), centred and scaled by the
  setting `screen.scale`: `fit` (the default) is the largest size that keeps the game's aspect ratio (a GBA's 3:2 is
  640x426 on the RG DS's 640x480, 1024x682 on the RG DS Plus's 1024x768); `integer` the largest whole number (2x and
  4x, with borders); `stretch` the whole panel, the aspect ratio not kept (a GBA's 3:2 is 640x480 on the RG DS; on a
  720x480 panel fit, integer and stretch are the same picture). All are nearest-neighbour, each source pixel taken from the middle of the destination's, so the
  pixels are spread as evenly as the ratio allows and pixel art stays crisp (software, no plane scaler). Party's menu
  changes it live (`OPT key=screen.scale type=enum value=0|1|2 choices=integer,fit,stretch`, `CMD op=set key=screen.scale
  value=integer|fit|stretch|0|1|2`; a number is the index, an unknown value is fit), and the choice is kept for the next game in `/data/pixelado-cores/<sys>.conf`
  (`PIXELADO_CORE_CONFIG`: the folder), per core.
  Three dumb buffers and page flips: the newest frame waits for the next flip. The other panel shows a card: the game,
  the player, the link, the pause. The presenter thread renders the newest frame, the HUD and the toasts into a cached
  shadow and owns the three buffers, the page flips and their events, so the emu loop only copies the frame and goes
  on (a frame not shown yet is dropped if the thread is behind). Each output row is built once in a cached line and
  copied to every row that repeats it; the write-combined dumb buffer is never read back. While Party has the screen
  the thread is dropped (it does no KMS ioctl until the screen is taken back); repaint is the thread's full modeset.
  The other panel's card copy, the scale and frame-size changes, grabs/dumps and close wait for the presenter to be
  idle.
- **Pace:** the core's own rate (the GBA's 59.7275 Hz), each frame on an absolute deadline, nudged by at most 0.5%
  to keep the sound buffer near 40 ms; the 60 Hz panels show a frame twice every ~4 s. In a link session the pace is
  the session's (the host's), and the sound follows it by resampling, not the frame period. A real-time cable guest
  (gpSP's `serial_cable.c`) runs each frame when the host starts its next one, using the core's next-frame time and
  ignoring a late tick that would repeat a frame already run. `--stats` reports the presenter's video time, the
  loop's own video call, the audio counters and the sound samples per real second.
- **Sound:** ALSA `default` at the core's rate (the GBA core asks gpSP for 32768 Hz), stereo. Solo it is today's
  behaviour: 64 ms of buffer, a 40 ms target, ±0.5% frame-period nudge. In a link session (host listing or joined, a
  guest connected or connecting) it is 128 ms of buffer with a 64 ms target, set at open if the role is known and
  reopened quietly when a session starts or ends; each frame's sound is resampled by a ratio from the fill (linear
  interpolation with the phase kept between frames), at most ±0.5% normally and up to ±2% when the fill is under
  half or over 1.5× the target. An underrun prepares, prefills to the target with silence and fades the first 5 ms
  in; a write that does not fit is shortened with a crossfade instead of cutting its tail. Counters of underruns,
  shortened writes and the fill's min/avg/max are in each `--stats` line, and a link session logs
  `[audio] session: N underruns, M shortened, fill A/B/C ms (min/avg/max)` when it ends.
- **Buttons:** every pad and keyboard under `/dev/input`, read, never grabbed. A east and B south (Nintendo layout),
  X, Y, L, R, Start, Select, the d-pad, the hat and the left stick as the d-pad. F + Start quits; F alone, HOME, F2 or
  L3 open the menu when let go (and only if pressed while the game had the screen; not L3 when it is the fast-forward
  button). On muOS (`PX_MUOS`): muOS-Keys order, A south and B east; Home is `BTN_MODE` (F) and L3 is not Home.
- **Fast-forward:** one button toggles 2x speed: `PIXELADO_FF_BUTTON` = `none`, `l2`, `r2`, `l3` or `r3` (default `r2`;
  missing, empty or unknown: `r2`). Party's menu changes it live with `CMD op=set key=ff.button value=0..4` (0 none,
  1 L2, 2 R2, 3 L3, 4 R3; other values ignored); the core does not save it. Each loop runs two core frames and shows
  the last one; the sound of both is halved to one buffer's length, and the pace stays one period a loop. Never in a
  room (a session role, or `--room-ctl`): it is off there. The game never sees L2, R2, L3 or R3. F held, or the live
  menu, does not toggle it.
- **On muOS (fbdev):** the one panel of `/dev/fb0` (XRGB8888), its size from `FBIOGET_VSCREENINFO`; the mode and the
  frame as found are saved on open and put back on close (MUOS-APPS §7.6). While Party has the screen nothing is
  presented (`drop_master`); `repaint` shows the last frame again. `XDG_RUNTIME_DIR` and `PIPEWIRE_RUNTIME_DIR`
  default to `/run`, where muOS's PipeWire socket lives. Build it with `make -C retro FBDEV=1 MUOS=1 KMS=0`.
- **HUD:** Pixelado's HUD (the frame rate chip and, when Party chooses them, the CPU/GPU/battery chips, in the
  brand's baked font) in place of the FPS counter: `--hud`, Party's `OPT key=hud` / `CMD op=set key=hud value=0|1`,
  kept as `hud=on|off` in the core's settings file; the `hud-items` cap and the `hud.items`/`hud.column`/`hud.cpu`/
  `hud.gpu`/`hud.bat` keys are Party's and are never saved (`common/README.md`). On KMS it is a band across the top of
  the game picture; on fbdev, the panel's top-right corner. When the band changes size the shadow clears what the
  old HUD covered.
- **Toasts:** Party's floating notices (`TOAST_IMG`, `TOAST_CLEAR`) arrive as images, stack up to three and are drawn
  bottom-left over the picture (`common/README.md`).
- **The second panel (PA-GAME-031):** with two panels (KMS, or null pretending two) the core offers `panel-image`:
  after the HELLO it says `PANEL w= h=`, Party's `PANEL_IMG` pictures show on the other panel (copied there by the
  presenter thread; `--dump-second-frame` dumps that panel, `--null-panels 1` pretends there is none) and
  `PANEL_CLEAR`, a closed channel or our own pause without Party bring the card back (after `SCREEN give` the last
  picture is up again). The card's FPS counter stops while a picture is up. The link's state goes to Party as
  `LINKST` from `card_update` (`common/README.md`). fbdev/muOS has one panel and offers nothing.
- **Saves:** the core's save RAM in `<save-dir>/<save-name>.srm`, RetroArch's format (the raw save), checked every
  2 s and written whole beside it then renamed over it; and at the end.

## The link

libretro's netpacket interface (`RETRO_ENVIRONMENT_SET_NETPACKET_INTERFACE`), as RetroArch's netplay gives it to a
core, over TCP: the host listens (`--room-port`, 7067), each guest connects (tried for 15 s), and the host relays.
Client id 0 is the host, the guests ask for their seat (`--player`) as their id. The core's packets are reliable and in
order, delivered between frames or when the core polls; both sides must run the same core protocol
(`protocol_version`), else the host refuses the guest.

Frames: `[u32 length, big endian][u8 type][payload]`.

| Type | Who | Payload |
|---|---|---|
| 1 `HELLO` | guest → host | `proto=<the core's protocol> player=<seat> name=<nickname>` |
| 2 `WELCOME` | host → guest | `id=<client id> max=<players>` |
| 3 `DENY` | host → guest | `reason=version\|full` |
| 4 `PKT` | both | u16 from, u16 to (`0xFFFF` everyone), the core's bytes |
| 5 `HOLD` | both | u16 who, u8 on: a player's menu holds the group |
| 6 `PING`, 7 `PONG` | both | u64 the sender's clock, echoed (every second; 10 s of silence and the peer is gone) |
| 8 `PEER` | host → guest | u16 id, u8 present, the name |

**The live menu (PA-GAME-016):** in a room session (`--room host|join`, link up) a player's menu does not pause the
group: the core sends `SCREEN state=released reason=menu live=1` with no `HOLD`, keeps emulating with neutral input
and its audio ducked (menu sounds mixed in), and gives the screen back on Party's `SCREEN state=give`. Solo keeps the
paused menu below.

**The group's pause (solo / old cores):** a player's menu sends `HOLD on`; every core stops at the end of its frame until nobody holds
the group, so no frame runs anywhere and a core's link timeout (gpSP's: 240 frames) never counts while one side is
paused. The pings go on.

## Options

```
pixelado-core-<sys> [options] ROM
  --room host|join  --room-addr IP  --room-port N (7067)  --room-players N  --player N  --nickname NAME
  --party-fd FD (PIXELADO_PARTY_FD)  --room-ctl SOCK (PIXELADO_ROOM_CTL)  --room-game GID (PIXELADO_ROOM_GAME)
  --set party.fd=|room.ctl=|room.gid=|link.port=      (the DS core's spelling)
  --save-dir DIR  --save-name NAME  --system-dir DIR (the BIOS)  --option key=value (a core option)  --title TEXT
  --scale fit|integer|stretch  --set screen.scale=fit|integer|stretch|0|1|2  --screen top|bottom  --top CONNECTOR (BANANADS_TOP)  --video fbdev|kms|null  --audio alsa|null  --input evdev|none|script:F
  --frames N  --dump-frame N:FILE.ppm  --dump-second-frame N:FILE.ppm  --null-panels N (tests)  --unpaced  --test-pause-ms N  --log FILE  --fps  --hud  --stats
  --link-query CODE [CODE ...]   first argument only: the link mode of each game code, then exit (common/README.md)
```

(`--video fbdev` exists in builds with `FBDEV=1`; `PIXELADO_CORE_FB` names the framebuffer device, `/dev/fb0` by default.)

## Build and test

```sh
make -C retro SYS=gba NAME=gpsp CORE_LIB=/path/libgpsp.a VERSION=0.1.1   # cores/gba/gpsp/build/ does this for the handhelds
make -C retro SYS=gba NAME=gpsp CORE_LIB=/path/libgpsp.a KMS=0 FBDEV=1 MUOS=1   # the muOS (H700) build
make -C retro fake test                                           # the loopback, scale, toast, panel, pace, --link-query, fast-forward, pixel and linked-audio tests (a Mac too)
python3 retro/tests/party_room.py retro/build/pixelado-core-fake  # two cores with a scripted Party and room
```
