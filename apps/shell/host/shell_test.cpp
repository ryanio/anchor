// Host test for apps/shell: the place table and the stored player stats.
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "../places.h"
#include "../player_stats.h"

static int failures = 0;
#define CHECK(cond)                                                       \
	do {                                                                  \
		if (!(cond)) {                                                    \
			fprintf(stderr, "%s:%d: CHECK(%s)\n", __FILE__, __LINE__, #cond); \
			failures++;                                                   \
		}                                                                 \
	} while (0)

int main()
{
	using namespace shell;
	// Places are in table order, keys 1..4, and each key maps back.
	for (uint8_t i = 0; i < PLACE_COUNT; i++) {
		CHECK((uint8_t)PLACES[i].place == i);
		CHECK(PLACES[i].key == (char)('1' + i));
		CHECK(placeForKey(PLACES[i].key) == PLACES[i].place);
		CHECK(strlen(PLACES[i].name) <= 8);
	}
	CHECK(placeForKey('5') == Place::COUNT);
	CHECK(strcmp(placeInfo(Place::Me).name, "Me") == 0);

	// Stats: record, encode, decode round trip.
	PlayerStats s;
	recordPartyGame(s, 940, true);
	recordPartyGame(s, 310, false);
	CHECK(s.points == 1250 && s.games == 2 && s.wins == 1);
	CHECK(floorAccuracy(s) == -1);
	CHECK(recordFloorAnswer(s, true, 1));
	CHECK(recordFloorAnswer(s, true, 2));
	CHECK(!recordFloorAnswer(s, false, 0));
	CHECK(s.floorBest == 2 && s.floorRounds == 3 && s.floorRight == 2);
	CHECK(floorAccuracy(s) == 67);

	uint8_t bytes[STATS_BYTES];
	encodeStats(s, bytes);
	PlayerStats back;
	CHECK(decodeStats(bytes, sizeof(bytes), back));
	CHECK(back.points == 1250 && back.games == 2 && back.wins == 1 && back.floorBest == 2 &&
	      back.floorRounds == 3 && back.floorRight == 2);

	// Bad bytes start from zero.
	bytes[0] = 99;
	CHECK(!decodeStats(bytes, sizeof(bytes), back) && back.games == 0);
	CHECK(!decodeStats(bytes, 3, back));
	CHECK(!decodeStats(nullptr, 0, back));
	encodeStats(s, bytes);
	bytes[7] = 9;  // wins > games
	CHECK(!decodeStats(bytes, sizeof(bytes), back));

	// Counters saturate instead of wrapping.
	PlayerStats big;
	big.games = 0xFFFF;
	big.points = 0xFFFFFFF0u;
	recordPartyGame(big, 100, false);
	CHECK(big.games == 0xFFFF && big.points == 0xFFFFFFFFu);

	if (failures) {
		fprintf(stderr, "%d failure(s)\n", failures);
		return 1;
	}
	puts("shell: ok");
	return 0;
}
