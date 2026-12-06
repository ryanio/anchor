# Party mode

Party is Higher or Lower for a table of units. Each round shows two tokens from one dated deck and
one question ("More 24h volume?", "Bigger 24h move?", "Higher price?"). Everyone picks A or B within
ten seconds, the reveal shows both readings and who scored, and after seven rounds the unit with the
most points wins. Cardputers and Waveshare ESP32 panels play in the same room, over ESP-NOW, with no
router and no internet.

Every unit deals from the same deck: OpenSea trending tokens recorded on 2026-12-05
([`opensea/core/snapshot.h`](../opensea/core/snapshot.h), generated from
[`opensea/fixtures/trending-2026-12-05.json`](../opensea/fixtures/trending-2026-12-05.json)). The
date is on screen the whole game, because these are that day's numbers, not today's.

## Start a room

On the ESP32, tap Party on the home screen (bottom row, next to Spin). On the Cardputer, open Play
from the launcher (`1`), then Party, its first row (`1` again).

1. Pick a name. Each unit starts with one of sixteen (Whale, Kraken, Pengu and so on) and keeps your
   choice. Tap the name row on the ESP32. On the Cardputer your name lives in Me (`3` from the
   launcher), where left and right change it; Party shows it.
2. One person hosts. Tap Host a room, or press `H`. Any unit can host; the ESP32's big screen makes a
   good scoreboard, but a Cardputer works the same.
3. Everyone else joins. Rooms in range are listed under "Rooms nearby" with the host's name and how
   many are in. Tap the room, or press its number (`1` to `3`).
4. When everyone is in, the host taps Start, or presses Enter. A three second countdown runs, then
   the first question.
5. Answer by tapping card A or B, or pressing `A`/`B` (left/right also work). A right answer is worth
   100 points plus up to 100 more for speed. A round ends early once every connected player has
   answered.
6. After round seven the winner is shown with confetti and a chirp. The host can start another game
   from the same screen; everyone still connected stays seated and scores reset.

Leave with the Leave button on the ESP32, or Escape on the Cardputer, which leaves the room for
Party's menu (a second Escape goes back to Play). A host leaving ends the room for everyone. Every
finished game, practice included, adds to your scores in Me on the Cardputer.

## Practice

One person can play a whole game alone against computer players, with no other unit nearby and no
network. Practice keeps Wi-Fi as it is and opens no ESP-NOW: the other players are the bots from
[`apps/party/party_bots.h`](../apps/party/party_bots.h), the same ones the simulators and the host
tests play, running in memory on the unit. Your unit hosts, three bots join within a second or two,
and you start the game as a host would. The rules, deck and scoring are the real ones.

- On the Cardputer, press `P` in the Party menu. The lobby says "Practice" and "vs computer";
  Escape or `del` quits back to Party's menu, and the real radio comes back.
- On the ESP32, tap Practice on the Party screen.

On the Cardputer, practice takes about 15 KB of heap while it runs (the room and three bots, sized
from the structs on a desktop) and frees it on quit. That is well inside the 186 KB the TLS
measurement left free on a unit with no PSRAM, and no TLS session runs while Party is open. Practice
works when the radio did not start, so it is offered either way.

## How many players

Two to eight units per room. Two rooms can run side by side. The usual offsite table (three
Cardputers and two or three ESP32s) fits in one room.

## What to expect

- Party takes the radio. Wi-Fi disconnects while Party is open and the ESP32 stops refreshing its
  feed; both reconnect by themselves when you leave Party.
- A player who walks out of range, or whose unit restarts, is shown as "away" and keeps their seat
  and score. Coming back into range rejoins on its own; a restarted unit rejoins by opening Party and
  picking the room again.
- If the host goes quiet for about five seconds (out of range, battery, switched off), everyone else
  sees "Host left" with their score, and someone starts a new room.
- A room full of eight refuses a ninth, and a unit with a different deck or a different firmware
  version is told so instead of joining.

## Troubleshooting

No rooms listed
: All units use Wi-Fi channel 1. Check that every unit runs the same firmware build: an older or
  newer protocol shows "A room on another version is nearby" instead of the room. Then move closer.

Players drop to "away" and back
: That is packet loss. Bring the units within a few metres of each other with a clear line between
  them. People's bodies absorb 2.4 GHz well, so a unit held in a lap behind a laptop can lose the host.
  The game tolerates heavy loss (the tests play whole games at 20% loss), but not silence.

Everything is slow or lossy in a busy room
: Channel 1 is shared with any Wi-Fi network on or near it. A conference room with many access points
  on channel 1 is the worst case. There is no channel picker yet; spreading the table out or moving
  away from the access point helps.

Someone joined the wrong room
: They can leave and join the other one. Their score in the first room is kept while that game
  lasts.

## How it works

The rules and the wire protocol are plain C++ in [`apps/party/`](../apps/party), with no Arduino
headers, so a desktop compiler plays whole games against them:

- The host owns the room and broadcasts its full state on every change and every 350 ms. Players
  copy what they hear; a lost state is replaced by the next one.
- Every message carries a magic, a protocol version, a type, the sender and a per-sender sequence
  number. Older and duplicate sequence numbers are dropped, so a reordered packet never rolls the
  game back.
- Joins and answers are retried every 300 ms until the host acknowledges them, and the host treats a
  repeat as the same request.
- Players are matched by the low four bytes of the unit's MAC, which is how a returning player gets
  their seat and score back.

The radio underneath is generic: [`platform/common/espnow_link.h`](../platform/common/espnow_link.h)
broadcasts on one channel and its receive callback only copies into a fixed ring
([`radio_ring.h`](../platform/common/radio_ring.h)) that the loop drains. Nothing in it knows about
OpenSea or the game.

The screens are thin: [`apps/cardputer/src/party.cpp`](../apps/cardputer/src/party.cpp) and
[`apps/esp32/pulse/pulse_party.cpp`](../apps/esp32/pulse/pulse_party.cpp).

### Tests and the simulators

[`apps/party/host/party_test.cpp`](../apps/party/host/party_test.cpp) runs with
`node --test scripts/`. It covers the wire format (including a version mismatch), lost, duplicated
and reordered packets, leaving and rejoining mid-game, a host that vanishes, ties, and six full games
over a simulated air with 20% loss, 10% duplicates and random delay.

Both simulators play against computer players from
[`apps/party/party_bots.h`](../apps/party/party_bots.h), over the same protocol:

```bash
node scripts/device.ts sim all
# ESP32, one scene at a time: host, join, hostleft or quick
apps/esp32/sim/lvgl.sh --party host --shot /tmp/party --taps "184,200 184,388 100,220"
# Cardputer
ANCHOR_PARTY_SIM=join .cache/device/build/platformio/sim-anchor/program --keys "11z1aaaa" --shot /tmp/party
# Cardputer practice: Play, Party, P, then start once the bots are in
.cache/device/build/platformio/sim-anchor/program --keys "11pzzzzz\nzzzzzzzzzzzzza" --shot /tmp/practice
```

The simulators say nothing about the radio itself. Range, channel sharing with Wi-Fi, loss in a
crowded room and the chirps need real units.
