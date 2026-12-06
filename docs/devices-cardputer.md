# The M5Stack Cardputer ADV

The Cardputer ADV (K132-ADV) is a card-sized ESP32-S3 computer with a 240x135 screen and a 56-key
keyboard. Anchor runs on it as an app pack built against flint, the Cardputer platform in this
repository.

The unit is independent. It joins Wi-Fi itself, fetches from the OpenSea API, and draws what it gets.
No desktop drives it, and the USB cable is for flashing and for reading its serial log. The NDJSON
surface link to a desktop host, its host adapter (`apps/streamdeck/src/adapters/cardputer.ts`) and the
proposal queue planned over that cable were removed in December 2026. They are in the git history,
and [AGENTS.md](../AGENTS.md) records why the devices became independent.

- Build, flash and simulate: [device development](device-development.md), and
  [apps/cardputer/README.md](../apps/cardputer/README.md) for the app pack and a first-app guide.
- The platform: [platform/cardputer/](../platform/cardputer), with its view contract in
  [docs/APPS.md](../platform/cardputer/docs/APPS.md) and its rules in
  [docs/RULES.md](../platform/cardputer/docs/RULES.md).
- Party mode: [party.md](party.md).
- The units on hand and what was measured on each: [device hardware](device-hardware.md).

## What runs on it

The unit runs Anchor OS, the same system as the ESP32 panel ([os.md](os.md)). It boots to a
launcher of the four places from `apps/shell/places.h`, two by two, under a header that says Anchor.
`FLINT_PROFILE_VIEWS` in `apps/cardputer/platformio.ini` names exactly those four, so flint's launcher
draws them as tiles rather than its carousel. The status bar says Anchor on every screen; the board
and build appear only on Settings, About.

| Key | Place | What is there |
|---|---|---|
| `1` | Play | Party, Floor Guess, Reflex, Maze |
| `2` | Market | Trending tokens and token detail |
| `3` | Me | Your name and your scores |
| `4` | Settings | Wi-Fi, sound, brightness, about |

The keys do the same thing on every screen. Arrows move, Enter opens, and Escape (the backtick key,
or the G0 button on the top edge) backs out one level: out of a token, a game, a Wi-Fi sub-screen or
About first, then out of the place to the launcher. Inside Play and Settings the rows are numbered
and the number opens the row. Every screen has a header with its title, the content, and one line of
hints at the bottom ("[ok] opens", "[esc] back"). Games, Wi-Fi and the rest are ordinary flint views
that a place finds by name (`view::find`) and hosts, so Escape from them returns to the list they
were opened from.

Market shows the trending tokens the unit fetched, six rows at a time, with "[ok] opens" and the
position ("3 of 8") in a strip at the bottom. The arrows move the cursor, `ok` opens a token, and
`tab` or left and right step through three facets: Overview, Holders and Activity. Escape or `del`
backs out. A facet never draws holders or activity that belong to a different token, and a token is
identified by chain plus full address. An identity that cannot be used whole is rejected, not
shortened into a different one.

With no key, no Wi-Fi, or no live list yet (still joining, or the fetch failed before any list
landed, as behind a hotel captive portal), Market browses the dated snapshot instead: all 20 tokens
from `opensea/core/snapshot.h` (OpenSea trending on 2026-12-05, generated from
`opensea/fixtures/trending-2026-12-05.json`). The header reads "snapshot Dec 5" in the warning colour
with a short reason beside it ("no key in build", "no wi-fi yet", "fetch failed"). A snapshot row
opens on Overview with "recorded Dec 5, not live"; Holders and Activity say the snapshot has prices
only, and nothing is requested. The first live list replaces the snapshot. A token opened from the
snapshot stays a snapshot reading until it is closed.

Floor Guess is higher or lower on Market's own trending rows. With no key, no Wi-Fi or no list yet it
deals from all 20 snapshot rows, shuffled, and says "snapshot Dec 5, not live" on screen. A game
keeps its deck; the next game takes the live list once there is one. Party is the same question for
a table of units over ESP-NOW, and `P` in its menu starts a practice game against computer players
that needs no radio and no network ([party.md](party.md#practice)). Reflex is the template game the
README's first-app guide copies. Maze is one of flint's own examples, a marble steered by tilting
the unit. Calm, flint's breathing view, was on the unit until Anchor OS and came out as something
nobody came back to. Beat, flint's drum machine, was tried and dropped because the ADV's speaker
cannot carry it.

Me shows your name, the one Party plays under (left and right change it), and your scores across
the offsite: party points, games and wins, the best Floor Guess streak, and how many Floor Guess
cards you got right. They are `shell::PlayerStats` from `apps/shell/player_stats.h`, stored in NVS
under `me/stats` as the encoded bytes in hex, so they survive a restart. Every finished party game
counts, practice included, and every Floor Guess answer. Floor Guess's old best streak
(`floor.best`) is carried into the stats once and removed.

Settings holds Wi-Fi (flint's Setup view: scan, pick a network, type the passphrase, save it to NVS),
sound (on or off for every chirp on the unit), brightness (low, medium, high) and About (board,
build, free memory, Wi-Fi, battery and uptime). The same three chirps play everywhere: a tap
confirm, a right answer and a wrong one, and a win plays the win tune.

## Where firmware lives

The app is in `apps/cardputer/`. The platform is flint, in `platform/cardputer/`.
`apps/cardputer/platformio.ini` is the only glue. It reaches flint through `apps/cardputer/flint`, a
symlink to `../../platform/cardputer`, because flint.ini's first rule is that every PlatformIO
source pattern points down from the project.

flint used to be a git submodule pinned to `ryanio/cardputer`. In December 2026 its tree was imported
as plain files from `617f3bf`, so cloning Anchor to flash a unit takes one command. flint's history up
to that commit is in the archived [github.com/ryanio/cardputer](https://github.com/ryanio/cardputer).
On import, flint's apps moved from `src/views/` to `platform/cardputer/examples/`, so `src/` is the
platform alone and an app pack names the examples it wants. flint's `AGENTS.md` became
`platform/cardputer/docs/RULES.md`, because this repository allows one rules file.

Anchor's files stay out of flint's tree for two reasons. Someone flashing Anchor should find Anchor on
the unit, not ten unrelated flint apps. Someone reading flint should not find Anchor's code in it.
Anchor builds against flint's public seams (`flint.ini`, profiles in build flags, `view::appBegin`,
`view::View::art`), none of which mention Anchor.

flint's own GitHub workflows did not come along:

| flint check | Now |
|---|---|
| network state tests (`test/net_*_test.cpp`) | `scripts/firmware-host.test.ts`, in CI |
| generated files match their sources (`tools/fixtures/bundle.py --check`) | `scripts/firmware-host.test.ts`, in CI |
| every build compiles | CI builds the ADV target and the simulator. flint's all-examples build is not in CI |
| clang-format 21.1.2 | not ported. It needs a pinned Python package, and Anchor's sources have never been held to it |
| the daily check of flint's third-party APIs | not ported. Only flint's examples read those APIs |

## Credentials on the device

A unit carries a read-only OpenSea API key and, when a view needs them, public wallet addresses. An
address is configuration: what it holds is public onchain data, and the read-only key is enough to
read it.

No credential that can act goes on the device. A PAT carries whatever scopes it was created with,
which can include write scopes, so a PAT never goes on a Cardputer. See
[security.md](security.md#tokens-and-credentials).

The key comes from `apps/cardputer/src/secrets.h`, which is gitignored; `secrets.h.example` shows the
shape. Use a key scoped for the unit, not the one `anchor-service` runs with, so a lost unit can be
revoked without touching the desktop. Without the file the reader compiles to a `Disabled` state that
says so on screen and makes no request. flint's rules say no secret goes on a device at all.
`FLINT_PROFILE_NETWORK=1` in `platformio.ini` overrides that on purpose for this build, and the
comment there says why. Wi-Fi is typed on the unit in Settings, so a unit handed out does not need a
network baked in.

Nothing on the Cardputer can ask for a signature, a purchase or a transfer. The keys move a cursor,
open a token and step between facets.

## Network and fetching

The fetch, its TLS client and the status sentences are in `apps/cardputer/src/standalone.cpp`. The
request URLs and response readers in `opensea/core/`, the text cleaning in
`platform/common/display_format.h` and the freshness wording in `platform/common/freshness.h` are
shared with the ESP32. Both units ask the same URL, read the same rows and format a price the same
way. Host tests read the recorded responses in `opensea/fixtures/` and pin the displayed values in
`opensea/fixtures/golden.json`, which `scripts/opensea-golden.test.ts` also holds the desktop's
TypeScript readers to.

The trending list refreshes every 60 s, or every 15 s after a failure.

### One worker, one request slot

Anchor runs one persistent background worker (core 0, priority 1, 12 KB stack) and one request slot.
The main loop owns what is drawn, and the worker copies a finished result in under a short lock.
Leaving Anchor, closing a token before its data arrives, or changing networks cancels interest in
the request. Cancellation never destroys a TLS object from another task. The slot stays busy until
the worker returns, and a generation check throws away a result nobody wants any more.

Timeouts: connect 8 s, TLS handshake 15 s, read 8 s, and an absolute 10 s budget for streaming the
body. DNS has no portable cancellation hook, so it is bounded only by its library.

### Wi-Fi

flint remembers up to four networks. A new password is saved only after association succeeds, and a
failed replacement restores the previous network. Association does not prove internet access: the
OpenSea request reports authentication, HTTP and transport failures separately.

Two findings from 2026-09-26, in a new apartment:

- The ESP-IDF refuses a scan while the station is connecting and aborts a scan when a connect
  starts. Out of range, flint's retry loop is connecting for most of each cycle, so a rescan came
  back empty until it was pressed several times. flint `d8ff2a4` pauses the join for a scan, resumes
  it straight after, says "the scan did not run" when a scan cannot start within 3 s, and lists a
  network with several access points once.
- Setup printed the saved network's name as if the unit were on it. It now reads `saved  <name>`
  until the unit has joined.

Once a join to the saved network fails, the reader says "Wi-Fi not found: Settings" until the unit is
online or a different network is chosen. flint reports `Failed` only between retries and `Joining`
during each one, so the sentence is sticky and remembers which network failed. Clearing it on every
network revision did not work, because each retry advances the revision.

Hotel captive portals have not been tested on hardware. An iPhone hotspot is the planned fallback.

### TLS root certificates

`platform/cardputer/src/ca_roots.h` holds the root CAs for every host the firmware talks to, as one
PEM buffer passed to `WiFiClientSecure::setCACert`. `api.opensea.io` sits behind Cloudflare, which
can move its edge certificates between Google Trust Services and Let's Encrypt, on either key type,
without notice. The bundle carries GTS Root R1 and R4 and ISRG Root X1, X2, YE and YR so a rotation
does not read as "could not reach api.opensea.io" on every unit. The file lists the refresh
commands.

## Freshness on screen

The trending rows stay on screen when the network drops or a refresh fails. The strip above them
says how old they are: "live, just now" while fetching normally, and "stale" in the warning colour
with the reason while the unit cannot refresh. After the first minute the label carries the age, as
in "stale, 4m ago". It counts in minutes because a changed label repaints the whole screen. An open
token carries the age of its own reading, which stops advancing if the token leaves the list.

In the simulator, `ANCHOR_SIM_STATE=lost ANCHOR_SIM_LIST_AGE_MS=240000` shows a four minute old list
on a unit that has lost its network. `ANCHOR_SIM_STATE` also takes `disabled`, `nocreds`, `failed`
and `unreachable`; `disabled` and `nocreds` never get a list, so they show the snapshot browse.

## The health line

While Anchor is browsing, a keyed build prints one line a minute to serial:

```
anchor-cardputer: health up=120s heap=... largest=... heap_min=... worker_stack_min=... http=200 trending=online rows=8 list_age=14s battery=87%
```

`heap_min` is the lowest free heap since boot, `worker_stack_min` the fetch worker's stack
high-water mark in bytes (0 before its first request), and `list_age` the age of the rows, or -1
before the first list. On 2026-09-23 a unit went silent over USB overnight with nothing recorded
about when. A capture of these lines is how the next occurrence gets a time and a memory trend. The
simulator cannot show the line, because it swaps out the fetcher that prints it.

## Hardware findings

Things learned about this hardware that a datasheet does not say. Vendor specifications are in
[device hardware](device-hardware.md).

### Board and memory

ESP32-S3FN8 on a Stamp-S3A, 8 MB flash (`default_8MB.csv` partitions), no PSRAM. On the first unit
(2026-08-18) TLS fit with 186 KB of heap to spare. The Arduino loop task runs a TLS handshake, and its
default 8 KB stack is not enough, so flint sets `ARDUINO_LOOP_STACK_SIZE=16384`. flint's menu carousel
holds a 42 KB sprite while it slides and frees it when a view opens, because network apps need
that memory for TLS. Anchor's four-tile launcher draws straight to the panel and holds no sprite.

### Not a v1.1

Write against the ADV, not the original Cardputer or v1.1. The ADV has a TCA8418 keyboard controller
(the older boards use a 74HC138), ES8311 audio, a BMI270 IMU and a 1750 mAh battery. The 1400 mAh
base battery plus Stamp cell belongs to the older models. An earlier version of this doc described a
v1.1 and concluded there was no IMU. A vendor list for a nearby model is not a measurement of the
unit you have.

### USB serial

Serial goes out the USB-C port, which is the S3's native USB. The board definition sets
`ARDUINO_USB_MODE=1` but not `ARDUINO_USB_CDC_ON_BOOT=1`, and without the second flag the core points
`Serial` at UART0, where nothing listens. A Cardputer and a Waveshare ESP32 enumerate with the same
Espressif USB descriptor, so the port name does not say which board is attached until it speaks.

### Keyboard

M5Cardputer 1.1.1 is the first release that reads the TCA8418. Older releases read no keys on this
board.

There is no enter key. The return key prints `ok`, and the arrows are the orange legends on `;` `.`
`,` `/`. Every hint names a key by its printed legend, and flint draws any `[key]` in text as a
keycap (flint `5b4dc06`). The legends are in
[KEYBOARD.md](../platform/cardputer/docs/KEYBOARD.md).

`Keyboard.isChange()` consumes the change it reports. `view::loop` is its one caller, and anything
else that peeks at it eats keypresses. A fetch started under a held key eats the next keypress too,
so Anchor records the intent on the keypress and starts the request in `tick()` once the key is up.

### Display

ST7789V2, 240x135. flint's status bar takes the bottom 12 rows, leaving a 123-row body. The status bar
shows the battery level, with a `+` while charging and `--` when M5Unified cannot read it.

Moving the cursor on the trending list repaints only the rows the cursor crossed, the row above them
and the position line, through the same painter as a full paint. In the simulator, twenty frames of
cursor moves were byte-identical to a build that always painted in full. Frame time on the panel has
not been measured.

Two text traps: a line with a `[key]` keycap lands where asked only with a `top_` text datum, and
`fonts::Font4` draws `$` as a pound sign.

### Battery and power

The status bar and the health line read `M5.Power.getBatteryLevel()`. Battery life has not been
measured, and the health line exists partly for endurance runs.

### IMU

The BMI270 is read through flint's `motion::`, never `M5.Imu` directly. The axes are settled: flat
and screen up the unit reads 0, 0, +1g. M5Unified brings the IMU up inside `M5Cardputer.begin`.

Anchor had tilt-to-page and removed it after it was felt in a hand. A unit carried around, set down
and picked up again paged itself, which a person cannot tell apart from a fault. Maze still reads
tilt, because there the tilt is the input.

### Speaker

Not good enough for an eight step drum machine, measured by trying one (Beat). Nothing else on the
unit has tested it.

### The task watchdog: a worker that waits must yield

The sdkconfig in use panics when core 0's idle task has not run for 5 s
(`CONFIG_ESP_TASK_WDT_PANIC=y`, `CONFIG_ESP_TASK_WDT_CHECK_IDLE_TASK_CPU0=y`). The fetch worker runs
at priority 1 on core 0, above idle, so any loop on it that waits without blocking starves idle and
reboots the unit.

Arduino's `Stream::timedRead` is such a loop: it calls `read()` until a byte comes or the stream
timeout (8 s here) passes, and ArduinoJson reads every byte through it. Until December 2026,
cancelling a request made the body stream answer -1 at once, and `timedRead` spun on that for 8 s. A
body that stalled for over 5 s did the same.

`BoundedBodyStream` in `apps/cardputer/src/standalone.cpp` overrides `readBytes` with the loop in
`apps/cardputer/src/bounded_read.h`, which returns on cancellation and calls `vTaskDelay(1)` on every
empty poll. `apps/cardputer/host/bounded_read.cpp` tests it. Any new code that waits on a task above
idle on core 0 needs the same. This was found by reading the code and the sdkconfig. The reboot has
not been reproduced on a unit, and the fix has been tested only on the host.

## What is not verified

CI builds the ADV target and runs the real `view`, `ui` and `store` code in the simulator. Host
tests cover cancellation, result publication, token identity and the bounded read. None of these
can measure:

- whether typing and exit stay responsive during TLS timeouts and repeated network switches;
- captive portals;
- battery life;
- frame time on the panel;
- the watchdog reboot and its fix on a unit.

## Ideas not built yet

- Type to filter the trending list. The keyboard is the Cardputer's one input no other Anchor
  device has, and the removed host design used `/` for it. A filter narrows rows already on the unit
  and is never sent to the API as a query.
- A portfolio view from public wallet addresses. `opensea/core/portfolio.h` exists and the ESP32
  shares that code, but `standalone.cpp` reads only trending and token detail today. Read every
  address in the list, and label a partial total rather than trimming it.
- ESP32 ideas (the RTC for a "stale since" clock, the Auction Hourglass and Agent Memory Shrine
  pages) are tracked in [devices-esp32.md](devices-esp32.md).

Closed, so not to be proposed again: battery percentage (flint's status
bar shows it), tilt-to-page (removed, see [IMU](#imu)), touch (the ADV has no touch panel), and an
approval or proposal surface (no device in the Anchor family approves anything, and the unit cannot
reach the desktop's loopback service).
