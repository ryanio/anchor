/* Checks happen inside assert(), so an NDEBUG build would test nothing. */
#undef NDEBUG

#include <ArduinoJson.h>

#include "account.h"
#include "endpoints.h"
#include "portfolio.h"
#include "token_detail.h"
#include "trending_rows.h"
#include "wallets.h"

#include <cassert>
#include <cstdio>
#include <cstring>
#include <fstream>
#include <sstream>
#include <string>

/*
 * The OpenSea core over recorded responses: what both handhelds display, from the same bytes.
 *
 *   fixtures_test <opensea/fixtures>
 *
 * Both devices hold these exact types (`standalone::Token` and `feed::Token` are both
 * `anchor_trending::Token`) and fill them with these exact readers, so a row read here is the row
 * either unit draws. The asserts pin the headline values. Stdout is a JSON document of every display
 * value plus the raw figure each was formatted from, which scripts/firmware-host.test.ts compares to
 * opensea/fixtures/golden.json, and scripts/opensea-golden.test.ts holds the TypeScript readers to
 * the raw figures in that same file. A change to either side that the other did not make fails CI.
 */

namespace {

std::string slurp(const std::string &path)
{
	std::ifstream in(path);
	assert(in.good());
	std::stringstream buffer;
	buffer << in.rdbuf();
	return buffer.str();
}

/* A JSON string literal. Display values are printable ASCII by construction (copyBounded), so only
 * the quote and the backslash need escaping; anything else would be a bug worth an assert. */
std::string quote(const char *text)
{
	std::string out = "\"";
	for (const char *c = text; *c != '\0'; c++) {
		assert(*c >= 0x20 && *c <= 0x7E);
		if (*c == '"' || *c == '\\') out += '\\';
		out += *c;
	}
	return out + "\"";
}

std::string number(double value)
{
	char text[40];
	snprintf(text, sizeof(text), "%.17g", value);
	return text;
}

/* Micro-dollars as the shortest decimal string, "4382.84", which is how the service's
 * `sumDecimals` would write the same sum once trailing zeros are dropped. */
std::string decimal(int64_t micros)
{
	const bool negative = micros < 0;
	const uint64_t magnitude = negative ? (uint64_t)(-(micros + 1)) + 1u : (uint64_t)micros;
	char text[48];
	snprintf(text, sizeof(text), "%s%llu.%06llu", negative ? "-" : "",
	         (unsigned long long)(magnitude / 1000000u), (unsigned long long)(magnitude % 1000000u));
	std::string out = text;
	while (out.back() == '0') out.pop_back();
	if (out.back() == '.') out.pop_back();
	return out;
}

const char *boolean(bool value) { return value ? "true" : "false"; }

void endpoints()
{
	char url[anchor_endpoints::URL_MAX];
	/* The exact strings the firmware sent before these were shared. */
	assert(anchor_endpoints::trendingTokens(url, sizeof(url), 8));
	assert(strcmp(url, "https://api.opensea.io/api/v2/tokens/trending?limit=8") == 0);
	assert(anchor_endpoints::tokenHolders(url, sizeof(url), "solana",
	                                      "6GmAFSYs4gk3FDao5FzzySQpPZaWsa4rUJHacpMpUNgx", 10));
	assert(strcmp(url, "https://api.opensea.io/api/v2/chain/solana/token/"
	                   "6GmAFSYs4gk3FDao5FzzySQpPZaWsa4rUJHacpMpUNgx/holders?limit=10") == 0);
	assert(anchor_endpoints::tokenActivity(url, sizeof(url), "arbitrum_nova", "0xAbC123", 10));
	assert(strcmp(url, "https://api.opensea.io/api/v2/chain/arbitrum_nova/token/0xAbC123/"
	                   "activity?limit=10") == 0);
	assert(anchor_endpoints::accountPortfolio(url, sizeof(url),
	                                          "0x0000000000000000000000000000000000000001"));
	assert(strcmp(url, "https://api.opensea.io/api/v2/account/"
	                   "0x0000000000000000000000000000000000000001/portfolio?timeframe=DAY") == 0);
	assert(anchor_endpoints::account(url, sizeof(url), "name.eth"));
	assert(strcmp(url, "https://api.opensea.io/api/v2/accounts/name.eth") == 0);

	/* A segment off the network that would reach another route is refused, never encoded, and the
	 * buffer is left empty rather than holding a partial path. */
	assert(!anchor_endpoints::tokenHolders(url, sizeof(url), "../../account/0xryan", "0xabc", 10));
	assert(url[0] == '\0');
	assert(!anchor_endpoints::tokenActivity(url, sizeof(url), "solana", "abc?limit=500", 10));
	assert(!anchor_endpoints::tokenHolders(url, sizeof(url), "", "0xabc", 10));
	assert(!anchor_endpoints::accountPortfolio(url, sizeof(url), "0x12/../../tokens/trending"));
	assert(!anchor_endpoints::accountPortfolio(url, sizeof(url), "0xshort"));
	assert(!anchor_endpoints::account(url, sizeof(url), "../account"));
	assert(!anchor_endpoints::account(url, sizeof(url), "a..b"));
	assert(!anchor_endpoints::account(url, sizeof(url), ".eth"));
	assert(!anchor_endpoints::account(url, sizeof(url), "name/x"));
	/* A URL that does not fit is no URL. */
	char small[24];
	assert(!anchor_endpoints::trendingTokens(small, sizeof(small), 8));
	assert(small[0] == '\0');
}

void wallets()
{
	anchor_wallets::Config config{};
	/* Any separator a person pastes, junk that is not an address skipped rather than counted. */
	anchor_wallets::split(config, " 0x0000000000000000000000000000000000000001,\n"
	                              "not-an-address\t0x0000000000000000000000000000000000000002 ");
	assert(config.asked == 2 && config.configured == 2);
	assert(strcmp(config.values[1], "0x0000000000000000000000000000000000000002") == 0);

	/* Past the cap, `configured` keeps counting so the screen says "12 of 14". */
	std::string many;
	for (int i = 0; i < 14; i++) {
		char address[48];
		snprintf(address, sizeof(address), "0x%040d,", i);
		many += address;
	}
	anchor_wallets::split(config, many.c_str());
	assert(config.asked == anchor_wallets::MAX_WALLETS);
	assert(config.configured == 14);

	anchor_wallets::Config other{};
	anchor_wallets::split(other, many.c_str());
	assert(anchor_wallets::same(config, other));
	anchor_wallets::split(other, "");
	assert(other.asked == 0 && other.configured == 0 && !anchor_wallets::same(config, other));
}

void account()
{
	JsonDocument filter;
	anchor_account::fillFilter(filter);
	const char *err = nullptr;
	char address[65];

	JsonDocument doc;
	const char *found = R"({"address":"0x0000000000000000000000000000000000000001","username":"x"})";
	assert(anchor_fields::deserialize(doc, found, filter, &err, anchor_account::NESTING_LIMIT));
	assert(anchor_account::readAddress(doc, address, sizeof(address), &err));
	assert(strcmp(address, "0x0000000000000000000000000000000000000001") == 0);

	/* An address that could not be put back into a portfolio URL is not an address. */
	const char *hostile = R"({"address":"0x00/../../tokens/trending?limit=100000000"})";
	assert(anchor_fields::deserialize(doc, hostile, filter, &err, anchor_account::NESTING_LIMIT));
	assert(!anchor_account::readAddress(doc, address, sizeof(address), &err));
	assert(strcmp(err, "the account had no usable address") == 0);
}

}  // namespace

int main(int argc, char **argv)
{
	assert(argc == 2);
	const std::string dir = argv[1];

	endpoints();
	wallets();
	account();

	std::string out = "{\n";

	/* ---------------------------------------------------------------- trending */
	const std::string trendingText = slurp(dir + "/trending-2026-09-23.json");
	anchor_trending::Token rows[anchor_trending::MAX_TOKENS];
	const char *err = nullptr;
	const char *trendingInput = trendingText.c_str();
	const size_t rowCount = anchor_trending::parse(trendingInput, rows, anchor_trending::MAX_TOKENS, &err);
	assert(rowCount == 8);
	assert(strcmp(rows[0].symbol, "STONK") == 0);
	assert(strcmp(rows[0].price, "$0.3510") == 0);
	assert(strcmp(rows[0].change, "+0.07%") == 0 && rows[0].changePositive);
	assert(strcmp(rows[0].volume, "$15.6M") == 0);
	assert(strcmp(rows[1].price, "$0.00661") == 0);

	JsonDocument trendingRaw;
	assert(!deserializeJson(trendingRaw, trendingText));
	out += "  \"trending\": {\n    \"source\": \"trending-2026-09-23.json\",\n    \"rows\": [\n";
	for (size_t i = 0; i < rowCount; i++) {
		JsonObjectConst raw = trendingRaw["tokens"][i];
		out += "      {\"symbol\": " + quote(rows[i].symbol) + ", \"name\": " + quote(rows[i].name) +
		       ", \"chain\": " + quote(rows[i].chain) + ", \"address\": " + quote(rows[i].address) +
		       ", \"price\": " + quote(rows[i].price) + ", \"change\": " + quote(rows[i].change) +
		       ", \"changePositive\": " + boolean(rows[i].changePositive) +
		       ", \"volume\": " + quote(rows[i].volume) + ", \"raw\": {\"usdPrice\": " +
		       number(anchor_fields::numberOf(raw["usd_price"])) +
		       ", \"priceChange24h\": " + number(anchor_fields::numberOf(raw["price_change_24h"])) +
		       ", \"volume24h\": " + number(anchor_fields::numberOf(raw["volume_24h"])) + "}}" +
		       (i + 1 < rowCount ? ",\n" : "\n");
	}
	out += "    ]\n  },\n";

	/* The token both detail fixtures were recorded for: the first trending row. */
	const char *chain = rows[0].chain;
	const char *tokenAddress = rows[0].address;

	/* ---------------------------------------------------------------- holders */
	const std::string holdersText = slurp(dir + "/holders-2026-12-04.json");
	JsonDocument holdersFilter;
	anchor_detail::fillHoldersFilter(holdersFilter);
	JsonDocument holdersDoc;
	const char *holdersInput = holdersText.c_str();
	assert(anchor_fields::deserialize(holdersDoc, holdersInput, holdersFilter, &err));
	anchor_detail::Holder holders[anchor_detail::MAX_HOLDERS];
	anchor_detail::HoldersSummary summary{};
	const size_t holderCount =
	    anchor_detail::readHolders(holdersDoc, holders, anchor_detail::MAX_HOLDERS, summary);
	assert(holderCount == 10);
	assert(strcmp(holders[0].who, "Beqv6d..qeit") == 0);
	assert(strcmp(holders[0].share, "5.83%") == 0);
	assert(strcmp(holders[0].value, "$1.8M") == 0);
	assert(strcmp(summary.totals, "120836 holders") == 0);
	assert(strcmp(summary.health, "STRONG") == 0);

	JsonDocument holdersRaw;
	assert(!deserializeJson(holdersRaw, holdersText));
	out += "  \"holders\": {\n    \"source\": \"holders-2026-12-04.json\",\n    \"token\": {\"chain\": " +
	       quote(chain) + ", \"address\": " + quote(tokenAddress) + "},\n    \"totals\": " +
	       quote(summary.totals) + ",\n    \"health\": " + quote(summary.health) +
	       ",\n    \"raw\": {\"totalCount\": " + number(anchor_fields::numberOf(holdersRaw["total_count"])) +
	       ", \"healthLabel\": " + quote(holdersRaw["distribution"]["health_label"] | "") +
	       "},\n    \"rows\": [\n";
	for (size_t i = 0; i < holderCount; i++) {
		JsonObjectConst raw = holdersRaw["holders"][i];
		out += "      {\"who\": " + quote(holders[i].who) + ", \"share\": " + quote(holders[i].share) +
		       ", \"value\": " + quote(holders[i].value) +
		       ", \"raw\": {\"ownerAddress\": " + quote(raw["owner_address"] | "") +
		       ", \"percentageHeld\": " + number(anchor_fields::numberOf(raw["percentage_held"])) +
		       ", \"usdValue\": " + number(anchor_fields::numberOf(raw["usd_value"])) + "}}" +
		       (i + 1 < holderCount ? ",\n" : "\n");
	}
	out += "    ]\n  },\n";

	/* ---------------------------------------------------------------- activity */
	const std::string activityText = slurp(dir + "/activity-2026-12-04.json");
	JsonDocument activityFilter;
	anchor_detail::fillActivityFilter(activityFilter);
	JsonDocument activityDoc;
	const char *activityInput = activityText.c_str();
	assert(anchor_fields::deserialize(activityDoc, activityInput, activityFilter, &err));
	anchor_detail::Event events[anchor_detail::MAX_EVENTS];
	const size_t eventCount =
	    anchor_detail::readActivity(activityDoc, tokenAddress, events, anchor_detail::MAX_EVENTS);
	assert(eventCount > 0);
	/* The first recorded swap sold the opened token for USDC. */
	assert(strcmp(events[0].side, "SELL") == 0 && !events[0].buy);
	assert(strcmp(events[0].counter, "EPjFWd..Dt1v") == 0);
	assert(strcmp(events[0].value, "$32.41") == 0);
	/* Asked about a token on neither side of any swap, nothing is listed under its name. */
	anchor_detail::Event none[anchor_detail::MAX_EVENTS];
	assert(anchor_detail::readActivity(activityDoc, "SomeOtherMint1111111111111111111111111111111",
	                                   none, anchor_detail::MAX_EVENTS) == 0);

	JsonDocument activityRaw;
	assert(!deserializeJson(activityRaw, activityText));
	out += "  \"activity\": {\n    \"source\": \"activity-2026-12-04.json\",\n    \"rows\": [\n";
	size_t written = 0;
	for (JsonObjectConst raw : activityRaw["swap_events"].as<JsonArrayConst>()) {
		if (written >= eventCount) break;
		const char *from = raw["from_token"]["address"] | "";
		const char *to = raw["to_token"]["address"] | "";
		if (!anchor_identity::sameAddress(from, tokenAddress) &&
		    !anchor_identity::sameAddress(to, tokenAddress)) {
			continue;
		}
		const anchor_detail::Event &e = events[written];
		out += "      {\"side\": " + quote(e.side) + ", \"counter\": " + quote(e.counter) +
		       ", \"value\": " + quote(e.value) + ", \"buy\": " + boolean(e.buy) +
		       ", \"raw\": {\"amountUsd\": " +
		       number(anchor_fields::numberOf(raw["from_token"]["amount_usd"])) + "}}";
		written++;
		out += written < eventCount ? ",\n" : "\n";
	}
	assert(written == eventCount);
	out += "    ]\n  },\n";

	/* ---------------------------------------------------------------- portfolio */
	/* Three configured wallets: two answered with the recorded response and one did not. The total
	 * covers two and says so. */
	const std::string portfolioText = slurp(dir + "/portfolio-2026-09-17.json");
	anchor_portfolio::Sum sum(3);
	for (int i = 0; i < 2; i++) {
		anchor_portfolio::Figures figures{};
		const char *input = portfolioText.c_str();
		assert(anchor_portfolio::parseFigures(input, figures, &err));
		assert(figures.totalMicros == 2191420000LL && figures.pnlMicros == 57790000LL);
		assert(sum.add(figures));
	}
	anchor_portfolio::Portfolio portfolio{};
	anchor_portfolio::format(sum, portfolio);
	/* Whole dollars from $1,000, the same rule as usd() in apps/streamdeck/src/panel.ts. */
	assert(strcmp(portfolio.total, "$4,383") == 0);
	assert(strcmp(portfolio.nftValue, "$142.96") == 0);
	assert(strcmp(portfolio.change, "+2.71%") == 0 && portfolio.changePositive && portfolio.haveChange);
	assert(portfolio.covered == 2 && portfolio.configured == 3);

	/* A response with no total is a wallet the answer is missing, not a wallet worth nothing. */
	anchor_portfolio::Figures empty{};
	const char *noTotal = R"({"nft_value_usd":"1.00"})";
	assert(!anchor_portfolio::parseFigures(noTotal, empty, &err));
	assert(strcmp(err, "the portfolio response had no total in it") == 0);
	/* Overflow fails the pass rather than wrapping. */
	anchor_portfolio::Sum huge(2);
	anchor_portfolio::Figures big{};
	big.haveTotal = true;
	big.totalMicros = INT64_MAX - 1;
	assert(huge.add(big));
	assert(!huge.add(big));

	std::string pct = portfolio.change;
	assert(!pct.empty() && pct.back() == '%');
	pct.pop_back();
	out += "  \"portfolio\": {\n    \"sources\": [\"portfolio-2026-09-17.json\", "
	       "\"portfolio-2026-09-17.json\", null],\n    \"display\": {\"total\": " +
	       quote(portfolio.total) + ", \"nftValue\": " + quote(portfolio.nftValue) +
	       ", \"change\": " + quote(portfolio.change) +
	       ", \"changePositive\": " + boolean(portfolio.changePositive) +
	       ", \"covered\": " + std::to_string(portfolio.covered) +
	       ", \"configured\": " + std::to_string(portfolio.configured) +
	       "},\n    \"decimal\": {\"totalValueUsd\": " + quote(decimal(sum.total).c_str()) +
	       ", \"nftValueUsd\": " + quote(decimal(sum.nft).c_str()) +
	       ", \"pnlAbsolute\": " + quote(decimal(sum.pnl).c_str()) +
	       ", \"pnlPercentage\": " + quote(pct.c_str()) + "}\n  }\n";

	out += "}\n";
	fputs(out.c_str(), stdout);
	return 0;
}
