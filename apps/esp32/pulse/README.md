# `apps/esp32/pulse/`: the LVGL firmware

This is the independent firmware for the Waveshare ESP32-S3-Touch-AMOLED-1.8 (V2). It draws its own
screen, joins Wi-Fi on the device, and reads public trending data without a desktop process. It is
Anchor, the same OS as the Cardputer: the same four places, the same words (`apps/shell/`), and
the same player stats.

The driver is based on one measured V2 unit. Other intended units still need their back-label
revision checked against [`docs/device-hardware.md`](../../../docs/device-hardware.md) before
flashing.

The hardware half (touch, power, IMU, audio, Wi-Fi setup, the design system, the LVGL shell and
`lv_conf.h`) is the platform library in [`platform/esp32/`](../../../platform/esp32). This directory
holds the screens and the OpenSea feed.

## The design system

`pulse_design.{h,cpp}` (in `platform/esp32/src/`) holds the palette, the spacing scale, the type
scale and the four shapes of screen this firmware has. Nothing else names a colour or a pixel.

- **Colours by role**, not by hue: `ground`, `surface`, `raised`, `edge`, `ink`, `ink_dim`,
  `ink_faint`, `accent`, `good`, `bad`, `warn` — and a `Tone` enum so a screen says `Tone::Warn`
  rather than picking a shade. The values are the Tokyo Night ones sampled out of
  `review/devices/pulse-amoled.png`; they used to exist twice, verbatim, in `pulse_ui.cpp` and
  `pulse_wifi.cpp`.
- **Six spacing steps** (4, 8, 12, 20, 32, 52) where `lg` is also `INSET`, the corner clearance, so
  the outermost gutter is part of the same rhythm as everything inside it.
- **Nine type steps**, each a Montserrat face `lv_conf.h` already carries, named for the job:
  `caption` 16 … `hero` 40, `display` 48. Nothing is smaller than 16 — this panel is read from
  across a room.
- **Four archetypes**: `buildReading` (one subject, four labelled values, a footer),
  `buildStatus` (one state, said plainly, with what to do about it), `buildChooser` (the network
  list), `buildInput` (the passphrase keypad, `pulse_keypad.{h,cpp}` over the host-tested
  `pulse_keypad_model.h`). Every screen in the firmware is one of them, and
  the Wi-Fi join result and the ambient "Not set up" screen are now the *same* archetype.

## The touch grid

Every target is at least 96 x 96 px (`TOUCH_MIN`), about 7.5 mm on this glass, with 12 px
(`TOUCH_GAP`) between neighbours and at most four on a screen besides Back. Back is 96 x 72, top
left, and so is a header's one action beside the title. Every screen is the same three bands:

- the header (`buildHeader`): Back, the title, and an optional one-line subtitle under it;
- the content, from y 104 to 428;
- at most one full-width primary action (`makePrimary`), 328 x 96 at the bottom, accent fill with
  ground text.

A swipe that starts in the left 32 px and travels right is Back too (`attachBackSwipe`). The
simulator enforces the sizes, the count and the gaps on the final screen of every run
(`--allow-small-targets` turns the failure into a report). The passphrase keypad is the one
exception: its twelve keys are 104 x 69, as big as three columns and four rows fit under the header.

## The screens

| Place | Screen | Targets |
| --- | --- | --- |
| Home | `pulse_companion`: status line (Wi-Fi, battery), the companion small beside your name and its line, then the four places | four tiles, 158 x 138 |
| Play | `pulse_places` | Party, Floor Guess: 328 x 156 each |
| Play, Party | `pulse_party`: menu, rooms nearby, lobby, rounds, final standings | Join and Practice 158 x 180, Host a room 328 x 96; answer cards 158 x 188 |
| Play, Floor Guess | `pulse_floor` | Higher and Lower 158 x 96, or Play again 328 x 96 |
| Market | `pulse_places` | Trending, Spin: 328 x 156 each |
| Market, Trending | `pulse_explore`: the list, live or the dated snapshot, and a page per token | rows 328 x 96 |
| Market, Spin | `pulse_fidget` | the wheel, 256 x 272 |
| Me | `pulse_me`: name, face, and stats from `shell::PlayerStats` | Name and Face 158 x 120 |
| Settings | `pulse_settings`: Wi-Fi, Sound, Brightness, About | four tiles, 158 x 156 |
| Settings, About | build, board, battery, Wi-Fi, uptime, data; Power off | Power off 328 x 96 |

The name is the party name, kept under `party/avatar` where Party always kept it; Me changes it and
Party shows it. Stats are stored as hex under `me/stats`. Party adds each finished game (practice
included) and Floor Guess each answer; Floor Guess's old best streak under `floor/best` is folded in
on the first boot and the old key removed.

The status archetype is why this exists. Every state with no data used to be drawn as a reading with
one row filled — the state word landing in the right-aligned 40 px value column at x=123 with three
empty label/value pairs beneath it — which is 250 px of dead panel and was reported as exactly that.

## Run it without hardware

Run these from the repository root so the isolated toolchain paths resolve correctly.

```bash
node scripts/device.ts bootstrap esp32
node scripts/device.ts doctor esp32
node scripts/device.ts sim esp32

# direct scenarios after bootstrap
export ANCHOR_GFX_DIR="$PWD/.cache/device/vendor/waveshare/examples/arduino-v2/libraries/GFX_Library_for_Arduino/src"
export ANCHOR_LVGL_DIR="$PWD/.cache/device/arduino/user/libraries/lvgl"
apps/esp32/sim/lvgl.sh --shot /tmp/pulse --quit-after 4000
apps/esp32/sim/lvgl.sh --taps "184,120 300,300" --shot /tmp/pulse
apps/esp32/sim/lvgl.sh --no-psram --shot /tmp/pulse   # the fallback draw buffer
```

Every state the ambient screen can be in has a `--feed` scenario, because a state nobody can
photograph is a state nobody has designed:

```bash
apps/esp32/sim/lvgl.sh --feed no-credentials --saved "Home:x" --shot /tmp/a
apps/esp32/sim/lvgl.sh --feed joining --saved "Home:x" --shot /tmp/b
apps/esp32/sim/lvgl.sh --feed fetching --saved "Home:x" --shot /tmp/c
apps/esp32/sim/lvgl.sh --feed failed --saved "Home:x" --shot /tmp/d
apps/esp32/sim/lvgl.sh --feed lost --saved "Home:x" --shot /tmp/e
apps/esp32/sim/lvgl.sh --feed waiting --saved "Home:x" --shot /tmp/f
apps/esp32/sim/lvgl.sh --feed disabled --saved "Home:x" --shot /tmp/g
apps/esp32/sim/lvgl.sh --feed live --saved "Home:x" --shot /tmp/h
apps/esp32/sim/lvgl.sh --feed stale --saved "Home:x" --shot /tmp/i
```

The portfolio has its own states, and slot 0 of the rotation is where they land — so a short run
photographs the portfolio and a `--gap 6000 --wait` walks on to the trending rows behind it:

```bash
apps/esp32/sim/lvgl.sh --feed portfolio --saved "Home:x" --shot /tmp/p
apps/esp32/sim/lvgl.sh --feed portfolio-partial --saved "Home:x" --shot /tmp/q
apps/esp32/sim/lvgl.sh --feed portfolio-stale --saved "Home:x" --shot /tmp/r
apps/esp32/sim/lvgl.sh --feed portfolio-failed --saved "Home:x" --shot /tmp/s
apps/esp32/sim/lvgl.sh --feed portfolio-none --saved "Home:x" --shot /tmp/t
apps/esp32/sim/lvgl.sh --feed portfolio-fetching --saved "Home:x" --shot /tmp/u
apps/esp32/sim/lvgl.sh --feed portfolio-only --saved "Home:x" --shot /tmp/v
```

`--saved` is what keeps Wi-Fi setup from opening over the state being photographed.

The rotation is the portfolio first, then one slot per trending token, and **each half always owns at
least one slot** — with no tokens, slot 1 is the trending status saying why, and with no portfolio,
slot 0 is the portfolio status saying why. `--feed portfolio-only` is the pair that proves neither
failure can be hidden by the other half working.

This builds `pulse.ino`, `pulse_ui.cpp` and LVGL 9.2.2 for the desktop, runs the firmware's real
`setup()` and `loop()` against shims for Arduino, `Arduino_GFX` and the heap, points the firmware's
own flush callback at a 368×448 RGB565 framebuffer, and writes a PNG per frame — plus a description
of every label LVGL is holding and the box it resolved to. LVGL compiles once into a cached archive;
after that a layout change rebuilds in about a second.

It is the point of the exercise. A layout is a hundred small judgements and each one otherwise costs
a compile, a flash, a walk to the desk and a squint — on a board somebody is using.

The desk charm (`docs/devices-esp32.md`, "The desk charm") has flags for the things a person does to
the unit. Times are milliseconds of simulated time, and `--imu` values are milli-g in the chip's axes:

```bash
S="--saved Demo:x --feed portfolio"
# the cable goes in at 3.5 s: wake, "Ooh, power!", and a charge chirp on Serial
apps/esp32/sim/lvgl.sh $S --battery 78,3860 --plug-at 3500 --codec --lead 3700 --wait \
  --expect-serial "chirp charge" --shot /tmp/charge
# shaken at 2.5 s; in the second run, turned over at 2.5 s
apps/esp32/sim/lvgl.sh $S --imu "0:0,0,1000 2500:shake 3200:0,0,1000" --lead 3000 --wait \
  --expect-serial "chirp hop" --shot /tmp/shake
apps/esp32/sim/lvgl.sh $S --imu "0:0,0,1000 2500:0,0,-1000" --lead 3400 --wait \
  --expect-serial "chirp tumble" --shot /tmp/flip
# a touch teaches it which way is up, then face down switches the panel off
apps/esp32/sim/lvgl.sh $S --imu "0:0,0,1000 3000:0,0,-1000" --lead 1500 --tap 184,180 \
  --wait --gap 2500 --expect-panel off --shot /tmp/facedown
# three idle minutes on battery
apps/esp32/sim/lvgl.sh $S --battery 78,3860 --quit-after 182500 --expect-panel off
# the wheel: a tap spins it, a drag flings it
apps/esp32/sim/lvgl.sh $S --fidget --lead 3000 --tap 184,140 --wait --gap 6000 \
  --expect-serial "wheel landed on" --shot /tmp/wheel
apps/esp32/sim/lvgl.sh $S --fidget --lead 3000 --drag 300,218,184,330,180 --wait \
  --gap 6000 --expect-serial "wheel landed on" --shot /tmp/fling
```

Party (Play, Party; [docs/party.md](../../../docs/party.md)) plays against computer players in the
simulator. `--party host|join|hostleft|quick` picks the table and opens it:

```bash
# host a room, three bots join, start, and pick A
apps/esp32/sim/lvgl.sh --party host --shot /tmp/party --taps "184,380 184,380 99,246"
# join a bot's room whose host is switched off in round two
apps/esp32/sim/lvgl.sh --party hostleft --gap 3000 --taps "99,194 184,152 269,246 269,246" \
  --quit-after 30000 --expect-visible "Host left"
```

`--place play|market|me|settings` opens a place after setup, the way its tile on home does.

## Add a screen

`pulse_places.cpp` (Play and Market) and `pulse_me.cpp` are the models: short, and built the way
every screen is.

1. Make `pulse_<name>.{h,cpp}` with `begin()` and `open()`. `open()` remembers
   `lv_screen_active()` so Back can return to it, builds the screen, and loads it. Back deletes it
   (`lv_screen_load_anim(..., true)`), so a screen that is not showing costs the LVGL pool nothing,
   which matters because the crowded Wi-Fi scan is the pool's tightest moment. A screen used often
   can keep one empty screen object and build its children on `LV_EVENT_SCREEN_LOAD_START` instead,
   as `pulse_floor.cpp` does.
2. Start with `buildHeader` and `attachBackSwipe`. Lay the content out between `CONTENT_Y` and
   `CONTENT_BOTTOM` with `makeTile`, rows of `TOUCH_MIN`, and `makePrimary` for the one main action.
   Never name a raw colour, font or size below the touch grid's.
3. Write labels through `setTextIfChanged` and visibility through `showIfChanged`. LVGL invalidates
   on every set, so writing the same text on a timer keeps the panel redrawing.
4. Data arrives through a plain setter that copies into plain variables. Call it from
   `refresh_feed()` in `pulse.ino`, where the other screens get theirs.
5. Wire it up: call `begin()` in `setup()` in `pulse.ino`, give a place a tile that opens it
   (`pulse_places::Actions`), and add `"$sketch/pulse_<name>.cpp"` to the source list in
   `apps/esp32/sim/lvgl.sh`.
6. Add a scene to `simEsp32` in `scripts/device.ts` that taps its way there from home and checks it
   with `--expect-visible`.
7. Run `node scripts/device.ts sim esp32` and `build esp32`. The sim fails on allocation warnings,
   on drawing into the rounded corners, and on a target that breaks the touch grid.

## Battery and power off

`pulse_power.{h,cpp}` talks to the AXP2101 at 0x34. The charge shows as a chip on home's status
line. Settings, About, Power off opens a confirmation that will switch the unit off; a 1.4-second
hold on the battery chip opens the same confirmation, for whoever already knows it. `docs/devices-esp32.md` has the register table and the source each number came from.

```bash
apps/esp32/sim/lvgl.sh --saved "Home:x" --feed live --battery 78,3860
apps/esp32/sim/lvgl.sh --saved "Home:x" --feed live --battery 9,3550
apps/esp32/sim/lvgl.sh --saved "Home:x" --feed live --battery 42,3780,charging
apps/esp32/sim/lvgl.sh --saved "Home:x" --feed live --battery 0,0,none,usb
apps/esp32/sim/lvgl.sh --saved "Home:x" --feed live --power

# Settings, About, Power off, then the confirmation's Power off, then what the PMU was asked to do
apps/esp32/sim/lvgl.sh --saved "Home:x" --feed live --battery 42,3780 \
  --taps "269,359 269,350 184,380 269,326" --shot /tmp/power
```

The run prints `AXP2101 0x10 = 0x31, power off COMMANDED` when the shutdown bit was written, which is
the only way to see it here — the desktop process carries on regardless.

**`platform/esp32/sim/include/Wire.h` replays registers, not silicon.** It answers at 0x34 only when a scenario says
to, with the addresses `pulse_power.cpp` cites, so a run proves the decode, the ADC-enable path and
the screen. It cannot tell you that writing bit 0 of 0x10 cuts power on this board. Confirm that PMU
write on the physical unit.

## Wi-Fi setup, on the glass

`pulse_wifi.{h,cpp}` is the LVGL replacement for the host-fed blitter's `app/wifi_setup.cpp` (removed in December 2026): an `lv_list` of networks,
the `pulse_keypad` button matrix over an `lv_textarea` in password mode, and a result screen that says what actually
happened. It owns its own LVGL screen — `open()` remembers whichever screen was loaded and `close()`
puts it back — so the ambient readout never has to know it exists.

```bash
# a fresh unit: nothing saved, so setup opens by itself after two seconds
apps/esp32/sim/lvgl.sh --wifi --networks "Offsite:-42,Guest:-71,Cafe:-63:open" --shot /tmp/wifi
# type a passphrase and join (coordinates are the list row, then keys, then the keyboard's OK)
apps/esp32/sim/lvgl.sh --wifi --networks "Guest:-59" --lead 3600 --gap 700 \
  --taps "180,99 97,289 106,228 70,289 298,228 271,228 134,228 161,228 97,289 334,411" --wait
# the failure screen, without standing next to a router
apps/esp32/sim/lvgl.sh --wifi --join-fail --networks "Guest:-59" --shot /tmp/wifi-failed
# a provisioned unit: no setup screen, and a 1.7 s hold on the readout is the way back in
apps/esp32/sim/lvgl.sh --wifi --saved "Guest:seaports" --networks "Guest:-59" --hold "184,200,1700"
```

The harness prints every `WiFi.begin()` the firmware made and what NVS ended up holding, which is how
"only the credential that worked is saved" is checked rather than asserted.

`pulse.ino` calls it: `pulse_wifi::begin()` in `setup()` and `pulse_wifi::tick()` in `loop()`.

**Measured** (the `## Measured` figures below predate both this module and `feed`):

- **With the feed enabled — the configuration this ships in — Wi-Fi setup costs 28,292 bytes of
  flash and 1,960 bytes of static RAM**: 1,472,139 → 1,500,431, and 50,032 → 51,992. It is small
  because `feed.cpp` has already linked the ESP32 Wi-Fi station stack. Wired into a sketch that
  has *not*, the same four lines cost 526,583 bytes, nearly all of it that stack. Both numbers are
  true and only the first is the price of this feature.
- **The four widgets alone are 12,444 bytes of flash and 104 of static RAM** (747,540 → 759,984),
  with `pulse_wifi.cpp` compiled but not called. Turn `LV_USE_KEYBOARD`, `LV_USE_BUTTONMATRIX`,
  `LV_USE_TEXTAREA` and `LV_USE_LIST` back off and the figure returns.
- **`LIST_H` is a name this file cannot have.** It is an include guard in a header the ESP32 core
  drags in behind `WiFi.h`, so it expands to nothing on the board and to itself on the desktop. The
  simulator compiled it happily and `arduino-cli` did not. Compile for the board before believing a
  green simulator.

## Compile for the board

```bash
node scripts/device.ts build esp32
```

This uses the pinned Arduino CLI, ESP32 core, LVGL, ArduinoJson, and Waveshare display library
recorded in [`platform/toolchain.json`](../../../platform/toolchain.json). It compiles only. See
[`docs/device-development.md`](../../../docs/device-development.md) for the shared workflow and
cache locations.

## Flashing

The repository device command does not upload. Flashing remains a manual hardware operation after
the unit's revision and stable USB path have been confirmed. See
[`docs/device-hardware.md`](../../../docs/device-hardware.md) before selecting a unit and
[`docs/devices-esp32.md`](../../../docs/devices-esp32.md) for the board-specific observations.

## Measured

- **The design system costs 2,116 bytes of flash and 216 bytes of static RAM.** 1,713,839 →
  1,715,955 (54% either way), 52,016 → 52,232. That is the whole of `pulse_design.cpp`, the status
  archetype, both adaptive font rules and two new screens, against a build that already carried the
  reading. No new face was enabled — the scale is the list of faces `lv_conf.h` already had, which
  is why it is nine steps and not seven.
- **The Wi-Fi picker's button row was 15 px wider than the safe area.** Three buttons of 109 px plus
  two 8 px gaps is 343, against a safe width of 328 — arithmetic that was correct when `INSET` was
  12 and was not updated when it became 20. Found by deriving the row from `SAFE_W` instead, which
  changed the number.
- **The keyboard ran 12 px past the safe rectangle** into both bottom corners, on the row carrying
  the space bar and the OK key. It ends at 428 now.
- **"ABC" on the mode key never fitted.** Ten columns is about 32 px a key and three glyphs of
  Montserrat 24 is 39, so the "A" was clipped in every render including the one whose comment claimed
  widening the keys had fixed it. The control keys are set in 18 now.
- **`lv_obj_get_x/y` are relative to the parent's *content* box in LVGL 9.** Reading the simulator's
  tree dump as absolute panel coordinates makes a correctly centred block look one `INSET` high. It
  cost one wrong fix, immediately reverted.

## Measured before the design system

- **Compiles at 677,672 bytes (21% of the 3 MB app partition) and 25,144 bytes of static RAM (7%).**
  The host-fed blitter (removed since) was 963,539 (30%) and 55,392 (16%) — the blitter is *larger*, because it carries the
  wire-format decoder, the WiFi stack and the setup UI that this sketch does not.
- **The whole screen lives in 8,816 bytes of LVGL heap**, zero fragmentation, reported by
  `lv_mem_monitor()` in the boot banner and by the simulator at exit. `LV_MEM_SIZE` was 256 kB of
  guessed headroom until that number existed; it became 128 kB, sized for Explore and Wi-Fi setup
  together (the comment in `lv_conf.h` has the measurement), and since December 2026 a second
  128 kB pool is added from PSRAM at boot.
- **The layout renders correctly through a 24-line draw buffer as well as a 96-line one.** Same
  picture, more flushes — which is the check that the partial-refresh tiling is right, and a bug
  there would show as banding.
- **Both allocation paths run.** `--no-psram` found that `LV_MEM_POOL_ALLOC` handing LVGL a null pool
  crashes inside `lv_init()`, before any diagnostic this firmware has; `pulse_mem.h` falls back to
  internal SRAM now. That path cannot be reached on hardware without desoldering something.
- **`lv_conf.h` is genuinely being read.** Proven by compiling a sketch whose `lv_conf.h` was a bare
  `#error` and watching the build stop on it — the control was made to fail before it was trusted.

## What simulation and CI do not measure

- **Colour fidelity, and therefore the byte-order conclusion.** The flush hands `Arduino_GFX` native
  `uint16_t` RGB565 with no swap, because `Arduino_ESP32QSPI::writePixels` does the high-byte-first
  packing itself (`MSB_32_16_16_SET`) and the blitter's `app.ino` depended on exactly that. Read
  rather than remembered — and still not *seen*. If it is wrong the screen comes up with blues where
  the reds are, and the fix is one `lv_draw_sw_rgb565_swap()` in `flush_cb`.
- **Touch feel.** Touch works on the glass: `pulse_touch.cpp` releases the CST820's reset through
  the TCA9554 by calling `sensors::begin()`, and the touch-lag work in `docs/devices-esp32.md` was
  measured with a finger on a unit. The simulator replays scripted points, so the burst-read check,
  the 40 ms lift settle and fling speed can only be judged by hand. The serial line
  `touch reads burst` or `touch reads single` says which read the controller accepted.
- **Refresh rate.** Measured on a unit at 17 to 22 ms a frame while animating (`docs/devices-esp32.md`,
  "Touch lag, measured"). The simulator says nothing about the QSPI push, so the fidget wheel's
  smoothness has to be judged on a unit.
- **The charm.** Sound, motion thresholds, the learned screen-up sign and battery runtime with
  dimming; `docs/devices-esp32.md`, "The desk charm", lists them.

## Hardware verification

In this order, because each answers the next one's question:

1. Flash, and read the banner. `tearing activity` near 34-36/150 ms says the panel is refreshing;
   `lv_mem` should report two pools, about 253 kB in total. The `imu:`, `audio:` and `charm:` lines
   say whether the QMI8658 and ES8311 answered.
2. Touch the glass a few times and read `touch reads burst` or `touch reads single`.
3. Tap the face: a short chirp should play, quietly. Shake it, then turn it over and back: it should
   hop, then tumble. Touch it once while it lies flat, then lay it face down: the panel should go off,
   and picking it up should wake it.
4. Plug in USB: it should wake and say "Ooh, power!".
5. Open Spin, flick the wheel, and watch for stutter as it coasts.
6. Leave it alone: dim at 30 s, off at 3 minutes on battery. A touch wakes it without pressing
   anything.
