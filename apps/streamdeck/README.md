# Stream Deck

Anchor on a Stream Deck, plus the device review renderer. A Stream Deck has no processor to render
with, so a desktop process paints it. The Cardputer and the ESP32 display render on their own and
have no host adapter here; their firmware is in `apps/cardputer/` and `apps/esp32/`.

See [the physical device inventory](../../docs/device-hardware.md) for the intended onsite fleet and
the observations still needed for each unit. The [independent app roadmap](../../docs/device-roadmap.md)
records the platform boundaries and build order.

## Flash a Cardputer or ESP32 display

The M5Stack Cardputer-ADV and the Waveshare ESP32-S3-Touch-AMOLED-1.8 run their own firmware and
need nothing from this machine once flashed. From a fresh clone, on macOS or Linux:

```bash
# macOS, once:  xcode-select --install && brew install node python@3.12
# Arch/Omarchy: sudo pacman -S --needed base-devel python, and Node 26 (mise reads .node-version)
npm ci
node scripts/device.ts bootstrap cardputer   # or esp32; downloads the pinned toolchain once
node scripts/device.ts flash cardputer       # build, check the attached unit, write the app
node scripts/device.ts monitor cardputer     # watch it boot; Ctrl+C stops
```

Run these from the repository root. `flash` reads the chip first and refuses the wrong board, a port
another program holds open, or a unit laid out for other firmware; it keeps saved Wi-Fi unless you
pass `--full`. If a unit does not answer, hold G0 (Cardputer) or BOOT (Waveshare) while plugging it
in and run `flash` again. [`docs/device-development.md`](../../docs/device-development.md#flash-from-a-mac-in-5-minutes)
has the details and recovery steps.

The rest of this file is about the Stream Deck workspace.

**Opt-in.** Nothing here is installed unless you own a device. This workspace keeps its own
`package.json` and its only runtime dependency lives here, so `npm ci` at the repo root does not
pull a USB HID binding onto a machine with nothing plugged in.

## What it needs

**ImageMagick and librsvg**, as system packages. Key faces are drawn as SVG and rasterised, so
without them a device paints nothing. Not npm dependencies and they cannot be — they are binaries,
and the point of this workspace is that its npm side stays a single USB HID binding.

```bash
omarchy pkg add imagemagick librsvg     # or: sudo pacman -S imagemagick librsvg
brew install imagemagick librsvg        # macOS
sudo apt-get install imagemagick librsvg2-bin   # Ubuntu
```

Both, not either. `resolveBinary` looks for `magick` (ImageMagick 7) or `convert` (6), but
ImageMagick 6 does not rasterise SVG itself — it shells out to `rsvg-convert`. On a machine with
ImageMagick and no librsvg the check passes and every render fails, with `delegate failed` rather
than anything about a missing package. Worth tightening: the check proves a binary exists, not that
it can rasterise an SVG.

## Try it

```bash
cd apps/streamdeck && npm install
node src/cli.ts --list    # what is attached
node src/cli.ts           # run the panel
```

No `sudo`, and no udev rule: on Omarchy, logind's `uaccess` ACL already grants the logged-in user
read/write on `/dev/hidraw*`.

Review a panel without hardware — useful in CI, or away from the desk:

```bash
node src/cli.ts --dry-run --preview /tmp/panel.png
node src/cli.ts --dry-run --theme "Rose Pine" --page portfolio --preview /tmp/p.png
```

`--dry-run` renders through a `VirtualDevice`; `--model` picks its geometry (`plus`, `original`,
`mini`, `xl`).

## How it fits together

```
config (panel.json) ─┐
                     ├─► Panel ──► Frame (Surface per slot) ──► Adapter ──► hardware
desktop + service ───┘                     │
                                    tokens.ts (live Omarchy theme)
```

`Panel` never learns which device it is driving. It is handed a device's `SlotSpec`s and fills the
ones that exist, which is what makes the next device an adapter rather than a rewrite. See
[`../docs/devices.md`](../../docs/devices.md) for the contract and how to add one.

## Configuration

`~/.config/anchor/devices.json`, falling back to [`config/panel.json`](config/panel.json).

Icons are written as `\uXXXX` escapes rather than literal glyphs. Nerd Font symbols live in the
private use area, and a literal one is a single copy-paste away from becoming a replacement
character; `""` always survives.

```json
{
  "brightness": 70,
  "pages": [
    {
      "name": "desktop",
      "keys": [
        { "index": 0, "icon": "", "label": "Terminal", "action": "omarchy launch terminal" },
        { "index": 5, "icon": "", "label": "Night", "action": "omarchy toggle nightlight", "state": "nightlight" }
      ],
      "dials": [{ "index": 0, "control": "volume", "press": "volume mute", "step": 5 }],
      "segments": [{ "source": "workspace", "icon": "" }]
    }
  ]
}
```

### Actions

Verb first. An unknown verb is refused rather than guessed at.

| Action | Does |
|---|---|
| `omarchy <args>` | Run an Omarchy command — `omarchy toggle nightlight` |
| `workspace <n>` | Focus a Hyprland workspace, as in `workspace 3` |
| `hypr <lua>` | A raw Lua expression for `hyprctl dispatch`, as in `hypr hl.dsp.window.close()` |
| `exec <cmd> <args>` | Run a command, argv-style. No shell, so no globbing or redirection |
| `page <name>` | Switch panel page |
| `volume <n>` \| `volume mute` | Adjust or mute output, with Omarchy's on-screen display |
| `brightness <n>` | Adjust the backlight, on machines that have one |
| `theme` \| `theme prev` | Cycle Omarchy themes |
| `noop` | Nothing. Useful for a key that is only a readout |

**No action can sign, spend, or approve anything.** That is deliberate: a device is the least
trustworthy requester in the system, and per invariant 1 in `AGENTS.md` the executor decides. A test
asserts those verbs do not exist.

### Key readings

`source` puts a live number on a key, shown large with the label demoted to a caption. This is what
turns a key from a button into a display — which matters when the deck sits on a machine you are
often not in front of.

| Source | Shows |
|---|---|
| `portfolio.total` / `portfolio.nft` / `portfolio.token` | Portfolio value, in USD |
| `portfolio.pnl` / `portfolio.pnlAbsolute` | P&L over the current timeframe, green up, red down |
| `portfolio.nftCount` | NFTs held |
| `token:N` | The Nth largest token holding, captioned with its symbol |
| `nft:N` | An owned piece, rotating; `nft:2` is offset by one from `nft:1` |
| `collection:N` | The Nth collection by holdings, captioned with its slug |
| `portfolio.spark` / `portfolio.pnlSpark` | Total or P&L over the timeframe, over a sparkline of it |
| `chain:N` | The Nth chain by token value, captioned with its name |
| `portfolio.split` | The NFT share of the total, with an NFT/token split |
| `portfolio.chains` | How many chains hold tokens, split by chain value |

A key whose reading names one thing opens it when pressed: a holding or a piece opens its OpenSea
page. A sparkline or a chain share opens the wallet's OpenSea profile, or, with no wallet
configured, opens `~/.config/anchor/config.json` in the editor, the same file the widget's "Add a
wallet to watch" step opens.

Only holdings OpenSea classifies `OK` are shown. Its `status` field also marks `SPAM`, `WARNING`,
`LOW_LIQUIDITY` and `LOW_VALUE`, and an unfiltered "top tokens" list on a wallet that has been
airdropped at is a list of scams wearing Anchor's authority.

An absent reading renders as `—`, never `0`. A zero is a reading; "no wallet configured" is not.

**`collection:N` ranks by count, not value.** `Nft` in the OpenAPI spec carries no price, so ranking
holdings by worth needs a floor-price request per collection. That is a real feature with a real
request budget, not something to approximate — and an approximation here would be indistinguishable
from a measurement.

### Key state

`state` decides when a key renders as active: `nightlight`, `awake`, `muted`, `workspace:N`,
`occupied:N`, `page:<name>`.

### Dial controls

`control` is one of `volume`, `brightness`, `workspace`, `theme`, `timeframe`, `deck` (the deck's
own brightness), `gallery` (how many pieces rotate), or `none`. `press`
takes any action. `step` scales each detent.

`timeframe` is the odd one out, and the most interesting: it changes what is *shown* rather than what
the machine is doing, scrubbing the portfolio window through `HOUR → DAY → WEEK → MONTH`. Those four
are what `/portfolio/value` accepts. A physical control over a data dimension is the thing a dial is
genuinely better at than a keyboard shortcut.

### Strip segments

`workspace`, `window`, `volume`, `brightness`, `cpu`, `memory`, `theme`, `clock`, `page`,
`anchor.service`, `anchor.chain`, `anchor.total`, `anchor.timeframe`, `anchor.age`.

`anchor.age` is provenance rather than decoration: it says how old the figures are and whether the
service served them stale after a failure. A number attached to its age can be checked; one that
simply appears cannot.

A reading that is absent renders as `—`, never as `0`. A zero is a reading; on a machine with no
backlight, "0%" would be a false one.

## Pages

Four ship with keys:

- **desktop**: theme, night light, screenshot, lock, terminal, and a key to each other page. Deck,
  workspace, brightness and theme on the dials.
- **portfolio**: the total and P&L sparklines, the NFT share, two owned pieces and the two largest
  holdings. Dial 1 scrubs the timeframe.
- **chains**: the six largest chains by token value, with keys to the gallery and the desktop.
- **gallery**: six owned pieces, each opening its OpenSea page.

Every shipped key does something when pressed, with or without a wallet, and
`src/panel.test.ts` fails on one that does not. Swipe the touch strip to page.

## Colour and type

Colour resolves through the live Omarchy theme, never a literal — the same rule the Quickshell
widget follows (`theme/README.md` principle 8). Switch theme and the panel follows within a second.

The font family is `monospace`, not a named font, so the device follows whatever `omarchy font set`
wrote. Hierarchy comes from size, weight and colour within that family.

Marks are held to WCAG AA against the surface they are actually drawn on, over every theme installed
on the machine *and* every theme in [`../themes`](../../theme/omarchy), gated by `src/contrast.test.ts`. That
test reads each `colors.toml` from disk rather than resolving it through `omarchy theme dir`,
because a name that does not resolve falls back to Tokyo Night — right at paint time, and in a gate
it means an unreadable palette gets measured as Tokyo Night and passes.

`tokens.ts` corrects a theme in three places, and only where the theme said nothing usable:

- **Tones** — `accent`, `positive`, `negative`, `warning` — clear 4.5:1 on the key. Text contrast
  rather than the 3:1 a mark would need, because each is also drawn as a tile's *reading*, and
  `autoSize` shrinks a long one to 13px to keep its last digits. The correction slides the colour's
  lightness and leaves its hue alone: blending toward the theme's foreground is a hue change, and
  rescuing `rose-pine`'s teal that way produced a slate purple that was legible and no longer Rose
  Pine.
- **Surfaces** — `raised`, `sunken` and the tile edge are real steps off the ground, derived from it
  when the theme's own value is not one, reversing direction where the ground has no headroom. Five
  stock themes set `lighter_background` to their own `background`, which made a key press flash at
  1.02:1. This is the rule `apps/widget/PulseModel.js` already used for the panel.
- **Active keys** carry their tone as a *fill*, and `onActive` picks the marks. A key that is on
  should be lit; the previous 30% tint with the tone drawn back on top measured 2.25:1 on
  `rose-pine`, because a fixed blend fraction barely moves a near-black ground and halves the
  contrast of a near-white one.

A theme authored for a key needs none of this. See [`../themes`](../../theme/omarchy) for what that takes.

## Rendering

A key face is authored as SVG and rasterised by ImageMagick straight to raw RGB, which is what the
device wants — so nothing here decodes an image format, and rendering costs no dependency.
ImageMagick is already a documented tool in this repo.

Glyph metrics are measured, not assumed. Nerd Font symbols advance 0.6em but paint up to 1.04em
wide, so centring on the advance box puts an icon visibly right of centre. `src/glyphs.ts` measures
each glyph through the same rasteriser and caches the result per font under
`$XDG_CACHE_HOME/anchor/`.

**Nothing in `svg.ts` may hard-code a size.** Every radius, inset, gap and font size is a fraction
of the slot it is drawn in, with a floor: `MIN_LEGIBLE_PX`, and a mark that would fall under it is
*not drawn* rather than drawn as four pixels of texture. This is not a style preference — the family
runs from a 120×120 Stream Deck key to an 80×35 Cardputer tile and an 18px status bar, a factor of
seven, and the first version of every one of these numbers was tuned on the largest of them. The
result on the smallest was pill-shaped keys, 4px captions, a sparkline running out through a rounded
corner and a status bar nobody could read. All of it was invisible in the source.

## Reviewing every device, without owning one

```bash
node ../scripts/review.ts devices      # render every device × every state, ~0.6s
node ../scripts/review.ts devices -w   # and again on every save
```

One command, one page — the same `review/index.html` the widget and the bar use, with the same
pins, notes, chapters and walkthrough. A device frame is not a screenshot, but it *is* a PNG of a
surface with a title and a question attached, which is all that page ever needed; so there is one
review tool rather than two. The device half lives in [`src/review.ts`](src/review.ts): the device
profiles, the state fixtures, and a renderer that goes through `Panel` → `composeSvg` → ImageMagick,
which is the same path the hardware is painted through rather than a re-drawing of it.

**A state nobody can look at is a state nobody has designed.** Add a state to `state/anchor.ts` or a
source to `panel.ts` and add a case to `CASES` in the same change; `src/review.test.ts` fails when a
`detail` the client can produce has no card, and when a case names a device, a page or a state that
does not exist — because the failure mode of a review page is that it quietly gets smaller and still
looks finished.

Themes are read from disk by name (`src/themes.ts`), never through `omarchy theme dir`, which falls
back to Tokyo Night for a name it cannot resolve. A card captioned `catppuccin-latte` showing Tokyo
Night is the same class of lie as a plausible number, and harder to notice because it looks fine.

## Development

```bash
npm test           # node --test, no framework
npm run typecheck
cd .. && npm run lint
```

Everything except the adapters runs with no hardware attached.
