# gpSP cable options

The real-time link cable's timing values can be set at runtime through one entry point,
`serialcable_tune(key, value)` (patch `0009-cable-options.patch`), instead of being compile-time `#define`s.
They live in one struct, `cable_tuning`, in `serial_cable.c`, are set once before a link starts, and are read
in the hot paths as plain ints. With nothing set, the cable runs with the defaults below; a frontend
may set any of them.

`serialcable_tune` returns 1 when the key is known and the value was in range. An out-of-range value is
clamped to the range below and applied, and 0 is returned; an unknown key changes nothing and returns 0.
`la_burst` is clamped hard to the burst arrays' capacity (64 words) and may be 0, which switches the
look-ahead off. The frontend (`retro/`) reads `PIXELADO_CABLE_TUNE="key=value,key=value"` once at start and
applies it through `pixelado_core_cable_tune`, logging the number of keys applied and one line per rejected
key. The `ahead` key is the guest-ahead switch itself (0/1): the frontend's
`serialcable_set_ahead` / `PIXELADO_CABLE_AHEAD` switch is the same switch, applied live afterwards, and wins.

Cycle values are GBA CPU cycles (a frame is 280896 cycles). `µs` values are host wall-clock microseconds.

| Key | Unit | What it does | Range | Default | Too low | Too high |
|---|---|---|---|---|---|---|
| `la_burst` | words | Longest burst of transfers the child's look-ahead predicts in one speculation; 0 switches the look-ahead off | 0–64 | 32 | Longer bursts are exchanged word by word again (a round trip per word) | (clamped at the array capacity, 64) |
| `la_settle` | cycles | In a speculation, cycles `SIOMLT_SEND` must be left alone for its word to count as settled | 0–1000000 | 1024 | A word still being loaded is taken as settled; more mispredictions | Speculation stops later per word; less of the burst is predicted in time |
| `la_wait` | cycles | In a speculation, cycles given to the game to write a transfer's word before moving on | 0–1000000 | 6000 | Speculation gives up on words the game writes late; more misses | Speculation idles inside the emulated run, predicting less per burst |
| `la_total` | cycles | Cap on the whole speculation, all words together | 0–5000000 | 100000 | Long bursts are cut short and fall back to round trips | A bad speculation runs long before it is abandoned |
| `la_slice` | cycles | Emulated cycles between look-ahead checks while speculating (the frontend's run slice) | 1–100000 | 128 | The run is interrupted far too often | Settled words are noticed late; speculation overshoots |
| `la_skip_first` | bursts | Bursts skipped after a look-ahead miss, doubling from here | 0–100000 | 16 | A mispredicting burst is retried immediately, again and again | One miss silences the look-ahead for a long stretch |
| `la_skip_max` | bursts | Ceiling of the doubling skip above; a clean run halves the skip back | 0–1000000 | 1024 | The skip stays short; a bad burst keeps being retried | The look-ahead stays off long after the game changed pattern |
| `early_streak` | transfers | Well-behaved transfers in a row it takes before a child sends its words early | 0–1000000 | 256 | Words go early on thin evidence; a word the game changes is taken wrongly | Early words (and the frames they save) start late or never |
| `early_streak_max` | transfers | Ceiling of the streak required after each wrong early word (doubling, see above) | 0–1000000 | 8192 | After a wrong word, early sending resumes almost at once | One wrong word suppresses early words for very long |
| `early_confirm` | cycles | How often a child re-confirms that its early word still holds | 0–10000000 | 35112 | Confirmation traffic and checks every few cycles | The parent waits longer for a confirmation and falls back to waiting |
| `early_fresh` | cycles | How recently an early word must have been confirmed for the parent to take it without waiting | 0–10000000 | 421344 | Early words expire before the parent can use them; the saving is lost | A stale early word the game has since changed is taken as final |
| `ahead_max` | cycles | Longest spacing between transfers for a child to run ahead of the next one (guest-ahead) | 0–10000000 | 70224 | The ahead path never engages | A child runs far ahead of a transfer that is not coming soon |
| `ahead_margin` | cycles | How much further past the predicted transfer point a child runs, just in case | 0–1000000 | 256 | The child stops just short of the transfer it was getting ahead of | The child overshoots the point where its word is taken |
| `catchup` | cycles | How far behind the parent clock a child may fall before it runs an extra frame | 0–10000000 | 421344 | Brief stalls trigger catch-up frames (and double work) | A child that fell behind stays behind and is waited for |
| `slack` | cycles | How far past the parent clock a child may run (clock inaccuracy allowance) | 0–1000000 | 2048 | Normal clock drift is treated as jumping ahead/behind; waits snap back | A child runs ahead of the parent by a visible margin |
| `spin_us` | µs | An answer expected within this wait is waited for spinning, not sleeping | 0–1000000 | 1000 | Spinning stops almost at once; waits pick up sleep granularity | A CPU core spins on dead air (heat and battery on a handheld) |
| `nap_us` | µs | Sleep between polls once the wait is long (`nap_after_us`) | 0–1000000 | 500 | Busy polling; the core competes with the network threads | Answers are picked up late by up to a nap |
| `short_nap_us` | µs | Short sleep used in the middle range of a wait, where sleeps are short | 0–1000000 | 100 | As `nap_us`, in the range where answers are usually near | Answers land a fraction of a millisecond late at worst |
| `nap_after_us` | µs | Past this wait, the peer is treated as stuck and the long naps (`nap_us`) begin | 0–10000000 | 8000 | Long naps start while answers are merely a few ms away | Spinning/short naps go on while the peer is stuck |
| `parent_timeout_us` | µs | How long the parent waits for the children's words before giving up on a transfer | 0–60000000 | 1000000 | A network stall (a Wi-Fi beacon gap, a scan) ends the transfer as if a console vanished | A peer that really stopped (paused, menu) freezes the game for this long, once |
| `child_timeout_us` | µs | How long a child waits for the parent's clock before running on alone | 0–60000000 | 1000000 | The same stall makes the child run its game solo, with no transfers | A stopped parent is waited for this long before the child moves on |
| `ahead` | 0/1 | The guest-ahead mechanisms (patch 0006): frame-end stays and lag extrapolation; `serialcable_set_ahead` is the same switch, live, and wins | 0–1 | 0 | (0 = off, the pre-0006 behaviour) | (1 = on) |

The base cable is by Ninoh-FOX (gpSP PR #292, on this pin); its copyright and licence notices are kept in
`serial_cable.c`. The look-ahead on top of it is patch 0003; the other values come from patches 0004–0008.
