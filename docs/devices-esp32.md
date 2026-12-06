# The ESP32 pulse display

The pulse display is a Waveshare ESP32-S3-Touch-AMOLED-1.8, V2 revision. Since December 2026 it is
wholly independent: it joins Wi-Fi, fetches public OpenSea data itself and renders with LVGL on the
device. The USB cable is for flashing and power. The host-fed blitter, its binary pixel protocol
and the host adapters were removed; they are in the git history.

To build and flash, see [device development](device-development.md) (`node scripts/device.ts flash
esp32`). The fleet and dated observations per unit are in the
[hardware inventory](device-hardware.md). Party mode has its own doc, [party.md](party.md).

Where the code is:

- `apps/esp32/pulse/` holds the sketch (`pulse.ino`), its screens and the feed.
- `platform/esp32/src/` holds the drivers and shared UI: `pulse_touch`, `pulse_power`, `pulse_imu`,
  `pulse_audio`, `pulse_wifi`, `pulse_keypad`, `pulse_design`, `pulse_ui`, `pulse_charm_model.h`,
  `lv_conf.h` and `sensors.{h,cpp}`.
- `platform/esp32/tools/` holds the bring-up sketches `probe/`, `sensors/` and `audio/`.
- `apps/esp32/sim/` is the LVGL simulator, with shared shims in `platform/esp32/sim/`. Host tests are
  split between `platform/esp32/host/` and `apps/esp32/host/`.

## What the device does

### One OS: home and the four places

The unit runs Anchor, the same OS as the Cardputer: the same four places in the same order
(`apps/shell/places.h`), the same words (`apps/shell/words.h`) and the same player stats. Every
target on the glass is finger-sized; see [the touch grid](#the-touch-grid-96-px-targets-12-px-apart)
below.

Home (`pulse_companion.{h,cpp}`) is, top to bottom:

- a status line: Wi-Fi ("Online", "Offline" or "No Wi-Fi") on the left, the battery on the right;
- the companion's face, small, beside your name and what it has to say, which moves on to its next
  line every seven seconds;
- the four places as a 2x2 grid of tiles, 158 x 138 px each, icon and name: Play, Market, Me and
  Settings.

| Place | What is in it |
|---|---|
| Play | Party (host a room, join one nearby, or practice against bots) and Floor Guess |
| Market | Trending (the live list or the dated snapshot, and a page per token) and Spin (the wheel) |
| Me | your name, your face, and your stats |
| Settings | Wi-Fi, Sound, Brightness, and About (build, board, battery, uptime, data, Power off) |

Every screen under home has the same layout: a header with Back (96 x 72, top left) and the title,
the content, and at most one full-width primary action at the bottom (328 x 96, accent fill). A swipe
that starts within 32 px of the left edge and travels right is Back on every screen
(`attachBackSwipe`). Board and build names appear only in About.

The portfolio, the Wallets screen and the example screen were removed from the menus in December
2026. The feed still reads a wallet list saved before then (`anchor-wallets/list`), and the
companion no longer mentions wallets.

### The companion

The companion blinks, breathes and looks around, hops when happy, shows a "z" when sleepy and a "?"
when lost. What it says uses only strings the feed already formatted: the top trending token, or an
invitation to play. There is no AI in it. The mood rules are in `pulse_companion_model.h`, tested by
`host/companion.cpp`:

| Mood | When |
|---|---|
| Happy (playing) | nothing live to show (no Wi-Fi, no key, a captive portal, a failed fetch): it invites play, "Offline. Let's play! / Open Play or Market." |
| Lost | no Wi-Fi saved, in a build without games |
| Sleepy | not connected, or the trending reading is stale, while it still has readings to show |
| Curious | asking OpenSea with nothing to show yet |
| Happy / Worried | the top trending token's 24h change is up / down |
| Content | anything else |

The firmware always has games, so with nothing live the companion is glad to play rather than lost.
Its lines then step through the invitations (Floor Guess, the dated snapshot in Market, and with no
network saved, "Settings, then Wi-Fi"). It never quotes a snapshot number: those are Trending's to
show, labelled.

There are four faces in `pulse_face.{h,cpp}`, and each draws every mood: Halo (the default, a
glowing ring and capsule eyes), Visor (a small robot with LED eyes), Pixel (eight-bit sprites on a
14 by 14 grid) and Buddy (a round body). A face is one LVGL canvas (240 by 224, about 105 KB) in
PSRAM, painted each frame with arcs, lines and rounded rectangles; home and Me draw it scaled down.
The choice is stored in NVS by name (`anchor-ui/face`). Me, Face opens the picker: tap the face for
the next one, then "Use this face". Setup offers the picker once after the first network joins.

Holding the battery chip on home still asks to power off; Settings, About, Power off is the way the
screens show. The confirmation draws on LVGL's top layer so it appears over any screen.

### Me and the stats

Me shows the party name (one of sixteen, `party::avatarName`), the face, and four numbers from
`shell::PlayerStats`: party points, party wins out of games, the best Floor Guess streak, and the
share of Floor Guess answers that were right. Tapping the name tile moves to the next name; Party
shows it and no longer changes it. The name stays under `party/avatar`, where Party always kept it.

The stats are stored hex-encoded under `me/stats` (Preferences namespace `me`, key `stats`), the
key both handhelds use. Party adds a game once, when the final standings appear, practice included;
Floor Guess adds every answer. On the first boot of this firmware, Floor Guess's old best streak
under `floor/best` is folded into the stats and the old key removed.

### Trending

Market, Trending uses the shared LVGL chooser: the header, a one-line status ("OpenSea | 4m ago",
or "No Wi-Fi | Snapshot Dec 5"), and rows 96 px tall with the symbol and price over the chain and
24h change. A selected token is identified by chain and address, captured on touch, so a refresh
that reorders rows cannot change what was opened. A token that leaves the list keeps its last
reading with a saved/stale label. Trending re-renders only for a new snapshot and waits while a
finger is down or a list is coasting.

Requests and response readers are shared with the Cardputer in `opensea/core/`, and formatting in
`platform/common/` (`display_format.h`, `freshness.h`). `sim esp32` runs the host tests over every
recorded response in `opensea/fixtures/`.

### Floor Guess

Higher or lower by touch (`pulse_floor.{h,cpp}`), with the rules the Cardputer uses
(`apps/games/floor_rules.h`). One card shows its 24h volume or 24h move, the other is face down, and
Higher or Lower (two 158 x 96 px buttons in the primary action's place) is the call. A right call
turns the card, chirps, and deals the next a second later; a wrong one ends the streak and offers
Play again. The header shows the streak and the best. The verdict is judged on the printed strings,
and a pair that prints the same is never dealt. Each answer goes to Me's stats. The deck is the live
trending list when one has landed, otherwise all 20 snapshot tokens, shuffled, and a game keeps its
deck: a list that lands mid streak waits for the next game. The line under the question says which:
"Live trending on OpenSea" or "Snapshot Dec 5, not live". The deck and game are
`pulse_floor_model.h`, tested by `host/offline.cpp`.

### Party

Play, Party opens a menu of three targets: Join (with how many rooms are in range) and Practice as
tiles, and Host a room as the primary action. Join lists the rooms nearby, one 96 px row each, up to
three. In a round the two answer cards are 158 x 188. Leave, top left, goes back to the menu from any
room screen. See [party.md](party.md) for the game.

Practice seats the unit as host of a room of three computer players: `party::SimRoom` from
`apps/party/party_bots.h`, the same bots the simulators and `party_test.cpp` play against, over the
real protocol and rules. In practice `party_radio::begin()` opens no ESP-NOW link and
`pulse_party::holdsRadio()` is false, so Wi-Fi and the feed keep running. Every practice screen says
"Practice with bots". Opening the Party menu still starts ESP-NOW to list rooms nearby; Practice
gives the radio back before the bots start, and Leave returns to the real room list. The room is
about 4 KB, placed in PSRAM, plus three bots of about 3.5 KB each in one vector (large enough that
the core's malloc puts it in PSRAM too) and their in-flight frames.

### Wi-Fi and the feed

`pulse_wifi` owns the radio. The feed owns TLS and one worker task that handles one request at a
time. Network, setup and wallet changes invalidate unfinished work, and only the main loop publishes
display state, after checking the request generation. Every transport phase is bounded.

Settings, Wi-Fi lists networks as 96 px rows, with Rescan in the header and "Hidden network..." and
"Forget saved networks..." at the end of the list. Up to four joined networks are remembered, and a
remembered network reuses its password. A failed
replacement restores the previous good configuration. Captive portals and iPhone hotspots have not
been tested on a unit.

### When Wi-Fi or the API is down

With no live list (no key, no network, a captive portal, a failed first fetch, or before the first
list lands), Trending, the ambient rotation and Spin show the dated trending snapshot
(`opensea/core/snapshot.h`, `pulse_offline.h`) instead of a warning card. Trending's status line says
why and whose day it is ("No Wi-Fi | Snapshot Dec 5"), Market's Trending tile says "Snapshot Dec 5,
not live", a snapshot token's page says
"Snapshot Dec 5 | not live" and "Price on Dec 5", and the ambient rotation keeps its status slot
beside the rows. The first live list replaces the snapshot. A live reading already open is never
overwritten by the snapshot's older one.

- No network saved: home's status line says "No Wi-Fi" and the companion invites play and points at
  Settings, Wi-Fi.
- Wi-Fi joined but no OpenSea response: Wi-Fi association is tracked separately from an OpenSea
  response, so a connected radio alone is never shown as working internet. With nothing fetched the
  companion invites play; with old readings it is Sleepy.
- A stale reading: the companion is Sleepy, Trending labels the data "Offline / stale", and cached
  readings show their age.
- Nothing fetched yet: the Spin wheel spins the snapshot's tokens, and a landed slice reads
  "Dec 5: $408.70 -0.01%".

### The desk charm

Added in December 2026 so units could be handed out as desk toys. Everything here ran in the
simulator against scripted registers. The list at the end says what still needs a unit.

`pulse_charm` dims the panel to 12% after 30 s without a touch and switches it off after
3 minutes on battery or 15 minutes on USB (an unknown supply counts as battery). These are
judgements, not measurements. Off pauses LVGL's refresh timer and disables invalidation, so nothing
is drawn into a dark panel. The touch that wakes a dark panel is swallowed up to its lift, so it
cannot also press what was under the finger. To spread OLED wear, the companion drifts on a square
orbit of 2 px steps, one step every 2 minutes, using even x offsets only.

The IMU is read every 40 ms (see [the IMU finding](#qmi8658-imu)).
`pulse_charm_model.h` turns samples into events, tested by `host/charm.cpp`:

| Event | Rule | What happens |
|---|---|---|
| Shake | 3 jolts of 600 mg or more within 500 ms, then 1.2 s cooldown | wake, the companion hops |
| Flip | settled for 0.5 s on the same axis, opposite sign | wake, the companion tumbles ("Whoa!") |
| Face down | settled with the screen facing the desk | panel off at once |
| Picked up | settled out of face down | wake |

Motion wakes the screen and moves the character. It never turns a page or presses anything: a
display that sits on a desk should not change because someone set a mug down beside it.

`pulse_power` polls the AXP2101's VBUS bit every 500 ms. A plug-in wakes the panel
and the companion says "Ooh, power!" with a lightning glyph. The first reading after boot sets the
starting state and does not count.

For sound, `pulse_audio` plays short enveloped sine sweeps from a FreeRTOS task on core 0, so the
UI loop never waits on I2S. There are six: tap, hop, tumble, charge, a wheel tick (at most one per
45 ms) and a win. The amplifier turns off after 300 ms of silence. Settings, Sound sets the volume to On (60), Quiet (30) or Off, and
Settings, Brightness sets the awake brightness to Medium (70%), High or Low; both are kept in NVS
(`anchor-ui/sound`, `anchor-ui/bright`).

The Spin wheel (`pulse_fidget`, Market, Spin) has eight slices, one per trending token the feed
holds. Drag and release or tap for a random spin; it coasts, ticks past dividers, snaps to a slice
and shows that token's price and 24h change. The physics is `Spinner` in `pulse_charm_model.h`. The
wheel is one 256x272 canvas in PSRAM, built when the screen opens and freed when it closes. Without
PSRAM it says "No room for the wheel".

Still to check on a unit: that the chirps are audible and not harsh at volume 60 (if the amplifier
pops at turn-on, keep it on longer); that shake and flip fire on a real shake and not a bumped desk;
that the learned screen-up sign is right; that waking redraws with no torn first frame; that the
VBUS poll sees the cable within about half a second; how smooth the wheel looks on the QSPI push;
and battery runtime with dimming.

### Health line for long runs

Once a minute the firmware prints two lines to Serial:

```
anchor-pulse-lvgl: health up=60s heap=... largest=... heap_min=... psram=... lv_free=... lv_largest=... lv_used=29% worker_stack_min=... http=200 trending=online portfolio=online battery=87% usb charging
anchor-pulse-lvgl: frames fps=27 frame_ms_avg=19 frame_ms_max=49 te_wait_ms=216 blit_ms=271 busy=54% input_gap_ms_max=66 loop_ms_max=51
```

`heap_min` is the lowest internal heap since boot. `worker_stack_min` is the fetch task's stack
high-water mark (0 until the worker has run). A falling `lv_largest` means the LVGL pool is
fragmenting. `frame_ms` covers refreshes that drew something; `te_wait_ms` and `blit_ms` are totals
spent waiting for the tearing line and pushing pixels. `input_gap_ms_max` is the longest time
between two touch reads, which is what a finger feels as lag. The line prints only integers and
fixed words, never network text.

For an endurance run, compare the first and last lines. `PULSE_PERF_LOG=1` prints the frame figures
every two seconds as `anchor-pulse-lvgl: perf`. The simulator's heap figures are stand-ins.

## Memory

The LVGL pool is a 128 KiB static block plus another 128 KiB added from PSRAM at boot with
`lv_mem_add_pool` (`ANCHOR_LV_MEM_EXTRA` in `lv_conf.h`). The builtin allocator ignores
`LV_MEM_POOL_EXPAND_SIZE`, so the second pool is added by hand. History:

64 KiB hung opening Wi-Fi from Explore (a 7,872-byte render layer against a 7,232-byte largest free
block); 96 KiB ran out with 32 scan results; 128 KiB passed. With the companion, faces and Settings
the crowded scan peaked at 113,000 bytes with a 17,112-byte largest free block. With the extra pool,
`companion-crowded` and `wifi-crowded` peak at 114,016 bytes and the largest free block is 131,056.

The simulator fails on allocation warnings and reports the peak. It does not measure the TLS stack
or internal heap on the board.

### Boot diagnostics on 2026-09-22

The `0716006` demo build on a V2 unit reported: CO5300 up, a 70,656-byte draw buffer (96 rows) in
internal RAM, 206,016 bytes of internal heap free with a 155,636-byte largest block, 8,249,424 bytes
of PSRAM free, and an LVGL pool of 127,404 bytes with 107,904 free. These are boot readings with no
TLS workload. The tearing probe in that build counted 18 transitions in 150 ms where its comment
expected 34 to 36; nobody has compared that against the panel yet.

### Idle soak

On 2026-09-23 a unit ran `ad4668c` for 7 h 22 min (`up=26521s`, 441 health lines) with no reboot.
Every line showed 158,024 bytes of internal heap free, a low of 149,108, and 67,512 bytes free in
the LVGL pool, so the idle firmware neither leaks nor fragments. No Wi-Fi was saved, so this says
nothing about TLS, the worker's stack or memory under network load. That soak still needs doing.

## Hardware findings

None of these is in a datasheet. Drivers that depend on one should link to its heading.

### Board identification and the I2C bus

The I2C bus is on SDA=15, SCL=14, not the ESP32-S3 Arduino defaults (8/9). A scan on the default
pins found nothing, and that silence was once misread as "no display". Zero devices on the wrong
pins is not a result. `platform/esp32/tools/probe/` finds the bus physically: it pulls each safe
GPIO down (~45k) and reports pins an external pull-up still holds high. Each device was then asked
for its identity register:

| Address | Identity register | Part |
|---|---|---|
| 0x15 | chip 0xB7, vendor 0x41 | CST820 capacitive touch |
| 0x18 | 0x83 0x11 | ES8311 audio codec |
| 0x20 | in 0xCF, out 0x87, config 0x78 | TCA9554-class IO expander |
| 0x34 | 0x4A | AXP2101 power management |
| 0x51 | none | PCF85063-class real-time clock |
| 0x6B | WHO_AM_I 0x05, rev 0x7C | QMI8658 IMU |

V2 pairs a CO5300 panel with a CST820; V1 used an SH8601 with an FT3168. The touch controller
identifies the revision. Waveshare's `pin_config.h` independently declares `IIC_SDA 15` and
`IIC_SCL 14`.

The panel is 368x448 on QSPI at CS=12, SCK=11, D0-D3 = 4, 5, 6, 7, with no reset pin (the vendor
example passes `GFX_NOT_DEFINED`). The touch controller's reset is released through the TCA9554.

### Every flushed rectangle starts on an even column, or the text comes out italic

The CO5300 takes a column window (`CASET`) and a pixel stream. `Arduino_CO5300::writeAddrWindow`
passes `x` and `w` through unaligned, and this panel wants even columns. With an odd start, the
controller's write pointer drifts against the data, so each row lands a pixel further across than
the one above. Down a block of text that is a shear, and it looks exactly like italics. It was
reported as italic text and three wrong theories (font, contrast, tearing) came before the cause.

Only some elements shear, because whether LVGL's invalidated box starts on an odd column is luck.
The simulator can never show it: a framebuffer does not care where a rectangle begins.

`pulse.ino` snaps every invalidated area outward on `LV_EVENT_INVALIDATE_AREA` (`x1 &= ~1`,
`x2 |= 1`). That costs at most two columns of redraw. Anything else that drives this panel directly
needs the same rule.

### The corners are not on the glass: keep 20 px clear

The framebuffer is a full 368x448 rectangle, but the visible display has rounded corners of
unpublished radius. Anything drawn in a corner is partly behind the bezel. The clearance was
measured by eye three times: `sensors.ino` used 20 px, `svg.gridMetrics` 4.5% of the short side
(17 px here), and `pulse_wifi.cpp` 12 px, then 20 after the "Wi-Fi" heading came out clipped. Use
20.

It lives in one place, `INSET` in `platform/esp32/src/pulse_design.h`, and layouts position against
the safe rectangle (20, 20) to (348, 428). Derive widths from `SAFE_W` instead of retyping them: a
button row once stayed 109 px wide after `INSET` changed, leaving its last edge 5 px from the panel
edge. The failure is quiet. A heading loses a few pixels of its first glyph, which reads as a font
problem.

The simulator checks every scenario's final frame against a rounded outline: visible labels, opaque
or bordered objects and keypad keys must fall inside it. The radius is an estimate of 60 px
(`CORNER_R` in `apps/esp32/sim/src/lvgl_main.cpp`), bounded to about 55 to 68 px by the heading that
clipped at (12, 20) and the one that did not at (20, 20). Measure a unit and replace it.
`--allow-corners` reports without failing.

### The panel is 29 mm wide, so size for a fingertip, not for pixels

368x448 pixels sit on about 29 x 35 mm of glass: 322 ppi, 12.7 px per millimetre. On 2026-09-22
the first physical session found the unit very small to read and the LVGL keyboard nearly unusable.
Its keys were 27 to 32 px (2.1 to 2.5 mm) against the 8 to 10 mm a fingertip needs. No full keyboard
fits this width.

`pulse_keypad_model.h` replaced it with a phone-style keypad: three columns and four rows inside the
safe inset, keys 104 x 63 px (8.2 x 5 mm), letters in telephone groups with a second tap to choose,
digits on their own page, and the 32 ASCII symbols in nine groups. Every printable ASCII character
is reachable in three taps or fewer (`host/keypad.cpp` checks by search). Delete fires once on
release and repeats only after about 0.8 s, because LVGL's 400 ms long press deleted two or three
characters on a lingering tap.

Text follows the same arithmetic: 20 px Montserrat is about 1.6 mm tall. Trending rows read at 28 px
with a 20 px label; Wi-Fi network names at 24 px with signal and security on a second 18 px line.
Every `makeButton` button answers 12 px above and below what it draws and 4 px to the sides
(`growHitArea`), because edge buttons were hard to hit.

Not known yet: whether these sizes are enough in practice, whether two taps per letter is
acceptable, and how the CST820 behaves on the larger keys.

### The touch grid: 96 px targets, 12 px apart

In December 2026 the buttons were reported as small and hard to use: Back was 84 x 44, Party's room
rows 48 tall, its Leave button 76 x 36, and home had five 44 px buttons. Every screen now follows one
grid, set in `pulse_design.h`:

| Constant | Value | What |
|---|---|---|
| `TOUCH_MIN` | 96 px (7.5 mm) | the smallest side of any target |
| `TOUCH_GAP` | 12 px | between two targets |
| `TOUCH_MAX_TARGETS` | 4 | targets on a screen besides Back |
| `BACK_W` x `BACK_H` | 96 x 72 | Back, top left, and a header's one action |
| `PRIMARY_H` | 96 | the one full-width action, at y 332 |
| `HALF_W` | 158 | two targets side by side |

A scrolling list counts once however many rows it holds; each row is 96 px tall. The passphrase
keypad is the exception: twelve keys of 104 x 69 px, as big as three columns and four rows fit under
the header row, where the field shares the line with Back. The simulator checks the final screen of
every run and fails one with a target under the minimum, too many targets, or two closer than the
gap (`--allow-small-targets` reports instead).

### CST820 touch: zero-finger count and the 40 ms settle

The CST820 reports a momentary zero finger count in the middle of a contact. Reading the register
straight through makes LVGL see press and release several times a second, which breaks every
gesture that depends on duration. `platform/esp32/src/sensors.cpp` found this, and `pulse_touch.cpp`
believes a lift only after 40 ms with no finger.

That settle interacts with LVGL's fling, which averages the last few reads' movement and halves it
each read. Holding the last coordinate still for 40 ms cut a swipe's speed to a quarter or an eighth
before release. The driver now carries the last step through the settle when it is 4 px or more,
and reports the release where the finger left.

Other touch facts:

- The controller gives no coordinates while held in reset. The `sensors/` bring-up saw identity
  registers and no touches for that reason; `pulse_touch` releases reset through the TCA9554.
- With the chip in reset it refused a 6-byte burst from 0x01 while answering single-register reads.
  That says nothing about a running chip. `pulse_touch` now tries a 5-byte burst from 0x02, compares
  it with single reads, switches after eight agreeing samples and falls back on a short read or
  three disagreements. It prints `touch reads burst` or `touch reads single` once. Which one a unit
  picks has not been recorded.
- Recognition uses raw coordinates, not the gesture register, because parts in this family differ
  over whether that register is populated.
- LVGL marks a row pressed as soon as a finger lands, while a scroll starts only after 10 px. List
  rows delay their pressed colour by 90 ms (`delayPressHighlight`), and `listTapAllowed()` refuses a
  tap that stopped a coasting list or landed while the list moved.

### Touch lag, measured, 2026-09-25

The unit was reported as laggy. The two-second perf log showed frames of 61 to 69 ms, about 50 ms of
it waiting for the tearing line, and touch unread for 131 to 217 ms while a screen drew. The flush
waited for a tearing edge before every 96-row band and every rectangle.

After the fix (wait once per refresh, and LVGL reads touch every 15 ms instead of 33): frames
averaged 17 to 22 ms at 27 fps while animating, and the longest touch gap was 52 to 75 ms. The even
column snap is what fixed the italic text; the tearing wait was never the cause.

Waiting only before the first band then let later bands go out while the panel scanned them, and a
torn line appeared through the keypad. Each band is now copied into a full-screen image in PSRAM
(330 KB of the 8 MB), and the changed rows go out in one full-width write at the start of blanking.
That write takes about 10 ms against a 17 ms scan. It cost about 10 ms per frame in waiting (frames
went from about 19 to 28 ms), so a refresh of 72 rows or fewer (`SMALL_BLIT_ROWS`) goes out without
waiting: it finishes in under 2 ms, and a tear would be a few rows for one frame.

Rendering out of PSRAM is slower than out of internal RAM: "laggy" on this board meant rendering
from PSRAM. LVGL renders into a 96-row draw buffer (70,656 bytes) allocated from internal RAM, with
PSRAM only as a fallback, and only the full-frame copy lives in PSRAM. Nobody has measured the
PSRAM render penalty by itself.

### The tearing line on GPIO 13

GPIO 13 carries the panel's tearing-effect signal at about 58 Hz. A board with no display does not
generate one, so it proved a panel existed before the pin map was known. Arduino_GFX's init does not
enable it: after a full init the line reads zero while the panel is refreshing normally. Command
`0x35` turns it back on. A silent tearing line is not a dark panel.

### PSRAM

The board has 8 MB of embedded PSRAM (8,388,608 bytes), 7,943,664 free at boot under the old
blitter. A 368x448 RGB565 framebuffer (329,728 bytes) fits with room to spare. The faces, the
wheel, the full-frame copy and the second LVGL pool all live there. Free memory with Wi-Fi and a TLS
session up has not been recorded beyond the health line.

### QMI8658 IMU

At 0x6B. WHO_AM_I `0x05`, revision `0x7C`. Configured at ±2 g (16,384 LSB/g), accelerometer only,
with register auto-increment on (CTRL1 `0x40`), and read as one 6-byte read from 0x35 (x, y, z,
little-endian). The bring-up sketch read the control registers back exactly as written and saw a
clean 1.05 g gravity vector.

Which way the screen faces relative to the chip is not documented, so the firmware learns it: while
a finger is on the glass and the unit lies flat, the sign of z is the screen's up, stored as
`anchor-ui/imu-up`. Until that has happened once, face down does nothing.

### The microphone and speaker

The ES8311 codec at 0x18 drives an SMD microphone and a speaker behind an amplifier. Pins, from
Waveshare's `examples/arduino-v2/libraries/Mylibrary/pin_config.h` at the commit
`platform/toolchain.json` pins:

| Signal | GPIO |
|---|---|
| I2S MCLK | 16 |
| I2S BCLK | 9 |
| I2S WS | 45 |
| I2S data out, to the speaker (`I2S_DO_IO`) | 8 |
| I2S data in, from the microphone (`I2S_DI_IO`) | 10 |
| Speaker amplifier enable (`PA`) | 46 |
| Codec control | I2C 0x18 on SDA 15, SCL 14 |

The same file also defines `DOPIN 10` and `DIPIN 8`, the same wires named from the codec's end. The
table uses the ESP32's end, the order `ESP_I2S::setPins` takes. `pulse_audio` uses the register
sequence from the vendor's `es8311.c` at 16 kHz, MCLK 4.096 MHz, volume 60, through the core's
`ESP_I2S`.

`platform/esp32/tools/audio/audio.ino` records a quiet second, plays 1 kHz while recording, and
prints how far the 1 kHz energy rose, which needs sound to cross the air. It then records three
seconds of speech and plays them back. On 2026-09-25 on unit `3a:d3:f0` the 1 kHz energy rose 93 to
103 dB in all three cycles and speech played back clearly ([numbers](device-hardware.md#audio-check-2026-09-25)).
The 15 dB pass line was picked by hand, so a result near it means a fault. The build command is in
the sketch's header; it compiles the vendor's `15_ES8311` driver in place, which a sparse vendor
checkout does not have.

At volume 70 with 18 dB of microphone gain, the microphone clips on the unit's own speaker (recorded
RMS near 29,700 against about 5,660 sent). Playing and capturing at once is not usable at those
settings: listen only while silent, or lower both before trying echo cancellation. The codec sends
its one microphone on both I2S slots.

### AXP2101 power

The AXP2101 at 0x34 is how the board is switched off, and it reports charge and supply. The register
map came from two vendor drivers that agree: M5Unified's `AXP2101_Class.cpp` (in
`apps/cardputer/.pio/libdeps/`) and XPowersLib (`AXP2101Constants.h`, `XPowersAXP2101.hpp`), the
library Waveshare's examples use.

| Register | Field | Meaning |
|---|---|---|
| 0x03 | byte | chip id, `0x4A` (measured by `probe/`) |
| 0x00 | bit 5 | VBUS good |
| 0x00 | bit 3 | battery present |
| 0x01 | bits 6:5 | `01` charging, `10` discharging, `00` standby |
| 0x10 | bit 0 | soft power off |
| 0x30 | bit 0 | battery-voltage ADC enable |
| 0x34/0x35 | 13 or 14 bits | battery voltage in mV, high byte first |
| 0xA4 | byte | fuel gauge state of charge, 0-100 |

The drivers disagree only on the voltage mask (XPowersLib 5 bits of the high byte, M5Unified 6).
`pulse_power` takes the narrower one; within a lithium cell's range they are identical.

Reading is safe; writing is not. The LDOs feed the panel and touch controller, and the charge
registers set how far the cell is charged. `pulse_power` writes exactly two bits, both as
read-modify-writes: bit 0 of 0x30 (skipped when already set) and bit 0 of 0x10 from `powerOff()`.
0x10 holds seven other configuration bits that a bare `0x01` would clear. Charge current (0x62),
termination voltage (0x64), rail enables (0x80, 0x90) and power-key configuration (0x22) are never
touched.

Not verified on a unit: that bit 0 of 0x10 cuts power on this board, that 0xA4 reads a sane charge,
and which button brings it back on. The AXP2101 wakes on its PWRON key and on VBUS insert, but how
Waveshare wires PWRON is not established, so the power-off confirmation says nothing about how to
undo it.

### Bounded I2C timeouts

Set a bounded `Wire.setTimeOut` (20 ms in `sensors.cpp` and `audio/`, 10 ms in `probe/`). An I2C
transaction that never gives up turns a quiet sensor into a frozen display, because sensors are read
on the loop that draws. Check every read and let a missing chip produce no events.

### LVGL limits on this board

- No wide shadow. A 64 px shadow failed its buffer allocation and LVGL wrote through a null pointer.
  Use translucent layers instead.
- Large screens create their objects only while shown. The companion built at boot and kept made the
  32-network scan run out of pool and crash. It now deletes its children when replaced and
  rebuilds on return; removing that makes `companion-crowded` segfault, which is the control.
- Per-row callbacks are expensive. A tap guard written as two callbacks on every row ran the crowded
  scan out of pool; one watcher on the input device plus one per list fits.
- `lv_label_set_text` and style setters invalidate even when the value is unchanged. Write only on a
  change (`setTextIfChanged`), or a timer-refreshed label keeps the panel redrawing.
- `displayOn()` and `displayOff()` each block for 240 ms in the vendor driver, so do not cycle the
  panel faster than that.

## Measured, and assumed

Measured on a unit: the bus, pin map and identity registers; PSRAM and the boot and soak memory
figures; the frame and touch-gap times; the audio loopback and the microphone clipping. Under the
removed host link, pushing only changed rows instead of the whole panel cut a changed reading from
105 ms to 70 ms, so the panel push, not the link, was most of the cost.

Reasoned, not measured: the desk charm's idle times, motion thresholds and chirp volume; the 60 px
corner radius; whether the keypad and text sizes suit a real hand.

Not known: free heap and the worker's stack with Wi-Fi and TLS under load over hours; whether the
CST820 accepts the burst read; why the boot tearing probe counted 18 transitions where 34 to 36 were
expected; the AXP2101 power-off and wake behaviour; battery runtime; captive portals and phone
hotspots; heap use of a practice party over a whole game on a unit (measured only on a desktop).
