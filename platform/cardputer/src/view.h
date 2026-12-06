#pragma once

#include <Arduino.h>
#include <M5Cardputer.h>

#include "icons.h"

// The menu, the input loop, and the rule that every screen has a way out.
//
// A view registers itself from its own file with VIEW_REGISTER, so adding one
// never means editing a shared list. Menu position comes from the order field.
//
// The exit convention is enforced here, not in the views: the loop takes esc,
// which is the backtick key, and the G0 button before a view sees them and
// returns to the menu. A view cannot trap anyone by forgetting to handle a
// key. Fn and esc together reach the view as a plain backtick, for text entry.
//
// Hints on screen say esc rather than showing the character, because Font2
// draws a backtick as a small raised circle that reads as a degree sign.
//
// The loop also draws the status bar, using the active view's source name. A
// view never draws over the bottom 13 pixels.
namespace view {

// Frozen so parallel work agrees on menu order without coordinating.
enum Order : int {
	ORDER_REEF = 10,
	ORDER_BANKR = 20,
	ORDER_BOT = 30,
	ORDER_WOMP = 40,
	ORDER_GAS = 50,
	ORDER_BEAT = 60,
	ORDER_CALM = 70,
	ORDER_LAST = 90,
};

struct Key {
	char ch = 0;  // the printable character, 0 when there is none

	// The four keys with arrows printed on them. They report as both the
	// character and the direction, so a view that reads text can use ch and
	// ignore the arrows.
	bool up = false;
	bool down = false;
	bool left = false;
	bool right = false;

	bool enter = false;
	bool del = false;
	bool space = false;
	bool tab = false;
	bool fn = false;
	bool shift = false;
	bool ctrl = false;
	bool opt = false;
	bool alt = false;
};

struct View {
	const char *name;    // menu label: Gas
	const char *source;  // status bar source: GWEI, GLYPHBOTS, CORAL, VOXELS
	int order;
	// One line under the name on a launcher tile: what you do there. Optional.
	const char *hint = nullptr;
	uint8_t icon = icons::COUNT;  // drawn on the menu card, COUNT for none

	// An app that is not in this tree has no id in the generated atlas, so it
	// carries its own art instead. Set this and `icon` is ignored. Generate
	// one with tools/icons/generate.py, the same tool that writes icons.h, so
	// an out of tree card is the same bitmap format at the same weight.
	const icons::Icon *art = nullptr;

	// A view whose content is the whole point, a picture or a bot, takes the
	// panel and the loop draws no status bar. It then owns the rule that a
	// screen names its source, and paints the name over its own corner.
	bool fullScreen = false;

	void (*enter)() = nullptr;  // opened
	void (*leave)() = nullptr;  // closed, so drop anything held
	void (*draw)() = nullptr;   // repaint the body, never the status bar
	void (*tick)() = nullptr;   // every loop while active: polls live here
	// Return true when the view consumed the key. The loop has no fallback
	// today, so the value is only there for a view that wraps another one.
	bool (*key)(const Key &) = nullptr;
	// Escape or G0 while this view is open. Return true when the view backed out of something of
	// its own (a detail, a sub-screen) and should stay open; false, or no hook, goes to the menu.
	// The way out still always works: a view at its own top level returns false.
	bool (*back)() = nullptr;
};

void add(const View *v);
int count();
const View *at(int index);

// Any view compiled into this build by its name, whether or not the profile puts it in the menu.
// An app pack that groups views under its own menu screens opens them through this and hosts their
// hooks itself. Null when no view has that name.
const View *find(const char *name);

// The name the menu and the status bar show for the system itself. flint by default; an app pack
// names its own OS from appBegin.
void setHome(const char *name);
const char *home();

struct Registrar {
	explicit Registrar(const View *v)
	{
		add(v);
	}
};

#define VIEW_REGISTER(v) static const view::Registrar view_registrar_##v(&(v))

// A view is one file that ends like this:
//
//   namespace {
//   void draw() { ui::clearBody(); ui::title("Gas"); }
//   const view::View kGas = {
//       .name = "Gas",
//       .source = "GWEI",
//       .order = view::ORDER_GAS,
//       .draw = draw,
//   };
//   }  // namespace
//   VIEW_REGISTER(kGas);

void begin();
void loop();

// The hook an out of tree app hangs its own setup on.
//
// Views register themselves before setup runs, which is enough for a view that
// only needs to draw. An app that also owns a transport, a fixture or a store
// prefix needs somewhere to start it, and it cannot edit main.cpp because it
// does not live in this tree. Define this in your app and view::begin calls it
// once, after every view has registered and before the first one opens. It is
// weak: a build with no app pack in it links exactly as before.
//
// Anchor is the case it was added for. See docs/APPS.md.
//
// A weak DEFINITION rather than a weak declaration, and that distinction is the
// whole reason this comment exists. A weak declaration with nothing defining it
// resolves to zero on ELF, which is every device build, so the old null check
// worked there. Mach O does not do that, so the simulator stopped linking on a
// Mac entirely: `pio run -e sim` failed on an undefined `view::appBegin`, which
// took the one way to look at a view without a unit with it.
//
// `src/view.cpp` defines an empty one, weakly. A pack that defines a real one
// overrides it, on both linkers, and a build with no pack calls a function that
// does nothing.
void appBegin();

void open(int index);
void back();
bool inMenu();
const View *active();

// Ask for a body repaint on the next loop. Cheap to call, so call it whenever
// the data behind a view changes.
void repaint();

// A short lived line in the status bar: fetching, saved, no wifi.
void note(const char *text, uint32_t ms = 4000);

}  // namespace view
