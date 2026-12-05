---
title: "A game you can hand someone"
date: "2026-12-04"
summary: "Cardputers and ESP32s now play Higher or Lower together over radio, with no Wi-Fi and no desktop, ready for a table full of people."
---

Put a few Cardputers and ESP32 displays on a table and they can now play a game together. Open
Party on any of them, one unit hosts, the rest join from a list of rooms nearby, and everyone gets
the same question: which of two tokens had more 24 hour volume, or moved more. Ten seconds to
answer, seven rounds, then a winner. Up to eight players, either kind of device can host, and a
player who walks off and comes back keeps their score.

There is no Wi-Fi in the picture. The units talk to each other over ESP-NOW, the radio the ESP32
chip already has, so the game works in a room where nobody knows the network password. Every unit
plays from the same recorded deck, dated 2026-09-23, and says so on screen. Live numbers would mean
five devices fetching at slightly different moments and disagreeing about the answer.

Most of the work went into what happens when packets go missing. Every message carries a version
and a sequence number, the host waits for acknowledgments and resends, and the tests run a host and
several players over a fake radio that drops a fifth of everything. A real crowded room drops in
bursts rather than at random, which is the first thing to watch at a real table.

One catch only showed up in the code review. ESP-NOW only hears peers on its own channel, and a unit
still joined to Wi-Fi is tuned to whatever channel the access point picked. So Party drops the
network, tunes to a fixed channel, and keeps the ESP32's own Wi-Fi manager from rejoining mid game.
The Cardputer needed a new way to lend its radio out, and gets its network back when you leave.

The rest of the day was about making the units worth picking up. The ESP32 now reacts to being
handled: shake it and the face hops, flip it and it tumbles, lay it face down and the screen goes
dark, plug it in and it says so. The Cardputer stopped rebooting when you backed out of a token
mid load, opens straight into trending, and gained Floor Guess and a template game meant to be
copied. Anyone with a Mac can now flash either device with one command that checks it has the
right board before writing.

Under all of it the repository changed shape. Hardware code lives in `platform/`, OpenSea code in
`opensea/`, and what people see in `apps/`, and CI fails anything that reaches the wrong way.
Flint, the Cardputer platform, moved in from its own repository. Both devices now read OpenSea
through one shared parser, and the desktop service is checked against the same recorded responses.
That check found a real bug on its first run: the desktop portfolio dropped its P&L on days it was
up, because OpenSea writes a gain with a plus sign.

Both units were flashed tonight and booted clean. Nobody has played a round on the glass yet.
