#include "feed.h"

#include "feed_request.h"

#include "pulse_wallets_model.h"

/*
 * Every include here is unconditional, and that is a correction rather than a style choice.
 *
 * The first version of this file wrapped them in `#if __has_include(<ArduinoJson.h>)` so a checkout
 * without the library would still build. It did build — and it built the wrong program. `arduino-cli`
 * discovers which libraries a sketch needs by preprocessing it and reading the *failures*: a
 * `fatal error: ArduinoJson.h: No such file` is what makes it go and find the library and put it on
 * the include path. `__has_include` never fails, so it answered "no" against a path the library had
 * not been added to yet, the guard compiled the whole fetch away, and the build reported success at
 * a byte-identical size — 963,539 bytes with and without this module, which looked like a tidy
 * zero-cost abstraction and was really a feature that was not there. Exactly the shape AGENTS.md
 * describes under "Make the control fail before you trust it": a control that passed for the wrong
 * reason. What caught it was `arduino-cli compile -v | grep "Using library"`, which listed neither
 * ArduinoJson nor NetworkClientSecure.
 *
 * So the dependency is declared the only way this toolchain understands: plainly. **Building
 * `app/` now needs ArduinoJson 7** — `arduino-cli lib install "ArduinoJson@7.2.0"`, the same major
 * and the same minimum `platform/cardputer/flint.ini` already pins for the sibling
 * device, so this is the repository's existing dependency on a second board rather than a new one.
 * A checkout without it fails with a message naming the header, which is a better outcome than a
 * unit that silently never fetches.
 */
#include <ArduinoJson.h>
#include <HTTPClient.h>
#include <Preferences.h>
#include <WiFi.h>
#include <WiFiClientSecure.h>

#include <math.h>
#include <stdlib.h>
#include <string.h>

#include "../../../opensea/core/account.h"
#include "../../../opensea/core/endpoints.h"
#include "../../../opensea/core/portfolio.h"
#include "../../../opensea/core/trending_rows.h"
#include "../../../opensea/core/wallets.h"

#if __has_include("secrets.h")
#include "secrets.h"
#endif

/*
 * The one gate, and it is the same one `cardputer/app/src/standalone.cpp` puts on its own fetch,
 * for the same reason: a unit built from a clone with no `app/secrets.h` must never make a request,
 * not merely make one that fails. It stays exactly as silent about the network as the original
 * cable-only design, and `snapshot()` says `Status::Disabled` rather than leaving a screen blank
 * with no explanation.
 *
 * `__has_include("secrets.h")` is safe here where it was not above: a sketch directory is already
 * on its own include path, so there is no library for `arduino-cli` to discover and nothing for the
 * answer to be wrong about.
 *
 * The parsers are outside this gate in a different way: they live in opensea/core/, and a host
 * harness drives them against recorded payloads on every checkout, with no radio and no key. A build
 * without a key therefore no longer links them at all, which is why a keyless image is smaller than
 * it was when `parseTrending()` sat in this file outside the gate.
 */
#if defined(OPENSEA_API_KEY)
#define ANCHOR_FEED_LIVE 1
#else
#define ANCHOR_FEED_LIVE 0
#endif

namespace feed {

/*
 * What this file used to hold and no longer does.
 *
 * The trending reader, the portfolio reader, the decimal money arithmetic, the account reader, the
 * wallet-list parser and every endpoint path are in opensea/core/, shared with the Cardputer and run
 * by opensea/core/fixtures_test.cpp over recorded responses with no radio, no key and no board.
 * The field names in both dialects are measured and recorded there. What stays here is the part that
 * is this board's: the TLS client, the worker task, the request gate, the NVS read, and which
 * sentence a person holding the unit sees.
 */

/* ---------------------------------------------------------------- the live path --------------- */

namespace {

#if ANCHOR_FEED_LIVE

using anchor_portfolio::Figures;

/*
 * The endpoints, not written from memory: opensea/core/endpoints.h builds all three, and records
 * where each path came from and when it was measured. `/api/v2/tokens/trending` is the path the
 * Cardputer also calls, `/api/v2/account/{address}/portfolio?timeframe=DAY` is the one
 * `opensea/service/src/server.ts` calls through `@opensea/sdk`'s `portfolioStats` (the builder says
 * why `timeframe=DAY` is never dropped), and `/api/v2/accounts/{address_or_username}` is the Wallets
 * screen's lookup. There is no `@opensea/sdk` for an ESP32; the mitigation is one builder per path,
 * shared by both devices, that refuses a segment rather than encoding it.
 */

/*
 * Timing. Every one of these is "how long before the *worker* gives up", never a wait imposed on
 * `loop()`.
 *
 * `POLL_MS` is the Cardputer's number, for the Cardputer's reason: trending tokens do not move
 * faster than a radio budget is worth spending, and a display that is calm is the point (see the
 * "Default to quiet" line in `docs/tokens.md`).
 */
constexpr uint32_t POLL_MS = 60000;
constexpr uint32_t RETRY_MS = 15000;
/*
 * The portfolio's own clock, because it is a different kind of number.
 *
 * 120 seconds is `ttl.portfolio` from `opensea/service/src/config.ts` — the desktop already decided how
 * stale a portfolio figure is allowed to be, and a second opinion about that on a device sitting
 * next to the desktop is a second number. It is also a request *per address*: six wallets at this
 * interval is three requests a minute, against the `requestsPerSecond: 2` the service holds itself
 * to. `WALLET_GAP_MS` keeps the fan-out inside that budget rather than firing them back to back.
 */
constexpr uint32_t PORTFOLIO_POLL_MS = 120000;
constexpr uint32_t PORTFOLIO_RETRY_MS = 30000;
constexpr uint32_t WALLET_GAP_MS = 500;
/* Slower than the credential re-check, because the two are looking for different things. That one is
 * waiting for somebody standing at the unit to finish typing a network; nothing types an address on
 * the glass yet, so this is only ever a unit that was re-pointed between polls. A minute is faster
 * than the portfolio refreshes anyway. */
constexpr uint32_t WALLET_RECHECK_MS = 60000;
constexpr uint32_t CONNECT_TIMEOUT_MS = 8000;
constexpr uint32_t READ_TIMEOUT_MS = 8000;
constexpr uint32_t HANDSHAKE_TIMEOUT_S = 15;
/* A per-read timeout still permits a peer to send one byte before every expiry forever. Body parsing
 * gets an absolute deadline as well, checked alongside cancellation on every stream operation. */
constexpr uint32_t BODY_BUDGET_MS = 10000;

/*
 * A ceiling on what this unit will read.
 *
 * The filter above means a huge payload is mostly discarded as it streams, but the strings the
 * filter *keeps* are allocated, and a hostile response with an 8 MB `name` would be kept. 128 KB is
 * about forty times the largest real `/tokens/trending?limit=8` body and small enough that reading
 * one cannot exhaust internal heap with a TLS session up.
 *
 * It is enforced twice: against `Content-Length` before reading, when there is one, and by
 * `BoundedBodyStream` counting bytes as they are read, which is the one that always applies. The
 * header was once required, on the belief that `useHTTP10(true)` guarantees one. It does not:
 * from 2026-09-26 Cloudflare answered `/tokens/trending` over HTTP/1.0 with no length at all, the
 * body running until the connection closed, and every trending fetch failed with "the response
 * would not say how big it is" while the portfolio, which still sends a length, kept working.
 */
constexpr int MAX_RESPONSE_BYTES = 128 * 1024;

/*
 * The worker task.
 *
 * **Stack**: this is the one number in the module that is an estimate rather than a measurement. It
 * carries an mbedTLS handshake (the certificate bundle verification is the deep part) and an
 * ArduinoJson parse, which is why it is larger than the 8 KB the Arduino loop task itself gets.
 * `Snapshot::workerStackFreeBytes` reports the high-water mark back so the estimate can become a
 * measurement on the bench: if it reads near zero the number is wrong, and if it reads about
 * three-quarters of this the number is generous. **What would falsify the units**: ESP-IDF reports
 * this figure in bytes where vanilla FreeRTOS reports words, so a value four times smaller than the
 * arithmetic below suggests means the units are words and this comment is wrong.
 *
 * **Core**: 0. The Arduino core builds with `ARDUINO_RUNNING_CORE=1`, so `loop()` — and therefore
 * `anchor_pulse_feed()`, the panel push and the touch poll — runs on core 1. Pinning the worker to
 * core 0 means the scheduler on core 1 never has to choose between them: a task on another core
 * cannot preempt the loop at all, whatever it is doing. Priority 1 matches the loop task so that
 * *within* core 0 the WiFi and TCP/IP tasks (priorities 18 through 23) still outrank it, which is
 * what keeps the radio itself responsive while this thing sits inside a blocking read.
 */
constexpr uint32_t WORKER_STACK_BYTES = 12288;
constexpr UBaseType_t WORKER_PRIORITY = 1;
constexpr BaseType_t WORKER_CORE = 0;

/*
 * Published state, and the lock that makes reading it atomic.
 *
 * A spinlock rather than a mutex, on purpose. Everything inside the critical section is a
 * fixed-size `memcpy` and a handful of word stores — no allocation, no I/O, nothing that can wait —
 * so the section is bounded by arithmetic rather than by the network: 512 bytes of `Token` plus a
 * few words, which at 240 MHz is single-digit microseconds. A mutex would give the reader a
 * *blocking* take, and "bounded by microseconds" is the property `tick()` and `snapshot()` need;
 * "usually fast" is not. What would falsify it: any code added inside `portENTER_CRITICAL` that can
 * block, allocate, or touch the radio.
 */
portMUX_TYPE publishLock = portMUX_INITIALIZER_UNLOCKED;
Token published[MAX_TOKENS];
size_t publishedCount = 0;
uint32_t lastSuccessMs = 0;
bool everSucceeded = false;
bool fetching = false;
int lastHttpCode = 0;
const char *failReason = nullptr;
uint32_t workerStackFree = 0;

/* The same discipline for the portfolio: published under the same lock, in one `memcpy`, so a
 * renderer can never catch a total that has been replaced while its coverage label has not. */
Portfolio publishedPortfolio;
uint32_t portfolioSuccessMs = 0;
bool portfolioEver = false;
bool portfolioFetching = false;
const char *portfolioFailReason = nullptr;

/* One persistent worker and one fixed job slot. A running request keeps the slot even after the loop
 * cancels interest, so its HTTP and TLS objects always unwind on their owning task. */
constexpr size_t WALLET_ADDRESS_MAX = anchor_wallets::ADDRESS_MAX;
struct RequestJob {
	Request request;
	char wallets[MAX_WALLETS][WALLET_ADDRESS_MAX + 1];
	size_t walletsAsked;
	size_t walletsConfigured;
	char query[pulse_wallets::QUERY_MAX + 1];
};

struct RequestResult {
	Request request;
	bool ok;
	const char *reason;
	int httpCode;
	uint32_t finishedAt;
	uint32_t stackFree;
	Token tokens[MAX_TOKENS];
	size_t count;
	Portfolio portfolio;
	char address[WALLET_ADDRESS_MAX + 1];
	bool notFound;
};

RequestCoordinator requests;
RequestJob pendingJob{};
RequestResult readyResult{};

/* The Wallets screen's lookup. All of it is touched only on the loop task, the result arriving by
 * `applyResult` like every other. */
char lookupQuery[pulse_wallets::QUERY_MAX + 1] = "";
bool lookupPending = false;
Lookup lookupNow = Lookup::Idle;
char lookupAddress[WALLET_ADDRESS_MAX + 1] = "";
const char *lookupReason = nullptr;
bool walletsDirty = false;
TaskHandle_t worker = nullptr;
bool workerUnavailable = false;
bool networkConfigured = false;
bool networkConnected = false;
bool networkRadioBusy = false;
uint32_t networkRevision = 0;
uint32_t lastAttemptMs = 0;
uint32_t lastPortfolioAttemptMs = 0;
uint32_t lastWalletCheck = 0;

/*
 * The addresses this unit reads, and where they come from.
 *
 * **An address is configuration, not a secret** — AGENTS.md says so in as many words, and it is the
 * difference between this and `OPENSEA_API_KEY`: what an address holds is on a public chain, and the
 * read-only key this unit already carries is enough to read it. So addresses are treated exactly the
 * way the network is: a compiled-in default so a unit ships knowing whose portfolio it shows, and an
 * NVS override so it can be re-pointed without a cable.
 *
 * NVS wins when it is present. The namespace is `anchor-wallets`, a sibling of `wifi_setup.cpp`'s
 * `anchor-wifi` rather than a key inside it, for the reason that file's own comment gives: one
 * writer per namespace, because two credential stores on one device is how a unit ends up replaying
 * something that never worked. This module only ever *reads* both.
 *
 * The Wallets screen (`pulse/pulse_wallets.cpp`) is the one writer, from 2026-09-26: an OpenSea
 * username, an ENS name or an address typed on the glass, resolved by `lookupStart` below, and kept
 * as `list` with the typed `names` beside it. It calls `reloadWallets()` after writing, so the next
 * tick reads the change rather than the next minute's recheck. A unit nobody has edited has no
 * `list` key and runs on the compiled-in list.
 */
struct WalletConfig : anchor_wallets::Config {
	uint32_t revision;
};
WalletConfig walletConfig{};

/*
 * Splitting a configured list into addresses, and deciding what counts as one, is
 * `anchor_wallets::split` (opensea/core/wallets.h). An address must pass
 * `anchor_endpoints::walletAddressSafe` before it is counted, because it is interpolated into the
 * portfolio URL and is therefore the one piece of configuration on this device that can change which
 * endpoint is called.
 */
void splitWallets(WalletConfig &config, const char *list) {
	anchor_wallets::split(config, list);
}

void readWallets(WalletConfig &config) {
	/* Absent and empty are different answers. The Wallets screen writes an empty list when the last
	 * wallet is removed, and that means none, not "go back to the compiled-in list". */
	constexpr const char *UNSET = "\x01unset";
	Preferences prefs;
	String stored = UNSET;
	if (prefs.begin("anchor-wallets", true /* read-only */)) {
		stored = prefs.getString("list", UNSET);
		prefs.end();
	}
	if (stored.length() == 0) {
		splitWallets(config, "");
		return;
	}
	if (stored != UNSET) {
		splitWallets(config, stored.c_str());
		if (config.configured > 0) return;
		/* Written but unusable — fall through to the compiled-in list rather than showing nothing.
		 * A unit that was handed a malformed list is better off saying what it knows than saying
		 * nothing, and the coverage label is what keeps that honest. */
	}
#if defined(ANCHOR_WALLETS)
	splitWallets(config, ANCHOR_WALLETS);
#else
	splitWallets(config, "");
#endif
}

bool refreshWallets() {
	WalletConfig next{};
	readWallets(next);
	if (anchor_wallets::same(walletConfig, next)) return false;
	next.revision = walletConfig.revision + 1u;
	if (next.revision == 0) next.revision = 1;
	walletConfig = next;
	return true;
}

/*
 * The root store, from the certificate bundle ESP-IDF already compiles into this image.
 *
 * `CONFIG_MBEDTLS_CERTIFICATE_BUNDLE_DEFAULT_FULL=y` in the core's own sdkconfig, so the roots are
 * there whether this file references them or not; naming the symbols is what makes the linker keep
 * them. The alternative most firmware reaches for is `client.setInsecure()`, which this file will
 * not do: a device that accepts any certificate on a strange conference WiFi is a device whose API
 * key is readable by whoever runs the access point, and `docs/security.md` is not ambiguous about
 * that. The other alternative, pinning one root the way the Cardputer's `net::caBundle()` does, is
 * a root that expires while a box of units sits in a drawer.
 */
extern "C" const uint8_t x509CrtBundleStart[] asm("_binary_x509_crt_bundle_start");
extern "C" const uint8_t x509CrtBundleEnd[] asm("_binary_x509_crt_bundle_end");

/* Compiled-in sentences only — never an HTTP body, never a header, never a token name. */
const char *reasonForHttp(int code) {
	if (code == 401 || code == 403) return "OpenSea refused this unit's API key";
	if (code == 404) return "OpenSea does not know that endpoint";
	if (code == 429) return "rate limited by OpenSea";
	if (code >= 500) return "OpenSea returned a server error";
	if (code < 0) return "could not reach api.opensea.io";
	return "OpenSea returned an unexpected status";
}

bool requestWanted(const Request &request) {
	bool wanted = false;
	portENTER_CRITICAL(&publishLock);
	wanted = requests.current(request);
	portEXIT_CRITICAL(&publishLock);
	return wanted;
}

class BoundedBodyStream : public Stream {
public:
	BoundedBodyStream(Stream &source, const Request &request)
	    : source_(source), request_(request), started_(millis()) {
		setTimeout(READ_TIMEOUT_MS);
	}

	int available() override {
		if (!allowed()) return 0;
		const int ready = source_.available();
		const int left = MAX_RESPONSE_BYTES - (int)read_;
		return ready < left ? ready : left;
	}
	int read() override {
		if (!allowed()) return -1;
		const int byte = source_.read();
		if (byte >= 0) read_++;
		return byte;
	}
	int peek() override { return allowed() ? source_.peek() : -1; }
	void flush() override { source_.flush(); }
	size_t write(uint8_t byte) override {
		(void)byte;
		return 0;
	}
	bool expired() const { return millis() - started_ >= BODY_BUDGET_MS; }
	bool cancelled() const { return !requestWanted(request_); }
	bool overflowed() const { return read_ >= (size_t)MAX_RESPONSE_BYTES; }

private:
	Stream &source_;
	Request request_;
	uint32_t started_;
	size_t read_ = 0;

	bool allowed() const { return !expired() && !cancelled() && !overflowed(); }
};

/*
 * One fetch, start to finish, on the worker task. Every blocking call in this module is inside it.
 */
bool fetchOnce(const Request &request, Token *out, size_t &count, const char *&err, int &code) {
	count = 0;
	if (!requestWanted(request) || WiFi.status() != WL_CONNECTED) {
		err = "the network dropped mid-fetch";
		return false;
	}

	char url[anchor_endpoints::URL_MAX];
	if (!anchor_endpoints::trendingTokens(url, sizeof(url), (unsigned)MAX_TOKENS)) {
		err = "could not open the request";
		return false;
	}

	WiFiClientSecure client;
	client.setCACertBundle(x509CrtBundleStart, (size_t)(x509CrtBundleEnd - x509CrtBundleStart));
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
	/*
	 * HTTP/1.0, the same choice and the same reason as `standalone.cpp` and flint's `net.cpp`:
	 * over 1.1 the server may chunk the body, and `deserializeJson` reading straight off the
	 * stream chokes on the chunk framing. It also guarantees the `Content-Length` the size check
	 * below depends on.
	 */
	http.useHTTP10(true);
	http.addHeader("Accept", "application/json");
	http.addHeader("X-API-KEY", OPENSEA_API_KEY);

	code = http.GET();
	if (!requestWanted(request)) {
		err = "the request was cancelled";
		http.end();
		return false;
	}
	if (code != HTTP_CODE_OK) {
		err = reasonForHttp(code);
		http.end();
		return false;
	}

	if (http.getSize() > MAX_RESPONSE_BYTES) {
		err = "the response is larger than this unit will read";
		http.end();
		return false;
	}

	err = nullptr;
	BoundedBodyStream body(http.getStream(), request);
	count = anchor_trending::parse(body, out, MAX_TOKENS, &err);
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
	if (count == 0) {
		if (err == nullptr) err = "the trending list came back empty";
		return false;
	}
	err = nullptr;
	return true;
}

/*
 * One address's portfolio. Same discipline as `fetchOnce`: every blocking call is on the worker.
 *
 * Factored so the request setup is written once — the CA bundle, the timeouts, HTTP/1.0, the size
 * ceiling and the header are properties of *this unit talking to OpenSea*, not of one endpoint, and
 * a second copy of them is a second place for `setInsecure()` to appear during a debugging session.
 */
bool fetchPortfolioOnce(const Request &request, const char *address, Figures &out, const char *&err,
                        int &code) {
	if (!requestWanted(request) || WiFi.status() != WL_CONNECTED) {
		err = "the network dropped mid-fetch";
		return false;
	}

	char url[anchor_endpoints::URL_MAX];
	if (!anchor_endpoints::accountPortfolio(url, sizeof(url), address)) {
		err = "that address does not fit in a request";
		return false;
	}

	WiFiClientSecure client;
	client.setCACertBundle(x509CrtBundleStart, (size_t)(x509CrtBundleEnd - x509CrtBundleStart));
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
	http.useHTTP10(true);
	http.addHeader("Accept", "application/json");
	http.addHeader("X-API-KEY", OPENSEA_API_KEY);

	code = http.GET();
	if (!requestWanted(request)) {
		err = "the request was cancelled";
		http.end();
		return false;
	}
	if (code != HTTP_CODE_OK) {
		err = reasonForHttp(code);
		http.end();
		return false;
	}

	if (http.getSize() > MAX_RESPONSE_BYTES) {
		err = "the response is larger than this unit will read";
		http.end();
		return false;
	}

	err = nullptr;
	BoundedBodyStream body(http.getStream(), request);
	const bool ok = anchor_portfolio::parseFigures(body, out, &err);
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
	if (!ok && err == nullptr) err = "the portfolio did not parse";
	return ok;
}

/*
 * Every configured wallet, summed, with what it could not reach counted rather than dropped.
 *
 * Sequential, which is `fanOut`'s choice in `opensea/service/src/aggregate.ts` and for the same reason: one
 * radio, one TLS session's worth of heap, and a fan-out that cannot starve anything behind it. The
 * gap between requests is this unit's share of the same politeness the service's rate limiter
 * enforces.
 *
 * The three rules from AGENTS.md are all visible in this function, which is the point of it being
 * one function: **every** wallet is read, the money is summed as integers, and a wallet that did not
 * answer raises `configured` above `covered` instead of vanishing.
 */
bool fetchPortfolio(const RequestJob &job, Portfolio &out, const char *&err, int &code) {
	anchor_portfolio::clear(out);
	out.configured = job.walletsConfigured;

	/* Integers all the way, overflow refused, and a wallet that did not answer left out of `covered`
	 * rather than counted as zero: opensea/core/portfolio.h. */
	anchor_portfolio::Sum sum(job.walletsConfigured);
	const char *lastErr = nullptr;

	for (size_t i = 0; i < job.walletsAsked; i++) {
		if (!requestWanted(job.request)) {
			err = "the request was cancelled";
			return false;
		}
		if (i > 0) {
			delay(WALLET_GAP_MS);
			if (!requestWanted(job.request)) {
				err = "the request was cancelled";
				return false;
			}
		}
		Figures figures;
		const char *walletErr = nullptr;
		int walletCode = 0;
		if (!fetchPortfolioOnce(job.request, job.wallets[i], figures, walletErr, walletCode)) {
			lastErr = walletErr;
			code = walletCode;
			continue;
		}
		code = walletCode;
		/* Overflow is a failed pass, not a clamped total. Nothing renders a number this arithmetic
		 * could not hold. */
		if (!sum.add(figures)) {
			err = "the total does not fit in this unit's arithmetic";
			return false;
		}
	}

	if (sum.covered == 0) {
		err = lastErr != nullptr ? lastErr : "no wallet answered";
		return false;
	}

	/* The percentage is derived from the summed move over what it moved from, never averaged across
	 * wallets: `format` in opensea/core/portfolio.h, which follows `percentageOf` in
	 * opensea/service/src/aggregate.ts. */
	anchor_portfolio::format(sum, out);
	err = nullptr;
	return true;
}

/*
 * One account lookup, on the worker, with the same client setup as every other request here.
 *
 * Only `address` is read, through a filter, and it is kept only if it could be put back into a
 * portfolio URL. A 404 is not a failure of the unit: it means there is no OpenSea account by that
 * name, and the screen says exactly that.
 */
bool fetchAccount(const Request &request, const char *query, char *address, size_t size,
                  const char *&err, int &code, bool &notFound) {
	notFound = false;
	if (!requestWanted(request) || WiFi.status() != WL_CONNECTED) {
		err = "the network dropped mid-fetch";
		return false;
	}
	if (!pulse_wallets::querySane(query)) {
		err = "that name cannot be looked up";
		return false;
	}
	char url[anchor_endpoints::URL_MAX];
	if (!anchor_endpoints::account(url, sizeof(url), query)) {
		err = "that name does not fit in a request";
		return false;
	}

	WiFiClientSecure client;
	client.setCACertBundle(x509CrtBundleStart, (size_t)(x509CrtBundleEnd - x509CrtBundleStart));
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
	http.useHTTP10(true);
	http.addHeader("Accept", "application/json");
	http.addHeader("X-API-KEY", OPENSEA_API_KEY);

	code = http.GET();
	if (!requestWanted(request)) {
		err = "the request was cancelled";
		http.end();
		return false;
	}
	if (code == 404) {
		notFound = true;
		err = "no OpenSea account by that name";
		http.end();
		return false;
	}
	if (code != HTTP_CODE_OK) {
		err = reasonForHttp(code);
		http.end();
		return false;
	}
	if (http.getSize() > MAX_RESPONSE_BYTES) {
		err = "the response is larger than this unit will read";
		http.end();
		return false;
	}

	JsonDocument filter;
	anchor_account::fillFilter(filter);
	JsonDocument doc;
	BoundedBodyStream body(http.getStream(), request);
	const bool parsed =
	    anchor_fields::deserialize(doc, body, filter, nullptr, anchor_account::NESTING_LIMIT);
	http.end();
	if (body.cancelled()) {
		err = "the request was cancelled";
		return false;
	}
	if (body.overflowed() || body.expired() || !parsed) {
		err = "the account did not parse";
		return false;
	}
	if (!anchor_account::readAddress(doc, address, size, &err)) {
		return false;
	}
	err = nullptr;
	return true;
}

/*
 * The worker, asleep until `tick()` says so.
 *
 * `ulTaskNotifyTake(pdTRUE, portMAX_DELAY)` means this task consumes no CPU between fetches —
 * it is not polling a flag, it is blocked in the scheduler — so the cost of having it on core 0 at
 * rest is its stack and nothing else. All the *policy* (how often, whether the radio is free,
 * whether the credentials exist) lives in `tick()` on the loop task; this task only does the part
 * that blocks.
 */
void workerTask(void *) {
	for (;;) {
		ulTaskNotifyTake(pdTRUE, portMAX_DELAY);

		RequestJob job{};
		bool wanted = false;
		portENTER_CRITICAL(&publishLock);
		job = pendingJob;
		wanted = requests.current(job.request);
		portEXIT_CRITICAL(&publishLock);

		RequestResult result{};
		result.request = job.request;
		if (wanted) {
			const char *err = nullptr;
			if (job.request.kind == RequestKind::Trending) {
				result.ok = fetchOnce(job.request, result.tokens, result.count, err, result.httpCode);
			} else if (job.request.kind == RequestKind::Portfolio) {
				result.ok = fetchPortfolio(job, result.portfolio, err, result.httpCode);
			} else if (job.request.kind == RequestKind::Lookup) {
				result.ok = fetchAccount(job.request, job.query, result.address, sizeof(result.address),
				                         err, result.httpCode, result.notFound);
			}
			result.reason = err;
		}
		result.finishedAt = millis();
		result.stackFree = (uint32_t)uxTaskGetStackHighWaterMark(nullptr);

		portENTER_CRITICAL(&publishLock);
		if (requests.complete(job.request)) readyResult = result;
		portEXIT_CRITICAL(&publishLock);
	}
}

void applyResult(const RequestResult &result) {
	portENTER_CRITICAL(&publishLock);
	lastHttpCode = result.httpCode;
	workerStackFree = result.stackFree;
	if (result.request.kind == RequestKind::Trending) {
		fetching = false;
		if (result.ok) {
			memcpy(published, result.tokens, sizeof(published));
			publishedCount = result.count;
			lastSuccessMs = result.finishedAt;
			everSucceeded = true;
			failReason = nullptr;
		} else {
			failReason = result.reason != nullptr ? result.reason : "the fetch failed";
		}
	} else if (result.request.kind == RequestKind::Lookup) {
		if (result.ok) {
			lookupNow = Lookup::Found;
			snprintf(lookupAddress, sizeof(lookupAddress), "%s", result.address);
			lookupReason = nullptr;
		} else {
			lookupNow = result.notFound ? Lookup::NotFound : Lookup::Failed;
			lookupReason = result.reason != nullptr ? result.reason : "the lookup failed";
		}
	} else if (result.request.kind == RequestKind::Portfolio) {
		portfolioFetching = false;
		if (result.ok) {
			memcpy(&publishedPortfolio, &result.portfolio, sizeof(publishedPortfolio));
			portfolioSuccessMs = result.finishedAt;
			portfolioEver = true;
			portfolioFailReason = nullptr;
		} else {
			portfolioFailReason =
			    result.reason != nullptr ? result.reason : "the portfolio fetch failed";
		}
	}
	portEXIT_CRITICAL(&publishLock);
}

void consumeResult() {
	RequestResult result{};
	bool ready = false;
	portENTER_CRITICAL(&publishLock);
	if (requests.consume() != 0) {
		result = readyResult;
		ready = true;
	}
	portEXIT_CRITICAL(&publishLock);
	if (ready) applyResult(result);
}

bool startRequest(RequestKind kind) {
	RequestJob job{};
	portENTER_CRITICAL(&publishLock);
	job.request = requests.start(kind);
	if (job.request.ticket != 0) {
		job.walletsAsked = walletConfig.asked;
		job.walletsConfigured = walletConfig.configured;
		memcpy(job.wallets, walletConfig.values, sizeof(job.wallets));
		snprintf(job.query, sizeof(job.query), "%s", lookupQuery);
		pendingJob = job;
		if (kind == RequestKind::Trending) {
			fetching = true;
		} else if (kind == RequestKind::Portfolio) {
			portfolioFetching = true;
		}
	}
	portEXIT_CRITICAL(&publishLock);
	if (job.request.ticket == 0) return false;
	xTaskNotifyGive(worker);
	return true;
}

#endif /* ANCHOR_FEED_LIVE */

}  // namespace

/* ---------------------------------------------------------------- the public surface ---------- */

void begin() {
#if ANCHOR_FEED_LIVE
	memset(published, 0, sizeof(published));
	memset(&publishedPortfolio, 0, sizeof(publishedPortfolio));
	readWallets(walletConfig);
	walletConfig.revision = 1;
	lastWalletCheck = millis();
	const BaseType_t created = xTaskCreatePinnedToCore(
	    workerTask, "anchor-feed", WORKER_STACK_BYTES, nullptr, WORKER_PRIORITY, &worker, WORKER_CORE);
	portENTER_CRITICAL(&publishLock);
	requests.setWorkerAvailable(created == pdPASS);
	if (created != pdPASS) {
		worker = nullptr;
		workerUnavailable = true;
		failReason = "could not start background requests";
		portfolioFailReason = "could not start background requests";
	}
	portEXIT_CRITICAL(&publishLock);
#endif
}

void tick(bool configured, bool connected, bool radioBusy, uint32_t revision) {
#if !ANCHOR_FEED_LIVE
	(void)configured;
	(void)connected;
	(void)radioBusy;
	(void)revision;
#else
	/*
	 * Network I/O and response parsing stay on the worker. This loop coordinates requests and
	 * periodically reads the wallet configuration from NVS; that local read can allocate Strings.
	 * It does not perform DNS, open sockets, or wait for TLS. Adding those operations here would
	 * break the separation that keeps network timeouts off the input/rendering task.
	 */
	const uint32_t now = millis();

	bool walletsChanged = false;
	if (walletsDirty || now - lastWalletCheck >= WALLET_RECHECK_MS) {
		walletsDirty = false;
		lastWalletCheck = now;
		walletsChanged = refreshWallets();
		if (walletsChanged) {
			memset(&publishedPortfolio, 0, sizeof(publishedPortfolio));
			portfolioEver = false;
			portfolioSuccessMs = 0;
			portfolioFailReason = nullptr;
			lastPortfolioAttemptMs = 0;
		}
	}

	networkConfigured = configured;
	networkConnected = connected;
	networkRadioBusy = radioBusy;
	networkRevision = revision;
	const RequestContext context = {configured, connected, radioBusy, revision,
	                                walletConfig.revision};
	portENTER_CRITICAL(&publishLock);
	const Observation observation = requests.observe(context);
	if (observation.networkChanged && !workerUnavailable) {
		failReason = nullptr;
		portfolioFailReason = nullptr;
	}
	if (observation.discarded || walletsChanged) {
		fetching = false;
		portfolioFetching = false;
	}
	portEXIT_CRITICAL(&publishLock);
	if (observation.networkChanged) {
		lastAttemptMs = 0;
		lastPortfolioAttemptMs = 0;
	}

	consumeResult();
	if (lookupPending && (worker == nullptr || workerUnavailable || !configured || !connected)) {
		lookupPending = false;
		lookupNow = Lookup::Failed;
		lookupReason = workerUnavailable || worker == nullptr ? "could not start background requests"
		                                                      : "the unit is not online";
	}
	if (worker == nullptr || workerUnavailable || !configured || !connected || radioBusy) return;

	/* A lookup goes first: somebody is waiting on the screen for it, and nobody is waiting on the
	 * next poll. */
	if (lookupPending) {
		bool slotBusy = false;
		portENTER_CRITICAL(&publishLock);
		slotBusy = requests.busy();
		portEXIT_CRITICAL(&publishLock);
		if (!slotBusy && startRequest(RequestKind::Lookup)) lookupPending = false;
		return;
	}

	bool busy = false;
	bool failing = false;
	bool portfolioBusy = false;
	bool portfolioFailing = false;
	portENTER_CRITICAL(&publishLock);
	busy = requests.busy();
	failing = failReason != nullptr;
	portfolioFailing = portfolioFailReason != nullptr;
	portEXIT_CRITICAL(&publishLock);
	portfolioBusy = busy;

	/* Back off less after a failure than after a success: a unit that just joined a network wants
	 * its first screen, and a unit that is up to date does not want the radio. */
	if (!busy && !portfolioBusy) {
		const uint32_t interval = failing ? RETRY_MS : POLL_MS;
		if (lastAttemptMs == 0 || now - lastAttemptMs >= interval) {
			lastAttemptMs = now == 0 ? 1 : now;
			startRequest(RequestKind::Trending);
			return;
		}
	}

	/*
	 * One job at a time on one worker, and the trending fetch goes first when both are due.
	 *
	 * Not a priority call about which number matters more — the portfolio is the one this device is
	 * for. It is that the two fetches share a task, and starting the slower one (a request per
	 * address) first would make the faster one wait behind a fan-out. Both are on their own clocks
	 * and neither is dropped: a job that is due while the other is running simply fires on the next
	 * pass through `loop()`, which is milliseconds away.
	 */
	if (busy || portfolioBusy || walletConfig.asked == 0) {
		return;
	}
	const uint32_t portfolioInterval = portfolioFailing ? PORTFOLIO_RETRY_MS : PORTFOLIO_POLL_MS;
	if (lastPortfolioAttemptMs != 0 && now - lastPortfolioAttemptMs < portfolioInterval) {
		return;
	}
	lastPortfolioAttemptMs = now == 0 ? 1 : now;
	startRequest(RequestKind::Portfolio);
#endif
}

Snapshot snapshot() {
	Snapshot out;
	memset(&out, 0, sizeof(out));
	out.ageMs = UINT32_MAX;
	out.portfolioAgeMs = UINT32_MAX;
	/* A portfolio nobody has fetched still has to render as something, and "--" is the only honest
	 * something. `$0.00` would be a reading. */
	anchor_portfolio::clear(out.portfolio);

#if !ANCHOR_FEED_LIVE
	out.status = Status::Disabled;
	out.reason = "no OpenSea key on this unit";
	out.portfolioStatus = Status::Disabled;
	out.portfolioReason = "no OpenSea key on this unit";
	return out;
#else
	const uint32_t now = millis();

	bool busy = false;
	const char *err = nullptr;
	uint32_t success = 0;
	bool portfolioBusy = false;
	const char *portfolioErr = nullptr;
	uint32_t portfolioSuccess = 0;
	portENTER_CRITICAL(&publishLock);
	memcpy(out.tokens, published, sizeof(out.tokens));
	out.count = publishedCount;
	out.everSucceeded = everSucceeded;
	out.lastHttpCode = lastHttpCode;
	out.workerStackFreeBytes = workerStackFree;
	busy = fetching;
	err = failReason;
	success = lastSuccessMs;
	if (portfolioEver) {
		memcpy(&out.portfolio, &publishedPortfolio, sizeof(out.portfolio));
	}
	out.portfolioEverSucceeded = portfolioEver;
	portfolioBusy = portfolioFetching;
	portfolioErr = portfolioFailReason;
	portfolioSuccess = portfolioSuccessMs;
	portEXIT_CRITICAL(&publishLock);

	if (out.everSucceeded) {
		out.ageMs = now - success;
	}
	if (out.portfolioEverSucceeded) {
		out.portfolioAgeMs = now - portfolioSuccess;
	}

	/*
	 * How far the portfolio got, in the same order the chain stops — and `configured` is filled in
	 * whatever the answer is, because "no addresses" and "three addresses and no answer" are two
	 * different screens.
	 *
	 * `walletConfig` is read here from the loop task, which is also the only writer: `snapshot()` is
	 * called from `loop()` on this device, next to `tick()`.
	 */
	if (!out.portfolioEverSucceeded) {
		out.portfolio.configured = walletConfig.configured;
	}
	if (workerUnavailable) {
		out.portfolioStatus = Status::Failed;
		out.portfolioReason = "could not start background requests";
	} else if (!networkConfigured) {
		out.portfolioStatus = Status::NoCredentials;
		out.portfolioReason = "tap anywhere to set up wi-fi";
	} else if (walletConfig.asked == 0) {
		out.portfolioStatus = Status::NoWallets;
		out.portfolioReason = "no addresses configured on this unit";
	} else if (networkRadioBusy) {
		out.portfolioStatus = Status::Joining;
		out.portfolioReason = "wi-fi setup is open";
	} else if (!networkConnected) {
		out.portfolioStatus = Status::Joining;
		out.portfolioReason = "joining the saved network";
	} else if (portfolioBusy) {
		out.portfolioStatus = Status::Fetching;
		out.portfolioReason = "reading every configured address";
	} else if (portfolioErr != nullptr) {
		out.portfolioStatus = Status::Failed;
		out.portfolioReason = portfolioErr;
	} else {
		out.portfolioStatus = Status::Online;
		out.portfolioReason =
		    out.portfolioEverSucceeded ? "up to date" : "waiting for the first fetch";
	}

	/*
	 * Why it is empty, in the order the chain actually stops. AGENTS.md's rule — "An empty list
	 * must say why it is empty" — is the reason this is a status and a sentence rather than a
	 * count of zero.
	 *
	 * The SSID is deliberately *not* in any of these sentences. It is not this unit's string: it
	 * arrived in an access point's beacon frame, was picked off a scan list, and is exactly as
	 * untrusted as a token name. A network called `\e[2J` has no business on the panel.
	 */
	if (workerUnavailable) {
		out.status = Status::Failed;
		out.reason = "could not start background requests";
	} else if (!networkConfigured) {
		out.status = Status::NoCredentials;
		out.reason = "tap anywhere to set up wi-fi";
	} else if (networkRadioBusy) {
		out.status = Status::Joining;
		out.reason = "wi-fi setup is open";
	} else if (!networkConnected) {
		out.status = Status::Joining;
		out.reason = "joining the saved network";
	} else if (busy) {
		out.status = Status::Fetching;
		out.reason = "asking OpenSea what is trending";
	} else if (err != nullptr) {
		out.status = Status::Failed;
		out.reason = err;
	} else {
		out.status = Status::Online;
		out.reason = out.everSucceeded ? "up to date" : "waiting for the first fetch";
	}
	return out;
#endif
}

bool lookupStart(const char *query) {
#if !ANCHOR_FEED_LIVE
	(void)query;
	return false;
#else
	if (!pulse_wallets::querySane(query)) return false;
	snprintf(lookupQuery, sizeof(lookupQuery), "%s", query);
	lookupPending = true;
	lookupNow = Lookup::Busy;
	lookupAddress[0] = '\0';
	lookupReason = nullptr;
	return true;
#endif
}

Lookup lookupState(char *address, size_t n, const char **reason) {
#if !ANCHOR_FEED_LIVE
	(void)address;
	(void)n;
	if (reason != nullptr) *reason = "this unit has no OpenSea key";
	return Lookup::Idle;
#else
	if (lookupNow == Lookup::Found && address != nullptr && n > 0) {
		snprintf(address, n, "%s", lookupAddress);
	}
	if (reason != nullptr) *reason = lookupReason;
	return lookupNow;
#endif
}

void lookupCancel() {
#if ANCHOR_FEED_LIVE
	lookupPending = false;
	lookupNow = Lookup::Idle;
	lookupReason = nullptr;
#endif
}

void reloadWallets() {
#if ANCHOR_FEED_LIVE
	walletsDirty = true;
#endif
}

size_t walletList(char (*out)[65], size_t max) {
#if !ANCHOR_FEED_LIVE
	(void)out;
	(void)max;
	return 0;
#else
	static_assert(WALLET_ADDRESS_MAX == 64, "walletList hands out 65-byte rows");
	size_t n = walletConfig.asked < max ? walletConfig.asked : max;
	for (size_t i = 0; i < n; i++) snprintf(out[i], 65, "%s", walletConfig.values[i]);
	return n;
#endif
}

}  // namespace feed
