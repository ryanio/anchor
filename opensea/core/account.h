#pragma once

// Requires ArduinoJson 7, included by the caller before this header.

#include <stddef.h>
#include <stdio.h>
#include <string.h>

#include "endpoints.h"
#include "fields.h"

// `/api/v2/accounts/{address_or_username}`: what somebody typed, resolved to an address.
//
// Only `address` is read, through a filter, and it is kept only if it could be put back into a
// portfolio URL. Moved from the ESP32's feed.cpp, where the Wallets screen uses it.
namespace anchor_account {

// The response is flat and the filter keeps one field, so nesting deeper than this is hostile.
constexpr uint8_t NESTING_LIMIT = 4;

inline void fillFilter(JsonDocument &filter)
{
	filter["address"] = true;
}

// The address out of a parsed account, into `out`. False, with a compiled-in sentence, when there is
// no address a portfolio request could use.
inline bool readAddress(const JsonDocument &doc, char *out, size_t n, const char **err)
{
	const char *found = doc["address"] | "";
	if (!anchor_endpoints::walletAddressSafe(found, strlen(found))) {
		if (err != nullptr) *err = "the account had no usable address";
		return false;
	}
	snprintf(out, n, "%s", found);
	return true;
}

}  // namespace anchor_account
