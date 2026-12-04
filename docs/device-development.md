# Device development

Anchor has two supported independent firmware targets:

| Target | Hardware build | Desktop simulator |
|---|---|---|
| `cardputer` | M5Stack Cardputer ADV Anchor profile | flint and M5GFX with SDL |
| `esp32` | Waveshare ESP32-S3-Touch-AMOLED-1.8 V2 app in `apps/esp32/pulse/` on `platform/esp32/` | LVGL against a 368x448 framebuffer |

The ESP32 driver is based on one measured V2 unit. The revisions of the other intended units have
not been observed. Check each back label against the
[`physical device inventory`](device-hardware.md) before treating it as a V2 board.

## Flash from a Mac in 5 minutes

Both boards plug in over USB-C, need no driver, and show up as `/dev/cu.usbmodem*` on macOS and
`/dev/ttyACM*` on Linux. The first bootstrap downloads the board toolchains, about 1 GB, so start it
before you need it.

1. Install the prerequisites once. The Command Line Tools give the compiler, `make` and `ar`;
   Homebrew's `node` is the Node 26 that [`.node-version`](../.node-version) pins, and
   `python@3.12` runs PlatformIO.

   ```bash
   xcode-select --install
   brew install node python@3.12
   ```

2. Clone and bootstrap. `bootstrap` creates PlatformIO in its own venv and downloads the pinned,
   checksum-verified Arduino CLI, then installs the board packages. It does not touch anything
   outside the checkout.

   ```bash
   git clone https://github.com/ryanio/anchor.git && cd anchor
   npm ci
   node scripts/device.ts bootstrap cardputer   # or esp32, or all
   ```

3. Plug in one unit and flash it. `flash` builds from the pinned toolchain, reads the chip first,
   and writes only the app, so the unit keeps its saved Wi-Fi.

   ```bash
   node scripts/device.ts flash cardputer       # M5Stack Cardputer-ADV
   node scripts/device.ts flash esp32           # Waveshare ESP32-S3-Touch-AMOLED-1.8
   ```

4. Watch it boot. Ctrl+C stops the monitor.

   ```bash
   node scripts/device.ts monitor cardputer
   ```

A Cardputer and a Waveshare display look identical on USB (both `303a:1001`). With more than one
unit attached, `flash` lists the ports and asks for `--port`. Add `--dry-run` to run every check
without writing.

Without a `secrets.h` the unit's OpenSea reader is compiled in its disabled state, and `flash` says
so. With one, the key is compiled into the image and stored in plain text in the unit's flash, where
anyone holding the unit can read it over USB. Only ever build with a read-only key.

### What `flash` checks before it writes

- The port is free. A serial monitor or logger holding it steals bytes from esptool, and that has
  stranded a unit in its ROM bootloader before. `flash` names the process (`lsof` on macOS, `/proc`
  on Linux) and stops.
- The chip is the board you named: an 8 MB Cardputer or a 16 MB Waveshare, read with the esptool
  inside the pinned toolchain. A wrong board stops before anything is built or written. Pass
  `--expect-mac <mac>` to pin one exact unit.
- The unit's partition table matches the build's, and its OTA selection boots `app0`. The app is
  written at the `app0` offset read from the build's own partition table (`0x10000` for both boards
  today). If either check fails, writing only the app would not change what runs, so `flash` stops
  and suggests `--full`.

After writing, esptool verifies the data on the unit and resets it, and `flash` prints the image size
and hash.

### Recovering a unit

- **esptool cannot connect.** Unplug the unit and plug it back in, then run `flash` again. A unit
  that stopped answering once came back this way.
- **Still nothing, or the screen stays dark.** Hold **G0** (Cardputer, the button on the side) or
  **BOOT** (Waveshare) while plugging the cable in. That starts the ROM download mode, which always
  answers. Run `flash` again, then unplug and replug to boot the new image.
- **New, bricked, or running other firmware.** `node scripts/device.ts flash <target> --full` writes
  the bootloader, partition table, OTA selection and app as one image from `0x0`. It erases saved
  Wi-Fi and everything else on the unit.

## Prerequisites

Use the Node version in [`.node-version`](../.node-version), plus `git`, Python 3 with `venv`, `make`,
a C and C++ compiler, `ar`, SDL2, and ImageMagick. SDL2 and ImageMagick are only for the simulators;
building and flashing need neither. On macOS, install the Xcode Command Line Tools for the system
compiler, `make`, and `ar`, then install the remaining packages:

```bash
xcode-select --install
brew install node python@3.12 sdl2 imagemagick
```

On Ubuntu, install the packages used by the firmware CI job:

```bash
sudo apt-get install build-essential libsdl2-dev imagemagick python3-venv
```

On Arch and Omarchy, install `base-devel`, `python` and `imagemagick`, plus Arch's SDL2 package for
the Cardputer simulator:

```bash
sudo pacman -S --needed base-devel python imagemagick
```

On Linux, if esptool reports "permission denied" on `/dev/ttyACM0`, add yourself to the group that
owns it (`ls -l /dev/ttyACM0` shows it: `uucp` on Arch, `dialout` on Ubuntu) and log in again.

The repository command is the supported entry point for both targets. Run the root bootstrap first
in a new worktree, then bootstrap the device toolchains:

```bash
npm ci
node scripts/device.ts bootstrap all
node scripts/device.ts doctor all
```

`bootstrap` installs the Arduino CLI and PlatformIO Core versions recorded in
[`platform/toolchain.json`](../platform/toolchain.json) when they are missing. Arduino CLI is downloaded
from its GitHub release for macOS (Apple Silicon or Intel) or Linux (x86_64 or arm64) and checked
against the SHA-256 pinned in the manifest before it is unpacked to `.cache/device/bin/arduino-cli`.
PlatformIO Core is installed with `pip` into `.cache/device/platformio/venv`, using the first of
`python3.12`, `python3.13`, `python3.11`, `python3.10` and `python3` on `PATH`. PlatformIO 6.2.0 is
unproven on Python 3.14 and later, so a named older Python wins, and bootstrap warns when it has to
use a newer one. Set `ANCHOR_PYTHON` to choose the interpreter. Local runs may instead provide the
exact versions on `PATH`, or set `ANCHOR_ARDUINO_CLI` and `ANCHOR_PIO` to their binaries, and
bootstrap then installs neither.

A venv's `python` is a symlink to the interpreter that created it. When Homebrew removes that Python
on an upgrade, every script in the venv fails to start, and the error names the script (`pio`)
rather than the missing interpreter. The device command checks for that, says which interpreter is
gone, and prints the command that recreates the venv. `bootstrap cardputer` rebuilds it in place.

Bootstrap then installs the pinned direct board packages and libraries and the vendor source. flint,
the Cardputer platform, is plain files in `platform/cardputer/` and needs nothing fetched. The board
packages resolve their compiler support tools as transitive dependencies.
Device toolchain state and board output stay under `.cache/device/`:

- `arduino/` holds Arduino data, downloads, and the user library directory.
- `platformio/` holds the PlatformIO virtual environment, packages, and cache.
- `vendor/` holds pinned vendor source checkouts.
- `tools/` holds the native Arduino ctags fallback on Apple Silicon.
- `bin/` holds the Arduino CLI that bootstrap downloads.
- `build/` holds board and Cardputer simulator output. `sim/` holds smoke-test frames.
  `build/flash/` holds the merged image `flash --full` writes.

The ESP32 simulator keeps its compiled LVGL archive under
`apps/esp32/sim/build/`, its existing local compiler cache. CI does not cache either
build directory or simulator frames.

Arduino's ESP32 core currently supplies an x86_64 `ctags` helper on macOS. It cannot execute on an
Apple Silicon machine without Rosetta. On that architecture, bootstrap builds the pinned Arduino
ctags source into `.cache/device/tools/ctags-native/` and passes it to Arduino CLI for compilation.
It does not replace a system tool or the downloaded core helper.

Nothing depends on a global Arduino library directory or PlatformIO package cache. `doctor` checks
the exact CLI and installed package versions and exits nonzero when any prerequisite is absent or has
drifted.

Cardputer bootstrap installs the platform and its compiler dependencies first, then installs the
complete pinned library set from a generated `platformio.ini` without resolving library dependencies
again. M5Cardputer's broad ranges could otherwise install newer M5Unified and M5GFX versions before
their direct pins were processed. Keep the manifest's library dependency set complete when changing
pins. A fresh library install followed by a real build checks that no newer copies are introduced.

Build both physical targets and run both simulator smoke tests with:

```bash
node scripts/device.ts build all
node scripts/device.ts sim all
```

Replace `all` with `cardputer` or `esp32` to work on one target. Every command requires exactly one
target and fails when any requested action is skipped or incomplete. The build command compiles the
Cardputer ADV `cardputer-adv-anchor` environment and the ESP32 `apps/esp32/pulse/` sketch. The simulator command
runs both programs headlessly and requires each to produce its expected smoke output. The ESP32
also taps through Explore, a token, Back, Portfolio, and Wi-Fi, checking visible labels on the
actual LVGL screen, including partial portfolio coverage, a lost feed, and a 32-network scan
followed by keyboard input. Forget-network checks verify that cancellation preserves the saved profile
and confirmation removes it. Text checks fail for hidden or fully clipped labels. Simulator assertions
and draw-layer allocation failures stop the process; each interaction run also has a 30-second timeout.
Simulator credentials and readings are fixtures. `first-join` starts from a unit with nothing
saved and joins a listed network through the keypad; `keypad-join` does the same for a hidden one. `sim esp32` also compiles and runs the trending
reader both firmwares share against a captured live response, because that test needs the
bootstrapped ArduinoJson.

The normal build preserves local firmware behavior. If there is no untracked `secrets.h`, the
OpenSea network reader compiles to its explicit disabled state. In CI, `CI=true` also runs a second,
temporary compile with an obvious nonsecret placeholder. That compile must show that the real HTTP
reader and ArduinoJson inputs were compiled, and the linked image must contain the placeholder. The
temporary header and its output directory are removed even when the check fails, so CI does not leave
a flashable image containing the placeholder. No real credential is needed for build or simulation.
`CI=true` refuses local firmware `secrets.h` files, because those would take precedence over the
temporary header. Use a clean checkout for this check when your development tree has credentials.

After a keyless build, `node scripts/device.ts image <target>` merges the bootloader, partition
table, OTA selection and app into `.cache/device/build/flash/<target>-full.bin`, an image written
from `0x0`. It refuses while a local `secrets.h` exists and deletes an image that contains the CI
placeholder. CI runs it after each physical build and uploads the result as the `firmware-cardputer`
or `firmware-esp32` workflow artifact, kept for 30 days. Those images are groundwork for a browser
flasher; nothing publishes them yet.

CI caches only downloaded dependencies. Board images and simulator results are rebuilt when firmware
inputs change. Cardputer and ESP32 run as parallel jobs with separate dependency caches. A change
inside one target selects that target; shared firmware, toolchain pins, device scripts, and build
configuration select both. Documentation and known independent workspaces skip compilation.
Unknown paths or an unavailable Git comparison select both targets. Each cache key includes
`platform/toolchain.json`, so bootstrap validates the pinned dependency set after a pin changes.
Each selected target runs its simulator before the slower physical builds to report failures sooner.

`doctor`, `bootstrap`, `build` and `sim` never upload to hardware; only `flash` does, and it refuses
to run under `CI=true`. A simulator checks layout, state transitions, and host-side
logic. It cannot measure panel addressing, color order, touch coordinates, radio behavior, battery
life, or physical controls. Record hardware findings in the relevant device document before changing
a driver:

- [`docs/devices-cardputer.md`](devices-cardputer.md)
- [`docs/devices-esp32.md`](devices-esp32.md)
