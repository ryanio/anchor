#include "pulse_floor.h"

#include <Preferences.h>
#include <lvgl.h>
#include <stdio.h>
#include <stdlib.h>

#include "pulse_audio.h"
#include "pulse_charm.h"
#include "pulse_design.h"
#include "pulse_floor_model.h"
#include "pulse_offline.h"

/*
 * The Floor Guess screen. See `pulse_floor.h`.
 *
 * The children are built once per visit and written through `setTextIfChanged` as the game moves,
 * so a call repaints the two cards and the line under them, not the whole panel. Taps only change the
 * game; the next `tick()` or the same handler writes the result, and nothing is deleted inside its
 * own event.
 *
 * Geometry: every rectangle is inside the safe area (`INSET` from each edge, clear of the rounded
 * corners) and starts on an even column, which the CO5300 needs (docs/devices-esp32.md). The two
 * call buttons are 158 x 64, about 12 x 5 mm on this 29 mm wide panel: a thumb, not a fingertip.
 */
namespace pulse_floor {
namespace {

using namespace pulse_design;

constexpr const char *STORE = "floor";
constexpr const char *BEST_KEY = "best";
/* How long a right call stays up before the next card. A wrong one waits for Play again. */
constexpr uint32_t RIGHT_HOLD_MS = 1100;

constexpr int32_t SCORE_Y = 80;
constexpr int32_t QUESTION_Y = 106;
constexpr int32_t CARD_Y = 140;
constexpr int32_t CARD_H = 150;
constexpr int32_t CARD_W = (SAFE_W - space::md) / 2; /* 158 */
constexpr int32_t RIGHT_X = INSET + CARD_W + space::md; /* 190 */
constexpr int32_t VERDICT_Y = 300;
constexpr int32_t CALL_Y = 336;
constexpr int32_t CALL_H = 64;
constexpr int32_t SOURCE_Y = 406;

lv_obj_t *screen = nullptr;
lv_obj_t *previous = nullptr;
bool populated = false;

/* While showing. */
lv_obj_t *score = nullptr;
lv_obj_t *question = nullptr;
struct CardView {
	lv_obj_t *box = nullptr;
	lv_obj_t *symbol = nullptr;
	lv_obj_t *name = nullptr;
	lv_obj_t *value = nullptr;
};
CardView cards[2];
lv_obj_t *verdict = nullptr;
lv_obj_t *higher = nullptr;
lv_obj_t *lower = nullptr;
lv_obj_t *again = nullptr;
lv_obj_t *source = nullptr;

Game game;
Deck incoming; /* the newest live list, for the next game */
floor_rules::Dice dice;
uint32_t rightAt = 0;
bool bestLoaded = false;

int loadBest()
{
	Preferences prefs;
	prefs.begin(STORE, true);
	const String saved = prefs.getString(BEST_KEY, "0");
	prefs.end();
	return atoi(saved.c_str());
}

void saveBest(int best)
{
	Preferences prefs;
	prefs.begin(STORE, false);
	char text[12];
	snprintf(text, sizeof(text), "%d", best);
	prefs.putString(BEST_KEY, text);
	prefs.end();
}

/* The live list when one has landed, the snapshot otherwise. */
void newGame()
{
	static Deck deck;
	if (incoming.live && incoming.count >= MIN_LIVE) {
		deck = incoming;
	} else {
		fillSnapshot(deck);
	}
	dice.stir(lv_tick_get());
	game.start(deck, dice);
}

void showCard(int which)
{
	CardView &v = cards[which];
	const int index = which == 0 ? game.shown() : game.next();
	const Game::Phase phase = game.phase();
	if (index < 0 || phase == Game::Phase::NoDeck) {
		showIfChanged(v.box, false);
		return;
	}
	showIfChanged(v.box, true);
	const Card &c = game.card(index);
	setTextIfChanged(v.symbol, nameOf(c));
	setTextIfChanged(v.name, strcmp(c.name, nameOf(c)) == 0 ? "" : c.name);
	const bool faceUp = which == 0 || phase != Game::Phase::Guessing;
	setTextIfChanged(v.value, faceUp ? game.reading(index) : "?");
	uint32_t tone = colour::ink;
	uint32_t edge = colour::edge;
	if (which == 1) {
		if (phase == Game::Phase::Right) {
			tone = edge = colour::good;
		} else if (phase == Game::Phase::Wrong) {
			tone = edge = colour::bad;
		} else {
			tone = colour::accent;
			edge = colour::accent;
		}
	}
	setTextColourIfChanged(v.value, tone);
	if (lv_color_to_u32(lv_obj_get_style_border_color(v.box, LV_PART_MAIN)) != (0xFF000000u | edge)) {
		lv_obj_set_style_border_color(v.box, hex(edge), LV_PART_MAIN);
	}
}

void show()
{
	if (!populated) return;
	char text[64];
	snprintf(text, sizeof(text), "Streak %d    Best %d", game.streak(), game.best());
	setTextIfChanged(score, text);
	setTextColourIfChanged(score, game.newBest() ? colour::good : colour::ink_dim);

	const Game::Phase phase = game.phase();
	if (phase == Game::Phase::NoDeck) {
		setTextIfChanged(question, "No two tokens to compare");
	} else {
		snprintf(text, sizeof(text), "Comparing %s", game.metricName());
		setTextIfChanged(question, text);
	}
	showCard(0);
	showCard(1);

	uint32_t tone = colour::ink_dim;
	switch (phase) {
		case Game::Phase::Guessing: snprintf(text, sizeof(text), "Is ? higher or lower?"); break;
		case Game::Phase::Right:
			snprintf(text, sizeof(text), game.newBest() ? "Right! New best" : "Right!");
			tone = colour::good;
			break;
		case Game::Phase::Wrong:
			if (game.streak() > 0) {
				snprintf(text, sizeof(text), "Nope. Streak was %d", game.streak());
			} else {
				snprintf(text, sizeof(text), "Nope, it was %s",
				         floor_rules::judge(game.reading(game.shown()), game.reading(game.next()), true) ? "higher"
				                                                                                  : "lower");
			}
			tone = colour::bad;
			break;
		default: snprintf(text, sizeof(text), "Deal again"); break;
	}
	setTextIfChanged(verdict, text);
	setTextColourIfChanged(verdict, tone);

	const bool calling = phase == Game::Phase::Guessing || phase == Game::Phase::Right;
	showIfChanged(higher, calling);
	showIfChanged(lower, calling);
	showIfChanged(again, !calling);

	/* Where the cards came from, always: a snapshot is a different claim from a live list. */
	if (game.deck().live) {
		setTextIfChanged(source, "Live trending on OpenSea");
		setTextColourIfChanged(source, colour::ink_faint);
	} else {
		snprintf(text, sizeof(text), "Snapshot %s, not live", pulse_offline::snapshotDay());
		setTextIfChanged(source, text);
		setTextColourIfChanged(source, colour::warn);
	}
}

void call(bool up)
{
	/* A call during the pause after a right one deals the next card now. */
	if (game.phase() == Game::Phase::Right) {
		game.advance(dice);
		show();
		return;
	}
	if (game.phase() != Game::Phase::Guessing) return;
	dice.stir(lv_tick_get());
	const bool right = game.guess(up);
	if (right) {
		rightAt = lv_tick_get();
		if (game.newBest()) saveBest(game.best());
		pulse_audio::play(pulse_audio::Chirp::Win);
	} else {
		pulse_audio::play(pulse_audio::Chirp::Tumble);
	}
	pulse_charm::noteActivity();
	show();
}

void onHigher(lv_event_t *)
{
	call(true);
}

void onLower(lv_event_t *)
{
	call(false);
}

void onAgain(lv_event_t *)
{
	newGame();
	pulse_audio::play(pulse_audio::Chirp::Tap);
	show();
}

void onBack(lv_event_t *)
{
	if (lv_screen_active() == screen && previous != nullptr) lv_screen_load(previous);
}

lv_obj_t *oneLine(const lv_font_t *font, uint32_t tone, int32_t x, int32_t y, int32_t w, lv_obj_t *parent)
{
	lv_obj_t *l = makeLabel(parent, font, tone, x, y, w, LV_TEXT_ALIGN_CENTER);
	lv_label_set_long_mode(l, LV_LABEL_LONG_DOT);
	lv_obj_set_height(l, lv_font_get_line_height(font));
	lv_label_set_text(l, "");
	return l;
}

void buildCard(int which)
{
	CardView &v = cards[which];
	v.box = makeSurface(screen, which == 0 ? INSET : RIGHT_X, CARD_Y, CARD_W, CARD_H);
	lv_obj_set_style_border_width(v.box, which == 1 ? 3 : 1, LV_PART_MAIN);
	const int32_t inner = CARD_W - 2 * space::md;
	v.symbol = oneLine(type::heading(), colour::ink, space::md, 14, inner, v.box);
	v.name = oneLine(type::caption(), colour::ink_dim, space::md, 48, inner, v.box);
	v.value = oneLine(type::title(), colour::ink, space::xs, 88, CARD_W - 2 * space::xs, v.box);
}

lv_obj_t *callButton(int32_t x, int32_t w, const char *text, lv_event_cb_t cb, bool loud)
{
	lv_obj_t *label = nullptr;
	lv_obj_t *b = makeButton(screen, x, CALL_Y, w, CALL_H, text, type::title(), &label);
	if (loud) {
		lv_obj_set_style_bg_color(b, hex(colour::accent), LV_PART_MAIN);
		lv_obj_set_style_text_color(label, hex(colour::ground), LV_PART_MAIN);
	}
	lv_obj_add_event_cb(b, cb, LV_EVENT_CLICKED, nullptr);
	return b;
}

void populate()
{
	if (populated) return;
	populated = true;
	lv_obj_t *back = makeButton(screen, INSET, 24, 84, 44, "Back", type::label());
	lv_obj_add_event_cb(back, onBack, LV_EVENT_CLICKED, nullptr);
	lv_obj_t *title = makeLabel(screen, type::title(), colour::ink, INSET + 84 + space::md, 30,
	                            SAFE_W - 84 - space::md, LV_TEXT_ALIGN_RIGHT);
	lv_label_set_text(title, "Floor Guess");
	score = oneLine(type::label(), colour::ink_dim, INSET, SCORE_Y, SAFE_W, screen);
	question = oneLine(type::body(), colour::ink, INSET, QUESTION_Y, SAFE_W, screen);
	buildCard(0);
	buildCard(1);
	verdict = oneLine(type::heading(), colour::ink_dim, INSET, VERDICT_Y, SAFE_W, screen);
	higher = callButton(INSET, CARD_W, "Higher", onHigher, true);
	lower = callButton(RIGHT_X, CARD_W, "Lower", onLower, true);
	again = callButton(INSET, SAFE_W, "Play again", onAgain, false);
	source = oneLine(type::caption(), colour::ink_faint, INSET, SOURCE_Y, SAFE_W, screen);
	show();
}

void depopulate()
{
	if (!populated) return;
	lv_obj_clean(screen);
	score = question = verdict = higher = lower = again = source = nullptr;
	for (CardView &v : cards) v = CardView();
	populated = false;
}

void onScreen(lv_event_t *event)
{
	if (lv_event_get_code(event) == LV_EVENT_SCREEN_LOAD_START) populate();
	if (lv_event_get_code(event) == LV_EVENT_SCREEN_UNLOADED) depopulate();
}

}  // namespace

void begin()
{
	if (screen != nullptr) return;
	screen = lv_obj_create(nullptr);
	paintGround(screen);
	lv_obj_add_event_cb(screen, onScreen, LV_EVENT_SCREEN_LOAD_START, nullptr);
	lv_obj_add_event_cb(screen, onScreen, LV_EVENT_SCREEN_UNLOADED, nullptr);
}

void open()
{
	if (screen == nullptr || active()) return;
	if (!bestLoaded) {
		game.setBest(loadBest());
		bestLoaded = true;
	}
	/* Every visit is a new game, on the newest deck. */
	newGame();
	previous = lv_screen_active();
	lv_screen_load(screen);
}

bool active()
{
	return screen != nullptr && lv_screen_active() == screen;
}

void setLive(const pulse_feed_view::Token *tokens, size_t count)
{
	LiveRow rows[MAX_CARDS];
	size_t n = 0;
	for (size_t i = 0; tokens != nullptr && i < count && n < MAX_CARDS; i++) {
		rows[n++] = {tokens[i].symbol, tokens[i].name, tokens[i].volume, tokens[i].change};
	}
	if (!fillLive(incoming, rows, n)) incoming.live = false;
}

void tick(uint32_t)
{
	if (!populated || game.phase() != Game::Phase::Right) return;
	if (lv_tick_get() - rightAt < RIGHT_HOLD_MS) return;
	game.advance(dice);
	show();
}

}  // namespace pulse_floor
