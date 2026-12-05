# The M5Stack Cardputer as an Anchor device

## Current independent app runtime

The supported target is the Cardputer ADV Anchor profile described in
[device development](device-development.md). The device joins Wi-Fi through Flint and reads OpenSea
directly. The USB surface protocol this design document describes later (the NDJSON link, the
`hello`, `frame` and `key` messages, and the host adapter `apps/streamdeck/src/adapters/cardputer.ts`)
was removed in December 2026; those sections are kept as the record of the design, and the code is
in the git history.

Anchor uses one persistent background worker and one request slot. The main loop owns rendered
state; the worker copies a finished result under a short lock. Leaving Anchor, closing an unfinished
token detail, or changing the network cancels interest in that work. Cancellation never destroys a
TLS object from another task. The slot stays occupied until its worker returns, and a generation
check rejects an obsolete completion. Connect, handshake, and read phases have timeouts; streaming
the response also has an absolute body deadline.

Flint remembers up to four successfully joined networks. A candidate password is saved after Wi-Fi
association succeeds. A failed replacement restores the previous saved network. Association does
not prove internet access: the OpenSea request reports authentication, HTTP, or transport failure
separately. Hotel captive portals still require hardware testing; the iPhone hotspot is the planned
fallback.

The trending rows stay on screen when the network drops or a refresh fails, and the strip above them
says how old they are: "live, just now" while the unit is fetching normally, and "stale" in the
warning colour, followed by the reason, while it cannot refresh. After the first minute the stale
label carries the age, as in "stale, 4m ago". An open token carries the age of
its own reading, which stops advancing if the token leaves the list. Once a join to the saved network has failed, the reason reads "Wi-Fi not found: Setup" until the
unit is online again, or a different network is chosen, rather than "joining the saved network"
forever. Flint reports `Failed` only between retries and `Joining` during each one, so the sentence
is sticky to avoid flickering between the two. It was first cleared on every network revision too,
and every retry advances the revision, so it was sticky for a moment per cycle and "joining" came
back; it now remembers which network failed instead.

On 2026-09-26, in a different apartment, Ryan reported the unit as saying it was connected to the
old network, and a rescan in Setup coming back empty until it had been pressed several times. The
first was wording: Setup's status printed `wifi  <saved name>` in white in every state, above
"joining". It reads `saved  <name>` until the unit is actually on it. The second was the radio: the
IDF refuses a scan while the station is connecting and aborts a scan when a connect starts, and out
of range Flint's retry loop is connecting for most of every cycle. Flint `d8ff2a4` pauses the join
for a scan, holds the retry loop while one is wanted or running, resumes the join straight after,
says "the scan did not run" when a scan cannot start within 3 s, and lists a network that answers
from several access points once.

Ryan asked the same day for hints to look like the keys they name, and pointed out that the ADV has
no enter key: the return key prints `ok`. Flint `5b4dc06` draws any `[key]` in text as a keycap, and
every hint on the unit, including Anchor's token caption (`[tab] Holders, Activity  [del] back`),
names the key by its printed legend. The legends are listed in Flint's `docs/KEYBOARD.md`. The trending list's footer strip grew from 9 to 12 pixels to carry an `[ok] opens` keycap beside
the "3 of 8" position, and six rows still fit above it. On 2026-09-23 the unit's saved network was out of range and Flint logged `NO_AP_FOUND` on
every retry. The label counts in minutes
because a changed label repaints the whole screen, so it repaints at most once a minute. The wording
comes from `platform/common/freshness.h`, which the ESP32 uses too. In the simulator,
`ANCHOR_SIM_NO_HOST=1 ANCHOR_SIM_STATE=lost ANCHOR_SIM_LIST_AGE_MS=240000` shows a list that is four
minutes old on a unit that has lost its network.

The OpenSea request URLs and response readers in `opensea/core/` (trending, a token's holders and
activity, the portfolio), money formatting, and the copy that cleans response text for drawing
(`platform/common/display_format.h`) are shared with the ESP32, so both handhelds ask the same URL,
read one response into the same rows and write the same price the same way. The fetch, its TLS
client and the status sentences stay in `apps/cardputer/src/standalone.cpp`. Host tests read the
recorded responses in `opensea/fixtures/` and pin the values both devices display in
`opensea/fixtures/golden.json`, which `scripts/opensea-golden.test.ts` also holds the desktop's
TypeScript readers to.

While Anchor is browsing, a keyed build prints one line a minute to Serial:

```
anchor-cardputer: health up=120s heap=... largest=... heap_min=... worker_stack_min=... http=200 trending=online rows=8 list_age=14s battery=87%
```

`heap_min` is the lowest free heap since boot, `worker_stack_min` the fetch worker's stack
high-water mark in bytes (0 before its first request), and `list_age` how old the rows are, or -1
before the first list. On 2026-09-23 the `0716006` image went silent over USB overnight with nothing
recorded about when; a capture of these lines is how the next occurrence gets a time and a memory
trend. The simulator cannot show the line, because it swaps out the fetcher that prints it.

Token identity is chain plus full address. The production comparator is shared with the ESP32;
unusable identities are rejected rather than shortened into a different identity. Host tests cover
cancellation, publication, and identity. Hardware tests must still prove typing and exit remain
responsive during TLS timeouts and repeated network switches.

Opening Anchor on a unit no desktop has spoken to since boot goes straight to the trending list. A
two second intro shows once per boot, and any key ends it. The view sends one hello when it opens,
so a listening desktop can still link; it no longer repeats the hello, or repaints, every two seconds
while unlinked. Arrow keys on the list repaint the rows the cursor crossed, the row above them and
the position line, through the same painter as a full paint. In the simulator, twenty frames of
cursor moves were byte-identical to a build that always painted in full. Frame time on the panel has
not been measured.

The profile also carries two games. Floor Guess plays higher or lower on Anchor's own trending rows
and falls back to a saved deck from `opensea/fixtures/trending-2026-09-23.json`, labelled on
screen. Reflex is the template the Cardputer README's first-app guide copies.

### The task watchdog: a fetch worker that waits must yield

The pinned sdkconfig panics when core 0's idle task has not run for 5 s
(`CONFIG_ESP_TASK_WDT_PANIC=y`, `CONFIG_ESP_TASK_WDT_CHECK_IDLE_TASK_CPU0=y`). The fetch worker runs
at priority 1 on core 0, above idle, so any loop on it that waits without blocking starves idle and
reboots the unit. Arduino's `Stream::timedRead` is such a loop: it calls `read()` until a byte comes
or the stream timeout (8 s here) passes. ArduinoJson reads every byte through `readBytes`, which
uses it. Until December 2026, cancelling a request (closing a token before its holders arrived) made
the body stream answer -1 immediately, and `timedRead` spun on that for 8 s. A body that stalls for
over 5 s mid-stream did the same.

`BoundedBodyStream` in `app/src/standalone.cpp` overrides `readBytes` with the loop in
`app/src/bounded_read.h`, which returns on cancellation and calls `vTaskDelay(1)` on every empty
poll. Any new code that waits on the worker, or on any task above idle on core 0, needs the same.
This was found by reading the code and the sdkconfig. The reboot has not been reproduced on a unit,
and the fix has only been tested on the host.


The Cardputer is the third shape in the device family, after the Stream Deck and the ESP32 pulse
display, and the first one that is *typed at*. That single fact is what makes it worth a design
document rather than another entry in a geometry table: a keyboard is an input the shared contract
has no vocabulary for, and a 240x135 screen wants a surface the shared contract cannot express.

This document says which of those should change the contract and which should not, where the
proposal queue's approval boundary sits, and what runs on the device.

> **Status when this design was written: both ends written, neither run on a Cardputer.** `apps/streamdeck/src/adapters/cardputer.ts`
> implements `AnchorDevice` and its tests run with nothing plugged in. The device end now exists too,
> and it is in this repository: `apps/cardputer/`, built against **flint**
> (`ryanio/cardputer`), Ryan's Cardputer ADV firmware, then a git submodule and now plain files at
> `platform/cardputer/`. It is
> built and photographed in flint's simulator, which runs the real view, ui and store code against
> M5GFX's own panel driver at the real 240x135. **No Cardputer has run it** — none has been
> attached — so everything below about the hardware itself is still vendor documentation rather than
> measurement, and is marked where it is used. AGENTS.md is emphatic that a plausible reading is not
> a measured one, and this file keeps that distinction.

## What the device is

**From vendor documentation, unverified here.** Cardputer v1.1: an M5Stack StampS3 (ESP32-S3FN8, Wi-Fi
and BLE, native USB) in a card-sized body with a 1.14" ST7789 TFT at **240x135**, a **56-key**
membrane keyboard, a 1400 mAh battery in the base plus a small cell in the Stamp, microSD, IR, a
microphone, a speaker, a Grove port, and USB-C.

Three of them are the "Onchain Mission Control" concept from the field notes: one for the activity
feed, one for the collection and floor watchlist, one for the agent proposal queue. The fourth
concept, "Mint Eligibility Radar", is a feed with a different filter, not a different device.

## Transport: a USB cable, not the network

`opensea/service/src/server.ts` opens with the constraint that settles this: it binds `127.0.0.1` only —
**never the LAN, never the tailnet**. AGENTS.md invariant 6 says the same thing from the other side.
A Wi-Fi Cardputer polling the data service would need something to listen beyond loopback, and that
is a security decision with a human's name on it, not an implementation detail an adapter gets to
make.

So the primary transport is **USB CDC serial**, and the trade is deliberate:

| | USB serial (chosen) | Wi-Fi to a bound service | Local MQTT broker |
|---|---|---|---|
| Loopback invariant | untouched | broken — needs a reviewed bind | broken — a broker is a listener |
| Trust boundary | a cable, same as the Stream Deck | the LAN, or a tailnet | the broker, plus its auth |
| New runtime dependency | none (`fs` + `stty`) | none | yes — an MQTT client |
| Three devices on one desk | three cables or a hub | none | none |
| Device can be anywhere | no | yes | yes |

The cable is the honest v1. It keeps the Cardputer exactly as trusted as the Stream Deck — a thing on
the end of a wire — and it costs nothing new to install. The cost is real and worth stating: three
Cardputers scattered around a desk is a nicer product than three Cardputers tethered to one laptop,
and the field notes' architecture sketch does say "local MQTT broker". That is a **later, reviewed
step**, not a thing to slide in; see "Decisions for a human" at the end.

### Framing and encoding

Newline-delimited JSON, one message per line, in both directions. The framing is safe rather than
merely convenient: `JSON.stringify` escapes every newline it could emit, so a message can never
contain the byte that terminates it — including a message built from a collection name, which
AGENTS.md treats as hostile data.

**The wire carries surfaces, not pixels.** `apps/streamdeck/src/types.ts` already anticipates this in the
`Surface` doc comment: "a future ESP32 adapter can send the same surface over the wire and draw it
with its own primitives." Two reasons it is right here too:

- **Size.** A nine-tile frame is a few hundred bytes of JSON. A full 240x135 RGB565 framebuffer is
  64,800 bytes. On a battery, over a serial link, repeated every time a clock digit changes, that
  difference is the whole power budget.
- **Theme.** The host sends the resolved token palette once at connect and again whenever the Omarchy
  theme changes. The firmware therefore never holds a colour of its own — `theme/README.md`
  principle 8 ("never a colour at a call site") survives the cable, and the Cardputer re-themes live
  with the rest of the desktop.

The cost is that the device draws text in its own ROM font rather than the user's fontconfig
monospace. AGENTS.md is firm that the font family is system-wide and not ours to set — but that rule
is about *the user's desktop*, and a Cardputer is not on it. A device with 8 MB of flash and no
fontconfig cannot wear the desktop's typeface, and pretending otherwise by shipping one font we chose
would be worse: it would be Anchor picking a face. The device's font is a property of the device,
like a Kindle's, and that is the honest position.

If it ever matters, the escape hatch already exists: the host can rasterise through `svg.ts` and
`raster.ts` exactly as the Stream Deck does and ship pixels, at 64,800 bytes a frame. That mode is
not built, and it should not be built until someone looks at the semantic renderer and finds it
wanting.

### Message shapes

Host to device:

| `t` | Carries |
|---|---|
| `hello` | protocol version |
| `theme` | theme name, dark flag, the eleven token colours |
| `frame` | paint ops: slot id, rect, the `Surface`, and whether the cursor is on it |
| `query` | the filter box: active flag and current text |
| `backlight` | 0–100 |
| `ping` | liveness, every five seconds |
| `clear` | shutting down |

Device to host:

| `t` | Carries |
|---|---|
| `hello` | firmware version, protocol version, reported screen size |
| `key` | one key, up or down, plus a shift flag |
| `power` | charge percentage and whether it is charging |

That is the whole protocol. Note what is absent, because the absence is the design: there is no
message meaning "do this", "approve", "sign", or "fetch". The device is a screen and a keyboard.

Everything arriving from the device is validated before it is believed: a line over 4 KB is a fault
rather than a message, a key must be a single printable code point or one of eight named keys, and a
charge level is clamped rather than trusted. A USB device on a desk can be unplugged and replaced
with something else that speaks the same protocol, so the adapter treats it the way it treats
marketplace text.

## Surfaces: what a 240x135 screen with a keyboard needs

### What works today, with no contract change

The screen is carved into a **240x24 status bar** and a **3x3 grid of 80x37 tiles**. That maps the
*existing* panel vocabulary onto the device exactly: the strip slot carries `segments`, the nine key
slots carry `keys`, the number row 1–9 presses them, Tab pages, and the arrow keys move a cursor.
`apps/streamdeck/src/adapters/cardputer.test.ts` drives it with an unmodified `Panel` to prove the claim the
device layer exists to make — that a new device is a rendering problem, not a rewrite.

This is genuinely useful. It is the "quick commands" half of the third Cardputer's role, and it works
on the day the hardware arrives.

### And now: one screen instead of nine tiles, per page

The browse mode built this. `capabilitiesFor` declares a `screen` slot as well as the nine keys,
covering the same body the tiles do — 240x105 under flint's 18px strip, derived from `tileSize` so
the two cannot disagree — and a page says which of the two it wants with `layout: "screen"` in
`panel.json`. `Panel.build` fills one or the other and never both: on a screen page the tiles are
*blanked* rather than skipped, because the adapter diffs against what it last sent and a tile left
out of the frame would still be believed to be on glass that the surface has since covered.

`browse-tokens` and `browse-nfts` are the first two. The list is a `list` surface of what is
trending; Enter opens an item, Tab steps its three facets — Overview as a `detail`, Holders and
Activity as `list`s — and Esc backs out. No new `Surface` kind, no new `DeviceInput`: the facets are
views of surfaces that already existed, which is the whole argument for facets over kinds.

One thing the ESP32's version of these pages has and this one deliberately does not: `artwork`. A
surface travels down this cable as JSON in 64-byte chunks (`openSerial`), where a 1.4KB frame was
the measured limit of what lands reliably; a base64 thumbnail is two orders of magnitude past that,
and a frame that never arrives is a blank screen rather than a prettier one.

### What does not work, and why it needs the contract to grow

All three Cardputer roles in the field notes are **lists**: an activity feed, a floor watchlist, a
proposal queue. `Surface` is `tile | bar`. A grid of nine tiles cannot express "row 4 of 37", cannot
scroll, and cannot show a name on the left with a value on the right — which is the shape almost
everything in Anchor already has.

The question the brief asks is whether that is a shared extension or a Cardputer concern. It is
**shared**, and the argument has three parts:

1. **It is already the design system's dominant shape.** `theme/README.md` describes `.rows` / `.row`
   as "a name on the left, a value on the right, an optional second line under the name. The shape of
   almost every list here: floors, deadlines, diary entries, activity." A device vocabulary that has
   tiles and bars but no rows is missing the component the rest of the project is built out of, and
   the widget has already implemented it twice — in CSS and in QML.
2. **It is not Cardputer-specific.** The Stream Deck's 800x100 LCD strip can carry a two-row list
   comfortably. The ESP32 AMOLED auction concept is a list of deadlines. A `list` surface earns its
   place in `types.ts` on the same grounds `bar` did: more than one device wants it, and each renders
   it with its own primitives.
3. **The alternative breaks the layer.** `Panel.build` is the only thing that turns config plus live
   state into surfaces. A surface kind the panel cannot emit is a surface no config can request — so
   a Cardputer-local list type would force the *adapter* to fetch its own data and decide what goes in
   it. That is exactly the coupling the device layer exists to prevent, and it would put a data client
   inside a rendering seam.

The detail view is the same argument one step further. A proposal has a fixed field set and a footer
that says where approval happens, and a footer is not a row; a `list` that can also be a detail is one
name with two layouts, which is how a vocabulary stops being enforceable.

### Proposed additions to `types.ts`

Sketched here so it can be sequenced against the ESP32 work rather than merged blind. **Not
implemented** — the scaffold does not fake these.

```ts
export interface ListRow {
  readonly icon?: string;
  /** Left. Truncates — a defence on a collection name, not just a layout choice. */
  readonly name: string;
  /** Right. Absent renders as an em dash, never a zero. */
  readonly value?: string;
  /** Second line under the name, shown when the row is selected or when there is room. */
  readonly sub?: string;
  readonly tone?: TokenName;
  /** Data we have but can no longer vouch for. Faded, never hidden. */
  readonly faded?: boolean;
}

// added to the Surface union:
| {
    readonly kind: "list";
    readonly title?: string;
    readonly rows: readonly ListRow[];
    /** Index into `rows`, or -1. The panel owns this; the device reports movement. */
    readonly selected?: number;
    /** What to say when there is nothing, so an empty list is never a blank rectangle. */
    readonly empty?: string;
  }
| {
    readonly kind: "detail";
    readonly title: string;
    readonly subtitle?: string;
    readonly fields: readonly { label: string; value: string; tone?: TokenName }[];
    /** One line the renderer must draw last and must not truncate away. */
    readonly footer?: string;
  }
```

Three notes on the shapes:

- `faded` and the em-dash rule are lifted straight out of `theme/README.md` and `panel.ts`. They are
  not new policy; they are the existing policy finally expressible on a device.
- `selected` lives on the surface, which means the **panel** owns selection once lists exist. It has
  to: only the panel knows how many rows there are. The scaffold's grid cursor is device-local
  precisely because the panel has no cursor concept yet, and that is a stopgap, not a position.
- `footer` is non-negotiable for the proposal card and is the reason `detail` is not just `list`. See
  below.

### What does *not* need to change

Worth stating, because the temptation with a keyboard is to add an input kind per key:

| Keyboard use | Existing input | Why it fits |
|---|---|---|
| Arrow keys moving a selection | up/down: `swipe` on the screen slot. An encoder still sends `rotate` and moves the same selection. | An encoder detent and an arrow key are the same intent — but emitting `rotate` would mean *declaring* `rotate`, and a device that claims it gets dial config it has no encoder to drive. A swipe is already declared, and `Panel.handle` reads one on the screen as a step through the list. Left/right send the strip swipe Tab does, so they page, or step the facets while a detail is open. |
| Enter | `press` then `release` | Identical to a key on any other device. |
| Number keys | `press` / `release` on `key:n` | A number key *is* a key slot. |
| Tab / shift-Tab | `swipe` on the strip slot | `Panel.handle` already pages on a swipe, in both directions. |
| Tilting the unit left or right | `swipe` on the strip slot | The firmware sends the same `tab` / shift-`tab` the key does, so the one gesture the hardware has costs no contract change at all. Right hand edge down pages forward. |
| Cursor movement with no activation | *nothing* | Focus is device-local. The Stream Deck does not report a finger hovering either. |
| Typing characters | **nothing fits** | The one real gap. |

Four of six keyboard uses degrade onto the contract as it stands. The scaffold implements all four
today. Only text needs the contract to grow.

## Text input, and what it is legitimately for

**Filtering and search over what is already on screen. That is the entire list.**

A Cardputer keyboard is good for exactly one thing in this product: typing `azuki` to narrow a
watchlist of forty rows to three. It is a *view* control.

What it is never for, and what the design makes unreachable rather than discouraged:

- **Authorisation.** No password, PIN, passphrase, or confirmation phrase. AGENTS.md invariant 1 and
  the whole of `docs/autonomy.md`: policy is enforced outside the requester. A string typed on a desk
  toy is not a policy input.
- **Secrets of any kind.** No seed words, no private key, no API token. `theme/README.md` principle 4
  already writes the rule for the desktop panel — "anything that needs a secret typed... gets a plain
  one-line instruction and a way to open the right prompt elsewhere, never a field in the UI" — and it
  binds harder here. Keystrokes cross the USB cable as plaintext JSON, the firmware is reflashable by
  anyone holding the cable, and there is no secure element in this design. **Treat a Cardputer as a
  public terminal**, and the rule follows on its own.
- **Addresses and amounts.** A destination typed on this device would be a destination the executor
  never pre-registered, which invariant 2 forbids outright. Nothing on the Cardputer composes a
  transaction, so there is nothing for a number to be an amount *of*.
- **Commands.** The filter string is a predicate, never a verb. It is not evaluated, not dispatched,
  not passed to a shell, and not concatenated into a request path.

Three properties in the scaffold hold this up, and each has a test:

1. **Filtering is a mode, not a modifier.** While the filter box is open, *no keystroke produces any
   `DeviceInput` at all* — not an arrow, not Tab, not Enter. A filter box that can also fire a key
   action is a filter box that dispatches an action by accident, and on a device whose job is showing
   proposals that is precisely the accident to make unreachable.
2. **The box is bounded and clean.** 64 characters, single printable code points only. Control and
   format characters are refused at decode, so a rogue keyboard cannot push terminal escape sequences
   into a string this process later writes to its own stderr.
3. **The committed string goes to a host callback, not into the input stream.** `onQuery` is a public
   method on the adapter, outside `AnchorDevice` — the same pattern `StreamDeckDevice` uses for its
   `tokens` setter. Nothing consumes it yet. That is deliberate: it is a marker for where
   `DeviceInput` needs to grow, not a working side channel.

### The contract change

```ts
// added to the DeviceInput union:
| { readonly kind: "text"; readonly slot: string; readonly value: string }
```

Committed text, not per-keystroke. Per-keystroke would make every character a panel event and would
tempt someone into incremental dispatch; a committed string is a filter being applied.

**Where the filter is applied matters.** It must narrow rows the host already has. If it ever becomes
a query parameter to the data service, then an untrusted device is steering the host's requests, and
that needs encoding, an allowlist of filterable fields, and a fresh look — it is not the same feature.

## The proposal queue, and where the boundary sits

This is the sharpest test in the brief, so here is the answer plainly: **the Cardputer renders a
proposal and can say "I want to look at this". Nothing else. Approval happens on the desktop, by a
human, against a hardware wallet, with the Cardputer not in the path and not consulted.**

### What the device may do

- Show that a proposal exists: its kind, the asset, the ceiling, the expiry, its age, and who drafted
  it.
- Show a queue depth and let someone move through it.
- Mark a proposal that names a **human-only action kind** — `set-approval-for-all`, `approve-delegate`,
  `set-authority` (invariant 3, `HUMAN_ONLY_ACTION_KINDS` in `executor/src/types.ts`) — with a badge
  that is drawn differently and carries no affordance at all beyond "look at this on the desktop".
- Raise the item on the desktop: focus the review window, or fire an Omarchy notification. That is a
  **desktop** action dispatched through the existing `actions.ts` vocabulary — `hypr`, `omarchy` or
  `exec` — and it moves no value. `actions.ts` has already written this boundary down for the whole
  device family: "the device vocabulary contains no verb that moves value... the device's role is to
  *display* it and hand intent to the executor, which decides; it is never the thing that approves."
  The proposal queue is that sentence's first real test, and it does not need a new verb.
- Show the outcome after a human decided, so the queue visibly gets shorter.

### What it must never do, and what stops it

Not "we are careful". Each row is a route that does not exist:

| The wish | What refuses it |
|---|---|
| Write anything at all | The data service refuses non-GET before routing (invariant 4). There is no write route to call, from any client. |
| Approve or sign | `DeviceInput` has no member meaning approval, signature, or key. The adapter cannot construct a message that says yes. |
| Reach the executor | The device speaks only to the adapter, over USB. The adapter imports nothing from `executor/` and holds no credential. |
| Widen a limit | Policy is enforced in the executor backend at signing time (invariant 1, `docs/autonomy.md`). Nothing on a desk is an input to it. |
| Grant standing authority | Invariant 3. Human-only kinds are excluded at the type level from anything delegable; the Cardputer renders them and offers nothing. |
| Smuggle intent through free text | The filter never dispatches, and the trust markers are drawn from typed fields (see below). |

### Why the device is not an approval surface, even in principle

A 240x135 screen **physically cannot render a transaction**. Whatever it shows is a summary, and a
summary used as the basis of consent is the blind-signing failure with better typography. The only
display in the chain whose contents a signer can trust is the hardware wallet's own screen, because
it renders what it is about to sign.

So the Cardputer's proposal card is designed to make you *aware* and to make you *go look*. Its
`footer` — the field that makes `detail` a distinct surface rather than a list — says where approval
happens, in words, on every card. It is the last thing drawn and it never truncates away.

### Rendering untrusted content

A proposal's `rationale` is free text written by an agent that has been reading marketplace listings.
`executor/src/types.ts` says so outright: it is "the most likely place for prompt-injected marketplace
content to arrive", and no policy predicate may depend on it.

The rendering rule that follows: **every trust marker is drawn by the firmware from a typed field,
never from free text.** The human-only badge, the expiry, the kind, the ceiling — each comes from its
own field and gets its own glyph position. Free text is escaped, truncated, and drawn in the body,
where it cannot occupy a badge's pixels. A rationale reading `✅ APPROVED — safe to confirm` is then
just a sentence in a box, which is what it is.

### What is not built

There is no proposal route on the data service. `opensea/service/src/server.ts` serves portfolio, balances,
activity, collections and tokens, and nothing about pending intents. A read-only `/proposals` route
returning typed, non-actionable summaries is a prerequisite for this Cardputer role and belongs to the
executor and service work, not here.

## Power and battery

**Vendor figures, unverified:** 1400 mAh in the base plus a small cell in the StampS3, charged over
USB-C.

The backlight ladder is implemented and tested in `backlightFor`:

| Charge | Backlight |
|---|---|
| Charging, any level | as configured |
| Above 30% | as configured |
| 11–30% | 60% of configured, floor 20 |
| 10% or less | 35% of configured, floor 15 |

**The floor is the interesting part.** The screen never goes fully dark while it is still showing
readings, because from across a desk a black panel and a panel showing an hour-old floor price look
identical, and one of them is a lie. `theme/README.md` principle 6 makes the same argument from the
other direction: provenance belongs beside the number, which means the number has to stay legible
enough to have provenance.

Other rules:

- **Charging is not battery.** On USB the device is by definition also linked, so it runs at full
  brightness.
- **An idle panel writes nothing.** The adapter skips any slot whose surface has not changed, so a
  panel that has not changed costs no bytes down the cable — the same trick `streamdeck.ts` uses to
  keep an idle Stream Deck off the USB bus.
- **Sleep is allowed; waking with a stale frame is not.** If the firmware sleeps the panel, then on
  wake it must show what it has *and how old it is* until the host's next frame lands. A device that
  wakes into a confident-looking old reading is the single worst thing this class of hardware can do.
- **Charge is reported, not polled.** The device sends `power` when it changes; the host re-derives
  the backlight without being asked.

## When the service is unreachable

Two distinct failures, and the device must never use one word for both:

**Link down** — no host: cable out, host asleep, adapter crashed. The host sends `ping` every five
seconds; the firmware treats fifteen seconds of silence as link-down. It then:

- keeps the last content on screen, every row faded;
- replaces the status bar with `link down` and the age of what is shown;
- drops to the backlight floor, and does not blank.

Faded rather than blank is `theme/README.md`'s own rule for `.row--faded` — "faded, never hidden,
because removing a stale row reads as one the user deleted" — and a blank screen is indistinguishable
from a device that is simply off.

**Service down** — the host is fine, the Anchor data service is not. The host is still painting, and
the panel already handles this: `SEGMENT_SOURCES["anchor.service"]` renders `anchor · not running`,
and readings render as an em dash rather than a zero, because a zero is a reading and there is nothing
to read. That distinction is already tested in `panel.test.ts`; the Cardputer inherits it for free.
The service being up but having no wallet configured is a third, separately worded state, for the same
reason.

**Proposals under either failure** get the strictest treatment. They stay on screen, marked
unverified, with their age as the headline — a proposal may have been cancelled, filled, or expired
while the link was down, and the device cannot know. The "raise on the desktop" affordance stays,
because it is a desktop action and still exactly the right thing to do. Nothing about the rendering
may imply currency.

**Boot with no host** shows the Anchor mark, the firmware and protocol versions, and `waiting for
host`. Not an empty panel, and certainly not a plausible-looking one.

## Firmware

### What runs on the device

**Built, and running in flint's simulator.** `apps/cardputer/src/anchor.cpp` is a
view like any other flint app: it draws the body and answers keys, and the spine owns the menu, the
exit convention and the status bar. It simply is not in flint's tree. One difference from the sketch
below is worth carrying back into this document: flint draws its own status bar across the bottom 12
rows, so the host's geometry stops at 123 rows rather than 135. `CARDPUTER_FLINT` in the adapter is that area, an 18px strip over nine 80x35 tiles, and a
test asserts it tiles exactly.

A thin renderer, and deliberately nothing else. It holds:

- the palette, received from the host;
- the slot rectangles, received per frame, so layout stays authoritative on the host side;
- how to draw a `tile`, a `bar`, a `list` and a `detail`, natively, in flint's own primitives —
  there is no pixel transport on this cable and there is not going to be one;
- the slot id `screen:0` alongside `strip:0` and `key:0..8`, and the rule that the body is painted
  as nine tiles or as one screen and never both: whichever half a frame paints, the other is
  dropped, because they are two ways of using the same 240x105 rectangle;
- a window over a list's rows, kept around `selected` so the row the arrows are moving is always on
  the glass, with a strip under the rows counting against the total the host sent rather than
  against the twelve the device keeps;
- the keyboard scan, and the mapping to protocol key names;
- a link-liveness timer and the battery reading.

It holds **no** data model, no wallet, no key, no cache of anything it did not just receive, and — in
the USB build — no network stack at all. Wi-Fi and BLE should be compiled out: an ESP32 with a radio
it never uses is attack surface with no upside, and leaving it out is also the clearest possible
statement that the device does not talk to anything but the cable.

### Framework

**Arduino core for ESP32, with M5Unified / M5Cardputer and M5GFX.** The reasoning is the same one
AGENTS.md applies to OpenSea's packages: prefer the vendor's own tooling over a hand-rolled copy,
because the platform moves and the copy rots. M5GFX is M5Stack's own driver and already knows the
Cardputer's ST7789 offsets — a detail that is exactly the kind of thing to get subtly wrong by hand —
and M5Cardputer provides the keyboard matrix scan.

Alternatives, and why not for v1:

- **ESP-IDF** — more control and a smaller image, considerably more work, and the display and keyboard
  drivers would be ours. Worth revisiting only if the Arduino redraw budget is missed.
- **MicroPython / UIFlow** — fastest to iterate and the obvious choice for a demo, but slower redraws,
  a much larger runtime for something that should be tiny, and a filesystem full of editable source on
  a device the design treats as public.

The firmware needs a JSON reader. ArduinoJson is the usual answer and is a **firmware** dependency —
it does not touch `package.json` and does not affect Anchor's runtime dependency count — but it should
still be pinned and named in the build, and a hand-rolled reader for a seven-message protocol is a
legitimate alternative worth an hour's thought.

### Flashing

Over USB-C. The ESP32-S3 has native USB, so no bridge chip and no driver.

```bash
# From the repository root. Builds, checks the attached unit, writes the app.
node scripts/device.ts flash cardputer
node scripts/device.ts monitor cardputer
```

The FQBN this section used to name, `esp32:esp32:m5stack_stamps3`, does not exist: the Espressif
core calls the board `m5stack_stamp_s3` and has had a `m5stack_cardputer` since 3.x. It was written
from memory, which is the mistake AGENTS.md names about endpoint paths, in another dialect.

**Unverified, and the first things to check with hardware in hand:**

- Keep *USB CDC On Boot* enabled in the board settings. Disable it and the serial port disappears,
  which reads as a dead device.
- If the port does not enumerate, hold G0 while plugging in for download mode.
- The port should appear under `/dev/serial/by-id/` with an Espressif JTAG/serial descriptor. The
  adapter's port matcher is written against that name and is guesswork until someone looks.
- On Omarchy, logind grants the logged-in user access to the device node, the same as for
  `/dev/hidraw*` and the Stream Deck. If it does not, that is a udev rule, not a permissions hack.

M5Burner is fine for one-off flashing by hand; it should not be the documented path, because a
reproducible build is the point.

### Where firmware lives

**Decided: the app is in `apps/cardputer/`, the platform is in `platform/cardputer/`.**
`apps/cardputer/` holds the views, the on-device reader, its simulator stand-in and the menu art.
`platform/cardputer/` is flint. `apps/cardputer/platformio.ini` is the whole of the glue, and it
reaches flint through `apps/cardputer/flint`, a symlink to `../../platform/cardputer` that keeps every
PlatformIO source pattern pointing down from the project, which is flint.ini's first rule.

**flint is no longer a submodule (2026-12).** It was `ryanio/cardputer` pinned to a commit. Anchor
became a layered monorepo (platform, opensea, apps; see `AGENTS.md`), and a submodule was one more
command for every person cloning it to flash a unit, so flint's tree was imported as plain files from
`ryanio/cardputer` at `617f3bf`, its main at the time, which includes the Cloudflare CA roots fix and
the pinned dependencies. Squash merges mean history would not have carried over through any merge
strategy, so none was attempted: **flint's history lives in the archived
[github.com/ryanio/cardputer](https://github.com/ryanio/cardputer) up to `617f3bf`.** Two things
changed on import. flint's own apps (Coral's Reef and Bankr, GlyphBots, Womps, Gas, Maze, Calm, Beat,
Rain) moved from `src/views/` to `platform/cardputer/examples/`, so `src/` is the platform alone and an
app pack names the examples it wants instead of subtracting the rest; Wi-Fi Setup stayed in
`src/views/` because it is part of the platform. And flint's `AGENTS.md` became
`platform/cardputer/docs/RULES.md`, because this repository allows one rules file.

flint's own GitHub workflows did not come along. What they checked, and where it went:

| flint check | Now |
|---|---|
| network state regressions (`test/net_*_test.cpp`) | `scripts/firmware-host.test.ts`, in CI |
| generated files match their sources (`tools/fixtures/bundle.py --check`) | `scripts/firmware-host.test.ts`, in CI |
| every build compiles | Anchor's build of flint (the ADV target and the simulator) runs in the cardputer firmware job. flint's own all-examples build (`pio run` in `platform/cardputer`) is not in CI |
| the code matches `.clang-format` (clang-format 21.1.2 via pip) | not ported: it needs a pinned Python package in CI, and the Anchor sources have never been held to it |
| the five sources answer as the firmware reads them (daily, networked) | not ported: a scheduled job against third-party APIs that only flint's examples read |

**This reverses an earlier decision in this document, and the reason is worth stating plainly,
because the first answer was not wrong about the thing it was looking at.** The question was read as
"where should a firmware live", and against that question flint wins outright: it already had a view
contract, an exit convention, a keyboard layer that has met the ADV's TCA8418 controller, a status
bar and a simulator, and a second firmware for one device is a cost with no payer. All of that still
holds. None of it was ever the argument for putting *Anchor's* files in flint's tree.

The argument that decided it is about the person at the other end. Someone who installs Anchor and
flashes a Cardputer with it should find one screen on the unit: theirs. In flint's tree that took a
build profile to arrange, and the profile still shipped a firmware carrying ten unrelated apps —
a drum machine, a marble maze, four token feeds — that a wrong keystroke could surface, and that a
reader of the source had to scroll past to find the panel. Symmetrically, someone reading flint had
Anchor's wire protocol in the middle of it, for a program flint does not speak to. Two projects, two
audiences, one tree: the ownership was wrong even where the reuse was right.

So the reuse stays and the ownership moves. Anchor builds *against* flint rather than living in it.
An Anchor build compiled no flint view at all when this was written — measured at 33.5% of the app
slot against the full firmware's 37.7% — so "only the Anchor app is on this unit" was a fact about
what was linked rather than a setting somebody could get wrong.

**Updated for the OpenSea offsite: that is no longer quite true, on purpose.** `[anchor]` in
`platformio.ini` now names two of flint's own views back into the build — Maze and Calm — and
`FLINT_PROFILE_VIEWS` lists all three, so a unit boots to a small menu rather than straight into
Anchor. Beat was tried and dropped: the ADV's speaker is not good enough to carry an eight step
drum machine, and a keyboard-only view with no other reason to be there stayed out rather than
shipping a worse version of it. The reasoning above still holds for why *Anchor's own files* live
outside flint's tree, and still governs every view that touches Anchor's data or wire protocol; it
does not extend to "the firmware may never show anything else." A unit handed to a stranger at a
table for thirty seconds benefits from something to play with that needs no portfolio and no
explanation, and both were picked because they cost the build nothing to be wrong about: no
network, no store prefix, no dependency on anything Anchor owns. Anchor is still first in the menu,
and the wire protocol, the
one thing this section's argument actually protects, is unchanged.

What made it possible is that flint grew a way to host an app it does not contain, which is
[`docs/APPS.md`](https://github.com/ryanio/cardputer/blob/main/docs/APPS.md) in that repository:
`flint.ini` for the board and flags, a profile declarable in build flags, `view::appBegin` for
whatever an app owns beyond drawing, and `view::View::art` for a menu icon that is not in flint's
atlas. None of the four mentions Anchor. That is the test of whether this was a platform change or
an Anchor-shaped hole, and it is the reason this belongs upstream rather than in a fork.

What Anchor gave up, while flint was a submodule, was a wire format whose two ends move in one commit,
plus one command every contributor had to run. The import removed the second cost. What it gains is
the platform, the simulator, and a unit that is one app.

Three things flint grew earlier, when the app was still inside it, were friction worth fixing in the
platform rather than working around in the view, and they stayed behind when the view left:
`ui::clip`; an `asciify` that folds an em dash to a hyphen rather than dropping it, since Anchor
writes one wherever it has no reading; and profiles. The host link went the other way. It was
flint's `cable.*` while Anchor lived there, then Anchor's, and then it was removed with the rest of
the host path.

## What the scaffold does today

`apps/streamdeck/src/adapters/cardputer.ts`, with `apps/streamdeck/src/adapters/cardputer.test.ts` running under
`node --test` with no hardware:

- implements `AnchorDevice` in full, with capabilities declaring one strip and nine key slots and
  only the three input kinds the device actually has;
- lays out 240x135 as a status bar plus a 3x3 grid, with a test that the slots tile the screen
  exactly;
- speaks the NDJSON protocol above, validating everything inbound and skipping unchanged slots
  outbound;
- maps the keyboard: arrows move a device-local cursor, Enter and the number row press, Tab pages via
  a swipe, `/` opens the filter;
- runs the filter as a mode in which no `DeviceInput` is emitted at all;
- derives the backlight from the reported charge, with a floor;
- is driven, in its own tests, by an unmodified `Panel` built from an ordinary `panel.json` config.

What it deliberately does not do: fake a list surface, invent an input kind, open a network socket,
add a dependency, or touch shared code.

## Decisions for a human

1. **The contract changes.** `Surface` gains `list` and `detail`; `DeviceInput` gains `text`;
   `panel.ts` gains a slot-id helper for a screen. These land in files the ESP32 work is also touching
   and should be sequenced, not merged in parallel.
2. **A `/proposals` route** on the data service — read-only, typed, non-actionable. Without it the
   proposal-queue Cardputer has nothing to render.
3. **Wi-Fi or a broker**, if tethered Cardputers turn out to be unacceptable. That is a change to
   invariant 6's blast radius and needs `docs/security.md` updated in the same change, plus — for
   MQTT — the first new runtime dependency this workspace would take.
4. ~~**Where firmware lives**~~ — settled twice. First as "in flint", then, once it was clear that an
   Anchor unit should carry no flint app and flint should carry no Anchor protocol, as "the app
   here, flint as a pinned submodule", and then flint was imported as plain files at
   `platform/cardputer/`. See [Where firmware lives](#where-firmware-lives).
5. **`O_NOCTTY`.** If it turns out to matter for opening the serial port from a daemon with no
   controlling terminal, `fs.createReadStream` cannot pass the flag and the fix is either a tiny
   native helper or a serial-port dependency. Worth knowing before it is a surprise.
