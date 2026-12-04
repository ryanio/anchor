#include <stdio.h>
#include <string.h>

#include "../../../common/display_format.h"
#include "floor_rules.h"
#include "standalone.h"
#include "store.h"
#include "ui.h"
#include "view.h"

// Floor Guess: higher or lower, on the tokens trending on OpenSea right now.
//
// One card is face up with a reading on it, 24h volume or the 24h move. The next card is face down.
// Up (or [H]) says its reading is higher, down (or [L]) says lower. Right, and the new card becomes
// the one to beat; wrong, and the streak ends. The best streak is kept on the unit.
//
// The cards are Anchor's own trending rows: this view runs standalone.cpp's fetch exactly as the
// Anchor view does (enter, tick, leave), so it asks OpenSea nothing Anchor does not already ask, on
// the same worker, with the same cancellation. With no key, no Wi-Fi, or before the first list
// lands, it deals from a saved deck instead (below), and says so on screen. A game keeps the deck it
// started with, so a refresh mid streak cannot swap the cards under somebody; the next game picks up
// the live list.
namespace {

using standalone::Token;
using floor_rules::Metric;

// --------------------------------------------------------------- the saved deck
//
// devices/firmware/common/fixtures/trending-2026-09-23.json, a captured `/tokens/trending` response
// that common/trending_rows_test.cpp also reads, copied here because the unit has no filesystem to
// read it from. Raw values, formatted at deal time by the same functions the live rows go through,
// so a saved card and a live card for the same reading print the same string.
constexpr const char *SAVED_DATE = "2026-09-23";
struct SavedRow {
	const char *symbol;
	const char *name;
	double change;
	double volume;
};
const SavedRow SAVED[] = {
    {"STONK", "STONK", 0.06559121937421221, 15628537.840905221},
    {"MONITOR", "The Situation", 5.722007946922675, 6959591.596164505},
    {"KMNO", "Kamino", 0.08990086660886741, 4190821.785737},
    {"GROK", "Grokification", 2.4985478501030207, 2982364.708097725},
    {"PONS", "Pons", 0.08192286210079756, 17768314.99028992},
    {"CATE", "Catecoin", 0.0339968366847262, 4984580.176868879},
    {"USELESS", "USELESS COIN", 0.14412130921394237, 6372324.945088529},
    {"PENGU", "Pudgy Penguins", 0.19622460252768936, 2892832.001457403},
};
constexpr size_t SAVED_COUNT = sizeof(SAVED) / sizeof(SAVED[0]);

// ------------------------------------------------------------------ game state

enum class Phase : uint8_t { Guessing, Right, Wrong, NoDeck };

Token deck[standalone::MAX_TOKENS];
size_t deckCount = 0;
bool deckLive = false;

int shown = -1;  // the face up card
int next = -1;   // the face down one
Metric metric = Metric::Volume;
Phase phase = Phase::Guessing;
uint32_t phaseAt = 0;
int streak = 0;
int best = 0;
bool newBest = false;
bool sound = true;
floor_rules::Dice dice;

constexpr const char *BEST_KEY = "floor.best";
// How long a right answer stays up before the next card is dealt. A wrong one waits for a key.
constexpr uint32_t RIGHT_HOLD_MS = 1100;

const char *reading(const Token &t)
{
	return metric == Metric::Volume ? t.volume : t.change;
}

const char *metricName()
{
	return metric == Metric::Volume ? "24h volume" : "24h move";
}

const char *nameOf(const Token &t)
{
	return t.symbol[0] != '\0' ? t.symbol : t.name;
}

// ------------------------------------------------------------------------ sound
//
// The same speaker calls Calm makes (flint/src/views/calm.cpp): Speaker.begin and a volume on enter,
// then tone(). Two short notes up for right, two down for wrong. A queue of two is all it needs:
// tone() replaces whatever is playing, so the second note waits in tick() for the first to end.
struct Note {
	float hz;
	uint16_t ms;
};
Note queued = {0, 0};
uint32_t queuedAt = 0;

void play(Note first, Note second)
{
	if (!sound) {
		return;
	}
	M5Cardputer.Speaker.tone(first.hz, first.ms);
	queued = second;
	queuedAt = millis() + first.ms;
}

void tickSound()
{
	if (queued.ms != 0 && millis() >= queuedAt) {
		if (sound) {
			M5Cardputer.Speaker.tone(queued.hz, queued.ms);
		}
		queued = {0, 0};
	}
}

// ------------------------------------------------------------------------- deal

// The live list when there is one worth playing, the saved deck otherwise.
void takeDeck()
{
	if (standalone::tokenCount >= 4) {
		deckCount = standalone::tokenCount;
		memcpy(deck, standalone::tokens, sizeof(Token) * deckCount);
		deckLive = true;
		return;
	}
	deckCount = SAVED_COUNT < standalone::MAX_TOKENS ? SAVED_COUNT : standalone::MAX_TOKENS;
	for (size_t i = 0; i < deckCount; i++) {
		Token &t = deck[i];
		memset(&t, 0, sizeof(t));
		anchor_format::copyBounded(t.symbol, sizeof(t.symbol), SAVED[i].symbol);
		anchor_format::copyBounded(t.name, sizeof(t.name), SAVED[i].name);
		anchor_format::formatBigUsd(SAVED[i].volume, t.volume, sizeof(t.volume));
		anchor_format::formatPercent(SAVED[i].change, t.change, sizeof(t.change));
		t.changePositive = SAVED[i].change >= 0.0;
	}
	deckLive = false;
}

// A face down card for the face up one, on a reading picked at random. If no card can be compared
// on that reading, the other one is tried before giving up.
void deal()
{
	const auto pick = [&] {
		return floor_rules::pickNext(
		    deckCount, shown, [&](size_t i) { return reading(deck[i]); }, dice);
	};
	metric = dice.below(2) == 0 ? Metric::Volume : Metric::Change;
	next = pick();
	if (next < 0) {
		metric = metric == Metric::Volume ? Metric::Change : Metric::Volume;
		next = pick();
	}
	phase = next < 0 ? Phase::NoDeck : Phase::Guessing;
	phaseAt = millis();
}

void newGame()
{
	takeDeck();
	streak = 0;
	newBest = false;
	shown = deckCount > 0 ? (int)dice.below((uint32_t)deckCount) : -1;
	deal();
}

void guess(bool higher)
{
	const bool right = floor_rules::judge(reading(deck[shown]), reading(deck[next]), higher);
	phaseAt = millis();
	if (right) {
		streak++;
		if (streak > best) {
			best = streak;
			newBest = true;
			store::setInt(BEST_KEY, best);
		}
		phase = Phase::Right;
		play({1046.5f, 70}, {1568.0f, 120});
	} else {
		phase = Phase::Wrong;
		play({233.1f, 90}, {174.6f, 220});
	}
	view::repaint();
}

// ------------------------------------------------------------------------- draw

constexpr int CARD_Y = 30;
constexpr int CARD_H = 58;
constexpr int CARD_W = 104;
constexpr int LEFT_X = 6;
constexpr int RIGHT_X = ui::W - 6 - CARD_W;

void drawCard(int x, const Token &t, bool faceUp, uint16_t readingColour, uint16_t edge)
{
	M5GFX &g = ui::gfx();
	g.fillRoundRect(x, CARD_Y, CARD_W, CARD_H, 6, ui::PANEL);
	g.drawRoundRect(x, CARD_Y, CARD_W, CARD_H, 6, edge);
	const int mid = x + CARD_W / 2;
	g.setFont(&fonts::Font2);
	ui::clip(nameOf(t), mid, CARD_Y + 5, CARD_W - 8, ui::FG, ui::PANEL, textdatum_t::top_center);
	if (strcmp(t.name, nameOf(t)) != 0) {
		g.setFont(&fonts::Font0);
		ui::clip(t.name, mid, CARD_Y + 22, CARD_W - 8, ui::DIM, ui::PANEL,
		         textdatum_t::top_center);
	}
	// DejaVu24 rather than Font4, which is the same height but draws the dollar sign as a pound sign.
	// A move like "+5.72%" is wider than the card in DejaVu24, and a reading cut to "+5.72." is a
	// different number, so it steps down to Font4 (which has no dollar in it to get wrong) and then
	// Font2 rather than trimming.
	const char *text = faceUp ? reading(t) : "?";
	g.setFont(&fonts::DejaVu24);
	if ((int)g.textWidth(text) > CARD_W - 8) {
		g.setFont(strchr(text, '$') == nullptr ? &fonts::Font4 : &fonts::Font2);
		if ((int)g.textWidth(text) > CARD_W - 8) {
			g.setFont(&fonts::Font2);
		}
	}
	ui::clip(text, mid, CARD_Y + 34, CARD_W - 8, readingColour, ui::PANEL,
	         textdatum_t::top_center);
}

void draw()
{
	M5GFX &g = ui::gfx();
	ui::clearBody();

	// Header: the name, and the two numbers a player is playing for.
	g.setFont(&fonts::Font2);
	ui::clip("Floor Guess", 4, 1, 120, ui::CORAL, ui::BG, textdatum_t::top_left);
	char score[32];
	snprintf(score, sizeof(score), "streak %d  best %d", streak, best);
	g.setFont(&fonts::Font0);
	ui::clip(score, ui::W - 4, 5, 116, newBest ? ui::GOOD : ui::DIM, ui::BG,
	         textdatum_t::top_right);
	g.drawFastHLine(0, 17, ui::W, ui::RULE);

	if (phase == Phase::NoDeck) {
		g.setFont(&fonts::Font2);
		ui::clip("no two tokens to compare", ui::W / 2, 52, ui::W - 8, ui::DIM, ui::BG,
		         textdatum_t::top_center);
		g.setFont(&fonts::Font0);
		ui::clip("[ok] deals again", ui::W / 2, 74, ui::W - 8, ui::DIM, ui::BG,
		         textdatum_t::top_center);
		return;
	}

	// What is being compared, in the gap above the cards.
	char question[40];
	snprintf(question, sizeof(question), "%s: higher or lower?", metricName());
	ui::clip(question, ui::W / 2, 20, ui::W - 8, ui::FG, ui::BG, textdatum_t::top_center);

	const bool revealed = phase != Phase::Guessing;
	const bool right = phase == Phase::Right;
	drawCard(LEFT_X, deck[shown], true, ui::FG, ui::RULE);
	const uint16_t verdict = right ? ui::GOOD : ui::BAD;
	drawCard(RIGHT_X, deck[next], revealed, revealed ? verdict : ui::CORAL,
	         revealed ? verdict : ui::CORAL);
	g.setFont(&fonts::Font2);
	ui::clip("vs", ui::W / 2, CARD_Y + CARD_H / 2, 20, ui::DIM, ui::BG, textdatum_t::middle_center);

	// The line under the cards: the keys, or how that went.
	g.setFont(&fonts::Font0);
	char line[48];
	uint16_t colour = ui::DIM;
	if (phase == Phase::Guessing) {
		snprintf(line, sizeof(line), "up or [H] higher    down or [L] lower");
	} else if (right) {
		snprintf(line, sizeof(line), newBest ? "right! new best" : "right!");
		colour = ui::GOOD;
	} else {
		snprintf(line, sizeof(line), "nope. streak was %d   [ok] again", streak);
		colour = ui::BAD;
	}
	ui::clip(line, ui::W / 2, CARD_Y + CARD_H + 6, ui::W - 8, colour, ui::BG,
	         textdatum_t::top_center);

	// Where the cards came from, always: a saved deck is a different claim from a live one.
	char source[32];
	if (deckLive) {
		snprintf(source, sizeof(source), "live on OpenSea");
	} else {
		snprintf(source, sizeof(source), "saved deck, %s", SAVED_DATE);
	}
	const int bottom = ui::BODY_H - 12;
	ui::clip(source, 4, bottom, 140, deckLive ? ui::DIM : ui::WARN, ui::BG,
	         textdatum_t::top_left);
	ui::clip(sound ? "[M] sound on" : "[M] sound off", ui::W - 4, bottom, 92, ui::DIM, ui::BG,
	         textdatum_t::top_right);
}

// --------------------------------------------------------------------- lifecycle

void enter()
{
	standalone::enter();
	M5Cardputer.Speaker.begin();
	M5Cardputer.Speaker.setVolume(80);
	best = (int)store::getInt(BEST_KEY, 0);
	dice.stir(millis());
	newGame();
}

void leave()
{
	standalone::leave();
	M5Cardputer.Speaker.stop();
	queued = {0, 0};
}

void tick()
{
	// Anchor's own fetch, so the next game can deal live cards. It only publishes finished work and
	// wakes the background worker; nothing here waits on the network.
	standalone::tick();
	tickSound();
	if (phase == Phase::Right && millis() - phaseAt >= RIGHT_HOLD_MS) {
		shown = next;
		newBest = false;
		deal();
		view::repaint();
	}
}

bool key(const view::Key &k)
{
	dice.stir(millis());
	if ((k.ch == 'm' || k.ch == 'M') && !k.fn) {
		sound = !sound;
		if (!sound) {
			M5Cardputer.Speaker.stop();
		}
		view::repaint();
		return true;
	}
	if (phase == Phase::Guessing) {
		const bool higher = k.up || k.ch == 'h' || k.ch == 'H';
		const bool lower = k.down || k.ch == 'l' || k.ch == 'L';
		if (higher || lower) {
			guess(higher);
			return true;
		}
		return false;
	}
	if (phase == Phase::Right) {
		phaseAt = 0;  // any key skips the pause; tick deals on its next pass
		return true;
	}
	// Wrong, or nothing to deal: [ok] or space starts a new game. Not any key, because the arrow
	// somebody was already pressing for the next guess would skip the card that just beat them.
	if (k.enter || k.space) {
		newGame();
		view::repaint();
		return true;
	}
	return false;
}

const view::View kFloorGuess = {
    .name = "Floor Guess",
    .source = "OPENSEA",
    // Right after Anchor in the menu, because it is the same data with a game on top.
    .order = 6,
    .icon = icons::LANDMARK,
    .enter = enter,
    .leave = leave,
    .draw = draw,
    .tick = tick,
    .key = key,
};

}  // namespace

VIEW_REGISTER(kFloorGuess);
