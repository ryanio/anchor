#pragma once

// Requires ArduinoJson 7, included by the caller before this header.

#include <math.h>
#include <stddef.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>

#include "../../platform/common/display_format.h"
#include "fields.h"
#include "models.h"

// A portfolio across every configured wallet: one wallet's figures out of a response, the sum over
// all of them with how many answered, and the strings a screen draws.
//
// The ESP32 was the only device that read a portfolio, so this lived in its feed.cpp. It follows
// `combinePortfolio` in opensea/service/src/aggregate.ts rule for rule, and `fixtures_test.cpp` plus
// scripts/opensea-golden.test.ts hold the two to the same answer over the same recorded response:
//
//   1. Every wallet is read, and one that did not answer raises `configured` above `covered`
//      instead of vanishing ("8 of 9 wallets").
//   2. Money is summed as integers (micro-dollars), never through a float.
//   3. The percentage is derived from the summed move over what it moved from, never averaged
//      across wallets.
namespace anchor_portfolio {

// A portfolio nobody has fetched still renders as something, and "--" is the only honest something.
inline void clear(Portfolio &out)
{
	memset(&out, 0, sizeof(out));
	snprintf(out.total, sizeof(out.total), "--");
	snprintf(out.nftValue, sizeof(out.nftValue), "--");
	snprintf(out.change, sizeof(out.change), "--");
}

// The field names, measured against the live API on 2026-09-17 (`cf-cache-status: MISS`):
//
//     { "total_value_usd": "2191.42", "nft_value_usd": "71.48", "token_value_usd": "2119.94",
//       "pnl_absolute": "+57.79", "pnl_percentage": "+2.71", "timeframe": "DAY" }
//
// Every money field is a string and `pnl_absolute` carries an explicit `+`. The camelCase spellings
// are the service's, because the SDK camelises. `token_value_usd` is not read (it is total minus
// NFTs) and neither is `pnl_percentage`, which must not be averaged.
inline void fillFiguresFilter(JsonObject figures)
{
	figures["total_value_usd"] = true;
	figures["totalValueUsd"] = true;
	figures["net_worth_usd"] = true;
	figures["netWorthUsd"] = true;
	figures["nft_value_usd"] = true;
	figures["nftValueUsd"] = true;
	figures["pnl_absolute"] = true;
	figures["pnlAbsolute"] = true;
}

// Three shapes of the same figures: the live API answers flat, anchor-service wraps a `stats`
// object (under `data` in its envelope), and older responses put them under `portfolio`. `stats()`
// in aggregate.ts tries the same sequence.
inline void fillFilter(JsonDocument &filter)
{
	fillFiguresFilter(filter.to<JsonObject>());
	fillFiguresFilter(filter["stats"].to<JsonObject>());
	fillFiguresFilter(filter["portfolio"].to<JsonObject>());
	fillFiguresFilter(filter["data"]["stats"].to<JsonObject>());
}

// The first spelling that is present, as micro-dollars. Mirrors `pickDecimal` in aggregate.ts,
// including its rule that a number on the wire is as acceptable as a string. A JSON number is
// printed back to a decimal string and parsed by the same code as a string field, so one parser and
// one set of refusals stands in front of every figure that is summed.
inline bool pickMicros(JsonObjectConst source, const char *snake, const char *camel, int64_t *out)
{
	const char *keys[2] = {snake, camel};
	for (size_t k = 0; k < 2; k++) {
		JsonVariantConst value = source[keys[k]];
		if (value.isNull()) {
			continue;
		}
		if (value.is<const char *>()) {
			if (anchor_format::parseDecimalMicros(value.as<const char *>(), out)) {
				return true;
			}
			continue;
		}
		if (value.is<double>()) {
			const double raw = value.as<double>();
			if (!isfinite(raw) || raw > 9.0e12 || raw < -9.0e12) {
				continue;
			}
			char text[32];
			snprintf(text, sizeof(text), "%.6f", raw);
			if (anchor_format::parseDecimalMicros(text, out)) {
				return true;
			}
		}
	}
	return false;
}

// One wallet's figures out of a parsed response. A response that parses but carries no total is a
// failed read, not a wallet worth nothing: it belongs in the uncovered count.
inline bool readFigures(const JsonDocument &doc, Figures &out, const char **err)
{
	memset(&out, 0, sizeof(out));
	JsonObjectConst figures = doc["data"]["stats"].as<JsonObjectConst>();
	if (figures.isNull()) figures = doc["stats"].as<JsonObjectConst>();
	if (figures.isNull()) figures = doc["portfolio"].as<JsonObjectConst>();
	if (figures.isNull()) figures = doc.as<JsonObjectConst>();
	if (figures.isNull()) {
		if (err != nullptr) *err = "the portfolio response had no figures in it";
		return false;
	}

	out.haveTotal = pickMicros(figures, "total_value_usd", "totalValueUsd", &out.totalMicros) ||
	                pickMicros(figures, "net_worth_usd", "netWorthUsd", &out.totalMicros);
	out.haveNft = pickMicros(figures, "nft_value_usd", "nftValueUsd", &out.nftMicros);
	out.havePnl = pickMicros(figures, "pnl_absolute", "pnlAbsolute", &out.pnlMicros);
	if (!out.haveTotal) {
		if (err != nullptr) *err = "the portfolio response had no total in it";
		return false;
	}
	return true;
}

// Parse and read one response, from a Stream on the device or a string in a host test.
template <typename Input>
bool parseFigures(Input &input, Figures &out, const char **err)
{
	memset(&out, 0, sizeof(out));
	JsonDocument filter;
	fillFilter(filter);
	JsonDocument doc;
	if (!anchor_fields::deserialize(doc, input, filter, err)) {
		return false;
	}
	return readFigures(doc, out, err);
}

// The running sum over every wallet asked about.
//
// `add` for a wallet that answered, `miss` for one that did not. Overflow is a failed pass rather
// than a clamped total, so `add` returns false and the caller stops: nothing renders a number this
// arithmetic could not hold.
struct Sum {
	int64_t total = 0;
	int64_t nft = 0;
	int64_t pnl = 0;
	bool haveTotal = false;
	bool haveNft = false;
	bool havePnl = false;
	size_t covered = 0;
	size_t configured = 0;

	explicit Sum(size_t configuredWallets) : configured(configuredWallets) {}

	bool add(const Figures &figures)
	{
		if (figures.haveTotal && !anchor_format::addMicros(total, figures.totalMicros, &total)) {
			return false;
		}
		if (figures.haveNft && !anchor_format::addMicros(nft, figures.nftMicros, &nft)) {
			return false;
		}
		if (figures.havePnl && !anchor_format::addMicros(pnl, figures.pnlMicros, &pnl)) {
			return false;
		}
		haveTotal = haveTotal || figures.haveTotal;
		haveNft = haveNft || figures.haveNft;
		havePnl = havePnl || figures.havePnl;
		covered++;
		return true;
	}
};

// The strings a screen draws, from a finished sum.
//
// The percentage is the one figure allowed through a double, and that is `percentageOf`'s own choice
// in aggregate.ts: it is a ratio for display, not a sum, and the dollars it is computed from were
// never floats. `start = end - change`, `pct = change / start`. A portfolio that started at nothing
// has no percentage and renders "--" rather than a fabricated zero.
inline void format(const Sum &sum, Portfolio &out)
{
	clear(out);
	out.covered = sum.covered;
	out.configured = sum.configured;
	if (sum.haveTotal) anchor_format::formatUsdMicros(sum.total, out.total, sizeof(out.total));
	if (sum.haveNft) anchor_format::formatUsdMicros(sum.nft, out.nftValue, sizeof(out.nftValue));
	if (sum.haveTotal && sum.havePnl) {
		const double moved = (double)sum.pnl / 1000000.0;
		const double finished = (double)sum.total / 1000000.0;
		const double started = finished - moved;
		if (started != 0.0 && isfinite(started)) {
			const double pct = (moved / started) * 100.0;
			anchor_format::formatPercent(pct, out.change, sizeof(out.change));
			out.haveChange = isfinite(pct);
			out.changePositive = pct >= 0.0;
		}
	}
}

}  // namespace anchor_portfolio
