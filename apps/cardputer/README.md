# Cardputer firmware

**The app is here. The platform is [`platform/cardputer`](../../platform/cardputer).**

Anchor runs on the M5Stack Cardputer ADV through **flint**, Ryan's Cardputer firmware. The unit can
fetch and render public OpenSea discovery data on its own. The USB link is a compatibility path and
is not required away from a desktop. flint supplies the view contract, status bar, keyboard layer,
network setup, and a simulator at the real 240x135 geometry. It lives in this repository as plain
files at [`platform/cardputer/`](../../platform/cardputer), imported from
[github.com/ryanio/cardputer](https://github.com/ryanio/cardputer) at `617f3bf`; that repository is
archived and holds flint's history up to that commit. Anchor's views, on-device data reader, optional
host link, simulator fixtures, and menu art live here.

This is a change of mind, and the reasoning is in
[`docs/devices-cardputer.md`](../../docs/devices-cardputer.md#where-firmware-lives). The short
version: someone installing Anchor should not find ten unrelated flint apps on the unit, and someone
reading flint should not find Anchor's wire protocol in it.

```
apps/cardputer/
├── platformio.ini      the two Anchor builds
├── src/anchor.cpp      the view and its local navigation
├── src/standalone.*    the on-device OpenSea reader
├── src/floor_guess.cpp higher or lower on the trending list, rules in floor_rules.h
├── src/reflex.cpp      the template game to copy
├── host/               host C++ checks, run by scripts/firmware-host.test.ts
├── src/cable.*         the optional host link over USB C
├── src/art.h           generated, the menu icon flint's atlas no longer carries
├── sim/cable_sim.cpp   the same link in the simulator, replaying a real capture
└── flint -> ../../platform/cardputer   a symlink: menu, ui, keyboard, store, simulator
```

## Why `flint` is a symlink

flint.ini's first rule is that every PlatformIO source pattern points *down* from the project, because
a pattern that climbs out with `..` puts its objects in a directory every environment shares, and a
simulator build and a device build then overwrite each other. The link keeps flint down from this
project without moving either. Git stores it as a link, so a normal clone on macOS or Linux needs
nothing extra. A checkout with `core.symlinks=false` writes it as a one-line text file instead, and
`node scripts/device.ts doctor cardputer` says so before a build fails somewhere less obvious.

flint's own apps are its `examples/`. This build compiles two of them, Maze and Calm, by naming their
files in `platformio.ini`; the rest are not compiled at all.

## Building and simulating

Use the repository-level device command from the repository root. It installs the pinned PlatformIO
packages under the repository, then builds the Cardputer ADV target.

```bash
node scripts/device.ts bootstrap cardputer
node scripts/device.ts doctor cardputer
node scripts/device.ts build cardputer
node scripts/device.ts sim cardputer
```

These commands compile and simulate. They do not flash hardware. See
[`docs/device-development.md`](../../docs/device-development.md) for the shared workflow and cache
locations.

The Anchor profile includes Anchor, Floor Guess, Maze, Calm, Reflex, and the network Setup view.
Anchor reads public OpenSea data directly when a read-only API key is present in the local secrets
header. Without one, the reader compiles to an explicit disabled state. Secrets remain local and are
never passed on the command line or committed.

Floor Guess is higher or lower on the trending tokens Anchor fetches: one card shows its 24h volume
or 24h move, and you call whether the next card's is higher or lower. It runs Anchor's own fetch
(`standalone.cpp`, the same worker and endpoint), and deals from a saved deck dated 2026-09-23 when
there is no key, no Wi-Fi, or no list yet. The screen says which deck it is. Reflex is the small
template game in the section after next.

## A view must be named in `FLINT_PROFILE_VIEWS` or it never appears

Every `.cpp` in `src/` is compiled, and every view registers itself with `VIEW_REGISTER`. That
is not enough to put it on the unit. flint only lets a view into the menu when its `.name` is in the
profile list in `platformio.ini`:

```ini
-DFLINT_PROFILE_VIEWS='"Anchor,Floor Guess,Maze,Calm,Reflex,Setup"'
```

A view missing from that list builds cleanly, links into the image, and is never shown. Nothing
warns you. The name must match `.name` exactly, spaces included. The simulator's startup line
`view: N views registered` is the quickest check that the count went up.

## Make your first Cardputer app in 10 minutes

[`src/reflex.cpp`](src/reflex.cpp) is a whole game in about a hundred lines, most of them
comments: wait for green, press a key, see your time. Copy it.

1. Copy and rename the file. From this directory:

   ```bash
   cp src/reflex.cpp src/mygame.cpp
   ```

2. In `mygame.cpp`, rename `kReflex` (both places, including the `VIEW_REGISTER` line) and change
   `.name`, `.source`, and `.order`. Two views with the same `.name` would fight over one menu card.
3. Add your `.name` to `FLINT_PROFILE_VIEWS` in `platformio.ini` (the section above says why).
4. Look at it without a unit, from the repository root:

   ```bash
   node scripts/device.ts sim cardputer
   .cache/device/build/platformio/sim-anchor/program --shot /tmp/mygame --keys "5zz" --quit-after 4000
   ```

   The menu card's digit is its position, so `5` opens the fifth view. `--shot` writes a PPM frame
   before each scripted key, 420 ms apart. Without `--shot`, and with a display, the program opens a
   window you can type into.
5. Build the firmware: `node scripts/device.ts build cardputer`.
6. Flash it. Plug the Cardputer in over USB C and find its port (`ls /dev/cu.usbmodem*` on a Mac),
   then from this directory:

   ```bash
   pio run -e cardputer-adv-anchor -t upload --upload-port /dev/cu.usbmodemXXXX
   ```

   Use the PlatformIO the bootstrap installed (`.cache/device/platformio/venv/bin/pio` at the
   repository root) if `pio` is not on your path. A `node scripts/device.ts flash cardputer` command
   is being added and may exist by the time you read this: run `node scripts/device.ts` with no
   arguments to see.

The view contract (the five hooks, the status bar, keys, colours, storage) is in
[`platform/cardputer/docs/APPS.md`](../../platform/cardputer/docs/APPS.md). Two traps the template already avoids: a line with a
`[key]` keycap in it only lands where you asked with a `top_` text datum, and `fonts::Font4` draws
`$` as a pound sign.

## Looking at it without hardware

The simulator is flint's. It runs Anchor's real view against M5GFX's SDL panel driver at the real
geometry. Captured fixtures stand in for network and optional host input, so it needs no hardware or
credential.

```bash
node scripts/device.ts sim cardputer
```

## Driving it from here

```bash
node apps/streamdeck/src/cli.ts --cardputer                 # find one, and make it prove what it is
node apps/streamdeck/src/cli.ts --cardputer /dev/ttyACM0    # or name the port
node apps/streamdeck/src/cli.ts --list                      # what is attached
```

`--cardputer` with no path waits for the device's `hello` before it paints anything. Every ESP32-S3
with native USB enumerates through the same Espressif JTAG/serial descriptor whatever is running on
it, so a matching port name identifies a chip family and not a device — the board on this desk that
looked exactly like a Cardputer turned out to be an unrelated N16R8 devkit.

## Regenerating what is generated

Two files here come out of flint's own tools and are never hand edited.

```bash
# the menu icon. flint's atlas has no Anchor id, so the app carries the bitmap
cd ../../platform/cardputer && python3 tools/icons/generate.py \
    --pack anchor:ANCHOR:32 --namespace anchorart --out ../../apps/cardputer/src/art.h

# the simulator's capture: real bytes off this adapter, not a hand typed approximation
node scripts/cardputer-session.ts --page portfolio
```

The capture goes into the `SESSION` literal in `sim/cable_sim.cpp`. Taking it under a different
Omarchy theme gives a different, equally valid capture; the one in the tree was taken with the data
service stopped, which is worth seeing on its own — every reading is a dash rather than a zero,
because a zero is a reading and there is nothing to read.

C++ here follows flint's `.clang-format`, symlinked as `.clang-format`, and flint pinned
clang-format 21.1.2 in its own CI. Newer releases disagree about the aligned string tables in
`src/anchor.cpp`; format with the pinned version or not at all. Anchor's CI does not run that format
check (see `docs/devices-cardputer.md`).

`platform/cardputer/` and this `flint` link are excluded in `biome.json`. flint's `site/` carries an
emscripten bundle that Anchor's lint rules report 594 errors in, none of them anyone's to fix.

## What is not verified

CI compiles the ADV target and checks the real `view`, `ui`, and `store` code in the simulator. The
simulator cannot measure the physical keyboard, USB throughput, radio behavior, battery life, or the
panel's appearance in a room. Those require a Cardputer ADV.

| Half | Where |
|---|---|
| The wire protocol | [`docs/devices-cardputer.md`](../../docs/devices-cardputer.md) |
| The host end | [`apps/streamdeck/src/adapters/cardputer.ts`](../streamdeck/src/adapters/cardputer.ts) |
| A capture for the simulator | [`scripts/cardputer-session.ts`](../../scripts/cardputer-session.ts) |
| The device end | this directory |
| The platform | `platform/cardputer/`, and its `docs/APPS.md` |
