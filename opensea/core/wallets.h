#pragma once

#include <stddef.h>
#include <string.h>

#include "endpoints.h"

// The addresses a portfolio reads, as a configured list.
//
// An address is configuration, not a secret (AGENTS.md): what it holds is on a public chain and a
// read-only key reads it. The list stays a list, because a wallet-scoped read means every wallet and
// a total that silently covers one of nine is this project's worst failure. The ESP32 was the only
// device with a list; this moved here from its feed.cpp unchanged so the next device reads the same
// list the same way.
namespace anchor_wallets {

// How many addresses one unit will read. Twelve because the linked-wallet list that produced this
// project's worst bug had nine in it, and a ceiling under the real number would be the same bug with
// a new cause. Each one costs a request per poll, so this is a budget as much as an array bound.
constexpr size_t MAX_WALLETS = 12;
constexpr size_t ADDRESS_MAX = 64;

struct Config {
	char values[MAX_WALLETS][ADDRESS_MAX + 1];
	// Addresses this unit will ask about, at most MAX_WALLETS.
	size_t asked;
	// Every plausible address in the list, including any past MAX_WALLETS, so a list of fourteen
	// renders "12 of 14" rather than a total that quietly covers twelve.
	size_t configured;
};

// Split a configured list into addresses. Commas, spaces, tabs and newlines all separate, because a
// list somebody typed or pasted comes with whatever whitespace came with it. Something that is not
// an address at all (see `anchor_endpoints::walletAddressSafe`) is not counted as a wallet the answer
// is missing: it is not a wallet.
inline void split(Config &config, const char *list)
{
	memset(config.values, 0, sizeof(config.values));
	config.asked = 0;
	config.configured = 0;
	if (list == nullptr) return;
	size_t i = 0;
	while (list[i] != '\0') {
		while (list[i] == ',' || list[i] == ' ' || list[i] == '\n' || list[i] == '\r' ||
		       list[i] == '\t') {
			i++;
		}
		const size_t start = i;
		while (list[i] != '\0' && list[i] != ',' && list[i] != ' ' && list[i] != '\n' &&
		       list[i] != '\r' && list[i] != '\t') {
			i++;
		}
		const size_t length = i - start;
		if (length == 0) continue;
		if (!anchor_endpoints::walletAddressSafe(list + start, length)) continue;
		config.configured++;
		if (config.asked < MAX_WALLETS) {
			memcpy(config.values[config.asked], list + start, length);
			config.values[config.asked][length] = '\0';
			config.asked++;
		}
	}
}

inline bool same(const Config &left, const Config &right)
{
	return left.asked == right.asked && left.configured == right.configured &&
	       memcmp(left.values, right.values, sizeof(left.values)) == 0;
}

}  // namespace anchor_wallets
