#include <Arduino.h>
#include <stdlib.h>
#include <string.h>

#include "../../party/party_bots.h"
#include "../../party/party_radio.h"

// Party mode's radio in the simulator: a table of computer players instead of ESP-NOW.
//
// ANCHOR_PARTY_SIM picks the table, the same way ANCHOR_SIM_STATE picks the reader's:
//
//   (unset), host   three bots join whatever room this unit opens
//   join            a bot opens a room with two bots in it, and starts once this unit is in
//   hostleft        the same, and the bot host is switched off at the start of round two
//
//   ANCHOR_PARTY_SIM=join .pio/build/sim-anchor/program --keys "3" --shot /tmp/party
//
// The bots are `apps/party/party_bots.h`, the same ones `host/party_test.cpp` plays whole games
// against, so this screen is driven by the real protocol and the real rules. It says nothing about
// the radio itself.
namespace party_radio {

namespace {
party::SimRoom *room = nullptr;
uint32_t clock_ms = 0;
// Practice ([P] in the party menu) always seats the unit as host of a room the bots join, whatever
// ANCHOR_PARTY_SIM says, which is what the unit's own practice does. The flag is kept so the screens
// that say "Practice" say it only when it was asked for.
bool practice = false;
}  // namespace

void setPractice(bool on)
{
	practice = on;
}

bool practicing()
{
	return practice;
}

bool begin()
{
	delete room;
	room = new party::SimRoom();
	clock_ms = millis();
	room->begin(practice ? party::SimRoom::Scene::Hosting
	                     : party::SimRoom::sceneNamed(getenv("ANCHOR_PARTY_SIM")),
	            clock_ms);
	return true;
}

void end()
{
	delete room;
	room = nullptr;
}

bool send(const uint8_t *data, size_t len)
{
	if (room == nullptr) {
		return false;
	}
	room->send(data, len, clock_ms);
	return true;
}

bool receive(uint8_t *data, size_t capacity, size_t &len)
{
	party::Packet p;
	if (room == nullptr || !room->receive(p, clock_ms) || p.len > capacity) {
		return false;
	}
	memcpy(data, p.data, p.len);
	len = p.len;
	return true;
}

uint32_t selfId()
{
	return 0x5100CA01u;
}

void tick(uint32_t now)
{
	clock_ms = now;
	if (room != nullptr) {
		room->tick(now);
	}
}

const char *describe()
{
	return "simulated room";
}

}  // namespace party_radio
