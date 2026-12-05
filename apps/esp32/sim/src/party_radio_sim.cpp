/*
 * Party mode's radio in the simulator: a table of computer players instead of ESP-NOW.
 *
 * `--party host|join|hostleft` in `lvgl_main.cpp` picks the table and opens the Party screen:
 *
 *   host      three bots join whatever room this unit opens
 *   join      a bot opens a room with two bots in it, and starts once this unit is in
 *   hostleft  the same, and the bot host is switched off at the start of round two
 *
 * The bots are `apps/party/party_bots.h`, the same ones `host/party_test.cpp` plays whole games
 * against, so the screen is driven by the real protocol and rules. It says nothing about the radio.
 */

#include <string.h>

#include "../../../party/party_bots.h"
#include "../../../party/party_radio.h"

namespace party_radio {

namespace {
party::SimRoom *room = nullptr;
party::SimRoom::Scene scene = party::SimRoom::Scene::Hosting;
uint32_t clock_ms = 0;
}  // namespace

void simScene(const char *name)
{
  scene = party::SimRoom::sceneNamed(name);
}

void setPractice(bool) {}

bool practicing()
{
	return true;
}

bool begin()
{
  delete room;
  room = new party::SimRoom();
  room->begin(scene, clock_ms);
  return true;
}

void end()
{
  delete room;
  room = nullptr;
}

bool send(const uint8_t *data, size_t len)
{
  if (room == nullptr) return false;
  room->send(data, len, clock_ms);
  return true;
}

bool receive(uint8_t *data, size_t capacity, size_t &len)
{
  party::Packet p;
  if (room == nullptr || !room->receive(p, clock_ms) || p.len > capacity) return false;
  memcpy(data, p.data, p.len);
  len = p.len;
  return true;
}

uint32_t selfId()
{
  return 0x5100AB01u;
}

void tick(uint32_t now)
{
  clock_ms = now;
  if (room != nullptr) room->tick(now);
}

const char *describe()
{
  return "simulated room";
}

}  // namespace party_radio
