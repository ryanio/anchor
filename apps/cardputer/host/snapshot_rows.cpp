#include "snapshot_rows.h"

#include <stdio.h>
#include <string.h>

#include "../../games/floor_rules.h"
#include "token_identity.h"

// The offline rows Anchor browses and Floor Guess deals: every snapshot row arrives, formatted the
// way a live row is, with an identity intact; the date label is short and never guessed; and a
// shuffled deck keeps every card exactly once.
namespace {

int failures = 0;

void require(bool condition, const char *message)
{
	if (!condition) {
		fprintf(stderr, "%s\n", message);
		failures++;
	}
}

void checkRows()
{
	require(snapshot_rows::COUNT == anchor_snapshot::COUNT, "every snapshot row is offered");
	require(snapshot_rows::COUNT > anchor_trending::MAX_TOKENS,
	        "the snapshot is larger than a live list, so nothing may cap it at MAX_TOKENS");
	const snapshot_rows::Token *rows = snapshot_rows::rows();
	for (size_t i = 0; i < snapshot_rows::COUNT; i++) {
		const anchor_snapshot::Token &raw = anchor_snapshot::TOKENS[i];
		const snapshot_rows::Token &row = rows[i];
		require(strcmp(row.chain, raw.chain) == 0, "a row keeps its chain whole");
		require(strcmp(row.address, raw.address) == 0, "a row keeps its address whole");
		require(row.symbol[0] != '\0' || row.name[0] != '\0', "a row has something to call it");
		char price[16];
		char volume[16];
		char change[10];
		anchor_format::formatUsd(raw.price, price, sizeof(price));
		anchor_format::formatBigUsd(raw.volume, volume, sizeof(volume));
		anchor_format::formatPercent(raw.change, change, sizeof(change));
		require(strcmp(row.price, price) == 0, "a snapshot price prints as a live one would");
		require(strcmp(row.volume, volume) == 0, "a snapshot volume prints as a live one would");
		require(strcmp(row.change, change) == 0, "a snapshot move prints as a live one would");
		require(row.changePositive == (raw.change >= 0.0), "the tone follows the move");
	}
	require(snapshot_rows::rows() == rows, "the table is filled once and shared");
}

void checkDate()
{
	char out[16];
	snapshot_rows::shortDate("2026-12-05", out, sizeof(out));
	require(strcmp(out, "Dec 5") == 0, "2026-12-05 reads Dec 5");
	snapshot_rows::shortDate("2027-01-31", out, sizeof(out));
	require(strcmp(out, "Jan 31") == 0, "2027-01-31 reads Jan 31");
	snapshot_rows::shortDate("2026-13-05", out, sizeof(out));
	require(strcmp(out, "2026-13-05") == 0, "a month that does not exist is copied, not guessed");
	snapshot_rows::shortDate("Dec 5", out, sizeof(out));
	require(strcmp(out, "Dec 5") == 0, "a string that is not a date is copied as it is");
	snapshot_rows::shortDate(nullptr, out, sizeof(out));
	require(out[0] == '\0', "no date is an empty label");
	require(strlen(snapshot_rows::date()) > 0 && strlen(snapshot_rows::date()) <= 6,
	        "the snapshot's own date is short");
}

void checkShuffle()
{
	snapshot_rows::Token deck[snapshot_rows::COUNT];
	memcpy(deck, snapshot_rows::rows(), sizeof(deck));
	floor_rules::Dice dice;
	dice.stir(12345);
	snapshot_rows::shuffle(deck, snapshot_rows::COUNT, dice);
	bool moved = false;
	for (size_t i = 0; i < snapshot_rows::COUNT; i++) {
		size_t seen = 0;
		for (size_t j = 0; j < snapshot_rows::COUNT; j++) {
			if (anchor_identity::sameTokenIdentity(deck[j].chain, deck[j].address,
			                                       snapshot_rows::rows()[i].chain,
			                                       snapshot_rows::rows()[i].address)) {
				seen++;
			}
		}
		require(seen == 1, "a shuffled deck holds every card exactly once");
		moved = moved || strcmp(deck[i].address, snapshot_rows::rows()[i].address) != 0;
	}
	require(moved, "a shuffle changes the order");

	// The cards past the first eight are reachable: a deck of twenty that only dealt eight would be a
	// smaller game than the one on the box.
	bool late = false;
	for (uint32_t seed = 1; seed < 40 && !late; seed++) {
		memcpy(deck, snapshot_rows::rows(), sizeof(deck));
		floor_rules::Dice d;
		d.stir(seed);
		snapshot_rows::shuffle(deck, snapshot_rows::COUNT, d);
		for (size_t i = 0; i < anchor_trending::MAX_TOKENS; i++) {
			for (size_t k = anchor_trending::MAX_TOKENS; k < snapshot_rows::COUNT; k++) {
				late = late || strcmp(deck[i].address, snapshot_rows::rows()[k].address) == 0;
			}
		}
	}
	require(late, "rows past the eighth reach the front of a shuffled deck");
}

}  // namespace

int main()
{
	checkRows();
	checkDate();
	checkShuffle();
	return failures == 0 ? 0 : 1;
}
