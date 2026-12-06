# Anchor OS

The Cardputer and the ESP32 touch panel run one operating system. They have the same places, in
the same order, with the same names, colours, words and sounds. A person who learns one unit at the
offsite can pick up the other and know where everything is.

## What a unit is for

Each unit is your player at the offsite: a small companion with your name and face that you play
with other people. OpenSea market data is what the games are about. Everything works with no
internet; live data replaces the dated snapshot when Wi-Fi is up.

## The four places

| Key | Place | What is there |
|---|---|---|
| `1` | Play | Party (host, join, practice), Floor Guess, and the small games |
| `2` | Market | Trending tokens, live or the dated snapshot, token detail, Spin |
| `3` | Me | Your name, your face, and your scores across the offsite |
| `4` | Settings | Wi-Fi, sound, brightness, about and health |

The table lives in [`apps/shell/places.h`](../apps/shell/places.h), and both launchers read it.

Portfolio, wallets, the example view and fidget are not in the offsite build's navigation. They
needed an API key or a wallet, or did nothing a person would come back to.

## Scores that last

[`apps/shell/player_stats.h`](../apps/shell/player_stats.h) keeps party points, games, wins, the
best Floor Guess streak and Floor Guess accuracy. Each unit stores them under `me/stats` and keeps
them across restarts, so a round on the first day still counts on the last. Practice games count.
Me shows them.

## One look

Colours come from the `--os-*` tokens in [`theme/tokens.css`](../theme/tokens.css), which both
boards' generated palettes map onto. Change a colour there, never in a board header.

- Ground is near black. Tiles and cards sit on `surface`; anything you can press is `raised`; the
  one primary action on a screen is `accent` with dark text.
- Text is `ink`; labels and sentences are `ink-dim`. Green means up or worked, red down or failed,
  amber notice.
- The OS is called Anchor on every screen. Board and build names ("flint", "pulse") appear only on
  the about and health screen.

## One layout

Every screen has the same three parts:

1. A header: the screen's title, and on the ESP32 a Back button at its left.
2. The content.
3. At most one primary action, full width, at the bottom.

## Touch targets on the ESP32

The panel is 368x448 pixels on a 1.8 inch screen, about 320 pixels per inch, so 46 pixels is under
4 mm. A finger needs 7 to 9 mm.

- Every touch target is at least 96 pixels tall and at least 96 wide (`pulse_design::TOUCH_MIN`).
- At most four targets on a screen besides Back.
- Leave at least 12 pixels between targets.
- Back is a button at least 96 by 72 at the top left, and a swipe right from the left edge.
- Home is a 2x2 grid of place tiles, each about 158 pixels square, with the companion face small
  above them and the status line (Wi-Fi, battery, offline) at the top.

## Keys on the Cardputer

- `1` to `4` jump to the places from the launcher. The launcher shows them in the same order with
  the same icons as the ESP32's tiles.
- Enter or OK opens, Escape goes back, arrows move. These do the same thing everywhere.
- Inside a place, items are numbered and their number opens them.

## Words

Use the shared words in `apps/shell/places.h` (`shell::words`): "Practice", "Host a room", "Join",
"Play again", "Back", "Offline". A snapshot is always labelled with its date.

## Sound

The same three chirps everywhere a unit has a speaker: a tap confirm, a right answer, a wrong
answer. A win plays the win tune.
