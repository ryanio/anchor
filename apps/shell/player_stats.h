#pragma once

#include <stddef.h>
#include <stdint.h>
#include <string.h>

// A player's scores across the whole offsite, kept on the unit between restarts.
//
// Each device stores the encoded bytes in its own non-volatile storage (Preferences on the ESP32,
// NVS on the Cardputer) under the key `me/stats`. The encoding carries a version byte, so a unit
// that reads bytes it does not understand starts from zero instead of showing garbage. The Me place
// shows these; Party and Floor Guess add to them. Pure C++, tested by host/player_stats.cpp.
namespace shell {

struct PlayerStats {
	uint32_t points = 0;         // party points, summed over every finished game
	uint16_t games = 0;          // party games finished (practice included)
	uint16_t wins = 0;           // party games won outright or tied for first
	uint16_t floorBest = 0;      // the longest Floor Guess streak
	uint16_t floorRounds = 0;    // Floor Guess cards answered
	uint16_t floorRight = 0;     // of those, the right ones
};

constexpr uint8_t STATS_VERSION = 1;
constexpr size_t STATS_BYTES = 1 + 4 + 2 * 5;
constexpr const char *STATS_KEY = "me/stats";

inline uint16_t addCapped(uint16_t a, uint32_t b)
{
	const uint32_t sum = (uint32_t)a + b;
	return sum > 0xFFFF ? 0xFFFF : (uint16_t)sum;
}

// A finished party game: `points` is this player's final score, `won` whether they were first.
inline void recordPartyGame(PlayerStats &s, uint32_t points, bool won)
{
	s.points = (s.points > 0xFFFFFFFFu - points) ? 0xFFFFFFFFu : s.points + points;
	s.games = addCapped(s.games, 1);
	if (won) {
		s.wins = addCapped(s.wins, 1);
	}
}

// One Floor Guess answer. `streak` is the streak after this answer (zero after a wrong one).
// Returns true when the answer set a new best.
inline bool recordFloorAnswer(PlayerStats &s, bool right, uint16_t streak)
{
	s.floorRounds = addCapped(s.floorRounds, 1);
	if (right) {
		s.floorRight = addCapped(s.floorRight, 1);
	}
	if (streak > s.floorBest) {
		s.floorBest = streak;
		return true;
	}
	return false;
}

// Whole percent of Floor Guess answers that were right, or -1 before the first answer.
inline int floorAccuracy(const PlayerStats &s)
{
	if (s.floorRounds == 0) {
		return -1;
	}
	return (int)((s.floorRight * 100u + s.floorRounds / 2) / s.floorRounds);
}

inline void put16(uint8_t *p, uint16_t v)
{
	p[0] = (uint8_t)v;
	p[1] = (uint8_t)(v >> 8);
}

inline uint16_t get16(const uint8_t *p)
{
	return (uint16_t)(p[0] | (p[1] << 8));
}

inline void encodeStats(const PlayerStats &s, uint8_t out[STATS_BYTES])
{
	out[0] = STATS_VERSION;
	out[1] = (uint8_t)s.points;
	out[2] = (uint8_t)(s.points >> 8);
	out[3] = (uint8_t)(s.points >> 16);
	out[4] = (uint8_t)(s.points >> 24);
	put16(out + 5, s.games);
	put16(out + 7, s.wins);
	put16(out + 9, s.floorBest);
	put16(out + 11, s.floorRounds);
	put16(out + 13, s.floorRight);
}

// False, leaving `s` at zero, when the bytes are missing, short or from another version.
inline bool decodeStats(const uint8_t *in, size_t n, PlayerStats &s)
{
	s = PlayerStats{};
	if (in == nullptr || n != STATS_BYTES || in[0] != STATS_VERSION) {
		return false;
	}
	PlayerStats d;
	d.points = (uint32_t)in[1] | ((uint32_t)in[2] << 8) | ((uint32_t)in[3] << 16) | ((uint32_t)in[4] << 24);
	d.games = get16(in + 5);
	d.wins = get16(in + 7);
	d.floorBest = get16(in + 9);
	d.floorRounds = get16(in + 11);
	d.floorRight = get16(in + 13);
	if (d.wins > d.games || d.floorRight > d.floorRounds) {
		return false;
	}
	s = d;
	return true;
}

}  // namespace shell
