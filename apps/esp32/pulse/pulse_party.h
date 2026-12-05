#ifndef ANCHOR_PULSE_PARTY_H
#define ANCHOR_PULSE_PARTY_H

#include <stdint.h>

/*
 * Party: Higher or Lower for a table of units, over ESP-NOW, on the big screen.
 *
 * Opened from the companion's Party button. It lists rooms in range and offers to host one; a host's
 * panel is the natural scoreboard, but any unit can host and every unit plays. Each round shows two
 * tokens from the dated deck and one question, and a tap on a card is the answer.
 *
 * The rules and the protocol are `apps/party/party_game.h`, shared with the Cardputer and played on
 * a desktop by `apps/party/host/party_test.cpp`. This file draws `RoomView` and turns taps into
 * `answer`, `join` and `start`; `pulse_party_radio.cpp` is the ESP-NOW underneath.
 *
 * Lifecycle as `pulse_example.h` describes: one empty screen object for the life of the unit, its
 * children built on load and deleted on unload. While it is open the radio belongs to the party:
 * `pulse.ino` stops ticking Wi-Fi and the feed for as long as `active()` holds.
 */
namespace pulse_party {

/* Create the (empty) screen object. Call once from `setup()`. */
void begin();

/* Show it and bring the radio up, remembering the screen to go back to. */
void open();

/* True while the screen is up and the radio is the party's. */
bool active();

/* Call every `loop()` pass. Drains the radio, steps the room, sends, and updates the screen. Does
 * nothing while the screen is closed. Never waits. */
void tick(uint32_t now);

}  // namespace pulse_party

#endif /* ANCHOR_PULSE_PARTY_H */
