#pragma once

// Requires ArduinoJson 7, included by the caller before this header.

#include <math.h>
#include <stddef.h>
#include <stdio.h>
#include <string.h>

#include "../../platform/common/display_format.h"
#include "fields.h"
#include "models.h"

// The depth behind one token: who holds it and what just traded, read into display rows.
//
// The Cardputer was the only device that opened a token, so this lived in its standalone.cpp. It
// moved here so the next device to show a token's depth reads the same rows from the same response,
// and so a host test can run it over a recorded response (`fixtures_test.cpp`).
namespace anchor_detail {

// `0x1234..cdef`: 42 hex characters on a 240px screen is a smear, and the two ends are what differ.
//
// Two full stops rather than an ellipsis, because the Cardputer draws every string through
// `ui::asciify`, which drops U+2026 entirely, so "0x1234…cdef" would reach the glass as
// "0x1234cdef", a string that looks exactly like a whole short address and is not one.
inline void shortAddress(const char *address, char *out, size_t n)
{
	char safe[anchor_identity::ADDRESS_MAX];
	anchor_format::copyBounded(safe, sizeof(safe), address);
	const size_t length = strlen(safe);
	if (length <= 13) {
		snprintf(out, n, "%s", safe);
		return;
	}
	snprintf(out, n, "%.6s..%s", safe, safe + length - 4);
}

// /api/v2/chain/{chain}/token/{address}/holders, measured 2026-09-17:
// `{ holders: [{ quantity, percentage_held, usd_value, owner_address, owner_display_name }],
//    total_count, distribution: { total_holders, top_one_percent_concentration, health_score,
//    health_label }, next }`. Both dialects are kept, as for trending rows.
inline void fillHoldersFilter(JsonDocument &filter)
{
	JsonObject row = filter["holders"][0].to<JsonObject>();
	row["percentage_held"] = true;
	row["percentageHeld"] = true;
	row["usd_value"] = true;
	row["usdValue"] = true;
	row["owner_address"] = true;
	row["ownerAddress"] = true;
	row["owner_display_name"] = true;
	row["ownerDisplayName"] = true;
	filter["total_count"] = true;
	filter["totalCount"] = true;
	filter["distribution"]["health_label"] = true;
	filter["distribution"]["healthLabel"] = true;
}

// Holders into `rows`, at most `max`, and the summary beside them. A holder this unit cannot name is
// a row that says nothing, so it is dropped rather than drawn as a rank with a percentage and no
// owner. Returns how many rows were written.
inline size_t readHolders(const JsonDocument &doc, Holder *rows, size_t max, HoldersSummary &summary)
{
	using anchor_fields::either;
	using anchor_fields::numberOf;

	size_t count = 0;
	JsonArrayConst list = doc["holders"].as<JsonArrayConst>();
	for (JsonObjectConst entry : list) {
		if (rows == nullptr || count >= max) {
			break;
		}
		Holder &h = rows[count];
		memset(&h, 0, sizeof(h));
		const char *name = entry["owner_display_name"] | entry["ownerDisplayName"] | "";
		const char *owner = entry["owner_address"] | entry["ownerAddress"] | "";
		if (name[0] != '\0') {
			anchor_format::copyBounded(h.who, sizeof(h.who), name);
		} else {
			shortAddress(owner, h.who, sizeof(h.who));
		}
		if (h.who[0] == '\0') {
			continue;
		}
		anchor_format::formatShare(numberOf(either(entry, "percentage_held", "percentageHeld")), h.share,
		                           sizeof(h.share));
		anchor_format::formatBigUsd(numberOf(either(entry, "usd_value", "usdValue")), h.value,
		                            sizeof(h.value));
		count++;
	}

	const double total = numberOf(either(doc.as<JsonObjectConst>(), "total_count", "totalCount"));
	if (isfinite(total)) {
		snprintf(summary.totals, sizeof(summary.totals), "%.0f holders", total);
	} else {
		snprintf(summary.totals, sizeof(summary.totals), "--");
	}
	JsonObjectConst distribution = doc["distribution"].as<JsonObjectConst>();
	anchor_format::copyBounded(summary.health, sizeof(summary.health),
	                           distribution["health_label"] | distribution["healthLabel"] | "");
	return count;
}

// /api/v2/chain/{chain}/token/{address}/activity, measured 2026-09-17:
// `{ swap_events: [{ id, timestamp, sender_address, from_token: { address, chain, amount_token,
//    amount_usd, amount_native }, to_token: {...}, transaction_hash, user_op_hash, swap_protocol,
//    chain }], next }`.
inline void fillActivityFilter(JsonDocument &filter)
{
	JsonObject row = filter["swap_events"][0].to<JsonObject>();
	JsonObject fromToken = row["from_token"].to<JsonObject>();
	fromToken["address"] = true;
	fromToken["amount_usd"] = true;
	fromToken["amountUsd"] = true;
	row["to_token"]["address"] = true;
	filter["swapEvents"][0]["fromToken"]["address"] = true;
	filter["swapEvents"][0]["fromToken"]["amountUsd"] = true;
	filter["swapEvents"][0]["toToken"]["address"] = true;
}

// Swaps that involve `address` (the token that was opened), at most `max`.
//
// Neither side of a swap carries a symbol, so the useful half is whether the opened token was bought
// or sold, and what against. The dollar figure is `from_token.amount_usd`, the side
// `readTokenActivity` in apps/streamdeck/src/state/discovery.ts reads; the two sides of a swap were
// within a tenth of a percent of each other in every sampled event. An event naming the opened token
// on neither side is not an event about it and is dropped: a swap between two other tokens listed
// under this token's name is the same class of lie as a holder list under the wrong name.
inline size_t readActivity(const JsonDocument &doc, const char *address, Event *rows, size_t max)
{
	using anchor_fields::either;
	using anchor_fields::numberOf;

	JsonArrayConst list = doc["swap_events"].as<JsonArrayConst>();
	if (list.isNull()) {
		list = doc["swapEvents"].as<JsonArrayConst>();
	}
	size_t count = 0;
	for (JsonObjectConst entry : list) {
		if (rows == nullptr || count >= max) {
			break;
		}
		JsonObjectConst from = entry["from_token"].isNull() ? entry["fromToken"] : entry["from_token"];
		JsonObjectConst to = entry["to_token"].isNull() ? entry["toToken"] : entry["to_token"];
		char fromAddress[anchor_identity::ADDRESS_MAX];
		char toAddress[anchor_identity::ADDRESS_MAX];
		if (!anchor_identity::copyIdentity(fromAddress, sizeof(fromAddress), from["address"] | "") ||
		    !anchor_identity::copyIdentity(toAddress, sizeof(toAddress), to["address"] | "")) {
			continue;
		}

		Event &e = rows[count];
		memset(&e, 0, sizeof(e));
		if (anchor_identity::sameAddress(toAddress, address)) {
			e.buy = true;
			snprintf(e.side, sizeof(e.side), "BUY");
			shortAddress(fromAddress, e.counter, sizeof(e.counter));
		} else if (anchor_identity::sameAddress(fromAddress, address)) {
			e.buy = false;
			snprintf(e.side, sizeof(e.side), "SELL");
			shortAddress(toAddress, e.counter, sizeof(e.counter));
		} else {
			continue;
		}
		anchor_format::formatBigUsd(numberOf(either(from, "amount_usd", "amountUsd")), e.value,
		                            sizeof(e.value));
		count++;
	}
	return count;
}

}  // namespace anchor_detail
