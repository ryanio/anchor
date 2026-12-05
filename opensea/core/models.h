#pragma once

#include <stddef.h>
#include <stdint.h>

#include "token_identity.h"

// The plain shapes both handhelds hold OpenSea data in, with no JSON library behind them.
//
// Each device used to declare its own copy of these (`standalone::Token` and `feed::Token` were the
// same seven fields twice), so a header that only needs to name a row, such as a view or a host test,
// includes this one, and the parsers that fill them (trending_rows.h, token_detail.h, portfolio.h)
// include it too. Every string is formatted once, at fetch time: a renderer handed a `double` has to
// grow an opinion about how a dollar rounds, and two Anchor units on one table must never round the
// same token two ways. Every array is fixed-size and every write into one is bounded.

namespace anchor_trending {

// One trending row. Chain plus address is the identity, and an overlong value is dropped by the
// reader rather than truncated into an identity that never existed.
struct Token {
	char symbol[12];
	char name[24];
	char price[16];
	char change[10];
	char volume[16];
	char chain[anchor_identity::CHAIN_MAX];
	char address[anchor_identity::ADDRESS_MAX];
	bool changePositive;
};

// How many rows either handheld keeps, and so the `limit` it asks for.
constexpr size_t MAX_TOKENS = 8;

}  // namespace anchor_trending

namespace anchor_detail {

constexpr size_t MAX_HOLDERS = 10;
constexpr size_t MAX_EVENTS = 10;

// One ranked holder. `who` is `owner_display_name` when the API has one and a shortened address when
// it does not; every holder in the responses sampled on 2026-09-17 and 2026-12-04 had no display
// name, so the short address is the ordinary case.
struct Holder {
	char who[26];
	char share[10];
	char value[16];
};

// One swap out of the token's own feed. Neither side of a swap carries a symbol, so the readable
// thing on a row is whether the opened token was bought or sold, and against what.
struct Event {
	char side[6];
	char counter[18];
	char value[16];
	bool buy;
};

// What a holders response says beside its rows.
struct HoldersSummary {
	// "120836 holders", or "--" when the count did not arrive.
	char totals[24];
	// `health_label`: STRONG, HEALTHY, CONCERNING or BAD. The API's own judgement, not derived here.
	char health[16];
};

}  // namespace anchor_detail

namespace anchor_portfolio {

// One address's figures, in fixed-point micro-dollars.
//
// Integers, not doubles: these are summed across wallets, and AGENTS.md says money sums as decimal
// strings and never through a float. The service does it with BigInt at a common scale; a device has
// no BigInt, so it uses a fixed scale of 1e6 and refuses overflow. `have*` rather than a sentinel,
// because a field that did not arrive renders "--" and a genuine zero renders "$0.00".
struct Figures {
	bool haveTotal;
	int64_t totalMicros;
	bool haveNft;
	int64_t nftMicros;
	// The absolute 24h move in dollars, which adds across wallets. The percentage does not.
	bool havePnl;
	int64_t pnlMicros;
};

// A portfolio, formatted, with how much of it is in the total.
//
// `covered` and `configured` are why this is a struct rather than one string: a partial answer is
// labelled, never trimmed ("8 of 9 wallets"). `configured` counts every address the unit was told
// about, including any past the request cap that were never asked for. A figure that did not arrive
// is "--", never "$0.00".
struct Portfolio {
	char total[24];
	// The NFT half of that total. The API gives a value, not a count.
	char nftValue[24];
	// The 24h move as a percentage, derived from the summed absolute move.
	char change[16];
	bool changePositive;
	bool haveChange;
	size_t covered;
	size_t configured;
};

}  // namespace anchor_portfolio
