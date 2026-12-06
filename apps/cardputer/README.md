# Cardputer firmware

**The app is here. The platform is [`platform/cardputer`](../../platform/cardputer).**

Anchor OS runs on the M5Stack Cardputer ADV through **flint**, Ryan's Cardputer firmware. It is the
same operating system as the ESP32 touch panel ([docs/os.md](../../docs/os.md)): four places, Play,
Market, Me and Settings, with the same names, order, colours and words. The unit fetches and renders
public OpenSea discovery data on its own, and the USB cable is for flashing it. flint supplies the
view contract, launcher, status bar, keyboard layer, network setup, and a simulator at the real
240x135 geometry. It lives in this repository as plain
files at [`platform/cardputer/`](../../platform/cardputer), imported from
[github.com/ryanio/cardputer](https://github.com/ryanio/cardputer) at `617f3bf`; that repository is
archived and holds flint's history up to that commit. Anchor's views, on-device data reader,
simulator fixtures, and menu art live here.

This is a change of mind, and the reasoning is in
[`docs/devices-cardputer.md`](../../docs/devices-cardputer.md#where-firmware-lives). The short
version: someone installing Anchor should not find ten unrelated flint apps on the unit, and someone
reading flint should not find Anchor's wire protocol in it.

```
apps/cardputer/
├── platformio.ini      the two Anchor builds
├── src/places.cpp      Play, Me and Settings, and the boot hook that names the OS
├── src/anchor.cpp      Market: the trending browser and token detail
├── src/os.*            what the places share: name, scores, sound, brightness, menu rows
├── src/standalone.*    the on-device OpenSea reader
├── src/floor_guess.cpp higher or lower on the trending list, rules in floor_rules.h
├── src/reflex.cpp      the template game to copy
├── src/party.cpp       Party, over ESP-NOW, rules in ../party/
├── host/               host C++ checks, run by scripts/firmware-host.test.ts
├── src/art.h           generated, the launcher icons flint's atlas does not carry
├── sim/standalone_sim.cpp  the on-device reader in the simulator, over captured responses
└── flint -> ../../platform/cardputer   a symlink: menu, ui, keyboard, store, simulator
```

## Why `flint` is a symlink

flint.ini's first rule is that every PlatformIO source pattern points *down* from the project, because
a pattern that climbs out with `..` puts its objects in a directory every environment shares, and a
simulator build and a device build then overwrite each other. The link keeps flint down from this
project without moving either. Git stores it as a link, so a normal clone on macOS or Linux needs
nothing extra. A checkout with `core.symlinks=false` writes it as a one-line text file instead, and
`node scripts/device.ts doctor cardputer` says so before a build fails somewhere less obvious.

flint's own apps are its `examples/`. This build compiles one of them, Maze, by naming its file in
`platformio.ini`, and Play lists it; the rest are not compiled at all.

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

## What is on the unit

The launcher is a 2x2 grid of the four places from [`../shell/places.h`](../shell/places.h). Arrows
move, `1` to `4` open a place directly, Enter opens the selected one, and Escape (the backtick key,
or the G0 button) backs out one level: out of a token, a game or a sub-screen first, then out of the
place. Every screen has a header with its title, the content, and one line of hints at the bottom.

| Key | Place | What is there |
|---|---|---|
| `1` | Play | Party (host, join, practice), Floor Guess, Reflex, Maze |
| `2` | Market | Trending tokens, live or the dated snapshot, and token detail |
| `3` | Me | Your name (the one Party plays under) and your scores |
| `4` | Settings | Wi-Fi, sound, brightness, about |

Inside Play and Settings the rows are numbered, and the number opens the row. Market reads public
OpenSea data directly when a read-only API key is present in the local secrets header. Without one,
the reader compiles to an explicit disabled state and Market browses the dated snapshot. Secrets
remain local and are never passed on the command line or committed.

Floor Guess is higher or lower on the trending tokens Market fetches: one card shows its 24h volume
or 24h move, and you call whether the next card's is higher or lower. It runs Market's own fetch
(`standalone.cpp`, the same worker and endpoint), and deals from a saved deck dated 2026-12-05 when
there is no key, no Wi-Fi, or no list yet. The screen says which deck it is. Party is the same
question for a whole table of units at once, over ESP-NOW; [docs/party.md](../../docs/party.md) has
how to start a room. Reflex is the small template game in the section after next.

Me shows your scores, kept in NVS under `me/stats` in the format of
[`../shell/player_stats.h`](../shell/player_stats.h): party points, games and wins (practice counts),
the best Floor Guess streak, and how many Floor Guess cards you got right.

## Adding a game

`FLINT_PROFILE_VIEWS` in `platformio.ini` is the launcher, and it names only the four places:

```ini
-DFLINT_PROFILE_VIEWS='"Play,Market,Me,Settings"'
```

Every other view is compiled and registered, and a place opens it by name with `view::find`. A game
appears in Play when its `.name` is in `GAMES` in [`src/places.cpp`](src/places.cpp). A view nobody
lists builds cleanly, links into the image, and is never shown. The name must match `.name` exactly,
spaces included.

## Make your first Cardputer app in 10 minutes

[`src/reflex.cpp`](src/reflex.cpp) is a whole game in about a hundred lines, most of them
comments: wait for green, press a key, see your time. Copy it.

1. Copy and rename the file. From this directory:

   ```bash
   cp src/reflex.cpp src/mygame.cpp
   ```

2. In `mygame.cpp`, rename `kReflex` (both places, including the `VIEW_REGISTER` line) and change
   `.name`. Two views with the same `.name` would fight over one row.
3. Add a line for it to `GAMES` in `src/places.cpp`: its `.name` and a few words for the row.
4. Look at it without a unit, from the repository root:

   ```bash
   node scripts/device.ts sim cardputer
   .cache/device/build/platformio/sim-anchor/program --shot /tmp/mygame --keys "15zz" --quit-after 4000
   ```

   `1` opens Play and `5` its fifth row, where a new game lands after the four already there.
   `--shot` writes a PPM frame before each scripted key, 420 ms apart; a backtick in `--keys` is
   Escape. Without `--shot`, and with a display, the program opens a
   window you can type into.
5. Build the firmware: `node scripts/device.ts build cardputer`.
6. Flash it over USB C from the repository root:

   ```bash
   node scripts/device.ts flash cardputer
   ```

   It finds the port, checks the chip, and writes only the app, so saved Wi-Fi survives. Add
   `--port /dev/cu.usbmodemXXXX` when more than one board is plugged in.

The view contract (the hooks, including `back` for Escape, the status bar, keys, colours, storage)
is in
[`platform/cardputer/docs/APPS.md`](../../platform/cardputer/docs/APPS.md). Two traps the template already avoids: a line with a
`[key]` keycap in it only lands where you asked with a `top_` text datum, and `fonts::Font4` draws
`$` as a pound sign.

## Looking at it without hardware

The simulator is flint's. It runs Anchor's real view against M5GFX's SDL panel driver at the real
geometry. Captured fixtures stand in for the network, so it needs no hardware or credential.

```bash
node scripts/device.ts sim cardputer
```

## Regenerating what is generated

Two files here come out of tools and are never hand edited. `src/brand_palette.h` is the `--os-*`
colours from `theme/tokens.css`, written by `node scripts/device-theme.ts`. `src/art.h` is the
launcher icons (Lucide gamepad-2, trending-up and smile, plus the anchor mark), written by flint's
icon tool, which needs `rsvg-convert` and ImageMagick:

```bash
cd ../../platform/cardputer && python3 tools/icons/generate.py \
    --pack anchor:ANCHOR:32 --pack gamepad-2:PLAY:32 --pack trending-up:MARKET:32 \
    --pack smile:ME:32 --namespace anchorart --out ../../apps/cardputer/src/art.h
```

C++ here follows flint's `.clang-format`, symlinked as `.clang-format`, and flint pinned
clang-format 21.1.2 in its own CI. Newer releases disagree about the aligned string tables in
`src/anchor.cpp`; format with the pinned version or not at all. Anchor's CI does not run that format
check (see `docs/devices-cardputer.md`).

`platform/cardputer/` and this `flint` link are excluded in `biome.json`. flint's `site/` carries an
emscripten bundle that Anchor's lint rules report 594 errors in, none of them anyone's to fix.

## What is not verified

CI compiles the ADV target and checks the real `view`, `ui`, and `store` code in the simulator. The
simulator cannot measure the physical keyboard, radio behavior, battery life, or the
panel's appearance in a room. Those require a Cardputer ADV.

| Half | Where |
|---|---|
| The design | [`docs/devices-cardputer.md`](../../docs/devices-cardputer.md) |
| The device end | this directory |
| The platform | `platform/cardputer/`, and its `docs/APPS.md` |
