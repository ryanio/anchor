/* Checks happen inside assert(), so an NDEBUG build would test nothing. */
#undef NDEBUG

#include "../pulse/pulse_floor_model.h"
#include "../pulse/pulse_offline.h"

#include <cassert>
#include <cstring>
#include <set>
#include <string>

/*
 * The ESP32's offline half: the snapshot rows Explore and Spin show with no live list, and Floor
 * Guess's deck and game. No LVGL, no board.
 */
namespace {

using pulse_floor::Deck;
using pulse_floor::Game;

void snapshotRows()
{
	char day[12];
	pulse_offline::formatDay("2026-12-05", day, sizeof(day));
	assert(std::strcmp(day, "Dec 5") == 0);
	pulse_offline::formatDay("2027-01-31", day, sizeof(day));
	assert(std::strcmp(day, "Jan 31") == 0);
	/* Not a date: shown as it is rather than as a made-up one. */
	pulse_offline::formatDay("soon", day, sizeof(day));
	assert(std::strcmp(day, "soon") == 0);
	pulse_offline::formatDay("2026-13-05", day, sizeof(day));
	assert(std::strcmp(day, "2026-13-05") == 0);

	char expected[12];
	pulse_offline::formatDay(anchor_snapshot::SNAPSHOT_DATE, expected, sizeof(expected));
	assert(std::strcmp(pulse_offline::snapshotDay(), expected) == 0);

	/* The rows are the snapshot's, in its order, formatted by the functions live rows use. */
	const pulse_offline::Row *rows = nullptr;
	assert(pulse_offline::rows(&rows, 8) == 8);
	assert(pulse_offline::rows(&rows, 1000) == anchor_snapshot::COUNT);
	for (size_t i = 0; i < anchor_snapshot::COUNT; i++) {
		const anchor_snapshot::Token &t = anchor_snapshot::TOKENS[i];
		char price[16], change[10], volume[16];
		anchor_format::formatUsd(t.price, price, sizeof(price));
		anchor_format::formatPercent(t.change, change, sizeof(change));
		anchor_format::formatBigUsd(t.volume, volume, sizeof(volume));
		assert(std::strcmp(rows[i].symbol, t.symbol) == 0);
		assert(std::strcmp(rows[i].chain, t.chain) == 0);
		assert(std::strcmp(rows[i].address, t.address) == 0);
		assert(std::strcmp(rows[i].price, price) == 0);
		assert(std::strcmp(rows[i].change, change) == 0);
		assert(std::strcmp(rows[i].volume, volume) == 0);
		assert(rows[i].positive == (t.change >= 0.0));
		/* Nothing the formatters wrote was cut by a field too small for it. */
		assert(std::strlen(price) + 1 < sizeof(price));
		assert(std::strlen(volume) + 1 < sizeof(volume));
	}
}

/* Plays `rounds` calls, always the right one, and checks every dealt pair was comparable. */
int playPerfectly(Game &game, floor_rules::Dice &dice, int rounds)
{
	for (int i = 0; i < rounds && game.phase() == Game::Phase::Guessing; i++) {
		const char *shown = game.reading(game.shown());
		const char *next = game.reading(game.next());
		assert(game.shown() != game.next());
		assert(floor_rules::comparable(shown, next));
		const bool higher = floor_rules::judge(shown, next, true);
		assert(game.guess(higher));
		assert(game.phase() == Game::Phase::Right);
		/* A second call in the pause does nothing to the score. */
		assert(!game.guess(higher));
		game.advance(dice);
	}
	return game.streak();
}

void floorGuess()
{
	floor_rules::Dice dice;
	dice.stir(7);

	/* With no live list the deck is the whole snapshot, dated rather than live. */
	Deck snapshot;
	pulse_floor::fillSnapshot(snapshot);
	assert(snapshot.count == anchor_snapshot::COUNT);
	assert(!snapshot.live);

	/* Too few live rows to play is not a live deck. */
	const pulse_floor::LiveRow few[] = {{"A", "a", "$1.0M", "+1.00%"}, {"B", "b", "$2.0M", "+2.00%"}};
	Deck live = snapshot;
	assert(!pulse_floor::fillLive(live, few, 2));
	assert(!live.live && live.count == anchor_snapshot::COUNT);

	/* The game shuffles its own copy, keeps every card, and only deals comparable pairs. */
	Game game;
	game.start(snapshot, dice);
	assert(game.deck().count == snapshot.count);
	std::set<std::string> before, after;
	bool moved = false;
	for (size_t i = 0; i < snapshot.count; i++) {
		before.insert(snapshot.cards[i].symbol);
		after.insert(game.deck().cards[i].symbol);
		moved = moved || std::strcmp(snapshot.cards[i].symbol, game.deck().cards[i].symbol) != 0;
	}
	assert(before == after);
	assert(moved);
	assert(game.phase() == Game::Phase::Guessing);
	assert(playPerfectly(game, dice, 40) == 40);
	assert(game.best() == 40);

	/* A wrong call ends the streak and keeps the best. */
	Game::Phase phase = game.phase();
	assert(phase == Game::Phase::Guessing);
	const bool higher = floor_rules::judge(game.reading(game.shown()), game.reading(game.next()), true);
	assert(!game.guess(!higher));
	assert(game.phase() == Game::Phase::Wrong);
	assert(game.streak() == 40 && game.best() == 40);
	game.start(snapshot, dice);
	assert(game.streak() == 0 && game.best() == 40 && !game.newBest());

	/* A saved best survives a new game, and only a longer streak beats it. */
	Game fresh;
	fresh.setBest(3);
	fresh.start(snapshot, dice);
	playPerfectly(fresh, dice, 3);
	assert(fresh.best() == 3);
	playPerfectly(fresh, dice, 1);
	assert(fresh.best() == 4);

	/* A live list deals live cards. Its strings are judged as printed: "$1.0M" against "$1.0M" is
	 * never dealt, so a two-card deck whose readings match on both metrics has nothing to deal. */
	const pulse_floor::LiveRow rows[] = {
	    {"STONK", "Stonk", "$15.5M", "-4.58%"},
	    {"PENGU", "Pudgy", "$7.0M", "+5.72%"},
	    {"JUP", "Jupiter", "$997K", "+4.21%"},
	    {"WIF", "dogwifhat", "$1.2B", "-11.29%"},
	};
	assert(pulse_floor::fillLive(live, rows, 4));
	assert(live.live && live.count == 4);
	game.start(live, dice);
	assert(game.deck().live);
	assert(playPerfectly(game, dice, 25) == 25);

	const pulse_floor::LiveRow same[] = {
	    {"A", "", "$1.0M", "+1.00%"}, {"B", "", "$1.0M", "+1.00%"},
	    {"C", "", "$1.0M", "+1.00%"}, {"D", "", "--", "--"},
	};
	assert(pulse_floor::fillLive(live, same, 4));
	game.start(live, dice);
	assert(game.phase() == Game::Phase::NoDeck);
	assert(!game.guess(true));

	/* The game holds its own copy: changing the deck it was dealt from changes nothing on screen. */
	pulse_floor::fillSnapshot(snapshot);
	game.start(snapshot, dice);
	const std::string shown = game.card(game.shown()).symbol;
	pulse_floor::fillLive(snapshot, rows, 4);
	assert(shown == game.card(game.shown()).symbol);
	assert(!game.deck().live);
}

}  // namespace

int main()
{
	snapshotRows();
	floorGuess();
	return 0;
}
