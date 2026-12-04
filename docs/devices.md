# Devices

Anchor's plans have always ended at hardware: an ESP32 portfolio-pulse display, Cardputers as
dedicated terminals, an auction hourglass that shifts colour as a deadline approaches. This document
is the layer those share, and the rules a new device has to hold to.

The Stream Deck is the first device. It is deliberately **not** the shape of the interface.

## The contract

A device declares what it has. Anchor paints into it and receives input back.

```ts
interface AnchorDevice {
  readonly id: string;
  readonly capabilities: DeviceCapabilities;   // slots + which inputs it can report
  paint(frame: Frame): Promise<void>;          // Frame = ReadonlyMap<slotId, Surface>
  setBrightness(percent: number): Promise<void>;
  onInput(handler: (input: DeviceInput) => void): void;
  close(): Promise<void>;
}
```

A `SlotSpec` is a named region: an id, a kind (`key`, `strip`, `screen`, `encoder`), its pixel size,
and whether it is `paintable`.

That last flag is not redundant with the kind, and the reason is instructive. The Stream Deck +'s
four encoders report turns and presses but have no display; other Elgato models put an LED ring
around theirs. Both are encoders, only one can be drawn on. Painting is gated on the flag, so a
panel never rasterises a frame that has nowhere to go.

A `Surface` is medium-neutral. Five exist:

| Surface | For |
|---|---|
| `tile` | One key: icon, label, an optional large `value`, meter or badge |
| `bar` | A row of icon/text segments — a status strip |
| `list` | Rows on a screen, with panel-owned `selected` |
| `grid` | Cells on a screen in reading order; the renderer picks the column count |
| `detail` | One thing in full: title, labelled lines, a footer that is never truncated |

`list` and `detail` are shared vocabulary rather than device-specific, and the reason is structural:
`Panel.build` is the only thing that turns config plus state into surfaces, so a surface the panel
cannot emit is one no config can request — and an adapter-local list type would force the *adapter*
to fetch its own data. That is the exact coupling this layer exists to prevent.

The proof that it is shared: the same page config becomes a grid of keys on a Stream Deck and a list
of rows on a screen device, and a test asserts both carry identical readings.

A surface says what to show, not how to draw it. The Stream Deck adapter
rasterises surfaces to RGB; a network device could just as well receive the surface and draw it
itself. That choice belongs to the adapter.

## Why this shape

**The panel never learns which device it is driving.** `Panel.build()` is handed a device's slots
and fills the ones that exist. A device with two keys and no strip gets the same panel logic as one
with eight keys and a touch strip, and a test drives exactly that case.

**There are two implementations, on purpose.** `VirtualDevice` is not a test double bolted on
afterwards; it is the second implementation, and an interface with one implementation is only that
implementation's shape written down twice. It also lets key faces be rendered and reviewed on a
machine with nothing plugged in — which matters, because AGENTS.md forbids shipping a visual change
you have only reasoned about, and hardware cannot be screenshotted.

## The rules

### No device signs, spends, or approves

This is the important one, and it is a boundary rather than an omission.

Invariant 1 in `AGENTS.md` says policy is enforced outside whatever is requesting the action. A
device is the least trustworthy requester in the system: it is a piece of plastic on a desk that
anyone walking past can press, and it has no session, no authentication, and no way to know who
pressed it.

So the device vocabulary contains no verb that moves value — not `sign`, not `approve`, not
`transfer`. `actions.test.ts` asserts they are refused. When Anchor grows a proposal queue, a device
may *display* a proposal and may express interest in one; the executor decides, and a human with a
hardware wallet approves. Invariant 3 — delegating standing authority is human-only — applies with
particular force to anything shown on a screen you do not have to unlock.

### Colour comes from the user's theme

Never a literal, at any call site. `tokens.ts` resolves the device palette from the live Omarchy
theme's `colors.toml`, the same source the Quickshell widget uses (`theme/README.md` principle 8).
Themes are flat `key = "value"` files with an identical key set, which is what makes the mapping
stable rather than a guess.

Marks are then held to WCAG AA — 4.5:1 for label text, 3:1 for icons and rules — over every
installed theme, gated by `contrast.test.ts`. A theme designed for a large screen at arm's length
does not always clear the bar on a 120px key: Omarchy's `rose-pine` puts a `#56949f` accent on an
`#ede7e1` ground, which is 2.79:1. Rather than lower the threshold, a failing mark colour has its
lightness moved until it clears, keeping its hue, and is blended toward the theme's own foreground
only when lightness alone cannot get there. Either way the result still belongs to the palette.

### Text is a filter, never a command

`DeviceInput` has a `text` member for devices with a keyboard, and it is deliberately *committed*
text rather than a keystroke stream — a stream invites dispatching on each one. The panel uses it to
narrow the rows already on screen. Nothing evaluates it, it never reaches `actions.dispatch`, and a
test asserts that committing `page other` changes no page. The filter belongs to the page it was typed
on: a page change clears it, because the Cardputer hides its box once the text is committed and a
carried filter would narrow the next page with nothing on screen saying so.

If a filter ever becomes a query parameter to the data service, an untrusted device is steering host
requests. That is a different feature and needs an allowlist; say so rather than letting it happen.

### A display blanks when the session locks

`setBlanked` is optional on `AnchorDevice`, because a device only ever driven while someone is
present does not need it. A desk display does: it sits in a room its owner has walked out of, and
`docs/security.md` reasoning applies — a panel still showing a portfolio after the screen locks is a
security property, not a nicety.

The signal is logind's `LockedHint`, not a search for a lock-screen process, because that is what
every other desktop component uses and it does not care which locker is installed. The Stream Deck
adapter both clears the keys and takes the backlight to zero: brightness alone leaves the image
faintly readable in a dark room and fully readable to a phone camera.

Blanking once is not enough: nothing may paint while the session is locked. Every repaint in the
daemon (the tick, a service poll, a fetch landing, a Hyprland event, a key press) goes through
`Painter` in `apps/streamdeck/src/painter.ts`, which drops them all while locked, waits out a frame already
on the wire before it blanks, and paints one fresh frame on unlock. On the ESP32 a COMMIT restores
the configured backlight, so a single stray frame is a lit portfolio on an empty desk.

### The font is the user's

`monospace`, never a named family. The Omarchy shell's `Style.qml` defaults to `monospace` so every
surface follows the fontconfig alias `omarchy font set` writes, and a device that named a font would
be the one surface ignoring the user's choice.

## Adding a device

1. Implement `AnchorDevice` in `apps/streamdeck/src/adapters/`. Read capabilities *from the device* where
   you can — the Stream Deck adapter reads Elgato's `CONTROLS` array rather than keeping a table of
   per-model constants, which is why a Mini or XL works through the same file.
2. Map the device's native events onto `DeviceInput`.
3. Write tests that run with no hardware. Everything except the transport should.
4. If the shared contract genuinely does not fit — a device with a keyboard, or one that needs a
   scrolling list — extend `types.ts` deliberately and say why in your PR. Do not work around it in
   an adapter; the next device will need the same thing.

**Find your device; never take the first port that looks right.** Two of these boards are ESP32-S3s
with native USB, so they enumerate through the same Espressif JTAG/serial descriptor and
`listPorts()` cannot tell a Cardputer from a pulse display. `cli.ts` used to take `listPorts()[0]`,
which with both on the desk is a coin flip, and losing it is not a clean failure: a handshake
timeout, an exit, and a restart into the same coin flip — 6,601 restarts, read off the unit's own
journal. Both drivers now probe every candidate and keep the one that answers as the device they
asked for, closing the rest rather than holding a port that belongs to another service; a path given
by name is still taken at its word, with its own error reported. A unit file pins its board by the
stable `by-id` path, because probing is the right fallback for a person running this by hand and the
wrong thing for a daemon to rely on twice.

Run the gates: `npm run typecheck` and `npm test` in `apps/streamdeck/`, `npm run lint` at the root.

## Status

| Device | State |
|---|---|
| Elgato Stream Deck + | Working. Measured on firmware 2.0.3.5: 8 keys at 120x120, an 800x100 LCD segment, 4 encoders with no display. Input and output verified on hardware. |
| Other Stream Deck models | Should work — capabilities are read from the device, not hard-coded — but untested. |
| Waveshare ESP32-S3-Touch-AMOLED-1.8 (V2) | **Working, on the glass.** A 368x448 CO5300 AMOLED on an ESP32-S3 N16R8, driven over USB CDC. The host renders and the device blits: an Anchor surface in the live Omarchy theme appears on the panel. Measured with the panel presenting: a full frame is 23 KB on the wire and ~213ms end to end, a changed reading is 70ms, and an unchanged frame costs zero bytes. It has its own screen-shaped page now — `Panel.pulseDetail`, an ambient view rather than a list of rows. **Touch is claimed but unproven**: a CST820 is on the I2C bus, `platform/esp32/src/sensors.cpp` reads it, and HELLO now declares `tap` and `swipe` — but the controller has only ever identified itself, never produced a coordinate. **The IMU is proven and deliberately unused**: a QMI8658, measured in `platform/esp32/tools/sensors/`, wired to no input on purpose — `platform/esp32/src/sensors.h` says why. See `devices-esp32.md` and `platform/esp32/README.md`. |
| M5Stack Cardputer (ADV) | **Running on hardware.** Flashed, linked over USB CDC, and fixed against the physical unit: writes are chunked to 64 bytes with a pace between them after a burst was dropped before the firmware could drain it, and a frame repaints only the slots it touched after a full-screen redraw read as a blink. The adapter is here and so is the device end: `apps/cardputer/`, built against **flint** (`ryanio/cardputer`), Ryan's Cardputer ADV firmware, which lives in `platform/cardputer/`. Three later additions build and run in flint's simulator but **have not been felt on the unit**: tilt-to-page off flint's `motion::`, a standalone WiFi mode that fetches OpenSea trending when no host is on the cable, and two of flint's own views (Maze, Calm) sharing the menu carousel. See `devices-cardputer.md`. |

The Anchor pages render real readings now, not just reachability: a portfolio total with its token
and NFT split, PnL over the timeframe a dial scrubs, per-chain shares, held pieces, and trending
tokens and collections from the discovery routes. That was measured against real portfolio data and
real cached art on the devices themselves rather than reasoned about — the caution it replaces was
written when `/portfolio/value`'s shape had only been read out of the SDK, and this project has
already spent an afternoon on a plausible number taken for a true one. The envelope's `meta` —
`fetchedAt`, `ageSeconds`, `stale` — is read from `opensea/service/src` and is what provenance is drawn from.
