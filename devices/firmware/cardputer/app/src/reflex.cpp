// Reflex: the smallest whole game on this unit, written to be copied.
//
// Wait for the screen to turn green, then press any key. It shows how fast you were.
//
// To make your own app, copy this file to app/src/yourgame.cpp, rename kReflex and its .name, and
// add that name to FLINT_PROFILE_VIEWS in ../../platformio.ini. A view whose name is missing there
// compiles but never appears in the menu. ../../README.md walks through it.
//
// The whole contract is in flint/docs/APPS.md. Short version: flint owns the menu, the keyboard and
// the status bar. A view is five optional hooks, and it never loops or waits on its own.
#include <stdio.h>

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
	if (state == State::Waiting && millis() >= goAt) {
		state = State::Go;
		view::repaint();
	}
}

// draw: paint the body, top to bottom. The bottom 12 rows are flint's status bar. Colours are
// flint's palette names (ui::FG, ui::DIM, ui::GOOD...), so the app follows whatever theme is up.
void draw()
{
	const bool go = state == State::Go;
	const uint16_t ground = go ? ui::GOOD : ui::BG;  // the whole body turns green on "go"
	ui::clearBody(ground);

	char big[24];
	char small[40] = "";
	switch (state) {
	case State::Ready:
		snprintf(big, sizeof(big), "Reflex");
		snprintf(small, sizeof(small), "[ok] starts, then wait for green");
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
		snprintf(small, sizeof(small), "best %lu ms   [ok] again", (unsigned long)best);
		break;
	case State::Early:
		snprintf(big, sizeof(big), "too soon!");
		snprintf(small, sizeof(small), "[ok] tries again");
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
	ui::clip(small, ui::W / 2, 78, ui::W - 8, ui::DIM, ground, textdatum_t::top_center);
}

// key: one key press. Backtick never arrives here: flint takes it to go back to the menu.
bool key(const view::Key &k)
{
	(void)k;  // any key will do; k.enter, k.up, k.ch and friends say which one it was
	const uint32_t now = millis();
	if (state == State::Waiting) {
		state = State::Early;
	} else if (state == State::Go) {
		result = now - goAt;
		if (best == 0 || result < best) {
			best = result;
		}
		state = State::Result;
	} else {
		// A random wait of 1 to 3 s. The moment somebody pressed the key is random enough.
		goAt = now + 1000 + (now * 2654435761u >> 16) % 2000;
		state = State::Waiting;
	}
	view::repaint();
	return true;
}

const view::View kReflex = {
    .name = "Reflex",   // the menu card, and the name FLINT_PROFILE_VIEWS must list
    .source = "REFLEX", // what the status bar says the screen is showing
    .order = 85,        // menu position: lower is further left. Anchor is 5, Setup is 90
    .icon = icons::BOT, // an icon from flint's atlas, flint/src/icons.h
    .enter = enter,
    .draw = draw,
    .tick = tick,
    .key = key,
};

}  // namespace

VIEW_REGISTER(kReflex);
