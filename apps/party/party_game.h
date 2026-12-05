#pragma once

#include <stddef.h>
#include <stdint.h>
#include <string.h>

#include "party_dataset.h"
#include "party_protocol.h"

// Party mode's rules: a host's room and a player's view of it, as two state machines with no radio,
// no screen and no clock of their own.
//
// The game is Higher or Lower for a table of people. Every round shows two tokens from the dated
// deck and one question ("More 24h volume?"); everyone picks A or B within ten seconds; the reveal
// shows both readings, who was right and how many points it was worth. A right answer is 100 points
// plus up to 100 more for speed. Seven rounds, then a winner (or a tie, said as one).
//
// Both machines take the time as an argument and hand their outgoing frames to a small outbox the
// caller drains into whatever radio it has, so `host/party_test.cpp` drives them with a made-up clock
// and an in-memory radio that loses, duplicates and reorders frames. The device views call the same
// four functions every loop pass: `receive` for each frame that arrived, `tick`, then drain `pop`,
// then draw `view()`.
//
// Delivery, since the radio promises none:
//   - The host broadcasts the room's whole State on every change and every STATE_EVERY_MS, so a lost
//     State is repaired by the next one and a duplicate or late one is dropped by sequence number.
//   - Join is resent until a Welcome (or a State listing this player) arrives; Answer is resent
//     until an Ack (or a State marking it answered). The host treats both as idempotent: a second
//     Join from a seated player is a rejoin, a second Answer for a round is acknowledged again and
//     changes nothing.
//   - A player the host has not heard from in PLAYER_TIMEOUT_MS is marked away and keeps their seat
//     and score. When they come back their next frame finds their seat by unit id and they carry on.
//   - A host the player has not heard from in HOST_TIMEOUT_MS is reported as gone; the view says so
//     and offers the way back. A State from the same room resumes play.
namespace party {

struct Timing {
	uint32_t countdownMs = 3000;
	uint32_t questionMs = 10000;
	uint32_t revealMs = 4000;
	uint8_t rounds = 7;
	uint32_t stateEveryMs = 350;
	uint32_t playerTimeoutMs = 6000;
	uint32_t hostTimeoutMs = 4500;
	uint32_t pingEveryMs = 1000;
	uint32_t retryEveryMs = 300;
	uint32_t roomStaleMs = 3000;
	// After the last connected player answers, the reveal waits this long so the last pick is seen.
	uint32_t allAnsweredGraceMs = 600;
};

constexpr uint16_t BASE_POINTS = 100;
constexpr uint16_t SPEED_POINTS = 100;

// Points for a right answer picked `elapsedMs` into a question `questionMs` long: 100, plus up to
// 100 for speed in steps of 10, so the scoreboard reads in round numbers.
inline uint16_t pointsFor(uint32_t elapsedMs, uint32_t questionMs)
{
	if (questionMs == 0) {
		return BASE_POINTS;
	}
	if (elapsedMs > questionMs) {
		elapsedMs = questionMs;
	}
	const uint32_t bonus = (uint32_t)SPEED_POINTS * (questionMs - elapsedMs) / questionMs;
	return (uint16_t)(BASE_POINTS + bonus / 10 * 10);
}

// ------------------------------------------------------------------------------ names and seats

// A player is one of these, picked on the unit or given one. Short, and on theme.
constexpr uint8_t AVATAR_COUNT = 16;
inline const char *avatarName(uint8_t avatar)
{
	static const char *const NAMES[AVATAR_COUNT] = {
	    "Whale", "Kraken", "Pengu", "Squid", "Pearl", "Captain", "Wave", "Punk",
	    "Ape",   "Degen",  "Fren",  "Moon",  "Gem",   "Pixel",   "Sweep", "Mint",
	};
	return NAMES[avatar % AVATAR_COUNT];
}

// Which of five colours a seat wears. Each device maps it onto its own palette.
inline uint8_t avatarTone(uint8_t avatar)
{
	return avatar % 5;
}

// A starting avatar for a unit, from its id, so two units handed out side by side differ.
inline uint8_t defaultAvatar(uint32_t uid)
{
	return (uint8_t)((uid ^ (uid >> 8) ^ (uid >> 16) ^ (uid >> 24)) % AVATAR_COUNT);
}

struct SeatView {
	uint32_t uid = 0;
	uint8_t avatar = 0;
	Device device = Device::Other;
	uint16_t score = 0;
	uint16_t gained = 0;
	bool connected = false;
	bool answered = false;
	bool correct = false;
	bool host = false;
	bool me = false;
};

// Everything a screen needs, the same shape on the host and on a player.
struct RoomView {
	bool inRoom = false;
	bool hosting = false;
	uint16_t room = 0;
	Phase phase = Phase::Lobby;
	uint8_t round = 0;
	uint8_t rounds = 0;
	Question question;
	uint8_t answer = NO_CHOICE;  // the right card, once revealed
	uint32_t remainingMs = 0;
	uint8_t seatCount = 0;
	SeatView seats[MAX_SEATS];
	int8_t me = -1;
	uint8_t myChoice = NO_CHOICE;
	uint8_t answeredCount = 0;
	uint8_t connectedCount = 0;
	uint32_t hostUid = 0;
};

inline const SeatView *hostSeat(const RoomView &v)
{
	for (uint8_t i = 0; i < v.seatCount; i++) {
		if (v.seats[i].host) {
			return &v.seats[i];
		}
	}
	return nullptr;
}

// Seat indices ordered best first. Equal scores keep seat order, so the list never shuffles itself
// between two frames of a tie.
inline uint8_t standings(const RoomView &v, uint8_t order[MAX_SEATS])
{
	const uint8_t n = v.seatCount;
	for (uint8_t i = 0; i < n; i++) {
		order[i] = i;
	}
	for (uint8_t i = 1; i < n; i++) {
		const uint8_t key = order[i];
		int j = i - 1;
		while (j >= 0 && v.seats[order[j]].score < v.seats[key].score) {
			order[j + 1] = order[j];
			j--;
		}
		order[j + 1] = key;
	}
	return n;
}

// 1 for the best score, and the same rank for the same score: 1, 1, 3.
inline uint8_t rankOf(const RoomView &v, uint8_t seat)
{
	uint8_t rank = 1;
	for (uint8_t i = 0; i < v.seatCount; i++) {
		if (v.seats[i].score > v.seats[seat].score) {
			rank++;
		}
	}
	return rank;
}

// The seats holding the top score, in seat order. None when nobody scored: a game nobody got a
// point in has no winner to celebrate.
inline uint8_t winners(const RoomView &v, uint8_t out[MAX_SEATS])
{
	uint16_t top = 0;
	for (uint8_t i = 0; i < v.seatCount; i++) {
		if (v.seats[i].score > top) {
			top = v.seats[i].score;
		}
	}
	uint8_t n = 0;
	if (top == 0) {
		return 0;
	}
	for (uint8_t i = 0; i < v.seatCount; i++) {
		if (v.seats[i].score == top) {
			out[n++] = i;
		}
	}
	return n;
}

// ------------------------------------------------------------------------------------- outbox

struct Packet {
	uint8_t data[MAX_PACKET];
	size_t len = 0;
};

// Frames waiting for the radio. Small and fixed; a full outbox drops the new frame and counts it,
// which the protocol survives the same way it survives the air dropping one.
class Outbox {
public:
	static constexpr uint8_t CAPACITY = 12;

	bool push(const Message &m)
	{
		if (count_ == CAPACITY) {
			dropped_++;
			return false;
		}
		Packet &p = slots_[(head_ + count_) % CAPACITY];
		p.len = encode(m, p.data, sizeof(p.data));
		if (p.len == 0) {
			dropped_++;
			return false;
		}
		count_++;
		return true;
	}

	bool pop(Packet &out)
	{
		if (count_ == 0) {
			return false;
		}
		out = slots_[head_];
		head_ = (uint8_t)((head_ + 1) % CAPACITY);
		count_--;
		return true;
	}

	void clear() { head_ = count_ = 0; }
	uint32_t dropped() const { return dropped_; }

private:
	Packet slots_[CAPACITY];
	uint8_t head_ = 0;
	uint8_t count_ = 0;
	uint32_t dropped_ = 0;
};

// xorshift32, seedable and the same everywhere.
struct Dice {
	uint32_t state = 0x9E3779B9u;
	void seed(uint32_t s) { state = s != 0 ? s : 0x9E3779B9u; }
	uint32_t next()
	{
		state ^= state << 13;
		state ^= state >> 17;
		state ^= state << 5;
		return state;
	}
	uint32_t below(uint32_t n) { return n == 0 ? 0 : next() % n; }
};

inline bool reached(uint32_t now, uint32_t at)
{
	return (int32_t)(now - at) >= 0;
}

// --------------------------------------------------------------------------------------- host

class Host {
public:
	struct Seat {
		bool used = false;
		uint32_t uid = 0;
		uint8_t avatar = 0;
		Device device = Device::Other;
		uint16_t score = 0;
		bool connected = false;
		bool host = false;
		uint32_t lastHeard = 0;
		uint8_t choice = NO_CHOICE;
		uint16_t elapsed = 0;
		uint16_t gained = 0;
		bool correct = false;
	};

	void begin(uint32_t uid, uint8_t avatar, Device device, uint16_t room, uint32_t seed, uint32_t now,
	           const Timing &timing = Timing())
	{
		*this = Host();
		timing_ = timing;
		uid_ = uid;
		room_ = room != 0 ? room : 1;
		dice_.seed(seed ^ uid);
		Seat &me = seats_[0];
		me.used = true;
		me.uid = uid;
		me.avatar = avatar % AVATAR_COUNT;
		me.device = device;
		me.connected = true;
		me.host = true;
		me.lastHeard = now;
		open_ = true;
		dirty_ = true;
		phaseStarted_ = now;
	}

	bool open() const { return open_; }
	Phase phase() const { return phase_; }
	uint8_t round() const { return round_; }
	uint16_t room() const { return room_; }
	const Seat &seat(uint8_t i) const { return seats_[i]; }
	const Question &question() const { return question_; }
	uint32_t outboxDropped() const { return out_.dropped(); }

	// Lobby to countdown, or after the final scoreboard, a fresh game with whoever is still here.
	bool start(uint32_t now)
	{
		if (!open_ || (phase_ != Phase::Lobby && phase_ != Phase::Final)) {
			return false;
		}
		for (Seat &s : seats_) {
			if (!s.used) {
				continue;
			}
			if (!s.connected && !s.host) {
				s = Seat();
				continue;
			}
			s.score = 0;
			clearRound(s);
		}
		memset(used_, 0, sizeof(used_));
		round_ = 0;
		enter(Phase::Countdown, now, timing_.countdownMs);
		return true;
	}

	// The host's own pick. The host plays too.
	bool answer(uint8_t choice, uint32_t now)
	{
		if (phase_ != Phase::Question || choice > 1 || seats_[0].choice != NO_CHOICE) {
			return false;
		}
		record(seats_[0], choice, (uint16_t)elapsedIn(now));
		return true;
	}

	// The room is over: say so three times, since nobody acknowledges it.
	void close()
	{
		if (!open_) {
			return;
		}
		for (int i = 0; i < 3; i++) {
			Message m = header(Type::Close);
			out_.push(m);
		}
		open_ = false;
	}

	void receive(const uint8_t *data, size_t len, uint32_t now)
	{
		Message m;
		if (!open_ || decode(data, len, m) != Decoded::Ok || m.room != room_ || m.from == uid_) {
			return;
		}
		switch (m.type) {
			case Type::Join: onJoin(m, now); break;
			case Type::Answer: onAnswer(m, now); break;
			case Type::Ping: {
				Seat *s = find(m.from);
				if (s != nullptr && s->connected) {
					s->lastHeard = now;
				}
				break;
			}
			case Type::Leave: onLeave(m.from); break;
			default: break;  // State, Welcome, Ack and Close are a host's to send, not to hear
		}
	}

	void tick(uint32_t now)
	{
		if (!open_) {
			return;
		}
		for (Seat &s : seats_) {
			if (s.used && !s.host && s.connected && now - s.lastHeard > timing_.playerTimeoutMs) {
				s.connected = false;
				dirty_ = true;
			}
		}
		switch (phase_) {
			case Phase::Countdown:
				if (reached(now, phaseEnds_)) {
					nextQuestion(now);
				}
				break;
			case Phase::Question:
				if (reached(now, phaseEnds_)) {
					reveal(now);
				} else if (allAnswered()) {
					// Shorten the question once, to a moment from now, so the last pick is seen.
					const uint32_t soon = now + timing_.allAnsweredGraceMs;
					if (!reached(soon, phaseEnds_)) {
						phaseEnds_ = soon;
						dirty_ = true;
					}
				}
				break;
			case Phase::Reveal:
				if (reached(now, phaseEnds_)) {
					if (round_ >= timing_.rounds) {
						enter(Phase::Final, now, 0);
					} else {
						nextQuestion(now);
					}
				}
				break;
			default: break;
		}
		if (dirty_ || now - lastState_ >= timing_.stateEveryMs) {
			sendState(now);
		}
	}

	bool pop(Packet &out) { return out_.pop(out); }

	RoomView view(uint32_t now) const
	{
		RoomView v;
		v.inRoom = open_;
		v.hosting = true;
		v.room = room_;
		v.phase = phase_;
		v.round = round_;
		v.rounds = timing_.rounds;
		v.question = question_;
		v.answer = revealed() ? correct_ : NO_CHOICE;
		v.remainingMs = remaining(now);
		v.hostUid = uid_;
		for (const Seat &s : seats_) {
			if (!s.used) {
				continue;
			}
			SeatView &out = v.seats[v.seatCount];
			out.uid = s.uid;
			out.avatar = s.avatar;
			out.device = s.device;
			out.score = s.score;
			out.gained = revealed() ? s.gained : 0;
			out.connected = s.connected;
			out.answered = s.choice != NO_CHOICE;
			out.correct = revealed() && s.correct;
			out.host = s.host;
			out.me = s.host;
			if (out.me) {
				v.me = (int8_t)v.seatCount;
				v.myChoice = s.choice;
			}
			if (s.connected) {
				v.connectedCount++;
				if (out.answered) {
					v.answeredCount++;
				}
			}
			v.seatCount++;
		}
		return v;
	}

private:
	Timing timing_;
	uint32_t uid_ = 0;
	uint16_t room_ = 1;
	uint16_t seq_ = 0;
	bool open_ = false;
	bool dirty_ = false;
	Phase phase_ = Phase::Lobby;
	uint8_t round_ = 0;
	uint32_t phaseStarted_ = 0;
	uint32_t phaseEnds_ = 0;
	uint32_t lastState_ = 0;
	Question question_;
	uint8_t correct_ = NO_CHOICE;
	uint8_t used_[(QUESTION_SPACE + 7) / 8] = {};
	Seat seats_[MAX_SEATS];
	Outbox out_;
	Dice dice_;

	bool revealed() const { return phase_ == Phase::Reveal || phase_ == Phase::Final; }

	uint32_t remaining(uint32_t now) const
	{
		if (phase_ == Phase::Lobby || phase_ == Phase::Final || reached(now, phaseEnds_)) {
			return 0;
		}
		return phaseEnds_ - now;
	}

	uint32_t elapsedIn(uint32_t now) const
	{
		const uint32_t e = now - phaseStarted_;
		return e > timing_.questionMs ? timing_.questionMs : e;
	}

	Message header(Type type)
	{
		Message m;
		m.type = type;
		m.room = room_;
		m.seq = ++seq_;
		m.from = uid_;
		return m;
	}

	void enter(Phase phase, uint32_t now, uint32_t lasts)
	{
		phase_ = phase;
		phaseStarted_ = now;
		phaseEnds_ = now + lasts;
		dirty_ = true;
	}

	static void clearRound(Seat &s)
	{
		s.choice = NO_CHOICE;
		s.elapsed = 0;
		s.gained = 0;
		s.correct = false;
	}

	Seat *find(uint32_t uid)
	{
		for (Seat &s : seats_) {
			if (s.used && s.uid == uid) {
				return &s;
			}
		}
		return nullptr;
	}

	bool avatarTaken(uint8_t avatar, const Seat *except) const
	{
		for (const Seat &s : seats_) {
			if (s.used && &s != except && s.avatar == avatar) {
				return true;
			}
		}
		return false;
	}

	uint8_t freeAvatar(uint8_t wanted, const Seat *except) const
	{
		for (uint8_t i = 0; i < AVATAR_COUNT; i++) {
			const uint8_t a = (uint8_t)((wanted + i) % AVATAR_COUNT);
			if (!avatarTaken(a, except)) {
				return a;
			}
		}
		return wanted % AVATAR_COUNT;
	}

	void welcome(uint32_t to, WelcomeStatus status, const Seat *s)
	{
		Message m = header(Type::Welcome);
		m.welcome.to = to;
		m.welcome.status = status;
		m.welcome.avatar = s != nullptr ? s->avatar : 0;
		m.welcome.score = s != nullptr ? s->score : 0;
		out_.push(m);
	}

	void onJoin(const Message &m, uint32_t now)
	{
		if (m.join.dataset != DATASET_ID) {
			welcome(m.from, WelcomeStatus::WrongDataset, nullptr);
			return;
		}
		Seat *s = find(m.from);
		if (s != nullptr) {
			// A seated player asking again: a retry of a Join already answered, or somebody back from
			// out of range. Either way they keep their seat and their score.
			const bool returning = !s->connected;
			s->connected = true;
			s->lastHeard = now;
			s->device = m.join.device;
			dirty_ = true;
			welcome(m.from, returning ? WelcomeStatus::Rejoined : WelcomeStatus::Joined, s);
			return;
		}
		for (Seat &free : seats_) {
			if (!free.used) {
				s = &free;
				break;
			}
		}
		if (s == nullptr && phase_ == Phase::Lobby) {
			// Nobody has a score yet, so a seat whose player wandered off can be given away.
			for (Seat &away : seats_) {
				if (away.used && !away.connected && !away.host) {
					s = &away;
					break;
				}
			}
		}
		if (s == nullptr) {
			welcome(m.from, WelcomeStatus::Full, nullptr);
			return;
		}
		*s = Seat();
		s->used = true;
		s->uid = m.from;
		s->device = m.join.device;
		s->avatar = freeAvatar(m.join.avatar % AVATAR_COUNT, s);
		s->connected = true;
		s->lastHeard = now;
		dirty_ = true;
		welcome(m.from, WelcomeStatus::Joined, s);
	}

	void onLeave(uint32_t uid)
	{
		Seat *s = find(uid);
		if (s == nullptr || s->host) {
			return;
		}
		if (phase_ == Phase::Lobby) {
			*s = Seat();  // nothing to keep yet
		} else {
			s->connected = false;
		}
		dirty_ = true;
	}

	void ack(uint32_t to, uint8_t round, AckResult result)
	{
		Message m = header(Type::Ack);
		m.ack.to = to;
		m.ack.round = round;
		m.ack.result = result;
		out_.push(m);
	}

	void record(Seat &s, uint8_t choice, uint16_t elapsed)
	{
		s.choice = choice;
		s.elapsed = elapsed;
		dirty_ = true;
	}

	void onAnswer(const Message &m, uint32_t now)
	{
		Seat *s = find(m.from);
		if (s == nullptr) {
			return;  // not seated: their Join is still on its way, and will be retried
		}
		if (s->connected) {
			s->lastHeard = now;
		}
		const AnswerBody &a = m.answer;
		if (a.round > round_ || a.round == 0) {
			return;
		}
		if (phase_ == Phase::Question && a.round == round_) {
			if (s->choice == NO_CHOICE) {
				// The player's own clock says how long they took, so a pick retried through a lossy
				// radio scores what it would have scored had the first frame arrived.
				record(*s, a.choice, a.elapsedMs);
				ack(m.from, a.round, AckResult::Accepted);
			} else {
				ack(m.from, a.round, AckResult::Duplicate);
			}
			return;
		}
		if (a.round == round_ && s->choice != NO_CHOICE) {
			ack(m.from, a.round, AckResult::Duplicate);
			return;
		}
		ack(m.from, a.round, AckResult::Late);
	}

	bool allAnswered() const
	{
		uint8_t connected = 0;
		for (const Seat &s : seats_) {
			if (s.used && s.connected) {
				connected++;
				if (s.choice == NO_CHOICE) {
					return false;
				}
			}
		}
		return connected > 0;
	}

	Question pickQuestion()
	{
		// Walk the whole space from a random start, so every askable question can come up, none
		// repeats within a game, and the walk ends even if the deck runs dry.
		const uint16_t start = (uint16_t)dice_.below(QUESTION_SPACE);
		for (uint16_t step = 0; step < QUESTION_SPACE; step++) {
			const uint16_t i = (uint16_t)((start + step * 37u) % QUESTION_SPACE);
			if ((used_[i / 8] & (1u << (i % 8))) != 0) {
				continue;
			}
			const Question q = questionAt(i);
			if (askable(q)) {
				used_[i / 8] |= (uint8_t)(1u << (i % 8));
				return q;
			}
		}
		memset(used_, 0, sizeof(used_));
		Question fallback;
		fallback.a = 0;
		fallback.b = 4;
		return fallback;
	}

	void nextQuestion(uint32_t now)
	{
		round_++;
		question_ = pickQuestion();
		correct_ = correctChoice(question_);
		for (Seat &s : seats_) {
			clearRound(s);
		}
		enter(Phase::Question, now, timing_.questionMs);
	}

	void reveal(uint32_t now)
	{
		for (Seat &s : seats_) {
			if (!s.used || s.choice == NO_CHOICE) {
				continue;
			}
			s.correct = s.choice == correct_;
			s.gained = s.correct ? pointsFor(s.elapsed, timing_.questionMs) : 0;
			s.score = (uint16_t)(s.score + s.gained);
		}
		enter(Phase::Reveal, now, timing_.revealMs);
	}

	void sendState(uint32_t now)
	{
		Message m = header(Type::State);
		StateBody &s = m.state;
		s.dataset = DATASET_ID;
		s.phase = phase_;
		s.round = round_;
		s.rounds = timing_.rounds;
		s.a = question_.a;
		s.b = question_.b;
		s.metric = (uint8_t)question_.metric;
		s.answer = revealed() ? correct_ : NO_CHOICE;
		const uint32_t left = remaining(now);
		s.remainingMs = (uint16_t)(left > 0xFFFF ? 0xFFFF : left);
		for (const Seat &seat : seats_) {
			if (!seat.used) {
				continue;
			}
			SeatWire &w = s.seats[s.seatCount++];
			w.uid = seat.uid;
			w.avatar = seat.avatar;
			w.device = seat.device;
			w.score = seat.score;
			w.gained = revealed() ? seat.gained : 0;
			w.flags = (uint8_t)((seat.connected ? SEAT_CONNECTED : 0) |
			                    (seat.choice != NO_CHOICE ? SEAT_ANSWERED : 0) |
			                    (revealed() && seat.correct ? SEAT_CORRECT : 0) |
			                    (seat.host ? SEAT_HOST : 0));
		}
		out_.push(m);
		lastState_ = now;
		dirty_ = false;
	}
};

// ------------------------------------------------------------------------------------- player

// A room heard on the air, for the join list.
struct RoomInfo {
	uint16_t room = 0;
	uint32_t host = 0;
	uint8_t hostAvatar = 0;
	uint8_t seats = 0;
	Phase phase = Phase::Lobby;
	bool sameDeck = true;
	uint32_t heardAt = 0;
};

class Player {
public:
	enum class Stage : uint8_t {
		Browsing,  // listening for rooms
		Joining,   // asked a host to let us in, waiting to hear back
		Playing,   // in a room
		HostLost,  // the host went quiet, or closed the room
		Refused,   // the host said no: full, or another deck
	};

	static constexpr uint8_t MAX_ROOMS = 4;

	void begin(uint32_t uid, uint8_t avatar, Device device, uint32_t now,
	           const Timing &timing = Timing())
	{
		*this = Player();
		timing_ = timing;
		uid_ = uid;
		avatar_ = avatar % AVATAR_COUNT;
		device_ = device;
		stageAt_ = now;
	}

	Stage stage() const { return stage_; }
	uint8_t avatar() const { return avatar_; }
	bool hostClosed() const { return closed_; }
	WelcomeStatus refusal() const { return refusal_; }
	uint32_t otherVersions() const { return otherVersions_; }
	uint8_t lastOtherVersion() const { return lastOtherVersion_; }
	uint16_t room() const { return room_; }
	uint32_t outboxDropped() const { return out_.dropped(); }

	// Pick a different name. Only between rooms: a seated player's name is the host's to keep.
	bool setAvatar(uint8_t avatar)
	{
		if (stage_ == Stage::Joining || stage_ == Stage::Playing) {
			return false;
		}
		avatar_ = avatar % AVATAR_COUNT;
		return true;
	}

	// Rooms heard recently, newest first.
	uint8_t rooms(RoomInfo out[MAX_ROOMS], uint32_t now) const
	{
		uint8_t n = 0;
		for (const RoomInfo &r : rooms_) {
			if (r.room != 0 && now - r.heardAt <= timing_.roomStaleMs) {
				out[n++] = r;
			}
		}
		for (uint8_t i = 1; i < n; i++) {
			const RoomInfo key = out[i];
			int j = i - 1;
			while (j >= 0 && (int32_t)(out[j].heardAt - key.heardAt) < 0) {
				out[j + 1] = out[j];
				j--;
			}
			out[j + 1] = key;
		}
		return n;
	}

	bool join(uint16_t room, uint32_t now)
	{
		if (room == 0 || stage_ == Stage::Playing || stage_ == Stage::Joining) {
			return false;
		}
		const RoomInfo *info = knownRoom(room);
		if (info == nullptr || !info->sameDeck) {
			return false;
		}
		room_ = room;
		hostUid_ = info->host;
		haveState_ = false;
		closed_ = false;
		lastHostHeard_ = now;
		to(Stage::Joining, now);
		sendJoin(now);
		return true;
	}

	bool answer(uint8_t choice, uint32_t now)
	{
		if (stage_ != Stage::Playing || state_.phase != Phase::Question || choice > 1 ||
		    (myChoiceRound_ == state_.round && myChoice_ != NO_CHOICE)) {
			return false;
		}
		myChoice_ = choice;
		myChoiceRound_ = state_.round;
		const uint32_t sinceSeen = now - questionSeenAt_;
		const uint32_t elapsed = questionSeenOffset_ + sinceSeen;
		myElapsed_ = (uint16_t)(elapsed > 0xFFFF ? 0xFFFF : elapsed);
		answerPending_ = true;
		sendAnswer(now);
		return true;
	}

	// Leave the room, or put a lost or refused room behind us, and go back to listening.
	void leave(uint32_t now)
	{
		if (stage_ == Stage::Playing || stage_ == Stage::Joining) {
			// Said three times, since nothing acknowledges it. A host that misses all three marks us
			// away after its timeout anyway.
			for (int i = 0; i < 3; i++) {
				out_.push(header(Type::Leave));
			}
		}
		room_ = 0;
		haveState_ = false;
		answerPending_ = false;
		myChoice_ = NO_CHOICE;
		to(Stage::Browsing, now);
	}

	void receive(const uint8_t *data, size_t len, uint32_t now)
	{
		Message m;
		uint8_t version = 0;
		const Decoded d = decode(data, len, m, &version);
		if (d == Decoded::WrongVersion) {
			otherVersions_++;
			lastOtherVersion_ = version;
			return;
		}
		if (d != Decoded::Ok || m.from == uid_) {
			return;
		}
		switch (m.type) {
			case Type::State: onState(m, now); break;
			case Type::Welcome: onWelcome(m, now); break;
			case Type::Ack:
				if (m.ack.to == uid_ && m.room == room_ && m.ack.round == myChoiceRound_) {
					answerPending_ = false;
				}
				break;
			case Type::Close:
				if (m.room == room_ && m.from == hostUid_ &&
				    (stage_ == Stage::Playing || stage_ == Stage::Joining)) {
					closed_ = true;
					to(Stage::HostLost, now);
				}
				forget(m.room);
				break;
			default: break;
		}
	}

	void tick(uint32_t now)
	{
		if (stage_ == Stage::Joining || stage_ == Stage::Playing) {
			if (now - lastHostHeard_ > timing_.hostTimeoutMs) {
				closed_ = false;
				answerPending_ = false;
				to(Stage::HostLost, now);
				return;
			}
		}
		if (stage_ == Stage::Joining && now - lastJoin_ >= timing_.retryEveryMs) {
			sendJoin(now);
		}
		if (stage_ == Stage::Playing) {
			if (answerPending_ && now - lastAnswer_ >= timing_.retryEveryMs) {
				if (state_.phase == Phase::Question && state_.round == myChoiceRound_) {
					sendAnswer(now);
				} else {
					answerPending_ = false;  // the round moved on; the State has the verdict
				}
			}
			if (now - lastPing_ >= timing_.pingEveryMs) {
				out_.push(header(Type::Ping));
				lastPing_ = now;
			}
		}
	}

	bool pop(Packet &out) { return out_.pop(out); }

	RoomView view(uint32_t now) const
	{
		RoomView v;
		if (!haveState_ || (stage_ != Stage::Playing && stage_ != Stage::HostLost)) {
			return v;
		}
		const StateBody &s = state_;
		v.inRoom = stage_ == Stage::Playing;
		v.hosting = false;
		v.room = room_;
		v.phase = s.phase;
		v.round = s.round;
		v.rounds = s.rounds;
		v.question.a = s.a < CARD_COUNT ? s.a : 0;
		v.question.b = s.b < CARD_COUNT ? s.b : 1;
		v.question.metric = s.metric < METRIC_COUNT ? (Metric)s.metric : Metric::Volume;
		v.answer = s.answer;
		const uint32_t since = now - stateAt_;
		v.remainingMs = since >= s.remainingMs ? 0 : s.remainingMs - since;
		v.hostUid = hostUid_;
		for (uint8_t i = 0; i < s.seatCount; i++) {
			const SeatWire &w = s.seats[i];
			SeatView &out = v.seats[v.seatCount];
			out.uid = w.uid;
			out.avatar = w.avatar % AVATAR_COUNT;
			out.device = w.device;
			out.score = w.score;
			out.gained = w.gained;
			out.connected = (w.flags & SEAT_CONNECTED) != 0;
			out.answered = (w.flags & SEAT_ANSWERED) != 0;
			out.correct = (w.flags & SEAT_CORRECT) != 0;
			out.host = (w.flags & SEAT_HOST) != 0;
			out.me = w.uid == uid_;
			if (out.me) {
				v.me = (int8_t)v.seatCount;
			}
			if (out.connected) {
				v.connectedCount++;
				if (out.answered) {
					v.answeredCount++;
				}
			}
			v.seatCount++;
		}
		v.myChoice = myChoiceRound_ == s.round ? myChoice_ : NO_CHOICE;
		return v;
	}

private:
	Timing timing_;
	uint32_t uid_ = 0;
	uint8_t avatar_ = 0;
	Device device_ = Device::Other;
	Stage stage_ = Stage::Browsing;
	uint32_t stageAt_ = 0;
	uint16_t room_ = 0;
	uint32_t hostUid_ = 0;
	uint16_t seq_ = 0;
	bool haveState_ = false;
	uint16_t stateSeq_ = 0;
	uint32_t stateAt_ = 0;
	StateBody state_;
	uint32_t lastHostHeard_ = 0;
	uint32_t lastJoin_ = 0;
	uint32_t lastAnswer_ = 0;
	uint32_t lastPing_ = 0;
	bool closed_ = false;
	WelcomeStatus refusal_ = WelcomeStatus::Joined;
	uint8_t myChoice_ = NO_CHOICE;
	uint8_t myChoiceRound_ = 0;
	uint16_t myElapsed_ = 0;
	bool answerPending_ = false;
	uint8_t questionRound_ = 0;
	uint32_t questionSeenAt_ = 0;
	uint32_t questionSeenOffset_ = 0;
	uint32_t otherVersions_ = 0;
	uint8_t lastOtherVersion_ = 0;
	RoomInfo rooms_[MAX_ROOMS];
	Outbox out_;

	void to(Stage s, uint32_t now)
	{
		stage_ = s;
		stageAt_ = now;
	}

	Message header(Type type)
	{
		Message m;
		m.type = type;
		m.room = room_;
		m.seq = ++seq_;
		m.from = uid_;
		return m;
	}

	const RoomInfo *knownRoom(uint16_t room) const
	{
		for (const RoomInfo &r : rooms_) {
			if (r.room == room) {
				return &r;
			}
		}
		return nullptr;
	}

	void forget(uint16_t room)
	{
		for (RoomInfo &r : rooms_) {
			if (r.room == room) {
				r = RoomInfo();
			}
		}
	}

	void noteRoom(const Message &m, uint32_t now)
	{
		RoomInfo *slot = nullptr;
		for (RoomInfo &r : rooms_) {
			if (r.room == m.room && r.host == m.from) {
				slot = &r;
				break;
			}
		}
		if (slot == nullptr) {
			// A free slot, or the one heard longest ago.
			for (RoomInfo &r : rooms_) {
				if (r.room == 0) {
					slot = &r;
					break;
				}
				if (slot == nullptr || (int32_t)(r.heardAt - slot->heardAt) < 0) {
					slot = &r;
				}
			}
		}
		slot->room = m.room;
		slot->host = m.from;
		slot->seats = m.state.seatCount;
		slot->phase = m.state.phase;
		slot->sameDeck = m.state.dataset == DATASET_ID;
		slot->heardAt = now;
		for (uint8_t i = 0; i < m.state.seatCount; i++) {
			if ((m.state.seats[i].flags & SEAT_HOST) != 0) {
				slot->hostAvatar = m.state.seats[i].avatar % AVATAR_COUNT;
			}
		}
	}

	void sendJoin(uint32_t now)
	{
		Message m = header(Type::Join);
		m.join.avatar = avatar_;
		m.join.device = device_;
		m.join.dataset = DATASET_ID;
		out_.push(m);
		lastJoin_ = now;
	}

	void sendAnswer(uint32_t now)
	{
		Message m = header(Type::Answer);
		m.answer.round = myChoiceRound_;
		m.answer.choice = myChoice_;
		m.answer.elapsedMs = myElapsed_;
		out_.push(m);
		lastAnswer_ = now;
	}

	const SeatWire *mine(const StateBody &s) const
	{
		for (uint8_t i = 0; i < s.seatCount; i++) {
			if (s.seats[i].uid == uid_) {
				return &s.seats[i];
			}
		}
		return nullptr;
	}

	void onState(const Message &m, uint32_t now)
	{
		noteRoom(m, now);
		if (m.room != room_ || m.from != hostUid_ || stage_ == Stage::Browsing ||
		    stage_ == Stage::Refused) {
			return;
		}
		if (stage_ == Stage::HostLost && closed_) {
			return;  // it said goodbye; a late State is not a reason to sit back down
		}
		if (haveState_ && !newer(m.seq, stateSeq_)) {
			return;  // a duplicate, or an older State overtaken by a newer one
		}
		lastHostHeard_ = now;
		haveState_ = true;
		stateSeq_ = m.seq;
		stateAt_ = now;
		state_ = m.state;
		if (state_.phase == Phase::Lobby || state_.phase == Phase::Countdown) {
			// A new game numbers its rounds from 1 again, so a pick from the last one must not count.
			questionRound_ = 0;
			myChoice_ = NO_CHOICE;
			myChoiceRound_ = 0;
			answerPending_ = false;
		} else if (state_.phase == Phase::Question && questionRound_ != state_.round) {
			questionRound_ = state_.round;
			myChoice_ = NO_CHOICE;
			myChoiceRound_ = 0;
			answerPending_ = false;
			questionSeenAt_ = now;
			questionSeenOffset_ =
			    timing_.questionMs > state_.remainingMs ? timing_.questionMs - state_.remainingMs : 0;
		}
		const SeatWire *me = mine(state_);
		if (me != nullptr && (me->flags & SEAT_CONNECTED) != 0) {
			avatar_ = me->avatar % AVATAR_COUNT;
			if (stage_ != Stage::Playing) {
				to(Stage::Playing, now);
			}
			if ((me->flags & SEAT_ANSWERED) != 0 && myChoiceRound_ == state_.round) {
				answerPending_ = false;
			}
		} else {
			// Not seated, or marked away: we were out of range long enough for the host to give up
			// on us. Ask again; the host finds our seat by id and gives it back with its score.
			if (stage_ == Stage::HostLost) {
				to(Stage::Joining, now);
			}
			if (now - lastJoin_ >= timing_.retryEveryMs) {
				sendJoin(now);
			}
		}
	}

	void onWelcome(const Message &m, uint32_t now)
	{
		if (m.welcome.to != uid_ || m.room != room_ || m.from != hostUid_) {
			return;
		}
		lastHostHeard_ = now;
		switch (m.welcome.status) {
			case WelcomeStatus::Joined:
			case WelcomeStatus::Rejoined:
				avatar_ = m.welcome.avatar % AVATAR_COUNT;
				// Playing once a State arrives, which carries everything a screen needs; until then a
				// Welcome alone would draw an empty room.
				break;
			default:
				refusal_ = m.welcome.status;
				to(Stage::Refused, now);
				break;
		}
	}
};

}  // namespace party
