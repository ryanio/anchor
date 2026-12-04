# flint

Firmware for the M5Stack Cardputer ADV. Arduino under PlatformIO. Coral is one
of the sources it reads, not the name of the thing.

This was flint's `AGENTS.md` while flint was its own repository
(github.com/ryanio/cardputer, archived at 617f3bf). Inside anchor the repository's
rules live in the root `AGENTS.md`, the only rules file anchor allows, and these
are the rules for `platform/cardputer/` on top of it.

- [README.md](../README.md) hardware, build, layout
- [docs/APPS.md](APPS.md) the view contract, the seams, profiles, the simulator
- [docs/API.md](API.md) the five sources, verified shapes, rate limits, CA roots
- [docs/KEYBOARD.md](KEYBOARD.md) what the ADV's keys print, and how a hint names one
- [docs/ROADMAP.md](ROADMAP.md) phases
- [docs/PLAN.md](PLAN.md) what is built, and what the first unit answered

## Build

```bash
pio run                 # compile
pio run -t upload       # flash
pio device monitor      # serial
tools/fmt.sh            # house style, --check enforces it
tools/apicheck/check.py # ask the five sources whether they still fit
```

Green as of 2026-08-18: RAM 20.5%, flash 37.7% of the 3.3MB app slot. CI
compiles both targets on a push and probes the sources on a schedule.

## Traps

- **M5Cardputer 1.1.1+.** The ADV keyboard is a TCA8418; the original was a
  74HC138. Older versions compile fine and read no keys.
- **The keyboard hands over what is held, not what just arrived.** `keysState`
  lists every key still down, oldest first, and the count is what changes when
  one is let go. `view::readKey` is where a press becomes an event, and it is
  the only place allowed to decide that. The simulator reports held keys too,
  so both surfaces run the same path.
- **Flashing is scriptable, looking is not.** `pio run -t upload` and
  `tools/serial/read.py` work from an agent, so anything printed is checkable.
  Anything drawn, played or tipped needs Ryan. "Compiles" is never "works".
- **No secrets on the device.** All five sources are public. If something seems
  to need a key, the design is wrong. WiFi is typed on the unit and kept in
  NVS; gitignored `include/secrets.h` is a dev-unit fallback only.
- **Never enable USB HID.** These units get given away. Serial only.
- **Give every view an exit.**
- **A hint names a key by what the key prints**, in brackets, and `ui` draws it as a
  keycap: `[ok]`, never enter. `docs/KEYBOARD.md` has every legend.
- **A profile decides which apps a build ships**, never a deletion. `src/profile.cpp`
  holds the table; a view never mentions a profile and a profile never edits a
  view. A profile that reads no network brings no radio up. A build outside
  this tree declares its profile in flags instead: see `src/profile.cpp`.
- **An app can live in another repository.** `flint.ini` is the half flint
  owns, `view::appBegin` is where such an app starts what it owns,
  `view::View::art` is how it draws a menu icon that is not in the atlas, and
  `ui::setPalette` is how it colours the chrome around it as well as its own
  screen. Anchor is the case, in `ryanio/anchor`. Read `docs/APPS.md` before
  changing any of the four: they are somebody else's build interface now, and a
  rename here is a red build there.
- **The ten colour names are variables, not constants.** `ui::CORAL` and the
  other nine are what `ui::setPalette` moves, so a table that copies one into a
  `constexpr` of its own is a colour frozen at compile time and a view that
  ignores the palette forever. `examples/gas.cpp` holds the address instead,
  which is still a constant expression. Reading one is a load, so a draw loop
  can keep using them as it always did.
- **An app whose data comes from a desktop brings its own transport**, and
  swaps it for a replayed capture in the simulator the same way `net.cpp` is
  swapped, which is what lets such a view be looked at with nothing plugged in.
  Anchor is the case: its data service binds loopback, so no unit could hold a
  credential for it and none should try.
- **`Keyboard.isChange()` is consuming.** It compares the key count against
  the last time anybody asked and updates it while answering, so the first
  caller in a loop pass is the only one told about a press. `view::loop` is
  that caller. Anything else that peeks at it eats every keypress on the
  device, and the simulator's shim now consumes too so this cannot hide there.
- **The menu is a carousel and it draws between repaints.** It is the only
  screen that does. The 42KB sprite behind the slide is held while it moves and
  handed back a second after it stops. Network apps still need that memory for
  TLS, even though normal builds no longer make an automatic boot request.
- **Read motion through `motion::`, never `M5.Imu` directly.** The axes are
  settled now (flat and screen up a unit reads 0, 0, +1g, which is what the
  constants at the top of `src/motion.cpp` assume), and keeping every view on
  one path is what made settling it a single edit rather than ten.
- **Poll windows.** gwei refreshes at most every 30s. Coral's `/guess/daily` is
  one round per ET day: fetch once, play offline. Never loop `/score`.
- **A Coral token body already carries its score**, `explanation` and caveats
  included, and answers in well under a second. `/score` is for one token
  somebody asked about, never for a list. `firstCaller.calledMcapUsd` against
  today's cap is the only priced call anything public here offers.
- **A blocking fetch eats the keypress on top of it.** Anything filling itself
  in the background waits for the reader to go still first.
- **Three headers are generated, never hand edited**: `src/icons.h`,
  `src/glyphs.h`, `sim/src/fixtures.h`. Each has `--check` and CI runs it.
- **Sample more than one of anything.** Bot 1 is the exception, not the shape.
- **A GlyphBot is text, not an image.** Render `unicode.textContent` with
  `unicode.colors`, which come as `#rrggbb` or `hsl()`. Never fetch a PNG.
- **Womp JPEGs are 45KB to 152KB against 320KB of RAM with TLS inside it.**
  Decode from the stream through `src/jpeg.cpp`, never fetch-then-decode.
- **Anything showing a Coral score shows its caveats and the Coral name.**
  `src/coral.*` is the only place that draws one.
- **The simulator answers from real captures**, routed per URL in
  `sim/fixtures/manifest.json`. An unmatched URL fails rather than serving a
  different token's numbers.
- **The status bar names the source of the current view** (GLYPHBOTS, GWEI,
  CORAL, VOXELS), not the app. It costs 10 rows. A full screen view has no bar
  and paints the source name into its own corner.

## Screen

240x135. Four lines of large text, or about eight small. Design for eight.
56 keys and no sane way to type 42 hex characters, so anything needing an
address goes through Coral's `/resolve` with a ticker.

## Commits

Commit at checkpoints, not only when asked. Scope each to its own ask. Straight
to `main`, no branches. No dashes in code, comments or commit messages.
