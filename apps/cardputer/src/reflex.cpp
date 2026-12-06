// Reflex: the smallest whole game on this unit, written to be copied.
//
// Wait for the screen to turn green, then press any key. It shows how fast you were.
//
// To make your own game, copy this file to src/yourgame.cpp, rename kReflex and its .name, and add
// that name to GAMES in places.cpp. Play finds it there by name and lists it; a view nobody lists
// compiles but never appears. ../../README.md walks through it.
//
// The whole contract is in flint/docs/APPS.md. Short version: flint owns the launcher, the keyboard
// and the status bar. A view is a few optional hooks, and it never loops or waits on its own. Every
// screen has the same three parts: ui::header, the content, and ui::hint at the bottom.
#include <stdio.h>

#include "os.h"
#include "ui.h"
#include "view.h"

namespace {

enum class State { Ready, Waiting, Go, Result, Early };

State state = State::Ready;
uint32_t goAt = 0;   // when the screen turns green, in millis()
uint32_t result = 0; // the last reaction time, in ms
uint32_t best = 0;   // the best this session, 0 for none yet

// enter: the view opened. Reset whatever a previous visit left behind.
void enter()
{
	state = State::Ready;
}

// tick: runs every loop pass while the view is open. Decide here, never draw here. When something
// on screen should change, call view::repaint() and flint calls draw() for you.
void tick()
{
	os::tickSound();
	if (state == State::Waiting && millis() >= goAt) {
		state = State::Go;
		view::repaint();
	}
}

// draw: paint the body, top to bottom. The bottom 12 rows are flint's status bar. Colours are
// flint's palette names (ui::FG, ui::DIM, ui::GOOD...), which Anchor OS sets from theme/tokens.css.
void draw()
{
	const bool go = state == State::Go;
	const uint16_t ground = go ? ui::GOOD : ui::BG;  // the middle turns green on "go"
	ui::clearBody();
	char best_text[24] = "";
	if (best != 0) {
		snprintf(best_text, sizeof(best_text), "best %lu ms", (unsigned long)best);
	}
	ui::header("Reflex", best_text);
	ui::gfx().fillRect(0, ui::TITLE_H, ui::W, ui::HINT_Y - ui::TITLE_H, ground);

	char big[24];
	char small[40] = "";
	switch (state) {
	case State::Ready:
		snprintf(big, sizeof(big), "Ready?");
		snprintf(small, sizeof(small), "press, then wait for green");
		break;
	case State::Waiting:
		snprintf(big, sizeof(big), "wait...");
		snprintf(small, sizeof(small), "a press now is too soon");
		break;
	case State::Go:
		snprintf(big, sizeof(big), "NOW!");
		break;
	case State::Result:
		snprintf(big, sizeof(big), "%lu ms", (unsigned long)result);
		if (result == best) {
			snprintf(small, sizeof(small), "your best yet");
		} else {
			snprintf(small, sizeof(small), "best %lu ms", (unsigned long)best);
		}
		break;
	case State::Early:
		snprintf(big, sizeof(big), "too soon!");
		snprintf(small, sizeof(small), "wait for the green");
		break;
	}

	// ui::clip draws text trimmed to a width. A [key] in brackets is drawn as a keycap.
	M5GFX &g = ui::gfx();
	// Large. Font2 is the normal size and Font0 the small one. Font4 looks similar but draws $ as a
	// pound sign, so a number with a dollar in it wants DejaVu24.
	g.setFont(&fonts::DejaVu24);
	ui::clip(big, ui::W / 2, 30, ui::W - 8, go ? ui::BG : ui::FG, ground, textdatum_t::top_center);
	g.setFont(&fonts::Font2);
	// top_center, not middle_center: a line with a keycap in it honours only the top_ datums.
	ui::clip(small, ui::W / 2, 78, ui::W - 8, go ? ui::BG : ui::DIM, ground, textdatum_t::top_center);
	// One action at the bottom, and the way out.
	const char *action = state == State::Waiting || go ? "" : (state == State::Ready ? "[ok] starts" : "[ok] again");
	ui::hint(action, "[esc] back");
}

// key: one key press. Backtick (escape) never arrives here: flint takes it, and Play closes the
// game and shows its list again.
bool key(const view::Key &k)
{
	(void)k;  // any key will do; k.enter, k.up, k.ch and friends say which one it was
	const uint32_t now = millis();
	if (state == State::Waiting) {
		state = State::Early;
		os::wrong();
	} else if (state == State::Go) {
		result = now - goAt;
		if (best == 0 || result < best) {
			best = result;
		}
		state = State::Result;
		os::right();
	} else {
		// A random wait of 1 to 3 s. The moment somebody pressed the key is random enough.
		goAt = now + 1000 + (now * 2654435761u >> 16) % 2000;
		state = State::Waiting;
	}
	view::repaint();
	return true;
}

const view::View kReflex = {
    .name = "Reflex",   // the row in Play, and the name GAMES in places.cpp lists
    .source = "Anchor", // the status bar: every screen of the OS says Anchor
    .order = 85,        // only orders the launcher, which shows the four places, not games
    .icon = icons::BOT, // an icon from flint's atlas, flint/src/icons.h
    .enter = enter,
    .draw = draw,
    .tick = tick,
    .key = key,
};

}  // namespace

VIEW_REGISTER(kReflex);
