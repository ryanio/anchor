#pragma once

#include <math.h>
#include <stddef.h>
#include <stdint.h>
#include <string.h>

#include "../../platform/common/display_format.h"

// The one dated deck every unit in a room plays from.
//
// A party pauses the internet, so every unit must already hold the same cards, and a room only
// works if "which had more 24h volume" has one answer on every screen. These are the eight tokens in
// `opensea/fixtures/trending-2026-09-23.json`, a captured `/api/v2/tokens/trending` response, copied
// here because a unit has no filesystem to read it from. They are recorded numbers from that day,
// not live ones, and every screen that shows a card also shows `DATASET_DATE`.
// `scripts/firmware-host.test.ts` fails if a value here drifts from the fixture.
//
// Readings are formatted by `platform/common/display_format.h`, the same functions the live rows on
// both devices use, and a question is only asked when its two cards print differently: a player is
// never marked wrong over a digit the screen did not show.
namespace party {

// Changes whenever the cards change. A unit with another deck sees the room but cannot join it.
constexpr uint8_t DATASET_ID = 1;
constexpr const char *DATASET_DATE = "2026-09-23";
constexpr const char *DATASET_LABEL = "OpenSea trending, 2026-09-23";

struct Card {
	const char *symbol;
	const char *name;
	const char *chain;
	double price;   // usd_price
	double change;  // price_change_24h, already in percent
	double volume;  // volume_24h, USD
};

constexpr Card CARDS[] = {
    {"STONK", "STONK", "solana", 0.35102393329687775, 0.06559121937421221, 15628537.840905221},
    {"MONITOR", "The Situation", "robinhood", 0.0066085065576030515, 5.722007946922675,
     6959591.596164505},
    {"KMNO", "Kamino", "solana", 0.03613122332836786, 0.08990086660886741, 4190821.785737},
    {"GROK", "Grokification", "solana", 0.0035565470679957377, 2.4985478501030207,
     2982364.708097725},
    {"PONS", "Pons", "robinhood", 0.6717438144805321, 0.08192286210079756, 17768314.99028992},
    {"CATE", "Catecoin", "solana", 0.10332899245556063, 0.0339968366847262, 4984580.176868879},
    {"USELESS", "USELESS COIN", "solana", 0.3290043879960853, 0.14412130921394237,
     6372324.945088529},
    {"PENGU", "Pudgy Penguins", "solana", 0.010953247942494613, 0.19622460252768936,
     2892832.001457403},
};
constexpr uint8_t CARD_COUNT = sizeof(CARDS) / sizeof(CARDS[0]);

enum class Metric : uint8_t { Volume, Change, Price, COUNT };
constexpr uint8_t METRIC_COUNT = (uint8_t)Metric::COUNT;

// The question, as a screen asks it. Short enough for the Cardputer's header line.
inline const char *metricQuestion(Metric m)
{
	switch (m) {
		case Metric::Volume: return "More 24h volume?";
		case Metric::Change: return "Bigger 24h move?";
		case Metric::Price: return "Higher price?";
		default: return "?";
	}
}

inline const char *metricName(Metric m)
{
	switch (m) {
		case Metric::Volume: return "24h volume";
		case Metric::Change: return "24h move";
		case Metric::Price: return "price";
		default: return "?";
	}
}

inline double reading(const Card &card, Metric m)
{
	switch (m) {
		case Metric::Volume: return card.volume;
		case Metric::Change: return card.change;
		case Metric::Price: return card.price;
		default: return NAN;
	}
}

// What a card says for `m`: "$15.6M", "+5.72%", "$0.3510".
inline void formatReading(const Card &card, Metric m, char *out, size_t n)
{
	switch (m) {
		case Metric::Volume: anchor_format::formatBigUsd(card.volume, out, n); break;
		case Metric::Change: anchor_format::formatPercent(card.change, out, n); break;
		case Metric::Price: anchor_format::formatUsd(card.price, out, n); break;
		default: anchor_format::copyBounded(out, n, "--"); break;
	}
}

struct Question {
	uint8_t a = 0;
	uint8_t b = 1;
	Metric metric = Metric::Volume;
};

inline bool validQuestion(const Question &q)
{
	return q.a < CARD_COUNT && q.b < CARD_COUNT && q.a != q.b && q.metric < Metric::COUNT;
}

// Whether two cards can be asked about on `m`: both readings are numbers and they print differently.
inline bool askable(const Question &q)
{
	if (!validQuestion(q)) {
		return false;
	}
	const double x = reading(CARDS[q.a], q.metric);
	const double y = reading(CARDS[q.b], q.metric);
	if (!isfinite(x) || !isfinite(y) || x == y) {
		return false;
	}
	char sx[24];
	char sy[24];
	formatReading(CARDS[q.a], q.metric, sx, sizeof(sx));
	formatReading(CARDS[q.b], q.metric, sy, sizeof(sy));
	return strcmp(sx, sy) != 0;
}

// 0 when card A has the higher reading, 1 when B does. Only meaningful for an askable question.
inline uint8_t correctChoice(const Question &q)
{
	return reading(CARDS[q.a], q.metric) > reading(CARDS[q.b], q.metric) ? 0 : 1;
}

// Every question the deck can ask, indexed 0 .. QUESTION_SPACE - 1, so a game can remember which it
// has used in a bitmap.
constexpr uint16_t QUESTION_SPACE = (uint16_t)CARD_COUNT * CARD_COUNT * METRIC_COUNT;

inline Question questionAt(uint16_t index)
{
	Question q;
	q.metric = (Metric)(index % METRIC_COUNT);
	index /= METRIC_COUNT;
	q.b = (uint8_t)(index % CARD_COUNT);
	q.a = (uint8_t)(index / CARD_COUNT);
	return q;
}

}  // namespace party
