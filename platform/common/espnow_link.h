#pragma once

// ESP-NOW as a broadcast datagram link on one fixed channel, for either board.
//
// Both units are ESP32-S3s on the Arduino core, so one header serves both: the Cardputer builds it
// against core 2.0.17 (ESP-IDF 4.4) through PlatformIO, the pulse display against core 3.3 (ESP-IDF
// 5.5) through arduino-cli, and the two differ only in the receive callback's signature. ESP-NOW is
// part of the core, so this adds no library.
//
// What it is: every frame goes to the broadcast address, nothing is encrypted, and nothing is
// acknowledged at this layer. Broadcast frames get no MAC-level retry either, so a protocol on top
// must acknowledge and retry for itself, and must treat every frame as untrusted bytes from anyone in
// range. What it is not: anything that knows what the bytes mean.
//
// Channel. ESP-NOW sends on whatever channel the radio is tuned to, and a station associated with an
// access point is tuned to that AP's channel. Peers on different networks would never hear each
// other, so `begin()` drops the association and tunes to the channel it is given; the caller must
// stop whatever would rejoin a network (flint's `net::hold`, the pulse firmware's Wi-Fi tick) for as
// long as the link is up. `end()` gives the radio back untuned; the caller's own network code rejoins.
//
// Frames are capped at 250 bytes, ESP-NOW v1's limit. ESP-IDF 5.4 added v2 frames up to 1470 bytes,
// but a v1 device (the Cardputer's IDF 4.4) drops a longer frame, so a mixed room stays at 250.
//
// The receive callback runs on the Wi-Fi task. It copies into `radio_ring` and returns; nothing else.

#include <WiFi.h>
#include <esp_idf_version.h>
#include <esp_now.h>
#include <esp_wifi.h>
#include <string.h>

#include "radio_ring.h"

namespace espnow_link {

constexpr size_t MAX_FRAME = 250;
constexpr size_t INBOX = 16;

using Frame = radio_ring::Frame<MAX_FRAME>;

struct Link {
	radio_ring::Ring<INBOX, MAX_FRAME> inbox;
	bool up = false;
	uint8_t channel = 0;
	wifi_ps_type_t savedPowerSave = WIFI_PS_MIN_MODEM;
	bool savedAutoReconnect = false;
	uint32_t sent = 0;
	uint32_t sendErrors = 0;
	esp_err_t lastError = ESP_OK;
};

inline Link &link()
{
	static Link instance;
	return instance;
}

#if ESP_IDF_VERSION_MAJOR >= 5
inline void onReceive(const esp_now_recv_info_t *info, const uint8_t *data, int len)
{
	link().inbox.push(info != nullptr ? info->src_addr : nullptr, data, len > 0 ? (size_t)len : 0);
}
#else
inline void onReceive(const uint8_t *mac, const uint8_t *data, int len)
{
	link().inbox.push(mac, data, len > 0 ? (size_t)len : 0);
}
#endif

inline const uint8_t *broadcastAddress()
{
	static const uint8_t address[6] = {0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF};
	return address;
}

// Bring the link up on `channel` (1 to 13). Drops any Wi-Fi association first. False, with
// `link().lastError` set, if the driver refused a step; the radio is then left as it was found as
// far as that is possible.
inline bool begin(uint8_t channel)
{
	Link &l = link();
	if (l.up) {
		return l.channel == channel;
	}
	WiFi.mode(WIFI_STA);
	// The core's own reconnect would retune the radio to an AP's channel behind the link's back.
	l.savedAutoReconnect = WiFi.getAutoReconnect();
	WiFi.setAutoReconnect(false);
	WiFi.disconnect();
	// Modem sleep lets the radio doze between beacons of an AP it is not associated with, which on a
	// link with no AP means missing frames. Put back on `end()`.
	esp_wifi_get_ps(&l.savedPowerSave);
	esp_wifi_set_ps(WIFI_PS_NONE);
	// The channel can only be set while the station is idle; promiscuous mode is the documented way
	// to make the driver accept it before any association exists.
	esp_wifi_set_promiscuous(true);
	l.lastError = esp_wifi_set_channel(channel, WIFI_SECOND_CHAN_NONE);
	esp_wifi_set_promiscuous(false);
	if (l.lastError != ESP_OK) {
		esp_wifi_set_ps(l.savedPowerSave);
		WiFi.setAutoReconnect(l.savedAutoReconnect);
		return false;
	}
	l.lastError = esp_now_init();
	if (l.lastError != ESP_OK) {
		esp_wifi_set_ps(l.savedPowerSave);
		WiFi.setAutoReconnect(l.savedAutoReconnect);
		return false;
	}
	esp_now_register_recv_cb(onReceive);
	esp_now_peer_info_t peer;
	memset(&peer, 0, sizeof(peer));
	memcpy(peer.peer_addr, broadcastAddress(), 6);
	peer.channel = channel;
	peer.ifidx = WIFI_IF_STA;
	peer.encrypt = false;
	l.lastError = esp_now_add_peer(&peer);
	if (l.lastError != ESP_OK && l.lastError != ESP_ERR_ESPNOW_EXIST) {
		esp_now_unregister_recv_cb();
		esp_now_deinit();
		esp_wifi_set_ps(l.savedPowerSave);
		WiFi.setAutoReconnect(l.savedAutoReconnect);
		return false;
	}
	l.inbox.clear();
	l.channel = channel;
	l.up = true;
	return true;
}

inline void end()
{
	Link &l = link();
	if (!l.up) {
		return;
	}
	esp_now_unregister_recv_cb();
	esp_now_deinit();
	esp_wifi_set_ps(l.savedPowerSave);
	WiFi.setAutoReconnect(l.savedAutoReconnect);
	l.inbox.clear();
	l.up = false;
}

// Queue one frame for every peer in range. Never blocks on delivery; there is none to wait for.
inline bool broadcast(const uint8_t *data, size_t len)
{
	Link &l = link();
	if (!l.up || data == nullptr || len == 0 || len > MAX_FRAME) {
		return false;
	}
	l.lastError = esp_now_send(broadcastAddress(), data, len);
	if (l.lastError == ESP_OK) {
		l.sent++;
		return true;
	}
	l.sendErrors++;
	return false;
}

// One received frame, oldest first. False when none is waiting.
inline bool receive(Frame &out)
{
	return link().up && link().inbox.pop(out);
}

// A stable identity for this unit: the low four bytes of its station MAC. A unit keeps it across
// reboots, which is what lets a player who walks off and comes back keep their place.
inline uint32_t selfId()
{
	uint8_t mac[6] = {0, 0, 0, 0, 0, 0};
	esp_wifi_get_mac(WIFI_IF_STA, mac);
	return ((uint32_t)mac[2] << 24) | ((uint32_t)mac[3] << 16) | ((uint32_t)mac[4] << 8) | mac[5];
}

}  // namespace espnow_link
