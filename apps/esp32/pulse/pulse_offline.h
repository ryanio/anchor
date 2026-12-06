#ifndef ANCHOR_PULSE_OFFLINE_H
#define ANCHOR_PULSE_OFFLINE_H

#include <stddef.h>
#include <stdio.h>
#include <string.h>

#include "../../../opensea/core/snapshot.h"
#include "../../../platform/common/display_format.h"

/*
 * What the unit shows with no live list: the dated trending snapshot in `opensea/core/snapshot.h`.
 *
 * With no key, no Wi-Fi, a captive portal, or before the first fetch lands, Trending, the ambient
 * rotation and the Spin wheel show these rows instead of a warning card. Every screen that does says
 * "snapshot Dec 5" beside them, so nobody reads a recorded number as a live one, and the first live
 * list replaces them.
 *
 * The strings are formatted by `platform/common/display_format.h`, the same functions the live rows
 * go through (`opensea/core/trending_rows.h`), so a snapshot row and a live row for the same reading
 * print the same way. No LVGL here, so `host/offline.cpp` can check it.
 */
namespace pulse_offline {

/* "Dec 5" from "2026-12-05". Copies the input when it is not that shape. */
inline void formatDay(const char *iso, char *out, size_t n)
{
	static const char *const MONTHS[12] = {"Jan", "Feb", "Mar", "Apr", "May", "Jun",
	                                       "Jul", "Aug", "Sep", "Oct", "Nov", "Dec"};
	if (out == nullptr || n == 0) return;
	int year = 0, month = 0, day = 0;
	if (iso == nullptr || sscanf(iso, "%4d-%2d-%2d", &year, &month, &day) != 3 || month < 1 || month > 12 ||
	    day < 1 || day > 31) {
		anchor_format::copyBounded(out, n, iso == nullptr ? "" : iso);
		return;
	}
	snprintf(out, n, "%s %d", MONTHS[month - 1], day);
}

/* The snapshot's day, worded once: "Dec 5". */
inline const char *snapshotDay()
{
	static char day[12] = "";
	if (day[0] == '\0') formatDay(anchor_snapshot::SNAPSHOT_DATE, day, sizeof(day));
	return day;
}

/* One snapshot token as a screen holds it: the same fields and sizes as a live row. */
struct Row {
	const char *symbol;
	const char *name;
	const char *chain;
	const char *address;
	char price[16];
	char change[10];
	char volume[16];
	bool positive;
};

inline void formatRow(const anchor_snapshot::Token &token, Row &out)
{
	out.symbol = token.symbol;
	out.name = token.name;
	out.chain = token.chain;
	out.address = token.address;
	anchor_format::formatUsd(token.price, out.price, sizeof(out.price));
	anchor_format::formatPercent(token.change, out.change, sizeof(out.change));
	anchor_format::formatBigUsd(token.volume, out.volume, sizeof(out.volume));
	out.positive = token.change >= 0.0;
}

/* The first `max` snapshot rows, in trending order, formatted once and kept. */
inline size_t rows(const Row **out, size_t max)
{
	static Row table[anchor_snapshot::COUNT];
	static bool ready = false;
	if (!ready) {
		for (size_t i = 0; i < anchor_snapshot::COUNT; i++) formatRow(anchor_snapshot::TOKENS[i], table[i]);
		ready = true;
	}
	if (out != nullptr) *out = table;
	return max < anchor_snapshot::COUNT ? max : anchor_snapshot::COUNT;
}

}  // namespace pulse_offline

#endif /* ANCHOR_PULSE_OFFLINE_H */
