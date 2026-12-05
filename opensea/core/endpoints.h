#pragma once

#include <stddef.h>
#include <stdio.h>
#include <string.h>

// Every OpenSea URL either handheld requests, built in one place.
//
// None of these paths is written from memory. Each was copied from the firmware that already called
// it, and each of those was read out of `@opensea/api-types` (generated from OpenSea's OpenAPI spec)
// and then called with a real key before anything was written against it:
//
//   /api/v2/tokens/trending                          get_trending_tokens, 2026-09-17
//   /api/v2/chain/{chain}/token/{address}/holders    get_token_holders, 2026-09-17
//   /api/v2/chain/{chain}/token/{address}/activity   get_token_activity, 2026-09-17
//   /api/v2/account/{address}/portfolio              portfolioStats in @opensea/sdk, 2026-09-17
//   /api/v2/accounts/{address_or_username}           the Wallets screen's lookup, 2026-09-26
//
// The Cardputer held the first three and the ESP32 the trending URL plus the last two, each as its
// own string constant beside its own segment check. A path segment is also where a string off the
// network becomes a request this unit never meant to make, so every builder here checks its
// segments with an allowlist and refuses rather than encodes: a segment that would need
// percent-encoding is not a chain, an address or a username. `docs/upstream.md` records the opposite
// hazard (encoding a segment twice), which this sidesteps by never encoding at all.
//
// Each builder writes a whole URL or nothing. False means an unsafe segment or a URL that does not
// fit `n`, and `out` is left empty, so a caller can never send a truncated path.
namespace anchor_endpoints {

constexpr const char *ORIGIN = "https://api.opensea.io";

// The longest URL any builder here produces with the identity bounds in token_identity.h is well
// under this, and both devices size their URL buffers to it.
constexpr size_t URL_MAX = 160;

// The longest username or ENS name the accounts lookup accepts.
constexpr size_t ACCOUNT_QUERY_MAX = 48;

// A chain or token address about to become a path segment.
//
// The alphabet is allowed rather than the dangerous characters denied: an EVM address is `0x` and
// hex, a Solana mint is base58, and every chain identifier in the live response is lower case letters
// and `_` (`ethereum`, `solana`, `robinhood`, `arbitrum_nova`). A `chain` of "../../account/0xryan"
// is refused. This is the Cardputer's `urlSafe`, moved here unchanged.
inline bool segmentSafe(const char *text)
{
	if (text == nullptr || *text == '\0') {
		return false;
	}
	for (size_t i = 0; text[i] != '\0'; i++) {
		const char c = text[i];
		const bool ok = (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9') ||
		                c == '_' || c == '-';
		if (!ok) {
			return false;
		}
	}
	return true;
}

// A wallet address that may be read as a portfolio: 26 to 64 letters and digits and nothing else,
// which covers a 42-character `0x` EVM address and a base58 Solana one and excludes every character
// that means something to a URL. This is the ESP32's `addressLooksSane`, moved here unchanged, and
// the rule `splitWallets` in wallets.h uses to decide what counts as a configured wallet.
inline bool walletAddressSafe(const char *text, size_t length)
{
	if (text == nullptr || length < 26 || length > 64) {
		return false;
	}
	for (size_t i = 0; i < length; i++) {
		const char c = text[i];
		const bool alnum = (c >= '0' && c <= '9') || (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z');
		if (!alnum) {
			return false;
		}
	}
	return true;
}

// Whether `text` may be sent to the accounts endpoint as a path segment.
//
// Letters, digits, `_`, `-` and `.`: enough for any OpenSea username and any ENS name, and nothing
// that means something in a URL. `..` is refused outright, and so is a leading or trailing dot, so a
// query can never climb out of `/accounts/`. This is the ESP32's `pulse_wallets::querySane`, moved
// here unchanged.
inline bool accountQuerySafe(const char *text)
{
	if (text == nullptr) {
		return false;
	}
	const size_t length = strlen(text);
	if (length < 2 || length > ACCOUNT_QUERY_MAX) {
		return false;
	}
	if (text[0] == '.' || text[length - 1] == '.' || strstr(text, "..") != nullptr) {
		return false;
	}
	for (size_t i = 0; i < length; i++) {
		const char c = text[i];
		const bool ok = (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9') ||
		                c == '_' || c == '-' || c == '.';
		if (!ok) {
			return false;
		}
	}
	return true;
}

namespace detail {

// A URL that did not fit is no URL at all.
inline bool fits(char *out, size_t n, int written)
{
	if (written < 0 || (size_t)written >= n) {
		out[0] = '\0';
		return false;
	}
	return true;
}

inline bool refuse(char *out, size_t n)
{
	if (out != nullptr && n > 0) {
		out[0] = '\0';
	}
	return false;
}

}  // namespace detail

// `limit` is the number of rows the caller will keep: asking for rows a device throws away is
// somebody else's bandwidth and this unit's heap.
inline bool trendingTokens(char *out, size_t n, unsigned limit)
{
	if (out == nullptr || n == 0) {
		return false;
	}
	return detail::fits(out, n, snprintf(out, n, "%s/api/v2/tokens/trending?limit=%u", ORIGIN, limit));
}

// A token's own holders and swaps are scoped to its chain. They are emphatically not
// `/tokens/{address}/holders`, which is anchor-service's route; opensea/service/src/opensea.ts turns
// that into the chain-scoped path below.
inline bool tokenHolders(char *out, size_t n, const char *chain, const char *address, unsigned limit)
{
	if (out == nullptr || n == 0 || !segmentSafe(chain) || !segmentSafe(address)) {
		return detail::refuse(out, n);
	}
	return detail::fits(out, n,
	                    snprintf(out, n, "%s/api/v2/chain/%s/token/%s/holders?limit=%u", ORIGIN, chain,
	                             address, limit));
}

inline bool tokenActivity(char *out, size_t n, const char *chain, const char *address, unsigned limit)
{
	if (out == nullptr || n == 0 || !segmentSafe(chain) || !segmentSafe(address)) {
		return detail::refuse(out, n);
	}
	return detail::fits(out, n,
	                    snprintf(out, n, "%s/api/v2/chain/%s/token/%s/activity?limit=%u", ORIGIN, chain,
	                             address, limit));
}

// `timeframe=DAY` is not decoration. It pins what the 24h figure means rather than trusting a server
// default, and `docs/upstream.md` entry 7 records the bare route answering 500 for a large account and
// 200 for the same account once any query parameter is present. A `chains` filter would also dodge
// the 500 and would make the total cover some chains rather than all of them, so it is not sent.
inline bool accountPortfolio(char *out, size_t n, const char *address)
{
	if (out == nullptr || n == 0 || address == nullptr || !walletAddressSafe(address, strlen(address))) {
		return detail::refuse(out, n);
	}
	return detail::fits(out, n,
	                    snprintf(out, n, "%s/api/v2/account/%s/portfolio?timeframe=DAY", ORIGIN, address));
}

// Resolves an OpenSea username, or an ENS name attached to an OpenSea profile, to its address. A 404
// means there is no such account.
inline bool account(char *out, size_t n, const char *query)
{
	if (out == nullptr || n == 0 || !accountQuerySafe(query)) {
		return detail::refuse(out, n);
	}
	return detail::fits(out, n, snprintf(out, n, "%s/api/v2/accounts/%s", ORIGIN, query));
}

}  // namespace anchor_endpoints
