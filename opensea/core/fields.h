#pragma once

// Requires ArduinoJson 7, included by the caller before this header. Both firmwares already depend on
// it, and a host test includes it from the bootstrapped library directory.

#include <math.h>
#include <stdint.h>
#include <stdlib.h>

// Reading one field out of an OpenSea response, the way every parser in opensea/core/ does it.
namespace anchor_fields {

// A number that may have arrived as a string. `usd_price` is a string and `price_change_24h` a
// number in the live trending response, and OpenSea is moving money fields to strings over time.
// Anything that is neither is NaN rather than zero, so it formats as "--".
inline double numberOf(JsonVariantConst value)
{
	if (value.is<double>()) {
		return value.as<double>();
	}
	if (value.is<const char *>()) {
		const char *text = value.as<const char *>();
		if (text == nullptr || *text == '\0') {
			return NAN;
		}
		char *end = nullptr;
		const double parsed = strtod(text, &end);
		return end == text ? NAN : parsed;
	}
	return NAN;
}

// Whichever dialect answered. The live API speaks snake_case; anchor-service, whose model is
// apps/streamdeck/src/state/discovery.ts, speaks camelCase because the SDK camelises.
inline JsonVariantConst either(JsonObjectConst entry, const char *snake, const char *camel)
{
	JsonVariantConst value = entry[snake];
	return value.isNull() ? entry[camel] : value;
}

// A nesting limit, because the input is hostile until proven otherwise. The deepest thing any filter
// here reaches is envelope -> list -> row -> object -> value, so 6 is generous, and a payload built
// to blow the stack of a worker that also carries a TLS session is rejected as TooDeep.
constexpr uint8_t NESTING_LIMIT = 6;

// Parse `input` (a Stream on the device, a string in a host test) through `filter`. On failure `err`
// is ArduinoJson's own compiled-in message, never response bytes.
template <typename Input>
bool deserialize(JsonDocument &doc, Input &input, const JsonDocument &filter, const char **err,
                 uint8_t nesting = NESTING_LIMIT)
{
	const DeserializationError error = deserializeJson(
	    doc, input, DeserializationOption::Filter(filter), DeserializationOption::NestingLimit(nesting));
	if (error) {
		if (err != nullptr) {
			*err = error.c_str();
		}
		return false;
	}
	return true;
}

}  // namespace anchor_fields
