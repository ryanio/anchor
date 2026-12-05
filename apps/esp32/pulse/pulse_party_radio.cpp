#include <stdio.h>
#include <string.h>

#include "../../../platform/common/espnow_link.h"
#include "../../party/party_radio.h"

/*
 * Party mode's radio on the pulse display: ESP-NOW from platform/common.
 *
 * Holding Wi-Fi off the channel is `pulse.ino`'s side of the bargain: while `pulse_party::active()`
 * it stops calling `pulse_wifi::tick()` and `feed::tick()`, so nothing rejoins a network or starts a
 * fetch. When the party ends, the Wi-Fi tick finds the station unassociated and rejoins the saved
 * network on its next pass. Not built for the simulator, which compiles
 * `sim/src/party_radio_sim.cpp` in its place.
 */
namespace party_radio {

namespace {
char line[40] = "radio off";
}

bool begin()
{
  const bool up = espnow_link::begin(CHANNEL);
  if (up) {
    snprintf(line, sizeof(line), "ESP-NOW ch %u", (unsigned)CHANNEL);
  } else {
    snprintf(line, sizeof(line), "radio error %d", (int)espnow_link::link().lastError);
  }
  return up;
}

void end()
{
  espnow_link::end();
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
