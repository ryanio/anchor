#include <Arduino.h>
#include <esp_heap_caps.h>
#include <stdio.h>
#include <string.h>

#include <new>

#include "../../../platform/common/espnow_link.h"
#include "../../party/party_bots.h"
#include "../../party/party_radio.h"

/*
 * Party mode's radio on the pulse display: ESP-NOW from platform/common.
 *
 * Holding Wi-Fi off the channel is `pulse.ino`'s side of the bargain: while `pulse_party::active()`
 * it stops calling `pulse_wifi::tick()` and `feed::tick()`, so nothing rejoins a network or starts a
 * fetch. When the party ends, the Wi-Fi tick finds the station unassociated and rejoins the saved
 * network on its next pass. Not built for the simulator, which compiles
 * `sim/src/party_radio_sim.cpp` in its place.
 *
 * Practice is the simulator's room on the unit: `party::SimRoom` from `party_bots.h`, three computer
 * players who join the room this unit hosts. In practice `begin()` never touches ESP-NOW or Wi-Fi,
 * and `pulse_party::holdsRadio()` is false, so `pulse.ino` keeps ticking Wi-Fi and the feed under
 * it. The room is about 4 KB plus three bots of about 3.5 KB each in a vector, and their in-flight
 * frames; the room itself is placed in PSRAM, and the vector's one block is large enough that the
 * core's malloc puts it there too, so internal heap only carries the small inbox vectors.
 */
namespace party_radio {

namespace {
char line[40] = "radio off";
bool practice = false;
party::SimRoom *room = nullptr;
uint32_t clock_ms = 0;

void endPractice()
{
  if (room == nullptr) return;
  room->~SimRoom();
  heap_caps_free(room);
  room = nullptr;
}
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
    endPractice();
    void *at = heap_caps_malloc(sizeof(party::SimRoom), MALLOC_CAP_SPIRAM);
    if (at == nullptr) at = heap_caps_malloc(sizeof(party::SimRoom), MALLOC_CAP_8BIT);
    if (at == nullptr) {
      snprintf(line, sizeof(line), "no memory for bots");
      return false;
    }
    clock_ms = millis();
    room = new (at) party::SimRoom();
    room->begin(party::SimRoom::Scene::Hosting, clock_ms);
    snprintf(line, sizeof(line), "practice, no radio");
    return true;
  }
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
  if (room != nullptr) {
    endPractice();
    snprintf(line, sizeof(line), "radio off");
    return;
  }
  espnow_link::end();
  snprintf(line, sizeof(line), "radio off");
}

bool send(const uint8_t *data, size_t len)
{
  if (room != nullptr) {
    room->send(data, len, clock_ms);
    return true;
  }
  if (practice) return false;
  return espnow_link::broadcast(data, len);
}

bool receive(uint8_t *data, size_t capacity, size_t &len)
{
  if (room != nullptr) {
    party::Packet p;
    if (!room->receive(p, clock_ms) || p.len > capacity) return false;
    memcpy(data, p.data, p.len);
    len = p.len;
    return true;
  }
  if (practice) return false;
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
  /* The same four MAC bytes `espnow_link::selfId` uses, from eFuse, without asking the Wi-Fi driver. */
  if (practice) {
    const uint64_t efuse = ESP.getEfuseMac();
    uint8_t mac[6];
    for (int i = 0; i < 6; i++) mac[i] = (uint8_t)(efuse >> (8 * i));
    return ((uint32_t)mac[2] << 24) | ((uint32_t)mac[3] << 16) | ((uint32_t)mac[4] << 8) | mac[5];
  }
  return espnow_link::selfId();
}

void tick(uint32_t now)
{
  clock_ms = now;
  if (room != nullptr) room->tick(now);
}

const char *describe()
{
  return line;
}

}  // namespace party_radio
