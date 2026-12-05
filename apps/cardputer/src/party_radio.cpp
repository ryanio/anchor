#include <stdio.h>
#include <string.h>

#include "../../../platform/common/espnow_link.h"
#include "../../party/party_radio.h"
#include "net.h"

// Party mode's radio on the Cardputer: ESP-NOW from platform/common, with flint's own Wi-Fi held off
// the channel for as long as the link is up (`net::hold`). Not built for the simulator, which links
// sim/party_radio_sim.cpp in its place.
namespace party_radio {

namespace {
char line[40] = "radio off";
}

bool begin()
{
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
	espnow_link::end();
	net::hold(false);
	snprintf(line, sizeof(line), "radio off");
}

bool send(const uint8_t *data, size_t len)
{
	return espnow_link::broadcast(data, len);
}

bool receive(uint8_t *data, size_t capacity, size_t &len)
{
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
	return espnow_link::selfId();
}

void tick(uint32_t)
{
}

const char *describe()
{
	return line;
}

}  // namespace party_radio
