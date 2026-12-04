#pragma once

// Requires ArduinoJson 7, included by the caller before this header. Both firmwares already depend on
// it, and a host test includes it from the bootstrapped library directory.

#include <math.h>
#include <stddef.h>
#include <stdlib.h>
#include <string.h>

#include "../../platform/common/display_format.h"
#include "fields.h"
#include "models.h"

// Reading `/api/v2/tokens/trending` into display rows, the same way on both handhelds.
//
// Each firmware had its own copy of this loop, with the same field names, the same identity rule and
// the same formatters, and the ESP32's also accepted anchor-service's `{ "data": { "tokens" } }`
// envelope while the Cardputer's did not. The acceptance list asks for both devices to show the same
// values from the same response, which one reader guarantees and two only promise.
// `fixtures_test.cpp` runs it over a captured live response.
//
// Transport stays with each firmware: they fetch on different workers with different cancellation,
// and only hand this the parsed document or the body stream.
namespace anchor_trending {

// Read through the shared field helpers (fields.h) and the shared identity rule (token_identity.h).
using anchor_fields::either;
using anchor_fields::numberOf;
using anchor_identity::copyIdentity;

// The fields a row is read from, in both dialects: the live API speaks snake_case and anchor-service,
// whose model is apps/streamdeck/src/state/discovery.ts, speaks camelCase. A filter means every other
// field is walked and discarded as it streams past, so a payload never lands whole in RAM. A trending
// row carries fifteen fields (measured 2026-09-17); these are the seven a row is read from.
inline void fillRowFilter(JsonObject row)
{
	row["symbol"] = true;
	row["name"] = true;
	row["chain"] = true;
	row["address"] = true;
	row["usd_price"] = true;
	row["usdPrice"] = true;
	row["price_change_24h"] = true;
	row["priceChange24h"] = true;
	row["volume_24h"] = true;
	row["volume24h"] = true;
}

// A filter for both envelopes: the public API's `{ "tokens": [...] }` and anchor-service's
// `{ "data": { "tokens": [...] } }`.
inline void fillFilter(JsonDocument &filter)
{
	fillRowFilter(filter["tokens"][0].to<JsonObject>());
	fillRowFilter(filter["data"]["tokens"][0].to<JsonObject>());
}

// The row list from either envelope, or a null array when there is none.
inline JsonArrayConst tokenList(const JsonDocument &doc)
{
	JsonArrayConst list = doc["tokens"].as<JsonArrayConst>();
	if (list.isNull()) {
		list = doc["data"]["tokens"].as<JsonArrayConst>();
	}
	return list;
}

// Rows from a parsed list, formatted once. `Row` carries the same fixed-size fields as `Token`, and
// the sizes come from the type rather than from constants here. A row whose chain or address is
// missing or would not fit whole is dropped, and so is one with neither symbol nor name, because a
// row that cannot be identified or named is not a row. Writes at most `max` rows and returns how
// many.
template <typename Row>
size_t readRows(JsonArrayConst list, Row *out, size_t max)
{
	if (list.isNull() || out == nullptr) {
		return 0;
	}
	size_t count = 0;
	for (JsonObjectConst entry : list) {
		if (count >= max) {
			break;
		}
		Row &token = out[count];
		memset(&token, 0, sizeof(token));
		anchor_format::copyBounded(token.symbol, sizeof(token.symbol), entry["symbol"] | "");
		anchor_format::copyBounded(token.name, sizeof(token.name), entry["name"] | "");
		if (!copyIdentity(token.chain, sizeof(token.chain), entry["chain"] | "") ||
		    !copyIdentity(token.address, sizeof(token.address), entry["address"] | "")) {
			continue;
		}
		if (token.symbol[0] == '\0' && token.name[0] == '\0') {
			continue;
		}
		anchor_format::formatUsd(numberOf(either(entry, "usd_price", "usdPrice")), token.price,
		                         sizeof(token.price));
		anchor_format::formatBigUsd(numberOf(either(entry, "volume_24h", "volume24h")), token.volume,
		                            sizeof(token.volume));
		const double change = numberOf(either(entry, "price_change_24h", "priceChange24h"));
		anchor_format::formatPercent(change, token.change, sizeof(token.change));
		token.changePositive = isfinite(change) && change >= 0.0;
		count++;
	}
	return count;
}

// Rows from a parsed document, with the sentence both devices show when there are none. `err` is
// left alone when rows were read.
template <typename Row>
size_t readList(const JsonDocument &doc, Row *out, size_t max, const char **err)
{
	JsonArrayConst list = tokenList(doc);
	if (list.isNull()) {
		if (err != nullptr) *err = "no token list in the response";
		return 0;
	}
	const size_t count = readRows(list, out, max);
	if (count == 0 && err != nullptr) {
		*err = "the trending list came back empty";
	}
	return count;
}

// Parse and read a response, from a Stream on the device or a string in a host test. A parse
// failure leaves ArduinoJson's own compiled-in message in `err`, never response bytes.
template <typename Input, typename Row>
size_t parse(Input &input, Row *out, size_t max, const char **err)
{
	if (out == nullptr || max == 0) {
		if (err != nullptr) *err = "nowhere to put the result";
		return 0;
	}
	JsonDocument filter;
	fillFilter(filter);
	JsonDocument doc;
	if (!anchor_fields::deserialize(doc, input, filter, err)) {
		return 0;
	}
	return readList(doc, out, max, err);
}

}  // namespace anchor_trending
