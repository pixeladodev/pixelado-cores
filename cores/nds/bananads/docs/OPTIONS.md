# BananaDS network variables

The DS core's LAN/Wi-Fi behaviour is set by environment variables, read once from the environment by the
melonDS patches in `patches/melonds/`. This page documents each one's built-in default (what happens when it
is unset) and the range the code accepts. No special setting is recommended here; the defaults are what a plain
build ships with.

| Variable | Unit | What it does | Accepted range | Built-in default (unset) | Too low | Too high |
|---|---|---|---|---|---|---|
| `BANANADS_LAN_TIMEOUT_MS` | ms | The multiplayer receive timeout: how long the LAN host blocks in `RecvReplies` and a client in `RecvHostPacket` waiting for the other side's frames. Replaces melonDS's `MPRecvTimeout` on both sides; the host also sends the session's timeout (and grace) to the client at join, which adopts them. An invalid value is ignored with a warning | 1–100 | **25 ms** (`MPRecvTimeout`); the variable set replaces it | A radio gap (a Wi-Fi spike) reads as a missing reply; both consoles lose frames | Every missing reply costs a long stall; a peer that left is waited for |
| `BANANADS_LAN_GRACE_MS` | ms | When the host's replies are missing, it waits up to this long and re-sends its CMD during the wait (instead of failing the exchange at once), but only for players that replied lately. 0 turns the grace off (the plain receive timeout). The client adopts the host's grace at join | 0–2000 | **300 ms** | A short radio gap again ends the exchange | A player that vanished holds the exchange for the whole grace, once |
| `BANANADS_LAN_RESEND_MS` | ms | During the grace above, how often the host re-sends its CMD | 5–200 | **20 ms** | CMD traffic during every grace | A re-sent CMD may land after the grace has already expired |
| `BANANADS_LAN_CMD_HOLD_US` | µs (emulated time) | As a multiplayer host, a CMD is held back up to this long before transmission, within the room its `W_CMD_COUNT` window leaves, then sent to the clients at once; meanwhile the host keeps emulating. 0 or unset: off | integer ≥ 0 (no upper clamp in code) | **0 (off)** | (near 0: effectively off) | A CMD is delayed past its window; the exchange it belongs to stalls |
| `BANANADS_LAN_EARLY_REPLY` | 0/1 | As a multiplayer client, the reply to the host's CMD goes out as soon as the CMD arrives instead of at the end of its emulated reception. Only the exact value `0` turns it off | `0` = off, anything else = on | **on** | — | — |
| `BANANADS_LAN_TDLS` | 0/1 | Opt-in: the host asks the access point's `wpa_supplicant` for a direct TDLS link to each joining console (station mode only; TDLS is only requested from a peer whose build announces it can do it, and a setup whose peer then goes silent is torn down once and not retried this session). Only the exact value `1` turns it on | `1` = on, anything else = off | **off** | — | — |
| `BANANADS_LAN_TDLS_IF` | interface name | The Wi-Fi interface whose `wpa_supplicant` control socket TDLS setup talks to | any interface name | **`wlan0`** | — | — |
| `BANANADS_LAN_DSCP` | DSCP value | The session socket's packets are marked with this DSCP (46 = expedited voice, which Wi-Fi stacks usually send in the voice queue). 0 turns marking off; an out-of-range value marks nothing | 0–63 | **46** | (0: no marking, no voice queue) | (clamped by the 0–63 DSCP field; above 63 nothing is marked) |
| `BANANADS_LAN_ENET_THROTTLE` | 0/1 | Keeps ENet's own packet throttle as ENet has it. MP packets are never resent, so a throttled (dropped) one costs a full receive timeout; by default the throttle is pinned at its top (deceleration 0) on every peer. Only the exact value `1` keeps ENet's throttle | `1` = ENet default, anything else = throttle off | **off (throttle disabled)** | — | — |
| `BANANADS_LAN_DLPLAY_PIPELINE` | 0/1 | Experiment (off by default): a DS Download Play host does not wait for each MP reply, taking the replies already in instead. Only the exact value `1` turns it on | `1` = on, anything else = off | **off** | — | — |
| `BANANADS_WIFI_LAZY` | 0/1 | With the Wi-Fi transceiver on, idle 8 µs timer ticks that would only count are folded into the next event instead of each ending the CPUs' run. Only a value starting with `1` turns it on (0 or unset: off) | values starting with `1` = on, anything else = off | **off** | — | — |

All of these are read once per process (mostly lazily, on first use) and logged at Info level when read, some
with a warning when the value is invalid and ignored. There is no runtime re-read: changing one means
restarting the core.
