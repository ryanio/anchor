#pragma once

#include <stdint.h>
#include <stdlib.h>
#include <string.h>

#include <vector>

#include "party_game.h"

// A room's worth of other units, for a desktop: an in-memory radio and computer players.
//
// Desktop only (it uses the standard library's vector), and shared by three callers so they cannot
// disagree about what a room looks like: `host/party_test.cpp` plays whole games over it with frames
// lost, duplicated and reordered; and both simulators put the unit on screen in a room full of bots,
// so `node scripts/device.ts sim` photographs a lobby, a question and a winner without any radio.
//
// What it cannot tell you is anything about the real radio: range, a crowded 2.4 GHz band, how
// ESP-NOW shares airtime with Wi-Fi on the same channel. Those are measured on units.
namespace party {

struct AirSettings {
	uint32_t seed = 1;
	uint8_t lossPercent = 0;
	uint8_t duplicatePercent = 0;
	uint32_t minDelayMs = 2;
	uint32_t maxDelayMs = 12;  // a spread wider than the send gap reorders frames
};

// Every frame sent is heard by every other node, after a delay, unless the air loses it.
class Air {
public:
	using Settings = AirSettings;

	explicit Air(const Settings &settings = Settings()) : settings_(settings) { dice_.seed(settings.seed); }

	uint8_t addNode()
	{
		nodes_.push_back(Node());
		return (uint8_t)(nodes_.size() - 1);
	}

	// A node that is switched off or out of range hears nothing and is heard by nobody.
	void setPresent(uint8_t node, bool present)
	{
		nodes_[node].present = present;
		if (!present) {
			nodes_[node].inbox.clear();
		}
	}

	void send(uint8_t from, const Packet &packet, uint32_t now)
	{
		if (!nodes_[from].present) {
			return;
		}
		sent_++;
		for (uint8_t to = 0; to < nodes_.size(); to++) {
			if (to == from || !nodes_[to].present) {
				continue;
			}
			if (dice_.below(100) < settings_.lossPercent) {
				lost_++;
				continue;
			}
			deliver(to, packet, now);
			if (dice_.below(100) < settings_.duplicatePercent) {
				duplicated_++;
				deliver(to, packet, now);
			}
		}
	}

	// The next frame due at `node` by `now`, earliest first.
	bool receive(uint8_t node, uint32_t now, Packet &out)
	{
		std::vector<InFlight> &inbox = nodes_[node].inbox;
		size_t best = inbox.size();
		for (size_t i = 0; i < inbox.size(); i++) {
			if (reached(now, inbox[i].at) && (best == inbox.size() || (int32_t)(inbox[i].at - inbox[best].at) < 0)) {
				best = i;
			}
		}
		if (best == inbox.size()) {
			return false;
		}
		out = inbox[best].packet;
		inbox.erase(inbox.begin() + (long)best);
		return true;
	}

	uint32_t sent() const { return sent_; }
	uint32_t lost() const { return lost_; }
	uint32_t duplicated() const { return duplicated_; }

private:
	struct InFlight {
		uint32_t at;
		Packet packet;
	};
	struct Node {
		bool present = true;
		std::vector<InFlight> inbox;
	};

	void deliver(uint8_t to, const Packet &packet, uint32_t now)
	{
		const uint32_t spread = settings_.maxDelayMs > settings_.minDelayMs ? settings_.maxDelayMs - settings_.minDelayMs : 0;
		nodes_[to].inbox.push_back({now + settings_.minDelayMs + dice_.below(spread + 1), packet});
	}

	Settings settings_;
	Dice dice_;
	std::vector<Node> nodes_;
	uint32_t sent_ = 0;
	uint32_t lost_ = 0;
	uint32_t duplicated_ = 0;
};

// A computer player: joins the first room it hears, and answers each question after a while, right
// about as often as `skillPercent` says.
struct BotPlayer {
	Player player;
	uint8_t node = 0;
	uint8_t skillPercent = 65;
	uint32_t joinAfter = 0;
	uint32_t answerAfter = 0;
	uint8_t answeredRound = 0;
	bool wantsRoom = true;
	Dice dice;

	void begin(Air &air, uint32_t uid, uint8_t avatar, Device device, uint32_t now, uint32_t seed,
	           const Timing &timing = Timing())
	{
		node = air.addNode();
		player.begin(uid, avatar, device, now, timing);
		dice.seed(seed);
		joinAfter = now + 400 + dice.below(900);
	}

	void tick(Air &air, uint32_t now)
	{
		Packet p;
		while (air.receive(node, now, p)) {
			player.receive(p.data, p.len, now);
		}
		if (wantsRoom && player.stage() == Player::Stage::Browsing && reached(now, joinAfter)) {
			RoomInfo rooms[Player::MAX_ROOMS];
			if (player.rooms(rooms, now) > 0) {
				player.join(rooms[0].room, now);
			}
		}
		const RoomView v = player.view(now);
		if (player.stage() == Player::Stage::Playing && v.phase == Phase::Question &&
		    answeredRound != v.round) {
			if (answerAfter == 0) {
				answerAfter = now + 1200 + dice.below(4500);
			} else if (reached(now, answerAfter)) {
				const uint8_t right = correctChoice(v.question);
				const uint8_t pick = dice.below(100) < skillPercent ? right : (uint8_t)(1 - right);
				player.answer(pick, now);
				answeredRound = v.round;
				answerAfter = 0;
			}
		}
		player.tick(now);
		while (player.pop(p)) {
			air.send(node, p, now);
		}
	}
};

// A computer host: opens a room, and starts the game once enough players are in.
struct BotHost {
	Host host;
	uint8_t node = 0;
	uint8_t startWith = 3;
	uint32_t startAfter = 0;
	bool started = false;
	uint8_t skillPercent = 60;
	uint32_t answerAfter = 0;
	uint8_t answeredRound = 0;
	Dice dice;

	void begin(Air &air, uint32_t uid, uint8_t avatar, uint16_t room, uint32_t now, uint32_t seed,
	           const Timing &timing = Timing())
	{
		node = air.addNode();
		host.begin(uid, avatar, Device::Amoled, room, seed, now, timing);
		dice.seed(seed * 7 + 1);
	}

	void tick(Air &air, uint32_t now)
	{
		Packet p;
		while (air.receive(node, now, p)) {
			host.receive(p.data, p.len, now);
		}
		const RoomView v = host.view(now);
		if (!started && v.connectedCount >= startWith) {
			if (startAfter == 0) {
				startAfter = now + 2500;
			} else if (reached(now, startAfter)) {
				started = host.start(now);
			}
		}
		if (v.phase == Phase::Question && answeredRound != v.round) {
			if (answerAfter == 0) {
				answerAfter = now + 1500 + dice.below(4000);
			} else if (reached(now, answerAfter)) {
				const uint8_t right = correctChoice(v.question);
				host.answer(dice.below(100) < skillPercent ? right : (uint8_t)(1 - right), now);
				answeredRound = v.round;
				answerAfter = 0;
			}
		}
		host.tick(now);
		while (host.pop(p)) {
			air.send(node, p, now);
		}
	}
};

// What the simulators put around the unit. The unit is node 0 of the air; the rest are bots.
//
//   Hosting  three bots join whatever room the unit opens
//   Joining  a bot opens a room with two bots in it, and starts once the unit has joined
//   HostLeft the same, and the bot host is switched off after the second reveal
//   Quick    the same as Joining, with a two-round game on short clocks, so a simulator that runs in
//            real time reaches the final scores in seconds
class SimRoom {
public:
	enum class Scene : uint8_t { Hosting, Joining, HostLeft, Quick };

	static Scene sceneNamed(const char *name)
	{
		if (name != nullptr && strcmp(name, "join") == 0) {
			return Scene::Joining;
		}
		if (name != nullptr && strcmp(name, "hostleft") == 0) {
			return Scene::HostLeft;
		}
		if (name != nullptr && strcmp(name, "quick") == 0) {
			return Scene::Quick;
		}
		return Scene::Hosting;
	}

	void begin(Scene scene, uint32_t now)
	{
		scene_ = scene;
		unit_ = air_.addNode();
		const uint8_t avatars[] = {0, 4, 10, 6};
		if (scene != Scene::Hosting) {
			Timing timing;
			if (scene == Scene::Quick) {
				timing.countdownMs = 1500;
				timing.questionMs = 5000;
				timing.revealMs = 2500;
				timing.rounds = 2;
			}
			hostBot_.begin(air_, 0xB0700001u, 1, 0x4B21, now, 11, timing);
			hostBot_.startWith = 4;
			haveHost_ = true;
		}
		const uint8_t bots = scene == Scene::Hosting ? 3 : 2;
		for (uint8_t i = 0; i < bots; i++) {
			bots_.push_back(BotPlayer());
			bots_.back().begin(air_, 0xB0700010u + i, avatars[i], i % 2 == 0 ? Device::Cardputer : Device::Amoled,
			                   now, 100 + i);
		}
	}

	void send(const uint8_t *data, size_t len, uint32_t now)
	{
		Packet p;
		if (len == 0 || len > sizeof(p.data)) {
			return;
		}
		memcpy(p.data, data, len);
		p.len = len;
		air_.send(unit_, p, now);
	}

	bool receive(Packet &out, uint32_t now) { return air_.receive(unit_, now, out); }

	void tick(uint32_t now)
	{
		if (haveHost_) {
			if (scene_ == Scene::HostLeft && hostBot_.host.round() >= 2 &&
			    hostBot_.host.phase() == Phase::Question) {
				air_.setPresent(hostBot_.node, false);  // switched off mid-game, without a goodbye
				haveHost_ = false;
			} else {
				hostBot_.tick(air_, now);
			}
		}
		for (BotPlayer &b : bots_) {
			b.tick(air_, now);
		}
	}

private:
	Scene scene_ = Scene::Hosting;
	Air air_;
	uint8_t unit_ = 0;
	BotHost hostBot_;
	bool haveHost_ = false;
	std::vector<BotPlayer> bots_;
};

}  // namespace party
