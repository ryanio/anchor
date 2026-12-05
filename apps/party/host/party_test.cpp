// Party mode's protocol and rules, played on a desktop. Run by scripts/firmware-host.test.ts.
//
// Silent on success; the first failed check prints where and exits 1.

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "../party_bots.h"
#include "../party_game.h"
#include "../party_protocol.h"

using namespace party;

#define CHECK(cond)                                                                    \
	do {                                                                               \
		if (!(cond)) {                                                                 \
			fprintf(stderr, "%s:%d: check failed: %s\n", __FILE__, __LINE__, #cond); \
			exit(1);                                                                   \
		}                                                                              \
	} while (0)

namespace {

// ---------------------------------------------------------------------------- the wire format

Message roundTrip(const Message &in)
{
	uint8_t buf[MAX_PACKET];
	const size_t len = encode(in, buf, sizeof(buf));
	CHECK(len >= HEADER_LEN && len <= MAX_PACKET);
	Message out;
	CHECK(decode(buf, len, out) == Decoded::Ok);
	CHECK(out.type == in.type && out.room == in.room && out.seq == in.seq && out.from == in.from);
	return out;
}

Message fullState()
{
	Message m;
	m.type = Type::State;
	m.room = 0xBEEF;
	m.seq = 65535;
	m.from = 0xDEADBEEF;
	m.state.dataset = DATASET_ID;
	m.state.phase = Phase::Reveal;
	m.state.round = 7;
	m.state.rounds = 7;
	m.state.a = 3;
	m.state.b = 6;
	m.state.metric = 2;
	m.state.answer = 1;
	m.state.remainingMs = 4000;
	m.state.seatCount = MAX_SEATS;
	for (uint8_t i = 0; i < MAX_SEATS; i++) {
		m.state.seats[i].uid = 0x01020300u + i;
		m.state.seats[i].avatar = (uint8_t)(15 - i);
		m.state.seats[i].device = i % 2 ? Device::Amoled : Device::Cardputer;
		m.state.seats[i].score = (uint16_t)(1400 - i * 100);
		m.state.seats[i].flags = (uint8_t)(i == 0 ? SEAT_HOST | SEAT_CONNECTED : SEAT_CONNECTED | SEAT_ANSWERED);
		m.state.seats[i].gained = (uint16_t)(i * 10);
	}
	return m;
}

void testWireFormat()
{
	{
		const Message in = fullState();
		uint8_t buf[MAX_PACKET];
		const size_t len = encode(in, buf, sizeof(buf));
		CHECK(len == HEADER_LEN + STATE_FIXED_LEN + MAX_SEATS * SEAT_LEN);
		CHECK(len <= 250);  // ESP-NOW v1, which the Cardputer's IDF 4.4 speaks
		const Message out = roundTrip(in);
		CHECK(out.state.phase == Phase::Reveal && out.state.round == 7 && out.state.answer == 1);
		CHECK(out.state.remainingMs == 4000 && out.state.seatCount == MAX_SEATS);
		for (uint8_t i = 0; i < MAX_SEATS; i++) {
			CHECK(out.state.seats[i].uid == in.state.seats[i].uid);
			CHECK(out.state.seats[i].avatar == in.state.seats[i].avatar);
			CHECK(out.state.seats[i].device == in.state.seats[i].device);
			CHECK(out.state.seats[i].score == in.state.seats[i].score);
			CHECK(out.state.seats[i].flags == in.state.seats[i].flags);
			CHECK(out.state.seats[i].gained == in.state.seats[i].gained);
		}
		// Too small a buffer is refused, never truncated.
		CHECK(encode(in, buf, len - 1) == 0);
	}
	{
		Message m;
		m.type = Type::Join;
		m.join.avatar = 9;
		m.join.device = Device::Amoled;
		m.join.dataset = DATASET_ID;
		const Message out = roundTrip(m);
		CHECK(out.join.avatar == 9 && out.join.device == Device::Amoled && out.join.dataset == DATASET_ID);
	}
	{
		Message m;
		m.type = Type::Welcome;
		m.welcome.to = 77;
		m.welcome.status = WelcomeStatus::Rejoined;
		m.welcome.avatar = 3;
		m.welcome.score = 530;
		const Message out = roundTrip(m);
		CHECK(out.welcome.to == 77 && out.welcome.status == WelcomeStatus::Rejoined);
		CHECK(out.welcome.avatar == 3 && out.welcome.score == 530);
	}
	{
		Message m;
		m.type = Type::Answer;
		m.answer.round = 4;
		m.answer.choice = 1;
		m.answer.elapsedMs = 2345;
		const Message out = roundTrip(m);
		CHECK(out.answer.round == 4 && out.answer.choice == 1 && out.answer.elapsedMs == 2345);
	}
	{
		Message m;
		m.type = Type::Ack;
		m.ack.to = 5;
		m.ack.round = 2;
		m.ack.result = AckResult::Late;
		const Message out = roundTrip(m);
		CHECK(out.ack.to == 5 && out.ack.round == 2 && out.ack.result == AckResult::Late);
	}
	for (Type t : {Type::Leave, Type::Ping, Type::Close}) {
		Message m;
		m.type = t;
		roundTrip(m);
	}

	// What a radio can hand the decoder that is not a party frame.
	uint8_t buf[MAX_PACKET];
	Message m;
	m.type = Type::Answer;
	m.answer.choice = 0;
	m.answer.round = 1;
	const size_t len = encode(m, buf, sizeof(buf));
	Message out;
	CHECK(decode(buf, HEADER_LEN - 1, out) == Decoded::TooShort);
	CHECK(decode(nullptr, 20, out) == Decoded::TooShort);
	{
		uint8_t other[MAX_PACKET];
		memcpy(other, buf, len);
		other[0] = 'X';
		CHECK(decode(other, len, out) == Decoded::NotParty);
	}
	{
		// Another version is reported, with the version it carried, and never half-read.
		uint8_t other[MAX_PACKET];
		memcpy(other, buf, len);
		other[2] = VERSION + 1;
		uint8_t seen = 0;
		CHECK(decode(other, len, out, &seen) == Decoded::WrongVersion);
		CHECK(seen == VERSION + 1);
	}
	{
		uint8_t other[MAX_PACKET];
		memcpy(other, buf, len);
		other[3] = 99;
		CHECK(decode(other, len, out) == Decoded::UnknownType);
	}
	// Truncated, padded, or out-of-range bodies are malformed.
	CHECK(decode(buf, len - 1, out) == Decoded::Malformed);
	{
		uint8_t other[MAX_PACKET];
		memcpy(other, buf, len);
		other[len] = 0;
		CHECK(decode(other, len + 1, out) == Decoded::Malformed);
		other[HEADER_LEN + 1] = 2;  // a choice that is neither A nor B
		CHECK(decode(other, len, out) == Decoded::Malformed);
	}
	{
		Message s = fullState();
		uint8_t frame[MAX_PACKET];
		const size_t n = encode(s, frame, sizeof(frame));
		uint8_t bad[MAX_PACKET];
		memcpy(bad, frame, n);
		bad[HEADER_LEN + 10] = MAX_SEATS + 1;  // more seats than a room has
		CHECK(decode(bad, n, out) == Decoded::Malformed);
		memcpy(bad, frame, n);
		bad[HEADER_LEN + 1] = (uint8_t)Phase::COUNT;
		CHECK(decode(bad, n, out) == Decoded::Malformed);
		memcpy(bad, frame, n);
		bad[HEADER_LEN + STATE_FIXED_LEN + 8] = 0x80;  // a flag bit nobody defined
		CHECK(decode(bad, n, out) == Decoded::Malformed);
		s.state.seatCount = MAX_SEATS + 1;
		CHECK(encode(s, frame, sizeof(frame)) == 0);
	}

	CHECK(newer(2, 1) && !newer(1, 2) && !newer(5, 5));
	CHECK(newer(3, 65534));  // across the wrap
	CHECK(!newer(65534, 3));
}

// ---------------------------------------------------------------------------- the deck and points

void testDeck()
{
	uint16_t askableCount = 0;
	for (uint16_t i = 0; i < QUESTION_SPACE; i++) {
		const Question q = questionAt(i);
		if (!askable(q)) {
			continue;
		}
		askableCount++;
		char a[24];
		char b[24];
		formatReading(CARDS[q.a], q.metric, a, sizeof(a));
		formatReading(CARDS[q.b], q.metric, b, sizeof(b));
		CHECK(strcmp(a, b) != 0);  // never asked about two cards that print the same
		const uint8_t right = correctChoice(q);
		const double x = reading(CARDS[q.a], q.metric);
		const double y = reading(CARDS[q.b], q.metric);
		CHECK(right == (x > y ? 0 : 1));
	}
	// Enough for many games of seven without a repeat.
	CHECK(askableCount >= 3 * 7);
	char text[24];
	formatReading(CARDS[0], Metric::Volume, text, sizeof(text));
	CHECK(strcmp(text, "$811K") == 0);
	formatReading(CARDS[17], Metric::Change, text, sizeof(text));
	CHECK(strcmp(text, "+22.80%") == 0);
	formatReading(CARDS[4], Metric::Price, text, sizeof(text));
	CHECK(strcmp(text, "$0.7529") == 0);

	CHECK(pointsFor(0, 10000) == 200);
	CHECK(pointsFor(10000, 10000) == 100);
	CHECK(pointsFor(99999, 10000) == 100);
	CHECK(pointsFor(2500, 10000) == 170);  // 75 bonus, shown in tens
	CHECK(pointsFor(3000, 10000) == 170);
	CHECK(pointsFor(3001, 10000) == 160);
}

// ---------------------------------------------------------------------------- a room, stepped

struct Rig {
	Timing timing;
	Air air;
	Host host;
	uint8_t hostNode = 0;
	bool hostPresent = true;
	struct Seat {
		Player player;
		uint8_t node;
		bool present = true;
	};
	std::vector<Seat> seats;
	uint32_t now = 1000;

	explicit Rig(const Air::Settings &settings = Air::Settings()) : air(settings) {}

	void open(uint8_t players, uint8_t hostAvatar = 0)
	{
		hostNode = air.addNode();
		host.begin(0xAAAA0001u, hostAvatar, Device::Amoled, 0x1234, 42, now, timing);
		for (uint8_t i = 0; i < players; i++) {
			Seat s;
			s.node = air.addNode();
			s.player.begin(0x5EA70000u + i, (uint8_t)(i + 2), i % 2 ? Device::Amoled : Device::Cardputer,
			               now, timing);
			seats.push_back(s);
		}
	}

	void step(uint32_t ms = 10)
	{
		now += ms;
		Packet p;
		if (hostPresent) {
			while (air.receive(hostNode, now, p)) {
				host.receive(p.data, p.len, now);
			}
			host.tick(now);
			while (host.pop(p)) {
				air.send(hostNode, p, now);
			}
		}
		for (Seat &s : seats) {
			if (!s.present) {
				continue;
			}
			while (air.receive(s.node, now, p)) {
				s.player.receive(p.data, p.len, now);
			}
			s.player.tick(now);
			while (s.player.pop(p)) {
				air.send(s.node, p, now);
			}
		}
	}

	void run(uint32_t ms)
	{
		for (uint32_t t = 0; t < ms; t += 10) {
			step();
		}
	}

	template <typename Done>
	bool until(Done done, uint32_t limitMs)
	{
		for (uint32_t t = 0; t < limitMs; t += 10) {
			if (done()) {
				return true;
			}
			step();
		}
		return done();
	}

	void present(size_t i, bool on)
	{
		seats[i].present = on;
		air.setPresent(seats[i].node, on);
	}

	void hostOff()
	{
		hostPresent = false;
		air.setPresent(hostNode, false);
	}

	bool joinAll()
	{
		// Each player picks the room off its list once it has heard it, as a person would.
		const bool joined = until(
		    [&] {
			    bool all = true;
			    for (Seat &s : seats) {
				    if (s.player.stage() != Player::Stage::Browsing) {
					    continue;
				    }
				    RoomInfo rooms[Player::MAX_ROOMS];
				    if (s.player.rooms(rooms, now) == 0 || !s.player.join(rooms[0].room, now)) {
					    all = false;
				    }
			    }
			    return all;
		    },
		    3000);
		if (!joined) {
			return false;
		}
		return until(
		    [&] {
			    for (Seat &s : seats) {
				    if (s.player.stage() != Player::Stage::Playing) {
					    return false;
				    }
			    }
			    return true;
		    },
		    3000);
	}

	bool phaseIs(Phase p) { return host.phase() == p; }
};

const SeatView *seatOf(const RoomView &v, uint32_t uid)
{
	for (uint8_t i = 0; i < v.seatCount; i++) {
		if (v.seats[i].uid == uid) {
			return &v.seats[i];
		}
	}
	return nullptr;
}

void testJoinStartAndScore()
{
	Rig rig;
	rig.open(3);
	CHECK(rig.joinAll());
	RoomView hv = rig.host.view(rig.now);
	CHECK(hv.seatCount == 4 && hv.connectedCount == 4 && hv.phase == Phase::Lobby);
	// Every seat got a distinct name, whatever was asked for.
	for (uint8_t i = 0; i < hv.seatCount; i++) {
		for (uint8_t j = i + 1; j < hv.seatCount; j++) {
			CHECK(hv.seats[i].avatar != hv.seats[j].avatar);
		}
	}
	// A player's screen shows the same room.
	RoomView pv = rig.seats[0].player.view(rig.now);
	CHECK(pv.inRoom && !pv.hosting && pv.seatCount == 4 && pv.me >= 0);
	CHECK(pv.seats[pv.me].uid == 0x5EA70000u);

	CHECK(rig.host.start(rig.now));
	CHECK(!rig.host.start(rig.now));  // once
	CHECK(rig.until([&] { return rig.phaseIs(Phase::Question); }, 4000));
	CHECK(rig.until(
	    [&] {
		    for (Rig::Seat &s : rig.seats) {
			    if (s.player.view(rig.now).phase != Phase::Question) {
				    return false;
			    }
		    }
		    return true;
	    },
	    500));
	pv = rig.seats[0].player.view(rig.now);
	CHECK(pv.round == 1 && pv.rounds == 7 && pv.answer == NO_CHOICE && pv.remainingMs > 9000);
	CHECK(askable(pv.question));

	// Player 0 right and fast, player 1 wrong, player 2 never answers, the host right and slow.
	const uint8_t right = correctChoice(pv.question);
	CHECK(rig.seats[0].player.answer(right, rig.now));
	CHECK(!rig.seats[0].player.answer(1 - right, rig.now));  // one pick per round
	CHECK(rig.seats[1].player.answer((uint8_t)(1 - right), rig.now));
	rig.run(6000);
	CHECK(rig.host.answer(right, rig.now));
	CHECK(rig.until([&] { return rig.phaseIs(Phase::Reveal); }, 5000));
	CHECK(rig.until([&] { return rig.seats[0].player.view(rig.now).phase == Phase::Reveal; }, 500));
	hv = rig.host.view(rig.now);
	pv = rig.seats[0].player.view(rig.now);
	CHECK(pv.answer == right && pv.myChoice == right);
	const SeatView *fast = seatOf(pv, 0x5EA70000u);
	const SeatView *wrong = seatOf(pv, 0x5EA70001u);
	const SeatView *silent = seatOf(pv, 0x5EA70002u);
	const SeatView *host = hostSeat(pv);
	CHECK(fast && wrong && silent && host);
	CHECK(fast->correct && fast->gained >= 190 && fast->score == fast->gained);
	CHECK(!wrong->correct && wrong->answered && wrong->gained == 0 && wrong->score == 0);
	CHECK(!silent->answered && silent->score == 0);
	CHECK(host->correct && host->gained >= 100 && host->gained <= 140);
	// The player's copy of the scores is the host's.
	for (uint8_t i = 0; i < hv.seatCount; i++) {
		const SeatView *mirror = seatOf(pv, hv.seats[i].uid);
		CHECK(mirror && mirror->score == hv.seats[i].score);
	}

	// Play to the end without answering: seven rounds, then the final scoreboard.
	CHECK(rig.until([&] { return rig.phaseIs(Phase::Final); }, 7 * 15000));
	CHECK(rig.host.round() == 7);
	CHECK(rig.until([&] { return rig.seats[1].player.view(rig.now).phase == Phase::Final; }, 500));

	// Play again: scores reset, rounds count from one, and an old pick does not carry over.
	CHECK(rig.host.start(rig.now));
	CHECK(rig.until([&] { return rig.seats[0].player.view(rig.now).phase == Phase::Question; }, 5000));
	pv = rig.seats[0].player.view(rig.now);
	CHECK(pv.round == 1 && pv.myChoice == NO_CHOICE);
	for (uint8_t i = 0; i < pv.seatCount; i++) {
		CHECK(pv.seats[i].score == 0);
	}
	CHECK(rig.seats[0].player.answer(0, rig.now));
}

void testDuplicatesLateAndReordered()
{
	Rig rig;
	rig.open(1);
	CHECK(rig.joinAll());
	CHECK(rig.host.start(rig.now));
	CHECK(rig.until([&] { return rig.seats[0].player.view(rig.now).phase == Phase::Question; }, 5000));
	const RoomView pv = rig.seats[0].player.view(rig.now);
	const uint8_t right = correctChoice(pv.question);

	// Feed the host one Answer frame three times, as a radio that duplicates might.
	Message m;
	m.type = Type::Answer;
	m.room = rig.host.room();
	m.seq = 900;
	m.from = 0x5EA70000u;
	m.answer.round = 1;
	m.answer.choice = right;
	m.answer.elapsedMs = 1000;
	uint8_t frame[MAX_PACKET];
	const size_t len = encode(m, frame, sizeof(frame));
	Packet drained;
	while (rig.host.pop(drained)) {
	}
	for (int i = 0; i < 3; i++) {
		rig.host.receive(frame, len, rig.now);
	}
	int accepted = 0;
	int duplicate = 0;
	Message out;
	while (rig.host.pop(drained)) {
		if (decode(drained.data, drained.len, out) == Decoded::Ok && out.type == Type::Ack) {
			accepted += out.ack.result == AckResult::Accepted;
			duplicate += out.ack.result == AckResult::Duplicate;
		}
	}
	CHECK(accepted == 1 && duplicate == 2);
	// A changed mind in a later frame is not taken either.
	m.answer.choice = (uint8_t)(1 - right);
	m.seq = 901;
	encode(m, frame, sizeof(frame));
	rig.host.receive(frame, len, rig.now);
	CHECK(rig.until([&] { return rig.phaseIs(Phase::Reveal); }, 12000));
	RoomView hv = rig.host.view(rig.now);
	const SeatView *s = seatOf(hv, 0x5EA70000u);
	CHECK(s && s->correct && s->score == pointsFor(1000, rig.timing.questionMs));
	const uint16_t afterRoundOne = s->score;

	// An Answer for a round that has closed is acknowledged as late and scores nothing.
	m.seq = 902;
	m.answer.choice = right;
	encode(m, frame, sizeof(frame));
	while (rig.host.pop(drained)) {
	}
	rig.host.receive(frame, len, rig.now);
	bool late = false;
	while (rig.host.pop(drained)) {
		if (decode(drained.data, drained.len, out) == Decoded::Ok && out.type == Type::Ack) {
			late = out.ack.result == AckResult::Duplicate || out.ack.result == AckResult::Late;
		}
	}
	CHECK(late);
	CHECK(rig.until([&] { return rig.phaseIs(Phase::Question) && rig.host.round() == 2; }, 6000));
	m.seq = 903;
	m.answer.round = 1;
	encode(m, frame, sizeof(frame));
	while (rig.host.pop(drained)) {
	}
	rig.host.receive(frame, len, rig.now);
	late = false;
	while (rig.host.pop(drained)) {
		if (decode(drained.data, drained.len, out) == Decoded::Ok && out.type == Type::Ack) {
			late = out.ack.result == AckResult::Late && out.ack.round == 1;
		}
	}
	CHECK(late);
	hv = rig.host.view(rig.now);
	CHECK(seatOf(hv, 0x5EA70000u)->score == afterRoundOne);
	CHECK(!seatOf(hv, 0x5EA70000u)->answered);  // the round-one frame did not answer round two

	// An older State arriving after a newer one is ignored by the player.
	Player &p = rig.seats[0].player;
	CHECK(rig.until([&] { return p.view(rig.now).round == 2; }, 500));
	const RoomView before = p.view(rig.now);
	CHECK(before.phase == Phase::Question && before.round == 2);
	Message stale;
	stale.type = Type::State;
	stale.room = rig.host.room();
	stale.from = 0xAAAA0001u;
	stale.seq = 1;  // long overtaken
	stale.state.dataset = DATASET_ID;
	stale.state.phase = Phase::Lobby;
	stale.state.seatCount = 0;
	const size_t staleLen = encode(stale, frame, sizeof(frame));
	p.receive(frame, staleLen, rig.now);
	const RoomView after = p.view(rig.now);
	CHECK(after.phase == Phase::Question && after.round == 2 && after.seatCount == before.seatCount);
}

void testLeaveAndRejoin()
{
	Rig rig;
	rig.open(2);
	CHECK(rig.joinAll());
	CHECK(rig.host.start(rig.now));
	CHECK(rig.until([&] { return rig.seats[0].player.view(rig.now).phase == Phase::Question; }, 5000));
	const uint8_t right = correctChoice(rig.seats[0].player.view(rig.now).question);
	CHECK(rig.seats[0].player.answer(right, rig.now));
	CHECK(rig.until([&] { return rig.phaseIs(Phase::Reveal); }, 12000));
	const uint16_t earned = seatOf(rig.host.view(rig.now), 0x5EA70000u)->score;
	CHECK(earned >= 100);

	// Walks out of range mid-game without a word: the host marks them away after its timeout, and the
	// game goes on without waiting for them.
	rig.present(0, false);
	rig.run(rig.timing.playerTimeoutMs + 500);
	RoomView hv = rig.host.view(rig.now);
	CHECK(!seatOf(hv, 0x5EA70000u)->connected);
	CHECK(seatOf(hv, 0x5EA70000u)->score == earned);
	CHECK(hv.connectedCount == 2);
	// Their own unit, meanwhile, says the host is gone.
	rig.seats[0].player.tick(rig.now);
	CHECK(rig.seats[0].player.stage() == Player::Stage::HostLost);
	CHECK(!rig.seats[0].player.hostClosed());

	// Back in range: the next State brings them back to their seat with their score.
	rig.present(0, true);
	CHECK(rig.until([&] { return rig.seats[0].player.stage() == Player::Stage::Playing; }, 3000));
	CHECK(rig.until([&] { return seatOf(rig.host.view(rig.now), 0x5EA70000u)->connected; }, 3000));
	hv = rig.host.view(rig.now);
	CHECK(seatOf(hv, 0x5EA70000u)->score == earned && hv.seatCount == 3);

	// Leaving on purpose: the host hears it at once, and the seat and score stay for a return.
	rig.seats[1].player.leave(rig.now);
	CHECK(rig.seats[1].player.stage() == Player::Stage::Browsing);
	rig.run(100);
	hv = rig.host.view(rig.now);
	CHECK(!seatOf(hv, 0x5EA70001u)->connected && hv.seatCount == 3);
	// And joining again, explicitly, from the room list.
	RoomInfo rooms[Player::MAX_ROOMS];
	rig.run(500);
	CHECK(rig.seats[1].player.rooms(rooms, rig.now) == 1);
	CHECK(rig.seats[1].player.join(rooms[0].room, rig.now));
	CHECK(rig.until([&] { return rig.seats[1].player.stage() == Player::Stage::Playing; }, 3000));
	hv = rig.host.view(rig.now);
	CHECK(seatOf(hv, 0x5EA70001u)->connected && hv.seatCount == 3);

	// In the lobby a leave frees the seat: there is no score to keep yet.
	Rig lobby;
	lobby.open(2);
	CHECK(lobby.joinAll());
	lobby.seats[0].player.leave(lobby.now);
	lobby.run(100);
	CHECK(lobby.host.view(lobby.now).seatCount == 2);
}

void testHostDisappears()
{
	{
		Rig rig;
		rig.open(2);
		CHECK(rig.joinAll());
		CHECK(rig.host.start(rig.now));
		CHECK(rig.until([&] { return rig.seats[0].player.view(rig.now).phase == Phase::Question; }, 5000));
		rig.hostOff();
		CHECK(rig.until([&] { return rig.seats[0].player.stage() == Player::Stage::HostLost; },
		                rig.timing.hostTimeoutMs + 500));
		CHECK(!rig.seats[0].player.hostClosed());
		// The last State is still there to draw the scores from, and nothing can be answered into it.
		const RoomView v = rig.seats[0].player.view(rig.now);
		CHECK(!v.inRoom && v.seatCount == 3);
		CHECK(!rig.seats[0].player.answer(0, rig.now));
		// Back to the menu.
		rig.seats[0].player.leave(rig.now);
		CHECK(rig.seats[0].player.stage() == Player::Stage::Browsing);
		RoomInfo rooms[Player::MAX_ROOMS];
		rig.run(rig.timing.roomStaleMs + 100);
		CHECK(rig.seats[0].player.rooms(rooms, rig.now) == 0);  // the dead room drops off the list
	}
	{
		// A host that closes the room says so, and players know it was on purpose.
		Rig rig;
		rig.open(1);
		CHECK(rig.joinAll());
		rig.host.close();
		rig.run(100);
		CHECK(rig.seats[0].player.stage() == Player::Stage::HostLost);
		CHECK(rig.seats[0].player.hostClosed());
	}
}

void testFullRoomAndOtherDecks()
{
	Rig rig;
	rig.open(MAX_SEATS);  // the host plus eight wanting seven seats
	rig.run(500);
	for (Rig::Seat &s : rig.seats) {
		RoomInfo rooms[Player::MAX_ROOMS];
		CHECK(s.player.rooms(rooms, rig.now) == 1);
		CHECK(s.player.join(rooms[0].room, rig.now));
	}
	rig.run(2000);
	int playing = 0;
	int refused = 0;
	for (Rig::Seat &s : rig.seats) {
		playing += s.player.stage() == Player::Stage::Playing;
		if (s.player.stage() == Player::Stage::Refused) {
			refused++;
			CHECK(s.player.refusal() == WelcomeStatus::Full);
		}
	}
	CHECK(playing == MAX_SEATS - 1 && refused == 1);

	// A Join from a unit with another deck is refused, rather than seated to see different cards.
	Host host;
	host.begin(1, 0, Device::Amoled, 7, 1, 0);
	Message join;
	join.type = Type::Join;
	join.room = 7;
	join.from = 2;
	join.join.dataset = DATASET_ID + 1;
	uint8_t frame[MAX_PACKET];
	host.receive(frame, encode(join, frame, sizeof(frame)), 0);
	Packet p;
	bool refusedDeck = false;
	Message out;
	while (host.pop(p)) {
		if (decode(p.data, p.len, out) == Decoded::Ok && out.type == Type::Welcome) {
			refusedDeck = out.welcome.status == WelcomeStatus::WrongDataset && out.welcome.to == 2;
		}
	}
	CHECK(refusedDeck && host.view(0).seatCount == 1);

	// A player hearing another version counts it and does not list the room.
	Player player;
	player.begin(3, 0, Device::Cardputer, 0);
	Message st;
	st.type = Type::State;
	st.room = 9;
	st.from = 4;
	st.seq = 1;
	st.state.dataset = DATASET_ID;
	size_t n = encode(st, frame, sizeof(frame));
	frame[2] = VERSION + 1;
	player.receive(frame, n, 10);
	RoomInfo rooms[Player::MAX_ROOMS];
	CHECK(player.otherVersions() == 1 && player.lastOtherVersion() == VERSION + 1);
	CHECK(player.rooms(rooms, 10) == 0);
	// And a room with another deck is listed but cannot be joined.
	st.state.dataset = DATASET_ID + 1;
	n = encode(st, frame, sizeof(frame));
	player.receive(frame, n, 20);
	CHECK(player.rooms(rooms, 20) == 1 && !rooms[0].sameDeck);
	CHECK(!player.join(9, 20));
}

void testTies()
{
	RoomView v;
	v.seatCount = 4;
	const uint16_t scores[4] = {300, 540, 540, 0};
	for (uint8_t i = 0; i < 4; i++) {
		v.seats[i].score = scores[i];
		v.seats[i].avatar = i;
	}
	uint8_t order[MAX_SEATS];
	CHECK(standings(v, order) == 4);
	CHECK(order[0] == 1 && order[1] == 2 && order[2] == 0 && order[3] == 3);  // ties keep seat order
	CHECK(rankOf(v, 1) == 1 && rankOf(v, 2) == 1 && rankOf(v, 0) == 3 && rankOf(v, 3) == 4);
	uint8_t top[MAX_SEATS];
	CHECK(winners(v, top) == 2 && top[0] == 1 && top[1] == 2);
	// Nobody scored: no winner, rather than everyone.
	for (uint8_t i = 0; i < 4; i++) {
		v.seats[i].score = 0;
	}
	CHECK(winners(v, top) == 0);
	CHECK(rankOf(v, 3) == 1);

	// A tie played for real: two players who always pick the same, at the same moment, on a radio
	// that delivers to both at once.
	Air::Settings even;
	even.minDelayMs = even.maxDelayMs = 5;
	Rig rig(even);
	rig.open(2);
	CHECK(rig.joinAll());
	CHECK(rig.host.start(rig.now));
	for (uint8_t r = 1; r <= rig.timing.rounds; r++) {
		CHECK(rig.until([&] { return rig.seats[0].player.view(rig.now).phase == Phase::Question &&
		                              rig.seats[1].player.view(rig.now).phase == Phase::Question &&
		                              rig.seats[0].player.view(rig.now).round == r &&
		                              rig.seats[1].player.view(rig.now).round == r; },
		                15000));
		const uint8_t right = correctChoice(rig.seats[0].player.view(rig.now).question);
		CHECK(rig.seats[0].player.answer(right, rig.now));
		CHECK(rig.seats[1].player.answer(right, rig.now));
	}
	CHECK(rig.until([&] { return rig.seats[0].player.view(rig.now).phase == Phase::Final; }, 20000));
	const RoomView end = rig.seats[0].player.view(rig.now);
	CHECK(winners(end, top) == 2);
	CHECK(end.seats[top[0]].score == end.seats[top[1]].score && end.seats[top[0]].score >= 7 * 100);
	CHECK(rankOf(end, top[0]) == 1 && rankOf(end, top[1]) == 1);
}

// ---------------------------------------------------------------------------- a lossy party

// One host and five players over a radio that loses one frame in five, duplicates one in ten and
// reorders freely. One player drops out for nine seconds mid-game. Everybody must still finish
// with the host's scoreboard, and nobody's score may move except by a reveal.
void testLossyParty(uint32_t seed)
{
	Air::Settings air;
	air.seed = seed;
	air.lossPercent = 20;
	air.duplicatePercent = 10;
	air.minDelayMs = 1;
	air.maxDelayMs = 60;
	Rig rig(air);
	rig.open(5);
	CHECK(rig.joinAll());
	CHECK(rig.host.start(rig.now));
	Dice dice;
	dice.seed(seed);
	uint8_t lastRound = 0;
	uint32_t awayUntil = 0;
	uint16_t scoreWhenLeft = 0;
	bool rejoined = false;
	while (rig.host.phase() != Phase::Final) {
		CHECK(rig.now < 400000);
		rig.step();
		if (rig.host.phase() == Phase::Question && rig.host.round() != lastRound) {
			lastRound = rig.host.round();
			if (lastRound == 3) {
				scoreWhenLeft = seatOf(rig.host.view(rig.now), 0x5EA70004u)->score;
				rig.present(4, false);
				awayUntil = rig.now + 9000;
			}
		}
		if (awayUntil != 0 && !rig.seats[4].present && reached(rig.now, awayUntil)) {
			// Gone long enough to be marked away, and the game did not wait.
			CHECK(!seatOf(rig.host.view(rig.now), 0x5EA70004u)->connected);
			CHECK(seatOf(rig.host.view(rig.now), 0x5EA70004u)->score == scoreWhenLeft);
			rig.present(4, true);
			rejoined = true;
		}
		for (size_t i = 0; i < rig.seats.size(); i++) {
			if (!rig.seats[i].present) {
				continue;
			}
			Player &p = rig.seats[i].player;
			const RoomView v = p.view(rig.now);
			if (v.inRoom && v.phase == Phase::Question && v.myChoice == NO_CHOICE && dice.below(150) == 0) {
				p.answer(dice.below(2) == 0 ? correctChoice(v.question) : (uint8_t)dice.below(2), rig.now);
			}
		}
	}
	CHECK(rejoined);
	CHECK(rig.host.round() == rig.timing.rounds);
	const RoomView hv = rig.host.view(rig.now);
	CHECK(seatOf(hv, 0x5EA70004u)->connected);
	CHECK(rig.until(
	    [&] {
		    for (Rig::Seat &s : rig.seats) {
			    const RoomView v = s.player.view(rig.now);
			    if (s.player.stage() != Player::Stage::Playing || v.phase != Phase::Final) {
				    return false;
			    }
			    for (uint8_t i = 0; i < hv.seatCount; i++) {
				    const SeatView *mirror = seatOf(v, hv.seats[i].uid);
				    if (mirror == nullptr || mirror->score != hv.seats[i].score) {
					    return false;
				    }
			    }
		    }
		    return true;
	    },
	    5000));
	// The air really was hostile, or this proved nothing.
	CHECK(rig.air.lost() > 100 && rig.air.duplicated() > 20);
	uint16_t total = 0;
	for (uint8_t i = 0; i < hv.seatCount; i++) {
		CHECK(hv.seats[i].score % 10 == 0);
		CHECK(hv.seats[i].score <= rig.timing.rounds * (BASE_POINTS + SPEED_POINTS));
		total = (uint16_t)(total + hv.seats[i].score);
	}
	CHECK(total > 0);
}

// The simulators' room of bots: a unit that hosts gets three players; one that joins gets a host.
void testSimRoom()
{
	{
		SimRoom room;
		room.begin(SimRoom::sceneNamed("host"), 0);
		Host unit;
		unit.begin(0x11, 2, Device::Cardputer, 0x77, 3, 0);
		uint32_t now = 0;
		bool started = false;
		while (unit.phase() != Phase::Final) {
			now += 20;
			CHECK(now < 200000);
			Packet p;
			while (room.receive(p, now)) {
				unit.receive(p.data, p.len, now);
			}
			if (!started && unit.view(now).connectedCount == 4) {
				started = unit.start(now);
			}
			unit.tick(now);
			while (unit.pop(p)) {
				room.send(p.data, p.len, now);
			}
			room.tick(now);
		}
		const RoomView v = unit.view(now);
		uint8_t answered = 0;
		for (uint8_t i = 0; i < v.seatCount; i++) {
			answered += v.seats[i].score > 0;
		}
		CHECK(v.seatCount == 4 && answered >= 2);
	}
	{
		SimRoom room;
		room.begin(SimRoom::sceneNamed("hostleft"), 0);
		Player unit;
		unit.begin(0x12, 3, Device::Amoled, 0);
		uint32_t now = 0;
		bool lost = false;
		bool reachedQuestion = false;
		while (now < 120000 && !lost) {
			now += 20;
			Packet p;
			while (room.receive(p, now)) {
				unit.receive(p.data, p.len, now);
			}
			if (unit.stage() == Player::Stage::Browsing) {
				RoomInfo rooms[Player::MAX_ROOMS];
				if (unit.rooms(rooms, now) > 0) {
					unit.join(rooms[0].room, now);
				}
			}
			reachedQuestion = reachedQuestion || unit.view(now).phase == Phase::Question;
			unit.tick(now);
			while (unit.pop(p)) {
				room.send(p.data, p.len, now);
			}
			room.tick(now);
			lost = unit.stage() == Player::Stage::HostLost;
		}
		CHECK(reachedQuestion && lost && !unit.hostClosed());
	}
}

}  // namespace

int main()
{
	testWireFormat();
	testDeck();
	testJoinStartAndScore();
	testDuplicatesLateAndReordered();
	testLeaveAndRejoin();
	testHostDisappears();
	testFullRoomAndOtherDecks();
	testTies();
	for (uint32_t seed = 1; seed <= 6; seed++) {
		testLossyParty(seed);
	}
	testSimRoom();
	return 0;
}
