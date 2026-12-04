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
tools/                   standalone bring-up sketches: probe, sensors, audio
library.properties       the library's name, AnchorEsp32Platform
```

The rule from `AGENTS.md` applies here: nothing in this directory includes anything from `opensea/`
or `apps/`.

## Building, flashing and the simulator

From the repository root:

```bash
node scripts/device.ts build esp32     # compile apps/esp32/pulse against this library
node scripts/device.ts sim esp32       # the same sketch on the desktop, over sim/
node scripts/device.ts flash esp32     # check the attached unit, then write it
```

`platform/toolchain.json` pins the ESP32 core, LVGL, ArduinoJson and the Waveshare display library,
and `bootstrap` installs them under the repository; nothing goes in `~/Arduino`. See
[`docs/device-development.md`](../../docs/device-development.md).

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

The first firmware for this board scanned I2C on SDA=8/SCL=9 — the Arduino defaults for an S3 —
found nothing, and reported that no display was attached. That reached `docs/devices.md` and survived
a merge. The board has a glass screen, and a button on its edge, the BOOT button, which is the
bootloader's and not an input. (The stronger reading of that sentence, "side buttons" the firmware
could poll, is a separate mistake and is unpicked under Known gaps.)

**Zero devices on the wrong pins is not a negative result.** It is an instrument reporting that it
was aimed at nothing. AGENTS.md asks for attention to the thing you look *through*, and a default
constant is exactly what goes unlooked-at.

`tools/probe/` replaces the assumption with a measurement and takes no pin map on faith. It drives
each safe GPIO's internal pull-down (~45k) and reports every pin that still reads high, on the physical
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

**Measured on real silicon by `tools/sensors/`**, the bringup sketch that asks the two I2C input devices
what they say when a person uses them rather than only what they are called:

- **The IMU is proven.** WHO_AM_I `0x05`, revision `0x7C`, its control registers reading back exactly
  as written, and a clean **1.05 g** gravity vector at the ±2 g scale factor. The registers reading
  back what was written is the control: a bus answering with noise or with zeroes could not produce
  that, and a scale factor applied to the wrong part would not land on gravity.
- **Touch works, once its reset is released.** The CST820 identifies itself (chip `0xB7`, vendor
  `0x41`) and produced no coordinate in that sketch's first run, because its reset line hangs off the
  TCA9554 expander at 0x20 and nothing had released it. With that released (`sensors::begin()`),
  the pulse firmware has been used by touch on the glass since 2026-09-25: the keypad typed what
  was tapped and lists scrolled (`docs/devices-esp32.md`, "Touch lag, measured"). The six-byte burst
  from `0x01` that it refused was read while the controller was still held in reset;
  `src/pulse_touch.cpp` now checks a burst from `0x02` against single reads on each unit before
  using it.

## Bring-up sketches

Each sketch in `tools/` is a standalone Arduino sketch that answers one question about the hardware,
printing to Serial as it goes. Open one in `arduino-cli` with the same FQBN `device.ts` uses.

| Sketch | The question | Why it stays |
|---|---|---|
| `tools/probe/` | What is wired to this board, measured rather than assumed | The first thing to run on a unit that does not behave like this one |
| `tools/sensors/` | What the touch controller and the IMU say when a person uses them | `src/sensors.cpp` was proved against it, and touch on a new unit is checked the same way |
| `tools/audio/` | Whether the speaker and microphone work, by playing a tone and hearing it | `docs/companion-voice.md` builds on its numbers |

Three were deleted in December 2026 with the host-fed blitter. `panelsweep/` searched for the
display bus before the pin map was known, and the pin map is settled. `panel/` woke the panel from
that pin map, which the pulse firmware does on every boot. `psram/` asked whether bands blitted out
of a PSRAM framebuffer reached the glass intact, a question about the blitter's draw path that LVGL
does not share. Their findings are below and in the git history.

## What the hardware taught us

1. **A search whose success and whose failure look identical is not a search.** `panelsweep/` (a
   bring-up sketch, since deleted) hunted the display bus using the tearing line as an oracle. It
   found the pins that silenced the panel, and then carried on past the hit instead of stopping, so
   it could not say which combination did it, and produced two thousand more "candidates" against a
   line that was already dead.
2. **And the mirror of that, which is the one worth remembering.** Once the pin map was known, a full
   initialisation brought the controller back and the tearing line stayed at zero — which read exactly
   like a panel that was still dark. It was not. Arduino_GFX's init does not enable tearing, and the
   original 58 Hz had come from the firmware that shipped on the board. One command (`0x35`) restored
   it. The panel had been refreshing the whole time; the *instrument* was off. That is the same error
   as the I2C scan above, pointing the other way.

## Known gaps

- **The IMU drives no navigation, by decision.** `src/sensors.h` carries the argument: a page that
  turns because somebody set a mug down next to it is a worse device. `src/pulse_imu.cpp` reads it
  and keeps to that argument: nothing pages or opens on motion. A shake wakes the screen and makes the companion hop, lying face down sleeps it, and
  turning it over makes the companion tumble.
- **There are no side buttons to be unused.** `tools/probe/` did measure external pull-ups on GPIO 1, 2 and
  21 alongside the bus pins; reading them as "what a side button looks like" was an inference laid
  over a measurement, and nothing has ever confirmed a button behind them. The BOOT button is the
  bootloader's, not an input.
