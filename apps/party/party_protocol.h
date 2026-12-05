#pragma once

#include <stddef.h>
#include <stdint.h>
#include <string.h>

// Party mode's wire format: what one unit says to the others over the radio, and nothing else.
//
// Pure C++ with no Arduino header, so host/party_test.cpp can encode and decode on a desktop. The
// transport under it (`platform/common/espnow_link.h` on a unit, an in-memory radio in the
// simulators and tests) carries opaque datagrams of up to 250 bytes and promises nothing: frames are
// lost, duplicated and reordered, and anyone in range can send one. So every frame here is decoded
// field by field with bounds checks, never cast onto a struct, and a frame that does not decode is
// dropped whole.
//
// One host owns a room. It broadcasts the room's whole state every few hundred milliseconds and on
// every change, so a lost State costs one interval and never desynchronises anything; State carries a
// per-sender sequence number, so a duplicate or an older State arriving late is ignored. Players send
// Join, Answer, Ping and Leave to the host. Join is answered by Welcome and Answer by Ack, and each is
// retried until answered (see `party_game.h`). Integers are little-endian.
namespace party {

constexpr uint8_t MAGIC_0 = 'A';
constexpr uint8_t MAGIC_1 = 'P';
// Bump on any change to a layout below. A unit hearing another version says so on screen instead of
// joining, because a room that half-decodes is worse than one that refuses.
constexpr uint8_t VERSION = 1;
constexpr size_t MAX_PACKET = 250;
constexpr size_t HEADER_LEN = 12;
constexpr uint8_t MAX_SEATS = 8;
constexpr uint8_t NO_CHOICE = 0xFF;

enum class Type : uint8_t {
	State = 1,    // host to all: the room, in full
	Join = 2,     // player to host: let me in, or back in
	Welcome = 3,  // host to one player: the answer to Join
	Answer = 4,   // player to host: my pick for this round
	Ack = 5,      // host to one player: the answer to Answer
	Leave = 6,    // player to host: I am going
	Ping = 7,     // player to host: still here
	Close = 8,    // host to all: the room is over
};

enum class Phase : uint8_t { Lobby, Countdown, Question, Reveal, Final, COUNT };

enum class Device : uint8_t { Cardputer, Amoled, Other, COUNT };

enum class WelcomeStatus : uint8_t { Joined, Rejoined, Full, WrongDataset, COUNT };

enum class AckResult : uint8_t { Accepted, Duplicate, Late, COUNT };

// Seat flags in State.
constexpr uint8_t SEAT_CONNECTED = 1u << 0;
constexpr uint8_t SEAT_ANSWERED = 1u << 1;
constexpr uint8_t SEAT_CORRECT = 1u << 2;  // meaningful from Reveal on
constexpr uint8_t SEAT_HOST = 1u << 3;
constexpr uint8_t SEAT_FLAGS = SEAT_CONNECTED | SEAT_ANSWERED | SEAT_CORRECT | SEAT_HOST;

struct SeatWire {
	uint32_t uid = 0;
	uint8_t avatar = 0;
	Device device = Device::Other;
	uint16_t score = 0;
	uint8_t flags = 0;
	uint16_t gained = 0;  // points this round, shown at Reveal
};
constexpr size_t SEAT_LEN = 11;

struct StateBody {
	uint8_t dataset = 0;
	Phase phase = Phase::Lobby;
	uint8_t round = 0;  // 1-based; 0 before the first question
	uint8_t rounds = 0;
	uint8_t a = 0;
	uint8_t b = 0;
	uint8_t metric = 0;
	uint8_t answer = NO_CHOICE;  // 0 for A, 1 for B; hidden until Reveal
	uint16_t remainingMs = 0;    // left in this phase when sent
	uint8_t seatCount = 0;
	SeatWire seats[MAX_SEATS];
};
constexpr size_t STATE_FIXED_LEN = 11;

struct JoinBody {
	uint8_t avatar = 0;
	Device device = Device::Other;
	uint8_t dataset = 0;
};

struct WelcomeBody {
	uint32_t to = 0;
	WelcomeStatus status = WelcomeStatus::Joined;
	uint8_t avatar = 0;
	uint16_t score = 0;
};

struct AnswerBody {
	uint8_t round = 0;
	uint8_t choice = NO_CHOICE;
	uint16_t elapsedMs = 0;  // since this player first saw the question
};

struct AckBody {
	uint32_t to = 0;
	uint8_t round = 0;
	AckResult result = AckResult::Accepted;
};

struct Message {
	Type type = Type::Ping;
	uint16_t room = 0;
	uint16_t seq = 0;
	uint32_t from = 0;
	StateBody state;
	JoinBody join;
	WelcomeBody welcome;
	AnswerBody answer;
	AckBody ack;
};

static_assert(HEADER_LEN + STATE_FIXED_LEN + MAX_SEATS * SEAT_LEN <= MAX_PACKET,
              "a full room's State must fit one ESP-NOW v1 frame");

enum class Decoded : uint8_t {
	Ok,
	TooShort,      // not even a header
	NotParty,      // somebody else's protocol on this channel
	WrongVersion,  // a party frame from another firmware version
	UnknownType,
	Malformed,  // the right header and a body that does not fit its type
};

// Whether sequence `a` is newer than `b`, across the 16-bit wrap.
inline bool newer(uint16_t a, uint16_t b)
{
	return (int16_t)(uint16_t)(a - b) > 0;
}

namespace wire {

struct Writer {
	uint8_t *out;
	size_t cap;
	size_t len = 0;
	bool ok = true;

	void u8(uint8_t v)
	{
		if (len + 1 > cap) {
			ok = false;
			return;
		}
		out[len++] = v;
	}
	void u16(uint16_t v)
	{
		u8((uint8_t)(v & 0xFF));
		u8((uint8_t)(v >> 8));
	}
	void u32(uint32_t v)
	{
		u16((uint16_t)(v & 0xFFFF));
		u16((uint16_t)(v >> 16));
	}
};

struct Reader {
	const uint8_t *in;
	size_t len;
	size_t at = 0;
	bool ok = true;

	uint8_t u8()
	{
		if (at + 1 > len) {
			ok = false;
			return 0;
		}
		return in[at++];
	}
	uint16_t u16()
	{
		const uint16_t lo = u8();
		const uint16_t hi = u8();
		return (uint16_t)(lo | (hi << 8));
	}
	uint32_t u32()
	{
		const uint32_t lo = u16();
		const uint32_t hi = u16();
		return lo | (hi << 16);
	}
};

}  // namespace wire

// Writes `m` into `out`. Returns the length, or 0 when it does not fit or holds an impossible value.
inline size_t encode(const Message &m, uint8_t *out, size_t cap)
{
	if (out == nullptr) {
		return 0;
	}
	wire::Writer w{out, cap};
	w.u8(MAGIC_0);
	w.u8(MAGIC_1);
	w.u8(VERSION);
	w.u8((uint8_t)m.type);
	w.u16(m.room);
	w.u16(m.seq);
	w.u32(m.from);
	switch (m.type) {
		case Type::State: {
			const StateBody &s = m.state;
			if (s.seatCount > MAX_SEATS || (uint8_t)s.phase >= (uint8_t)Phase::COUNT) {
				return 0;
			}
			w.u8(s.dataset);
			w.u8((uint8_t)s.phase);
			w.u8(s.round);
			w.u8(s.rounds);
			w.u8(s.a);
			w.u8(s.b);
			w.u8(s.metric);
			w.u8(s.answer);
			w.u16(s.remainingMs);
			w.u8(s.seatCount);
			for (uint8_t i = 0; i < s.seatCount; i++) {
				const SeatWire &seat = s.seats[i];
				w.u32(seat.uid);
				w.u8(seat.avatar);
				w.u8((uint8_t)seat.device);
				w.u16(seat.score);
				w.u8(seat.flags);
				w.u16(seat.gained);
			}
			break;
		}
		case Type::Join:
			w.u8(m.join.avatar);
			w.u8((uint8_t)m.join.device);
			w.u8(m.join.dataset);
			break;
		case Type::Welcome:
			w.u32(m.welcome.to);
			w.u8((uint8_t)m.welcome.status);
			w.u8(m.welcome.avatar);
			w.u16(m.welcome.score);
			break;
		case Type::Answer:
			w.u8(m.answer.round);
			w.u8(m.answer.choice);
			w.u16(m.answer.elapsedMs);
			break;
		case Type::Ack:
			w.u32(m.ack.to);
			w.u8(m.ack.round);
			w.u8((uint8_t)m.ack.result);
			break;
		case Type::Leave:
		case Type::Ping:
		case Type::Close:
			break;
		default:
			return 0;
	}
	return w.ok ? w.len : 0;
}

// Reads one frame into `m`. Anything but Ok leaves `m` unspecified. `versionSeen`, when given, gets
// the version byte of any frame that carried the party magic, so a screen can say "another version
// is nearby" rather than nothing.
inline Decoded decode(const uint8_t *in, size_t len, Message &m, uint8_t *versionSeen = nullptr)
{
	if (in == nullptr || len < HEADER_LEN) {
		return Decoded::TooShort;
	}
	if (in[0] != MAGIC_0 || in[1] != MAGIC_1) {
		return Decoded::NotParty;
	}
	if (versionSeen != nullptr) {
		*versionSeen = in[2];
	}
	if (in[2] != VERSION) {
		return Decoded::WrongVersion;
	}
	wire::Reader r{in, len};
	r.at = 3;
	const uint8_t type = r.u8();
	m.room = r.u16();
	m.seq = r.u16();
	m.from = r.u32();
	switch (type) {
		case (uint8_t)Type::State: {
			m.type = Type::State;
			StateBody &s = m.state;
			s.dataset = r.u8();
			const uint8_t phase = r.u8();
			s.round = r.u8();
			s.rounds = r.u8();
			s.a = r.u8();
			s.b = r.u8();
			s.metric = r.u8();
			s.answer = r.u8();
			s.remainingMs = r.u16();
			s.seatCount = r.u8();
			if (!r.ok || phase >= (uint8_t)Phase::COUNT || s.seatCount > MAX_SEATS ||
			    (s.answer != NO_CHOICE && s.answer > 1)) {
				return Decoded::Malformed;
			}
			s.phase = (Phase)phase;
			for (uint8_t i = 0; i < s.seatCount; i++) {
				SeatWire &seat = s.seats[i];
				seat.uid = r.u32();
				seat.avatar = r.u8();
				const uint8_t device = r.u8();
				seat.score = r.u16();
				seat.flags = r.u8();
				seat.gained = r.u16();
				seat.device = device < (uint8_t)Device::COUNT ? (Device)device : Device::Other;
				if ((seat.flags & ~SEAT_FLAGS) != 0) {
					return Decoded::Malformed;
				}
			}
			break;
		}
		case (uint8_t)Type::Join: {
			m.type = Type::Join;
			m.join.avatar = r.u8();
			const uint8_t device = r.u8();
			m.join.dataset = r.u8();
			m.join.device = device < (uint8_t)Device::COUNT ? (Device)device : Device::Other;
			break;
		}
		case (uint8_t)Type::Welcome: {
			m.type = Type::Welcome;
			m.welcome.to = r.u32();
			const uint8_t status = r.u8();
			m.welcome.avatar = r.u8();
			m.welcome.score = r.u16();
			if (status >= (uint8_t)WelcomeStatus::COUNT) {
				return Decoded::Malformed;
			}
			m.welcome.status = (WelcomeStatus)status;
			break;
		}
		case (uint8_t)Type::Answer:
			m.type = Type::Answer;
			m.answer.round = r.u8();
			m.answer.choice = r.u8();
			m.answer.elapsedMs = r.u16();
			if (r.ok && m.answer.choice > 1) {
				return Decoded::Malformed;
			}
			break;
		case (uint8_t)Type::Ack: {
			m.type = Type::Ack;
			m.ack.to = r.u32();
			m.ack.round = r.u8();
			const uint8_t result = r.u8();
			if (result >= (uint8_t)AckResult::COUNT) {
				return Decoded::Malformed;
			}
			m.ack.result = (AckResult)result;
			break;
		}
		case (uint8_t)Type::Leave:
			m.type = Type::Leave;
			break;
		case (uint8_t)Type::Ping:
			m.type = Type::Ping;
			break;
		case (uint8_t)Type::Close:
			m.type = Type::Close;
			break;
		default:
			return Decoded::UnknownType;
	}
	// A frame longer than its type is not padding to be ignored: it is a different layout.
	if (!r.ok || r.at != len) {
		return Decoded::Malformed;
	}
	return Decoded::Ok;
}

}  // namespace party
