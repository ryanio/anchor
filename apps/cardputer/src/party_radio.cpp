#include <Arduino.h>
#include <stdio.h>
#include <string.h>

#include <new>

#include "../../../platform/common/espnow_link.h"
#include "../../party/party_bots.h"
#include "../../party/party_radio.h"
#include "net.h"

// Party mode's radio on the Cardputer: ESP-NOW from platform/common, with flint's own Wi-Fi held off
// the channel for as long as the link is up (`net::hold`). Not built for the simulator, which links
// sim/party_radio_sim.cpp in its place.
//
// Practice swaps the radio for `party_bots.h`'s room of computer players, the same bots the
// simulator and host/party_test.cpp play against, so one person with no other unit and no network
// can play a whole game. Practice opens no ESP-NOW and leaves Wi-Fi alone (no `net::hold`): it is
// all in memory. Its heap cost is the room plus three bots, about 15 KB, freed by end().
namespace party_radio {

namespace {
char line[40] = "radio off";
bool practice = false;
party::SimRoom *room = nullptr;
uint32_t clockMs = 0;
// This unit's id in a practice room. The bots' ids are 0xB07000xx, so anything else is fine; the
// station MAC is used when there is one so the avatar default matches the real party's.
uint32_t practiceId = 0;
// What begin() opened, so end() closes that and not whatever `practice` says by then.
bool roomOpen = false;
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
	if (practice) {
		delete room;
		room = new (std::nothrow) party::SimRoom();
		if (room == nullptr) {
			snprintf(line, sizeof(line), "practice: out of memory");
			return false;
		}
		clockMs = millis();
		// Hosting: three bots join the room this unit opens.
		room->begin(party::SimRoom::Scene::Hosting, clockMs);
		practiceId = espnow_link::selfId();
		if (practiceId == 0) {
			practiceId = 0x5100CA01u;
		}
		roomOpen = true;
		snprintf(line, sizeof(line), "practice, no radio");
		return true;
	}
	net::hold(true);
	const bool up = espnow_link::begin(CHANNEL);
	if (up) {
		snprintf(line, sizeof(line), "ESP-NOW ch %u", (unsigned)CHANNEL);
	} else {
		snprintf(line, sizeof(line), "radio error %d", (int)espnow_link::link().lastError);
		net::hold(false);
	}
	return up;
}

void end()
{
	if (roomOpen) {
		delete room;
		room = nullptr;
		roomOpen = false;
		snprintf(line, sizeof(line), "radio off");
		return;
	}
	espnow_link::end();
	net::hold(false);
	snprintf(line, sizeof(line), "radio off");
}

bool send(const uint8_t *data, size_t len)
{
	if (roomOpen) {
		if (room == nullptr) {
			return false;
		}
		room->send(data, len, clockMs);
		return true;
	}
	return espnow_link::broadcast(data, len);
}

bool receive(uint8_t *data, size_t capacity, size_t &len)
{
	if (roomOpen) {
		party::Packet p;
		if (room == nullptr || !room->receive(p, clockMs) || p.len > capacity) {
			return false;
		}
		memcpy(data, p.data, p.len);
		len = p.len;
		return true;
	}
	espnow_link::Frame frame;
	while (espnow_link::receive(frame)) {
		if (frame.len <= capacity) {
			memcpy(data, frame.data, frame.len);
			len = frame.len;
			return true;
		}
	}
	return false;
}

uint32_t selfId()
{
	return roomOpen ? practiceId : espnow_link::selfId();
}

void tick(uint32_t now)
{
	clockMs = now;
	if (room != nullptr) {
		room->tick(now);
	}
}

const char *describe()
{
	return line;
}

}  // namespace party_radio
