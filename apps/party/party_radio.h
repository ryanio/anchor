#pragma once

#include <stddef.h>
#include <stdint.h>

// The radio, as a party view sees it: datagrams to and from every unit in range on one channel.
//
// Declared once here and defined once per build. On a unit it is ESP-NOW
// (`platform/common/espnow_link.h`), wrapped by `apps/cardputer/src/party_radio.cpp` and
// `apps/esp32/pulse/pulse_party_radio.cpp`, each of which also stops its own Wi-Fi from rejoining a
// network while the link holds the channel. In a simulator it is `party_bots.h`'s room of computer
// players (`apps/cardputer/sim/party_radio_sim.cpp`, `apps/esp32/sim/src/party_radio_sim.cpp`).
//
// Nothing here blocks. `receive` hands over frames the radio task already queued.
namespace party_radio {

// Every unit in a party must use the same channel, and nothing else is agreed in advance. 1 is the
// channel most phone hotspots start on, which is the network these units otherwise use at a venue;
// sharing it costs airtime with that network, which docs/party.md says how to judge on site.
constexpr uint8_t CHANNEL = 1;

// Practice: when on, begin() seats this unit in a room of computer players (`party_bots.h`) instead
// of opening the radio, so one person can play a whole party with no other unit and no network. Set
// it before begin(); it holds until changed. A simulator plays against bots either way.
void setPractice(bool on);
bool practicing();

// Pause the unit's internet, tune to CHANNEL and start listening. False if the radio refused.
bool begin();

// Stop listening and give the radio back to the unit's Wi-Fi.
void end();

bool send(const uint8_t *data, size_t len);

// One frame into `data`, oldest first. False when none waits.
bool receive(uint8_t *data, size_t capacity, size_t &len);

// This unit's identity in a room; the same after a reboot. Valid after begin().
uint32_t selfId();

// Called every loop pass with the time. A unit has nothing to do here; a simulator moves its bots.
void tick(uint32_t now);

// One line for a footer or a log: "ESP-NOW ch 1", or why it is not up.
const char *describe();

}  // namespace party_radio
