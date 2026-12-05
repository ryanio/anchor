#include "../floor_rules.h"

#include <cassert>
#include <cmath>
#include <set>

// Floor Guess judges what the cards say. These are the strings common/display_format.h writes, so a
// change to that formatter that this game cannot read fails here rather than dealing a dead round.
int main()
{
	using namespace floor_rules;
	double v = 0;

	assert(parseShown("$15.5M", v) && v == 15.5e6);
	assert(parseShown("$997K", v) && v == 997e3);
	assert(parseShown("$1.2B", v) && v == 1.2e9);
	assert(parseShown("$0.6602", v) && v == 0.6602);
	assert(parseShown("$310.02", v) && v == 310.02);
	assert(parseShown("+5.72%", v) && v == 5.72);
	assert(parseShown("-0.07%", v) && v == -0.07);
	assert(parseShown("+0.00%", v) && v == 0.0);

	// Not numbers this game will deal: a missing reading, a floor marker, stray text.
	assert(!parseShown("--", v));
	assert(!parseShown("<$0.0000000001", v));
	assert(!parseShown("", v));
	assert(!parseShown(nullptr, v));
	assert(!parseShown("$15.5Mx", v));
	assert(!parseShown("$", v));
	assert(!parseShown("nan", v));

	// Equal on screen is never dealt, even when the floats behind the two cards differ.
	assert(!comparable("$15.5M", "$15.5M"));
	assert(!comparable("--", "$1.0M"));
	assert(comparable("$15.5M", "$7.0M"));
	assert(comparable("-0.07%", "+0.07%"));

	// Higher means higher on the card, signs included.
	assert(judge("$7.0M", "$15.5M", true));
	assert(!judge("$7.0M", "$15.5M", false));
	assert(judge("+2.50%", "-0.07%", false));
	assert(judge("$997K", "$1.2M", true));  // units, not digits: 997K is less than 1.2M

	// The dealer never deals the shown card or an incomparable one, finds a lone comparable card,
	// and reaches every comparable card over enough rounds.
	const char *deck[] = {"$15.5M", "$15.5M", "--", "$7.0M", "$4.2M"};
	const auto reading = [&](size_t i) { return deck[i]; };
	Dice dice;
	std::set<int> dealt;
	for (uint32_t round = 0; round < 200; round++) {
		dice.stir(round);
		const int next = pickNext(5, 0, reading, dice);
		assert(next == 3 || next == 4);
		dealt.insert(next);
	}
	assert(dealt.size() == 2);

	const char *lone[] = {"$1.0M", "$1.0M", "$2.0M"};
	const auto loneReading = [&](size_t i) { return lone[i]; };
	for (uint32_t round = 0; round < 50; round++) {
		dice.stir(round);
		assert(pickNext(3, 0, loneReading, dice) == 2);
	}

	const char *flat[] = {"$1.0M", "$1.0M", "--"};
	const auto flatReading = [&](size_t i) { return flat[i]; };
	assert(pickNext(3, 0, flatReading, dice) == -1);
	assert(pickNext(1, 0, flatReading, dice) == -1);
	assert(pickNext(3, 5, flatReading, dice) == -1);
	return 0;
}
