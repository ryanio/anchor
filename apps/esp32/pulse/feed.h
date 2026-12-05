#ifndef ANCHOR_PULSE_FEED_H
#define ANCHOR_PULSE_FEED_H

#include <Arduino.h>

#include <stddef.h>
#include <stdint.h>

#include "../../../opensea/core/models.h"
#include "../../../opensea/core/wallets.h"

/*
 * Trending tokens, fetched by this unit over WiFi, with no host on the cable.
 *
 * `docs/devices-esp32.md` argues — correctly, and the argument stands — that the host renders and
 * the device blits. A unit with no USB cable attached therefore shows nothing at all, which is fine
 * on a desk and is not fine at the end of the month: these units go to an OpenSea offsite and have
 * to work untethered. So this module is the second half of the exception `app/wifi_setup.{h,cpp}`
 * already took (see that file's header, and the "One exception was taken anyway" section in
 * `docs/devices-esp32.md`): typing a passphrase on the glass is only useful if something then uses
 * the network it joined.
 *
 * The sibling device solved exactly this first, in
 * `apps/cardputer/src/standalone.{h,cpp}`, and where the two agree it is on purpose
 * rather than by coincidence: the same endpoint, the same four fields, the same ArduinoJson filter
 * so a payload never lands whole in RAM, the same formatted-on-the-device strings, the same
 * `OPENSEA_API_KEY` gate. Two devices in one repository speaking two dialects of the same fetch is
 * how one of them quietly rots.
 *
 * Three things are different here, each because this board is different:
 *
 *   1. **The fetch runs on its own FreeRTOS task**, not inline in `tick()`. Both handhelds now keep
 *      network work off their UI loops. On this board the loop drives a 368x448 AMOLED and feeds
 *      `anchor_pulse_feed()`, so a blocking fetch would freeze the panel and drop frames. See
 *      `feed.cpp` for the guarantee and what bounds it.
 *   2. **The Wi-Fi module owns the radio.** This module receives whether a saved network exists,
 *      whether it is connected, whether setup is using the radio, and which network generation
 *      those facts describe. It never reads a passphrase and never calls `WiFi.begin()`.
 *   3. **There is a status, and a reason.** AGENTS.md is not negotiable about this — an empty list
 *      must say *why* it is empty — and a panel that can draw a token list can draw a sentence.
 *
 * This module owns fetching, parsing and saying what state it is in; it owns no pixels, and deciding
 * *when* a screen shows this belongs to whoever draws it.
 *
 * ## It reads a portfolio too, and that is a correction
 *
 * This header used to end the paragraph above with "never a wallet, never a portfolio, never
 * anything needing more than a key scoped to public reads" — and the last clause is the only one
 * that was ever load-bearing. AGENTS.md now says so under "The Cardputer and the pulse display are
 * wholly independent devices":
 *
 *     A portfolio is public data about an address, so an independent device can show one. ... An
 *     address is configuration, not a secret: what it holds is on a public chain and a read-only
 *     API key is enough to read it. ... What genuinely cannot go on these units is a credential
 *     that can *act*.
 *
 * `opensea/service/src/config.ts` is the evidence: Anchor "holds no wallet credential by design (the PAT
 * step was removed once it was measured to be unnecessary)", and `wallets` is a list of addresses
 * somebody typed. Measured again from this checkout on 2026-09-17 with the key in `app/secrets.h`
 * and a cache-busting query parameter: `/api/v2/account/{address}/portfolio` answers **200** with
 * the key (`cf-cache-status: MISS`, so the origin judged it) and **401** without one — the control
 * failing, which is what AGENTS.md asks for before a credential claim is believed.
 *
 * So the line this module holds is not "no portfolio". It is **no authority**: one read-only key,
 * GETs only, and a list of addresses that is configuration in the same way the network is.
 *
 * `wallets` is a list host-side for a reason recorded in AGENTS.md — a wallet-scoped read means
 * *every* wallet, and a total that silently covered one of nine is this project's worst shipped
 * bug — so the device takes a list, reads all of it, and labels what it could not reach.
 *
 * Everything that comes back over the wire is marketplace content, which AGENTS.md treats as a
 * prompt-injection surface and this file treats as hostile bytes: see `copyBounded` in `feed.cpp`.
 *
 * **Build prerequisite: ArduinoJson 7** — `arduino-cli lib install "ArduinoJson@7.2.0"`, the same
 * pin `platform/cardputer/flint.ini` already carries for the sibling device. See the
 * comment above the includes in `feed.cpp` for why it cannot be an optional `__has_include`.
 *
 * `pulse/pulse.ino` wires this to `pulse_wifi`, which is the one owner of connection, retry and
 * saved-network switching. With no `app/secrets.h` present the live worker compiles out and the
 * snapshot explains that no OpenSea key is present.
 */
namespace feed {

/*
 * One row, formatted: `anchor_trending::Token` in opensea/core/models.h, the same type the Cardputer
 * holds, filled by the same reader (opensea/core/trending_rows.h) from the same response. The strings
 * are formatted once, at fetch time, so a renderer never holds a float or an opinion about rounding.
 */
using Token = anchor_trending::Token;
using anchor_trending::MAX_TOKENS;

/*
 * Why a screen is empty, in the vocabulary a screen needs.
 *
 * These are not log levels. Each one is a different sentence for a person holding the unit, and
 * they are ordered by how early in the chain the answer stops: no key compiled in, no network
 * saved, joining one, joined, asking OpenSea, and "the last ask did not work". A UI that renders
 * all six never has to draw a blank panel and hope.
 */
enum class Status : uint8_t {
	/* No `OPENSEA_API_KEY` (or no ArduinoJson) compiled in. Nothing here will ever touch the
	   network, which is the whole point of the gate — see `app/secrets.h.example`. */
	Disabled,
	/* Nothing saved under the `anchor-wifi` NVS namespace. `wifi_setup.cpp` is how that gets
	   filled in, on the glass, by whoever is holding the unit. */
	NoCredentials,
	/* Credentials exist and the station has not associated yet. */
	Joining,
	/* Associated, idle, waiting for the poll interval. `everSucceeded`/`ageMs` say whether there
	   is anything to show while it waits. */
	Online,
	/* A request is in flight on the worker task right now. */
	Fetching,
	/* The last attempt failed. `reason` says how far it got. Any data in the snapshot is the last
	   good data and `ageMs` says how old — stale and labelled beats absent and unexplained. */
	Failed,
	/*
	 * Portfolio only: a key, a network, and no addresses to read.
	 *
	 * Appended rather than slotted into the chain order above, and deliberately: `pulse.ino` mirrors
	 * this enum by value in `pulse_feed_view::Status` because the desktop simulator cannot include
	 * this header, and inserting a member would renumber every state after it — a unit that failed to
	 * join would announce that it was fetching. The static asserts in `pulse.ino` are what hold the
	 * two spellings together; adding a member at the end costs one more of them.
	 */
	NoWallets,
};

/*
 * A portfolio, formatted, with how much of it is actually in the total: `anchor_portfolio::Portfolio`
 * in opensea/core/models.h. `covered` and `configured` are the whole reason it is a struct rather than
 * one string: a partial answer is labelled, never trimmed, and the panel says "8 of 9 wallets".
 * opensea/core/portfolio.h sums and formats it, following `combinePortfolio` in
 * opensea/service/src/aggregate.ts, and a test holds the two to the same answer.
 */
using Portfolio = anchor_portfolio::Portfolio;

/* How many addresses one unit will read, and why twelve: opensea/core/wallets.h. */
using anchor_wallets::MAX_WALLETS;

/*
 * A consistent view of everything a UI needs, copied out in one go.
 *
 * By value, and copied under the publish lock, because the alternative is a renderer reading
 * `tokens[3]` while the worker task is halfway through replacing it — a row with one token's symbol
 * and another's price, which is a plausible number that is not the number it claims to be, this
 * project's named worst failure mode. 512-odd bytes off a loop task with an 8 KB stack is a cheap
 * way to make that impossible rather than unlikely.
 */
struct Snapshot {
	Status status;
	/*
	 * A short, fixed, compiled-in sentence — never a string that came off the network. Safe to
	 * draw and safe to print. See `feed.cpp` for why nothing from the response is ever allowed
	 * near `Serial` on this board.
	 */
	const char *reason;
	Token tokens[MAX_TOKENS];
	size_t count;
	/* Milliseconds since the last *successful* fetch, or `UINT32_MAX` if there has never been
	   one. A UI that shows data without showing this is showing an unlabelled claim. */
	uint32_t ageMs;
	bool everSucceeded;
	/* HTTP status of the last completed request, or 0 if none has completed. Negative values are
	   `HTTPClient`'s own transport errors (`HTTPC_ERROR_*`), which is why this is signed. */
	int lastHttpCode;
	/*
	 * Smallest free stack the worker task has ever had, in bytes.
	 *
	 * Here because the stack size below is the one number in this module that is an estimate
	 * rather than a measurement, and "present" is not "works": a TLS handshake and an ArduinoJson
	 * parse on one stack is exactly the shape of thing that overflows in the field and not on a
	 * desk. Reading it back is how that estimate becomes a measurement. 0 before the task has
	 * run.
	 */
	uint32_t workerStackFreeBytes;

	/*
	 * The portfolio, with its own status, its own reason and its own clock.
	 *
	 * Separate from the fields above rather than folded into them, because the two reads fail
	 * independently: a unit with no addresses configured still shows trending, and a unit whose
	 * portfolio is an hour old can have a fresh trending list beside it. One status covering both
	 * would have to pick which failure to describe, and the answer a person needs is "which of the
	 * two is unhappy" — the `eyebrow` slot in `pulse_ui::Status` exists for exactly that question.
	 */
	Portfolio portfolio;
	Status portfolioStatus;
	const char *portfolioReason;
	/* Since the last *complete or partial* portfolio pass, or `UINT32_MAX` if there has never been
	 * one. A pass that reached no wallet at all is a failure, not a reading, and does not set it. */
	uint32_t portfolioAgeMs;
	bool portfolioEverSucceeded;
};

/*
 * Call once during setup.
 *
 * Reads the public wallet configuration and starts one persistent worker task. It does not connect
 * or fetch. A worker-allocation failure becomes a visible failed snapshot rather than a feed that
 * waits forever.
 *
 * Safe to call on a unit with no key compiled in: it short-circuits to `Status::Disabled` and
 * creates no task, so a checkout with no `secrets.h` costs a branch and one byte of RAM.
 */
void begin();

/*
 * Call every `loop()` pass. Never blocks.
 *
 * The fast path compares context and time, consumes a fixed-size staged result, and at most posts a
 * task notification. DNS, TCP, TLS, body reads and parsing live on the worker. Once per minute it
 * re-reads the small public wallet list from local NVS so a changed configuration invalidates an
 * old total instead of leaking it under the new configuration.
 *
 * `networkRevision` changes when the intended network changes. Setup, disconnection, a revision
 * change, or a wallet change cancels interest in the current ticket. The worker is never deleted
 * while HTTP is active; its obsolete completion is rejected after its bounded unwind.
 */
void tick(bool networkConfigured, bool connected, bool radioBusy, uint32_t networkRevision);

/* The whole state, atomically. Cheap: a bounded `memcpy` inside a spinlock, no waiting. */
Snapshot snapshot();

/*
 * Turning what somebody typed into an address, for the Wallets screen.
 *
 * `lookupStart` queues `/api/v2/accounts/{query}` on the worker, which resolves an OpenSea username,
 * or an ENS name when that name is attached to an OpenSea profile. It refuses a query that could not
 * be a path segment (see `pulse_wallets::querySane`) and returns false for it, and it refuses while
 * the feed is disabled. The request takes the one worker slot like any fetch, so it waits for a
 * trending or portfolio request already in flight.
 *
 * `lookupState` says where it got to. `Found` fills `address`; every other state leaves it alone and
 * `reason` is a compiled-in sentence, as for the snapshot. `lookupCancel` drops interest in the
 * answer, which a screen does when it closes.
 */
enum class Lookup : uint8_t { Idle, Busy, Found, NotFound, Failed };
bool lookupStart(const char *query);
Lookup lookupState(char *address, size_t n, const char **reason);
void lookupCancel();

/* Read the wallet list from NVS on the next tick rather than within a minute, after the Wallets
 * screen has written it. */
void reloadWallets();

/* The addresses the feed is adding up right now, NVS or compiled in, up to `max`. The Wallets
 * screen starts from this on a unit nobody has edited yet. */
size_t walletList(char (*out)[65], size_t max);

/*
 * The parsers behind this feed are in opensea/core/ (trending_rows.h, portfolio.h, account.h), as
 * pure functions over a stream or a string, so opensea/core/fixtures_test.cpp runs them over recorded
 * responses with no radio, no key and no board.
 */

}  // namespace feed

#endif /* ANCHOR_PULSE_FEED_H */
