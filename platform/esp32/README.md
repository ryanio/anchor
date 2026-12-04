# ESP32 platform

The Waveshare ESP32-S3-Touch-AMOLED-1.8 as an Arduino library: the hardware half of the pulse
display, with nothing in it that knows about OpenSea. `node scripts/device.ts build esp32` passes
this directory to `arduino-cli` with `--library`, and the app in
[`apps/esp32/pulse/`](../../apps/esp32/pulse) is built against it.

```
src/pulse_touch.*        CST820 touch for LVGL, over the bounded driver in src/sensors.*
src/pulse_power.*        the AXP2101 PMU: battery, charge state, panel power
src/pulse_imu.*          the QMI8658, and the charm motion model it feeds
src/pulse_audio.*        the ES8311 codec and the speaker amplifier
src/pulse_wifi.*         Wi-Fi setup on the glass: network list, keypad, result screen
src/pulse_keypad*        the passphrase keypad and its host-tested model
src/pulse_design.*       palette, spacing and type scales, the four screen archetypes
src/pulse_ui.*           the LVGL shell the app's screens are drawn into
src/pulse_mem.h, src/pulse_perf.h   heap and frame-time instrumentation
src/lv_conf.h            LVGL's configuration, found by LVGL through this library's include path
host/*.cpp               host checks for the pure models, run by scripts/firmware-host.test.ts
sim/                     desktop shims (Arduino, Wire, Wi-Fi, Preferences, the display) for the sim
tools/                   standalone bring-up sketches: probe, panelsweep, panel, sensors, audio, psram
library.properties       the library's name, AnchorEsp32Platform
```

The rule from `AGENTS.md` applies here: nothing in this directory includes anything from `opensea/`
or `apps/`.

**Most of what follows is the history of the first firmware for this board**, the host-fed blitter
that put Anchor frames from the Stream Deck renderer on the glass. That firmware now lives in
[`apps/esp32/legacy/`](../../apps/esp32/legacy) and is due for removal. Where the sections below
name `src/anchor_pulse.c`, `app/`, `host/conformance.c`, `sim/run.sh` or `tools/*.ts`, the path is
relative to `apps/esp32/legacy/`. The bring-up sketches they mention (`probe/`, `panel/` and so on)
are in `tools/` here, and `sensors.{h,cpp}` is in `src/` here. The hardware findings hold for both
firmwares.

[`docs/devices-esp32.md`](../../docs/devices-esp32.md) argued that first design: the host renders and
the device blits, so the firmware owns no font, no palette, no layout and no design system. What was
left after that argument was a byte-fed state machine and a `memcpy`, `src/anchor_pulse.c`.

## The board

**Waveshare ESP32-S3-Touch-AMOLED-1.8, V2 hardware.** Measured with esptool and the probe below, not
read off a label:

```
Chip type   ESP32-S3 (QFN56) revision v0.2
Features    Wi-Fi, BT 5 (LE), dual core + LP core, 240MHz, embedded PSRAM 8MB (AP_3v3)
Flash       16MB, quad, 3.3V (manufacturer 20, device 4018)
USB mode    USB-Serial/JTAG
MAC         28:84:85:3a:d3:f0
Panel       368x448 AMOLED, CO5300 controller, QSPI
```

It is **not** an M5Stack Cardputer, which is an ESP32-S3FN8 with 8 MB of flash and no PSRAM. Both
enumerate as `303a:1001` "USB JTAG/serial debug unit", so the USB descriptor cannot tell them apart.
Ask the ROM.

### How it was identified, after a wrong answer

The first version of this firmware scanned I2C on SDA=8/SCL=9 — the Arduino defaults for an S3 —
found nothing, and reported that no display was attached. That reached `docs/devices.md` and survived
a merge. The board has a glass screen, and a button on its edge — the BOOT button the flashing
instructions below use, which is the bootloader's and not an input. (The stronger reading of that
sentence, "side buttons" the firmware could poll, is a separate mistake and is unpicked under Known
gaps.)

**Zero devices on the wrong pins is not a negative result.** It is an instrument reporting that it
was aimed at nothing. AGENTS.md asks for attention to the thing you look *through*, and a default
constant is exactly what goes unlooked-at.

`probe/` replaces the assumption with a measurement and takes no pin map on faith. It drives each
safe GPIO's internal pull-down (~45k) and reports every pin that still reads high, on the physical
grounds that an I2C bus carries external pull-ups of a few kilohms and very little else does. Five
pins out of twenty-seven, and one real bus at **SDA=15, SCL=14**. Every device on it is then asked
for its identity register rather than named from its address:

| Address | Identity register | What it is |
|---|---|---|
| 0x15 | chip 0xB7, vendor 0x41 | CST820 capacitive touch |
| 0x18 | 0x83 0x11 | ES8311 audio codec |
| 0x20 | in 0xCF, out 0x87, config 0x78 | TCA9554-class IO expander |
| 0x34 | 0x4A | AXP2101 power-management unit |
| 0x51 | — | PCF85063-class real-time clock |
| 0x6B | WHO_AM_I 0x05, rev 0x7C | QMI8658 IMU |

That fingerprint names the product *and its revision*: V2 pairs a CO5300 with a CST820, where V1 used
an SH8601 with an FT3168 — the touch controller identifies the display driver. The vendor's own
`pin_config.h` then declares `IIC_SDA 15` and `IIC_SCL 14`. A physical probe and a vendor header
arriving at the same two pins independently is what makes this an identification and not a story.

## What is measured and what is not

**Measured on the hardware, with the panel presenting every frame**, by painting real Anchor surfaces
from the real host adapter through `tools/measure.ts`:

| | |
|---|---|
| PSRAM | 8,388,608 bytes total, 7,943,664 free at boot |
| Internal heap | 333,448 free, largest block 270,324 |
| Framebuffer | 368×448 RGB565 = **329,728 bytes, allocated in PSRAM** |
| Firmware size | 389,200 bytes of flash (12%), 32,848 bytes of static RAM — 390,004 since `app/sensors.cpp` linked |
| Full frame on the wire | 60 messages, **23,219 bytes** — about 5% of the raw framebuffer |
| Ping round trip | median **0.9 ms** |
| Full frame, end to end | 74 ms to render and send, then **139 ms** to the pong |
| A changed reading | median **70 ms** (min 55, max 97) |
| Unchanged frame | median **3 ms**, and **zero bytes on the wire** |

The instrument is the PONG. The stream is ordered, so a reply to a ping issued after a COMMIT cannot
come back until the device has read, decoded and *presented* everything before it — an upper bound on
the whole path, with no cooperation from the firmware beyond a reply the protocol already requires.

**Against the design doc's falsification test** — the argument for shipping pixels is wrong if a full
frame costs more than a few hundred milliseconds or a changed reading more than about 50 ms: the full
frame passes at ~213 ms, and the changed reading **misses** at 70 ms. It is honest to say so. The cost
is not the link: host rasterisation is 22–41 ms of it, and the panel push was most of the rest until
the decoder began reporting which rows changed (105 ms → 70 ms).

**Measured on the desktop**, with no hardware, on every `npm test`:

- `src/anchor_pulse.c` compiles clean under `cc -std=c99 -Wall -Wextra -Werror -O2`.
- It reconstructs, byte for byte, the frames the real `Esp32PulseDevice` paints — including a second
  incremental paint, and including the stream split at every single byte boundary.
- The comparison can fail: corrupting a pixel byte produces a different framebuffer, and a test
  asserts it does.
- Tiles that overrun the panel, run-length data that under-fills its rectangle, payloads larger than
  the buffer HELLO promised, and message types only a device may send are each refused, with the
  specific fault.
- The dirty-row band is asserted from synthetic tiles at known rows, so it holds on a machine with
  different fonts.

**Measured on real silicon by `sensors/`**, the bringup sketch that asks the two I2C input devices
what they say when a person uses them rather than only what they are called:

- **The IMU is proven.** WHO_AM_I `0x05`, revision `0x7C`, its control registers reading back exactly
  as written, and a clean **1.05 g** gravity vector at the ±2 g scale factor. The registers reading
  back what was written is the control: a bus answering with noise or with zeroes could not produce
  that, and a scale factor applied to the wrong part would not land on gravity.
- **Touch works, once its reset is released.** The CST820 identifies itself (chip `0xB7`, vendor
  `0x41`) and produced no coordinate in `sensors/`'s first run, because its reset line hangs off the
  TCA9554 expander at 0x20 and nothing had released it. With that released (`sensors::begin()`),
  the `pulse/` firmware has been used by touch on the glass since 2026-09-25: the keypad typed what
  was tapped and lists scrolled (`docs/devices-esp32.md`, "Touch lag, measured"). The six-byte burst
  from `0x01` that it refused was read while the controller was still held in reset;
  `pulse/pulse_touch.cpp` now checks a burst from `0x02` against single reads on each unit before
  using it.

**Not measured:**

- Wi-Fi, TLS-PSK, and free heap with a radio and a TLS session up.
- Touch through `app/` specifically. HELLO claims tap and swipe, which is what that firmware is
  prepared to send; touch was proven on the glass through `pulse/`, not through this host link.
- Colour fidelity, beyond an eye. The framebuffer is handed to the driver as native-endian RGB565
  with no swap pass. The board is flashed, running, and **painting correctly on the glass as of
  2026-09-14** — Ryan looked, which is what this file used to say the open question needed — so a
  swapped channel order is ruled out at the level a person can see. No instrument has been on it.

## What the hardware taught us

Bugs no amount of desktop testing would have found. Each is fixed, and each is the kind of thing
AGENTS.md means by measuring the instrument rather than the reading.

1. **`setRxBufferSize` was a silent no-op.** With `CDCOnBoot=cdc` the core calls `Serial.begin()`
   before `setup()` runs, and resizing a running HWCDC does nothing and returns 0. The code looked
   right, the comment claimed 16 KB, and the buffer stayed at the default. It needs `Serial.end()`
   first — and the size is in the boot banner now, because a buffer you believe in is not a buffer
   you measured.
2. **The receive buffer has to hold a whole frame, not a whole tile.** The blit target is PSRAM,
   far slower to write than internal SRAM, so the device cannot decode a 23 KB frame as fast as USB
   delivers it. The general answer is flow control — the protocol already has PING/PONG, and a host
   that pings every N tiles cannot outrun any device — but that is a reviewed change, not a bring-up.
3. **A dropped byte does not look like a dropped byte.** It shifts the stream, so the next header is
   read out of the middle of a payload. It surfaced as `ANCHOR_FAULT_MAGIC`, and later — once a
   shifted length field happened to look plausible — as `ANCHOR_FAULT_LENGTH`. Neither names the
   cause.
4. **Flashing leaves bytes in the peripheral**, and feeding them to a strict parser makes a
   freshly-flashed device announce itself as already broken. Both ends now resynchronise once
   *before* the session and stay strict after it — the device mirrors the host's `findHello`.
5. **A cable has no disconnect event.** A device stops announcing itself once READY lands, so the
   next host to open the port waits for a HELLO that never comes: a display that works exactly once
   per power cycle. The firmware watches the CDC connection state, which is the honest equivalent of
   a socket close.
6. **A search whose success and whose failure look identical is not a search.** `panelsweep/` hunted
   the display bus using the tearing line as an oracle. It found the pins that silenced the panel —
   and then carried on past the hit instead of stopping, so it could not say which combination did
   it, and produced two thousand more "candidates" against a line that was already dead. It aborts on
   a dead oracle now.
7. **And the mirror of that, which is the one worth remembering.** Once the pin map was known, a full
   initialisation brought the controller back and the tearing line stayed at zero — which read exactly
   like a panel that was still dark. It was not. Arduino_GFX's init does not enable tearing, and the
   original 58 Hz had come from the firmware that shipped on the board. One command (`0x35`) restored
   it. The panel had been refreshing the whole time; the *instrument* was off. That is the same error
   as the I2C scan at the top of this file, pointing the other way.
8. **`fault-3` was a race on the host, and the "fix" for it made it certain.** The panel kept
   latching `ANCHOR_FAULT_LENGTH` and going dark — a fault resets `presented` and drops the
   backlight, so a healthy-looking session paints onto black glass. Item 3 above says a shifted
   stream does not name its cause, and this is what the cause turned out to be: `send` in
   `../../src/adapters/esp32-serial.ts` was async and nothing serialised it, so the 2 s keepalive
   PING landed *inside* a frame and the decoder read a PING header out of the middle of a TILE
   payload. The first diagnosis made it worse. The Cardputer's dropped-write bug had been fixed by
   writing 64 bytes at a time with an 8 ms pause, and that pacing was carried across here by
   analogy — 8 KB/s against a 368×448 panel, turning a 213 ms frame into tens of seconds and
   guaranteeing the keepalive fired mid-frame every time. `send` now queues on a promise chain, so
   two callers cannot have bytes on the wire at once, and writes 8 KB pieces with real backpressure
   on `drain` rather than a guessed sleep. A guessed delay was never a limit; the drain signal is.
9. **"Not painting" and "painting perfectly onto a panel that never came up" are the same dark
   screen** from the far end of a cable. The banner reports a failed `panel->begin()`, but only to a
   host that connects inside `setup()`'s wait window — a service starting a second later never sees
   it. An evening went into that ambiguity, and the answer is the HELLO id below, which repeats.

The fault code rides in the device id of the next HELLO — `anchor-pulse-s3-fault-3` — because by the
time the decoder rejects something the host has usually already hung up, and the protocol
deliberately has no message for a complaint. That channel is how several of these were found rather
than guessed at. It carries one non-fault name for the same reason:
`anchor-pulse-s3-nopanel`, announced when `panel->begin()` fails, in the one message the device
repeats.

## Layout of the legacy firmware

Paths in this block are relative to `apps/esp32/legacy/` unless they start with `platform/` or
`apps/`.

```
src/anchor_pulse.{c,h}   the protocol. C99, no allocation, no platform. This is the firmware.
host/conformance.c       the same decoder as a desktop binary, driven by the Node test
app/app.ino              the application: transport, framebuffer, the LED, and nothing else
platform/esp32/src/sensors.{h,cpp}  the CST820 touch driver, bounded and throttled, and why the IMU is not one
app/wifi_setup.{h,cpp}   the one screen this device draws itself: pick a network, type, join
platform/esp32/tools/probe/probe.ino          what is actually wired to this board, measured, not assumed
platform/esp32/tools/panelsweep/panelsweep.ino  hunt for the display's bus using the panel's own tearing line
platform/esp32/tools/panel/panel.ino          wake the panel from the known pin map, and prove it woke
platform/esp32/tools/sensors/sensors.ino      what the touch controller and the IMU say when a person uses them
platform/esp32/tools/audio/audio.ino          whether the speaker and microphone work, by playing a tone and hearing it
platform/esp32/tools/psram/psram.ino          whether a band blitted out of PSRAM reaches the glass intact, by band size
sim/                     the whole firmware on a desktop: a framebuffer, a scripted finger
sim/run.sh               one command: build it and run a scenario, writing frames as PPM/PNG
sim/wifi_setup.test.ts   six of those scenarios, on every `npm test` in apps/streamdeck
apps/esp32/sim/lvgl.sh   the same for apps/esp32/pulse, the LVGL firmware
apps/esp32/pulse/        the independent LVGL firmware, the supported target; see its README
tools/bringup.ts         host side: paint one frame down the cable and hold it there
tools/measure.ts         host side: what a frame actually costs, end to end
library.properties       so arduino-cli can find src/ as a library (AnchorPulse)
platformio.ini           an alternative build that nothing runs; see the note under Building
```

The split is the point. Everything with judgement in it is in `src/`, which is portable and is
tested on every `npm test`; everything platform-specific is a thin shim that can be replaced without
touching a decoder.

`probe/`, `panelsweep/`, `panel/`, `sensors/`, `audio/` and `psram/` are standalone sketches rather
than debug flags in `app/` for one reason: on this device `Serial` **is** the protocol, so a `printf` arriving
mid-frame is a fault the host correctly reports as a broken device. An instrument gets its own
sketch, and `app/` only ever receives code that has already been checked against silicon in one of
them. `sensors/` is why `app/sensors.cpp` is trustworthy at all — including the two findings that
shaped it, the burst read from `0x01` the part refuses and the bounded
`Wire.setTimeOut` without which a quiet sensor looks like a frozen display.

## Transport: the cable first, the radio later

The design doc specifies Wi-Fi with TLS-PSK, the device listening and Anchor dialling out. That is
still the end state and nothing here contradicts it. This firmware speaks the identical protocol
over **USB CDC serial**, for two reasons.

**It is the short path to a lit pixel.** A network display needs an SSID, a password, a provisioning
portal, a generated pairing key and a QR code scanned off a screen that is not drawing yet — five
things that can be wrong before the first frame. A cable needs none of them, and everything upstream
of the transport is unchanged: same surfaces, same rasteriser, same theme, same dirty-rect diff,
same bytes.

**It makes invariant 6 vacuous rather than merely satisfied.** Over the network the invariant is
kept by inverting the connection direction so Anchor binds nothing. Over a cable there is no socket,
no port, no address and no route — the bytes never enter a network stack, so there is nothing on any
LAN to reach and no eavesdropper for a pairing key to protect against. That is strictly stronger
than the loopback exemption `checkTransport` already grants, which is why this path is allowed in
the clear while a LAN one is refused. The trust boundary becomes a wire, exactly as it is for the
Stream Deck.

Moving to Wi-Fi later replaces two functions in the sketch and nothing above them.

## Building and flashing

### Prerequisites

```bash
sudo pacman -S --needed arduino-cli esptool
arduino-cli core install esp32:esp32
arduino-cli lib install "lvgl@9.2.2" "ArduinoJson@7.2.0"
ln -sfn "$PWD" ~/Arduino/libraries/AnchorPulse   # how app.ino resolves anchor_pulse.h
```

### Picking this up on another machine

Four things do not travel with a `git clone`, and each of them fails quietly rather than loudly:

1. **`app/secrets.h` is gitignored**, so a fresh clone has no OpenSea key. The firmware still
   builds; it reports `Status::Disabled` and the panel reads "trending / off" with "no OpenSea key
   on this unit" underneath. That is the designed behaviour and not a fault — copy
   `app/secrets.h.example` to `app/secrets.h` and put a scoped read-only key in it. Verify the key
   before trusting it, per AGENTS.md: a CDN sits in front of this API and will serve a cached 200
   to an unauthenticated request, so append a cache-busting parameter and check `cf-cache-status`
   is `MISS` or `BYPASS`, then check the same call **without** the key returns 401.
2. **`~/Arduino/libraries/AnchorPulse` is a symlink into this checkout.** Without it `app.ino` does
   not resolve `anchor_pulse.h`; with it pointed at the *wrong* checkout, every build silently
   compiles a different decoder than the one in your tree. That happened here: it pointed at an
   abandoned worktree for weeks and the builds were green the whole time.
3. **The libraries are pinned by hand** — `arduino-cli` has no manifest. LVGL 9.2.2 and ArduinoJson
   7.2.0 are what this tree is built against; ArduinoJson in particular must be present or the feed
   compiles away to nothing, which looks like success.
4. **The host daemon is Linux-shaped.** `state/desktop.ts` shells out to `omarchy` and the services
   are systemd user units. On macOS the LVGL firmware needs none of that — it has no host — but
   driving the *blitter* firmware or the Cardputer from a Mac means running `cli.ts` by hand.

On macOS, ports are `/dev/cu.usbmodem*` rather than `/dev/serial/by-id/...` (`listPorts` handles
both). Pass `--esp32 <path>` explicitly there: both boards enumerate through the same Espressif
descriptor, and Darwin's node names embed a serial number without saying which device it belongs to.

The serial device is `root:uucp` on Arch. On this machine it was made usable through the udev
`uaccess` ACL, so the logged-in user gets read/write with no `sudo` and no group change.

> **PlatformIO is the other path and was not the one used.** `platformio.ini` is here because
> `~/Projects/cardputer` builds that way, but on this machine `pio` could not install
> `tool-esptoolpy`: it shells out to `pip`, and the system Python is externally managed and has no
> `pip` module, so the install fails with `MissingPackageManifestError` and then loops over
> download mirrors forever. It works from a PlatformIO virtualenv. arduino-cli needs no Python at
> all, which is why the verified instructions below use it.

### 1. Identify the board first

Native-USB Espressif parts all enumerate identically as `303a:1001` "USB JTAG/serial debug unit", so
the USB descriptor does **not** say which chip it is — a bare S3 devkit and an M5Stack Cardputer are
indistinguishable from the descriptor alone. Ask the ROM:

```bash
esptool --port /dev/ttyACM0 flash-id
```

And `/dev/ttyACM0` is not a name, it is an enumeration order. With a Cardputer on the same machine
both boards arrive through the same Espressif descriptor and the number can swap on a replug — the
long-running host took `listPorts()[0]` for exactly that reason and crash-looped 6,601 times against
the wrong board before anyone read the journal. `apps/streamdeck/src/cli.ts` probes candidates now and the
systemd unit pins the port by its `/dev/serial/by-id` path; prefer that path here too, and read
`/dev/ttyACM0` in the commands below as "whichever device the step above identified".

### 2. Install the core

```bash
arduino-cli config init
arduino-cli config add board_manager.additional_urls \
  https://espressif.github.io/arduino-esp32/package_esp32_index.json
arduino-cli core update-index
arduino-cli core install esp32:esp32@3.3.11
```

Pinned deliberately; 3.3.11 is the version this was built and flashed with. These are firmware
libraries, not npm dependencies — the `devices` workspace still has exactly one.

The panel needs a CO5300 driver. **Do not install `GFX Library for Arduino` from the Arduino
index:** 1.6.0 is the published version and it does not compile against ESP32 core 3.3.11 —
`Arduino_ESP32SPI` calls `spiFrequencyToClockDiv` with the pre-3.x signature. The vendor repository
carries **1.6.4**, which does compile, so take it from there — clone
`waveshareteam/ESP32-S3-Touch-AMOLED-1.8` and copy
`examples/arduino-v2/libraries/GFX_Library_for_Arduino` into `~/Arduino/libraries/`.

`arduino-v2` is the V2 hardware, which is what this board is. That directory also holds
`pin_config.h`, and it is the source of every display constant in `app/` — none were written from
memory.

### 3. Link this directory as a library

The application lives in `app/` and the protocol in `src/`, so the sketch finds `anchor_pulse.h`
through the Arduino library path rather than a relative include:

```bash
mkdir -p ~/Arduino/libraries
ln -sfn "$PWD" ~/Arduino/libraries/AnchorPulse
```

### 4. Compile and flash

The FQBN below is for the **N16R8** board measured above: 16 MB flash, 8 MB octal PSRAM, native USB.
`PSRAM=opi` and `FlashSize=16M` are not cosmetic — with the wrong PSRAM mode the board boots and
finds no PSRAM, which looks exactly like a code bug for an hour.

```bash
FQBN=esp32:esp32:esp32s3:USBMode=hwcdc,CDCOnBoot=cdc,FlashSize=16M,PartitionScheme=app3M_fat9M_16MB,PSRAM=opi,DebugLevel=none
arduino-cli compile --fqbn "$FQBN" app
arduino-cli upload  --fqbn "$FQBN" -p /dev/ttyACM0 app
```

`CDCOnBoot=cdc` matters: without it `Serial` is a UART on pins nobody has wired, and the firmware
appears to do nothing at all. `DebugLevel=none` matters too — the core's own log goes to the same
CDC endpoint the protocol uses, and a log line arriving mid-frame is a fault.

If the board does not auto-reset into the bootloader, hold BOOT while plugging it in.
`esptool --port /dev/ttyACM0 erase-flash` is the way back to a blank board.

### 5. Paint something

```bash
node apps/esp32/legacy/tools/bringup.ts --port /dev/ttyACM0
node apps/esp32/legacy/tools/measure.ts --port /dev/ttyACM0
```

`bringup` prints the geometry the device reported, paints one `detail` surface in the live Omarchy
theme, and repaints on a timer. **The repaint sends no bytes** — the dirty-rect diff finds nothing —
so a link that stays up while the byte counter stays still is the idle-costs-nothing property
working. `measure` produces the table above.

The boot banner appears on the same port, and the device waits for a host before printing it. Its
shape, from the `printf`s in `app/app.ino` — **illustrative, not a transcript**, so read the numbers
off your own board rather than out of this block:

```
anchor-pulse: firmware up, protocol v1
anchor-pulse: chip ESP32-S3 rev 2, 2 core(s), 240 MHz
anchor-pulse: flash 16777216 bytes
anchor-pulse: psram total 8388608 free 7943664
anchor-pulse: internal heap free 333448 largest 270324
anchor-pulse: panel 368x448, framebuffer 329728 bytes in psram
anchor-pulse: panel CO5300 368x448, tearing activity <count>/150ms
anchor-pulse: serial rx buffer 65536 bytes
anchor-pulse: i2c device at 0x15
...
anchor-pulse: i2c devices found: 6 (SDA=15 SCL=14, measured by probe/)
anchor-pulse: waveshare esp32-s3-touch-amoled-1.8 v2
```

This block used to show a **466x466** panel with a 434,312-byte framebuffer and `i2c devices found:
0 (SDA=8 SCL=9)`. Both were the two wrong answers this file already documents, preserved in a
transcript after the code that produced them was fixed: the panel is 368x448 (329,728 bytes), and
the bus is the one `probe/` measured, SDA=15 and SCL=14, with six devices on it. A pasted banner is
exactly the kind of thing nobody rereads, which is why this one is now labelled as a shape.

## Verifying the decoder without hardware

```bash
npm --prefix apps/streamdeck test          # includes the conformance suite
```

Or drive it by hand:

```bash
cc -std=c99 -Wall -Wextra -Werror -O2 -Isrc -o /tmp/conformance \
  host/conformance.c src/anchor_pulse.c
/tmp/conformance 128 128 1033 /tmp/fb.bin /tmp/dev.bin 1 < frames.bin
```

The last argument is the chunk size. `1` feeds the stream a byte at a time, which splits every
message at every possible offset — what a 64-byte USB endpoint and a TCP segment boundary do to it
in practice.

## Running the whole firmware without hardware

`sim/` builds this firmware for the desktop and draws its panel into a file. One command, no board,
no cable:

```bash
sim/run.sh --networks "HomeNet:-42,Skylark Cafe:-58:open" \
  --taps "180,80 342,120 20,174 60,174 60,174 54,120 306,120 126,120 100,174 320,278" \
  --shot /tmp/pulse
```

That picks the first network, types `password` on the on-screen keyboard and presses JOIN. It writes
`/tmp/pulse-NN.ppm` — and `.png` alongside, where `magick` is installed — one frame before every tap,
and prints what the panel is holding at each one, so a headless run says in words what a screenshot
says in pixels:

```
frame 14  t=48803ms
  panel 368x448  brightness 178/255
    text  ( 20, 16) size 2  right edge  104  "HomeNet"
    text  (130,102) size 2  right edge  238  "connected"
    text  (112,137) size 2  right edge  256  "192.168.1.74"
```

`sim/run.sh --help` lists the rest: `--saved` for a unit that was already provisioned, `--join-fail`
for the failure path, `--scan-ms`/`--connect-ms` for the timing a state machine is made of,
`--no-psram` for the fallback panel nobody can trigger on real silicon without a soldering iron, and
`--host` for a cable with somebody on the other end.

**The protocol path runs here too, against a real host frame.** `sim/tools/frame.ts` drives the
actual `Esp32PulseDevice` and writes what it put on the wire; the simulator feeds those bytes to the
same `anchor_pulse.c` the board runs and blits the result:

```bash
node sim/tools/frame.ts /tmp/frame.bin
sim/run.sh --feed /tmp/frame.bin --shot /tmp/pulse --quit-after 1500
```

### What is real and what is not

Real: `app/app.ino` and `app/wifi_setup.cpp` in full, compiled unmodified — nothing in `app/` knows
the simulator exists — plus `src/anchor_pulse.c`, the panel geometry, the 6x8 glyph cell and the
glyphs themselves, which come from the installed `GFX_Library_for_Arduino` rather than a copy. Text
wraps where Arduino_GFX wraps, which is how three overflowing strings were found.

Simulated: the clock is counted rather than measured, so a five second grace period costs nothing and
a run is reproducible; the radio answers on a schedule with a join rule (open joins, a passphrase
under eight characters fails); NVS is a text file; and the cable is whatever `--host` and `--feed`
say it is.

Not simulated at all, on purpose: **touch below the gesture layer**. `sim/src/sensors_sim.cpp`
injects `sensors::Event` directly, and `sim/src/pulse_touch_sim.cpp` injects a finger at the level
LVGL reads, rather than replaying CST820 registers. Everything above that point is the firmware's own
code. Settling, burst reads and orientation on the glass are what this harness cannot answer.

`sim/wifi_setup.test.ts` runs six of these scenarios on every `npm test`, and skips — loudly — where
there is no C++ compiler or no Arduino_GFX to borrow a font from.

### What the simulator found

`app/wifi_setup.{h,cpp}` compiled and had never been run — not on hardware, not anywhere. The first
realistic flow through it found seven faults, and the shape of the list is the argument for the
harness: none of them is visible in the source, none needs a board, and the first two are the kind
that make a device look broken while behaving exactly as written.

1. **A join's result was never drawn.** `tickConnecting` recorded success, saved the credentials to
   NVS and returned without touching any of the three things `tick` redraws on. The unit joined the
   network and went on showing `connecting` under a frozen spinner. The failure screen was worse: it
   was never drawn either, and `onConnectingTap` accepts TRY AGAIN and CANCEL at coordinates where
   nothing had been painted.
2. **A refusal waited twenty seconds to be reported.** `WL_CONNECT_FAILED` — a wrong passphrase,
   which is the one mistake this screen exists to let somebody correct — was ignored in favour of
   `CONNECT_TIMEOUT_MS`.
3. **The wrong passphrase was saved.** `saveCredentials(connectingSsid, entry)` persisted whatever
   was in the keyboard buffer rather than what the join used. Type three characters, back out to the
   list, tap an *open* network: it joins with no passphrase and saves the three characters, so the
   next boot replays a credential that never worked.
4. **A third of the panel was a hidden JOIN button.** The control row's hit test was "below the
   letters", and the letters end 144px above the bottom of the glass. A tap at (320, 420), on blank
   panel, submitted the passphrase.
5. **Three strings ran past 368px**, and Arduino_GFX wraps rather than clips — so they landed on
   whatever was drawn below. A 32-character SSID broke across two lines on the connecting screen; a
   long passphrase painted itself over the top row of keys.
6. **Two networks were kept and could not be picked.** `MAX_LISTED` was 8, `DISPLAY_ROWS` 6, and
   `pickScroll` is assigned zero and nothing else. `collectScan` also stopped at the first six
   results the radio returned rather than keeping the strongest six, which its own comment claimed.
7. **Text over the ground carried a key-coloured box**, because the glcd font fills its own cell and
   `centerText` hard-coded `KEY_BG` for every caller.

One more is **not** fixed, because it is `app.ino`'s and the fix is a judgement call about the host
path: a unit with no cable attached sits at brightness zero for **35 seconds** before setup appears —
30 of them in `setup()`'s `while (!Serial)` wait, which exists so the boot banner reaches a host that
connects late, and then `GRACE_MS` on top. The comment on `GRACE_MS` says "short enough that a unit
with nothing saved doesn't sit on a black panel for a worrying length of time"; measured, it is 35
seconds of black panel.

## What the firmware may not do

Restating it here because this is the file a firmware author opens, and the boundary is the design
rather than an omission.

- **It signs, spends and approves nothing.** There is no opcode, field or string in this protocol
  for a signature, a key, an address, an amount or an approval, and there is nowhere to add one that
  would not be a new document and a human's decision. AGENTS.md invariant 1.
- **Its entire outbound vocabulary is a slot id and two numbers.** A tap is a page change. The host
  hangs up on a device that sends anything else, and `anchor_pulse_feed` returns `ANCHOR_FAULT_TYPE`
  on a host that does.
- **It never allocates.** The framebuffer and the tile buffer are the caller's, and `maxTileBytes`
  in HELLO is a promise about memory that already exists. A message larger than the promise is a
  fault, not a bigger buffer.
- **It serves nothing.** No HTTP status page, no OTA endpoint, no debug shell. A device that also
  runs a helpful web UI has undone `docs/devices-esp32.md` entirely.
- **It blanks when told.** BLANK arrives when the desktop session locks, and it clears the pixels as
  well as the backlight — a dimmed panel is still readable in a dark room and entirely readable to a
  phone camera.

## Known gaps

- **Colour fidelity has been looked at, not measured.** The framebuffer is handed to the driver as
  native-endian RGB565 with no swap pass, which is why `ANCHOR_PIXEL_RGB565_LE` is what HELLO
  declares. This entry used to say that whether it looks right needs a person to look at the glass;
  a person has, and as of 2026-09-14 the board is flashed, running and painting correctly. What is
  still unmeasured is anything finer than an eye.
- **The whole dirty band is pushed, not the dirty rectangle.** The decoder reports the rows that
  changed, because a band of whole rows is contiguous in the framebuffer and needs no per-row loop.
  A narrow change in the middle of a wide panel still pushes full-width rows. Measure before making
  it cleverer.
- **Touch is wired, and works through `pulse/`.** This entry used to read "Touch, the IMU and
  the side buttons are all unused. The HELLO input mask is zero." Not one of those three devices is
  described correctly by it, and each is wrong in a different way:
  - The mask is no longer zero. `say_hello()` claims `(1<<ANCHOR_INPUT_TAP)|(1<<ANCHOR_INPUT_SWIPE)`
    and `app/sensors.cpp` sends them, recognised from coordinates rather than from the controller's
    gesture register, because parts in this family differ over whether that register is populated at
    all. Touch has since worked on the glass through `pulse/`; through this blitter it has not been
    exercised.
  - The IMU is unwired in `app/` **by decision, not by omission**. `app/sensors.h` carries the
    argument: a page that turns because somebody set a mug down next to it is a worse device.
    `pulse/` does read it (`pulse_imu.cpp`), and keeps to that argument: nothing pages or opens on
    motion. A shake wakes the screen and makes the companion hop, lying face down sleeps it, and
    turning it over makes the companion tumble.
  - There are no side buttons to be unused. `probe/` did measure external pull-ups on GPIO 1, 2 and
    21 alongside the bus pins; reading them as "what a side button looks like" was an inference laid
    over a measurement, and nothing has ever confirmed a button behind them. The firmware states it
    plainly — "there is no knob and no button here" — which is why `rotate` and `press` stay
    unclaimed in the mask. The BOOT button under the flashing instructions is the bootloader's, not
    an input.
- **No flow control in the protocol.** The 64 KB receive buffer is a fix for this board's frame
  size, not a general one. A host that pinged every N tiles and waited could not outrun any device,
  using only the vocabulary the protocol already has. What landed instead is host-side and narrower:
  `send` is serialised and paces on `drain` (see 8 above), which removes the interleaving that
  actually bit. A slow device and a fast host is still unsolved, and it is still a reviewed change.
- **A page shaped for this screen — shipped, and no longer a gap.** It was listed here as one:
  "368×448 in portrait is not a strip, and the panel currently renders a page designed for other
  geometry." `Panel.pulseDetail()` in [`../../src/panel.ts`](../../apps/streamdeck/src/panel.ts) now returns a
  `detail` surface for the four rotating pages — portfolio, gallery, tokens and nfts, the set in
  `ROTATING_PAGES` — and `null` for every other page, which falls back to rows on purpose: a chains
  or desktop page is a set of things to choose between, while these are a number worth glancing at
  from across a desk and a piece of art worth having up. `scripts/review.ts` is still where it gets
  looked at.
- **No Wi-Fi, no TLS-PSK.** Deliberate. The cable keeps invariant 6 vacuous rather than merely
  satisfied.
- **Wi-Fi setup has run in the simulator and never on the glass.** Every screen in
  `app/wifi_setup.cpp` is now drawn, tapped and photographed on this desktop, and the seven faults
  above came out of that — but the simulator injects `sensors::Event` directly, so what is still
  unproven is the half below it: the CST820 producing a coordinate at all. Until somebody puts a
  finger on the lit glass, "the keyboard works" means "the keyboard works given a tap", which is a
  smaller claim than it sounds. `WiFi.begin` against a real access point is likewise still a
  scheduled answer here, not a radio.
