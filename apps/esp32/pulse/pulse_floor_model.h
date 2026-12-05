#ifndef ANCHOR_PULSE_FLOOR_MODEL_H
#define ANCHOR_PULSE_FLOOR_MODEL_H

#include <stddef.h>
#include <stdint.h>
#include <string.h>

#include "../../games/floor_rules.h"
#include "pulse_offline.h"

/*
 * Floor Guess on the pulse display, without the screen: the deck and one game's state.
 *
 * The rules are `apps/games/floor_rules.h`, the same ones the Cardputer's Floor Guess plays: a card
 * is face up with its 24h volume or 24h move, the next is face down, and the player says higher or
 * lower. The verdict is on the printed strings, and a pair whose strings read the same is never
 * dealt.
 *
 * The deck is the live trending list when one has landed (at least `MIN_LIVE` rows), otherwise all
 * of the dated snapshot, shuffled. A game keeps the deck it started with, so a refresh mid streak
 * cannot swap the cards under somebody; the next game takes whatever is newest. `pulse_floor.cpp`
 * draws it and `host/offline.cpp` plays it.
 */
namespace pulse_floor {

using floor_rules::Metric;

constexpr size_t MAX_CARDS = anchor_snapshot::COUNT > 8 ? anchor_snapshot::COUNT : 8;
constexpr size_t MIN_LIVE = 4;

struct Card {
	char symbol[12];
	char name[24];
	char volume[16];
	char change[10];
};

struct Deck {
	Card cards[MAX_CARDS];
	size_t count = 0;
	bool live = false;
};

/* A live row as the feed formatted it. */
struct LiveRow {
	const char *symbol;
	const char *name;
	const char *volume;
	const char *change;
};

inline void shuffle(Deck &deck, floor_rules::Dice &dice)
{
	for (size_t i = deck.count; i > 1; i--) {
		const size_t j = dice.below((uint32_t)i);
		const Card held = deck.cards[i - 1];
		deck.cards[i - 1] = deck.cards[j];
		deck.cards[j] = held;
	}
}

/* Every snapshot token, formatted as a live row would be. Not shuffled. */
inline void fillSnapshot(Deck &deck)
{
	const pulse_offline::Row *rows = nullptr;
	const size_t n = pulse_offline::rows(&rows, MAX_CARDS);
	deck.count = 0;
	for (size_t i = 0; i < n; i++) {
		Card &c = deck.cards[deck.count++];
		anchor_format::copyBounded(c.symbol, sizeof(c.symbol), rows[i].symbol);
		anchor_format::copyBounded(c.name, sizeof(c.name), rows[i].name);
		anchor_format::copyBounded(c.volume, sizeof(c.volume), rows[i].volume);
		anchor_format::copyBounded(c.change, sizeof(c.change), rows[i].change);
	}
	deck.live = false;
}

/* The live list, if there is enough of it to play. False (and `deck` untouched) otherwise. */
inline bool fillLive(Deck &deck, const LiveRow *rows, size_t n)
{
	if (rows == nullptr || n < MIN_LIVE) return false;
	deck.count = 0;
	for (size_t i = 0; i < n && deck.count < MAX_CARDS; i++) {
		Card &c = deck.cards[deck.count++];
		anchor_format::copyBounded(c.symbol, sizeof(c.symbol), rows[i].symbol != nullptr ? rows[i].symbol : "");
		anchor_format::copyBounded(c.name, sizeof(c.name), rows[i].name != nullptr ? rows[i].name : "");
		anchor_format::copyBounded(c.volume, sizeof(c.volume), rows[i].volume != nullptr ? rows[i].volume : "--");
		anchor_format::copyBounded(c.change, sizeof(c.change), rows[i].change != nullptr ? rows[i].change : "--");
	}
	deck.live = true;
	return true;
}

inline const char *nameOf(const Card &c)
{
	return c.symbol[0] != '\0' ? c.symbol : c.name;
}

class Game {
public:
	enum class Phase : uint8_t { Guessing, Right, Wrong, NoDeck };

	/* Start over on `deck`, which is copied and shuffled. */
	void start(const Deck &deck, floor_rules::Dice &dice)
	{
		deck_ = deck;
		shuffle(deck_, dice);
		streak_ = 0;
		newBest_ = false;
		shown_ = deck_.count > 0 ? 0 : -1;
		deal(dice);
	}

	/* A face down card against the face up one, on a reading picked at random. If nothing compares
	 * on that reading, the other is tried before giving up. */
	void deal(floor_rules::Dice &dice)
	{
		metric_ = dice.below(2) == 0 ? Metric::Volume : Metric::Change;
		next_ = pick(dice);
		if (next_ < 0) {
			metric_ = metric_ == Metric::Volume ? Metric::Change : Metric::Volume;
			next_ = pick(dice);
		}
		phase_ = next_ < 0 ? Phase::NoDeck : Phase::Guessing;
	}

	/* The player's call. Returns whether it was right; ignored unless a card is face down. */
	bool guess(bool higher)
	{
		if (phase_ != Phase::Guessing) return false;
		const bool right = floor_rules::judge(reading(shown_), reading(next_), higher);
		if (right) {
			streak_++;
			if (streak_ > best_) {
				best_ = streak_;
				newBest_ = true;
			}
			phase_ = Phase::Right;
		} else {
			phase_ = Phase::Wrong;
		}
		return right;
	}

	/* After a right call: the card just turned becomes the one to beat. */
	void advance(floor_rules::Dice &dice)
	{
		if (phase_ != Phase::Right) return;
		shown_ = next_;
		newBest_ = false;
		deal(dice);
	}

	const char *reading(int i) const
	{
		if (i < 0 || (size_t)i >= deck_.count) return "--";
		return metric_ == Metric::Volume ? deck_.cards[i].volume : deck_.cards[i].change;
	}

	const char *metricName() const { return metric_ == Metric::Volume ? "24h volume" : "24h move"; }

	void setBest(int best) { best_ = best < 0 ? 0 : best; }

	Phase phase() const { return phase_; }
	Metric metric() const { return metric_; }
	int shown() const { return shown_; }
	int next() const { return next_; }
	int streak() const { return streak_; }
	int best() const { return best_; }
	bool newBest() const { return newBest_; }
	const Deck &deck() const { return deck_; }
	const Card &card(int i) const { return deck_.cards[i < 0 ? 0 : i]; }

private:
	int pick(floor_rules::Dice &dice) const
	{
		return floor_rules::pickNext(
		    deck_.count, shown_, [&](size_t i) { return reading((int)i); }, dice);
	}

	Deck deck_;
	Metric metric_ = Metric::Volume;
	Phase phase_ = Phase::NoDeck;
	int shown_ = -1;
	int next_ = -1;
	int streak_ = 0;
	int best_ = 0;
	bool newBest_ = false;
};

}  // namespace pulse_floor

#endif /* ANCHOR_PULSE_FLOOR_MODEL_H */
