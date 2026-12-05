#pragma once

#include <math.h>
#include <stddef.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>

#include "../../../opensea/core/models.h"
#include "../../../opensea/core/snapshot.h"
#include "../../../platform/common/display_format.h"

// The dated trending snapshot (opensea/core/snapshot.h) as the rows Anchor and Floor Guess draw.
//
// A unit with no key, no Wi-Fi, or no live list yet browses these and deals Floor Guess from them.
// They go through the same formatters a live row does (trending_rows.h), so a snapshot reading and a
// live one print the same way, and every screen that draws one also says "snapshot" and the date.
// Header only, with no platform types, so host/snapshot_rows.cpp checks it on a desktop.
namespace snapshot_rows {

using Token = anchor_trending::Token;

constexpr size_t COUNT = anchor_snapshot::COUNT;

// One snapshot row as a display row, formatted the way trending_rows.h formats a live one.
inline void fill(Token &out, const anchor_snapshot::Token &in)
{
	memset(&out, 0, sizeof(out));
	anchor_format::copyBounded(out.symbol, sizeof(out.symbol), in.symbol);
	anchor_format::copyBounded(out.name, sizeof(out.name), in.name);
	anchor_format::copyBounded(out.chain, sizeof(out.chain), in.chain);
	anchor_format::copyBounded(out.address, sizeof(out.address), in.address);
	anchor_format::formatUsd(in.price, out.price, sizeof(out.price));
	anchor_format::formatBigUsd(in.volume, out.volume, sizeof(out.volume));
	anchor_format::formatPercent(in.change, out.change, sizeof(out.change));
	out.changePositive = isfinite(in.change) && in.change >= 0.0;
}

// Every snapshot row, formatted once on first use and kept: about 3 KB in .bss, shared by every
// caller rather than copied per view.
inline const Token *rows()
{
	static Token table[COUNT];
	static bool filled = false;
	if (!filled) {
		for (size_t i = 0; i < COUNT; i++) {
			fill(table[i], anchor_snapshot::TOKENS[i]);
		}
		filled = true;
	}
	return table;
}

// "2026-12-05" as "Dec 5", short enough for a 40 character strip. Anything that is not an ISO date
// is copied as it is rather than guessed at.
inline void shortDate(const char *iso, char *out, size_t n)
{
	static const char *const MONTHS[] = {"Jan", "Feb", "Mar", "Apr", "May", "Jun",
	                                     "Jul", "Aug", "Sep", "Oct", "Nov", "Dec"};
	if (out == nullptr || n == 0) {
		return;
	}
	unsigned year = 0;
	unsigned month = 0;
	unsigned day = 0;
	char tail = '\0';
	if (iso == nullptr || strlen(iso) != 10 ||
	    sscanf(iso, "%4u-%2u-%2u%c", &year, &month, &day, &tail) != 3 || month < 1 || month > 12 ||
	    day < 1 || day > 31) {
		snprintf(out, n, "%s", iso != nullptr ? iso : "");
		return;
	}
	snprintf(out, n, "%s %u", MONTHS[month - 1], day);
}

// The snapshot's own date, short.
inline const char *date()
{
	static char label[16] = "";
	if (label[0] == '\0') {
		shortDate(anchor_snapshot::SNAPSHOT_DATE, label, sizeof(label));
	}
	return label;
}

// Fisher-Yates over `count` items, with any dice that has `below(n)`.
template <typename T, typename Dice>
void shuffle(T *items, size_t count, Dice &dice)
{
	for (size_t i = count; i > 1; i--) {
		const size_t j = (size_t)dice.below((uint32_t)i);
		if (j != i - 1) {
			T swap = items[i - 1];
			items[i - 1] = items[j];
			items[j] = swap;
		}
	}
}

}  // namespace snapshot_rows
