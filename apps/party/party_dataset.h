#pragma once

#include <math.h>
#include <stddef.h>
#include <stdint.h>
#include <string.h>

#include "../../opensea/core/snapshot.h"
#include "../../platform/common/display_format.h"

// The one dated deck every unit in a room plays from.
//
// A party pauses the internet, so every unit must already hold the same cards, and a room only
// works if "which had more 24h volume" has one answer on every screen. The cards are
// `opensea/core/snapshot.h`, the dated trending snapshot both handhelds also show when they are
// offline, generated from a captured `/api/v2/tokens/trending` response by `scripts/snapshot.ts`.
// They are recorded numbers from that day, not live ones, and every screen that shows a card also
// shows `DATASET_DATE`.
//
// Readings are formatted by `platform/common/display_format.h`, the same functions the live rows on
// both devices use, and a question is only asked when its two cards print differently: a player is
// never marked wrong over a digit the screen did not show.
namespace party {

// Changes whenever the cards change. A unit with another deck sees the room but cannot join it.
constexpr uint8_t DATASET_ID = 2;
constexpr const char *DATASET_DATE = anchor_snapshot::SNAPSHOT_DATE;
constexpr const char *DATASET_LABEL = anchor_snapshot::SNAPSHOT_LABEL;

using Card = anchor_snapshot::Token;
constexpr const Card *CARDS = anchor_snapshot::TOKENS;
constexpr uint8_t CARD_COUNT = anchor_snapshot::COUNT;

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
