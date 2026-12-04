#include "standalone.h"

#include "../../../platform/common/display_format.h"

#include <Arduino.h>
#include <ArduinoJson.h>
#include <HTTPClient.h>
#include <M5Cardputer.h>
#include <WiFiClientSecure.h>
#include <freertos/FreeRTOS.h>
#include <freertos/task.h>

#include <math.h>
#include <stdlib.h>
#include <string.h>

#include "../../../opensea/core/trending_rows.h"
#include "bounded_read.h"

#include "net.h"

#if __has_include("secrets.h")
#include "secrets.h"
#endif

// See standalone.h for what this is. Everything that touches the network is gated on
// OPENSEA_API_KEY being compiled in, at both the definition and the call site — a checkout with no
// src/secrets.h builds and runs exactly as before this file existed, radio included:
// `profile::network()` still brings WiFi up (flint's spine, not this file), but nothing here ever
// makes a request without a key to send, and `state()` answers `Disabled` with a sentence rather
// than leaving a screen blank.
namespace standalone {

Token tokens[MAX_TOKENS];
size_t tokenCount = 0;

namespace {

// ------------------------------------------------------------------ untrusted bytes

// Untrusted bytes, copied for drawing: common/display_format.h. The Cardputer may print, because its
// host link is a different port from its log, but it still never prints a response string.
using anchor_format::copyBounded;

// A string that is about to become a path segment of a URL, which is a different and stricter
// question from whether it is safe to draw.
//
// `chain` and `address` both come out of a trending row and both go into
// /api/v2/chain/{chain}/token/{address}/holders. A `chain` of "../../account/0xryan" would be a
// request this unit never meant to make, so the alphabet is allowed rather than the dangerous
// characters denied: an EVM address is `0x` and hex, a Solana mint is base58, and every chain
// identifier in the live response is lower case letters (`ethereum`, `solana`, `robinhood`, and
// `arbitrum_nova` in the SDK's own list). Anything else and the row simply has no depth to open,
// which is a screen that says so rather than a request built out of somebody else's string.
bool urlSafe(const char *text)
{
	if (text == nullptr || *text == '\0') {
		return false;
	}
	for (size_t i = 0; text[i] != '\0'; i++) {
		const char c = text[i];
		const bool ok = (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') ||
		                (c >= '0' && c <= '9') || c == '_' || c == '-';
		if (!ok) {
			return false;
		}
	}
	return true;
}

// ------------------------------------------------------------------ formatting

// Money, formatted once at fetch time with the ESP32's exact rules: common/display_format.h.
using anchor_format::formatBigUsd;
using anchor_format::formatPercent;
using anchor_format::formatShare;
using anchor_format::formatUsd;

// `0x1234..cdef`: 42 hex characters on a 240px screen is a smear, and the two ends are what differ.
//
// Two full stops rather than the ellipsis `panel.ts`'s `shortAddress` uses, and that is not a
// stylistic choice. Every string this module hands over is drawn through `ui::asciify`, which
// *drops* U+2026 entirely (src/ui.cpp folds the middle dot, the quotes and the dashes and steps over
// everything else) — so "0x1234…cdef" would reach the glass as "0x1234cdef", a string that looks
// exactly like a whole short address and is not one. The elision has to survive in ASCII or it is
// not an elision.
void shortAddress(const char *address, char *out, size_t n)
{
	char safe[ADDRESS_MAX];
	copyBounded(safe, sizeof(safe), address);
	const size_t length = strlen(safe);
	if (length <= 13) {
		snprintf(out, n, "%s", safe);
		return;
	}
	snprintf(out, n, "%.6s..%s", safe, safe + length - 4);
}

// ------------------------------------------------------------------ published state

Detail detailStore;

bool everSucceeded = false;
uint32_t fetchedAt = 0;
// A join to the saved network has failed since the unit was last online. Sticky until it is online
// again, because between retries the network layer flips back to Joining every few seconds and a
// sentence that followed it would flicker.
bool joinFailing = false;
// Which network the failure was for. Every join retry advances the network revision, so clearing
// the flag on a revision change put "joining the saved network" back on the strip for most of each
// retry cycle. It clears when the unit gets online, or when a different network is chosen.
char failedSsid[33] = "";
uint32_t lastAttempt = 0;
bool listFailed = false;
const char *listReason = nullptr;
bool listFetching = false;
bool detailOpen = false;
bool viewActive = false;
uint32_t networkRevision = 0;

// When the last depth request went out. What is still *owed* is not tracked separately: a facet
// whose status is `Fetching` is the request that has not happened yet, which is one fact in one
// place rather than two that can disagree about which token is being asked about.
uint32_t lastRequest = 0;

#ifdef OPENSEA_API_KEY

enum class RequestKind : uint8_t { Trending, Holders, Activity };

struct RequestJob {
	RequestKind kind;
	anchor_request::Gate::Ticket ticket;
	uint32_t networkRevision;
	char chain[CHAIN_MAX];
	char address[ADDRESS_MAX];
};

struct RequestResult {
	RequestKind kind;
	bool ok;
	const char *reason;
	uint32_t networkRevision;
	Token tokenRows[MAX_TOKENS];
	size_t count;
	Detail detail;
	// Diagnostics for the health line, carried back with the result so no second lock is needed:
	// the worker's stack high-water mark in bytes, and the HTTP status of the request it just made.
	uint32_t stackFree;
	int httpCode;
};

// Written only on the worker, by `request()`, and copied into the result the worker publishes.
int requestCode = 0;
// Loop-owned copies of the diagnostics above, and when the last health line went out.
uint32_t workerStackFree = 0;
int lastHttpCode = 0;
uint32_t lastHealth = 0;

// One slot includes both a running request and an unread completion. The worker owns its immutable
// job copy and all staging memory. Only tick() applies a consumed result to tokens/detailStore.
portMUX_TYPE publicationLock = portMUX_INITIALIZER_UNLOCKED;
RequestPublication<RequestResult> publication;
RequestJob pendingJob{};
TaskHandle_t worker = nullptr;
bool workerUnavailable = false;

constexpr uint32_t WORKER_STACK_BYTES = 12288;
// How often `reportHealth()` prints while Anchor is browsing.
constexpr uint32_t HEALTH_MS = 60000;
constexpr UBaseType_t WORKER_PRIORITY = 1;
constexpr BaseType_t WORKER_CORE = 0;

// ------------------------------------------------------------------ the endpoints

// Three URLs, and not one of them written from memory.
//
// AGENTS.md: "Never write an endpoint path from memory or by pattern-matching other routes. Two were
// wrong in this repo within a single afternoon." So each of these was read out of
// `@opensea/api-types` — generated from OpenSea's OpenAPI spec, the package AGENTS.md names as
// endpoint truth — in `opensea/service/node_modules/@opensea/api-types/dist/index.d.ts`, and then *called*
// with a real key on 2026-09-17 before anything here was written against it:
//
//   /api/v2/tokens/trending                                  paths, and get_trending_tokens
//   /api/v2/chain/{chain}/token/{address}/holders            paths, and get_token_holders
//   /api/v2/chain/{chain}/token/{address}/activity           paths, and get_token_activity
//
// The middle two are emphatically *not* `/tokens/{address}/holders`, which is what
// `apps/streamdeck/src/state/discovery.ts` calls: that is anchor-service's own route, which
// `opensea/service/src/opensea.ts` then turns into the chain-scoped path above. A device reading the host's
// model of an API instead of the API is how this repository got `token_balances_by_account`.
//
// The measurement, in the form AGENTS.md asks for — what would have falsified it: each call was made
// with a unique `_cb` query parameter to defeat the CDN cache that once served a warmed path to an
// unauthenticated probe, and each answered `200` with `cf-cache-status: MISS`, meaning the origin
// judged the key. The same trending URL without the key answered `401`. A control that cannot be
// made to fail is not evidence.
constexpr const char *TRENDING_URL = "https://api.opensea.io/api/v2/tokens/trending?limit=8";

// Trending tokens do not move faster than a radio budget is worth spending, and flint's docs/RULES.md
// poll-window rule is not negotiable. A failure backs off less than a success, because a unit that
// just joined a network wants its first screen.
constexpr uint32_t POLL_MS = 60000;
constexpr uint32_t RETRY_MS = 15000;
// Between the holders request and the activity request behind one opened row. Long enough that the
// two do not arrive as one four-second stall, short enough that Tab reaches a populated Activity
// facet before anybody wonders.
constexpr uint32_t DETAIL_GAP_MS = 400;

constexpr uint32_t CONNECT_TIMEOUT_MS = 8000;
constexpr uint32_t READ_TIMEOUT_MS = 8000;
constexpr uint8_t HANDSHAKE_TIMEOUT_S = 15;
// The per-read timeout above is insufficient against a peer that sends one byte before each expiry.
// This is an absolute budget for consuming and parsing the body after GET has returned. HTTPClient
// does not expose a portable DNS cancellation hook, so DNS and TLS remain bounded by their library
// phase timeouts rather than by one claimed whole-request deadline.
constexpr uint32_t BODY_BUDGET_MS = 10000;

// A ceiling on what this unit will read. The filters below mean most of a payload is walked and
// discarded as it streams rather than allocated, but the fields a filter *keeps* are allocated, and
// a response with an 8MB `name` in it would be kept. The largest real body measured here is the
// 8-row trending list at about 6KB; 64KB is ten times the largest of the three and small enough that
// reading one cannot exhaust a heap with a TLS session already in it. It is checked against
// Content-Length when there is one, and `BoundedBodyStream` counts bytes as they arrive, which is
// the check that always applies. A missing length used to be refused, on the belief that
// `useHTTP10(true)` guarantees one; from 2026-09-26 Cloudflare served `/tokens/trending` over
// HTTP/1.0 with no length, running to the close, and the trending list stopped loading.
constexpr int MAX_RESPONSE_BYTES = 64 * 1024;

// Compiled-in sentences only — never an HTTP body, never a header, never a token name.
const char *reasonForHttp(int code)
{
	if (code == 401 || code == 403) {
		return "OpenSea refused this unit's key";
	}
	if (code == 404) {
		return "OpenSea does not know that token";
	}
	if (code == 429) {
		return "rate limited by OpenSea";
	}
	if (code >= 500) {
		return "OpenSea returned a server error";
	}
	if (code < 0) {
		return "could not reach api.opensea.io";
	}
	return "OpenSea returned an unexpected status";
}

// Numbers that may arrive as strings, and fields in either dialect: common/trending_rows.h, where the
// measurements behind both are recorded.
using anchor_trending::either;
using anchor_trending::numberOf;



// ------------------------------------------------------------------ one request

bool requestWanted(anchor_request::Gate::Ticket ticket)
{
	bool wanted = false;
	portENTER_CRITICAL(&publicationLock);
	wanted = publication.current(ticket);
	portEXIT_CRITICAL(&publicationLock);
	return wanted;
}

// A Stream view that refuses a body after its absolute budget or as soon as the loop task cancels
// interest. It never closes the socket: TLS and HTTP objects are worker-owned and unwind on the same
// worker that created them.
//
// `readBytes` is overridden because it is the one method ArduinoJson calls (ArduinoStreamReader.hpp
// reads even a single character through it), and the inherited one waits in Stream::timedRead, a
// loop that never yields. A cancelled request made `read()` answer -1 at once and that loop spun on
// it for the whole 8 s READ_TIMEOUT_MS, which the 5 s task watchdog on core 0 turned into a reboot.
// Closing a token before its holders arrived was enough. bounded_read.h has the replacement loop and
// host/bounded_read.cpp tests it.
class BoundedBodyStream : public Stream {
public:
	BoundedBodyStream(Stream &source, anchor_request::Gate::Ticket ticket)
	    : source(source), ticket(ticket), started(millis())
	{
		setTimeout(READ_TIMEOUT_MS);
	}

	int available() override
	{
		if (!allowed()) {
			return 0;
		}
		const int ready = source.available();
		const int left = MAX_RESPONSE_BYTES - (int)bytesRead;
		return ready < left ? ready : left;
	}
	int read() override
	{
		if (!allowed()) {
			return -1;
		}
		const int byte = source.read();
		if (byte >= 0) {
			bytesRead++;
		}
		return byte;
	}
	using Stream::readBytes;
	size_t readBytes(char *buffer, size_t length) override
	{
		return anchor_body::readBounded(
		    buffer, length, READ_TIMEOUT_MS, [this] { return allowed(); },
		    [this] { return read(); }, [] { return (uint32_t)millis(); },
		    [] { vTaskDelay(1); });
	}
	int peek() override { return allowed() ? source.peek() : -1; }
	void flush() override { source.flush(); }
	size_t write(uint8_t byte) override
	{
		(void)byte;
		return 0;
	}
	bool expired() const { return millis() - started >= BODY_BUDGET_MS; }
	bool cancelled() const { return !requestWanted(ticket); }
	bool overflowed() const { return bytesRead >= (size_t)MAX_RESPONSE_BYTES; }

private:
	Stream &source;
	anchor_request::Gate::Ticket ticket;
	uint32_t started;
	size_t bytesRead = 0;

	bool allowed() const { return !expired() && !cancelled() && !overflowed(); }
};

// Everything blocking in this module happens here on the persistent worker task. Connect, handshake
// and read retain their phase timeouts, the body has an absolute budget, and cancellation is checked
// before and after GET plus on every body read.
bool request(const char *url, JsonDocument &filter, JsonDocument &doc,
             anchor_request::Gate::Ticket ticket, const char *&err)
{
	if (!requestWanted(ticket)) {
		err = "the request was cancelled";
		return false;
	}
	WiFiClientSecure client;
	client.setCACert(net::caBundle());
	client.setHandshakeTimeout(HANDSHAKE_TIMEOUT_S);
	client.setTimeout(READ_TIMEOUT_MS / 1000);

	HTTPClient http;
	if (!http.begin(client, url)) {
		err = "could not open the request";
		return false;
	}
	http.setConnectTimeout(CONNECT_TIMEOUT_MS);
	http.setTimeout(READ_TIMEOUT_MS);
	http.setFollowRedirects(HTTPC_STRICT_FOLLOW_REDIRECTS);
	http.setRedirectLimit(3);
	// HTTP/1.0, matching net.cpp's own reasoning: over 1.1 the server may chunk, and
	// deserializeJson reading straight off the stream chokes on the chunk framing. It also
	// guarantees the Content-Length the size check below depends on.
	http.useHTTP10(true);
	http.addHeader("Accept", "application/json");
	http.addHeader("X-API-KEY", OPENSEA_API_KEY);

	const int code = http.GET();
	requestCode = code;
	if (!requestWanted(ticket)) {
		err = "the request was cancelled";
		http.end();
		return false;
	}
	if (code != HTTP_CODE_OK) {
		Serial.printf("standalone: HTTP %d\n", code);
		err = reasonForHttp(code);
		http.end();
		return false;
	}

	if (http.getSize() > MAX_RESPONSE_BYTES) {
		err = "the response is larger than this unit will read";
		http.end();
		return false;
	}

	// A nesting limit, because the input is hostile until proven otherwise. The deepest thing any
	// filter here reaches is list -> row -> object -> value, so 6 is generous, and a payload built to
	// blow the stack is rejected as TooDeep rather than parsed.
	BoundedBodyStream body(http.getStream(), ticket);
	const DeserializationError parsed =
	    deserializeJson(doc, body, DeserializationOption::Filter(filter),
	                    DeserializationOption::NestingLimit(6));
	http.end();
	if (body.cancelled()) {
		err = "the request was cancelled";
		return false;
	}
	if (body.overflowed()) {
		err = "the response is larger than this unit will read";
		return false;
	}
	if (body.expired()) {
		err = "the response took too long to read";
		return false;
	}
	if (parsed) {
		// `DeserializationError::c_str()` is a compiled-in string table, never response bytes.
		Serial.printf("standalone: parse failed, %s\n", parsed.c_str());
		err = "the response would not parse";
		return false;
	}
	return true;
}

// ------------------------------------------------------------------ trending

bool fetchTrending(const RequestJob &job, RequestResult &result)
{
	// Keep only the seven fields a row is read from, in either dialect and either envelope. A trending
	// row carries fifteen (measured 2026-09-17: address, chain, name, symbol, image_url, usd_price,
	// decimals, opensea_url, market_cap_usd, volume_24h, price_change_24h, holders_count,
	// is_verified, created_at, genesis_date) and a filter means the rest are walked and discarded as
	// they stream past rather than allocated, so the payload never lands whole in RAM.
	JsonDocument filter;
	anchor_trending::fillFilter(filter);

	JsonDocument doc;
	const char *err = nullptr;
	if (!request(TRENDING_URL, filter, doc, job.ticket, err)) {
		result.reason = err;
		return false;
	}

	JsonArrayConst list = anchor_trending::tokenList(doc);
	if (list.isNull()) {
		result.reason = "no token list in the response";
		return false;
	}

	// Parsed into a staging table and copied over in one go, so a draw that lands mid parse sees the
	// previous list whole rather than one token's symbol against another's price. The reader is shared
	// with the ESP32 (common/trending_rows.h), so both devices read one response into the same rows.
	memset(result.tokenRows, 0, sizeof(result.tokenRows));
	const size_t count = anchor_trending::readRows(list, result.tokenRows, MAX_TOKENS);
	if (count == 0) {
		result.reason = "the trending list came back empty";
		return false;
	}
	result.count = count;
	return true;
}

// ------------------------------------------------------------------ depth

// /api/v2/chain/{chain}/token/{address}/holders, measured 2026-09-17:
// `{ holders: [{ quantity, percentage_held, usd_value, owner_address, owner_display_name }],
//    total_count, distribution: { total_holders, top_one_percent_concentration, health_score,
//    health_label }, next }`. `owner_display_name` was null on every holder in the sample, so the
// shortened address is the ordinary case here rather than a fallback nobody hits.
bool fetchHolders(const RequestJob &job, RequestResult &result)
{
	char url[160];
	snprintf(url, sizeof(url), "https://api.opensea.io/api/v2/chain/%s/token/%s/holders?limit=%u",
	         job.chain, job.address, (unsigned)MAX_HOLDERS);

	JsonDocument filter;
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

	JsonDocument doc;
	const char *err = nullptr;
	if (!request(url, filter, doc, job.ticket, err)) {
		result.reason = err;
		return false;
	}
	Detail &staging = result.detail;

	JsonArrayConst list = doc["holders"].as<JsonArrayConst>();
	size_t count = 0;
	for (JsonObjectConst entry : list) {
		if (count >= MAX_HOLDERS) {
			break;
		}
		Holder &h = staging.holderRows[count];
		memset(&h, 0, sizeof(h));
		const char *name = entry["owner_display_name"] | entry["ownerDisplayName"] | "";
		const char *owner = entry["owner_address"] | entry["ownerAddress"] | "";
		if (name[0] != '\0') {
			copyBounded(h.who, sizeof(h.who), name);
		} else {
			shortAddress(owner, h.who, sizeof(h.who));
		}
		// A holder this unit cannot name is a row that says nothing, so it is dropped rather than
		// drawn as a rank with a percentage and no owner.
		if (h.who[0] == '\0') {
			continue;
		}
		formatShare(numberOf(either(entry, "percentage_held", "percentageHeld")), h.share,
		            sizeof(h.share));
		formatBigUsd(numberOf(either(entry, "usd_value", "usdValue")), h.value, sizeof(h.value));
		count++;
	}
	staging.holderCount = count;

	const double total = numberOf(either(doc.as<JsonObjectConst>(), "total_count", "totalCount"));
	if (isfinite(total)) {
		snprintf(staging.totals, sizeof(staging.totals), "%.0f holders", total);
	} else {
		snprintf(staging.totals, sizeof(staging.totals), "--");
	}
	JsonObjectConst distribution = doc["distribution"].as<JsonObjectConst>();
	copyBounded(staging.health, sizeof(staging.health),
	            distribution["health_label"] | distribution["healthLabel"] | "");

	staging.holders = count == 0 ? State{Status::Online, "no holders came back for this token"}
	                             : State{Status::Online, "up to date"};
	return true;
}

// /api/v2/chain/{chain}/token/{address}/activity, measured 2026-09-17:
// `{ swap_events: [{ id, timestamp, sender_address, from_token: { address, chain, amount_token,
//    amount_usd, amount_native }, to_token: {...}, transaction_hash, user_op_hash, swap_protocol,
//    chain }], next }`.
//
// Neither side of a swap carries a symbol — confirmed in the live response and already recorded in
// `state/discovery.ts`'s `readTokenActivity` — so the host draws `0xabcd… -> 0x1234…`, two elided
// addresses and no way to tell which of them is the thing you opened. On a 240px row that is
// unreadable twice over. This device knows which token it asked about, so it says the useful half
// instead: whether that token was bought or sold, and what against. The dollar figure is
// `from_token.amount_usd`, which is the side `readTokenActivity` reads, and the two sides of a swap
// were within a tenth of a percent of each other in every sampled event.
bool fetchActivity(const RequestJob &job, RequestResult &result)
{
	char url[160];
	snprintf(url, sizeof(url), "https://api.opensea.io/api/v2/chain/%s/token/%s/activity?limit=%u",
	         job.chain, job.address, (unsigned)MAX_EVENTS);

	JsonDocument filter;
	JsonObject row = filter["swap_events"][0].to<JsonObject>();
	JsonObject fromToken = row["from_token"].to<JsonObject>();
	fromToken["address"] = true;
	fromToken["amount_usd"] = true;
	fromToken["amountUsd"] = true;
	row["to_token"]["address"] = true;
	filter["swapEvents"][0]["fromToken"]["address"] = true;
	filter["swapEvents"][0]["fromToken"]["amountUsd"] = true;
	filter["swapEvents"][0]["toToken"]["address"] = true;

	JsonDocument doc;
	const char *err = nullptr;
	if (!request(url, filter, doc, job.ticket, err)) {
		result.reason = err;
		return false;
	}
	Detail &staging = result.detail;

	JsonArrayConst list = doc["swap_events"].as<JsonArrayConst>();
	if (list.isNull()) {
		list = doc["swapEvents"].as<JsonArrayConst>();
	}
	size_t count = 0;
	for (JsonObjectConst entry : list) {
		if (count >= MAX_EVENTS) {
			break;
		}
		JsonObjectConst from =
		    entry["from_token"].isNull() ? entry["fromToken"] : entry["from_token"];
		JsonObjectConst to = entry["to_token"].isNull() ? entry["toToken"] : entry["to_token"];
		char fromAddress[ADDRESS_MAX];
		char toAddress[ADDRESS_MAX];
		if (!copyTokenIdentity(fromAddress, sizeof(fromAddress), from["address"] | "") ||
		    !copyTokenIdentity(toAddress, sizeof(toAddress), to["address"] | "")) {
			continue;
		}

		Event &e = staging.eventRows[count];
		memset(&e, 0, sizeof(e));
		// Which side the opened token is on decides the word. An event naming it on neither side is
		// not an event about it, so it is dropped: a swap between two other tokens listed under this
		// token's name is the same class of lie as a holder list under the wrong name.
		if (sameAddress(toAddress, job.address)) {
			e.buy = true;
			snprintf(e.side, sizeof(e.side), "BUY");
			shortAddress(fromAddress, e.counter, sizeof(e.counter));
		} else if (sameAddress(fromAddress, job.address)) {
			e.buy = false;
			snprintf(e.side, sizeof(e.side), "SELL");
			shortAddress(toAddress, e.counter, sizeof(e.counter));
		} else {
			continue;
		}
		formatBigUsd(numberOf(either(from, "amount_usd", "amountUsd")), e.value, sizeof(e.value));
		count++;
	}
	staging.eventCount = count;
	staging.activity = count == 0 ? State{Status::Online, "no swaps came back for this token"}
	                              : State{Status::Online, "up to date"};
	return true;
}

// Is there depth still to ask for, and is it time to ask? Reads state and nothing else.
bool detailDue()
{
	if (!detailOpen || detailStore.address[0] == '\0') {
		return false;
	}
	if (detailStore.holders.status != Status::Fetching &&
	    detailStore.activity.status != Status::Fetching) {
		return false;  // both landed, or neither can be asked for
	}
	const uint32_t now = millis();
	return lastRequest == 0 || now - lastRequest >= DETAIL_GAP_MS;
}

bool trendingDue()
{
	const uint32_t now = millis();
	// A failure backs off less than a success: a unit that just joined a network wants its first
	// screen, and a unit that is up to date does not want the radio.
	const uint32_t interval = listFailed ? RETRY_MS : POLL_MS;
	return lastAttempt == 0 || now - lastAttempt >= interval;
}

void cancelRequest(bool detailOnly = false)
{
	portENTER_CRITICAL(&publicationLock);
	if (!detailOnly || (publication.current(pendingJob.ticket) &&
	                    pendingJob.kind != RequestKind::Trending)) {
		publication.cancel();
	}
	portEXIT_CRITICAL(&publicationLock);
}

bool startRequest(RequestKind kind, const char *chain = nullptr, const char *address = nullptr)
{
	if (worker == nullptr) {
		return false;
	}
	anchor_request::Gate::Ticket ticket = 0;
	portENTER_CRITICAL(&publicationLock);
	ticket = publication.start();
	if (ticket != 0) {
		memset(&pendingJob, 0, sizeof(pendingJob));
		pendingJob.kind = kind;
		pendingJob.ticket = ticket;
		pendingJob.networkRevision = networkRevision;
		if (chain != nullptr) {
			snprintf(pendingJob.chain, sizeof(pendingJob.chain), "%s", chain);
		}
		if (address != nullptr) {
			snprintf(pendingJob.address, sizeof(pendingJob.address), "%s", address);
		}
	}
	portEXIT_CRITICAL(&publicationLock);
	if (ticket == 0) {
		return false;
	}
	xTaskNotifyGive(worker);
	return true;
}

void workerTask(void *)
{
	for (;;) {
		ulTaskNotifyTake(pdTRUE, portMAX_DELAY);

		RequestJob job{};
		bool wanted = false;
		portENTER_CRITICAL(&publicationLock);
		job = pendingJob;
		wanted = publication.current(job.ticket);
		portEXIT_CRITICAL(&publicationLock);

		RequestResult result{};
		requestCode = 0;
		result.kind = job.kind;
		result.networkRevision = job.networkRevision;
		copyBounded(result.detail.chain, sizeof(result.detail.chain), job.chain);
		copyBounded(result.detail.address, sizeof(result.detail.address), job.address);
		if (wanted) {
			switch (job.kind) {
			case RequestKind::Trending:
				result.ok = fetchTrending(job, result);
				break;
			case RequestKind::Holders:
				result.ok = fetchHolders(job, result);
				break;
			case RequestKind::Activity:
				result.ok = fetchActivity(job, result);
				break;
			}
		}

		result.httpCode = requestCode;
		result.stackFree = (uint32_t)uxTaskGetStackHighWaterMark(nullptr);

		portENTER_CRITICAL(&publicationLock);
		publication.complete(job.ticket, result);
		portEXIT_CRITICAL(&publicationLock);
	}
}

void applyResult(const RequestResult &result)
{
	// Before the revision check, because a stale result still measured the worker's stack.
	workerStackFree = result.stackFree;
	lastHttpCode = result.httpCode;
	// A reconnect can retain the same SSID while replacing the underlying network session. Results
	// from that earlier session are discarded before they can reach loop-owned display state.
	if (result.networkRevision != networkRevision) {
		return;
	}
	if (result.kind == RequestKind::Trending) {
		listFetching = false;
		if (!result.ok) {
			listFailed = true;
			listReason = result.reason != nullptr ? result.reason : "the fetch failed";
			return;
		}
		memcpy(tokens, result.tokenRows, sizeof(tokens));
		tokenCount = result.count;
		everSucceeded = true;
		fetchedAt = millis();
		listFailed = false;
		listReason = nullptr;
		return;
	}

	// Generation validity is necessary but identity remains an independent safety check. A result for
	// one chain/address is never published beneath another token's name.
	if (!detailOpen || !sameTokenIdentity(detailStore.chain, detailStore.address,
	                                      result.detail.chain, result.detail.address)) {
		return;
	}
	if (result.kind == RequestKind::Holders) {
		if (!result.ok) {
			detailStore.holders = {Status::Failed,
			                       result.reason != nullptr ? result.reason : "the fetch failed"};
			return;
		}
		memcpy(detailStore.holderRows, result.detail.holderRows, sizeof(detailStore.holderRows));
		detailStore.holderCount = result.detail.holderCount;
		memcpy(detailStore.totals, result.detail.totals, sizeof(detailStore.totals));
		memcpy(detailStore.health, result.detail.health, sizeof(detailStore.health));
		detailStore.holders = result.detail.holders;
		return;
	}
	if (!result.ok) {
		detailStore.activity = {Status::Failed,
		                        result.reason != nullptr ? result.reason : "the fetch failed"};
		return;
	}
	memcpy(detailStore.eventRows, result.detail.eventRows, sizeof(detailStore.eventRows));
	detailStore.eventCount = result.detail.eventCount;
	detailStore.activity = result.detail.activity;
}

void consumeResult()
{
	RequestResult result{};
	bool ready = false;
	portENTER_CRITICAL(&publicationLock);
	ready = publication.consume(result);
	portEXIT_CRITICAL(&publicationLock);
	if (ready) {
		applyResult(result);
	}
}

void ensureWorker()
{
	if (worker != nullptr || workerUnavailable) {
		return;
	}
	if (xTaskCreatePinnedToCore(workerTask, "anchor-open-sea", WORKER_STACK_BYTES, nullptr,
	                            WORKER_PRIORITY, &worker, WORKER_CORE) != pdPASS) {
		worker = nullptr;
		workerUnavailable = true;
		listFailed = true;
		listReason = "could not start background requests";
	}
}

#endif  // OPENSEA_API_KEY

}  // namespace

void enter()
{
#ifdef OPENSEA_API_KEY
	viewActive = true;
	networkRevision = net::revision();
	ensureWorker();
#endif
}

void leave()
{
#ifdef OPENSEA_API_KEY
	viewActive = false;
	detailOpen = false;
	listFetching = false;
	cancelRequest();
#endif
}

#ifdef OPENSEA_API_KEY
const char *statusName(Status status)
{
	switch (status) {
	case Status::Disabled:
		return "disabled";
	case Status::NoCredentials:
		return "no-wifi";
	case Status::Joining:
		return "joining";
	case Status::Online:
		return "online";
	case Status::Fetching:
		return "fetching";
	case Status::Failed:
		return "failed";
	}
	return "unknown";
}

// One line a minute on Serial while Anchor is browsing, for endurance and battery runs: the same idea
// as the ESP32's, so a long capture shows when a unit stopped and what its memory did before then.
// Integers and fixed words only, never text from a response.
void reportHealth()
{
	const uint32_t now = millis();
	if (lastHealth != 0 && now - lastHealth < HEALTH_MS) {
		return;
	}
	lastHealth = now == 0 ? 1 : now;
	uint32_t at = 0;
	const bool dated = everSucceeded && listFetchedAt(at);
	Serial.printf("anchor-cardputer: health up=%lus heap=%u largest=%u heap_min=%u "
	              "worker_stack_min=%lu http=%d trending=%s rows=%u list_age=%lds battery=%d%%%s\n",
	              (unsigned long)(now / 1000u), (unsigned)ESP.getFreeHeap(),
	              (unsigned)ESP.getMaxAllocHeap(), (unsigned)ESP.getMinFreeHeap(),
	              (unsigned long)workerStackFree, lastHttpCode, statusName(state().status),
	              (unsigned)tokenCount, dated ? (long)((now - at) / 1000u) : -1L,
	              (int)M5.Power.getBatteryLevel(),
	              M5.Power.isCharging() == m5::Power_Class::is_charging ? " charging" : "");
}
#endif

void tick()
{
#ifdef OPENSEA_API_KEY
	if (!viewActive) {
		return;
	}
	reportHealth();
	if (net::online()) {
		joinFailing = false;
	} else if (net::state() == net::Wifi::Failed) {
		joinFailing = true;
		snprintf(failedSsid, sizeof(failedSsid), "%s", net::ssid());
	}
	if (joinFailing && strcmp(net::ssid(), failedSsid) != 0) {
		joinFailing = false;
	}
	const uint32_t revision = net::revision();
	if (revision != networkRevision) {
		networkRevision = revision;
		listFetching = false;
		lastAttempt = 0;
		lastRequest = 0;
		cancelRequest();
	}
	if (!net::haveCredentials() || !net::online()) {
		listFetching = false;
		cancelRequest();
		return;
	}
	consumeResult();
	if (worker == nullptr) {
		return;
	}

	bool busy = false;
	portENTER_CRITICAL(&publicationLock);
	busy = publication.busy();
	portEXIT_CRITICAL(&publicationLock);
	if (busy) {
		return;
	}

	if (detailDue()) {
		lastRequest = millis() == 0 ? 1 : millis();
		// Holders first, because it is the facet Tab reaches first.
		if (detailStore.holders.status == Status::Fetching) {
			startRequest(RequestKind::Holders, detailStore.chain, detailStore.address);
		} else {
			startRequest(RequestKind::Activity, detailStore.chain, detailStore.address);
		}
		return;
	}
	if (!trendingDue()) {
		return;
	}
	lastAttempt = millis() == 0 ? 1 : millis();
	if (startRequest(RequestKind::Trending)) {
		listFetching = true;
	}
#endif
}

State state()
{
#ifndef OPENSEA_API_KEY
	// Not "no data": no key, and therefore never any data, however long somebody waits. The two
	// look identical on a blank screen and are completely different things to be told.
	return {Status::Disabled, "no OpenSea key in this build"};
#else
	if (!net::haveCredentials()) {
		// Named because it is the one state a person holding the unit can fix, and flint's own Setup
		// view is in this build for exactly that (platformio.ini says why).
		return {Status::NoCredentials, "no wi-fi yet: open Setup to join one"};
	}
	if (!net::online()) {
		// Said once a join has actually failed, which is almost always a network that is not in
		// range: a phone hotspot that is off, or a unit carried away from where it was set up. Setup
		// is where somebody holding it picks another. Short, because with rows on screen the strip
		// leads with their age and leaves this 23 characters once that age reaches "stale, 59m ago".
		return {Status::Joining,
		        joinFailing ? "Wi-Fi not found: Setup" : "joining the saved network"};
	}
	if (listFetching) {
		return {Status::Fetching, "asking OpenSea what is trending"};
	}
	if (listFailed) {
		return {Status::Failed, listReason != nullptr ? listReason : "the last fetch failed"};
	}
	return {Status::Online, everSucceeded ? "live from OpenSea" : "waiting for the first fetch"};
#endif
}

bool listFetchedAt(uint32_t &at)
{
	if (!everSucceeded) {
		return false;
	}
	at = fetchedAt;
	return true;
}

void openDetail(size_t index)
{
	if (index >= tokenCount) {
		return;
	}
	const Token &t = tokens[index];
	// Already open and already fetched: stepping Tab through three facets is not three requests, and
	// backing out to the list and opening the same row again is free.
	if (detailIsForToken(detailStore, t)) {
		detailOpen = true;
		if (detailStore.holders.status == Status::Fetching ||
		    detailStore.activity.status == Status::Fetching) {
			lastRequest = 0;
		}
		return;
	}
	// A second identity supersedes unfinished depth for the first. The worker keeps ownership of its
	// transport until it unwinds, and the generation gate prevents that completion from publishing.
#ifdef OPENSEA_API_KEY
	cancelRequest(true);
#endif

	memset(&detailStore, 0, sizeof(detailStore));
	copyBounded(detailStore.address, sizeof(detailStore.address), t.address);
	copyBounded(detailStore.chain, sizeof(detailStore.chain), t.chain);

	// The one place a row's own strings become a URL. `urlSafe` is what stands between a chain name
	// off the network and a path this unit never meant to request — see its comment. A row that
	// fails it still opens: Overview draws from the row itself and needs no request at all, and the
	// other two facets say plainly that there is nothing to ask for rather than showing a spinner
	// forever.
	if (!urlSafe(t.chain) || !urlSafe(t.address)) {
		detailOpen = true;
		detailStore.holders = {Status::Failed, "this token's address is not one we can ask about"};
		detailStore.activity = detailStore.holders;
		return;
	}

	detailStore.holders = {Status::Fetching, "asking OpenSea who holds this"};
	detailStore.activity = {Status::Fetching, "asking OpenSea what just traded"};
	detailOpen = true;
	// Asked for now, so the first request goes out on the very next tick rather than waiting out a
	// gap that exists to separate two requests from each other.
	lastRequest = 0;
}

void closeDetail()
{
	detailOpen = false;
#ifdef OPENSEA_API_KEY
	cancelRequest(true);
#endif
	// Completed depth stays cached. Unfinished work loses interest immediately, and the occupied slot
	// is released only when its worker-owned request returns.
}

const Detail &detail()
{
	return detailStore;
}

}  // namespace standalone
