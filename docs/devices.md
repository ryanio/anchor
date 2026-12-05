# Devices

Anchor runs on three kinds of hardware. Two are handhelds that work on their own; the Stream Deck is
driven by the desktop.

| Device | Code | State | Reference |
|---|---|---|---|
| Waveshare ESP32-S3-Touch-AMOLED-1.8 | `apps/esp32/pulse/` on `platform/esp32/` | Independent. Fetches trending and portfolio over its own Wi-Fi, draws with LVGL, reacts to motion and power. | [devices-esp32.md](devices-esp32.md) |
| M5Stack Cardputer-Adv | `apps/cardputer/` on flint (`platform/cardputer/`) | Independent. Fetches trending over its own Wi-Fi, browses on the keyboard, has Floor Guess, Party, Reflex, Maze and Calm. | [devices-cardputer.md](devices-cardputer.md) |
| Elgato Stream Deck + | `apps/streamdeck/` | Working on hardware (firmware 2.0.3.5). Other models read their capabilities from the device and should work, untested. | [apps/streamdeck/README.md](../apps/streamdeck/README.md) |

To build, simulate and flash, see [device-development.md](device-development.md). Party mode, which
plays across both handhelds over ESP-NOW, is in [party.md](party.md). Which physical units exist and
what was measured on them is in [device-hardware.md](device-hardware.md).

## The handhelds are independent

The USB cable is for flashing and power. A handheld fetches what it shows and renders it itself, so
it works the same at a venue as on the desk it was built at. The host links that once drove both
(pixels to the ESP32, NDJSON surfaces to the Cardputer) were removed in December 2026.

The Stream Deck is the exception because it has no processor: the pixels can only come from a host.

A device may hold public wallet addresses and a read-only API key. It never holds a credential that
can act, such as a PAT with write scopes. See [security.md](security.md).

## Rules every device follows

No device signs, spends or approves. A device is a thing on a desk anyone can press, with no session
and no way to know who pressed it. The device vocabulary has no verb that moves value, and
`apps/streamdeck/src/actions.test.ts` asserts those verbs are refused.

Colour comes from the theme, never a literal. The Stream Deck reads the live Omarchy theme's
`colors.toml`; the handhelds use palettes generated from `theme/tokens.css` by
`scripts/device-theme.ts`. Marks are held to WCAG AA by `contrast.test.ts`, and a failing colour has
its lightness moved until it passes rather than the threshold lowered.

Typed text filters what is on screen and is never a command. It never reaches action dispatch, and
a filter clears when the page changes.

A desk display blanks when the session locks (logind `LockedHint`): keys cleared and backlight at
zero, and nothing repaints until unlock. `apps/streamdeck/src/painter.ts` owns that.

The font is `monospace`, so a device follows the user's `omarchy font set`.

## Stream Deck contract

`AnchorDevice` in `apps/streamdeck/src/types.ts` declares slots (`key`, `strip`, `screen`,
`encoder`, each with a `paintable` flag), takes a `Frame` of surfaces, and reports input. Surfaces
are medium-neutral: `tile`, `bar`, `list`, `grid`, `detail`. `Panel.build` fills whichever slots a
device has and never learns which device it is. `VirtualDevice` is the second implementation, so key
faces can be reviewed with nothing plugged in.

To add a desktop-driven device: implement `AnchorDevice` in `apps/streamdeck/src/adapters/`, reading
capabilities from the device where possible; map its events onto `DeviceInput`; test everything but
the transport without hardware. If the contract does not fit, extend `types.ts` and say why in the PR.

## Onsite target

Three Cardputers and three ESP32s that people can pick up, browse, play together, change and reflash.

Done:

- Layered monorepo, flint imported, host links removed.
- Reproducible setup on macOS and Linux, pinned toolchain, both firmware targets built in CI, flash
  with identity checks.
- Bounded background requests that cannot fill a newer screen with an older response.
- Shared OpenSea parsing, decimal arithmetic and coverage in `opensea/core/`, freshness in
  `platform/common/`, checked against the same `opensea/fixtures/golden.json`.
- Party mode across both boards.

Open:

- Pagination: neither device follows a response's `next` cursor.
- Test all six units on the intended iPhone hotspot, and tell association apart from working
  internet.
- Portfolio on the Cardputer, and a Gallery app.
- An hour of browsing and play with no crash or memory loss, battery runtime on real units, and an
  overnight soak with Wi-Fi saved.
- A contributor clones, simulates, changes an example, builds and flashes from the guide alone.

Simulators check layout and logic. Panel addressing, touch feel, radio coexistence, charging and
battery need the real unit, and those results go beside the driver docs.
