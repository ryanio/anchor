#pragma once

#include <math.h>
#include <stddef.h>
#include <stdint.h>
#include <stdlib.h>
#include <string.h>

// The rules of Floor Guess, without a screen, so app/host/floor_rules.cpp can play them on a desktop.
//
// The game compares two trending tokens on one reading and asks whether the second is higher or
// lower. It judges the strings on the cards, "$15.5M" against "$7.0M", not the raw floats behind
// them, so a player is never marked wrong by a digit the screen did not show. A pair whose two
// strings are equal is never dealt, for the same reason.
namespace floor_rules {

enum class Metric : uint8_t { Volume, Change, COUNT };

// "$15.5M", "$997K", "$1.2B", "$0.6602", "+5.72%", "-0.07%": the shapes common/display_format.h
// writes. Anything else, "--" for a missing reading or "<$0.0000000001", is not a number this game
// will ask about.
inline bool parseShown(const char *text, double &out)
{
	if (text == nullptr) {
		return false;
	}
	const char *p = text;
	bool negative = false;
	if (*p == '+' || *p == '-') {
		negative = *p == '-';
		p++;
	}
	if (*p == '$') {
		p++;
	}
	if (*p < '0' || *p > '9') {
		return false;
	}
	char *end = nullptr;
	double value = strtod(p, &end);
	if (end == p || !isfinite(value)) {
		return false;
	}
	switch (*end) {
	case 'K':
		value *= 1e3;
		end++;
		break;
	case 'M':
		value *= 1e6;
		end++;
		break;
	case 'B':
		value *= 1e9;
		end++;
		break;
	case '%':
		end++;
		break;
	default:
		break;
	}
	if (*end != '\0') {
		return false;
	}
	out = negative ? -value : value;
	return true;
}

// Whether two cards can be dealt against each other: both readings are numbers and they read
// differently on the screen.
inline bool comparable(const char *a, const char *b)
{
	double x = 0;
	double y = 0;
	return parseShown(a, x) && parseShown(b, y) && strcmp(a, b) != 0 && x != y;
}

// Whether "higher" (or "lower", when `higher` is false) was the right call for `next` against
// `shown`. Only meaningful for a comparable pair.
inline bool judge(const char *shown, const char *next, bool higher)
{
	double x = 0;
	double y = 0;
	parseShown(shown, x);
	parseShown(next, y);
	return higher ? y > x : y < x;
}

// xorshift32. Small, seedable from key timing, and the same on the unit and in the simulator.
struct Dice {
	uint32_t state = 0x9E3779B9u;

	void stir(uint32_t entropy)
	{
		state ^= entropy * 2654435761u;
		if (state == 0) {
			state = 0x9E3779B9u;
		}
	}

	uint32_t next()
	{
		state ^= state << 13;
		state ^= state >> 17;
		state ^= state << 5;
		return state;
	}

	// 0 to n - 1. n must be positive.
	uint32_t below(uint32_t n) { return next() % n; }
};

// Picks a card to deal against `shown` from `count` readings, or -1 when none is comparable.
// `reading(i)` is card i's string for this round's metric. Starts at a random card and walks the
// deck, so every comparable card can come up and a deck with one comparable card still finds it.
template <typename Reading>
int pickNext(size_t count, int shown, Reading reading, Dice &dice)
{
	if (count < 2 || shown < 0 || (size_t)shown >= count) {
		return -1;
	}
	const size_t start = dice.below((uint32_t)count);
	for (size_t step = 0; step < count; step++) {
		const size_t i = (start + step) % count;
		if ((int)i != shown && comparable(reading((size_t)shown), reading(i))) {
			return (int)i;
		}
	}
	return -1;
}

}  // namespace floor_rules
